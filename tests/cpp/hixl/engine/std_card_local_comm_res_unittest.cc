/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>

#include "ascendcl_stub.h"
#include "endpoint_generator/endpoint_generator.h"
#include "endpoint_generator/endpoint_generator_base.h"
#include "endpoint_generator/local_comm_res_generator_v1.h"
#include "endpoint_generator/pcie_endpoint_generator.h"
#include "engine/endpoint_test_utils.h"
#include "engine/hixl_options.h"
#include "engine/routing/endpoint_matcher.h"
#include "hixl/hixl_types.h"

extern "C" {
void DcmiStubSetInitRet(int ret);
void DcmiStubSetMainboardId(unsigned int id, int ret);
void DcmiStubSetLogicId(unsigned int id, int ret);
void DcmiStubSetSuperPodId(unsigned int id, int ret);
void DcmiStubSetServerIndex(unsigned int server_index);
}

namespace hixl {
namespace {
void ResetDcmi() {
  DcmiStubSetInitRet(0);
  DcmiStubSetMainboardId(0x3U, 0);
  DcmiStubSetLogicId(0U, 0);
  DcmiStubSetSuperPodId(9U, 0);
}

std::string WriteTempTopo(const std::string &body) {
  char path[] = "/tmp/hixl_std_card_topoXXXXXX";
  const int fd = mkstemp(path);
  EXPECT_GE(fd, 0);
  if (fd >= 0) {
    close(fd);
  }
  std::ofstream out(path);
  out << body;
  return path;
}

EndpointConfig MakeUb(int32_t local_id, const std::string &dst, const std::string &server_id) {
  EndpointConfig ep{};
  ep.protocol = kProtocolUbCtp;
  ep.placement = kPlacementDevice;
  ep.device_info.local_id = local_id;
  ep.dst_eid = dst;
  ep.server_id = server_id;
  ep.net_instance_id = "superpod_9";
  ep.comm_id = "eid-" + std::to_string(local_id) + "-" + dst;
  return ep;
}

EndpointConfig MakePcie(int32_t phy_id, const std::string &server_id) {
  EndpointConfig ep{};
  ep.protocol = kProtocolPcie;
  ep.placement = kPlacementDevice;
  ep.comm_id = std::to_string(phy_id);
  ep.device_info.local_id = phy_id;
  ep.server_id = server_id;
  ep.net_instance_id = "superpod_9";
  return ep;
}

int32_t CountProtocol(const std::vector<EndpointConfig> &endpoints, const char *protocol) {
  int32_t count = 0;
  for (const auto &ep : endpoints) {
    if (ep.protocol == protocol) {
      ++count;
    }
  }
  return count;
}

Status BuildWithTopo(const std::string &desc, const std::string &topo_path,
                     std::vector<EndpointConfig> &endpoint_list) {
  std::string json = "{\"comm_resource_config.protocol_desc\":[\"";
  json += desc;
  json += "\"],\"topo_file_path\":\"";
  json += topo_path;
  json += "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(json.c_str());
  HixlOptions parsed;
  const Status parse_ret = HixlOptions::Parse(options, parsed);
  if (parse_ret != SUCCESS) {
    return parse_ret;
  }
  std::string local_comm_res;
  endpoint_list.clear();
  return EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list);
}

std::vector<EndpointConfig> UbEdges(const LocalCommRes &res) {
  std::vector<EndpointConfig> edges;
  for (const auto &ep : res.endpoint_list) {
    if (ep.protocol == kProtocolUbCtp) {
      edges.push_back(ep);
    }
  }
  return edges;
}
}  // namespace

class StdCardLocalCommResTest : public ::testing::Test {
 protected:
  void TearDown() override {
    ResetDcmi();
    DcmiStubSetServerIndex(0U);
  }
};

TEST_F(StdCardLocalCommResTest, FourPUsesThreeMeshEdges) {
  ResetDcmi();
  DcmiStubSetMainboardId(0x6cU, 0);
  LocalCommRes res;
  ASSERT_EQ(GenerateLocalCommRes(0, LocalCommResGenerateMode::kDeviceOnly, res), SUCCESS);
  const auto edges = UbEdges(res);
  ASSERT_EQ(edges.size(), 3U);
  EXPECT_EQ(edges[0].comm_id, "000000000000000000100000dfdf0020");
  EXPECT_EQ(edges[0].dst_eid, "npu:3");
  EXPECT_EQ(edges[1].comm_id, "000000000000000000100000dfdf0028");
  EXPECT_EQ(edges[1].dst_eid, "npu:2");
  EXPECT_EQ(edges[2].comm_id, "000000000000000000100000dfdf0030");
  EXPECT_EQ(edges[2].dst_eid, "npu:1");
  EXPECT_EQ(res.net_instance_id, "superpod_9");
  EXPECT_FALSE(res.server_id.empty());

  LocalCommRes phy4;
  ASSERT_EQ(GenerateLocalCommRes(4, LocalCommResGenerateMode::kDeviceOnly, phy4), SUCCESS);
  const auto edges4 = UbEdges(phy4);
  ASSERT_EQ(edges4.size(), 3U);
  EXPECT_EQ(edges4[0].comm_id, "000000000000000000100000dfdf0020");
  EXPECT_EQ(edges4[0].dst_eid, "npu:7");
  EXPECT_EQ(edges4[1].comm_id, "000000000000000000100000dfdf0028");
  EXPECT_EQ(edges4[1].dst_eid, "npu:6");
  EXPECT_EQ(edges4[2].comm_id, "000000000000000000100000dfdf0030");
  EXPECT_EQ(edges4[2].dst_eid, "npu:5");
}

TEST_F(StdCardLocalCommResTest, VersionOnlyLocalCommResStillUsesMeshTemplate) {
  ResetDcmi();
  DcmiStubSetMainboardId(0x6cU, 0);
  LocalCommRes res;
  ASSERT_EQ(GenerateLocalCommRes(0, LocalCommResGenerateMode::kDeviceOnly, std::string(R"({"version":"1.3"})"), res),
            SUCCESS);
  const auto edges = UbEdges(res);
  ASSERT_EQ(edges.size(), 3U);
  EXPECT_EQ(edges[0].comm_id, "000000000000000000100000dfdf0020");
  EXPECT_EQ(edges[0].dst_eid, "npu:3");
  EXPECT_EQ(edges[1].comm_id, "000000000000000000100000dfdf0028");
  EXPECT_EQ(edges[1].dst_eid, "npu:2");
  EXPECT_EQ(edges[2].comm_id, "000000000000000000100000dfdf0030");
  EXPECT_EQ(edges[2].dst_eid, "npu:1");
}

TEST_F(StdCardLocalCommResTest, DeviceAndHostModeKeepsDeviceMeshOnly) {
  ResetDcmi();
  DcmiStubSetMainboardId(0x6cU, 0);
  LocalCommRes res;
  ASSERT_EQ(GenerateLocalCommRes(0, LocalCommResGenerateMode::kDeviceAndHost, res), SUCCESS);
  ASSERT_EQ(UbEdges(res).size(), 3U);
  for (const auto &ep : res.endpoint_list) {
    EXPECT_EQ(ep.placement, kPlacementDevice);
  }
  EXPECT_TRUE(res.std_card_template);
}

TEST_F(StdCardLocalCommResTest, UbCtpHostKeepsStandardCardDeviceMesh) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend950A", 0, 0, 0, 8);
  llm::AclRuntimeStub::SetInstance(acl_stub);
  ResetDcmi();
  DcmiStubSetMainboardId(0x6cU, 0);
  DcmiStubSetLogicId(0U, 0);
  DcmiStubSetSuperPodId(9U, 0);
  for (const char *desc : {"ub_ctp:host", "ub_ctp"}) {
    const std::string json = std::string(R"({"comm_resource_config.protocol_desc":[")") + desc + R"("]})";
    std::map<AscendString, AscendString> options;
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(json.c_str());
    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
    std::string local_comm_res;
    std::vector<EndpointConfig> endpoint_list;
    ASSERT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
    int32_t device_ub = 0;
    for (const auto &ep : endpoint_list) {
      EXPECT_NE(ep.placement, std::string(kPlacementHost));
      if (ep.protocol == kProtocolUbCtp && ep.placement == kPlacementDevice) {
        ++device_ub;
      }
    }
    EXPECT_EQ(device_ub, 3);
  }
  llm::AclRuntimeStub::Reset();
}

// A user topo file selects PCIe without GetMainboardId. The mainboard query is forced to fail.
TEST_F(StdCardLocalCommResTest, UserTopoGeneratesPcieWithoutMainboardId) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend950A", 0, 0, 0, 8);
  llm::AclRuntimeStub::SetInstance(acl_stub);
  ResetDcmi();
  DcmiStubSetMainboardId(0U, -1);
  DcmiStubSetLogicId(0U, 0);
  DcmiStubSetSuperPodId(9U, 0);
  const std::string path = WriteTempTopo(R"({
    "edge_list": [{"local_a": 0, "protocols": ["PCIE"], "link_type": "PEER2NET", "topo_type": "CLOS"}]
  })");
  std::vector<EndpointConfig> pcie_only;
  ASSERT_EQ(BuildWithTopo("pcie:device", path, pcie_only), SUCCESS);
  EXPECT_EQ(CountProtocol(pcie_only, kProtocolPcie), 1);
  ASSERT_FALSE(pcie_only.empty());
  EXPECT_EQ(pcie_only.front().comm_id, "0");
  unlink(path.c_str());
  llm::AclRuntimeStub::Reset();
}

// An explicit topo is not best effort. Illegal JSON fails Initialize even with an empty protocol_desc.
TEST_F(StdCardLocalCommResTest, ExplicitIllegalTopoWithoutProtocolDescFails) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend950A", 0, 0, 0, 8);
  llm::AclRuntimeStub::SetInstance(acl_stub);
  ResetDcmi();
  DcmiStubSetMainboardId(0x6cU, 0);
  DcmiStubSetLogicId(0U, 0);
  unsetenv("HCCL_INTRA_ROCE_ENABLE");
  const std::string path = WriteTempTopo("not-json");
  const std::string json = std::string("{\"topo_file_path\":\"") + path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(json.c_str());
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), FAILED);
  EXPECT_TRUE(endpoint_list.empty());
  unlink(path.c_str());
  llm::AclRuntimeStub::Reset();
}

TEST_F(StdCardLocalCommResTest, ExplicitPcieFailsWhenDeviceTopoMissing) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend950A", 0, 3, 0, 8);
  llm::AclRuntimeStub::SetInstance(acl_stub);
  ResetDcmi();
  DcmiStubSetMainboardId(0x3U, 0);
  DcmiStubSetLogicId(0U, 0);
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["pcie:device"]})";
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(EndpointGenerator::AutoGenEndpointList(parsed, "", endpoint_list), PARAM_INVALID);
  EXPECT_TRUE(endpoint_list.empty());
  llm::AclRuntimeStub::Reset();
}

TEST_F(StdCardLocalCommResTest, StdCardFullmeshDoesNotRequireDeviceTopo) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend950A", 0, 0, 0, 8);
  llm::AclRuntimeStub::SetInstance(acl_stub);
  ResetDcmi();
  DcmiStubSetMainboardId(0x6cU, 0);
  DcmiStubSetLogicId(0U, 0);
  DcmiStubSetSuperPodId(9U, 0);
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ub_ctp:device"]})";
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  ASSERT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  EXPECT_EQ(CountProtocol(endpoint_list, kProtocolUbCtp), 3);
  EXPECT_EQ(CountProtocol(endpoint_list, kProtocolPcie), 0);
  llm::AclRuntimeStub::Reset();
}

// A copied FM16 topo keeps the FM16 path when its name is not atlas_850_2.json.
// Mesh plus CLOS is not FM16 unless the file name is the canonical one.
TEST_F(StdCardLocalCommResTest, RenamedMeshWithoutClosIsFm16) {
  const std::string mesh_path = WriteTempTopo(R"({
    "edge_list": [{"local_a": 0, "local_b": 1, "link_type": "PEER2PEER", "topo_type": "1DMESH"}]
  })");
  TopoData mesh_topo;
  ASSERT_EQ(ParseTopoFile(mesh_path, mesh_topo), SUCCESS);
  EXPECT_TRUE(mesh_topo.is_fm16);
  unlink(mesh_path.c_str());

  const std::string mixed_path = WriteTempTopo(R"({
    "edge_list": [
      {"local_a": 0, "local_b": 1, "link_type": "PEER2PEER", "topo_type": "1DMESH"},
      {"local_a": 0, "link_type": "PEER2NET", "topo_type": "CLOS"}
    ]
  })");
  TopoData mixed_topo;
  ASSERT_EQ(ParseTopoFile(mixed_path, mixed_topo), SUCCESS);
  EXPECT_FALSE(mixed_topo.is_fm16);
  unlink(mixed_path.c_str());

  char dir[] = "/tmp/hixl_fm16_name_XXXXXX";
  ASSERT_NE(mkdtemp(dir), nullptr);
  const std::string named_path = std::string(dir) + "/atlas_850_2.json";
  std::ofstream named_out(named_path.c_str());
  named_out << R"({"edge_list":[{"local_a":0,"link_type":"PEER2NET","topo_type":"CLOS"}]})";
  named_out.close();
  TopoData named_topo;
  ASSERT_EQ(ParseTopoFile(named_path, named_topo), SUCCESS);
  EXPECT_TRUE(named_topo.is_fm16);
  unlink(named_path.c_str());
  rmdir(dir);
}

TEST_F(StdCardLocalCommResTest, MissingMainboardStopsAutoGenWithoutUserTopo) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend950A", 0, 0, 0, 8);
  llm::AclRuntimeStub::SetInstance(acl_stub);
  ResetDcmi();
  DcmiStubSetMainboardId(0U, -1);
  DcmiStubSetLogicId(0U, 0);
  const std::string json = R"({"comm_resource_config.protocol_desc":["ub_ctp:device"]})";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(json.c_str());
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_NE(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  llm::AclRuntimeStub::Reset();
}

TEST_F(StdCardLocalCommResTest, MainboardFailureKeepsStandardCardPhyId) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend950A", 0, 0, 0, 8);
  llm::AclRuntimeStub::SetInstance(acl_stub);
  ResetDcmi();
  DcmiStubSetMainboardId(0U, -1);
  DcmiStubSetLogicId(0U, 0);
  DcmiStubSetServerIndex(1U);
  std::vector<EndpointConfig> endpoints = {MakeUb(0, "npu:3", "10.0.0.1")};
  EXPECT_NE(EndpointGenerator::PopulateLocalDeviceInfo(endpoints), SUCCESS);
  EXPECT_EQ(endpoints[0].device_info.local_id, endpoints[0].device_info.phy_device_id);
  llm::AclRuntimeStub::Reset();
}

TEST_F(StdCardLocalCommResTest, UserTopoStampsFm16WithoutMainboardId) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend950A", 0, 0, 0, 8);
  llm::AclRuntimeStub::SetInstance(acl_stub);
  ResetDcmi();
  DcmiStubSetMainboardId(0U, -1);
  DcmiStubSetLogicId(0U, 0);
  DcmiStubSetSuperPodId(9U, 0);
  DcmiStubSetServerIndex(1U);
  std::vector<EndpointConfig> endpoints = {MakeUb(0, "npu:0", "10.0.0.1")};
  ASSERT_EQ(EndpointGenerator::PopulateLocalDeviceInfo(endpoints, true), SUCCESS);
  EXPECT_EQ(endpoints[0].device_info.local_id, 8);
  llm::AclRuntimeStub::Reset();
}

TEST_F(StdCardLocalCommResTest, OnePAndTwoPKeepNoFullmesh) {
  ResetDcmi();
  DcmiStubSetMainboardId(0x6aU, 0);
  LocalCommRes two_p;
  ASSERT_EQ(GenerateLocalCommRes(2, LocalCommResGenerateMode::kDeviceOnly, two_p), SUCCESS);
  EXPECT_TRUE(UbEdges(two_p).empty());
  EXPECT_EQ(two_p.net_instance_id, "superpod_9");
  EXPECT_FALSE(two_p.server_id.empty());

  DcmiStubSetMainboardId(0x68U, 0);
  LocalCommRes no_mesh;
  ASSERT_EQ(GenerateLocalCommRes(1, LocalCommResGenerateMode::kDeviceOnly, no_mesh), SUCCESS);
  EXPECT_TRUE(UbEdges(no_mesh).empty());
  EXPECT_EQ(no_mesh.net_instance_id, "superpod_9");
}

TEST_F(StdCardLocalCommResTest, PcieCommIdIsPhyIdWhenTopoHasPcie) {
  ResetDcmi();
  const std::string path = WriteTempTopo(R"({
    "edge_list": [
      {"local_a": 5, "protocols": ["PCIE"], "link_type": "PEER2NET", "topo_type": "CLOS"},
      {"local_a": 1, "protocols": ["UB_CTP"], "link_type": "PEER2PEER", "topo_type": "1DMESH"}
    ]
  })");
  TopoData topo_data;
  ASSERT_EQ(ParseTopoFile(path, topo_data), SUCCESS);
  std::vector<EndpointConfig> endpoints;
  ASSERT_EQ(PcieEndpointGenerator::GeneratePcieEndpoints(5, topo_data, endpoints), SUCCESS);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].protocol, kProtocolPcie);
  EXPECT_EQ(endpoints[0].comm_id, "5");
  EXPECT_TRUE(endpoints[0].dst_eid.empty());
  unlink(path.c_str());

  const std::string other = WriteTempTopo(R"({
    "edge_list": [{"local_a": 1, "protocols": ["PCIE"], "link_type": "PEER2NET", "topo_type": "CLOS"}]
  })");
  TopoData other_topo;
  ASSERT_EQ(ParseTopoFile(other, other_topo), SUCCESS);
  std::vector<EndpointConfig> missed;
  ASSERT_EQ(PcieEndpointGenerator::GeneratePcieEndpoints(0, other_topo, missed), SUCCESS);
  EXPECT_TRUE(missed.empty());
  unlink(other.c_str());
}

TEST(ProtocolDescPcieTest, PcieRequiresDevicePlacementAndUbCtpFiltersIt) {
  std::set<std::string> desc;
  EXPECT_NE(EndpointGeneratorBase::ParseProtocolDesc({"pcie"}, desc), SUCCESS);
  desc.clear();
  ASSERT_EQ(EndpointGeneratorBase::ParseProtocolDesc({"pcie:device"}, desc), SUCCESS);
  EXPECT_EQ(desc.count("pcie:device"), 1U);
  EXPECT_NE(EndpointGeneratorBase::ParseProtocolDesc({"pcie:host"}, desc), SUCCESS);

  std::vector<EndpointConfig> endpoints = {MakeUb(0, "npu:1", "10.0.0.1"), MakePcie(0, "10.0.0.1")};
  endpoints.push_back(EndpointConfig{});
  endpoints.back().protocol = kProtocolUboe;
  endpoints.back().placement = kPlacementDevice;
  ASSERT_EQ(EndpointGeneratorBase::FilterEndpointsByProtocolDescList({"ub_ctp:device"}, endpoints), SUCCESS);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].protocol, kProtocolUbCtp);

  endpoints = {MakePcie(1, "10.0.0.1")};
  endpoints.push_back(EndpointConfig{});
  endpoints.back().protocol = kProtocolUboe;
  endpoints.back().placement = kPlacementDevice;
  ASSERT_EQ(EndpointGeneratorBase::FilterEndpointsByProtocolDescList({"uboe:device"}, endpoints), SUCCESS);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].protocol, kProtocolUboe);
}

TEST(StdCardMatcherTest, FullmeshBeatsPcieAndServerIdBlocksCrossHost) {
  std::vector<EndpointConfig> local = {MakeUb(1, "npu:3", "10.0.0.1"), MakePcie(1, "10.0.0.1")};
  std::vector<EndpointConfig> remote = {MakeUb(3, "npu:1", "10.0.0.1"), MakePcie(3, "10.0.0.1")};
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.protocol, kProtocolUbCtp);

  local = {MakeUb(1, "npu:0", "10.0.0.1"), MakeUb(1, "npu:2", "10.0.0.1"), MakeUb(1, "npu:3", "10.0.0.1"),
           MakePcie(1, "10.0.0.1")};
  remote = {MakeUb(5, "npu:4", "10.0.0.1"), MakeUb(5, "npu:6", "10.0.0.1"), MakeUb(5, "npu:7", "10.0.0.1"),
            MakePcie(5, "10.0.0.1")};
  pairs.clear();
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.protocol, kProtocolPcie);
  EXPECT_EQ(pairs[0].type, CommType::COMM_TYPE_PCIE);

  local = {MakeUb(1, "npu:3", "10.0.0.1"), MakePcie(1, "10.0.0.1")};
  remote = {MakeUb(3, "npu:1", "10.0.0.2"), MakePcie(3, "10.0.0.2")};
  pairs.clear();
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), PARAM_INVALID);
  EXPECT_TRUE(pairs.empty());

  local = {MakeUb(1, "npu:3", "")};
  remote = {MakeUb(3, "npu:1", "")};
  pairs.clear();
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
  EXPECT_EQ(pairs[0].local.protocol, kProtocolUbCtp);
}

TEST(StdCardMatcherTest, PcieDeviceProtocolDescSelectsPcie) {
  std::vector<EndpointConfig> local = {MakePcie(1, "10.0.0.1")};
  std::vector<EndpointConfig> remote = {MakePcie(3, "10.0.0.1")};
  GlobalResourceConfig grc;
  grc.comm_resource_config.protocol_desc = std::vector<std::string>{"pcie:device"};
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport, grc), SUCCESS);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.protocol, kProtocolPcie);
}

TEST_F(StdCardLocalCommResTest, ExplicitTopoPathStillUsesFixedMesh) {
  ResetDcmi();
  DcmiStubSetMainboardId(0x6cU, 0);
  LocalCommRes res;
  ASSERT_EQ(GenerateLocalCommRes(0, "/no/such/std_card_topo.json", LocalCommResGenerateMode::kDeviceOnly, res),
            SUCCESS);
  EXPECT_EQ(UbEdges(res).size(), 3U);
  EXPECT_EQ(UbEdges(res)[0].dst_eid, "npu:3");
}

TEST_F(StdCardLocalCommResTest, MatchProductFormSelectsAtlas350Files) {
  std::string name;
  ASSERT_TRUE(TopoFileFinder::MatchProductForm(0x68U, 0U, name));
  EXPECT_EQ(name, "atlas_350_1.json");
  ASSERT_TRUE(TopoFileFinder::MatchProductForm(0x6aU, 0U, name));
  EXPECT_EQ(name, "atlas_350_2.json");
  ASSERT_TRUE(TopoFileFinder::MatchProductForm(0x6cU, 0U, name));
  EXPECT_EQ(name, "atlas_350_3.json");
}

TEST_F(StdCardLocalCommResTest, PcieUsesLocalBAndSkipsUnusableTopo) {
  ResetDcmi();
  const std::string path = WriteTempTopo(R"({
    "edge_list": [{"local_b": 4, "protocols": ["PCIE", 1], "link_type": "PEER2NET", "topo_type": "CLOS"}]
  })");
  TopoData topo_data;
  ASSERT_EQ(ParseTopoFile(path, topo_data), SUCCESS);
  std::vector<EndpointConfig> endpoints;
  ASSERT_EQ(PcieEndpointGenerator::GeneratePcieEndpoints(4, topo_data, endpoints), SUCCESS);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].comm_id, "4");
  unlink(path.c_str());

  std::vector<EndpointConfig> skipped;
  ASSERT_EQ(PcieEndpointGenerator::GeneratePcieEndpoints(4, TopoData{}, skipped), SUCCESS);
  EXPECT_TRUE(skipped.empty());
}

TEST_F(StdCardLocalCommResTest, StdCardDoesNotRemapFm16LocalId) {
  ResetDcmi();
  DcmiStubSetMainboardId(0x6cU, 0);
  DcmiStubSetServerIndex(1U);
  EndpointConfig ep = MakeUb(0, "npu:3", "10.0.0.1");
  std::vector<EndpointConfig> endpoints = {ep};
  ASSERT_EQ(EndpointGenerator::PopulateLocalDeviceInfo(endpoints), SUCCESS);
  EXPECT_EQ(endpoints[0].device_info.local_id, endpoints[0].device_info.phy_device_id);
}

TEST(ProtocolDescPcieTest, ExplicitPcieKeepsPcieAndDropsOtherProtocols) {
  std::vector<EndpointConfig> endpoints = {MakePcie(2, "10.0.0.1"), MakeUb(2, "npu:3", "10.0.0.1")};
  endpoints.push_back(EndpointConfig{});
  endpoints.back().protocol = kProtocolUboe;
  endpoints.back().placement = kPlacementDevice;
  ASSERT_EQ(EndpointGeneratorBase::FilterEndpointsByProtocolDescList({"pcie:device"}, endpoints), SUCCESS);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].protocol, kProtocolPcie);
}

// An explicit topo leaves mainboard_id at 0. Host generation still queries it for is_server.
// Device-only generation does not, so a failed query does not stop that path.
TEST_F(StdCardLocalCommResTest, ExplicitTopoHostModeQueriesMainboardWhenIdMissing) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend950A", 0, 0, 0, 8);
  llm::AclRuntimeStub::SetInstance(acl_stub);
  ResetDcmi();
  DcmiStubSetLogicId(0U, 0);
  DcmiStubSetMainboardId(0x25U, -1);
  TopoData topo;
  topo.mainboard_id = 0U;
  const std::string user_json;
  Fm16SpodSnapshot snapshot;
  LocalCommRes res;
  const LocalCommResTopoInput host_input{0, topo, LocalCommResGenerateMode::kDeviceAndHost, user_json, snapshot};
  EXPECT_EQ(GenerateLocalCommResFromTopo(host_input, res), FAILED);

  const LocalCommResTopoInput device_input{0, topo, LocalCommResGenerateMode::kDeviceOnly, user_json, snapshot};
  EXPECT_EQ(GenerateLocalCommResFromTopo(device_input, res), PARAM_INVALID);
  llm::AclRuntimeStub::Reset();
}

TEST(PcieConvertTest, NumericCommIdBecomesIdAddress) {
  EndpointConfig ep = MakePcie(6, "10.0.0.1");
  ep.device_info.phy_device_id = 6;
  ep.device_info.super_device_id = 1;
  ep.device_info.super_pod_id = 2;
  EndpointDesc endpoint{};
  ASSERT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_PCIE);
  EXPECT_EQ(endpoint.commAddr.type, COMM_ADDR_TYPE_ID);
  EXPECT_EQ(endpoint.commAddr.id, 6U);
}

}  // namespace hixl
