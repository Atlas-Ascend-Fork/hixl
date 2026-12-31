/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <cstdint>
#include <cstdlib>
#include <vector>
#include <cstddef>
#include <utility>
#include <memory>
#include "gtest/gtest.h"
#include "gmock/gmock.h"
#include "ascendcl_stub.h"
#include "depends/mmpa/src/mmpa_stub.h"
#include "depends/hccl/src/hccl_stub.h"
#include "depends/hccl/src/hccl_host_exception_stub.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "depends/ascend_hal/src/ascend_hal_stub.h"
#include "common/scope_guard.h"
#include "engine/test_mmpa_utils.h"
#include "hcomm/hcomm_res_defs.h"
#include "cs/resource/load_kernel.h"
#include "slog_stub.h"
#define private public
#define protected public
#include "cs/hixl_cs_client.h"
#include "cs/channel/channel.h"
#include "cs/channel/hcomm_device_channel.h"
#undef protected
#undef private
#include "cs/hixl_cs_client/hixl_cs_client_ub_test_helpers.h"

namespace hixl {

using namespace hixl_cs_client_ub_test;

// Counts how the device kernel is dispatched: launch v2 with device args must replace the per-kernel
// aclrtKernelArgsInit/Append/Finalize marshalling.
class LaunchV2CountingAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtLaunchKernelV2(aclrtFuncHandle func_handle, uint32_t num_blocks, const void *args_data,
                               size_t args_size, aclrtLaunchKernelCfg *cfg, aclrtStream stream) override {
    ++v2_count_;
    last_args_ = args_data;
    last_size_ = args_size;
    return llm::AclRuntimeStub::aclrtLaunchKernelV2(func_handle, num_blocks, args_data, args_size, cfg, stream);
  }

  aclError aclrtKernelArgsInit(aclrtFuncHandle func_handle, aclrtArgsHandle *args_handle) override {
    ++args_init_count_;
    return llm::AclRuntimeStub::aclrtKernelArgsInit(func_handle, args_handle);
  }

  uint32_t v2_count_{0U};
  uint32_t args_init_count_{0U};
  const void *last_args_{nullptr};
  size_t last_size_{0U};
};

TEST_F(HixlCSClientDeviceFixture, LaunchDeviceKernelUsesLaunchV2DeviceArgs) {
  auto &channel = DevChannel(cli_);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  if (channel.AcquireSharedSlot(slot) != SUCCESS) {
    GTEST_SKIP() << "TransferPool Acquire failed in UT env";
  }
  auto *stub = new LaunchV2CountingAclRuntimeStub();
  llm::AclRuntimeStub::Install(stub);

  DeviceCompleteHandle handle{};
  handle.magic = 0x55425548U;
  handle.shared_slot = slot;
  HixlOneSideOpParam param{};
  param.list_num = 1U;
  void *param_dev = reinterpret_cast<void *>(static_cast<uintptr_t>(0x12345678ULL));
  const Status ret = channel.LaunchDeviceKernel(false, handle, param, param_dev, WaitKind::kNone);

  const uint32_t v2_count = stub->v2_count_;
  const uint32_t args_init_count = stub->args_init_count_;
  const void *last_args = stub->last_args_;
  const size_t last_size = stub->last_size_;
  llm::AclRuntimeStub::UnInstall(stub);
  delete stub;

  handle.shared_slot.reset();
  channel.ReleaseSharedSlotRef(slot);

  ASSERT_EQ(ret, SUCCESS);
  EXPECT_EQ(v2_count, 1U);
  EXPECT_EQ(args_init_count, 0U);
  EXPECT_EQ(last_args, param_dev);
  EXPECT_EQ(last_size, sizeof(HixlOneSideOpParam));
}

TEST_F(HixlCSClientDeviceFixture, FlagBlockRegistrationFailureCanBeRetried) {
  UbDeviceChannel channel(*cli_.local_endpoint_);
  auto *pool = TransferPool::GetInstance(cli_.device_id_);
  ResetMemRegRecord();
  SetMemRegFailureOnCall(1U, HCCL_E_INTERNAL);
  EXPECT_NE(channel.RegisterFlagBlock(*pool), SUCCESS);
  EXPECT_EQ(channel.flag_mem_handle_, nullptr);
  ResetMemRegRecord();
  EXPECT_EQ(channel.RegisterFlagBlock(*pool), SUCCESS);
  EXPECT_NE(channel.flag_mem_handle_, nullptr);
  EXPECT_EQ(channel.Destroy(), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  ResetMemRegRecord();
}

TEST_F(HixlCSClientDeviceFixture, ResourceExhaustionDoesNotLatchAndAllowsRetry) {
  const auto desc = SetupBatchTransfer(false);
  auto *pool = TransferPool::GetInstance(cli_.device_id_);
  ASSERT_NE(pool, nullptr);
  std::vector<TransferPool::SlotHandle> held;
  TransferPool::SlotHandle slot{};
  while (pool->Acquire(&slot) == SUCCESS) {
    held.push_back(slot);
  }
  void *handle = nullptr;
  EXPECT_EQ(cli_.BatchPutSync(&desc, 1U, 100U), RESOURCE_EXHAUSTED);
  EXPECT_EQ(cli_.BatchPutAsync(&desc, 1U, &handle), RESOURCE_EXHAUSTED);
  EXPECT_EQ(handle, nullptr);
  EXPECT_FALSE(DevChannel(cli_).transfer_failure_latched_);
  EXPECT_EQ(DevChannel(cli_).transfer_failure_status_, SUCCESS);
  for (const auto &held_slot : held) {
    pool->Release(held_slot);
  }
  ASSERT_FALSE(held.empty());
  EXPECT_EQ(cli_.BatchPutSync(&desc, 1U, 100U), SUCCESS);
  EXPECT_EQ(cli_.BatchPutAsync(&desc, 1U, &handle), SUCCESS);
  EXPECT_NE(handle, nullptr);
}

TEST_F(HixlCSClientDeviceFixture, BatchPutDeviceSyncUsesStreamSyncNoMemcpy) {
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillOnce(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, testing::_, testing::_, testing::_, testing::_, testing::_))
      .Times(0);
  const Status ret = cli_.BatchPutSync(&desc, 1, 100U);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_TRUE(DevChannel(cli_).pending_device_handles_.empty());
}

TEST_F(HixlCSClientDeviceFixture, BatchPutDeviceSyncStreamSyncTimeoutAbortsSlot) {
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillOnce(testing::Return(ACL_ERROR_RT_STREAM_SYNC_TIMEOUT))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtNotifyBatchReset(testing::NotNull(), testing::Eq(static_cast<size_t>(1U))))
      .WillOnce(testing::Return(ACL_SUCCESS));
  const Status ret = cli_.BatchPutSync(&desc, 1, 100U);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  EXPECT_EQ(ret, TIMEOUT);
  EXPECT_TRUE(DevChannel(cli_).pending_device_handles_.empty());
  EXPECT_FALSE(DevChannel(cli_).abort_active_slot_);
  ExpectFreeSlotsAreUnique(cli_.device_id_);
}

TEST_F(HixlCSClientDeviceFixture, AbortRequestedSlotStaysOwnedUntilLastRef) {
  auto &ch = DevChannel(cli_);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  if (ch.AcquireSharedSlot(slot) != SUCCESS) {
    GTEST_SKIP() << "TransferPool Acquire failed in UT env";
  }
  ch.abort_active_slot_ = true;

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtNotifyBatchReset(testing::NotNull(), testing::Eq(static_cast<size_t>(1U))))
      .Times(1)
      .WillRepeatedly(testing::Return(ACL_SUCCESS));

  auto extra_ref = ch.active_slot_;
  ch.ReleaseSharedSlotRef(slot);
  EXPECT_NE(ch.active_slot_.get(), nullptr);
  EXPECT_TRUE(ch.abort_active_slot_);

  ch.ReleaseSharedSlotRef(extra_ref);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(ch.active_slot_.get(), nullptr);
  EXPECT_FALSE(ch.abort_active_slot_);
  ExpectFreeSlotsAreUnique(cli_.device_id_);
}

TEST_F(HixlCSClientDeviceFixture, PendingActiveSlotIsAbortedOnce) {
  auto &ch = DevChannel(cli_);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  if (ch.AcquireSharedSlot(slot) != SUCCESS) {
    GTEST_SKIP() << "TransferPool Acquire failed in UT env";
  }
  auto *handle = new DeviceCompleteHandle();
  handle->magic = 0x55425548U;
  handle->shared_slot = ch.active_slot_;
  handle->host_flag = nullptr;
  ch.pending_device_handles_.insert(handle);
  slot.reset();

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtNotifyBatchReset(testing::NotNull(), testing::Eq(static_cast<size_t>(1U))))
      .Times(1)
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  ch.AbortAllPendingDeviceHandles();
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_TRUE(ch.pending_device_handles_.empty());
  EXPECT_EQ(ch.active_slot_.get(), nullptr);
  EXPECT_FALSE(ch.abort_active_slot_);
  ExpectFreeSlotsAreUnique(cli_.device_id_);
}

namespace {
// Handle of one pending transfer on the channel's active slot. With kernel arguments it owns one pooled
// kernel argument buffer, like a handle whose kernels were launched; without them it mirrors a transfer that
// failed before its first launch.
DeviceCompleteHandle *NewKernelArgsHandle(HcommDeviceChannel &ch, TransferKernelArgsPool &pool, bool with_args = true) {
  auto *handle = new DeviceCompleteHandle();
  handle->magic = 0x55425548U;
  handle->shared_slot = ch.active_slot_;
  handle->host_flag = nullptr;
  if (with_args) {
    HixlOneSideOpDesc desc{};
    desc.len = 8U;
    HixlOneSideOpParam param{};
    param.list_num = 1U;
    TransferKernelArgsBuffer args{};
    void *param_dev = nullptr;
    EXPECT_EQ(pool.Acquire(&desc, 1U, param, args, param_dev), SUCCESS);
    handle->kernel_args.push_back(std::move(args));
  }
  ch.pending_device_handles_.insert(handle);
  return handle;
}
// aclrtStreamAbort fails for the first "failures" calls and succeeds afterwards; every call is counted.
void ExpectStreamAbort(MockAclRuntimeStub &mock_acl, uint32_t &abort_count, uint32_t failures) {
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtNotifyBatchReset(testing::NotNull(), testing::Eq(static_cast<size_t>(1U))))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtStreamAbort(testing::_))
      .WillRepeatedly(testing::Invoke([&abort_count, failures](aclrtStream) {
        ++abort_count;
        return abort_count <= failures ? ACL_ERROR_FAILURE : ACL_SUCCESS;
      }));
}
}  // namespace

// A failed handle that shares its slot with another pending handle must stop the slot stream before its kernel
// arguments go back to the pool; otherwise a live kernel could read a buffer that the next transfer reuses.
TEST_F(HixlCSClientDeviceFixture, FailedSharedHandleAbortsStreamBeforeReturningKernelArgs) {
  auto &ch = DevChannel(cli_);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  if (ch.AcquireSharedSlot(slot) != SUCCESS) {
    GTEST_SKIP() << "TransferPool Acquire failed in UT env";
  }
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  const uint32_t borrowed_before = BorrowedSlotCount(*pool);
  DeviceCompleteHandle *failed = NewKernelArgsHandle(ch, *pool);
  DeviceCompleteHandle *other = NewKernelArgsHandle(ch, *pool);
  slot.reset();
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before + 2U);
  // The failure route latches on the channel before it releases the handle.
  ch.transfer_failure_latched_ = true;

  uint32_t abort_count = 0U;
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  ExpectStreamAbort(mock_acl, abort_count, 0U);

  EXPECT_EQ(ch.ReleaseDevCompleteHandle(failed), SUCCESS);
  // The slot is still owned by the other handle, yet its stream is already stopped and the buffer is back.
  EXPECT_NE(ch.active_slot_.get(), nullptr);
  EXPECT_EQ(abort_count, 1U);
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before + 1U);
  EXPECT_TRUE(ch.quarantined_kernel_args_.empty());
  EXPECT_EQ(ch.pending_device_handles_.size(), 1U);

  // The last reference tears the slot down without aborting the same stream a second time.
  EXPECT_EQ(ch.ReleaseDevCompleteHandle(other), SUCCESS);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(abort_count, 1U);
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before);
  EXPECT_TRUE(ch.pending_device_handles_.empty());
  EXPECT_EQ(ch.active_slot_.get(), nullptr);
  ExpectFreeSlotsAreUnique(cli_.device_id_);
}

// When the stream abort fails, the stream may still run the kernel, so the buffers stay out of the pool
// until the slot teardown stops the stream.
TEST_F(HixlCSClientDeviceFixture, FailedStreamAbortKeepsKernelArgsUntilSlotTeardown) {
  auto &ch = DevChannel(cli_);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  if (ch.AcquireSharedSlot(slot) != SUCCESS) {
    GTEST_SKIP() << "TransferPool Acquire failed in UT env";
  }
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  const uint32_t borrowed_before = BorrowedSlotCount(*pool);
  DeviceCompleteHandle *failed = NewKernelArgsHandle(ch, *pool);
  DeviceCompleteHandle *other = NewKernelArgsHandle(ch, *pool);
  slot.reset();
  ch.transfer_failure_latched_ = true;

  uint32_t abort_count = 0U;
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  ExpectStreamAbort(mock_acl, abort_count, 1U);

  EXPECT_EQ(ch.ReleaseDevCompleteHandle(failed), SUCCESS);
  EXPECT_EQ(abort_count, 1U);
  EXPECT_NE(ch.active_slot_.get(), nullptr);
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before + 2U);
  EXPECT_EQ(ch.quarantined_kernel_args_.size(), 1U);

  // The last reference tears the slot down; its abort succeeds now and the parked buffer goes back with it.
  EXPECT_EQ(ch.ReleaseDevCompleteHandle(other), SUCCESS);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(abort_count, 2U);
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before);
  EXPECT_TRUE(ch.quarantined_kernel_args_.empty());
  EXPECT_EQ(ch.active_slot_.get(), nullptr);
}

// A later release on the still shared slot retries the abort; once it succeeds the stream is stopped and
// the buffers parked earlier go back together with the ones of that handle.
TEST_F(HixlCSClientDeviceFixture, QuarantinedKernelArgsReturnWhenLaterReleaseStopsStream) {
  auto &ch = DevChannel(cli_);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  if (ch.AcquireSharedSlot(slot) != SUCCESS) {
    GTEST_SKIP() << "TransferPool Acquire failed in UT env";
  }
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  const uint32_t borrowed_before = BorrowedSlotCount(*pool);
  DeviceCompleteHandle *first = NewKernelArgsHandle(ch, *pool);
  DeviceCompleteHandle *second = NewKernelArgsHandle(ch, *pool);
  DeviceCompleteHandle *last = NewKernelArgsHandle(ch, *pool);
  slot.reset();
  ch.transfer_failure_latched_ = true;

  uint32_t abort_count = 0U;
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  ExpectStreamAbort(mock_acl, abort_count, 1U);

  EXPECT_EQ(ch.ReleaseDevCompleteHandle(first), SUCCESS);
  EXPECT_EQ(abort_count, 1U);
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before + 3U);
  EXPECT_EQ(ch.quarantined_kernel_args_.size(), 1U);

  EXPECT_EQ(ch.ReleaseDevCompleteHandle(second), SUCCESS);
  EXPECT_EQ(abort_count, 2U);
  EXPECT_NE(ch.active_slot_.get(), nullptr);
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before + 1U);
  EXPECT_TRUE(ch.quarantined_kernel_args_.empty());

  // The stream was aborted already, so the teardown of the last reference does not abort it again.
  EXPECT_EQ(ch.ReleaseDevCompleteHandle(last), SUCCESS);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(abort_count, 2U);
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before);
  EXPECT_EQ(ch.active_slot_.get(), nullptr);
}

// Destroy is the last resort: whatever is still parked when the active slot is gone goes back to the pool.
TEST_F(HixlCSClientDeviceFixture, DestroyReturnsQuarantinedKernelArgs) {
  auto &ch = DevChannel(cli_);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  if (ch.AcquireSharedSlot(slot) != SUCCESS) {
    GTEST_SKIP() << "TransferPool Acquire failed in UT env";
  }
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  const uint32_t borrowed_before = BorrowedSlotCount(*pool);
  NewKernelArgsHandle(ch, *pool);
  NewKernelArgsHandle(ch, *pool);
  slot.reset();
  ch.transfer_failure_latched_ = true;

  // Both explicit aborts of the two releases fail; only the abort of the slot teardown succeeds.
  uint32_t abort_count = 0U;
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  ExpectStreamAbort(mock_acl, abort_count, 2U);

  EXPECT_EQ(ch.Destroy(), SUCCESS);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(abort_count, 3U);
  EXPECT_TRUE(ch.quarantined_kernel_args_.empty());
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before);
}

// A handle that failed before it launched anything still stops the shared stream: the kernels of the other
// handles are obsolete once the channel has failed.
TEST_F(HixlCSClientDeviceFixture, FailedHandleWithoutKernelArgsStillStopsSharedStream) {
  auto &ch = DevChannel(cli_);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  if (ch.AcquireSharedSlot(slot) != SUCCESS) {
    GTEST_SKIP() << "TransferPool Acquire failed in UT env";
  }
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  const uint32_t borrowed_before = BorrowedSlotCount(*pool);
  DeviceCompleteHandle *failed = NewKernelArgsHandle(ch, *pool, false);
  DeviceCompleteHandle *other = NewKernelArgsHandle(ch, *pool);
  slot.reset();
  ch.transfer_failure_latched_ = true;

  uint32_t abort_count = 0U;
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  ExpectStreamAbort(mock_acl, abort_count, 0U);

  EXPECT_EQ(ch.ReleaseDevCompleteHandle(failed), SUCCESS);
  EXPECT_EQ(abort_count, 1U);
  EXPECT_NE(ch.active_slot_.get(), nullptr);
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before + 1U);
  EXPECT_TRUE(ch.quarantined_kernel_args_.empty());

  // The stream is stopped already, so the last reference neither aborts again nor parks anything.
  EXPECT_EQ(ch.ReleaseDevCompleteHandle(other), SUCCESS);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(abort_count, 1U);
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before);
  EXPECT_EQ(ch.active_slot_.get(), nullptr);
}

TEST_F(HixlCSClientDeviceFixture, LatchRuntimeErrorsRejectsSubsequentTransfers) {
  const auto desc = SetupBatchTransfer(false);
  auto &channel = DevChannel(cli_);
  EXPECT_EQ(channel.LatchTransferFailureIfNeeded(SUCCESS), SUCCESS);
  EXPECT_FALSE(channel.transfer_failure_latched_);
  for (const Status ret : {503900U, 103901U, 507001U, 507018U, 507901U}) {
    channel.transfer_failure_latched_ = false;
    channel.transfer_failure_status_ = SUCCESS;
    EXPECT_EQ(channel.LatchTransferFailureIfNeeded(ret), ret);
    EXPECT_TRUE(channel.transfer_failure_latched_);
    EXPECT_EQ(channel.LatchTransferFailureIfNeeded(PARAM_INVALID), PARAM_INVALID);
    EXPECT_EQ(channel.LatchTransferFailureIfNeeded(RESOURCE_EXHAUSTED), RESOURCE_EXHAUSTED);
    EXPECT_TRUE(channel.transfer_failure_latched_);
    EXPECT_EQ(channel.transfer_failure_status_, ret);
    void *handle = nullptr;
    EXPECT_EQ(cli_.BatchPutSync(&desc, 1U, 100U), FAILED);
    EXPECT_EQ(cli_.BatchGetSync(&desc, 1U, 100U), FAILED);
    EXPECT_EQ(cli_.BatchPutAsync(&desc, 1U, &handle), FAILED);
    EXPECT_EQ(cli_.BatchGetAsync(&desc, 1U, &handle), FAILED);
  }
}

TEST_F(HixlCSClientDeviceFixture, BatchPutDeviceSyncFailureLatchesClient) {
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  uint32_t sync_call_count = 0U;
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillRepeatedly(testing::Invoke([&sync_call_count](aclrtStream, int32_t) {
        ++sync_call_count;
        return ACL_ERROR_RT_STREAM_SYNC_TIMEOUT;
      }));
  EXPECT_CALL(mock_acl, aclrtNotifyBatchReset(testing::NotNull(), testing::Eq(static_cast<size_t>(1U))))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));

  const Status first_ret = cli_.BatchPutSync(&desc, 1, 100U);
  EXPECT_EQ(first_ret, TIMEOUT);
  EXPECT_GT(sync_call_count, 0U);
  const uint32_t sync_call_count_after_first = sync_call_count;

  const Status second_ret = cli_.BatchPutSync(&desc, 1, 100U);
  EXPECT_EQ(second_ret, FAILED);
  EXPECT_EQ(sync_call_count, sync_call_count_after_first);

  llm::AclRuntimeStub::UnInstall(&mock_acl);
  EXPECT_TRUE(DevChannel(cli_).pending_device_handles_.empty());
}

TEST_F(HixlCSClientDeviceFixture, BatchPutDeviceSyncLaunchFailAbortsSlot) {
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(static_cast<aclError>(FAILED)));
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtNotifyBatchReset(testing::NotNull(), testing::Eq(static_cast<size_t>(1U))))
      .Times(1)
      .WillRepeatedly(testing::Return(ACL_SUCCESS));

  const Status ret = cli_.BatchPutSync(&desc, 1, 100U);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(ret, FAILED);
  EXPECT_TRUE(DevChannel(cli_).transfer_failure_latched_);
  EXPECT_FALSE(DevChannel(cli_).abort_active_slot_);
  EXPECT_TRUE(DevChannel(cli_).pending_device_handles_.empty());
  ExpectFreeSlotsAreUnique(cli_.device_id_);
}

TEST_F(HixlCSClientDeviceFixture, BatchPutDeviceSlotReuse) {
  // With slot reuse mechanism, multiple concurrent transfers share the same slot
  // This test verifies that slot reuse works correctly
  setenv("HIXL_UT_DEVICE_FLAG_HACK", "1", 1);
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, testing::_, testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));

  std::vector<void *> handles;
  handles.reserve(16U);

  // Launch multiple transfers - they should reuse the same slot
  for (uint32_t i = 0; i < 16U; ++i) {
    void *qh = nullptr;
    const Status ret = cli_.BatchPutAsync(&desc, 1, &qh);
    ASSERT_EQ(ret, SUCCESS);
    ASSERT_NE(qh, nullptr);
    handles.emplace_back(qh);

    // All handles should share the same slot_index
    DeviceCompleteHandle *handle = static_cast<DeviceCompleteHandle *>(qh);
    EXPECT_EQ(handle->shared_slot->slot_index, 0U);  // All should use slot 0
  }

  // Cleanup - poll until completed
  for (void *h : handles) {
    HixlCompleteStatus st = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
    (void)PollUntilCompleted(cli_, h, &st);
  }

  llm::AclRuntimeStub::UnInstall(&mock_acl);
  unsetenv("HIXL_UT_DEVICE_FLAG_HACK");
}

TEST_F(HixlCSClientDeviceFixture, BatchPutDeviceIndependentHostFlags) {
  // Verify that each async transfer gets its own independent host_flag
  setenv("HIXL_UT_DEVICE_FLAG_HACK", "1", 1);
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, testing::_, testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));

  void *qh1 = nullptr;
  void *qh2 = nullptr;
  ASSERT_EQ(cli_.BatchPutAsync(&desc, 1, &qh1), SUCCESS);
  ASSERT_EQ(cli_.BatchPutAsync(&desc, 1, &qh2), SUCCESS);

  DeviceCompleteHandle *h1 = static_cast<DeviceCompleteHandle *>(qh1);
  DeviceCompleteHandle *h2 = static_cast<DeviceCompleteHandle *>(qh2);

  // They should share the same slot
  EXPECT_EQ(h1->shared_slot.get(), h2->shared_slot.get());

  // But have different host_flags
  EXPECT_NE(h1->host_flag, nullptr);
  EXPECT_NE(h2->host_flag, nullptr);
  EXPECT_NE(h1->host_flag, h2->host_flag);  // Different host_flags

  // Cleanup
  HixlCompleteStatus st = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  (void)PollUntilCompleted(cli_, qh1, &st);
  (void)PollUntilCompleted(cli_, qh2, &st);

  llm::AclRuntimeStub::UnInstall(&mock_acl);
  unsetenv("HIXL_UT_DEVICE_FLAG_HACK");
}

// ============================================================================
// BatchValidateAndConvertIfNeeded 地址校验与转换测试
// ============================================================================

// 测试场景：remote_buf 错误地注册到 client_regions_（应该在 server_regions_），校验与转换应失败
TEST_F(HixlCSClientDeviceFixture, BatchValidateAndConvertIfNeededFailsIfRemoteRegisteredInWrongRegion) {
  // 错误：remote_buf 注册到 client_regions_（应该是 server_regions_）
  // local_buf 也注册到 client_regions_（正确）
  cli_.mem_store_.RecordMemory(false, remote_buf_.data(), remote_buf_.size(), true, remote_buf_.data());
  cli_.mem_store_.RecordMemory(false, local_buf_.data(), local_buf_.size(), true, local_buf_.data());

  HixlOneSideOpDesc desc{};
  desc.remote_buf = remote_buf_.data();
  desc.local_buf = local_buf_.data();
  desc.len = kLen8;

  std::vector<HixlOneSideOpDesc> converted;
  const HixlOneSideOpDesc *effective = nullptr;
  const Status ret = cli_.mem_store_.BatchValidateAndConvertIfNeeded(1, &desc, converted, effective);
  EXPECT_EQ(ret, PARAM_INVALID);
}

// 测试场景：local_buf 错误地注册到 server_regions_（应该在 client_regions_），校验与转换应失败
TEST_F(HixlCSClientDeviceFixture, BatchValidateAndConvertIfNeededFailsIfLocalRegisteredInWrongRegion) {
  // remote_buf 注册到 server_regions_（正确）
  // 错误：local_buf 也注册到 server_regions_（应该是 client_regions_）
  cli_.mem_store_.RecordMemory(true, remote_buf_.data(), remote_buf_.size(), true, remote_buf_.data());
  cli_.mem_store_.RecordMemory(true, local_buf_.data(), local_buf_.size(), true, local_buf_.data());

  HixlOneSideOpDesc desc{};
  desc.remote_buf = remote_buf_.data();
  desc.local_buf = local_buf_.data();
  desc.len = kLen8;

  std::vector<HixlOneSideOpDesc> converted;
  const HixlOneSideOpDesc *effective = nullptr;
  const Status ret = cli_.mem_store_.BatchValidateAndConvertIfNeeded(1, &desc, converted, effective);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(HixlCSClientDeviceFixture, CheckStatusDeviceBadMagicReturnsInvalid) {
  DeviceCompleteHandle bad_handle{};
  bad_handle.magic = 0xDEADBEEFU;
  bad_handle.shared_slot = nullptr;
  bad_handle.host_flag = nullptr;
  HixlCompleteStatus status = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  EXPECT_EQ(DevChannel(cli_).CheckStatusDevice(bad_handle, status), PARAM_INVALID);
}

namespace {
constexpr uint32_t kRegFlagHostMemMapDevPcieTh = 3U;
}  // namespace

// A configured limit registers the shared arena, so a launch takes a pooled slot and the non-HCCS
// completion flag comes from the arena instead of a per-transfer host allocation.
TEST_F(HixlCSClientDeviceFixture, ConfiguredLimitLaunchesFromPooledSlot) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  EXPECT_TRUE(pool->Enabled());
  auto &channel = DevChannel(cli_);
  EXPECT_TRUE(channel.use_pooled_flag_);

  DeviceCompleteHandle *handle = SubmitAsyncTransfer(cli_, SetupBatchTransfer(false));
  ASSERT_NE(handle, nullptr);
  EXPECT_TRUE(handle->pooled_flag);
  ASSERT_EQ(handle->kernel_args.size(), 1U);
  EXPECT_GE(handle->kernel_args.front().slot_index_, 0);
  EXPECT_EQ(handle->kernel_args.front().temporary_dev_, nullptr);
}

// Every client of a device borrows from the one arena that the TransferPool registered; a second client neither
// creates another pool object nor registers the arena again.
TEST_F(HixlCSClientDeviceFixture, ClientsOnOneDeviceShareTheKernelArgsArena) {
  const EndpointDesc src = MakeLocalEndpoint();
  const EndpointDesc dst = MakeRemoteEndpoint();
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kDummyPort;
  desc.local_endpoint = &src;
  desc.remote_endpoint = &dst;
  HixlCSClient other;
  const uint64_t host_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh);
  ASSERT_EQ(other.Create(&desc, &config), SUCCESS);
  EXPECT_EQ(ArgsPoolOf(other), ArgsPoolOf(cli_));
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh), host_mapped_before);
  EXPECT_EQ(other.Destroy(), SUCCESS);
}

// The kernels of a failed transfer write their completion mark into the pooled flag of that transfer. When the
// slot stream cannot be aborted, the flag stays out of the pool until the stream is confirmed stopped, so no
// other transfer can pick it up and be mistaken for finished.
TEST_F(HixlCSClientDeviceFixture, PooledFlagStaysOutOfThePoolWhileTheSlotStreamRuns) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  DeviceCompleteHandle *handle = SubmitAsyncTransfer(cli_, SetupBatchTransfer(false));
  ASSERT_NE(handle, nullptr);
  ASSERT_TRUE(handle->pooled_flag);
  const uint32_t flag_index = handle->flag_index;
  auto &channel = DevChannel(cli_);
  channel.transfer_failure_latched_ = true;

  // The abort of the release fails; the abort of the slot teardown that follows succeeds.
  uint32_t abort_count = 0U;
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  ExpectStreamAbort(mock_acl, abort_count, 1U);
  EXPECT_EQ(channel.ReleaseDevCompleteHandle(handle), SUCCESS);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(abort_count, 2U);
  ASSERT_EQ(channel.quarantined_flags_.size(), 1U);
  EXPECT_EQ(channel.quarantined_flags_.front(), flag_index);
  EXPECT_TRUE(pool->flag_bits_.IsTaken(flag_index));

  // Destroy tears the slot down, which stops its stream; the parked flag goes back to the pool.
  EXPECT_EQ(channel.Destroy(), SUCCESS);
  EXPECT_TRUE(channel.quarantined_flags_.empty());
  EXPECT_FALSE(pool->flag_bits_.IsTaken(flag_index));
}

// A pooled transfer is polled through host-visible memory, so a poll that finds it still running never touches
// the runtime context, and its completion frees nothing through the runtime either.
TEST_F(HixlCSClientDeviceFixture, PooledStatusQueryDoesNotSwitchContext) {
  DeviceCompleteHandle *handle = SubmitAsyncTransfer(cli_, SetupBatchTransfer(false));
  ASSERT_NE(handle, nullptr);
  ASSERT_TRUE(handle->pooled_flag);
  const aclrtContext caller_ctx = reinterpret_cast<aclrtContext>(0x1234U);
  ContextRecordingAclRuntimeStub acl;
  llm::AclRuntimeStub::Install(&acl);
  ASSERT_EQ(aclrtSetCurrentContext(caller_ctx), ACL_SUCCESS);
  HixlCompleteStatus status = HIXL_COMPLETE_STATUS_WAITING;
  ASSERT_EQ(cli_.QueryCompleteStatus(handle, &status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_WAITING);
  EXPECT_EQ(acl.get_calls_, 0U);
  EXPECT_EQ(acl.set_calls_, std::vector<aclrtContext>({caller_ctx}));

  *static_cast<uint64_t *>(handle->host_flag) = kDeviceFlagDoneValueForTest;
  ASSERT_EQ(cli_.QueryCompleteStatus(handle, &status), SUCCESS);
  aclrtContext current = nullptr;
  EXPECT_EQ(aclrtGetCurrentContext(&current), ACL_SUCCESS);
  llm::AclRuntimeStub::UnInstall(&acl);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(acl.free_ctx_, nullptr);
  EXPECT_EQ(acl.free_host_ctx_, nullptr);
  EXPECT_EQ(current, caller_ctx);
  EXPECT_TRUE(DevChannel(cli_).pending_device_handles_.empty());
}

// An asynchronous transfer switches to the context of its slot once and back to the context of the caller, and to
// nothing else: the CS client does not switch to the context of the TransferPool around the transfer interfaces.
TEST_F(HixlCSClientDeviceFixture, AsyncTransferSwitchesOnlyToTheSlotContext) {
  auto desc = SetupBatchTransfer(false);
  void *warmup = nullptr;
  ASSERT_EQ(cli_.BatchPutAsync(&desc, 1U, &warmup), SUCCESS);  // The first transfer gives the channel its slot.
  const aclrtContext caller_ctx = reinterpret_cast<aclrtContext>(0x1234U);
  ContextRecordingAclRuntimeStub acl;
  ScopedAclStub uninstall(&acl);
  InstallContextRecorder(acl, caller_ctx);
  void *qh = nullptr;
  EXPECT_EQ(cli_.BatchPutAsync(&desc, 1U, &qh), SUCCESS);
  auto *handle = static_cast<DeviceCompleteHandle *>(qh);
  EXPECT_NE(handle, nullptr);
  if (handle != nullptr) {
    EXPECT_EQ(acl.set_calls_, std::vector<aclrtContext>({handle->shared_slot->ctx, caller_ctx}));
  }
}

// A synchronous transfer switches to the context of its slot and back to the context of the caller, and never to
// the context of the TransferPool. A slot taken from the pool for the first time is set up in its own context,
// which adds one more pair of switches, so the first transfer above takes that setup out of the way.
TEST_F(HixlCSClientDeviceFixture, SyncTransferNeverSwitchesToThePoolContext) {
  auto desc = SetupBatchTransfer(false);
  ASSERT_EQ(cli_.BatchPutSync(&desc, 1U, 1000U), SUCCESS);
  // The reference keeps the active slot of the channel, so the transfer below runs on this slot.
  auto &channel = DevChannel(cli_);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  ASSERT_EQ(channel.AcquireSharedSlot(slot), SUCCESS);
  const aclrtContext caller_ctx = reinterpret_cast<aclrtContext>(0x1234U);
  ContextRecordingAclRuntimeStub acl;
  ScopedAclStub uninstall(&acl);
  InstallContextRecorder(acl, caller_ctx);
  EXPECT_EQ(cli_.BatchPutSync(&desc, 1U, 1000U), SUCCESS);
  EXPECT_GE(acl.set_calls_.size(), 2U);
  EXPECT_EQ(acl.set_calls_.size() % 2U, 0U);
  for (size_t i = 0; i < acl.set_calls_.size(); ++i) {
    EXPECT_NE(acl.set_calls_[i], TransferPool::GetInstance(cli_.device_id_)->GetContext()) << i;
    EXPECT_EQ(acl.set_calls_[i] == caller_ctx, i % 2U == 1U) << i;
  }
  for (size_t i = 0U; i < acl.set_calls_.size(); i += 2U) {
    EXPECT_EQ(acl.set_calls_[i], slot->ctx) << i;
  }
  channel.ReleaseSharedSlotRef(slot);
}

// Destroying the channel of a link with an outstanding asynchronous transfer aborts it and releases its slot,
// kernel args and pooled flag. HixlCSClient::Destroy starts with this step. It is how a caller recovers when a
// transfer never completes: the async API has no host-side timeout, so the caller is expected to observe the
// stall and destroy the link. The channel itself is destroyed here rather than the client, because the client
// frees the channel and the shared pool, which leaves nothing to inspect.
TEST_F(HixlCSClientDeviceFixture, DestroyAbortsPendingAsyncTransferAndReleasesResources) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  auto &channel = DevChannel(cli_);
  DeviceCompleteHandle *handle = SubmitAsyncTransfer(cli_, SetupBatchTransfer(false));
  ASSERT_NE(handle, nullptr);
  ASSERT_TRUE(handle->pooled_flag);
  const uint32_t flag_index = handle->flag_index;
  EXPECT_TRUE(pool->flag_bits_.IsTaken(flag_index));
  EXPECT_EQ(channel.pending_device_handles_.size(), 1U);

  uint32_t abort_count = 0U;
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  ExpectStreamAbort(mock_acl, abort_count, 0U);
  EXPECT_EQ(channel.Destroy(), SUCCESS);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_TRUE(channel.pending_device_handles_.empty());
  EXPECT_GE(abort_count, 1U);
  EXPECT_TRUE(channel.quarantined_flags_.empty());
  EXPECT_FALSE(pool->flag_bits_.IsTaken(flag_index));
}

TEST_F(HixlCSClientDeviceFixture, DisconnectClearsTransferFailureLatchAndAllowsReconnect) {
  const HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  auto &ch = DevChannel(cli_);
  ch.LatchTransferFailure(TIMEOUT);
  ASSERT_TRUE(ch.transfer_failure_latched_);
  EXPECT_EQ(cli_.BatchPutSync(&desc, 1U, 100U), FAILED);

  ASSERT_EQ(ch.Disconnect(), SUCCESS);
  EXPECT_FALSE(ch.transfer_failure_latched_);
  EXPECT_EQ(ch.transfer_failure_status_, SUCCESS);
  EXPECT_EQ(ch.GetHandle(), 0UL);

  ChannelDesc ch_desc{};
  ch_desc.remote_endpoint = MakeRemoteEndpoint();
  ch_desc.channel_index = 1U;
  ASSERT_EQ(ch.Connect(ch_desc, 1000U), SUCCESS);
  EXPECT_NE(ch.GetHandle(), 0UL);
  EXPECT_EQ(cli_.BatchPutSync(&desc, 1U, 100U), SUCCESS);
}

TEST_F(HixlCSClientDeviceFixture, FailedDisconnectKeepsTransferFailureLatchSet) {
  const HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  auto &ch = DevChannel(cli_);
  ch.LatchTransferFailure(TIMEOUT);

  hixl_test::SetChannelDestroyHook([](ChannelHandle, const hixl_test::ChannelEndpointPairInfo *) {
    return static_cast<HcommResult>(HCCL_E_INTERNAL);
  });
  HIXL_MAKE_GUARD(reset_hooks, ([]() { hixl_test::ResetChannelConnectHooks(); }));

  EXPECT_NE(ch.Disconnect(), SUCCESS);
  EXPECT_TRUE(ch.transfer_failure_latched_);
  EXPECT_EQ(ch.transfer_failure_status_, TIMEOUT);
  EXPECT_EQ(cli_.BatchPutSync(&desc, 1U, 100U), FAILED);

  hixl_test::ResetChannelConnectHooks();
  ChannelDesc ch_desc{};
  ch_desc.remote_endpoint = MakeRemoteEndpoint();
  ch_desc.channel_index = 2U;
  ASSERT_EQ(ch.Connect(ch_desc, 1000U), SUCCESS);
  EXPECT_FALSE(ch.transfer_failure_latched_);
  EXPECT_EQ(ch.transfer_failure_status_, SUCCESS);
  EXPECT_EQ(cli_.BatchPutSync(&desc, 1U, 100U), SUCCESS);
}

TEST_F(HixlCSClientDeviceFixture, DisconnectReturnsQuarantinedKernelArgsAndPooledFlags) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  auto &ch = DevChannel(cli_);
  const uint32_t borrowed_before = BorrowedSlotCount(*pool);
  const HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  DeviceCompleteHandle *first = SubmitAsyncTransfer(cli_, desc);
  DeviceCompleteHandle *second = SubmitAsyncTransfer(cli_, desc);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  ASSERT_TRUE(first->pooled_flag);
  ASSERT_TRUE(second->pooled_flag);
  const uint32_t flag1 = first->flag_index;
  const uint32_t flag2 = second->flag_index;
  ch.LatchTransferFailure(FAILED);

  // Both explicit aborts fail so args and flags are quarantined until slot teardown + Disconnect.
  uint32_t abort_count = 0U;
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  ExpectStreamAbort(mock_acl, abort_count, 2U);
  EXPECT_EQ(ch.Disconnect(), SUCCESS);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(abort_count, 3U);
  EXPECT_TRUE(ch.pending_device_handles_.empty());
  EXPECT_EQ(ch.active_slot_.get(), nullptr);
  EXPECT_TRUE(ch.quarantined_kernel_args_.empty());
  EXPECT_TRUE(ch.quarantined_flags_.empty());
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed_before);
  EXPECT_FALSE(pool->flag_bits_.IsTaken(flag1));
  EXPECT_FALSE(pool->flag_bits_.IsTaken(flag2));
  EXPECT_FALSE(ch.transfer_failure_latched_);
}

}  // namespace hixl
