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
 * @file transfer_pool_concurrency_unittest.cc
 * @brief TransferPool 并发申请、独占段与线程重建用例
 */

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>
#include "cs/transfer_pool_test_helpers.h"
namespace hixl {

namespace {

using namespace transfer_pool_test;

// Acquire and Release take no pool lock. Whatever the interleaving, a slot belongs to at most one caller and is
// back in circulation once it is released.
TEST_F(TransferPoolTest, ConcurrentAcquireAndReleaseHandOutEachSlotOnce) {
  constexpr uint32_t kPoolSize = 8U;
  auto *pool = TransferPool::GetInstance(kTransferPoolLockFreeDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(kPoolSize), SUCCESS);
  std::atomic<int32_t> owner[kPoolSize];
  for (auto &slot_owner : owner) {
    slot_owner.store(-1);
  }
  std::atomic<uint32_t> double_claims{0U};
  std::atomic<uint32_t> failures{0U};
  std::vector<std::thread> threads;
  for (int32_t t = 0; t < 8; ++t) {
    threads.emplace_back([&pool, &owner, &double_claims, &failures, t]() {
      for (uint32_t i = 0U; i < 2000U; ++i) {
        TransferPool::SlotHandle handle{};
        const Status ret = pool->Acquire(&handle);
        if (ret == RESOURCE_EXHAUSTED) {
          continue;
        }
        if (ret != SUCCESS) {
          ++failures;
          continue;
        }
        if (owner[handle.slot_index].exchange(t) >= 0) {
          ++double_claims;
        }
        // The owner is cleared before the release, so the next claim of the slot is not mistaken for a double one.
        owner[handle.slot_index].store(-1);
        pool->Release(handle);
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
  EXPECT_EQ(failures.load(), 0U);
  EXPECT_EQ(double_claims.load(), 0U);

  // Every slot is free again: the whole pool can be borrowed, and nothing beyond it.
  std::vector<TransferPool::SlotHandle> held;
  for (uint32_t i = 0U; i < kPoolSize; ++i) {
    TransferPool::SlotHandle handle{};
    ASSERT_EQ(pool->Acquire(&handle), SUCCESS) << i;
    held.push_back(handle);
  }
  TransferPool::SlotHandle overflow{};
  EXPECT_EQ(pool->Acquire(&overflow), RESOURCE_EXHAUSTED);
  for (const auto &handle : held) {
    pool->Release(handle);
  }
  pool->Finalize();
}

TEST_F(TransferPoolTest, DataOperationsTakeThePoolLockWhileAnExclusiveSectionRuns) {
  auto *pool = TransferPool::GetInstance(kTransferPoolLockFreeDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  // Stands in for an exclusive section that another thread is running while holding mu_.
  pool->cold_mode_.store(true);

  TransferPool::SlotHandle first{};
  TransferPool::SlotHandle second{};
  ASSERT_EQ(pool->Acquire(&first), SUCCESS);
  ASSERT_EQ(pool->Acquire(&second), SUCCESS);
  TransferPool::SlotHandle overflow{};
  EXPECT_EQ(pool->Acquire(&overflow), RESOURCE_EXHAUSTED);
  ASSERT_NE(first.slot_index, second.slot_index);
  pool->Release(first);
  EXPECT_FALSE(pool->slot_bits_.IsTaken(first.slot_index));
  // Releasing a slot that is already free is reported and changes nothing.
  pool->Release(first);
  EXPECT_FALSE(pool->slot_bits_.IsTaken(first.slot_index));

  pool->cold_mode_.store(false);
  pool->Release(second);
  std::vector<TransferPool::SlotHandle> held;
  for (uint32_t i = 0U; i < 2U; ++i) {
    TransferPool::SlotHandle handle{};
    ASSERT_EQ(pool->Acquire(&handle), SUCCESS) << i;
    held.push_back(handle);
  }
  for (const auto &handle : held) {
    pool->Release(handle);
  }
  pool->Finalize();
}

TEST_F(TransferPoolTest, AcquireWaitsForExclusiveFinalizeAndReturnsFailed) {
  auto *pool = TransferPool::GetInstance(kTransferPoolLockFreeDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);

  std::unique_lock<std::mutex> lock(pool->mu_);
  pool->EnterExclusiveLocked();

  std::promise<void> worker_started;
  auto worker_started_future = worker_started.get_future();
  TransferPool::SlotHandle handle{};
  auto acquire_future = std::async(std::launch::async, [pool, &handle, &worker_started]() {
    worker_started.set_value();
    return pool->Acquire(&handle);
  });
  worker_started_future.wait();
  ASSERT_EQ(acquire_future.wait_for(std::chrono::milliseconds(30)), std::future_status::timeout);

  pool->DeinitAllSlotsLocked();
  pool->LeaveExclusive();
  lock.unlock();

  EXPECT_EQ(acquire_future.get(), FAILED);
  EXPECT_FALSE(pool->slot_bits_.IsTaken(0U));
  EXPECT_FALSE(pool->slot_bits_.IsTaken(1U));
  EXPECT_EQ(handle.dev_const_one, nullptr);
  pool->Finalize();
}

// After a device abort the first Acquire rebuilds the threads of the free slots and then hands a slot out
// through the lock-free path.
TEST_F(TransferPoolTest, AcquireAfterDeviceAbortRebuildsFreeSlotsAndStillHandsOutSlots) {
  constexpr uint32_t kPoolSize = 3U;
  auto *pool = TransferPool::GetInstance(kTransferPoolLockFreeDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(kPoolSize), SUCCESS);
  TransferPool::SlotHandle held{};
  ASSERT_EQ(pool->Acquire(&held), SUCCESS);

  ResetThreadLifecycleStats();
  pool->OnDeviceAbortPost();
  TransferPool::SlotHandle rebuilt{};
  ASSERT_EQ(pool->Acquire(&rebuilt), SUCCESS);
  // The two slots that were free got a new thread; the slot that was in use keeps its own.
  EXPECT_EQ(GetThreadAllocCallCount(), kPoolSize - 1U);
  EXPECT_FALSE(pool->device_abort_post_.load());
  ASSERT_NE(rebuilt.slot_index, held.slot_index);

  TransferPool::SlotHandle last{};
  ASSERT_EQ(pool->Acquire(&last), SUCCESS);
  TransferPool::SlotHandle overflow{};
  EXPECT_EQ(pool->Acquire(&overflow), RESOURCE_EXHAUSTED);
  pool->Release(rebuilt);
  pool->Release(last);
  pool->Release(held);
  pool->Finalize();
}

// When the stale contexts of a device abort cannot be deleted, nothing is rebuilt on top of them: the rebuild flag
// stays set so that the next Acquire retries, and no thread is freed or allocated.
TEST_F(TransferPoolTest, ThreadRebuildIsRetriedWhenTheStaleContextsCannotBeDeleted) {
  constexpr uint32_t kPoolSize = 2U;
  auto *pool = TransferPool::GetInstance(kTransferPoolLockFreeDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(kPoolSize), SUCCESS);
  TransferPool::SlotHandle held{};
  ASSERT_EQ(pool->Acquire(&held), SUCCESS);
  auto acl_stub = std::make_shared<SyncLaunchFailureAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  acl_stub->fail_on_launch_ = 1U;  // the DELETE of the stale contexts
  ResetThreadLifecycleStats();
  pool->OnDeviceAbortPost();

  TransferPool::SlotHandle stale{};
  // The slot is handed out as it was before the rebuild; the rebuild itself is what waits for a later Acquire.
  ASSERT_EQ(pool->Acquire(&stale), SUCCESS);
  EXPECT_EQ(GetThreadAllocCallCount(), 0U);
  EXPECT_TRUE(pool->device_abort_post_.load());
  llm::AclRuntimeStub::SetInstance(std::make_shared<llm::AclRuntimeStub>());
  pool->Release(stale);
  pool->Release(held);
  pool->Finalize();
}

// A rebuilt thread whose transfer context cannot be added on the device is unusable: its slot is marked broken and
// stays out of circulation instead of being handed out without a context.
TEST_F(TransferPoolTest, ThreadRebuildMarksSlotsBrokenWhenTheirContextsCannotBeAdded) {
  constexpr uint32_t kPoolSize = 2U;
  auto *pool = TransferPool::GetInstance(kTransferPoolLockFreeDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(kPoolSize), SUCCESS);
  TransferPool::SlotHandle held{};
  ASSERT_EQ(pool->Acquire(&held), SUCCESS);
  const uint32_t free_index = (held.slot_index == 0U) ? 1U : 0U;
  auto acl_stub = std::make_shared<SyncLaunchFailureAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  acl_stub->fail_on_launch_ = 2U;  // the ADD of the rebuilt contexts, after their DELETE succeeded
  ResetThreadLifecycleStats();
  pool->OnDeviceAbortPost();

  TransferPool::SlotHandle none{};
  EXPECT_EQ(pool->Acquire(&none), RESOURCE_EXHAUSTED);
  EXPECT_EQ(GetThreadAllocCallCount(), 1U);
  EXPECT_TRUE(pool->slots_[free_index].broken);
  EXPECT_FALSE(pool->device_abort_post_.load());
  llm::AclRuntimeStub::SetInstance(std::make_shared<llm::AclRuntimeStub>());
  pool->Release(held);
  pool->Finalize();
}

// The host exception callback runs on another thread and rewrites the slot it matches. Data operations of
// other threads stay serialized with it, and the pool is intact afterwards.
TEST_F(TransferPoolTest, HostExceptionCallbackDoesNotOverlapConcurrentDataOperations) {
  auto acl_stub = std::make_shared<HostExcAbortCountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolHostExcConcurrentDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(4U), SUCCESS);
  TransferPool::SlotHandle held{};
  ASSERT_EQ(pool->Acquire(&held), SUCCESS);

  std::atomic<bool> stop{false};
  std::atomic<uint32_t> failures{0U};
  std::vector<std::thread> threads;
  for (uint32_t t = 0U; t < 4U; ++t) {
    threads.emplace_back([&pool, &stop, &failures]() {
      while (!stop.load()) {
        TransferPool::SlotHandle handle{};
        const Status ret = pool->Acquire(&handle);
        if (ret == SUCCESS) {
          pool->Release(handle);
        } else if (ret != RESOURCE_EXHAUSTED) {
          ++failures;
        }
      }
    });
  }
  for (uint32_t i = 0U; i < 200U; ++i) {
    ASSERT_TRUE(InvokeHostExceptionCallback(kTransferPoolHostExcConcurrentDevId, held.thread));
  }
  stop.store(true);
  for (auto &thread : threads) {
    thread.join();
  }
  EXPECT_EQ(failures.load(), 0U);
  // Only the first callback aborts the stream; the later ones see the slot as already aborted.
  EXPECT_EQ(acl_stub->abort_count_.load(), 1U);
  EXPECT_FALSE(pool->cold_mode_.load());
  EXPECT_EQ(pool->data_ops_.load(), 0U);

  pool->Release(held);
  std::vector<TransferPool::SlotHandle> borrowed;
  for (uint32_t i = 0U; i < 4U; ++i) {
    TransferPool::SlotHandle handle{};
    ASSERT_EQ(pool->Acquire(&handle), SUCCESS) << i;
    borrowed.push_back(handle);
  }
  for (const auto &handle : borrowed) {
    pool->Release(handle);
  }
  pool->Finalize();
}

TEST_F(TransferPoolTest, DefaultSpillablePoolFallsBackGracefullyOnArenaAllocFailure) {
  auto acl_stub = std::make_shared<ArenaAllocFailureAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolKernelArgsInitFailDevId);
  ASSERT_NE(pool, nullptr);
  const GlobalConfig unset_config = MakeInflightDescConfig(std::nullopt);
  // Default spillable arena degrades to runtime allocation rather than failing Initialize.
  ASSERT_EQ(pool->Initialize(1U, &unset_config), SUCCESS);
  EXPECT_TRUE(acl_stub->failure_injected_);
  EXPECT_EQ(acl_stub->large_alloc_attempts_, 1U);
  ASSERT_NE(pool->GetKernelArgsPool(), nullptr);
  EXPECT_FALSE(pool->GetKernelArgsPool()->Enabled());
  EXPECT_FALSE(pool->GetKernelArgsPool()->IsStrictLimit());

  // After default OOM fallback, the mode is locked to disabled so subsequent clients never re-enter
  // TransferKernelArgsPool::Initialize() concurrently on a live device.
  ASSERT_EQ(pool->Initialize(1U, &unset_config), SUCCESS);
  const GlobalConfig explicit_config = MakeInflightDescConfig(819200);
  ASSERT_EQ(pool->Initialize(1U, &explicit_config), SUCCESS);
  EXPECT_EQ(acl_stub->large_alloc_attempts_, 1U);
  EXPECT_FALSE(pool->GetKernelArgsPool()->Enabled());
  pool->Finalize();
  pool->Finalize();
  pool->Finalize();
}

TEST_F(TransferPoolTest, ReleaseWithoutFlagResetSkipsAclrtMemset) {
  class MemsetCountingAclRuntimeStub : public CountingAclRuntimeStub {
   public:
    aclError aclrtMemset(void *dev_ptr, size_t max_count, int32_t value, size_t count) override {
      ++memset_calls_;
      return CountingAclRuntimeStub::aclrtMemset(dev_ptr, max_count, value, count);
    }
    std::atomic<uint32_t> memset_calls_{0U};
  };

  auto acl_stub = std::make_shared<MemsetCountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolKernelArgsDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);

  TransferPool::SlotHandle handle{};
  ASSERT_EQ(pool->Acquire(&handle), SUCCESS);
  const uint32_t memset_before_skip = acl_stub->memset_calls_.load();
  pool->Release(handle, false);
  EXPECT_EQ(acl_stub->memset_calls_.load(), memset_before_skip);

  ASSERT_EQ(pool->Acquire(&handle), SUCCESS);
  const uint32_t memset_before_reset = acl_stub->memset_calls_.load();
  pool->Release(handle, true);
  if (pool->IsHostExceptionEnabled()) {
    EXPECT_GT(acl_stub->memset_calls_.load(), memset_before_reset);
  }
  pool->Finalize();
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolUsesDeviceMirrorForLargeBatchOnHostMappedArena) {
  class MirrorCopyCountingStub : public ConnectTypeAclRuntimeStub {
   public:
    MirrorCopyCountingStub() : ConnectTypeAclRuntimeStub(ACL_HOST_DEVICE_CONNECT_TYPE_UB, "Ascend950A") {}
    aclError aclrtMemcpyAsync(void *dst, size_t dest_max, const void *src, size_t count, aclrtMemcpyKind kind,
                              aclrtStream stream) override {
      if (kind == ACL_MEMCPY_HOST_TO_DEVICE) {
        ++h2d_async_calls_;
      }
      return ConnectTypeAclRuntimeStub::aclrtMemcpyAsync(dst, dest_max, src, count, kind, stream);
    }
    std::atomic<uint32_t> h2d_async_calls_{0U};
  };

  auto acl_stub = std::make_shared<MirrorCopyCountingStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  TransferKernelArgsPool pool(kTransferPoolA5DevId);
  ASSERT_EQ(pool.Initialize(std::nullopt), SUCCESS);
  ASSERT_FALSE(pool.arena_from_device_);
  EXPECT_EQ(pool.slot_bits_.SlotCount(), kDefaultKernelArgsPoolSlots);

  aclrtStream fake_stream = reinterpret_cast<aclrtStream>(0x1234);
  HixlOneSideOpParam param{};
  std::vector<HixlOneSideOpDesc> small_descs(2U);
  TransferKernelArgsBuffer small_buf{};
  void *small_dev = nullptr;
  ASSERT_EQ(pool.Acquire(small_descs.data(), 2U, param, small_buf, small_dev, fake_stream), SUCCESS);
  EXPECT_EQ(acl_stub->h2d_async_calls_.load(), 0U);
  EXPECT_TRUE(static_cast<const HixlOneSideOpParam *>(small_dev)->args_on_host);
  pool.Release(small_buf);

  std::vector<HixlOneSideOpDesc> large_descs(16U);
  TransferKernelArgsBuffer large_buf{};
  void *large_dev = nullptr;
  ASSERT_EQ(pool.Acquire(large_descs.data(), 16U, param, large_buf, large_dev, fake_stream), SUCCESS);
  EXPECT_EQ(acl_stub->h2d_async_calls_.load(), 1U);
  EXPECT_FALSE(static_cast<const HixlOneSideOpParam *>(large_dev)->args_on_host);
  pool.Release(large_buf);
  pool.Finalize();
}

TEST_F(TransferPoolTest, TransferKernelArgsPoolExplicitMaxInflightSkipsDeviceMirrorOnHostMappedArena) {
  class MirrorTrackStub : public ConnectTypeAclRuntimeStub {
   public:
    MirrorTrackStub() : ConnectTypeAclRuntimeStub(ACL_HOST_DEVICE_CONNECT_TYPE_UB, "Ascend950A") {}
    aclError aclrtMalloc(void **ptr, size_t size, aclrtMemMallocPolicy policy) override {
      ++malloc_calls_;
      return ConnectTypeAclRuntimeStub::aclrtMalloc(ptr, size, policy);
    }
    aclError aclrtMallocHost(void **host_ptr, size_t size) override {
      ++malloc_host_calls_;
      return ConnectTypeAclRuntimeStub::aclrtMallocHost(host_ptr, size);
    }
    aclError aclrtMemcpyAsync(void *dst, size_t dest_max, const void *src, size_t count, aclrtMemcpyKind kind,
                              aclrtStream stream) override {
      if (kind == ACL_MEMCPY_HOST_TO_DEVICE) {
        ++h2d_async_calls_;
      }
      return ConnectTypeAclRuntimeStub::aclrtMemcpyAsync(dst, dest_max, src, count, kind, stream);
    }
    std::atomic<uint32_t> malloc_calls_{0U};
    std::atomic<uint32_t> malloc_host_calls_{0U};
    std::atomic<uint32_t> h2d_async_calls_{0U};
  };

  auto acl_stub = std::make_shared<MirrorTrackStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  TransferKernelArgsPool pool(kTransferPoolA5DevId);
  ASSERT_EQ(pool.Initialize(kDefaultMaxInflightDesc * 2), SUCCESS);
  ASSERT_FALSE(pool.arena_from_device_);
  EXPECT_TRUE(pool.IsStrictLimit());
  // AclRuntimeStub::aclrtMallocHost delegates to aclrtMalloc, so host-mapped-only init has malloc == malloc_host == 1.
  EXPECT_EQ(acl_stub->malloc_host_calls_.load(), 1U);
  EXPECT_EQ(acl_stub->malloc_calls_.load(), acl_stub->malloc_host_calls_.load());

  aclrtStream fake_stream = reinterpret_cast<aclrtStream>(0x1234);
  HixlOneSideOpParam param{};
  std::vector<HixlOneSideOpDesc> large_descs(16U);
  TransferKernelArgsBuffer large_buf{};
  void *large_dev = nullptr;
  ASSERT_EQ(pool.Acquire(large_descs.data(), 16U, param, large_buf, large_dev, fake_stream), SUCCESS);
  EXPECT_EQ(acl_stub->h2d_async_calls_.load(), 0U);
  EXPECT_TRUE(static_cast<const HixlOneSideOpParam *>(large_dev)->args_on_host);
  pool.Release(large_buf);
  pool.Finalize();
}

}  // namespace

}  // namespace hixl
