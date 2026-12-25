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
 * @file endpoint_generator_ubctp_unittest.cc
 * @brief EndpointGenerator UB CTP 端点与协议描述过滤用例
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "depends/dsmi/src/dsmi_stub.h"

#define private public
#undef private
#include "engine/endpoint_generator/endpoint_generator_test_helpers.h"

namespace hixl {

using namespace endpoint_generator_test;

namespace {
constexpr const char kUbCtpDeviceAndHostLocalCommResJson[] = R"(
  {
    "version": "1.3",
    "net_instance_id": "ub_ctp_full",
    "endpoint_list": [
      {
        "protocol": "ub_ctp",
        "comm_id": "00010002000300040005000600070008",
        "placement": "device"
      },
      {
        "protocol": "ub_ctp",
        "comm_id": "10011002100310041005100610071008",
        "placement": "host"
      }
    ]
  })";
constexpr const char kUbCtpDeviceLocalCommResJson[] = R"(
  {
    "version": "1.3",
    "net_instance_id": "ub_ctp_device",
    "endpoint_list": [
      {
        "protocol": "ub_ctp",
        "comm_id": "00010002000300040005000600070008",
        "placement": "device"
      }
    ]
  })";
constexpr const char kUbCtpHostLocalCommResJson[] = R"(
  {
    "version": "1.3",
    "net_instance_id": "ub_ctp_host",
    "endpoint_list": [
      {
        "protocol": "ub_ctp",
        "comm_id": "10011002100310041005100610071008",
        "placement": "host"
      }
    ]
  })";
}  // namespace

TEST_F(EndpointGeneratorUTest, BuildEndpointListKeepsUbmemWhenFabricMemAndIntraRoceEnabled) {
  acl_stub_->soc_name_ = "Ascend910_9391";
  acl_stub_->phy_device_id_ = 23;
  acl_stub_->super_pod_id_ = 88;
  setenv("HCCL_INTRA_ROCE_ENABLE", "1", 1);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUbmem);
  EXPECT_EQ(endpoint_list[0].comm_id, "23");
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListAcceptsBareUbCtpForDeviceAndHostUrmaResources) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kUbCtpDeviceAndHostLocalCommResJson);
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"ub_ctp"})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[1].placement, kPlacementHost);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListBareUbCtpTakesPriorityOverDeviceSelector) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kUbCtpDeviceAndHostLocalCommResJson);
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ub_ctp:device","ub_ctp"]})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_TRUE(std::any_of(endpoint_list.begin(), endpoint_list.end(),
                          [](const EndpointConfig &ep) { return ep.placement == kPlacementDevice; }));
  EXPECT_TRUE(std::any_of(endpoint_list.begin(), endpoint_list.end(),
                          [](const EndpointConfig &ep) { return ep.placement == kPlacementHost; }));
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListDeviceUbCtpKeepsOnlyDeviceResource) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kUbCtpDeviceAndHostLocalCommResJson);
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"ub_ctp:device"})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUbCtp);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListRejectsIncompleteLocalCommResForBareUbCtp) {
  const std::vector<const char *> incomplete_configs = {kUbCtpDeviceLocalCommResJson, kUbCtpHostLocalCommResJson};
  for (const char *config : incomplete_configs) {
    std::map<AscendString, AscendString> options;
    options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(config);
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"ub_ctp"})";

    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
    std::string local_comm_res;
    std::vector<EndpointConfig> endpoint_list;
    EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
              PARAM_INVALID);
  }
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListAcceptsUbCtpHostSelector) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kUbCtpDeviceAndHostLocalCommResJson);
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"ub_ctp:host"})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUbCtp);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementHost);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListAcceptsUbCtpDeviceAndHostSelectors) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kUbCtpDeviceAndHostLocalCommResJson);
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"comm_resource_config.protocol_desc":["ub_ctp:device","ub_ctp:host"]})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_TRUE(std::any_of(endpoint_list.begin(), endpoint_list.end(),
                          [](const EndpointConfig &ep) { return ep.placement == kPlacementDevice; }));
  EXPECT_TRUE(std::any_of(endpoint_list.begin(), endpoint_list.end(),
                          [](const EndpointConfig &ep) { return ep.placement == kPlacementHost; }));
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListKeepsEndpointsWhenProtocolDescIsUbmemOnly) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kHixlLocalCommResJson);
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ubmem"]})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUbmem);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFiltersRoceDeviceWhenUbmemAndRoceDevice) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = R"({"version":"1.3","net_instance_id":"hixl_sp","endpoint_list":[)"
                                         R"({"protocol":"roce","comm_id":"10.10.10.1","placement":"device"},)"
                                         R"({"protocol":"roce","comm_id":"127.0.0.1","placement":"host"}]})";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ubmem","roce:device"]})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);

  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_TRUE(std::any_of(endpoint_list.begin(), endpoint_list.end(), [](const EndpointConfig &ep) {
    return ep.protocol == kProtocolUbmem && ep.placement == kPlacementDevice;
  }));
  EXPECT_TRUE(std::any_of(endpoint_list.begin(), endpoint_list.end(), [](const EndpointConfig &ep) {
    return ep.protocol == kProtocolRoce && ep.placement == kPlacementDevice;
  }));
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListRejectsUbmemPlacementSuffix) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kHixlLocalCommResJson);
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ubmem:device"]})";

  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListRejectsBareNonUbCtpProtocolDesc) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kHixlLocalCommResJson);
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"roce"})";

  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListGeneratesUbgWhenConfiguredOnDefault) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;

  DsmiStubSetInterconType(4U);  // UB_RTP 校验需要 InterconType=4
  SetupDefaultUbgDcmiDefaults();

  std::map<AscendString, AscendString> options;
  SetUbgProtocolDescOption(options);

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);
  EXPECT_TRUE(local_comm_res.empty());
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUbRtp);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[0].comm_id.size(), 32U);
  EXPECT_EQ(endpoint_list[0].comm_id.substr(14, 2), "80");
  EXPECT_EQ(endpoint_list[0].net_instance_id, "superpod_0");
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListUsesTopoFilePathFromGlobalResourceConfig) {
  // Empty AutoGen topo_path falls back to options.TopoFilePath() (endpoint_generator.cc).
  hixl_test::InstallSysApiHooks(std::make_shared<test::KernelJsonMmpaStub>());
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 0;
  acl_stub_->device_count_ = 8;
  DcmiStubSetInitRet(0);
  DcmiStubSetMainboardId(0x21, 0);
  DcmiStubSetLogicId(0, 0);
  DcmiStubSetUrmaDeviceCnt(3, 0);
  DcmiStubSetSuperPodId(0, 0);
  DcmiStubSetEidCount(2);
  DcmiStubSetMeshDieId(1);

  const std::string topo_path = GetEngineTestDataDir() + "server_8p_noroce.json";
  const std::string grc =
      std::string(R"({"comm_resource_config.protocol_desc":["ub_ctp:device"],"topo_file_path":")") + topo_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);
  EXPECT_TRUE(local_comm_res.empty());
  EXPECT_FALSE(endpoint_list.empty());
  EXPECT_TRUE(std::any_of(endpoint_list.begin(), endpoint_list.end(), [](const EndpointConfig &ep) {
    return ep.protocol == kProtocolUbCtp && ep.placement == kPlacementDevice;
  }));
  ResetEndpointGeneratorDcmiStub();
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFiltersExplicitEndpointsToRoceWhenEnvSet) {
  setenv("HCCL_INTRA_ROCE_ENABLE", "1", 1);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"(
    {"net_instance_id":"test","version":"1.3","endpoint_list":[
      {"protocol":"ub_rtp","comm_id":"0000000000ff0a80000000000a140200","placement":"device"},
      {"protocol":"roce","comm_id":"192.168.1.1","placement":"device"}
    ]})");

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
}

}  // namespace hixl
