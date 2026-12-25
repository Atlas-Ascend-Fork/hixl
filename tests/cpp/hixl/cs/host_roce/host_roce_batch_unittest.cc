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
 * @file host_roce_batch_unittest.cc
 * @brief HostRoce 批量分段与读请求发送用例
 */

#include <gtest/gtest.h>
#include <algorithm>
#include <thread>
#include <cstdint>
#include <cstddef>
#include <vector>
#include <chrono>
#include <mutex>
#include <cstring>
#include "common/scope_guard.h"
#include "cs/host_roce/host_roce_test_helpers.h"

namespace hixl {

using namespace host_roce_test;

namespace {
TEST_F(HostRoceUt, SegmentsAndPartialPostingResumeWithoutDuplicates) {
  verbs->qp_capacity = 8;
  verbs->hold_completions = true;
  verbs->reject_once = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[] = "abcdefghijklmno";
  char remote[sizeof(local)]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  void *request = nullptr;
  ASSERT_EQ(channel->BatchPutAsync(&op, 1, &request), SUCCESS);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (verbs->PostCount() < 4U) {
    ASSERT_LT(std::chrono::steady_clock::now(), deadline);
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }
  EXPECT_EQ(verbs->PostCount(), 4U);
  EXPECT_NE(ep->DeregisterMem(mem), SUCCESS);
  verbs->hold_completions = false;
  HixlCompleteStatus status{};
  ASSERT_EQ(WaitChannelAsync(channel, request, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_STREQ(local, remote);
  const auto posts = verbs->PostsSnapshot();
  ASSERT_EQ(posts.size(), 6U);
  for (size_t i = 0; i < 4U; ++i) {
    EXPECT_EQ(posts[i].local, reinterpret_cast<uint64_t>(local) + i * 4);
    EXPECT_EQ(posts[i].id, i + 1);
  }
  EXPECT_EQ(ep->DeregisterMem(mem), SUCCESS);
  EXPECT_EQ(channel->QueryCompleteStatus(request, &status), PARAM_INVALID);
}
TEST_F(HostRoceUt, IndependentReadsUseBatchFenceAndWritesNeedNoDescriptorFence) {
  verbs->qp_capacity = 128;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[] = "abcdefghijklmno";
  char remote[sizeof(local)]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  const HixlOneSideOpDesc ops[] = {{remote, local, 7}, {remote + 7, local + 7, 5}};
  for (const bool read : {false, true}) {
    const auto start = verbs->PostCount();
    ASSERT_EQ(read ? channel->BatchGetSync(ops, 2, 2000) : channel->BatchPutSync(ops, 2, 2000), SUCCESS);
    const auto posts = verbs->PostsSnapshot();
    ASSERT_EQ(posts.size(), start + 6U);
    for (size_t i = 0; i < 4U; ++i) {
      EXPECT_EQ(posts[start + i].fence, read && i == 3U);
      EXPECT_TRUE(posts[start + i].signaled);
    }
    EXPECT_TRUE(posts[start + 4U].read);
    EXPECT_TRUE(posts[start + 4U].fence);
    EXPECT_TRUE(posts[start + 5U].read);
    EXPECT_TRUE(posts[start + 5U].fence);
  }
  const HixlOneSideOpDesc empty_op{nullptr, nullptr, 0};
  EXPECT_EQ(channel->BatchPutSync(&empty_op, 1, 1000), PARAM_INVALID);
}
TEST_F(HostRoceUt, OversizedDescriptorUsesBoundedSqSegmentsWithoutDuplicatePosts) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  verbs->defer_copies = true;
  char local[] = "abcdefghijklmnopqrs";
  char remote[sizeof(local)]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  ASSERT_EQ(channel->BatchPutSync(&op, 1, 2000), SUCCESS);
  const auto posts = verbs->PostsSnapshot();
  ASSERT_EQ(posts.size(), 7U);
  EXPECT_STREQ(local, remote);
  for (size_t i = 0; i < 5U; ++i) {
    EXPECT_TRUE(posts[i].signaled);
    EXPECT_EQ(posts[i].pending_before, i % 2);
    EXPECT_EQ(posts[i].local, reinterpret_cast<uint64_t>(local) + i * 4);
  }
  EXPECT_EQ(verbs->batch_sizes, (std::vector<size_t>{2, 2, 1, 2}));
}
TEST_F(HostRoceUt, DefaultSizedBatchUsesOnePostAndOneCompletionPerWr) {
  verbs->qp_capacity = 2048;
  verbs->defer_copies = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[4] = "abc";
  char remote[4]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  std::vector<HixlOneSideOpDesc> ops(1920, {remote, local, sizeof(local)});
  for (const bool read : {false, true}) {
    const auto first = verbs->PostCount();
    const auto completions = verbs->generated_completions.load();
    if (read) std::fill(local, local + sizeof(local), 0);
    ASSERT_EQ(read ? channel->BatchGetSync(ops.data(), ops.size(), 5000)
                   : channel->BatchPutSync(ops.data(), ops.size(), 5000),
              SUCCESS);
    const auto posts = verbs->PostsSnapshot();
    EXPECT_EQ(posts.size(), first + ops.size() + 2U);
    EXPECT_EQ(verbs->generated_completions.load(), completions + ops.size() + 2U);
    for (size_t i = 0; i < ops.size() + 2U; ++i) EXPECT_TRUE(posts[first + i].signaled);
  }
  EXPECT_EQ(verbs->batch_sizes, (std::vector<size_t>{1920, 2, 1920, 2}));
  EXPECT_EQ(verbs->batch_posted, verbs->batch_sizes);
  EXPECT_STREQ(local, remote);
}
TEST_F(HostRoceUt, SparsePageReadsUseTheQpReadWindow) {
  constexpr size_t pages = 16;
  constexpr size_t page_bytes = 144 * 1024;
  constexpr size_t stride = page_bytes + 64 * 1024;
  verbs->model_read_pipeline = true;
  verbs->qp_capacity = 128;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  dynamic_cast<HostRoceEndpoint *>(ep.get())->Device()->max_message_size = page_bytes;
  std::vector<char> local(pages * stride, 0), remote(pages * stride, 'x');
  MemHandle mem = nullptr;
  Memory(local.data(), remote.data(), local.size(), mem);
  std::vector<HixlOneSideOpDesc> ops;
  for (size_t i = 0; i < pages; ++i) ops.push_back({remote.data() + i * stride, local.data() + i * stride, page_bytes});
  ASSERT_EQ(channel->BatchGetSync(ops.data(), ops.size(), 5000), SUCCESS);
  for (size_t i = 0; i < pages; ++i) {
    EXPECT_EQ(std::memcmp(local.data() + i * stride, remote.data() + i * stride, page_bytes), 0);
    EXPECT_EQ(local[i * stride + page_bytes], 0);
  }
  EXPECT_GE(verbs->max_inflight_reads, 4U);
  EXPECT_LT(verbs->read_waves, pages / 2);
  EXPECT_EQ(verbs->generated_completions.load(), pages + 1U);
  const auto posts = verbs->PostsSnapshot();
  ASSERT_EQ(posts.size(), pages + 1U);
  const auto data_fences = std::count_if(posts.begin(), posts.begin() + pages, [](const auto &wr) { return wr.fence; });
  EXPECT_EQ(data_fences, 1);
  EXPECT_TRUE(posts[pages - 1U].fence);
  EXPECT_TRUE(posts[pages].fence);
  RecordProperty("max_inflight_reads", static_cast<int>(verbs->max_inflight_reads));
  RecordProperty("read_waves", verbs->read_waves);
  RecordProperty("fenced_wrs", static_cast<int>(data_fences));
}
TEST_F(HostRoceUt, OverlappingReadDestinationsKeepDescriptorOrder) {
  verbs->model_read_pipeline = true;
  verbs->qp_capacity = 128;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[17]{};
  char remote[] = "AAAABBBBCCCCDDDD";
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  const HixlOneSideOpDesc ops[] = {
      {remote, local, 4}, {remote + 4, local, 4}, {remote + 8, local + 4, 4}, {remote + 12, local + 8, 4}};
  ASSERT_EQ(channel->BatchGetSync(ops, 4, 2000), SUCCESS);
  EXPECT_EQ(std::memcmp(local, "BBBBCCCCDDDD", 12), 0);
}
TEST_F(HostRoceUt, AliasedReadSourcesAndDestinationsKeepDescriptorOrder) {
  verbs->model_read_pipeline = true;
  verbs->qp_capacity = 128;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char data[] = "AAAABBBBCCCCDDDD";
  MemHandle mem = nullptr;
  Memory(data, data, sizeof(data), mem);
  const HixlOneSideOpDesc ops[] = {{data, data + 4, 4},
                                   {data + 4, data + 8, 4},
                                   {data + 12, data + 4, 4},
                                   {data, data + 12, 4},
                                   {data + 8, data, 4}};
  ASSERT_EQ(channel->BatchGetSync(ops, 5, 2000), SUCCESS);
  EXPECT_EQ(std::memcmp(data, "AAAADDDDAAAAAAAA", 16), 0);
}
TEST_F(HostRoceUt, PendingReadRequestsKeepCrossRequestDependencies) {
  verbs->model_read_pipeline = true;
  verbs->qp_capacity = 128;
  verbs->hold_completions = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char data[] = "AAAABBBBCCCCDDDD";
  MemHandle mem = nullptr;
  Memory(data, data, sizeof(data), mem);
  const HixlOneSideOpDesc first{data, data + 4, 4};
  const HixlOneSideOpDesc second[] = {{data + 4, data + 8, 4}, {data, data + 12, 4}};
  void *first_handle = nullptr, *second_handle = nullptr;
  ASSERT_EQ(channel->BatchGetAsync(&first, 1, &first_handle), SUCCESS);
  ASSERT_EQ(channel->BatchGetAsync(second, 2, &second_handle), SUCCESS);
  verbs->hold_completions = false;
  HixlCompleteStatus status{};
  ASSERT_EQ(WaitChannelAsync(channel, second_handle, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  ASSERT_EQ(WaitChannelAsync(channel, first_handle, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(std::memcmp(data, "AAAAAAAAAAAAAAAA", 16), 0);
}
TEST_F(HostRoceUt, PartialBatchPostResumesFromFirstRejectedWrWithoutResendingData) {
  verbs->qp_capacity = 4;
  verbs->defer_copies = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[] = "abcdefghijklmno";
  char remote[sizeof(local)]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  verbs->reject_id_once = 3;
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  ASSERT_EQ(channel->BatchPutSync(&op, 1, 2000), SUCCESS);
  EXPECT_STREQ(local, remote);
  EXPECT_EQ(verbs->batch_sizes, (std::vector<size_t>{4, 2, 2}));
  EXPECT_EQ(verbs->batch_posted, (std::vector<size_t>{2, 2, 2}));
  const auto posts = verbs->PostsSnapshot();
  ASSERT_EQ(posts.size(), 6U);
  EXPECT_EQ(verbs->generated_completions.load(), 6U);
  for (size_t slice = 0; slice < 4U; ++slice) {
    EXPECT_EQ(posts[slice].size, 4U);
    EXPECT_TRUE(posts[slice].signaled);
    EXPECT_EQ(posts[slice].local, reinterpret_cast<uint64_t>(local) + slice * 4);
  }
  EXPECT_EQ(verbs->stopped.load(), 0U);
}
TEST_F(HostRoceUt, FatalPartialBatchPostStopsQpAndRetainsNoUserHandle) {
  verbs->qp_capacity = 8;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[] = "abcdefghijklmno";
  char remote[sizeof(local)]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  verbs->fail_id_once = 3;
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  void *handle = nullptr;
  EXPECT_EQ(channel->BatchPutAsync(&op, 1, &handle), FAILED);
  EXPECT_EQ(handle, nullptr);
  EXPECT_EQ(verbs->PostCount(), 2U);
  EXPECT_EQ(verbs->stopped.load(), 1U);
  EXPECT_EQ(channel->BatchPutAsync(&op, 1, &handle), FAILED);
  EXPECT_EQ(ep->DeregisterMem(mem), SUCCESS);
}
TEST_F(HostRoceUt, BatchLargerThanSqReusesEachCompletionWithoutDuplicatePosts) {
  verbs->qp_capacity = 3;
  verbs->poll_limit = 1;
  verbs->defer_copies = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[] = "abcdefghijklmnopqrstuvwxyz12345";
  char remote[sizeof(local)]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  std::vector<HixlOneSideOpDesc> ops;
  for (size_t i = 0; i < 8; ++i) ops.push_back({remote + i * 4, local + i * 4, 4});
  void *handle = nullptr;
  ASSERT_EQ(channel->BatchPutAsync(ops.data(), ops.size(), &handle), SUCCESS);
  EXPECT_EQ(verbs->PostCount(), ops.size());
  EXPECT_GE(verbs->polled_completions.load(), ops.size() - verbs->qp_capacity);
  HixlCompleteStatus status{};
  ASSERT_EQ(WaitChannelAsync(channel, handle, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_STREQ(local, remote);
  EXPECT_EQ(verbs->batch_sizes, (std::vector<size_t>{3, 1, 1, 1, 1, 1, 2}));
  EXPECT_EQ(verbs->generated_completions.load(), 10U);
  const auto posts = verbs->PostsSnapshot();
  ASSERT_EQ(posts.size(), 10U);
  for (size_t i = 0; i < 8U; ++i) {
    EXPECT_TRUE(posts[i].signaled);
    EXPECT_LT(posts[i].pending_before, verbs->qp_capacity);
    EXPECT_FALSE(posts[i].fence);
    EXPECT_EQ(posts[i].local, reinterpret_cast<uint64_t>(local) + i * 4);
  }
}
TEST_F(HostRoceUt, OutOfOrderReadCqesReclaimOnlyTheirOwnWrAndKeepMemoryPinned) {
  verbs->qp_capacity = 128;
  verbs->model_read_pipeline = true;
  verbs->poll_limit = 1;
  verbs->hold_completions = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[36]{};
  char remote[] = "AAAABBBBCCCCDDDDEEEEFFFFGGGGHHHHIIII";
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  std::vector<HixlOneSideOpDesc> ops;
  for (size_t i = 0; i < 9; ++i) ops.push_back({remote + i * 4, local + i * 4, 4});
  void *request = nullptr;
  ASSERT_EQ(channel->BatchGetAsync(ops.data(), ops.size(), &request), SUCCESS);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (verbs->PostCount() < ops.size()) {
    ASSERT_LT(std::chrono::steady_clock::now(), deadline);
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }
  HixlCompleteStatus status{};
  ASSERT_EQ(channel->QueryCompleteStatus(request, &status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_WAITING);
  EXPECT_NE(ep->DeregisterMem(mem), SUCCESS);
  verbs->hold_completions = false;
  ASSERT_EQ(WaitChannelAsync(channel, request, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(std::memcmp(local, remote, sizeof(local)), 0);
  EXPECT_EQ(verbs->generated_completions.load(), ops.size() + 2U);
  EXPECT_EQ(verbs->stopped.load(), 0U);
  EXPECT_EQ(ep->DeregisterMem(mem), SUCCESS);
}
TEST_F(HostRoceUt, ZeroTimeoutDrainsMoreThanTwoPollBatches) {
  verbs->qp_capacity = 128;
  verbs->hold_completions = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[4]{};
  char remote[4]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  std::vector<void *> handles(65);
  for (auto &handle : handles) ASSERT_EQ(channel->BatchPutAsync(&op, 1, &handle), SUCCESS);
  verbs->hold_completions = false;
  HixlCompleteStatus status{};
  EXPECT_EQ(WaitChannelAsync(channel, handles.back(), status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  for (size_t i = 0; i + 1 < handles.size(); ++i) {
    EXPECT_EQ(WaitChannelAsync(channel, handles[i], status), SUCCESS);
    EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  }
  EXPECT_EQ(verbs->stopped.load(), 0U);
}
TEST_F(HostRoceUt, BatchedPollAndFlatOutstandingTableHandleLargeOutOfOrderCompletionWaves) {
  constexpr uint16_t kPort = 26665;
  constexpr uint32_t kOps = 400;
  verbs->qp_capacity = 512;
  verbs->model_read_pipeline = true;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, kPort, nullptr));
  std::vector<char> local(kOps * 4U, 0);
  std::vector<char> remote(kOps * 4U, 0);
  for (size_t i = 0; i < remote.size(); ++i) {
    remote[i] = static_cast<char>('A' + (i % 26));
  }
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local.data(), remote.data(), local.size()));
  std::vector<HixlOneSideOpDesc> ops(kOps);
  for (uint32_t i = 0; i < kOps; ++i) {
    ops[i] = {remote.data() + i * 4U, local.data() + i * 4U, 4U};
  }
  void *handle = nullptr;
  ASSERT_EQ(client.BatchGetAsync(ops.data(), kOps, &handle), SUCCESS);
  HixlCompleteStatus status{};
  ASSERT_EQ(WaitAsyncStatus(client, handle, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(local, remote);
  EXPECT_EQ(verbs->polled_completions.load(), kOps + 2U);
}
TEST_F(HostRoceUt, SplitReadBatchesPipelineAcrossChunksWithSingleFinalFenceAndSingleFlush) {
  constexpr uint16_t kPort = 26666;
  verbs->qp_capacity = 128;
  verbs->defer_copies = true;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, kPort, "{\"transfer_config.max_transfer_count_per_batch\":2}"));
  char local[40]{};
  char remote[] = "0123456789abcdefghijklmnopqrstuvwxyz123";
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local, remote, sizeof(local), COMM_MEM_TYPE_DEVICE));

  std::vector<HixlOneSideOpDesc> ops;
  for (size_t i = 0; i < 5U; ++i) {
    ops.push_back({remote + i * 8U, local + i * 8U, 8U});
  }
  ASSERT_EQ(client.BatchGetSync(ops.data(), ops.size(), 2000), SUCCESS);
  EXPECT_EQ(std::memcmp(local, remote, sizeof(local)), 0);

  const auto posts = verbs->PostsSnapshot();
  ASSERT_EQ(posts.size(), 12U);
  {
    std::lock_guard<std::mutex> lock(verbs->mutex);
    EXPECT_EQ(verbs->batch_sizes, (std::vector<size_t>{4, 4, 2, 2}));
    ASSERT_EQ(verbs->flush_post_counts.size(), 1U);
    EXPECT_EQ(verbs->flush_post_counts[0], 10U);  // Single local flush after all 10 data WRs complete.
  }
  EXPECT_EQ(posts[4].pending_before, 4U);
  EXPECT_EQ(posts[8].pending_before, 8U);
  for (size_t i = 0; i < 9U; ++i) {
    EXPECT_FALSE(posts[i].fence);
    EXPECT_TRUE(posts[i].signaled);
  }
  EXPECT_TRUE(posts[9].fence);  // Final WQE of the Read request sets IBV_SEND_FENCE.
  EXPECT_EQ(posts[10].pending_before, 0U);
  EXPECT_TRUE(posts[10].fence);
  EXPECT_TRUE(posts[11].fence);

  // Overlapping Reads across the max_transfer_count_per_batch boundary still keep dependency fences.
  verbs->model_read_pipeline = true;
  std::fill(local, local + sizeof(local), 0);
  const HixlOneSideOpDesc overlapping[] = {
      {remote + 0U, local, 8U},
      {remote + 8U, local + 8U, 8U},
      {remote + 16U, local + 16U, 8U},
      {remote + 24U, local, 8U},  // Overlaps op[0] across the batch_size=2 boundary.
  };
  ASSERT_EQ(client.BatchGetSync(overlapping, 4U, 2000), SUCCESS);
  EXPECT_EQ(std::memcmp(local, remote + 24U, 8U), 0);
}
TEST_F(HostRoceUt, AsyncSubmitTimeoutCapsStalledQueueWait) {
  verbs->qp_capacity = 2;
  verbs->hold_completions = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  EXPECT_EQ(channel->async_submit_timeout_ms_, 20ULL * 60ULL * 1000ULL);
  channel->async_submit_timeout_ms_ = 30U;

  char local[] = "abcdefghijklmno";
  char remote[sizeof(local)]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  const HixlOneSideOpDesc op{remote, local, sizeof(local)};

  void *handle = nullptr;
  const auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(channel->BatchPutAsync(&op, 1, &handle), TIMEOUT);
  const auto elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  EXPECT_LT(elapsed_ms, 1000);
  EXPECT_EQ(handle, nullptr);
  EXPECT_TRUE(channel->async_handles_.empty());
  EXPECT_TRUE(channel->transfer_failure_latched_);
  EXPECT_EQ(channel->transfer_failure_status_, TIMEOUT);
  EXPECT_EQ(channel->BatchPutAsync(&op, 1, &handle), FAILED);
}
}  // namespace

}  // namespace hixl
