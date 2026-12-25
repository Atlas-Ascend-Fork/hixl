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
 * @file hixl_cs_client_config_unittest.cc
 * @brief HixlCSClient 配置项解析与校验用例
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "cs/hixl_cs_client/hixl_cs_client_test_helpers.h"

namespace hixl {

using namespace hixl_cs_client_test;

// ============qos====================
TEST_F(HixlCSClientUT, ParseConfigQosDefault) {
  port_ = kPort;
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_FALSE(client_.global_config_.Qos().has_value());
  client_.Destroy();
}

TEST_F(HixlCSClientUT, ParseConfigQosMin) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.qos": 0})";
  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_TRUE(client_.global_config_.Qos().has_value());
  EXPECT_EQ(static_cast<uint32_t>(client_.global_config_.Qos().value()), 0U);
  client_.Destroy();
}

TEST_F(HixlCSClientUT, ParseConfigQosMax) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.qos": 7})";
  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_TRUE(client_.global_config_.Qos().has_value());
  EXPECT_EQ(static_cast<uint32_t>(client_.global_config_.Qos().value()), 7U);
  client_.Destroy();
}

TEST_F(HixlCSClientUT, ParseConfigQosInValidMin) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.qos":-1})";
  HixlClientHandle handle = reinterpret_cast<HixlClientHandle>(&client_);
  EXPECT_EQ(HixlCSClientCreate(&desc, &config, &handle), HIXL_PARAM_INVALID);
  EXPECT_EQ(handle, nullptr);
}

TEST_F(HixlCSClientUT, ParseConfigQosInValidMax) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.qos":8})";
  HixlClientHandle handle = reinterpret_cast<HixlClientHandle>(&client_);
  EXPECT_EQ(HixlCSClientCreate(&desc, &config, &handle), HIXL_PARAM_INVALID);
  EXPECT_EQ(handle, nullptr);
}

TEST_F(HixlCSClientUT, ParseConfigQosInValidPartString) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.qos": "invalid"})";
  HixlClientHandle handle = reinterpret_cast<HixlClientHandle>(&client_);
  EXPECT_EQ(HixlCSClientCreate(&desc, &config, &handle), HIXL_PARAM_INVALID);
  EXPECT_EQ(handle, nullptr);
}

// 外部配置不允许 0xFF（kQosUnset 为内部哨兵值，仅表示qos未配置）
TEST_F(HixlCSClientUT, ParseConfigQosInValidUnsetSentinel) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.qos": 255})";
  HixlClientHandle handle = reinterpret_cast<HixlClientHandle>(&client_);
  EXPECT_EQ(HixlCSClientCreate(&desc, &config, &handle), HIXL_PARAM_INVALID);
  EXPECT_EQ(handle, nullptr);
}

TEST_F(HixlCSClientUT, ConnectQosUnsetWhenNotConfigured) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  HixlCSClient client;
  CreateRoceHostClient(client);
  ASSERT_EQ(client.Connect(kDefaultConnectTimeoutMs), SUCCESS);
  CreateChannelReq req{};
  ASSERT_TRUE(server_.GetLastCreateChannelReq(req));
  EXPECT_EQ(req.qos, kQosUnset);
  HcommChannelDesc ch_desc{};
  ASSERT_TRUE(GetLastChannelCreateDesc(&ch_desc));
  EXPECT_EQ(ch_desc.qos, 0xFFFFFFFFU);
  ASSERT_NE(ch_desc.channelName, nullptr);
  const std::string channel_name = ch_desc.channelName;
  const std::string suffix =
      "_" + std::to_string(ch_desc.port) + "_" + std::to_string(port_) + "_" + std::to_string(req.channel_index);
  ASSERT_GE(channel_name.size(), suffix.size());
  EXPECT_EQ(channel_name.substr(channel_name.size() - suffix.size()), suffix);
  ASSERT_LE(channel_name.size(), HCOMM_CHANNEL_NAME_MAX_LEN);
  ASSERT_EQ(client.Destroy(), SUCCESS);
}

TEST_F(HixlCSClientUT, ConnectQosAppliedWhenConfigured) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  ASSERT_NE(port_, 0);
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.qos": 7})";
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  srcEx_ = MakeIdEpEx(kSrcEpId, COMM_PROTOCOL_ROCE);
  dstEx_ = MakeIdEpEx(kDstEpId, COMM_PROTOCOL_ROCE);
  srcEx_.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  dstEx_.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  desc.local_endpoint = &srcEx_;
  desc.remote_endpoint = &dstEx_;
  HixlCSClient client;
  ASSERT_EQ(client.Create(&desc, &config), SUCCESS);
  ASSERT_EQ(client.Connect(kDefaultConnectTimeoutMs), SUCCESS);
  CreateChannelReq req{};
  ASSERT_TRUE(server_.GetLastCreateChannelReq(req));
  EXPECT_EQ(req.qos, 7U);
  HcommChannelDesc ch_desc{};
  ASSERT_TRUE(GetLastChannelCreateDesc(&ch_desc));
  EXPECT_EQ(ch_desc.qos, 7U);
  ASSERT_EQ(client.Destroy(), SUCCESS);
}

TEST_F(HixlCSClientUT, ParseConfigMaxActiveChannelsDefault) {
  port_ = kPort;
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_FALSE(client_.global_config_.MaxActiveChannels().has_value());
  client_.Destroy();
}

TEST_F(HixlCSClientUT, ParseConfigMaxTransferCountPerBatch) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"transfer_config.max_transfer_count_per_batch":1022})";
  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_EQ(client_.global_config_.MaxTransferCountPerBatch(), 1022U);
  EXPECT_TRUE(client_.global_config_.HasMaxTransferCountPerBatch());
  client_.Destroy();
}

TEST_F(HixlCSClientUT, LegacyHcommRejectsExplicitMaxTransferCountBeforeCreatingEndpoint) {
  SetHcommVersionNum(90199999);
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"transfer_config.max_transfer_count_per_batch":1022})";

  EXPECT_EQ(client_.Create(&desc, &config), PARAM_INVALID);
  EXPECT_EQ(client_.local_endpoint_, nullptr);
}

TEST_F(HixlCSClientUT, LegacyHcommRejectsExplicitMaxTransferCountForUbMem) {
  SetHcommVersionNum(90199999);
  port_ = kPort;
  src_ = MakeIdEpEx(kSrcEpId, COMM_PROTOCOL_UB_MEM);
  dst_ = MakeIdEpEx(kDstEpId, COMM_PROTOCOL_UB_MEM);
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"transfer_config.max_transfer_count_per_batch":1022})";

  EXPECT_EQ(client_.Create(&desc, &config), PARAM_INVALID);
  EXPECT_EQ(client_.local_endpoint_, nullptr);
}

TEST_F(HixlCSClientUT, HcommVersionQueryFailureRejectsExplicitMaxTransferCount) {
  SetHcommVersionQueryResult(-1);
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"transfer_config.max_transfer_count_per_batch":1022})";

  EXPECT_EQ(client_.Create(&desc, &config), PARAM_INVALID);
  EXPECT_EQ(client_.local_endpoint_, nullptr);
}

TEST_F(HixlCSClientUT, HcommVersionQueryFailureUsesLegacyDefaultsWhenTransferCountOmitted) {
  SetHcommVersionQueryResult(-1);
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};

  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_FALSE(client_.configurable_transfer_supported_);
}

TEST_F(HixlCSClientUT, ParseConfigMaxTransferCountPerBatchAcceptsIntegerAndDecimalString) {
  for (const char *value : {"1", "\"1920\"", "32766"}) {
    const std::string config_str = std::string(R"({"transfer_config.max_transfer_count_per_batch":)") + value + "}";
    GlobalConfig config;
    EXPECT_EQ(GlobalConfig::Parse(config_str.c_str(), config), SUCCESS) << value;
  }
}

TEST_F(HixlCSClientUT, ParseConfigMaxTransferCountPerBatchRejectsLegacyHcomm) {
  SetHcommVersionNum(90199999);
  GlobalConfig config;

  EXPECT_EQ(GlobalConfig::Parse(R"({"transfer_config.max_transfer_count_per_batch":1920})", config,
                                GlobalConfig::ParseTarget::kClient),
            PARAM_INVALID);
  EXPECT_FALSE(config.HasMaxTransferCountPerBatch());
}

TEST_F(HixlCSClientUT, ParseConfigMaxTransferCountPerBatchRejectsOutOfRange) {
  for (const char *value : {"0", "-1", "32767", "1.5", "true", "null", "[]", "{}", "\"invalid\""}) {
    const std::string config_str = std::string(R"({"transfer_config.max_transfer_count_per_batch":)") + value + "}";
    GlobalConfig config;
    EXPECT_EQ(GlobalConfig::Parse(config_str.c_str(), config), PARAM_INVALID) << value;
  }
}

TEST_F(HixlCSClientUT, ParseConfigUbMemoryAcceptsCapacityAndStartAddress) {
  GlobalConfig config;
  EXPECT_EQ(GlobalConfig::Parse(R"({"fabric_memory.max_capacity":10,"fabric_memory.start_address":40})", config),
            SUCCESS);
  ASSERT_TRUE(config.UbMemMaxCapacity().has_value());
  EXPECT_EQ(*config.UbMemMaxCapacity(), 10U);
  ASSERT_TRUE(config.UbMemStartAddress().has_value());
  EXPECT_EQ(*config.UbMemStartAddress(), 40U);
}

TEST_F(HixlCSClientUT, ParseConfigUbMemoryAcceptsAllFields) {
  GlobalConfig config;
  EXPECT_EQ(GlobalConfig::Parse(R"({"fabric_memory.max_capacity":10,"fabric_memory.start_address":40,)"
                                R"("fabric_memory.task_stream_num":4,"fabric_memory.enable_aicpu_unfold":false})",
                                config),
            SUCCESS);
  ASSERT_TRUE(config.UbMemory().max_capacity.has_value());
  EXPECT_EQ(*config.UbMemory().max_capacity, 10U);
  ASSERT_TRUE(config.UbMemory().start_address.has_value());
  EXPECT_EQ(*config.UbMemory().start_address, 40U);
  ASSERT_TRUE(config.UbMemory().task_stream_num.has_value());
  EXPECT_EQ(*config.UbMemory().task_stream_num, 4U);
  ASSERT_TRUE(config.UbMemory().enable_aicpu_unfold.has_value());
  EXPECT_FALSE(*config.UbMemory().enable_aicpu_unfold);
}

TEST_F(HixlCSClientUT, ParseConfigUbMemoryRejectsOutOfRange) {
  for (const char *config_str : {R"({"fabric_memory.max_capacity":0})", R"({"fabric_memory.max_capacity":1025})",
                                 R"({"fabric_memory.start_address":-1})", R"({"fabric_memory.start_address":1025})",
                                 R"({"fabric_memory.task_stream_num":0})", R"({"fabric_memory.task_stream_num":9})"}) {
    GlobalConfig config;
    EXPECT_EQ(GlobalConfig::Parse(config_str, config), PARAM_INVALID) << config_str;
  }
}

TEST_F(HixlCSClientUT, ParseConfigUbMemoryRejectsNonBooleanAicpuUnfold) {
  GlobalConfig config;
  EXPECT_EQ(GlobalConfig::Parse(R"({"fabric_memory.enable_aicpu_unfold":"true"})", config), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, ParseConfigMaxActiveChannelsMin) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.max_active_channels":1})";
  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  ASSERT_TRUE(client_.global_config_.MaxActiveChannels().has_value());
  EXPECT_EQ(client_.global_config_.MaxActiveChannels().value(), 1U);
  client_.Destroy();
}

TEST_F(HixlCSClientUT, ParseConfigMaxActiveChannelsLargeValue) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.max_active_channels":8192})";
  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  ASSERT_TRUE(client_.global_config_.MaxActiveChannels().has_value());
  EXPECT_EQ(client_.global_config_.MaxActiveChannels().value(), 8192U);
  client_.Destroy();
}

TEST_F(HixlCSClientUT, ParseConfigMaxActiveChannelsInvalid) {
  port_ = kPort;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  for (const char *config_str :
       {R"({"comm_resource_config.max_active_channels":0})", R"({"comm_resource_config.max_active_channels":-1})",
        R"({"comm_resource_config.max_active_channels":8193})",
        R"({"comm_resource_config.max_active_channels":"invalid"})"}) {
    HixlClientConfig config{};
    config.global_resource_config = config_str;
    HixlClientHandle handle = reinterpret_cast<HixlClientHandle>(&client_);
    EXPECT_EQ(HixlCSClientCreate(&desc, &config, &handle), HIXL_PARAM_INVALID) << "config_str=" << config_str;
    EXPECT_EQ(handle, nullptr) << "config_str=" << config_str;
  }
}

}  // namespace hixl
