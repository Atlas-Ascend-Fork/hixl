/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <securec.h>

#include "ascendcl_stub.h"
#include "slog_stub.h"
#include "depends/hccl/src/hccl_stub.h"
#include "depends/hccl/src/hccl_host_exception_stub.h"
#include "depends/ascend_hal/src/ascend_hal_stub.h"
#include "depends/mmpa/src/mmpa_stub.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "depends/runtime/src/runtime_stub.h"
#include "engine/test_mmpa_utils.h"
#include "cs/global_config.h"
#include "cs/channel/hcomm_channel.h"
#include "cs/resource/transfer_kernel_args_pool.h"
#include "cs/resource/transfer_pool.cc"
#include "cs/ubmem/ubmem_channel.h"
#include "gtest/gtest.h"
#include "hixl/hixl_types.h"

extern "C" uint32_t GetThreadAllocCallCount();
extern "C" uint32_t GetThreadFreeCallCount();
extern "C" void ResetThreadLifecycleStats();

namespace hixl {
namespace {

// Distinctive device IDs keep the process-wide pools of these tests apart from each other. TransferPool::GetInstance
// only accepts IDs below 32; IDs 0 to 7 are left to the tests that run on the default device of the ACL stub.
constexpr int32_t kTransferPoolUtDevId = 8;
constexpr int32_t kTransferPoolKernelDevId = 9;
constexpr int32_t kTransferPoolNotifyDevId = 10;

class CountingAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtBinaryLoadFromFile(const char *path, aclrtBinaryLoadOptions *options,
                                   aclrtBinHandle *bin_handle) override {
    ++load_count_;
    return llm::AclRuntimeStub::aclrtBinaryLoadFromFile(path, options, bin_handle);
  }

  aclError aclrtBinaryGetFunction(aclrtBinHandle bin_handle, const char *func_name,
                                  aclrtFuncHandle *func_handle) override {
    func_names_.emplace_back(func_name == nullptr ? "" : func_name);
    return llm::AclRuntimeStub::aclrtBinaryGetFunction(bin_handle, func_name, func_handle);
  }

  aclError aclrtBinaryUnLoad(aclrtBinHandle bin_handle) override {
    ++unload_count_;
    return llm::AclRuntimeStub::aclrtBinaryUnLoad(bin_handle);
  }

  aclError aclrtMemcpy(void *dst, size_t dest_max, const void *src, size_t count, aclrtMemcpyKind kind) override {
    if ((count == sizeof(HixlTransferContextSyncEntry)) && (kind == ACL_MEMCPY_HOST_TO_DEVICE)) {
      ++sync_entry_h2d_count_;
    }
    if ((count == sizeof(uint32_t)) && (kind == ACL_MEMCPY_DEVICE_TO_HOST)) {
      ++sync_state_d2h_count_;
    }
    return llm::AclRuntimeStub::aclrtMemcpy(dst, dest_max, src, count, kind);
  }

  aclError aclrtMalloc(void **dev_ptr, size_t size, aclrtMemMallocPolicy policy) override {
    ++malloc_count_;
    return llm::AclRuntimeStub::aclrtMalloc(dev_ptr, size, policy);
  }

  aclError aclrtFree(void *dev_ptr) override {
    ++free_count_;
    return llm::AclRuntimeStub::aclrtFree(dev_ptr);
  }

  uint32_t load_count_{0U};
  uint32_t unload_count_{0U};
  uint32_t sync_entry_h2d_count_{0U};
  uint32_t sync_state_d2h_count_{0U};
  uint32_t malloc_count_{0U};
  uint32_t free_count_{0U};
  std::vector<std::string> func_names_{};
};

class SocNameAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  explicit SocNameAclRuntimeStub(std::string soc_name) : soc_name_(std::move(soc_name)) {}

  const char *aclrtGetSocName() override {
    return soc_name_.c_str();
  }

 private:
  std::string soc_name_;
};

// The shared-memory mapping side of a kDefault SoC follows the host-device link, which tests select per
// device this way instead of relying on the SoC name. The SoC name is still settable because the host
// exception route keeps deriving from it. A negative connect type makes the stub fail the query, the way
// drivers without the attribute do.
class ConnectTypeAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  explicit ConnectTypeAclRuntimeStub(int64_t connect_type, const char *soc_name = "Ascend950A")
      : connect_type_(connect_type), soc_name_(soc_name) {}

  const char *aclrtGetSocName() override {
    return soc_name_;
  }

  aclError aclrtGetDeviceInfo(uint32_t deviceId, aclrtDevAttr attr, int64_t *value) override {
    if (attr == ACL_DEV_ATTR_HD_CONNECT_TYPE) {
      ++link_query_count_;
      if (connect_type_ < 0) {
        return ACL_ERROR_INVALID_PARAM;
      }
      *value = connect_type_;
      return ACL_SUCCESS;
    }
    return llm::AclRuntimeStub::aclrtGetDeviceInfo(deviceId, attr, value);
  }

  uint32_t link_query_count_{0U};

 private:
  int64_t connect_type_;
  const char *soc_name_;
};

class SyncEntryCaptureAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtMemcpy(void *dst, size_t dest_max, const void *src, size_t count, aclrtMemcpyKind kind) override {
    if ((count == sizeof(HixlTransferContextSyncEntry)) && (kind == ACL_MEMCPY_HOST_TO_DEVICE) && (src != nullptr)) {
      HixlTransferContextSyncEntry entry{};
      (void)memcpy_s(&entry, sizeof(entry), src, sizeof(entry));
      captured_entries_.push_back(entry);
    }
    return llm::AclRuntimeStub::aclrtMemcpy(dst, dest_max, src, count, kind);
  }

  std::vector<HixlTransferContextSyncEntry> captured_entries_{};
};

// 捕获下发给 HixlSyncTransferContext 的 param，用于校验 host_exception_enabled 的实际取值。
class SyncParamCaptureAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  const char *aclrtGetSocName() override {
    return soc_name_;
  }

  aclError aclrtKernelArgsAppend(aclrtArgsHandle args_handle, void *data, size_t size,
                                 aclrtParamHandle *param_handle) override {
    if ((size == sizeof(HixlTransferContextSyncParam)) && (data != nullptr)) {
      HixlTransferContextSyncParam param{};
      (void)memcpy_s(&param, sizeof(param), data, sizeof(param));
      // 与 HixlOneSideOpParam（同为 128 字节）区分：sync param 有 version 与 entry/state 地址。
      if ((param.version == kHixlSyncParamVersion) && (param.entry_list_addr != 0U) && (param.state_list_addr != 0U)) {
        captured_params_.push_back(param);
      }
    }
    return llm::AclRuntimeStub::aclrtKernelArgsAppend(args_handle, data, size, param_handle);
  }

  std::vector<HixlTransferContextSyncParam> captured_params_{};
  const char *soc_name_{"Ascend950A"};
};

// Fails one launch of the transfer context sync kernel, which is how a failed batch DELETE or ADD of the slot
// contexts is injected into a thread rebuild.
class SyncLaunchFailureAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtLaunchKernelWithConfig(aclrtFuncHandle funcHandle, uint32_t blockDim, aclrtStream stream,
                                       aclrtLaunchKernelCfg *config, aclrtArgsHandle argsHandle,
                                       void *reserved) override {
    ++launch_count_;
    if (launch_count_ == fail_on_launch_) {
      return ACL_ERROR_FAILURE;
    }
    return llm::AclRuntimeStub::aclrtLaunchKernelWithConfig(funcHandle, blockDim, stream, config, argsHandle, reserved);
  }

  uint32_t fail_on_launch_{0U};
  uint32_t launch_count_{0U};
};

constexpr int32_t kTransferPoolA2DevId = 11;
constexpr int32_t kTransferPoolA5DevId = 12;
constexpr int32_t kTransferPoolA5PcieDevId = 19;
constexpr int32_t kTransferPoolSyncEntryDevId = 13;
constexpr int32_t kTransferPoolHostRegFailDevId = 14;
constexpr int32_t kTransferPoolInitFailDevId = 15;
constexpr int32_t kTransferPoolSkipHcommDevId = 16;
constexpr int32_t kTransferPoolHostExcDevId = 17;
constexpr int32_t kTransferPoolHostExcBDevId = 18;
constexpr int32_t kTransferPoolFlagLifecycleDevId = 20;
constexpr int32_t kTransferPoolSyncParamDevId = 21;
constexpr int32_t kTransferPoolLaunchBufferDevId = 22;
constexpr int32_t kTransferPoolKernelArgsDevId = 23;
constexpr int32_t kTransferPoolKernelArgsDisabledDevId = 24;
constexpr int32_t kTransferPoolKernelArgsFirstSizeDevId = 25;
constexpr int32_t kTransferPoolKernelArgsInitFailDevId = 26;
constexpr int32_t kTransferPoolKernelArgsRegFailDevId = 27;
constexpr int32_t kTransferPoolConcurrentCreateDevId = 29;
constexpr int32_t kTransferPoolLockFreeDevId = 30;
constexpr int32_t kTransferPoolHostExcConcurrentDevId = 31;

// One kernel argument slot holds a param plus kMaxDeviceKernelDescNum descriptors, which is how the arenas of
// the tests below are divided.
constexpr uint32_t kSlotBytes = sizeof(HixlOneSideOpParam) + kMaxDeviceKernelDescNum * sizeof(HixlOneSideOpDesc);
// A small explicit arena of 327 slots, the size the earlier 1 MB configuration produced.
constexpr int32_t kSmallArenaDesc = 327U * kInflightDescPerSlot;
constexpr uint32_t kSmallArenaSlotCount = static_cast<uint32_t>(kSmallArenaDesc / kInflightDescPerSlot);
// A large arena (6400 slots) for the cases that only need a registered pool.
constexpr int32_t kLargeArenaDesc = 819200;

// A client configuration whose transfer_config.max_inflight_desc is the given value, or absent for std::nullopt.
GlobalConfig MakeInflightDescConfig(std::optional<int32_t> max_inflight_desc) {
  GlobalConfig config;
  if (max_inflight_desc.has_value()) {
    const std::string json =
        std::string(R"({"transfer_config.max_inflight_desc":)") + std::to_string(*max_inflight_desc) + "}";
    EXPECT_EQ(GlobalConfig::Parse(json.c_str(), config, GlobalConfig::ParseTarget::kClient), SUCCESS);
  }
  return config;
}

class HostExcAbortCountingAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtStreamAbort(aclrtStream stream) override {
    ++abort_count_;
    return llm::AclRuntimeStub::aclrtStreamAbort(stream);
  }

  std::atomic<uint32_t> abort_count_{0U};
};

class HostExcDeviceMappingAclRuntimeStub : public HostExcAbortCountingAclRuntimeStub {
 public:
  aclError aclrtGetUserDevIdByLogicDevId(const int32_t logic_device_id, int32_t *const user_device_id) override {
    if (logic_device_id != logic_device_id_) {
      return llm::AclRuntimeStub::aclrtGetUserDevIdByLogicDevId(logic_device_id, user_device_id);
    }
    *user_device_id = user_device_id_;
    return ACL_SUCCESS;
  }

  int32_t logic_device_id_{kTransferPoolHostExcBDevId};
  int32_t user_device_id_{kTransferPoolHostExcDevId};
};

// 调用当前注册的 host 异常回调；返回回调是否存在。
bool InvokeHostExceptionCallback(int32_t device_id, ThreadHandle thread, uint32_t ret_code = 1U) {
  HcommExceptionCallback cb = GetRegisteredHostExceptionCallback();
  if (cb == nullptr) {
    return false;
  }
  HcommExceptionInfo info{};
  info.header.magicWord = HCOMM_EXCEPTION_MAGIC_WORD;
  info.header.version = HCOMM_EXCEPTION_VERSION;
  info.header.size = sizeof(HcommExceptionInfo);
  info.deviceId = static_cast<uint32_t>(device_id);
  info.thread = thread;
  info.retCode = ret_code;
  cb(&info, GetRegisteredHostExceptionUserData());
  return true;
}

class InitNotifyIdFailureAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtGetNotifyId(aclrtNotify notify, uint32_t *notify_id) override {
    (void)notify;
    (void)notify_id;
    return ACL_ERROR_FAILURE;
  }

  aclError aclrtDestroyNotify(aclrtNotify notify) override {
    ++destroy_notify_count_;
    return llm::AclRuntimeStub::aclrtDestroyNotify(notify);
  }

  uint32_t destroy_notify_count_{0U};
};

class TransferPoolTest : public ::testing::Test {
 protected:
  void SetUp() override {
    auto kernel_stub = std::make_shared<test::KernelJsonMmpaStub>();
    hixl_test::InstallSysApiHooks(kernel_stub);
    ResetThreadLifecycleStats();
    SaveHostExceptionCallbackState();
    ResetHostExceptionCallbackStub();
    ResetExceptionCallbackStub();
    ResetHcommVersionStub();
  }

  void TearDown() override {
    llm::HixlTestSetNotifyBatchResetAbortCount(0U);
    FinalizePools();
    RestoreHostExceptionCallbackState();
    ResetExceptionCallbackStub();
    ResetHcommVersionStub();
    AscendHalStubReset();
    llm::AclRuntimeStub::Reset();
    llm::RuntimeStub::Reset();
    hixl_test::ResetSysApiHooks();
  }

 private:
  void SaveHostExceptionCallbackState() {
    saved_host_callback_ = GetRegisteredHostExceptionCallback();
    saved_host_user_data_ = GetRegisteredHostExceptionUserData();
    std::lock_guard<std::mutex> lock(g_host_cb_mu);
    saved_host_registered_ = g_host_cb_registered;
    saved_host_ref_cnt_ = g_host_cb_ref_cnt;
    g_host_cb_registered = false;
    g_host_cb_ref_cnt = 0U;
  }

  void RestoreHostExceptionCallbackState() {
    ResetHostExceptionCallbackStub();
    if (saved_host_callback_ != nullptr) {
      EXPECT_EQ(HcommExceptionRegisterCallback(saved_host_callback_, saved_host_user_data_), 0);
    }
    std::lock_guard<std::mutex> lock(g_host_cb_mu);
    g_host_cb_registered = saved_host_registered_;
    g_host_cb_ref_cnt = saved_host_ref_cnt_;
  }

  static void FinalizePools() {
    SetUnregisterHostExceptionResult(0);
    for (const int32_t device_id : {kTransferPoolUtDevId,
                                    kTransferPoolKernelDevId,
                                    kTransferPoolNotifyDevId,
                                    kTransferPoolA2DevId,
                                    kTransferPoolA5DevId,
                                    kTransferPoolA5PcieDevId,
                                    kTransferPoolSyncEntryDevId,
                                    kTransferPoolHostRegFailDevId,
                                    kTransferPoolInitFailDevId,
                                    kTransferPoolSkipHcommDevId,
                                    kTransferPoolHostExcDevId,
                                    kTransferPoolHostExcBDevId,
                                    kTransferPoolFlagLifecycleDevId,
                                    kTransferPoolSyncParamDevId,
                                    kTransferPoolLaunchBufferDevId,
                                    kTransferPoolKernelArgsDevId,
                                    kTransferPoolKernelArgsDisabledDevId,
                                    kTransferPoolKernelArgsFirstSizeDevId,
                                    kTransferPoolKernelArgsInitFailDevId,
                                    kTransferPoolKernelArgsRegFailDevId,
                                    kTransferPoolConcurrentCreateDevId,
                                    kTransferPoolLockFreeDevId,
                                    kTransferPoolHostExcConcurrentDevId}) {
      auto *pool = TransferPool::GetInstance(device_id);
      if (pool != nullptr) {
        pool->Finalize();
        pool->DisableHostExceptionCallback();
        EXPECT_FALSE(pool->host_cb_ref_held_);
      }
    }
    EXPECT_EQ(g_host_cb_ref_cnt, 0U);
  }

  HcommExceptionCallback saved_host_callback_{nullptr};
  void *saved_host_user_data_{nullptr};
  bool saved_host_registered_{false};
  uint32_t saved_host_ref_cnt_{0U};
};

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

// Register flags of halHostRegister: 2 = DEV_SVM_MAP_HOST (block owned by the device), 3 =
// HOST_MEM_MAP_DEV_PCIE_TH (block owned by the host).
constexpr uint32_t kRegFlagDevSvmMapHost = 2U;
constexpr uint32_t kRegFlagHostMemMapDevPcieTh = 3U;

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

// On an A2 SoC the arena is device memory, and its allocation is the only device allocation larger than 1 MB
// of a transfer pool initialize. Failing exactly that allocation exercises the arena failure branch.
class ArenaAllocFailureAclRuntimeStub : public ConnectTypeAclRuntimeStub {
 public:
  ArenaAllocFailureAclRuntimeStub() : ConnectTypeAclRuntimeStub(-1, "Ascend910B1") {}

  aclError aclrtMalloc(void **ptr, size_t size, aclrtMemMallocPolicy policy) override {
    if (size > (1U << 20U)) {
      ++large_alloc_attempts_;
      if (!failure_injected_) {
        failure_injected_ = true;
        return ACL_ERROR_FAILURE;
      }
    }
    return llm::AclRuntimeStub::aclrtMalloc(ptr, size, policy);
  }

  bool failure_injected_{false};
  uint32_t large_alloc_attempts_{0U};
};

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
