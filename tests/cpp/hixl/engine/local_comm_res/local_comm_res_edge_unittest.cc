/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

/**
 * @file local_comm_res_edge_unittest.cc
 * @brief LocalCommRes 边生成用例
 */

#include <gtest/gtest.h>
#include <string>
#include <vector>
#include <map>
#include <cstdint>

#include "local_comm_res_generator_v1.h"
#include "engine/local_comm_res/local_comm_res_test_helpers.h"

// DCMI 桩函数控制接口（定义在 tests/depends/dcmi/src/dcmi_stub.cc）
extern "C" {
void DcmiStubSetInitRet(int ret);
void DcmiStubSetMainboardId(unsigned int id, int ret);
void DcmiStubSetLogicId(unsigned int id, int ret);
void DcmiStubForceLogicId(unsigned int id);
void DcmiStubSetUrmaDeviceCnt(unsigned int cnt, int ret);
void DcmiStubSetUrmaDeviceCntFailForNpu(int npu_id, int ret);
void DcmiStubSetSuperPodId(unsigned int id, int ret);
void DcmiStubSetSuperPodType(unsigned int type);
void DcmiStubSetServerIndex(unsigned int server_index);
int DcmiStubDeviceInfoCalls(void);
void DcmiStubSetEidCount(int count);
void DcmiStubSetMeshDieId(int die);
}

namespace hixl {
namespace test {

using namespace local_comm_res_test;

namespace {
constexpr const char *kLinkTypePeer2Net = "PEER2NET";
constexpr const char *kTopoTypeClos = "CLOS";
}  // anonymous namespace

class LocalCommResEdgeTest : public LocalCommResMmpaTestBase {
 protected:
  void SetUp() override {
    LocalCommResMmpaTestBase::SetUp();
    ResetDcmiStub();
  }
};

namespace {
RouteData MakeTwoEntryRouteData() {
  RouteData route_data;
  RouteEntry e1;
  e1.device_id = 0;
  e1.local_eid = "000000000002008000100000dfdf0091";  // byte6=0x02, die_id=0
  e1.remote_eid = "0000000000f2008000100000dfdf0001";
  route_data.entries.push_back(e1);
  RouteEntry e2;
  e2.device_id = 1;
  e2.local_eid = "000000000052008000100000dfdf0091";  // byte6=0x52, die_id=1
  e2.remote_eid = "000000000072008000100000dfdf0001";
  route_data.entries.push_back(e2);
  return route_data;
}
TopoLink MakeStandardTopoLink(int32_t net_layer, const std::string &link_type, const std::string &topo_type) {
  TopoLink link;
  link.net_layer = net_layer;
  link.link_type = link_type;
  link.topo_type = topo_type;
  link.local_a = 0;
  link.local_b = 1;
  link.local_a_ports = {"0/1"};
  link.local_b_ports = {"0/2"};
  return link;
}
TopoData MakeSingleLinkTopoData(const TopoLink &link) {
  TopoData topo_data;
  topo_data.links.push_back(link);
  return topo_data;
}
TopoData MakeLegacyMeshTopoData() {
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh));
  topo_data.links.push_back(MakeStandardTopoLink(1, kLinkTypePeer2Net, kTopoTypeClos));
  return topo_data;
}
NpuRootInfo MakeRootInfo(const std::string &port, const std::string &eid) {
  NpuRootInfo info;
  info.port_to_eid[port] = eid;
  return info;
}
std::map<int32_t, NpuRootInfo> MakeNpuRootinfos(int32_t id0, const NpuRootInfo &info0, int32_t id1,
                                                const NpuRootInfo &info1) {
  std::map<int32_t, NpuRootInfo> m;
  m[id0] = info0;
  m[id1] = info1;
  return m;
}
Status RunGenerateD2DEdges(const TopoData &topo_data, const std::map<int32_t, NpuRootInfo> &npu_rootinfos,
                           int32_t phy_id, std::vector<EndpointConfig> &edges) {
  Fm16SpodSnapshot snapshot;
  return GenerateD2DEdgesWithSpod(topo_data, npu_rootinfos, phy_id, snapshot, edges);
}
}  // anonymous namespace

// --- GenerateH2DEdges ---

TEST_F(LocalCommResEdgeTest, GenerateH2DEdgesSuccess) {
  RouteData route_data = MakeTwoEntryRouteData();

  std::vector<EndpointConfig> edges;
  Status ret = GenerateH2DEdges(route_data, edges);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_EQ(edges.size(), 2U);
  EXPECT_EQ(edges[0].protocol, kProtocolUbCtp);
  EXPECT_EQ(edges[0].comm_id, "000000000002008000100000dfdf0091");
  EXPECT_EQ(edges[0].placement, kPlacementHost);
  EXPECT_EQ(edges[0].dst_eid, "0000000000f2008000100000dfdf0001");
  EXPECT_EQ(edges[1].comm_id, "000000000052008000100000dfdf0091");
  EXPECT_EQ(edges[1].dst_eid, "000000000072008000100000dfdf0001");
}

TEST_F(LocalCommResEdgeTest, GenerateH2DEdgesEmptyRoute) {
  RouteData route_data;
  std::vector<EndpointConfig> edges;
  Status ret = GenerateH2DEdges(route_data, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

// --- GenerateD2HEdges ---

TEST_F(LocalCommResEdgeTest, GenerateD2HEdgesSuccess) {
  RouteData route_data = MakeTwoEntryRouteData();

  std::vector<EndpointConfig> edges;
  Status ret = GenerateD2HEdges(route_data, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_EQ(edges.size(), 1U);  // 只取 device_id=0 的条目
  EXPECT_EQ(edges[0].protocol, kProtocolUbCtp);
  EXPECT_EQ(edges[0].comm_id, "0000000000f2008000100000dfdf0001");  // D2H: comm_id = remote_eid
  EXPECT_EQ(edges[0].placement, kPlacementDevice);
  EXPECT_EQ(edges[0].dst_eid, "000000000002008000100000dfdf0091");  // D2H: dst_eid = local_eid
}

TEST_F(LocalCommResEdgeTest, GenerateD2HEdgesEmptyRoute) {
  RouteData route_data;
  std::vector<EndpointConfig> edges;
  Status ret = GenerateD2HEdges(route_data, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

TEST_F(LocalCommResEdgeTest, GenerateD2HEdgesNoMatch) {
  // 所有 entry 的 device_id 都不匹配 phy_dev_id%8
  RouteData route_data;
  RouteEntry e1;
  e1.device_id = 1;
  e1.local_eid = "aa";
  e1.remote_eid = "bb";
  route_data.entries.push_back(e1);
  RouteEntry e2;
  e2.device_id = 2;
  e2.local_eid = "cc";
  e2.remote_eid = "dd";
  route_data.entries.push_back(e2);

  std::vector<EndpointConfig> edges;
  Status ret = GenerateD2HEdges(route_data, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

TEST_F(LocalCommResEdgeTest, GenerateD2HEdgesPhyIdGreaterThan7) {
  // phy_dev_id=8 → should match device_id=8 (direct physical ID match)
  RouteData route_data;
  RouteEntry e1;
  e1.device_id = 8;
  e1.local_eid = "aa";
  e1.remote_eid = "bb";
  route_data.entries.push_back(e1);
  RouteEntry e2;
  e2.device_id = 9;
  e2.local_eid = "cc";
  e2.remote_eid = "dd";
  route_data.entries.push_back(e2);

  std::vector<EndpointConfig> edges;
  Status ret = GenerateD2HEdges(route_data, 8, edges);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].comm_id, "bb");
  EXPECT_EQ(edges[0].dst_eid, "aa");
}

// Note: GenerateD2UEdges / GenerateH2UEdges 在 .cc 中的实际签名与 .h 声明不一致，
// 无法从 UT 直接调用，通过 GenerateLocalCommRes 集成路径间接覆盖。

// --- GenerateD2UEdges (Change #1/#3: plane_pg EID 边生成) ---

TEST_F(LocalCommResEdgeTest, GenerateD2UEdgesBothPlanes) {
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(GenerateD2UEdges("pg0_eid", "pg1_eid", edges), SUCCESS);
  ASSERT_EQ(edges.size(), 2U);
  EXPECT_EQ(edges[0].comm_id, "pg0_eid");
  EXPECT_EQ(edges[0].placement, kPlacementDevice);
  EXPECT_EQ(edges[0].plane, "plane_pg_0");
  EXPECT_EQ(edges[1].comm_id, "pg1_eid");
  EXPECT_EQ(edges[1].plane, "plane_pg_1");
}

TEST_F(LocalCommResEdgeTest, GenerateD2UEdgesOnlyPlane0) {
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(GenerateD2UEdges("pg0_eid", "", edges), SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].comm_id, "pg0_eid");
  EXPECT_EQ(edges[0].plane, "plane_pg_0");
}

TEST_F(LocalCommResEdgeTest, GenerateD2UEdgesEmpty) {
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(GenerateD2UEdges("", "", edges), SUCCESS);
  EXPECT_TRUE(edges.empty());
}

// --- GenerateH2UEdges (Change #3: Host PG EID passed as parameter) ---
// GenerateH2UEdges receives host_pg_eid (8-port PG) as a parameter

TEST_F(LocalCommResEdgeTest, GenerateH2UEdgesSuccess) {
  // host_pg_eid passed directly; both planes generated
  std::vector<EndpointConfig> edges;
  Status ret = GenerateH2UEdges("host_pg_eid", "pg0_eid", "pg1_eid", edges);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_EQ(edges.size(), 2U);
  EXPECT_EQ(edges[0].plane, "plane_pg_0");
  EXPECT_EQ(edges[1].plane, "plane_pg_1");
}

// --- GenerateD2DEdgesWithSpod ---

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesEmptyTopo) {
  TopoData topo_data;
  std::map<int32_t, NpuRootInfo> npu_rootinfos;
  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesNoRootinfoForSelf) {
  // 本卡没有 rootinfo 时跳过 D2D，不把整次生成判失败
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh));
  std::map<int32_t, NpuRootInfo> npu_rootinfos;
  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesIgnoresNetLayer) {
  // D2D is identified by PEER2PEER + 1DMESH, not net_layer
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(1, kLinkTypePeer2Peer, kTopoType1DMesh));
  auto npu_rootinfos = MakeNpuRootinfos(0, MakeRootInfo("0/1", "eid_self"), 1, MakeRootInfo("0/2", "eid_peer"));
  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].comm_id, "eid_self");
  EXPECT_EQ(edges[0].dst_eid, "npu:1");
  EXPECT_EQ(edges[0].device_info.local_id, 0);
  EXPECT_EQ(edges[0].device_info.phy_device_id, 0);
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesMatchSuccessFromLocalB) {
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh));
  auto npu_rootinfos = MakeNpuRootinfos(0, MakeRootInfo("0/1", "eid_aaa"), 1, MakeRootInfo("0/2", "eid_bbb"));
  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 1, edges);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].comm_id, "eid_bbb");
  EXPECT_EQ(edges[0].dst_eid, "npu:0");
  EXPECT_EQ(edges[0].device_info.local_id, 1);
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesSkipNonPeer2Peer) {
  // link_type=PEER2NET 应被跳过
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Net, kTopoType1DMesh));
  NpuRootInfo info = MakeRootInfo("0/1", "eid_self");
  auto npu_rootinfos = MakeNpuRootinfos(0, info, 1, info);
  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesSkipNon1DMESH) {
  // topo_type=CLOS 应被跳过
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoTypeClos));
  NpuRootInfo info = MakeRootInfo("0/1", "eid_self");
  auto npu_rootinfos = MakeNpuRootinfos(0, info, 1, info);
  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesSkipPhyIdNotInLink) {
  // phy_id=2 映射后仍不在 link(local_a=0, local_b=1) 中 → 跳过
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh));
  NpuRootInfo info = MakeRootInfo("0/1", "eid_a");
  std::map<int32_t, NpuRootInfo> npu_rootinfos;
  npu_rootinfos[0] = info;
  npu_rootinfos[1] = info;
  npu_rootinfos[2] = info;

  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 2, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesSkipEmptyPorts) {
  // 本端端口为空 → 跳过该 link，不使整次生成失败
  TopoLink link = MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh);
  link.local_a_ports = {};
  TopoData topo_data = MakeSingleLinkTopoData(link);
  NpuRootInfo info = MakeRootInfo("0/1", "eid");
  auto npu_rootinfos = MakeNpuRootinfos(0, info, 1, info);
  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesNoEidForLocalPort) {
  // 本端端口没有 EID → 跳过该 link，不使整次生成失败
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh));
  auto npu_rootinfos = MakeNpuRootinfos(0, MakeRootInfo("9/9", "eid_aaa"), 1, MakeRootInfo("0/2", "eid_bbb"));
  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(edges.empty());
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesNoRootinfoForPeerStillEmits) {
  // 对端不在可见集合也生成本端边，dst_eid 为 npu:<对端号>
  TopoData topo_data = MakeLegacyMeshTopoData();
  std::map<int32_t, NpuRootInfo> npu_rootinfos;
  npu_rootinfos[0] = MakeRootInfo("0/1", "eid_aaa");
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges), SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].dst_eid, "npu:1");
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesMatchSuccess) {
  // 正常匹配：local_a=0 有 port 0/1 → eid_aaa，local_b=1 有 port 0/2 → eid_bbb
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh));
  auto npu_rootinfos = MakeNpuRootinfos(0, MakeRootInfo("0/1", "eid_aaa"), 1, MakeRootInfo("0/2", "eid_bbb"));

  std::vector<EndpointConfig> edges;
  Status ret = RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].protocol, kProtocolUbCtp);
  EXPECT_EQ(edges[0].comm_id, "eid_aaa");
  EXPECT_EQ(edges[0].placement, kPlacementDevice);
  EXPECT_EQ(edges[0].dst_eid, "npu:1");
  EXPECT_EQ(edges[0].device_info.local_id, 0);
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesUsesLocalPortsAndIgnoresPeerPortCount) {
  TopoLink link = MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh);
  link.local_a_ports = {"0/1", "0/3"};
  link.local_b_ports = {"0/2"};
  TopoData topo_data = MakeSingleLinkTopoData(link);
  auto npu_rootinfos = MakeNpuRootinfos(0, MakeRootInfo("0/1", "eid_1"), 1, MakeRootInfo("0/2", "eid_peer"));
  npu_rootinfos[0].port_to_eid["0/3"] = "eid_3";
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges), SUCCESS);
  ASSERT_EQ(edges.size(), 2U);
  EXPECT_EQ(edges[0].comm_id, "eid_1");
  EXPECT_EQ(edges[1].comm_id, "eid_3");
  EXPECT_EQ(edges[0].dst_eid, "npu:1");
  EXPECT_EQ(edges[1].dst_eid, "npu:1");
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesSkipsLinkWithoutLocalEidKeepsOtherLink) {
  TopoData topo_data;
  TopoLink bad_link = MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh);
  bad_link.local_a_ports = {"9/9"};
  bad_link.local_b_ports = {"0/2"};
  TopoLink good_link = MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh);
  good_link.local_b = 2;
  good_link.local_a_ports = {"0/1"};
  good_link.local_b_ports = {"0/4"};
  topo_data.links = {bad_link, good_link};
  std::map<int32_t, NpuRootInfo> npu_rootinfos;
  npu_rootinfos[0] = MakeRootInfo("0/1", "eid_self");
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges), SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].comm_id, "eid_self");
  EXPECT_EQ(edges[0].dst_eid, "npu:2");
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesFm16ServerIndexOne) {
  DcmiStubSetServerIndex(1);
  TopoLink link = MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh);
  link.local_a = 15;
  link.local_b = 0;
  link.local_a_ports = {"0/1"};
  TopoData topo_data = MakeSingleLinkTopoData(link);
  topo_data.is_fm16 = true;
  std::map<int32_t, NpuRootInfo> npu_rootinfos;
  npu_rootinfos[7] = MakeRootInfo("0/1", "eid_high");
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(RunGenerateD2DEdges(topo_data, npu_rootinfos, 7, edges), SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].comm_id, "eid_high");
  EXPECT_EQ(edges[0].dst_eid, "npu:0");
  EXPECT_EQ(edges[0].device_info.local_id, 15);
  EXPECT_EQ(edges[0].device_info.phy_device_id, 7);
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesFm16KeepsInvisiblePeer) {
  TopoLink link = MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh);
  link.local_b = 8;
  TopoData topo_data = MakeSingleLinkTopoData(link);
  topo_data.is_fm16 = true;
  std::map<int32_t, NpuRootInfo> npu_rootinfos;
  npu_rootinfos[0] = MakeRootInfo("0/1", "eid_self");
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges), SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].dst_eid, "npu:8");
  EXPECT_EQ(edges[0].device_info.local_id, 0);
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesFm16LogicIdOutOfRange) {
  DcmiStubForceLogicId(8);
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh));
  topo_data.is_fm16 = true;
  auto npu_rootinfos = MakeNpuRootinfos(0, MakeRootInfo("0/1", "eid_aaa"), 1, MakeRootInfo("0/2", "eid_bbb"));
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges), PARAM_INVALID);
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesFm16BadServerIndex) {
  DcmiStubSetServerIndex(2);
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh));
  topo_data.is_fm16 = true;
  auto npu_rootinfos = MakeNpuRootinfos(0, MakeRootInfo("0/1", "eid_aaa"), 1, MakeRootInfo("0/2", "eid_bbb"));
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges), PARAM_INVALID);
}

TEST_F(LocalCommResEdgeTest, GenerateD2DEdgesIgnoresClosLink) {
  TopoData topo_data = MakeSingleLinkTopoData(MakeStandardTopoLink(0, kLinkTypePeer2Peer, kTopoType1DMesh));
  TopoLink net_link = MakeStandardTopoLink(1, kLinkTypePeer2Net, kTopoTypeClos);
  topo_data.links.push_back(net_link);
  auto npu_rootinfos = MakeNpuRootinfos(0, MakeRootInfo("0/1", "eid_aaa"), 1, MakeRootInfo("0/2", "eid_bbb"));
  std::vector<EndpointConfig> edges;
  EXPECT_EQ(RunGenerateD2DEdges(topo_data, npu_rootinfos, 0, edges), SUCCESS);
  ASSERT_EQ(edges.size(), 1U);
  EXPECT_EQ(edges[0].dst_eid, "npu:1");
}

// ============================================================================
// Change #2 测试：route data 通过 DSMI 生成
// ============================================================================

class LocalCommResDsmiRouteTest : public LocalCommResTestBase {};

TEST_F(LocalCommResDsmiRouteTest, GenerateSucceedsViaDsmi) {
  // route_path 不存在也能成功，因为 route data 通过 DSMI 生成
  std::string topo_path = data_dir_ + "server_8p_noroce.json";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());
}

// ============================================================================
// Change #3 测试：H2U 边 comm_id 使用 Host PG EID
// 通过 GenerateH2UEdges 直接测试（函数已在 header 中声明）
// ============================================================================

class LocalCommResH2UTest : public LocalCommResMmpaTestBase {};

TEST_F(LocalCommResH2UTest, H2UEdgesEmptyHostPgEid) {
  // 空 host_pg_eid → FAILED
  std::vector<EndpointConfig> edges;
  Status ret = GenerateH2UEdges("", "pg0_eid", "pg1_eid", edges);
  EXPECT_EQ(ret, FAILED);
  EXPECT_TRUE(edges.empty());
}

// ============================================================================
// 集成测试：H2U 边失败时的错误传播
// 验证 CollectAllEdges 在 route_data.local_eid 缺失时正确传播错误
// ============================================================================

TEST_F(LocalCommResH2UTest, IntegrationH2USuccess) {
  // DSMI + urma_admin mock → route data generated → H2U 边生成成功 → 整体成功
  DcmiStubSetInitRet(0);
  DcmiStubSetMainboardId(0x3, 0);
  DcmiStubSetLogicId(0, 0);
  DcmiStubSetUrmaDeviceCnt(2, 0);  // 2 UDMA devices for route data generation
  DcmiStubSetSuperPodId(0, 0);
  DcmiStubSetEidCount(2);
  DcmiStubSetMeshDieId(1);
  DsmiStubSetUbDevName("udmac1d1e2");

  std::string data_dir = GetTestDataDir();
  std::string topo_path = data_dir + "server_8p_noroce.json";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());

  ResetDcmiStub();
}

}  // namespace test
}  // namespace hixl
