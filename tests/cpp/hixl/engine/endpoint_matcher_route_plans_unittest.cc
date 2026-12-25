/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "common/hixl_inner_types.h"
#include "engine/transport/client_transport_factory.h"
#include "engine/routing/endpoint_matcher.h"
#include "engine/routing/route_types.h"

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

GlobalResourceConfig MakeProtocolDescConfig(std::vector<std::string> protocol_desc) {
  GlobalResourceConfig config;
  config.comm_resource_config.protocol_desc = std::move(protocol_desc);
  return config;
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderDecidesSameInstancePriority) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolHccs, "0"), MakeEp(kProtocolRoce, "192.168.1.10")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolHccs, "1"), MakeEp(kProtocolRoce, "192.168.1.11")};
  const std::vector<std::string> roce_first{"roce:device", "hccs:device"};
  const std::vector<std::string> hccs_first{"hccs:device", "roce:device"};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig(roce_first)), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), roce_first);
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig(hccs_first)), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), hccs_first);

  // The first plan is still what MatchEndpoints selects on its own.
  std::vector<EndpointPair> matched;
  TransportKind transport_kind = TransportKind::UB;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched, transport_kind, MakeProtocolDescConfig(roce_first)),
            SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::DIRECT);
  ASSERT_EQ(matched.size(), 1U);
  EXPECT_EQ(matched[0].type, CommType::COMM_TYPE_ROCE);
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderDecidesCrossInstancePriority) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolRoce, "192.168.1.10", kPlacementDevice, "sp-a"),
                                          MakeEp(kProtocolUboe, "192.168.1.20", kPlacementDevice, "sp-a")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolUboe, "192.168.2.20", kPlacementDevice, "sp-b"),
                                           MakeEp(kProtocolRoce, "192.168.2.10", kPlacementDevice, "sp-b")};
  const std::vector<std::string> roce_first{"roce:device", "uboe:device"};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig(roce_first)), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), roce_first);
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderRanksUbCtpGroup) {
  const std::vector<EndpointConfig> local{MakeUbGroupEp("local_device", kPlacementDevice, "pg0"),
                                          MakeUbGroupEp("local_host", kPlacementHost, "pg0"),
                                          MakeEp(kProtocolHccs, "0")};
  const std::vector<EndpointConfig> remote{MakeUbGroupEp("remote_device", kPlacementDevice, "pg0"),
                                           MakeUbGroupEp("remote_host", kPlacementHost, "pg0"),
                                           MakeEp(kProtocolHccs, "1")};
  // Every ub_ctp entry orders the group, and the first of them decides the position.
  const std::pair<std::vector<std::string>, std::vector<std::string>> cases[] = {
      {{"hccs:device", "ub_ctp"}, {"hccs:device", "ub_group"}},
      {{"ub_ctp", "hccs:device"}, {"ub_group", "hccs:device"}},
      {{"hccs:device", "ub_ctp:device", "ub_ctp:host"}, {"hccs:device", "ub_group"}},
      {{"ub_ctp:device", "hccs:device", "ub_ctp:host"}, {"ub_group", "hccs:device"}},
      {{"ub_ctp:host", "hccs:device"}, {"ub_group", "hccs:device"}},
      {{"hccs:device", "ub_ctp:host"}, {"hccs:device", "ub_group"}}};

  for (const auto &entry : cases) {
    SCOPED_TRACE(entry.first.front());
    std::vector<RoutePlan> plans;
    ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig(entry.first)), SUCCESS);
    EXPECT_EQ(PlanProtocols(plans), entry.second);
  }
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderRejectsInvalidProtocolDesc) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolHccs, "0"), MakeEp(kProtocolRoce, "192.168.1.10")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolHccs, "1"), MakeEp(kProtocolRoce, "192.168.1.11")};

  std::vector<RoutePlan> plans;
  EXPECT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig({"hccs"})), PARAM_INVALID);
  EXPECT_TRUE(plans.empty());
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderIsSkippedWhenIntraRoceIsEnabled) {
  // HCCL_INTRA_ROCE_ENABLE=1 restricts transfers to RoCE, so protocol_desc is neither validated nor ordered.
  const std::vector<EndpointConfig> local{MakeEp(kProtocolRoce, "192.168.1.10")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolRoce, "192.168.1.11")};
  const char *old_value = std::getenv("HCCL_INTRA_ROCE_ENABLE");
  const bool has_old_value = old_value != nullptr;
  const std::string old_value_str = has_old_value ? old_value : "";
  setenv("HCCL_INTRA_ROCE_ENABLE", "1", 1);

  std::vector<RoutePlan> plans;
  EXPECT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig({"hccs", "roce:device"})),
            SUCCESS);

  if (!has_old_value) {
    unsetenv("HCCL_INTRA_ROCE_ENABLE");
  } else {
    setenv("HCCL_INTRA_ROCE_ENABLE", old_value_str.c_str(), 1);
  }
  EXPECT_EQ(PlanProtocols(plans), std::vector<std::string>{"roce:device"});
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderRanksUbCtpGroupWhenOnlyThePeerHasHost) {
  // The device-only rule needs Device-only UB CTP on both sides. With a Host endpoint on the peer, the group
  // rule is the only UB CTP candidate and still takes the position of ub_ctp:device.
  const std::string eid = "000000000000000000000000c0a80563";
  const std::vector<EndpointConfig> local{MakeEp(kProtocolUbCtp, eid.c_str()), MakeEp(kProtocolHccs, "0")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolUbCtp, eid.c_str()),
                                           MakeUbGroupEp("remote_host", kPlacementHost, "pg0"),
                                           MakeEp(kProtocolHccs, "1")};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(
      EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig({"ub_ctp:device", "hccs:device"})),
      SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), (std::vector<std::string>{"ub_group", "hccs:device"}));
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderRanksDeviceOnlyUbCtp) {
  const std::string eid = "000000000000000000000000c0a80563";
  const std::vector<EndpointConfig> local{MakeEp(kProtocolUbCtp, eid.c_str()), MakeEp(kProtocolHccs, "0")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolUbCtp, eid.c_str()), MakeEp(kProtocolHccs, "1")};
  const std::vector<std::string> hccs_first{"hccs:device", "ub_ctp:device"};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig(hccs_first)), SUCCESS);
  // The group rule is still skipped once the device-only rule matched, whichever comes first.
  EXPECT_EQ(PlanProtocols(plans), hccs_first);
  const std::vector<std::string> ub_first{"ub_ctp:device", "hccs:device"};
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig(ub_first)), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), ub_first);
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig({"hccs:device", "ub_ctp"})),
            SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), (std::vector<std::string>{"hccs:device", "ub_group"}));
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderKeepsDeviceOnlyUbCtpWhenHostComesFirst) {
  const std::string eid = "000000000000000000000000c0a80563";
  const std::vector<EndpointConfig> local{MakeEp(kProtocolUbCtp, eid.c_str()), MakeEp(kProtocolHccs, "0")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolUbCtp, eid.c_str()), MakeEp(kProtocolHccs, "1")};
  const GlobalResourceConfig config = MakeProtocolDescConfig({"ub_ctp:host", "ub_ctp:device"});

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, config), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), std::vector<std::string>{"ub_ctp:device"});
  for (const auto &plan : plans) {
    EXPECT_NE(plan.protocol, "ub_group");
  }

  std::vector<EndpointPair> matched;
  TransportKind transport_kind = TransportKind::UB;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched, transport_kind, config), SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::DIRECT);
  ASSERT_EQ(matched.size(), 1U);
  EXPECT_EQ(matched[0].type, CommType::COMM_TYPE_UB_D2D);
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderRanksPlacementWithinProtocol) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolRoce, "192.168.1.10", kPlacementDevice),
                                          MakeEp(kProtocolRoce, "10.0.0.10", kPlacementHost),
                                          MakeEp(kProtocolHccs, "0")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolRoce, "192.168.1.11", kPlacementDevice),
                                           MakeEp(kProtocolRoce, "10.0.0.11", kPlacementHost),
                                           MakeEp(kProtocolHccs, "1")};
  const std::vector<std::string> host_first{"roce:host", "roce:device", "hccs:device"};
  const std::vector<std::string> hccs_first{"hccs:device", "roce:host", "roce:device"};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig(host_first)), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), host_first);
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig(hccs_first)), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), hccs_first);
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderRanksUbmem) {
  // The built-in order prefers ubmem inside the same instance; protocol_desc can put hccs first.
  const std::vector<EndpointConfig> local{MakeEp(kProtocolUbmem, "5"), MakeEp(kProtocolHccs, "0")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolUbmem, "5"), MakeEp(kProtocolHccs, "1")};
  const std::vector<std::string> hccs_first{"hccs:device", "ubmem"};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig(hccs_first)), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), (std::vector<std::string>{"hccs:device", "ubmem:device"}));
}

TEST(EndpointMatcherRoutePlansUt, ProtocolDescOrderDoesNotFallBackToUnconfiguredTransports) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolHccs, "0"), MakeEp(kProtocolRoce, "192.168.1.10")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolHccs, "1"), MakeEp(kProtocolRoce, "192.168.1.11")};

  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig({"hccs:device"})), SUCCESS);
  EXPECT_EQ(PlanProtocols(plans), std::vector<std::string>{"hccs:device"});
  EXPECT_EQ(
      EndpointMatcher::MatchRoutePlans(local, remote, plans, MakeProtocolDescConfig({"uboe:device", "ub_rtp:device"})),
      PARAM_INVALID);
  EXPECT_TRUE(plans.empty());
}

}  // namespace hixl
