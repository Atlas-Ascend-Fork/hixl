/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/transport/direct_client_transport.h"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include "cs/hixl_cs_inner.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "engine/session/transfer_request_manager.h"
#include "common/transfer_config.h"
#include "common/hixl_utils.h"
#include "engine/transport/client_transport_config_helper.h"
#include "engine/endpoint_generator/endpoint_generator.h"

namespace hixl {
DirectClientTransport::DirectClientTransport(HixlClientHandle handle, const std::string &local_engine,
                                             const std::string &remote_engine, const EndpointPair &pair)
    : handle_(handle), local_engine_(local_engine), remote_engine_(remote_engine), pair_(pair) {}

Status DirectClientTransport::Create(const TransportSessionArgs &args, const TransportRouteSpec &spec,
                                     std::unique_ptr<DirectClientTransport> &out) {
  const auto &pair = spec.pairs[0];
  // HCCS and fabric mem both drive a fixed-size queue whose depth is bounded by
  // kMaxFixedQueueTransferCountPerBatch, so the per-batch descriptor count must stay inside that budget.
  if (pair.local.protocol == kProtocolHccs || pair.local.protocol == kProtocolPcie ||
      pair.type == CommType::COMM_TYPE_UBMEM) {
    HIXL_CHK_BOOL_RET_STATUS(args.MaxTransferCountPerBatch() <= kMaxFixedQueueTransferCountPerBatch, PARAM_INVALID,
                             "max_transfer_count_per_batch=%u exceeds %s range [1, %u]",
                             args.MaxTransferCountPerBatch(), CommTypeToString(pair.type),
                             kMaxFixedQueueTransferCountPerBatch);
  }
  EndpointDesc local_endpoint{};
  EndpointDesc remote_endpoint{};
  HIXL_CHK_STATUS_RET(EndpointGenerator::ConvertToEndpointDesc(pair.local, local_endpoint),
                      "DirectClientTransport convert local endpoint failed, local_engine:%s, remote_engine:%s",
                      args.local_engine.c_str(), args.remote_engine.c_str());
  HIXL_CHK_STATUS_RET(EndpointGenerator::ConvertToEndpointDesc(pair.remote, remote_endpoint),
                      "DirectClientTransport convert remote endpoint failed, local_engine:%s, remote_engine:%s",
                      args.local_engine.c_str(), args.remote_engine.c_str());
  HixlClientDesc desc{};
  desc.server_ip = args.server_ip.c_str();
  desc.server_port = args.server_port;
  desc.local_endpoint = &local_endpoint;
  desc.remote_endpoint = &remote_endpoint;
  desc.tc = args.rdma_tc.value_or(kRdmaTrafficClass);
  desc.sl = args.rdma_sl.value_or(kRdmaServiceLevel);
  HixlClientHandle handle = nullptr;
  HixlClientConfig config{};
  const std::string global_resource_config = ClientTransportConfigHelper::BuildGlobalResourceConfig(args);
  if (!global_resource_config.empty()) {
    config.global_resource_config = global_resource_config.c_str();
  }
  HIXL_CHK_STATUS_RET(HixlCSClientCreate(&desc, &config, &handle), "HixlCSClientCreate failed for type %s",
                      CommTypeToString(pair.type));
  out = MakeUnique<DirectClientTransport>(handle, args.local_engine, args.remote_engine, pair);
  HIXL_CHECK_NOTNULL(out, "DirectClientTransport create failed, local_engine:%s, remote_engine:%s",
                     args.local_engine.c_str(), args.remote_engine.c_str());
  return SUCCESS;
}

Status DirectClientTransport::Connect(uint32_t timeout_ms) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  if (is_connected_) {
    HIXL_LOGW("DirectClientTransport already connected, local_engine:%s, remote_engine:%s", local_engine_.c_str(),
              remote_engine_.c_str());
    return ALREADY_CONNECTED;
  }
  Status ret = static_cast<Status>(HixlCSClientConnect(handle_, timeout_ms));
  if (ret == SUCCESS) {
    is_connected_ = true;
  } else {
    HIXL_LOGE(ret, "DirectClientTransport connect failed, local_engine:%s, remote_engine:%s, timeout:%u ms, ret:%u",
              local_engine_.c_str(), remote_engine_.c_str(), timeout_ms, static_cast<uint32_t>(ret));
  }
  return ret;
}

bool DirectClientTransport::IsConnected() const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return is_connected_;
}

Status DirectClientTransport::Disconnect() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  Status ret = SUCCESS;
  if (is_connected_) {
    ret = static_cast<Status>(HixlCSClientDisconnect(handle_));
    is_connected_ = false;
  }
  // The channel released every in-flight completion handle, so the local request table drops them as well;
  // a link that is already down may still have left entries behind.
  complete_handles_.Clear();
  return ret;
}

Status DirectClientTransport::RegisterMem(const MemHandleInfo &mem_info) {
  if (mem_info.mem.local_only && (pair_.type == CommType::COMM_TYPE_HCCS || pair_.type == CommType::COMM_TYPE_PCIE ||
                                  pair_.type == CommType::COMM_TYPE_UBMEM)) {
    HIXL_LOGI(
        "[DirectClientTransport] Skip client mem registration for hccs/pcie/ubmem local_only=true, "
        "mem_handle:%p, addr:0x%lx",
        mem_info.mem_handle, mem_info.mem.addr);
    return SUCCESS;
  }
  CommMem hccl_mem{};
  hccl_mem.type = (mem_info.type == MemType::MEM_DEVICE) ? COMM_MEM_TYPE_DEVICE : COMM_MEM_TYPE_HOST;
  hccl_mem.addr = reinterpret_cast<void *>(mem_info.mem.addr);
  hccl_mem.size = mem_info.mem.len;

  std::unique_lock<std::shared_mutex> lock(mutex_);
  if (handle_to_mem_handle_.find(mem_info.mem_handle) != handle_to_mem_handle_.end()) {
    return SUCCESS;
  }
  MemHandle mem_handle = nullptr;
  HIXL_CHK_STATUS_RET(HixlCSClientRegMem(handle_, nullptr, &hccl_mem, &mem_handle),
                      "DirectClientTransport register memory failed, addr:0x%lx, len:%zu bytes, type:%d, "
                      "mem_handle:%p",
                      mem_info.mem.addr, mem_info.mem.len, static_cast<int32_t>(mem_info.type), mem_info.mem_handle);
  mem_handles_.push_back(mem_handle);
  handle_to_mem_handle_[mem_info.mem_handle] = mem_handle;
  return SUCCESS;
}

Status DirectClientTransport::DeregisterMem(MemHandle mem_handle) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  auto it = handle_to_mem_handle_.find(mem_handle);
  if (it == handle_to_mem_handle_.end()) {
    return SUCCESS;
  }
  MemHandle cs_mem_handle = it->second;
  HIXL_CHK_STATUS_RET(HixlCSClientUnregMem(handle_, cs_mem_handle),
                      "Call api:HixlCSClientUnregMem failed, mem_handle:%p, handle:%p", mem_handle, cs_mem_handle);
  handle_to_mem_handle_.erase(it);
  auto mh_it = std::find(mem_handles_.begin(), mem_handles_.end(), cs_mem_handle);
  if (mh_it != mem_handles_.end()) {
    mem_handles_.erase(mh_it);
  }
  return SUCCESS;
}

Status DirectClientTransport::ImportRemoteMem(const std::string &mem_json, uint32_t timeout_ms) {
  (void)timeout_ms;
  std::unique_lock<std::shared_mutex> lock(mutex_);
  return static_cast<Status>(HixlCSClientImportRemoteMem(handle_, mem_json));
}

Status DirectClientTransport::TransferAsync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                            TransferReq &req) {
  const uint32_t list_num = static_cast<uint32_t>(op_descs.size());
  std::vector<HixlOneSideOpDesc> hixl_descs(list_num);
  for (size_t i = 0; i < list_num; i++) {
    hixl_descs[i].remote_buf = reinterpret_cast<void *>(op_descs[i].remote_addr);
    hixl_descs[i].local_buf = reinterpret_cast<void *>(op_descs[i].local_addr);
    hixl_descs[i].len = op_descs[i].len;
  }
  TransferReq token = nullptr;
  HIXL_CHK_STATUS_RET(TransferRequestManager::AllocateId(token),
                      "[DirectClientTransport] failed to allocate async transfer request id, local_engine:%s, "
                      "remote_engine:%s, list_num:%u",
                      local_engine_.c_str(), remote_engine_.c_str(), list_num);
  CompleteHandle complete_handle = nullptr;
  std::shared_lock<std::shared_mutex> lock(mutex_);
  if (operation == WRITE) {
    const Status put_ret = HixlCSClientBatchPutAsync(handle_, list_num, hixl_descs.data(), &complete_handle);
    if (IsCallerTransferResult(put_ret)) {
      return put_ret;  // A full pool or an unsupported direction is returned to the caller.
    }
    HIXL_CHK_STATUS_RET(put_ret,
                        "[DirectClientTransport] BatchPutAsync failed, local_engine:%s, remote_engine:%s, list_num:%u",
                        local_engine_.c_str(), remote_engine_.c_str(), list_num);
  } else {
    const Status get_ret = HixlCSClientBatchGetAsync(handle_, list_num, hixl_descs.data(), &complete_handle);
    if (IsCallerTransferResult(get_ret)) {
      return get_ret;  // A full pool or an unsupported direction is returned to the caller.
    }
    HIXL_CHK_STATUS_RET(get_ret,
                        "[DirectClientTransport] BatchGetAsync failed, local_engine:%s, remote_engine:%s, list_num:%u",
                        local_engine_.c_str(), remote_engine_.c_str(), list_num);
  }
  HIXL_CHK_STATUS_RET(complete_handles_.Insert(token, complete_handle),
                      "[DirectClientTransport] failed to record async transfer request, req:%p, complete_handle:%p, "
                      "local_engine:%s, remote_engine:%s, handle:%p",
                      token, complete_handle, local_engine_.c_str(), remote_engine_.c_str(), handle_);
  req = token;
  return SUCCESS;
}

Status DirectClientTransport::TransferSync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                           uint32_t timeout_ms) {
  const uint32_t list_num = static_cast<uint32_t>(op_descs.size());
  std::vector<HixlOneSideOpDesc> hixl_descs(list_num);
  for (size_t i = 0; i < list_num; i++) {
    hixl_descs[i].remote_buf = reinterpret_cast<void *>(op_descs[i].remote_addr);
    hixl_descs[i].local_buf = reinterpret_cast<void *>(op_descs[i].local_addr);
    hixl_descs[i].len = op_descs[i].len;
  }
  std::shared_lock<std::shared_mutex> lock(mutex_);
  if (operation == WRITE) {
    return static_cast<Status>(HixlCSClientBatchPutSync(handle_, list_num, hixl_descs.data(), timeout_ms));
  }
  return static_cast<Status>(HixlCSClientBatchGetSync(handle_, list_num, hixl_descs.data(), timeout_ms));
}

Status DirectClientTransport::GetTransferStatus(const TransferReq &req, TransferStatus &status) {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  using PollState = AsyncRequestTable<CompleteHandle>::PollState;
  auto lease = complete_handles_.BeginPoll(req);
  if (lease.State() == PollState::kEmpty) {
    HIXL_LOGE(FAILED, "DirectClientTransport GetTransferStatus failed, no transfer tasks in progress, req:%p", req);
    status = TransferStatus::FAILED;
    return FAILED;
  }
  if (lease.State() == PollState::kNotFound) {
    HIXL_LOGE(PARAM_INVALID, "DirectClientTransport GetTransferStatus failed, invalid req:%p", req);
    status = TransferStatus::FAILED;
    return PARAM_INVALID;
  }
  if (lease.State() == PollState::kAlreadyPolling) {
    status = TransferStatus::WAITING;
    return SUCCESS;
  }
  HixlCompleteStatus cs = HIXL_COMPLETE_STATUS_WAITING;
  Status ret = static_cast<Status>(HixlCSClientQueryCompleteStatus(handle_, lease.Value(), &cs));
  if (ret != SUCCESS) {
    status = TransferStatus::FAILED;
    lease.MarkTerminal();
    return ret;
  }
  status = ToTransferStatus(cs);
  if (status == TransferStatus::WAITING) {
    HIXL_LOGD("DirectClientTransport GetTransferStatus waiting, req:%p", req);
    return SUCCESS;
  }
  if (status == TransferStatus::COMPLETED) {
    HIXL_LOGI("DirectClientTransport GetTransferStatus completed, req:%p", req);
  } else {
    HIXL_LOGE(FAILED, "DirectClientTransport GetTransferStatus failed, cs=%d, req:%p", static_cast<int32_t>(cs), req);
  }
  lease.MarkTerminal();
  return SUCCESS;
}

Status DirectClientTransport::Finalize() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  complete_handles_.Clear();
  for (auto &mh : mem_handles_) {
    if (mh != nullptr) {
      HixlCSClientUnregMem(handle_, mh);
    }
  }
  mem_handles_.clear();
  handle_to_mem_handle_.clear();
  if (handle_ != nullptr) {
    HixlCSClientDestroy(handle_);
    handle_ = nullptr;
  }
  is_connected_ = false;
  return SUCCESS;
}

void DirectClientTransport::Dump(const char *reason, DumpLogLevel level) const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  if (level == DumpLogLevel::ERROR) {
    HIXL_LOGE(FAILED,
              "[DirectClientTransport] dump, reason:%s, local_engine:%s, remote_engine:%s, handle:%p, "
              "is_connected:%d, mem_handle_count:%zu, complete_handle_count:%zu, comm_type:%s, "
              "local_endpoint:{%s}, remote_endpoint:{%s}",
              reason, local_engine_.c_str(), remote_engine_.c_str(), handle_, static_cast<int32_t>(is_connected_),
              mem_handles_.size(), complete_handles_.Size(), CommTypeToString(pair_.type),
              pair_.local.ToString().c_str(), pair_.remote.ToString().c_str());
    return;
  }
  HIXL_EVENT(
      "[DirectClientTransport] dump, reason:%s, local_engine:%s, remote_engine:%s, handle:%p, "
      "is_connected:%d, mem_handle_count:%zu, complete_handle_count:%zu, comm_type:%s, "
      "local_endpoint:{%s}, remote_endpoint:{%s}",
      reason, local_engine_.c_str(), remote_engine_.c_str(), handle_, static_cast<int32_t>(is_connected_),
      mem_handles_.size(), complete_handles_.Size(), CommTypeToString(pair_.type), pair_.local.ToString().c_str(),
      pair_.remote.ToString().c_str());
}

}  // namespace hixl
