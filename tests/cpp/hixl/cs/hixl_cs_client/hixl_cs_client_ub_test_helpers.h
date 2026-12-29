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
 * @file hixl_cs_client_ub_test_helpers.h
 * @brief HixlCSClient UB 设备客户端各测试文件共用的桩与夹具基类
 */

#ifndef CANN_HIXL_TESTS_CS_HIXL_CS_CLIENT_UB_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_CS_HIXL_CS_CLIENT_UB_TEST_HELPERS_H_

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <cstddef>
#include <memory>
#include "gmock/gmock.h"
#include "ascendcl_stub.h"
#include "engine/test_mmpa_utils.h"
#include "proxy/hccp_proxy_test_helpers.h"
#define private public
#define protected public
#include "cs/hixl_cs_client.h"
#include "cs/channel/hcomm_device_channel.h"
#undef protected
#undef private

namespace hixl {

namespace hixl_cs_client_ub_test {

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

// The device data plane and its completion bookkeeping now live in the device channel. These
// white-box tests reach it through the client's single channel.
inline HcommDeviceChannel &DevChannel(HixlCSClient &cli) {
  return *static_cast<HcommDeviceChannel *>(cli.client_channel_.get());
}

// The kernel argument pool the client launches through: the one shared through the TransferPool of its device.
inline TransferKernelArgsPool *ArgsPoolOf(HixlCSClient &cli) {
  auto *pool = TransferPool::GetInstance(DevChannel(cli).ctx_.device_id);
  return (pool != nullptr) ? pool->GetKernelArgsPool() : nullptr;
}

// Number of kernel argument slots that are borrowed right now. The pool exposes no test hook, so the count is
// derived from its occupancy bitmap, which this file can read through the private-access define above.
inline uint32_t BorrowedSlotCount(const TransferKernelArgsPool &pool) {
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

constexpr uint64_t kLen8 = 8ULL;

constexpr uint64_t kDeviceFlagDoneValueForTest = 1ULL;

constexpr const char *kTransFlagNameDevice = "_hixl_builtin_dev_trans_flag";

constexpr const char *kTransFlagNameHost = "_hixl_builtin_host_trans_flag";

inline EndpointDesc MakeDeviceEp(CommProtocol protocol, uint32_t dev_id) {
  EndpointDesc ep{};
  ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  ep.protocol = protocol;
  ep.commAddr.type = COMM_ADDR_TYPE_ID;
  ep.commAddr.id = dev_id;
  return ep;
}

inline void RecordMemForBatchTransfer(HixlCSClient &cli, void *remote_addr, size_t remote_size, void *local_addr,
                                      size_t local_size) {
  (void)cli.mem_store_.RecordMemory(true, remote_addr, remote_size);
  (void)cli.mem_store_.RecordMemory(false, local_addr, local_size);
}

inline void ExpectFreeSlotsAreUnique(int32_t device_id) {
  auto *pool = TransferPool::GetInstance(device_id);
  ASSERT_NE(pool, nullptr);
  std::vector<TransferPool::SlotHandle> held;
  TransferPool::SlotHandle handle{};
  while (pool->Acquire(&handle) == SUCCESS) {
    held.push_back(handle);
    handle = TransferPool::SlotHandle{};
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

inline void FillTagMem(HixlCSClient &cli, const char *tag, void *addr, uint64_t size) {
  CommMem mem{};
  mem.type = COMM_MEM_TYPE_DEVICE;
  mem.addr = addr;
  mem.size = size;
  cli.tag_mem_descs_[tag] = mem;
}

inline Status PollUntilCompleted(HixlCSClient &cli, void *qh, HixlCompleteStatus *out_status) {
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
    // ResolveNotifyAddress loads libra; preload the stubs so this fixture does not depend on which cases ran before.
    hccp_proxy_test::EnsureLibRaStubLoaded();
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

// Submits one asynchronous transfer and returns its handle. The completion waits and the flag copy are answered
// by a mock so that both the runtime and the pooled completion path run to the pending state.
inline DeviceCompleteHandle *SubmitAsyncTransfer(HixlCSClient &cli, const HixlOneSideOpDesc &desc) {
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

// Installs the recording stub with the caller's context current, and drops the switch made to set that context.
inline void InstallContextRecorder(ContextRecordingAclRuntimeStub &acl, aclrtContext caller_ctx) {
  llm::AclRuntimeStub::Install(&acl);
  ASSERT_EQ(aclrtSetCurrentContext(caller_ctx), ACL_SUCCESS);
  acl.set_calls_.clear();
}

}  // namespace hixl_cs_client_ub_test

}  // namespace hixl

#endif  // CANN_HIXL_TESTS_CS_HIXL_CS_CLIENT_UB_TEST_HELPERS_H_
