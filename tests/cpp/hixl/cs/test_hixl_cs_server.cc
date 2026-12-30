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
 * @file test_hixl_cs_server.cc
 * @brief HixlCS 服务端监听、初始化与消息处理用例
 */

#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <fcntl.h>
#include <unistd.h>

#include "common/scope_guard.h"
#include "cs/hixl_cs_server_test_helpers.h"

namespace hixl {

using namespace hixl_cs_server_test;

TEST_F(HixlCSTest, PlainPendingMessagesDoNotWaitForClientTable) {
  HixlCSServer server("127.0.0.1", 0U, GlobalConfig{});
  server.clients_.emplace(-1, std::make_shared<MsgReceiver>(stub_connection_));
  std::unique_lock<std::mutex> lock(server.client_mutex_);
  auto processed = std::async(std::launch::async, [&server]() { return server.ProcessPendingMsg(); });
  const auto status = processed.wait_for(std::chrono::milliseconds(kLockWaitTimeoutMs));
  lock.unlock();
  EXPECT_EQ(status, std::future_status::ready);
  EXPECT_FALSE(processed.get());
  EXPECT_EQ(server.clients_.size(), 1U);
}

TEST_F(HixlCSTest, InitializeRejectsDuplicateBuiltinProcessor) {
  for (const auto type :
       {CtrlMsgType::kMatchEndpointReq, CtrlMsgType::kCreateChannelReq, CtrlMsgType::kChannelHandshakeReq,
        CtrlMsgType::kGetRemoteMemReq, CtrlMsgType::kDestroyChannelReq}) {
    SCOPED_TRACE(static_cast<int32_t>(type));
    HixlCSServer server("127.0.0.1", 0U, GlobalConfig{});
    HIXL_MAKE_GUARD(finalize, ([&server]() { (void)server.Finalize(); }));
    ASSERT_EQ(server.RegProc(type, [](const CtrlMsgPluginPtr &, const char *, uint64_t) { return SUCCESS; }), SUCCESS);

    EXPECT_EQ(server.Initialize(default_eps.data(), 1U), PARAM_INVALID);
    EXPECT_TRUE(server.endpoint_store_.GetAllEndpointHandles().empty());
    EXPECT_EQ(server.listener_connection_, nullptr);
    EXPECT_FALSE(server.msg_handler_.running_.load());
  }
}

TEST_F(HixlCSTest, TestHixlCSServer) {
  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
  EXPECT_EQ(ret, SUCCESS);
  auto proc = [](const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len) -> Status {
    (void)connection;
    (void)msg;
    (void)msg_len;
    return 0;
  };
  ret = HixlCSServerRegProc(server_handle, static_cast<CtrlMsgType>(kCtrlMsgType), proc);
  EXPECT_EQ(ret, SUCCESS);
  CommMem mem{};
  mem.size = sizeof(int32_t);
  mem.addr = &kDeviceMems[0];
  MemHandle mem_handle = nullptr;
  ret = HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle);
  EXPECT_EQ(ret, SUCCESS);
  CommMem mem2{};
  mem2.type = COMM_MEM_TYPE_HOST;
  mem2.size = sizeof(int32_t);
  mem2.addr = &kHostMems[0];
  MemHandle mem_handle2 = nullptr;
  ret = HixlCSServerRegMem(server_handle, "a", &mem2, &mem_handle2);
  EXPECT_EQ(ret, SUCCESS);
  ret = HixlCSServerListen(server_handle, kBackLog);
  EXPECT_EQ(ret, SUCCESS);
  ret = HixlCSServerUnregMem(server_handle, mem_handle);
  EXPECT_EQ(ret, SUCCESS);
  ret = HixlCSServerUnregMem(server_handle, mem_handle2);
  EXPECT_EQ(ret, SUCCESS);
  ret = HixlCSServerDestroy(server_handle);
  EXPECT_EQ(ret, SUCCESS);
}

TEST_F(HixlCSTest, RepeatedListenPreservesSocketAndDoesNotCloseOtherFd) {
  HixlServerConfig config{};
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  HixlServerHandle server_handle = nullptr;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  HIXL_MAKE_GUARD(destroy_server, ([&server_handle]() {
                    if (server_handle != nullptr) {
                      (void)HixlCSServerDestroy(server_handle);
                    }
                  }));
  ASSERT_EQ(HixlCSServerListen(server_handle, kBackLog), SUCCESS);
  auto *server = static_cast<HixlCSServer *>(server_handle);
  const int32_t listen_fd = server->listener_connection_->Fd();

  EXPECT_EQ(HixlCSServerListen(server_handle, kBackLog), HIXL_FAILED);
  EXPECT_EQ(server->listener_connection_->Fd(), listen_fd);
  int32_t client_fd = -1;
  ASSERT_EQ(test::Connect("127.0.0.1", kPort, client_fd, 1), SUCCESS);
  (void)close(client_fd);

  const int32_t probe_fd = open("/dev/null", O_RDONLY);
  ASSERT_GE(probe_fd, 0);
  HIXL_MAKE_GUARD(close_probe, ([probe_fd]() { (void)close(probe_fd); }));
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
  server_handle = nullptr;
  EXPECT_NE(fcntl(probe_fd, F_GETFD), -1);

  CtrlMsgPlugin rebound;
  ASSERT_EQ(rebound.Initialize(), SUCCESS);
  ASSERT_EQ(rebound.Listen("127.0.0.1", kPort, kBackLog), SUCCESS);
}

TEST_F(HixlCSTest, FailedInitialListenDoesNotCloseOtherFd) {
  CtrlMsgPlugin occupied;
  ASSERT_EQ(occupied.Initialize(), SUCCESS);
  ASSERT_EQ(occupied.Listen("127.0.0.1", kPort, kBackLog), SUCCESS);
  HixlServerConfig config{};
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  HixlServerHandle server_handle = nullptr;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  HIXL_MAKE_GUARD(destroy_server, ([&server_handle]() {
                    if (server_handle != nullptr) {
                      (void)HixlCSServerDestroy(server_handle);
                    }
                  }));
  EXPECT_EQ(HixlCSServerListen(server_handle, kBackLog), HIXL_FAILED);
  EXPECT_EQ(static_cast<HixlCSServer *>(server_handle)->listener_connection_->Fd(), -1);

  const int32_t probe_fd = open("/dev/null", O_RDONLY);
  ASSERT_GE(probe_fd, 0);
  HIXL_MAKE_GUARD(close_probe, ([probe_fd]() { (void)close(probe_fd); }));
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
  server_handle = nullptr;
  EXPECT_NE(fcntl(probe_fd, F_GETFD), -1);
}

TEST_F(HixlCSTest, FailedEpollRegistrationClosesListenSocket) {
  HixlServerConfig config{};
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  HixlServerHandle server_handle = nullptr;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  HIXL_MAKE_GUARD(destroy_server, ([&server_handle]() {
                    if (server_handle != nullptr) {
                      (void)HixlCSServerDestroy(server_handle);
                    }
                  }));
  auto *server = static_cast<HixlCSServer *>(server_handle);
  server->epoll_fd_ = open("/dev/null", O_RDONLY);
  ASSERT_GE(server->epoll_fd_, 0);

  EXPECT_EQ(HixlCSServerListen(server_handle, kBackLog), HIXL_FAILED);
  EXPECT_EQ(server->listener_connection_->Fd(), -1);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
  server_handle = nullptr;

  CtrlMsgPlugin rebound;
  ASSERT_EQ(rebound.Initialize(), SUCCESS);
  ASSERT_EQ(rebound.Listen("127.0.0.1", kPort, kBackLog), SUCCESS);
}

}  // namespace hixl
