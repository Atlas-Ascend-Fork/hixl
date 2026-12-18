/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ROUTE_GROUP_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ROUTE_GROUP_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "engine/routing/route_types.h"

namespace hixl {
// One candidate path of a remote engine: its identity, health and the leaf transport that executes it.
struct Route {
  RouteKey key;
  TransportKind transport_kind;
  bool is_primary{false};  // belongs to plans[0], the transport MatchEndpoints would select
  RouteState state{RouteState::STANDBY};
  bool connected{false};  // transport reported a successful Connect and has not been torn down since
  // Bumped whenever this route's transport is torn down. Requests submitted before the bump hold completion
  // handles of the old transport and must not be polled against the reconnected one.
  uint64_t epoch{0U};
  std::unique_ptr<IClientTransport> transport;
  std::vector<size_t> failover_chain;  // route indexes tried, in plan order, after this route fails
  std::chrono::steady_clock::time_point next_probe{};
};

inline const char *RouteStateToString(RouteState state) {
  switch (state) {
    case RouteState::ACTIVE:
      return "ACTIVE";
    case RouteState::STANDBY:
      return "STANDBY";
    default:
      return "DOWN";
  }
}

// All routes of one remote engine, ordered by plan priority. Holds route health; transfer decisions live in
// TransferRouter. Callers serialize access (HixlClient::mutex_).
class RouteGroup {
 public:
  static Status Build(const std::vector<RoutePlan> &plans, const TransportSessionArgs &args,
                      const RouteGroupConfig &config, const TransportFactory &factory,
                      std::unique_ptr<RouteGroup> &out);

  size_t Size() const {
    return routes_.size();
  }
  // Number of ACTIVE routes. first receives the lowest ACTIVE index when the count is not zero, so a caller can
  // forward a transfer without building the route list first.
  size_t ActiveRouteCount(size_t &first) const;
  bool HasActiveRoute() const;
  Route &RouteAt(size_t index);
  const Route &RouteAt(size_t index) const;
  const RouteGroupConfig &Config() const {
    return config_;
  }
  // Connects the route transport; the route state is left to the caller.
  Status ConnectRoute(size_t index, uint32_t timeout_ms);
  // Marks the route DOWN, tears down only its transport and schedules the next probe. When no ACTIVE route is
  // left, a connected standby is promoted so the link keeps serving.
  void MarkDown(size_t index);
  // Makes a standby or recovered route ACTIVE after it carried a failed sub-batch successfully.
  void Promote(size_t index);
  // Routes a failed sub-batch may be re-submitted on: the failover chain minus routes whose probe is pending.
  std::vector<size_t> FailoverCandidates(size_t failed) const;
  // Reconnects DOWN routes whose probe is due and restores their planned state. Returns true when any route
  // came back. A recovered primary takes over from the standby a failover promoted.
  bool RecoverDueRoutes();
  // Connects every route planned to carry data. With failover enabled a route that fails to connect is marked
  // DOWN and the remaining routes still connect; when no planned route came up, the first standby that connects
  // serves the link until the recovery thread restores the plan. Without failover the first failure aborts the
  // whole connect and the routes already connected in this call are torn down again. The error is reported only
  // when no route could be connected.
  Status ConnectAll(uint32_t timeout_ms);
  // Fans one memory registration out to every route; when a route fails, the routes that already took it are
  // rolled back so the registration can be retried as a whole. The failing route itself is not rolled back.
  Status RegisterMemAll(const MemHandleInfo &mem_info);
  Status DeregisterMemAll(MemHandle mem_handle);
  // Hands an incremental peer memory table to every route that keeps its own peer table and reports the first
  // error. A DIRECT standby is skipped until a failover connects it, because its CS layer pulls the whole table
  // at connect time. A UB standby only marks its copy as dirty and re-reads it when its first link connects.
  Status ImportMemAll(const std::string &mem_json, uint32_t timeout_ms);
  // Tears down the transport of every connected route; the planned route states are restored afterwards.
  Status DisconnectAll();
  Status FinalizeAll();
  void DumpAll(const char *reason, DumpLogLevel level) const;
  // Restores the planned ACTIVE/STANDBY states; used after the whole group was disconnected.
  void ResetStates();

 private:
  bool PlannedActive(size_t index) const;
  // Makes the route the only ACTIVE one: every other ACTIVE route becomes STANDBY.
  void ActivateExclusive(size_t index);
  Status RecoverRoute(size_t index);
  // Tries the standby routes in plan order; the first one that connects is promoted and 1 is returned.
  size_t ConnectStandby(uint32_t timeout_ms);
  // Disconnects the routes that reported a successful Connect; their state is left to the caller.
  void DisconnectConnected();

  std::vector<Route> routes_;
  RouteGroupConfig config_;
  uint32_t connect_timeout_ms_{0U};
  std::string local_engine_;
  std::string remote_engine_;
};
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ROUTE_GROUP_H_
