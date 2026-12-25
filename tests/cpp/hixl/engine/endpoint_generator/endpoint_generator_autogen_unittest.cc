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
 * @file endpoint_generator_autogen_unittest.cc
 * @brief EndpointGenerator 默认与自动生成用例
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <cstdint>

#include "depends/dsmi/src/dsmi_stub.h"

#define private public
#include "engine/endpoint_generator/endpoint_generator_v1.h"
#include "engine/endpoint_generator/endpoint_generator_v2.h"
#undef private
#include "engine/routing/endpoint_matcher.h"
#include "engine/endpoint_generator/endpoint_generator_test_helpers.h"

namespace hixl {

using namespace endpoint_generator_test;

TEST_F(EndpointGeneratorUTest, CreateSelectsGeneratorBySocType) {
  EXPECT_NE(dynamic_cast<EndpointGeneratorV1 *>(EndpointGeneratorBase::Create(SocType::kGen1).get()), nullptr);
  EXPECT_NE(dynamic_cast<EndpointGeneratorV1 *>(EndpointGeneratorBase::Create(SocType::kGen2).get()), nullptr);
  EXPECT_NE(dynamic_cast<EndpointGeneratorV2 *>(EndpointGeneratorBase::Create(SocType::kDefault).get()), nullptr);
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListSuccess) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");

  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, {}, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].protocol, "roce");
  EXPECT_EQ(endpoint_list[0].comm_id, "10.10.10.3");
  EXPECT_EQ(endpoint_list[1].protocol, "hccs");
  EXPECT_EQ(endpoint_list[1].comm_id, "3");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListWithIntraRoceEnabledOnlyReturnsRoce) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");

  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;
  setenv("HCCL_INTRA_ROCE_ENABLE", "1", 1);

  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, {}, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, "roce");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListKeepsUbmemWhenIntraRoceEnabled) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_23=10.10.10.23\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;
  setenv("HCCL_INTRA_ROCE_ENABLE", "1", 1);

  const std::vector<std::string> protocol_desc = {kProtocolUbmem, "hccs:device", "roce:device"};
  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(23, protocol_desc, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUbmem);
  EXPECT_EQ(endpoint_list[0].comm_id, "23");
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[1].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[1].comm_id, "10.10.10.23");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListGeneratesOnlyRoceByProtocolDesc) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");

  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  const std::vector<std::string> protocol_desc = {"roce:device"};
  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, protocol_desc, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, "roce");
  EXPECT_EQ(endpoint_list[0].comm_id, "10.10.10.3");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListGeneratesOnlyHccsByProtocolDesc) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");

  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  const std::vector<std::string> protocol_desc = {"hccs:device"};
  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, protocol_desc, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, "hccs");
  EXPECT_EQ(endpoint_list[0].comm_id, "3");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListSkipsRoceWhenDeviceIpMissing) {
  mmpa_stub_->real_path_ok_ = false;
  mmpa_stub_->access_ok_ = false;
  mkdir(kEmptyPathDir, 0755);
  test::ScopedPathGuard path_guard(kEmptyPathDir);

  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, {}, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, "hccs");
  EXPECT_EQ(endpoint_list[0].comm_id, "3");
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListSkipsRoceWhenLinkIsDown) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;
  (void)CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"link status: DOWN\"\n");

  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, {}, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolHccs);

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListSkipsRoceWhenLinkQueryFails) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;
  (void)CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"unknown status\"\n");

  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, {}, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolHccs);

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListRejectsExplicitRoceWhenLinkIsDown) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;
  (void)CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"link status: DOWN\"\n");

  const std::vector<std::string> protocol_desc = {"roce:device"};
  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, protocol_desc, endpoint_list), FAILED);
  EXPECT_TRUE(endpoint_list.empty());

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListRejectsExplicitRoceWhenLinkQueryFails) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;
  (void)CreateExecutableScript("hccn_tool", "#!/bin/sh\nexit 1\n");

  const std::vector<std::string> protocol_desc = {"roce:device"};
  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, protocol_desc, endpoint_list), FAILED);
  EXPECT_TRUE(endpoint_list.empty());

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListRejectsExplicitRoceAndHccsWhenLinkIsDown) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;
  (void)CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"link status: DOWN\"\n");

  const std::vector<std::string> protocol_desc = {"roce:device", "hccs:device"};
  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, protocol_desc, endpoint_list), FAILED);
  EXPECT_TRUE(endpoint_list.empty());

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListDoesNotQueryLinkForExplicitHccs) {
  (void)CreateExecutableScript("hccn_tool", "#!/bin/sh\nexit 1\n");

  const std::vector<std::string> protocol_desc = {"hccs:device"};
  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, protocol_desc, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolHccs);
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListRejectsDownLinkWhenIntraRoceEnabled) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;
  (void)CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"link status: DOWN\"\n");
  setenv("HCCL_INTRA_ROCE_ENABLE", "1", 1);

  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, {}, endpoint_list), FAILED);
  EXPECT_TRUE(endpoint_list.empty());

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildDefaultDeviceEndpointInfoListRejectsInvalidProtocolDesc) {
  const std::vector<std::string> protocol_desc = {"roce"};
  std::vector<EndpointGenerator::EndpointInfo> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildDefaultDeviceEndpointInfoList(3, protocol_desc, endpoint_list), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, GenerateInfoSuccessForGen2) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");

  acl_stub_->soc_name_ = "Ascend910_9391";
  acl_stub_->phy_device_id_ = 3;
  acl_stub_->super_pod_id_ = 88;
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  EndpointGeneratorV1::LocCommResInfo info{};
  EXPECT_EQ(EndpointGeneratorV1::GenerateInfo(0, "127.0.0.1:26000", std::nullopt, {}, info), SUCCESS);
  EXPECT_EQ(info.version, "1.3");
  EXPECT_EQ(info.net_instance_id, "88");
  ASSERT_EQ(info.endpoint_list.size(), 2U);

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, GenerateInfoForGen2HonoursProtocolDesc) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");

  acl_stub_->soc_name_ = "Ascend910_9391";
  acl_stub_->phy_device_id_ = 3;
  acl_stub_->super_pod_id_ = 88;
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  EndpointGeneratorV1::LocCommResInfo info{};
  const std::vector<std::string> protocol_desc = {"hccs:device"};
  EXPECT_EQ(EndpointGeneratorV1::GenerateInfo(0, "127.0.0.1:26000", std::nullopt, protocol_desc, info), SUCCESS);
  ASSERT_EQ(info.endpoint_list.size(), 1U);
  EXPECT_EQ(info.endpoint_list[0].protocol, "hccs");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, GenerateInfoForGen2BuildsUbmemEndpointWithDeviceId) {
  acl_stub_->soc_name_ = "Ascend910_9391";
  acl_stub_->phy_device_id_ = 23;
  acl_stub_->super_pod_id_ = 88;

  EndpointGeneratorV1::LocCommResInfo info{};
  const std::vector<std::string> protocol_desc = {kProtocolUbmem};
  ASSERT_EQ(EndpointGeneratorV1::GenerateInfo(0, "127.0.0.1:26000", std::nullopt, protocol_desc, info), SUCCESS);
  ASSERT_EQ(info.endpoint_list.size(), 1U);
  EXPECT_EQ(info.endpoint_list[0].protocol, kProtocolUbmem);
  EXPECT_EQ(info.endpoint_list[0].comm_id, "23");
  EXPECT_EQ(info.endpoint_list[0].placement, kPlacementDevice);
}

class DefaultUbLinkPriorityTest : public EndpointGeneratorUTest {
 protected:
  void SetUp() override {
    EndpointGeneratorUTest::SetUp();
    hixl_test::InstallSysApiHooks(std::make_shared<test::KernelJsonMmpaStub>());
    acl_stub_->soc_name_ = "Ascend950A";
    acl_stub_->device_count_ = 8;
    DcmiStubSetInitRet(0);
    DcmiStubSetMainboardId(0x21, 0);
    DcmiStubSetLogicId(0, 0);
    DcmiStubSetUrmaDeviceCnt(3, 0);
    DcmiStubSetSuperPodId(0, 0);
    DcmiStubSetEidCount(2);
    DcmiStubSetMeshDieId(1);
    DsmiStubSetInterconType(1U);
  }

  void TearDown() override {
    ResetEndpointGeneratorDcmiStub();
    DsmiStubSetInterconType(4U);
    EndpointGeneratorUTest::TearDown();
  }

  Status GenerateForDevice(const HixlOptions &parsed, int32_t phy_id, std::vector<EndpointConfig> &endpoints) {
    acl_stub_->device_id_ = phy_id;
    acl_stub_->phy_device_id_ = phy_id;
    std::string local_comm_res;
    return EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoints);
  }
};

TEST_F(DefaultUbLinkPriorityTest, AutoGeneratedResourcesHonorPriorityWithoutProtocolDesc) {
  for (const auto *priority : {"", "PEER2NET", "PEER2PEER"}) {
    SCOPED_TRACE(priority);
    nlohmann::json config{{"topo_file_path", GetEngineTestDataDir() + "server_8p_noroce.json"}};
    if (std::string(priority) != "") {
      config[kGlobalResCfgLinkPriority] = priority;
    }
    const auto json = config.dump();
    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse({{OPTION_GLOBAL_RESOURCE_CONFIG, json.c_str()}}, parsed), SUCCESS);
    EXPECT_TRUE(parsed.GetProtocolDesc().empty());
    std::vector<EndpointConfig> local;
    std::vector<EndpointConfig> remote;
    ASSERT_EQ(GenerateForDevice(parsed, 0, local), SUCCESS);
    ASSERT_EQ(GenerateForDevice(parsed, 1, remote), SUCCESS);
    EXPECT_TRUE(std::any_of(local.begin(), local.end(), [](const EndpointConfig &ep) {
      return ep.protocol == kProtocolUbCtp && !ep.dst_eid.empty();
    }));
    EXPECT_TRUE(std::any_of(local.begin(), local.end(), [](const EndpointConfig &ep) {
      return ep.protocol == kProtocolUbCtp && ep.plane == "plane_pg_0";
    }));
    const auto config_desc = parsed.GlobalResourceCfg().value();
    const auto &list = config_desc.comm_resource_config.link_priority;
    const auto selected_priority = list.has_value() ? list->front() : LinkType::PEER2NET;
    std::vector<EndpointPair> pairs;
    TransportKind transport;
    ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, pairs, transport, config_desc), SUCCESS);
    ASSERT_EQ(pairs.size(), 1U);
    EXPECT_EQ(pairs[0].type, CommType::COMM_TYPE_UB_D2D);
    if (selected_priority == LinkType::PEER2NET) {
      EXPECT_TRUE(pairs[0].local.dst_eid.empty());
      EXPECT_EQ(pairs[0].local.plane, "plane_pg_0");
    } else {
      EXPECT_FALSE(pairs[0].local.dst_eid.empty());
    }
  }
}

TEST_F(EndpointGeneratorUTest, RejectsScaleOutProtocolWithHostPlacement) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = R"(
    {"net_instance_id":"test","version":"1.3","endpoint_list":[
      {"protocol":"ub_rtp","comm_id":"0000000000ff0a80000000000a140200","placement":"host"}
    ]})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, RejectsRemovedUbTpProtocolInLocalCommRes) {
  constexpr const char kRemovedUbTpProtocol[] =
      "ub"
      "_tp";
  std::map<AscendString, AscendString> options;
  const std::string option = R"({"net_instance_id":"test","version":"1.3","endpoint_list":[{"protocol":")" +
                             std::string(kRemovedUbTpProtocol) +
                             R"(","comm_id":"00010002000300040005000600070008","placement":"device"}]})";
  options[hixl::OPTION_LOCAL_COMM_RES] = option.c_str();

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, RejectsRemovedUbTpProtocolDesc) {
  acl_stub_->soc_name_ = "Ascend950A";
  constexpr const char kRemovedUbTpProtocolDesc[] =
      "ub"
      "_tp:device";
  std::map<AscendString, AscendString> options;
  const std::string option =
      R"({"comm_resource_config.protocol_desc": [")" + std::string(kRemovedUbTpProtocolDesc) + R"("]})";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = option.c_str();

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, RejectsUbgAndUboeCoexistenceInLocalCommRes) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = R"(
    {"net_instance_id":"test","version":"1.3","endpoint_list":[
      {"protocol":"ub_rtp","comm_id":"0000000000ff0a80000000000a140200","placement":"device"},
      {"protocol":"uboe","comm_id":"192.168.1.1","placement":"device"}
    ]})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, RejectsProtocolDescWithBothUbgAndUboe) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"(
    {"comm_resource_config.protocol_desc": ["uboe:device", "ub_rtp:device"]})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, AutoGenUbgByInterconTypeWhenNoProtocolDescOnDefault) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DsmiStubSetInterconType(4U);
  SetupDefaultUbgDcmiDefaults();

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  // GenerateLocalCommRes 找不到 topo 文件时终止。ScaleOut 端点已先写入列表。
  EXPECT_NE(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  ASSERT_GE(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUbRtp);
  EXPECT_EQ(endpoint_list[0].comm_id.substr(14, 2), "80");
}

TEST_F(EndpointGeneratorUTest, AutoGenUboeByInterconTypeWhenNoProtocolDescOnDefault) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DsmiStubSetInterconType(2U);
  DcmiStubSetSuperPodId(8, 0);

  hixl_test::InstallSysApiHooks(std::make_shared<UboeMmpaStub>());
  const std::string script_path = CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"ipaddr:192.168.100.205\"\n");
  setenv("PATH", "/tmp", 1);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_NE(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  ASSERT_GE(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUboe);

  (void)remove(script_path.c_str());
}

TEST_F(EndpointGeneratorUTest, RejectsUbgHostPlacementInProtocolDesc) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"(
    {"comm_resource_config.protocol_desc": ["ub_rtp:host"]})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, RejectsUbgProtocolDescWhenInterconTypeIsUboe) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DsmiStubSetInterconType(2U);  // UBoE，但配的是 ub_rtp

  std::map<AscendString, AscendString> options;
  SetUbgProtocolDescOption(options);

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), FAILED);
}

TEST_F(EndpointGeneratorUTest, FailsToGenUbgWhenNoUbgeid) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DsmiStubSetInterconType(4U);
  SetupDefaultUbgDcmiDefaults();
  DcmiStubSetEnableUbgEid(false);  // DCMI 只返回 UBoE EID (byte[7]=0xC0)

  std::map<AscendString, AscendString> options;
  SetUbgProtocolDescOption(options);

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), FAILED);
}

TEST_F(EndpointGeneratorUTest, AutoGenDefaultGeneratesHostRoceWhenIntraRoceEnabled) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DcmiStubSetSuperPodId(8, 0);
  setenv("HCCL_INTRA_ROCE_ENABLE", "1", 1);
  const std::string nic_topo_path =
      test::CreateTempFileWithContent("/tmp/hixl_intra_roce_host_ut_XXXXXX", R"({"npu:0":[["mlx0"],[]]})");
  ASSERT_FALSE(nic_topo_path.empty());
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->fake_real_path_ = nic_topo_path;
  IbverbsStubAddIpv4Device("mlx0", 10, 1, 2, 3);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      AscendString((std::string(R"({"comm_resource_config.nic_topo_path":")" + nic_topo_path + R"("})")).c_str());

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementHost);
  EXPECT_EQ(endpoint_list[0].comm_id, "10.1.2.3");
  (void)remove(nic_topo_path.c_str());
}

TEST_F(EndpointGeneratorUTest, AutoGenDefaultAppendsUbMemAlongsideScaleOut) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;

  DsmiStubSetInterconType(4U);
  SetupDefaultUbgDcmiDefaults();

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"(
    {
      "comm_resource_config.protocol_desc": ["ub_rtp:device", "ubmem"]
    }
  )";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUbRtp);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[1].protocol, kProtocolUbmem);
  EXPECT_EQ(endpoint_list[1].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[1].comm_id, "3");
  EXPECT_EQ(endpoint_list[1].net_instance_id, endpoint_list[0].net_instance_id);
}

TEST_F(EndpointGeneratorUTest, AutoGenDefaultKeepsUbmemWhenProtocolDescIsUbmemOnly) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DcmiStubSetSuperPodId(8, 0);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ubmem"]})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUbmem);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[0].comm_id, "3");
  EXPECT_EQ(endpoint_list[0].net_instance_id, "superpod_8");
  EXPECT_EQ(endpoint_list[0].device_info.phy_device_id, 3);
}

TEST_F(EndpointGeneratorUTest, AutoGenDefaultIgnoresOtherProtocolsWhenIntraRoceEnabled) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DcmiStubSetSuperPodId(8, 0);
  setenv("HCCL_INTRA_ROCE_ENABLE", "1", 1);
  const std::string nic_topo_path =
      test::CreateTempFileWithContent("/tmp/hixl_intra_roce_ubmem_ut_XXXXXX", R"({"npu:0":[["mlx0"],[]]})");
  ASSERT_FALSE(nic_topo_path.empty());
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->fake_real_path_ = nic_topo_path;
  IbverbsStubAddIpv4Device("mlx0", 10, 1, 2, 3);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      AscendString((std::string(R"({"comm_resource_config.protocol_desc":["ubmem"],)") +
                    R"("comm_resource_config.nic_topo_path":")" + nic_topo_path + R"("})")
                       .c_str());

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementHost);
  EXPECT_EQ(endpoint_list[0].comm_id, "10.1.2.3");
  (void)remove(nic_topo_path.c_str());
}

TEST_F(EndpointGeneratorUTest, AutoGenDefaultAppendsUbMemAlongsideHostRoce) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DcmiStubSetSuperPodId(8, 0);
  const std::string nic_topo_path =
      test::CreateTempFileWithContent("/tmp/hixl_host_roce_ubmem_ut_XXXXXX", R"({"npu:0":[["mlx0"],[]]})");
  ASSERT_FALSE(nic_topo_path.empty());
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->fake_real_path_ = nic_topo_path;
  IbverbsStubAddIpv4Device("mlx0", 10, 1, 2, 3);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      AscendString((std::string(R"({"comm_resource_config.protocol_desc":["ubmem","roce:host"],)") +
                    R"("comm_resource_config.nic_topo_path":")" + nic_topo_path + R"("})")
                       .c_str());

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  // Host RoCE is the only generated endpoint; the device ubmem endpoint still resolves its own
  // net_instance_id from the local SuperPoD (superpod_8). The host RoCE endpoint never sets
  // server_id, so the inherited value stays empty on this path.
  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementHost);
  EXPECT_EQ(endpoint_list[1].protocol, kProtocolUbmem);
  EXPECT_EQ(endpoint_list[1].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[1].comm_id, "3");
  EXPECT_EQ(endpoint_list[1].net_instance_id, "superpod_8");
  EXPECT_TRUE(endpoint_list[1].server_id.empty());
  EXPECT_EQ(endpoint_list[1].device_info.phy_device_id, 3);
  (void)remove(nic_topo_path.c_str());
}

TEST_F(EndpointGeneratorUTest, AutoGenNoScaleOutWhenRoceInterconTypeOnDefault) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DsmiStubSetInterconType(1U);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_NE(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  EXPECT_TRUE(endpoint_list.empty());
}

TEST_F(EndpointGeneratorUTest, AutoGenDefaultUboeBondIpFailFallsBackToUb) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DsmiStubSetInterconType(2U);  // UBoE, but hccn_tool not found → bond IP fails

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  // UBoE bond IP not found → skip ScaleOut → UB also fails (no topo) → returns error
  EXPECT_NE(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  EXPECT_TRUE(endpoint_list.empty());
}

TEST_F(EndpointGeneratorUTest, AutoGenDefaultUbgEidNotFoundFallsBackToUb) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  DsmiStubSetInterconType(4U);  // UB_RTP
  SetupDefaultUbgDcmiDefaults();
  DcmiStubSetEnableUbgEid(false);  // DCMI 返回 EID 但没有 UB_RTP 标记

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  // UB_RTP EID not found → skip ScaleOut → UB also fails (no topo) → returns error
  EXPECT_NE(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  EXPECT_TRUE(endpoint_list.empty());
}

}  // namespace hixl
