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
#include "depends/ctrl_msg_test_helper.h"

#include <cstdint>
#include <vector>

#include "hixl/hixl_types.h"
#include "common/ctrl_msg.h"
#include "cs/hixl_cs.h"
#include "depends/hccl/src/hccl_stub.h"
#include "slog_stub.h"
#include "depends/mmpa/src/mmpa_stub.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "engine/test_mmpa_utils.h"

#define private public
#define protected public
#include "cs/hixl_cs_client.h"
#include "cs/resource/transfer_pool.h"
#undef protected
#undef private
#include "cs/hixl_cs_client/hixl_cs_client_test_helpers.h"

namespace hixl {

using namespace hixl_cs_client_test;

TEST_F(HixlCSClientUT, CreateDisablesHostVaMappingForDeviceToHostUbCtp) {
  port_ = kPort;
  dst_.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;

  ASSERT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_FALSE(client_.local_endpoint_->NeedHostVaMapping());
}

TEST_F(HixlCSClientUT, CreateNonHccsDeviceEndpointSkipsNotifyAddressResolve) {
  port_ = kPort;
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  ASSERT_EQ(client_.Create(&desc, &config), SUCCESS);

  // 非 HCCS device 使用传输池的完成 flag，slot 的 notify 地址和长度均为 0。
  auto *pool = TransferPool::GetInstance(0);
  ASSERT_NE(pool, nullptr);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_FALSE(slots.empty());
  EXPECT_EQ(slots[0].notify_addr, 0U);
  EXPECT_EQ(slots[0].notify_len, 0U);
}

TEST_F(HixlCSClientUT, CreateHccsDeviceEndpointSkipsNotifyAddressResolve) {
  port_ = kPort;
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  srcEx_ = MakeIdEpEx(kSrcEpId, COMM_PROTOCOL_HCCS);
  dstEx_ = MakeIdEpEx(kDstEpId, COMM_PROTOCOL_HCCS);
  desc.local_endpoint = &srcEx_;
  desc.remote_endpoint = &dstEx_;
  ASSERT_EQ(client_.Create(&desc, &config), SUCCESS);

  auto *pool = TransferPool::GetInstance(0);
  ASSERT_NE(pool, nullptr);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_FALSE(slots.empty());
  EXPECT_EQ(slots[0].notify_addr, 0U);
  EXPECT_EQ(slots[0].notify_len, 0U);
}

TEST_F(HixlCSClientUT, CreateFailNullServerIp) {
  port_ = kPort;
  HixlClientConfig config{};  // [修改]
  HixlClientDesc desc{};
  desc.server_ip = nullptr;
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  EXPECT_NE(client_.Create(&desc, &config), SUCCESS);
}

TEST_F(HixlCSClientUT, CreateFailNullSrcEndpoint) {
  port_ = kPort;
  HixlClientConfig config{};  // [修改]
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = nullptr;
  desc.remote_endpoint = &dst_;
  EXPECT_NE(client_.Create(&desc, &config), SUCCESS);
}

TEST_F(HixlCSClientUT, CreateFailNullDstEndpoint) {
  port_ = kPort;
  HixlClientConfig config{};  // [修改]
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = nullptr;
  EXPECT_NE(client_.Create(&desc, &config), SUCCESS);
}

TEST_F(HixlCSClientUT, CreateFailInvalidJsonConfig) {
  port_ = kPort;
  HixlClientConfig config{};
  config.global_resource_config = "{invalid json";
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientHandle handle = nullptr;
  EXPECT_NE(HixlCSClientCreate(&desc, &config, &handle), HIXL_SUCCESS);
}

TEST_F(HixlCSClientUT, ClientDestroyDeletesEvenIfEndpointDestroyFails) {
  port_ = kPort;
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientHandle handle = nullptr;
  ASSERT_EQ(HixlCSClientCreate(&desc, &config, &handle), HIXL_SUCCESS);
  ASSERT_NE(handle, nullptr);
  SetNextEndpointDestroyFailure(static_cast<int32_t>(HcclResult::HCCL_E_INTERNAL));
  EXPECT_NE(HixlCSClientDestroy(handle), HIXL_SUCCESS);
}

TEST_F(HixlCSClientUT, CreateRdmaRetryUsesDefaultWhenEnvMissing) {
  port_ = kPort;
  ClearRdmaRetryEnv();
  CreateClientEx(COMM_PROTOCOL_ROCE);
  EXPECT_EQ(client_.retry_cnt_, 7U);
  EXPECT_EQ(client_.retry_interval_, 20U);
}

TEST_F(HixlCSClientUT, CreateRdmaRetryUsesEnvWhenValid) {
  port_ = kPort;
  SetRdmaRetryEnv("3", "9");
  CreateClientEx(COMM_PROTOCOL_ROCE);
  EXPECT_EQ(client_.retry_cnt_, 3U);
  EXPECT_EQ(client_.retry_interval_, 9U);
}

TEST_F(HixlCSClientUT, CreateRdmaRetryFailsForInvalidEnv) {
  port_ = kPort;
  SetRdmaRetryEnv("0", "21");
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  srcEx_ = MakeIdEpEx(kSrcEpId, COMM_PROTOCOL_ROCE);
  dstEx_ = MakeIdEpEx(kDstEpId, COMM_PROTOCOL_ROCE);
  desc.local_endpoint = &srcEx_;
  desc.remote_endpoint = &dstEx_;

  EXPECT_EQ(client_.Create(&desc, &config), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, CreateRdmaRetrySkipsTimeoutRangeCheckForHostRoce) {
  port_ = kPort;
  SetRdmaRetryEnv("3", "100");
  HixlCSClient client;
  CreateRoceHostClient(client);
  EXPECT_EQ(client.retry_cnt_, 3U);
  EXPECT_EQ(client.retry_interval_, 100U);
  ASSERT_EQ(client.Destroy(), SUCCESS);
}

TEST_F(HixlCSClientUT, CreateIgnoresListenPort) {
  port_ = kPort;
  HixlClientConfig config{};
  config.global_resource_config = R"({"comm_resource_config.listen_port":65535})";
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_FALSE(client_.global_config_.ListenPort().has_value());
}

TEST_F(HixlCSClientUT, CreateSuccessNullConfig) {
  port_ = kPort;
  HixlClientConfig config{};
  config.global_resource_config = nullptr;
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  EXPECT_EQ(client_.Create(&desc, &config), SUCCESS);
  EXPECT_FALSE(client_.global_config_.ListenPort().has_value());
}

// ======================= Destroy 覆盖 =======================

TEST_F(HixlCSClientUT, DestroyRejectsSyncAndAsyncTransfers) {
  EXPECT_EQ(client_.Destroy(), SUCCESS);
  HixlOneSideOpDesc desc{};
  void *query_handle = nullptr;
  EXPECT_EQ(client_.BatchPutSync(&desc, 1U, 100U), PARAM_INVALID);
  EXPECT_EQ(client_.BatchPutAsync(&desc, 1U, &query_handle), PARAM_INVALID);
  EXPECT_EQ(client_.BatchGetSync(&desc, 1U, 100U), PARAM_INVALID);
  EXPECT_EQ(client_.BatchGetAsync(&desc, 1U, &query_handle), PARAM_INVALID);
  EXPECT_EQ(query_handle, nullptr);
  EXPECT_EQ(client_.Destroy(), SUCCESS);
}

TEST_F(HixlCSClientUT, DestroySuccessIdempotent) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;
  ASSERT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), SUCCESS);

  EXPECT_EQ(client_.Destroy(), SUCCESS);
  EXPECT_EQ(client_.Destroy(), SUCCESS);
}

TEST_F(HixlCSClientUT, DestroyCApiIdempotent) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port_;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientHandle handle = nullptr;
  ASSERT_EQ(HixlCSClientCreate(&desc, &config, &handle), HIXL_SUCCESS);
  ASSERT_NE(handle, nullptr);

  EXPECT_EQ(HixlCSClientDestroy(handle), HIXL_SUCCESS);
  EXPECT_EQ(HixlCSClientDestroy(handle), HIXL_PARAM_INVALID);
  EXPECT_EQ(HixlCSClientDestroy(handle), HIXL_PARAM_INVALID);
}

TEST_F(HixlCSClientUT, CreateFailServerPortZero) {
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = 0U;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientHandle handle = nullptr;
  EXPECT_EQ(HixlCSClientCreate(&desc, &config, &handle), HIXL_PARAM_INVALID);
  EXPECT_EQ(handle, nullptr);
}

TEST_F(HixlCSClientUT, CreateFailServerPortOutOfRange) {
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = 65536U;
  desc.local_endpoint = &src_;
  desc.remote_endpoint = &dst_;
  HixlClientHandle handle = nullptr;
  EXPECT_EQ(HixlCSClientCreate(&desc, &config, &handle), HIXL_PARAM_INVALID);
  EXPECT_EQ(handle, nullptr);
}

}  // namespace hixl
