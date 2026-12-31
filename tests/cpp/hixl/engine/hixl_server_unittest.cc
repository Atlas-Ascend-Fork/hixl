/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <gtest/gtest.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <sys/socket.h>
#include <unistd.h>

#include "depends/ctrl_msg_test_helper.h"
#include "depends/hccl/src/hccl_stub.h"
#include "hccl/hccl_types.h"

#define private public
#include "engine/session/hixl_server.h"
#include "cs/hixl_cs_server.h"
#undef private
#include "hixl/hixl_types.h"
#include "common/hixl_inner_types.h"
#include "common/ctrl_msg.h"
#include "common/ctrl_msg_plugin.h"
#include "common/scope_guard.h"
#include "engine/endpoint_test_utils.h"
#include "proxy/hccp_proxy_test_helpers.h"

namespace hixl {
static constexpr uint32_t kMemAddr1 = 0x1000;
static constexpr uint32_t kMemAddr2 = 0x1080;  // Overlaps
static constexpr uint32_t kMemAddr3 = 0x1100;  // No overlap
static constexpr uint32_t kMemLen = 0x100;
static constexpr uint32_t kPort = 26390;

class HixlServerTest : public hixl::test::PlainTlsTest {
 protected:
  void SetUp() override {
    // ResolveNotifyAddress loads libra; preload the stubs so this fixture does not depend on which cases ran before.
    hccp_proxy_test::EnsureLibRaStubLoaded();
    ASSERT_NO_FATAL_FAILURE(hixl::test::PlainTlsTest::SetUp());
    EndpointConfig ep0;
    ep0.protocol = "roce";
    ep0.comm_id = "192.168.1.2";
    ep0.placement = "device";
    ep0.device_info.phy_device_id = 3;
    ep0.device_info.super_device_id = 7;
    ep0.device_info.super_pod_id = 9;
    EndpointConfig ep1;
    ep1.protocol = "roce";
    ep1.comm_id = "192.168.1.1";
    ep1.placement = "host";

    default_eps.emplace_back(ep0);
    default_eps.emplace_back(ep1);

    acl_stub_ = endpoint_test::CreateAclRuntimeStub("Ascend910_9391", 0, 3, 7, 9);
    llm::AclRuntimeStub::SetInstance(acl_stub_);

    mem_.addr = kMemAddr1;
    mem_.len = kMemLen;
  }

  void TearDown() override {
    llm::AclRuntimeStub::Reset();
  }

 private:
  HixlServer server_;
  std::vector<EndpointConfig> default_eps;
  MemDesc mem_{};
  std::string ip_ = "127.0.0.1";
  int32_t port_ = kPort;
  std::shared_ptr<endpoint_test::MockAclRuntimeStub> acl_stub_;
};

TEST_F(HixlServerTest, RegisterMemWithoutInit) {
  MemHandle handle = nullptr;
  Status ret = server_.RegisterMem(mem_, MemType::MEM_DEVICE, handle);
  EXPECT_EQ(ret, PARAM_INVALID);
}

TEST_F(HixlServerTest, FinalizeWithoutInit) {
  Status ret = server_.Finalize();
  EXPECT_EQ(ret, SUCCESS);
}

TEST_F(HixlServerTest, InitializePortZero) {
  EXPECT_EQ(server_.Initialize(ip_, 0, default_eps), SUCCESS);
  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, RegisterMemSameTwice) {
  EXPECT_EQ(server_.Initialize(ip_, port_, default_eps), SUCCESS);
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem_, MemType::MEM_DEVICE, handle1), SUCCESS);
  EXPECT_EQ(server_.RegisterMem(mem_, MemType::MEM_DEVICE, handle2), SUCCESS);
  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, RegisterMemOverlap) {
  EXPECT_EQ(server_.Initialize(ip_, port_, default_eps), SUCCESS);
  MemDesc mem1{};
  mem1.addr = kMemAddr1;
  mem1.len = kMemLen;
  MemHandle handle1 = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem1, MemType::MEM_DEVICE, handle1), SUCCESS);
  MemDesc mem2{};
  mem2.addr = kMemAddr2;
  mem2.len = kMemLen;
  MemHandle handle2 = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem2, MemType::MEM_DEVICE, handle2), PARAM_INVALID);
  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, DeregisterMemDoubleFree) {
  EXPECT_EQ(server_.Initialize(ip_, port_, default_eps), SUCCESS);
  MemHandle handle = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem_, MemType::MEM_DEVICE, handle), SUCCESS);

  MemHandle handle_copy = handle;
  EXPECT_EQ(server_.DeregisterMem(handle), SUCCESS);

  // Using the copy
  EXPECT_EQ(server_.DeregisterMem(handle_copy), SUCCESS);

  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, RegisterMemBoundary) {
  EXPECT_EQ(server_.Initialize(ip_, port_, default_eps), SUCCESS);

  MemDesc mem1{};
  mem1.addr = kMemAddr1;
  mem1.len = kMemLen;
  MemHandle handle1 = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem1, MemType::MEM_DEVICE, handle1), SUCCESS);

  MemDesc mem2{};
  mem2.addr = kMemAddr3;  // Starts exactly at end of mem1
  mem2.len = kMemLen;
  MemHandle handle2 = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem2, MemType::MEM_DEVICE, handle2), SUCCESS);

  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, RegisterMemOverlapDifferentType) {
  EXPECT_EQ(server_.Initialize(ip_, port_, default_eps), SUCCESS);

  MemDesc mem1{};
  mem1.addr = kMemAddr1;
  mem1.len = kMemLen;
  MemHandle handle1 = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem1, MemType::MEM_HOST, handle1), SUCCESS);

  MemDesc mem2{};
  mem2.addr = kMemAddr2;  // Overlaps
  mem2.len = kMemLen;
  MemHandle handle2 = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem2, MemType::MEM_DEVICE, handle2), SUCCESS);

  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, RegisterAfterFinalize) {
  EXPECT_EQ(server_.Initialize(ip_, port_, default_eps), SUCCESS);
  EXPECT_EQ(server_.Finalize(), SUCCESS);

  MemHandle handle = nullptr;
  EXPECT_NE(server_.RegisterMem(mem_, MemType::MEM_DEVICE, handle), FAILED);
}

TEST_F(HixlServerTest, NormalInitRegisterDeregisterFinalize) {
  EXPECT_EQ(server_.Initialize(ip_, port_, default_eps), SUCCESS);
  MemHandle handle = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem_, MemType::MEM_DEVICE, handle), SUCCESS);
  EXPECT_NE(handle, nullptr);
  EXPECT_EQ(server_.DeregisterMem(handle), SUCCESS);
  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, RegisterMemAddrLenOverflow) {
  EXPECT_EQ(server_.Initialize(ip_, port_, default_eps), SUCCESS);
  MemDesc mem_overflow{};
  mem_overflow.addr = std::numeric_limits<uintptr_t>::max() - 0x100;
  mem_overflow.len = 0x200;
  MemHandle handle = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem_overflow, MemType::MEM_DEVICE, handle), PARAM_INVALID);
  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, RegisterMemInvalidType) {
  EXPECT_EQ(server_.Initialize(ip_, port_, default_eps), SUCCESS);
  MemHandle handle = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem_, static_cast<MemType>(999), handle), PARAM_INVALID);
  EXPECT_TRUE(server_.handle_to_addr_.empty());
  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, InitializeHostOnlySkipsDeviceQueries) {
  std::vector<EndpointConfig> host_eps;
  EndpointConfig ep{};
  ep.protocol = "roce";
  ep.comm_id = "127.0.0.1";
  ep.placement = "host";
  host_eps.emplace_back(ep);

  EXPECT_EQ(server_.Initialize(ip_, port_, host_eps), SUCCESS);
  EXPECT_EQ(acl_stub_->get_device_calls_, 0);
  EXPECT_EQ(acl_stub_->get_phy_dev_calls_, 0);
  EXPECT_EQ(server_.Finalize(), SUCCESS);
}

TEST_F(HixlServerTest, InitializeFailsWhenDeviceEndpointHasNoLocalDeviceResource) {
  std::vector<EndpointConfig> device_eps;
  EndpointConfig ep{};
  ep.protocol = "hccs";
  ep.comm_id = "7";
  ep.placement = "device";
  device_eps.emplace_back(ep);

  EXPECT_NE(server_.Initialize(ip_, port_, device_eps), SUCCESS);
  EXPECT_EQ(acl_stub_->get_device_count_calls_, 0);
  EXPECT_EQ(acl_stub_->get_device_calls_, 0);
  EXPECT_EQ(acl_stub_->get_phy_dev_calls_, 0);
}

TEST_F(HixlServerTest, ProcessNotifyMsgEnqueuesAndAcks) {
  std::array<int32_t, 2> fds{{-1, -1}};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()), 0);
  const std::string msg = R"({"name":"n1","notify_msg":"hello"})";
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(fds[0]), msg.c_str(), msg.size()), SUCCESS);

  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(server_.GetNotifies(notifies), SUCCESS);
  ASSERT_EQ(notifies.size(), 1U);
  EXPECT_STREQ(notifies[0].name.GetString(), "n1");
  EXPECT_STREQ(notifies[0].notify_msg.GetString(), "hello");

  close(fds[0]);
  close(fds[1]);
}

TEST_F(HixlServerTest, ProcessNotifyMsgRollsBackWhenAckSendFails) {
  const std::string msg = R"({"name":"n2","notify_msg":"world"})";
  EXPECT_NE(server_.ProcessNotifyMsg(test::Connection(-1), msg.c_str(), msg.size()), SUCCESS);

  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(server_.GetNotifies(notifies), SUCCESS);
  EXPECT_TRUE(notifies.empty());
}

TEST_F(HixlServerTest, ProcessNotifyMsgRejectsInvalidJsonWithoutEnqueue) {
  const std::string msg = R"({ invalid )";
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(-1), msg.c_str(), msg.size()), PARAM_INVALID);

  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(server_.GetNotifies(notifies), SUCCESS);
  EXPECT_TRUE(notifies.empty());
}

TEST_F(HixlServerTest, ProcessNotifyMsgDoesNotEnqueueWhenQueueFull) {
  std::array<int32_t, 2> fds{{-1, -1}};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()), 0);
  server_.notify_messages_.resize(kMaxNotifyQueueSize);
  const std::string msg = R"({"name":"n3","notify_msg":"full"})";
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(fds[0]), msg.c_str(), msg.size()), RESOURCE_EXHAUSTED);

  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(server_.GetNotifies(notifies), SUCCESS);
  EXPECT_EQ(notifies.size(), kMaxNotifyQueueSize);

  close(fds[0]);
  close(fds[1]);
}

TEST_F(HixlServerTest, ProcessNotifyMsgRejectsTooLongNameWithoutEnqueue) {
  std::array<int32_t, 2> fds{{-1, -1}};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()), 0);
  const std::string name(kMaxNotifyNameLen + 1U, 'n');
  const std::string msg = std::string(R"({"name":")") + name + R"(","notify_msg":"x"})";
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(fds[0]), msg.c_str(), msg.size()), PARAM_INVALID);

  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(server_.GetNotifies(notifies), SUCCESS);
  EXPECT_TRUE(notifies.empty());

  close(fds[0]);
  close(fds[1]);
}

TEST_F(HixlServerTest, ProcessNotifyMsgRejectsTooLongMessageWithoutEnqueue) {
  std::array<int32_t, 2> fds{{-1, -1}};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()), 0);
  const std::string body(kMaxNotifyMsgLen + 1U, 'm');
  const std::string msg = std::string(R"({"name":"n4","notify_msg":")") + body + R"("})";
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(fds[0]), msg.c_str(), msg.size()), PARAM_INVALID);

  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(server_.GetNotifies(notifies), SUCCESS);
  EXPECT_TRUE(notifies.empty());

  close(fds[0]);
  close(fds[1]);
}

TEST_F(HixlServerTest, ProcessNotifyMsgRejectsDeeplyNestedJsonAndOversizedPayload) {
  std::array<int32_t, 2> fds{{-1, -1}};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds.data()), 0);
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(fds[0]), nullptr, 0U), PARAM_INVALID);

  const std::string deep_short = std::string(17U, '[') + std::string(17U, ']');
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(fds[0]), deep_short.c_str(), deep_short.size()), PARAM_INVALID);

  // Within kMaxNotifyJsonLen (16KB) so it exercises ValidateJsonNestingDepth rather than length cap.
  const std::string deep_mid = std::string(4096U, '[') + std::string(4096U, ']');
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(fds[0]), deep_mid.c_str(), deep_mid.size()), PARAM_INVALID);

  const std::string oversized(20000U, ' ');
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(fds[0]), oversized.c_str(), oversized.size()), PARAM_INVALID);

  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(server_.GetNotifies(notifies), SUCCESS);
  EXPECT_TRUE(notifies.empty());

  // Brackets and escaped quotes inside string values must NOT trip nesting depth check.
  const std::string brackets_value(17U, '[');
  const std::string valid_with_brackets =
      "{\"name\":\"" + brackets_value + "\",\"notify_msg\":\"\\\"" + std::string(17U, '{') + "]\"}";
  EXPECT_EQ(server_.ProcessNotifyMsg(test::Connection(fds[0]), valid_with_brackets.c_str(), valid_with_brackets.size()),
            SUCCESS);
  EXPECT_EQ(server_.GetNotifies(notifies), SUCCESS);
  ASSERT_EQ(notifies.size(), 1U);
  EXPECT_EQ(std::string(notifies[0].name.GetString()), brackets_value);

  close(fds[0]);
  close(fds[1]);
}

TEST_F(HixlServerTest, FinalizeClearsHandleWhenDestroyFails) {
  ASSERT_EQ(server_.Initialize(ip_, 0, default_eps), SUCCESS);
  MemHandle handle = nullptr;
  ASSERT_EQ(server_.RegisterMem(mem_, MemType::MEM_DEVICE, handle), SUCCESS);
  ASSERT_NE(handle, nullptr);

  SetNextEndpointDestroyFailure(static_cast<int32_t>(HcclResult::HCCL_E_INTERNAL));
  EXPECT_NE(server_.Finalize(), SUCCESS);
  SetNextEndpointDestroyFailure(static_cast<int32_t>(HcclResult::HCCL_SUCCESS));

  EXPECT_EQ(server_.server_handle_, nullptr);
  EXPECT_EQ(server_.Finalize(), SUCCESS);
  MemHandle next_handle = nullptr;
  EXPECT_EQ(server_.RegisterMem(mem_, MemType::MEM_DEVICE, next_handle), PARAM_INVALID);
  EXPECT_EQ(server_.DeregisterMem(handle), PARAM_INVALID);
}

namespace {
constexpr int32_t kTestGetMemInfoMsgType = 1024;

Status SendTestGetMemInfoReq(CtrlMsgPlugin &conn, uint32_t listen_port) {
  if (conn.Initialize() != SUCCESS || conn.Connect("127.0.0.1", listen_port, 1000) != SUCCESS) {
    return FAILED;
  }
  CtrlMsgHeader header{kMagicNumber, static_cast<uint64_t>(sizeof(CtrlMsgType))};
  auto req_type = static_cast<CtrlMsgType>(kTestGetMemInfoMsgType);
  if (conn.Send(&header, sizeof(header), 1000U) != SUCCESS ||
      conn.Send(&req_type, sizeof(req_type), 1000U) != SUCCESS) {
    return FAILED;
  }
  return SUCCESS;
}

bool WaitForServerFinalizing(const HixlCSServer *cs_server) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!cs_server->finalizing_.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  return cs_server->finalizing_.load(std::memory_order_acquire);
}

struct HandlerGate {
  std::promise<void> entered;
  std::promise<void> allow;
  std::shared_future<void> allow_future{allow.get_future().share()};
  std::atomic<bool> released{false};
  void Release() {
    if (!released.exchange(true)) {
      allow.set_value();
    }
  }
};
}  // namespace

TEST_F(HixlServerTest, FinalizeDoesNotDeadlockWithConcurrentGetMemInfo) {
  ASSERT_EQ(server_.Initialize(ip_, 0, default_eps, {}, true), SUCCESS);
  MemHandle handle = nullptr;
  ASSERT_EQ(server_.RegisterMem(mem_, MemType::MEM_DEVICE, handle), SUCCESS);
  uint32_t listen_port = 0U;
  ASSERT_EQ(server_.GetListenPort(listen_port), SUCCESS);
  ASSERT_GT(listen_port, 0U);
  auto *cs_server = static_cast<HixlCSServer *>(server_.server_handle_);
  ASSERT_NE(cs_server, nullptr);

  HandlerGate gate;
  auto entered_future = gate.entered.get_future();
  std::atomic<size_t> observed_mem_count{99U};
  std::atomic<size_t> observed_cs_reg_count{0U};
  std::future<Status> finalize_future;
  HIXL_MAKE_GUARD(cleanup_guard, ([&]() {
                    gate.Release();
                    if (finalize_future.valid()) {
                      (void)finalize_future.get();
                    } else {
                      (void)server_.Finalize();
                    }
                  }));

  auto cb = [&](const CtrlMsgPluginPtr &, const char *, uint64_t, bool &) {
    gate.entered.set_value();
    gate.allow_future.wait();
    {
      std::lock_guard<std::mutex> reg_lk(cs_server->reg_mutex_);
      observed_cs_reg_count.store(cs_server->reg_mems_.size(), std::memory_order_release);
    }
    observed_mem_count.store(server_.GetRegisteredMemInfo().size(), std::memory_order_release);
    return SUCCESS;
  };
  ASSERT_EQ(server_.RegisterCallbackProcessor(kTestGetMemInfoMsgType, cb), SUCCESS);

  CtrlMsgPlugin client_conn;
  ASSERT_EQ(SendTestGetMemInfoReq(client_conn, listen_port), SUCCESS);
  ASSERT_EQ(entered_future.wait_for(std::chrono::seconds(2)), std::future_status::ready);

  finalize_future = std::async(std::launch::async, [&]() { return server_.Finalize(); });
  ASSERT_TRUE(WaitForServerFinalizing(cs_server));
  gate.Release();
  ASSERT_EQ(finalize_future.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  EXPECT_EQ(finalize_future.get(), SUCCESS);
  EXPECT_EQ(observed_cs_reg_count.load(std::memory_order_acquire), 1U);
  EXPECT_EQ(observed_mem_count.load(std::memory_order_acquire), 0U);
  (void)client_conn.Close();
}
}  // namespace hixl
