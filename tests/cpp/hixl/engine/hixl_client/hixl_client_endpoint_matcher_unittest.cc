/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <algorithm>
#include <memory>
#include <vector>
#include <map>
#include <cstddef>
#include <string>
#include <gtest/gtest.h>
#include <gmock/gmock.h>

#define private public
#undef private
#include "depends/runtime/src/runtime_stub.h"
#include "depends/slog/src/slog_stub.h"
#include "engine/hixl_client/hixl_client_test_helpers.h"

using namespace ::testing;

namespace hixl {

using namespace hixl_client_test;

// Verify explicit direct priority precedes CLOS wildcard endpoints.
TEST_F(HixlClientUTest, EndpointMatcherDstEidPriorityTest) {
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_1", "eid_x", "device"),
                                        MakeUbEp("remote_2", "", "device", "default")};
  // Keep distinct planes so the direct peer cannot be confused with the CLOS wildcard.
  std::vector<EndpointConfig> local = {MakeUbEp("wildcard", "", "device", "default"),
                                       MakeUbEp("eid_x", "remote_1", "device"),
                                       MakeUbEp("host_local", "", "host", "host_plane")};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  Status st = EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind,
                                              MakeLinkPriorityConfig(LinkType::PEER2PEER));
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::UB);
  // The configured direct pair fills the D2D slot before the CLOS wildcard.
  ASSERT_EQ(matched_pairs.size(), 1U);
  EXPECT_EQ(matched_pairs[0].local.comm_id, "eid_x");
  EXPECT_EQ(matched_pairs[0].local.dst_eid, "remote_1");
  EXPECT_EQ(matched_pairs[0].remote.comm_id, "remote_1");
  EXPECT_EQ(matched_pairs[0].remote.dst_eid, "eid_x");
  EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_D2D);
}

TEST_F(HixlClientUTest, EndpointMatcherPrefersPg0InGeneratorOrderTest) {
  std::vector<EndpointConfig> local;
  for (size_t i = 0; i < 7U; ++i) {
    local.push_back(MakeUbEp("local_head_" + std::to_string(i), "unmatched_head_" + std::to_string(i), "device",
                             "head_plane_" + std::to_string(i)));
  }
  local.push_back(MakeUbEp("local_device_pg0", "", "device", "plane_pg_0"));
  local.push_back(MakeUbEp("local_device_pg1", "", "device", "plane_pg_1"));
  local.push_back(MakeUbEp("local_host_pg0", "", "host", "plane_pg_0"));
  local.push_back(MakeUbEp("local_host_pg1", "", "host", "plane_pg_1"));
  for (size_t i = 0; i < 9U; ++i) {
    local.push_back(MakeUbEp("local_tail_" + std::to_string(i), "unmatched_tail_" + std::to_string(i), "device",
                             "tail_plane_" + std::to_string(i)));
  }
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_device_pg0", "", "device", "plane_pg_0"),
                                        MakeUbEp("remote_device_pg1", "", "device", "plane_pg_1"),
                                        MakeUbEp("remote_host_pg0", "", "host", "plane_pg_0"),
                                        MakeUbEp("remote_host_pg1", "", "host", "plane_pg_1")};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::UB);
  ASSERT_EQ(matched_pairs.size(), 4U);
  for (const auto &pair : matched_pairs) {
    EXPECT_EQ(pair.local.plane, "plane_pg_0");
    EXPECT_EQ(pair.remote.plane, "plane_pg_0");
  }
}

TEST_F(HixlClientUTest, EndpointMatcherPrefersPg0WhenPg1ComesFirstTest) {
  std::vector<EndpointConfig> local = {
      MakeUbEp("local_device_pg1", "", "device", "plane_pg_1"), MakeUbEp("local_host_pg1", "", "host", "plane_pg_1"),
      MakeUbEp("local_device_pg0", "", "device", "plane_pg_0"), MakeUbEp("local_host_pg0", "", "host", "plane_pg_0")};
  std::vector<EndpointConfig> remote = {
      MakeUbEp("remote_device_pg1", "", "device", "plane_pg_1"), MakeUbEp("remote_host_pg1", "", "host", "plane_pg_1"),
      MakeUbEp("remote_device_pg0", "", "device", "plane_pg_0"), MakeUbEp("remote_host_pg0", "", "host", "plane_pg_0")};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::UB);
  ASSERT_EQ(matched_pairs.size(), 4U);
  std::map<CommType, size_t> type_counts;
  for (const auto &pair : matched_pairs) {
    EXPECT_EQ(pair.local.plane, "plane_pg_0");
    EXPECT_EQ(pair.remote.plane, "plane_pg_0");
    ++type_counts[pair.type];
  }
  for (const auto type : {CommType::COMM_TYPE_UB_D2D, CommType::COMM_TYPE_UB_D2H, CommType::COMM_TYPE_UB_H2D,
                          CommType::COMM_TYPE_UB_H2H}) {
    EXPECT_EQ(type_counts[type], 1U);
  }
}

TEST_F(HixlClientUTest, EndpointMatcherPreservesOrderWithinSameDstAndPlanePriorityTest) {
  for (const std::string &dst_eid : {std::string(""), std::string("remote_device")}) {
    std::vector<EndpointConfig> local;
    for (size_t i = 0; i < 20U; ++i) {
      local.push_back(MakeUbEp("local_device_" + std::to_string(i), dst_eid, "device", "plane_pg_0"));
    }
    std::vector<EndpointConfig> remote = {MakeUbEp("remote_device", "", "device", "plane_pg_0")};

    std::vector<EndpointPair> matched_pairs;
    TransportKind transport_kind;
    ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
    ASSERT_EQ(matched_pairs.size(), 1U);
    EXPECT_EQ(matched_pairs[0].local.comm_id, "local_device_0");
    EXPECT_EQ(matched_pairs[0].remote.comm_id, "remote_device");
    EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_D2D);
  }
}

TEST_F(HixlClientUTest, EndpointMatcherLinkPrioritySelectsD2DWithoutChangingOtherDirections) {
  for (const bool with_host : {false, true}) {
    std::vector<EndpointConfig> local = {MakeUbEp("local_direct", "remote_direct", "device", "mesh"),
                                         MakeUbEp("local_pg1", "", "device", "plane_pg_1"),
                                         MakeUbEp("local_pg0", "", "device", "plane_pg_0")};
    std::vector<EndpointConfig> remote = {MakeUbEp("remote_direct", "local_direct", "device", "mesh"),
                                          MakeUbEp("remote_pg1", "", "device", "plane_pg_1"),
                                          MakeUbEp("remote_pg0", "", "device", "plane_pg_0")};
    if (with_host) {
      local.push_back(MakeUbEp("local_host", "", "host", "mesh"));
      remote.push_back(MakeUbEp("remote_host", "", "host", "mesh"));
    }
    for (const auto priority : {LinkType::PEER2NET, LinkType::PEER2PEER}) {
      std::vector<EndpointPair> pairs;
      TransportKind transport;
      ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport, MakeLinkPriorityConfig(priority)),
                SUCCESS);
      EXPECT_EQ(transport, with_host ? TransportKind::UB : TransportKind::DIRECT);
      // The mesh device peer targets local_direct, so this fixture has no H2D pair.
      ASSERT_EQ(pairs.size(), with_host ? 3U : 1U);
      for (const auto &pair : pairs) {
        if (pair.type == CommType::COMM_TYPE_UB_D2D) {
          EXPECT_EQ(pair.local.comm_id, priority == LinkType::PEER2NET ? "local_pg0" : "local_direct");
        } else {
          EXPECT_EQ(pair.local.plane, "mesh");
        }
      }
    }
    std::vector<EndpointPair> pairs;
    TransportKind transport;
    ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
    EXPECT_EQ(pairs.front().local.comm_id, "local_pg0");
  }
}

TEST_F(HixlClientUTest, EndpointMatcherLinkPriorityFallsBackWhenPreferredTypeCannotMatch) {
  const std::vector<EndpointConfig> local = {MakeUbEp("local_direct", "remote_direct", "device", "mesh"),
                                             MakeUbEp("local_pg1", "", "device", "plane_pg_1"),
                                             MakeUbEp("local_pg0", "", "device", "plane_pg_0")};
  for (const auto priority : {LinkType::PEER2NET, LinkType::PEER2PEER}) {
    for (const bool only_pg : {false, true}) {
      std::vector<EndpointConfig> remote =
          only_pg ? std::vector<EndpointConfig>{MakeUbEp("remote_pg1", "", "device", "plane_pg_1")}
                  : std::vector<EndpointConfig>{MakeUbEp("remote_direct", "local_direct", "device", "mesh")};
      std::vector<EndpointPair> pairs;
      TransportKind transport;
      ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport, MakeLinkPriorityConfig(priority)),
                SUCCESS);
      ASSERT_EQ(pairs.size(), 1U);
      EXPECT_EQ(pairs[0].local.comm_id, only_pg ? "local_pg1" : "local_direct");
    }
  }
}

TEST_F(HixlClientUTest, EndpointMatcherLogsPreferredLinkStatusAndBothCandidateCounts) {
  const std::vector<std::string> statuses = {"no_local_candidate", "no_remote_candidate", "no_matching_pair",
                                             "matched"};
  for (const auto priority : {LinkType::PEER2NET, LinkType::PEER2PEER}) {
    for (size_t scenario = 0; scenario < statuses.size(); ++scenario) {
      SCOPED_TRACE(statuses[scenario]);
      std::vector<EndpointConfig> local = {MakeUbEp("local_pg", "", "device", "plane_pg_0"),
                                           MakeUbEp("local_direct", "remote_direct", "device", "mesh")};
      std::vector<EndpointConfig> remote = {MakeUbEp("remote_pg", "", "device", "plane_pg_0"),
                                            MakeUbEp("remote_direct", "local_direct", "device", "mesh")};
      const size_t index = priority == LinkType::PEER2NET ? 0U : 1U;
      if (scenario == 0U) {
        local.erase(local.begin() + index);
      } else if (scenario == 1U) {
        remote.erase(remote.begin() + index);
      } else if (scenario == 2U) {
        remote[index].plane = priority == LinkType::PEER2NET ? "plane_pg_1" : "mesh";
        remote[index].dst_eid = priority == LinkType::PEER2PEER ? "unmatched" : "";
      }
      auto capture = std::make_shared<llm::LogCaptureStub>();
      capture->AddCapturePattern("EndpointMatcher D2D priority:");
      capture->SetLevelInfo();
      std::vector<EndpointPair> pairs;
      TransportKind transport;
      llm::SlogStub::SetInstance(capture);
      const Status ret =
          EndpointMatcher::MatchEndpoints(local, remote, pairs, transport, MakeLinkPriorityConfig(priority));
      llm::SlogStub::SetInstance(nullptr);
      ASSERT_EQ(ret, SUCCESS);
      ASSERT_EQ(pairs.size(), 1U);
      const std::string selected = pairs[0].local.dst_eid.empty() ? "PEER2NET" : "PEER2PEER";
      const auto &captured = capture->GetCapturedLogs();
      const auto it = std::find_if(captured.begin(), captured.end(), [](const std::string &log) {
        return log.find("EndpointMatcher D2D priority:") != std::string::npos;
      });
      ASSERT_NE(it, captured.end());
      const std::string &log = *it;
      EXPECT_NE(log.find("selected:" + selected + ", preferred_status:" + statuses[scenario]), std::string::npos);
      EXPECT_NE(log.find("local PEER2NET candidates:" + std::to_string(scenario == 0U && index == 0U ? 0 : 1)),
                std::string::npos);
      EXPECT_NE(log.find("local PEER2PEER candidates:" + std::to_string(scenario == 0U && index == 1U ? 0 : 1)),
                std::string::npos);
      EXPECT_NE(log.find("remote PEER2NET candidates:" + std::to_string(scenario == 1U && index == 0U ? 0 : 1)),
                std::string::npos);
      EXPECT_NE(log.find("remote PEER2PEER candidates:" + std::to_string(scenario == 1U && index == 1U ? 0 : 1)),
                std::string::npos);
    }
  }
}

TEST_F(HixlClientUTest, EndpointMatcherLinkPriorityUsesOnlyAvailableTypeAndKeepsPgOrder) {
  for (const auto *plane : {"mesh", "plane_pg_0", "other"}) {
    const std::string dst = std::string(plane) == "mesh" ? "remote" : "";
    std::vector<EndpointConfig> local = {MakeUbEp("local", dst, "device", plane)};
    std::vector<EndpointConfig> remote = {MakeUbEp("remote", "", "device", plane)};
    if (std::string(plane) == "plane_pg_0") {
      local.insert(local.begin(), MakeUbEp("local_pg1", "", "device", "plane_pg_1"));
      remote.insert(remote.begin(), MakeUbEp("remote_pg1", "", "device", "plane_pg_1"));
    }
    for (const auto priority : {LinkType::PEER2NET, LinkType::PEER2PEER}) {
      std::vector<EndpointPair> pairs;
      TransportKind transport;
      ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport, MakeLinkPriorityConfig(priority)),
                SUCCESS);
      ASSERT_EQ(pairs.size(), 1U);
      EXPECT_EQ(pairs[0].local.comm_id, "local");
      EXPECT_EQ(pairs[0].remote.comm_id, "remote");
    }
  }
}

TEST_F(HixlClientUTest, EndpointMatcherClassifiesLinksWithoutFixedPlaneNames) {
  for (const auto *plane : {"plane_pg_2", "renamed_clos_plane", ""}) {
    for (const auto priority : {LinkType::PEER2NET, LinkType::PEER2PEER}) {
      SCOPED_TRACE(plane);
      const std::vector<EndpointConfig> local = {MakeUbEp("local_direct", "remote_direct", "device", "direct_plane"),
                                                 MakeUbEp("local_other", "", "device", plane)};
      const std::vector<EndpointConfig> remote = {MakeUbEp("remote_direct", "local_direct", "device", "direct_plane"),
                                                  MakeUbEp("remote_other", "", "device", plane)};
      auto capture = std::make_shared<llm::LogCaptureStub>();
      capture->AddCapturePattern("EndpointMatcher D2D priority:");
      capture->SetLevelInfo();
      std::vector<EndpointPair> pairs;
      TransportKind transport;
      auto config = MakeLinkPriorityConfig(priority);
      config.channel_pool.max_channel = 100U;
      llm::SlogStub::SetInstance(capture);
      const auto ret = EndpointMatcher::MatchEndpoints(local, remote, pairs, transport, config);
      llm::SlogStub::SetInstance(nullptr);
      ASSERT_EQ(ret, SUCCESS);
      ASSERT_EQ(pairs.size(), 1U);
      const bool has_plane = plane[0] != '\0';
      const bool select_clos = has_plane && priority == LinkType::PEER2NET;
      EXPECT_EQ(pairs[0].local.comm_id, select_clos ? "local_other" : "local_direct");
      EXPECT_EQ(pairs[0].remote.comm_id, select_clos ? "remote_other" : "remote_direct");
      EXPECT_EQ(pairs[0].type, CommType::COMM_TYPE_UB_D2D);
      const std::string count = has_plane ? "1" : "0";
      bool found = false;
      for (const auto &log : capture->GetCapturedLogs()) {
        found = found || (log.find("local PEER2NET candidates:" + count) != std::string::npos &&
                          log.find("remote PEER2NET candidates:" + count) != std::string::npos &&
                          log.find("local PEER2PEER candidates:1") != std::string::npos &&
                          log.find("remote PEER2PEER candidates:1") != std::string::npos);
      }
      EXPECT_TRUE(found);
    }
  }
}

TEST_F(HixlClientUTest, EndpointMatcherSelectsValidClosOrDirectEndpointsByPriority) {
  // CLOS PG endpoints have empty dst_eid; direct endpoints have reciprocal dst_eid and no PG plane.
  const std::vector<EndpointConfig> local = {MakeUbEp("local_pg1", "", "device", "plane_pg_1"),
                                             MakeUbEp("local_direct", "remote_direct", "device"),
                                             MakeUbEp("local_pg0", "", "device", "plane_pg_0")};
  const std::vector<EndpointConfig> remote = {MakeUbEp("remote_pg1", "", "device", "plane_pg_1"),
                                              MakeUbEp("remote_direct", "local_direct", "device"),
                                              MakeUbEp("remote_pg0", "", "device", "plane_pg_0")};
  for (const auto *priority : {"default", "PEER2NET", "PEER2PEER"}) {
    SCOPED_TRACE(priority);
    const bool direct = std::string(priority) == "PEER2PEER";
    std::vector<EndpointPair> pairs;
    TransportKind transport;
    Status ret;
    if (std::string(priority) == "default") {
      ret = EndpointMatcher::MatchEndpoints(local, remote, pairs, transport);
    } else {
      ret = EndpointMatcher::MatchEndpoints(local, remote, pairs, transport,
                                            MakeLinkPriorityConfig(direct ? LinkType::PEER2PEER : LinkType::PEER2NET));
    }
    ASSERT_EQ(ret, SUCCESS);
    ASSERT_EQ(pairs.size(), 1U);
    EXPECT_EQ(transport, TransportKind::DIRECT);
    EXPECT_EQ(pairs[0].type, CommType::COMM_TYPE_UB_D2D);
    EXPECT_EQ(pairs[0].local.comm_id, direct ? "local_direct" : "local_pg0");
    EXPECT_EQ(pairs[0].remote.comm_id, direct ? "remote_direct" : "remote_pg0");
    EXPECT_EQ(pairs[0].local.plane, direct ? "" : "plane_pg_0");
    EXPECT_EQ(pairs[0].remote.plane, direct ? "" : "plane_pg_0");
    EXPECT_EQ(pairs[0].local.dst_eid, direct ? "remote_direct" : "");
    EXPECT_EQ(pairs[0].remote.dst_eid, direct ? "local_direct" : "");
  }
}

TEST_F(HixlClientUTest, EndpointMatcherFallsBackToPg1WhenPg0DoesNotMatchTest) {
  std::vector<EndpointConfig> local = {MakeUbEp("local_pg1", "", "device", "plane_pg_1"),
                                       MakeUbEp("local_pg0", "", "device", "plane_pg_0")};
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_pg1", "", "device", "plane_pg_1")};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
  ASSERT_EQ(matched_pairs.size(), 1U);
  EXPECT_EQ(matched_pairs[0].local.comm_id, "local_pg1");
  EXPECT_EQ(matched_pairs[0].remote.comm_id, "remote_pg1");
  EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_D2D);
}

TEST_F(HixlClientUTest, EndpointMatcherUsesPgPlaneWhenDirectEidsDoNotMatch) {
  std::vector<EndpointConfig> local = {MakeUbEp("local_direct", "other_remote", "device"),
                                       MakeUbEp("local_pg", "", "device", "plane_pg_0"),
                                       MakeUbEp("host_local", "", "host", "host_plane")};
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_direct", "other_local", "device"),
                                        MakeUbEp("remote_pg", "", "device", "plane_pg_0")};

  for (const auto priority : {LinkType::PEER2NET, LinkType::PEER2PEER}) {
    std::vector<EndpointPair> matched_pairs;
    TransportKind transport_kind;
    ASSERT_EQ(
        EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind, MakeLinkPriorityConfig(priority)),
        SUCCESS);
    ASSERT_EQ(matched_pairs.size(), 1U);
    EXPECT_EQ(matched_pairs[0].local.comm_id, "local_pg");
    EXPECT_EQ(matched_pairs[0].remote.comm_id, "remote_pg");
    EXPECT_EQ(matched_pairs[0].local.plane, "plane_pg_0");
    EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_D2D);
  }
}

TEST_F(HixlClientUTest, EndpointMatcherDoesNotUseUbCtpAcrossSuperPods) {
  std::vector<EndpointConfig> local = {MakeUbEp("local_pg", "", "device", "plane_pg_0")};
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_pg", "", "device", "plane_pg_0")};
  remote[0].net_instance_id = "superpod2-2";

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), PARAM_INVALID);
  EXPECT_TRUE(matched_pairs.empty());
}

// 所有local dst_eid和plane相同时保留输入顺序，匹配不受影响
TEST_F(HixlClientUTest, EndpointMatcherAllDstEidEmptyTest) {
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_1", "", "device", "default"),
                                        MakeUbEp("remote_2", "", "host", "default")};
  std::vector<EndpointConfig> local = {MakeUbEp("local_1", "", "device", "default"),
                                       MakeUbEp("local_2", "", "host", "default")};
  MatchAndVerify(local, remote, 4U, TransportKind::UB);
}

// 所有local dst_eid都非空时排序也不影响匹配结果
TEST_F(HixlClientUTest, EndpointMatcherAllDstEidNonEmptyTest) {
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_1", "l1_eid", "device"),
                                        MakeUbEp("remote_2", "l2_eid", "host")};
  std::vector<EndpointConfig> local = {MakeUbEp("l1_eid", "remote_1", "device"),
                                       MakeUbEp("l2_eid", "remote_2", "host")};
  MatchAndVerify(local, remote, 2U, TransportKind::UB);
}

TEST_F(HixlClientUTest, EndpointExchangeExpandsCommonHostForDeviceToHostMatchTest) {
  std::vector<EndpointConfig> physical_remote = {
      MakeUbEp("common-host-eid", "eid-first;eid-middle;eid-last", kPlacementHost, "plane-a")};
  std::string msg_str;
  ASSERT_EQ(EndpointGenerator::SerializeEndpointConfigList(physical_remote, msg_str), SUCCESS);
  std::vector<EndpointConfig> remote;
  ASSERT_EQ(EndpointGenerator::DeserializeEndpointConfigList(msg_str, remote), SUCCESS);
  ASSERT_EQ(physical_remote.size(), 1U);
  ASSERT_EQ(remote.size(), 3U);

  std::vector<EndpointConfig> local = {MakeUbEp("eid-middle", "", kPlacementDevice, "plane-a")};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
  ASSERT_EQ(matched_pairs.size(), 1U);
  EXPECT_EQ(matched_pairs[0].local.comm_id, "eid-middle");
  EXPECT_EQ(matched_pairs[0].remote.comm_id, "common-host-eid");
  EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_D2H);
}

TEST_F(HixlClientUTest, EndpointMatcherKeepsPhysicalCommonHostForHostToDeviceMatchTest) {
  std::vector<EndpointConfig> remote = {MakeUbEp("eid-middle", "common-host-eid", kPlacementDevice, "plane-a")};
  std::vector<EndpointConfig> local = {
      MakeUbEp("common-host-eid", "eid-first;eid-middle;eid-last", kPlacementHost, "plane-a")};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
  ASSERT_EQ(matched_pairs.size(), 1U);
  EXPECT_EQ(matched_pairs[0].local.comm_id, "common-host-eid");
  EXPECT_EQ(matched_pairs[0].remote.comm_id, "eid-middle");
  EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_H2D);
}

TEST_F(HixlClientUTest, EndpointMatcherSameServerHostUbCreatesLoopbackH2H) {
  std::vector<EndpointConfig> local = {MakeUbHostEpWithServerId("local_host_eid", "server-0")};
  std::vector<EndpointConfig> remote = {MakeUbHostEpWithServerId("remote_host_eid", "server-0")};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::UB);
  ASSERT_EQ(matched_pairs.size(), 1U);
  EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_H2H);
  EXPECT_EQ(matched_pairs[0].local.comm_id, "remote_host_eid");
  EXPECT_EQ(matched_pairs[0].remote.comm_id, "remote_host_eid");
}

TEST_F(HixlClientUTest, EndpointMatcherDifferentServerHostUbKeepsNormalMatching) {
  std::vector<EndpointConfig> local = {MakeUbHostEpWithServerId("local_host_eid", "server-0")};
  std::vector<EndpointConfig> remote = {MakeUbHostEpWithServerId("remote_host_eid", "server-1")};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::UB);
  ASSERT_EQ(matched_pairs.size(), 1U);
  EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_H2H);
  EXPECT_EQ(matched_pairs[0].local.comm_id, "local_host_eid");
  EXPECT_EQ(matched_pairs[0].remote.comm_id, "remote_host_eid");
}

TEST_F(HixlClientUTest, EndpointMatcherEmptyServerIdHostUbKeepsNormalMatching) {
  std::vector<EndpointConfig> local = {MakeUbHostEpWithServerId("local_host_eid", "server-0")};
  std::vector<EndpointConfig> remote = {MakeUbHostEpWithServerId("remote_host_eid", "")};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::UB);
  ASSERT_EQ(matched_pairs.size(), 1U);
  EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_H2H);
  EXPECT_EQ(matched_pairs[0].local.comm_id, "local_host_eid");
  EXPECT_EQ(matched_pairs[0].remote.comm_id, "remote_host_eid");
}

TEST_F(HixlClientUTest, EndpointMatcherCrossInstancePrefersUboe) {
  std::vector<EndpointConfig> local = {MakeDirectEp(kProtocolUboe, "superpod2-2"),
                                       MakeDirectEp(kProtocolUbRtp, "superpod2-2"),
                                       MakeDirectEp(kProtocolRoce, "superpod2-2")};
  std::vector<EndpointConfig> remote = {MakeDirectEp(kProtocolUboe, "superpod1-1"),
                                        MakeDirectEp(kProtocolUbRtp, "superpod1-1"),
                                        MakeDirectEp(kProtocolRoce, "superpod1-1")};
  MatchAndVerifyCommType(local, remote, CommType::COMM_TYPE_UBOE);
}

TEST_F(HixlClientUTest, EndpointMatcherCrossInstancePrefersUbgWhenNoUboe) {
  std::vector<EndpointConfig> local = {MakeDirectEp(kProtocolUbRtp, "superpod2-2"),
                                       MakeDirectEp(kProtocolRoce, "superpod2-2")};
  std::vector<EndpointConfig> remote = {MakeDirectEp(kProtocolUbRtp, "superpod1-1"),
                                        MakeDirectEp(kProtocolRoce, "superpod1-1")};
  MatchAndVerifyCommType(local, remote, CommType::COMM_TYPE_UBG);
}

TEST_F(HixlClientUTest, EndpointMatcherCrossInstanceFallsBackToDeviceRoce) {
  std::vector<EndpointConfig> local = {MakeDirectEp(kProtocolRoce, "superpod2-2")};
  std::vector<EndpointConfig> remote = {MakeDirectEp(kProtocolRoce, "superpod1-1")};
  MatchAndVerifyCommType(local, remote, CommType::COMM_TYPE_ROCE);
}

TEST_F(HixlClientUTest, EndpointMatcherSameInstanceUbPreemptsDirectPriority) {
  std::vector<EndpointConfig> local = {
      MakeUbEp("local_1", "", "device", "default"), MakeUbEp("local_2", "", "host", "default"),
      MakeDirectEp(kProtocolHccs, kPlacementDevice), MakeDirectEp(kProtocolUboe, kPlacementDevice)};
  std::vector<EndpointConfig> remote = {
      MakeUbEp("remote_1", "", "device", "default"), MakeUbEp("remote_2", "", "host", "default"),
      MakeDirectEp(kProtocolHccs, kPlacementDevice), MakeDirectEp(kProtocolUboe, kPlacementDevice)};

  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  Status st = EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::UB);
  ASSERT_EQ(matched_pairs.size(), 4U);
}

TEST_F(HixlClientUTest, EndpointMatcherSameInstancePrefersHccs) {
  std::vector<EndpointConfig> local = {
      MakeDirectEp(kProtocolHccs, "superpod1-1"), MakeDirectEp(kProtocolUboe, "superpod1-1"),
      MakeDirectEp(kProtocolUbRtp, "superpod1-1"), MakeDirectEp(kProtocolRoce, "superpod1-1")};
  std::vector<EndpointConfig> remote = local;
  MatchAndVerifyCommType(local, remote, CommType::COMM_TYPE_HCCS);
}

TEST_F(HixlClientUTest, EndpointMatcherSameInstanceFallsBackToUboe) {
  std::vector<EndpointConfig> local = {MakeDirectEp(kProtocolUboe, "superpod1-1"),
                                       MakeDirectEp(kProtocolUbRtp, "superpod1-1"),
                                       MakeDirectEp(kProtocolRoce, "superpod1-1")};
  std::vector<EndpointConfig> remote = local;
  MatchAndVerifyCommType(local, remote, CommType::COMM_TYPE_UBOE);
}

TEST_F(HixlClientUTest, EndpointMatcherSameInstanceFallsBackToUbg) {
  std::vector<EndpointConfig> local = {MakeDirectEp(kProtocolUbRtp, "superpod1-1"),
                                       MakeDirectEp(kProtocolRoce, "superpod1-1")};
  std::vector<EndpointConfig> remote = local;
  MatchAndVerifyCommType(local, remote, CommType::COMM_TYPE_UBG);
}

TEST_F(HixlClientUTest, EndpointMatcherSameInstanceFallsBackToDeviceRoce) {
  std::vector<EndpointConfig> local = {MakeDirectEp(kProtocolRoce, "superpod1-1")};
  std::vector<EndpointConfig> remote = local;
  MatchAndVerifyCommType(local, remote, CommType::COMM_TYPE_ROCE);
}

TEST_F(HixlClientUTest, EndpointMatcherSameInstancePrefersUbBeforeScaleOut) {
  std::vector<EndpointConfig> local = {
      MakeUbEp("local_1", "remote_1", "device"), MakeUbEp("local_2", "remote_2", "host"),
      MakeDirectEp(kProtocolUbRtp, "superpod1-1"), MakeDirectEp(kProtocolRoce, "superpod1-1")};
  std::vector<EndpointConfig> remote = {
      MakeUbEp("remote_1", "local_1", "device"), MakeUbEp("remote_2", "local_2", "host"),
      MakeDirectEp(kProtocolUbRtp, "superpod1-1"), MakeDirectEp(kProtocolRoce, "superpod1-1")};
  MatchAndVerify(local, remote, 2U, TransportKind::UB);
}

TEST_F(HixlClientUTest, EndpointMatcherDirectMatchRequiresSamePlacement) {
  auto makeEp = [](const std::string &protocol, const std::string &placement) {
    EndpointConfig ep{};
    ep.protocol = protocol;
    ep.comm_id = "127.0.0.1";
    ep.placement = placement;
    ep.net_instance_id = "superpod1-1";
    return ep;
  };
  std::vector<EndpointConfig> local = {makeEp(kProtocolRoce, kPlacementDevice)};
  std::vector<EndpointConfig> remote = {makeEp(kProtocolRoce, kPlacementHost)};
  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  Status st = EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind);
  EXPECT_EQ(st, PARAM_INVALID);
  EXPECT_TRUE(matched_pairs.empty());
}

TEST_F(HixlClientUTest, EndpointMatcherPureDeviceUbCtpUsesDirectTransport) {
  std::vector<EndpointConfig> local = {MakeUbEp("local_1", "remote_1", "device")};
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_1", "local_1", "device")};

  EndpointPair matched_pair;
  MatchSingleDirectAndVerify(local, remote, CommType::COMM_TYPE_UB_D2D, matched_pair);
  EXPECT_EQ(matched_pair.local.protocol, kProtocolUbCtp);
  EXPECT_EQ(matched_pair.remote.protocol, kProtocolUbCtp);
}

TEST_F(HixlClientUTest, EndpointMatcherDeviceUbCtpDirectUsesGroupMatchResult) {
  std::vector<EndpointConfig> local = {MakeUbEp("local_direct", "other_remote", "device"),
                                       MakeUbEp("local_pg", "", "device", "plane_pg_0")};
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_direct", "other_local", "device"),
                                        MakeUbEp("remote_pg", "", "device", "plane_pg_0")};

  EndpointPair matched_pair;
  MatchSingleDirectAndVerify(local, remote, CommType::COMM_TYPE_UB_D2D, matched_pair);
  EXPECT_EQ(matched_pair.local.comm_id, "local_pg");
  EXPECT_EQ(matched_pair.remote.comm_id, "remote_pg");
  EXPECT_EQ(matched_pair.local.plane, "plane_pg_0");
}

TEST_F(HixlClientUTest, EndpointMatcherUbCtpAllDeviceUsesDirectWithOtherEndpoint) {
  std::vector<EndpointConfig> local = {MakeUbEp("local_1", "remote_1", "device"),
                                       MakeDirectEp(kProtocolUboe, kPlacementDevice)};
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_1", "local_1", "device"),
                                        MakeDirectEp(kProtocolUboe, kPlacementDevice)};

  EndpointPair matched_pair;
  MatchSingleDirectAndVerify(local, remote, CommType::COMM_TYPE_UB_D2D, matched_pair);
  EXPECT_EQ(matched_pair.local.protocol, kProtocolUbCtp);
  EXPECT_EQ(matched_pair.remote.protocol, kProtocolUbCtp);
}

TEST_F(HixlClientUTest, EndpointMatcherIgnoresIntraRoceEnv) {
  std::vector<EndpointConfig> local = {MakeUbEp("local_1", "", "device", "default"),
                                       MakeDirectEp(kProtocolRoce, kPlacementDevice)};
  std::vector<EndpointConfig> remote = {MakeUbEp("remote_1", "", "device", "default"),
                                        MakeDirectEp(kProtocolRoce, kPlacementDevice)};

  EnvGuard env_guard("HCCL_INTRA_ROCE_ENABLE", "1");
  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;
  Status st = EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(transport_kind, TransportKind::DIRECT);
  ASSERT_EQ(matched_pairs.size(), 1U);
  EXPECT_EQ(matched_pairs[0].type, CommType::COMM_TYPE_UB_D2D);
  EXPECT_EQ(matched_pairs[0].local.protocol, kProtocolUbCtp);
  EXPECT_EQ(matched_pairs[0].remote.protocol, kProtocolUbCtp);
}

TEST_F(HixlClientUTest, EndpointMatcherCrossInstanceFailureLogsEndpointDetails) {
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  const std::vector<std::string> patterns = {"EndpointMatcher failed, cross_instance:1",
                                             "local endpoint[0]:{EndpointConfig{protocol: hccs",
                                             "net_instance_id: superpod-local",
                                             "remote endpoint[0]:{EndpointConfig{protocol: roce",
                                             "net_instance_id: superpod-remote",
                                             "placement: host",
                                             "device_info: DeviceInfoConfig"};
  for (const auto &pattern : patterns) {
    log_capture->AddCapturePattern(pattern);
  }
  log_capture->SetLevelInfo();
  llm::SlogStub::SetInstance(log_capture);

  EndpointConfig local = MakeDirectEp(kProtocolHccs, "superpod-local");
  EndpointConfig remote = MakeDirectEp(kProtocolRoce, "superpod-remote");
  remote.placement = kPlacementHost;
  std::vector<EndpointConfig> local_eps = {local};
  std::vector<EndpointConfig> remote_eps = {remote};
  std::vector<EndpointPair> matched_pairs;
  TransportKind transport_kind;

  Status st = EndpointMatcher::MatchEndpoints(local_eps, remote_eps, matched_pairs, transport_kind);

  EXPECT_EQ(st, PARAM_INVALID);
  EXPECT_TRUE(log_capture->WaitForAllPatternsCaptured(kCaptureLogTimeoutMs));
  for (const auto &pattern : patterns) {
    EXPECT_TRUE(log_capture->IsPatternCaptured(pattern)) << "Log pattern capture failed: " << pattern;
  }
  llm::SlogStub::SetInstance(nullptr);
}

TEST_F(HixlClientUTest, EndpointMatcherSameSuperPodPrefersUbmemOverHccs) {
  EndpointConfig local_ubmem = MakeDirectEp(kProtocolUbmem, "5");
  EndpointConfig remote_ubmem = MakeDirectEp(kProtocolUbmem, "5");
  EndpointConfig local_hccs = MakeDirectEp(kProtocolHccs, "5");
  EndpointConfig remote_hccs = MakeDirectEp(kProtocolHccs, "5");
  std::vector<EndpointPair> pairs;
  TransportKind type{};
  ASSERT_EQ(EndpointMatcher::MatchEndpoints({local_hccs, local_ubmem}, {remote_hccs, remote_ubmem}, pairs, type),
            SUCCESS);
  EXPECT_EQ(type, TransportKind::DIRECT);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].type, CommType::COMM_TYPE_UBMEM);
  EXPECT_EQ(pairs[0].local.protocol, kProtocolUbmem);
}

TEST_F(HixlClientUTest, EndpointMatcherSameSuperPodRejectsHostUbmem) {
  EndpointConfig local = MakeDirectEp(kProtocolUbmem, "5");
  local.placement = kPlacementHost;
  EndpointConfig remote = MakeDirectEp(kProtocolUbmem, "5");
  remote.placement = kPlacementHost;
  std::vector<EndpointPair> pairs;
  TransportKind type{};
  EXPECT_EQ(EndpointMatcher::MatchEndpoints({local}, {remote}, pairs, type), PARAM_INVALID);
  EXPECT_TRUE(pairs.empty());
}

TEST_F(HixlClientUTest, EndpointMatcherCrossSuperPodSkipsUbmemAndUsesRoceDevice) {
  EndpointConfig local_ubmem = MakeDirectEp(kProtocolUbmem, "5");
  EndpointConfig remote_ubmem = MakeDirectEp(kProtocolUbmem, "6");
  EndpointConfig local_roce = MakeDirectEp(kProtocolRoce, "5");
  EndpointConfig remote_roce = MakeDirectEp(kProtocolRoce, "6");
  std::vector<EndpointPair> pairs;
  TransportKind type{};
  EXPECT_EQ(EndpointMatcher::MatchEndpoints({local_ubmem}, {remote_ubmem}, pairs, type), PARAM_INVALID);
  pairs.clear();
  ASSERT_EQ(EndpointMatcher::MatchEndpoints({local_ubmem, local_roce}, {remote_ubmem, remote_roce}, pairs, type),
            SUCCESS);
  EXPECT_EQ(type, TransportKind::DIRECT);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].type, CommType::COMM_TYPE_ROCE);
}

TEST_F(HixlClientUTest, EndpointMatcherMixedProtocolUsesNetInstanceToSelectProtocol) {
  const auto local_ubmem = MakeDirectEp(kProtocolUbmem, "superpod-1");
  const auto remote_ubmem = MakeDirectEp(kProtocolUbmem, "superpod-1");
  const auto local_roce = MakeDirectEp(kProtocolRoce, "superpod-1");
  const auto remote_roce = MakeDirectEp(kProtocolRoce, "superpod-1");
  std::vector<EndpointPair> pairs;
  TransportKind type{};

  ASSERT_EQ(EndpointMatcher::MatchEndpoints({local_roce, local_ubmem}, {remote_roce, remote_ubmem}, pairs, type),
            SUCCESS);
  EXPECT_EQ(type, TransportKind::DIRECT);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].type, CommType::COMM_TYPE_UBMEM);

  pairs.clear();
  auto cross_local_ubmem = local_ubmem;
  auto cross_remote_ubmem = remote_ubmem;
  auto cross_local_roce = local_roce;
  auto cross_remote_roce = remote_roce;
  cross_local_ubmem.net_instance_id = "superpod-2";
  cross_remote_ubmem.net_instance_id = "superpod-3";
  cross_local_roce.net_instance_id = "superpod-2";
  cross_remote_roce.net_instance_id = "superpod-3";
  ASSERT_EQ(EndpointMatcher::MatchEndpoints({cross_local_roce, cross_local_ubmem},
                                            {cross_remote_roce, cross_remote_ubmem}, pairs, type),
            SUCCESS);
  EXPECT_EQ(type, TransportKind::DIRECT);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].type, CommType::COMM_TYPE_ROCE);
}

TEST_F(HixlClientUTest, EndpointMatcherUbMemRejectsEmptyEndpoints) {
  std::vector<EndpointPair> pairs;
  TransportKind type{};
  EXPECT_EQ(EndpointMatcher::MatchEndpoints({}, {}, pairs, type), PARAM_INVALID);
}

}  // namespace hixl
