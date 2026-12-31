/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/transport/direct_multi_channel_transport.h"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include "cs/hixl_cs_inner.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"
#include "engine/transport/client_transport_config_helper.h"

namespace hixl {

DirectMultiChannelTransport::DirectMultiChannelTransport(const std::string &local_engine,
                                                         const std::string &remote_engine, const EndpointPair &pair)
    : local_engine_(local_engine), remote_engine_(remote_engine), pair_(pair) {}

Status DirectMultiChannelTransport::Create(const TransportSessionArgs &args, const TransportRouteSpec &spec,
                                           std::unique_ptr<DirectMultiChannelTransport> &out) {
  const auto &pair = spec.pairs[0];
  EndpointDesc local_endpoint{};
  EndpointDesc remote_endpoint{};
  HixlClientDesc desc{};
  HIXL_CHK_STATUS_RET(ClientTransportConfigHelper::FillClientDesc(args, pair, local_endpoint, remote_endpoint, desc),
                      "DirectMultiChannelTransport fill client desc failed, type:%s", CommTypeToString(pair.type));
  HixlClientConfig config{};
  const std::string global_resource_config = ClientTransportConfigHelper::BuildGlobalResourceConfig(args);
  if (!global_resource_config.empty()) {
    config.global_resource_config = global_resource_config.c_str();
  }
  auto transport = MakeUnique<DirectMultiChannelTransport>(args.local_engine, args.remote_engine, pair);
  HIXL_CHK_BOOL_RET_STATUS(transport != nullptr, FAILED,
                           "DirectMultiChannelTransport create failed: MakeUnique returned nullptr");
  HIXL_CHK_STATUS_RET(
      transport->dispatcher_.CreateHandles(desc, config, args.MultiWorkerNum(), args.MultiChannelSplitBatchSize()),
      "DirectMultiChannelTransport CreateHandles failed for type %s", CommTypeToString(pair.type));
  out = std::move(transport);
  return SUCCESS;
}

Status DirectMultiChannelTransport::DisconnectWorkersLocked(const std::vector<HixlClientHandle> &handles,
                                                            size_t count) {
  Status first_error = SUCCESS;
  for (size_t i = 0U; i < count && i < handles.size(); ++i) {
    const Status ret = static_cast<Status>(HixlCSClientDisconnect(handles[i]));
    if (ret != SUCCESS && first_error == SUCCESS) {
      first_error = ret;
    }
  }
  return first_error;
}

Status DirectMultiChannelTransport::Connect(uint32_t timeout_ms) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  if (is_connected_) {
    HIXL_LOGW("DirectMultiChannelTransport already connected");
    return ALREADY_CONNECTED;
  }
  const auto &handles = dispatcher_.Handles();
  for (size_t i = 0U; i < handles.size(); ++i) {
    const Status ret = static_cast<Status>(HixlCSClientConnect(handles[i], timeout_ms));
    if (ret == SUCCESS) {
      continue;
    }
    HIXL_LOGE(ret,
              "DirectMultiChannelTransport connect failed, local_engine:%s, remote_engine:%s, worker:%zu, "
              "timeout:%u ms, ret:%u",
              local_engine_.c_str(), remote_engine_.c_str(), i, timeout_ms, static_cast<uint32_t>(ret));
    // A later worker refused the connection: release the workers this call already connected.
    DisconnectWorkersLocked(handles, i);
    return ret;
  }
  is_connected_ = true;
  return SUCCESS;
}

bool DirectMultiChannelTransport::IsConnected() const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return is_connected_;
}

Status DirectMultiChannelTransport::Disconnect() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  // A failed reconnect leaves entries behind as well, so the request table is dropped whether or not the
  // workers are connected.
  dispatcher_.ReleaseInflightRequests();
  if (!is_connected_) {
    return SUCCESS;
  }
  Status first_error = DisconnectWorkersLocked(dispatcher_.Handles(), dispatcher_.Handles().size());
  is_connected_ = false;
  return first_error;
}

Status DirectMultiChannelTransport::RegisterMem(const MemHandleInfo &mem_info) {
  CommMem hccl_mem{};
  hccl_mem.type = (mem_info.type == MemType::MEM_DEVICE) ? COMM_MEM_TYPE_DEVICE : COMM_MEM_TYPE_HOST;
  hccl_mem.addr = reinterpret_cast<void *>(mem_info.mem.addr);
  hccl_mem.size = mem_info.mem.len;

  std::unique_lock<std::shared_mutex> lock(mutex_);
  if (handle_to_mem_handles_.find(mem_info.mem_handle) != handle_to_mem_handles_.end()) {
    return SUCCESS;
  }
  const size_t rollback_start = mem_handles_.size();
  auto rollback_fn = [this, rollback_start]() {
    while (mem_handles_.size() > rollback_start) {
      auto &[h, mh] = mem_handles_.back();
      HixlCSClientUnregMem(h, mh);
      mem_handles_.pop_back();
    }
  };
  HIXL_DISMISSABLE_GUARD(rollback, rollback_fn);
  for (HixlClientHandle handle : dispatcher_.Handles()) {
    MemHandle mem_handle = nullptr;
    Status ret = HixlCSClientRegMem(handle, nullptr, &hccl_mem, &mem_handle);
    HIXL_CHK_STATUS_RET(ret, "DirectMultiChannelTransport register memory failed, addr:0x%lx, len:%zu bytes",
                        mem_info.mem.addr, mem_info.mem.len);
    mem_handles_.push_back({handle, mem_handle});
  }
  handle_to_mem_handles_[mem_info.mem_handle] = std::vector<std::pair<HixlClientHandle, MemHandle>>(
      mem_handles_.begin() + static_cast<std::ptrdiff_t>(rollback_start), mem_handles_.end());
  HIXL_DISMISS_GUARD(rollback);
  return SUCCESS;
}

Status DirectMultiChannelTransport::UnregOneMemHandle(HixlClientHandle handle, MemHandle mh,
                                                      MemHandle mem_handle) const {
  HIXL_CHK_STATUS_RET(HixlCSClientUnregMem(handle, mh),
                      "Call api:HixlCSClientUnregMem failed, mem_handle:%p, client_handle:%p, cs_mem_handle:%p",
                      mem_handle, handle, mh);
  return SUCCESS;
}

void DirectMultiChannelTransport::EraseMemHandle(HixlClientHandle handle, MemHandle mh) {
  auto mh_it = std::find(mem_handles_.begin(), mem_handles_.end(), std::make_pair(handle, mh));
  if (mh_it != mem_handles_.end()) {
    mem_handles_.erase(mh_it);
  }
}

Status DirectMultiChannelTransport::DeregisterMem(MemHandle mem_handle) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  auto it = handle_to_mem_handles_.find(mem_handle);
  if (it == handle_to_mem_handles_.end()) {
    return SUCCESS;
  }
  Status first_err = SUCCESS;
  std::vector<std::pair<HixlClientHandle, MemHandle>> remaining;
  for (const auto &entry : it->second) {
    const Status ret = UnregOneMemHandle(entry.first, entry.second, mem_handle);
    if (ret != SUCCESS) {
      if (first_err == SUCCESS) {
        first_err = ret;
      }
      remaining.push_back(entry);
      continue;
    }
    EraseMemHandle(entry.first, entry.second);
  }
  if (first_err != SUCCESS) {
    it->second = std::move(remaining);
  }
  HIXL_CHK_BOOL_RET_STATUS(
      first_err == SUCCESS, first_err,
      "[DirectMultiChannelTransport] DeregisterMem partial failure, mem_handle:%p, remaining_channels:%zu", mem_handle,
      it->second.size());
  handle_to_mem_handles_.erase(it);
  return SUCCESS;
}

Status DirectMultiChannelTransport::ImportRemoteMem(const std::string &mem_json, uint32_t timeout_ms) {
  (void)timeout_ms;
  std::unique_lock<std::shared_mutex> lock(mutex_);
  HIXL_CHK_BOOL_RET_STATUS(is_connected_, NOT_CONNECTED,
                           "[DirectMultiChannelTransport] ImportRemoteMem: not connected, local_engine:%s, "
                           "remote_engine:%s",
                           local_engine_.c_str(), remote_engine_.c_str());
  // Each channel keeps only the descriptors of its own peer endpoint; a repeated import is idempotent.
  Status first_error = SUCCESS;
  for (const auto handle : dispatcher_.Handles()) {
    const Status ret = static_cast<Status>(HixlCSClientImportRemoteMem(handle, mem_json));
    if (ret != SUCCESS && first_error == SUCCESS) {
      first_error = ret;
    }
  }
  return first_error;
}

Status DirectMultiChannelTransport::TransferAsync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                                  TransferReq &req) {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return dispatcher_.Submit(op_descs, (operation != WRITE), 0U, MultiChannelDispatcher::SubmitMode::ASYNC, &req);
}

Status DirectMultiChannelTransport::TransferSync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                                 uint32_t timeout_ms) {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return dispatcher_.Submit(op_descs, (operation != WRITE), timeout_ms, MultiChannelDispatcher::SubmitMode::SYNC,
                            nullptr);
}

Status DirectMultiChannelTransport::GetTransferStatus(const TransferReq &req, TransferStatus &status) {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return dispatcher_.CheckStatus(req, status);
}

Status DirectMultiChannelTransport::Finalize() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  dispatcher_.Reset();
  for (auto &[handle, mh] : mem_handles_) {
    if (mh != nullptr) {
      HixlCSClientUnregMem(handle, mh);
    }
  }
  mem_handles_.clear();
  handle_to_mem_handles_.clear();
  dispatcher_.DestroyHandles();
  is_connected_ = false;
  return SUCCESS;
}

void DirectMultiChannelTransport::Dump(const char *reason, DumpLogLevel level) const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  const char *comm_type = CommTypeToString(pair_.type);
  const std::string local_endpoint = pair_.local.ToString();
  const std::string remote_endpoint = pair_.remote.ToString();
  for (size_t i = 0U; i < dispatcher_.Handles().size(); ++i) {
    if (level == DumpLogLevel::ERROR) {
      HIXL_LOGE(FAILED,
                "[DirectMultiChannelTransport] dump, reason:%s, local_engine:%s, remote_engine:%s, handle:%p, "
                "is_connected:%d, mem_handle_count:%zu, worker_count:%zu, comm_type:%s, "
                "local_endpoint:{%s}, remote_endpoint:{%s}",
                reason, local_engine_.c_str(), remote_engine_.c_str(), dispatcher_.Handles()[i],
                static_cast<int32_t>(is_connected_), mem_handles_.size(), dispatcher_.Handles().size(), comm_type,
                local_endpoint.c_str(), remote_endpoint.c_str());
      continue;
    }
    HIXL_EVENT(
        "[DirectMultiChannelTransport] dump, reason:%s, local_engine:%s, remote_engine:%s, handle:%p, "
        "is_connected:%d, mem_handle_count:%zu, worker_count:%zu, comm_type:%s, "
        "local_endpoint:{%s}, remote_endpoint:{%s}",
        reason, local_engine_.c_str(), remote_engine_.c_str(), dispatcher_.Handles()[i],
        static_cast<int32_t>(is_connected_), mem_handles_.size(), dispatcher_.Handles().size(), comm_type,
        local_endpoint.c_str(), remote_endpoint.c_str());
  }
}

}  // namespace hixl
