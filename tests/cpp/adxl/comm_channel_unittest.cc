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
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <fcntl.h>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "common/scope_guard.h"
#include "depends/ctrl_msg_test_helper.h"

#include "depends/llm_datadist/src/data_cache_engine_test_helper.h"

#define private public
#include "adxl/comm_channel.h"
#undef private

namespace adxl {
namespace {

class UnbindFailureHcclApiStub final : public llm::HcclApiStub {
 public:
  HcclResult HcclCommUnbindMem(HcclComm comm, void *mem_handle) override {
    (void)comm;
    (void)mem_handle;
    ++unbind_count;
    return HCCL_E_TIMEOUT;
  }

  HcclResult HcclCommDestroy(HcclComm comm) override {
    (void)comm;
    ++destroy_count;
    return HCCL_SUCCESS;
  }

  int unbind_count = 0;
  int destroy_count = 0;
};

class CommChannelFinalizeUnitTest : public hixl::test::PlainTlsTest {
 protected:
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(hixl::test::PlainTlsTest::SetUp());
    llm::MockMmpaForHcclApi::Install();
    ASSERT_EQ(llm::CommAdapter::GetInstance().Initialize(), ge::SUCCESS);
  }

  void TearDown() override {
    llm::CommAdapter::GetInstance().Finalize();
    llm::MockMmpaForHcclApi::Reset();
  }
};

TEST_F(CommChannelFinalizeUnitTest, FinalizeCleansLocalResourcesWhenUnbindFails) {
  int socket_fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, socket_fds), 0);

  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kClient;
  channel_info.channel_id = "comm_channel_finalize_test";
  auto channel = std::make_shared<CommChannel>(channel_info);
  channel->channel_info_.comm = reinterpret_cast<HcclComm>(0x1);
  channel->channel_info_.registered_mems.emplace(reinterpret_cast<MemHandle>(0x2), nullptr);
  channel->connection_ = hixl::CtrlMsgPluginTestAccess::Own(socket_fds[0]);
  channel->with_heartbeat_.store(true, std::memory_order_release);
  channel->disconnect_flag_.store(true, std::memory_order_release);
  channel->transfer_count_.store(3, std::memory_order_release);
  channel->notify_messages_.emplace_back();

  auto hccl_stub = std::make_unique<UnbindFailureHcclApiStub>();
  auto *hccl_stub_ptr = hccl_stub.get();
  llm::HcclApiStub::SetStub(std::move(hccl_stub));

  EXPECT_EQ(channel->Finalize(), FAILED);
  EXPECT_EQ(hccl_stub_ptr->unbind_count, 1);
  EXPECT_EQ(hccl_stub_ptr->destroy_count, 1);
  EXPECT_TRUE(channel->IsFinalized());
  EXPECT_EQ(channel->GetFd(), -1);
  EXPECT_FALSE(channel->with_heartbeat_.load(std::memory_order_acquire));
  EXPECT_FALSE(channel->IsDisconnecting());
  EXPECT_EQ(channel->GetTransferCount(), 0);
  EXPECT_TRUE(channel->notify_messages_.empty());
  EXPECT_EQ(channel->channel_info_.comm, nullptr);

  errno = 0;
  EXPECT_EQ(fcntl(socket_fds[0], F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
  socket_fds[0] = -1;
  close(socket_fds[1]);
}

ChannelPtr CreateHeartbeatTestChannel(const char *channel_id, int &peer_fd) {
  peer_fd = -1;
  int socket_fds[2] = {-1, -1};
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, socket_fds) != 0) {
    return nullptr;
  }
  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kClient;
  channel_info.channel_id = channel_id;
  auto channel = std::make_shared<CommChannel>(channel_info);
  auto conn = hixl::CtrlMsgPluginTestAccess::Own(socket_fds[0]);
  if (conn == nullptr || channel->SetSocketNonBlocking(conn) != SUCCESS) {
    (void)close(socket_fds[1]);
    return nullptr;
  }
  peer_fd = socket_fds[1];
  return channel;
}

TEST_F(CommChannelFinalizeUnitTest, SendHeartBeatSkipsCallbackAfterStopHeartbeatAndFailsWithoutConnection) {
  int peer_fd = -1;
  auto channel = CreateHeartbeatTestChannel("comm_channel_heartbeat_test", peer_fd);
  ASSERT_NE(channel, nullptr);
  hixl::ScopeGuard close_peer([&peer_fd]() {
    if (peer_fd >= 0) {
      (void)close(peer_fd);
    }
  });

  int callback_calls = 0;
  auto count_cb = [&callback_calls](const hixl::CtrlMsgPluginPtr &) {
    ++callback_calls;
    return SUCCESS;
  };
  EXPECT_EQ(channel->SendHeartBeat(count_cb), SUCCESS);
  EXPECT_EQ(callback_calls, 1);

  channel->StopHeartbeat();
  EXPECT_EQ(channel->SendHeartBeat(count_cb), SUCCESS);
  EXPECT_EQ(callback_calls, 1);

  // With heartbeat enabled but connection detached/null, SendHeartBeat must return FAILED without calling func.
  channel->connection_.reset();
  channel->with_heartbeat_.store(true, std::memory_order_release);
  EXPECT_EQ(channel->SendHeartBeat(count_cb), FAILED);
  EXPECT_EQ(callback_calls, 1);
}

struct HeartbeatGate {
  std::mutex mu;
  std::condition_variable cv;
  bool entered = false;
  bool release = false;

  void WaitEntered() {
    std::unique_lock<std::mutex> lk(mu);
    cv.wait(lk, [this]() { return entered; });
  }

  void SignalRelease() {
    {
      std::lock_guard<std::mutex> lk(mu);
      release = true;
    }
    cv.notify_one();
  }

  void EnterAndWait() {
    {
      std::lock_guard<std::mutex> lk(mu);
      entered = true;
    }
    cv.notify_one();
    std::unique_lock<std::mutex> lk(mu);
    cv.wait(lk, [this]() { return release; });
  }
};

TEST_F(CommChannelFinalizeUnitTest, StopHeartbeatSerializesWithInFlightSendHeartBeat) {
  int peer_fd = -1;
  auto channel = CreateHeartbeatTestChannel("comm_channel_heartbeat_concurrency_test", peer_fd);
  ASSERT_NE(channel, nullptr);
  hixl::ScopeGuard close_peer([&peer_fd]() { (void)close(peer_fd); });

  HeartbeatGate gate;
  std::atomic<bool> stop_done{false};
  std::thread sender([&]() {
    EXPECT_EQ(channel->SendHeartBeat([&](const hixl::CtrlMsgPluginPtr &) {
      gate.EnterAndWait();
      EXPECT_FALSE(stop_done.load(std::memory_order_acquire));
      return SUCCESS;
    }),
              SUCCESS);
  });

  gate.WaitEntered();
  std::thread stopper([&]() {
    channel->StopHeartbeat();
    stop_done.store(true, std::memory_order_release);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  EXPECT_FALSE(stop_done.load(std::memory_order_acquire));
  gate.SignalRelease();
  sender.join();
  stopper.join();
  EXPECT_TRUE(stop_done.load(std::memory_order_acquire));

  int late_calls = 0;
  EXPECT_EQ(channel->SendHeartBeat([&late_calls](const hixl::CtrlMsgPluginPtr &) {
    ++late_calls;
    return SUCCESS;
  }),
            SUCCESS);
  EXPECT_EQ(late_calls, 0);
}

class PrepareFailureHcclApiStub final : public llm::HcclApiStub {
 public:
  HcclResult HcclCommInitClusterInfoMem(const char *cluster, uint32_t rank, HcclCommConfig *config,
                                        HcclComm *comm) override {
    (void)cluster;
    (void)rank;
    (void)config;
    *comm = reinterpret_cast<HcclComm>(0x1);
    return HCCL_SUCCESS;
  }

  HcclResult HcclCommBindMem(HcclComm comm, void *mem_handle) override {
    (void)comm;
    bound_handles.push_back(mem_handle);
    return HCCL_SUCCESS;
  }

  HcclResult HcclCommPrepare(HcclComm comm, HcclPrepareConfig *prepare_config, int32_t timeout) override {
    (void)comm;
    (void)prepare_config;
    (void)timeout;
    return HCCL_E_TIMEOUT;
  }

  HcclResult HcclCommUnbindMem(HcclComm comm, void *mem_handle) override {
    unbind_comms.push_back(comm);
    unbound_handles.push_back(mem_handle);
    return comm == nullptr ? HCCL_E_PARA : HCCL_SUCCESS;
  }

  HcclResult HcclCommDestroy(HcclComm comm) override {
    destroy_comms.push_back(comm);
    return comm == nullptr ? HCCL_E_PARA : HCCL_SUCCESS;
  }

  std::vector<void *> bound_handles;
  std::vector<HcclComm> unbind_comms;
  std::vector<void *> unbound_handles;
  std::vector<HcclComm> destroy_comms;
};

TEST_F(CommChannelFinalizeUnitTest, InitializeFailureClearsCommAndSubsequentFinalizeSkipsHcclTeardown) {
  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kClient;
  channel_info.channel_id = "comm_channel_init_fail_test";
  channel_info.rank_table = "{}";
  channel_info.timeout_sec = 1;
  auto channel = std::make_shared<CommChannel>(channel_info);
  const auto handle1 = reinterpret_cast<MemHandle>(0x10);
  const auto handle2 = reinterpret_cast<MemHandle>(0x20);
  channel->channel_info_.registered_mems.emplace(handle1, nullptr);
  channel->channel_info_.registered_mems.emplace(handle2, nullptr);

  auto hccl_stub = std::make_unique<PrepareFailureHcclApiStub>();
  auto *hccl_stub_ptr = hccl_stub.get();
  llm::HcclApiStub::SetStub(std::move(hccl_stub));

  EXPECT_EQ(channel->Initialize(), TIMEOUT);
  EXPECT_EQ(channel->channel_info_.comm, nullptr);
  EXPECT_EQ(hccl_stub_ptr->bound_handles.size(), 2U);
  EXPECT_EQ(hccl_stub_ptr->unbound_handles.size(), 2U);
  EXPECT_EQ(hccl_stub_ptr->destroy_comms.size(), 1U);

  // Finalize after a failed Initialize must not unbind or destroy the already-destroyed comm.
  EXPECT_EQ(channel->Finalize(), SUCCESS);
  EXPECT_EQ(hccl_stub_ptr->unbound_handles.size(), 2U);
  EXPECT_EQ(hccl_stub_ptr->destroy_comms.size(), 1U);
}

TEST_F(CommChannelFinalizeUnitTest, FinalizeSkipsUnbindWhenCommIsAlreadyNull) {
  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kClient;
  channel_info.channel_id = "comm_channel_repeat_finalize_test";
  auto channel = std::make_shared<CommChannel>(channel_info);
  channel->channel_info_.comm = reinterpret_cast<HcclComm>(0x1);
  channel->channel_info_.registered_mems.emplace(reinterpret_cast<MemHandle>(0x2), nullptr);

  auto hccl_stub = std::make_unique<PrepareFailureHcclApiStub>();
  auto *hccl_stub_ptr = hccl_stub.get();
  llm::HcclApiStub::SetStub(std::move(hccl_stub));

  EXPECT_EQ(channel->Finalize(), SUCCESS);
  EXPECT_EQ(hccl_stub_ptr->unbind_comms.size(), 1U);
  EXPECT_EQ(hccl_stub_ptr->destroy_comms.size(), 1U);
  EXPECT_EQ(channel->channel_info_.comm, nullptr);

  // Second Finalize must skip HCCL teardown instead of calling DlHcclCommUnbindMem(nullptr, handle).
  EXPECT_EQ(channel->Finalize(), SUCCESS);
  EXPECT_EQ(hccl_stub_ptr->unbind_comms.size(), 1U);
  EXPECT_EQ(hccl_stub_ptr->destroy_comms.size(), 1U);
}
}  // namespace
}  // namespace adxl
