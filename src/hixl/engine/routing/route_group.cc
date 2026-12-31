/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/routing/route_group.h"

#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"
#include "engine/routing/endpoint_matcher.h"

namespace hixl {
namespace {
Route BuildRoute(const RoutePlan &plan, size_t plan_index, size_t route_count) {
  Route route{};
  route.key = {plan.protocol, plan.transport_kind == TransportKind::UB ? kUbGroupRail : ""};
  route.transport_kind = plan.transport_kind;
  route.is_primary = plan_index == 0U;
  route.state = plan_index == 0U ? RouteState::ACTIVE : RouteState::STANDBY;
  for (size_t i = 0U; i < route_count; ++i) {
    if (i != plan_index) {
      route.failover_chain.push_back(i);
    }
  }
  return route;
}
}  // namespace

Status RouteGroup::Build(const std::vector<RoutePlan> &plans, const TransportSessionArgs &args,
                         const RouteGroupConfig &config, const TransportFactory &factory,
                         std::unique_ptr<RouteGroup> &out) {
  out.reset();
  HIXL_CHK_BOOL_RET_STATUS(!plans.empty(), PARAM_INVALID, "[RouteGroup] build requires at least one route plan");
  auto group = MakeUnique<RouteGroup>();
  HIXL_CHECK_NOTNULL(group, "[RouteGroup] build failed to allocate route group");
  // A leaf transport only releases its CS handle in Finalize, so a later route failing to build must not leave the
  // earlier ones behind.
  HIXL_DISMISSABLE_GUARD(release_built, [&group]() {
    for (Route &built : group->routes_) {
      (void)built.transport->Finalize();
    }
  });
  group->config_ = config;
  group->connect_timeout_ms_ = args.timeout_ms;
  group->local_engine_ = args.local_engine;
  group->remote_engine_ = args.remote_engine;
  // Without failover the extra plans would never carry data, so only the primary route is built.
  const size_t route_count = config.failover_enable ? plans.size() : 1U;
  group->routes_.reserve(route_count);
  for (size_t i = 0U; i < route_count; ++i) {
    const TransportRouteSpec spec{plans[i].transport_kind, plans[i].pairs};
    Route route = BuildRoute(plans[i], i, route_count);
    HIXL_CHK_STATUS_RET(factory(args, spec, route.transport),
                        "[RouteGroup] create transport failed, route:%s, local_engine:%s, remote_engine:%s",
                        route.key.ToString().c_str(), args.local_engine.c_str(), args.remote_engine.c_str());
    HIXL_CHECK_NOTNULL(route.transport, "[RouteGroup] transport factory returned null, route:%s",
                       route.key.ToString().c_str());
    HIXL_EVENT("[RouteGroup] route[%zu] planned, key:%s, transport:%s, state:%s, local_engine:%s, remote_engine:%s", i,
               route.key.ToString().c_str(), EndpointMatcher::TransportKindToString(route.transport_kind),
               RouteStateToString(route.state), args.local_engine.c_str(), args.remote_engine.c_str());
    group->routes_.push_back(std::move(route));
  }
  HIXL_DISMISS_GUARD(release_built);
  out = std::move(group);
  return SUCCESS;
}

Route &RouteGroup::RouteAt(size_t index) {
  return routes_[index];
}

const Route &RouteGroup::RouteAt(size_t index) const {
  return routes_[index];
}

size_t RouteGroup::ActiveRouteCount(size_t &first) const {
  size_t count = 0U;
  for (size_t i = 0U; i < routes_.size(); ++i) {
    if (routes_[i].state != RouteState::ACTIVE) {
      continue;
    }
    if (count == 0U) {
      first = i;
    }
    ++count;
  }
  return count;
}

bool RouteGroup::HasActiveRoute() const {
  for (const Route &route : routes_) {
    if (route.state == RouteState::ACTIVE) {
      return true;
    }
  }
  return false;
}

Status RouteGroup::ConnectRoute(size_t index, uint32_t timeout_ms) {
  Route &route = routes_[index];
  Status ret = route.transport->Connect(timeout_ms);
  if (ret == ALREADY_CONNECTED) {
    ret = SUCCESS;
  }
  if (ret != SUCCESS) {
    return ret;
  }
  route.connected = true;
  return SUCCESS;
}

void RouteGroup::MarkDown(size_t index) {
  Route &route = routes_[index];
  const bool was_down = route.state == RouteState::DOWN;
  route.state = RouteState::DOWN;
  route.connected = false;
  // The transport is torn down: completion handles handed out before this point are no longer trustworthy.
  ++route.epoch;
  route.next_probe = std::chrono::steady_clock::now() + std::chrono::seconds(config_.failover_pause_seconds);
  (void)route.transport->Disconnect();
  if (!was_down) {
    HIXL_LOGW("[RouteGroup] route down, key:%s, next_probe_in:%u s", route.key.ToString().c_str(),
              config_.failover_pause_seconds);
  }
  // The group must keep an ACTIVE route whenever a connected standby exists: a failover may have promoted
  // the route that just went down and demoted the previous one, and that one is still usable.
  if (HasActiveRoute()) {
    return;
  }
  for (size_t i = 0U; i < routes_.size(); ++i) {
    // Only a standby whose leaf still holds the link may take over: the connected flag alone may be stale.
    if (i != index && routes_[i].state == RouteState::STANDBY && routes_[i].connected &&
        routes_[i].transport->IsConnected()) {
      Promote(i);
      return;
    }
  }
}

std::vector<size_t> RouteGroup::FailoverCandidates(size_t failed) const {
  std::vector<size_t> candidates;
  const auto now = std::chrono::steady_clock::now();
  for (size_t index : routes_[failed].failover_chain) {
    const Route &route = routes_[index];
    if (route.state == RouteState::DOWN && route.next_probe > now) {
      continue;
    }
    candidates.push_back(index);
  }
  return candidates;
}

void RouteGroup::Promote(size_t index) {
  Route &route = routes_[index];
  const RouteState previous = route.state;
  ActivateExclusive(index);
  if (previous != RouteState::ACTIVE) {
    HIXL_EVENT("[RouteGroup] route promoted to ACTIVE after failover, key:%s, previous_state:%s",
               route.key.ToString().c_str(), RouteStateToString(previous));
  }
}

void RouteGroup::ActivateExclusive(size_t index) {
  // Exactly one route is ACTIVE at any time: the route that takes over displaces the one it replaces,
  // otherwise SelectActive would see two candidates and reject every new transfer. A displaced route keeps
  // its link and its in-flight requests: it stays a connected STANDBY that the next failover uses without
  // reconnecting, so its connected flag stays true and matches the link. The standby is not passive: its
  // in-flight requests keep being polled, and a later failover may promote it again over the active route.
  for (size_t i = 0U; i < routes_.size(); ++i) {
    if (i != index && routes_[i].state == RouteState::ACTIVE) {
      routes_[i].state = RouteState::STANDBY;
      HIXL_EVENT("[RouteGroup] route yields to the newly active route, key:%s, active_key:%s",
                 routes_[i].key.ToString().c_str(), routes_[index].key.ToString().c_str());
    }
  }
  routes_[index].state = RouteState::ACTIVE;
}

bool RouteGroup::PlannedActive(size_t index) const {
  return routes_[index].is_primary;
}

Status RouteGroup::RecoverRoute(size_t index) {
  Route &route = routes_[index];
  (void)route.transport->Disconnect();
  Status ret = route.transport->Connect(connect_timeout_ms_);
  if (ret == ALREADY_CONNECTED) {
    ret = SUCCESS;
  }
  route.next_probe = std::chrono::steady_clock::now() + std::chrono::seconds(config_.failover_pause_seconds);
  if (ret != SUCCESS) {
    return ret;
  }
  route.connected = true;
  // A recovered route takes its planned state, unless it is the only way out: then it serves traffic at once.
  if (PlannedActive(index) || !HasActiveRoute()) {
    ActivateExclusive(index);
  } else {
    route.state = RouteState::STANDBY;
  }
  HIXL_EVENT("[RouteGroup] route recovered, key:%s, state:%s", route.key.ToString().c_str(),
             RouteStateToString(route.state));
  return SUCCESS;
}

bool RouteGroup::RecoverDueRoutes() {
  const auto now = std::chrono::steady_clock::now();
  bool any_recovered = false;
  bool primary_recovered = false;
  for (size_t i = 0U; i < routes_.size(); ++i) {
    Route &route = routes_[i];
    if (route.state != RouteState::DOWN || route.next_probe > now) {
      continue;
    }
    if (RecoverRoute(i) != SUCCESS) {
      HIXL_LOGW("[RouteGroup] route recovery failed, key:%s, next_probe_in:%u s", route.key.ToString().c_str(),
                config_.failover_pause_seconds);
      continue;
    }
    any_recovered = true;
    primary_recovered = primary_recovered || route.is_primary;
  }
  if (!primary_recovered) {
    return any_recovered;
  }
  // The primary is back: routes promoted from standby yield to it again and stay connected for the next failover.
  for (Route &route : routes_) {
    if (!route.is_primary && route.state == RouteState::ACTIVE) {
      route.state = RouteState::STANDBY;
      HIXL_EVENT("[RouteGroup] promoted standby route yields to the recovered primary, key:%s",
                 route.key.ToString().c_str());
    }
  }
  return any_recovered;
}

Status RouteGroup::ConnectAll(uint32_t timeout_ms) {
  Status first_error = SUCCESS;
  size_t connected_count = 0U;
  for (size_t i = 0U; i < routes_.size(); ++i) {
    if (routes_[i].state == RouteState::STANDBY) {
      continue;  // standby routes connect lazily when a failover picks them
    }
    Status ret = ConnectRoute(i, timeout_ms);
    if (ret == SUCCESS) {
      routes_[i].state = RouteState::ACTIVE;
      ++connected_count;
      continue;
    }
    if (!config_.failover_enable) {
      HIXL_LOGE(ret, "[RouteGroup] connect route failed, key:%s, local_engine:%s, remote_engine:%s",
                routes_[i].key.ToString().c_str(), local_engine_.c_str(), remote_engine_.c_str());
      // The link is not usable as a whole: release what this call already built so a retry starts clean.
      DisconnectConnected();
      return ret;
    }
    MarkDown(i);
    if (first_error == SUCCESS) {
      first_error = ret;
    }
  }
  // No planned route came up: a standby must serve the link now, otherwise the recovery thread never runs because
  // the transport is still considered disconnected.
  if (connected_count == 0U && config_.failover_enable) {
    connected_count = ConnectStandby(timeout_ms);
  }
  if (connected_count == 0U) {
    return first_error == SUCCESS ? NOT_CONNECTED : first_error;
  }
  return SUCCESS;
}

size_t RouteGroup::ConnectStandby(uint32_t timeout_ms) {
  for (size_t i = 0U; i < routes_.size(); ++i) {
    if (routes_[i].state != RouteState::STANDBY) {
      continue;
    }
    if (ConnectRoute(i, timeout_ms) == SUCCESS) {
      Promote(i);
      return 1U;
    }
    MarkDown(i);
  }
  return 0U;
}

void RouteGroup::DisconnectConnected() {
  for (Route &route : routes_) {
    if (route.connected) {
      (void)route.transport->Disconnect();
      route.connected = false;
    }
  }
}

Status RouteGroup::RegisterMemAll(const MemHandleInfo &mem_info) {
  for (size_t i = 0U; i < routes_.size(); ++i) {
    const Status ret = routes_[i].transport->RegisterMem(mem_info);
    if (ret == SUCCESS) {
      continue;
    }
    // Undo the routes that already recorded this memory so the registration can be retried as a whole. The route
    // that just rejected it holds no registration: rolling it back would only mask ret with a deregister error.
    Status rollback_error = SUCCESS;
    std::string first_failed_key;
    size_t rollback_failed = 0U;
    for (size_t j = 0U; j < i; ++j) {
      const Status rollback = routes_[j].transport->DeregisterMem(mem_info.mem_handle);
      if (rollback != SUCCESS) {
        if (rollback_failed == 0U) {
          rollback_error = rollback;
          first_failed_key = routes_[j].key.ToString();
        }
        ++rollback_failed;
      }
    }
    if (rollback_failed > 0U) {
      HIXL_LOGW(
          "[RouteGroup] rollback of registered memory failed, failed_routes:%zu, first_ret:%d, first_key:%s, "
          "mem_handle:%p",
          rollback_failed, static_cast<int32_t>(rollback_error), first_failed_key.c_str(), mem_info.mem_handle);
    }
    return ret;
  }
  return SUCCESS;
}

Status RouteGroup::ImportMemAll(const std::string &mem_json, uint32_t timeout_ms) {
  Status first_error = SUCCESS;
  for (Route &route : routes_) {
    // A DIRECT standby pulls the whole peer table in the CS layer when it connects, so its import waits for
    // that. A UB standby keeps its own copy of the table and must see every import, connected or not.
    if (!route.connected && route.transport_kind != TransportKind::UB) {
      continue;
    }
    const Status ret = route.transport->ImportRemoteMem(mem_json, timeout_ms);
    if (ret != SUCCESS && first_error == SUCCESS) {
      first_error = ret;
    }
  }
  return first_error;
}

Status RouteGroup::DeregisterMemAll(MemHandle mem_handle) {
  // Deregister every route even if one fails, so the routes do not drift apart; report the first error.
  Status first_error = SUCCESS;
  std::string first_failed_key;
  size_t failed_count = 0U;
  for (size_t i = 0U; i < routes_.size(); ++i) {
    const Status ret = routes_[i].transport->DeregisterMem(mem_handle);
    if (ret != SUCCESS) {
      if (failed_count == 0U) {
        first_error = ret;
        first_failed_key = routes_[i].key.ToString();
      }
      ++failed_count;
    }
  }
  if (failed_count > 0U) {
    HIXL_LOGE(first_error, "[RouteGroup] deregister memory failed, failed_routes:%zu/%zu, first_key:%s, mem_handle:%p",
              failed_count, routes_.size(), first_failed_key.c_str(), mem_handle);
  }
  return first_error;
}

Status RouteGroup::DisconnectAll() {
  Status first_error = SUCCESS;
  for (Route &route : routes_) {
    if (!route.connected) {
      continue;
    }
    const Status ret = route.transport->Disconnect();
    route.connected = false;
    if (ret != SUCCESS && first_error == SUCCESS) {
      first_error = ret;
    }
  }
  ResetStates();
  return first_error;
}

Status RouteGroup::FinalizeAll() {
  Status first_error = SUCCESS;
  for (Route &route : routes_) {
    const Status ret = route.transport->Finalize();
    route.connected = false;
    if (ret != SUCCESS && first_error == SUCCESS) {
      first_error = ret;
    }
  }
  return first_error;
}

void RouteGroup::DumpAll(const char *reason, DumpLogLevel level) const {
  constexpr size_t kMaxLogBytes = 1024U;
  constexpr size_t kOmittedReserveBytes = 32U;
  const std::string prefix = "[RouteGroup] dump, reason:" + std::string(reason) + ", local_engine:" + local_engine_ +
                             ", remote_engine:" + remote_engine_ + ", route_count:" + std::to_string(routes_.size()) +
                             ", routes:";
  const size_t budget =
      (prefix.size() + kOmittedReserveBytes < kMaxLogBytes) ? kMaxLogBytes - prefix.size() - kOmittedReserveBytes : 0U;
  std::string routes_summary;
  size_t omitted = 0U;
  for (size_t i = 0U; i < routes_.size(); ++i) {
    const Route &route = routes_[i];
    const std::string entry = "route[" + std::to_string(i) + "/" + std::to_string(routes_.size()) +
                              "]:" + route.key.ToString() + ",state:" + RouteStateToString(route.state) +
                              ",connected:" + std::to_string(static_cast<int32_t>(route.connected)) + "; ";
    if (routes_summary.size() + entry.size() <= budget) {
      routes_summary += entry;
    } else {
      ++omitted;
    }
    route.transport->Dump(reason, level);
  }
  if (omitted > 0U) {
    routes_summary += "omitted:" + std::to_string(omitted);
  }
  std::string log_msg = prefix + routes_summary;
  if (log_msg.size() > kMaxLogBytes) {
    log_msg.resize(kMaxLogBytes - 3U);
    log_msg += "...";
  }
  if (level == DumpLogLevel::ERROR) {
    HIXL_LOGE(FAILED, "%s", log_msg.c_str());
  } else {
    HIXL_EVENT("%s", log_msg.c_str());
  }
}

void RouteGroup::ResetStates() {
  for (size_t i = 0U; i < routes_.size(); ++i) {
    routes_[i].state = PlannedActive(i) ? RouteState::ACTIVE : RouteState::STANDBY;
  }
}
}  // namespace hixl
