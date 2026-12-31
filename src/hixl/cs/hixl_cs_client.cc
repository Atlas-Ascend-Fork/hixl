/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "cs/hixl_cs_client.h"
#include <set>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <securec.h>
#include "acl/acl.h"
#include "nlohmann/json.hpp"
#include "hixl/hixl_types.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/llm_utils.h"
#include "common/scope_guard.h"
#include "common/tls/tls_manager.h"
#include "common/ctrl_msg_plugin.h"
#include "cs/channel/channel_factory.h"
#include "cs/message/conn_msg_handler.h"
#include "cs/message/mem_msg_handler.h"
#include "cs/resource/transfer_pool.h"

namespace hixl {
namespace {
constexpr uint32_t kDefaultTransferPoolSize = 128U;
constexpr uint32_t kMinRdmaRetryCnt = 1U;
constexpr uint32_t kMaxRdmaRetryCnt = 7U;

Status ParseEnvUint32(const char *name, uint32_t &out, bool &present) {
  present = false;
  const char *value = std::getenv(name);
  if (value == nullptr || *value == '\0') {
    return SUCCESS;
  }
  present = true;
  char *end = nullptr;
  errno = 0;
  unsigned long parsed = std::strtoul(value, &end, 10);
  if (errno != 0 || end == value || *end != '\0' || parsed > std::numeric_limits<uint32_t>::max()) {
    HIXL_LOGE(PARAM_INVALID, "[HixlClient] %s is invalid, value=%s, must be a decimal integer in [0, %u]", name, value,
              std::numeric_limits<uint32_t>::max());
    return PARAM_INVALID;
  }
  out = static_cast<uint32_t>(parsed);
  return SUCCESS;
}

void FreeExportDesc(std::vector<hixl::HixlMemDesc> &desc_list) {
  for (auto &d : desc_list) {
    if (d.export_desc != nullptr && d.export_len > 0U) {
      std::free(d.export_desc);
      d.export_desc = nullptr;
      d.export_len = 0U;
    }
  }
  desc_list.clear();
}

hixl::Status ValidateExportDescList(const std::vector<hixl::HixlMemDesc> &desc_list) {
  for (const auto &d : desc_list) {
    if (d.export_desc == nullptr || d.export_len == 0U) {
      HIXL_LOGE(hixl::PARAM_INVALID,
                "[HixlClient] ValidateExportDescList failed! Invalid export_desc at "
                "ptr=%p, len=%u, total_count=%zu",
                d.export_desc, d.export_len, desc_list.size());
      return hixl::PARAM_INVALID;
    }
  }
  return hixl::SUCCESS;
}

hixl::Status AppendTagStorage(std::vector<std::vector<char>> &storage, const std::string &tag) {
  std::vector<char> buf(tag.size() + 1U, '\0');
  if (!tag.empty()) {
    errno_t rc = memcpy_s(buf.data(), buf.size(), tag.data(), tag.size());
    HIXL_CHK_BOOL_RET_STATUS(
        rc == EOK, hixl::FAILED,
        "[HixlClient] Call api:memcpy_s failed, ret:%d, tag:%s, src_size:%zu bytes, dst_size:%zu bytes",
        static_cast<int32_t>(rc), tag.c_str(), tag.size(), buf.size());
  }
  storage.emplace_back(std::move(buf));
  HIXL_LOGD("[HixlClient] AppendTagStorage success. tag: '%s', current_storage_size: %zu", tag.c_str(), storage.size());
  return hixl::SUCCESS;
}

void BuildTagPtrs(std::vector<std::vector<char>> &storage, std::vector<char *> &ptrs) {
  ptrs.clear();
  ptrs.reserve(storage.size());
  for (auto &s : storage) {
    ptrs.emplace_back(s.empty() ? nullptr : s.data());
  }
}

void CloseImportedBufs(Endpoint &endpoint, const std::vector<hixl::HixlMemDesc> &bufs) {
  if (endpoint.GetHandle() == nullptr) {
    return;
  }
  for (const auto &b : bufs) {
    if (!b.is_imported) {
      continue;
    }
    const hixl::Status ret = endpoint.UnimportMem(b.export_desc, b.export_len);
    if (ret != hixl::SUCCESS) {
      HIXL_REPORT_ERR_MSG("E19999", "Call api:MemUnimport failed, ret:%u, addr:%p, size:%" PRIu64 " bytes",
                          static_cast<uint32_t>(ret), b.mem.addr, b.mem.size);
      HIXL_LOGW("[HixlClient] Call api:MemUnimport failed, ret:%u, addr:%p, size:%" PRIu64 " bytes",
                static_cast<uint32_t>(ret), b.mem.addr, b.mem.size);
    }
  }
}

void UnrecordAddrs(hixl::HixlMemStore &store, std::vector<void *> &addrs) {
  for (auto *addr : addrs) {
    if (addr == nullptr) {
      continue;
    }
    const hixl::Status ret = store.UnrecordMemory(true, addr);
    if (ret != hixl::SUCCESS) {
      HIXL_LOGW("[HixlClient] UnrecordMemory failed. addr=%p ret=%u", addr, static_cast<uint32_t>(ret));
    }
  }
  addrs.clear();
}

hixl::Status ImportOneDesc(hixl::ImportCtx &ctx, uint32_t idx, hixl::HixlMemDesc &desc) {
  CommMem buf{};
  hixl::Status ret = ctx.ep->ImportMem(desc.export_desc, desc.export_len, buf);
  const char *safe_tag = desc.tag.empty() ? "<empty>" : desc.tag.c_str();
  if (ret != hixl::SUCCESS) {
    HIXL_LOGE(ret, "[HixlClient] MemImport failed, idx=%u, tag=%s", idx, safe_tag);
    return ret;
  }
  ctx.imported.emplace_back(buf);
  desc.is_imported = true;
  CommMem mem{};
  mem.type = desc.mem.type;
  mem.addr = desc.mem.addr;
  mem.size = desc.mem.size;
  bool is_host_mem = desc.mem.type == COMM_MEM_TYPE_HOST;
  HIXL_LOGD("[HixlClient] ImportOneDesc desc.tag=%s mem.addr=%p", safe_tag, mem.addr);
  ctx.mems.emplace_back(mem);
  if (!desc.tag.empty()) {
    ctx.tag_mem_map[desc.tag] = mem;
  }
  HIXL_LOGD("[HixlClient] Imported mem[%u]: tag='%s', addr=%p, size=%" PRIu64 " bytes", idx, safe_tag, mem.addr,
            static_cast<uint64_t>(mem.size));
  ret = ctx.store->RecordMemory(true, mem.addr, static_cast<size_t>(mem.size), is_host_mem, desc.registered_dev_mem);
  if (ret == hixl::SUCCESS) {
    ctx.recorded_addrs.emplace_back(mem.addr);
  } else {
    HIXL_LOGE(ret,
              "[HixlClient] RecordMemory(server) failed! This memory may have been registered. idx=%u, tag=%s, "
              "addr=%p, size=%" PRIu64 " bytes",
              idx, safe_tag, mem.addr, static_cast<uint64_t>(mem.size));
    return ret;
  }
  return AppendTagStorage(ctx.tag_storage, desc.tag);
}

hixl::Status ImportAllDescs(hixl::ImportCtx &ctx, std::vector<hixl::HixlMemDesc> &desc_list) {
  for (uint32_t i = 0; i < ctx.num; ++i) {
    hixl::Status ret = ImportOneDesc(ctx, i, desc_list[i]);
    if (ret != hixl::SUCCESS) {
      return ret;
    }
  }
  return hixl::SUCCESS;
}

bool IsDeviceEndpoint(const EndpointDesc &ep) {
  return (ep.loc.locType == ENDPOINT_LOC_TYPE_DEVICE);
}

}  // namespace

HixlCSClient::HixlCSClient() : mem_store_() {}

HixlCSClient::~HixlCSClient() {
  (void)Destroy();
}

Status HixlCSClient::InitBaseClient(const HixlClientDesc *client_desc) {
  connection_ = MakeShared<CtrlMsgPlugin>();
  HIXL_CHECK_NOTNULL(connection_);
  HIXL_CHK_STATUS_RET(connection_->Initialize(), "Failed to initialize control connection");
  server_ip_ = client_desc->server_ip;
  server_port_ = client_desc->server_port;
  const EndpointDesc &local_ep = local_endpoint_->GetEndpoint();
  tc_ = client_desc->tc;
  sl_ = client_desc->sl;
  remote_endpoint_ = *(client_desc->remote_endpoint);
  HIXL_LOGD("[HixlClient] CtrlMsgPlugin initialized");
  auto ctx_guard = GetContextGuard();
  (void)ctx_guard;
  HIXL_CHK_STATUS_RET(local_endpoint_->Initialize(),
                      "[HixlClient] Failed to initialize src endpoint. "
                      "Check Config: [Loc:%d, protocol:%s, AddrVal:0x%x]",
                      local_ep.loc.locType, ProtocolToString(local_ep.protocol).c_str(), local_ep.commAddr.id);
  HIXL_LOGI("[HixlClient] local_endpoint initialized. ep_handle=%p", local_endpoint_->GetHandle());
  return SUCCESS;
}

Status HixlCSClient::InitDeviceResource(const EndpointDesc &ep) {
  if (!IsDeviceEndpoint(ep)) {
    device_id_ = -1;
    return SUCCESS;
  }
  HIXL_CHK_ACL_RET(aclrtGetDevice(&device_id_), "[HixlClient] aclrtGetDevice failed");
  HIXL_LOGI("[HixlClient] device_id=%d", device_id_);
  // 创建context会切换当前context，因此需要在析构时恢复原用户context
  hixl::TemporaryRtContext with_context(nullptr);
  auto *pool = TransferPool::GetInstance(device_id_);
  HIXL_CHECK_NOTNULL(pool);
  // The kernel argument arena is shared through the TransferPool. The CS server usually registers it ahead of
  // its clients; passing the config here registers it when nobody did.
  HIXL_CHK_STATUS_RET(
      pool->Initialize(global_config_.MaxActiveChannels().value_or(kDefaultTransferPoolSize), &global_config_),
      "[HixlClient] TransferPool Initialize failed. devId=%d", device_id_);
  return SUCCESS;
}

Status HixlCSClient::ParseGlobalConfig(const HixlClientDesc *client_desc, const HixlClientConfig *config) {
  HIXL_CHECK_NOTNULL(client_desc->server_ip);
  HIXL_CHECK_NOTNULL(client_desc->local_endpoint);
  HIXL_CHECK_NOTNULL(client_desc->remote_endpoint);
  HIXL_CHECK_NOTNULL(config);
  global_config_ = GlobalConfig{};
  const bool is_host_roce = IsHostRoce(*client_desc->local_endpoint);
  HIXL_CHK_STATUS_RET(GlobalConfig::Parse(config->global_resource_config, global_config_,
                                          GlobalConfig::ParseTarget::kClient, !is_host_roce),
                      "[HixlClient] Failed to parse global_resource_config");
  return SUCCESS;
}

Status HixlCSClient::CreateLocalEndpoint(const HixlClientDesc *client_desc) {
  const bool is_host_roce = IsHostRoce(*client_desc->local_endpoint);
  auto endpoint = Endpoint::Create(*(client_desc->local_endpoint), *(client_desc->remote_endpoint), global_config_);
  HIXL_CHECK_NOTNULL(endpoint);
  HIXL_CHK_STATUS_RET(endpoint->ValidatePeerEndpoint(*(client_desc->remote_endpoint)),
                      "[HixlClient] Incompatible remote endpoint, local=[%s], remote=[%s]",
                      EndpointToString(*(client_desc->local_endpoint)).c_str(),
                      EndpointToString(*(client_desc->remote_endpoint)).c_str());
  const bool endpoint_configurable = endpoint->Capabilities().supports_configurable_transfer;
  HIXL_CHK_BOOL_RET_STATUS(
      endpoint_configurable || !global_config_.HasMaxTransferCountPerBatch() || IsHcommConfigurableTransferSupported(),
      PARAM_INVALID,
      "[HixlClient] Configurable transfer requires Hcomm >= 9.2.0, endpoint_configurable:%d, "
      "max_transfer_count_per_batch_configured:%d",
      static_cast<int32_t>(endpoint_configurable), static_cast<int32_t>(global_config_.HasMaxTransferCountPerBatch()));
  configurable_transfer_supported_ =
      endpoint_configurable || global_config_.HasMaxTransferCountPerBatch() || IsHcommConfigurableTransferSupported();
  if (configurable_transfer_supported_ && is_host_roce) {
    global_config_.SetDefaultMaxTransferCountPerBatch(kDefaultHostRoceMaxTransferCountPerBatch);
  }
  local_endpoint_ = std::move(endpoint);
  return SUCCESS;
}

Status HixlCSClient::Create(const HixlClientDesc *client_desc, const HixlClientConfig *config) {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHK_BOOL_RET_STATUS(!tls_initialized_, FAILED, "[HixlClient] TLS is already initialized");
  HIXL_CHK_STATUS_RET(ParseGlobalConfig(client_desc, config), "[HixlClient] Invalid client configuration");
  const Status tls_ret = TlsManager::GetInstance().InitializeOrRetain(global_config_.TlsCfg());
  global_config_.WipeTlsKey();
  HIXL_CHK_STATUS_RET(tls_ret, "[HixlClient] Failed to initialize TLS from global_resource_config");
  HIXL_DISMISSABLE_GUARD(tls_guard, ([this]() {
                           CloseSocket();
                           TlsManager::GetInstance().Finalize();
                         }));
  HIXL_CHK_STATUS_RET(CreateLocalEndpoint(client_desc), "[HixlClient] Invalid client endpoint");
  HIXL_DISMISSABLE_GUARD(uninit_endpoint_guard, ([this]() { local_endpoint_.reset(); }));
  LogCreateBegin(client_desc);
  HIXL_CHK_STATUS_RET(InitDeviceResource(*(client_desc->local_endpoint)), "[HixlClient] InitDeviceResource failed");
  HIXL_DISMISSABLE_GUARD(pool_rollback, ([this]() { RollbackDeviceResourcesOnCreateFailure(); }));
  HIXL_CHK_STATUS_RET(InitBaseClient(client_desc), "[HixlClient] InitBaseClient failed");
  HIXL_DISMISS_GUARD(uninit_endpoint_guard);
  const Status retry_cfg_ret = InitRdmaRetryConfig();
  if (retry_cfg_ret != SUCCESS) {
    HIXL_LOGE(retry_cfg_ret, "[HixlClient] InitRdmaRetryConfig failed");
    FinalizeEndpointAfterCreateFailure();
    return retry_cfg_ret;
  }
  client_channel_ = ChannelFactory::Create(*local_endpoint_);
  if (client_channel_ == nullptr) {
    HIXL_LOGE(PARAM_INVALID, "[HixlClient] Create channel failed, unsupported local endpoint protocol=%d",
              static_cast<int32_t>(local_endpoint_->GetEndpoint().protocol));
    FinalizeEndpointAfterCreateFailure();
    return PARAM_INVALID;
  }
  ChannelContext channel_ctx{};
  BuildChannelContext(channel_ctx);
  const Status channel_init_ret = client_channel_->Initialize(channel_ctx);
  if (channel_init_ret != SUCCESS) {
    (void)client_channel_->Destroy();
    client_channel_.reset();
    HIXL_LOGE(channel_init_ret, "[HixlClient] channel Initialize failed");
    FinalizeEndpointAfterCreateFailure();
    return channel_init_ret;
  }
  HIXL_DISMISS_GUARD(pool_rollback);
  HIXL_DISMISS_GUARD(tls_guard);
  tls_initialized_ = true;
  HIXL_EVENT("[HixlClient] Create success. server=%s:%u, channel_handle=%" PRIu64, server_ip_.c_str(), server_port_,
             client_channel_->GetHandle());
  return SUCCESS;
}

// 注册client的endpoint的内存信息到内存注册表中。
// mem是一个结构体，其中记录了内存类型、地址和大小。
Status HixlCSClient::RegMem(const char *mem_tag, const CommMem *mem, MemHandle *mem_handle) {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHECK_NOTNULL(client_channel_);
  auto ctx_guard = GetContextGuard();
  (void)ctx_guard;
  return client_channel_->RegMem(mem_tag, mem, mem_handle);
}

Status HixlCSClient::BatchPutSync(const HixlOneSideOpDesc *desc_list, uint32_t list_num, uint32_t timeout_ms) {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHECK_NOTNULL(client_channel_);
  const Status ret = client_channel_->BatchPutSync(desc_list, list_num, timeout_ms);
  if (IsCallerTransferResult(ret)) {
    return ret;  // A full pool or an unsupported direction is returned to the caller.
  }
  HIXL_CHK_STATUS_RET(ret, "[HixlClient] BatchPutSync failed, list_num=%u, local=[%s], remote=[%s]", list_num,
                      EndpointToString(local_endpoint_->GetEndpoint()).c_str(),
                      EndpointToString(remote_endpoint_).c_str());
  HIXL_LOGD("[HixlClient] BatchPutSync success, list_num=%u", list_num);
  return SUCCESS;
}

Status HixlCSClient::BatchGetSync(const HixlOneSideOpDesc *desc_list, uint32_t list_num, uint32_t timeout_ms) {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHECK_NOTNULL(client_channel_);
  const Status ret = client_channel_->BatchGetSync(desc_list, list_num, timeout_ms);
  if (IsCallerTransferResult(ret)) {
    return ret;  // A full pool or an unsupported direction is returned to the caller.
  }
  HIXL_CHK_STATUS_RET(ret, "[HixlClient] BatchGetSync failed, list_num=%u, local=[%s], remote=[%s]", list_num,
                      EndpointToString(local_endpoint_->GetEndpoint()).c_str(),
                      EndpointToString(remote_endpoint_).c_str());
  HIXL_LOGD("[HixlClient] BatchGetSync success, list_num=%u", list_num);
  return SUCCESS;
}

Status HixlCSClient::BatchPutAsync(const HixlOneSideOpDesc *desc_list, uint32_t list_num, void **query_handle) {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHECK_NOTNULL(client_channel_);
  const Status ret = client_channel_->BatchPutAsync(desc_list, list_num, query_handle);
  if (IsCallerTransferResult(ret)) {
    return ret;  // A full pool or an unsupported direction is returned to the caller.
  }
  HIXL_CHK_STATUS_RET(ret, "[HixlClient] BatchPutAsync failed, list_num=%u, local=[%s], remote=[%s]", list_num,
                      EndpointToString(local_endpoint_->GetEndpoint()).c_str(),
                      EndpointToString(remote_endpoint_).c_str());
  HIXL_LOGD("[HixlClient] BatchPutAsync success, list_num=%u", list_num);
  return SUCCESS;
}

Status HixlCSClient::BatchGetAsync(const HixlOneSideOpDesc *desc_list, uint32_t list_num, void **query_handle) {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHECK_NOTNULL(client_channel_);
  const Status ret = client_channel_->BatchGetAsync(desc_list, list_num, query_handle);
  if (IsCallerTransferResult(ret)) {
    return ret;  // A full pool or an unsupported direction is returned to the caller.
  }
  HIXL_CHK_STATUS_RET(ret, "[HixlClient] BatchGetAsync failed, list_num=%u, local=[%s], remote=[%s]", list_num,
                      EndpointToString(local_endpoint_->GetEndpoint()).c_str(),
                      EndpointToString(remote_endpoint_).c_str());
  HIXL_LOGD("[HixlClient] BatchGetAsync success, list_num=%u", list_num);
  return SUCCESS;
}

// 通过已经建立好的channel，检查批量读写的状态。
Status HixlCSClient::QueryCompleteStatus(void *query_handle, HixlCompleteStatus *status) {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHECK_NOTNULL(client_channel_);
  // The query only reads host-visible completion flags, so it does not switch context. Polling a batch of
  // transfers therefore costs no runtime call at all; the runtime calls a completion needs (freeing a temporary
  // buffer or a host flag, aborting the slot stream) switch to the slot context on their own.
  return client_channel_->QueryCompleteStatus(query_handle, status);
}

Status HixlCSClient::UnregMem(MemHandle mem_handle) {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHECK_NOTNULL(mem_handle);
  HIXL_CHECK_NOTNULL(client_channel_);
  auto ctx_guard = GetContextGuard();
  (void)ctx_guard;
  return client_channel_->UnregMem(mem_handle);
}

std::unique_ptr<hixl::TemporaryRtContext> HixlCSClient::GetContextGuard() const {
  if (device_id_ >= 0) {
    auto *pool = TransferPool::GetInstance(device_id_);
    if (pool == nullptr) {
      return nullptr;
    }
    auto ctx = pool->GetContext();
    if (ctx != nullptr) {
      return MakeUnique<hixl::TemporaryRtContext>(ctx);
    }
  }
  return nullptr;  // 不切换 context
}

Status HixlCSClient::Connect(uint32_t timeout_ms) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto ctx_guard = GetContextGuard();
  (void)ctx_guard;
  HIXL_CHECK_NOTNULL(local_endpoint_);
  HIXL_CHK_BOOL_RET_STATUS(remote_endpoint_.protocol != COMM_PROTOCOL_RESERVED, PARAM_INVALID,
                           "[HixlClient] Connect called but remote_endpoint is not set in Create, protocol:%d",
                           static_cast<int32_t>(remote_endpoint_.protocol));
  if (is_connected_) {
    HIXL_LOGW("[HixlClient] Already connected. connection=%s, Target=%s:%u", connection_->Desc().c_str(),
              server_ip_.c_str(), server_port_);
    return ALREADY_CONNECTED;
  }
  if (connection_ == nullptr) {
    connection_ = MakeShared<CtrlMsgPlugin>();
    HIXL_CHECK_NOTNULL(connection_);
    HIXL_CHK_STATUS_RET(connection_->Initialize(), "Failed to initialize control connection");
  }
  HIXL_EVENT("[HixlClient] Connect start. Target=%s:%u, timeout=%u ms", server_ip_.c_str(), server_port_, timeout_ms);
  const Status sock_ret = connection_->Connect(server_ip_, server_port_, timeout_ms);
  if (sock_ret != SUCCESS) {
    // CtrlMsgPlugin::Connect 失败时内部已关闭 fd，此处仅清除残留句柄，避免误判为已连接
    connection_.reset();
    HIXL_CHK_STATUS_RET(sock_ret, "[HixlClient] Connect socket to %s:%u failed, timeout:%u ms", server_ip_.c_str(),
                        server_port_, timeout_ms);
  }
  HIXL_LOGI("[HixlClient] Socket connected (TCP ready). connection=%s", connection_->Desc().c_str());
  HIXL_DISMISSABLE_GUARD(close_socket, [this] { CloseSocket(); });
  HIXL_CHK_STATUS_RET(ExchangeEndpointAndCreateChannel(timeout_ms),
                      "[HixlClient] Exchange endpoint info failed. connection=%s, Target=%s:%u",
                      connection_->Desc().c_str(), server_ip_.c_str(), server_port_);
  HIXL_DISMISS_GUARD(close_socket);
  is_connected_ = true;
  HIXL_EVENT("[HixlClient] Connect success. target=%s:%u, connection=%s, remote_ep_handle=%" PRIu64 ", ch=%" PRIu64,
             server_ip_.c_str(), server_port_, connection_->Desc().c_str(), remote_endpoint_handle_,
             client_channel_->GetHandle());
  return SUCCESS;
}

void HixlCSClient::CloseSocket() {
  if (connection_ != nullptr) {
    HIXL_LOGI("[HixlClient] Closing socket. connection=%s", connection_->Desc().c_str());
    (void)connection_->Close();
    connection_.reset();
  }
}

void HixlCSClient::FinalizeEndpointAfterCreateFailure() {
  if (local_endpoint_ == nullptr) {
    return;
  }
  const Status ret = local_endpoint_->Finalize();
  if (ret != SUCCESS) {
    HIXL_LOGW("[HixlClient] Finalize endpoint after Create failure failed. ep_handle=%p, ret=%u",
              local_endpoint_->GetHandle(), static_cast<uint32_t>(ret));
  }
  local_endpoint_.reset();
}

void HixlCSClient::RollbackDeviceResourcesOnCreateFailure() {
  if (device_id_ < 0) {
    return;
  }
  auto ctx_guard = GetContextGuard();
  (void)ctx_guard;
  auto *pool = TransferPool::GetInstance(device_id_);
  if (pool != nullptr) {
    pool->Finalize();
  }
  device_id_ = -1;
}

void HixlCSClient::LogCreateBegin(const HixlClientDesc *client_desc) const {
  HIXL_EVENT(
      "[HixlClient] Create begin. Server=%s:%u. "
      "SrcEndpoint[Loc:%d, protocol:%s, commAddr.Type:%d, commAddr.id:0x%x], "
      "DstEndpoint[Loc:%d, protocol:%s, commAddr.Type:%d, commAddr.id:0x%x]",
      client_desc->server_ip, client_desc->server_port, client_desc->local_endpoint->loc.locType,
      ProtocolToString(client_desc->local_endpoint->protocol).c_str(), client_desc->local_endpoint->commAddr.type,
      client_desc->local_endpoint->commAddr.id, client_desc->remote_endpoint->loc.locType,
      ProtocolToString(client_desc->remote_endpoint->protocol).c_str(), client_desc->remote_endpoint->commAddr.type,
      client_desc->remote_endpoint->commAddr.id);
}

void HixlCSClient::BuildChannelContext(ChannelContext &channel_ctx) {
  channel_ctx.local_endpoint = local_endpoint_.get();
  channel_ctx.device_id = device_id_;
  channel_ctx.global_config = &global_config_;
  channel_ctx.mem_store = &mem_store_;
  channel_ctx.configurable_transfer_supported = configurable_transfer_supported_;
  // The arena is owned by the TransferPool, which this client keeps referenced until Destroy. A host-only client
  // has no TransferPool; its channels never launch device kernels, so they leave the pool unset.
  auto *pool = (device_id_ >= 0) ? TransferPool::GetInstance(device_id_) : nullptr;
  channel_ctx.args_pool = (pool != nullptr) ? pool->GetKernelArgsPool() : nullptr;
}

Status HixlCSClient::ExchangeEndpointAndCreateChannel(uint32_t timeout_ms) {
  const EndpointDesc &src_ep = local_endpoint_->GetEndpoint();
  HIXL_LOGD(
      "[HixlClient] MatchEndpoint then CreateChannel. connection: %s, timeout: %u ms, "
      "Src[protocol:%s, type:%d, id:%u], Dst[protocol:%s, type:%d, id:%u]",
      connection_->Desc().c_str(), timeout_ms, ProtocolToString(src_ep.protocol).c_str(),
      static_cast<int32_t>(src_ep.commAddr.type), src_ep.commAddr.id,
      ProtocolToString(remote_endpoint_.protocol).c_str(), static_cast<int32_t>(remote_endpoint_.commAddr.type),
      remote_endpoint_.commAddr.id);
  HIXL_CHK_STATUS_RET(ConnMsgHandler::SendMatchEndpointRequest(connection_, remote_endpoint_),
                      "[HixlClient] SendMatchEndpointRequest failed. connection=%s, timeout=%u ms",
                      connection_->Desc().c_str(), timeout_ms);
  uint32_t remote_listen_port = 0;
  uint64_t channel_index = 0UL;
  HIXL_CHK_STATUS_RET(ConnMsgHandler::RecvMatchEndpointResponse(connection_, remote_endpoint_handle_,
                                                                remote_listen_port, channel_index, timeout_ms),
                      "[HixlClient] RecvMatchEndpointResponse failed. connection=%s, timeout=%u ms",
                      connection_->Desc().c_str(), timeout_ms);
  local_endpoint_->SetPort(remote_listen_port);
  CommMem *prefetch_mems = nullptr;
  char **prefetch_tags = nullptr;
  uint32_t prefetch_num = 0U;
  HIXL_LOGI("[HixlClient] Connect: prefetch remote mem before CreateChannel");
  HIXL_CHK_STATUS_RET(GetRemoteMemImpl(timeout_ms, &prefetch_mems, &prefetch_tags, &prefetch_num),
                      "[HixlClient] Connect prefetch GetRemoteMem/Import failed. connection=%s, timeout=%u ms",
                      connection_->Desc().c_str(), timeout_ms);
  const uint8_t qos = global_config_.Qos().value_or(kQosUnset);
  ChannelDesc channel_desc{remote_endpoint_,
                           tc_,
                           sl_,
                           retry_cnt_,
                           retry_interval_,
                           ChannelType::kClient,
                           channel_index,
                           qos,
                           global_config_.MaxTransferCountPerBatch(),
                           configurable_transfer_supported_,
                           remote_endpoint_handle_};
  channel_desc.hixl_server_port = server_port_;
  HIXL_CHK_STATUS_RET(client_channel_->Connect(channel_desc, timeout_ms, connection_),
                      "[HixlClient] channel Connect failed. Dst[id:0x%x], timeout=%u ms", remote_endpoint_.commAddr.id,
                      timeout_ms);
  HIXL_LOGI("[HixlClient] Connect: remote endpoint handle = %" PRIu64, remote_endpoint_handle_);
  HIXL_LOGI("[HixlClient] Channel Ready. channel_handle=%" PRIu64, client_channel_->GetHandle());
  return SUCCESS;
}

Status HixlCSClient::InitRdmaRetryConfig() {
  retry_cnt_ = kRdmaRetryCntDefault;
  retry_interval_ = kRdmaRetryIntervalDefault;

  if (global_config_.RoceRetryCnt().has_value()) {
    retry_cnt_ = *global_config_.RoceRetryCnt();
    HIXL_LOGI("[HixlClient] use roce_config.retry_cnt=%u", retry_cnt_);
  } else {
    uint32_t env_retry_cnt = UINT32_MAX;
    bool has_env_retry_cnt = false;
    HIXL_CHK_STATUS_RET(ParseEnvUint32("HCCL_RDMA_RETRY_CNT", env_retry_cnt, has_env_retry_cnt),
                        "[HixlClient] Parse HCCL_RDMA_RETRY_CNT failed");
    if (has_env_retry_cnt) {
      HIXL_CHK_BOOL_RET_STATUS(env_retry_cnt >= kMinRdmaRetryCnt && env_retry_cnt <= kMaxRdmaRetryCnt, PARAM_INVALID,
                               "[HixlClient] HCCL_RDMA_RETRY_CNT=%u is invalid, valid range=[%u, %u]", env_retry_cnt,
                               kMinRdmaRetryCnt, kMaxRdmaRetryCnt);
      retry_cnt_ = env_retry_cnt;
      HIXL_LOGI("[HixlClient] use HCCL_RDMA_RETRY_CNT=%u", retry_cnt_);
    } else {
      HIXL_LOGI("[HixlClient] use default rdma retry cnt=%u", retry_cnt_);
    }
  }

  if (global_config_.RoceTimeout().has_value()) {
    retry_interval_ = *global_config_.RoceTimeout();
    HIXL_LOGI("[HixlClient] use roce_config.timeout=%u ms", retry_interval_);
  } else {
    uint32_t env_retry_interval = UINT32_MAX;
    bool has_env_retry_interval = false;
    HIXL_CHK_STATUS_RET(ParseEnvUint32("HCCL_RDMA_TIMEOUT", env_retry_interval, has_env_retry_interval),
                        "[HixlClient] Parse HCCL_RDMA_TIMEOUT failed");
    if (has_env_retry_interval) {
      const auto &caps = local_endpoint_->Capabilities();
      HIXL_CHK_BOOL_RET_STATUS(
          env_retry_interval >= caps.min_retry_interval && env_retry_interval <= caps.max_retry_interval, PARAM_INVALID,
          "[HixlClient] HCCL_RDMA_TIMEOUT=%u ms is invalid, valid range=[%u, %u] ms", env_retry_interval,
          caps.min_retry_interval, caps.max_retry_interval);
      retry_interval_ = env_retry_interval;
      HIXL_LOGI("[HixlClient] use HCCL_RDMA_TIMEOUT=%u ms", retry_interval_);
    } else {
      HIXL_LOGI("[HixlClient] use default rdma retry interval=%u ms", retry_interval_);
    }
  }
  return SUCCESS;
}

Status HixlCSClient::Disconnect() {
  std::lock_guard<std::mutex> lock(mutex_);
  auto ctx_guard = GetContextGuard();
  (void)ctx_guard;
  if (!is_connected_) {
    return SUCCESS;
  }
  // Tears down the transport handle only; the channel stays initialized so Connect can be retried.
  Status ret = SUCCESS;
  if (client_channel_ != nullptr) {
    ret = client_channel_->Disconnect();
  }
  // CtrlMsgPlugin cannot be reused after close; Connect recreates it.
  CloseSocket();
  is_connected_ = false;
  return ret;
}

Status HixlCSClient::GetRemoteMemImpl(uint32_t timeout_ms, CommMem **remote_mem_list, char ***mem_tag_list,
                                      uint32_t *list_num) {
  HIXL_CHECK_NOTNULL(local_endpoint_);
  HIXL_CHK_BOOL_RET_STATUS(connection_ != nullptr, FAILED,
                           "[HixlClient] Cannot get remote memory: control connection is missing");
  HIXL_CHK_STATUS_RET(MemMsgHandler::SendGetRemoteMemRequest(connection_, remote_endpoint_handle_, timeout_ms),
                      "[HixlClient] SendGetRemoteMemRequest failed. connection=%s, remote_ep_handle=%" PRIu64
                      ", timeout=%u ms",
                      connection_->Desc().c_str(), remote_endpoint_handle_, timeout_ms);
  std::vector<HixlMemDesc> mem_descs;
  HIXL_CHK_STATUS_RET(MemMsgHandler::RecvGetRemoteMemResponse(connection_, mem_descs, timeout_ms),
                      "[HixlClient] RecvGetRemoteMemResponse failed. connection=%s, timeout=%u ms",
                      connection_->Desc().c_str(), timeout_ms);
  HIXL_LOGD("[HixlClient] Recv remote mem descs success. Count=%zu", mem_descs.size());
  HIXL_CHK_STATUS_RET(ImportRemoteMem(mem_descs, remote_mem_list, mem_tag_list, list_num),
                      "[HixlClient] ImportRemoteMem failed. desc_count=%zu", mem_descs.size());
  return SUCCESS;
}

Status HixlCSClient::GetRemoteMem(CommMem **remote_mem_list, char ***mem_tag_list, uint32_t *list_num,
                                  uint32_t timeout_ms) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto ctx_guard = GetContextGuard();
  (void)ctx_guard;
  HIXL_EVENT("[HixlClient] GetRemoteMem begin. remote_ep_handle=%" PRIu64 ", timeout=%u ms", remote_endpoint_handle_,
             timeout_ms);
  HIXL_CHECK_NOTNULL(remote_mem_list);
  HIXL_CHECK_NOTNULL(mem_tag_list);
  HIXL_CHECK_NOTNULL(list_num);
  *remote_mem_list = nullptr;
  *mem_tag_list = nullptr;
  HIXL_CHECK_NOTNULL(local_endpoint_);
  HIXL_CHK_STATUS_RET(GetRemoteMemImpl(timeout_ms, remote_mem_list, mem_tag_list, list_num),
                      "[HixlClient] GetRemoteMemImpl failed");
  HIXL_EVENT("[HixlClient] GetRemoteMem success. connection=%s, remote_ep_handle=%" PRIu64 ", imported=%u",
             connection_->Desc().c_str(), remote_endpoint_handle_, *list_num);
  return SUCCESS;
}

// Imports one batch through the driver and undoes what it imported on failure. The caller records the result.
Status HixlCSClient::ImportBatchWithRollback(ImportCtx &ctx, std::vector<HixlMemDesc> &desc_list) {
  HIXL_CHK_STATUS_RET(ValidateExportDescList(desc_list), "[HixlClient] ValidateExportDescList failed");
  HIXL_CHECK_NOTNULL(local_endpoint_);
  EndpointHandle ep_handle = local_endpoint_->GetHandle();
  HIXL_CHECK_NOTNULL(ep_handle, "[HixlClient] ImportBatchWithRollback: endpoint handle is null");
  ctx.ep = local_endpoint_.get();
  ctx.ep_handle = ep_handle;
  ctx.store = &mem_store_;
  ctx.num = static_cast<uint32_t>(desc_list.size());
  ctx.imported.reserve(ctx.num);
  ctx.recorded_addrs.reserve(ctx.num);
  ctx.mems.reserve(ctx.num);
  ctx.tag_storage.reserve(ctx.num);
  const Status ret = ImportAllDescs(ctx, desc_list);
  if (ret != SUCCESS) {
    // Drop records of the descriptors imported before the failure, or a later transfer would pass validation.
    HIXL_LOGW("[HixlClient] import rollback, bufs:%zu", desc_list.size());
    CloseImportedBufs(*local_endpoint_, desc_list);
    UnrecordAddrs(*ctx.store, ctx.recorded_addrs);
    return ret;
  }
  return SUCCESS;
}

void HixlCSClient::FillOutputParams(ImportCtx &ctx, CommMem **remote_mem_list, char ***mem_tag_list,
                                    uint32_t *list_num) {
  imported_remote_bufs_ = std::move(ctx.imported);
  recorded_remote_addrs_ = std::move(ctx.recorded_addrs);
  tag_mem_descs_ = std::move(ctx.tag_mem_map);
  remote_mems_out_ = std::move(ctx.mems);
  remote_tag_storage_.clear();
  remote_tag_ptrs_.clear();
  remote_tag_storage_ = std::move(ctx.tag_storage);
  BuildTagPtrs(remote_tag_storage_, remote_tag_ptrs_);
  *mem_tag_list = remote_tag_ptrs_.empty() ? nullptr : remote_tag_ptrs_.data();
  *remote_mem_list = remote_mems_out_.empty() ? nullptr : remote_mems_out_.data();
  *list_num = static_cast<uint32_t>(remote_mems_out_.size());
}

Status HixlCSClient::ImportRemoteMem(std::vector<HixlMemDesc> &desc_list, CommMem **remote_mem_list,
                                     char ***mem_tag_list, uint32_t *list_num) {
  HIXL_DISMISSABLE_GUARD(free_export_desc, [&desc_list]() { FreeExportDesc(desc_list); });
  *list_num = static_cast<uint32_t>(desc_list.size());
  HIXL_CHK_STATUS_RET(ClearRemoteMemInfo(), "[HixlClient] ClearRemoteMemInfo before ImportRemoteMem failed");
  if (*list_num == 0U) {
    HIXL_CHK_BOOL_RET_STATUS(local_endpoint_ == nullptr || !local_endpoint_->Capabilities().requires_device_trans_flag,
                             PARAM_INVALID,
                             "[HixlClient] Endpoint requires the peer HBM read-after-write flag. Check: 1) peer "
                             "registered device memory before Connect.");
    HIXL_LOGI("[HixlClient] Remote mem list is empty, nothing to import.");
    return SUCCESS;
  }
  ImportCtx ctx;
  HIXL_CHK_STATUS_RET(ImportBatchWithRollback(ctx, desc_list), "[HixlClient] ImportBatchWithRollback failed");
  // Hand the peer completion flag to the channel early so the transfer path does not resolve it.
  const auto rollback_import = [this, &desc_list, &ctx]() {
    CloseImportedBufs(*local_endpoint_, desc_list);
    UnrecordAddrs(*ctx.store, ctx.recorded_addrs);
  };
  const bool require_device_flag = local_endpoint_->Capabilities().requires_device_trans_flag;
  const bool remote_is_host = remote_endpoint_.loc.locType == ENDPOINT_LOC_TYPE_HOST && !require_device_flag;
  const char *trans_flag_tag = remote_is_host ? kBuiltinHostTransFlagName : kBuiltinDeviceTransFlagName;
  CommMem trans_flag{};
  const auto trans_flag_it = ctx.tag_mem_map.find(trans_flag_tag);
  if (trans_flag_it != ctx.tag_mem_map.end()) {
    trans_flag = trans_flag_it->second;
  }
  if (require_device_flag && (trans_flag.addr == nullptr || trans_flag.type != COMM_MEM_TYPE_DEVICE)) {
    HIXL_LOGE(PARAM_INVALID,
              "[HixlClient] Endpoint requires the peer HBM read-after-write flag. Check: 1) peer "
              "registered device memory before Connect.");
    rollback_import();
    return PARAM_INVALID;
  }
  const Status ret = client_channel_->SetRemoteMemInfo(trans_flag);
  if (ret != SUCCESS) {
    HIXL_LOGE(ret, "[HixlClient] SetRemoteMemInfo failed");
    rollback_import();
    return ret;
  }
  desc_list_ = std::move(desc_list);
  FillOutputParams(ctx, remote_mem_list, mem_tag_list, list_num);
  HIXL_DISMISS_GUARD(free_export_desc);
  return SUCCESS;
}

// One memory must carry addr, size, type and endpoints, and every endpoint entry must carry its handle and
// descriptor. remote_item points to the endpoint item of this link's peer endpoint, or is null when the memory is
// registered elsewhere.
static bool FindRemoteEndpointItem(const nlohmann::json &mem, uint64_t remote_endpoint_handle,
                                   const nlohmann::json *&remote_item) {
  const bool mem_ok = mem.is_object() && mem.contains("addr") && mem["addr"].is_number_unsigned() &&
                      mem.contains("size") && mem["size"].is_number_unsigned() && mem.contains("type") &&
                      mem["type"].is_string() && (!mem.contains("tag") || mem["tag"].is_string()) &&
                      mem.contains("endpoints") && mem["endpoints"].is_array() && !mem["endpoints"].empty();
  if (!mem_ok) {
    return false;
  }
  remote_item = nullptr;
  for (const auto &ep : mem["endpoints"]) {
    if (!ep.is_object() || !ep.contains("ep") || !ep["ep"].is_number_unsigned() || !ep.contains("desc") ||
        !ep["desc"].is_string()) {
      return false;
    }
    if (remote_item == nullptr && ep["ep"].get<uint64_t>() == remote_endpoint_handle) {
      remote_item = &ep;
    }
  }
  return true;
}

// Fills an import descriptor with the type, tag, device address and descriptor bytes of a validated memory.
static Status FillImportDesc(const nlohmann::json &mem, const nlohmann::json &remote_item, HixlMemDesc &desc) {
  const std::string type = mem["type"].get<std::string>();
  HIXL_CHK_BOOL_RET_STATUS(type == "DEVICE" || type == "HOST", PARAM_INVALID,
                           "[HixlClient] ImportRemoteMem: invalid mem type:%s, expect DEVICE or HOST.", type.c_str());
  desc.mem.type = type == "DEVICE" ? COMM_MEM_TYPE_DEVICE : COMM_MEM_TYPE_HOST;
  desc.tag = mem.contains("tag") ? mem["tag"].get<std::string>() : "";
  if (remote_item.contains("dev")) {
    HIXL_CHK_BOOL_RET_STATUS(remote_item["dev"].is_number_unsigned(), PARAM_INVALID,
                             "[HixlClient] ImportRemoteMem: invalid dev addr, mem addr:%p.", desc.mem.addr);
    desc.registered_dev_mem = reinterpret_cast<void *>(remote_item["dev"].get<uint64_t>());
  }
  std::vector<uint8_t> bytes;
  HIXL_CHK_BOOL_RET_STATUS(DecodeBase64(remote_item["desc"].get<std::string>(), bytes) && !bytes.empty(), PARAM_INVALID,
                           "[HixlClient] ImportRemoteMem: invalid desc encoding, mem addr:%p.", desc.mem.addr);
  desc.export_len = static_cast<uint32_t>(bytes.size());
  desc.export_desc = std::malloc(desc.export_len);
  HIXL_CHK_BOOL_RET_STATUS(desc.export_desc != nullptr, FAILED,
                           "[HixlClient] ImportRemoteMem: out of memory, size=%u bytes", desc.export_len);
  HIXL_CHK_BOOL_RET_STATUS(memcpy_s(desc.export_desc, desc.export_len, bytes.data(), bytes.size()) == EOK, FAILED,
                           "[HixlClient] ImportRemoteMem: copy desc failed, size=%zu bytes", bytes.size());
  return SUCCESS;
}

Status HixlCSClient::CollectDescsToImport(const std::string &mem_json, std::vector<HixlMemDesc> &pending) {
  try {
    // External input: malformed text is reported as a parameter error instead of an exception.
    const nlohmann::json mems = nlohmann::json::parse(mem_json, nullptr, false, false);
    HIXL_CHK_BOOL_RET_STATUS(mems.is_array(), PARAM_INVALID,
                             "[HixlClient] ImportRemoteMem: mem must be an array, type:%s.", mems.type_name());
    HIXL_CHK_BOOL_RET_STATUS(mems.size() <= kMaxRemoteMemCount, PARAM_INVALID,
                             "[HixlClient] ImportRemoteMem: too many mem entries, count:%zu, max:%u.", mems.size(),
                             kMaxRemoteMemCount);
    // A memory is imported once and only with the descriptor of this link's peer endpoint. Entries of one batch are
    // trusted as the peer exported them, and the peer rejects overlapping registrations, so overlaps within a batch
    // are not checked here.
    std::set<std::pair<uintptr_t, uint64_t>> imported_keys;
    for (const auto &desc : desc_list_) {
      imported_keys.emplace(reinterpret_cast<uintptr_t>(desc.mem.addr), static_cast<uint64_t>(desc.mem.size));
    }
    std::set<std::pair<uintptr_t, uint64_t>> batch_keys;
    bool own_endpoint_seen = false;
    for (size_t i = 0U; i < mems.size(); ++i) {
      const nlohmann::json &mem = mems[i];
      const nlohmann::json *remote_item = nullptr;
      HIXL_CHK_BOOL_RET_STATUS(FindRemoteEndpointItem(mem, remote_endpoint_handle_, remote_item), PARAM_INVALID,
                               "[HixlClient] ImportRemoteMem: invalid mem entry, index:%zu, expect addr, size, type, "
                               "endpoints.",
                               i);
      const uintptr_t addr = static_cast<uintptr_t>(mem["addr"].get<uint64_t>());
      const uint64_t size = mem["size"].get<uint64_t>();
      const auto key = std::make_pair(addr, size);
      own_endpoint_seen = own_endpoint_seen || remote_item != nullptr;
      if (remote_item == nullptr || imported_keys.count(key) != 0U || !batch_keys.insert(key).second) {
        continue;
      }
      // The peer rejects overlapping registrations, so a conflict here means the imported set is stale.
      HIXL_CHK_BOOL_RET_STATUS(
          !mem_store_.CheckMemoryForRegister(true, reinterpret_cast<void *>(addr), static_cast<size_t>(size)),
          PARAM_INVALID, "[HixlClient] ImportRemoteMem: desc conflicts with imported memory, addr:%p",
          reinterpret_cast<void *>(addr));
      HixlMemDesc &desc = pending.emplace_back(HixlMemDesc{});
      desc.mem.addr = reinterpret_cast<void *>(addr);
      desc.mem.size = size;
      HIXL_CHK_STATUS_RET(FillImportDesc(mem, *remote_item, desc), "[HixlClient] ImportRemoteMem: bad endpoint desc.");
    }
    // A multi-channel link hands the same text to every channel, so entries of other channels are normal.
    if (!mems.empty() && !own_endpoint_seen) {
      HIXL_LOGW("[HixlClient] ImportRemoteMem: no entry of this link's peer endpoint, remote_ep:%" PRIu64 ".",
                remote_endpoint_handle_);
    }
  } catch (const nlohmann::json::exception &e) {
    HIXL_LOGE(PARAM_INVALID, "[HixlClient] ImportRemoteMem: json error: %s", e.what());
    return PARAM_INVALID;
  }
  return SUCCESS;
}

// The direct import adds to the memories the link already holds. The buffers handed out by GetRemoteMem are left
// untouched: a caller may still hold their pointers.
void HixlCSClient::AppendImportedMems(ImportCtx &ctx, std::vector<HixlMemDesc> &&descs) {
  imported_remote_bufs_.insert(imported_remote_bufs_.end(), ctx.imported.begin(), ctx.imported.end());
  recorded_remote_addrs_.insert(recorded_remote_addrs_.end(), ctx.recorded_addrs.begin(), ctx.recorded_addrs.end());
  for (const auto &entry : ctx.tag_mem_map) {
    tag_mem_descs_[entry.first] = entry.second;
  }
  desc_list_.reserve(desc_list_.size() + descs.size());
  for (auto &desc : descs) {
    desc_list_.emplace_back(std::move(desc));
  }
}

Status HixlCSClient::ImportRemoteMem(const std::string &mem_json) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto ctx_guard = GetContextGuard();
  (void)ctx_guard;
  std::vector<HixlMemDesc> pending;
  HIXL_DISMISSABLE_GUARD(free_desc, [&pending]() { FreeExportDesc(pending); });
  HIXL_CHK_STATUS_RET(CollectDescsToImport(mem_json, pending),
                      "[HixlClient] ImportRemoteMem: failed to build pending descs");
  if (pending.empty()) {
    HIXL_LOGI("[HixlClient] ImportRemoteMem: nothing new to import");
    return SUCCESS;
  }
  const size_t new_count = pending.size();
  ImportCtx ctx;
  // The peer completion flag is not handled here: it is registered on the endpoints directly and is not part of an
  // exported memory.
  HIXL_CHK_STATUS_RET(ImportBatchWithRollback(ctx, pending),
                      "[HixlClient] ImportRemoteMem: ImportBatchWithRollback failed");
  HIXL_DISMISS_GUARD(free_desc);
  AppendImportedMems(ctx, std::move(pending));
  HIXL_EVENT("[HixlClient] ImportRemoteMem success, imported:%zu, total:%zu", new_count, desc_list_.size());
  return SUCCESS;
}

Status HixlCSClient::ClearRemoteMemInfo() {
  const size_t buf_cnt = imported_remote_bufs_.size();
  const size_t addr_cnt = recorded_remote_addrs_.size();
  if (buf_cnt > 0U || addr_cnt > 0U) {
    HIXL_LOGI("[HixlClient] Cleaning up remote mem info. Bufs=%zu, Addrs=%zu", buf_cnt, addr_cnt);
  }
  if (!desc_list_.empty()) {
    if (local_endpoint_ != nullptr) {
      CloseImportedBufs(*local_endpoint_, desc_list_);
    } else {
      HIXL_LOGW("[HixlClient] ClearRemoteMemInfo: endpoint null, skip MemUnimport for %zu bufs", desc_list_.size());
    }
    for (auto &desc : desc_list_) {
      if (desc.export_desc != nullptr) {
        std::free(desc.export_desc);
        desc.export_desc = nullptr;
      }
    }
    desc_list_.clear();
  }
  if (!recorded_remote_addrs_.empty()) {
    UnrecordAddrs(mem_store_, recorded_remote_addrs_);
  }
  tag_mem_descs_.clear();
  remote_mems_out_.clear();
  remote_tag_ptrs_.clear();
  remote_tag_storage_.clear();
  imported_remote_bufs_.clear();
  // Drop the completion flag cached by the channel together with the remote memory it lives in. The channel
  // is already gone in Destroy(), where client_channel_ is null, so this reset is best-effort.
  if (client_channel_ != nullptr) {
    const Status reset_ret = client_channel_->SetRemoteMemInfo(CommMem{});
    if (reset_ret != SUCCESS) {
      HIXL_LOGW("[HixlClient] Reset channel remote trans flag failed. ret=%u", static_cast<uint32_t>(reset_ret));
    }
  }
  return SUCCESS;
}

Status HixlCSClient::Destroy() {
  std::lock_guard<std::mutex> lock(mutex_);
  Status first_error = SUCCESS;
  {
    auto ctx_guard = GetContextGuard();
    (void)ctx_guard;
    HIXL_EVENT("[HixlClient] Destroy start. imported_bufs=%zu, recorded_addrs=%zu", imported_remote_bufs_.size(),
               recorded_remote_addrs_.size());
    if (client_channel_ != nullptr) {
      const Status channel_ret = client_channel_->Destroy();
      if (channel_ret != SUCCESS) {
        HIXL_LOGW("[HixlClient] Destroy channel failed. ret=%u", static_cast<uint32_t>(channel_ret));
        first_error = (first_error == SUCCESS) ? channel_ret : first_error;
      }
      client_channel_.reset();
    }
    Status ret = ClearRemoteMemInfo();
    if (ret != SUCCESS) {
      HIXL_LOGW("[HixlClient] ClearRemoteMemInfo failed. ret=%u", static_cast<uint32_t>(ret));
      first_error = (first_error == SUCCESS) ? ret : first_error;
    }
    CloseSocket();
    is_connected_ = false;
    if (local_endpoint_ != nullptr) {
      ret = local_endpoint_->Finalize();
      if (ret != SUCCESS) {
        HIXL_LOGW("[HixlClient] Finalize endpoint failed in Destroy. ep_handle=%p, ret=%u",
                  local_endpoint_->GetHandle(), static_cast<uint32_t>(ret));
        first_error = (first_error == SUCCESS) ? ret : first_error;
      }
      local_endpoint_.reset();
    }
  }
  // ctx_guard 已析构，TransferPool 放到最后销毁
  if (device_id_ >= 0) {
    auto *pool = TransferPool::GetInstance(device_id_);
    if (pool != nullptr) {
      pool->Finalize();
    }
    device_id_ = -1;
  }
  if (tls_initialized_) {
    tls_initialized_ = false;
    TlsManager::GetInstance().Finalize();
  }
  HIXL_EVENT("[HixlClient] Destroy done. first_error=%u", static_cast<uint32_t>(first_error));
  return first_error;
}
}  // namespace hixl
