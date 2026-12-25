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
 * @file host_roce_flush_unittest.cc
 * @brief HostRoce 本地 flush 用例
 */

#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <vector>
#include <memory>
#include <chrono>
#include <mutex>
#include "ascendcl_stub.h"
#include "common/scope_guard.h"
#include "cs/host_roce/host_roce_test_helpers.h"

namespace hixl {

using namespace host_roce_test;

namespace {
TEST_F(HostRoceUt, DeviceGetLocalFlushRunsByDefaultOncePerDeviceAfterDataCompletes) {
  verbs->qp_capacity = 128;
  verbs->defer_copies = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[8]{};
  char remote[8] = "device";
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem, COMM_MEM_TYPE_DEVICE);
  const HixlOneSideOpDesc ops[] = {{remote, local, sizeof(local)}, {remote, local, sizeof(local)}};
  verbs->check_flush = [&] { EXPECT_STREQ(local, remote); };
  for (int i = 0; i < 2; ++i) {
    std::fill(local, local + sizeof(local), 0);
    ASSERT_EQ(channel->BatchGetSync(ops, 2, 2000), SUCCESS);
  }
  EXPECT_EQ(verbs->flush_created.load(), 1U);
  EXPECT_EQ(verbs->flushed_devices, (std::vector<uint32_t>{0U, 0U}));
  EXPECT_EQ(verbs->flush_vendor_modes, (std::vector<bool>{true}));
  ASSERT_EQ(verbs->flush_configs.size(), 1U);
  EXPECT_EQ(verbs->flush_configs[0].tc, 132U);
  EXPECT_EQ(verbs->flush_configs[0].sl, 4U);
  EXPECT_EQ(verbs->created.load(), 1U);  // Loopback flush pairs do not consume data-channel plane rotation.
  EXPECT_EQ(channel->Destroy(), SUCCESS);
  EXPECT_EQ(verbs->flush_destroyed.load(), 1U);
}
TEST_F(HostRoceUt, DisconnectReportsFlushTeardownFailure) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[8]{};
  char remote[8] = "device";
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem, COMM_MEM_TYPE_DEVICE);
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  ASSERT_EQ(channel->BatchGetSync(&op, 1, 2000), SUCCESS);
  verbs->flush_close_result = FAILED;
  EXPECT_EQ(channel->Disconnect(), FAILED);
  EXPECT_EQ(verbs->flush_destroyed.load(), 1U);
}
TEST_F(HostRoceUt, FailedFlushSetupRetainsTeardownError) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[8]{};
  char remote[8] = "device";
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem, COMM_MEM_TYPE_DEVICE);
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  verbs->create_flush_result = FAILED;
  verbs->flush_close_result = UNSUPPORTED;
  EXPECT_EQ(channel->BatchGetSync(&op, 1, 2000), FAILED);
  EXPECT_EQ(channel->Disconnect(), UNSUPPORTED);
  EXPECT_EQ(verbs->flush_destroyed.load(), 1U);
}
TEST_F(HostRoceUt, LocalFlushSkipsHostGetsAndDevicePuts) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[8]{};
  char remote[8] = "host";
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  ASSERT_EQ(channel->BatchGetSync(&op, 1, 2000), SUCCESS);
  ASSERT_EQ(ep->DeregisterMem(mem), SUCCESS);
  CommMem device{};
  device.type = COMM_MEM_TYPE_DEVICE;
  device.addr = local;
  device.size = sizeof(local);
  ASSERT_EQ(ep->RegisterMem("local", device, mem), SUCCESS);
  ASSERT_EQ(channel->BatchPutSync(&op, 1, 2000), SUCCESS);
  EXPECT_EQ(verbs->flush_created.load(), 0U);
  EXPECT_TRUE(verbs->flushed_devices.empty());
}
TEST_F(HostRoceUt, DeviceGetFlushPrecedesHbmFlagReadAndFailureStopsChannel) {
  constexpr uint16_t kPort = 26662;
  verbs->qp_capacity = 128;
  verbs->defer_copies = true;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, kPort, nullptr));
  char local[8]{};
  char remote[8] = "device";
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local, remote, sizeof(local), COMM_MEM_TYPE_DEVICE));
  verbs->check_flush = [&] { EXPECT_STREQ(local, remote); };
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  ASSERT_EQ(client.BatchGetSync(&op, 1, 2000), SUCCESS);
  {
    std::lock_guard<std::mutex> lock(verbs->mutex);
    ASSERT_EQ(verbs->flush_post_counts.size(), 1U);
    EXPECT_EQ(verbs->flush_post_counts[0], 2U);  // Flush runs right after 2 data WRs, before HBM flag read.
  }
  EXPECT_EQ(verbs->PostCount(), 4U);  // 2 data WRs + 2 trailing HBM flag WRs.

  // A failed flush must stop the channel and never post the trailing HBM completion-flag read.
  verbs->flush_result = FAILED;
  verbs->flush_close_result = FAILED;
  void *handle = nullptr;
  ASSERT_EQ(client.BatchGetAsync(&op, 1, &handle), SUCCESS);
  ASSERT_NE(handle, nullptr);
  HixlCompleteStatus status{};
  EXPECT_EQ(WaitAsyncStatus(client, handle, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_FAILED);
  EXPECT_EQ(verbs->PostCount(), 6U);  // Only the 2 data WRs were posted; no trailing flag read.
  EXPECT_EQ(client.BatchGetSync(&op, 1, 1000), FAILED);
  EXPECT_EQ(client.Destroy(), FAILED);
}
TEST_F(HostRoceUt, AsyncDeviceGetStalledFlushIsNonBlockingAndAbortsOnDisconnect) {
  constexpr uint16_t kPort = 26663;
  verbs->qp_capacity = 128;
  verbs->hold_flush_completions = true;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, kPort, nullptr));
  char local[8]{};
  char remote[8] = "device";
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local, remote, sizeof(local), COMM_MEM_TYPE_DEVICE));
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};

  void *handle = nullptr;
  const auto submit_start = std::chrono::steady_clock::now();
  ASSERT_EQ(client.BatchGetAsync(&op, 1, &handle), SUCCESS);
  ASSERT_NE(handle, nullptr);
  EXPECT_LT(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - submit_start).count(),
      500);

  EXPECT_EQ(verbs->flush_posted.load(), 0U);
  HixlCompleteStatus status{};
  ASSERT_EQ(client.QueryCompleteStatus(handle, &status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_WAITING);
  ASSERT_EQ(verbs->flush_posted.load(), 1U);
  EXPECT_EQ(verbs->PostCount(), 2U);  // The flag read follows the flush completion.

  // Destroy/Disconnect must abort immediately without deadlocking on the stalled flush and destroy flush QPs.
  const auto disconnect_start = std::chrono::steady_clock::now();
  EXPECT_EQ(client.Destroy(), SUCCESS);
  EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - disconnect_start)
                .count(),
            1000);
  EXPECT_EQ(verbs->flush_destroyed.load(), 1U);
}
TEST_F(HostRoceUt, DeviceGetSyncTimeoutDuringStalledFlushFailsDeterministically) {
  constexpr uint16_t kPort = 26664;
  verbs->qp_capacity = 128;
  verbs->hold_flush_completions = true;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, kPort, nullptr));
  char local[8]{};
  char remote[8] = "device";
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local, remote, sizeof(local), COMM_MEM_TYPE_DEVICE));
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};

  EXPECT_EQ(client.BatchGetSync(&op, 1, 30), TIMEOUT);
  EXPECT_EQ(verbs->flush_destroyed.load(), 1U);
  EXPECT_EQ(verbs->PostCount(), 2U);
}
class FlushContextAclStub : public llm::AclRuntimeStub {
 public:
  int32_t current_user_dev{1};
  int32_t last_created_user_dev{-1};
  uint32_t create_context_calls{0};

  aclError aclrtGetDevice(int32_t *device_id) override {
    if (device_id == nullptr) {
      return ACL_ERROR_INVALID_PARAM;
    }
    *device_id = current_user_dev;
    return ACL_SUCCESS;
  }

  aclError aclrtCreateContext(aclrtContext *context, int32_t device_id) override {
    ++create_context_calls;
    last_created_user_dev = device_id;
    return llm::AclRuntimeStub::aclrtCreateContext(context, device_id);
  }
};
TEST_F(HostRoceUt, FlushContextUsesAclUserDeviceIdDirectly) {
  FlushContextAclStub acl_stub;
  llm::AclRuntimeStub::Install(&acl_stub);
  ScopeGuard restore([&] { llm::AclRuntimeStub::UnInstall(&acl_stub); });

  void *ctx = nullptr;
  bool owns_context = false;
  EXPECT_EQ(ResolveHostRoceFlushContext(UINT32_MAX, ctx, owns_context), PARAM_INVALID);
  // Current context already belongs to user_device_id=1.
  ASSERT_EQ(ResolveHostRoceFlushContext(1U, ctx, owns_context), SUCCESS);
  EXPECT_NE(ctx, nullptr);
  EXPECT_FALSE(owns_context);
  EXPECT_EQ(acl_stub.create_context_calls, 0U);

  // When the current thread is on user_device_id=0, flush creates a context on user_device_id=1.
  acl_stub.current_user_dev = 0;
  void *created_ctx = nullptr;
  ASSERT_EQ(ResolveHostRoceFlushContext(1U, created_ctx, owns_context), SUCCESS);
  EXPECT_NE(created_ctx, nullptr);
  EXPECT_TRUE(owns_context);
  EXPECT_EQ(acl_stub.create_context_calls, 1U);
  EXPECT_EQ(acl_stub.last_created_user_dev, 1);
  EXPECT_EQ(aclrtDestroyContext(created_ctx), ACL_SUCCESS);
}
TEST_F(HostRoceUt, QueryCanRetireAnotherChannelsSharedFlush) {
  auto first = NewTransferChannel();
  auto second = NewTransferChannel();
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  char local[2][8]{};
  char remote[2][8] = {"first", "second"};
  MemHandle mem = nullptr;
  Memory(local[0], remote[0], sizeof(local[0]), mem, COMM_MEM_TYPE_DEVICE);
  Memory(local[1], remote[1], sizeof(local[1]), mem, COMM_MEM_TYPE_DEVICE);
  const HixlOneSideOpDesc op1{remote[0], local[0], sizeof(local[0])};
  const HixlOneSideOpDesc op2{remote[1], local[1], sizeof(local[1])};

  verbs->hold_flush_completions = true;
  void *first_handle = nullptr;
  ASSERT_EQ(first->BatchGetAsync(&op1, 1, &first_handle), SUCCESS);
  HixlCompleteStatus status{};
  ASSERT_EQ(first->QueryCompleteStatus(first_handle, &status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_WAITING);
  ASSERT_EQ(verbs->flush_posted.load(), 1U);

  void *second_handle = nullptr;
  ASSERT_EQ(second->BatchGetAsync(&op2, 1, &second_handle), SUCCESS);
  verbs->hold_flush_completions = false;
  ASSERT_EQ(WaitChannelAsync(second, second_handle, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  ASSERT_EQ(WaitChannelAsync(first, first_handle, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(verbs->flush_created.load(), 1U);
  EXPECT_EQ(verbs->flush_posted.load(), 2U);
}
// 创建 4 个通道，各自注册一段设备内存并完成一次读取
void PrepareFourDeviceChannels(HostRoceUt &self, std::vector<std::shared_ptr<HostRoceChannel>> &channels,
                               char (&local)[4][8], char (&remote)[4][8]) {
  for (auto &ch : channels) {
    ch = self.NewTransferChannel();
    ASSERT_NE(ch, nullptr);
  }
  for (size_t i = 0; i < 4U; ++i) {
    MemHandle mh = nullptr;
    self.Memory(local[i], remote[i], sizeof(local[i]), mh, COMM_MEM_TYPE_DEVICE);
  }
  for (size_t i = 0; i < 4U; ++i) {
    const HixlOneSideOpDesc op{remote[i], local[i], sizeof(local[i])};
    ASSERT_EQ(channels[i]->BatchGetSync(&op, 1, 2000), SUCCESS);
    EXPECT_STREQ(local[i], remote[i]);
  }
}
TEST_F(HostRoceUt, DeviceReusesLocalFlushAcrossChannelsAndIsolatesStalledDisconnect) {
  verbs->qp_capacity = 128;
  verbs->defer_copies = true;
  std::vector<std::shared_ptr<HostRoceChannel>> channels(4);
  char local[4][8]{};
  char remote[4][8] = {"dev-ch0", "dev-ch1", "dev-ch2", "dev-ch3"};
  ASSERT_NO_FATAL_FAILURE(PrepareFourDeviceChannels(*this, channels, local, remote));
  // Strictly 1 loopback flush QP pair per (NIC, memory_device), reused across all 4 channels.
  EXPECT_EQ(verbs->flush_created.load(), 1U);
  EXPECT_EQ(verbs->flushed_devices.size(), 4U);
  EXPECT_EQ(verbs->flush_destroyed.load(), 0U);

  // Disconnecting one idle channel keeps the device-level warm flush QP alive.
  ASSERT_EQ(channels[0]->Destroy(), SUCCESS);
  EXPECT_EQ(verbs->flush_destroyed.load(), 0U);
  std::fill(local[2], local[2] + sizeof(local[2]), 0);
  const HixlOneSideOpDesc op2{remote[2], local[2], sizeof(local[2])};
  ASSERT_EQ(channels[2]->BatchGetSync(&op2, 1, 2000), SUCCESS);
  EXPECT_STREQ(local[2], remote[2]);
  EXPECT_EQ(verbs->flush_created.load(), 1U);

  // Leave the shared flush pending, then disconnect its owner while another channel needs it.
  verbs->hold_flush_completions = true;
  const uint32_t posted_before = verbs->flush_posted.load();
  const HixlOneSideOpDesc op1{remote[1], local[1], sizeof(local[1])};
  void *h_stalled = nullptr;
  ASSERT_EQ(channels[1]->BatchGetAsync(&op1, 1, &h_stalled), SUCCESS);
  HixlCompleteStatus st{};
  ASSERT_EQ(channels[1]->QueryCompleteStatus(h_stalled, &st), SUCCESS);
  EXPECT_EQ(st, HIXL_COMPLETE_STATUS_WAITING);
  ASSERT_EQ(verbs->flush_posted.load(), posted_before + 1U);

  std::fill(local[2], local[2] + sizeof(local[2]), 0);
  void *h_peer = nullptr;
  ASSERT_EQ(channels[2]->BatchGetAsync(&op2, 1, &h_peer), SUCCESS);
  ASSERT_EQ(channels[2]->QueryCompleteStatus(h_peer, &st), SUCCESS);
  EXPECT_EQ(st, HIXL_COMPLETE_STATUS_WAITING);
  EXPECT_EQ(verbs->flush_posted.load(), posted_before + 1U);
  ASSERT_EQ(channels[1]->Destroy(), SUCCESS);
  EXPECT_EQ(verbs->flush_destroyed.load(), 1U);

  verbs->hold_flush_completions = false;
  ASSERT_EQ(WaitChannelAsync(channels[2], h_peer, st), SUCCESS);
  EXPECT_EQ(st, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_STREQ(local[2], remote[2]);
  EXPECT_EQ(verbs->flush_created.load(), 2U);

  // Destroying all remaining channels releases the device-level cached flush QP (zero device reference cycle).
  for (size_t i = 2; i < 4U; ++i) {
    EXPECT_EQ(channels[i]->Destroy(), SUCCESS);
  }
  EXPECT_EQ(verbs->flush_destroyed.load(), verbs->flush_created.load());
}
}  // namespace

}  // namespace hixl
