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
 * @file hixl_cs_client_ub_failure_unittest.cc
 * @brief HixlCSClient UB 设备客户端内核加载与标志创建失败路径用例
 */

#include <cstdint>
#include <cstdlib>
#include <string>
#include <tuple>
#include <cstddef>
#include <memory>
#include "depends/ascend_hal/src/ascend_hal_stub.h"
#include "cs/hixl_cs_client/hixl_cs_client_ub_test_helpers.h"

namespace hixl {

using namespace hixl_cs_client_ub_test;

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

}  // namespace hixl
