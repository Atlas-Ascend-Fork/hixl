/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/routing/transfer_router.h"

#include <algorithm>
#include <mutex>
#include <utility>

#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"

namespace hixl {
Status TransferRouter::SelectActive(size_t &first) {
  size_t active_count = group_.ActiveRouteCount(first);
  if (active_count == 0U && group_.Config().failover_enable) {
    // Every route is DOWN: reconnect the routes whose probe is due once; next_probe bounds the attempt rate.
    (void)group_.RecoverDueRoutes();
    active_count = group_.ActiveRouteCount(first);
  }
  // The group keeps exactly one route ACTIVE: the primary, or the standby a failover promoted.
  HIXL_CHK_BOOL_RET_STATUS(active_count == 1U, NOT_CONNECTED,
                           "[TransferRouter] no usable route, active_count:%zu, expect:1, local_engine:%s, "
                           "remote_engine:%s",
                           active_count, local_engine_.c_str(), remote_engine_.c_str());
  return SUCCESS;
}

Status TransferRouter::SubmitRoute(size_t route, SubReq &sub, TransferOp op, uint32_t timeout_ms, bool is_async) const {
  IClientTransport &transport = *group_.RouteAt(route).transport;
  if (is_async) {
    return transport.TransferAsync(sub.descs, op, sub.backend_req);
  }
  return transport.TransferSync(sub.descs, op, timeout_ms);
}

Status TransferRouter::FailoverFromError(SubReq &sub, TransferOp op, uint32_t timeout_ms, bool is_async, Status error) {
  if (!group_.Config().failover_enable || IsCallerError(error)) {
    return error;
  }
  group_.MarkDown(sub.route);
  return Failover(sub, op, timeout_ms, is_async, error);
}

Status TransferRouter::TransferSync(const std::vector<TransferOpDesc> &descs, TransferOp operation,
                                    uint32_t timeout_ms) {
  const bool failover_enable = group_.Config().failover_enable;
  std::unique_lock<std::mutex> lock(failover_mutex_, std::defer_lock);
  if (failover_enable) {
    lock.lock();
  }
  size_t first = 0U;
  HIXL_CHK_STATUS_RET(SelectActive(first),
                      "[TransferRouter] select active route failed, local_engine:%s, remote_engine:%s",
                      local_engine_.c_str(), remote_engine_.c_str());
  // Forward the batch unchanged and only plan a failover when it fails.
  const Status ret = group_.RouteAt(first).transport->TransferSync(descs, operation, timeout_ms);
  if (ret == SUCCESS || !failover_enable) {
    return ret;
  }
  SubReq sub{};
  sub.route = first;
  sub.descs = descs;
  sub.terminal = false;
  return FailoverFromError(sub, operation, timeout_ms, false, ret);
}

Status TransferRouter::TransferAsync(const std::vector<TransferOpDesc> &descs, TransferOp operation, TransferReq &req) {
  const bool failover_enable = group_.Config().failover_enable;
  std::unique_lock<std::mutex> lock(failover_mutex_, std::defer_lock);
  if (failover_enable) {
    lock.lock();
  }
  size_t first = 0U;
  HIXL_CHK_STATUS_RET(SelectActive(first),
                      "[TransferRouter] select active route failed, local_engine:%s, remote_engine:%s",
                      local_engine_.c_str(), remote_engine_.c_str());
  if (!failover_enable) {
    // RouteGroup::Build only builds the primary route when failover is disabled, so pass through directly.
    return group_.RouteAt(first).transport->TransferAsync(descs, operation, req);
  }
  auto transfer = MakeUnique<RoutingTransferReq>();
  HIXL_CHECK_NOTNULL(transfer, "[TransferRouter] async request allocate failed, local_engine:%s, remote_engine:%s",
                     local_engine_.c_str(), remote_engine_.c_str());
  transfer->op = operation;
  transfer->subs.resize(1U);
  SubReq &sub = transfer->subs[0U];
  sub.route = first;
  sub.route_epoch = group_.RouteAt(first).epoch;
  sub.descs = descs;
  sub.terminal = false;
  const Status ret = SubmitRoute(first, sub, operation, 0U, true);
  if (ret != SUCCESS) {
    const bool link_error = !IsCallerError(ret);
    const Status failover = FailoverFromError(sub, operation, 0U, true, ret);
    if (failover != SUCCESS) {
      if (link_error) {
        HIXL_LOGE(failover,
                  "[TransferRouter] async sub-batch failed on every route, desc_count:%zu, local_engine:%s, "
                  "remote_engine:%s",
                  descs.size(), local_engine_.c_str(), remote_engine_.c_str());
      }
      return failover;
    }
  }
  req = transfer.get();
  reqs_.push_back(std::move(transfer));
  return SUCCESS;
}

Status TransferRouter::EnsureConnected(size_t index) {
  Route &route = group_.RouteAt(index);
  if (route.connected && route.transport->IsConnected()) {
    return SUCCESS;
  }
  // The leaf reports the link as down while the route still counts it as connected: trust the leaf.
  route.connected = false;
  Status ret = group_.ConnectRoute(index, connect_timeout_ms_);
  if (ret != SUCCESS) {
    HIXL_LOGE(ret, "[TransferRouter] connect route failed, key:%s, timeout:%u ms, local_engine:%s, remote_engine:%s",
              route.key.ToString().c_str(), connect_timeout_ms_, local_engine_.c_str(), remote_engine_.c_str());
  }
  return ret;
}

Status TransferRouter::Failover(SubReq &sub, TransferOp op, uint32_t timeout_ms, bool is_async, Status original) {
  const bool single_route = group_.RouteAt(sub.route).failover_chain.empty();
  Status last_error = original;
  for (size_t candidate : group_.FailoverCandidates(sub.route)) {
    Status ret = EnsureConnected(candidate);
    if (ret == SUCCESS) {
      // The link is up, so the candidate carries this and every later transfer. It becomes ACTIVE before the
      // batch is submitted: a caller error on the batch must not leave the group without an ACTIVE route.
      group_.Promote(candidate);
      ret = SubmitRoute(candidate, sub, op, timeout_ms, is_async);
    }
    if (ret == SUCCESS) {
      sub.route = candidate;  // later status polls and failovers follow the route that carries the slice
      sub.route_epoch = group_.RouteAt(candidate).epoch;
      HIXL_LOGI(
          "[TransferRouter] sub-batch switched to backup route, desc_count:%zu, route:%s, local_engine:%s, "
          "remote_engine:%s",
          sub.descs.size(), group_.RouteAt(candidate).key.ToString().c_str(), local_engine_.c_str(),
          remote_engine_.c_str());
      return SUCCESS;
    }
    if (IsCallerError(ret)) {
      return ret;  // the request is rejected, the connected route stays ACTIVE for the next one
    }
    group_.MarkDown(candidate);
    last_error = ret;
  }
  if (!single_route) {
    return last_error;
  }
  // Single route: its transport was torn down when the route went DOWN, so reconnect it and retry once.
  Status ret = EnsureConnected(sub.route);
  if (ret == SUCCESS) {
    group_.Promote(sub.route);
    ret = SubmitRoute(sub.route, sub, op, timeout_ms, is_async);
  }
  if (ret == SUCCESS) {
    sub.route_epoch = group_.RouteAt(sub.route).epoch;
    return SUCCESS;
  }
  if (IsCallerError(ret)) {
    return ret;  // the reconnected route is healthy and stays ACTIVE
  }
  group_.MarkDown(sub.route);
  return ret;
}

void TransferRouter::PollSubReq(SubReq &sub, TransferOp op, bool &any_waiting, bool &any_failed) {
  if (group_.RouteAt(sub.route).epoch != sub.route_epoch) {
    // The route was torn down after this slice was submitted, so backend_req belongs to the old transport and
    // must never be queried again. The slice is re-submitted (at-least-once) when failover is available.
    if (!group_.Config().failover_enable) {
      sub.terminal = true;
      sub.failed = true;
      any_failed = true;
      return;
    }
    if (Failover(sub, op, 0U, true, NOT_CONNECTED) == SUCCESS) {
      any_waiting = true;
      return;
    }
    sub.terminal = true;
    sub.failed = true;
    any_failed = true;
    return;
  }
  TransferStatus sub_status = TransferStatus::WAITING;
  const Status ret = group_.RouteAt(sub.route).transport->GetTransferStatus(sub.backend_req, sub_status);
  if (ret != SUCCESS) {
    sub_status = TransferStatus::FAILED;
  }
  const bool caller_error = ret != SUCCESS && IsCallerError(ret);
  if (sub_status == TransferStatus::WAITING) {
    any_waiting = true;
    return;
  }
  if (sub_status == TransferStatus::COMPLETED) {
    sub.terminal = true;
    return;
  }
  if (!group_.Config().failover_enable || caller_error) {
    sub.terminal = true;
    sub.failed = true;
    any_failed = true;
    return;
  }
  // Re-submission is synchronous under failover_mutex_ (while HixlClient::mutex_ is held shared),
  // connecting the backup route up to connect_timeout_ms_ while keeping this slice WAITING.
  group_.MarkDown(sub.route);
  if (Failover(sub, op, 0U, true, ret) == SUCCESS) {
    any_waiting = true;
    return;
  }
  sub.terminal = true;
  sub.failed = true;
  any_failed = true;
}

TransferRouter::RoutingTransferReq *TransferRouter::FindReq(const TransferReq &req) const {
  const auto it = std::find_if(reqs_.begin(), reqs_.end(),
                               [req](const std::unique_ptr<RoutingTransferReq> &entry) { return entry.get() == req; });
  return it == reqs_.end() ? nullptr : it->get();
}

void TransferRouter::Dump(const char *reason, DumpLogLevel level) const {
  std::unique_lock<std::mutex> lock(failover_mutex_, std::defer_lock);
  if (group_.Config().failover_enable) {
    lock.lock();
  }
  group_.DumpAll(reason, level);
}

Status TransferRouter::GetTransferStatus(const TransferReq &req, TransferStatus &status) {
  if (!group_.Config().failover_enable) {
    size_t first = 0U;
    const Status select_ret = SelectActive(first);
    if (select_ret != SUCCESS) {
      status = TransferStatus::FAILED;
      return select_ret;
    }
    return group_.RouteAt(first).transport->GetTransferStatus(req, status);
  }
  std::unique_lock<std::mutex> lock(failover_mutex_, std::try_to_lock);
  if (!lock.owns_lock()) {
    status = TransferStatus::WAITING;
    return SUCCESS;
  }
  RoutingTransferReq *transfer = FindReq(req);
  if (transfer == nullptr) {
    HIXL_LOGE(PARAM_INVALID,
              "[TransferRouter] GetTransferStatus failed, invalid req:%p, local_engine:%s, remote_engine:%s", req,
              local_engine_.c_str(), remote_engine_.c_str());
    status = TransferStatus::FAILED;
    return PARAM_INVALID;
  }
  bool any_waiting = false;
  bool any_failed = false;
  for (SubReq &sub : transfer->subs) {
    if (sub.terminal) {
      any_failed = any_failed || sub.failed;
      continue;
    }
    PollSubReq(sub, transfer->op, any_waiting, any_failed);
  }
  if (any_waiting) {
    status = TransferStatus::WAITING;
    return SUCCESS;
  }
  status = any_failed ? TransferStatus::FAILED : TransferStatus::COMPLETED;
  reqs_.erase(
      std::remove_if(reqs_.begin(), reqs_.end(),
                     [transfer](const std::unique_ptr<RoutingTransferReq> &entry) { return entry.get() == transfer; }),
      reqs_.end());
  return SUCCESS;
}
}  // namespace hixl
