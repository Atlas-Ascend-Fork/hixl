/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ROUTE_TYPES_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ROUTE_TYPES_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "engine/transport/client_transport.h"
#include "engine/transport/client_transport_factory.h"

namespace hixl {
// Rail name of the UB group route: the whole group is one executable unit and is never split by plane.
constexpr const char kUbGroupRail[] = "group";

// One planned route: a single protocol for DIRECT transports, or the whole UB group for UB transports. Route
// plans are ordered by match rule priority.
struct RoutePlan {
  std::string protocol;  // "hccs:device" / "roce:device" / "ub_group"
  TransportKind transport_kind;
  std::vector<EndpointPair> pairs;
};

// Immutable identity of one route inside a route group.
struct RouteKey {
  std::string protocol;  // same value as RoutePlan::protocol
  std::string rail;      // DIRECT: empty; UB group: kUbGroupRail

  bool operator==(const RouteKey &other) const {
    return protocol == other.protocol && rail == other.rail;
  }

  std::string ToString() const {
    return protocol + "/" + (rail.empty() ? std::string("default") : rail);
  }
};

enum class RouteState { ACTIVE, STANDBY, DOWN };

// Creates the leaf transport (Direct*/Ub*) of one route. Injectable so that unit tests can script route behavior.
using TransportFactory = std::function<Status(const TransportSessionArgs &args, const TransportRouteSpec &spec,
                                              std::unique_ptr<IClientTransport> &out)>;

// Switches consumed by the route layer; resolved from comm_resource_config before the group is built.
struct RouteGroupConfig {
  bool failover_enable{false};
  uint32_t failover_pause_seconds{kDefaultFailoverPauseSeconds};
};

inline RouteGroupConfig ResolveRouteConfig(const CommResourceConfigDesc &comm) {
  RouteGroupConfig config;
  config.failover_enable = comm.failover_enable.value_or(false);
  config.failover_pause_seconds = comm.failover_pause_seconds.value_or(kDefaultFailoverPauseSeconds);
  return config;
}
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ROUTE_TYPES_H_
