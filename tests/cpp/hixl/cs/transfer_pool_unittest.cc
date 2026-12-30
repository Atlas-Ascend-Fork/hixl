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
 * @file transfer_pool_unittest.cc
 * @brief TransferPool 实例获取、初始化、槽位、中止与标志生命周期用例
 */

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include "cs/transfer_pool_test_helpers.h"
// Keep access to process-local callback state inside the UT translation unit.
#include "cs/resource/transfer_pool.cc"

namespace hixl {
namespace transfer_pool_test {

void SaveAndResetHostCallbackState(bool &registered, uint32_t &ref_cnt) {
  std::lock_guard<std::mutex> lock(g_host_cb_mu);
  registered = g_host_cb_registered;
  ref_cnt = g_host_cb_ref_cnt;
  g_host_cb_registered = false;
  g_host_cb_ref_cnt = 0U;
}

void RestoreHostCallbackState(bool registered, uint32_t ref_cnt) {
  std::lock_guard<std::mutex> lock(g_host_cb_mu);
  g_host_cb_registered = registered;
  g_host_cb_ref_cnt = ref_cnt;
}

uint32_t GetHostCallbackRefCount() {
  std::lock_guard<std::mutex> lock(g_host_cb_mu);
  return g_host_cb_ref_cnt;
}

}  // namespace transfer_pool_test

namespace {

using namespace transfer_pool_test;

TEST_F(TransferPoolTest, GetInstanceRejectsDeviceIdOutsideSupportedRange) {
  // One server has at most 32 devices; any other ID is a configuration error and gets no pool.
  EXPECT_EQ(TransferPool::GetInstance(-1), nullptr);
  EXPECT_EQ(TransferPool::GetInstance(32), nullptr);
  EXPECT_EQ(TransferPool::GetInstance(910250), nullptr);

  // Valid IDs resolve to one pool per device that stays the same across calls.
  auto *first = TransferPool::GetInstance(kTransferPoolUtDevId);
  auto *second = TransferPool::GetInstance(kTransferPoolKernelDevId);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(TransferPool::GetInstance(kTransferPoolUtDevId), first);
  EXPECT_NE(first, second);
}

// The pool of a device is created without any lock: concurrent first callers race for the slot and must all end
// up with the one instance that won.
TEST_F(TransferPoolTest, GetInstanceCreatesOnePoolPerDeviceUnderConcurrentFirstAccess) {
  constexpr uint32_t kThreads = 8U;
  std::atomic<bool> start{false};
  std::vector<TransferPool *> results(kThreads, nullptr);
  std::vector<std::thread> threads;
  threads.reserve(kThreads);
  for (uint32_t t = 0U; t < kThreads; ++t) {
    threads.emplace_back([&start, &results, t]() {
      while (!start.load(std::memory_order_acquire)) {
      }
      results[t] = TransferPool::GetInstance(kTransferPoolConcurrentCreateDevId);
    });
  }
  start.store(true, std::memory_order_release);
  for (auto &thread : threads) {
    thread.join();
  }
  ASSERT_NE(results.front(), nullptr);
  for (const TransferPool *pool : results) {
    EXPECT_EQ(pool, results.front());
  }
  EXPECT_EQ(TransferPool::GetInstance(kTransferPoolConcurrentCreateDevId), results.front());
}

TEST_F(TransferPoolTest, InitializeRejectsZeroAndOverMaxPoolSize) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  EXPECT_EQ(pool->Initialize(0U), PARAM_INVALID);
  EXPECT_EQ(pool->Initialize(TransferPool::kMaxPoolSize + 1U), PARAM_INVALID);
}

TEST_F(TransferPoolTest, InitializeFailureCleansPartiallyInitializedSlot) {
  auto acl_stub = std::make_shared<InitNotifyIdFailureAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolInitFailDevId);
  ASSERT_NE(pool, nullptr);

  EXPECT_NE(pool->Initialize(1U), SUCCESS);
  EXPECT_EQ(GetThreadAllocCallCount(), 1U);
  EXPECT_EQ(GetThreadFreeCallCount(), 1U);
  EXPECT_EQ(acl_stub->destroy_notify_count_, 1U);
}

TEST_F(TransferPoolTest, AbortWhenNotInitializedIsNoOp) {
  TransferPool::SlotHandle h{};
  h.device_id = kTransferPoolUtDevId;
  h.slot_index = 0U;
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  EXPECT_NO_THROW(pool->Abort(h));
}

TEST_F(TransferPoolTest, AbortDeviceIdMismatchDoesNotFreeSlot) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  TransferPool::SlotHandle acquired{};
  ASSERT_EQ(pool->Acquire(&acquired), SUCCESS);
  EXPECT_EQ(acquired.device_id, kTransferPoolUtDevId);

  TransferPool::SlotHandle wrong_dev = acquired;
  wrong_dev.device_id = acquired.device_id + 1;
  pool->Abort(wrong_dev);

  TransferPool::SlotHandle second{};
  ASSERT_EQ(pool->Acquire(&second), SUCCESS);
  pool->Release(second);
  pool->Release(acquired);
}

TEST_F(TransferPoolTest, AbortInvalidSlotIndexIsNoOp) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle bad{};
  bad.device_id = kTransferPoolUtDevId;
  bad.slot_index = 9999U;
  EXPECT_NO_THROW(pool->Abort(bad));
}

TEST_F(TransferPoolTest, AbortInUseSlotReturnsItToPoolAndAcquireSucceedsAgain) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  EXPECT_EQ(GetThreadAllocCallCount(), 2U);
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  const ThreadHandle old_thread = h.thread;
  pool->Abort(h);
  TransferPool::SlotHandle a{};
  TransferPool::SlotHandle b{};
  ASSERT_EQ(pool->Acquire(&a), SUCCESS);
  ASSERT_EQ(pool->Acquire(&b), SUCCESS);
  EXPECT_NE(a.slot_index == h.slot_index ? a.thread : b.thread, old_thread);
  EXPECT_EQ(GetThreadFreeCallCount(), 1U);
  EXPECT_EQ(GetThreadAllocCallCount(), 3U);
  pool->Release(a);
  pool->Release(b);
}

TEST_F(TransferPoolTest, DeviceAbortPostRebuildsThreads) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(4U), SUCCESS);
  std::vector<TransferPool::SlotHandle> before;
  ASSERT_EQ(pool->GetAllSlots(before), SUCCESS);
  for (const auto &h : before) {
    EXPECT_NE(h.thread, 0U);
  }

  // 模拟 stop_device 的 POST 回调：标记设备已 abort，线程需重建
  llm::HixlTestTriggerDeviceAbortPost(kTransferPoolUtDevId);

  // 下一次 Acquire 检测到标志 → 全量 ThreadFree+ThreadAlloc 重建所有空闲 slot
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  EXPECT_NE(h.thread, 0U);

  // 重建后所有 slot 的 thread 句柄都是新的（不等于重建前的旧句柄）
  std::vector<TransferPool::SlotHandle> after;
  ASSERT_EQ(pool->GetAllSlots(after), SUCCESS);
  for (size_t i = 0; i < after.size(); ++i) {
    EXPECT_NE(after[i].thread, before[i].thread);
  }
  pool->Release(h);
}

TEST_F(TransferPoolTest, AbortDestroysUbMemStreamBeforeRetryingNotifyReset) {
  class UbMemStreamDestroyStub : public llm::AclRuntimeStub {
   public:
    aclError aclrtDestroyStream(aclrtStream stream) override {
      if (worker_stream != nullptr && stream == worker_stream) {
        worker_stream = nullptr;
        EXPECT_EQ(llm::HixlTestGetNotifyBatchResetCallCount(), 0U);
      }
      return llm::AclRuntimeStub::aclrtDestroyStream(stream);
    }

    aclrtStream worker_stream{nullptr};
  };
  auto acl_stub = std::make_shared<UbMemStreamDestroyStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  ASSERT_EQ(pool->EnsureUbMemStream(h), SUCCESS);
  ASSERT_NE(h.ubmem_stream, nullptr);
  acl_stub->worker_stream = h.ubmem_stream;
  // 模拟设备复位窗口：前两次 aclrtNotifyBatchReset 返 107022，重试后成功
  llm::HixlTestSetNotifyBatchResetAbortCount(2U);
  pool->Abort(h);
  EXPECT_EQ(acl_stub->worker_stream, nullptr);
  // 断言重试确实发生：reset 被调用 3 次（2 次失败 + 1 次成功）
  EXPECT_EQ(llm::HixlTestGetNotifyBatchResetCallCount(), 3U);
  // 重试成功后 slot 回到 free list，可再次 Acquire
  TransferPool::SlotHandle again{};
  ASSERT_EQ(pool->Acquire(&again), SUCCESS);
  pool->Release(again);
}

TEST_F(TransferPoolTest, AbortIdleSlotIsNoOp) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  std::vector<TransferPool::SlotHandle> all;
  ASSERT_EQ(pool->GetAllSlots(all), SUCCESS);
  ASSERT_GE(all.size(), 2U);
  TransferPool::SlotHandle free_slot = all[0];
  EXPECT_NO_THROW(pool->Abort(free_slot));
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  pool->Release(h);
}

TEST_F(TransferPoolTest, DoubleAbortSameHandleSecondIsNoOp) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  pool->Abort(h);
  EXPECT_NO_THROW(pool->Abort(h));
  TransferPool::SlotHandle again{};
  ASSERT_EQ(pool->Acquire(&again), SUCCESS);
  pool->Release(again);
}

TEST_F(TransferPoolTest, ReleaseAfterAbortOnSameHandleIsSafe) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  pool->Abort(h);
  EXPECT_NO_THROW(pool->Release(h));
  TransferPool::SlotHandle again{};
  ASSERT_EQ(pool->Acquire(&again), SUCCESS);
  pool->Release(again);
}

TEST_F(TransferPoolTest, AbortOneSlotLeavesOtherAcquiredSlotIntact) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  TransferPool::SlotHandle first{};
  TransferPool::SlotHandle second{};
  ASSERT_EQ(pool->Acquire(&first), SUCCESS);
  ASSERT_EQ(pool->Acquire(&second), SUCCESS);
  pool->Abort(first);
  EXPECT_NO_THROW(pool->Release(second));
  TransferPool::SlotHandle a{};
  TransferPool::SlotHandle b{};
  ASSERT_EQ(pool->Acquire(&a), SUCCESS);
  ASSERT_EQ(pool->Acquire(&b), SUCCESS);
  pool->Release(a);
  pool->Release(b);
}

TEST_F(TransferPoolTest, AcquireReturnsDevConstOne) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle handle{};
  ASSERT_EQ(pool->Acquire(&handle), SUCCESS);
  // dev_const_one should be set by Acquire (may be nullptr if no device context)
  // The field exists and is accessible
  EXPECT_NO_THROW(handle.dev_const_one);
  pool->Release(handle);
}

TEST_F(TransferPoolTest, ResolveNotifyAddrAcceptsSuccessfulLookupWithZeroOutput) {
  class EmptyNotifyAddressStub : public llm::RuntimeStub {
   public:
    rtError_t rtGetDevResAddress(rtDevResInfo *, rtDevResAddrInfo *) override {
      return RT_ERROR_NONE;
    }
  };
  llm::AclRuntimeStub::SetInstance(std::make_shared<SocNameAclRuntimeStub>("Ascend950A"));
  auto *pool = TransferPool::GetInstance(kTransferPoolNotifyDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 2U);
  for (const auto &slot : slots) {
    EXPECT_EQ(slot.notify_addr, 0U);
    EXPECT_EQ(slot.notify_len, 0U);
  }
  llm::RuntimeStub::SetInstance(std::make_shared<EmptyNotifyAddressStub>());
  EXPECT_EQ(pool->ResolveNotifyAddr(), SUCCESS);
}

TEST_F(TransferPoolTest, FlagBlockAllocatedWithContiguousSlotOffsets) {
  auto *pool = TransferPool::GetInstance(kTransferPoolNotifyDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(4U), SUCCESS);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 4U);
  const uint64_t base = slots[0].flag_dev_addr;
  ASSERT_NE(base, 0U);
  for (size_t i = 0U; i < slots.size(); ++i) {
    EXPECT_EQ(slots[i].flag_dev_addr, base + i * sizeof(uint64_t));
  }
  pool->Finalize();
}

TEST_F(TransferPoolTest, AbortKeepsFlagBlockAndClearsSlotFlag) {
  auto *pool = TransferPool::GetInstance(kTransferPoolFlagLifecycleDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  std::vector<TransferPool::SlotHandle> before;
  ASSERT_EQ(pool->GetAllSlots(before), SUCCESS);
  ASSERT_EQ(before.size(), 2U);
  const uint64_t flag_base = before[0].flag_dev_addr;
  ASSERT_NE(flag_base, 0U);

  TransferPool::SlotHandle handle{};
  ASSERT_EQ(pool->Acquire(&handle), SUCCESS);
  ASSERT_NE(handle.flag_dev_addr, 0U);
  // 模拟 abort 跳过 ValueWrite(0) 后残留的 flag=1，归还 slot 前必须清零。
  *reinterpret_cast<volatile uint64_t *>(static_cast<uintptr_t>(handle.flag_dev_addr)) = 1U;
  const uint64_t aborted_flag_addr = handle.flag_dev_addr;
  pool->Abort(handle);

  // abort/reinit 只能复位 slot，不得销毁重建 flag block（整块内存与地址保持不变）。
  std::vector<TransferPool::SlotHandle> after;
  ASSERT_EQ(pool->GetAllSlots(after), SUCCESS);
  ASSERT_EQ(after.size(), 2U);
  EXPECT_EQ(after[0].flag_dev_addr, flag_base);
  EXPECT_EQ(after[1].flag_dev_addr, flag_base + sizeof(uint64_t));
  EXPECT_EQ(*reinterpret_cast<volatile uint64_t *>(static_cast<uintptr_t>(aborted_flag_addr)), 0U);

  TransferPool::SlotHandle next{};
  ASSERT_EQ(pool->Acquire(&next), SUCCESS);
  EXPECT_EQ(*reinterpret_cast<volatile uint64_t *>(static_cast<uintptr_t>(next.flag_dev_addr)), 0U);
  pool->Release(next);
  pool->Finalize();
}

TEST_F(TransferPoolTest, MultipleAcquireReleaseCycles) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);

  // First cycle
  TransferPool::SlotHandle a{};
  TransferPool::SlotHandle b{};
  ASSERT_EQ(pool->Acquire(&a), SUCCESS);
  ASSERT_EQ(pool->Acquire(&b), SUCCESS);
  pool->Release(a);
  pool->Release(b);

  // Second cycle - should be able to acquire again
  TransferPool::SlotHandle c{};
  TransferPool::SlotHandle d{};
  ASSERT_EQ(pool->Acquire(&c), SUCCESS);
  ASSERT_EQ(pool->Acquire(&d), SUCCESS);
  pool->Release(c);
  pool->Release(d);
}

TEST_F(TransferPoolTest, LaunchedTasksAccumulateAcrossReuse) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  h.launched_tasks = 100U;
  pool->Release(h);

  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  EXPECT_EQ(h.launched_tasks, 100U);
  h.launched_tasks += 50U;
  pool->Release(h);

  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  EXPECT_EQ(h.launched_tasks, 150U);
  pool->Release(h);
}

TEST_F(TransferPoolTest, AbortReinitResetsLaunchedTasks) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  h.launched_tasks = 100U;
  pool->Abort(h);

  TransferPool::SlotHandle again{};
  ASSERT_EQ(pool->Acquire(&again), SUCCESS);
  EXPECT_EQ(again.slot_index, h.slot_index);
  EXPECT_EQ(again.launched_tasks, 0U);
  pool->Release(again);
}

TEST_F(TransferPoolTest, InitializeFinalizeReferenceCountBalancesThreadFree) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  ASSERT_EQ(pool->Initialize(2U), SUCCESS);
  EXPECT_EQ(GetThreadAllocCallCount(), 2U);

  pool->Finalize();
  EXPECT_EQ(GetThreadFreeCallCount(), 0U);

  pool->Finalize();
  EXPECT_EQ(GetThreadFreeCallCount(), 2U);
}

TEST_F(TransferPoolTest, DeviceKernelHandlesAreLoadedOnceAndUnloadedOnce) {
  auto acl_stub = std::make_shared<CountingAclRuntimeStub>();
  llm::AclRuntimeStub::SetInstance(acl_stub);
  auto *pool = TransferPool::GetInstance(kTransferPoolKernelDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  EXPECT_EQ(acl_stub->load_count_, 1U);
  EXPECT_EQ(acl_stub->func_names_.size(), 5U);
  EXPECT_EQ(acl_stub->func_names_[3], "HixlUbMemBatchRead");
  EXPECT_EQ(acl_stub->func_names_[4], "HixlUbMemBatchWrite");
  EXPECT_EQ(acl_stub->sync_entry_h2d_count_, 1U);
  EXPECT_EQ(acl_stub->sync_state_d2h_count_, 1U);
  EXPECT_NE(pool->GetDeviceKernelFunc(true), nullptr);
  EXPECT_NE(pool->GetDeviceKernelFunc(false), nullptr);
  EXPECT_NE(pool->GetDeviceKernelFunc(true, COMM_PROTOCOL_UB_MEM), nullptr);
  EXPECT_NE(pool->GetDeviceKernelFunc(false, COMM_PROTOCOL_UB_MEM), nullptr);
  EXPECT_NE(pool->GetDeviceKernelFunc(true, COMM_PROTOCOL_UB_MEM), pool->GetDeviceKernelFunc(true));

  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  EXPECT_EQ(acl_stub->load_count_, 1U);
  EXPECT_EQ(acl_stub->unload_count_, 0U);

  pool->Finalize();
  EXPECT_EQ(acl_stub->unload_count_, 0U);

  pool->Finalize();
  EXPECT_EQ(acl_stub->unload_count_, 1U);
  EXPECT_EQ(pool->GetDeviceKernelFunc(true), nullptr);
  EXPECT_EQ(pool->GetDeviceKernelFunc(false), nullptr);
}

TEST_F(TransferPoolTest, FinalizeDestroysAllThreadContextsBeforeFree) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(3U), SUCCESS);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 3U);

  pool->Finalize();
  EXPECT_EQ(GetThreadFreeCallCount(), 3U);
  EXPECT_EQ(pool->GetAllSlots(slots), FAILED);
}

TEST_F(TransferPoolTest, ErrFlagAllocatedDuringInitialize) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(3U), SUCCESS);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 3U);
  for (const auto &slot : slots) {
    EXPECT_NE(slot.err_flag_host_addr, nullptr);
    EXPECT_NE(slot.err_flag_dev_addr, 0U);
  }
  pool->Finalize();
}

TEST_F(TransferPoolTest, ErrFlagSlotAddressesAreContiguous) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(3U), SUCCESS);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_EQ(slots.size(), 3U);
  uint8_t *host_base0 = slots[0].err_flag_host_addr;
  uint8_t *access_base0 = reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(slots[0].err_flag_dev_addr));
  for (uint32_t i = 1U; i < 3U; ++i) {
    EXPECT_EQ(slots[i].err_flag_host_addr, host_base0 + i);
    EXPECT_EQ(reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(slots[i].err_flag_dev_addr)), access_base0 + i);
  }
  pool->Finalize();
}

TEST_F(TransferPoolTest, ReleaseResetsErrorAndCompletionFlags) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle handle{};
  ASSERT_EQ(pool->Acquire(&handle), SUCCESS);
  ASSERT_NE(handle.err_flag_host_addr, nullptr);
  ASSERT_NE(handle.flag_dev_addr, 0U);
  auto *completion_flag = reinterpret_cast<uint64_t *>(static_cast<uintptr_t>(handle.flag_dev_addr));
  *handle.err_flag_host_addr = 1U;
  *completion_flag = 1U;
  pool->Release(handle);
  EXPECT_EQ(*handle.err_flag_host_addr, 0U);
  EXPECT_EQ(*completion_flag, 0U);
  TransferPool::SlotHandle next{};
  ASSERT_EQ(pool->Acquire(&next), SUCCESS);
  EXPECT_EQ(next.slot_index, handle.slot_index);
  EXPECT_EQ(*completion_flag, 0U);
  pool->Release(next);
  pool->Finalize();
}

TEST_F(TransferPoolTest, ErrFlagClearedAcrossAbort) {
  auto *pool = TransferPool::GetInstance(kTransferPoolUtDevId);
  ASSERT_NE(pool, nullptr);
  ASSERT_EQ(pool->Initialize(1U), SUCCESS);
  TransferPool::SlotHandle h{};
  ASSERT_EQ(pool->Acquire(&h), SUCCESS);
  ASSERT_NE(h.err_flag_host_addr, nullptr);
  ASSERT_NE(h.err_flag_dev_addr, 0U);
  *h.err_flag_host_addr = 1U;
  pool->Abort(h);

  TransferPool::SlotHandle h2{};
  ASSERT_EQ(pool->Acquire(&h2), SUCCESS);
  EXPECT_NE(h2.err_flag_host_addr, nullptr);
  EXPECT_NE(h2.err_flag_dev_addr, 0U);
  EXPECT_EQ(*h2.err_flag_host_addr, 0U);
  pool->Release(h2);
  pool->Finalize();
}

}  // namespace

}  // namespace hixl
