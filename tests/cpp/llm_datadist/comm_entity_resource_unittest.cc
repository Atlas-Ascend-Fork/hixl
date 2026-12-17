/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <cstdint>
#include <memory>
#include <set>
#include <utility>
#include <gtest/gtest.h>
#include "depends/ascendcl/src/ascendcl_stub.h"
#include "cache_mgr/comm_mem_manager.h"
#include "link_mgr/comm_entity.h"
#include "transfer_engine/hixl_transfer_engine.h"

namespace llm {
namespace {
class ResourceRuntimeStub : public AclRuntimeStub {
 public:
  aclError aclrtFreeHost(void *ptr) override {
    ++host_free_calls;
    return freed_.insert(ptr).second ? AclRuntimeStub::aclrtFreeHost(ptr) : ACL_SUCCESS;
  }
  aclError aclrtFree(void *ptr) override {
    ++device_free_calls;
    return freed_.insert(ptr).second ? AclRuntimeStub::aclrtFree(ptr) : ACL_SUCCESS;
  }
  uint32_t host_free_calls = 0U;
  uint32_t device_free_calls = 0U;

 private:
  std::set<void *> freed_;
};

class RegistrationEngine : public HixlTransferEngine {
 public:
  RegistrationEngine() : HixlTransferEngine(0U) {}
  ge::Status RegisterMem(void *addr, uint64_t, CommMemType, void *&handle) override {
    if (fail_registration) {
      return ge::FAILED;
    }
    handle = addr;
    return ge::SUCCESS;
  }
  ge::Status UnregisterMem(void *) override {
    return ge::SUCCESS;
  }
  bool fail_registration = false;
};

class CommEntityResourceTest : public testing::Test {
 protected:
  void SetUp() override {
    runtime_ = std::make_shared<ResourceRuntimeStub>();
    AclRuntimeStub::SetInstance(runtime_);
    ASSERT_EQ(GlobalMemManager::GetInstance().Initialize(&engine_), ge::SUCCESS);
  }
  void TearDown() override {
    GlobalMemManager::GetInstance().Finalize();
    AclRuntimeStub::Reset();
  }
  void CheckFailedRegistration(bool host) {
    engine_.fail_registration = true;
    {
      RegBufferPool pool(1U, host);
      EXPECT_NE(pool.Initialize(), ge::SUCCESS);
      EXPECT_EQ(host ? runtime_->host_free_calls : runtime_->device_free_calls, 1U);
    }
    EXPECT_EQ(host ? runtime_->host_free_calls : runtime_->device_free_calls, 1U);
  }
  RegistrationEngine engine_;
  std::shared_ptr<ResourceRuntimeStub> runtime_;
};

TEST_F(CommEntityResourceTest, FailedHostRegistrationFreesOnce) {
  CheckFailedRegistration(true);
}
TEST_F(CommEntityResourceTest, FailedDeviceRegistrationFreesOnce) {
  CheckFailedRegistration(false);
}
TEST_F(CommEntityResourceTest, NullPoolsAllowFailedInitializationAndDestruction) {
  RegBufferPool host(1U, true);
  RegBufferPool device(1U, false);
  for (const auto &pools : {std::make_pair<RegBufferPool *, RegBufferPool *>(nullptr, nullptr),
                            std::make_pair(&host, static_cast<RegBufferPool *>(nullptr)),
                            std::make_pair(static_cast<RegBufferPool *>(nullptr), &device)}) {
    EntityMemInfo info(false, pools.first, pools.second);
    EXPECT_NE(info.Initialize(), ge::SUCCESS);
  }
  EXPECT_EQ(runtime_->host_free_calls, 0U);
  EXPECT_EQ(runtime_->device_free_calls, 0U);
}
TEST_F(CommEntityResourceTest, DeviceAllocationFailureReturnsBorrowedHostBuffer) {
  RegBufferPool host(1U, true);
  RegBufferPool device(0U, false);
  ASSERT_EQ(host.Initialize(), ge::SUCCESS);
  {
    EntityMemInfo info(false, &host, &device);
    EXPECT_NE(info.Initialize(), ge::SUCCESS);
  }
  void *buffer = nullptr;
  EXPECT_EQ(host.Alloc(buffer), ge::SUCCESS);
  EXPECT_NE(buffer, nullptr);
  host.Free(buffer);
  host.Finalize();
}
TEST_F(CommEntityResourceTest, HostAllocationFailureReleasesTemporaryBuffer) {
  RegBufferPool host(0U, true);
  RegBufferPool device(0U, false);
  {
    EntityMemInfo info(false, &host, &device);
    EXPECT_NE(info.Initialize(), ge::SUCCESS);
  }
  EXPECT_EQ(runtime_->host_free_calls, 1U);
}
TEST_F(CommEntityResourceTest, SuccessfulInitializationReturnsBothPoolBuffers) {
  RegBufferPool host(1U, true);
  RegBufferPool device(1U, false);
  ASSERT_EQ(host.Initialize(), ge::SUCCESS);
  ASSERT_EQ(device.Initialize(), ge::SUCCESS);
  {
    EntityMemInfo info(false, &host, &device);
    ASSERT_EQ(info.Initialize(), ge::SUCCESS);
  }
  void *host_buffer = nullptr;
  void *device_buffer = nullptr;
  EXPECT_EQ(host.Alloc(host_buffer), ge::SUCCESS);
  EXPECT_EQ(device.Alloc(device_buffer), ge::SUCCESS);
  host.Free(host_buffer);
  device.Free(device_buffer);
  host.Finalize();
  device.Finalize();
}
}  // namespace
}  // namespace llm
