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
 * @file transfer_pool_exception_unittest.cc
 * @brief TransferPool 错误标志路径、同步入口与主机异常回调用例
 */

#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <vector>
#include "cs/transfer_pool_test_helpers.h"
namespace hixl {

namespace {

using namespace transfer_pool_test;

TEST_F(TransferPoolTest, ErrFlagOnUbAttachedA5UsesHostMappedPath) {
  llm::AclRuntimeStub::SetInstance(
      std::make_shared<ConnectTypeAclRuntimeStub>(ACL_HOST_DEVICE_CONNECT_TYPE_UB, "Ascend950A"));
  auto *pool = TransferPool::GetInstance(kTransferPoolA5DevId);
  ASSERT_NE(pool, nullptr);
  // The stub counts registrations for the whole process, so the case reasons about what its own initialize added.
  const uint64_t host_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh);
  const uint64_t device_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagDevSvmMapHost);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 2U);
  for (const auto &slot : slots) {
    EXPECT_NE(slot.err_flag_host_addr, nullptr);
    EXPECT_NE(slot.err_flag_dev_addr, 0U);
  }
  EXPECT_GT(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh) - host_mapped_before, 0U);
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagDevSvmMapHost) - device_mapped_before, 0U);
  pool->Finalize();
}

// A2/A3 drivers reject the link type query, so Gen1/Gen2 must decide from the SoC alone and never ask.
TEST_F(TransferPoolTest, ErrFlagOnA2UsesDeviceMappedPathWithoutLinkQuery) {
  auto acl_stub = std::make_shared<ConnectTypeAclRuntimeStub>(-1, "Ascend910B1");
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolA2DevId);
  ASSERT_NE(pool, nullptr);
  // The stub counts registrations for the whole process, so the case reasons about what its own initialize added.
  const uint64_t host_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh);
  const uint64_t device_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagDevSvmMapHost);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 2U);
  for (const auto &slot : slots) {
    EXPECT_NE(slot.err_flag_host_addr, nullptr);
    EXPECT_NE(slot.err_flag_dev_addr, 0U);
  }
  // Host VA comes from DEV_SVM_MAP_HOST mapping; writable from host side.
  *slots[0].err_flag_host_addr = 1U;
  EXPECT_EQ(*slots[0].err_flag_host_addr, 1U);
  EXPECT_EQ(acl_stub->link_query_count_, 0U);
  EXPECT_GT(AscendHalStubGetHostRegisterCountByFlag(kRegFlagDevSvmMapHost) - device_mapped_before, 0U);
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh) - host_mapped_before, 0U);
  pool->Finalize();
}

// Within kDefault only a positive PCIe report moves the block to the device: a PCIe-attached A5 board
// behaves like A2/A3.
TEST_F(TransferPoolTest, ErrFlagOnPcieAttachedA5UsesDeviceMappedPath) {
  llm::AclRuntimeStub::SetInstance(
      std::make_shared<ConnectTypeAclRuntimeStub>(ACL_HOST_DEVICE_CONNECT_TYPE_PCIE, "Ascend950A"));
  auto *pool = TransferPool::GetInstance(kTransferPoolA5PcieDevId);
  ASSERT_NE(pool, nullptr);
  // The stub counts registrations for the whole process, so the case reasons about what its own initialize added.
  const uint64_t host_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh);
  const uint64_t device_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagDevSvmMapHost);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 2U);
  for (const auto &slot : slots) {
    EXPECT_NE(slot.err_flag_host_addr, nullptr);
    EXPECT_NE(slot.err_flag_dev_addr, 0U);
  }
  EXPECT_GT(AscendHalStubGetHostRegisterCountByFlag(kRegFlagDevSvmMapHost) - device_mapped_before, 0U);
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh) - host_mapped_before, 0U);
  pool->Finalize();
}

// A kDefault SoC whose driver cannot report the link keeps the host-mapped block instead of failing.
TEST_F(TransferPoolTest, ErrFlagOnA5WithoutLinkReportUsesHostMappedPath) {
  auto acl_stub = std::make_shared<ConnectTypeAclRuntimeStub>(-1, "Ascend950A");
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolA5DevId);
  ASSERT_NE(pool, nullptr);
  // The stub counts registrations for the whole process, so the case reasons about what its own initialize added.
  const uint64_t host_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh);
  const uint64_t device_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagDevSvmMapHost);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 2U);
  for (const auto &slot : slots) {
    EXPECT_NE(slot.err_flag_host_addr, nullptr);
    EXPECT_NE(slot.err_flag_dev_addr, 0U);
  }
  EXPECT_EQ(acl_stub->link_query_count_, 1U);
  EXPECT_GT(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh) - host_mapped_before, 0U);
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagDevSvmMapHost) - device_mapped_before, 0U);
  pool->Finalize();
}

TEST_F(TransferPoolTest, SyncEntryAddContainsErrFlagAndNotifyId) {
  auto acl_stub = std::make_shared<SyncEntryCaptureAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolSyncEntryDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  ASSERT_FALSE(acl_stub->captured_entries_.empty());

  const HixlTransferContextSyncEntry &entry = acl_stub->captured_entries_.front();
  EXPECT_EQ(entry.op, TRANSFER_CONTEXT_OP_ADD);
  EXPECT_NE(entry.err_flag_dev_va, 0U);
  EXPECT_NE(entry.notify_id, 0U);
  pool->Finalize();
}

TEST_F(TransferPoolTest, Hcomm930UsesHostExceptionRegistration) {
  SetHcommVersionNum(90300000);
  auto acl_stub = std::make_shared<SyncParamCaptureAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolSyncParamDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  ASSERT_FALSE(acl_stub->captured_params_.empty());
  EXPECT_EQ(acl_stub->captured_params_.front().host_exception_enabled, 1U);
  EXPECT_TRUE(pool->host_exception_enabled_);
  pool->Finalize();
}

class TransferPoolLegacyHcommTest : public TransferPoolTest, public testing::WithParamInterface<int32_t> {};

TEST_P(TransferPoolLegacyHcommTest, UsesDeviceExceptionRegistration) {
  SetHcommVersionNum(GetParam());
  auto acl_stub = std::make_shared<SyncParamCaptureAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolSyncParamDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  ASSERT_FALSE(acl_stub->captured_params_.empty());
  EXPECT_EQ(acl_stub->captured_params_.front().host_exception_enabled, 0U);
  EXPECT_EQ(GetRegisteredHostExceptionCallback(), nullptr);
  EXPECT_NE(GetRegisteredExceptionCallback(), nullptr);
  EXPECT_FALSE(pool->host_exception_enabled_);
  pool->Finalize();
}

INSTANTIATE_TEST_SUITE_P(HcommBelow930, TransferPoolLegacyHcommTest, testing::Values(90200000, 90299999));

class TransferPoolLegacySocTest : public TransferPoolTest, public testing::WithParamInterface<const char *> {};

TEST_P(TransferPoolLegacySocTest, Hcomm930UsesDeviceExceptionRegistration) {
  SetHcommVersionNum(90300000);
  auto acl_stub = std::make_shared<SyncParamCaptureAclRuntimeStub>();
  acl_stub->soc_name_ = GetParam();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolSyncParamDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  ASSERT_FALSE(acl_stub->captured_params_.empty());
  EXPECT_EQ(acl_stub->captured_params_.front().host_exception_enabled, 0U);
  EXPECT_EQ(GetRegisteredHostExceptionCallback(), nullptr);
  EXPECT_NE(GetRegisteredExceptionCallback(), nullptr);
  EXPECT_FALSE(pool->host_exception_enabled_);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 1U);
  EXPECT_EQ(slots.front().flag_dev_addr, 0U);
  pool->Finalize();
}

INSTANTIATE_TEST_SUITE_P(A2AndA3, TransferPoolLegacySocTest, testing::Values("Ascend910B1", "Ascend910_9391"));

TEST_F(TransferPoolTest, SyncParamDisablesHostExceptionWhenUnsupported) {
  SetRegisterHostExceptionResult(HCCL_E_NOT_SUPPORT);
  auto acl_stub = std::make_shared<SyncParamCaptureAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolSyncParamDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  ASSERT_FALSE(acl_stub->captured_params_.empty());
  EXPECT_EQ(acl_stub->captured_params_.front().host_exception_enabled, 0U);
  pool->Finalize();
}

TEST_F(TransferPoolTest, ErrFlagHostRegisterFailStillInitializes) {
  llm::AclRuntimeStub::SetInstance(std::make_shared<SocNameAclRuntimeStub>("Ascend950A"));
  const GlobalConfig limit_config = MakeInflightDescConfig(819200);
  // Fail only the small err-flag mapping; the kernel argument arena is much larger and must still register.
  AscendHalStubSetHostRegisterFailBelowSize(1024U * 1024U);
  auto *pool = TransferPool::GetInstance(kTransferPoolHostRegFailDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U, &limit_config), SUCCESS);
  EXPECT_TRUE(pool->GetKernelArgsPool()->Enabled());

  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 2U);
  for (const auto &slot : slots) {
    EXPECT_EQ(slot.err_flag_host_addr, nullptr);
    EXPECT_EQ(slot.err_flag_dev_addr, 0U);
  }

  TransferPool::SlotHandle handle{};
  ASSERT_EQ(pool->Acquire(&handle), SUCCESS);
  pool->Release(handle);
  AscendHalStubReset();
  pool->Finalize();
}

TEST_F(TransferPoolTest, InitializeAlwaysAllocatesHcommThreads) {
  auto *pool = TransferPool::GetInstance(kTransferPoolSkipHcommDevId);
  ASSERT_NE(pool, nullptr);
  ResetThreadLifecycleStats();
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  EXPECT_EQ(GetThreadAllocCallCount(), 1U);
  TransferPool::SlotHandle handle{};
  ASSERT_EQ(pool->Acquire(&handle), SUCCESS);
  EXPECT_NE(handle.thread, static_cast<ThreadHandle>(0));
  ASSERT_EQ(pool->EnsureUbMemStream(handle), SUCCESS);
  EXPECT_NE(handle.ubmem_stream, nullptr);
  pool->Release(handle);
  pool->Finalize();
  EXPECT_EQ(GetThreadFreeCallCount(), 1U);
}

// ==================== host exception callback tests ====================

TEST_F(TransferPoolTest, HostExceptionCallbackSurvivesPeerPoolFinalize) {
  auto acl_stub = std::make_shared<HostExcAbortCountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);

  auto *pool_a = TransferPool::GetInstance(kTransferPoolHostExcDevId);
  auto *pool_b = TransferPool::GetInstance(kTransferPoolHostExcBDevId);
  ASSERT_NE(pool_a, nullptr);
  ASSERT_NE(pool_b, nullptr);
  ASSERT_EQ(pool_a->Initialize(1U), SUCCESS);
  ASSERT_EQ(pool_b->Initialize(1U), SUCCESS);
  const HcommExceptionCallback registered = GetRegisteredHostExceptionCallback();
  ASSERT_NE(registered, nullptr);

  TransferPool::SlotHandle hb{};
  ASSERT_EQ(pool_b->Acquire(&hb), SUCCESS);
  ASSERT_NE(hb.err_flag_host_addr, nullptr);

  // pool_a 收尾后 pool_b 仍存活：进程级回调不得被注销
  pool_a->Finalize();
  EXPECT_EQ(GetRegisteredHostExceptionCallback(), registered);

  // pool_b 仍能收到异常并 abort
  acl_stub->abort_count_ = 0U;
  ASSERT_TRUE(InvokeHostExceptionCallback(kTransferPoolHostExcBDevId, hb.thread));
  EXPECT_EQ(*hb.err_flag_host_addr, 1U);
  EXPECT_EQ(acl_stub->abort_count_.load(), 1U);
  pool_b->Release(hb);

  // Finalize 不注销回调（注销只在 ~TransferPool），pool 对象仍存活
  pool_b->Finalize();
  EXPECT_EQ(GetRegisteredHostExceptionCallback(), registered);
}

TEST_F(TransferPoolTest, HostExceptionRoutesRemappedLogicDeviceToUserDevicePool) {
  auto acl_stub = std::make_shared<HostExcDeviceMappingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(acl_stub->user_device_id_);
  auto *other_pool = TransferPool::GetInstance(acl_stub->logic_device_id_);
  ASSERT_NE(pool, nullptr);
  ASSERT_NE(other_pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  ASSERT_EQ(other_pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle handle{};
  TransferPool::SlotHandle other{};
  ASSERT_EQ(pool->Acquire(&handle), SUCCESS);
  ASSERT_EQ(other_pool->Acquire(&other), SUCCESS);
  ASSERT_NE(handle.err_flag_host_addr, nullptr);
  ASSERT_NE(other.err_flag_host_addr, nullptr);

  ASSERT_TRUE(InvokeHostExceptionCallback(acl_stub->logic_device_id_, handle.thread));

  EXPECT_EQ(*handle.err_flag_host_addr, 1U);
  EXPECT_EQ(*other.err_flag_host_addr, 0U);
  EXPECT_EQ(acl_stub->abort_count_.load(), 1U);
  pool->Release(handle);
  other_pool->Release(other);
  pool->Finalize();
  other_pool->Finalize();
}

TEST_F(TransferPoolTest, HostExceptionIgnoresUnmatchedThreadAndInvalidArgs) {
  auto acl_stub = std::make_shared<HostExcAbortCountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolHostExcDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  ASSERT_NE(h.err_flag_host_addr, nullptr);
  acl_stub->abort_count_ = 0U;

  HcommExceptionCallback cb = GetRegisteredHostExceptionCallback();
  ASSERT_NE(cb, nullptr);
  // info 为 null
  cb(nullptr, GetRegisteredHostExceptionUserData());
  HcommExceptionInfo info{};
  info.header.magicWord = HCOMM_EXCEPTION_MAGIC_WORD;
  info.header.version = HCOMM_EXCEPTION_VERSION;
  info.header.size = sizeof(HcommExceptionInfo);
  info.deviceId = static_cast<uint32_t>(kTransferPoolHostExcDevId);
  info.thread = h.thread;
  // userData magic 错误
  uint32_t bogus_magic = 0U;
  cb(&info, &bogus_magic);
  // Invalid ABI headers must not mark or abort the matching active slot.
  info.header.magicWord = 0U;
  cb(&info, GetRegisteredHostExceptionUserData());
  EXPECT_EQ(*h.err_flag_host_addr, 0U);
  EXPECT_EQ(acl_stub->abort_count_.load(), 0U);
  info.header.magicWord = HCOMM_EXCEPTION_MAGIC_WORD;
  info.header.version = HCOMM_EXCEPTION_VERSION + 1U;
  cb(&info, GetRegisteredHostExceptionUserData());
  EXPECT_EQ(*h.err_flag_host_addr, 0U);
  EXPECT_EQ(acl_stub->abort_count_.load(), 0U);
  info.header.version = HCOMM_EXCEPTION_VERSION;
  // thread 不匹配
  info.thread = h.thread + 12345U;
  cb(&info, GetRegisteredHostExceptionUserData());

  EXPECT_EQ(*h.err_flag_host_addr, 0U);
  EXPECT_EQ(acl_stub->abort_count_.load(), 0U);

  pool->Release(h);
  pool->Finalize();
}

TEST_F(TransferPoolTest, HostExceptionAbortIsSingleShotPerSlotUse) {
  auto acl_stub = std::make_shared<HostExcAbortCountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolHostExcDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);

  acl_stub->abort_count_ = 0U;
  ASSERT_TRUE(InvokeHostExceptionCallback(kTransferPoolHostExcDevId, h.thread));
  EXPECT_EQ(acl_stub->abort_count_.load(), 1U);
  ASSERT_TRUE(InvokeHostExceptionCallback(kTransferPoolHostExcDevId, h.thread));
  EXPECT_EQ(acl_stub->abort_count_.load(), 1U);

  // 用户路径 Abort 必须跳过第二次 stream abort
  pool->Abort(h);
  EXPECT_EQ(acl_stub->abort_count_.load(), 1U);

  // slot 已重建并可再次 Acquire；再次异常重新触发一次 abort
  TransferPool::SlotHandle h2{};
  ASSERT_EQ(pool->Acquire(&h2), SUCCESS);
  ASSERT_TRUE(InvokeHostExceptionCallback(kTransferPoolHostExcDevId, h2.thread));
  EXPECT_EQ(acl_stub->abort_count_.load(), 2U);

  pool->Release(h2);
  pool->Finalize();
}

TEST_F(TransferPoolTest, HostExceptionAfterFinalizeIsIgnored) {
  auto acl_stub = std::make_shared<HostExcAbortCountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolHostExcDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  const HcommExceptionCallback registered = GetRegisteredHostExceptionCallback();
  ASSERT_NE(registered, nullptr);

  pool->Finalize();
  // Finalize 不注销回调（注销只在 ~TransferPool），pool 对象仍存活，回调靠 inited_ 自守
  EXPECT_EQ(GetRegisteredHostExceptionCallback(), registered);

  acl_stub->abort_count_ = 0U;
  ASSERT_TRUE(InvokeHostExceptionCallback(kTransferPoolHostExcDevId, 999999ULL));
  EXPECT_EQ(acl_stub->abort_count_.load(), 0U);
}

// hcomm 会在 Register/Unregister 持内部锁期间回调注册方。若 hixl 在 mu_ 下注册，回调内再次取 mu_ 会自死锁。
// 这里让 stub 在 Register 的调用栈内同步触发一次回调，用 wait_for 把死锁转成失败而不是永久挂起。
TEST_F(TransferPoolTest, HostExceptionCallbackRegistrationIsReentrancySafe) {
  auto *pool = TransferPool::GetInstance(kTransferPoolHostExcDevId);
  ASSERT_NE(pool, nullptr);
  SetRegisterHostExceptionReentrantInfo(static_cast<uint32_t>(kTransferPoolHostExcDevId), 0U);

  auto init_future = std::async(std::launch::async, [pool]() { return pool->Initialize(1U); });
  ASSERT_EQ(init_future.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  EXPECT_EQ(init_future.get(), SUCCESS);
  EXPECT_NE(GetRegisteredHostExceptionCallback(), nullptr);

  ClearRegisterHostExceptionReentrantInfo();
  pool->Finalize();
}

}  // namespace

}  // namespace hixl
