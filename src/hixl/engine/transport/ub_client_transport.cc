/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/transport/ub_client_transport.h"
#include "utils/extern_math_util.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <utility>
#include "securec.h"
#include "cs/hixl_cs_inner.h"
#include "common/ctrl_msg.h"
#include "common/ctrl_msg_plugin.h"
#include "common/hixl_checker.h"
#include "common/json_utils.h"
#include "nlohmann/json.hpp"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/optional_aclrt_context.h"
#include "common/scope_guard.h"
#include "common/thread_pool.h"
#include "engine/session/transfer_request_manager.h"
#include "engine/transport/client_transport_config_helper.h"

namespace hixl {
namespace {

constexpr uint64_t kMaxRecvMemInfoBodySize = static_cast<uint64_t>(4ULL * 1024ULL * 1024ULL);  // 4MB
constexpr size_t kMaxUbCommTypes = 4U;

void LogUbDumpSummary(DumpLogLevel level, const char *reason, const std::string &local_engine,
                      const std::string &remote_engine, size_t handle_count, size_t connected_type_count,
                      bool lazy_mode, size_t complete_req_count, size_t local_segment_count,
                      size_t remote_segment_count) {
  if (level == DumpLogLevel::ERROR) {
    HIXL_LOGE(FAILED,
              "[UbClientTransport] dump, reason:%s, local_engine:%s, remote_engine:%s, handle_count:%zu, "
              "connected_type_count:%zu, lazy_mode:%d, complete_req_count:%zu, local_segment_count:%zu, "
              "remote_segment_count:%zu",
              reason, local_engine.c_str(), remote_engine.c_str(), handle_count, connected_type_count,
              static_cast<int32_t>(lazy_mode), complete_req_count, local_segment_count, remote_segment_count);
    return;
  }
  HIXL_EVENT(
      "[UbClientTransport] dump, reason:%s, local_engine:%s, remote_engine:%s, handle_count:%zu, "
      "connected_type_count:%zu, lazy_mode:%d, complete_req_count:%zu, local_segment_count:%zu, "
      "remote_segment_count:%zu",
      reason, local_engine.c_str(), remote_engine.c_str(), handle_count, connected_type_count,
      static_cast<int32_t>(lazy_mode), complete_req_count, local_segment_count, remote_segment_count);
}

void LogUbDumpLink(DumpLogLevel level, const char *reason, const std::string &local_engine,
                   const std::string &remote_engine, CommType type, HixlClientHandle handle, bool connected,
                   const std::string &local_endpoint, const std::string &remote_endpoint) {
  if (level == DumpLogLevel::ERROR) {
    HIXL_LOGE(FAILED,
              "[UbClientTransport] dump link, reason:%s, local_engine:%s, remote_engine:%s, comm_type:%s, "
              "handle:%p, connected:%d, local_endpoint:{%s}, remote_endpoint:{%s}",
              reason, local_engine.c_str(), remote_engine.c_str(), CommTypeToString(type), handle,
              static_cast<int32_t>(connected), local_endpoint.c_str(), remote_endpoint.c_str());
    return;
  }
  HIXL_EVENT(
      "[UbClientTransport] dump link, reason:%s, local_engine:%s, remote_engine:%s, comm_type:%s, "
      "handle:%p, connected:%d, local_endpoint:{%s}, remote_endpoint:{%s}",
      reason, local_engine.c_str(), remote_engine.c_str(), CommTypeToString(type), handle,
      static_cast<int32_t>(connected), local_endpoint.c_str(), remote_endpoint.c_str());
}

Status DeserializeMemInfoList(const std::string &json_str, std::vector<MemInfo> &mem_info_list) {
  nlohmann::json j;
  try {
    j = nlohmann::json::parse(json_str);
  } catch (const nlohmann::json::exception &e) {
    HIXL_LOGE(PARAM_INVALID, "Failed to parse mem info json, exception:%s", e.what());
    return PARAM_INVALID;
  }
  HIXL_CHK_BOOL_RET_STATUS(j.is_array(), PARAM_INVALID, "Invalid mem info json format, expect array, got type:%s",
                           j.type_name());

  mem_info_list.clear();
  for (const auto &item : j) {
    MemInfo info{};
    HIXL_CHK_STATUS_RET(ParseJsonField(item, "type", info.type), "Failed to parse mem type");
    HIXL_CHK_STATUS_RET(ParseJsonField(item, "addr", info.addr), "Failed to parse mem addr");
    HIXL_CHK_STATUS_RET(ParseJsonField(item, "size", info.size), "Failed to parse mem size");
    mem_info_list.push_back(info);
  }
  return SUCCESS;
}

std::string BuildAvailableCommTypes(const std::map<CommType, HixlClientHandle> &handles) {
  std::string available_types;
  for (const auto &[type, handle] : handles) {
    (void)handle;
    available_types += available_types.empty() ? "" : ",";
    available_types += CommTypeToString(type);
  }
  return available_types.empty() ? "none" : available_types;
}

std::string BuildAvailableCommTypes(const std::map<CommType, std::vector<HixlClientHandle>> &handles) {
  std::string available_types;
  for (const auto &[type, type_handles] : handles) {
    if (type_handles.empty()) {
      continue;
    }
    available_types += available_types.empty() ? "" : ",";
    available_types += CommTypeToString(type);
  }
  return available_types.empty() ? "none" : available_types;
}

std::string BuildConnectedCommTypes(const std::set<CommType> &types) {
  std::string connected;
  for (const auto type : types) {
    connected += connected.empty() ? "" : ",";
    connected += CommTypeToString(type);
  }
  return connected.empty() ? "none" : connected;
}

Status FetchRemoteMemInfo(const CtrlMsgPluginPtr &connection, uint32_t timeout_ms, std::vector<MemInfo> &mem_info) {
  CtrlMsgHeader header{};
  header.magic = kMagicNumber;
  header.body_size = static_cast<uint64_t>(sizeof(CtrlMsgType));
  CtrlMsgType req_type = CtrlMsgType::kGetMemInfoReq;
  HIXL_CHK_STATUS_RET(connection->Send(&header, sizeof(header), timeout_ms),
                      "[UbClientTransport] Failed to send mem info header, connection:%s", connection->Desc().c_str());
  HIXL_CHK_STATUS_RET(connection->Send(&req_type, sizeof(req_type), timeout_ms),
                      "[UbClientTransport] Failed to send GetMemInfoReq, connection:%s", connection->Desc().c_str());

  CtrlMsgHeader resp_header{};
  HIXL_CHK_STATUS_RET(connection->Recv(&resp_header, sizeof(resp_header), timeout_ms),
                      "[UbClientTransport] Failed to recv mem info header, connection:%s", connection->Desc().c_str());
  HIXL_CHK_BOOL_RET_STATUS(resp_header.magic == kMagicNumber, PARAM_INVALID,
                           "[UbClientTransport] Invalid magic in mem info resp, connection:%s, got:0x%X, expected:0x%X",
                           connection->Desc().c_str(), resp_header.magic, kMagicNumber);
  HIXL_CHK_BOOL_RET_STATUS(
      resp_header.body_size > sizeof(CtrlMsgType) && resp_header.body_size <= kMaxRecvMemInfoBodySize, PARAM_INVALID,
      "[UbClientTransport] Invalid body_size=%" PRIu64 " in mem info resp, valid range:(%zu, %" PRIu64
      "], "
      "connection:%s",
      resp_header.body_size, sizeof(CtrlMsgType), kMaxRecvMemInfoBodySize, connection->Desc().c_str());

  std::vector<uint8_t> body(resp_header.body_size);
  HIXL_CHK_STATUS_RET(connection->Recv(body.data(), resp_header.body_size, timeout_ms),
                      "[UbClientTransport] Failed to recv mem info body, connection:%s", connection->Desc().c_str());

  CtrlMsgType resp_type{};
  errno_t rc = memcpy_s(&resp_type, sizeof(resp_type), body.data(), sizeof(resp_type));
  HIXL_CHK_BOOL_RET_STATUS(rc == EOK, FAILED, "[UbClientTransport] memcpy_s failed, rc=%d", static_cast<int32_t>(rc));
  HIXL_CHK_BOOL_RET_STATUS(resp_type == CtrlMsgType::kGetMemInfoResp, PARAM_INVALID,
                           "[UbClientTransport] Unexpected msg_type=%d in mem info resp, expect=%d",
                           static_cast<int32_t>(resp_type), static_cast<int32_t>(CtrlMsgType::kGetMemInfoResp));

  std::string json_str(reinterpret_cast<const char *>(body.data() + sizeof(resp_type)),
                       resp_header.body_size - sizeof(CtrlMsgType));
  return DeserializeMemInfoList(json_str, mem_info);
}

Status ComputeRemainingMs(const std::chrono::steady_clock::time_point &start, uint32_t timeout_ms,
                          uint32_t &remaining_ms) {
  auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  if (elapsed >= static_cast<int64_t>(timeout_ms)) {
    return TIMEOUT;
  }
  remaining_ms = static_cast<uint32_t>(static_cast<int64_t>(timeout_ms) - elapsed);
  return SUCCESS;
}
}  // namespace

Status UbClientTransport::InitRemoteState(const TransportSessionArgs &args) {
  lazy_mode_ = args.is_lazy;
  if (args.is_lazy) {
    connect_timeout_ms_ = args.timeout_ms;
  }
  ctrl_connection_ = args.connection;
  remote_mem_changed_ = true;
  return RefreshRemoteState(args.timeout_ms);
}

Status UbClientTransport::RefreshRemoteState(uint32_t timeout_ms) {
  if (!remote_mem_changed_) {
    return SUCCESS;
  }
  if (ctrl_connection_ == nullptr) {
    HIXL_LOGW("[UbClientTransport] remote memory table is not refreshed, control connection is closed");
    return NOT_CONNECTED;
  }
  // Callers hold handle_mutex_ exclusively (or are in single-threaded Create); at session level, HixlClient::mutex_
  // (exclusive for control ops) and TransferRouter::failover_mutex_ (when multi-route failover is enabled) ensure
  // no two threads access ctrl_connection_ concurrently.
  std::vector<MemInfo> remote_mem_info;
  HIXL_CHK_STATUS_RET(FetchRemoteMemInfo(ctrl_connection_, timeout_ms, remote_mem_info),
                      "[UbClientTransport] Failed to fetch remote mem info, local_engine:%s, remote_engine:%s, "
                      "timeout:%u ms",
                      local_engine_.c_str(), remote_engine_.c_str(), timeout_ms);
  // BuildRemoteSegmentsFromMemInfo 内部自持 remote_seg_mutex_，外层勿重复加锁
  HIXL_CHK_STATUS_RET(BuildRemoteSegmentsFromMemInfo(remote_mem_info),
                      "[UbClientTransport] Failed to rebuild remote segments, count:%zu, local_engine:%s, "
                      "remote_engine:%s",
                      remote_mem_info.size(), local_engine_.c_str(), remote_engine_.c_str());
  remote_mem_changed_ = false;
  return SUCCESS;
}

Status UbClientTransport::ImportRemoteMem(const std::string &mem_json, uint32_t timeout_ms) {
  std::unique_lock<std::shared_mutex> lock(handle_mutex_);
  // Each link keeps only the descriptors of its own peer endpoint; a repeated import is idempotent.
  Status first_error = SUCCESS;
  if (connected_types_.empty()) {
    // No link is up, so there is nothing to hand to the CS layer. The peer table is re-read right away when
    // the control connection answers; when it does not, the table stays marked as changed and is re-read
    // when the first link connects. Either way the import itself succeeds.
    remote_mem_changed_ = true;
    const Status refresh = RefreshRemoteState(timeout_ms);
    if (refresh != SUCCESS) {
      HIXL_LOGW(
          "[UbClientTransport] peer memory table is not re-read after this import, it is re-read when the first "
          "link connects, ret:%u",
          static_cast<uint32_t>(refresh));
    }
    return SUCCESS;
  }
  for (const auto &type : connected_types_) {
    for (HixlClientHandle handle : GetHandlesForType(type)) {
      const Status ret = static_cast<Status>(HixlCSClientImportRemoteMem(handle, mem_json));
      if (ret != SUCCESS && first_error == SUCCESS) {
        first_error = ret;
      }
    }
  }
  remote_mem_changed_ = true;
  const Status refresh_ret = RefreshRemoteState(timeout_ms);
  return first_error != SUCCESS ? first_error : refresh_ret;
}

bool UbClientTransport::IsConnected() const {
  std::shared_lock<std::shared_mutex> lock(handle_mutex_);
  return !connected_types_.empty();
}

Status UbClientTransport::Disconnect() {
  Status first_error = SUCCESS;
  // Hold handle_mutex_ exclusively so in-flight Transfer/GetTransferStatus finish before CS handles disconnect
  // and async_workers_ is cleared.
  std::unique_lock<std::shared_mutex> lock(handle_mutex_);
  // Every client of this transport is disconnected, including the workers the multi-channel subclass keeps in
  // its dispatchers.
  for (const auto &entry : GetAllLinkHandles()) {
    for (HixlClientHandle handle : entry.second) {
      const Status ret = static_cast<Status>(HixlCSClientDisconnect(handle));
      if (ret != SUCCESS && first_error == SUCCESS) {
        first_error = ret;
      }
    }
  }
  connected_types_.clear();
  connect_triggered_ = false;
  remote_mem_changed_ = true;
  // The clients released every in-flight completion handle, so the requests tracked for them go too.
  ReleaseInflightRequestsLocked();
  return first_error;
}

void UbClientTransport::ClearTransferStateLocked() {
  async_workers_.Clear();
}

void UbClientTransport::ReleaseInflightRequestsLocked() {
  async_workers_.Clear();
}

void UbClientTransport::DestroyHandlesLocked() {
  for (auto &pair : handles_) {
    if (pair.second != nullptr) {
      HixlCSClientDestroy(pair.second);
    }
  }
  handles_.clear();
}

void UbClientTransport::UnregisterAllMemLocked() {
  for (auto &[key, record] : handle_to_mem_record_) {
    (void)key;
    for (const auto &[client, mh] : record.handles) {
      (void)UnregOneHandle(client, mh, record.addr);
    }
  }
  handle_to_mem_record_.clear();
  mem_handles_.clear();
}

std::vector<HixlClientHandle> UbClientTransport::GetHandlesForType(CommType type) const {
  auto it = handles_.find(type);
  if (it == handles_.end()) {
    return {};
  }
  return {it->second};
}

std::map<CommType, std::vector<HixlClientHandle>> UbClientTransport::GetAllLinkHandles() const {
  std::map<CommType, std::vector<HixlClientHandle>> all;
  for (const auto &[type, handle] : handles_) {
    all[type] = {handle};
  }
  return all;
}

UbClientTransport::UbClientTransport(std::map<CommType, HixlClientHandle> handles, const std::string &local_engine,
                                     const std::string &remote_engine, std::map<CommType, EndpointPair> link_pairs)
    : handles_(std::move(handles)),
      local_engine_(local_engine),
      remote_engine_(remote_engine),
      link_pairs_(std::move(link_pairs)) {}

Status UbClientTransport::CreateHandlesForType(CommType type, const HixlClientDesc &desc,
                                               const HixlClientConfig &config, const TransportSessionArgs &args) {
  (void)args;
  HixlClientHandle handle = nullptr;
  HIXL_CHK_STATUS_RET(HixlCSClientCreate(&desc, &config, &handle), "HixlCSClientCreate failed for type %s",
                      CommTypeToString(type));
  handles_[type] = handle;
  return SUCCESS;
}

Status UbClientTransport::InitLinkPairs(const TransportSessionArgs &args, const TransportRouteSpec &spec) {
  const std::string global_resource_config = ClientTransportConfigHelper::BuildGlobalResourceConfig(args);
  for (const auto &pair : spec.pairs) {
    EndpointDesc le{};
    EndpointDesc re{};
    HixlClientDesc desc{};
    HIXL_CHK_STATUS_RET(ClientTransportConfigHelper::FillClientDesc(args, pair, le, re, desc),
                        "UbClientTransport fill client desc failed for type %s", CommTypeToString(pair.type));
    HixlClientConfig config{};
    if (!global_resource_config.empty()) {
      config.global_resource_config = global_resource_config.c_str();
    }
    HIXL_CHK_STATUS_RET(CreateHandlesForType(pair.type, desc, config, args),
                        "UbClientTransport create transport failed for type %s", CommTypeToString(pair.type));
    link_pairs_[pair.type] = pair;
  }
  return SUCCESS;
}

Status UbClientTransport::Create(const TransportSessionArgs &args, const TransportRouteSpec &spec,
                                 std::unique_ptr<UbClientTransport> &out) {
  out = MakeUnique<UbClientTransport>(std::map<CommType, HixlClientHandle>{}, args.local_engine, args.remote_engine,
                                      std::map<CommType, EndpointPair>{});
  HIXL_CHECK_NOTNULL(out, "UbClientTransport create failed, local_engine:%s, remote_engine:%s",
                     args.local_engine.c_str(), args.remote_engine.c_str());

  // 若后续步骤失败，通过 Finalize 释放已建资源，避免泄漏
  HIXL_DISMISSABLE_GUARD(finalize_guard, [&out]() {
    if (out != nullptr) {
      (void)out->Finalize();
    }
  });

  HIXL_CHK_STATUS_RET(out->InitLinkPairs(args, spec), "UbClientTransport create links failed");
  HIXL_CHK_STATUS_RET(out->InitRemoteState(args), "UbClientTransport init remote state failed");
  HIXL_DISMISS_GUARD(finalize_guard);
  return SUCCESS;
}

Status UbClientTransport::Connect(uint32_t timeout_ms) {
  std::unique_lock<std::shared_mutex> lock(handle_mutex_);
  const auto all_handles = GetAllLinkHandles();
  if (all_handles.empty()) {
    return FAILED;
  }
  HIXL_CHK_STATUS_RET(RefreshRemoteState(timeout_ms),
                      "[UbClientTransport] refresh remote state failed, local_engine:%s, remote_engine:%s, "
                      "timeout:%u ms",
                      local_engine_.c_str(), remote_engine_.c_str(), timeout_ms);

  // 非 lazy 模式：直接连接全部链路
  if (!lazy_mode_) {
    if (!connected_types_.empty()) {
      HIXL_LOGW("[UbClientTransport] All links already connected");
      return ALREADY_CONNECTED;
    }
    return ConnectHandles(all_handles, timeout_ms);
  }

  // lazy 模式首次调用：仅保存超时，延迟到 transfer 时按需建链
  if (!connect_triggered_) {
    connect_triggered_ = true;
    HIXL_LOGI("[UbClientTransport] Auto-connect mode, deferring link connection to transfer time");
    return SUCCESS;
  }

  HIXL_LOGW("[UbClientTransport] Auto-connect mode already triggered");
  return ALREADY_CONNECTED;
}

Status UbClientTransport::EnsureLinksConnected(const std::vector<CommType> &types, uint32_t timeout_ms) {
  {
    std::shared_lock<std::shared_mutex> lock(handle_mutex_);
    if (std::all_of(types.begin(), types.end(), [this](CommType type) { return connected_types_.count(type) != 0U; })) {
      return SUCCESS;
    }
  }
  std::unique_lock<std::shared_mutex> lock(handle_mutex_);

  std::map<CommType, std::vector<HixlClientHandle>> pending;
  for (auto type : types) {
    if (connected_types_.count(type) != 0U) {
      continue;
    }
    // 宏参数仅在失败分支求值（含错误上报），热路径零额外分配
    std::vector<HixlClientHandle> type_handles = GetHandlesForType(type);
    HIXL_CHK_BOOL_RET_STATUS(
        !type_handles.empty(), FAILED,
        "[UbClientTransport] Requested communication type:%s is unavailable, available communication types:%s, "
        "local_engine:%s, remote_engine:%s",
        CommTypeToString(type), BuildAvailableCommTypes(GetAllLinkHandles()).c_str(), local_engine_.c_str(),
        remote_engine_.c_str());
    pending.emplace(type, std::move(type_handles));
  }
  if (pending.empty()) {
    return SUCCESS;
  }
  // Imports that arrived while no link was up only marked the table dirty: read it before the first link
  // connects, so a standby route does not start with the table it saw at Create.
  const Status refresh_ret = RefreshRemoteState(timeout_ms);
  if (refresh_ret != SUCCESS) {
    // The control connection may be gone exactly because the link is being failed over: the first link is
    // still established on the last known table rather than refusing to take over.
    HIXL_LOGW(
        "[UbClientTransport] failed to refresh remote state before connecting the first link, using the last known "
        "table, ret:%u",
        static_cast<uint32_t>(refresh_ret));
  }
  return ConnectHandles(pending, timeout_ms);
}

Status UbClientTransport::ConnectHandles(const std::map<CommType, std::vector<HixlClientHandle>> &handles,
                                         uint32_t timeout_ms) {
  std::vector<std::future<Status>> futures;
  std::vector<CommType> type_order;  // 与 futures 索引一一对应，worker 级并行提交
  std::map<CommType, size_t> worker_total;
  std::map<CommType, size_t> worker_done;
  size_t task_num = 0U;
  OptionalAclrtContext context;
  HIXL_CHK_STATUS_RET(context.GetCurrentContext(),
                      "[UbClientTransport] GetCurrentContext failed, local_engine:%s, remote_engine:%s",
                      local_engine_.c_str(), remote_engine_.c_str());

  for (const auto &[type, type_handles] : handles) {
    worker_total[type] = type_handles.size();
    task_num += type_handles.size();
  }
  ThreadPool thread_pool("ub_connect", task_num);
  for (const auto &[type, type_handles] : handles) {
    for (HixlClientHandle handle : type_handles) {
      type_order.push_back(type);
      futures.emplace_back(thread_pool.commit([type, handle, timeout_ms, &context]() -> Status {
        HIXL_CHK_STATUS_RET(context.SetCurrentContext(), "SetCurrentContext failed");
        HIXL_CHK_STATUS_RET(HixlCSClientConnect(handle, timeout_ms), "UbClientTransport Connect failed for type:%s",
                            CommTypeToString(type));
        return SUCCESS;
      }));
    }
  }
  for (size_t i = 0; i < futures.size(); ++i) {
    HIXL_CHK_STATUS_RET(futures[i].get(), "[UbClientTransport] ConnectHandles failed for type:%s",
                        CommTypeToString(type_order[i]));
    if (++worker_done[type_order[i]] == worker_total[type_order[i]]) {
      connected_types_.insert(type_order[i]);
      HIXL_LOGI("[UbClientTransport] Connected type:%s successfully", CommTypeToString(type_order[i]));
    }
  }

  return SUCCESS;
}

Status UbClientTransport::BuildRemoteSegmentsFromMemInfo(const std::vector<MemInfo> &mem_info_list) {
  std::unique_lock<std::shared_mutex> seg_lock(remote_seg_mutex_);
  remote_segments_.clear();
  SegmentPtr device_seg;
  SegmentPtr host_seg;
  for (const auto &info : mem_info_list) {
    auto &seg = (info.type == MEM_DEVICE) ? device_seg : host_seg;
    if (seg == nullptr) {
      seg = MakeShared<Segment>(info.type);
      HIXL_CHK_BOOL_RET_STATUS(seg != nullptr, FAILED, "Failed to create segment, mem_type:%d",
                               static_cast<int32_t>(info.type));
    }
    HIXL_CHK_STATUS_RET(seg->AddRange(info.addr, info.size),
                        "Failed to add remote memory range, addr:0x%lx, size:%zu bytes",
                        static_cast<unsigned long>(info.addr), info.size);
  }
  if (device_seg != nullptr) {
    remote_segments_.push_back(device_seg);
  }
  if (host_seg != nullptr) {
    remote_segments_.push_back(host_seg);
  }
  HIXL_LOGI("[UbClientTransport] Built remote segments from %zu exchanged mem info entries", mem_info_list.size());
  return SUCCESS;
}

Status UbClientTransport::AddLocalRange(uintptr_t addr, uint64_t len, MemType type) {
  auto it = std::find_if(local_segments_.begin(), local_segments_.end(),
                         [type](const SegmentPtr &seg) { return seg->GetMemType() == type; });
  if (it != local_segments_.end()) {
    return (*it)->AddRange(addr, len);
  }
  auto seg = MakeShared<Segment>(type);
  HIXL_CHK_BOOL_RET_STATUS(seg != nullptr, FAILED, "Failed to create segment, mem_type:%d", static_cast<int32_t>(type));
  HIXL_CHK_STATUS_RET(seg->AddRange(addr, len), "Failed to add local memory range, addr:0x%lx, len:%lu bytes",
                      static_cast<unsigned long>(addr), len);
  local_segments_.push_back(seg);
  return SUCCESS;
}

void UbClientTransport::RemoveLocalRange(uintptr_t addr, uint64_t len, MemType type) {
  uint64_t end = 0U;
  if (ge::AddOverflow(addr, len, end)) {
    HIXL_LOGW(
        "Skip removing local range due to overflow, addr:0x%lx, len:%lu bytes, "
        "valid address space:[0x0, 0xffffffffffffffff]",
        addr, len);
    return;
  }
  for (auto it = local_segments_.begin(); it != local_segments_.end();) {
    if ((*it)->GetMemType() != type) {
      ++it;
      continue;
    }
    (*it)->RemoveRange(addr, end);
    if ((*it)->IsEmpty()) {
      it = local_segments_.erase(it);
    } else {
      ++it;
    }
  }
}

Status UbClientTransport::RollbackRegisteredHandles(const std::map<HixlClientHandle, MemHandle> &addr_handles,
                                                    uintptr_t addr) {
  Status first_err = SUCCESS;
  for (const auto &[client, mh] : addr_handles) {
    const Status ret = UnregOneHandle(client, mh, addr);
    if (ret != SUCCESS) {
      if (first_err == SUCCESS) {
        first_err = ret;
      }
      continue;
    }
    EraseMemHandle(mh);
  }
  return first_err;
}

Status UbClientTransport::UnregOneHandle(HixlClientHandle client, MemHandle mh, uintptr_t addr) {
  if (mh == nullptr) {
    return SUCCESS;
  }
  HIXL_CHK_STATUS_RET(HixlCSClientUnregMem(client, mh), "Call api:HixlCSClientUnregMem failed, addr:0x%lx, handle:%p",
                      addr, mh);
  return SUCCESS;
}

void UbClientTransport::EraseMemHandle(MemHandle mh) {
  for (auto &[ct, handles] : mem_handles_) {
    (void)ct;
    auto mh_it = std::find(handles.begin(), handles.end(), mh);
    if (mh_it != handles.end()) {
      handles.erase(mh_it);
      return;
    }
  }
}

Status UbClientTransport::RegisterMem(const MemHandleInfo &mem_info) {
  const auto &mem = mem_info.mem;
  const auto type = mem_info.type;
  CommMem hccl_mem{};
  hccl_mem.type = (type == MemType::MEM_DEVICE) ? COMM_MEM_TYPE_DEVICE : COMM_MEM_TYPE_HOST;
  hccl_mem.addr = reinterpret_cast<void *>(mem.addr);
  hccl_mem.size = mem.len;
  std::vector<CommType> comm_types;
  if (type == MemType::MEM_DEVICE) {
    comm_types = {CommType::COMM_TYPE_UB_D2H, CommType::COMM_TYPE_UB_D2D};
  } else {
    comm_types = {CommType::COMM_TYPE_UB_H2D, CommType::COMM_TYPE_UB_H2H};
  }

  std::scoped_lock lock(handle_mutex_, mem_handle_mutex_, local_seg_mutex_);
  if (handle_to_mem_record_.find(mem_info.mem_handle) != handle_to_mem_record_.end()) {
    return SUCCESS;
  }
  HIXL_CHK_STATUS_RET(AddLocalRange(mem.addr, mem.len, type),
                      "[UbClientTransport] AddLocalRange failed, addr:0x%lx, len:%lu bytes, type:%d",
                      static_cast<unsigned long>(mem.addr), mem.len, static_cast<int32_t>(type));
  std::map<HixlClientHandle, MemHandle> addr_handles;
  for (auto ct : comm_types) {
    for (HixlClientHandle client : GetHandlesForType(ct)) {
      MemHandle mh = nullptr;
      const Status ret = HixlCSClientRegMem(client, nullptr, &hccl_mem, &mh);
      if (ret != SUCCESS) {
        HIXL_CHK_STATUS(RollbackRegisteredHandles(addr_handles, mem.addr),
                        "Rollback after RegisterMem failed, addr:0x%lx, failed_comm_type:%s", mem.addr,
                        CommTypeToString(ct));
        RemoveLocalRange(mem.addr, mem.len, type);
        HIXL_CHK_STATUS_RET(ret, "Call api:HixlCSClientRegMem failed, addr:0x%lx, len:%zu bytes, comm_type:%s",
                            mem.addr, mem.len, CommTypeToString(ct));
      }
      mem_handles_[ct].push_back(mh);
      addr_handles[client] = mh;
    }
  }
  handle_to_mem_record_[mem_info.mem_handle] = AddrMemRecord{mem.addr, mem.len, type, std::move(addr_handles)};
  return SUCCESS;
}

Status UbClientTransport::DeregisterMem(MemHandle mem_handle) {
  std::scoped_lock lock(handle_mutex_, mem_handle_mutex_, local_seg_mutex_);
  auto handle_it = handle_to_mem_record_.find(mem_handle);
  if (handle_it == handle_to_mem_record_.end()) {
    return SUCCESS;
  }
  AddrMemRecord &record = handle_it->second;
  Status first_err = SUCCESS;
  std::vector<HixlClientHandle> done_clients;
  for (const auto &[client, mh] : record.handles) {
    const Status ret = UnregOneHandle(client, mh, record.addr);
    if (ret != SUCCESS) {
      if (first_err == SUCCESS) {
        first_err = ret;
      }
      continue;
    }
    EraseMemHandle(mh);
    done_clients.push_back(client);
  }
  for (auto client : done_clients) {
    record.handles.erase(client);
  }
  HIXL_CHK_BOOL_RET_STATUS(first_err == SUCCESS, first_err,
                           "[UbClientTransport] DeregisterMem partial failure, mem_handle:%p, addr:0x%lx, "
                           "len:%lu bytes, remaining_comm_types:%zu",
                           mem_handle, record.addr, record.len, record.handles.size());
  RemoveLocalRange(record.addr, record.len, record.type);
  handle_to_mem_record_.erase(handle_it);
  return SUCCESS;
}

Status UbClientTransport::SubmitDescsForType(CommType type, const std::vector<TransferOpDesc> &descs, bool is_get,
                                             uint32_t timeout_ms, bool is_async, TransferReq &req) {
  auto it = handles_.find(type);
  HIXL_CHK_BOOL_RET_STATUS(
      it != handles_.end(), FAILED,
      "[UbClientTransport] Requested communication type:%s is unavailable, available communication types:%s, "
      "local_engine:%s, remote_engine:%s",
      CommTypeToString(type), BuildAvailableCommTypes(handles_).c_str(), local_engine_.c_str(), remote_engine_.c_str());
  HixlClientHandle handle = it->second;
  const uint32_t list_num = static_cast<uint32_t>(descs.size());
  std::vector<HixlOneSideOpDesc> hixl_descs(list_num);
  for (size_t i = 0; i < list_num; i++) {
    hixl_descs[i].remote_buf = reinterpret_cast<void *>(descs[i].remote_addr);
    hixl_descs[i].local_buf = reinterpret_cast<void *>(descs[i].local_addr);
    hixl_descs[i].len = descs[i].len;
  }
  if (is_async) {
    CompleteHandle complete_handle = nullptr;
    const Status ret = is_get ? HixlCSClientBatchGetAsync(handle, list_num, hixl_descs.data(), &complete_handle)
                              : HixlCSClientBatchPutAsync(handle, list_num, hixl_descs.data(), &complete_handle);
    req = static_cast<TransferReq>(complete_handle);
    if (ret != SUCCESS) {
      return ret;
    }
    return SUCCESS;
  }
  return is_get ? HixlCSClientBatchGetSync(handle, list_num, hixl_descs.data(), timeout_ms)
                : HixlCSClientBatchPutSync(handle, list_num, hixl_descs.data(), timeout_ms);
}

Status UbClientTransport::CheckSubReqStatus(const SubReq &sub, TransferStatus &sub_status) {
  auto it = handles_.find(sub.type);
  HIXL_CHK_BOOL_RET_STATUS(it != handles_.end(), FAILED,
                           "[UbClientTransport] Requested communication type:%s is unavailable, "
                           "local_engine:%s, remote_engine:%s",
                           CommTypeToString(sub.type), local_engine_.c_str(), remote_engine_.c_str());
  HixlCompleteStatus cs = HIXL_COMPLETE_STATUS_WAITING;
  HIXL_CHK_STATUS_RET(HixlCSClientQueryCompleteStatus(it->second, sub.req, &cs),
                      "[UbClientTransport] query complete status failed, handle:%p", sub.req);
  sub_status = ToTransferStatus(cs);
  return SUCCESS;
}

std::vector<CommType> UbClientTransport::CollectMissingTypesLocked(
    const std::map<CommType, std::vector<TransferOpDesc>> &table) const {
  std::vector<CommType> missing;
  if (!lazy_mode_) {
    return missing;
  }
  for (const auto &entry : table) {
    if (connected_types_.count(entry.first) == 0U) {
      missing.push_back(entry.first);
    }
  }
  return missing;
}

Status UbClientTransport::CheckTypesConnectedLocked(const std::map<CommType, std::vector<TransferOpDesc>> &table,
                                                    const char *op) const {
  if (!lazy_mode_) {
    return SUCCESS;
  }
  for (const auto &entry : table) {
    HIXL_CHK_BOOL_RET_STATUS(
        connected_types_.count(entry.first) != 0U, NOT_CONNECTED,
        "[UbClientTransport] Link disconnected before %s submit, comm_type:%s, connected_types:[%s], "
        "local_engine:%s, remote_engine:%s",
        op, CommTypeToString(entry.first), BuildConnectedCommTypes(connected_types_).c_str(), local_engine_.c_str(),
        remote_engine_.c_str());
  }
  return SUCCESS;
}

PartialSubmitDrainResult UbClientTransport::DrainSubReqSpan(SubReq *subs, size_t count, uint32_t timeout_ms) {
  const PartialSubmitDrainResult drain_ret =
      DrainPartialSubmitLoop(timeout_ms, [this, subs, count](bool &any_waiting, bool &any_query_failed) {
        for (size_t i = 0U; i < count; ++i) {
          SubReq &sub = subs[i];
          if (sub.status != TransferStatus::WAITING || sub.req == nullptr) {
            continue;
          }
          TransferStatus sub_status = TransferStatus::FAILED;
          const Status ret = CheckSubReqStatus(sub, sub_status);
          if (ret != SUCCESS) {
            sub.status = TransferStatus::FAILED;
            sub.error = ret;
            any_query_failed = true;
            HIXL_LOGE(ret, "[UbClientTransport] drain sub-req query failed, comm_type:%s, req:%p",
                      CommTypeToString(sub.type), sub.req);
          } else if (sub_status == TransferStatus::WAITING) {
            any_waiting = true;
          } else {
            sub.status = sub_status;
          }
        }
      });
  if (drain_ret == PartialSubmitDrainResult::kTimedOut) {
    HIXL_LOGE(TIMEOUT, "[UbClientTransport] drain submitted sub-requests timed out, timeout_ms:%u", timeout_ms);
  }
  return drain_ret;
}

Status UbClientTransport::DrainPartialSubReqs(SubReq *subs, size_t count, Status err, uint32_t timeout_ms) {
  if (count == 0U) {
    return err;
  }
  const PartialSubmitDrainResult drain_ret = DrainSubReqSpan(subs, count, timeout_ms);
  if (drain_ret != PartialSubmitDrainResult::kDrained) {
    const Status escalated = EscalatePartialSubmitError(err, drain_ret);
    HIXL_LOGE(escalated, "[UbClientTransport] failed to drain %zu submitted sub-requests after error:%u, drain_ret:%u",
              count, static_cast<uint32_t>(err), static_cast<uint32_t>(drain_ret));
    return escalated;
  }
  return err;
}

Status UbClientTransport::SubmitAndRecordAsyncTable(const std::map<CommType, std::vector<TransferOpDesc>> &table,
                                                    TransferOp operation, TransferReq token, TransferReq &req) {
  HIXL_CHK_BOOL_RET_STATUS(table.size() <= kMaxUbCommTypes, PARAM_INVALID,
                           "[UbClientTransport] async submit table size:%zu exceeds max:%zu", table.size(),
                           kMaxUbCommTypes);
  SubReqList sub_reqs;
  sub_reqs.reserve(table.size());
  for (const auto &[type, descs] : table) {
    SubReq sub{};
    sub.type = type;
    const Status ret = SubmitDescsForType(type, descs, (operation != WRITE), 0U, true, sub.req);
    if (ret != SUCCESS) {
      if (sub.req != nullptr) {
        sub_reqs.push_back(sub);
      }
      HIXL_LOGE(ret, "[UbClientTransport] async submit failed for type:%s", CommTypeToString(type));
      return DrainPartialSubReqs(sub_reqs.data(), sub_reqs.size(), ret, kPartialSubmitDrainTimeoutMs);
    }
    sub_reqs.push_back(sub);
  }
  std::array<SubReq, kMaxUbCommTypes> submitted_snapshot{};
  const size_t snapshot_count = std::min(sub_reqs.size(), kMaxUbCommTypes);
  for (size_t i = 0U; i < snapshot_count; ++i) {
    submitted_snapshot[i] = sub_reqs[i];
  }
  const Status insert_ret = async_workers_.Insert(token, std::move(sub_reqs));
  if (insert_ret != SUCCESS) {
    HIXL_LOGE(insert_ret, "[UbClientTransport] failed to record async sub requests, req:%p", token);
    return DrainPartialSubReqs(submitted_snapshot.data(), snapshot_count, insert_ret, kPartialSubmitDrainTimeoutMs);
  }
  req = token;
  return SUCCESS;
}

Status UbClientTransport::TransferAsync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                        TransferReq &req) {
  std::map<CommType, std::vector<TransferOpDesc>> table;
  HIXL_CHK_STATUS_RET(ClassifyTransfers(op_descs, table),
                      "[UbClientTransport] async transfer classify failed, local_engine:%s, remote_engine:%s, "
                      "op_descs size:%zu",
                      local_engine_.c_str(), remote_engine_.c_str(), op_descs.size());
  HIXL_CHK_BOOL_RET_STATUS(!table.empty(), PARAM_INVALID,
                           "[UbClientTransport] SubmitAsync failed, no sub request submitted");

  // Hold handle_mutex_ in shared mode across lazy check, CS submission, and bookkeeping so Disconnect/Finalize
  // wait for in-flight submissions, while concurrent submits, sync transfers, and polls proceed in parallel.
  std::shared_lock<std::shared_mutex> handle_lock(handle_mutex_);
  const std::vector<CommType> missing = CollectMissingTypesLocked(table);
  if (!missing.empty()) {
    handle_lock.unlock();
    HIXL_CHK_STATUS_RET(
        EnsureLinksConnected(missing, connect_timeout_ms_),
        "[UbClientTransport] EnsureLinksConnected failed before async submit, local_engine:%s, remote_engine:%s",
        local_engine_.c_str(), remote_engine_.c_str());
    handle_lock.lock();
    const Status conn_ret = CheckTypesConnectedLocked(table, "async");
    if (conn_ret != SUCCESS) {
      return conn_ret;
    }
  }
  TransferReq token = nullptr;
  HIXL_CHK_STATUS_RET(TransferRequestManager::AllocateId(token),
                      "[UbClientTransport] failed to allocate async transfer request token, local_engine:%s, "
                      "remote_engine:%s",
                      local_engine_.c_str(), remote_engine_.c_str());
  return SubmitAndRecordAsyncTable(table, operation, token, req);
}

Status UbClientTransport::TransferSync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                       uint32_t timeout_ms) {
  std::map<CommType, std::vector<TransferOpDesc>> table;
  HIXL_CHK_STATUS_RET(ClassifyTransfers(op_descs, table),
                      "[UbClientTransport] sync transfer classify failed, local_engine:%s, remote_engine:%s, "
                      "op_descs size:%zu",
                      local_engine_.c_str(), remote_engine_.c_str(), op_descs.size());

  const auto sync_start = std::chrono::steady_clock::now();
  // Shared handle_mutex_ serializes only against lifecycle Disconnect/Finalize while allowing concurrent transfers.
  std::shared_lock<std::shared_mutex> handle_lock(handle_mutex_);
  const std::vector<CommType> missing = CollectMissingTypesLocked(table);
  if (!missing.empty()) {
    handle_lock.unlock();
    uint32_t remaining_ms = 0;
    HIXL_CHK_STATUS_RET(ComputeRemainingMs(sync_start, timeout_ms, remaining_ms),
                        "[UbClientTransport] ComputeRemainingMs failed, timeout:%u ms", timeout_ms);
    HIXL_CHK_STATUS_RET(
        EnsureLinksConnected(missing, remaining_ms),
        "[UbClientTransport] EnsureLinksConnected failed before sync submit, local_engine:%s, remote_engine:%s",
        local_engine_.c_str(), remote_engine_.c_str());
    handle_lock.lock();
    const Status conn_ret = CheckTypesConnectedLocked(table, "sync");
    if (conn_ret != SUCCESS) {
      return conn_ret;
    }
  }
  for (const auto &[type, descs] : table) {
    uint32_t remaining_ms = 0;
    HIXL_CHK_STATUS_RET(ComputeRemainingMs(sync_start, timeout_ms, remaining_ms),
                        "[UbClientTransport] ComputeRemainingMs failed, timeout:%u ms", timeout_ms);
    TransferReq sub_req = nullptr;
    HIXL_CHK_STATUS_RET(SubmitDescsForType(type, descs, (operation != WRITE), remaining_ms, false, sub_req),
                        "[UbClientTransport] sync submit failed for type:%s, desc_count:%zu, timeout:%u ms",
                        CommTypeToString(type), descs.size(), remaining_ms);
  }
  return SUCCESS;
}

Status UbClientTransport::PollSubReqs(SubReqList &sub_reqs, TransferStatus &status) {
  bool any_waiting = false;
  for (auto &sub : sub_reqs) {
    if (sub.status != TransferStatus::WAITING) {
      continue;
    }
    TransferStatus sub_status = TransferStatus::FAILED;
    const Status ret = CheckSubReqStatus(sub, sub_status);
    if (ret != SUCCESS) {
      sub.status = TransferStatus::FAILED;
      sub.error = ret;
      continue;
    }
    if (sub_status == TransferStatus::WAITING) {
      any_waiting = true;
      continue;
    }
    sub.status = sub_status;
  }
  if (any_waiting) {
    status = TransferStatus::WAITING;
    return SUCCESS;
  }
  Status first_error = SUCCESS;
  TransferStatus terminal_status = TransferStatus::COMPLETED;
  for (const auto &sub : sub_reqs) {
    if (first_error == SUCCESS && sub.error != SUCCESS) {
      first_error = sub.error;
    }
    if (sub.status == TransferStatus::TIMEOUT) {
      terminal_status = TransferStatus::TIMEOUT;
    } else if (sub.status == TransferStatus::FAILED && terminal_status == TransferStatus::COMPLETED) {
      terminal_status = TransferStatus::FAILED;
    }
  }
  if (first_error != SUCCESS) {
    status = (terminal_status == TransferStatus::TIMEOUT) ? TransferStatus::TIMEOUT : TransferStatus::FAILED;
    return first_error;
  }
  status = terminal_status;
  return SUCCESS;
}

Status UbClientTransport::GetTransferStatus(const TransferReq &req, TransferStatus &status) {
  std::shared_lock<std::shared_mutex> handle_lock(handle_mutex_);
  using PollState = AsyncRequestTable<SubReqList>::PollState;
  auto lease = async_workers_.BeginPoll(req);
  if (lease.State() == PollState::kEmpty) {
    HIXL_LOGE(FAILED, "[UbClientTransport] GetTransferStatus failed, no transfer tasks in progress, req:%p", req);
    status = TransferStatus::FAILED;
    return FAILED;
  }
  if (lease.State() == PollState::kNotFound) {
    HIXL_LOGE(PARAM_INVALID, "[UbClientTransport] GetTransferStatus failed, invalid req:%p", req);
    status = TransferStatus::FAILED;
    return PARAM_INVALID;
  }
  if (lease.State() == PollState::kAlreadyPolling) {
    status = TransferStatus::WAITING;
    return SUCCESS;
  }
  // 终态缓存：已终态子请求不再下查（CS 层首查终态即释放句柄，重查将触碰已释放内存）
  // Exclusive polling ownership allows mutating lease.Value() in place.
  const Status ret = PollSubReqs(lease.Value(), status);
  if (ret != SUCCESS || status != TransferStatus::WAITING) {
    if (ret == SUCCESS && status != TransferStatus::COMPLETED) {
      HIXL_LOGE(FAILED, "UbClientTransport GetTransferStatus failed, sub-request status:%d, req:%p",
                static_cast<int32_t>(status), req);
    } else if (ret == SUCCESS) {
      HIXL_LOGD("UbClientTransport GetTransferStatus completed, req:%p", req);
    }
    lease.MarkTerminal();
    return ret;
  }
  HIXL_LOGD("UbClientTransport GetTransferStatus waiting, req:%p", req);
  return SUCCESS;
}

Status UbClientTransport::Finalize() {
  {
    // Hold handle_mutex_ and mem_handle_mutex_ exclusively so all in-flight TransferAsync/TransferSync/
    // GetTransferStatus finish before clearing state, unregistering mem, and destroying handles.
    std::scoped_lock lock(handle_mutex_, mem_handle_mutex_);
    ClearTransferStateLocked();
    // 须在销毁句柄前逐个注销内存，避免泄漏对端注册
    UnregisterAllMemLocked();
    DestroyHandlesLocked();
    connected_types_.clear();
  }
  {
    std::unique_lock<std::shared_mutex> lock(local_seg_mutex_);
    local_segments_.clear();
  }
  {
    std::unique_lock<std::shared_mutex> lock(remote_seg_mutex_);
    remote_segments_.clear();
  }
  return SUCCESS;
}

void UbClientTransport::Dump(const char *reason, DumpLogLevel level) const {
  struct DumpLink {
    CommType type;
    HixlClientHandle handle;
    bool connected;
    std::string local_endpoint;
    std::string remote_endpoint;
  };
  std::vector<DumpLink> links;
  size_t handle_count = 0;
  size_t connected_type_count = 0;
  size_t complete_req_count = 0;
  size_t local_segment_count = 0;
  size_t remote_segment_count = 0;
  {
    std::shared_lock<std::shared_mutex> lock(handle_mutex_);
    for (const auto &[type, type_handles] : GetAllLinkHandles()) {
      auto pair_it = link_pairs_.find(type);
      const bool connected = connected_types_.count(type) != 0U;
      const std::string local_endpoint = pair_it == link_pairs_.end() ? "" : pair_it->second.local.ToString();
      const std::string remote_endpoint = pair_it == link_pairs_.end() ? "" : pair_it->second.remote.ToString();
      handle_count += type_handles.size();
      for (HixlClientHandle handle : type_handles) {
        links.push_back({type, handle, connected, local_endpoint, remote_endpoint});
      }
    }
    connected_type_count = connected_types_.size();
  }
  complete_req_count = async_workers_.Size();
  {
    std::shared_lock<std::shared_mutex> lock(local_seg_mutex_);
    local_segment_count = local_segments_.size();
  }
  {
    std::shared_lock<std::shared_mutex> lock(remote_seg_mutex_);
    remote_segment_count = remote_segments_.size();
  }
  LogUbDumpSummary(level, reason, local_engine_, remote_engine_, handle_count, connected_type_count, lazy_mode_,
                   complete_req_count, local_segment_count, remote_segment_count);
  for (const auto &link : links) {
    LogUbDumpLink(level, reason, local_engine_, remote_engine_, link.type, link.handle, link.connected,
                  link.local_endpoint, link.remote_endpoint);
  }
}

Status UbClientTransport::ClassifyTransfers(const std::vector<TransferOpDesc> &op_descs,
                                            std::map<CommType, std::vector<TransferOpDesc>> &table) const {
  std::shared_lock<std::shared_mutex> local_lock(local_seg_mutex_);
  std::shared_lock<std::shared_mutex> remote_lock(remote_seg_mutex_);
  for (const auto &op : op_descs) {
    uint64_t local_end = 0U;
    uint64_t remote_end = 0U;
    HIXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(op.local_addr, op.len, local_end), PARAM_INVALID,
                             "Local memory range overflow: start:0x%lx, len:0x%lx bytes, "
                             "valid address space:[0x0, 0xffffffffffffffff]",
                             op.local_addr, op.len);
    HIXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(op.remote_addr, op.len, remote_end), PARAM_INVALID,
                             "Remote memory range overflow: start:0x%lx, len:0x%lx bytes, "
                             "valid address space:[0x0, 0xffffffffffffffff]",
                             op.remote_addr, op.len);
    MemType local_mem_type = MEM_DEVICE;
    HIXL_CHK_BOOL_RET_STATUS(
        GetMemType(local_segments_, op.local_addr, op.len, local_mem_type) == SUCCESS, PARAM_INVALID,
        "Local memory range is not registered before connection, start:0x%lx, end:0x%lx", op.local_addr, local_end);
    MemType remote_mem_type = MEM_DEVICE;
    HIXL_CHK_BOOL_RET_STATUS(
        GetMemType(remote_segments_, op.remote_addr, op.len, remote_mem_type) == SUCCESS, PARAM_INVALID,
        "Remote memory range is not registered before connection, start:0x%lx, end:0x%lx", op.remote_addr, remote_end);
    CommType ct = (local_mem_type == MEM_DEVICE)
                      ? ((remote_mem_type == MEM_DEVICE) ? CommType::COMM_TYPE_UB_D2D : CommType::COMM_TYPE_UB_D2H)
                      : ((remote_mem_type == MEM_DEVICE) ? CommType::COMM_TYPE_UB_H2D : CommType::COMM_TYPE_UB_H2H);
    table[ct].push_back(op);
  }
  return SUCCESS;
}

Status UbClientTransport::GetMemType(const std::vector<SegmentPtr> &segments, uintptr_t addr, size_t len,
                                     MemType &mem_type) const {
  for (const auto &seg : segments) {
    if (seg->Contains(addr, addr + len)) {
      mem_type = seg->GetMemType();
      return SUCCESS;
    }
  }
  return PARAM_INVALID;
}

}  // namespace hixl
