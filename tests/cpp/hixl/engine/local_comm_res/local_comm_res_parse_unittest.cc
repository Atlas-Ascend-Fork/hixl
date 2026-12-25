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
 * @file local_comm_res_parse_unittest.cc
 * @brief LocalCommRes 默认拓扑路径解析与拓扑文件查找用例
 */

#include <gtest/gtest.h>
#include <fstream>
#include <string>
#include <cstdlib>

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

// ============================================================================
// Change #1 测试：Topo 文件路径调整（MatchProductForm / FindTopoFileByMainboardId）
// 通过默认 GenerateLocalCommRes 重载间接测试产品形态匹配逻辑
// ============================================================================
class LocalCommResTopoPathTest : public ::testing::Test {
 protected:
  void SetUp() override {
    DcmiStubSetInitRet(0);
    DcmiStubSetLogicId(0, 0);
    DcmiStubSetUrmaDeviceCnt(1, 0);
    DcmiStubSetSuperPodId(0, 0);
    DcmiStubSetEidCount(2);
  }
  void TearDown() override {
    ResetDcmiStub();
  }
};

TEST_F(LocalCommResTopoPathTest, DefaultOverloadPodMainboardId) {
  // Pod 产品形态（0x3）→ MatchProductForm 匹配 atlas_950_* 前缀
  // 在 UT 环境中 /usr/local/Ascend/driver/topo/950/ 不存在，应返回 PARAM_INVALID
  DcmiStubSetMainboardId(0x3, 0);
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, LocalCommResGenerateMode::kDeviceOnly, res);
  // topo 目录不存在 → FindTopoFileByMainboardId 返回空 → PARAM_INVALID
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(LocalCommResTopoPathTest, DefaultOverloadServerMainboardId) {
  // Server 产品形态（0x21）→ MatchProductForm 匹配 atlas_850_* 前缀
  DcmiStubSetMainboardId(0x21, 0);
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(LocalCommResTopoPathTest, DefaultOverloadUnknownMainboardId) {
  // 未知 mainboard_id（0x99）→ MatchProductForm 返回 false → PARAM_INVALID
  DcmiStubSetMainboardId(0x99, 0);
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(LocalCommResTopoPathTest, DefaultOverloadGetMainboardIdFailed) {
  // GetMainboardId 失败 → 直接返回错误
  DcmiStubSetMainboardId(0, -1);
  LocalCommRes res;
  Status ret = GenerateLocalCommRes(0, LocalCommResGenerateMode::kDeviceOnly, res);
  EXPECT_NE(ret, SUCCESS);
}

// ============================================================================
// TopoFileFinder UT
// ============================================================================

class TopoFileFinderTest : public ::testing::Test {};

// Helper: Create temp dir with topo files
std::string CreateTempTopoDir(bool with_850_file, bool with_950_file) {
  std::string temp_dir = "/tmp/hixl_topo_ut_XXXXXX";
  char *result = mkdtemp(&temp_dir[0]);
  if (result == nullptr) {
    return "";
  }
  if (with_850_file) {
    std::string file_path = temp_dir + "/atlas_850_1.json";
    std::ofstream of(file_path.c_str());
    of << "{}";
    of.close();
  }
  if (with_950_file) {
    std::string file_path = temp_dir + "/atlas_950_1.json";
    std::ofstream of(file_path.c_str());
    of << "{}";
    of.close();
  }
  return temp_dir;
}

// Helper: Cleanup temp dir
void CleanupTopoTempDir(const std::string &temp_dir) {
  if (!temp_dir.empty()) {
    std::string cmd = "rm -rf " + temp_dir;
    system(cmd.c_str());
  }
}

TEST_F(TopoFileFinderTest, FindTopoFileServerProduct) {
  // Server 产品 (mainboard_id=0x21) 应匹配 atlas_850_* 前缀
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  std::string result = finder.FindTopoFile(temp_dir, 0x21);

  EXPECT_FALSE(result.empty());
  EXPECT_NE(result.find("850"), std::string::npos);

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFilePodProduct) {
  // Pod 产品 (mainboard_id=0x3) 应匹配 atlas_950_* 前缀
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  std::string result = finder.FindTopoFile(temp_dir, 0x3);

  EXPECT_FALSE(result.empty());
  EXPECT_NE(result.find("950"), std::string::npos);

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFilePod2Product) {
  // Pod2 产品 (mainboard_id=0x5) 应匹配 atlas_950_* 前缀
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  std::string result = finder.FindTopoFile(temp_dir, 0x5);

  EXPECT_FALSE(result.empty());
  EXPECT_NE(result.find("950"), std::string::npos);

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFilePod3Product) {
  // Pod3 产品 (mainboard_id=0x7) 应匹配 atlas_950_* 前缀
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  std::string result = finder.FindTopoFile(temp_dir, 0x7);

  EXPECT_FALSE(result.empty());
  EXPECT_NE(result.find("950"), std::string::npos);

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFileServerEvenRange2) {
  // Server 产品偶数范围 (mainboard_id=0x42) 应匹配 atlas_850_* 前缀
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  std::string result = finder.FindTopoFile(temp_dir, 0x42);

  EXPECT_FALSE(result.empty());
  EXPECT_NE(result.find("850"), std::string::npos);

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFileDirectoryNotExist) {
  // 目录不存在应返回空
  hixl::TopoFileFinder finder;
  std::string result = finder.FindTopoFile("/nonexistent/path", 0x21);

  EXPECT_TRUE(result.empty());
}

TEST_F(TopoFileFinderTest, FindTopoFileNoMatchingFile) {
  // 目录存在但没有匹配的文件应返回空
  std::string temp_dir = CreateTempTopoDir(false, false);  // 不创建任何文件
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  std::string result = finder.FindTopoFile(temp_dir, 0x21);

  EXPECT_TRUE(result.empty());

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFileUnknownMainboardId) {
  // 未知 mainboard_id 应返回空
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  std::string result = finder.FindTopoFile(temp_dir, 0x99);

  EXPECT_TRUE(result.empty());

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFileServer16FmUsesAtlas8502) {
  // 0x23/0x25/0x27/0x29/0x2B 且 super_pod_type==3 → atlas_850_2.json；其它值仍是 atlas_850_1.json
  std::string temp_dir = CreateTempTopoDir(true, false);
  ASSERT_FALSE(temp_dir.empty());
  {
    std::ofstream of_850_2((temp_dir + "/atlas_850_2.json").c_str());
    of_850_2 << "{}";
  }

  hixl::TopoFileFinder finder;
  const unsigned int server_ids[] = {0x23, 0x25, 0x27, 0x29, 0x2B};
  for (unsigned int mainboard_id : server_ids) {
    const std::string selected = finder.FindTopoFile(temp_dir, mainboard_id, 3U);
    EXPECT_NE(selected.find("atlas_850_2.json"), std::string::npos) << mainboard_id;
    const std::string fallback = finder.FindTopoFile(temp_dir, mainboard_id, 0U);
    EXPECT_NE(fallback.find("atlas_850_1.json"), std::string::npos) << mainboard_id;
  }
  // 0x21 / 0x42 即使 type 为 3 也不切换
  EXPECT_NE(finder.FindTopoFile(temp_dir, 0x21, 3U).find("atlas_850_1.json"), std::string::npos);
  EXPECT_NE(finder.FindTopoFile(temp_dir, 0x42, 3U).find("atlas_850_1.json"), std::string::npos);

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFileServer16FmMissingAtlas8502) {
  // 16FM 命中 atlas_850_2.json，文件不存在则返回空，不退回 atlas_850_1.json
  std::string temp_dir = CreateTempTopoDir(true, false);
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  EXPECT_TRUE(finder.FindTopoFile(temp_dir, 0x23, 3U).empty());
  EXPECT_NE(finder.FindTopoFile(temp_dir, 0x23, 1U).find("atlas_850_1.json"), std::string::npos);

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFilePc16Product) {
  // pc16 (mainboard_id=0x2D / 0x2F) → atlas_950_2.json in the default 950 topo dir
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());
  {
    std::ofstream of((temp_dir + "/atlas_950_2.json").c_str());
    of << "{}";
  }

  hixl::TopoFileFinder finder;
  std::string result_a = finder.FindTopoFile(temp_dir, 0x2D);
  std::string result_b = finder.FindTopoFile(temp_dir, 0x2F);
  EXPECT_NE(result_a.find("atlas_950_2.json"), std::string::npos);
  EXPECT_EQ(result_a, result_b);

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFilePc16MissingFile) {
  // Mapping hits atlas_950_2.json; file absent → empty path
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  EXPECT_TRUE(finder.FindTopoFile(temp_dir, 0x2D).empty());
  EXPECT_TRUE(finder.FindTopoFile(temp_dir, 0x2F).empty());

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, IsProductServerExcludesSp1Sp2Sp3) {
  // sp1=0x44, sp2=0x46, sp3=0x48 are not Server; remaining even Server IDs are 0x40/0x42
  EXPECT_FALSE(hixl::TopoFileFinder::IsProductServer(0x44));
  EXPECT_FALSE(hixl::TopoFileFinder::IsProductServer(0x46));
  EXPECT_FALSE(hixl::TopoFileFinder::IsProductServer(0x48));
  EXPECT_TRUE(hixl::TopoFileFinder::IsProductServer(0x40));
  EXPECT_TRUE(hixl::TopoFileFinder::IsProductServer(0x42));
}

TEST_F(TopoFileFinderTest, FindTopoFileSp1Sp2Sp3Product) {
  // sp1 → atlas_850_3.json, sp2 → atlas_550EL_100.json, sp3 → atlas_550EL_200.json
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());
  {
    std::ofstream of_sp1((temp_dir + "/atlas_850_3.json").c_str());
    of_sp1 << "{}";
    std::ofstream of_sp2((temp_dir + "/atlas_550EL_100.json").c_str());
    of_sp2 << "{}";
    std::ofstream of_sp3((temp_dir + "/atlas_550EL_200.json").c_str());
    of_sp3 << "{}";
  }

  hixl::TopoFileFinder finder;
  EXPECT_NE(finder.FindTopoFile(temp_dir, 0x44).find("atlas_850_3.json"), std::string::npos);
  EXPECT_NE(finder.FindTopoFile(temp_dir, 0x46).find("atlas_550EL_100.json"), std::string::npos);
  EXPECT_NE(finder.FindTopoFile(temp_dir, 0x48).find("atlas_550EL_200.json"), std::string::npos);

  CleanupTopoTempDir(temp_dir);
}

TEST_F(TopoFileFinderTest, FindTopoFileSp1Sp2Sp3NotServerAtlas850) {
  // Only atlas_850_1.json exists: sp1/sp2/sp3 must not fall back to Server mapping
  std::string temp_dir = CreateTempTopoDir(true, true);
  ASSERT_FALSE(temp_dir.empty());

  hixl::TopoFileFinder finder;
  EXPECT_TRUE(finder.FindTopoFile(temp_dir, 0x44).empty());
  EXPECT_TRUE(finder.FindTopoFile(temp_dir, 0x46).empty());
  EXPECT_TRUE(finder.FindTopoFile(temp_dir, 0x48).empty());

  CleanupTopoTempDir(temp_dir);
}

// ============================================================================
// ResolveDefaultLocalCommResPaths 测试
// ============================================================================

TEST_F(LocalCommResTopoPathTest, ResolveDefaultPathsPropagatesGetMainboardIdFailure) {
  // GetMainboardId 失败 → ResolveDefaultLocalCommResPaths 透传错误码
  DcmiStubSetMainboardId(0, -1);

  std::string topo_path;
  Status ret = ResolveDefaultLocalCommResPaths(0, topo_path);
  EXPECT_NE(ret, SUCCESS);
  EXPECT_TRUE(topo_path.empty());
}

TEST_F(LocalCommResTopoPathTest, ResolveDefaultPathsUnknownMainboardIdReturnsInvalid) {
  // 未知 mainboard_id（0x99）→ MatchProductForm 返回 false → topo_path 为空 → PARAM_INVALID
  DcmiStubSetMainboardId(0x99, 0);

  std::string topo_path;
  Status ret = ResolveDefaultLocalCommResPaths(0, topo_path);
  EXPECT_EQ(ret, PARAM_INVALID);
  EXPECT_TRUE(topo_path.empty());
}

TEST_F(LocalCommResTopoPathTest, ResolveDefaultPathsServer16FmFailsWhenSuperPodTypeQueryFails) {
  // 五个 Server id 必须读到 super_pod_type。DCMI 失败不退回 atlas_850_1.json。
  DcmiStubSetMainboardId(0x23, 0);
  DcmiStubSetSuperPodId(0, -1);

  std::string topo_path;
  Status ret = ResolveDefaultLocalCommResPaths(0, topo_path);
  EXPECT_EQ(ret, FAILED);
  EXPECT_TRUE(topo_path.empty());
}

TEST_F(LocalCommResTopoPathTest, ResolveDefaultPathsOtherServerIgnoresSuperPodTypeFailure) {
  // 0x21 不读 super_pod_type。SPOD 查询失败不影响，
  // 仍因默认目录没有 topo 文件返回 PARAM_INVALID。
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetSuperPodId(0, -1);

  std::string topo_path;
  Status ret = ResolveDefaultLocalCommResPaths(0, topo_path);
  EXPECT_EQ(ret, PARAM_INVALID);
  EXPECT_TRUE(topo_path.empty());
}

TEST_F(LocalCommResTopoPathTest, ResolveDefaultPathsServer16FmReadsTypeThenMissesDefaultFile) {
  // super_pod_type==3 会选 atlas_850_2.json。UT 没有驱动 topo 目录，选中后仍是 PARAM_INVALID。
  DcmiStubSetMainboardId(0x23, 0);
  DcmiStubSetSuperPodId(1, 0);
  DcmiStubSetSuperPodType(3);

  std::string topo_path;
  Status ret = ResolveDefaultLocalCommResPaths(0, topo_path);
  EXPECT_EQ(ret, PARAM_INVALID);
  EXPECT_TRUE(topo_path.empty());
}

}  // namespace test
}  // namespace hixl
