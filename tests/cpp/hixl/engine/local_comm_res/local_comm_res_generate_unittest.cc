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
 * @file local_comm_res_generate_unittest.cc
 * @brief LocalCommRes 生成用例
 */

#include <gtest/gtest.h>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <cstdlib>
#include <memory>
#include <cstdint>
#include <unistd.h>
#include <sys/stat.h>

#include "nlohmann/json.hpp"

#include "local_comm_res_generator_v1.h"
#include "engine/routing/endpoint_matcher.h"
#include "endpoint_generator/endpoint_generator.h"
#include "engine/engine_md.h"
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

namespace {
// One Host 8-port PG group (cpu_die_key c1d1) so ConcatHostEightPortServerId sees count != 2.
// Keep udmac1d1e2 so ComputeHostPgEid still matches DsmiStubSetUbDevName("udmac1d1e2").
constexpr const char *kUrmaAdminSingleHostPgMockOutput =
    "num  ubep_dev            tp_type     eid                                             link\n"
    "---  ----------------    --------    --------------------------------------------    --------\n"
    "0    udmac1d1e2          UB          eid0 0000:0000:007f:0200:0010:0000:df0a:0b00    ACTIVE  \n"
    "1    udmac1d1e3          UB          eid0 0000:0000:007f:0300:0010:0000:df0a:0b00    ACTIVE  \n"
    "2    udmac1d1e4          UB          eid0 0000:0000:007f:0400:0010:0000:df0a:0b00    ACTIVE  \n"
    "3    udmac1d1e5          UB          eid0 0000:0000:007f:0500:0010:0000:df0a:0b00    ACTIVE  \n"
    "4    udmac1d1e6          UB          eid0 0000:0000:0040:0600:0010:0000:df0a:0100    ACTIVE  \n"
    "5    udmac1d1e6          UB          eid1 0000:0000:007f:0600:0010:0000:df0a:0b00    ACTIVE  \n"
    "6    udmac1d1e6          UB          eid2 0000:0000:0047:0600:0010:0000:df0a:0800    ACTIVE  \n"
    "7    udmac1d1e6          UB          eid3 0000:0000:0046:0600:0010:0000:df0a:0700    ACTIVE  \n"
    "8    udmac1d1e6          UB          eid4 0000:0000:0045:0600:0010:0000:df0a:0600    ACTIVE  \n"
    "9    udmac1d1e6          UB          eid5 0000:0000:0044:0600:0010:0000:df0a:0500    ACTIVE  \n"
    "10   udmac1d1e6          UB          eid6 0000:0000:0043:0600:0010:0000:df0a:0400    ACTIVE  \n"
    "11   udmac1d1e6          UB          eid7 0000:0000:0042:0600:0010:0000:df0a:0300    ACTIVE  \n"
    "12   udmac1d1e6          UB          eid8 0000:0000:0041:0600:0010:0000:df0a:0200    ACTIVE  \n";
// 创建输出为空的 fake urma_admin 脚本（模拟 route_data 采集失败：ParseUrmaAdminOutput 无输出）
void CreateEmptyUrmaAdmin(const std::string &dir) {
  std::string script_path = dir + "/urma_admin";
  std::ofstream script(script_path.c_str());
  script << "#!/bin/bash\n";
  script << "exit 0\n";
  script.close();
  chmod(script_path.c_str(), 0755);
}
// 创建临时目录，内含输出为空的 fake urma_admin（模拟 route_data 采集失败）
std::string CreateEmptyTempDirForUrmaAdmin() {
  std::string temp_dir = "/tmp/hixl_ut_urma_empty_XXXXXX";
  char *result = mkdtemp(&temp_dir[0]);
  if (result == nullptr) {
    return "";
  }
  CreateEmptyUrmaAdmin(temp_dir);
  return temp_dir;
}
void CreateSingleHostPgUrmaAdmin(const std::string &dir) {
  std::string script_path = dir + "/urma_admin";
  std::ofstream script(script_path.c_str());
  script << "#!/bin/bash\n";
  script << "echo '" << kUrmaAdminSingleHostPgMockOutput << "'\n";
  script.close();
  chmod(script_path.c_str(), 0755);
}
std::string CreateSingleHostPgTempDirForUrmaAdmin() {
  std::string temp_dir = "/tmp/hixl_ut_urma_onepg_XXXXXX";
  char *result = mkdtemp(&temp_dir[0]);
  if (result == nullptr) {
    return "";
  }
  CreateSingleHostPgUrmaAdmin(temp_dir);
  return temp_dir;
}
// 8 卡一组：fullmesh 口均为 mesh_port，每个 NPU 一条 CLOS，端口列表为 clos_ports_json（JSON 数组）
std::string MakeEightNpuDieTopoJson(const std::string &mesh_port, const std::string &clos_ports_json,
                                    int32_t clos_net_layer = 1) {
  std::ostringstream oss;
  oss << "{\"peer_count\":8,\"edge_list\":[";
  for (int32_t i = 0; i < 8; i += 2) {
    if (i > 0) {
      oss << ",";
    }
    oss << "{\"net_layer\":0,\"link_type\":\"PEER2PEER\",\"topo_type\":\"1DMESH\","
        << "\"local_a\":" << i << ",\"local_b\":" << (i + 1) << ","
        << "\"local_a_ports\":[\"" << mesh_port << "\"],"
        << "\"local_b_ports\":[\"" << mesh_port << "\"]}";
  }
  auto append_clos = [&oss, &clos_ports_json](int32_t net_layer) {
    for (int32_t npu = 0; npu < 8; ++npu) {
      oss << ",{\"net_layer\":" << net_layer << ",\"link_type\":\"PEER2NET\",\"topo_type\":\"CLOS\","
          << "\"local_a\":" << npu << ",\"local_a_ports\":" << clos_ports_json << "}";
    }
  };
  append_clos(clos_net_layer);
  oss << "]}";
  return oss.str();
}
// CLOS ports match the stub UDMA0 physical ports when mesh die is 1: "1/0".."1/8".
std::string MakeClosOnlyTopoJson() {
  std::ostringstream oss;
  oss << "{\"peer_count\":8,\"edge_list\":[";
  for (int32_t npu = 0; npu < 8; ++npu) {
    if (npu > 0) {
      oss << ",";
    }
    oss << "{\"net_layer\":1,\"link_type\":\"PEER2NET\",\"topo_type\":\"CLOS\",\"local_a\":" << npu
        << ",\"local_a_ports\":[\"1/0\",\"1/1\",\"1/2\",\"1/3\",\"1/4\",\"1/5\",\"1/6\",\"1/7\",\"1/8\"]}";
  }
  oss << "]}";
  return oss.str();
}
Status GenerateDeviceOnlyFromTopoJson(const std::string &topo_json) {
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  if (tmp_topo.empty()) {
    return FAILED;
  }
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  return ret;
}

std::string CreateTempFm16Topo(const std::string &topo_json) {
  char dir[] = "/tmp/hixl_fm16_topo_XXXXXX";
  if (mkdtemp(dir) == nullptr) {
    return "";
  }
  const std::string path = std::string(dir) + "/atlas_850_2.json";
  std::ofstream out(path.c_str());
  out << topo_json;
  return path;
}

Status GenerateFm16DeviceOnlyFromTopoJson(const std::string &topo_json) {
  std::string tmp_topo = CreateTempFm16Topo(topo_json);
  if (tmp_topo.empty()) {
    return FAILED;
  }
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  return ret;
}
}  // anonymous namespace

class LocalCommResGenerateTest : public LocalCommResTestBase {};

TEST_F(LocalCommResGenerateTest, GenerateSuccess) {
  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  std::string host_ip;
  ASSERT_EQ(EngineMd::GetLocalHostIp(host_ip), SUCCESS);

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(res.version, "1.3");
  EXPECT_EQ(res.server_id, host_ip);
  EXPECT_EQ(res.local_id, 0);
  EXPECT_FALSE(res.endpoint_list.empty());
  // 默认仅生成 Device UB endpoint，且所有 endpoint 应有 net_instance_id
  for (const auto &ep : res.endpoint_list) {
    EXPECT_EQ(ep.placement, kPlacementDevice);
    EXPECT_EQ(ep.server_id, host_ip);
    EXPECT_FALSE(ep.net_instance_id.empty());
    EXPECT_GE(ep.device_info.local_id, 0);
  }
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceAndHostSuccess) {
  // server_8p_noroce.json 为 Atlas 850 Server topo（fullmesh 在 die1）；
  // 使用 Server 形态使 mainboard 与 topo 语义一致（否则 die 从 topo 解析出 die1，
  // 与 Pod stub 的 die0 布局冲突）。
  // urma_cnt=3: UDMA0 mesh + UDMA1 standalone remote_eid + UDMA2 CLOS.
  DcmiStubSetMainboardId(0x21, 0);  // Server
  DcmiStubSetUrmaDeviceCnt(3, 0);

  std::string topo_path = data_dir_ + "server_8p_noroce.json";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceAndHost, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());
  EXPECT_TRUE(std::any_of(res.endpoint_list.begin(), res.endpoint_list.end(),
                          [](const EndpointConfig &ep) { return ep.placement == kPlacementDevice; }));
  EXPECT_TRUE(std::any_of(res.endpoint_list.begin(), res.endpoint_list.end(),
                          [](const EndpointConfig &ep) { return ep.placement == kPlacementHost; }));
  std::string host_ip;
  ASSERT_EQ(EngineMd::GetLocalHostIp(host_ip), SUCCESS);
  EXPECT_EQ(res.server_id, host_ip);
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceAndHostUsesUserServerId) {
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetUrmaDeviceCnt(3, 0);
  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  const std::string user_lcr =
      R"({"version":"1.3","server_id":"user-server-1","net_instance_id":"superpod_1","endpoint_list":[]})";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceAndHost, user_lcr, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(res.server_id, "user-server-1");
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceAndHostEmptyUserServerIdGenerates) {
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetUrmaDeviceCnt(3, 0);
  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  const std::string user_lcr = R"({"version":"1.3","server_id":"","endpoint_list":[]})";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceAndHost, user_lcr, res);
  EXPECT_EQ(ret, SUCCESS);
  std::string host_ip;
  ASSERT_EQ(EngineMd::GetLocalHostIp(host_ip), SUCCESS);
  EXPECT_EQ(res.server_id, host_ip);
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceAndHostUsesHostIpWhenAclInvalid) {
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetUrmaDeviceCnt(3, 0);
  endpoint_test::MockAclRuntimeStub acl_stub;
  acl_stub.super_pod_server_id_ = 65535;
  llm::AclRuntimeStub::Install(&acl_stub);
  std::string host_ip;
  ASSERT_EQ(EngineMd::GetLocalHostIp(host_ip), SUCCESS);

  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceAndHost, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(res.server_id, host_ip);

  llm::AclRuntimeStub::UnInstall(&acl_stub);
}

TEST_F(LocalCommResGenerateTest, GenerateRejectsNonStringUserServerId) {
  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  const std::string user_lcr = R"({"version":"1.3","server_id":1,"endpoint_list":[]})";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, user_lcr, res);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(LocalCommResGenerateTest, GenerateRejectsNonObjectUserLocalCommRes) {
  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  const std::vector<std::string> user_lcrs = {R"([])", R"(null)", R"(1)", R"("text")"};

  for (const auto &user_lcr : user_lcrs) {
    SCOPED_TRACE(user_lcr);
    LocalCommRes res;
    Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, user_lcr, res);
    EXPECT_EQ(ret, PARAM_INVALID);
  }
}

TEST_F(LocalCommResGenerateTest, GenerateRejectsInvalidUserLocalCommResJson) {
  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, R"({)", res);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyKeepsUserServerId) {
  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  const std::string user_lcr =
      R"({"version":"1.3","server_id":"user-server-1","net_instance_id":"superpod_1","endpoint_list":[]})";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, user_lcr, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(res.server_id, "user-server-1");
  EXPECT_TRUE(std::all_of(res.endpoint_list.begin(), res.endpoint_list.end(),
                          [](const EndpointConfig &ep) { return ep.placement == kPlacementDevice; }));
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceAndHostIgnoresHostPgCountForServerId) {
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetUrmaDeviceCnt(3, 0);
  std::string host_ip;
  ASSERT_EQ(EngineMd::GetLocalHostIp(host_ip), SUCCESS);

  std::string one_pg_dir = CreateSingleHostPgTempDirForUrmaAdmin();
  ASSERT_FALSE(one_pg_dir.empty());
  std::string base_path = SetUrmaAdminPath(one_pg_dir);

  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceAndHost, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(res.server_id, host_ip);

  RestorePath(base_path);
  CleanupTempDir(one_pg_dir);
}

TEST_F(LocalCommResGenerateTest, SerializeLocalCommResJsonWritesEdgeServerIdAndLocalId) {
  LocalCommRes res;
  res.version = "1.3";
  res.net_instance_id = "superpod_1";
  res.server_id = "10.0.0.1";
  res.local_id = 15;
  EndpointConfig d2d{};
  d2d.protocol = kProtocolUbCtp;
  d2d.comm_id = "eid_self";
  d2d.placement = kPlacementDevice;
  d2d.dst_eid = "npu:0";
  d2d.server_id = "9";
  EndpointConfig host{};
  host.protocol = kProtocolUbCtp;
  host.comm_id = "eid_host";
  host.placement = kPlacementHost;
  host.server_id = "10.0.0.1";
  res.endpoint_list = {d2d, host};
  std::string json_str;
  ASSERT_EQ(SerializeLocalCommResJson(res, json_str), SUCCESS);
  const nlohmann::json j = nlohmann::json::parse(json_str);
  EXPECT_EQ(j["server_id"], "10.0.0.1");
  EXPECT_EQ(j["local_id"], 15);
  ASSERT_EQ(j["endpoint_list"].size(), 2U);
  EXPECT_EQ(j["endpoint_list"][0]["server_id"], "9");
  EXPECT_FALSE(j["endpoint_list"][0].contains("device_info"));
  EXPECT_FALSE(j["endpoint_list"][1].contains("server_id"));
  EXPECT_FALSE(j["endpoint_list"][1].contains("device_info"));
}

TEST_F(LocalCommResGenerateTest, SerializeLocalCommResJsonWritesTopLevelServerId) {
  LocalCommRes res;
  res.version = "1.3";
  res.net_instance_id = "superpod_1";
  res.server_id = "user-server-1";
  std::string json_str;
  EXPECT_EQ(SerializeLocalCommResJson(res, json_str), SUCCESS);
  EXPECT_NE(json_str.find("\"server_id\": \"user-server-1\""), std::string::npos);
}

// --- 生成顺序与 route_data 解耦：kDeviceOnly 不影响，kDeviceAndHost 失败即报错 ---

TEST_F(LocalCommResGenerateTest, GenerateDeviceAndHostRouteFailed) {
  // kDeviceAndHost 下 host 边依赖 route_data；route_data 采集失败（urma_admin 无输出）
  // 应直接报错，不返回部分结果；server_8p_noroce.json 为 Server topo（fullmesh die1），
  // 显式用 Server 形态使 die/topo 语义一致，确保失败确实源于 route 采集而非 die 不匹配
  DcmiStubSetMainboardId(0x21, 0);  // Server 形态
  DcmiStubSetUrmaDeviceCnt(3, 0);
  std::string empty_dir = CreateEmptyTempDirForUrmaAdmin();
  ASSERT_FALSE(empty_dir.empty());
  std::string base_path = SetUrmaAdminPath(empty_dir);

  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceAndHost, res);
  EXPECT_EQ(ret, FAILED);

  RestorePath(base_path);
  CleanupTempDir(empty_dir);
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyIgnoresRouteFailure) {
  // kDeviceOnly 不生成 route_data，即使 route_data 采集失败也不影响 D2D/D2U 生成；
  // 同样显式使用 Server 形态匹配 server_8p_noroce.json 的 die 布局
  DcmiStubSetMainboardId(0x21, 0);  // Server 形态
  std::string empty_dir = CreateEmptyTempDirForUrmaAdmin();
  ASSERT_FALSE(empty_dir.empty());
  std::string base_path = SetUrmaAdminPath(empty_dir);

  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());
  EXPECT_TRUE(std::all_of(res.endpoint_list.begin(), res.endpoint_list.end(),
                          [](const EndpointConfig &ep) { return ep.placement == kPlacementDevice; }));

  RestorePath(base_path);
  CleanupTempDir(empty_dir);
}

// --- mesh/CLOS die 由 topo 文件解析（不依赖产品形态假设） ---

TEST_F(LocalCommResGenerateTest, MeshDieResolvedFromTopo) {
  // 新机型示例：fullmesh(1DMESH) 在 die0，CLOS 在 die1；
  // 尽管 is_server=true（若走 GetMeshDieId 会得到 die1），生产代码应从 topo 解析出 die0
  DcmiStubSetMainboardId(0x21, 0);  // Server 形态
  DcmiStubSetMeshDieId(0);          // stub EID 按 die0 布局生成（与 topo 一致）

  std::string topo_json = MakeEightNpuDieTopoJson("0/2", R"(["1/1","1/2","1/3","1/4","1/5","1/6","1/7","1/8"])");
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());

  // 若 die 仍按产品形态推断（server→die1）而 stub 按 die0 布局生成，
  // port_to_eid 会使用 die1 的端口（stub 中无 CLOS PG 组）导致 FAILED / 无 D2D 边；
  // 因此下方断言证明 mesh_die_id 确实来自 topo 解析
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());
  // D2D 直连边（fullmesh die0 端口 "0/2" 命中 port_to_eid）应存在
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) {
                           return ep.placement == kPlacementDevice && !ep.dst_eid.empty() && ep.plane.empty();
                         }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyEmitsBothClosPlanes) {
  // Two CLOS URMA groups (UDMA1 smaller, UDMA2 larger): both D2U planes must be emitted.
  DcmiStubSetUrmaDeviceCnt(3, 0);
  DcmiStubSetMainboardId(0x3, 0);
  DcmiStubSetMeshDieId(1);

  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return ep.plane == "plane_pg_0"; }),
            res.endpoint_list.end());
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return ep.plane == "plane_pg_1"; }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, ClosDieMajorityFromMixedSixPlusTwo) {
  // 6+2：同一条 CLOS 边上前 2 口在 die0、后 6 口在 die1；应取口数更多的 die1，
  // 而不是 ResolveDieIdFromPorts 的第一条端口 die0。
  // stub mesh=die0 时，若误取 clos_die=0 则无 CLOS PG 组，Generate 失败。
  DcmiStubSetMainboardId(0x21, 0);  // Server 形态
  DcmiStubSetMeshDieId(0);

  std::string topo_json = MakeEightNpuDieTopoJson("0/2", R"(["0/1","0/2","1/0","1/1","1/2","1/3","1/5","1/6"])");
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());

  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());
}

TEST_F(LocalCommResGenerateTest, ClosCollectedWhenNetLayerIsZero) {
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetMeshDieId(0);
  std::string topo_json = MakeEightNpuDieTopoJson("0/2", R"(["1/1","1/2","1/3","1/4","1/5","1/6","1/7","1/8"])", 0);
  EXPECT_EQ(GenerateDeviceOnlyFromTopoJson(topo_json), SUCCESS);
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyWhenNpuIsMeshLocalB) {
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetMeshDieId(0);
  std::string topo_json = MakeEightNpuDieTopoJson("0/2", R"(["1/1","1/2","1/3","1/4","1/5","1/6","1/7","1/8"])");
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(1, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());
}

TEST_F(LocalCommResGenerateTest, GenerateInvalidMeshPortFormatProducesNoEdges) {
  // mesh 端口无法解析时不中断；没有 CLOS，最终没有可输出的边
  std::string topo_json = R"({"peer_count":8,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["bad"],"local_b_ports":["0/2"]}
  ]})";
  EXPECT_EQ(GenerateDeviceOnlyFromTopoJson(topo_json), PARAM_INVALID);
}

TEST_F(LocalCommResGenerateTest, GenerateEmptyMeshPortListProducesNoEdges) {
  // mesh 端口列表为空时不中断；没有 CLOS，最终没有可输出的边
  std::string topo_json = R"({"peer_count":8,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":[],"local_b_ports":["0/2"]}
  ]})";
  EXPECT_EQ(GenerateDeviceOnlyFromTopoJson(topo_json), PARAM_INVALID);
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyLogsEmptyPortString) {
  // 空端口串不能被当成“还没有坏端口”。mesh 全部失败时仍出 CLOS，日志带 first_port=(empty)。
  DcmiStubSetMeshDieId(1);
  const std::string topo_json = R"({"peer_count":8,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":[""],"local_b_ports":[""]},
    {"net_layer":1,"link_type":"PEER2NET","topo_type":"CLOS","local_a":0,
     "local_a_ports":["","1/0","1/1","1/2","1/3","1/4","1/5","1/6","1/7","1/8"]}
  ]})";
  auto slog = std::make_shared<llm::LogCaptureStub>();
  slog->AddCapturePattern("Mesh ports cannot be parsed, first_port=(empty)");
  slog->AddCapturePattern("Skip unparsed CLOS ports, first_port=(empty)");
  struct RestoreSlogStub {
    ~RestoreSlogStub() {
      llm::SlogStub::SetInstance(nullptr);
    }
  } restore_slog;
  llm::SlogStub::SetInstance(slog);
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  (void)restore_slog;
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(slog->IsPatternCaptured("Mesh ports cannot be parsed, first_port=(empty)"));
  EXPECT_TRUE(slog->IsPatternCaptured("Skip unparsed CLOS ports, first_port=(empty)"));
  EXPECT_TRUE(std::none_of(res.endpoint_list.begin(), res.endpoint_list.end(), [](const EndpointConfig &ep) {
    return ep.placement == kPlacementDevice && !ep.dst_eid.empty() && ep.plane.empty();
  }));
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return ep.plane == "plane_pg_0"; }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlySkipsInvalidClosPort) {
  // CLOS 端口无法解析时跳过 CLOS，合法 mesh 仍生成 D2D
  DcmiStubSetMeshDieId(0);
  std::string topo_json = R"({"peer_count":8,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["0/2"],"local_b_ports":["0/2"]},
    {"net_layer":1,"link_type":"PEER2NET","topo_type":"CLOS","local_a":0,
     "local_a_ports":["1/7abc"]}
  ]})";
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) {
                           return ep.placement == kPlacementDevice && !ep.dst_eid.empty() && ep.plane.empty();
                         }),
            res.endpoint_list.end());
  EXPECT_TRUE(std::none_of(res.endpoint_list.begin(), res.endpoint_list.end(),
                           [](const EndpointConfig &ep) { return !ep.plane.empty(); }));
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlySkipsClosDieOutOfRange) {
  // CLOS die 超出范围时跳过 CLOS，合法 mesh 仍生成 D2D
  DcmiStubSetMeshDieId(0);
  std::string topo_json = R"({"peer_count":8,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["0/2"],"local_b_ports":["0/2"]},
    {"net_layer":1,"link_type":"PEER2NET","topo_type":"CLOS","local_a":0,
     "local_a_ports":["2/1"]}
  ]})";
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) {
                           return ep.placement == kPlacementDevice && !ep.dst_eid.empty() && ep.plane.empty();
                         }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyClosWithoutMesh) {
  // 没有 fullmesh 边时仍生成 D2U，不出 D2D
  DcmiStubSetMeshDieId(1);
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", MakeClosOnlyTopoJson());
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());
  EXPECT_TRUE(std::none_of(res.endpoint_list.begin(), res.endpoint_list.end(), [](const EndpointConfig &ep) {
    return ep.placement == kPlacementDevice && !ep.dst_eid.empty() && ep.plane.empty();
  }));
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return ep.plane == "plane_pg_0"; }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyClosIgnoresUnrelatedUrmaFailure) {
  // 没有 fullmesh 边时不查询其他卡。其他卡的 URMA 查询失败不影响本卡 CLOS。
  DcmiStubSetMeshDieId(1);
  DcmiStubSetUrmaDeviceCntFailForNpu(1, -1);
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", MakeClosOnlyTopoJson());
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return ep.plane == "plane_pg_0"; }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyMeshIgnoresPeerUrmaFailure) {
  // fullmesh 只查本卡，不查询对端。对端 URMA 失败不影响 D2D 和 CLOS。
  DcmiStubSetMeshDieId(1);
  DcmiStubSetUrmaDeviceCntFailForNpu(1, -1);
  const std::string topo_json = R"({"peer_count":8,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["1/2"],"local_b_ports":["1/2"]},
    {"net_layer":1,"link_type":"PEER2NET","topo_type":"CLOS","local_a":0,
     "local_a_ports":["1/0","1/1","1/2","1/3","1/4","1/5","1/6","1/7","1/8"]}
  ]})";
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) {
                           return ep.placement == kPlacementDevice && ep.dst_eid == "npu:1" && ep.plane.empty();
                         }),
            res.endpoint_list.end());
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return ep.plane == "plane_pg_0"; }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyMeshIgnoresNonNeighborUrmaFailure) {
  // 看得见但没有 fullmesh 边的卡不参与 mesh 查询，它的 URMA 失败不影响 D2D 和 CLOS。
  DcmiStubSetMeshDieId(1);
  DcmiStubSetUrmaDeviceCntFailForNpu(5, -1);
  const std::string topo_json = R"({"peer_count":8,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["1/2"],"local_b_ports":["1/2"]},
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":8,
     "local_a_ports":["1/3"],"local_b_ports":["1/3"]},
    {"net_layer":1,"link_type":"PEER2NET","topo_type":"CLOS","local_a":0,
     "local_a_ports":["1/0","1/1","1/2","1/3","1/4","1/5","1/6","1/7","1/8"]}
  ]})";
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) {
                           return ep.placement == kPlacementDevice && !ep.dst_eid.empty() && ep.plane.empty();
                         }),
            res.endpoint_list.end());
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return ep.plane == "plane_pg_0"; }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyUsesLaterMeshEdgeWhenFirstPortIsBad) {
  // 第一条 fullmesh 边端口非法时继续看后续边，仍能解析 mesh die 并生成 D2D。
  DcmiStubSetMeshDieId(1);
  const std::string topo_json = R"({"peer_count":8,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":8,
     "local_a_ports":["bad"],"local_b_ports":["bad"]},
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["1/2"],"local_b_ports":["1/2"]},
    {"net_layer":1,"link_type":"PEER2NET","topo_type":"CLOS","local_a":0,
     "local_a_ports":["1/0","1/1","1/2","1/3","1/4","1/5","1/6","1/7","1/8"]}
  ]})";
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) {
                           return ep.placement == kPlacementDevice && !ep.dst_eid.empty() && ep.plane.empty();
                         }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceAndHostFailsWithoutMeshDie) {
  // host 路由要用 mesh die 找 H2D/D2H remote EID；没有 fullmesh 边时在这里失败
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetUrmaDeviceCnt(3, 0);
  DcmiStubSetMeshDieId(1);
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", MakeClosOnlyTopoJson());
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceAndHost, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, FAILED);
}

// --- 16 NPU (pc16) adaptation ---

TEST_F(LocalCommResGenerateTest, GenerateDevice16NpuSuccess) {
  // 16-NPU topo, kDeviceOnly: device edges should generate
  DcmiStubSetMeshDieId(0);  // stub EIDs follow die0 (matches server_16p.json fullmesh)
  acl_stub_->device_count_ = 16;

  std::string topo_path = data_dir_ + "server_16p.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());
  EXPECT_TRUE(std::all_of(res.endpoint_list.begin(), res.endpoint_list.end(),
                          [](const EndpointConfig &ep) { return ep.placement == kPlacementDevice; }));
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyTwoVisibleNpus) {
  // Container with user 0/1 only: D2D still uses npu placeholder without peer visibility.
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetUrmaDeviceCnt(3, 0);
  DcmiStubSetMeshDieId(1);
  acl_stub_->device_count_ = 2;

  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) {
                           return ep.placement == kPlacementDevice && !ep.dst_eid.empty() && ep.plane.empty();
                         }),
            res.endpoint_list.end());
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return !ep.plane.empty(); }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlyIgnoresVisibleNpuSet) {
  acl_stub_->device_count_ = 2;
  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(7, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
}

TEST_F(LocalCommResGenerateTest, GenerateDeviceOnlySingleVisibleNpuStillEmitsD2D) {
  // One visible NPU: fullmesh edge still emitted with npu placeholder; D2U still generated.
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetUrmaDeviceCnt(3, 0);
  DcmiStubSetMeshDieId(1);
  acl_stub_->device_count_ = 1;

  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) {
                           return ep.placement == kPlacementDevice && !ep.dst_eid.empty() && ep.plane.empty();
                         }),
            res.endpoint_list.end());
  EXPECT_NE(std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return !ep.plane.empty(); }),
            res.endpoint_list.end());
}

TEST_F(LocalCommResGenerateTest, GenerateTopoNotFound) {
  std::string topo_path = "/nonexistent/topo.json";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(LocalCommResGenerateTest, GenerateGetMainboardIdFailed) {
  DcmiStubSetMainboardId(0, -1);  // 模拟失败

  std::string topo_path = data_dir_ + "server_8p_noroce.json";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_NE(ret, SUCCESS);
}

TEST_F(LocalCommResGenerateTest, GenerateGetClosNetInstanceIdFailed) {
  DcmiStubSetSuperPodId(0, -1);  // 模拟 SPOD 查询失败

  std::string topo_path = data_dir_ + "server_8p_noroce.json";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_NE(ret, SUCCESS);
}

TEST_F(LocalCommResGenerateTest, GenerateBuildNpuRootinfosFailed) {
  // 本卡 URMA 设备数为 0 → CLOS 查询失败 → BuildNpuRootinfos 失败
  DcmiStubSetUrmaDeviceCnt(0, 0);

  std::string topo_path = data_dir_ + "server_8p_noroce.json";

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, FAILED);
}

EndpointConfig MakeFm16Endpoint(const std::string &comm_id, const std::string &dst_eid, int32_t phy_device_id,
                                int32_t local_id) {
  EndpointConfig endpoint;
  endpoint.protocol = kProtocolUbCtp;
  endpoint.comm_id = comm_id;
  endpoint.placement = kPlacementDevice;
  endpoint.dst_eid = dst_eid;
  endpoint.net_instance_id = "superpod_1";
  endpoint.device_info.phy_device_id = phy_device_id;
  endpoint.device_info.local_id = local_id;
  return endpoint;
}

std::string MakeMeshEid(const char *byte6, char mark) {
  std::string eid(32, '0');
  eid[10] = byte6[0];
  eid[11] = byte6[1];
  eid[31] = mark;
  return eid;
}

TEST(FillNpuMeshRootInfoTest, MapsTopoPortsFromAnyUrmaGroup) {
  const std::string die0_port1 = MakeMeshEid("01", 'a');
  const std::string die1_port2 = MakeMeshEid("52", 'b');
  UrmaDevice mixed;
  mixed.eid_list = {die0_port1, die1_port2, MakeMeshEid("03", 'c'), MakeMeshEid("72", 'd')};
  NpuRootInfo info;
  info.clos_pg_eids.push_back({"keep", 1});
  EXPECT_EQ(FillNpuMeshRootInfo({mixed}, {"0/1", "1/2"}, info), SUCCESS);
  EXPECT_EQ(info.port_to_eid.size(), 2U);
  EXPECT_EQ(info.port_to_eid["0/1"], die0_port1);
  EXPECT_EQ(info.port_to_eid["1/2"], die1_port2);
  EXPECT_EQ(info.port_to_eid.count("0/3"), 0U);
  ASSERT_EQ(info.clos_pg_eids.size(), 1U);
  EXPECT_EQ(info.clos_pg_eids[0].eid, "keep");
}

TEST(FillNpuMeshRootInfoTest, DuplicatePhysicalEidFails) {
  UrmaDevice first;
  first.eid_list = {MakeMeshEid("01", 'a')};
  UrmaDevice second;
  second.eid_list = {MakeMeshEid("01", 'b')};
  NpuRootInfo info;
  EXPECT_EQ(FillNpuMeshRootInfo({first, second}, {"0/1"}, info), FAILED);
  EXPECT_TRUE(info.port_to_eid.empty());
}

TEST_F(LocalCommResGenerateTest, GenerateFm16ServerIndexOneEmitsMappedDst) {
  DcmiStubSetMeshDieId(0);
  DcmiStubSetServerIndex(1);
  const std::string topo_json = R"({"peer_count":16,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":15,"local_b":0,
     "local_a_ports":["0/2"],"local_b_ports":["0/2"]}
  ]})";
  std::string tmp_topo = CreateTempFm16Topo(topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(7, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  auto it = std::find_if(res.endpoint_list.begin(), res.endpoint_list.end(),
                         [](const EndpointConfig &ep) { return ep.dst_eid == "npu:0" && !ep.comm_id.empty(); });
  ASSERT_NE(it, res.endpoint_list.end());
  EXPECT_EQ(res.local_id, 15);
  EXPECT_EQ(it->device_info.local_id, 15);
  EXPECT_EQ(it->device_info.phy_device_id, 7);
}

TEST_F(LocalCommResGenerateTest, GenerateFm16MapsFullmeshPortOnOtherDie) {
  // UDMA0 holds die0 physical ports. UDMA1 holds die1 port 2. Both topo ports must be mapped.
  DcmiStubSetMeshDieId(0);
  const std::string topo_json = R"({"peer_count":16,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["0/2","1/2"],"local_b_ports":["0/2","1/2"]}
  ]})";
  std::string tmp_topo = CreateTempFm16Topo(topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  std::vector<std::string> comm_ids;
  for (const auto &ep : res.endpoint_list) {
    if (ep.dst_eid == "npu:1" && ep.plane.empty()) {
      comm_ids.push_back(ep.comm_id);
    }
  }
  ASSERT_EQ(comm_ids.size(), 2U);
  EXPECT_NE(comm_ids[0], comm_ids[1]);
  EXPECT_FALSE(comm_ids[0].empty());
}

TEST_F(LocalCommResGenerateTest, GenerateFm16ReadsSpodInfoOnce) {
  DcmiStubSetServerIndex(0);
  const int calls_before = DcmiStubDeviceInfoCalls();
  const std::string topo_json = R"({"peer_count":16,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["0/2"],"local_b_ports":["0/2"]}
  ]})";
  EXPECT_EQ(GenerateFm16DeviceOnlyFromTopoJson(topo_json), SUCCESS);
  EXPECT_EQ(DcmiStubDeviceInfoCalls(), calls_before + 1);
}

TEST_F(LocalCommResGenerateTest, GenerateFm16DeviceOnlyUsesSuperPodIdAsServerId) {
  DcmiStubSetServerIndex(0);
  DcmiStubSetSuperPodId(9, 0);
  const std::string topo_json = R"({"peer_count":16,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["0/2"],"local_b_ports":["0/2"]}
  ]})";
  std::string tmp_topo = CreateTempFm16Topo(topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(res.server_id, "9");
  ASSERT_FALSE(res.endpoint_list.empty());
  for (const auto &ep : res.endpoint_list) {
    EXPECT_EQ(ep.server_id, "9");
    EXPECT_EQ(ep.device_info.local_id, 0);
  }
}

TEST_F(LocalCommResGenerateTest, GenerateFm16DeviceOnlyWithClosKeepsSuperPodIdForDeviceEdges) {
  DcmiStubSetServerIndex(0);
  DcmiStubSetSuperPodId(9, 0);
  DcmiStubSetMeshDieId(1);
  std::ifstream in(data_dir_ + "server_8p_noroce.json");
  ASSERT_TRUE(in.is_open());
  std::stringstream buffer;
  buffer << in.rdbuf();
  std::string tmp_topo = CreateTempFm16Topo(buffer.str());
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  ASSERT_EQ(ret, SUCCESS);
  EXPECT_EQ(res.server_id, "9");
  ASSERT_FALSE(res.endpoint_list.empty());
  bool has_clos_plane = false;
  for (const auto &ep : res.endpoint_list) {
    EXPECT_EQ(ep.placement, kPlacementDevice);
    EXPECT_EQ(ep.server_id, "9");
    has_clos_plane = has_clos_plane || !ep.plane.empty();
  }
  EXPECT_TRUE(has_clos_plane);
}

TEST_F(LocalCommResGenerateTest, GenerateFm16FailsWhenSuperPodIdQueryFails) {
  DcmiStubSetServerIndex(0);
  DcmiStubSetSuperPodId(0, -1);
  const std::string topo_json = R"({"peer_count":16,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["0/2"],"local_b_ports":["0/2"]}
  ]})";
  std::string tmp_topo = CreateTempFm16Topo(topo_json);
  ASSERT_FALSE(tmp_topo.empty());
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  unlink(tmp_topo.c_str());
  EXPECT_NE(ret, SUCCESS);
  EXPECT_TRUE(res.endpoint_list.empty());
}

TEST_F(LocalCommResGenerateTest, GenerateFm16BadServerIndex) {
  DcmiStubSetServerIndex(4);
  const std::string topo_json = R"({"peer_count":16,"edge_list":[
    {"net_layer":0,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1,
     "local_a_ports":["0/2"],"local_b_ports":["0/2"]}
  ]})";
  EXPECT_EQ(GenerateFm16DeviceOnlyFromTopoJson(topo_json), PARAM_INVALID);
}

TEST_F(LocalCommResGenerateTest, MatchFm16SelectsBothMappedEnds) {
  std::vector<EndpointConfig> local = {MakeFm16Endpoint("eid_other", "npu:1", 0, 0),
                                       MakeFm16Endpoint("eid_self", "npu:15", 0, 0)};
  std::vector<EndpointConfig> remote = {MakeFm16Endpoint("eid_skip", "npu:2", 7, 15),
                                        MakeFm16Endpoint("eid_peer", "npu:0", 7, 15)};
  const int calls_before = DcmiStubDeviceInfoCalls();
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
  EXPECT_EQ(DcmiStubDeviceInfoCalls(), calls_before);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.comm_id, "eid_self");
  EXPECT_EQ(pairs[0].remote.comm_id, "eid_peer");
  EXPECT_EQ(pairs[0].type, CommType::COMM_TYPE_UB_D2D);
}

EndpointConfig MakeUbCtpEndpoint(const std::string &comm_id, const std::string &dst_eid, const std::string &plane) {
  EndpointConfig endpoint;
  endpoint.protocol = kProtocolUbCtp;
  endpoint.comm_id = comm_id;
  endpoint.placement = kPlacementDevice;
  endpoint.dst_eid = dst_eid;
  endpoint.plane = plane;
  return endpoint;
}

TEST_F(LocalCommResGenerateTest, MatchFm16LosesToConfiguredLink) {
  EndpointConfig local_clos = MakeUbCtpEndpoint("clos_local", "", "plane_pg_0");
  EndpointConfig remote_clos = MakeUbCtpEndpoint("clos_remote", "clos_local", "plane_pg_0");
  EndpointConfig local_mesh = MakeUbCtpEndpoint("eid_peer", "eid_local", "");
  EndpointConfig remote_mesh = MakeUbCtpEndpoint("eid_local", "eid_peer", "");
  EndpointConfig local_fm16 = MakeFm16Endpoint("eid_self", "npu:15", 0, 0);
  EndpointConfig remote_fm16 = MakeFm16Endpoint("eid_fm16", "npu:0", 7, 15);
  std::vector<EndpointConfig> local = {local_fm16, local_mesh, local_clos};
  std::vector<EndpointConfig> remote = {remote_fm16, remote_mesh, remote_clos};
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.comm_id, "clos_local");

  GlobalResourceConfig peer_first;
  peer_first.comm_resource_config.link_priority = std::vector<LinkType>{LinkType::PEER2PEER};
  pairs.clear();
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport, peer_first), SUCCESS);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.comm_id, "eid_self");
}

TEST_F(LocalCommResGenerateTest, MatchFm16IgnoresPlane) {
  EndpointConfig local_ep = MakeFm16Endpoint("eid_self", "npu:15", 0, 0);
  local_ep.plane = "plane_pg_0";
  EndpointConfig remote_ep = MakeFm16Endpoint("eid_peer", "npu:0", 7, 15);
  remote_ep.plane = "plane_pg_1";
  std::vector<EndpointConfig> local = {local_ep};
  std::vector<EndpointConfig> remote = {remote_ep};
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.comm_id, "eid_self");
  EXPECT_EQ(pairs[0].remote.comm_id, "eid_peer");
}

TEST_F(LocalCommResGenerateTest, MatchFm16ServerIndexOne) {
  std::vector<EndpointConfig> local = {MakeFm16Endpoint("eid_self", "npu:0", 7, 15)};
  std::vector<EndpointConfig> remote = {MakeFm16Endpoint("eid_peer", "npu:15", 0, 0)};
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.comm_id, "eid_self");
  EXPECT_EQ(pairs[0].remote.comm_id, "eid_peer");
}

TEST_F(LocalCommResGenerateTest, PopulateRejectsInvalidFm16DstEid) {
  std::vector<EndpointConfig> endpoints = {MakeFm16Endpoint("eid_self", "npu:abc", 0, -1)};
  const int calls_before = DcmiStubDeviceInfoCalls();
  auto slog = std::make_shared<llm::LogCaptureStub>();
  slog->AddCapturePattern("dst_eid=npu:abc");
  struct RestoreSlogStub {
    ~RestoreSlogStub() {
      llm::SlogStub::SetInstance(nullptr);
    }
  } restore_slog;
  llm::SlogStub::SetInstance(slog);
  EXPECT_EQ(EndpointGenerator::PopulateLocalDeviceInfo(endpoints, ""), PARAM_INVALID);
  (void)restore_slog;
  EXPECT_EQ(DcmiStubDeviceInfoCalls(), calls_before);
  EXPECT_TRUE(slog->IsPatternCaptured("dst_eid=npu:abc"));
}

TEST_F(LocalCommResGenerateTest, MatchRejectsNonCanonicalNpuDstEid) {
  std::vector<EndpointConfig> local = {MakeFm16Endpoint("eid_self", "npu:016", 0, 0)};
  std::vector<EndpointConfig> remote = {MakeFm16Endpoint("eid_peer", "npu:0", 7, 15)};
  auto slog = std::make_shared<llm::LogCaptureStub>();
  slog->AddCapturePattern("dst_eid=npu:016");
  struct RestoreSlogStub {
    ~RestoreSlogStub() {
      llm::SlogStub::SetInstance(nullptr);
    }
  } restore_slog;
  llm::SlogStub::SetInstance(slog);
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), PARAM_INVALID);
  (void)restore_slog;
  EXPECT_TRUE(pairs.empty());
  EXPECT_TRUE(slog->IsPatternCaptured("dst_eid=npu:016"));
}

TEST_F(LocalCommResGenerateTest, MatchAllowsNpuPlaceholderWithPhysicalIdAboveFifteen) {
  std::vector<EndpointConfig> local = {MakeFm16Endpoint("eid_self", "npu:20", 3, 4)};
  std::vector<EndpointConfig> remote = {MakeFm16Endpoint("eid_peer", "npu:4", 7, 20)};
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.comm_id, "eid_self");
  EXPECT_EQ(pairs[0].remote.comm_id, "eid_peer");
}

TEST_F(LocalCommResGenerateTest, PopulateFillsMissingLocalIdWithPhyId) {
  std::vector<EndpointConfig> endpoints = {MakeFm16Endpoint("eid_self", "npu:0", -1, -1)};
  EXPECT_EQ(EndpointGenerator::PopulateLocalDeviceInfo(endpoints, ""), SUCCESS);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].device_info.phy_device_id, 0);
  EXPECT_EQ(endpoints[0].device_info.local_id, 0);
  EXPECT_EQ(endpoints[0].device_info.super_device_id, -1);
}

TEST_F(LocalCommResGenerateTest, PopulatePreservesGeneratedLocalId) {
  DcmiStubSetServerIndex(1);
  std::vector<EndpointConfig> endpoints = {MakeFm16Endpoint("eid_self", "npu:0", -1, 8)};
  EXPECT_EQ(EndpointGenerator::PopulateLocalDeviceInfo(endpoints, ""), SUCCESS);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].device_info.phy_device_id, 0);
  EXPECT_EQ(endpoints[0].device_info.local_id, 8);
}

TEST_F(LocalCommResGenerateTest, PopulateLegacyFm16LocalIdUsesTopoIdWithFm16TopoPath) {
  DcmiStubSetServerIndex(1);
  std::vector<EndpointConfig> endpoints = {MakeFm16Endpoint("eid_self", "npu:15", -1, -1)};
  EXPECT_EQ(EndpointGenerator::PopulateLocalDeviceInfo(endpoints, "/tmp/atlas_850_2.json"), SUCCESS);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].device_info.phy_device_id, 0);
  EXPECT_EQ(endpoints[0].device_info.local_id, 8);
}

TEST_F(LocalCommResGenerateTest, PopulateLegacyNpuDstWithoutFm16TopoPathFallsBackToPhyId) {
  DcmiStubSetServerIndex(1);
  std::vector<EndpointConfig> endpoints = {MakeFm16Endpoint("eid_self", "npu:15", -1, -1)};
  EXPECT_EQ(EndpointGenerator::PopulateLocalDeviceInfo(endpoints, "/tmp/atlas_850_1.json"), SUCCESS);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].device_info.phy_device_id, 0);
  EXPECT_EQ(endpoints[0].device_info.local_id, 0);
}

TEST_F(LocalCommResGenerateTest, MatchFm16MissingRemoteLocalId) {
  DcmiStubSetServerIndex(0);
  std::vector<EndpointConfig> local = {MakeFm16Endpoint("eid_self", "npu:1", 0, 0)};
  std::vector<EndpointConfig> remote = {MakeFm16Endpoint("eid_peer", "npu:0", 7, -1)};
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), PARAM_INVALID);
  EXPECT_TRUE(pairs.empty());
}

TEST_F(LocalCommResGenerateTest, MatchFm16UsesStampedLocalIdWhenServerIndexIsBad) {
  DcmiStubSetServerIndex(3);
  std::vector<EndpointConfig> local = {MakeFm16Endpoint("eid_self", "npu:15", 0, 0)};
  std::vector<EndpointConfig> remote = {MakeFm16Endpoint("eid_peer", "npu:0", 7, 15)};
  const int calls_before = DcmiStubDeviceInfoCalls();
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), SUCCESS);
  EXPECT_EQ(DcmiStubDeviceInfoCalls(), calls_before);
  ASSERT_EQ(pairs.size(), 1U);
  EXPECT_EQ(pairs[0].local.comm_id, "eid_self");
  EXPECT_EQ(pairs[0].remote.comm_id, "eid_peer");
}

TEST_F(LocalCommResGenerateTest, MatchFm16MissingLocalLocalId) {
  std::vector<EndpointConfig> local = {MakeFm16Endpoint("eid_self", "npu:15", 0, -1)};
  std::vector<EndpointConfig> remote = {MakeFm16Endpoint("eid_peer", "npu:0", 7, 15)};
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), PARAM_INVALID);
  EXPECT_TRUE(pairs.empty());
}

TEST_F(LocalCommResGenerateTest, MatchFm16DstMismatchLogsNoPeer) {
  std::vector<EndpointConfig> local = {MakeFm16Endpoint("eid_self", "npu:15", 0, 0)};
  std::vector<EndpointConfig> remote = {MakeFm16Endpoint("eid_peer", "npu:1", 7, 15)};
  std::vector<EndpointPair> pairs;
  TransportKind transport = TransportKind::DIRECT;
  EXPECT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport), PARAM_INVALID);
  EXPECT_TRUE(pairs.empty());
}

TEST_F(LocalCommResGenerateTest, GenerateEmptyAllEdges) {
  // mesh 边没有端口，且没有 CLOS：rootinfo 为空被跳过，最终没有边
  DcmiStubSetUrmaDeviceCnt(1, 0);
  DcmiStubSetEidCount(1);

  std::string topo_json =
      R"({"version":"2.0","peer_count":8,"edge_list":[{"net_layer":1,"link_type":"PEER2PEER","topo_type":"1DMESH","local_a":0,"local_b":1}]})";
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, PARAM_INVALID);

  unlink(tmp_topo.c_str());
}

// --- 产品形态覆盖（IsProductServer，die 由 topo 解析） ---

TEST_F(LocalCommResGenerateTest, GenerateServerOddMainboardId) {
  // mainboard_id=0x23（奇数，在 [0x21,0x2B] 范围内）→ IsProductServer=true
  DcmiStubSetMainboardId(0x23, 0);

  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_FALSE(res.endpoint_list.empty());
}

TEST_F(LocalCommResGenerateTest, GenerateNotServerEvenInRange1) {
  // mainboard_id=0x22（偶数，在 [0x21,0x2B] 范围内但不满足 %2==1）→ IsProductServer=false
  DcmiStubSetMainboardId(0x22, 0);

  std::string topo_path = data_dir_ + "server_8p_noroce.json";
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, topo_path, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);
}

// --- route_path 被忽略后 EID 格式验证 ---

TEST_F(LocalCommResGenerateTest, GenerateEidsNo0xPrefix) {
  // route data 通过 DSMI + urma_admin 生成，EID 不应含 0x 前缀；
  // 使用 Server 形态（stub EID die1 布局）配 fullmesh=die1 的完整 topo，
  // 保证所有 NPU 都能从 topo 解析 mesh/CLOS die
  DcmiStubSetMainboardId(0x21, 0);  // Server 形态
  std::string topo_json = MakeEightNpuDieTopoJson("1/2", R"(["0/1","0/2","0/3","0/4","0/5","0/6","0/7","0/8"])");
  std::string tmp_topo = CreateTempFileWithContent("/tmp/topo_ut_XXXXXX", topo_json);
  ASSERT_FALSE(tmp_topo.empty());

  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, tmp_topo, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, SUCCESS);

  // 验证所有 endpoint 中的 EID 不含 0x 前缀
  for (const auto &ep : res.endpoint_list) {
    EXPECT_EQ(ep.comm_id.find("0x"), std::string::npos) << "comm_id has 0x prefix: " << ep.comm_id;
    EXPECT_EQ(ep.dst_eid.find("0x"), std::string::npos) << "dst_eid has 0x prefix: " << ep.dst_eid;
  }

  unlink(tmp_topo.c_str());
}

// --- GetMainboardId / GetClosNetInstanceId 接口覆盖 ---

TEST_F(LocalCommResGenerateTest, GetMainboardIdSuccess) {
  DcmiStubSetMainboardId(0x42, 0);
  unsigned int mainboard_id = 0;
  Status ret = GetMainboardId(0, mainboard_id);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(mainboard_id, 0x42U);
}

TEST_F(LocalCommResGenerateTest, GetClosNetInstanceIdSuccess) {
  DcmiStubSetSuperPodId(5, 0);
  std::string net_instance_id;
  Status ret = GetClosNetInstanceId(0, net_instance_id);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(net_instance_id, "superpod_5");
}

// --- ParseEidByte6 覆盖（rootinfo_builder 模块） ---

TEST(LocalCommResRootinfoTest, ParseEidByte6ShortEid) {
  // EID 长度 < 12 → 返回默认值（全 0）
  EidByte6Info info = ParseEidByte6("0000");
  EXPECT_EQ(info.byte6, 0);
  EXPECT_EQ(info.high_nibble, 0);
  EXPECT_EQ(info.low_nibble, 0);
  EXPECT_EQ(info.die_id, 0);
  EXPECT_FALSE(info.is_pg_eid);
  EXPECT_EQ(info.port, 0);
}

TEST(LocalCommResRootinfoTest, ParseEidByte6NonPgEid) {
  // byte6=0xf2: high=0xf → die_id=1, is_pg=false, port=2
  // byte6 在 eid.substr(10, 2) 位置，即第 10-11 个字符
  std::string eid = "0000000000f200000000000000000000";
  EidByte6Info info = ParseEidByte6(eid);
  EXPECT_EQ(info.byte6, 0xf2);
  EXPECT_EQ(info.high_nibble, 0xf);
  EXPECT_EQ(info.low_nibble, 0x2);
  EXPECT_EQ(info.die_id, 1);
  EXPECT_FALSE(info.is_pg_eid);
  EXPECT_EQ(info.port, 2);
}

TEST(LocalCommResRootinfoTest, ParseEidByte6PgEid) {
  // byte6=0x72: high=0x7 → die_id=1, is_pg=true, port=2
  std::string eid = "00000000007200000000000000000000";
  EidByte6Info info = ParseEidByte6(eid);
  EXPECT_EQ(info.byte6, 0x72);
  EXPECT_EQ(info.high_nibble, 0x7);
  EXPECT_TRUE(info.is_pg_eid);
  EXPECT_EQ(info.die_id, 1);
  EXPECT_EQ(info.port, 2);
}

TEST(LocalCommResRootinfoTest, ParseEidByte6Die0) {
  // byte6=0x32: high=0x3 → die_id=0, is_pg=true, port=2
  std::string eid = "00000000003200000000000000000000";
  EidByte6Info info = ParseEidByte6(eid);
  EXPECT_EQ(info.byte6, 0x32);
  EXPECT_EQ(info.die_id, 0);
  EXPECT_TRUE(info.is_pg_eid);
  EXPECT_EQ(info.port, 2);
}

}  // namespace test
}  // namespace hixl
