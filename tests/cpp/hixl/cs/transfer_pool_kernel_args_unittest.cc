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
 * @file transfer_pool_kernel_args_unittest.cc
 * @brief TransferPool 内核参数池的申请、配置与路径选择用例
 */

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>
#include "cs/transfer_pool_test_helpers.h"
namespace hixl {

namespace {

using namespace transfer_pool_test;

TEST_F(TransferPoolTest, TransferKernelArgsPoolAcquireRelease) {
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  ASSERT_EQ(pool.Initialize(kLargeArenaDesc), SUCCESS);

  HixlOneSideOpDesc descs[2]{};
  descs[0].len = 8U;
  descs[1].len = 8U;
  HixlOneSideOpParam param{};
  param.list_num = 2U;

  TransferKernelArgsBuffer first{};
  void *first_dev = nullptr;
  ASSERT_EQ(pool.Acquire(descs, 2U, param, first, first_dev), SUCCESS);
  ASSERT_NE(first_dev, nullptr);
  pool.Release(first);
  // A released buffer is empty, so handing it back again must not return its slot to the free list twice.
  EXPECT_NO_THROW(pool.Release(first));

  TransferKernelArgsBuffer second{};
  void *second_dev = nullptr;
  ASSERT_EQ(pool.Acquire(descs, 2U, param, second, second_dev), SUCCESS);
  EXPECT_EQ(second_dev, first_dev);
  // The doubly released slot must not be handed out again while second still owns it.
  TransferKernelArgsBuffer third{};
  void *third_dev = nullptr;
  ASSERT_EQ(pool.Acquire(descs, 2U, param, third, third_dev), SUCCESS);
  EXPECT_NE(third_dev, second_dev);
  pool.Release(second);
  pool.Release(third);
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolMovedFromPooledBufferStaysBorrowed) {
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  ASSERT_EQ(pool.Initialize(kLargeArenaDesc), SUCCESS);

  HixlOneSideOpDesc desc{};
  desc.len = 8U;
  HixlOneSideOpParam param{};
  param.list_num = 1U;
  TransferKernelArgsBuffer source{};
  void *source_dev = nullptr;
  ASSERT_EQ(pool.Acquire(&desc, 1U, param, source, source_dev), SUCCESS);
  TransferKernelArgsBuffer owner = std::move(source);
  // A moved-from buffer is empty, so releasing it must not hand the slot back while owner still holds it.
  pool.Release(source);
  TransferKernelArgsBuffer other{};
  void *other_dev = nullptr;
  ASSERT_EQ(pool.Acquire(&desc, 1U, param, other, other_dev), SUCCESS);
  EXPECT_NE(other_dev, source_dev);
  pool.Release(owner);
  pool.Release(other);
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolMovedFromTemporaryBufferIsReleasedOnce) {
  auto acl_stub = std::make_shared<CountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  // An arena disabled by transfer_config.max_inflight_desc takes the runtime path for every borrow.
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  ASSERT_EQ(pool.Initialize(kMaxInflightDescDisabled), SUCCESS);
  ASSERT_FALSE(pool.Enabled());
  const uint32_t free_count_before = acl_stub->free_count_;

  HixlOneSideOpDesc desc{};
  desc.len = 8U;
  HixlOneSideOpParam param{};
  param.list_num = 1U;
  TransferKernelArgsBuffer source{};
  void *source_dev = nullptr;
  ASSERT_EQ(pool.Acquire(&desc, 1U, param, source, source_dev), SUCCESS);
  TransferKernelArgsBuffer moved = std::move(source);
  pool.Release(source);
  pool.Release(moved);

  TransferKernelArgsBuffer assign_source{};
  void *assign_dev = nullptr;
  ASSERT_EQ(pool.Acquire(&desc, 1U, param, assign_source, assign_dev), SUCCESS);
  TransferKernelArgsBuffer assigned;
  assigned = std::move(assign_source);
  pool.Release(assign_source);
  pool.Release(assigned);
  // Each temporary buffer is freed exactly once; the moved-from buffers release nothing.
  EXPECT_EQ(acl_stub->free_count_ - free_count_before, 2U);
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolRejectsOversizedDescriptorBatch) {
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  ASSERT_EQ(pool.Initialize(kLargeArenaDesc), SUCCESS);

  HixlOneSideOpDesc descs[kMaxDeviceKernelDescNum]{};
  HixlOneSideOpParam param{};
  param.list_num = kMaxDeviceKernelDescNum + 1U;
  TransferKernelArgsBuffer buffer{};
  void *param_dev = nullptr;
  // The count is validated before any descriptor is read, so the array is never indexed past its end.
  EXPECT_EQ(pool.Acquire(descs, kMaxDeviceKernelDescNum + 1U, param, buffer, param_dev), PARAM_INVALID);
  EXPECT_EQ(param_dev, nullptr);
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolRuntimePathWhenArenaDisabled) {
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  ASSERT_EQ(pool.Initialize(kMaxInflightDescDisabled), SUCCESS);

  HixlOneSideOpDesc desc{};
  desc.len = 8U;
  HixlOneSideOpParam param{};
  param.list_num = 1U;
  TransferKernelArgsBuffer buffer{};
  void *param_dev = nullptr;
  ASSERT_EQ(pool.Acquire(&desc, 1U, param, buffer, param_dev), SUCCESS);
  ASSERT_NE(param_dev, nullptr);
  // The temporary buffer is device memory, so the kernel must read it in place.
  EXPECT_FALSE(static_cast<const HixlOneSideOpParam *>(param_dev)->args_on_host);
  pool.Release(buffer);
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolExhaustedReturnsResourceExhausted) {
  auto acl_stub = std::make_shared<CountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  // An explicitly sized 1 MB arena is strict: every slot can be borrowed, but nothing beyond that.
  ASSERT_EQ(pool.Initialize(kSmallArenaDesc), SUCCESS);

  HixlOneSideOpDesc desc{};
  desc.len = 8U;
  HixlOneSideOpParam param{};
  param.list_num = 1U;
  const uint32_t malloc_count_before = acl_stub->malloc_count_;
  std::vector<TransferKernelArgsBuffer> buffers(kSmallArenaSlotCount);
  for (auto &buffer : buffers) {
    void *param_dev = nullptr;
    ASSERT_EQ(pool.Acquire(&desc, 1U, param, buffer, param_dev), SUCCESS);
    ASSERT_NE(param_dev, nullptr);
  }
  // The explicitly sized pool must not silently spill to the runtime memcpy path when it runs dry.
  TransferKernelArgsBuffer overflow{};
  void *overflow_dev = nullptr;
  EXPECT_EQ(pool.Acquire(&desc, 1U, param, overflow, overflow_dev), RESOURCE_EXHAUSTED);
  EXPECT_EQ(overflow_dev, nullptr);
  EXPECT_EQ(acl_stub->malloc_count_, malloc_count_before);

  // Releasing a slot lets the next borrow stay on the pooled path without touching the runtime allocator.
  pool.Release(buffers.front());
  TransferKernelArgsBuffer reused{};
  void *reused_dev = nullptr;
  ASSERT_EQ(pool.Acquire(&desc, 1U, param, reused, reused_dev), SUCCESS);
  EXPECT_EQ(acl_stub->malloc_count_, malloc_count_before);
  pool.Release(buffers.back());
  pool.Release(reused);
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolDisabledUsesRuntimePath) {
  auto acl_stub = std::make_shared<CountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  ASSERT_EQ(pool.Initialize(kMaxInflightDescDisabled), SUCCESS);
  ASSERT_FALSE(pool.Enabled());

  HixlOneSideOpDesc desc{};
  desc.len = 8U;
  HixlOneSideOpParam param{};
  param.list_num = 1U;
  const uint32_t malloc_count_before = acl_stub->malloc_count_;
  TransferKernelArgsBuffer buffer{};
  void *param_dev = nullptr;
  ASSERT_EQ(pool.Acquire(&desc, 1U, param, buffer, param_dev), SUCCESS);
  ASSERT_NE(param_dev, nullptr);
  // A disabled pool always takes the runtime memcpy path and can never report exhaustion.
  EXPECT_EQ(acl_stub->malloc_count_, malloc_count_before + 1U);
  pool.Release(buffer);
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolRejectsInvalidMaxInflightDesc) {
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  EXPECT_EQ(pool.Initialize(0), PARAM_INVALID);
  EXPECT_EQ(pool.Initialize(-2), PARAM_INVALID);
  EXPECT_EQ(pool.Initialize(kMaxInflightDesc + 1), PARAM_INVALID);
  // A value that is not a multiple of the descriptor capacity of one launch is rejected as well.
  EXPECT_EQ(pool.Initialize(kInflightDescPerSlot + 1), PARAM_INVALID);
  // A rejected size leaves the pool untouched, so the object can still be configured.
  EXPECT_EQ(pool.Initialize(kMaxInflightDescDisabled), SUCCESS);
  EXPECT_FALSE(pool.Enabled());
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolConcurrentAcquireRelease) {
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  // A strict 1 MB arena makes a leaked borrow visible: every slot must be free again after the threads join.
  ASSERT_EQ(pool.Initialize(kSmallArenaDesc), SUCCESS);
  constexpr uint32_t kThreads = 8U;
  constexpr uint32_t kIterations = 2000U;
  std::atomic<uint32_t> failures{0U};
  std::vector<std::thread> threads;
  threads.reserve(kThreads);
  for (uint32_t t = 0U; t < kThreads; ++t) {
    threads.emplace_back([&pool, &failures]() {
      HixlOneSideOpDesc desc{};
      desc.len = 8U;
      HixlOneSideOpParam param{};
      param.list_num = 1U;
      for (uint32_t i = 0U; i < kIterations; ++i) {
        TransferKernelArgsBuffer buffer{};
        void *param_dev = nullptr;
        if (pool.Acquire(&desc, 1U, param, buffer, param_dev) != SUCCESS) {
          ++failures;
          continue;
        }
        if (param_dev == nullptr) {
          ++failures;
        }
        pool.Release(buffer);
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
  EXPECT_EQ(failures.load(), 0U);

  HixlOneSideOpDesc desc{};
  desc.len = 8U;
  HixlOneSideOpParam param{};
  param.list_num = 1U;
  std::vector<TransferKernelArgsBuffer> buffers;
  for (uint32_t i = 0U; i < kSmallArenaSlotCount; ++i) {
    TransferKernelArgsBuffer buffer{};
    void *param_dev = nullptr;
    ASSERT_EQ(pool.Acquire(&desc, 1U, param, buffer, param_dev), SUCCESS) << i;
    buffers.push_back(std::move(buffer));
  }
  TransferKernelArgsBuffer overflow{};
  void *overflow_dev = nullptr;
  EXPECT_EQ(pool.Acquire(&desc, 1U, param, overflow, overflow_dev), RESOURCE_EXHAUSTED);
  for (auto &buffer : buffers) {
    pool.Release(buffer);
  }
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolInitializeFailsWhenRegistrationFails) {
  AscendHalStubSetHostRegisterRet(-1);
  TransferKernelArgsPool pool(kTransferPoolLaunchBufferDevId);
  // An explicitly sized arena is a hard requirement, so a failed registration is reported to the caller.
  EXPECT_NE(pool.Initialize(819200), SUCCESS);
  EXPECT_FALSE(pool.Enabled());
  // A failed registration leaves no arena behind, so a retry succeeds once the mapping works again.
  AscendHalStubReset();
  EXPECT_EQ(pool.Initialize(819200), SUCCESS);
  EXPECT_TRUE(pool.Enabled());
}

// Borrows one launch buffer and returns the args_on_host flag written into its param. The halHostRegister stub
// maps the arena onto itself, so the launch address is also the host view of the argument package.
bool AcquiredArgsOnHost(TransferKernelArgsPool &pool) {
  HixlOneSideOpDesc desc{};
  desc.len = 8U;
  HixlOneSideOpParam param{};
  param.list_num = 1U;
  TransferKernelArgsBuffer buffer{};
  void *param_dev = nullptr;
  EXPECT_EQ(pool.Acquire(&desc, 1U, param, buffer, param_dev), SUCCESS);
  const auto *written = static_cast<const HixlOneSideOpParam *>(param_dev);
  const bool args_on_host = (written != nullptr) && written->args_on_host;
  pool.Release(buffer);
  return args_on_host;
}

// Registration counts of the halHostRegister stub, so a case only reasons about the calls it caused itself.
struct HostRegisterCounts {
  uint64_t host_mapped;
  uint64_t device_mapped;
};

HostRegisterCounts ReadHostRegisterCounts() {
  return {AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh),
          AscendHalStubGetHostRegisterCountByFlag(kRegFlagDevSvmMapHost)};
}

void ExpectArenaMapping(const HostRegisterCounts &before, bool host_mapped) {
  const HostRegisterCounts after = ReadHostRegisterCounts();
  EXPECT_EQ(after.host_mapped - before.host_mapped, host_mapped ? 1U : 0U);
  EXPECT_EQ(after.device_mapped - before.device_mapped, host_mapped ? 0U : 1U);
}

// The arena follows the same host-device link rule as the error-flag block: only a device that does not own the
// shared memory gets host memory mapped to the device. The AICPU kernels of the other SoCs, A2 and A3 included,
// fail when their arguments live in host memory.
TEST_F(TransferPoolTest, TransferKernelArgsPoolOnUbAttachedA5UsesHostMappedPath) {
  llm::AclRuntimeStub::SetInstance(
      std::make_shared<ConnectTypeAclRuntimeStub>(ACL_HOST_DEVICE_CONNECT_TYPE_UB, "Ascend950A"));
  const HostRegisterCounts before = ReadHostRegisterCounts();
  TransferKernelArgsPool pool(kTransferPoolA5DevId);
  ASSERT_EQ(pool.Initialize(kLargeArenaDesc), SUCCESS);
  ExpectArenaMapping(before, true);
  // A host-mapped arena is reached across the host-device link, so the kernel has to copy the args first.
  EXPECT_TRUE(AcquiredArgsOnHost(pool));
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolOnPcieAttachedA5UsesDeviceMappedPath) {
  llm::AclRuntimeStub::SetInstance(
      std::make_shared<ConnectTypeAclRuntimeStub>(ACL_HOST_DEVICE_CONNECT_TYPE_PCIE, "Ascend950A"));
  const HostRegisterCounts before = ReadHostRegisterCounts();
  TransferKernelArgsPool pool(kTransferPoolA5PcieDevId);
  ASSERT_EQ(pool.Initialize(kLargeArenaDesc), SUCCESS);
  ExpectArenaMapping(before, false);
  EXPECT_FALSE(AcquiredArgsOnHost(pool));
}

// A kDefault SoC whose driver cannot report the link keeps the arena on the host-mapped path.
TEST_F(TransferPoolTest, TransferKernelArgsPoolOnA5WithoutLinkReportUsesHostMappedPath) {
  auto acl_stub = std::make_shared<ConnectTypeAclRuntimeStub>(-1, "Ascend950A");
  llm::AclRuntimeStub::SetInstance(acl_stub);
  const HostRegisterCounts before = ReadHostRegisterCounts();
  TransferKernelArgsPool pool(kTransferPoolA5DevId);
  ASSERT_EQ(pool.Initialize(kLargeArenaDesc), SUCCESS);
  ExpectArenaMapping(before, true);
  EXPECT_EQ(acl_stub->link_query_count_, 1U);
  EXPECT_TRUE(AcquiredArgsOnHost(pool));
}

// A2/A3 boards decide from the SoC alone and need the arena in device memory: the link type query, which their
// drivers reject, is never issued.
TEST_F(TransferPoolTest, TransferKernelArgsPoolOnA2UsesDeviceMappedPathWithoutLinkQuery) {
  auto acl_stub = std::make_shared<ConnectTypeAclRuntimeStub>(-1, "Ascend910B1");
  llm::AclRuntimeStub::SetInstance(acl_stub);
  const HostRegisterCounts before = ReadHostRegisterCounts();
  TransferKernelArgsPool pool(kTransferPoolA2DevId);
  ASSERT_EQ(pool.Initialize(kLargeArenaDesc), SUCCESS);
  ExpectArenaMapping(before, false);
  EXPECT_EQ(acl_stub->link_query_count_, 0U);
  EXPECT_FALSE(AcquiredArgsOnHost(pool));
}

TEST_F(TransferPoolTest, KernelArgsPoolIsCreatedWithTransferPoolAndRegisteredByConfiguredLimit) {
  llm::AclRuntimeStub::SetInstance(std::make_shared<CountingAclRuntimeStub>());
  auto *pool = TransferPool::GetInstance(kTransferPoolKernelArgsDevId);
  ASSERT_NE(pool, nullptr);
  // Without a transfer configuration the pool object exists but no arena is registered.
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  ASSERT_NE(pool->GetKernelArgsPool(), nullptr);
  EXPECT_FALSE(pool->GetKernelArgsPool()->Enabled());
  // A configuration without an explicit limit initializes the default ~32 MiB spillable arena once.
  const GlobalConfig unset_config = MakeInflightDescConfig(std::nullopt);
  const uint64_t host_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh);
  ASSERT_EQ(pool->Initialize(1U, &unset_config), SUCCESS);
  ASSERT_TRUE(pool->GetKernelArgsPool()->Enabled());
  EXPECT_TRUE(pool->GetKernelArgsPool()->AllowsSpill());
  EXPECT_FALSE(pool->GetKernelArgsPool()->IsStrictLimit());
  EXPECT_EQ(pool->GetKernelArgsPool()->FlagCount(), kDefaultKernelArgsPoolSlots);
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh) - host_mapped_before, 1U);

  // Subsequent callers reuse the registered arena instead of registering again.
  const GlobalConfig limit_config = MakeInflightDescConfig(819200);
  ASSERT_EQ(pool->Initialize(1U, &limit_config), SUCCESS);
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh) - host_mapped_before, 1U);

  // The last reference releases the arena together with the slot resources, and a new initialize starts over.
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  pool->Finalize();
  EXPECT_NE(pool->GetKernelArgsPool(), nullptr);
  pool->Finalize();
  pool->Finalize();
  pool->Finalize();
  EXPECT_EQ(pool->GetKernelArgsPool(), nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  ASSERT_NE(pool->GetKernelArgsPool(), nullptr);
  EXPECT_FALSE(pool->GetKernelArgsPool()->Enabled());
  pool->Finalize();
}

TEST_F(TransferPoolTest, KernelArgsPoolKeepsFirstDisabledConfig) {
  llm::AclRuntimeStub::SetInstance(std::make_shared<CountingAclRuntimeStub>());
  auto *pool = TransferPool::GetInstance(kTransferPoolKernelArgsDisabledDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  const GlobalConfig disabled_config = MakeInflightDescConfig(kMaxInflightDescDisabled);
  const uint64_t host_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh);
  ASSERT_EQ(pool->Initialize(1U, &disabled_config), SUCCESS);
  EXPECT_FALSE(pool->GetKernelArgsPool()->Enabled());
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh), host_mapped_before);

  // Once -1 disables the pool on this device, neither default (unset) nor a later explicit limit re-enables it.
  const GlobalConfig unset_config = MakeInflightDescConfig(std::nullopt);
  ASSERT_EQ(pool->Initialize(1U, &unset_config), SUCCESS);
  EXPECT_FALSE(pool->GetKernelArgsPool()->Enabled());
  const GlobalConfig limit_config = MakeInflightDescConfig(819200);
  ASSERT_EQ(pool->Initialize(1U, &limit_config), SUCCESS);
  EXPECT_FALSE(pool->GetKernelArgsPool()->Enabled());
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh), host_mapped_before);
  pool->Finalize();
  pool->Finalize();
  pool->Finalize();
  pool->Finalize();
}

TEST_F(TransferPoolTest, KernelArgsPoolDefaultModeIgnoresLaterConflictingConfigs) {
  llm::AclRuntimeStub::SetInstance(std::make_shared<CountingAclRuntimeStub>());
  auto *pool = TransferPool::GetInstance(kTransferPoolKernelArgsDisabledDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  const GlobalConfig unset_config = MakeInflightDescConfig(std::nullopt);
  const uint64_t host_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh);
  ASSERT_EQ(pool->Initialize(1U, &unset_config), SUCCESS);
  ASSERT_TRUE(pool->GetKernelArgsPool()->Enabled());
  EXPECT_TRUE(pool->GetKernelArgsPool()->AllowsSpill());

  // Later -1 or explicit strict limit (even with the same descriptor count) keeps the first spillable default pool.
  const GlobalConfig disabled_config = MakeInflightDescConfig(kMaxInflightDescDisabled);
  ASSERT_EQ(pool->Initialize(1U, &disabled_config), SUCCESS);
  EXPECT_TRUE(pool->GetKernelArgsPool()->Enabled());
  EXPECT_TRUE(pool->GetKernelArgsPool()->AllowsSpill());
  const GlobalConfig same_size_strict = MakeInflightDescConfig(kDefaultMaxInflightDesc);
  ASSERT_EQ(pool->Initialize(1U, &same_size_strict), SUCCESS);
  EXPECT_TRUE(pool->GetKernelArgsPool()->Enabled());
  EXPECT_TRUE(pool->GetKernelArgsPool()->AllowsSpill());
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh) - host_mapped_before, 1U);
  pool->Finalize();
  pool->Finalize();
  pool->Finalize();
  pool->Finalize();
}

TEST_F(TransferPoolTest, KernelArgsPoolKeepsFirstRegisteredSize) {
  llm::AclRuntimeStub::SetInstance(std::make_shared<CountingAclRuntimeStub>());
  auto *pool = TransferPool::GetInstance(kTransferPoolKernelArgsFirstSizeDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  const GlobalConfig explicit_config = MakeInflightDescConfig(819200);
  const uint64_t host_mapped_before = AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh);
  ASSERT_EQ(pool->Initialize(1U, &explicit_config), SUCCESS);
  ASSERT_TRUE(pool->GetKernelArgsPool()->Enabled());

  // A different limit, or -1, from a later caller neither re-registers nor disables the arena.
  const GlobalConfig other_config = MakeInflightDescConfig(16384);
  ASSERT_EQ(pool->Initialize(1U, &other_config), SUCCESS);
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh) - host_mapped_before, 1U);
  EXPECT_TRUE(pool->GetKernelArgsPool()->Enabled());
  const GlobalConfig disabled_config = MakeInflightDescConfig(kMaxInflightDescDisabled);
  ASSERT_EQ(pool->Initialize(1U, &disabled_config), SUCCESS);
  EXPECT_TRUE(pool->GetKernelArgsPool()->Enabled());
  EXPECT_TRUE(pool->GetKernelArgsPool()->IsStrictLimit());
  const GlobalConfig unset_config = MakeInflightDescConfig(std::nullopt);
  ASSERT_EQ(pool->Initialize(1U, &unset_config), SUCCESS);
  EXPECT_TRUE(pool->GetKernelArgsPool()->Enabled());
  EXPECT_TRUE(pool->GetKernelArgsPool()->IsStrictLimit());
  EXPECT_FALSE(pool->GetKernelArgsPool()->AllowsSpill());
  EXPECT_EQ(AscendHalStubGetHostRegisterCountByFlag(kRegFlagHostMemMapDevPcieTh) - host_mapped_before, 1U);
  pool->Finalize();
  pool->Finalize();
  pool->Finalize();
  pool->Finalize();
  pool->Finalize();
}

TEST_F(TransferPoolTest, KernelArgsPoolAllocationFailureRollsBackFirstInitialize) {
  auto acl_stub = std::make_shared<ArenaAllocFailureAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolKernelArgsInitFailDevId);
  ASSERT_NE(pool, nullptr);
  // An explicit size turns an allocation failure into a hard error, which exercises the rollback path.
  const GlobalConfig explicit_config = MakeInflightDescConfig(819200);
  EXPECT_NE(pool->Initialize(1U, &explicit_config), SUCCESS);
  EXPECT_TRUE(acl_stub->failure_injected_);
  // The failed initialize rolled back the slot resources and the kernel argument pool together.
  EXPECT_FALSE(pool->IsInitialized());
  EXPECT_EQ(pool->GetKernelArgsPool(), nullptr);

  EXPECT_EQ(pool->Initialize(1U, &explicit_config), SUCCESS);
  EXPECT_NE(pool->GetKernelArgsPool(), nullptr);
  EXPECT_TRUE(pool->GetKernelArgsPool()->Enabled());
  pool->Finalize();
}

TEST_F(TransferPoolTest, KernelArgsPoolRegistrationFailureKeepsExistingReferences) {
  llm::AclRuntimeStub::SetInstance(std::make_shared<CountingAclRuntimeStub>());
  auto *pool = TransferPool::GetInstance(kTransferPoolKernelArgsRegFailDevId);
  ASSERT_NE(pool, nullptr);
  // An explicit size makes a registration failure a hard error, so the failing caller takes no reference.
  const GlobalConfig explicit_config = MakeInflightDescConfig(819200);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);

  // A caller whose arena registration fails takes no reference, so a single Finalize still releases the pool.
  AscendHalStubSetHostRegisterRet(-1);
  EXPECT_NE(pool->Initialize(1U, &explicit_config), SUCCESS);
  EXPECT_FALSE(pool->GetKernelArgsPool()->Enabled());
  AscendHalStubReset();
  pool->Finalize();
  EXPECT_FALSE(pool->IsInitialized());

  // Once the mapping works again the arena registers normally.
  ASSERT_EQ(pool->Initialize(1U, &explicit_config), SUCCESS);
  EXPECT_TRUE(pool->GetKernelArgsPool()->Enabled());
  pool->Finalize();
}

}  // namespace

}  // namespace hixl
