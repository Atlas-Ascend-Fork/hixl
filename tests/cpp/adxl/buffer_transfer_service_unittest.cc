/**
 * Copyright (c) 2025 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#define private public
#include "adxl/buffer_transfer_service.h"
#undef private

#include "adxl/comm_channel.h"
#include "depends/ascendcl/src/ascendcl_stub.h"
#include "depends/ctrl_msg_test_helper.h"

namespace adxl {
namespace {
constexpr char kChannelId[] = "buffer_transfer_service_test_channel";
constexpr int32_t kPeerRankId = 1;
constexpr uint64_t kWaitTimeoutMs = 500;
constexpr uint64_t kExpiredTimeoutUs = 1;

class ScopedRuntimeMockForBuffer {
 public:
  explicit ScopedRuntimeMockForBuffer(const std::shared_ptr<llm::AclRuntimeStub> &instance) {
    llm::AclRuntimeStub::SetInstance(instance);
  }

  ~ScopedRuntimeMockForBuffer() {
    llm::AclRuntimeStub::Reset();
  }

  ScopedRuntimeMockForBuffer(const ScopedRuntimeMockForBuffer &) = delete;
  ScopedRuntimeMockForBuffer &operator=(const ScopedRuntimeMockForBuffer &) = delete;
};

ChannelPtr CreateChannel() {
  ChannelInfo channel_info{};
  channel_info.channel_id = kChannelId;
  channel_info.local_rank_id = 0;
  channel_info.peer_rank_id = kPeerRankId;
  return std::make_shared<CommChannel>(channel_info);
}
}  // namespace

class BufferTransferServiceUTest : public ::testing::Test {
 protected:
  void SetUp() override {
    mock_runtime_ = std::make_shared<llm::AclRuntimeStub>();
    scoped_runtime_mock_ = std::make_unique<ScopedRuntimeMockForBuffer>(mock_runtime_);
    service_ = std::make_unique<BufferTransferService>(std::vector<llm::LlmMemPool *>{}, 1024);
    ASSERT_EQ(service_->Initialize(), SUCCESS);
  }

  void TearDown() override {
    if (service_ != nullptr) {
      service_->Finalize();
    }
    scoped_runtime_mock_.reset();
    test_runtime_.reset();
    mock_runtime_.reset();
  }

  void UseTestRuntime(const std::shared_ptr<llm::AclRuntimeStub> &runtime) {
    test_runtime_ = runtime;
    llm::AclRuntimeStub::SetInstance(test_runtime_);
  }

  template <typename Queue, typename Predicate>
  void WaitUntilQueueProcessed(std::mutex &mutex, Queue &queue, Predicate &&predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kWaitTimeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
      {
        std::lock_guard<std::mutex> lock(mutex);
        if (queue.empty() && predicate()) {
          return;
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::lock_guard<std::mutex> lock(mutex);
    EXPECT_TRUE(queue.empty());
    EXPECT_TRUE(predicate());
  }

  std::unique_ptr<BufferTransferService> service_;
  std::shared_ptr<llm::AclRuntimeStub> mock_runtime_;
  std::unique_ptr<ScopedRuntimeMockForBuffer> scoped_runtime_mock_;
  std::shared_ptr<llm::AclRuntimeStub> test_runtime_;
};

TEST(BufferTransferServiceTimeoutTest, LargeTimeoutConvertsWithoutSignedOverflow) {
  uint64_t timeout_us = 0U;
  constexpr int32_t kOverflowBoundaryMs = 2147484;
  ASSERT_EQ(BufferTransferService::CalcTimeoutUs(kOverflowBoundaryMs, timeout_us), SUCCESS);
  EXPECT_EQ(timeout_us, static_cast<uint64_t>(kOverflowBoundaryMs) * 1000ULL);
  ASSERT_EQ(BufferTransferService::CalcTimeoutUs(std::numeric_limits<int32_t>::max(), timeout_us), SUCCESS);
  EXPECT_EQ(timeout_us, static_cast<uint64_t>(std::numeric_limits<int32_t>::max()) * 1000ULL);
  EXPECT_EQ(BufferTransferService::CalcTimeoutUs(0, timeout_us), PARAM_INVALID);
  EXPECT_EQ(BufferTransferService::CalcTimeoutUs(-1, timeout_us), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, TransferEmptyOpsAcceptsOverflowBoundaryTimeout) {
  auto channel = CreateChannel();
  const std::vector<TransferOpDesc> op_descs;
  ASSERT_EQ(service_->Transfer(channel, TransferType::kWriteH2RH, op_descs, 2147484), SUCCESS);
  EXPECT_EQ(service_->Transfer(channel, TransferType::kWriteH2RH, op_descs, 0), PARAM_INVALID);
  EXPECT_EQ(service_->Transfer(channel, TransferType::kWriteH2RH, op_descs, -1), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, ProcessBufferReqSkipsFinalizedChannel) {
  auto channel = CreateChannel();
  ASSERT_EQ(channel->Finalize(), SUCCESS);

  BufferReq buffer_req{};
  buffer_req.transfer_type = TransferType::kWriteH2RH;
  buffer_req.timeout = 1000;

  ASSERT_EQ(service_->PushBufferReq(channel, buffer_req), SUCCESS);
  WaitUntilQueueProcessed(service_->buffer_req_mutex_, service_->buffer_req_queue_, []() { return true; });
}

TEST_F(BufferTransferServiceUTest, ProcessBufferReqSecondStepSkipsFinalizedChannel) {
  auto channel = CreateChannel();
  ASSERT_EQ(channel->Finalize(), SUCCESS);

  BufferReq buffer_req{};
  buffer_req.transfer_type = TransferType::kReadRH2H;
  buffer_req.timeout = 1000;

  ASSERT_EQ(service_->PushSecondStepReq(channel, buffer_req), SUCCESS);
  WaitUntilQueueProcessed(service_->buffer_second_step_mutex_, service_->buffer_second_step_queue_,
                          []() { return true; });
}

TEST_F(BufferTransferServiceUTest, ProcessBufferReqSecondStepReleasesExpiredRequest) {
  auto channel = CreateChannel();
  ASSERT_FALSE(channel->IsFinalized());

  BufferReq buffer_req{};
  buffer_req.transfer_type = TransferType::kReadRH2H;
  buffer_req.timeout = kExpiredTimeoutUs;
  buffer_req.recv_start_time = std::chrono::steady_clock::now() - std::chrono::milliseconds(1);

  {
    std::lock_guard<std::mutex> lock(service_->buffer_second_step_mutex_);
    service_->buffer_second_step_queue_.emplace(channel, buffer_req);
  }
  service_->buffer_second_step_cv_.notify_one();

  WaitUntilQueueProcessed(service_->buffer_second_step_mutex_, service_->buffer_second_step_queue_,
                          []() { return true; });
}

TEST_F(BufferTransferServiceUTest, ProcessCtrlMsgSkipsFinalizedChannel) {
  auto channel = CreateChannel();
  ASSERT_EQ(channel->Finalize(), SUCCESS);

  BufferReq buffer_req{};
  buffer_req.transfer_type = TransferType::kWriteH2RH;

  service_->PushCtrlMsg(channel, buffer_req);
  WaitUntilQueueProcessed(service_->buffer_ctrl_msg_mutex_, service_->buffer_ctrl_msg_queue_, []() { return true; });
}

TEST_F(BufferTransferServiceUTest, BuildBufferSliceAddrsSuccess) {
  constexpr uintptr_t kBaseAddr = 0x1000U;
  constexpr uint64_t kMaxTotalLen = 1024U;
  std::vector<size_t> buffer_lens = {256U, 256U};
  std::vector<uintptr_t> addrs;
  EXPECT_EQ(service_->BuildBufferSliceAddrs(kBaseAddr, buffer_lens, buffer_lens.size(), kMaxTotalLen, addrs), SUCCESS);
  ASSERT_EQ(addrs.size(), 2U);
  EXPECT_EQ(addrs[0], kBaseAddr);
  EXPECT_EQ(addrs[1], kBaseAddr + 256U);
}

TEST_F(BufferTransferServiceUTest, BuildBufferSliceAddrsRejectsAddressOverflow) {
  // A high base_addr plus accumulated offset must not wrap around the address space.
  // First slice: base_addr + 0 = base_addr (valid), accumulated becomes 256.
  // Second slice: base_addr + 256 wraps uintptr_t -> must be rejected.
  constexpr uintptr_t kHighBase = std::numeric_limits<uintptr_t>::max() - 128U;
  std::vector<size_t> buffer_lens = {256U, 256U};
  std::vector<uintptr_t> addrs;
  EXPECT_EQ(service_->BuildBufferSliceAddrs(kHighBase, buffer_lens, buffer_lens.size(), 1024U, addrs), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, BuildBufferSliceAddrsRejectsExceedingMaxTotalLen) {
  std::vector<size_t> buffer_lens = {2048U};
  std::vector<uintptr_t> addrs;
  EXPECT_EQ(service_->BuildBufferSliceAddrs(0x1000U, buffer_lens, buffer_lens.size(), 1024U, addrs), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, BuildBufferSliceAddrsUsesExplicitMaxTotalLen) {
  // BuildBufferSliceAddrs validates against the caller-supplied max_total_len parameter.
  std::vector<size_t> buffer_lens = {512U};
  std::vector<uintptr_t> addrs;
  EXPECT_EQ(service_->BuildBufferSliceAddrs(0x1000U, buffer_lens, buffer_lens.size(), 512U, addrs), SUCCESS);
  EXPECT_EQ(service_->BuildBufferSliceAddrs(0x1000U, buffer_lens, buffer_lens.size(), 256U, addrs), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, BuildBufferSliceAddrsRejectsCountExceedingLens) {
  std::vector<size_t> buffer_lens = {256U};
  std::vector<uintptr_t> addrs;
  EXPECT_EQ(service_->BuildBufferSliceAddrs(0x1000U, buffer_lens, 2U, 1024U, addrs), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferRespUnknownReqIdReturnsSuccess) {
  auto channel = CreateChannel();
  BufferResp resp{};
  resp.req_id = 99999U;
  resp.transfer_type = TransferType::kWriteH2RH;
  EXPECT_EQ(service_->HandleBufferResp(channel, resp), SUCCESS);
}

TEST_F(BufferTransferServiceUTest, HandleBufferRespRejectsExceedingBufferSize) {
  auto channel = CreateChannel();
  BufferResp resp{};
  resp.transfer_type = TransferType::kReadRH2H;
  resp.req_id = 42U;
  resp.timeout = 10000U;
  resp.buffer_addr = 0x2000U;
  resp.src_addrs = {0x3000U};
  resp.buffer_lens = {2048U};
  resp.total_buffer_len = 2048U;  // exceeds local buffer_size_ (1024)
  EXPECT_EQ(service_->ProcessBufferReadCopyResp(channel, resp), PARAM_INVALID);
}

namespace {
class CountingBatchRuntime : public llm::AclRuntimeStub {
 public:
  aclError aclrtMemcpyBatch(void **, size_t *, void **, size_t *, size_t, aclrtMemcpyBatchAttr *, size_t *, size_t,
                            size_t *fail_index) override {
    if (fail_index != nullptr) {
      *fail_index = 0U;
    }
    ++call_count;
    if (call_count == 1U && pause_first_batch) {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    return ACL_SUCCESS;
  }

  uint32_t call_count = 0U;
  bool pause_first_batch = false;
};

void FillCopySlices(size_t count, std::vector<uintptr_t> &src_addrs, std::vector<uintptr_t> &dst_addrs,
                    std::vector<size_t> &sizes) {
  src_addrs.assign(count, 0x1000U);
  dst_addrs.assign(count, 0x2000U);
  sizes.assign(count, 1U);
}
}  // namespace

TEST_F(BufferTransferServiceUTest, ProcessCopyRejectsBudgetBelowBatchFloor) {
  auto runtime = std::make_shared<CountingBatchRuntime>();
  UseTestRuntime(runtime);
  auto channel = CreateChannel();
  std::vector<uintptr_t> src_addrs;
  std::vector<uintptr_t> dst_addrs;
  std::vector<size_t> sizes;
  FillCopySlices(1U, src_addrs, dst_addrs, sizes);
  constexpr uint64_t kBelowFloorUs = 50000U;
  EXPECT_EQ(service_->ProcessCopy(channel, src_addrs, dst_addrs, sizes,
                                  std::make_pair(ACL_MEMCPY_HOST_TO_DEVICE, kBelowFloorUs)),
            TIMEOUT);
  EXPECT_EQ(runtime->call_count, 0U);
}

TEST_F(BufferTransferServiceUTest, ProcessCopyStopsWhenElapsedExceedsBatchFloor) {
  auto runtime = std::make_shared<CountingBatchRuntime>();
  runtime->pause_first_batch = true;
  UseTestRuntime(runtime);
  auto channel = CreateChannel();
  // One past kMemcpyBatchLimit so the second loop observes the first batch's elapsed time.
  constexpr size_t kTwoBatchSliceCount = 4097U;
  constexpr uint64_t kBudgetUs = 110000U;
  std::vector<uintptr_t> src_addrs;
  std::vector<uintptr_t> dst_addrs;
  std::vector<size_t> sizes;
  FillCopySlices(kTwoBatchSliceCount, src_addrs, dst_addrs, sizes);
  EXPECT_EQ(
      service_->ProcessCopy(channel, src_addrs, dst_addrs, sizes, std::make_pair(ACL_MEMCPY_HOST_TO_DEVICE, kBudgetUs)),
      TIMEOUT);
  EXPECT_EQ(runtime->call_count, 1U);
}

TEST_F(BufferTransferServiceUTest, PrepareServerCopyBufferCountsElapsedInMicroseconds) {
  constexpr size_t kServerPoolIndex = 1U;
  int dummy = 0;
  service_->buff_addr_idles_.resize(kServerPoolIndex + 1U);
  service_->buff_addr_idles_[kServerPoolIndex][&dummy] = true;
  BufferReq req{};
  constexpr uint64_t kBudgetUs = 3000U;
  req.timeout = kBudgetUs;
  const auto start = std::chrono::steady_clock::now() - std::chrono::milliseconds(5);
  uint64_t left_timeout = 0U;
  EXPECT_EQ(service_->PrepareServerCopyBuffer(req, true, left_timeout, start), TIMEOUT);
}

TEST_F(BufferTransferServiceUTest, ProcessCopyRejectsMismatchedDstSize) {
  auto channel = CreateChannel();
  std::vector<uintptr_t> src_addrs = {0x1000U};
  std::vector<uintptr_t> dst_addrs = {0x2000U, 0x3000U};
  std::vector<size_t> sizes = {64U};
  EXPECT_EQ(
      service_->ProcessCopy(channel, src_addrs, dst_addrs, sizes, std::make_pair(ACL_MEMCPY_HOST_TO_DEVICE, 10000U)),
      PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, ProcessCopyRejectsMismatchedSizes) {
  auto channel = CreateChannel();
  std::vector<uintptr_t> src_addrs = {0x1000U, 0x1100U};
  std::vector<uintptr_t> dst_addrs = {0x2000U, 0x2100U};
  std::vector<size_t> sizes = {64U};
  EXPECT_EQ(
      service_->ProcessCopy(channel, src_addrs, dst_addrs, sizes, std::make_pair(ACL_MEMCPY_HOST_TO_DEVICE, 10000U)),
      PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, ValidatePeerBufferReqAcceptsConsistentRequest) {
  BufferReq req{};
  req.transfer_type = TransferType::kWriteH2RH;
  req.buffer_addr = 0x2000U;
  req.dst_addrs = {0x1000U};
  req.buffer_lens = {256U};
  req.total_buffer_len = 256U;
  EXPECT_EQ(service_->ValidatePeerBufferReq(req), SUCCESS);
}

TEST_F(BufferTransferServiceUTest, ValidatePeerBufferReqRejectsNullAndOverflowRemoteRelayBufferAddr) {
  BufferReq null_relay{};
  null_relay.transfer_type = TransferType::kWriteH2RH;
  null_relay.buffer_addr = 0U;
  null_relay.dst_addrs = {0x1000U};
  null_relay.buffer_lens = {64U};
  null_relay.total_buffer_len = 64U;
  EXPECT_EQ(service_->ValidatePeerBufferReq(null_relay), PARAM_INVALID);

  BufferReq overflow_relay{};
  overflow_relay.transfer_type = TransferType::kWriteH2RH;
  overflow_relay.buffer_addr = std::numeric_limits<uintptr_t>::max() - 16U;
  overflow_relay.dst_addrs = {0x1000U};
  overflow_relay.buffer_lens = {64U};
  overflow_relay.total_buffer_len = 64U;
  EXPECT_EQ(service_->ValidatePeerBufferReq(overflow_relay), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferD2DAndCopyRejectUnownedServerRelayBuffer) {
  auto channel = CreateChannel();
  constexpr size_t kServerPoolIndex = 1U;
  void *owned_buf = reinterpret_cast<void *>(0x5000);
  void *unowned_buf = reinterpret_cast<void *>(0x6000);
  service_->buff_addr_idles_.resize(kServerPoolIndex + 1U);
  service_->buff_addr_idles_[kServerPoolIndex][owned_buf] = true;

  BufferReq read_req{};
  read_req.transfer_type = TransferType::kReadRH2H;
  read_req.timeout = 10000U;
  read_req.buffer_addr = 0x2000U;
  read_req.local_buffer_addr = reinterpret_cast<uintptr_t>(unowned_buf);
  read_req.dst_addrs = {0x1000U};
  read_req.buffer_lens = {64U};
  read_req.total_buffer_len = 64U;
  EXPECT_EQ(service_->HandleBufferD2D(channel, read_req), PARAM_INVALID);

  // Idle (not checked out) server relay buffer must also be rejected.
  read_req.local_buffer_addr = reinterpret_cast<uintptr_t>(owned_buf);
  EXPECT_EQ(service_->HandleBufferD2D(channel, read_req), PARAM_INVALID);

  BufferReq write_req{};
  write_req.transfer_type = TransferType::kWriteH2RH;
  write_req.timeout = 10000U;
  write_req.buffer_addr = 0x2000U;
  write_req.local_buffer_addr = reinterpret_cast<uintptr_t>(unowned_buf);
  write_req.dst_addrs = {0x1000U};
  write_req.buffer_lens = {64U};
  write_req.total_buffer_len = 64U;
  EXPECT_EQ(service_->HandleBufferCopy(channel, write_req), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferRespRejectsMissingContextAndUnownedClientBuffer) {
  auto channel = CreateChannel();
  void *fake_buf = reinterpret_cast<void *>(0x7000);
  service_->buff_addr_idles_.resize(1U);
  service_->buff_addr_idles_[0U][fake_buf] = false;
  service_->req_id_buffers_[99U].insert(fake_buf);

  BufferResp resp{};
  resp.req_id = 99U;
  resp.buffer_addr = reinterpret_cast<uintptr_t>(fake_buf);
  resp.transfer_type = TransferType::kWriteH2RH;
  resp.timeout = 10000U;
  // Without a recorded BufferReqContext, the response must be rejected and the buffer kept active.
  EXPECT_EQ(service_->HandleBufferResp(channel, resp), PARAM_INVALID);
  EXPECT_EQ(service_->req_id_buffers_[99U].count(fake_buf), 1U);
  EXPECT_FALSE(service_->buff_addr_idles_[0U][fake_buf]);

  // Even with a context, an unowned/idle client relay buffer must be rejected.
  service_->req_buffer_contexts_[{99U, fake_buf}] =
      BufferTransferService::BufferReqContext{channel, TransferType::kWriteH2RH, {}, {64U}, 64U};
  service_->buff_addr_idles_[0U][fake_buf] = true;
  EXPECT_EQ(service_->HandleBufferResp(channel, resp), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, PushBufferReqPerChannelIsolationAndPushBufferRespPreValidation) {
  // Use an unstarted instance so worker threads cannot drain queues concurrently with deterministic quota assertions.
  BufferTransferService svc({}, 1024);
  auto slow_channel = CreateChannel();
  ChannelInfo healthy_info{};
  healthy_info.channel_id = "healthy_channel";
  auto healthy_channel = std::make_shared<CommChannel>(healthy_info);
  constexpr uint64_t kTooLargeTimeoutUs = (static_cast<uint64_t>(std::numeric_limits<int32_t>::max()) + 1ULL) * 1000ULL;

  BufferReq bad_timeout_req{};
  bad_timeout_req.timeout = kTooLargeTimeoutUs;
  EXPECT_EQ(svc.PushBufferReq(slow_channel, bad_timeout_req), PARAM_INVALID);
  EXPECT_EQ(BufferTransferService::ClampTimeoutMs(kTooLargeTimeoutUs), std::numeric_limits<int32_t>::max());

  // Per-channel BufferReq quota isolates a flooding channel without blocking healthy channels.
  for (size_t i = 0U; i < 64U; ++i) {
    BufferReq req{};
    req.timeout = 10000U;
    EXPECT_EQ(svc.PushBufferReq(slow_channel, req), SUCCESS);
  }
  BufferReq overflow_req{};
  overflow_req.timeout = 10000U;
  EXPECT_EQ(svc.PushBufferReq(slow_channel, overflow_req), RESOURCE_EXHAUSTED);
  EXPECT_EQ(svc.PushBufferReq(healthy_channel, overflow_req), SUCCESS);

  // PushBufferResp rejects forged/untracked/overflow responses before enqueuing and accepts tracked ones once.
  BufferResp bad_timeout_resp{};
  bad_timeout_resp.timeout = kTooLargeTimeoutUs;
  EXPECT_EQ(svc.PushBufferResp(slow_channel, bad_timeout_resp), PARAM_INVALID);

  void *tracked_buf = reinterpret_cast<void *>(0x7400);
  svc.buff_addr_idles_.resize(1U);
  svc.buff_addr_idles_[0U][tracked_buf] = false;
  svc.req_id_buffers_[77U].insert(tracked_buf);
  svc.req_buffer_contexts_[{77U, tracked_buf}] =
      BufferTransferService::BufferReqContext{slow_channel, TransferType::kWriteH2RH, {}, {64U}, 64U};

  BufferResp forged_resp{};
  forged_resp.req_id = 77U;
  forged_resp.buffer_addr = reinterpret_cast<uintptr_t>(tracked_buf);
  forged_resp.transfer_type = TransferType::kWriteH2RH;
  forged_resp.timeout = 10000U;
  EXPECT_EQ(svc.PushBufferResp(healthy_channel, forged_resp), PARAM_INVALID);
  EXPECT_EQ(svc.PushBufferResp(slow_channel, forged_resp), SUCCESS);
  // Duplicate response for the same in-flight buffer is rejected before enqueue.
  EXPECT_EQ(svc.PushBufferResp(slow_channel, forged_resp), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferCopyRejectsExceedingBufferSize) {
  auto channel = CreateChannel();
  BufferReq req{};
  req.transfer_type = TransferType::kWriteH2RH;
  req.timeout = 10000U;
  req.dst_addrs = {0x1000U};
  req.buffer_lens = {2048U};
  req.total_buffer_len = 2048U;
  EXPECT_EQ(service_->HandleBufferCopy(channel, req), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferCopyRejectsMismatchedVectors) {
  auto channel = CreateChannel();
  BufferReq req{};
  req.transfer_type = TransferType::kWriteH2RH;
  req.timeout = 10000U;
  req.dst_addrs = {0x1000U, 0x2000U};
  req.buffer_lens = {256U};
  req.total_buffer_len = 0U;
  EXPECT_EQ(service_->HandleBufferCopy(channel, req), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferCopyRejectsTotalLenMismatch) {
  auto channel = CreateChannel();
  BufferReq req{};
  req.transfer_type = TransferType::kWriteH2RH;
  req.timeout = 10000U;
  req.dst_addrs = {0x1000U};
  req.buffer_lens = {256U};
  req.total_buffer_len = 0U;
  EXPECT_EQ(service_->HandleBufferCopy(channel, req), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferD2DRejectsInvalidTransferType) {
  auto channel = CreateChannel();
  BufferReq req{};
  req.transfer_type = TransferType::kEnd;
  req.timeout = 10000U;
  req.dst_addrs = {0x1000U};
  req.buffer_lens = {256U};
  req.total_buffer_len = 256U;
  EXPECT_EQ(service_->HandleBufferD2D(channel, req), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferD2DRejectsMismatchedVectors) {
  auto channel = CreateChannel();
  BufferReq req{};
  req.transfer_type = TransferType::kWriteH2RH;
  req.timeout = 10000U;
  req.dst_addrs = {0x1000U};
  req.buffer_lens = {128U, 128U};
  req.total_buffer_len = 256U;
  EXPECT_EQ(service_->HandleBufferD2D(channel, req), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferRespRejectsExceedingBufferSizeWithZeroTotal) {
  auto channel = CreateChannel();
  BufferResp resp{};
  resp.transfer_type = TransferType::kReadRH2H;
  resp.req_id = 42U;
  resp.timeout = 10000U;
  resp.buffer_addr = 0x2000U;
  resp.src_addrs = {0x3000U};
  resp.buffer_lens = {2048U};
  resp.total_buffer_len = 0U;
  EXPECT_EQ(service_->ProcessBufferReadCopyResp(channel, resp), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferRespRejectsTotalLenMismatch) {
  auto channel = CreateChannel();
  BufferResp resp{};
  resp.transfer_type = TransferType::kReadRH2H;
  resp.req_id = 42U;
  resp.timeout = 10000U;
  resp.buffer_addr = 0x2000U;
  resp.src_addrs = {0x3000U};
  resp.buffer_lens = {256U};
  resp.total_buffer_len = 512U;
  EXPECT_EQ(service_->ProcessBufferReadCopyResp(channel, resp), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, HandleBufferRespRejectsBufferLensOverflow) {
  auto channel = CreateChannel();
  BufferResp resp{};
  resp.transfer_type = TransferType::kReadRH2H;
  resp.req_id = 7U;
  resp.timeout = 10000U;
  resp.buffer_addr = 0x2000U;
  resp.src_addrs = {0x3000U, 0x4000U};
  resp.buffer_lens = {std::numeric_limits<size_t>::max(), 2U};
  resp.total_buffer_len = 0U;
  EXPECT_EQ(service_->ProcessBufferReadCopyResp(channel, resp), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, ValidatePeerBufferReqRejectsNullAndOverflowDstAddrs) {
  BufferReq null_req{};
  null_req.transfer_type = TransferType::kWriteH2RH;
  null_req.buffer_addr = 0x2000U;
  null_req.dst_addrs = {0U};
  null_req.buffer_lens = {64U};
  null_req.total_buffer_len = 64U;
  EXPECT_EQ(service_->ValidatePeerBufferReq(null_req), PARAM_INVALID);

  BufferReq overflow_req{};
  overflow_req.transfer_type = TransferType::kWriteH2RH;
  overflow_req.buffer_addr = 0x2000U;
  overflow_req.dst_addrs = {std::numeric_limits<uintptr_t>::max() - 16U};
  overflow_req.buffer_lens = {64U};
  overflow_req.total_buffer_len = 64U;
  EXPECT_EQ(service_->ValidatePeerBufferReq(overflow_req), PARAM_INVALID);
}

TEST_F(BufferTransferServiceUTest, ValidatePeerBufferReqRejectsDstOverlappingLocalRelayPool) {
  void *relay_buf = reinterpret_cast<void *>(0x10000);
  service_->buff_addr_idles_.resize(2U);
  service_->buff_addr_idles_[1U][relay_buf] = true;

  BufferReq overlap_req{};
  overlap_req.transfer_type = TransferType::kWriteH2RD;
  overlap_req.buffer_addr = 0x2000U;
  overlap_req.dst_addrs = {0x10000U + 128U};
  overlap_req.buffer_lens = {64U};
  overlap_req.total_buffer_len = 64U;
  EXPECT_EQ(service_->ValidatePeerBufferReq(overlap_req), PARAM_INVALID);

  overlap_req.dst_addrs = {0x20000U};
  EXPECT_EQ(service_->ValidatePeerBufferReq(overlap_req), SUCCESS);
}

TEST_F(BufferTransferServiceUTest, HandleBufferRespRejectsMismatchedChannelAndTransferType) {
  auto channel_a = CreateChannel();
  ChannelInfo other_info{};
  other_info.channel_id = "other_attacker_channel";
  auto channel_b = std::make_shared<CommChannel>(other_info);

  void *fake_buf = reinterpret_cast<void *>(0x4000);
  service_->buff_addr_idles_.resize(1U);
  service_->buff_addr_idles_[0U][fake_buf] = false;
  service_->req_id_buffers_[88U].insert(fake_buf);
  service_->req_buffer_contexts_[{88U, fake_buf}] =
      BufferTransferService::BufferReqContext{channel_a, TransferType::kWriteH2RH, {}, {64U}, 64U};

  BufferResp resp{};
  resp.req_id = 88U;
  resp.buffer_addr = reinterpret_cast<uintptr_t>(fake_buf);
  resp.transfer_type = TransferType::kWriteH2RH;
  resp.timeout = 10000U;

  // Cross-channel response must be rejected.
  EXPECT_EQ(service_->HandleBufferResp(channel_b, resp), PARAM_INVALID);
  EXPECT_EQ(service_->req_id_buffers_[88U].count(fake_buf), 1U);

  // Mismatched transfer_type on the same channel must be rejected.
  resp.transfer_type = TransferType::kReadRH2H;
  EXPECT_EQ(service_->HandleBufferResp(channel_a, resp), PARAM_INVALID);
  EXPECT_EQ(service_->req_id_buffers_[88U].count(fake_buf), 1U);

  // Matching channel and transfer_type succeeds and clears context.
  resp.transfer_type = TransferType::kWriteH2RH;
  EXPECT_EQ(service_->HandleBufferResp(channel_a, resp), SUCCESS);
  EXPECT_EQ(service_->req_id_buffers_[88U].count(fake_buf), 0U);
  EXPECT_EQ(service_->req_buffer_contexts_.count({88U, fake_buf}), 0U);
}

TEST_F(BufferTransferServiceUTest, TransferReturnsSendFailureWithoutWaitingTimeout) {
  void *fake_buf = reinterpret_cast<void *>(0x5000);
  service_->buff_addr_idles_.resize(1U);
  service_->buff_addr_idles_[0U][fake_buf] = true;

  auto channel = CreateChannel();
  const std::vector<TransferOpDesc> op_descs = {{0x1000U, 0x2000U, 64U}};
  const Status ret = service_->Transfer(channel, TransferType::kReadRH2H, op_descs, 1000);

  EXPECT_EQ(ret, FAILED);
  EXPECT_TRUE(service_->buff_addr_idles_[0U][fake_buf]);
  EXPECT_TRUE(service_->req_id_buffers_.empty());
  EXPECT_TRUE(service_->req_buffer_contexts_.empty());
}

TEST_F(BufferTransferServiceUTest, TransferLargeDataReturnsCopyFailureWithoutWaitingTimeout) {
  class FailingBatchRuntime : public llm::AclRuntimeStub {
   public:
    aclError aclrtMemcpyBatch(void **dsts, size_t *dest_max, void **srcs, size_t *sizes, size_t num_batches,
                              aclrtMemcpyBatchAttr *attrs, size_t *attrs_indexes, size_t num_attrs,
                              size_t *fail_index) override {
      (void)dsts;
      (void)dest_max;
      (void)srcs;
      (void)sizes;
      (void)num_batches;
      (void)attrs;
      (void)attrs_indexes;
      (void)num_attrs;
      if (fail_index != nullptr) {
        *fail_index = 0U;
      }
      return ACL_ERROR_RT_INTERNAL_ERROR;
    }
  };

  auto failing_runtime = std::make_shared<FailingBatchRuntime>();
  UseTestRuntime(failing_runtime);

  void *fake_buf = reinterpret_cast<void *>(0x6000);
  service_->buff_addr_idles_.resize(1U);
  service_->buff_addr_idles_[0U][fake_buf] = true;

  auto channel = CreateChannel();
  const std::vector<TransferOpDesc> op_descs = {{0x1000U, 0x2000U, 2048U}};
  const Status ret = service_->Transfer(channel, TransferType::kWriteH2RH, op_descs, 1000);

  EXPECT_EQ(ret, FAILED);
  EXPECT_TRUE(service_->buff_addr_idles_[0U][fake_buf]);
  EXPECT_TRUE(service_->req_id_buffers_.empty());
  EXPECT_TRUE(service_->req_buffer_contexts_.empty());
}

TEST_F(BufferTransferServiceUTest, CancelTrackedBufferSkipsReleaseWhenAlreadyCompleted) {
  void *fake_buf = reinterpret_cast<void *>(0x7000);
  service_->buff_addr_idles_.resize(1U);
  service_->buff_addr_idles_[0U][fake_buf] = false;
  service_->req_id_buffers_[99U] = {};

  service_->CancelTrackedBuffer(99U, fake_buf);
  EXPECT_FALSE(service_->buff_addr_idles_[0U][fake_buf]);
}

namespace {
class FailSecondCopyRuntime : public llm::AclRuntimeStub {
 public:
  aclError aclrtMemcpyBatch(void **dsts, size_t *dest_max, void **srcs, size_t *sizes, size_t num_batches,
                            aclrtMemcpyBatchAttr *attrs, size_t *attrs_indexes, size_t num_attrs,
                            size_t *fail_index) override {
    (void)dsts;
    (void)dest_max;
    (void)srcs;
    (void)sizes;
    (void)num_batches;
    (void)attrs;
    (void)attrs_indexes;
    (void)num_attrs;
    if (call_count.fetch_add(1U, std::memory_order_acq_rel) == 0U) {
      return ACL_SUCCESS;
    }
    if (fail_index != nullptr) {
      *fail_index = 0U;
    }
    second_failed.store(true, std::memory_order_release);
    return ACL_ERROR_RT_INTERNAL_ERROR;
  }

  std::atomic<uint32_t> call_count{0U};
  std::atomic<bool> second_failed{false};
};

struct PartialBatchContext {
  BufferTransferService *service;
  ChannelPtr channel;
  std::shared_ptr<FailSecondCopyRuntime> runtime;
  uint64_t req_id;
  void *buf1;
  void *buf2;
  std::atomic<bool> observed_sent_only{false};
  std::atomic<Status> resp_status{FAILED};
};

void *WaitForSingleTrackedBuffer(PartialBatchContext &ctx) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
  while (std::chrono::steady_clock::now() < deadline) {
    if (!ctx.runtime->second_failed.load(std::memory_order_acquire)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }
    std::lock_guard<std::mutex> req_lock(ctx.service->req_id_mutex_);
    const auto it = ctx.service->req_id_buffers_.find(ctx.req_id);
    if (it != ctx.service->req_id_buffers_.end() && it->second.size() == 1U) {
      void *sent_buf = *it->second.begin();
      void *unsent_buf = (sent_buf == ctx.buf1) ? ctx.buf2 : ctx.buf1;
      std::lock_guard<std::mutex> idle_lock(ctx.service->buff_idle_mutex_);
      const bool partial_ok =
          ctx.service->buff_addr_idles_[0U][unsent_buf] && !ctx.service->buff_addr_idles_[0U][sent_buf];
      ctx.observed_sent_only.store(partial_ok, std::memory_order_release);
      return sent_buf;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return nullptr;
}

void CompleteSentBatch(PartialBatchContext &ctx) {
  void *sent_buf = WaitForSingleTrackedBuffer(ctx);
  if (sent_buf == nullptr) {
    return;
  }
  BufferResp resp{};
  resp.req_id = ctx.req_id;
  resp.transfer_type = TransferType::kWriteH2RH;
  resp.buffer_addr = reinterpret_cast<uintptr_t>(sent_buf);
  ctx.resp_status.store(ctx.service->HandleBufferResp(ctx.channel, resp), std::memory_order_release);
}
}  // namespace

TEST_F(BufferTransferServiceUTest, TransferWaitsSentBatchWhenSubsequentBatchFails) {
  hixl::test::TlsOwner tls_owner;
  ASSERT_EQ(tls_owner.Initialize(), hixl::SUCCESS);
  std::array<int32_t, 2> fds{{-1, -1}};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()), 0);
  auto client_conn = hixl::CtrlMsgPluginTestAccess::Own(fds[0]);
  auto peer_conn = hixl::CtrlMsgPluginTestAccess::Own(fds[1]);
  ASSERT_NE(client_conn, nullptr);
  ASSERT_NE(peer_conn, nullptr);

  auto runtime = std::make_shared<FailSecondCopyRuntime>();
  UseTestRuntime(runtime);

  void *buf1 = reinterpret_cast<void *>(0x8000);
  void *buf2 = reinterpret_cast<void *>(0x9000);
  service_->buff_addr_idles_.resize(1U);
  service_->buff_addr_idles_[0U][buf1] = true;
  service_->buff_addr_idles_[0U][buf2] = true;

  auto channel = CreateChannel();
  ASSERT_EQ(channel->SetSocketNonBlocking(client_conn), SUCCESS);

  PartialBatchContext ctx{service_.get(), channel, runtime, service_->next_req_id_.load(), buf1, buf2};
  std::thread responder(CompleteSentBatch, std::ref(ctx));

  const std::vector<TransferOpDesc> op_descs = {{0x1000U, 0x2000U, 1024U}, {0x3000U, 0x4000U, 1024U}};
  const Status ret = service_->Transfer(channel, TransferType::kWriteH2RH, op_descs, 2000);
  responder.join();

  EXPECT_EQ(ret, FAILED);
  EXPECT_TRUE(ctx.observed_sent_only.load(std::memory_order_acquire));
  EXPECT_EQ(ctx.resp_status.load(std::memory_order_acquire), SUCCESS);
  EXPECT_TRUE(service_->buff_addr_idles_[0U][buf1]);
  EXPECT_TRUE(service_->buff_addr_idles_[0U][buf2]);
  EXPECT_TRUE(service_->req_id_buffers_.empty());
  EXPECT_TRUE(service_->req_buffer_contexts_.empty());
}
}  // namespace adxl
