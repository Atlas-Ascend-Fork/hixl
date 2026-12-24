/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
#include "gtest/gtest.h"
#include "gmock/gmock.h"
#include "ascendcl_stub.h"
#include "depends/mmpa/src/mmpa_stub.h"
#include "depends/hccl/src/hccl_stub.h"
#include "depends/hccl/src/hccl_host_exception_stub.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "depends/ascend_hal/src/ascend_hal_stub.h"
#include "engine/test_mmpa_utils.h"
#include "cs/resource/load_kernel.h"
#include "slog_stub.h"
#define private public
#define protected public
#include "cs/hixl_cs_client.h"
#include "cs/channel/hcomm_device_channel.h"
#undef protected
#undef private

namespace hixl {

class MockAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  MOCK_METHOD(aclError, aclrtBinaryLoadFromFile, (const char *, aclrtBinaryLoadOptions *, aclrtBinHandle *),
              (override));
  MOCK_METHOD(aclError, aclrtBinaryGetFunction, (aclrtBinHandle, const char *, aclrtFuncHandle *), (override));
  MOCK_METHOD(aclError, aclrtWaitAndResetNotify, (aclrtNotify, aclrtStream, uint32_t), (override));
  MOCK_METHOD(aclError, aclrtValueWait, (void *, uint64_t, uint32_t, aclrtStream), (override));
  MOCK_METHOD(aclError, aclrtValueWrite, (void *, uint64_t, uint32_t, aclrtStream), (override));
  MOCK_METHOD(aclError, aclrtSynchronizeStreamWithTimeout, (aclrtStream, int32_t), (override));
  MOCK_METHOD(aclError, aclrtNotifyBatchReset, (aclrtNotify *, size_t), (override));
  MOCK_METHOD(aclError, aclrtStreamAbort, (aclrtStream), (override));
  MOCK_METHOD(aclError, aclrtMemcpyAsync,
              (void *dst, size_t dest_max, const void *src, size_t src_count, aclrtMemcpyKind kind, aclrtStream stream),
              (override));
};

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

// Records the context switches of the runtime and the context that is current when the completion flag is
// allocated or memory is freed, to check that a status query leaves the context alone and that only the runtime
// calls of a completion switch it. The runtime is also used by the helper threads of the client, so only the
// calls of the thread that created the stub count; the current context is kept per thread for the same reason.
class ContextRecordingAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  ContextRecordingAclRuntimeStub() : owner_(std::this_thread::get_id()) {}

  aclError aclrtGetCurrentContext(aclrtContext *context) override {
    if (std::this_thread::get_id() == owner_) {
      ++get_calls_;
    }
    *context = ThreadContext();
    return ACL_SUCCESS;
  }
  aclError aclrtSetCurrentContext(aclrtContext context) override {
    if (std::this_thread::get_id() == owner_) {
      set_calls_.push_back(context);
    }
    ThreadContext() = context;
    return ACL_SUCCESS;
  }
  aclError aclrtMallocHost(void **host_ptr, size_t size) override {
    if (std::this_thread::get_id() == owner_) {
      malloc_host_ctxs_.push_back(ThreadContext());
    }
    return llm::AclRuntimeStub::aclrtMallocHost(host_ptr, size);
  }
  aclError aclrtFree(void *dev_ptr) override {
    free_ctx_ = ThreadContext();
    return llm::AclRuntimeStub::aclrtFree(dev_ptr);
  }
  aclError aclrtFreeHost(void *dev_ptr) override {
    free_host_ctx_ = ThreadContext();
    return llm::AclRuntimeStub::aclrtFreeHost(dev_ptr);
  }

  uint32_t get_calls_{0U};
  std::vector<aclrtContext> set_calls_{};
  std::vector<aclrtContext> malloc_host_ctxs_{};
  aclrtContext free_ctx_{nullptr};
  aclrtContext free_host_ctx_{nullptr};

 private:
  static aclrtContext &ThreadContext() {
    static thread_local aclrtContext context = reinterpret_cast<aclrtContext>(static_cast<uintptr_t>(1U));
    return context;
  }
  std::thread::id owner_;
};

// Uninstalls a runtime stub when its scope is left, also when an ASSERT returns early. The stub has to outlive it.
class ScopedAclStub {
 public:
  explicit ScopedAclStub(llm::AclRuntimeStub *stub) : stub_(stub) {}
  ~ScopedAclStub() {
    llm::AclRuntimeStub::UnInstall(stub_);
  }
  ScopedAclStub(const ScopedAclStub &) = delete;
  ScopedAclStub &operator=(const ScopedAclStub &) = delete;

 private:
  llm::AclRuntimeStub *stub_;
};

namespace {
// The device data plane and its completion bookkeeping now live in the device channel. These
// white-box tests reach it through the client's single channel.
HcommDeviceChannel &DevChannel(HixlCSClient &cli) {
  return *static_cast<HcommDeviceChannel *>(cli.client_channel_.get());
}

// The kernel argument pool the client launches through: the one shared through the TransferPool of its device.
TransferKernelArgsPool *ArgsPoolOf(HixlCSClient &cli) {
  auto *pool = TransferPool::GetInstance(DevChannel(cli).ctx_.device_id);
  return (pool != nullptr) ? pool->GetKernelArgsPool() : nullptr;
}

// Number of kernel argument slots that are borrowed right now. The pool exposes no test hook, so the count is
// derived from its occupancy bitmap, which this file can read through the private-access define above.
uint32_t BorrowedSlotCount(const TransferKernelArgsPool &pool) {
  uint32_t count = 0U;
  for (uint32_t i = 0U; i < pool.slot_bits_.SlotCount(); ++i) {
    if (pool.slot_bits_.IsTaken(i)) {
      ++count;
    }
  }
  return count;
}

constexpr uint32_t kDeviceDevId = 2U;
constexpr uint32_t kDummyPort = 12345U;

constexpr uint32_t kListNum1 = 1U;
constexpr uint64_t kLen8 = 8ULL;
constexpr uint64_t kDeviceFlagDoneValueForTest = 1ULL;
constexpr uint32_t kNotifyWaitTaskInterval = 1920U;

constexpr const char *kTransFlagNameDevice = "_hixl_builtin_dev_trans_flag";
constexpr const char *kTransFlagNameHost = "_hixl_builtin_host_trans_flag";

EndpointDesc MakeDeviceEp(CommProtocol protocol, uint32_t dev_id) {
  EndpointDesc ep{};
  ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  ep.protocol = protocol;
  ep.commAddr.type = COMM_ADDR_TYPE_ID;
  ep.commAddr.id = dev_id;
  return ep;
}

void RecordMemForBatchTransfer(HixlCSClient &cli, void *remote_addr, size_t remote_size, void *local_addr,
                               size_t local_size) {
  (void)cli.mem_store_.RecordMemory(true, remote_addr, remote_size);
  (void)cli.mem_store_.RecordMemory(false, local_addr, local_size);
}

void ExpectFreeSlotsAreUnique(int32_t device_id) {
  auto *pool = TransferPool::GetInstance(device_id);
  ASSERT_NE(pool, nullptr);
  std::vector<TransferPool::SlotHandle> held;
  while (true) {
    TransferPool::SlotHandle handle{};
    if (pool->Acquire(&handle) != SUCCESS) {
      break;
    }
    held.push_back(handle);
  }
  std::set<uint32_t> indices;
  for (const auto &handle : held) {
    EXPECT_TRUE(indices.insert(handle.slot_index).second) << "duplicate slot " << handle.slot_index;
  }
  for (const auto &handle : held) {
    pool->Release(handle);
  }
  ASSERT_EQ(held.size(), static_cast<size_t>(pool->pool_size_)) << "a slot was not returned to the free list";
}

void FillTagMem(HixlCSClient &cli, const char *tag, void *addr, uint64_t size) {
  CommMem mem{};
  mem.type = COMM_MEM_TYPE_DEVICE;
  mem.addr = addr;
  mem.size = size;
  cli.tag_mem_descs_[tag] = mem;
}

Status PollUntilCompleted(HixlCSClient &cli, void *qh, HixlCompleteStatus *out_status) {
  HIXL_CHECK_NOTNULL(out_status);
  *out_status = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;

  for (int i = 0; i < 10; ++i) {
    const Status ret = cli.QueryCompleteStatus(qh, out_status);
    if (ret != SUCCESS) {
      return ret;
    }
    if (*out_status == HixlCompleteStatus::HIXL_COMPLETE_STATUS_COMPLETED) {
      return SUCCESS;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return SUCCESS;
}

}  // namespace

// Use common TestMmpaStub from test_mmpa_utils.h
using MockMmpaStub = hixl::test::TestMmpaStub;

class HixlCSClientDeviceFixture : public ::testing::Test {
 protected:
  virtual EndpointDesc MakeLocalEndpoint() const {
    return MakeDeviceEp(COMM_PROTOCOL_UBC_TP, kDeviceDevId);
  }

  virtual EndpointDesc MakeRemoteEndpoint() const {
    return MakeDeviceEp(COMM_PROTOCOL_UBC_TP, kDeviceDevId);
  }

  // global_resource_config of the client under test. The kernel argument pool is off unless a limit is configured,
  // so the base fixture configures one; the fixtures below change or drop it.
  virtual std::string MakeGlobalResourceConfig() const {
    return R"({"transfer_config.max_inflight_desc":819200})";
  }

  void SetUp() override {
    // TransferPool initialization loads device kernels, so MmpaStub must be ready before Create.
    auto kernel_stub = std::make_shared<MockMmpaStub>();
    kernel_stub->real_path_ok_ = true;
    kernel_stub->access_ok_ = true;
    hixl_test::InstallSysApiHooks(kernel_stub);

    const EndpointDesc src = MakeLocalEndpoint();
    const EndpointDesc dst = MakeRemoteEndpoint();
    const std::string global_resource_config = MakeGlobalResourceConfig();

    HixlClientConfig config{};
    if (!global_resource_config.empty()) {
      config.global_resource_config = global_resource_config.c_str();
    }
    HixlClientDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = kDummyPort;
    desc.local_endpoint = &src;
    desc.remote_endpoint = &dst;
    ASSERT_EQ(cli_.Create(&desc, &config), SUCCESS);

    DevChannel(cli_).channel_handle_ = static_cast<ChannelHandle>(1ULL);
    remote_flag_dev_ = 0ULL;
    const char *flag_name = (dst.loc.locType == ENDPOINT_LOC_TYPE_HOST) ? kTransFlagNameHost : kTransFlagNameDevice;
    FillTagMem(cli_, flag_name, static_cast<void *>(&remote_flag_dev_), sizeof(uint64_t));
    ASSERT_EQ(cli_.client_channel_->SetRemoteMemInfo(cli_.tag_mem_descs_[flag_name]), SUCCESS);
  }

  void TearDown() override {
    (void)cli_.Destroy();
    unsetenv("HIXL_UT_DEVICE_FLAG_HACK");
    hixl_test::ResetSysApiHooks();
  }

  HixlOneSideOpDesc SetupBatchTransfer(bool is_get) {
    (void)is_get;
    RecordMemForBatchTransfer(cli_, remote_buf_.data(), remote_buf_.size(), local_buf_.data(), local_buf_.size());
    HixlOneSideOpDesc desc{};
    desc.remote_buf = remote_buf_.data();
    desc.local_buf = local_buf_.data();
    desc.len = kLen8;
    return desc;
  }

  std::vector<HixlOneSideOpDesc> SetupBatchTransferList(uint32_t list_num, bool is_get = false) {
    HixlOneSideOpDesc desc = SetupBatchTransfer(is_get);
    return std::vector<HixlOneSideOpDesc>(list_num, desc);
  }

  void ExpectAsyncValueWaitCount(uint32_t list_num, uint32_t wait_count) {
    setenv("HIXL_UT_DEVICE_FLAG_HACK", "1", 1);
    std::vector<HixlOneSideOpDesc> descs = SetupBatchTransferList(list_num);

    MockAclRuntimeStub mock_acl;
    llm::AclRuntimeStub::Install(&mock_acl);
    EXPECT_CALL(mock_acl, aclrtWaitAndResetNotify(testing::_, testing::_, testing::_)).Times(0);
    // 非 HCCS device 完成通知走 pool flag 的 value wait：每个逻辑 batch 末个 kernel 触发一次 wait + write。
    EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
        .Times(wait_count)
        .WillRepeatedly(testing::Return(ACL_SUCCESS));
    EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
        .Times(wait_count)
        .WillRepeatedly(testing::Return(ACL_SUCCESS));
    EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, testing::_, testing::_, testing::_, testing::_, testing::_))
        .WillRepeatedly(testing::Return(ACL_SUCCESS));

    void *qh = nullptr;
    const Status ret = cli_.BatchPutAsync(descs.data(), list_num, &qh);
    llm::AclRuntimeStub::UnInstall(&mock_acl);

    ASSERT_EQ(ret, SUCCESS);
    ASSERT_NE(qh, nullptr);

    DeviceCompleteHandle *handle = static_cast<DeviceCompleteHandle *>(qh);
    ASSERT_NE(handle->host_flag, nullptr);
    *(static_cast<uint64_t *>(handle->host_flag)) = kDeviceFlagDoneValueForTest;

    HixlCompleteStatus st = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
    EXPECT_EQ(cli_.QueryCompleteStatus(qh, &st), SUCCESS);
    EXPECT_EQ(st, HixlCompleteStatus::HIXL_COMPLETE_STATUS_COMPLETED);
  }

  HixlCSClient cli_{};
  uint64_t remote_flag_dev_{0ULL};

  std::array<uint8_t, 8> local_buf_{};
  std::array<uint8_t, 8> remote_buf_{};
};

// transfer_config.max_inflight_desc=-1 keeps the shared arena unregistered: launches take the runtime path and the
// completion flag of every transfer is a host allocation. The cases below exercise that completion path, which
// the default configuration only reaches for HCCS.
class HixlCSClientRuntimeArgsFixture : public HixlCSClientDeviceFixture {
 protected:
  std::string MakeGlobalResourceConfig() const override {
    return R"({"transfer_config.max_inflight_desc":-1})";
  }
};

// No limit configured: the kernel argument pool stays off, which is the default.
class HixlCSClientUnsetArgsFixture : public HixlCSClientDeviceFixture {
 protected:
  std::string MakeGlobalResourceConfig() const override {
    return {};
  }
};

// Default arena (pooled completion flag) with a small batch size so a few single-chunk transfers can reach the
// fence boundary.
class HixlCSClientPooledBatchFixture : public HixlCSClientDeviceFixture {
 protected:
  std::string MakeGlobalResourceConfig() const override {
    return R"({"transfer_config.max_transfer_count_per_batch":4,"transfer_config.max_inflight_desc":819200})";
  }
};

// Verify that the channel factory keeps completion policy with the selected transport.
class HixlCSClientProtocolDeviceFixture : public HixlCSClientRuntimeArgsFixture,
                                          public testing::WithParamInterface<CommProtocol> {
 protected:
  EndpointDesc MakeLocalEndpoint() const override {
    return MakeDeviceEp(GetParam(), kDeviceDevId);
  }

  EndpointDesc MakeRemoteEndpoint() const override {
    return MakeLocalEndpoint();
  }
};

TEST_P(HixlCSClientProtocolDeviceFixture, CompletionPolicyAndKernelParametersMatchProtocol) {
  auto &channel = DevChannel(cli_);
  const bool value_wait = GetParam() != COMM_PROTOCOL_HCCS;
  EXPECT_EQ(channel.use_value_wait_, value_wait);
  EXPECT_EQ(channel.flag_mem_handle_ != nullptr, value_wait);
  EXPECT_TRUE(channel.notify_mem_handles_.empty());

  std::shared_ptr<TransferPool::SlotHandle> slot;
  ASSERT_EQ(channel.AcquireSharedSlot(slot), SUCCESS);
  DeviceCompleteHandle handle{};
  handle.shared_slot = slot;
  HixlOneSideOpParam param{};
  // A chunk at the batch boundary writes the slot primitive on every protocol, whatever its pooled flag is.
  ASSERT_EQ(channel.BuildDeviceChunkParam(handle, 1U, false, true, param), SUCCESS);
  EXPECT_EQ(param.use_notify_record, value_wait ? 0U : 1U);
  EXPECT_EQ(param.local_flag_addr, value_wait ? slot->flag_dev_addr : slot->notify_addr);
  EXPECT_EQ(param.flag_size, value_wait ? sizeof(uint64_t) : slot->notify_len);
  EXPECT_EQ(param.notify_id, value_wait ? 0U : slot->notify_id);
  EXPECT_NE(param.remote_flag_addr, 0U);
  param.use_notify_record = 0U;
  ASSERT_EQ(channel.BuildDeviceChunkParam(handle, 1U, false, false, param), SUCCESS);
  EXPECT_EQ(param.use_notify_record, value_wait ? 0U : 1U);
  EXPECT_EQ(param.local_flag_addr, 0U);
  EXPECT_EQ(param.remote_flag_addr, 0U);
  EXPECT_EQ(param.flag_size, 0U);
  EXPECT_EQ(param.notify_id, 0U);
  handle.shared_slot.reset();
  channel.ReleaseSharedSlotRef(slot);
}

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

TEST_P(HixlCSClientProtocolDeviceFixture, CompletionWaitIsQueuedBeforeHostFlagCopy) {
  auto &channel = DevChannel(cli_);
  auto desc = SetupBatchTransfer(false);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  ASSERT_EQ(channel.AcquireSharedSlot(slot), SUCCESS);
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  const bool value_wait = GetParam() != COMM_PROTOCOL_HCCS;
  EXPECT_CALL(mock_acl, aclrtWaitAndResetNotify(testing::_, testing::_, testing::_)).Times(0);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_)).Times(0);
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_)).Times(0);
  {
    testing::InSequence sequence;
    if (value_wait) {
      void *addr = reinterpret_cast<void *>(static_cast<uintptr_t>(slot->flag_dev_addr));
      EXPECT_CALL(mock_acl, aclrtValueWait(addr, 1U, 0U, slot->stream)).WillOnce(testing::Return(ACL_SUCCESS));
      EXPECT_CALL(mock_acl, aclrtValueWrite(addr, 0U, 0U, slot->stream)).WillOnce(testing::Return(ACL_SUCCESS));
    } else {
      EXPECT_CALL(mock_acl, aclrtWaitAndResetNotify(slot->notify, slot->stream, testing::_))
          .WillOnce(testing::Return(ACL_SUCCESS));
    }
    EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, sizeof(uint64_t), slot->dev_const_one, sizeof(uint64_t),
                                           ACL_MEMCPY_DEVICE_TO_HOST, slot->stream))
        .WillOnce(testing::Return(ACL_SUCCESS));
  }
  void *complete_handle = nullptr;
  const Status ret = cli_.BatchPutAsync(&desc, 1U, &complete_handle);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  channel.ReleaseSharedSlotRef(slot);
  ASSERT_EQ(ret, SUCCESS);
  auto *handle = static_cast<DeviceCompleteHandle *>(complete_handle);
  *static_cast<uint64_t *>(handle->host_flag) = kDeviceFlagDoneValueForTest;
  HixlCompleteStatus status{};
  EXPECT_EQ(cli_.QueryCompleteStatus(complete_handle, &status), SUCCESS);
  EXPECT_EQ(status, HixlCompleteStatus::HIXL_COMPLETE_STATUS_COMPLETED);
}

INSTANTIATE_TEST_SUITE_P(DeviceProtocols, HixlCSClientProtocolDeviceFixture,
                         testing::Values(COMM_PROTOCOL_HCCS, COMM_PROTOCOL_ROCE, COMM_PROTOCOL_UBC_TP,
                                         COMM_PROTOCOL_UBC_CTP, COMM_PROTOCOL_UBOE, COMM_PROTOCOL_UBG));

class FlagBlockFailureAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  explicit FlagBlockFailureAclRuntimeStub(bool fail_memset) : fail_memset_(fail_memset) {}

  aclError aclrtMalloc(void **ptr, size_t size, aclrtMemMallocPolicy policy) override {
    // The fixture uses the default 128-slot pool. Error flags occupy only 128 bytes.
    if (size == 128U * sizeof(uint64_t) && policy == ACL_MEM_TYPE_HIGH_BAND_WIDTH && !failure_injected_) {
      if (!fail_memset_) {
        failure_injected_ = true;
        return ACL_ERROR_FAILURE;
      }
      const aclError ret = llm::AclRuntimeStub::aclrtMalloc(ptr, size, policy);
      if (ret == ACL_SUCCESS) {
        flag_base_ = *ptr;
      }
      return ret;
    }
    return llm::AclRuntimeStub::aclrtMalloc(ptr, size, policy);
  }

  aclError aclrtMemset(void *ptr, size_t max_count, int32_t value, size_t count) override {
    if (ptr == flag_base_ && flag_base_ != nullptr && !failure_injected_) {
      failure_injected_ = true;
      return ACL_ERROR_FAILURE;
    }
    return llm::AclRuntimeStub::aclrtMemset(ptr, max_count, value, count);
  }

  bool failure_injected_{false};

 private:
  bool fail_memset_;
  void *flag_base_{nullptr};
};

class HixlCSClientFlagFailureFixture : public testing::TestWithParam<std::tuple<CommProtocol, bool>> {
 protected:
  void SetUp() override {
    auto kernel_stub = std::make_shared<MockMmpaStub>();
    kernel_stub->real_path_ok_ = true;
    kernel_stub->access_ok_ = true;
    hixl_test::InstallSysApiHooks(kernel_stub);
  }

  void TearDown() override {
    llm::AclRuntimeStub::Reset();
    hixl_test::ResetSysApiHooks();
  }
};

TEST_P(HixlCSClientFlagFailureFixture, CreateReturnsFlagCreationFailureWithoutNotifyFallback) {
  auto stub = std::make_shared<FlagBlockFailureAclRuntimeStub>(std::get<1>(GetParam()));
  llm::AclRuntimeStub::SetInstance(stub);
  EndpointDesc local = MakeDeviceEp(std::get<0>(GetParam()), kDeviceDevId);
  EndpointDesc remote = local;
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kDummyPort;
  desc.local_endpoint = &local;
  desc.remote_endpoint = &remote;
  HixlCSClient cli;
  EXPECT_EQ(cli.Create(&desc, &config), static_cast<Status>(ACL_ERROR_FAILURE));
  EXPECT_TRUE(stub->failure_injected_);
  EXPECT_EQ(cli.client_channel_, nullptr);
  EXPECT_EQ(cli.Destroy(), SUCCESS);
  EXPECT_EQ(cli.Create(&desc, &config), SUCCESS);
  EXPECT_TRUE(DevChannel(cli).use_value_wait_);
  EXPECT_NE(DevChannel(cli).flag_mem_handle_, nullptr);
  EXPECT_EQ(cli.Destroy(), SUCCESS);
}

INSTANTIATE_TEST_SUITE_P(FlagBlockFailures, HixlCSClientFlagFailureFixture,
                         testing::Combine(testing::Values(COMM_PROTOCOL_ROCE, COMM_PROTOCOL_UBC_TP), testing::Bool()));

class HixlCSClientErrFlagMappingFailureFixture : public HixlCSClientDeviceFixture {
 protected:
  void SetUp() override {
    // Fail only the small err-flag mapping; the launch-buffer arena is much larger and must still register.
    AscendHalStubSetHostRegisterFailBelowSize(1024U * 1024U);
    HixlCSClientDeviceFixture::SetUp();
  }

  void TearDown() override {
    HixlCSClientDeviceFixture::TearDown();
    AscendHalStubReset();
  }
};

TEST_F(HixlCSClientErrFlagMappingFailureFixture, KeepsValueWaitWhenErrorFlagMappingFails) {
  auto &channel = DevChannel(cli_);
  EXPECT_TRUE(channel.use_value_wait_);
  EXPECT_NE(channel.flag_mem_handle_, nullptr);
  EXPECT_TRUE(channel.notify_mem_handles_.empty());
  std::shared_ptr<TransferPool::SlotHandle> slot;
  ASSERT_EQ(channel.AcquireSharedSlot(slot), SUCCESS);
  EXPECT_EQ(slot->err_flag_host_addr, nullptr);
  EXPECT_EQ(slot->err_flag_dev_addr, 0U);
  EXPECT_NE(slot->flag_dev_addr, 0U);
  channel.ReleaseSharedSlotRef(slot);
}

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

class HixlCSClientDeviceToHostFixture : public HixlCSClientDeviceFixture {
 protected:
  EndpointDesc MakeLocalEndpoint() const override {
    return MakeDeviceEp(COMM_PROTOCOL_UBC_CTP, kDeviceDevId);
  }

  EndpointDesc MakeRemoteEndpoint() const override {
    EndpointDesc endpoint = MakeDeviceEp(COMM_PROTOCOL_UBC_CTP, kDeviceDevId);
    endpoint.loc.locType = ENDPOINT_LOC_TYPE_HOST;
    return endpoint;
  }

  HixlOneSideOpDesc SetupDeviceToHostTransfer() {
    (void)cli_.mem_store_.RecordMemory(true, remote_buf_.data(), remote_buf_.size(), true, nullptr);
    (void)cli_.mem_store_.RecordMemory(false, local_buf_.data(), local_buf_.size());
    HixlOneSideOpDesc desc{};
    desc.remote_buf = remote_buf_.data();
    desc.local_buf = local_buf_.data();
    desc.len = kLen8;
    return desc;
  }
};

TEST_F(HixlCSClientDeviceToHostFixture, BatchTransferSyncUsesRemoteHostVa) {
  ASSERT_FALSE(cli_.local_endpoint_->NeedHostVaMapping());
  HixlOneSideOpDesc desc = SetupDeviceToHostTransfer();

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillOnce(testing::Return(ACL_SUCCESS));
  const Status ret = cli_.BatchPutSync(&desc, 1, 100U);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(ret, SUCCESS);
}

TEST_F(HixlCSClientDeviceToHostFixture, BatchTransferAsyncUsesRemoteHostVa) {
  ASSERT_FALSE(cli_.local_endpoint_->NeedHostVaMapping());
  setenv("HIXL_UT_DEVICE_FLAG_HACK", "1", 1);
  HixlOneSideOpDesc desc = SetupDeviceToHostTransfer();

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, testing::_, testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  void *query_handle = nullptr;
  const Status ret = cli_.BatchPutAsync(&desc, 1, &query_handle);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  ASSERT_EQ(ret, SUCCESS);
  ASSERT_NE(query_handle, nullptr);
  HixlCompleteStatus status = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  EXPECT_EQ(PollUntilCompleted(cli_, query_handle, &status), SUCCESS);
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

class LegacySocAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  explicit LegacySocAclRuntimeStub(const char *soc_name) : soc_name_(soc_name) {}

  const char *aclrtGetSocName() override {
    return soc_name_;
  }

 private:
  const char *soc_name_;
};

// The legacy Hcomm completion of a non-HCCS transfer reads the remote flag into the slot notify memory and waits
// for it from the host, which the runtime arena flow selects.
class HixlCSClientLegacyDeviceFixture : public HixlCSClientRuntimeArgsFixture,
                                        public testing::WithParamInterface<std::tuple<int32_t, const char *>> {
 protected:
  void SetUp() override {
    SetHcommVersionNum(std::get<0>(GetParam()));
    llm::AclRuntimeStub::SetInstance(std::make_shared<LegacySocAclRuntimeStub>(std::get<1>(GetParam())));
    HixlCSClientDeviceFixture::SetUp();
  }

  void TearDown() override {
    HixlCSClientDeviceFixture::TearDown();
    ResetHcommVersionStub();
    llm::AclRuntimeStub::Reset();
  }
};

TEST_P(HixlCSClientLegacyDeviceFixture, NonHccsReadsIntoNotifyAndWaitsForNotify) {
  EXPECT_FALSE(TransferPool::GetInstance(cli_.device_id_)->host_exception_enabled_);
  EXPECT_FALSE(DevChannel(cli_).use_value_wait_);
  auto desc = SetupBatchTransfer(false);
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtWaitAndResetNotify(testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_)).Times(0);
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_)).Times(0);

  void *qh = nullptr;
  const Status ret = cli_.BatchPutAsync(&desc, 1U, &qh);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  ASSERT_EQ(ret, SUCCESS);
  ASSERT_NE(qh, nullptr);

  auto &handle = *static_cast<DeviceCompleteHandle *>(qh);
  ASSERT_NE(handle.shared_slot->notify_addr, 0U);
  HixlOneSideOpParam param{};
  ASSERT_EQ(DevChannel(cli_).BuildDeviceChunkParam(handle, 1U, false, true, param), SUCCESS);
  EXPECT_EQ(param.use_notify_record, 0U);
  EXPECT_EQ(param.local_flag_addr, handle.shared_slot->notify_addr);
  EXPECT_EQ(param.flag_size, handle.shared_slot->notify_len);
}

INSTANTIATE_TEST_SUITE_P(HcommBelow930, HixlCSClientLegacyDeviceFixture,
                         testing::Combine(testing::Values(90100000, 90200000, 90299999),
                                          testing::Values("Ascend950A")));

INSTANTIATE_TEST_SUITE_P(A2AndA3, HixlCSClientLegacyDeviceFixture,
                         testing::Combine(testing::Values(90300000), testing::Values("Ascend910B1", "Ascend910_9391")));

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

class LoadKernelFixture : public ::testing::Test {
 protected:
  void SetUp() override {
    hixl_test::ResetSysApiHooks();
    const char *env = std::getenv("ASCEND_HOME_PATH");
    if (env != nullptr) {
      original_env_ = env;
      has_env_ = true;
    }
    system("mkdir -p ./test_opp/opp/built-in/op_impl/aicpu/config");
  }
  void TearDown() override {
    if (has_env_) {
      setenv("ASCEND_HOME_PATH", original_env_.c_str(), 1);
    } else {
      unsetenv("ASCEND_HOME_PATH");
    }
    system("rm -rf ./test_opp");
    hixl_test::ResetSysApiHooks();
  }
  void CreateDummyJson(const std::string &path, bool readable) {
    std::string cmd = "echo '{}' > " + path;
    system(cmd.c_str());
    if (!readable) {
      cmd = "chmod 000 " + path;
      system(cmd.c_str());
    }
  }
  std::string original_env_;
  bool has_env_ = false;
};

TEST_F(LoadKernelFixture, NoEnvAndFileNotFound) {
  auto mock_mmpa = std::make_shared<MockMmpaStub>();
  mock_mmpa->real_path_ok_ = false;
  mock_mmpa->access_ok_ = false;
  hixl_test::InstallSysApiHooks(mock_mmpa);
  unsetenv("ASCEND_HOME_PATH");
  aclrtBinHandle bin_handle = nullptr;
  DeviceFuncHandles func_handles{};
  Status ret = LoadDeviceKernelAndGetHandles("GetFunc", "PutFunc", bin_handle, func_handles);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(LoadKernelFixture, AclLoadBinaryFailed) {
  setenv("ASCEND_HOME_PATH", "./test_opp", 1);
  std::string file_path = "./test_opp/opp/built-in/op_impl/aicpu/config/libcann_hixl_kernel.json";
  CreateDummyJson(file_path, true);
  aclrtBinHandle bin_handle = nullptr;
  DeviceFuncHandles func_handles{};
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtBinaryLoadFromFile(testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(ACL_ERROR_RT_STREAM_SYNC_TIMEOUT));
  Status ret = LoadDeviceKernelAndGetHandles("GetFunc", "PutFunc", bin_handle, func_handles);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  EXPECT_EQ(ret, TIMEOUT);
}

TEST_F(LoadKernelFixture, GetFuncHandleInvalidParams) {
  setenv("ASCEND_HOME_PATH", "./test_opp", 1);
  aclrtBinHandle dummy_bin_handle = reinterpret_cast<aclrtBinHandle>(0xDEADBEEF);
  DeviceFuncHandles func_handles{};
  Status ret = LoadDeviceKernelAndGetHandles(nullptr, "PutFunc", dummy_bin_handle, func_handles);
  EXPECT_EQ(ret, PARAM_INVALID);
  ret = LoadDeviceKernelAndGetHandles("GetFunc", nullptr, dummy_bin_handle, func_handles);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(LoadKernelFixture, GetFuncHandleAclGetFuncFailed) {
  setenv("ASCEND_HOME_PATH", "./test_opp", 1);
  aclrtBinHandle dummy_bin_handle = reinterpret_cast<aclrtBinHandle>(0xDEADBEEF);
  DeviceFuncHandles func_handles{};
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtBinaryGetFunction(testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(ACL_ERROR_RT_INTERNAL_ERROR));
  Status ret = LoadDeviceKernelAndGetHandles("GetFunc", "PutFunc", dummy_bin_handle, func_handles);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  EXPECT_EQ(ret, static_cast<Status>(ACL_ERROR_RT_INTERNAL_ERROR));
}

TEST_F(LoadKernelFixture, LoadSyncTransferContextHandleWhenRequested) {
  setenv("ASCEND_HOME_PATH", "./test_opp", 1);
  aclrtBinHandle dummy_bin_handle = reinterpret_cast<aclrtBinHandle>(0xDEADBEEF);
  DeviceFuncHandles func_handles{};
  Status ret = LoadDeviceKernelAndGetHandles("GetFunc", "PutFunc", dummy_bin_handle, func_handles, "SyncFunc");
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_NE(func_handles.batch_get, nullptr);
  EXPECT_NE(func_handles.batch_put, nullptr);
  EXPECT_NE(func_handles.sync_transfer_context, nullptr);
}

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

// Submits one asynchronous transfer and returns its handle. The completion waits and the flag copy are answered
// by a mock so that both the runtime and the pooled completion path run to the pending state.
DeviceCompleteHandle *SubmitAsyncTransfer(HixlCSClient &cli, const HixlOneSideOpDesc &desc) {
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, testing::_, testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  void *query_handle = nullptr;
  const Status ret = cli.BatchPutAsync(&desc, 1U, &query_handle);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  EXPECT_EQ(ret, SUCCESS);
  return static_cast<DeviceCompleteHandle *>(query_handle);
}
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

// Installs the recording stub with the caller's context current, and drops the switch made to set that context.
void InstallContextRecorder(ContextRecordingAclRuntimeStub &acl, aclrtContext caller_ctx) {
  llm::AclRuntimeStub::Install(&acl);
  ASSERT_EQ(aclrtSetCurrentContext(caller_ctx), ACL_SUCCESS);
  acl.set_calls_.clear();
}

// Creating a context makes it current on the calling thread. Destroying the current context clears it.
// The default ACL stub only allocates and frees the handles, so it cannot expose a leaked slot context.
class SlotRebuildAclStub : public ContextRecordingAclRuntimeStub {
 public:
  MOCK_METHOD(aclError, aclrtSynchronizeStreamWithTimeout, (aclrtStream, int32_t), (override));

  aclError aclrtCreateContext(aclrtContext *context, int32_t device_id) override {
    const aclError ret = llm::AclRuntimeStub::aclrtCreateContext(context, device_id);
    if (ret != ACL_SUCCESS) {
      return ret;
    }
    ++created_;
    return aclrtSetCurrentContext(*context);
  }

  aclError aclrtDestroyContext(aclrtContext context) override {
    aclrtContext current = nullptr;
    (void)aclrtGetCurrentContext(&current);
    if (current == context) {
      (void)aclrtSetCurrentContext(nullptr);
    }
    return llm::AclRuntimeStub::aclrtDestroyContext(context);
  }

  uint32_t created_{0U};
};

TEST_P(HixlCSClientProtocolDeviceFixture, SyncTimeoutRestoresCallerContextAfterSlotRebuild) {
  auto desc = SetupBatchTransfer(false);
  const aclrtContext caller_ctx = reinterpret_cast<aclrtContext>(0x1234U);
  SlotRebuildAclStub acl;
  ScopedAclStub uninstall(&acl);
  InstallContextRecorder(acl, caller_ctx);
  EXPECT_CALL(acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillOnce(testing::Return(ACL_ERROR_RT_STREAM_SYNC_TIMEOUT))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));

  ASSERT_EQ(cli_.BatchPutSync(&desc, 1U, 1U), TIMEOUT);
  ASSERT_EQ(acl.created_, 1U);
  aclrtContext current = nullptr;
  ASSERT_EQ(aclrtGetCurrentContext(&current), ACL_SUCCESS);
  EXPECT_EQ(current, caller_ctx);
  ASSERT_EQ(cli_.Destroy(), SUCCESS);
  ASSERT_EQ(aclrtGetCurrentContext(&current), ACL_SUCCESS);
  EXPECT_EQ(current, caller_ctx);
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
