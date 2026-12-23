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
#include <cstdlib>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include "ascendcl_stub.h"
#include "depends/ctrl_msg_test_helper.h"
#include "depends/hccl/src/hccl_stub.h"
#include "engine/endpoint_test_utils.h"
#include "engine/test_mmpa_utils.h"
#define private public
#define protected public
#include "cs/endpoint/hcomm_endpoint.h"
#include "cs/channel/hcomm_host_channel.h"
#include "cs/hixl_cs_server.h"
#include "cs/host_register_proxy.h"
#include "engine/session/client_manager.h"
#undef protected
#undef private
#include "cs/resource/transfer_pool.h"

namespace hixl {
namespace {
EndpointDesc MakeResourceEndpoint(bool device = false) {
  EndpointDesc desc{};
  desc.loc.locType = device ? ENDPOINT_LOC_TYPE_DEVICE : ENDPOINT_LOC_TYPE_HOST;
  desc.protocol = COMM_PROTOCOL_UBC_CTP;
  desc.commAddr.type = COMM_ADDR_TYPE_ID;
  desc.commAddr.id = 1U;
  return desc;
}

class FlagCheckingEndpoint : public HcommEndpoint {
 public:
  FlagCheckingEndpoint(bool device, void *const &owner, bool fail)
      : HcommEndpoint(MakeResourceEndpoint(device), false), owner_(owner), fail_(fail) {}
  uint32_t unreg_calls{0U};

 protected:
  HcclResult MemReg(const char *tag, const CommMem *mem, HcommMemHandle *handle) override {
    registered_addr_ = mem->addr;
    return fail_ ? HCCL_E_INTERNAL : HcommEndpoint::MemReg(tag, mem, handle);
  }
  HcclResult MemUnreg(HcommMemHandle handle) override {
    ++unreg_calls;
    EXPECT_EQ(owner_, registered_addr_);
    // The owner must retain the flag until every endpoint has unregistered it.
    if (owner_ == registered_addr_) {
      EXPECT_EQ(*static_cast<const int64_t *>(owner_), 1);
    }
    return HcommEndpoint::MemUnreg(handle);
  }

 private:
  void *const &owner_;
  bool fail_;
  void *registered_addr_{nullptr};
};
}  // namespace

class HostCompletionReservationUt : public test::PlainTlsTest {
 protected:
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(test::PlainTlsTest::SetUp());
    ResetTransferCounter();
    SetNextNbiFailure(0);
    SetNextFenceFailure(0);
    endpoint_ = std::make_unique<HcommEndpoint>(MakeResourceEndpoint(), false);
    channel_ = std::make_unique<HcommHostChannel>(*endpoint_);
    channel_->flag_queue_ = static_cast<uint64_t *>(calloc(1U, sizeof(uint64_t)));
    ASSERT_NE(channel_->flag_queue_, nullptr);
    channel_->available_indices_ = {0U};
    channel_->live_handles_ = {nullptr};
    channel_->top_index_ = 1U;
    channel_->remote_trans_flag_.addr = &remote_flag_;
    desc_.local_buf = &local_;
    desc_.remote_buf = &remote_;
    desc_.len = sizeof(local_);
  }
  void TearDown() override {
    channel_.reset();
    ResetTransferCounter();
    SetNextNbiFailure(0);
    SetNextFenceFailure(0);
  }
  uint64_t local_{7U};
  uint64_t remote_{0U};
  uint64_t remote_flag_{1U};
  HixlOneSideOpDesc desc_{};
  std::unique_ptr<HcommEndpoint> endpoint_;
  std::unique_ptr<HcommHostChannel> channel_;
};

TEST_F(HostCompletionReservationUt, ExhaustionDoesNotSubmitReadOrWrite) {
  channel_->top_index_ = 0U;
  for (const bool is_get : {false, true}) {
    void *handle = nullptr;
    EXPECT_EQ(channel_->DoBatchTransferAsync(is_get, &desc_, 1U, &handle), RESOURCE_EXHAUSTED);
    EXPECT_EQ(handle, nullptr);
  }
  EXPECT_EQ(GetNbiCallCount(), 0U);
  EXPECT_EQ(GetFenceCallCount(), 0U);
  EXPECT_EQ(local_, 7U);
  EXPECT_EQ(remote_, 0U);
}

TEST_F(HostCompletionReservationUt, SubmissionFailureReturnsReservedFlag) {
  SetNextNbiFailure(HCCL_E_INTERNAL);
  void *handle = nullptr;
  EXPECT_NE(channel_->DoBatchTransferAsync(false, &desc_, 1U, &handle), SUCCESS);
  EXPECT_EQ(handle, nullptr);
  EXPECT_EQ(channel_->top_index_, 1U);
  EXPECT_EQ(channel_->live_handles_[0], nullptr);
  EXPECT_EQ(remote_, 0U);
  ASSERT_EQ(channel_->DoBatchTransferAsync(false, &desc_, 1U, &handle), SUCCESS);
  EXPECT_EQ(remote_, local_);
  ASSERT_NE(handle, nullptr);
  EXPECT_EQ(channel_->ReleaseCompleteHandle(static_cast<CompleteHandleInfo *>(handle)), SUCCESS);
  EXPECT_EQ(channel_->top_index_, 1U);
}

TEST_F(HostCompletionReservationUt, FenceFailureReturnsReservedFlag) {
  SetNextFenceFailure(HCCL_E_INTERNAL);
  void *handle = nullptr;
  EXPECT_NE(channel_->DoBatchTransferAsync(false, &desc_, 1U, &handle), SUCCESS);
  EXPECT_EQ(handle, nullptr);
  EXPECT_EQ(channel_->top_index_, 1U);
  EXPECT_EQ(channel_->live_handles_[0], nullptr);
}

class ServerFlagOwnershipUt : public test::PlainTlsTest {
 protected:
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(test::PlainTlsTest::SetUp());
    llm::AclRuntimeStub::Reset();
    ResetMemRegRecord();
  }
  void TearDown() override {
    hixl_test::ResetSysApiHooks();
    ResetMemRegRecord();
    llm::AclRuntimeStub::Reset();
  }
  void VerifyRegistration(bool device, bool fail_second) {
    HixlCSServer server("127.0.0.1", 0U, GlobalConfig{});
    void *const &owner = device ? server.dev_trans_flag_ : server.host_trans_flag_;
    auto first = std::make_shared<FlagCheckingEndpoint>(device, owner, false);
    auto second = std::make_shared<FlagCheckingEndpoint>(device, owner, fail_second);
    ASSERT_EQ(first->Initialize(), SUCCESS);
    ASSERT_EQ(second->Initialize(), SUCCESS);
    server.endpoint_store_.endpoints_[first->GetHandle()] = first;
    server.endpoint_store_.endpoints_[second->GetHandle()] = second;
    const std::vector<EndpointPtr> endpoints{first, second};
    const Status ret =
        device ? server.RegisterDeviceFlagMemory(endpoints) : server.RegisterHostTransFinishedFlag(endpoints);
    EXPECT_EQ(ret == SUCCESS, !fail_second);
    EXPECT_NE(owner, nullptr);
    EXPECT_EQ(first->unreg_calls, 0U);
    EXPECT_EQ(server.Finalize(), SUCCESS);
    EXPECT_EQ(owner, nullptr);
    EXPECT_EQ(first->unreg_calls, 1U);
    EXPECT_EQ(second->unreg_calls, fail_second ? 0U : 1U);
    EXPECT_EQ(server.Finalize(), SUCCESS);
    EXPECT_EQ(first->unreg_calls, 1U);
  }
};

TEST_F(ServerFlagOwnershipUt, HostRegistrationFailureRetainsFlagUntilEndpointCleanup) {
  VerifyRegistration(false, true);
}
TEST_F(ServerFlagOwnershipUt, DeviceRegistrationFailureRetainsFlagUntilEndpointCleanup) {
  VerifyRegistration(true, true);
}
TEST_F(ServerFlagOwnershipUt, HostSuccessUnregistersBeforeFreeingFlag) {
  VerifyRegistration(false, false);
}
TEST_F(ServerFlagOwnershipUt, DeviceSuccessUnregistersBeforeFreeingFlag) {
  VerifyRegistration(true, false);
}

TEST_F(ServerFlagOwnershipUt, InitializeFailureCleansRegisteredHostFlags) {
  HixlCSServer server("127.0.0.1", 0U, GlobalConfig{});
  EndpointDesc endpoints[] = {MakeResourceEndpoint(), MakeResourceEndpoint()};
  endpoints[1].commAddr.id = 2U;
  SetMemRegFailureOnCall(2U, HCCL_E_INTERNAL);
  EXPECT_NE(server.Initialize(endpoints, 2U), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  EXPECT_EQ(server.host_trans_flag_, nullptr);
  EXPECT_TRUE(server.endpoint_store_.GetAllEndpointHandles().empty());
  EXPECT_EQ(server.Finalize(), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
}

TEST_F(ServerFlagOwnershipUt, InitializeFailureCleansDeviceFlagsBeforePoolContext) {
  // TransferPool accepts device IDs in [0, 32); use a non-default device for this rollback test.
  constexpr int32_t kDeviceId = 7;
  auto runtime = endpoint_test::CreateAclRuntimeStub("Ascend910B1", kDeviceId, 0, 9, 8);
  llm::AclRuntimeStub::SetInstance(runtime);
  hixl_test::InstallSysApiHooks(std::make_shared<test::KernelJsonMmpaStub>());
  GlobalConfig config;
  ASSERT_EQ(GlobalConfig::Parse(R"({"comm_resource_config.max_active_channels":1})", config), SUCCESS);
  HixlCSServer server("127.0.0.1", 0U, config);
  EndpointDesc endpoints[] = {MakeResourceEndpoint(true), MakeResourceEndpoint(true)};
  // HCCS still uses the pool, but does not need external notify-address discovery.
  endpoints[0].protocol = COMM_PROTOCOL_HCCS;
  endpoints[1].protocol = COMM_PROTOCOL_HCCS;
  endpoints[1].commAddr.id = 2U;
  SetMemRegFailureOnCall(2U, HCCL_E_INTERNAL);
  EXPECT_NE(server.Initialize(endpoints, 2U), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  EXPECT_EQ(server.dev_trans_flag_, nullptr);
  EXPECT_EQ(server.dev_flag_context_, nullptr);
  EXPECT_EQ(server.device_id_, -1);
  auto *pool = TransferPool::GetInstance(kDeviceId);
  ASSERT_NE(pool, nullptr);
  EXPECT_FALSE(pool->IsInitialized());
  EXPECT_EQ(server.Finalize(), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
}

class FailingHostUnregisterStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtHostUnregister(void *ptr) override {
    if (fail_unregister) {
      return ACL_ERROR_RT_INTERNAL_ERROR;
    }
    return llm::AclRuntimeStub::aclrtHostUnregister(ptr);
  }
  bool fail_unregister{true};
};

TEST_F(ServerFlagOwnershipUt, DeregisterMemErasesHandleBeforeHostUnregisterFailure) {
  auto stub = std::make_shared<FailingHostUnregisterStub>();
  llm::AclRuntimeStub::SetInstance(stub);

  constexpr int32_t kTestDevPhyId = 6;
  EndpointDesc desc = MakeResourceEndpoint(true);
  desc.loc.device.devPhyId = kTestDevPhyId;
  HcommEndpoint endpoint(desc, true);
  ASSERT_EQ(endpoint.Initialize(), SUCCESS);

  uint64_t host_buf = 0U;
  CommMem mem = {COMM_MEM_TYPE_HOST, &host_buf, sizeof(host_buf)};
  MemHandle mem_handle = nullptr;
  ASSERT_EQ(endpoint.RegisterMem("host_mem", mem, mem_handle), SUCCESS);
  ASSERT_NE(mem_handle, nullptr);

  EXPECT_NE(endpoint.DeregisterMem(mem_handle), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  HixlMemDesc mem_desc{};
  EXPECT_EQ(endpoint.GetMemDesc(mem_handle, mem_desc), PARAM_INVALID);
  EXPECT_NE(endpoint.DeregisterMem(mem_handle), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);

  stub->fail_unregister = false;
  EXPECT_EQ(endpoint.DeregisterMem(mem_handle), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  void *retrieved_dev_addr = nullptr;
  EXPECT_NE(HostRegisterProxy::GetRegisteredDeviceAddrByDev(kTestDevPhyId, &host_buf, retrieved_dev_addr), SUCCESS);
  EXPECT_EQ(endpoint.Finalize(), SUCCESS);
}

TEST_F(ServerFlagOwnershipUt, FinalizePropagatesPendingHostUnregisterFailureAndRetriesCleanup) {
  auto stub = std::make_shared<FailingHostUnregisterStub>();
  llm::AclRuntimeStub::SetInstance(stub);

  constexpr int32_t kTestDevPhyId = 7;
  EndpointDesc desc = MakeResourceEndpoint(true);
  desc.loc.device.devPhyId = kTestDevPhyId;
  HcommEndpoint endpoint(desc, true);
  ASSERT_EQ(endpoint.Initialize(), SUCCESS);

  uint64_t host_buf = 0U;
  CommMem mem = {COMM_MEM_TYPE_HOST, &host_buf, sizeof(host_buf)};
  MemHandle mem_handle = nullptr;
  ASSERT_EQ(endpoint.RegisterMem("host_mem", mem, mem_handle), SUCCESS);
  ASSERT_NE(mem_handle, nullptr);

  EXPECT_NE(endpoint.DeregisterMem(mem_handle), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  EXPECT_NE(endpoint.Finalize(), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);

  stub->fail_unregister = false;
  EXPECT_EQ(endpoint.Finalize(), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  void *retrieved_dev_addr = nullptr;
  EXPECT_NE(HostRegisterProxy::GetRegisteredDeviceAddrByDev(kTestDevPhyId, &host_buf, retrieved_dev_addr), SUCCESS);
}

TEST_F(ServerFlagOwnershipUt, FinalizeRetriesRegisteredHostMemAndPropagatesFailure) {
  auto stub = std::make_shared<FailingHostUnregisterStub>();
  llm::AclRuntimeStub::SetInstance(stub);

  constexpr int32_t kTestDevPhyId = 8;
  EndpointDesc desc = MakeResourceEndpoint(true);
  desc.loc.device.devPhyId = kTestDevPhyId;
  HcommEndpoint endpoint(desc, true);
  ASSERT_EQ(endpoint.Initialize(), SUCCESS);

  uint64_t host_buf = 0U;
  CommMem mem = {COMM_MEM_TYPE_HOST, &host_buf, sizeof(host_buf)};
  MemHandle mem_handle = nullptr;
  ASSERT_EQ(endpoint.RegisterMem("host_mem", mem, mem_handle), SUCCESS);
  ASSERT_NE(mem_handle, nullptr);

  EXPECT_NE(endpoint.Finalize(), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  void *retrieved_dev_addr = nullptr;
  EXPECT_EQ(HostRegisterProxy::GetRegisteredDeviceAddrByDev(kTestDevPhyId, &host_buf, retrieved_dev_addr), SUCCESS);
  EXPECT_NE(retrieved_dev_addr, nullptr);

  stub->fail_unregister = false;
  EXPECT_EQ(endpoint.Finalize(), SUCCESS);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  EXPECT_NE(HostRegisterProxy::GetRegisteredDeviceAddrByDev(kTestDevPhyId, &host_buf, retrieved_dev_addr), SUCCESS);
}

TEST(ClientMutexLifetimeUt, UnusedMutexExpiresAndItsEntryIsPruned) {
  ClientManager manager;
  const std::string remote = "127.0.0.1:26300";
  auto mutex = manager.GetClientMutex(remote);
  std::weak_ptr<std::mutex> lifetime = mutex;
  EXPECT_EQ(manager.DestroyClient(remote), NOT_CONNECTED);
  EXPECT_EQ(manager.GetClientMutex(remote), mutex);
  mutex.reset();
  EXPECT_TRUE(lifetime.expired());
  auto next_mutex = manager.GetClientMutex("127.0.0.1:26301");
  EXPECT_EQ(manager.client_mutexes_.count(remote), 0U);
  EXPECT_EQ(manager.client_mutexes_.size(), 1U);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST(ClientMutexLifetimeUt, CleanupKeepsActiveMutexIdentity) {
  ClientManager manager;
  const std::string active_remote = "127.0.0.1:26300";
  auto active = manager.GetClientMutex(active_remote);
  std::weak_ptr<std::mutex> expired = manager.GetClientMutex("127.0.0.1:26301");
  EXPECT_TRUE(expired.expired());
  auto next = manager.GetClientMutex("127.0.0.1:26302");
  EXPECT_EQ(manager.client_mutexes_.count("127.0.0.1:26301"), 0U);
  EXPECT_EQ(manager.GetClientMutex(active_remote), active);
  EXPECT_EQ(manager.client_mutexes_.size(), 2U);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST(ClientMutexLifetimeUt, DistinctRemoteHistoryDoesNotAccumulate) {
  ClientManager manager;
  for (uint32_t i = 0U; i < 32U; ++i) {
    const auto remote = "remote-" + std::to_string(i);
    std::weak_ptr<std::mutex> lifetime = manager.GetClientMutex(remote);
    EXPECT_TRUE(lifetime.expired());
    EXPECT_EQ(manager.client_mutexes_.size(), 1U);
  }
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST(ClientMutexLifetimeUt, ReservationRetainsMutexUntilUnlock) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false), SUCCESS);
  const std::string remote = "127.0.0.1:26300";
  std::weak_ptr<std::mutex> lifetime;
  {
    ClientManager::ClientLock lock;
    ClientPtr client;
    bool reserved = false;
    ASSERT_EQ(manager.ReserveChannelSlot(remote, lock, client, reserved), SUCCESS);
    EXPECT_TRUE(lock.guard.owns_lock());
    lifetime = lock.owner;
    EXPECT_FALSE(lifetime.expired());
    EXPECT_EQ(manager.GetClientMutex(remote), lock.owner);
  }
  EXPECT_TRUE(lifetime.expired());
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST(ClientMutexLifetimeUt, ReservationReleasesOldLockBeforeReplacingOwner) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false), SUCCESS);
  ClientManager::ClientLock lock;
  ClientPtr client;
  bool reserved = false;
  ASSERT_EQ(manager.ReserveChannelSlot("remote-first", lock, client, reserved), SUCCESS);
  std::weak_ptr<std::mutex> first = lock.owner;
  // Reusing the outputs must unlock the old mutex before dropping its final owner.
  ASSERT_EQ(manager.ReserveChannelSlot("remote-second", lock, client, reserved), SUCCESS);
  EXPECT_TRUE(first.expired());
  EXPECT_TRUE(lock.guard.owns_lock());
  EXPECT_EQ(manager.GetClientMutex("remote-second"), lock.owner);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST(ClientMutexLifetimeUt, ReconnectCannotBypassExistingMutexHolder) {
  ClientManager manager;
  const std::string remote = "127.0.0.1:26300";
  auto existing_mutex = manager.GetClientMutex(remote);
  EXPECT_EQ(manager.DestroyClient(remote), NOT_CONNECTED);
  std::promise<void> locked;
  std::promise<void> release;
  auto released = release.get_future();
  std::thread waiter([&]() {
    std::lock_guard<std::mutex> lock(*existing_mutex);
    locked.set_value();
    released.wait();
  });
  locked.get_future().wait();
  auto reconnect_mutex = manager.GetClientMutex(remote);
  const bool bypassed = reconnect_mutex->try_lock();
  if (bypassed) {
    reconnect_mutex->unlock();
  }
  release.set_value();
  waiter.join();
  EXPECT_FALSE(bypassed);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}
}  // namespace hixl
