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
 * @file endpoint_generator_device_unittest.cc
 * @brief EndpointGenerator 设备 IP、网络实例编号与端点构造用例
 */

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <vector>

#define private public
#include "engine/endpoint_generator/endpoint_generator_v1.h"
#include "engine/engine_md.h"
#undef private
#include "engine/endpoint_generator/endpoint_generator_test_helpers.h"

namespace hixl {

using namespace endpoint_generator_test;

TEST_F(EndpointGeneratorUTest, BuildHccsEndpointSuccess) {
  EndpointGenerator::EndpointInfo endpoint{};
  EXPECT_EQ(EndpointGenerator::BuildHccsEndpoint(12, endpoint), SUCCESS);
  EXPECT_EQ(endpoint.protocol, "hccs");
  EXPECT_EQ(endpoint.comm_id, "12");
  EXPECT_EQ(endpoint.placement, "device");
}

TEST_F(EndpointGeneratorUTest, BuildNetInstanceIdForGen2Success) {
  acl_stub_->soc_name_ = "Ascend910_9391";
  acl_stub_->super_pod_id_ = 12345;

  std::string net_instance_id;
  EXPECT_EQ(EndpointGeneratorV1::BuildNetInstanceId(0, "127.0.0.1:26000", std::nullopt, net_instance_id), SUCCESS);
  EXPECT_EQ(net_instance_id, "12345");
}

TEST_F(EndpointGeneratorUTest, BuildNetInstanceIdForGen1Success) {
  acl_stub_->soc_name_ = "Ascend910B1";

  std::string net_instance_id;
  EXPECT_EQ(EndpointGeneratorV1::BuildNetInstanceId(0, "192.168.1.8:26000", std::nullopt, net_instance_id), SUCCESS);
  EXPECT_EQ(net_instance_id, "192.168.1.8");
}

TEST_F(EndpointGeneratorUTest, BuildNetInstanceIdForAllGen1SocNamesSuccess) {
  const std::vector<std::string> soc_names = {"Ascend910B1", "Ascend910B2",  "Ascend910B3",
                                              "Ascend910B4", "Ascend910B2C", "Ascend910B4-1"};
  for (const auto &soc_name : soc_names) {
    acl_stub_->soc_name_ = soc_name;
    std::string net_instance_id;
    EXPECT_EQ(EndpointGeneratorV1::BuildNetInstanceId(0, "0.0.0.0:26000", std::nullopt, net_instance_id), SUCCESS);
    EXPECT_EQ(net_instance_id, "0.0.0.0");
  }
}

TEST_F(EndpointGeneratorUTest, BuildNetInstanceIdForOtherSocFailed) {
  acl_stub_->soc_name_ = "OtherSoc";

  std::string net_instance_id;
  EXPECT_EQ(EndpointGeneratorV1::BuildNetInstanceId(0, "127.0.0.1:26000", std::nullopt, net_instance_id),
            PARAM_INVALID);
}

// A named engine carries no address. On Gen1 its net instance id is the IP of its listen address, which is the
// local host IP when connect_config.listen_info is not configured, so a name such as a uuid no longer blocks the
// endpoint auto generation.
TEST_F(EndpointGeneratorUTest, BuildNetInstanceIdForGen1NamedEngineUsesLocalHostIp) {
  acl_stub_->soc_name_ = "Ascend910B1";
  std::string local_ip;
  ASSERT_EQ(EngineMd::GetLocalHostIp(local_ip), SUCCESS);

  std::string net_instance_id;
  EXPECT_EQ(
      EndpointGeneratorV1::BuildNetInstanceId(0, "d3b07384-d9a0-4c2b-8b46-3a9f5c1e2b7a", std::nullopt, net_instance_id),
      SUCCESS);
  EXPECT_EQ(net_instance_id, local_ip);
}

// A named engine configured with connect_config.listen_info listens on that address, so its net instance id is the
// IP of listen_info even when it differs from the local host IP; peers of the same instance stay same-instance.
TEST_F(EndpointGeneratorUTest, BuildNetInstanceIdForGen1NamedEngineUsesListenInfoIp) {
  acl_stub_->soc_name_ = "Ascend910B1";

  std::string net_instance_id;
  EXPECT_EQ(EndpointGeneratorV1::BuildNetInstanceId(0, "d3b07384-d9a0-4c2b-8b46-3a9f5c1e2b7a", "192.0.2.10:26000",
                                                    net_instance_id),
            SUCCESS);
  EXPECT_EQ(net_instance_id, "192.0.2.10");
}

TEST_F(EndpointGeneratorUTest, BuildNetInstanceIdForGen1NamedEngineUsesListenInfoIpv6) {
  acl_stub_->soc_name_ = "Ascend910B1";

  std::string net_instance_id;
  EXPECT_EQ(EndpointGeneratorV1::BuildNetInstanceId(0, "d3b07384-d9a0-4c2b-8b46-3a9f5c1e2b7a", "[2001:db8::1]:26000",
                                                    net_instance_id),
            SUCCESS);
  EXPECT_EQ(net_instance_id, "2001:db8::1");
}

// connect_config.listen_info is only valid for a named engine: an ip:port engine keeps the IP of its name.
TEST_F(EndpointGeneratorUTest, BuildNetInstanceIdForGen1AddressEngineIgnoresListenInfo) {
  acl_stub_->soc_name_ = "Ascend910B1";

  std::string net_instance_id;
  EXPECT_EQ(EndpointGeneratorV1::BuildNetInstanceId(0, "192.168.1.8:26000", "192.0.2.10:26000", net_instance_id),
            SUCCESS);
  EXPECT_EQ(net_instance_id, "192.168.1.8");
}

// An unusable listen_info is reported instead of falling back to another IP: the instance id must be the IP
// listened on.
TEST_F(EndpointGeneratorUTest, BuildNetInstanceIdForGen1NamedEngineRejectsInvalidListenInfo) {
  acl_stub_->soc_name_ = "Ascend910B1";

  std::string net_instance_id;
  EXPECT_EQ(EndpointGeneratorV1::BuildNetInstanceId(0, "d3b07384-d9a0-4c2b-8b46-3a9f5c1e2b7a", "not-an-ip:26000",
                                                    net_instance_id),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, GetDeviceIpFromHccnConfSuccess) {
  const std::string file_path = test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX",
                                                                "address_3=192.168.100.8\n"
                                                                "address_4=192.168.100.9\n");

  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  std::string device_ip;
  EXPECT_EQ(EndpointGenerator::GetDeviceIp(3, device_ip), SUCCESS);
  EXPECT_EQ(device_ip, "192.168.100.8");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, GetDeviceIpFromHccnConfInvalidFormatFailed) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=192.168.100.8=extra\n");

  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  std::string device_ip;
  EXPECT_EQ(EndpointGenerator::GetDeviceIp(3, device_ip), FAILED);

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, GetDeviceIpFromHccnConfInvalidIpFailed) {
  const std::string file_path = test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=not_an_ip\n");

  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  std::string device_ip;
  EXPECT_EQ(EndpointGenerator::GetDeviceIp(3, device_ip), PARAM_INVALID);

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildRoceEndpointSuccess) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "address_3=10.10.10.3\n");

  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  EndpointGenerator::EndpointInfo endpoint{};
  EXPECT_EQ(EndpointGenerator::BuildRoceEndpoint(3, false, endpoint), SUCCESS);
  EXPECT_EQ(endpoint.protocol, "roce");
  EXPECT_EQ(endpoint.comm_id, "10.10.10.3");
  EXPECT_EQ(endpoint.placement, "device");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildRoceEndpointWithIpv6Success) {
  const std::string file_path =
      test::CreateTempFileWithContent("/tmp/loc_comm_res_ut_XXXXXX", "IPv6address_3=121::101\n");

  mmpa_stub_->real_path_ok_ = true;
  mmpa_stub_->access_ok_ = true;
  mmpa_stub_->fake_real_path_ = file_path;

  EndpointGenerator::EndpointInfo endpoint{};
  EXPECT_EQ(EndpointGenerator::BuildRoceEndpoint(3, false, endpoint), SUCCESS);
  EXPECT_EQ(endpoint.protocol, "roce");
  EXPECT_EQ(endpoint.comm_id, "121::101");
  EXPECT_EQ(endpoint.placement, "device");

  (void)remove(file_path.c_str());
}

TEST_F(EndpointGeneratorUTest, BuildRoceEndpointEmptyIpYieldsEmptyEndpoint) {
  mmpa_stub_->real_path_ok_ = false;
  mmpa_stub_->access_ok_ = false;
  mkdir(kEmptyPathDir, 0755);
  test::ScopedPathGuard path_guard(kEmptyPathDir);

  EndpointGenerator::EndpointInfo endpoint{};
  EXPECT_EQ(EndpointGenerator::BuildRoceEndpoint(3, false, endpoint), SUCCESS);
  EXPECT_TRUE(endpoint.comm_id.empty());
}

TEST_F(EndpointGeneratorUTest, GetDeviceIpFromHccnToolSuccess) {
  mmpa_stub_->real_path_ok_ = false;
  mmpa_stub_->access_ok_ = false;

  const std::string tool_path = CreateExecutableScript("hccn_tool",
                                                       "#!/bin/sh\n"
                                                       "if [ \"$3\" = \"-link\" ]; then\n"
                                                       "  echo \"link status: UP\"\n"
                                                       "else\n"
                                                       "  echo \"ipaddr:172.16.1.20\"\n"
                                                       "fi\n");

  setenv("PATH", "/tmp", 1);

  std::string device_ip;
  EXPECT_EQ(EndpointGenerator::GetDeviceIp(3, device_ip), SUCCESS);
  EXPECT_EQ(device_ip, "172.16.1.20");

  (void)remove(tool_path.c_str());
}

TEST_F(EndpointGeneratorUTest, GetDeviceIpFromHccnToolInvalidIpFailed) {
  mmpa_stub_->real_path_ok_ = false;
  mmpa_stub_->access_ok_ = false;

  const std::string tool_path = CreateExecutableScript("hccn_tool",
                                                       "#!/bin/sh\n"
                                                       "echo \"ipaddr:not_an_ip\"\n");

  setenv("PATH", "/tmp", 1);

  std::string device_ip;
  EXPECT_EQ(EndpointGenerator::GetDeviceIp(3, device_ip), PARAM_INVALID);

  (void)remove(tool_path.c_str());
}

TEST_F(EndpointGeneratorUTest, GetDeviceIpFromHccnToolEmptyIpYieldsEmpty) {
  mmpa_stub_->real_path_ok_ = false;
  mmpa_stub_->access_ok_ = false;

  const std::string tool_path = CreateExecutableScript("hccn_tool",
                                                       "#!/bin/sh\n"
                                                       "echo \"no_ip_here\"\n");

  setenv("PATH", "/tmp", 1);

  std::string device_ip;
  EXPECT_EQ(EndpointGenerator::GetDeviceIp(3, device_ip), SUCCESS);
  EXPECT_TRUE(device_ip.empty());

  (void)remove(tool_path.c_str());
}

}  // namespace hixl
