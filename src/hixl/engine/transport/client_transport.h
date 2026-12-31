/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_CLIENT_TRANSPORT_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_CLIENT_TRANSPORT_H_

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>
#include "cs/hixl_cs.h"
#include "common/hixl_checker.h"
#include "common/hixl_inner_types.h"

namespace hixl {
enum class DumpLogLevel : uint32_t { EVENT = 0U, ERROR = 1U };

constexpr uint32_t kPartialSubmitDrainTimeoutMs = 5000U;
constexpr uint32_t kPartialSubmitDrainPollUs = 10U;

enum class PartialSubmitDrainResult : uint8_t { kDrained = 0U, kQueryFailed = 1U, kTimedOut = 2U };

template <typename StepFn>
PartialSubmitDrainResult DrainPartialSubmitLoop(uint32_t timeout_ms, StepFn &&step) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  bool any_query_failed = false;
  bool timed_out = false;
  while (!timed_out) {
    bool any_pending = false;
    step(any_pending, any_query_failed);
    if (!any_pending) {
      return any_query_failed ? PartialSubmitDrainResult::kQueryFailed : PartialSubmitDrainResult::kDrained;
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      timed_out = true;
    } else {
      std::this_thread::sleep_for(std::chrono::microseconds(kPartialSubmitDrainPollUs));
    }
  }
  return PartialSubmitDrainResult::kTimedOut;
}

inline Status EscalatePartialSubmitError(Status err, PartialSubmitDrainResult drain_ret) {
  if (drain_ret == PartialSubmitDrainResult::kDrained) {
    return err;
  }
  if (IsCallerTransferResult(err) || err == PARAM_INVALID) {
    return (drain_ret == PartialSubmitDrainResult::kTimedOut) ? TIMEOUT : FAILED;
  }
  return err;
}

inline TransferStatus ToTransferStatus(HixlCompleteStatus cs) {
  switch (cs) {
    case HIXL_COMPLETE_STATUS_WAITING:
      return TransferStatus::WAITING;
    case HIXL_COMPLETE_STATUS_COMPLETED:
      return TransferStatus::COMPLETED;
    case HIXL_COMPLETE_STATUS_TIMEOUT:
      return TransferStatus::TIMEOUT;
    default:
      return TransferStatus::FAILED;
  }
}

class IClientTransport {
 public:
  virtual ~IClientTransport() = default;

  virtual Status Connect(uint32_t timeout_ms) = 0;
  // Whether the leaf currently holds a connected link, as far as the leaf can tell: it mirrors the result of
  // its last Connect/Disconnect. The route layer consults it before trusting its own connected flag, so a
  // link that went down behind the route layer is reconnected. A transport that does not implement it counts
  // as not connected, which only costs an idempotent Connect.
  virtual bool IsConnected() const {
    return false;
  }
  // Reconnects DOWN routes this transport owns whose probe is due. A leaf transport owns no routes and succeeds
  // without doing anything; only a routing transport overrides it.
  virtual Status RecoverRoutes() {
    return SUCCESS;
  }
  // 只拆传输通道（hcomm channel 句柄），endpoint 与已注册内存保留；之后可再次 Connect。
  virtual Status Disconnect() = 0;
  virtual Status RegisterMem(const MemHandleInfo &mem_info) = 0;
  virtual Status DeregisterMem(MemHandle mem_handle) = 0;
  // Import peer-exported descriptors incrementally; no connect, no rebuild.
  // mem_json is the JSON text of an md "mem" array; timeout_ms bounds the control-plane request that refreshes
  // remote state after the import.
  virtual Status ImportRemoteMem(const std::string &mem_json, uint32_t timeout_ms) = 0;
  virtual Status TransferAsync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation, TransferReq &req) = 0;
  virtual Status TransferSync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                              uint32_t timeout_ms) = 0;
  virtual Status GetTransferStatus(const TransferReq &req, TransferStatus &status) = 0;
  virtual Status Finalize() = 0;
  virtual void Dump(const char *reason, DumpLogLevel level = DumpLogLevel::EVENT) const = 0;
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_CLIENT_TRANSPORT_H_
