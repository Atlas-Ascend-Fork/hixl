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
 * @file host_roce_host_flag_unittest.cc
 * @brief HostRoce 主机标志与完成等待用例
 */

#include <gtest/gtest.h>
#include <thread>
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <memory>
#include <chrono>
#include <mutex>
#include <cstring>
#include "common/scope_guard.h"
#include "depends/hccl/src/hccl_stub.h"
#include "slog_stub.h"
#include "cs/host_roce/host_roce_test_helpers.h"

namespace hixl {

using namespace host_roce_test;

namespace {
TEST_F(HostRoceUt, NativeHostRocePublishesHbmFlagWithoutTransferPool) {
  HixlCSServer server("127.0.0.1", 26642, NativeConfig());
  ScopeGuard cleanup([&] { (void)server.Finalize(); });
  const auto desc = NativeEndpoint();
  ASSERT_EQ(server.Initialize(&desc, 1), SUCCESS);
  const auto handles = server.endpoint_store_.GetAllEndpointHandles();
  ASSERT_EQ(handles.size(), 1U);
  const auto endpoint = server.endpoint_store_.GetEndpoint(handles[0]);
  ASSERT_NE(endpoint, nullptr);
  EXPECT_NE(dynamic_cast<HostRoceEndpoint *>(endpoint.get()), nullptr);
  EXPECT_NE(server.dev_trans_flag_, nullptr);
  EXPECT_EQ(server.host_trans_flag_, nullptr);
  EXPECT_EQ(server.device_id_, -1);
}
TEST_F(HostRoceUt, HcommHostRoceKeepsDefaultHostFlagWhenHixlBackendIsDisabled) {
  ResetTransferCounter();
  ResetMemRegRecord();
  ResetChannelCreateRecord();
  HixlCSServer server("127.0.0.1", 26643, GlobalConfig{});
  ScopeGuard cleanup([&] { (void)server.Finalize(); });
  const auto remote_ep = NativeEndpoint("127.0.0.2");
  ASSERT_EQ(server.Initialize(&remote_ep, 1), SUCCESS);
  char remote[8]{};
  CommMem remote_mem{COMM_MEM_TYPE_HOST, remote, sizeof(remote)};
  MemHandle server_mem = nullptr;
  ASSERT_EQ(server.RegisterMem("data", &remote_mem, &server_mem), SUCCESS);
  ASSERT_EQ(server.Listen(8), SUCCESS);

  HixlCSClient client;
  ScopeGuard destroy([&] { (void)client.Destroy(); });
  const auto local_ep = NativeEndpoint();
  HixlClientDesc desc{};
  desc.local_endpoint = &local_ep;
  desc.remote_endpoint = &remote_ep;
  desc.server_ip = "127.0.0.1";
  desc.server_port = 26643;
  HixlClientConfig config{};
  ASSERT_EQ(client.Create(&desc, &config), SUCCESS);
  ASSERT_EQ(client.Connect(3000), SUCCESS);

  CommMem *mems = nullptr;
  char **tags = nullptr;
  uint32_t count = 0;
  ASSERT_EQ(client.GetRemoteMem(&mems, &tags, &count, 1000), SUCCESS);
  bool saw_host_flag = false;
  for (uint32_t i = 0; i < count; ++i) {
    if (std::string(tags[i]) == "_hixl_builtin_host_trans_flag") {
      EXPECT_EQ(mems[i].type, COMM_MEM_TYPE_HOST);
      saw_host_flag = true;
    }
  }
  EXPECT_TRUE(saw_host_flag);

  char local[8] = "hcomm";
  CommMem local_mem{COMM_MEM_TYPE_HOST, local, sizeof(local)};
  MemHandle client_mem = nullptr;
  ASSERT_EQ(client.RegMem("local", &local_mem, &client_mem), SUCCESS);
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  void *handle = nullptr;
  ASSERT_EQ(client.BatchPutAsync(&op, 1, &handle), SUCCESS);
  EXPECT_NE(handle, nullptr);
  EXPECT_EQ(verbs->created, 0U);
  EXPECT_EQ(GetNbiCallCount(), 2U);
  EXPECT_EQ(GetFenceCallCount(), 1U);
}
// 26641 is reserved for the native Host RoCE HBM flag exchange test.
TEST_F(HostRoceUt, HostRocePutReadsTheServersDeviceFlag) {
  HixlCSServer server("127.0.0.1", 26641, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, 26641, nullptr));
  char local[8] = "put";
  char remote[8]{};
  ASSERT_NO_FATAL_FAILURE(
      RegisterPairMemory(server, client, local, remote, sizeof(local), COMM_MEM_TYPE_HOST, COMM_MEM_TYPE_DEVICE));
  CommMem *mems = nullptr;
  char **tags = nullptr;
  uint32_t count = 0;
  ASSERT_EQ(client.GetRemoteMem(&mems, &tags, &count, 1000), SUCCESS);
  void *remote_flag = nullptr;
  for (uint32_t i = 0; i < count; ++i) {
    EXPECT_STRNE(tags[i], "_hixl_builtin_host_trans_flag");
    if (std::string(tags[i]) == "_hixl_builtin_dev_trans_flag") {
      EXPECT_EQ(mems[i].type, COMM_MEM_TYPE_DEVICE);
      remote_flag = mems[i].addr;
    }
  }
  ASSERT_NE(remote_flag, nullptr);
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  ASSERT_EQ(client.BatchPutSync(&op, 1, 1000), SUCCESS);
  ASSERT_FALSE(verbs->posts.empty());
  EXPECT_TRUE(verbs->posts.back().read);
  const auto flag_base = reinterpret_cast<uint64_t>(remote_flag);
  uint64_t flag_bytes = 0;
  for (const auto &post : verbs->posts) {
    if (!post.read) continue;
    EXPECT_GE(post.remote, flag_base);
    EXPECT_LE(post.remote + post.size, flag_base + sizeof(uint64_t));
    flag_bytes += post.size;
  }
  EXPECT_EQ(flag_bytes, sizeof(uint64_t));
  EXPECT_STREQ(remote, local);
}
TEST_F(HostRoceUt, RemoteReadAfterWriteFlagMustBeDeviceMemory) {
  HixlMemStore store;
  GlobalConfig config;
  auto channel = std::make_shared<HostRoceChannel>(*ep);
  const ChannelContext context{ep.get(), -1, &config, &store, true};
  ASSERT_EQ(channel->Initialize(context), SUCCESS);
  uint64_t value = 1;
  CommMem flag{};
  flag.addr = &value;
  flag.size = sizeof(value);
  flag.type = COMM_MEM_TYPE_HOST;
  EXPECT_EQ(channel->SetRemoteMemInfo(flag), PARAM_INVALID);
  flag.type = COMM_MEM_TYPE_DEVICE;
  EXPECT_EQ(channel->SetRemoteMemInfo(flag), SUCCESS);
  EXPECT_EQ(channel->SetRemoteMemInfo(CommMem{}), SUCCESS);
}
TEST_F(HostRoceUt, CompletionErrorAndTimeoutStopQpBeforeReleasingMemory) {
  const char *completion_error_log = "wc_status=12, vendor_err=17";
  const char *timeout_log = "[HostRoce] Transfer deadline expired";
  auto logs = std::make_shared<llm::LogCaptureStub>();
  logs->AddCapturePattern(completion_error_log);
  logs->AddCapturePattern(timeout_log);
  llm::SlogStub::SetInstance(logs);
  ScopeGuard restore_logs([] { llm::SlogStub::SetInstance(nullptr); });

  char local[16]{};
  char remote[16]{};
  MemHandle mem = nullptr;
  Memory(local, remote, 16, mem);
  for (bool timeout : {false, true}) {
    auto channel = NewTransferChannel();
    ASSERT_NE(channel, nullptr);
    verbs->completion_error = timeout ? 0 : 12;  // IBV_WC_RETRY_EXC_ERR
    verbs->hold_completions = timeout;
    HixlOneSideOpDesc op{remote, local, 4};
    EXPECT_EQ(channel->BatchPutSync(&op, 1, 10), timeout ? TIMEOUT : FAILED);
    EXPECT_EQ(channel->BatchPutSync(&op, 1, 10), FAILED);
  }
  EXPECT_TRUE(logs->IsPatternCaptured(completion_error_log));
  EXPECT_TRUE(logs->IsPatternCaptured(timeout_log));
  EXPECT_EQ(verbs->stopped.load(), 2U);
  EXPECT_EQ(ep->DeregisterMem(mem), SUCCESS);
}
TEST_F(HostRoceUt, SyncDeadlinePollsQueuedDataCompletionError) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[4]{};
  char remote[4]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  verbs->completion_error = 12;  // IBV_WC_RETRY_EXC_ERR
  verbs->hold_completions = true;
  void *request = nullptr;
  ASSERT_EQ(channel->BatchPutAsync(&op, 1, &request), SUCCESS);
  ASSERT_EQ(verbs->polled_completions.load(), 0U);
  verbs->hold_completions = false;

  EXPECT_EQ(channel->BatchPutSync(&op, 1, 0), FAILED);
  EXPECT_EQ(verbs->polled_completions.load(), 1U);
  HixlCompleteStatus status{};
  EXPECT_EQ(channel->QueryCompleteStatus(request, &status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_FAILED);
  EXPECT_EQ(verbs->stopped.load(), 1U);
  EXPECT_EQ(ep->DeregisterMem(mem), SUCCESS);
}
// 数据批次连续进入 SQ：请求内部没有排空，也没有 fence
template <typename T>
void ExpectDataBatchesPipelinedWithoutFence(const std::vector<T> &posts) {
  ASSERT_EQ(posts.size(), 12U);
  for (size_t i = 0; i < 10U; ++i) {
    EXPECT_FALSE(posts[i].fence);
    EXPECT_TRUE(posts[i].signaled);
  }
  EXPECT_EQ(posts[4].pending_before, 4U);
  EXPECT_EQ(posts[8].pending_before, 8U);
}

// 只有末尾两次 HBM 完成标志的读取会等待全部数据 CQE 排空，并设置 IBV_SEND_FENCE
template <typename T>
void ExpectFlagReadsFencedAfterDrain(const std::vector<T> &posts) {
  EXPECT_EQ(posts[10].pending_before, 0U);
  EXPECT_TRUE(posts[10].fence);
  EXPECT_TRUE(posts[10].signaled);
  EXPECT_TRUE(posts[10].read);
  EXPECT_TRUE(posts[11].read);
  EXPECT_TRUE(posts[11].fence);
}
TEST_F(HostRoceUt, SplitBatchesDrainBeforeHostFlagReadAndQueryRequiresFlagValue) {
  verbs->qp_capacity = 128;
  verbs->defer_copies = true;
  HixlCSServer server("127.0.0.1", 26624, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, 26624, "{\"transfer_config.max_transfer_count_per_batch\":2}"));
  char local[] = "0123456789abcdefghijklmnopqrstuvwxyz123";
  char remote[sizeof(local)]{};
  RegisterPairMemory(server, client, local, remote, sizeof(remote));
  std::vector<HixlOneSideOpDesc> ops;
  for (size_t i = 0; i < 5; ++i) ops.push_back({remote + i * 8, local + i * 8, 8});
  ASSERT_NE(server.dev_trans_flag_, nullptr);
  EXPECT_EQ(*reinterpret_cast<uint64_t *>(server.dev_trans_flag_), 1ULL);
  // Keep the remote flag at 0 to distinguish the trailing CQE from completion.
  *reinterpret_cast<uint64_t *>(server.dev_trans_flag_) = 0ULL;
  void *handle = nullptr;
  ASSERT_EQ(client.BatchPutAsync(ops.data(), ops.size(), &handle), SUCCESS);
  EXPECT_EQ(verbs->PostCount(), 10U);
  EXPECT_EQ(verbs->polled_completions.load(), 0U);
  HixlCompleteStatus status{};
  ASSERT_EQ(client.QueryCompleteStatus(handle, &status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_WAITING);
  EXPECT_EQ(verbs->PostCount(), 12U);
  ASSERT_EQ(client.QueryCompleteStatus(handle, &status), SUCCESS);
  EXPECT_EQ(verbs->polled_completions.load(), 12U);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_WAITING);
  EXPECT_EQ(std::memcmp(local, remote, 40), 0);
  const auto posts = verbs->PostsSnapshot();
  {
    std::lock_guard<std::mutex> lock(verbs->mutex);
    EXPECT_EQ(verbs->batch_sizes, (std::vector<size_t>{4, 4, 2, 2}));
  }
  EXPECT_EQ(verbs->generated_completions.load(), 12U);
  // Intra-request data batches pipeline continuously into the SQ without draining or mid-request fences.
  ASSERT_NO_FATAL_FAILURE(ExpectDataBatchesPipelinedWithoutFence(posts));
  // Only the trailing HBM completion-flag read waits for all data CQEs to drain and sets IBV_SEND_FENCE.
  ExpectFlagReadsFencedAfterDrain(posts);
  auto *flag_address = reinterpret_cast<uint64_t *>(posts[10].local);
  EXPECT_EQ(__atomic_load_n(flag_address, __ATOMIC_ACQUIRE), 0ULL);
  __atomic_store_n(flag_address, 1ULL, __ATOMIC_RELEASE);
  EXPECT_EQ(WaitAsyncStatus(client, handle, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(client.QueryCompleteStatus(handle, &status), PARAM_INVALID);
}
TEST_F(HostRoceUt, HostFlagHandlesCanBeQueriedOutOfOrder) {
  verbs->qp_capacity = 128;
  verbs->defer_copies = true;
  HixlCSServer server("127.0.0.1", 26625, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, 26625, nullptr));
  char local[8] = "abc";
  char remote[8]{};
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local, remote, sizeof(local)));
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  void *first = nullptr, *second = nullptr;
  ASSERT_EQ(client.BatchPutAsync(&op, 1, &first), SUCCESS);
  ASSERT_EQ(client.BatchPutAsync(&op, 1, &second), SUCCESS);
  HixlCompleteStatus status{};
  EXPECT_EQ(WaitAsyncStatus(client, second, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(WaitAsyncStatus(client, first, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  void *next = nullptr;
  ASSERT_EQ(client.BatchPutAsync(&op, 1, &next), SUCCESS);
  EXPECT_NE(first, next);
  EXPECT_EQ(client.QueryCompleteStatus(first, &status), PARAM_INVALID);
  EXPECT_EQ(WaitAsyncStatus(client, next, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_STREQ(local, remote);
}
TEST_F(HostRoceUt, HostFlagReadErrorFailsSyncAndLatchesClientFailure) {
  verbs->qp_capacity = 128;
  HixlCSServer server("127.0.0.1", 26626, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, 26626, nullptr));
  char local[8] = "abc";
  char remote[8]{};
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local, remote, sizeof(local)));
  verbs->read_completion_error = 10;
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  EXPECT_EQ(client.BatchPutSync(&op, 1, 1000), FAILED);
  EXPECT_EQ(verbs->stopped, 1);
  EXPECT_EQ(client.BatchPutSync(&op, 1, 1000), FAILED);
}
TEST_F(HostRoceUt, SyncDeadlineCoversDataFenceAndHostFlagSubmission) {
  verbs->qp_capacity = 128;
  HixlCSServer server("127.0.0.1", 26627, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, 26627, nullptr));
  char local[8] = "abc";
  char remote[8]{};
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local, remote, sizeof(local)));
  verbs->delay_poll_ms = 20;
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  EXPECT_EQ(client.BatchPutSync(&op, 1, 5), TIMEOUT);
  EXPECT_EQ(verbs->stopped, 1);
  EXPECT_EQ(client.BatchPutSync(&op, 1, 1000), FAILED);
}
TEST_F(HostRoceUt, QueuedHostFlagCompletionWinsOverDeadline) {
  verbs->qp_capacity = 128;
  HixlCSServer server("127.0.0.1", 26628, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, 26628, nullptr));
  char local[8] = "abc";
  char remote[8]{};
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local, remote, sizeof(local)));
  // The flag read is accepted and its CQE is queued before the post call returns late.
  verbs->read_post_delay_ms = 20;
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  EXPECT_EQ(client.BatchPutSync(&op, 1, 5), SUCCESS);
  EXPECT_EQ(verbs->stopped, 0);
}
TEST_F(HostRoceUt, UnknownHandleQueryIsRejectedWithoutKillingQp) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[4] = "abc";
  char remote[4]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  ASSERT_EQ(channel->BatchPutSync(&op, 1, 2000), SUCCESS);
  EXPECT_EQ(verbs->stopped.load(), 0U);
  HixlCompleteStatus status{};
  EXPECT_EQ(channel->QueryCompleteStatus(reinterpret_cast<void *>(0x1), &status), PARAM_INVALID);
  EXPECT_EQ(verbs->stopped.load(), 0U);
  ASSERT_EQ(channel->BatchPutSync(&op, 1, 2000), SUCCESS);
  EXPECT_STREQ(local, remote);
  EXPECT_EQ(ep->DeregisterMem(mem), SUCCESS);
}
TEST_F(HostRoceUt, DelayedPollAsyncTransferCompletesWithoutKillingQp) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  verbs->delay_poll_ms = 20;
  char local[4] = "xyz";
  char remote[4]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  void *request = nullptr;
  ASSERT_EQ(channel->BatchPutAsync(&op, 1, &request), SUCCESS);
  ASSERT_NE(request, nullptr);
  HixlCompleteStatus status{};
  EXPECT_EQ(WaitChannelAsync(channel, request, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(verbs->stopped.load(), 0U);
  EXPECT_STREQ(local, remote);
  EXPECT_EQ(ep->DeregisterMem(mem), SUCCESS);
}
TEST_F(HostRoceUt, DestroyQuarantinesFlagStorageWhenFlagUnregFails) {
  auto retry_channel = NewTransferChannel();
  ASSERT_NE(retry_channel, nullptr);
  std::weak_ptr<uint64_t> weak_retry_flags = retry_channel->flag_storage_;
  ASSERT_FALSE(weak_retry_flags.expired());
  verbs->deregister_result = FAILED;
  ScopeGuard restore([&] { verbs->deregister_result = SUCCESS; });
  EXPECT_NE(retry_channel->Destroy(), SUCCESS);
  EXPECT_NE(retry_channel->flag_mem_handle_, nullptr);
  EXPECT_FALSE(weak_retry_flags.expired());
  verbs->deregister_result = SUCCESS;
  EXPECT_EQ(retry_channel->Destroy(), SUCCESS);
  EXPECT_EQ(retry_channel->flag_mem_handle_, nullptr);
  retry_channel.reset();
  EXPECT_TRUE(weak_retry_flags.expired());

  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  std::weak_ptr<uint64_t> weak_flags = channel->flag_storage_;
  ASSERT_FALSE(weak_flags.expired());
  verbs->deregister_result = FAILED;
  EXPECT_NE(channel->Destroy(), SUCCESS);
  EXPECT_NE(channel->flag_mem_handle_, nullptr);
  channel.reset();
  // Backing buffer must remain quarantined rather than freed while its MR deregistration failed.
  EXPECT_FALSE(weak_flags.expired());
}
TEST_F(HostRoceUt, SyncDeadlineDrainErrorSetsNotifyWaitersAndWakesConcurrentSync) {
  verbs->qp_capacity = 128;
  verbs->hold_completions = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[8] = "wake";
  char remote[8]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};

  Status ret_short = SUCCESS;
  Status ret_long = SUCCESS;
  const auto start = std::chrono::steady_clock::now();
  const auto wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  // Launch t_short first and wait until it is queued at async_queue_.front(), so it deterministically enters
  // kRunningFlag first and triggers DrainReady() error on its deadline.
  std::thread t_short([&] { ret_short = channel->DoBatchTransferSync(false, &op, 1, 60); });
  while (true) {
    {
      std::lock_guard<std::mutex> lock(channel->mutex_);
      if (channel->async_handles_.size() == 1U) {
        break;
      }
    }
    ASSERT_LT(std::chrono::steady_clock::now(), wait_deadline);
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }
  std::thread t_long([&] { ret_long = channel->DoBatchTransferSync(false, &op, 1, 5000); });
  while (true) {
    {
      std::lock_guard<std::mutex> lock(channel->mutex_);
      if (channel->async_handles_.size() == 2U) {
        break;
      }
    }
    ASSERT_LT(std::chrono::steady_clock::now(), wait_deadline);
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }
  verbs->read_post_delay_ms = 80;
  verbs->read_completion_error = 10;
  verbs->hold_completions = false;
  t_short.join();
  t_long.join();
  const auto elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  EXPECT_EQ(ret_short, FAILED);
  EXPECT_EQ(ret_long, FAILED);
  EXPECT_LT(elapsed_ms, 1000);
}
}  // namespace

}  // namespace hixl
