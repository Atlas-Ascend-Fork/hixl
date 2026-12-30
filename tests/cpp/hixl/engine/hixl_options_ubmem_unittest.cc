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
 * @file hixl_options_ubmem_unittest.cc
 * @brief HixlOptions UB 内存、max_inflight_desc 与协议描述映射用例
 */

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include "engine/hixl_options_test_helpers.h"

namespace hixl {

using namespace hixl_options_test;

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigUbMemory) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"fabric_memory":{"max_capacity":"10","start_address":"50","task_stream_num":"4","enable_aicpu_unfold":false}})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  auto grc = *result.GlobalResourceCfg();
  ASSERT_TRUE(grc.fabric_memory.max_capacity.has_value());
  EXPECT_EQ(*grc.fabric_memory.max_capacity, 10U);
  ASSERT_TRUE(grc.fabric_memory.start_address.has_value());
  EXPECT_EQ(*grc.fabric_memory.start_address, 50U);
  ASSERT_TRUE(grc.fabric_memory.task_stream_num.has_value());
  EXPECT_EQ(*grc.fabric_memory.task_stream_num, 4U);
  ASSERT_TRUE(grc.fabric_memory.enable_aicpu_unfold.has_value());
  EXPECT_FALSE(*grc.fabric_memory.enable_aicpu_unfold);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigTransferCountDefault) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({})";
  HixlOptions result;
  ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(result.GlobalResourceCfg()->transfer_config.max_transfer_count_per_batch, kDefaultMaxTransferCountPerBatch);
  EXPECT_FALSE(result.GlobalResourceCfg()->transfer_config.max_transfer_count_per_batch_configured);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigTransferCountBoundaries) {
  for (const char *value : {"1", "\"1024\"", "32766"}) {
    std::map<AscendString, AscendString> options;
    const std::string config = std::string(R"({"transfer_config.max_transfer_count_per_batch":)") + value + "}";
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = config.c_str();
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS) << value;
    EXPECT_TRUE(result.GlobalResourceCfg()->transfer_config.max_transfer_count_per_batch_configured) << value;
  }
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigTransferCountRejectsInvalidValues) {
  for (const char *value : {"0", "-1", "32767", "1.5", "true", "null", "[]", "{}", "\"invalid\""}) {
    std::map<AscendString, AscendString> options;
    const std::string config = std::string(R"({"transfer_config.max_transfer_count_per_batch":)") + value + "}";
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = config.c_str();
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID) << value;
  }
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxInflightDescDefaultUnset) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({})";
  HixlOptions result;
  ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_FALSE(result.GlobalResourceCfg()->transfer_config.max_inflight_desc.has_value());
}

// The limit is -1 or a multiple of 128 within [128, kMaxInflightDesc]; a quoted decimal string is accepted too.
TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxInflightDescAcceptsValidValues) {
  const std::pair<const char *, int32_t> cases[] = {{"-1", kMaxInflightDescDisabled},
                                                    {"\"819200\"", 819200},
                                                    {"128", kInflightDescPerSlot},
                                                    {"42000000", kMaxInflightDesc}};
  for (const auto &value : cases) {
    std::map<AscendString, AscendString> options;
    const std::string config = std::string(R"({"transfer_config.max_inflight_desc":)") + value.first + "}";
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = config.c_str();
    HixlOptions result;
    ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS) << value.first;
    ASSERT_TRUE(result.GlobalResourceCfg()->transfer_config.max_inflight_desc.has_value()) << value.first;
    EXPECT_EQ(*result.GlobalResourceCfg()->transfer_config.max_inflight_desc, value.second) << value.first;
  }
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxInflightDescRejectsInvalidValues) {
  // Zero, a negative value other than -1, a value above the limit, and values that are not multiples of 128.
  for (const char *value :
       {"0", "-2", "42000001", "42000128", "100", "129", "819201", "1.5", "true", "null", "[]", "{}", "\"invalid\""}) {
    std::map<AscendString, AscendString> options;
    const std::string config = std::string(R"({"transfer_config.max_inflight_desc":)") + value + "}";
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = config.c_str();
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID) << value;
  }
}

// The CS server and the CS client parse the key through GlobalConfig; both must reject the same invalid values.
TEST_F(HixlOptionsUTest, GlobalConfigRejectsInvalidMaxInflightDescForServerAndClient) {
  for (const GlobalConfig::ParseTarget target :
       {GlobalConfig::ParseTarget::kServer, GlobalConfig::ParseTarget::kClient}) {
    for (const char *value : {"0", "-2", "42000001", "100", "1.5", "\"invalid\""}) {
      GlobalConfig config;
      const std::string json = std::string(R"({"transfer_config.max_inflight_desc":)") + value + "}";
      EXPECT_EQ(GlobalConfig::Parse(json.c_str(), config, target), PARAM_INVALID) << value;
    }
    GlobalConfig disabled;
    ASSERT_EQ(GlobalConfig::Parse(R"({"transfer_config.max_inflight_desc":-1})", disabled, target), SUCCESS);
    ASSERT_EQ(disabled.MaxInflightDesc(), std::optional<int32_t>(kMaxInflightDescDisabled));
  }
}

TEST_F(HixlOptionsUTest, ParseMaxInflightDescTopLevelOptionReachesServerAndClientConfig) {
  std::map<AscendString, AscendString> options;
  options[kGlobalResCfgMaxInflightDesc] = "819200";
  HixlOptions result;
  ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg()->transfer_config.max_inflight_desc.has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->transfer_config.max_inflight_desc, 819200);
  EXPECT_EQ(GetSupportedOptionKeys().count(kGlobalResCfgMaxInflightDesc), 1U);

  // The CS server registers the shared arena ahead of its clients, so the server config carries and accepts the
  // limit just like the client config.
  const std::string server_json = SerializeGlobalResourceConfigForServer(*result.GlobalResourceCfg());
  EXPECT_NE(server_json.find(kGlobalResCfgMaxInflightDesc), std::string::npos);
  GlobalConfig server;
  ASSERT_EQ(GlobalConfig::Parse(server_json.c_str(), server, GlobalConfig::ParseTarget::kServer), SUCCESS);
  ASSERT_TRUE(server.MaxInflightDesc().has_value());
  EXPECT_EQ(*server.MaxInflightDesc(), 819200);

  const std::string client_json = SerializeGlobalResourceConfigForClient(*result.GlobalResourceCfg(), {}, {});
  GlobalConfig client;
  ASSERT_EQ(GlobalConfig::Parse(client_json.c_str(), client, GlobalConfig::ParseTarget::kClient), SUCCESS);
  ASSERT_TRUE(client.MaxInflightDesc().has_value());
  EXPECT_EQ(*client.MaxInflightDesc(), 819200);
}

TEST_F(HixlOptionsUTest, ParseMaxInflightDescTopLevelOptionRejectsInvalidValue) {
  for (const char *value : {"0", "-2", "42000001", "100", "abc"}) {
    std::map<AscendString, AscendString> options;
    options[kGlobalResCfgMaxInflightDesc] = value;
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID) << value;
  }
}

TEST_F(HixlOptionsUTest, CalculateTransportQueueDepthHandlesBoundaries) {
  EXPECT_EQ(CalculateTransportQueueDepth(1U), 64U);
  EXPECT_EQ(CalculateTransportQueueDepth(62U), 64U);
  EXPECT_EQ(CalculateTransportQueueDepth(63U), 128U);
  EXPECT_EQ(CalculateTransportQueueDepth(1022U), 1024U);
  EXPECT_EQ(CalculateTransportQueueDepth(1920U), 2048U);
  EXPECT_EQ(CalculateTransportQueueDepth(32766U), 32768U);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigDefaultAicpuUnfoldRejectsNonOneTaskStreamNum) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"task_stream_num":"4"}})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigUbMemoryAicpuUnfold) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"enable_aicpu_unfold":true}})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  ASSERT_TRUE(result.GlobalResourceCfg()->fabric_memory.enable_aicpu_unfold.has_value());
  EXPECT_TRUE(*result.GlobalResourceCfg()->fabric_memory.enable_aicpu_unfold);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigUbMemoryAicpuUnfoldRejectsNonBoolean) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory.enable_aicpu_unfold":"true"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseProtocolDescUbmemEnablesUbMem) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ubmem"]})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.EnableUbMem().has_value());
  EXPECT_TRUE(*result.EnableUbMem());
  EXPECT_TRUE(result.HasProtocolDesc("ubmem"));
  EXPECT_FALSE(result.HasProtocolDesc("roce:device"));
}

TEST_F(HixlOptionsUTest, ParseProtocolDescUbmemAndRoceDevice) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ubmem","roce:device"]})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.EnableUbMem().has_value());
  EXPECT_TRUE(*result.EnableUbMem());
  EXPECT_TRUE(result.HasProtocolDesc("ubmem"));
  EXPECT_TRUE(result.HasProtocolDesc("roce:device"));
}

TEST_F(HixlOptionsUTest, ParseEnableUbMemWithOtherProtocolDescKeepsOnlyUbMem) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"comm_resource_config.protocol_desc":["roce:device","hccs:device"]})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.EnableUbMem().has_value());
  EXPECT_TRUE(*result.EnableUbMem());
  EXPECT_TRUE(result.HasProtocolDesc("ubmem"));
  EXPECT_FALSE(result.HasProtocolDesc("roce:device"));
  EXPECT_FALSE(result.HasProtocolDesc("hccs:device"));
}

TEST_F(HixlOptionsUTest, ParseEnableUbMemKeepsExplicitUbmemAndRoceDevice) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ubmem","roce:device"]})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_TRUE(result.HasProtocolDesc("ubmem"));
  EXPECT_TRUE(result.HasProtocolDesc("roce:device"));
}

TEST_F(HixlOptionsUTest, ParseEnableUbMemMapsTaskStreamNumToNumWorkers) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"fabric_memory":{"enable_aicpu_unfold":false,"task_stream_num":"4"}})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->fabric_memory.task_stream_num, 4U);
  EXPECT_EQ(*result.GlobalResourceCfg()->comm_resource_config.multi_worker_num, 4U);
}

TEST_F(HixlOptionsUTest, ParseEnableUbMemMapsNumWorkersToTaskStreamNum) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"fabric_memory":{"enable_aicpu_unfold":false},"comm_resource_config.multi_channel.num_workers":"2"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->comm_resource_config.multi_worker_num, 2U);
  EXPECT_EQ(*result.GlobalResourceCfg()->fabric_memory.task_stream_num, 2U);
}

TEST_F(HixlOptionsUTest, ParseEnableUbMemRejectsMismatchedStreamAndWorkerNum) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"fabric_memory":{"enable_aicpu_unfold":false,"task_stream_num":"4"},)"
      R"("comm_resource_config.multi_channel.num_workers":"2"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseEnableUbMemAicpuRejectsNumWorkersGreaterThanOne) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.multi_channel.num_workers":"2"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigAicpuUnfoldRejectsNonOneTaskStreamNum) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"fabric_memory":{"enable_aicpu_unfold":true,"task_stream_num":"4"}})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigAicpuUnfoldAcceptsTaskStreamNumOne) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"fabric_memory":{"enable_aicpu_unfold":true,"task_stream_num":"1"}})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_TRUE(*result.GlobalResourceCfg()->fabric_memory.enable_aicpu_unfold);
  EXPECT_EQ(*result.GlobalResourceCfg()->fabric_memory.task_stream_num, 1U);
}

}  // namespace hixl
