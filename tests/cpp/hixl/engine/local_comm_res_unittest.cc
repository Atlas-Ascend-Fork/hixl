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
 * @file local_comm_res_unittest.cc
 * @brief LocalCommRes 拓扑文件解析用例
 *
 * 测试覆盖：
 * - ParseTopoFile 纯文件解析
 * - GenerateH2DEdges / GenerateD2HEdges / GenerateD2DEdges 边生成
 * - GenerateLocalCommRes 集成路径（通过 DCMI 桩函数）
 */

#include <gtest/gtest.h>
#include <string>
#include <cstdint>
#include <unistd.h>

#include "local_comm_res_generator_v1.h"
#include "engine/routing/endpoint_matcher.h"
#include "endpoint_generator/endpoint_generator.h"
#include "endpoint_test_utils.h"
#include "test_mmpa_utils.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "depends/dsmi/src/dsmi_stub.h"
#include "slog_stub.h"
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

// ============================================================================
// 纯数据驱动测试（无需 DCMI 桩）
// ============================================================================
class LocalCommResParseTest : public ::testing::Test {
 protected:
  void SetUp() override {
    data_dir_ = GetTestDataDir();
  }
  std::string data_dir_;
};

// --- ParseTopoFile ---

TEST_F(LocalCommResParseTest, ParseTopoFileSuccess) {
  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  TopoData topo_data;
  Status ret = ParseTopoFile(topo_path, topo_data);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(topo_data.path.empty());
  EXPECT_EQ(topo_data.links.size(), 52U);
  // 验证第一条 link
  EXPECT_EQ(topo_data.links[0].net_layer, 0);
  EXPECT_EQ(topo_data.links[0].link_type, kLinkTypePeer2Peer);
  EXPECT_EQ(topo_data.links[0].topo_type, kTopoType1DMesh);
  EXPECT_EQ(topo_data.links[0].local_a, 0);
  EXPECT_EQ(topo_data.links[0].local_b, 1);
}

TEST_F(LocalCommResParseTest, ParseTopoFileNotFound) {
  TopoData topo_data;
  Status ret = ParseTopoFile("/nonexistent/path/topo.json", topo_data);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(LocalCommResParseTest, ParseTopoFileInvalidJson) {
  std::string tmp = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", "not valid json {{{");
  ASSERT_FALSE(tmp.empty());
  TopoData topo_data;
  Status ret = ParseTopoFile(tmp, topo_data);
  EXPECT_NE(ret, SUCCESS);
  unlink(tmp.c_str());
}

TEST_F(LocalCommResParseTest, ParseTopoFileEmptyEdgeList) {
  std::string json = R"({"version":"2.0","peer_count":8,"peer_list":[],"edge_count":0,"edge_list":[]})";
  std::string tmp = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", json);
  ASSERT_FALSE(tmp.empty());
  TopoData topo_data;
  Status ret = ParseTopoFile(tmp, topo_data);
  // ParseTopoFile 将空 edge_list 视为解析失败
  EXPECT_EQ(ret, FAILED);
  unlink(tmp.c_str());
}

TEST_F(LocalCommResParseTest, ParseTopoFileEmptyContent) {
  // 空文件内容 → FAILED
  std::string tmp = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", "");
  ASSERT_FALSE(tmp.empty());
  TopoData topo_data;
  Status ret = ParseTopoFile(tmp, topo_data);
  EXPECT_EQ(ret, FAILED);
  unlink(tmp.c_str());
}

TEST_F(LocalCommResParseTest, ParseTopoFileNetLayerTypeErrorFails) {
  std::string json = R"({"version":"2.0","peer_count":8,"edge_list":[
    {"net_layer":"1","link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1}
  ]})";
  std::string tmp = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", json);
  ASSERT_FALSE(tmp.empty());
  TopoData topo_data;
  Status ret = ParseTopoFile(tmp, topo_data);
  EXPECT_EQ(ret, FAILED);
  unlink(tmp.c_str());
}

TEST_F(LocalCommResParseTest, ClosPrefersMinNetLayerWhenDuplicated) {
  // layer0 ports are die0 (majority 0); layer1 ports are die1. Min net_layer must win.
  std::string json = R"({"version":"2.0","peer_count":8,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["0/2"],"local_b_ports":["0/2"]},
    {"net_layer":1,"link_type":"PEER2NET","topo_type":"CLOS","local_a":0,
     "local_a_ports":["1/1","1/2","1/3","1/4","1/5","1/6","1/7","1/8"]},
    {"net_layer":0,"link_type":"PEER2NET","topo_type":"CLOS","local_a":0,
     "local_a_ports":["0/1","0/2","0/3","0/4","0/5","0/6","0/7","0/8"]}
  ]})";
  std::string tmp = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", json);
  ASSERT_FALSE(tmp.empty());
  TopoData topo_data;
  ASSERT_EQ(ParseTopoFile(tmp, topo_data), SUCCESS);
  unlink(tmp.c_str());
  int32_t clos_die_id = -1;
  EXPECT_EQ(ResolveClosDieIdFromTopo(topo_data, 0, clos_die_id), SUCCESS);
  EXPECT_EQ(clos_die_id, 0);
}

TEST_F(LocalCommResParseTest, ResolveClosDieIdMissingEdgeKeepsInvalid) {
  std::string json = R"({"version":"2.0","peer_count":8,"edge_list":[{"link_type":"PEER2PEER","topo_type":"1DMESH",)"
                     R"("local_a":0,"local_b":1,"local_a_ports":["0/2"],"local_b_ports":["0/2"]}]})";
  std::string tmp = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", json);
  ASSERT_FALSE(tmp.empty());
  TopoData topo_data;
  ASSERT_EQ(ParseTopoFile(tmp, topo_data), SUCCESS);
  unlink(tmp.c_str());
  int32_t clos_die_id = 0;
  EXPECT_EQ(ResolveClosDieIdFromTopo(topo_data, 0, clos_die_id), SUCCESS);
  EXPECT_EQ(clos_die_id, -1);
}

TEST_F(LocalCommResParseTest, ParseTopoFileMissingNetLayerStillParses) {
  // net_layer is optional; mesh/CLOS identity uses topo_type
  std::string json =
      R"({"version":"2.0","peer_count":8,"edge_list":[{"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1}]})";
  std::string tmp = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", json);
  ASSERT_FALSE(tmp.empty());
  TopoData topo_data;
  Status ret = ParseTopoFile(tmp, topo_data);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_EQ(topo_data.links.size(), 1U);
  EXPECT_EQ(topo_data.links[0].topo_type, kTopoType1DMesh);
  EXPECT_EQ(topo_data.links[0].local_a, 0);
  unlink(tmp.c_str());
}

}  // namespace test
}  // namespace hixl
