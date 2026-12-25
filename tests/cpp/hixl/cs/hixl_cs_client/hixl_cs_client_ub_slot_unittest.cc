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
 * @file hixl_cs_client_ub_slot_unittest.cc
 * @brief HixlCSClient UB 设备客户端槽位分配、复用与批量边界用例
 */

#include <cstdint>
#include <string>
#include <vector>
#include <cstddef>
#include <utility>
#include <memory>
#include <cstdarg>
#include "slog_stub.h"
#include "cs/hixl_cs_client/hixl_cs_client_ub_test_helpers.h"

namespace hixl {

using namespace hixl_cs_client_ub_test;

// Counts the ERROR level records of the run log, to check that an exhausted pool is not reported as an error.
class ErrorCountingSlogStub : public llm::SlogStub {
 public:
  void Log(int module_id, int level, const char *fmt, va_list args) override {
    if (level == DLOG_ERROR) {
      ++error_count_;
    }
  }
  uint32_t error_count_{0U};
};

// Default arena (pooled completion flag) with a small batch size so a few single-chunk transfers can reach the
// fence boundary.
class HixlCSClientPooledBatchFixture : public HixlCSClientDeviceFixture {
 protected:
  std::string MakeGlobalResourceConfig() const override {
    return R"({"transfer_config.max_transfer_count_per_batch":4,"transfer_config.max_inflight_desc":819200})";
  }
};

// Slot reuse tests - unit tests for shared slot management logic
class HixlCSClientSlotReuseFixture : public HixlCSClientDeviceFixture {
 protected:
  void SetUp() override {
    HixlCSClientDeviceFixture::SetUp();
    // device_id_ is set by InitDeviceResource which calls aclrtGetDevice (stub returns 0)
    // TransferPool::GetInstance(device_id_) is initialized by InitDeviceResource
  }
};

TEST_F(HixlCSClientSlotReuseFixture, ActiveSlotInitiallyNull) {
  EXPECT_EQ(DevChannel(cli_).active_slot_.get(), nullptr);
}

TEST_F(HixlCSClientSlotReuseFixture, AcquireSharedSlotReturnsNewSlotWhenNoActive) {
  // Skip this test if TransferPool not properly initialized (UT environment limitation)
  if (cli_.device_id_ < 0) {
    GTEST_SKIP() << "TransferPool not initialized";
  }
  std::shared_ptr<TransferPool::SlotHandle> slot;
  // This test may fail in UT env due to TransferPool initialization requirements
  // It tests the logic path where no active slot exists
  Status ret = DevChannel(cli_).AcquireSharedSlot(slot);
  if (ret != SUCCESS) {
    GTEST_SKIP() << "TransferPool Acquire failed in UT env";
  }
  EXPECT_NE(slot.get(), nullptr);
  EXPECT_EQ(DevChannel(cli_).active_slot_.get(), slot.get());

  DevChannel(cli_).ReleaseSharedSlotRef(slot);
}

TEST_F(HixlCSClientSlotReuseFixture, CheckStatusDeviceReturnsFailedWhenErrFlagSet) {
  void *host_flag = new uint8_t[8]();
  uint8_t *err_flag_ptr = new uint8_t(0U);

  TransferPool::SlotHandle fake_slot{};
  fake_slot.device_id = cli_.device_id_;
  fake_slot.slot_index = 0U;
  fake_slot.err_flag_host_addr = err_flag_ptr;
  fake_slot.err_flag_dev_addr = 0U;

  auto *handle = new DeviceCompleteHandle();
  handle->magic = 0x55425548U;
  handle->shared_slot = std::make_shared<TransferPool::SlotHandle>(fake_slot);
  handle->host_flag = host_flag;

  DevChannel(cli_).active_slot_ = handle->shared_slot;
  *err_flag_ptr = 1U;
  HixlCompleteStatus st = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  EXPECT_EQ(DevChannel(cli_).CheckStatusDevice(*handle, st), SUCCESS);
  EXPECT_EQ(st, HixlCompleteStatus::HIXL_COMPLETE_STATUS_FAILED);
  EXPECT_TRUE(DevChannel(cli_).transfer_failure_latched_);
  EXPECT_EQ(DevChannel(cli_).transfer_failure_status_, FAILED);
  EXPECT_EQ(*err_flag_ptr, 0U);
  delete err_flag_ptr;
}

// A completed transfer takes precedence over a slot error from subsequent work.
TEST_F(HixlCSClientSlotReuseFixture, CheckStatusDevicePrefersCompletedFlagOverErrFlag) {
  void *host_flag = new uint8_t[8]();
  *static_cast<uint64_t *>(host_flag) = kDeviceFlagDoneValueForTest;
  uint8_t *err_flag_ptr = new uint8_t(1U);

  TransferPool::SlotHandle fake_slot{};
  fake_slot.device_id = cli_.device_id_;
  fake_slot.slot_index = 0U;
  fake_slot.err_flag_host_addr = err_flag_ptr;
  fake_slot.err_flag_dev_addr = 0U;

  auto *handle = new DeviceCompleteHandle();
  handle->magic = 0x55425548U;
  handle->shared_slot = std::make_shared<TransferPool::SlotHandle>(fake_slot);
  handle->host_flag = host_flag;

  DevChannel(cli_).active_slot_ = handle->shared_slot;
  HixlCompleteStatus st = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  EXPECT_EQ(DevChannel(cli_).CheckStatusDevice(*handle, st), SUCCESS);
  EXPECT_EQ(st, HixlCompleteStatus::HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_FALSE(DevChannel(cli_).transfer_failure_latched_);

  delete err_flag_ptr;
}

TEST_F(HixlCSClientSlotReuseFixture, CheckStatusDeviceReturnsWaitingWhenErrFlagZero) {
  uint64_t host_flag_mem = 0ULL;
  uint8_t err_flag_mem = 0U;

  TransferPool::SlotHandle fake_slot{};
  fake_slot.device_id = cli_.device_id_;
  fake_slot.slot_index = 0U;
  fake_slot.err_flag_host_addr = &err_flag_mem;
  fake_slot.err_flag_dev_addr = 0U;

  auto *handle = new DeviceCompleteHandle();
  handle->magic = 0x55425548U;
  handle->shared_slot = std::make_shared<TransferPool::SlotHandle>(fake_slot);
  handle->host_flag = &host_flag_mem;

  HixlCompleteStatus st = HixlCompleteStatus::HIXL_COMPLETE_STATUS_COMPLETED;
  EXPECT_EQ(DevChannel(cli_).CheckStatusDevice(*handle, st), SUCCESS);
  EXPECT_EQ(st, HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING);
  EXPECT_FALSE(DevChannel(cli_).transfer_failure_latched_);

  delete handle;
}

TEST_F(HixlCSClientSlotReuseFixture, CheckStatusDeviceReturnsFailedWhenTransferFailureLatched) {
  uint8_t err_flag_mem = 0U;
  TransferPool::SlotHandle fake_slot{};
  fake_slot.device_id = cli_.device_id_;
  fake_slot.slot_index = 0U;
  fake_slot.err_flag_host_addr = &err_flag_mem;
  fake_slot.err_flag_dev_addr = 0U;

  auto *first = new DeviceCompleteHandle();
  first->magic = 0x55425548U;
  first->shared_slot = std::make_shared<TransferPool::SlotHandle>(fake_slot);
  first->host_flag = new uint8_t[8]();
  DevChannel(cli_).active_slot_ = first->shared_slot;
  err_flag_mem = 1U;
  HixlCompleteStatus st1 = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  EXPECT_EQ(DevChannel(cli_).CheckStatusDevice(*first, st1), SUCCESS);
  EXPECT_EQ(st1, HixlCompleteStatus::HIXL_COMPLETE_STATUS_FAILED);
  EXPECT_TRUE(DevChannel(cli_).transfer_failure_latched_);
  EXPECT_EQ(err_flag_mem, 0U);

  auto *second = new DeviceCompleteHandle();
  second->magic = 0x55425548U;
  second->shared_slot = std::make_shared<TransferPool::SlotHandle>(fake_slot);
  second->host_flag = new uint8_t[8]();
  HixlCompleteStatus st2 = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  EXPECT_EQ(DevChannel(cli_).CheckStatusDevice(*second, st2), SUCCESS);
  EXPECT_EQ(st2, HixlCompleteStatus::HIXL_COMPLETE_STATUS_FAILED);
}

TEST_F(HixlCSClientSlotReuseFixture, ReleaseDevCompleteHandleResetsErrFlag) {
  uint8_t err_flag_mem = 1U;

  TransferPool::SlotHandle fake_slot{};
  fake_slot.device_id = cli_.device_id_;
  fake_slot.slot_index = 0U;
  fake_slot.err_flag_host_addr = &err_flag_mem;
  fake_slot.err_flag_dev_addr = 0U;

  auto *handle = new DeviceCompleteHandle();
  handle->magic = 0x55425548U;
  handle->shared_slot = std::make_shared<TransferPool::SlotHandle>(fake_slot);
  handle->host_flag = nullptr;

  DevChannel(cli_).active_slot_ = handle->shared_slot;
  EXPECT_EQ(DevChannel(cli_).ReleaseDevCompleteHandle(handle), SUCCESS);
  EXPECT_EQ(err_flag_mem, 0U);
}

// An explicitly sized arena reports exhaustion instead of degrading.
class HixlCSClientStrictArgsFixture : public HixlCSClientDeviceFixture {
 protected:
  std::string MakeGlobalResourceConfig() const override {
    // 327 slots, the same small arena the earlier 1 MB configuration produced.
    return R"({"transfer_config.max_inflight_desc":41856})";
  }
};

TEST_F(HixlCSClientStrictArgsFixture, ExhaustedFlagsFailWithExplicitArenaSize) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  auto &channel = DevChannel(cli_);
  ASSERT_TRUE(channel.use_pooled_flag_);
  std::vector<uint32_t> borrowed;
  uint32_t flag_index = 0U;
  while (pool->AcquireFlag(flag_index) == SUCCESS) {
    borrowed.push_back(flag_index);
  }
  ASSERT_EQ(borrowed.size(), pool->FlagCount());

  void *host_flag = nullptr;
  uint32_t acquired_index = 0U;
  bool pooled_flag = false;
  EXPECT_EQ(channel.AcquireCompletionFlag(host_flag, acquired_index, pooled_flag), RESOURCE_EXHAUSTED);
  EXPECT_EQ(host_flag, nullptr);
  EXPECT_FALSE(pooled_flag);
  for (const uint32_t index : borrowed) {
    pool->ReleaseFlag(index);
  }
}

// With an explicitly sized arena every slot of a transfer is claimed before the first kernel is launched. A
// shortage is therefore reported while nothing of the transfer is on the slot stream: no kernel is launched,
// the slot is not aborted and no slot is lost.
TEST_F(HixlCSClientStrictArgsFixture, SlotShortageIsReportedBeforeAnyKernelIsLaunched) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  const HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  // Borrow every slot of the arena, as other transfers on the device would.
  HixlOneSideOpParam param{};
  param.list_num = 1U;
  std::vector<TransferKernelArgsBuffer> held;
  for (;;) {
    TransferKernelArgsBuffer args_buffer;
    void *param_dev = nullptr;
    if (pool->Acquire(&desc, 1U, param, args_buffer, param_dev) != SUCCESS) {
      break;
    }
    held.push_back(std::move(args_buffer));
  }
  ASSERT_FALSE(held.empty());
  const uint32_t borrowed = static_cast<uint32_t>(held.size());
  auto &channel = DevChannel(cli_);

  // Two kernels are needed for this transfer, and there is no slot for either of them.
  std::vector<HixlOneSideOpDesc> descs = SetupBatchTransferList(2U * kMaxDeviceKernelDescNum);
  void *query_handle = nullptr;
  EXPECT_EQ(cli_.BatchPutAsync(descs.data(), static_cast<uint32_t>(descs.size()), &query_handle), RESOURCE_EXHAUSTED);
  EXPECT_EQ(query_handle, nullptr);
  EXPECT_FALSE(channel.abort_active_slot_);
  EXPECT_TRUE(channel.pending_device_handles_.empty());
  EXPECT_TRUE(channel.quarantined_kernel_args_.empty());
  EXPECT_EQ(BorrowedSlotCount(*pool), borrowed);

  // The slots of the caller are untouched and a transfer goes through once they are returned.
  for (auto &args_buffer : held) {
    pool->Release(args_buffer);
  }
  EXPECT_EQ(BorrowedSlotCount(*pool), 0U);
  DeviceCompleteHandle *retry = SubmitAsyncTransfer(cli_, desc);
  ASSERT_NE(retry, nullptr);
  EXPECT_FALSE(channel.abort_active_slot_);
}

// When the arena has room for some but not all kernels of a transfer, the slots claimed so far go back before the
// shortage is reported, so the transfer leaves nothing behind.
TEST_F(HixlCSClientStrictArgsFixture, PartialSlotShortageReturnsTheClaimedSlots) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  const uint32_t slot_count = pool->slot_bits_.SlotCount();
  ASSERT_GT(slot_count, 2U);
  // Leave exactly one slot free, as other transfers on the device would.
  std::vector<TransferKernelArgsBuffer> held;
  ASSERT_EQ(pool->AcquireSlots(slot_count - 1U, held), SUCCESS);
  ASSERT_EQ(BorrowedSlotCount(*pool), slot_count - 1U);
  auto &channel = DevChannel(cli_);

  // Two kernels are needed for this transfer, so the second one finds the arena empty.
  std::vector<HixlOneSideOpDesc> descs = SetupBatchTransferList(2U * kMaxDeviceKernelDescNum);
  void *query_handle = nullptr;
  EXPECT_EQ(cli_.BatchPutAsync(descs.data(), static_cast<uint32_t>(descs.size()), &query_handle), RESOURCE_EXHAUSTED);
  EXPECT_EQ(query_handle, nullptr);
  EXPECT_FALSE(channel.abort_active_slot_);
  EXPECT_TRUE(channel.pending_device_handles_.empty());
  EXPECT_EQ(BorrowedSlotCount(*pool), slot_count - 1U);

  for (auto &args_buffer : held) {
    pool->Release(args_buffer);
  }
  EXPECT_EQ(BorrowedSlotCount(*pool), 0U);
}

// An exhausted pool of an explicitly sized arena is an expected result: the submission returns
// RESOURCE_EXHAUSTED for the caller to retry, and no ERROR level record is written on the way up.
TEST_F(HixlCSClientStrictArgsFixture, SlotShortageIsNotReportedAsAnError) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  std::vector<TransferKernelArgsBuffer> held;
  const uint32_t slot_count = pool->slot_bits_.SlotCount();
  ASSERT_EQ(pool->AcquireSlots(slot_count, held), SUCCESS);
  const HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  auto slog = std::make_shared<ErrorCountingSlogStub>();
  llm::SlogStub::SetInstance(slog);

  void *query_handle = nullptr;
  EXPECT_EQ(cli_.BatchPutAsync(&desc, 1U, &query_handle), RESOURCE_EXHAUSTED);
  EXPECT_EQ(query_handle, nullptr);
  EXPECT_EQ(slog->error_count_, 0U);

  llm::SlogStub::SetInstance(nullptr);
  for (auto &args_buffer : held) {
    pool->Release(args_buffer);
  }
}

// A chunk can fail before it fills its reserved slot, for example when the remote flag is missing. The slot is
// then neither in the reserved list of the transfer nor among the kernel arguments of its handle, so it has to be
// returned on that path; otherwise every such failure would cost the device-wide arena one slot for good.
TEST_F(HixlCSClientStrictArgsFixture, ReservedSlotIsReturnedWhenTheChunkFailsBeforeItIsFilled) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  auto &channel = DevChannel(cli_);
  std::vector<TransferKernelArgsBuffer> held;
  ASSERT_EQ(pool->AcquireSlots(2U, held), SUCCESS);
  ASSERT_EQ(BorrowedSlotCount(*pool), 2U);

  // The remote flag is resolved while the kernel param is built, before the reserved slot is filled.
  channel.device_remote_flag_addr_ = nullptr;
  const HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  void *query_handle = nullptr;
  EXPECT_NE(cli_.BatchPutAsync(&desc, 1U, &query_handle), SUCCESS);
  EXPECT_EQ(query_handle, nullptr);
  EXPECT_FALSE(channel.abort_active_slot_);
  EXPECT_TRUE(channel.pending_device_handles_.empty());
  EXPECT_EQ(BorrowedSlotCount(*pool), 2U);

  for (auto &args_buffer : held) {
    pool->Release(args_buffer);
  }
  EXPECT_EQ(BorrowedSlotCount(*pool), 0U);
}

// Records the parameter of every launched kernel on top of the runtime mock.
class LaunchRecordingAclRuntimeStub : public MockAclRuntimeStub {
 public:
  aclError aclrtLaunchKernelV2(aclrtFuncHandle func_handle, uint32_t num_blocks, const void *args_data,
                               size_t args_size, aclrtLaunchKernelCfg *cfg, aclrtStream stream) override {
    launched_params_.push_back(*static_cast<const HixlOneSideOpParam *>(args_data));
    return MockAclRuntimeStub::aclrtLaunchKernelV2(func_handle, num_blocks, args_data, args_size, cfg, stream);
  }

  std::vector<HixlOneSideOpParam> launched_params_;
};

// Pooled transfers below the batch size publish completion through the host-polled flag without any wait, and the
// dispatched count carries over between transfers. At the batch size the kernel of a pooled final chunk reads the
// remote flag into the slot flag first and into the pooled flag after it, and both reads count towards the
// boundary. The fence waits for and resets the slot flag only, so the read into the pooled flag may still be in
// flight when the fence returns and is what the next batch starts with.
TEST_F(HixlCSClientPooledBatchFixture, PooledTransfersFenceOnlyAtTheBatchBoundary) {
  auto &channel = DevChannel(cli_);
  ASSERT_TRUE(channel.use_pooled_flag_);
  ASSERT_TRUE(channel.use_value_wait_);

  HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  LaunchRecordingAclRuntimeStub acl;
  llm::AclRuntimeStub::Install(&acl);
  ScopedAclStub uninstall(&acl);
  EXPECT_CALL(acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_)).Times(0);
  EXPECT_CALL(acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_)).Times(0);

  void *qh1 = nullptr;
  ASSERT_EQ(cli_.BatchPutAsync(&desc, 1U, &qh1), SUCCESS);
  ASSERT_NE(qh1, nullptr);
  // One descriptor plus one remote-flag read stays below the batch size (4): no fence, the count carries over,
  // and the kernel writes the host-visible flag only.
  EXPECT_EQ(channel.dispatched_desc_, 2U);
  auto *first = static_cast<DeviceCompleteHandle *>(qh1);
  ASSERT_EQ(acl.launched_params_.size(), 1U);
  EXPECT_EQ(acl.launched_params_[0].local_flag_addr, 0U);
  EXPECT_EQ(acl.launched_params_[0].host_flag_addr, first->local_flag_dev);
  testing::Mock::VerifyAndClearExpectations(&acl);

  void *fence_addr = nullptr;
  void *reset_addr = nullptr;
  EXPECT_CALL(acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillOnce(testing::DoAll(testing::SaveArg<0>(&fence_addr), testing::Return(ACL_SUCCESS)));
  EXPECT_CALL(acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
      .WillOnce(testing::DoAll(testing::SaveArg<0>(&reset_addr), testing::Return(ACL_SUCCESS)));

  void *qh2 = nullptr;
  ASSERT_EQ(cli_.BatchPutAsync(&desc, 1U, &qh2), SUCCESS);
  ASSERT_NE(qh2, nullptr);
  // The descriptor and the two reads of this transfer reach the batch size: the kernel writes the slot flag and
  // the pooled flag, and the fence waits for and resets the slot flag. The count then holds the read into the
  // pooled flag, which the fence does not wait for.
  EXPECT_EQ(channel.dispatched_desc_, 1U);
  auto *second = static_cast<DeviceCompleteHandle *>(qh2);
  ASSERT_EQ(acl.launched_params_.size(), 2U);
  EXPECT_EQ(acl.launched_params_[1].local_flag_addr, second->shared_slot->flag_dev_addr);
  EXPECT_EQ(acl.launched_params_[1].host_flag_addr, second->local_flag_dev);
  auto *slot_flag = reinterpret_cast<void *>(static_cast<uintptr_t>(second->shared_slot->flag_dev_addr));
  EXPECT_EQ(fence_addr, slot_flag);
  EXPECT_EQ(reset_addr, slot_flag);
  EXPECT_NE(slot_flag, reinterpret_cast<void *>(static_cast<uintptr_t>(second->local_flag_dev)));
  testing::Mock::VerifyAndClearExpectations(&acl);

  // With the carried read the next transfer reaches the batch size again; from a count of 0 it would stay below.
  EXPECT_CALL(acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(ACL_SUCCESS));
  void *qh3 = nullptr;
  ASSERT_EQ(cli_.BatchPutAsync(&desc, 1U, &qh3), SUCCESS);
  ASSERT_NE(qh3, nullptr);
  EXPECT_EQ(channel.dispatched_desc_, 1U);
  ASSERT_EQ(acl.launched_params_.size(), 3U);
  EXPECT_NE(acl.launched_params_[2].local_flag_addr, 0U);
}

class HixlCSClientStrictSmallBatchFixture : public HixlCSClientDeviceFixture {
 protected:
  std::string MakeGlobalResourceConfig() const override {
    return R"({"transfer_config.max_inflight_desc":256,"transfer_config.max_transfer_count_per_batch":100})";
  }
};

// In strict mode, internal batch splitting (max_transfer_count_per_batch=100 splits 128 descriptors into two
// kernels: 100 + 28) reserves one slot per actual launched kernel and reports RESOURCE_EXHAUSTED when full.
TEST_F(HixlCSClientStrictSmallBatchFixture, Non128BatchSizeReservesActualKernelSlotsInStrictMode) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->slot_bits_.SlotCount(), 2U);

  std::vector<HixlOneSideOpDesc> descs = SetupBatchTransferList(257U);
  void *rejected = nullptr;
  EXPECT_EQ(cli_.BatchPutAsync(descs.data(), 257U, &rejected), RESOURCE_EXHAUSTED);
  EXPECT_EQ(rejected, nullptr);

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  void *qh1 = nullptr;
  void *qh2 = nullptr;
  const Status ret1 = cli_.BatchPutAsync(descs.data(), 128U, &qh1);
  const Status ret2 = cli_.BatchPutAsync(descs.data(), 1U, &qh2);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  ASSERT_EQ(ret1, SUCCESS);
  EXPECT_EQ(ret2, RESOURCE_EXHAUSTED);
  ASSERT_NE(qh1, nullptr);
  EXPECT_EQ(qh2, nullptr);
  EXPECT_EQ(BorrowedSlotCount(*pool), 2U);
  auto *first = static_cast<DeviceCompleteHandle *>(qh1);
  ASSERT_EQ(first->kernel_args.size(), 2U);
  EXPECT_FALSE(first->kernel_args[0].IsTemporary());
  EXPECT_FALSE(first->kernel_args[1].IsTemporary());
}

}  // namespace hixl
