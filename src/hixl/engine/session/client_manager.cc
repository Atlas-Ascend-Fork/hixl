/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <algorithm>
#include <cstdint>
#include <utility>

#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/scope_guard.h"
#include "common/hixl_utils.h"
#include "engine/session/client_manager.h"

namespace hixl {

ClientManager::~ClientManager() = default;

Status ClientManager::Initialize(bool auto_connect, std::optional<uint32_t> max_channel, bool failover_enabled,
                                 uint32_t failover_pause_seconds) {
  auto_connect_ = auto_connect;
  max_channel_ = max_channel;
  creating_count_ = 0U;
  if (max_channel_.has_value()) {
    HIXL_EVENT(
        "[ClientManager] channel pool enabled, max_channel:%u, the least recently used idle channel is "
        "destroyed when the pool is full",
        max_channel_.value());
  }
  // 开启failover后恢复线程会代客户端建链，需要沿用初始化线程的ACL context。
  if (failover_enabled) {
    HIXL_CHK_STATUS_RET(recovery_ctx_.GetCurrentContext(), "[ClientManager] capture acl context failed");
  }
  // 开启Auto Connect才进行心跳检测；开启failover才进行Route恢复。两者都是引擎级单线程。
  HIXL_EVENT("[ClientManager] health monitor start, heartbeat:%d, recovery:%d, recovery_pause:%u s",
             static_cast<int32_t>(auto_connect_), static_cast<int32_t>(failover_enabled), failover_pause_seconds);
  health_monitor_.Start(
      auto_connect_, failover_enabled, failover_pause_seconds, [this] { SendHeartbeat(); },
      [this] { RecoverClients(); });
  return SUCCESS;
}

Status ClientManager::CreateClient(const ClientConfig &config, ClientPtr &client_ptr) const {
  std::string ip;
  int32_t port = 0;
  HIXL_CHK_STATUS_RET(ParseListenInfo(config.server_addr, ip, port),
                      "Failed to parse ip, dial_addr:%s, remote_engine:%s", config.server_addr.c_str(),
                      config.remote_engine.c_str());
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    HIXL_CHK_BOOL_RET_STATUS(!finalized_, FAILED,
                             "ClientManager already finalized, cannot create new client, "
                             "remote_engine:%s",
                             config.remote_engine.c_str());
  }
  client_ptr = MakeShared<HixlClient>(ip, static_cast<uint32_t>(port), config);
  HIXL_CHECK_NOTNULL(client_ptr, "Failed to create HixlClient, ip:%s, port:%u", ip.c_str(), port);
  HIXL_CHK_STATUS_RET(client_ptr->Initialize(config.endpoint_list, config.timeout_ms, config.is_lazy),
                      "Failed to initialize HixlClient, ip:%s, port:%u, remote_engine:%s", ip.c_str(), port,
                      config.remote_engine.c_str());
  return SUCCESS;
}

void ClientManager::TouchClient(const ClientPtr &client) {
  if (!max_channel_.has_value() || (client == nullptr)) {
    return;
  }
  const uint64_t seq = access_seq_.fetch_add(1U, std::memory_order_relaxed) + 1U;
  client->SetLastAccessSeq(seq);
}

std::vector<std::string> ClientManager::SelectLruIdleClientsLocked(size_t evict_count) {
  std::vector<std::pair<uint64_t, std::string>> idle_clients;
  for (const auto &[remote_engine, client] : clients_) {
    if ((client == nullptr) || client->IsBusy()) {
      continue;
    }
    idle_clients.emplace_back(client->GetLastAccessSeq(), remote_engine);
  }
  std::sort(idle_clients.begin(), idle_clients.end());
  if (idle_clients.size() > evict_count) {
    idle_clients.resize(evict_count);
  }
  std::vector<std::string> victims;
  victims.reserve(idle_clients.size());
  for (auto &idle_client : idle_clients) {
    victims.emplace_back(std::move(idle_client.second));
  }
  return victims;
}

void ClientManager::ReleaseChannelSlot() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  if (creating_count_ > 0U) {
    --creating_count_;
  }
}

void ClientManager::ClaimTransferUse(const ClientPtr &client, bool &transfer_use) {
  if (transfer_use || !max_channel_.has_value() || (client == nullptr)) {
    return;
  }
  client->AcquireUse();
  transfer_use = true;
}

void ClientManager::DestroyIdleClients(const std::vector<std::string> &victims, const std::string &new_remote_engine) {
  for (const auto &victim : victims) {
    bool removed = false;
    const Status ret = DestroyIdleClient(victim, removed);
    if (!removed) {
      continue;
    }
    if (ret != SUCCESS) {
      // DestroyIdleClient 在 Finalize 之前已经把链路从池里摘掉。这里只记失败，名额是否空出来由调用方重新检查。
      HIXL_LOGW("Failed to evict the least recently used channel, remote_engine:%s, ret:%u", victim.c_str(),
                static_cast<uint32_t>(ret));
      continue;
    }
    HIXL_EVENT("[ClientManager] evicted the least recently used channel, remote_engine:%s, new_remote_engine:%s",
               victim.c_str(), new_remote_engine.c_str());
  }
}

Status ClientManager::DestroyIdleClient(const std::string &remote_engine, bool &removed) {
  removed = false;
  ClientPtr client = nullptr;
  ClientLock client_lock;
  client_lock.owner = GetClientMutex(remote_engine);
  client_lock.guard = std::unique_lock<std::mutex>(*client_lock.owner);
  {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const auto it = clients_.find(remote_engine);
    if (it == clients_.end()) {
      return NOT_CONNECTED;
    }
    // 名单生成后，传输可能已经在 manager 锁内把占用加上。这里再看一次，避免拆掉这次传输。
    if (it->second->IsBusy()) {
      return SUCCESS;
    }
    client = it->second;
    clients_.erase(it);
    HIXL_LOGI("Erase client end, remote_engine=%s", remote_engine.c_str());
  }
  removed = true;
  EraseReqIndexByClient(client);
  const Status ret = client->Finalize();
  HIXL_LOGI("Destroy client end, remote_engine=%s", remote_engine.c_str());
  return ret;
}

void ClientManager::EvaluateChannelAdmit(const std::string &remote_engine, bool *transfer_use, ChannelAdmit &admit) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  const auto it = clients_.find(remote_engine);
  if (it != clients_.cend()) {
    if (transfer_use != nullptr) {
      ClaimTransferUse(it->second, *transfer_use);
    }
    TouchClient(it->second);
    admit.client = it->second;
    admit.already_connected = true;
    return;
  }
  if (!max_channel_.has_value()) {
    return;
  }
  const size_t max_channel = static_cast<size_t>(max_channel_.value());
  const size_t occupied = clients_.size() + creating_count_;
  if (occupied < max_channel) {
    ++creating_count_;
    admit.reserved = true;
    return;
  }
  admit.evict_count = occupied - max_channel + 1U;
  admit.victims = SelectLruIdleClientsLocked(admit.evict_count);
  if (admit.victims.size() < admit.evict_count) {
    admit.client_count = clients_.size();
    admit.creating_count = creating_count_;
    admit.idle_count = admit.victims.size();
    admit.pool_exhausted = true;
  }
}

Status ClientManager::ReportPoolExhausted(const std::string &remote_engine, const ChannelAdmit &admit) const {
  HIXL_REPORT_ERR_MSG("E19999",
                      "Failed to reclaim channels, channels are transferring or connecting, max_channel:%u, "
                      "client_count:%zu, creating_count:%zu, idle_channel_count:%zu, "
                      "required_channel_count:%zu, remote_engine:%s",
                      max_channel_.value(), admit.client_count, admit.creating_count, admit.idle_count,
                      admit.evict_count, remote_engine.c_str());
  HIXL_LOGE(RESOURCE_EXHAUSTED,
            "Failed to reclaim channels, channels are transferring or connecting, max_channel:%u, "
            "client_count:%zu, creating_count:%zu, idle_channel_count:%zu, "
            "required_channel_count:%zu, remote_engine:%s",
            max_channel_.value(), admit.client_count, admit.creating_count, admit.idle_count, admit.evict_count,
            remote_engine.c_str());
  return RESOURCE_EXHAUSTED;
}

Status ClientManager::FinishEvict(const std::string &remote_engine, const std::vector<std::string> &victims) {
  DestroyIdleClients(victims, remote_engine);
  size_t still_present = 0U;
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (const auto &victim : victims) {
      if (clients_.find(victim) != clients_.cend()) {
        ++still_present;
      }
    }
  }
  if (still_present >= victims.size()) {
    HIXL_REPORT_ERR_MSG("E19999",
                        "Failed to reclaim channels, evict did not free a channel, max_channel:%u, remote_engine:%s",
                        max_channel_.value(), remote_engine.c_str());
    HIXL_LOGE(RESOURCE_EXHAUSTED,
              "Failed to reclaim channels, evict did not free a channel, max_channel:%u, remote_engine:%s",
              max_channel_.value(), remote_engine.c_str());
    return RESOURCE_EXHAUSTED;
  }
  return SUCCESS;
}

Status ClientManager::ReserveChannelSlot(const std::string &remote_engine, ClientLock &client_lock,
                                         ClientPtr &client_ptr, bool &reserved, bool *transfer_use) {
  // max_channel_ 只在 Initialize 写入。未配置链路池时 EvaluateChannelAdmit 直接返回，不增加占用。
  reserved = false;
  for (;;) {
    // Drop the old lock before replacing its owning shared_ptr, including an unlocked lock object.
    client_lock.guard = std::unique_lock<std::mutex>();
    client_lock.owner = GetClientMutex(remote_engine);
    client_lock.guard = std::unique_lock<std::mutex>(*client_lock.owner);
    ChannelAdmit admit;
    EvaluateChannelAdmit(remote_engine, transfer_use, admit);
    if (admit.already_connected) {
      client_ptr = admit.client;
      return ALREADY_CONNECTED;
    }
    if (admit.pool_exhausted) {
      client_lock.guard.unlock();
      return ReportPoolExhausted(remote_engine, admit);
    }
    if (admit.reserved || admit.victims.empty()) {
      reserved = admit.reserved;
      return SUCCESS;
    }
    // 淘汰时不持有正在建的这条链路的锁，避免两个建链线程互相等对方要拆的链路。
    client_lock.guard.unlock();
    const Status evict_status = FinishEvict(remote_engine, admit.victims);
    if (evict_status != SUCCESS) {
      return evict_status;
    }
  }
}

Status ClientManager::PublishNewClient(const std::string &remote_engine, const ClientPtr &new_client,
                                       bool &slot_reserved, bool *transfer_use) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  HIXL_CHK_BOOL_RET_STATUS(!finalized_, FAILED, "ClientManager has been finalized, remote_engine:%s",
                           remote_engine.c_str());
  clients_.emplace(remote_engine, new_client);
  if (transfer_use != nullptr) {
    ClaimTransferUse(new_client, *transfer_use);
  }
  TouchClient(new_client);
  // 建链前占的名额在这里换成池里的一条链路，clients_.size() + creating_count_ 不超过 max_channel。
  if (slot_reserved) {
    if (creating_count_ > 0U) {
      --creating_count_;
    }
    slot_reserved = false;
  }
  return SUCCESS;
}

Status ClientManager::GetOrCreateClientLocked(const ClientConfig &config,
                                              const std::vector<MemHandleInfo> &mem_info_list,
                                              int32_t timeout_in_millis, ClientLock &client_lock, ClientPtr &client_ptr,
                                              bool *transfer_use) {
  bool slot_reserved = false;
  HIXL_DISMISSABLE_GUARD(unlock_guard, ([&client_lock]() {
                           if (client_lock.guard.owns_lock()) {
                             client_lock.guard.unlock();
                           }
                         }));
  HIXL_DISMISSABLE_GUARD(slot_guard, ([this, &slot_reserved]() {
                           if (slot_reserved) {
                             ReleaseChannelSlot();
                             slot_reserved = false;
                           }
                         }));
  const Status admit_status =
      ReserveChannelSlot(config.remote_engine, client_lock, client_ptr, slot_reserved, transfer_use);
  if (admit_status == ALREADY_CONNECTED) {
    HIXL_DISMISS_GUARD(slot_guard);
    HIXL_DISMISS_GUARD(unlock_guard);
    return ALREADY_CONNECTED;
  }
  HIXL_CHK_STATUS_RET(admit_status, "Failed to make room in the channel pool, remote_engine:%s",
                      config.remote_engine.c_str());

  ClientPtr new_client = nullptr;
  HIXL_CHK_STATUS_RET(CreateClient(config, new_client), "Failed to create HixlClient, remote_engine:%s",
                      config.remote_engine.c_str());
  HIXL_CHECK_NOTNULL(new_client, "Created client is null, remote_engine:%s", config.remote_engine.c_str());

  HIXL_DISMISSABLE_GUARD(fail_guard, ([new_client]() { (void)new_client->Finalize(); }));
  HIXL_CHK_STATUS_RET(new_client->RegisterMem(mem_info_list), "Failed to register memory, remote_engine:%s",
                      config.remote_engine.c_str());
  HIXL_CHK_STATUS_RET(new_client->Connect(timeout_in_millis),
                      "Failed to connect client, remote_engine:%s, timeout:%d ms", config.remote_engine.c_str(),
                      timeout_in_millis);
  HIXL_CHK_STATUS_RET(PublishNewClient(config.remote_engine, new_client, slot_reserved, transfer_use),
                      "Failed to publish new client, remote_engine:%s", config.remote_engine.c_str());
  HIXL_DISMISS_GUARD(fail_guard);
  client_ptr = new_client;
  HIXL_DISMISS_GUARD(slot_guard);
  HIXL_DISMISS_GUARD(unlock_guard);
  return SUCCESS;
}

Status ClientManager::GetOrCreateClient(const ClientConfig &config, const std::vector<MemHandleInfo> &mem_info_list,
                                        int32_t timeout_in_millis, ClientPtr &client_ptr, bool *transfer_use) {
  ClientLock client_lock;
  return GetOrCreateClientLocked(config, mem_info_list, timeout_in_millis, client_lock, client_ptr, transfer_use);
}

ClientPtr ClientManager::GetClient(const std::string &remote_engine) {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  const auto it = clients_.find(remote_engine);
  if (it != clients_.cend()) {
    TouchClient(it->second);
    return it->second;
  }
  return nullptr;
}

ClientPtr ClientManager::GetClientForUse(const std::string &remote_engine, bool &transfer_use) {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  const auto it = clients_.find(remote_engine);
  if (it == clients_.cend()) {
    return nullptr;
  }
  ClaimTransferUse(it->second, transfer_use);
  TouchClient(it->second);
  return it->second;
}

ClientPtr ClientManager::GetClientByReq(const TransferReq &req) {
  {
    std::shared_lock<std::shared_mutex> lock(req_index_mutex_);
    const auto it = req_to_client_.find(req);
    if (it == req_to_client_.end()) {
      return nullptr;
    }
    ClientPtr client = it->second.client.lock();
    if (client != nullptr) {
      return client;
    }
  }
  std::unique_lock<std::shared_mutex> lock(req_index_mutex_);
  const auto it = req_to_client_.find(req);
  if (it != req_to_client_.end() && it->second.client.expired()) {
    ordered_reqs_.erase(it->second.order_it);
    req_to_client_.erase(it);
  }
  return nullptr;
}

void ClientManager::EraseTransferReqLocked(const TransferReq &req) {
  auto it = req_to_client_.find(req);
  if (it == req_to_client_.end()) {
    return;
  }
  ordered_reqs_.erase(it->second.order_it);
  req_to_client_.erase(it);
}

void ClientManager::RegisterTransferReq(const TransferReq &req, const ClientPtr &client, const void *user_data) {
  if (req == nullptr || client == nullptr) {
    return;
  }
  std::unique_lock<std::shared_mutex> lock(req_index_mutex_);
  EraseTransferReqLocked(req);
  ordered_reqs_.push_back(req);
  req_to_client_[req] = ReqOwner{client, user_data, std::prev(ordered_reqs_.end())};
}

void ClientManager::EraseTransferReq(const TransferReq &req) {
  std::unique_lock<std::shared_mutex> lock(req_index_mutex_);
  EraseTransferReqLocked(req);
}

std::vector<TransferReqInfo> ClientManager::GetOrderedReqs(size_t max_count) {
  std::vector<TransferReqInfo> reqs;
  std::vector<TransferReq> expired_reqs;
  {
    std::shared_lock<std::shared_mutex> lock(req_index_mutex_);
    for (const TransferReq req : ordered_reqs_) {
      const auto owner_it = req_to_client_.find(req);
      if (owner_it == req_to_client_.end()) {
        continue;
      }
      ClientPtr client = owner_it->second.client.lock();
      if (client == nullptr) {
        expired_reqs.push_back(req);
        continue;
      }
      reqs.emplace_back(TransferReqInfo{req, std::move(client), owner_it->second.user_data});
      if (max_count > 0U && reqs.size() >= max_count) {
        break;
      }
    }
  }
  if (!expired_reqs.empty()) {
    std::unique_lock<std::shared_mutex> lock(req_index_mutex_);
    for (const TransferReq req : expired_reqs) {
      const auto it = req_to_client_.find(req);
      if (it != req_to_client_.end() && it->second.client.expired()) {
        ordered_reqs_.erase(it->second.order_it);
        req_to_client_.erase(it);
      }
    }
  }
  return reqs;
}

void ClientManager::EraseReqIndexByClient(const ClientPtr &client) {
  std::unique_lock<std::shared_mutex> lock(req_index_mutex_);
  for (auto it = req_to_client_.begin(); it != req_to_client_.end();) {
    ClientPtr owner = it->second.client.lock();
    if (owner == nullptr || owner == client) {
      ordered_reqs_.erase(it->second.order_it);
      it = req_to_client_.erase(it);
    } else {
      ++it;
    }
  }
}

Status ClientManager::DestroyClientIfMatchLocked(const std::string &remote_engine, const ClientPtr &expected_client,
                                                 bool *destroyed) {
  if (destroyed != nullptr) {
    *destroyed = false;
  }
  if (expected_client == nullptr) {
    return SUCCESS;
  }
  {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const auto it = clients_.find(remote_engine);
    if (it == clients_.end() || it->second != expected_client) {
      return SUCCESS;
    }
    clients_.erase(it);
    HIXL_LOGI("Erase matched client end, remote_engine=%s", remote_engine.c_str());
  }
  EraseReqIndexByClient(expected_client);
  const Status ret = expected_client->Finalize();
  if (destroyed != nullptr) {
    *destroyed = true;
  }
  if (ret != SUCCESS) {
    HIXL_LOGE(ret, "Destroy matched client finalize failed, remote_engine=%s, client=%p", remote_engine.c_str(),
              expected_client.get());
  } else {
    HIXL_LOGI("Destroy matched client end, remote_engine=%s, client=%p", remote_engine.c_str(), expected_client.get());
  }
  return ret;
}

Status ClientManager::DestroyClientIfMatch(const std::string &remote_engine, const ClientPtr &expected_client,
                                           bool *destroyed) {
  if (destroyed != nullptr) {
    *destroyed = false;
  }
  if (expected_client == nullptr) {
    return SUCCESS;
  }
  ClientLock client_lock;
  client_lock.owner = GetClientMutex(remote_engine);
  client_lock.guard = std::unique_lock<std::mutex>(*client_lock.owner);
  return DestroyClientIfMatchLocked(remote_engine, expected_client, destroyed);
}

Status ClientManager::DestroyClient(const std::string &remote_engine) {
  auto ret = NOT_CONNECTED;
  ClientPtr client = nullptr;
  ClientLock client_lock;
  client_lock.owner = GetClientMutex(remote_engine);
  client_lock.guard = std::unique_lock<std::mutex>(*client_lock.owner);
  {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const auto it = clients_.find(remote_engine);
    if (it != clients_.end()) {
      client = it->second;
      clients_.erase(it);
      HIXL_LOGI("Erase client end, remote_engine=%s", remote_engine.c_str());
    }
  }

  if (client != nullptr) {
    EraseReqIndexByClient(client);
    ret = client->Finalize();
    HIXL_LOGI("Destroy client end, remote_engine=%s", remote_engine.c_str());
  }
  return ret;
}

std::shared_ptr<std::mutex> ClientManager::GetClientMutex(const std::string &remote_engine) {
  std::lock_guard<std::mutex> lock(client_mutexes_mutex_);
  for (auto it = client_mutexes_.begin(); it != client_mutexes_.end();) {
    if (it->second.expired()) {
      it = client_mutexes_.erase(it);
    } else {
      ++it;
    }
  }
  auto &cached_mutex = client_mutexes_[remote_engine];
  auto client_mutex = cached_mutex.lock();
  if (client_mutex == nullptr) {
    client_mutex = std::make_shared<std::mutex>();
    cached_mutex = client_mutex;
  }
  return client_mutex;
}

bool ClientManager::IsEmpty() const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return clients_.empty();
}

Status ClientManager::RegisterMem(const MemHandleInfo &mem_info) {
  std::map<std::string, ClientPtr> clients_copy;
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    clients_copy = clients_;
  }
  std::vector<std::pair<std::string, ClientPtr>> attempted;
  for (const auto &[name, client] : clients_copy) {
    attempted.emplace_back(name, client);
    const Status ret = client->RegisterMem({mem_info});
    if (ret != SUCCESS) {
      // 整体回退：撤销本轮已尝试链路上的登记（含失败者，best-effort），注册可整体重试。
      for (const auto &[undo_name, undo_client] : attempted) {
        HIXL_CHK_STATUS(undo_client->DeregisterMem(mem_info.mem_handle),
                        "Failed to roll back registered memory, remote_engine:%s, mem_handle:%p", undo_name.c_str(),
                        mem_info.mem_handle);
      }
      HIXL_LOGE(ret,
                "Failed to push registered memory to client, rolled back %zu clients, remote_engine:%s, "
                "mem_handle:%p",
                attempted.size(), name.c_str(), mem_info.mem_handle);
      return ret;
    }
  }
  return SUCCESS;
}

Status ClientManager::DeregisterMem(MemHandle mem_handle) {
  std::map<std::string, ClientPtr> clients_copy;
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    clients_copy = clients_;
  }
  HIXL_LOGI("[ClientManager] deregister mem for %zu clients, mem_handle:%p", clients_copy.size(), mem_handle);
  for (const auto &[name, client] : clients_copy) {
    HIXL_CHK_STATUS_RET(client->DeregisterMem(mem_handle),
                        "Failed to deregister memory for client, remote_engine:%s, mem_handle:%p", name.c_str(),
                        mem_handle);
  }
  return SUCCESS;
}

Status ClientManager::ImportRemoteMD(const ClientConfig &config, const EngineMd &md,
                                     const std::vector<MemHandleInfo> &mem_info_list) {
  ClientLock client_lock;
  ClientPtr client;
  const Status ret =
      GetOrCreateClientLocked(config, mem_info_list, static_cast<int32_t>(config.timeout_ms), client_lock, client);
  HIXL_CHK_BOOL_RET_STATUS(ret == SUCCESS || ret == ALREADY_CONNECTED, ret,
                           "Failed to get or create link, remote_engine:%s", config.remote_engine.c_str());
  // client_lock is held continuously from GetOrCreateClientLocked through ImportRemoteMD and eviction;
  // still check finalized_ in case ClientManager::Finalize() ran concurrently without ClientLock.
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    HIXL_CHK_BOOL_RET_STATUS(!finalized_, FAILED, "ClientManager has been finalized, remote_engine:%s",
                             config.remote_engine.c_str());
    const auto it = clients_.find(config.remote_engine);
    HIXL_CHK_BOOL_RET_STATUS(it != clients_.end() && it->second == client, NOT_CONNECTED,
                             "Client was concurrently removed before metadata (md) import, remote_engine:%s",
                             config.remote_engine.c_str());
  }
  // A link created here connected for this md and synced the peer's memories as it did.
  const Status import_ret = client->ImportRemoteMD(config.timeout_ms, md, ret == SUCCESS);
  if (import_ret != SUCCESS && !client->IsConnected()) {
    HIXL_LOGW("Evicting disconnected client after failed metadata (md) rebuild, remote_engine:%s, ret:%u",
              config.remote_engine.c_str(), static_cast<uint32_t>(import_ret));
    const Status destroy_ret = DestroyClientIfMatchLocked(config.remote_engine, client, nullptr);
    if (destroy_ret != SUCCESS) {
      HIXL_LOGW("Failed to finalize evicted client after metadata (md) rebuild failure, remote_engine:%s, ret:%u",
                config.remote_engine.c_str(), static_cast<uint32_t>(destroy_ret));
    }
  }
  return import_ret;
}

void ClientManager::SendHeartbeat() {
  std::map<std::string, ClientPtr> clients_copy;
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    clients_copy = clients_;
  }
  for (const auto &[name, client] : clients_copy) {
    // 忙碌链路留给心跳下一轮：与链路池淘汰“占用中的链路留在池里”一致，避免剪断在途传输/重建。
    if (client->IsBusy()) {
      continue;
    }
    Status ret = client->CheckAlive();
    if (ret != SUCCESS) {
      HIXL_LOGW("CheckAlive failed for remote_engine:%s, ret:%u", name.c_str(), static_cast<uint32_t>(ret));
      const Status destroy_ret = DestroyClientIfMatch(name, client);
      if (destroy_ret != SUCCESS) {
        HIXL_LOGW("Failed to finalize dead client after heartbeat failure, remote_engine:%s, ret:%u", name.c_str(),
                  static_cast<uint32_t>(destroy_ret));
      }
    }
  }
}

void ClientManager::RecoverClients() {
  // The recovery thread is created here, not by the engine, so it does not inherit the engine context.
  const Status ctx_ret = recovery_ctx_.SetCurrentContext();
  if (ctx_ret != SUCCESS) {
    HIXL_LOGE(ctx_ret, "[ClientManager] set acl context on the recovery thread failed");
    return;
  }
  std::map<std::string, ClientPtr> clients_copy;
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    clients_copy = clients_;
  }
  for (const auto &entry : clients_copy) {
    // Recover() try_locks the client itself, so a transfer in progress is skipped without waiting. An unpolled
    // asynchronous request must not count as busy here: it does not touch DOWN routes, and a link that always
    // carries async transfers would otherwise never get its routes back.
    (void)entry.second->Recover();
  }
}

Status ClientManager::Finalize() {
  health_monitor_.Stop();
  std::map<std::string, ClientPtr> clients;
  {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    finalized_ = true;
    clients = std::move(clients_);
    clients_.clear();
  }

  Status ret = SUCCESS;
  for (auto &it : clients) {
    EraseReqIndexByClient(it.second);
    Status client_ret = it.second->Finalize();
    if (client_ret != SUCCESS) {
      HIXL_LOGE(client_ret, "Failed to finalize client, remote_engine:%s", it.first.c_str());
      if (ret == SUCCESS) {
        ret = client_ret;
      }
    }
  }
  {
    std::unique_lock<std::shared_mutex> req_lock(req_index_mutex_);
    ordered_reqs_.clear();
    req_to_client_.clear();
  }
  {
    std::lock_guard<std::mutex> client_mutexes_lock(client_mutexes_mutex_);
    client_mutexes_.clear();
  }
  return ret;
}
}  // namespace hixl
