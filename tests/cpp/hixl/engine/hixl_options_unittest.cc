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
 * @file hixl_options_unittest.cc
 * @brief HixlOptions 基础选项与环境变量解析用例
 */

#include <map>
#include <string>
#include "engine/hixl_options_test_helpers.h"

namespace hixl {

using namespace hixl_options_test;

TEST_F(HixlOptionsUTest, ParseEmptyOptions) {
  std::map<AscendString, AscendString> options;
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_FALSE(result.RdmaTrafficClass().has_value());
  EXPECT_FALSE(result.RdmaServiceLevel().has_value());
  EXPECT_FALSE(result.LocalCommRes().has_value());
  EXPECT_FALSE(result.EnableUbMem().has_value());
  EXPECT_FALSE(result.AutoConnect().has_value());
  EXPECT_FALSE(result.GlobalResourceCfg().has_value());
}

TEST_F(HixlOptionsUTest, RoceHixlBackendDefaultsOffAndRoundTripsToClientAndServer) {
  EXPECT_FALSE(GlobalConfig{}.RoceHixlBackend());
  EXPECT_FALSE(GlobalResourceConfig{}.comm_resource_config.roce_hixl_backend);
  for (bool enabled : {false, true}) {
    const std::string json = std::string(R"({"roce_config.hixl_backend":)") + (enabled ? "true}" : "false}");
    std::map<AscendString, AscendString> options;
    options[OPTION_GLOBAL_RESOURCE_CONFIG] = json.c_str();
    HixlOptions result;
    ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS);
    ASSERT_TRUE(result.GlobalResourceCfg().has_value());
    const auto config = *result.GlobalResourceCfg();
    EXPECT_EQ(config.comm_resource_config.roce_hixl_backend, enabled);
    GlobalConfig server, client;
    ASSERT_EQ(GlobalConfig::Parse(SerializeGlobalResourceConfigForServer(config).c_str(), server,
                                  GlobalConfig::ParseTarget::kServer),
              SUCCESS);
    ASSERT_EQ(GlobalConfig::Parse(SerializeGlobalResourceConfigForClient(config, {}, {}).c_str(), client,
                                  GlobalConfig::ParseTarget::kClient),
              SUCCESS);
    EXPECT_EQ(server.RoceHixlBackend(), enabled);
    EXPECT_EQ(client.RoceHixlBackend(), enabled);
  }
}

TEST_F(HixlOptionsUTest, RoceHixlBackendRejectsNonBooleanValues) {
  for (const char *value : {R"("true")", "1", "null"}) {
    const std::string json = std::string(R"({"roce_config.hixl_backend":)") + value + "}";
    std::map<AscendString, AscendString> options;
    options[OPTION_GLOBAL_RESOURCE_CONFIG] = json.c_str();
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
    GlobalConfig config;
    EXPECT_EQ(GlobalConfig::Parse(json.c_str(), config), PARAM_INVALID);
  }
}

TEST_F(HixlOptionsUTest, ParseRdmaTrafficClassHixlPrefix) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "132";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.RdmaTrafficClass().has_value());
  EXPECT_EQ(*result.RdmaTrafficClass(), 132);
}

TEST_F(HixlOptionsUTest, ParseRdmaTrafficClassAdxlPrefix) {
  std::map<AscendString, AscendString> options;
  options[adxl::OPTION_RDMA_TRAFFIC_CLASS] = "128";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.RdmaTrafficClass().has_value());
  EXPECT_EQ(*result.RdmaTrafficClass(), 128);
}

TEST_F(HixlOptionsUTest, ParseRdmaTrafficClassHixlPrefixTakesPrecedence) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "132";
  options[adxl::OPTION_RDMA_TRAFFIC_CLASS] = "128";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.RdmaTrafficClass().has_value());
  EXPECT_EQ(*result.RdmaTrafficClass(), 132);
}

TEST_F(HixlOptionsUTest, ParseRdmaTrafficClassFromEnv) {
  setenv("HCCL_RDMA_TC", "136", 1);
  std::map<AscendString, AscendString> options;
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.RdmaTrafficClass().has_value());
  EXPECT_EQ(*result.RdmaTrafficClass(), 136);
}

TEST_F(HixlOptionsUTest, ParseRdmaTrafficClassOptionOverridesEnv) {
  setenv("HCCL_RDMA_TC", "136", 1);
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "132";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.RdmaTrafficClass().has_value());
  EXPECT_EQ(*result.RdmaTrafficClass(), 132);
}

TEST_F(HixlOptionsUTest, ParseRdmaTrafficClassInvalidValue) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "256";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseRdmaTrafficClassNotMultipleOf4) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "130";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseRdmaServiceLevelHixlPrefix) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_SERVICE_LEVEL] = "4";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.RdmaServiceLevel().has_value());
  EXPECT_EQ(*result.RdmaServiceLevel(), 4);
}

TEST_F(HixlOptionsUTest, ParseRdmaServiceLevelFromEnv) {
  setenv("HCCL_RDMA_SL", "7", 1);
  std::map<AscendString, AscendString> options;
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.RdmaServiceLevel().has_value());
  EXPECT_EQ(*result.RdmaServiceLevel(), 7);
}

TEST_F(HixlOptionsUTest, ParseRdmaServiceLevelInvalidValue) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_SERVICE_LEVEL] = "8";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseLocalCommResHixlPrefix) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = R"({"version":"1.3"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.LocalCommRes().has_value());
  EXPECT_EQ(*result.LocalCommRes(), R"({"version":"1.3"})");
}

TEST_F(HixlOptionsUTest, ParseLocalCommResAdxlPrefix) {
  std::map<AscendString, AscendString> options;
  options[adxl::OPTION_LOCAL_COMM_RES] = R"({"version":"1.2"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.LocalCommRes().has_value());
  EXPECT_EQ(*result.LocalCommRes(), R"({"version":"1.2"})");
}

TEST_F(HixlOptionsUTest, ParseBufferPool) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_BUFFER_POOL] = "0:0";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
}

TEST_F(HixlOptionsUTest, ParseBufferPoolNonZero) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_BUFFER_POOL] = "4:8";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
}

TEST_F(HixlOptionsUTest, ParseEnableUbMemTrue) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.EnableUbMem().has_value());
  EXPECT_TRUE(*result.EnableUbMem());
  EXPECT_TRUE(result.HasProtocolDesc("ubmem"));
}

TEST_F(HixlOptionsUTest, ParseEnableUbMemFalse) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "0";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.EnableUbMem().has_value());
  EXPECT_FALSE(*result.EnableUbMem());
}

TEST_F(HixlOptionsUTest, ParseEnableUbMemInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "2";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseAutoConnectTrue) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_AUTO_CONNECT] = "1";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.AutoConnect().has_value());
  EXPECT_TRUE(*result.AutoConnect());
}

TEST_F(HixlOptionsUTest, ParseAutoConnectFalse) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_AUTO_CONNECT] = "0";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.AutoConnect().has_value());
  EXPECT_FALSE(*result.AutoConnect());
}

TEST_F(HixlOptionsUTest, ParseAutoConnectEmpty) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_AUTO_CONNECT] = "";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

}  // namespace hixl
