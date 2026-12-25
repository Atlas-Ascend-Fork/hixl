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
 * @file hixl_cs_client_connect_unittest.cc
 * @brief HixlCSClient 连接行为用例（含 RoCe/URMA 批量与队列深度默认值）
 */

#include <gtest/gtest.h>

#include <cstdint>

#include <limits>

#include "cs/hixl_cs_client/hixl_cs_client_test_helpers.h"

namespace hixl {

using namespace hixl_cs_client_test;

static constexpr uint32_t kConnectTime = 100U;

static constexpr uint32_t kConnectTime1 = 50U;

static constexpr uint32_t kConnectTime2 = 200U;

static constexpr uint32_t kDefaultRdmaRetryCnt = 7U;

static constexpr uint32_t kDefaultRdmaRetryInterval = 20U;

static constexpr uint32_t kEnvRdmaRetryCnt = 3U;

static constexpr uint32_t kEnvRdmaRetryInterval = 9U;

TEST_F(HixlCSClientUT, ConnectFailWithoutCreate) {
  EXPECT_NE(client_.Connect(kConnectTime), SUCCESS);
}

TEST_F(HixlCSClientUT, ConnectFailDstEndpointReserved) {
  port_ = kPort;
  dst_.protocol = COMM_PROTOCOL_RESERVED;
  HixlClientConfig config{};  // [修改]
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  ASSERT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_EQ(client_.Connect(kConnectTime), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, ConnectFailNoServer) {
  // 只 Create，不启动 server，让 CtrlMsgPlugin::Connect 走失败/超时路径
  port_ = kPort;
  CreateClient();
  EXPECT_NE(client_.Connect(kConnectTime1), SUCCESS);  // 50ms
  EXPECT_EQ(client_.connection_, nullptr);
  EXPECT_FALSE(client_.is_connected_);
  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;
  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), FAILED);
}

TEST_F(HixlCSClientUT, ConnectTwiceReturnsAlreadyConnected) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  EXPECT_EQ(client_.Connect(kDefaultConnectTimeoutMs), SUCCESS);
  EXPECT_EQ(client_.Connect(kDefaultConnectTimeoutMs), ALREADY_CONNECTED);
}

// TCP 建链成功但端点交换/建 channel 失败后，重试 Connect 必须重新走完整建链，而不是误报已连接
TEST_F(HixlCSClientUT, ConnectRetryAfterExchangeFailReconnects) {
  StartServer(MiniSrvMode::kConnectResp_FailResult, MiniSrvMode::kNormal);
  CreateClient();
  EXPECT_NE(client_.Connect(kDefaultConnectTimeoutMs), SUCCESS);
  EXPECT_EQ(client_.connection_, nullptr);
  EXPECT_FALSE(client_.is_connected_);
  EXPECT_EQ(client_.client_channel_->GetHandle(), 0UL);
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  EXPECT_EQ(client_.Connect(kDefaultConnectTimeoutMs), SUCCESS);
  EXPECT_TRUE(client_.is_connected_);
  ASSERT_NE(client_.client_channel_->GetHandle(), 0UL);
  EXPECT_EQ(client_.Connect(kDefaultConnectTimeoutMs), ALREADY_CONNECTED);
}

TEST_F(HixlCSClientUT, ConnectUsesDefaultRdmaRetryConfig) {
  VerifyRdmaRetryConfig(false, nullptr, nullptr, kDefaultRdmaRetryCnt, kDefaultRdmaRetryInterval);
}

TEST_F(HixlCSClientUT, ConnectUsesRdmaRetryEnvWhenInRange) {
  VerifyRdmaRetryConfig(true, "3", "9", kEnvRdmaRetryCnt, kEnvRdmaRetryInterval);
}

TEST_F(HixlCSClientUT, ConnectPassesRoceConfigRetryToHcommAndKeepsUnsetDefault) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);

  // Explicit roce_config.retry_cnt / timeout take precedence over env and flow into HCOMM channel desc.
  SetRdmaRetryEnv("3", "9");
  HixlCSClient configured_client;
  CreateRoceHostClient(configured_client, R"({"roce_config.retry_cnt":5,"roce_config.timeout":"16"})");
  EXPECT_EQ(configured_client.retry_cnt_, 5U);
  EXPECT_EQ(configured_client.retry_interval_, 16U);
  ASSERT_EQ(configured_client.Connect(kDefaultConnectTimeoutMs), SUCCESS);
  ExpectCreateChannelReqRetry(5U, 16U);
  ExpectLastHcommChannelRetry(5U, 16U);
  ASSERT_EQ(configured_client.Destroy(), SUCCESS);

  // Configuring only retry_cnt keeps timeout at default when env is unset.
  server_.Stop();
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  ClearRdmaRetryEnv();
  HixlCSClient partial_client;
  CreateRoceHostClient(partial_client, R"({"roce_config.retry_cnt":4})");
  EXPECT_EQ(partial_client.retry_cnt_, 4U);
  EXPECT_EQ(partial_client.retry_interval_, kDefaultRdmaRetryInterval);
  ASSERT_EQ(partial_client.Connect(kDefaultConnectTimeoutMs), SUCCESS);
  ExpectCreateChannelReqRetry(4U, kDefaultRdmaRetryInterval);
  ExpectLastHcommChannelRetry(4U, kDefaultRdmaRetryInterval);
  ASSERT_EQ(partial_client.Destroy(), SUCCESS);
}

TEST_F(HixlCSClientUT, ConnectConfiguresDeviceRoceQueueDepths) {
  VerifyQueueDepth(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_DEVICE,
                   R"({"transfer_config.max_transfer_count_per_batch":1022})", 1024U);
}

TEST_F(HixlCSClientUT, HostRoceUsesDefaultBatch1022AndQueueDepth1024) {
  VerifyQueueDepth(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_HOST, nullptr, 1024U);
  EXPECT_EQ(client_.global_config_.MaxTransferCountPerBatch(), 1022U);
  EXPECT_FALSE(client_.global_config_.HasMaxTransferCountPerBatch());
}

TEST_F(HixlCSClientUT, HostRoceExplicitBatch1920OverridesDefault) {
  VerifyQueueDepth(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_HOST,
                   R"({"transfer_config.max_transfer_count_per_batch":1920})", 2048U);
  EXPECT_EQ(client_.global_config_.MaxTransferCountPerBatch(), 1920U);
  EXPECT_TRUE(client_.global_config_.HasMaxTransferCountPerBatch());
}

TEST_F(HixlCSClientUT, HostRoceExplicitBatch2440OverridesDefault) {
  VerifyQueueDepth(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_HOST,
                   R"({"transfer_config.max_transfer_count_per_batch":2440})", 4096U);
  EXPECT_EQ(client_.global_config_.MaxTransferCountPerBatch(), 2440U);
}

TEST_F(HixlCSClientUT, DeviceRoceKeepsDefaultBatch1920) {
  VerifyQueueDepth(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_DEVICE, nullptr, 2048U);
  EXPECT_EQ(client_.global_config_.MaxTransferCountPerBatch(), 1920U);
}

TEST_F(HixlCSClientUT, HostUrmaKeepsDefaultBatch1920) {
  VerifyQueueDepth(COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST, nullptr, 2048U);
  EXPECT_EQ(client_.global_config_.MaxTransferCountPerBatch(), 1920U);
}

TEST_F(HixlCSClientUT, ConnectConfiguresHostUrmaQueueDepths) {
  VerifyQueueDepth(COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST,
                   R"({"transfer_config.max_transfer_count_per_batch":1024})", 2048U);
}

TEST_F(HixlCSClientUT, LegacyHcommKeepsDefaultRoceQueueDepths) {
  SetHcommVersionNum(90199999);
  VerifyQueueDepth(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_HOST, nullptr, 0U);
}

TEST_F(HixlCSClientUT, LegacyHcommKeepsDefaultUrmaQueueDepths) {
  SetHcommVersionNum(90199999);
  VerifyQueueDepth(COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST, nullptr, std::numeric_limits<uint32_t>::max());
}

class DeviceUrmaQueueDepthUT : public HixlCSClientUT, public ::testing::WithParamInterface<CommProtocol> {};

TEST_P(DeviceUrmaQueueDepthUT, ConnectConfiguresUbAttrQueueDepths) {
  VerifyQueueDepth(GetParam(), ENDPOINT_LOC_TYPE_DEVICE, R"({"transfer_config.max_transfer_count_per_batch":1022})",
                   1024U);
}

INSTANTIATE_TEST_SUITE_P(UrmaProtocols, DeviceUrmaQueueDepthUT,
                         ::testing::Values(COMM_PROTOCOL_UBC_CTP, COMM_PROTOCOL_UBOE, COMM_PROTOCOL_UBG));

TEST_F(HixlCSClientUT, ConnectDoesNotConfigureUbTpQueueDepths) {
  VerifyQueueDepth(COMM_PROTOCOL_UBC_TP, ENDPOINT_LOC_TYPE_HOST, nullptr, 0U);
}

TEST_F(HixlCSClientUT, ConnectWaitsChannelStatusUntilSuccess) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  SetChannelGetStatusPendingCount(2U);
  EXPECT_EQ(client_.Connect(kDefaultConnectTimeoutMs), SUCCESS);
  EXPECT_EQ(GetChannelGetStatusCallCount(), 3U);
}

TEST_F(HixlCSClientUT, ConnectFailChannelStatusTimeout) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  SetChannelGetStatusPendingCount(1000U);
  EXPECT_EQ(client_.Connect(kConnectTime1), TIMEOUT);
}

TEST_F(HixlCSClientUT, ConnectFailChannelStatusBuildFailed) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  SetChannelGetStatusFailValue(2);
  EXPECT_EQ(client_.Connect(kDefaultConnectTimeoutMs), FAILED);
}

TEST_F(HixlCSClientUT, ConnectFailChannelStatusBuildTimeout) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  SetChannelGetStatusFailValue(3);
  EXPECT_EQ(client_.Connect(kDefaultConnectTimeoutMs), FAILED);
}

// -- CreateChannelResp 异常：magic/body_size/msg_type/result --

TEST_F(HixlCSClientUT, ConnectFailCreateChannelRespBadMagic) {
  StartServer(MiniSrvMode::kConnectResp_BadMagic, MiniSrvMode::kNormal);
  CreateClient();
  EXPECT_EQ(client_.Connect(kDefaultConnectTimeoutMs), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, ConnectFailCreateChannelRespBadBodySize) {
  StartServer(MiniSrvMode::kConnectResp_BadBodySize, MiniSrvMode::kNormal);
  CreateClient();
  EXPECT_EQ(client_.Connect(2ULL * 1000ULL * 1000ULL), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, ConnectFailCreateChannelRespBadMsgType) {
  StartServer(MiniSrvMode::kConnectResp_BadMsgType, MiniSrvMode::kNormal);
  CreateClient();
  EXPECT_EQ(client_.Connect(kDefaultConnectTimeoutMs), PARAM_INVALID);
}

// Destroy 后再 Connect：覆盖 Destroy 清理后路径
TEST_F(HixlCSClientUT, ConnectFailAfterDestroy) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  EXPECT_EQ(client_.Destroy(), SUCCESS);
  EXPECT_NE(client_.Connect(kConnectTime2), SUCCESS);
}

}  // namespace hixl
