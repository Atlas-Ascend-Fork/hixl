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
 * @file hixl_cs_client_test_helpers.h
 * @brief HixlCSClient 各测试文件共用的常量与夹具
 */

#ifndef CANN_HIXL_TESTS_CS_HIXL_CS_CLIENT_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_CS_HIXL_CS_CLIENT_TEST_HELPERS_H_

#include <gtest/gtest.h>
#include "depends/ctrl_msg_test_helper.h"
#include <cstdint>
#include <memory>
#include <cstdlib>
#include "depends/hccl/src/hccl_stub.h"
#include "slog_stub.h"
#include "engine/test_mmpa_utils.h"
#define private public
#define protected public
#include "cs/hixl_cs_client.h"
#undef protected
#undef private

#include "cs/hixl_cs_client/hixl_cs_client_mini_server.h"

namespace hixl {

namespace hixl_cs_client_test {

static constexpr uint32_t kSrcEpId = 1U;

static constexpr uint32_t kDstEpId = 2U;

static constexpr uint32_t kDefaultConnectTimeoutMs = 2000U;

static constexpr uint32_t kTimeOutOne = 1000U;

// Use common KernelJsonMmpaStub from test_mmpa_utils.h
using CsClientMmpaStub = hixl::test::KernelJsonMmpaStub;

inline EndpointDesc MakeIdEp(uint32_t id) {
  EndpointDesc ep{};
  ep.protocol = COMM_PROTOCOL_UBC_CTP;
  ep.commAddr.type = COMM_ADDR_TYPE_ID;
  ep.commAddr.id = id;
  return ep;
}

inline EndpointDesc MakeIdEpEx(uint32_t id, CommProtocol protocol) {
  EndpointDesc ep{};
  ep.protocol = protocol;
  ep.commAddr.type = COMM_ADDR_TYPE_ID;
  ep.commAddr.id = id;
  return ep;
}

class HixlCSClientUT : public hixl::test::PlainTlsTest {
 protected:
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(hixl::test::PlainTlsTest::SetUp());
    ResetHcommVersionStub();
    src_ = MakeIdEp(kSrcEpId);
    dst_ = MakeIdEp(kDstEpId);
    ClearRdmaRetryEnv();
    SetChannelGetStatusPendingCount(0U);
    ResetChannelCreateRecord();
    SetChannelGetStatusFailValue(-1);
    ResetChannelDescRecord();
    // TransferPool initialization loads device kernels, so MmpaStub must be ready before Create.
    hixl_test::InstallSysApiHooks(std::make_shared<CsClientMmpaStub>());
  }

  void TearDown() override {
    (void)client_.Destroy();
    server_.Stop();
    port_ = kZero;
    ClearRdmaRetryEnv();
    SetChannelGetStatusPendingCount(0U);
    ResetChannelCreateRecord();
    SetChannelGetStatusFailValue(-1);
    ResetChannelDescRecord();
    hixl_test::ResetSysApiHooks();
    ResetHcommVersionStub();
  }

  static void ClearRdmaRetryEnv() {
    (void)unsetenv("HCCL_RDMA_RETRY_CNT");
    (void)unsetenv("HCCL_RDMA_TIMEOUT");
  }

  void SetRdmaRetryEnv(const char *retry_cnt, const char *retry_interval) {
    ASSERT_EQ(setenv("HCCL_RDMA_RETRY_CNT", retry_cnt, 1), 0);
    ASSERT_EQ(setenv("HCCL_RDMA_TIMEOUT", retry_interval, 1), 0);
  }

  void StartServer(MiniSrvMode c, MiniSrvMode m) {
    server_.SetConnectMode(c);
    server_.SetGetRemoteMemMode(m);
    port_ = server_.Start();
    ASSERT_NE(port_, 0);
  }

  // [修改] 辅助函数增加 config 参数构造
  void CreateClient(const char *ip = "127.0.0.1") {
    ASSERT_NE(port_, 0);
    HixlClientConfig config{};  // 默认构造
    HixlClientDesc desc{};
    desc.server_ip = ip;
    desc.server_port = port_;
    desc.local_endpoint = &src_;
    desc.remote_endpoint = &dst_;
    ASSERT_EQ(client_.Create(&desc, &config), SUCCESS);
  }

  void CreateClientEx(CommProtocol protocol, const char *ip = "127.0.0.1") {
    ASSERT_NE(port_, 0);
    HixlClientConfig config{};  // 默认构造
    HixlClientDesc desc{};
    desc.server_ip = ip;
    desc.server_port = port_;
    srcEx_ = MakeIdEpEx(kSrcEpId, protocol);
    dstEx_ = MakeIdEpEx(kDstEpId, protocol);
    desc.local_endpoint = &srcEx_;
    desc.remote_endpoint = &dstEx_;
    ASSERT_EQ(client_.Create(&desc, &config), SUCCESS);
  }

  void CreateRoceHostClient(HixlCSClient &client, const char *global_resource_config = nullptr) {
    ASSERT_NE(port_, 0);
    HixlClientConfig config{};
    config.global_resource_config = global_resource_config;
    HixlClientDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = port_;
    srcEx_ = MakeIdEpEx(kSrcEpId, COMM_PROTOCOL_ROCE);
    dstEx_ = MakeIdEpEx(kDstEpId, COMM_PROTOCOL_ROCE);
    srcEx_.loc.locType = ENDPOINT_LOC_TYPE_HOST;
    dstEx_.loc.locType = ENDPOINT_LOC_TYPE_HOST;
    desc.local_endpoint = &srcEx_;
    desc.remote_endpoint = &dstEx_;
    ASSERT_EQ(client.Create(&desc, &config), SUCCESS);
  }

  void VerifyRdmaRetryConfig(bool use_env, const char *retry_cnt, const char *retry_interval, uint32_t expected_cnt,
                             uint32_t expected_interval) {
    if (use_env) {
      SetRdmaRetryEnv(retry_cnt, retry_interval);
    } else {
      ClearRdmaRetryEnv();
    }

    StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
    HixlCSClient client;
    CreateRoceHostClient(client);
    EXPECT_EQ(client.retry_cnt_, expected_cnt);
    EXPECT_EQ(client.retry_interval_, expected_interval);
    ASSERT_EQ(client.Connect(kDefaultConnectTimeoutMs), SUCCESS);
    ExpectCreateChannelReqRetry(expected_cnt, expected_interval);
    ExpectLastHcommChannelRetry(expected_cnt, expected_interval);
    ASSERT_EQ(client.Destroy(), SUCCESS);
  }

  void VerifyQueueDepth(CommProtocol protocol, EndpointLocType loc_type, const char *global_resource_config,
                        uint32_t expected_depth) {
    StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
    srcEx_ = MakeIdEpEx(kSrcEpId, protocol);
    dstEx_ = MakeIdEpEx(kDstEpId, protocol);
    srcEx_.loc.locType = loc_type;
    dstEx_.loc.locType = loc_type;
    HixlClientDesc desc{};
    desc.local_endpoint = &srcEx_;
    desc.remote_endpoint = &dstEx_;
    desc.server_ip = "127.0.0.1";
    desc.server_port = port_;
    HixlClientConfig config{};
    config.global_resource_config = global_resource_config;

    ASSERT_EQ(client_.Create(&desc, &config), SUCCESS);
    ASSERT_EQ(client_.Connect(kDefaultConnectTimeoutMs), SUCCESS);
    EXPECT_EQ(GetLastChannelSqDepth(), expected_depth);
    EXPECT_EQ(GetLastChannelScqDepth(), expected_depth);
    if (protocol == COMM_PROTOCOL_ROCE) {
      HcommChannelDesc channel_desc{};
      ASSERT_TRUE(GetLastChannelCreateDesc(&channel_desc));
      EXPECT_EQ(channel_desc.header.version, HCOMM_CHANNEL_VERSION);
      EXPECT_EQ(channel_desc.roceAttr.srcPortList, nullptr);
    }
  }

  void ConnectClient(uint64_t timeout_us = kDefaultConnectTimeoutMs) {
    ASSERT_EQ(client_.Connect(timeout_us), SUCCESS);
  }

  void ExpectCreateChannelReqRetry(uint32_t retry_cnt, uint32_t retry_interval) {
    CreateChannelReq req{};
    ASSERT_TRUE(server_.GetLastCreateChannelReq(req));
    EXPECT_EQ(req.retry_cnt, retry_cnt);
    EXPECT_EQ(req.retry_interval, retry_interval);
  }

  void ExpectLastHcommChannelRetry(uint32_t retry_cnt, uint32_t retry_interval) {
    HcommChannelDesc desc{};
    ASSERT_TRUE(GetLastChannelCreateDesc(&desc));
    EXPECT_EQ(desc.roceAttr.retryCnt, retry_cnt);
    EXPECT_EQ(desc.roceAttr.retryInterval, retry_interval);
  }

 protected:
  EndpointDesc src_{};
  EndpointDesc dst_{};
  EndpointDesc srcEx_{};
  EndpointDesc dstEx_{};
  MiniServer server_;
  uint16_t port_{0};
  HixlCSClient client_;
};

}  // namespace hixl_cs_client_test

}  // namespace hixl

#endif  // CANN_HIXL_TESTS_CS_HIXL_CS_CLIENT_TEST_HELPERS_H_
