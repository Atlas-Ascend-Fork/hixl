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
 * @file hixl_cs_client_ub_args_unittest.cc
 * @brief HixlCSClient UB 设备客户端运行时路径参数用例
 */

#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>
#include <cstddef>
#include <utility>
#include "depends/hccl/src/hccl_stub.h"
#include "cs/hixl_cs_client/hixl_cs_client_ub_test_helpers.h"

namespace hixl {

using namespace hixl_cs_client_ub_test;

namespace {
constexpr uint32_t kListNum1 = 1U;
constexpr uint32_t kNotifyWaitTaskInterval = 1920U;
}  // namespace

// No limit configured: the kernel argument pool stays off, which is the default.
class HixlCSClientUnsetArgsFixture : public HixlCSClientDeviceFixture {
 protected:
  std::string MakeGlobalResourceConfig() const override {
    return {};
  }
};

TEST_F(HixlCSClientRuntimeArgsFixture, FlagBlockRegistrationIsIdempotentAndReleasedByChannel) {
  auto &channel = DevChannel(cli_);
  auto *pool = TransferPool::GetInstance(cli_.device_id_);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_FALSE(slots.empty());
  void *base = reinterpret_cast<void *>(static_cast<uintptr_t>(slots.front().flag_dev_addr));
  const uint64_t size = static_cast<uint64_t>(slots.size()) * sizeof(uint64_t);
  HixlMemDesc mem_desc{};
  const MemHandle registered = channel.flag_mem_handle_;
  ASSERT_EQ(cli_.local_endpoint_->GetMemDesc(registered, mem_desc), SUCCESS);
  EXPECT_EQ(mem_desc.mem.addr, base);
  EXPECT_EQ(mem_desc.mem.size, size);
  EXPECT_EQ(mem_desc.mem.type, COMM_MEM_TYPE_DEVICE);
  ResetMemRegRecord();
  EXPECT_EQ(channel.RegisterFlagBlock(*pool), SUCCESS);
  EXPECT_EQ(GetMemRegCallCount(), 0U);
  channel.ReleaseDeviceResources();
  EXPECT_EQ(channel.flag_mem_handle_, nullptr);
  EXPECT_FALSE(channel.use_value_wait_);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  channel.ReleaseDeviceResources();
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  ResetMemRegRecord();
}

TEST_F(HixlCSClientRuntimeArgsFixture, BatchPutDeviceSuccessUseMemcpyHackFlag) {
  setenv("HIXL_UT_DEVICE_FLAG_HACK", "1", 1);
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);

  void *qh = nullptr;
  const Status ret = cli_.BatchPutAsync(&desc, 1, &qh);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_NE(qh, nullptr);

  HixlCompleteStatus st = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  (void)PollUntilCompleted(cli_, qh, &st);
  EXPECT_EQ(st, HixlCompleteStatus::HIXL_COMPLETE_STATUS_COMPLETED);
}

TEST_F(HixlCSClientRuntimeArgsFixture, BatchGetDeviceSuccessUseMemcpyHackFlag) {
  setenv("HIXL_UT_DEVICE_FLAG_HACK", "1", 1);
  HixlOneSideOpDesc desc = SetupBatchTransfer(true);

  void *qh = nullptr;
  const Status ret = cli_.BatchGetAsync(&desc, 1, &qh);
  EXPECT_EQ(ret, SUCCESS);
  ASSERT_NE(qh, nullptr);

  HixlCompleteStatus st = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  (void)PollUntilCompleted(cli_, qh, &st);
  EXPECT_EQ(st, HixlCompleteStatus::HIXL_COMPLETE_STATUS_COMPLETED);
}

// LaunchDeviceKernel 在 kernel 已 launch 后失败（ValueWrite 失败）时必须走 Abort 复位 flag/stream，
// 否则残留 flag=1 会让下一次 value wait 立即放行、误报完成。
TEST_F(HixlCSClientRuntimeArgsFixture, AsyncValueWriteFailureAbortsSlot) {
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  void *query_handle = nullptr;
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(static_cast<aclError>(1)));
  uint32_t abort_count = 0U;
  EXPECT_CALL(mock_acl, aclrtStreamAbort(testing::_)).WillRepeatedly(testing::Invoke([&abort_count](aclrtStream) {
    ++abort_count;
    return ACL_SUCCESS;
  }));
  EXPECT_CALL(mock_acl, aclrtNotifyBatchReset(testing::_, testing::_)).WillRepeatedly(testing::Return(ACL_SUCCESS));

  EXPECT_NE(cli_.BatchPutAsync(&desc, 1, &query_handle), SUCCESS);
  EXPECT_EQ(query_handle, nullptr);
  EXPECT_TRUE(DevChannel(cli_).transfer_failure_latched_);
  EXPECT_EQ(DevChannel(cli_).transfer_failure_status_, static_cast<Status>(1));
  EXPECT_GE(abort_count, 1U);
  EXPECT_TRUE(DevChannel(cli_).pending_device_handles_.empty());

  const uint32_t abort_count_after_failure = abort_count;
  EXPECT_EQ(cli_.BatchPutAsync(&desc, 1, &query_handle), FAILED);
  EXPECT_EQ(query_handle, nullptr);
  EXPECT_EQ(abort_count, abort_count_after_failure);
  EXPECT_TRUE(DevChannel(cli_).pending_device_handles_.empty());
  llm::AclRuntimeStub::UnInstall(&mock_acl);
}

TEST_F(HixlCSClientRuntimeArgsFixture, BatchPutUbDeviceValueWaitFail) {
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  void *qh = nullptr;

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);

  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(static_cast<aclError>(FAILED)));
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtNotifyBatchReset(testing::NotNull(), testing::Eq(static_cast<size_t>(1U))))
      .Times(1)
      .WillRepeatedly(testing::Return(ACL_SUCCESS));

  const Status ret = cli_.BatchPutAsync(&desc, 1, &qh);

  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(ret, FAILED);
  EXPECT_TRUE(DevChannel(cli_).transfer_failure_latched_);
  EXPECT_FALSE(DevChannel(cli_).abort_active_slot_);
  EXPECT_TRUE(DevChannel(cli_).pending_device_handles_.empty());
  ExpectFreeSlotsAreUnique(cli_.device_id_);
}

TEST_F(HixlCSClientRuntimeArgsFixture, BatchPutDeviceAsyncMemcpyFailAbortsSlot) {
  HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  void *qh = nullptr;

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, testing::_, testing::_, testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(static_cast<aclError>(FAILED)));
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtNotifyBatchReset(testing::NotNull(), testing::Eq(static_cast<size_t>(1U))))
      .Times(1)
      .WillRepeatedly(testing::Return(ACL_SUCCESS));

  const Status ret = cli_.BatchPutAsync(&desc, 1, &qh);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(ret, FAILED);
  EXPECT_TRUE(DevChannel(cli_).transfer_failure_latched_);
  EXPECT_FALSE(DevChannel(cli_).abort_active_slot_);
  EXPECT_TRUE(DevChannel(cli_).pending_device_handles_.empty());
  ExpectFreeSlotsAreUnique(cli_.device_id_);
}

TEST_F(HixlCSClientRuntimeArgsFixture, BatchPutDeviceValueWaitSingleTask) {
  ExpectAsyncValueWaitCount(kListNum1, 1U);
}

TEST_F(HixlCSClientRuntimeArgsFixture, BatchPutDeviceValueWaitExactInterval) {
  ExpectAsyncValueWaitCount(kNotifyWaitTaskInterval, 1U);
}

TEST_F(HixlCSClientRuntimeArgsFixture, BatchPutDeviceValueWaitTailAfterInterval) {
  ExpectAsyncValueWaitCount(kNotifyWaitTaskInterval + 1U, 2U);
}

TEST_F(HixlCSClientRuntimeArgsFixture, BatchPutDeviceValueWaitMultipleIntervals) {
  ExpectAsyncValueWaitCount(kNotifyWaitTaskInterval * 2U, 2U);
}

TEST_F(HixlCSClientRuntimeArgsFixture, BatchPutDeviceUsesNonKernelAlignedConfiguredBoundary) {
  ASSERT_EQ(GlobalConfig::Parse(R"({"transfer_config.max_transfer_count_per_batch":1022})", cli_.global_config_),
            SUCCESS);
  ExpectAsyncValueWaitCount(1023U, 2U);
}

TEST_F(HixlCSClientRuntimeArgsFixture, DeviceValueWaitUsesDefaultBoundaryWhenBatchSettingDisabled) {
  ASSERT_EQ(GlobalConfig::Parse(R"({"transfer_config.max_transfer_count_per_batch":1022})", cli_.global_config_),
            SUCCESS);
  cli_.configurable_transfer_supported_ = false;
  DevChannel(cli_).ctx_.configurable_transfer_supported = false;
  ExpectAsyncValueWaitCount(kNotifyWaitTaskInterval + 1U, 2U);
}

// With the arena disabled a launch takes the runtime path and the completion flag is a per-transfer host flag.
TEST_F(HixlCSClientRuntimeArgsFixture, DisabledArenaLaunchesOnRuntimePath) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  EXPECT_FALSE(pool->Enabled());
  auto &channel = DevChannel(cli_);
  EXPECT_FALSE(channel.use_pooled_flag_);

  DeviceCompleteHandle *handle = SubmitAsyncTransfer(cli_, SetupBatchTransfer(false));
  ASSERT_NE(handle, nullptr);
  EXPECT_FALSE(handle->pooled_flag);
  ASSERT_EQ(handle->kernel_args.size(), 1U);
  // The argument package of the launch is a temporary device buffer instead of a pooled slot.
  EXPECT_NE(handle->kernel_args.front().temporary_dev_, nullptr);
  EXPECT_EQ(handle->kernel_args.front().slot_index_, -1);
}

// Without a configured limit the pool creates a default ~32 MiB spillable arena: normal launches come from the
// pooled arena, and when exhausted they spill cleanly to temporary runtime allocations instead of failing.
TEST_F(HixlCSClientUnsetArgsFixture, UnsetLimitLaunchesFromDefaultSpillablePool) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  EXPECT_TRUE(pool->Enabled());
  EXPECT_TRUE(pool->AllowsSpill());
  EXPECT_FALSE(pool->IsStrictLimit());
  auto &channel = DevChannel(cli_);
  EXPECT_TRUE(channel.use_pooled_flag_);

  DeviceCompleteHandle *handle = SubmitAsyncTransfer(cli_, SetupBatchTransfer(false));
  ASSERT_NE(handle, nullptr);
  EXPECT_TRUE(handle->pooled_flag);
  ASSERT_EQ(handle->kernel_args.size(), 1U);
  EXPECT_GE(handle->kernel_args.front().slot_index_, 0);
  EXPECT_EQ(handle->kernel_args.front().temporary_dev_, nullptr);
}

TEST_F(HixlCSClientUnsetArgsFixture, DefaultSpillablePoolFallsBackToRuntimeWhenExhausted) {
  auto *pool = ArgsPoolOf(cli_);
  ASSERT_NE(pool, nullptr);
  ASSERT_TRUE(pool->AllowsSpill());
  auto &channel = DevChannel(cli_);
  ASSERT_TRUE(channel.use_pooled_flag_);

  // Exhaust all pooled slots and flags to verify automatic spill to temporary runtime buffers/flags.
  const HixlOneSideOpDesc desc = SetupBatchTransfer(false);
  const uint32_t total_slots = pool->slot_bits_.SlotCount();
  std::vector<TransferKernelArgsBuffer> held_slots;
  held_slots.reserve(total_slots);
  for (uint32_t i = 0U; i < total_slots; ++i) {
    TransferKernelArgsBuffer slot;
    void *param_dev = nullptr;
    HixlOneSideOpParam param{};
    param.list_num = 1U;
    ASSERT_EQ(pool->Acquire(&desc, 1U, param, slot, param_dev), SUCCESS);
    ASSERT_FALSE(slot.IsTemporary());
    held_slots.push_back(std::move(slot));
  }
  std::vector<uint32_t> held_flags;
  held_flags.reserve(pool->FlagCount());
  uint32_t idx = 0U;
  while (pool->AcquireFlag(idx) == SUCCESS) {
    held_flags.push_back(idx);
  }
  ASSERT_EQ(held_flags.size(), pool->FlagCount());

  DeviceCompleteHandle *spilled = SubmitAsyncTransfer(cli_, desc);
  ASSERT_NE(spilled, nullptr);
  EXPECT_FALSE(spilled->pooled_flag);
  EXPECT_NE(spilled->host_flag, nullptr);
  ASSERT_EQ(spilled->kernel_args.size(), 1U);
  EXPECT_TRUE(spilled->kernel_args.front().IsTemporary());

  // Release spilled handle cleanly and restore pool resources.
  *static_cast<uint64_t *>(spilled->host_flag) = 1ULL;
  HixlCompleteStatus st = HIXL_COMPLETE_STATUS_WAITING;
  EXPECT_EQ(cli_.QueryCompleteStatus(spilled, &st), SUCCESS);
  EXPECT_EQ(st, HIXL_COMPLETE_STATUS_COMPLETED);
  for (auto &slot : held_slots) {
    pool->Release(slot);
  }
  for (const uint32_t flag_idx : held_flags) {
    pool->ReleaseFlag(flag_idx);
  }
}

// On the runtime path a completion frees a temporary device buffer and the host flag of the transfer. Both are
// runtime calls, so each one runs in the context of the slot stream and the context of the caller is restored.
TEST_F(HixlCSClientRuntimeArgsFixture, RuntimePathCompletionSwitchesContextOnlyToFreeResources) {
  DeviceCompleteHandle *handle = SubmitAsyncTransfer(cli_, SetupBatchTransfer(false));
  ASSERT_NE(handle, nullptr);
  ASSERT_FALSE(handle->pooled_flag);
  const aclrtContext caller_ctx = reinterpret_cast<aclrtContext>(0x1234U);
  const aclrtContext slot_ctx = handle->shared_slot->ctx;
  ASSERT_NE(slot_ctx, nullptr);
  ContextRecordingAclRuntimeStub acl;
  llm::AclRuntimeStub::Install(&acl);
  ASSERT_EQ(aclrtSetCurrentContext(caller_ctx), ACL_SUCCESS);
  HixlCompleteStatus status = HIXL_COMPLETE_STATUS_WAITING;
  ASSERT_EQ(cli_.QueryCompleteStatus(handle, &status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_WAITING);
  // A poll that finds the transfer still running makes no runtime call at all.
  EXPECT_EQ(acl.get_calls_, 0U);
  EXPECT_EQ(acl.set_calls_, std::vector<aclrtContext>({caller_ctx}));

  *static_cast<uint64_t *>(handle->host_flag) = kDeviceFlagDoneValueForTest;
  ASSERT_EQ(cli_.QueryCompleteStatus(handle, &status), SUCCESS);
  aclrtContext current = nullptr;
  EXPECT_EQ(aclrtGetCurrentContext(&current), ACL_SUCCESS);
  llm::AclRuntimeStub::UnInstall(&acl);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(acl.free_ctx_, slot_ctx);
  EXPECT_EQ(acl.free_host_ctx_, slot_ctx);
  // The completion only ever switches to the slot stream and back to the caller.
  for (const aclrtContext ctx : acl.set_calls_) {
    EXPECT_TRUE((ctx == slot_ctx) || (ctx == caller_ctx)) << ctx;
  }
  EXPECT_EQ(current, caller_ctx);
}

// Without the kernel argument pool the completion flag is host memory that the runtime allocates. That allocation
// happens in the context of the slot as well, so the transfer still switches context once.
TEST_F(HixlCSClientRuntimeArgsFixture, RuntimePathAsyncTransferSwitchesOnlyToTheSlotContext) {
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
    ASSERT_FALSE(handle->pooled_flag);
    EXPECT_EQ(acl.set_calls_, std::vector<aclrtContext>({handle->shared_slot->ctx, caller_ctx}));
    // The completion flag is host memory here, and it is allocated while the context of the slot is current.
    ASSERT_FALSE(acl.malloc_host_ctxs_.empty());
    for (const aclrtContext ctx : acl.malloc_host_ctxs_) {
      EXPECT_EQ(ctx, handle->shared_slot->ctx);
    }
  }
}

// In default spillable mode, failing to register the optional pooled flag block falls back to the legacy
// completion-flag path instead of failing HixlCSClient::Create.
TEST_F(HixlCSClientUnsetArgsFixture, DefaultSpillablePoolFallsBackToLegacyFlagWhenPooledFlagRegFails) {
  const EndpointDesc src = MakeLocalEndpoint();
  const EndpointDesc dst = MakeRemoteEndpoint();
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kDummyPort;
  desc.local_endpoint = &src;
  desc.remote_endpoint = &dst;

  ResetMemRegRecord();
  SetMemRegFailureOnCall(1U, HCCL_E_INTERNAL);
  HixlCSClient other;
  ASSERT_EQ(other.Create(&desc, &config), SUCCESS);
  ResetMemRegRecord();

  auto &other_channel = DevChannel(other);
  EXPECT_FALSE(other_channel.use_pooled_flag_);
  EXPECT_EQ(other_channel.pooled_flag_mem_handle_, nullptr);
  EXPECT_NE(other_channel.flag_mem_handle_, nullptr);
  EXPECT_EQ(other.Destroy(), SUCCESS);
}

}  // namespace hixl
