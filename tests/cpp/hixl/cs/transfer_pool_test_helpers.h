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
 * @file transfer_pool_test_helpers.h
 * @brief TransferPool 各测试文件共用的桩、常量与夹具
 */

#ifndef CANN_HIXL_TESTS_CS_TRANSFER_POOL_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_CS_TRANSFER_POOL_TEST_HELPERS_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <cstddef>

#include <securec.h>

#include "ascendcl_stub.h"
#include "slog_stub.h"
#include "depends/hccl/src/hccl_stub.h"
#include "depends/hccl/src/hccl_host_exception_stub.h"
#include "depends/ascend_hal/src/ascend_hal_stub.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "depends/runtime/src/runtime_stub.h"
#include "engine/test_mmpa_utils.h"
#include "cs/global_config.h"
#include "cs/resource/transfer_kernel_args_pool.h"
#include "cs/resource/transfer_pool.h"
#include "gtest/gtest.h"
#include "hixl/hixl_types.h"

extern "C" uint32_t GetThreadAllocCallCount();
extern "C" uint32_t GetThreadFreeCallCount();
extern "C" void ResetThreadLifecycleStats();

namespace hixl {

namespace transfer_pool_test {

// Distinctive device IDs keep the process-wide pools of these tests apart from each other. TransferPool::GetInstance
// only accepts IDs below 32; IDs 0 to 7 are left to the tests that run on the default device of the ACL stub.
inline constexpr int32_t kTransferPoolUtDevId = 8;
inline constexpr int32_t kTransferPoolKernelDevId = 9;
inline constexpr int32_t kTransferPoolNotifyDevId = 10;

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

inline constexpr int32_t kTransferPoolA2DevId = 11;
inline constexpr int32_t kTransferPoolA5DevId = 12;
inline constexpr int32_t kTransferPoolA5PcieDevId = 19;
inline constexpr int32_t kTransferPoolSyncEntryDevId = 13;
inline constexpr int32_t kTransferPoolHostRegFailDevId = 14;
inline constexpr int32_t kTransferPoolInitFailDevId = 15;
inline constexpr int32_t kTransferPoolSkipHcommDevId = 16;
inline constexpr int32_t kTransferPoolHostExcDevId = 17;
inline constexpr int32_t kTransferPoolHostExcBDevId = 18;
inline constexpr int32_t kTransferPoolFlagLifecycleDevId = 20;
inline constexpr int32_t kTransferPoolSyncParamDevId = 21;
inline constexpr int32_t kTransferPoolLaunchBufferDevId = 22;
inline constexpr int32_t kTransferPoolKernelArgsDevId = 23;
inline constexpr int32_t kTransferPoolKernelArgsDisabledDevId = 24;
inline constexpr int32_t kTransferPoolKernelArgsFirstSizeDevId = 25;
inline constexpr int32_t kTransferPoolKernelArgsInitFailDevId = 26;
inline constexpr int32_t kTransferPoolKernelArgsRegFailDevId = 27;
inline constexpr int32_t kTransferPoolConcurrentCreateDevId = 29;
inline constexpr int32_t kTransferPoolLockFreeDevId = 30;
inline constexpr int32_t kTransferPoolHostExcConcurrentDevId = 31;

// One kernel argument slot holds a param plus kMaxDeviceKernelDescNum descriptors, which is how the arenas of
// the tests below are divided.
inline constexpr uint32_t kSlotBytes = sizeof(HixlOneSideOpParam) + kMaxDeviceKernelDescNum * sizeof(HixlOneSideOpDesc);
// A small explicit arena of 327 slots, the size the earlier 1 MB configuration produced.
inline constexpr int32_t kSmallArenaDesc = 327U * kInflightDescPerSlot;
inline constexpr uint32_t kSmallArenaSlotCount = static_cast<uint32_t>(kSmallArenaDesc / kInflightDescPerSlot);
// A large arena (6400 slots) for the cases that only need a registered pool.
inline constexpr int32_t kLargeArenaDesc = 819200;

// A client configuration whose transfer_config.max_inflight_desc is the given value, or absent for std::nullopt.
inline GlobalConfig MakeInflightDescConfig(std::optional<int32_t> max_inflight_desc) {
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
inline bool InvokeHostExceptionCallback(int32_t device_id, ThreadHandle thread, uint32_t ret_code = 1U) {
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

// Register flags of halHostRegister: 2 = DEV_SVM_MAP_HOST (block owned by the device), 3 =
// HOST_MEM_MAP_DEV_PCIE_TH (block owned by the host).
inline constexpr uint32_t kRegFlagDevSvmMapHost = 2U;
inline constexpr uint32_t kRegFlagHostMemMapDevPcieTh = 3U;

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

// 下面三个函数封装对 transfer_pool.cc 匿名命名空间中进程级回调状态的访问。这些状态只有包含该 .cc 的
// 翻译单元能看到，所以函数定义在 transfer_pool_unittest.cc 里，夹具通过声明调用它们。
void SaveAndResetHostCallbackState(bool &registered, uint32_t &ref_cnt);
void RestoreHostCallbackState(bool registered, uint32_t ref_cnt);
uint32_t GetHostCallbackRefCount();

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
    SaveAndResetHostCallbackState(saved_host_registered_, saved_host_ref_cnt_);
  }

  void RestoreHostExceptionCallbackState() {
    ResetHostExceptionCallbackStub();
    if (saved_host_callback_ != nullptr) {
      EXPECT_EQ(HcommExceptionRegisterCallback(saved_host_callback_, saved_host_user_data_), 0);
    }
    RestoreHostCallbackState(saved_host_registered_, saved_host_ref_cnt_);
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
    EXPECT_EQ(GetHostCallbackRefCount(), 0U);
  }

  HcommExceptionCallback saved_host_callback_{nullptr};
  void *saved_host_user_data_{nullptr};
  bool saved_host_registered_{false};
  uint32_t saved_host_ref_cnt_{0U};
};

}  // namespace transfer_pool_test

}  // namespace hixl

#endif
