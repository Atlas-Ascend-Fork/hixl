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

#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <cstddef>
#include <utility>

#include "adxl/adxl_types.h"
#include "ascendcl_stub.h"
#include "common/hixl_utils.h"
#include "common/optional_aclrt_context.h"
#include "common/soc_type.h"
#include "engine/endpoint_test_utils.h"
#include "test_mmpa_utils.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "depends/mmpa/src/mmpa_stub.h"
#include "depends/dcmi/src/dcmi_stub.h"
#include "depends/dsmi/src/dsmi_stub.h"
#include "depends/ibverbs/src/ibverbs_stub.h"

#define private public
#include "engine/endpoint_generator/endpoint_generator.h"
#include "engine/endpoint_generator/endpoint_generator_v1.h"
#include "engine/endpoint_generator/endpoint_generator_v2.h"
#undef private
#include "engine/session/connect_pool_executor.h"
#include "engine/hixl_options.h"
#include "engine/routing/endpoint_matcher.h"
#include "nlohmann/json.hpp"
#include "engine/endpoint_generator/endpoint_generator_test_helpers.h"

namespace hixl {

using namespace endpoint_generator_test;

namespace {
constexpr const char kAdxlLocalCommResJson[] = R"({"version":"1.3","net_instance_id":"adxl_sp","endpoint_list":[)"
                                               R"({"protocol":"roce","comm_id":"127.0.0.2","placement":"host"}]})";
void SetUboeProtocolDescOption(std::map<AscendString, AscendString> &options) {
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"(
    {
      "comm_resource_config.protocol_desc": ["uboe:device"]
    }
  )";
}
void ExpectSingleUboeEndpoint(const std::vector<EndpointConfig> &endpoint_list, const std::string &uboe_comm_id) {
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolUboe);
  EXPECT_EQ(endpoint_list[0].comm_id, uboe_comm_id);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[0].net_instance_id, "superpod_8");
  EXPECT_EQ(endpoint_list[0].device_info.phy_device_id, 3);
  EXPECT_EQ(endpoint_list[0].device_info.super_device_id, -1);
  EXPECT_EQ(endpoint_list[0].device_info.super_pod_id, -1);
}
std::string SetGen1AutoGenEnv(const std::shared_ptr<MockLocCommResAclRuntimeStub> &acl_stub,
                              const std::shared_ptr<MockLocCommResMmpaStub> &mmpa_stub) {
  acl_stub->soc_name_ = "Ascend910B4-1";
  acl_stub->device_id_ = 0;
  acl_stub->phy_device_id_ = 3;
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub->real_path_ok_ = true;
  mmpa_stub->access_ok_ = true;
  mmpa_stub->fake_real_path_ = file_path;
  return file_path;
}
std::pair<std::string, std::string> SetUboeRoceMixedEnv(const std::string &uboe_ip) {
  const std::string script = "#!/bin/sh\nif [ \"$3\" = \"-link\" ]; then\n  echo \"link status: UP\"\nelse\n";
  const std::string script_path =
      CreateExecutableScript("hccn_tool", script + "  echo \"ipaddr:" + uboe_ip + "\"\nfi\n");
  setenv("PATH", "/tmp", 1);
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  auto uboe_mmpa_stub = std::make_shared<UboeMmpaStub>();
  uboe_mmpa_stub->real_path_ok_ = true;
  uboe_mmpa_stub->access_ok_ = true;
  uboe_mmpa_stub->fake_real_path_ = file_path;
  hixl_test::InstallSysApiHooks(uboe_mmpa_stub);
  return {file_path, script_path};
}
}  // namespace

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsParsesManualJsonAndFillsDeviceInfo) {
  acl_stub_->soc_name_ = "Ascend910_9391";
  acl_stub_->device_id_ = 1;
  acl_stub_->phy_device_id_ = 23;
  acl_stub_->super_device_id_ = 45;
  acl_stub_->super_pod_id_ = 67;

  const std::string local_comm_res = R"(
  {
    "net_instance_id": "sp_v3",
    "endpoint_list": [
      {
        "protocol": "roce",
        "comm_id": "127.0.0.1",
        "placement": "host"
      },
      {
        "protocol": "hccs",
        "comm_id": "7",
        "placement": "device"
      }
    ],
    "version": "1.3"
  })";

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(local_comm_res.c_str());
  std::string parsed_local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  {
    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
    EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", parsed_local_comm_res, endpoint_list),
              SUCCESS);
  }
  EXPECT_EQ(parsed_local_comm_res, local_comm_res);
  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementHost);
  EXPECT_EQ(endpoint_list[0].device_info.phy_device_id, -1);
  EXPECT_EQ(endpoint_list[1].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[1].net_instance_id, "sp_v3");
  EXPECT_EQ(endpoint_list[1].device_info.phy_device_id, 23);
  EXPECT_EQ(endpoint_list[1].device_info.super_device_id, 45);
  EXPECT_EQ(endpoint_list[1].device_info.super_pod_id, 67);
  EXPECT_EQ(endpoint_list[1].device_info.server_id, 8);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAcceptsHostOnlyWithoutDeviceRuntime) {
  acl_stub_->device_count_ = 0;
  acl_stub_->device_count_failed_ = true;

  std::string local_comm_res = BuildSingleEndpointLocalCommRes("host_only", kProtocolRoce, "127.0.0.1", kPlacementHost);
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(BuildEndpointListFromLocalCommRes(local_comm_res, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementHost);
  EXPECT_EQ(acl_stub_->get_device_count_calls_, 0);
  EXPECT_EQ(acl_stub_->get_soc_name_calls_, 0);
  EXPECT_EQ(acl_stub_->get_device_calls_, 0);
  EXPECT_EQ(acl_stub_->get_phy_dev_calls_, 0);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsFiltersDeviceEndpointBeforeDeviceInfoFill) {
  acl_stub_->phy_dev_failed_ = true;
  const std::string local_comm_res = R"(
  {
    "version": "1.3",
    "net_instance_id": "host_after_filter",
    "endpoint_list": [
      {
        "protocol": "roce",
        "comm_id": "127.0.0.1",
        "placement": "host"
      },
      {
        "protocol": "hccs",
        "comm_id": "0",
        "placement": "device"
      }
    ]
  })";

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(local_comm_res.c_str());
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"roce:host"})";

  std::string parsed_local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", parsed_local_comm_res, endpoint_list),
            SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementHost);
  EXPECT_EQ(acl_stub_->get_soc_name_calls_, 0);
  EXPECT_EQ(acl_stub_->get_device_calls_, 0);
  EXPECT_EQ(acl_stub_->get_phy_dev_calls_, 0);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsDeviceEndpointWhenNoDeviceExists) {
  acl_stub_->device_count_ = 0;

  std::string local_comm_res =
      BuildSingleEndpointLocalCommRes("device_without_npu", kProtocolHccs, "0", kPlacementDevice);
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(BuildEndpointListFromLocalCommRes(local_comm_res, endpoint_list), PARAM_INVALID);
  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_soc_name_calls_, 0);
  EXPECT_EQ(acl_stub_->get_device_calls_, 0);
  EXPECT_EQ(acl_stub_->get_phy_dev_calls_, 0);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsDeviceEndpointWhenPhyIdQueryFails) {
  acl_stub_->phy_dev_failed_ = true;

  std::string local_comm_res = BuildSingleEndpointLocalCommRes("device_only", kProtocolHccs, "0", kPlacementDevice);
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_NE(BuildEndpointListFromLocalCommRes(local_comm_res, endpoint_list), SUCCESS);
  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_soc_name_calls_, 1);
  EXPECT_EQ(acl_stub_->get_device_calls_, 1);
  EXPECT_EQ(acl_stub_->get_phy_dev_calls_, 1);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsMissingLocalCommResWithoutDevice) {
  std::map<AscendString, AscendString> options;
  ExpectAutoGenerateRejectedWithoutDevice(options);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsVersionOnlyLocalCommResWithoutDevice) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");
  ExpectAutoGenerateRejectedWithoutDevice(options);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsAutoGenerateWhenPhyIdQueryFails) {
  acl_stub_->phy_dev_failed_ = true;

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_NE(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_soc_name_calls_, 1);
  EXPECT_EQ(acl_stub_->get_device_calls_, 1);
  EXPECT_EQ(acl_stub_->get_phy_dev_calls_, 1);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAutoGeneratesForGen1) {
  const std::string file_path = SetGen1AutoGenEnv(acl_stub_, mmpa_stub_);
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "192.168.1.8:26000", local_comm_res, endpoint_list);
  EXPECT_EQ(local_comm_res, R"({"version":"1.3"})");
  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[0].comm_id, "10.10.10.3");
  EXPECT_EQ(endpoint_list[0].net_instance_id, "192.168.1.8");
  EXPECT_EQ(endpoint_list[0].device_info.phy_device_id, 3);
  EXPECT_EQ(endpoint_list[0].device_info.super_device_id, -1);
  EXPECT_EQ(endpoint_list[0].device_info.super_pod_id, -1);
  EXPECT_EQ(endpoint_list[1].protocol, kProtocolHccs);
  EXPECT_EQ(endpoint_list[1].comm_id, "3");

  (void)remove(file_path.c_str());
}

// connect_config.listen_info reaches the auto generation: a named engine configured with it is identified by the
// IP of listen_info.
TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAutoGeneratesForGen1NamedEngineUsesListenInfoIp) {
  const std::string file_path = SetGen1AutoGenEnv(acl_stub_, mmpa_stub_);
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({})");
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(R"({"connect_config.listen_info":"192.0.2.10:26000"})");
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "d3b07384-d9a0-4c2b-8b46-3a9f5c1e2b7a", local_comm_res, endpoint_list);
  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].net_instance_id, "192.0.2.10");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAutoGeneratesForGen1WithoutVersion) {
  acl_stub_->soc_name_ = "Ascend910B4-1";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;

  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({})");
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  {
    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
    EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "192.168.1.8:26000", local_comm_res, endpoint_list),
              SUCCESS);
  }
  EXPECT_EQ(local_comm_res, R"({})");
  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[0].comm_id, "10.10.10.3");
  EXPECT_EQ(endpoint_list[0].net_instance_id, "192.168.1.8");
  EXPECT_EQ(endpoint_list[1].protocol, kProtocolHccs);
  EXPECT_EQ(endpoint_list[1].comm_id, "3");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAutoGeneratesForGen1WithoutVersionAndWithNetInstanceId) {
  acl_stub_->soc_name_ = "Ascend910B4-1";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;

  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"net_instance_id":"manual_input"})");
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  {
    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
    EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "192.168.1.8:26000", local_comm_res, endpoint_list),
              SUCCESS);
  }
  EXPECT_EQ(local_comm_res, R"({"net_instance_id":"manual_input"})");
  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[0].comm_id, "10.10.10.3");
  EXPECT_EQ(endpoint_list[0].net_instance_id, "192.168.1.8");
  EXPECT_EQ(endpoint_list[1].protocol, kProtocolHccs);
  EXPECT_EQ(endpoint_list[1].comm_id, "3");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAutoGeneratesForGen1RegardlessOfVersionValue) {
  acl_stub_->soc_name_ = "Ascend910B4-1";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;

  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"legacy"})");
  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  {
    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
    EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "192.168.1.8:26000", local_comm_res, endpoint_list),
              SUCCESS);
  }
  EXPECT_EQ(local_comm_res, R"({"version":"legacy"})");
  ASSERT_EQ(endpoint_list.size(), 2U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[0].comm_id, "10.10.10.3");
  EXPECT_EQ(endpoint_list[0].net_instance_id, "192.168.1.8");
  EXPECT_EQ(endpoint_list[1].protocol, kProtocolHccs);
  EXPECT_EQ(endpoint_list[1].comm_id, "3");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsFiltersManualLocalCommResByProtocolDesc) {
  const std::string local_comm_res = R"(
  {
    "version": "1.3",
    "net_instance_id": "manual_filter",
    "endpoint_list": [
      {
        "protocol": "roce",
        "comm_id": "127.0.0.1",
        "placement": "device"
      },
      {
        "protocol": "hccs",
        "comm_id": "7",
        "placement": "device"
      }
    ]
  })";

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(local_comm_res.c_str());
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"roce:device"})";

  std::string parsed_local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", parsed_local_comm_res, endpoint_list);
  EXPECT_EQ(parsed_local_comm_res, local_comm_res);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsManualLocalCommResFilteredEmpty) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kHixlLocalCommResJson);
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"hccs:device"})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAutoGeneratesOnlyHccsByProtocolDesc) {
  const std::string file_path = SetGen1AutoGenEnv(acl_stub_, mmpa_stub_);
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"hccs:device"})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "192.168.1.8:26000", local_comm_res, endpoint_list);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolHccs);
  EXPECT_EQ(endpoint_list[0].placement, kPlacementDevice);
  EXPECT_EQ(endpoint_list[0].comm_id, "3");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsRoceProtocolDescWhenRoceIpMissing) {
  acl_stub_->soc_name_ = "Ascend910B4-1";
  acl_stub_->phy_device_id_ = 3;
  mmpa_stub_->real_path_ok_ = false;
  mmpa_stub_->access_ok_ = false;
  mkdir(kEmptyPathDir, 0755);
  test::ScopedPathGuard path_guard(kEmptyPathDir);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"roce:device"})";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "192.168.1.8:26000", local_comm_res, endpoint_list), FAILED);
  EXPECT_TRUE(endpoint_list.empty());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAutoGeneratesBothAndSkipsRoceWhenIpMissing) {
  acl_stub_->soc_name_ = "Ascend910B4-1";
  acl_stub_->phy_device_id_ = 3;
  mmpa_stub_->real_path_ok_ = false;
  mmpa_stub_->access_ok_ = false;
  mkdir(kEmptyPathDir, 0755);
  test::ScopedPathGuard path_guard(kEmptyPathDir);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "192.168.1.8:26000", local_comm_res, endpoint_list);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolHccs);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsUboeProtocolDescOnGen1) {
  const std::string file_path = SetGen1AutoGenEnv(acl_stub_, mmpa_stub_);
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(R"({"version":"1.3"})");
  SetUboeProtocolDescOption(options);

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "192.168.1.8:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsPrefersHixlOptionOverAdxl) {
  const std::string hixl_local_comm_res = kHixlLocalCommResJson;
  const std::string adxl_local_comm_res = kAdxlLocalCommResJson;

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(hixl_local_comm_res.c_str());
  options[adxl::OPTION_LOCAL_COMM_RES] = AscendString(adxl_local_comm_res.c_str());

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  {
    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
    EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  }
  EXPECT_EQ(local_comm_res, hixl_local_comm_res);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].net_instance_id, "hixl_sp");
  EXPECT_EQ(endpoint_list[0].comm_id, "127.0.0.1");
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsEmptyLocalCommResFallsBackToAutoGen) {
  // With no reachable roce ip, auto generation skips roce and keeps hccs instead of failing.
  mkdir(kEmptyPathDir, 0755);
  test::ScopedPathGuard path_guard(kEmptyPathDir);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString("");

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  {
    HixlOptions parsed;
    HixlOptions::Parse(options, parsed);
    EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list), SUCCESS);
  }
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolHccs);
  EXPECT_EQ(endpoint_list[0].comm_id, "3");
  EXPECT_EQ(endpoint_list[0].device_info.server_id, 8);
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsUboeProtocolDescOnGen2) {
  acl_stub_->soc_name_ = "Ascend910_9391";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  acl_stub_->super_pod_id_ = 88;
  auto uboe_mmpa_stub = std::make_shared<UboeMmpaStub>();
  uboe_mmpa_stub->real_path_ok_ = true;
  uboe_mmpa_stub->access_ok_ = true;
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  uboe_mmpa_stub->fake_real_path_ = file_path;
  hixl_test::InstallSysApiHooks(uboe_mmpa_stub);

  std::map<AscendString, AscendString> options;
  SetUboeProtocolDescOption(options);

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsGeneratesUboeWhenConfiguredOnDefault) {
  acl_stub_->soc_name_ = "Ascend950A";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  hixl_test::InstallSysApiHooks(std::make_shared<UboeMmpaStub>());
  DsmiStubSetInterconType(2U);  // UBoE 校验需要 InterconType=2
  DcmiStubSetSuperPodId(8, 0);  // DCMI super_pod_id for net_instance_id
  const std::string script_path = CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"ipaddr:192.168.100.205\"\n");
  setenv("PATH", "/tmp", 1);

  std::map<AscendString, AscendString> options;
  SetUboeProtocolDescOption(options);

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);
  EXPECT_TRUE(local_comm_res.empty());
  ExpectSingleUboeEndpoint(endpoint_list, "192.168.100.205");

  (void)remove(script_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsManualLocalCommResWhenUboeOnly) {
  hixl_test::InstallSysApiHooks(std::make_shared<UboeMmpaStub>());
  const std::string script_path = CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"ipaddr:192.168.100.203\"\n");
  setenv("PATH", "/tmp", 1);

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(kHixlLocalCommResJson);
  SetUboeProtocolDescOption(options);

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);

  (void)remove(script_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsRejectsUboeOnGen1WhenLocalCommResEndpointListIsEmpty) {
  hixl_test::InstallSysApiHooks(std::make_shared<UboeMmpaStub>());
  acl_stub_->soc_name_ = "Ascend910B4-1";
  acl_stub_->device_id_ = 0;
  acl_stub_->phy_device_id_ = 3;
  const std::string script_path = CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"ipaddr:192.168.100.204\"\n");
  setenv("PATH", "/tmp", 1);
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");
  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = R"(
    {
      "version": "1.3",
      "net_instance_id": "empty_list_case",
      "endpoint_list": []
    }
  )";
  SetUboeProtocolDescOption(options);

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);

  (void)remove(file_path.c_str());
  (void)remove(script_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAcceptsMixedProtocolDesc) {
  const std::vector<std::string> protocol_desc_configs = {
      R"(["uboe:device", "roce:device"])",
      R"(["roce:device", "uboe:device"])",
  };

  for (size_t i = 0; i < protocol_desc_configs.size(); ++i) {
    const auto [file_path, script_path] = SetUboeRoceMixedEnv("192.168.100.201");
    std::map<AscendString, AscendString> options;
    const std::string global_resource_config =
        R"({"comm_resource_config.protocol_desc":)" + protocol_desc_configs[i] + "}";
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = global_resource_config.c_str();

    std::string local_comm_res;
    std::vector<EndpointConfig> endpoint_list;
    CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);
    ASSERT_EQ(endpoint_list.size(), 1U);
    EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);

    (void)remove(file_path.c_str());
    (void)remove(script_path.c_str());
  }
}

TEST_F(EndpointGeneratorUTest, BuildEndpointListFromOptionsAcceptsProtocolDescObjectWithStringValue) {
  const auto [file_path, script_path] = SetUboeRoceMixedEnv("192.168.100.203");
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"(
    {
      "comm_resource_config.protocol_desc": "roce:device"
    }
  )";

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  CallBuildEndpointList(options, "127.0.0.1:26000", local_comm_res, endpoint_list);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].protocol, kProtocolRoce);

  (void)remove(file_path.c_str());
  (void)remove(script_path.c_str());
}

}  // namespace hixl
