/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <map>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "common/hixl_inner_types.h"
#include "engine/client_transport_factory.h"
#include "engine/endpoint_matcher.h"
#include "engine/route_types.h"

namespace hixl {
namespace {
EndpointConfig MakeEp(const char *protocol, const char *comm_id, const char *placement = kPlacementDevice,
                      const char *net_instance_id = "sp-ut") {
  EndpointConfig ep{};
  ep.protocol = protocol;
  ep.comm_id = comm_id;
  ep.placement = placement;
  ep.net_instance_id = net_instance_id;
  ep.device_info.phy_device_id = 0;
  ep.device_info.local_id = 0;
  return ep;
}

EndpointConfig MakeUbGroupEp(const char *comm_id, const char *placement, const char *plane) {
  EndpointConfig ep = MakeEp(kProtocolUbCtp, comm_id, placement);
  ep.plane = plane;
  return ep;
}

std::vector<std::string> PlanProtocols(const std::vector<RoutePlan> &plans) {
  std::vector<std::string> protocols;
  for (const auto &plan : plans) {
    protocols.push_back(plan.protocol);
  }
  return protocols;
}
}  // namespace

TEST(EndpointMatcherRoutePlansUt, SameInstanceKeepsEveryDeviceTransportInRuleOrder) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolRoce, "192.168.1.10"), MakeEp(kProtocolHccs, "0")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolHccs, "1"), MakeEp(kProtocolRoce, "192.168.1.11")};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans), SUCCESS);
  ASSERT_EQ(plans.size(), 2U);
  // hccs ranks before roce in the same-instance rules and stays the transport a single link would use.
  EXPECT_EQ(PlanProtocols(plans), (std::vector<std::string>{"hccs:device", "roce:device"}));
  for (const auto &plan : plans) {
    EXPECT_EQ(plan.transport_kind, TransportKind::DIRECT);
    ASSERT_EQ(plan.pairs.size(), 1U);
  }
  EXPECT_EQ(plans[0].pairs[0].type, CommType::COMM_TYPE_HCCS);
  EXPECT_EQ(plans[0].pairs[0].remote.comm_id, "1");
  EXPECT_EQ(plans[1].pairs[0].type, CommType::COMM_TYPE_ROCE);
  EXPECT_EQ(plans[1].pairs[0].local.comm_id, "192.168.1.10");
  EXPECT_EQ(plans[1].pairs[0].remote.comm_id, "192.168.1.11");

  // The first plan is exactly what MatchEndpoints selects on its own.
  std::vector<EndpointPair> matched;
  TransportKind transport_kind = TransportKind::UB;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched, transport_kind), SUCCESS);
  EXPECT_EQ(transport_kind, plans[0].transport_kind);
  ASSERT_EQ(matched.size(), plans[0].pairs.size());
  EXPECT_EQ(matched[0].local.comm_id, plans[0].pairs[0].local.comm_id);
  EXPECT_EQ(matched[0].remote.comm_id, plans[0].pairs[0].remote.comm_id);
}

TEST(EndpointMatcherRoutePlansUt, SingleTransportYieldsOnePlan) {
  const std::vector<EndpointConfig> endpoints{MakeEp(kProtocolHccs, "0"), MakeEp(kProtocolHccs, "1")};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(endpoints, endpoints, plans), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), std::vector<std::string>{"hccs:device"});
}

TEST(EndpointMatcherRoutePlansUt, DeviceOnlyUbCtpIsOneDirectPlanWithoutDuplicatingTheGroup) {
  const std::string eid = "000000000000000000000000c0a80563";
  const std::vector<EndpointConfig> local{MakeEp(kProtocolUbCtp, eid.c_str()), MakeEp(kProtocolHccs, "0")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolUbCtp, eid.c_str()), MakeEp(kProtocolHccs, "1")};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), (std::vector<std::string>{"ub_ctp:device", "hccs:device"}));
  EXPECT_EQ(plans[0].transport_kind, TransportKind::DIRECT);
  EXPECT_EQ(plans[0].pairs[0].type, CommType::COMM_TYPE_UB_D2D);
}

TEST(EndpointMatcherRoutePlansUt, CrossInstanceCollectsUboeAndRoce) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolRoce, "192.168.1.10", kPlacementDevice, "sp-a"),
                                          MakeEp(kProtocolUboe, "192.168.1.20", kPlacementDevice, "sp-a")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolUboe, "192.168.2.20", kPlacementDevice, "sp-b"),
                                           MakeEp(kProtocolRoce, "192.168.2.10", kPlacementDevice, "sp-b")};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), (std::vector<std::string>{"uboe:device", "roce:device"}));
}

TEST(EndpointMatcherRoutePlansUt, NoMatchingTransportFails) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolHccs, "0")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolRoce, "192.168.1.11")};

  std::vector<RoutePlan> plans;
  EXPECT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans), PARAM_INVALID);
  EXPECT_TRUE(plans.empty());
  const std::vector<EndpointConfig> empty;
  EXPECT_EQ(EndpointMatcher::MatchRoutePlans(empty, remote, plans), PARAM_INVALID);
}
TEST(EndpointMatcherRoutePlansUt, DeviceAndHostUbCtpIsOneGroupPlanWithEveryDirection) {
  // The UB CTP protocol group is one Route as a whole: device and host endpoints of the same plane yield a
  // single UB plan that carries every direction, not one plan per protocol and placement.
  const std::vector<EndpointConfig> local{MakeUbGroupEp("local_device", kPlacementDevice, "pg0"),
                                          MakeUbGroupEp("local_host", kPlacementHost, "pg0")};
  const std::vector<EndpointConfig> remote{MakeUbGroupEp("remote_device", kPlacementDevice, "pg0"),
                                           MakeUbGroupEp("remote_host", kPlacementHost, "pg0")};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans), SUCCESS);
  ASSERT_EQ(plans.size(), 1U);
  EXPECT_EQ(plans[0].protocol, "ub_group");
  EXPECT_EQ(plans[0].transport_kind, TransportKind::UB);
  ASSERT_EQ(plans[0].pairs.size(), 4U);
  std::map<CommType, size_t> types;
  for (const auto &pair : plans[0].pairs) {
    ++types[pair.type];
  }
  EXPECT_EQ(types[CommType::COMM_TYPE_UB_D2D], 1U);
  EXPECT_EQ(types[CommType::COMM_TYPE_UB_H2D], 1U);
  EXPECT_EQ(types[CommType::COMM_TYPE_UB_D2H], 1U);
  EXPECT_EQ(types[CommType::COMM_TYPE_UB_H2H], 1U);
}

TEST(EndpointMatcherRoutePlansUt, SameProtocolOnDeviceAndHostIsTwoDirectPlans) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolRoce, "192.168.1.10", kPlacementDevice),
                                          MakeEp(kProtocolRoce, "10.0.0.10", kPlacementHost)};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolRoce, "192.168.1.11", kPlacementDevice),
                                           MakeEp(kProtocolRoce, "10.0.0.11", kPlacementHost)};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans), SUCCESS);
  // Device roce ranks before host roce in the rule table; each placement is its own Route.
  EXPECT_EQ(PlanProtocols(plans), (std::vector<std::string>{"roce:device", "roce:host"}));
  for (const auto &plan : plans) {
    EXPECT_EQ(plan.transport_kind, TransportKind::DIRECT);
    ASSERT_EQ(plan.pairs.size(), 1U);
    EXPECT_EQ(plan.pairs[0].type, CommType::COMM_TYPE_ROCE);
  }
  EXPECT_EQ(plans[1].pairs[0].local.comm_id, "10.0.0.10");
  EXPECT_EQ(plans[1].pairs[0].remote.comm_id, "10.0.0.11");
}

TEST(EndpointMatcherRoutePlansUt, PartialMatchKeepsOnlyTheSharedProtocols) {
  // The peer offers hccs only: roce is planned locally but has no remote end, so it yields no Route.
  const std::vector<EndpointConfig> local{MakeEp(kProtocolHccs, "0"), MakeEp(kProtocolRoce, "192.168.1.10")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolHccs, "1")};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), std::vector<std::string>{"hccs:device"});
}

}  // namespace hixl
