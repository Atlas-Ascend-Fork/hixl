/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_TRANSFER_ROUTER_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_TRANSFER_ROUTER_H_

#include <cstdint>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "engine/routing/route_group.h"

namespace hixl {
// Forwards every transfer to the one ACTIVE route of the group and re-submits a failed transfer on the failover
// chain. With failover off the failure goes straight back to the caller.
// Concurrency contract: route-group lifecycle mutations (Connect/Disconnect/Finalize/ImportRemoteMem/RecoverRoutes)
// require exclusive HixlClient::mutex_; concurrent data-plane calls run under shared HixlClient::mutex_ and
// serialize failover-mode state via failover_mutex_.
class TransferRouter {
 public:
  TransferRouter(RouteGroup &group, uint32_t connect_timeout_ms, std::string local_engine, std::string remote_engine)
      : group_(group),
        connect_timeout_ms_(connect_timeout_ms),
        local_engine_(std::move(local_engine)),
        remote_engine_(std::move(remote_engine)) {}

  Status TransferSync(const std::vector<TransferOpDesc> &descs, TransferOp operation, uint32_t timeout_ms);
  Status TransferAsync(const std::vector<TransferOpDesc> &descs, TransferOp operation, TransferReq &req);
  Status GetTransferStatus(const TransferReq &req, TransferStatus &status);
  void Dump(const char *reason, DumpLogLevel level = DumpLogLevel::EVENT) const;
  // Releases every in-flight composite request when the session is torn down.
  void ClearReqs() {
    std::lock_guard<std::mutex> lock(failover_mutex_);
    reqs_.clear();
  }

 private:
  // One slice of a transfer and the transport request that carries it.
  struct SubReq {
    size_t route{0U};
    // Epoch of the route when backend_req was handed out. A mismatch means the transport was torn down and the
    // completion handle must not be queried again.
    uint64_t route_epoch{0U};
    std::vector<TransferOpDesc> descs;
    TransferReq backend_req{nullptr};
    bool terminal{true};
    bool failed{false};
  };

  // Composite asynchronous request handed to HixlClient as TransferReq; unique per in-flight transfer.
  struct RoutingTransferReq {
    TransferOp op{WRITE};
    std::vector<SubReq> subs;
  };

  // Writes the index of the one ACTIVE route into first; NOT_CONNECTED when no route is usable.
  Status SelectActive(size_t &first);
  Status SubmitRoute(size_t route, SubReq &sub, TransferOp op, uint32_t timeout_ms, bool is_async) const;
  Status EnsureConnected(size_t index);
  // Marks the route of a failed slice DOWN and fails the slice over; the original error is returned when the
  // failure is not the link's fault or failover is off.
  Status FailoverFromError(SubReq &sub, TransferOp op, uint32_t timeout_ms, bool is_async, Status error);
  // Re-submits the slice on the failover chain. original is returned when no candidate is available, so the
  // caller keeps the error that started the failover instead of a generic one.
  Status Failover(SubReq &sub, TransferOp op, uint32_t timeout_ms, bool is_async, Status original);
  void PollSubReq(SubReq &sub, TransferOp op, bool &any_waiting, bool &any_failed);
  RoutingTransferReq *FindReq(const TransferReq &req) const;

  // Failure classification decides whether a route is blamed for a failed submission; it only lives here
  // because only the router turns a status into a route state transition.
  // Parameter errors describe the request itself, not the link, so they never mark a route DOWN.
  static bool IsParamError(Status status) {
    return status == PARAM_INVALID || status == UNSUPPORTED;
  }
  // A full transfer pool is backpressure on a healthy link: like a parameter error, it never marks a route DOWN.
  static bool IsBackpressure(Status status) {
    return status == RESOURCE_EXHAUSTED;
  }
  // Errors that describe the request or the local load rather than the link never mark a route DOWN.
  static bool IsCallerError(Status status) {
    return IsParamError(status) || IsBackpressure(status);
  }

  RouteGroup &group_;
  uint32_t connect_timeout_ms_;
  std::string local_engine_;
  std::string remote_engine_;
  // Serializes failover-mode route mutations and reqs_. Unused on the non-failover fast path.
  mutable std::mutex failover_mutex_;
  std::vector<std::unique_ptr<RoutingTransferReq>> reqs_;
};
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_TRANSFER_ROUTER_H_
