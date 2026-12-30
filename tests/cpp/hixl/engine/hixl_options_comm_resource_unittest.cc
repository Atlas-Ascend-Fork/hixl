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
 * @file hixl_options_comm_resource_unittest.cc
 * @brief HixlOptions 连接池、链路优先级、通道池与通信资源配置用例
 */

#include <map>
#include <memory>
#include <string>
#include <vector>
#include "engine/hixl_options_test_helpers.h"

namespace hixl {

using namespace hixl_options_test;

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPool) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"connect_pool.thread_num":"4","connect_pool.task_queue_capacity":"256"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  auto grc = *result.GlobalResourceCfg();
  ASSERT_TRUE(grc.connect_pool.thread_num.has_value());
  EXPECT_EQ(*grc.connect_pool.thread_num, 4);
  ASSERT_TRUE(grc.connect_pool.task_queue_capacity.has_value());
  EXPECT_EQ(*grc.connect_pool.task_queue_capacity, 256);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolThreadNumMinBoundary) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.thread_num":"1"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->connect_pool.thread_num, 1);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolThreadNumMaxBoundary) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.thread_num":"64"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->connect_pool.thread_num, 64);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolThreadNumZeroInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.thread_num":"0"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolThreadNumAboveMaxInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.thread_num":"65"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolThreadNumNegativeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.thread_num":"-1"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolTaskQueueCapacityMinBoundary) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.task_queue_capacity":"1"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->connect_pool.task_queue_capacity, 1);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolTaskQueueCapacityMaxBoundary) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.task_queue_capacity":"65535"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->connect_pool.task_queue_capacity, 65535);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolTaskQueueCapacityZeroInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.task_queue_capacity":"0"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolTaskQueueCapacityAboveMaxInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.task_queue_capacity":"65536"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolTaskQueueCapacityNegativeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.task_queue_capacity":"-1"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolThreadNumNumericType) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.thread_num":4})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->connect_pool.thread_num, 4);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolThreadNumTypeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.thread_num":"invalid"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolTaskQueueCapacityNumericType) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.task_queue_capacity":256})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->connect_pool.task_queue_capacity, 256);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigConnectPoolTaskQueueCapacityTypeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.task_queue_capacity":"invalid"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseLinkPriorityDefault) {
  HixlOptions result;
  std::map<AscendString, AscendString> options{{OPTION_GLOBAL_RESOURCE_CONFIG, "{}"}};
  ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_FALSE(result.GlobalResourceCfg()->comm_resource_config.link_priority.has_value());
}

TEST_F(HixlOptionsUTest, ParseLinkPriorityAcceptsUppercaseStringAndSingleElementArray) {
  for (const auto *value : {R"("PEER2NET")", R"("PEER2PEER")", R"(["PEER2NET"])", R"(["PEER2PEER"])"}) {
    SCOPED_TRACE(value);
    const std::string json = std::string(R"({"comm_resource_config.link_priority":)") + value + "}";
    std::map<AscendString, AscendString> options{{OPTION_GLOBAL_RESOURCE_CONFIG, json.c_str()}};
    HixlOptions result;
    ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS);
    const auto config = result.GlobalResourceCfg().value();
    ASSERT_TRUE(config.comm_resource_config.link_priority.has_value());
    ASSERT_EQ(config.comm_resource_config.link_priority->size(), 1U);
    const auto expected =
        std::string(value).find("PEER2NET") != std::string::npos ? LinkType::PEER2NET : LinkType::PEER2PEER;
    EXPECT_EQ(config.comm_resource_config.link_priority->front(), expected);
    EXPECT_EQ(SerializeGlobalResourceConfigForServer(config), SerializeGlobalResourceConfigForServer({}));
    EXPECT_EQ(SerializeGlobalResourceConfigForClient(config, {}, {}),
              SerializeGlobalResourceConfigForClient({}, {}, {}));
  }
}

TEST_F(HixlOptionsUTest, ParseLinkPriorityLogsRawFieldAndParsedValue) {
  for (const auto *raw : {R"("PEER2PEER")", R"(["PEER2NET"])", R"("peer2net")"}) {
    auto capture = std::make_shared<llm::LogCaptureStub>();
    const std::string pattern = std::string("Parse comm_resource_config.link_priority, raw:") + raw;
    capture->AddCapturePattern(pattern);
    capture->AddCapturePattern("Parsed comm_resource_config.link_priority:");
    capture->SetLevelInfo();
    const std::string json = std::string(R"({"comm_resource_config.link_priority":)") + raw + "}";
    HixlOptions parsed;
    llm::SlogStub::SetInstance(capture);
    const Status ret = HixlOptions::Parse({{OPTION_GLOBAL_RESOURCE_CONFIG, json.c_str()}}, parsed);
    llm::SlogStub::SetInstance(nullptr);
    EXPECT_EQ(ret, std::string(raw).find("peer2net") != std::string::npos ? PARAM_INVALID : SUCCESS);
    EXPECT_TRUE(capture->IsPatternCaptured(pattern));
    if (ret == SUCCESS) {
      const std::string value =
          parsed.GlobalResourceCfg()->comm_resource_config.link_priority->front() == LinkType::PEER2NET ? "PEER2NET"
                                                                                                        : "PEER2PEER";
      bool found = false;
      for (const auto &log : capture->GetCapturedLogs()) {
        found = found || log.find("Parsed comm_resource_config.link_priority:" + value) != std::string::npos;
      }
      EXPECT_TRUE(found);
    }
  }
}

TEST_F(HixlOptionsUTest, ParseLinkPriorityRejectsInvalidValues) {
  for (const auto *value : {R"("clos")",  // codespell:ignore clos
                            R"("CLOS")",
                            R"("peer2net")",
                            R"("peer2peer")",
                            R"("Peer2Net")",
                            R"("Peer2Peer")",
                            R"("p2p")",
                            R"("")",
                            R"(" PEER2NET")",
                            R"("PEER2PEER ")",
                            "null",
                            "true",
                            "42",
                            "{}",
                            "[]",
                            "[null]",
                            "[42]",
                            "[[]]",
                            R"(["peer2net"])",
                            R"(["PEER2NET","PEER2PEER"])",
                            R"(["PEER2NET","PEER2NET"])"}) {
    SCOPED_TRACE(value);
    const std::string json = std::string(R"({"comm_resource_config.link_priority":)") + value + "}";
    std::map<AscendString, AscendString> options{{OPTION_GLOBAL_RESOURCE_CONFIG, json.c_str()}};
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
  }
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigChannelPoolMaxChannel) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"channel_pool.max_channel":"100"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  ASSERT_TRUE(result.GlobalResourceCfg()->channel_pool.max_channel.has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->channel_pool.max_channel, 100U);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigChannelPoolMaxChannelBoundaries) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"channel_pool.max_channel":1})";
  HixlOptions min_result;
  EXPECT_EQ(HixlOptions::Parse(options, min_result), SUCCESS);
  EXPECT_EQ(*min_result.GlobalResourceCfg()->channel_pool.max_channel, 1U);

  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"channel_pool.max_channel":512})";
  HixlOptions max_result;
  EXPECT_EQ(HixlOptions::Parse(options, max_result), SUCCESS);
  EXPECT_EQ(*max_result.GlobalResourceCfg()->channel_pool.max_channel, 512U);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigChannelPoolMaxChannelRejectsInvalidValues) {
  const std::vector<std::string> invalid_configs = {
      R"({"channel_pool.max_channel":0})", R"({"channel_pool.max_channel":513})",
      R"({"channel_pool.max_channel":"-1"})", R"({"channel_pool.max_channel":"invalid"})"};
  for (const auto &config : invalid_configs) {
    std::map<AscendString, AscendString> options;
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(config.c_str());
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID) << "config: " << config;
  }
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigWithoutChannelPoolKeepsMaxChannelUnset) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_pool.thread_num":4})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_FALSE(result.GlobalResourceCfg()->channel_pool.max_channel.has_value());
}

TEST_F(HixlOptionsUTest, ParseLinkPriorityWithChannelPoolMaxChannel) {
  std::map<AscendString, AscendString> options;
  options[OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"channel_pool.max_channel":100,"comm_resource_config.link_priority":"PEER2PEER"})";
  HixlOptions result;
  ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  const auto config = result.GlobalResourceCfg().value();
  ASSERT_TRUE(config.channel_pool.max_channel.has_value());
  EXPECT_EQ(*config.channel_pool.max_channel, 100U);
  ASSERT_TRUE(config.comm_resource_config.link_priority.has_value());
  ASSERT_EQ(config.comm_resource_config.link_priority->size(), 1U);
  EXPECT_EQ(config.comm_resource_config.link_priority->front(), LinkType::PEER2PEER);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigProtocolDesc) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["uboe:device"]})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  auto grc = *result.GlobalResourceCfg();
  ASSERT_TRUE(grc.comm_resource_config.protocol_desc.has_value());
  EXPECT_EQ(grc.comm_resource_config.protocol_desc->size(), 1U);
  EXPECT_EQ((*grc.comm_resource_config.protocol_desc)[0], "uboe:device");
  ASSERT_EQ(result.GetProtocolDesc().size(), 1U);
  EXPECT_EQ(result.GetProtocolDesc()[0], "uboe:device");
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigProtocolDescString) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"roce:device"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  auto grc = *result.GlobalResourceCfg();
  ASSERT_TRUE(grc.comm_resource_config.protocol_desc.has_value());
  ASSERT_EQ(grc.comm_resource_config.protocol_desc->size(), 1U);
  EXPECT_EQ((*grc.comm_resource_config.protocol_desc)[0], "roce:device");
  ASSERT_EQ(result.GetProtocolDesc().size(), 1U);
  EXPECT_EQ(result.GetProtocolDesc()[0], "roce:device");
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigListenPort) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.listen_port":26300})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  auto grc = *result.GlobalResourceCfg();
  ASSERT_TRUE(grc.comm_resource_config.listen_port.has_value());
  EXPECT_EQ(*grc.comm_resource_config.listen_port, 26300U);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigListenPortString) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.listen_port":"26300"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  auto grc = *result.GlobalResourceCfg();
  ASSERT_TRUE(grc.comm_resource_config.listen_port.has_value());
  EXPECT_EQ(*grc.comm_resource_config.listen_port, 26300U);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxActiveChannels) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.max_active_channels":8192})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  auto grc = *result.GlobalResourceCfg();
  ASSERT_TRUE(grc.comm_resource_config.max_active_channels.has_value());
  EXPECT_EQ(*grc.comm_resource_config.max_active_channels, 8192U);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxActiveChannelsString) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.max_active_channels":"8192"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  auto grc = *result.GlobalResourceCfg();
  ASSERT_TRUE(grc.comm_resource_config.max_active_channels.has_value());
  EXPECT_EQ(*grc.comm_resource_config.max_active_channels, 8192U);
}

TEST_F(HixlOptionsUTest, GetProtocolDescReturnsEmptyWhenNotConfigured) {
  std::map<AscendString, AscendString> options;
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_TRUE(result.GetProtocolDesc().empty());
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigProtocolDescInvalidType) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":123})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigListenPortZeroInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.listen_port":0})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigListenPortOutOfRangeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.listen_port":65536})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigListenPortNegativeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.listen_port":-1})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigListenPortNegativeStringInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.listen_port":"-1"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigListenPortTypeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.listen_port":"invalid"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxActiveChannelsZeroInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.max_active_channels":0})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxActiveChannelsNegativeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.max_active_channels":-1})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxActiveChannelsOverMaxInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.max_active_channels":8193})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxActiveChannelsOutOfUint32RangeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.max_active_channels":4294967296})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigMaxActiveChannelsTypeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.max_active_channels":"invalid"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigInvalidJson) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = "not json";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigNotObject) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = "[]";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

}  // namespace hixl
