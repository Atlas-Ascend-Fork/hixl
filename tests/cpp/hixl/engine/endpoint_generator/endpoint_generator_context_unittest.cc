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
 * @file endpoint_generator_context_unittest.cc
 * @brief EndpointGenerator 运行时上下文与设备信息填充用例
 */

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <vector>
#include <cstdint>

#define private public
#undef private
#include "engine/session/connect_pool_executor.h"
#include "engine/endpoint_generator/endpoint_generator_test_helpers.h"

namespace hixl {

using namespace endpoint_generator_test;

namespace {
void ExpectCreateContextCalls(const std::shared_ptr<MockLocCommResAclRuntimeStub> &acl_stub) {
  EXPECT_EQ(acl_stub->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub->get_device_calls_, 1);
  EXPECT_EQ(acl_stub->create_context_calls_, 1);
  EXPECT_EQ(acl_stub->get_current_context_calls_, 1);
  EXPECT_EQ(acl_stub->set_current_context_calls_, 2);
  EXPECT_EQ(acl_stub->destroy_context_calls_, 0);
}
}  // namespace

TEST_F(EndpointGeneratorUTest, PopulateLocalDeviceInfoSkipsInvalidAclServerId) {
  acl_stub_->soc_name_ = "Ascend910_9391";
  acl_stub_->super_pod_server_id_ = 65535;

  std::string local_comm_res = BuildSingleEndpointLocalCommRes("sp_v3", kProtocolHccs, "3", kPlacementDevice);
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(BuildEndpointListFromLocalCommRes(local_comm_res, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].device_info.server_id, -1);
}

TEST_F(EndpointGeneratorUTest, PopulateLocalDeviceInfoToleratesAclServerIdQueryFailure) {
  acl_stub_->soc_name_ = "Ascend910_9391";
  acl_stub_->super_pod_server_id_failed_ = true;

  std::string local_comm_res = BuildSingleEndpointLocalCommRes("sp_v3", kProtocolHccs, "3", kPlacementDevice);
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(BuildEndpointListFromLocalCommRes(local_comm_res, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].device_info.server_id, -1);
  EXPECT_EQ(endpoint_list[0].device_info.super_pod_id, 8);
}

TEST_F(EndpointGeneratorUTest, PopulateLocalDeviceInfoKeepsServerIdUnsetForGen1) {
  acl_stub_->soc_name_ = "Ascend910B4-1";

  std::string local_comm_res = BuildSingleEndpointLocalCommRes("1.2.3.4", kProtocolHccs, "3", kPlacementDevice);
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(BuildEndpointListFromLocalCommRes(local_comm_res, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);
  EXPECT_EQ(endpoint_list[0].device_info.server_id, -1);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextSkipsContextRuntimeWhenNoDevice) {
  acl_stub_->device_count_ = 0;

  OptionalAclrtContext context;
  EXPECT_EQ(context.GetCurrentContext(), SUCCESS);
  EXPECT_EQ(context.SetCurrentContext(), SUCCESS);
  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_current_context_calls_, 0);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 0);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextCapturesAndSetsContextWhenDeviceExists) {
  acl_stub_->device_count_ = 1;

  OptionalAclrtContext context;
  EXPECT_EQ(context.GetCurrentContext(), SUCCESS);
  EXPECT_EQ(context.SetCurrentContext(), SUCCESS);
  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_current_context_calls_, 1);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 1);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextGetCurrentContextKeepsExistingContext) {
  acl_stub_->device_count_ = 1;

  OptionalAclrtContext context;
  EXPECT_EQ(context.GetCurrentContext(), SUCCESS);
  EXPECT_EQ(context.GetCurrentContext(), SUCCESS);
  EXPECT_EQ(context.SetCurrentContext(), SUCCESS);

  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_current_context_calls_, 1);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 1);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextCreateContextSkipsRuntimeWhenNoDevice) {
  acl_stub_->device_count_ = 0;

  OptionalAclrtContext context;
  EXPECT_EQ(context.CreateContext(), SUCCESS);
  EXPECT_EQ(context.SetCurrentContext(), SUCCESS);
  context.DestroyContext();

  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_device_calls_, 0);
  EXPECT_EQ(acl_stub_->create_context_calls_, 0);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 0);
  EXPECT_EQ(acl_stub_->destroy_context_calls_, 0);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextCreateContextOwnsAndDestroysContextWhenDeviceExists) {
  acl_stub_->device_count_ = 1;

  {
    OptionalAclrtContext context;
    EXPECT_EQ(context.CreateContext(), SUCCESS);
    EXPECT_EQ(context.SetCurrentContext(), SUCCESS);

    ExpectCreateContextCalls(acl_stub_);
  }

  EXPECT_EQ(acl_stub_->destroy_context_calls_, 1);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextCreateContextRestoresCallerCurrentContext) {
  acl_stub_->device_count_ = 1;
  auto *const user_context = reinterpret_cast<aclrtContext>(static_cast<uintptr_t>(0xACEU));
  acl_stub_->current_context_ = user_context;

  {
    OptionalAclrtContext context;
    EXPECT_EQ(context.CreateContext(), SUCCESS);

    aclrtContext current_context = nullptr;
    EXPECT_EQ(aclrtGetCurrentContext(&current_context), ACL_SUCCESS);
    EXPECT_EQ(current_context, user_context);
  }

  EXPECT_EQ(acl_stub_->get_current_context_calls_, 2);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 1);
  EXPECT_EQ(acl_stub_->destroy_context_calls_, 1);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextCreateThenGetCurrentKeepsOwnedContext) {
  acl_stub_->device_count_ = 1;

  {
    OptionalAclrtContext context;
    EXPECT_EQ(context.CreateContext(), SUCCESS);
    EXPECT_EQ(context.GetCurrentContext(), SUCCESS);
    EXPECT_EQ(context.SetCurrentContext(), SUCCESS);

    ExpectCreateContextCalls(acl_stub_);
  }

  EXPECT_EQ(acl_stub_->destroy_context_calls_, 1);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextDestroyContextDoesNotDestroyBorrowedCurrentContext) {
  acl_stub_->device_count_ = 1;

  OptionalAclrtContext context;
  EXPECT_EQ(context.GetCurrentContext(), SUCCESS);
  EXPECT_EQ(context.SetCurrentContext(), SUCCESS);
  context.DestroyContext();

  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_current_context_calls_, 1);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 1);
  EXPECT_EQ(acl_stub_->destroy_context_calls_, 0);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextGetContextGuardSkipsRuntimeWhenNoContext) {
  OptionalAclrtContext context;

  auto guard = context.GetContextGuard();

  EXPECT_EQ(guard, nullptr);
  EXPECT_EQ(acl_stub_->get_current_context_calls_, 0);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 0);
}

TEST_F(EndpointGeneratorUTest, OptionalAclrtContextGetContextGuardSwitchesAndRestoresWhenContextExists) {
  acl_stub_->device_count_ = 1;

  OptionalAclrtContext context;
  EXPECT_EQ(context.CreateContext(), SUCCESS);
  {
    auto guard = context.GetContextGuard();
    EXPECT_NE(guard, nullptr);
  }

  EXPECT_EQ(acl_stub_->get_current_context_calls_, 2);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 3);
}

TEST_F(EndpointGeneratorUTest, TemporaryRtContextKeepsNullContextRestoreSemanticsByDefault) {
  { TemporaryRtContext context(nullptr); }

  EXPECT_EQ(acl_stub_->get_current_context_calls_, 1);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 1);
}

TEST_F(EndpointGeneratorUTest, ConnectPoolExecutorSkipsContextRuntimeWhenNoDevice) {
  acl_stub_->device_count_ = 0;

  HixlOptions options;
  ConnectPoolExecutor executor;
  ASSERT_EQ(executor.Initialize(options), SUCCESS);
  std::promise<void> done;
  auto future = done.get_future();
  ASSERT_EQ(executor.Submit([&done]() { done.set_value(); }, AscendString("127.0.0.1:26000"), true), SUCCESS);
  ASSERT_EQ(future.wait_for(std::chrono::seconds(1)), std::future_status::ready);
  executor.Shutdown();

  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_current_context_calls_, 0);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, 0);
}

TEST_F(EndpointGeneratorUTest, ConnectPoolExecutorCapturesAndSetsContextWhenDeviceExists) {
  acl_stub_->device_count_ = 1;

  HixlOptions options;
  ConnectPoolExecutor executor;
  ASSERT_EQ(executor.Initialize(options), SUCCESS);
  std::promise<void> done;
  auto future = done.get_future();
  ASSERT_EQ(executor.Submit([&done]() { done.set_value(); }, AscendString("127.0.0.1:26000"), true), SUCCESS);
  ASSERT_EQ(future.wait_for(std::chrono::seconds(1)), std::future_status::ready);
  executor.Shutdown();

  EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub_->get_current_context_calls_, 1);
  EXPECT_GT(acl_stub_->set_current_context_calls_, 0);
}

TEST_F(EndpointGeneratorUTest, ConnectPoolExecutorRepeatedShutdownThenSubmitFails) {
  acl_stub_->device_count_ = 0;

  HixlOptions options;
  ConnectPoolExecutor executor;
  ASSERT_EQ(executor.Initialize(options), SUCCESS);
  executor.Shutdown();
  executor.Shutdown();

  EXPECT_EQ(executor.Submit([]() {}, AscendString("127.0.0.1:26000"), true), FAILED);
}

}  // namespace hixl
