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
 * @file test_hixl_cs_server_connect.cc
 * @brief HixlCS 服务端客户端建链、断连清理与通道销毁用例
 */

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "common/scope_guard.h"
#include "cs/hixl_cs_server_test_helpers.h"

namespace hixl {

using namespace hixl_cs_server_test;

TEST_F(HixlCSTest, ChannelIndicesAreSharedAcrossServerLifetimes) {
  uint64_t previous = 0U;
  bool have_previous = false;
  for (uint32_t lifetime = 0U; lifetime < 2U; ++lifetime) {
    HixlServerConfig config{};
    HixlServerHandle handle = nullptr;
    HixlServerDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = kPort;  // Reuse this fixture's reserved port after server destruction.
    desc.endpoint_list = default_eps.data();
    desc.endpoint_list_num = default_eps.size();
    ASSERT_EQ(HixlCSServerCreate(&desc, &config, &handle), SUCCESS);
    HIXL_MAKE_GUARD(server_cleanup, [&] { (void)HixlCSServerDestroy(handle); });
    ASSERT_EQ(HixlCSServerListen(handle, kBackLog), SUCCESS);
    int32_t fd = -1;
    ASSERT_EQ(test::Connect("127.0.0.1", kPort, fd, 1), SUCCESS);
    HIXL_MAKE_GUARD(connection_cleanup, [&] { (void)close(fd); });
    for (uint32_t request = 0U; request < 2U; ++request) {
      SendMatchEndpointReq(fd);
      MatchEndpointResp response{};
      GetMatchEndpointResp(fd, response);
      if (have_previous) {
        EXPECT_EQ(response.channel_index, previous + 1U);
      }
      previous = response.channel_index;
      have_previous = true;
    }
  }
}

TEST_F(HixlCSTest, ChannelNameUsesActualControlListenPort) {
  HixlServerConfig config{};
  config.global_resource_config = R"({"comm_resource_config.listen_port":65535})";
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = 0U;
  desc.endpoint_list = default_eps.data();
  desc.endpoint_list_num = default_eps.size();
  HixlServerHandle handle = nullptr;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &handle), SUCCESS);
  HIXL_MAKE_GUARD(server_cleanup, [&] { (void)HixlCSServerDestroy(handle); });
  auto *server = static_cast<HixlCSServer *>(handle);
  ASSERT_EQ(HixlCSServerListen(handle, kBackLog), SUCCESS);
  ASSERT_NE(server->port_, 0U);
  int32_t fd = -1;
  ASSERT_EQ(test::Connect("127.0.0.1", server->port_, fd, 1), SUCCESS);
  HIXL_MAKE_GUARD(connection_cleanup, [&] { (void)close(fd); });
  SendMatchEndpointReq(fd);
  MatchEndpointResp response{};
  GetMatchEndpointResp(fd, response);
  EXPECT_EQ(response.port, kConfiguredListenPort);
  SendCreateChannelReq(fd, response.dst_ep_handle, response.channel_index);
  CreateChannelResp created{};
  GetCreateChannelResp(fd, created);
  HcommChannelDesc channel{};
  ASSERT_TRUE(GetLastChannelCreateDesc(&channel));
  ASSERT_NE(channel.channelName, nullptr);
  const std::string name = channel.channelName;
  const std::string suffix = "_" + std::to_string(kConfiguredListenPort) + "_" + std::to_string(server->port_) + "_" +
                             std::to_string(response.channel_index);
  ASSERT_GE(name.size(), suffix.size());
  EXPECT_EQ(name.substr(name.size() - suffix.size()), suffix);
}

TEST_F(HixlCSTest, TestHixlCSClient2Server) {
  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
  EXPECT_EQ(ret, SUCCESS);
  CommMem mem{};
  mem.size = sizeof(int32_t);
  mem.addr = &kDeviceMems[0];
  MemHandle mem_handle = nullptr;
  ret = HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle);
  EXPECT_EQ(ret, SUCCESS);
  ret = HixlCSServerListen(server_handle, kBackLog);
  EXPECT_EQ(ret, SUCCESS);

  int32_t client_fd = -1;
  ret = test::Connect("127.0.0.1", kPort, client_fd, 1);
  EXPECT_EQ(ret, SUCCESS);
  SendMatchEndpointReq(client_fd);
  MatchEndpointResp match_resp{};
  GetMatchEndpointResp(client_fd, match_resp);
  SendGetRemoteMemReq(client_fd, match_resp.dst_ep_handle);
  RecvGetRemoteMemRespDrain(client_fd);
  SendCreateChannelReq(client_fd, match_resp.dst_ep_handle, match_resp.channel_index);
  CreateChannelResp resp_body{};
  GetCreateChannelResp(client_fd, resp_body);
  EXPECT_EQ(GetLastChannelSqDepth(), 64U);
  EXPECT_EQ(GetLastChannelScqDepth(), 64U);
  SendGetRemoteMemReq(client_fd, match_resp.dst_ep_handle);
  std::this_thread::sleep_for(std::chrono::milliseconds(kTimeSleepMs));
  // 没有读取缓冲区数据，测试server recv报错场景
  (void)close(client_fd);

  ret = HixlCSServerUnregMem(server_handle, mem_handle);
  EXPECT_EQ(ret, SUCCESS);
  ret = HixlCSServerDestroy(server_handle);
  EXPECT_EQ(ret, SUCCESS);
}

// qos=0xFF（kQosUnset，表示qos未配置不下发）应被server放行
TEST_F(HixlCSTest, TestHixlCSServerCreateChannelQosUnsetAccepted) {
  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
  EXPECT_EQ(ret, SUCCESS);
  ret = HixlCSServerListen(server_handle, kBackLog);
  EXPECT_EQ(ret, SUCCESS);

  int32_t client_fd = -1;
  ret = test::Connect("127.0.0.1", kPort, client_fd, 1);
  EXPECT_EQ(ret, SUCCESS);
  SendMatchEndpointReq(client_fd);
  MatchEndpointResp match_resp{};
  GetMatchEndpointResp(client_fd, match_resp);
  SendGetRemoteMemReq(client_fd, match_resp.dst_ep_handle);
  RecvGetRemoteMemRespDrain(client_fd);
  SendCreateChannelReq(client_fd, match_resp.dst_ep_handle, match_resp.channel_index, kQosUnset);
  CreateChannelResp resp_body{};
  GetCreateChannelResp(client_fd, resp_body);
  (void)close(client_fd);
  ret = HixlCSServerDestroy(server_handle);
  EXPECT_EQ(ret, SUCCESS);
}

// qos超出[0,7]有效范围（且非kQosUnset）应被server拒绝
TEST_F(HixlCSTest, TestHixlCSServerCreateChannelQosInvalidRejected) {
  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
  EXPECT_EQ(ret, SUCCESS);
  ret = HixlCSServerListen(server_handle, kBackLog);
  EXPECT_EQ(ret, SUCCESS);

  int32_t client_fd = -1;
  ret = test::Connect("127.0.0.1", kPort, client_fd, 1);
  EXPECT_EQ(ret, SUCCESS);
  SendMatchEndpointReq(client_fd);
  MatchEndpointResp match_resp{};
  GetMatchEndpointResp(client_fd, match_resp);
  SendGetRemoteMemReq(client_fd, match_resp.dst_ep_handle);
  RecvGetRemoteMemRespDrain(client_fd);
  SendCreateChannelReq(client_fd, match_resp.dst_ep_handle, match_resp.channel_index, kQosMax + 1U);
  CreateChannelResp resp_body{};
  RecvCreateChannelRespRaw(client_fd, resp_body);
  EXPECT_NE(resp_body.result, SUCCESS);
  (void)close(client_fd);
  ret = HixlCSServerDestroy(server_handle);
  EXPECT_EQ(ret, SUCCESS);
}

TEST_F(HixlCSTest, CleanupClientSetsContextOnThreadWithoutDevice) {
  ASSERT_NO_FATAL_FAILURE(CheckCleanupClientContext(nullptr, true));
}

TEST_F(HixlCSTest, CleanupClientRestoresPreviousContext) {
  aclrtContext previous = nullptr;
  ASSERT_EQ(aclrtCreateContext(&previous, 1), ACL_SUCCESS);
  ASSERT_NO_FATAL_FAILURE(CheckCleanupClientContext(previous, true));
  EXPECT_EQ(aclrtDestroyContext(previous), ACL_SUCCESS);
}

TEST_F(HixlCSTest, CleanupClientHostEndpointNeedsNoContext) {
  ASSERT_NO_FATAL_FAILURE(CheckCleanupClientContext(nullptr, false));
}

TEST_F(HixlCSTest, TestHixlCSServerDisconnectionCleanup) {
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  // 添加要捕获的日志模式
  log_capture->AddCapturePattern("[HixlServer] detected client disconnect event");
  log_capture->AddCapturePattern("[HixlServer] client disconnected");
  llm::SlogStub::SetInstance(log_capture);

  HixlServerHandle server_handle = nullptr;
  int32_t client_fd = -1;
  SetupServerAndSendMatchReq(server_handle, client_fd);

  MatchEndpointResp match_resp{};
  GetMatchEndpointResp(client_fd, match_resp);
  SendGetRemoteMemReq(client_fd, match_resp.dst_ep_handle);
  RecvGetRemoteMemRespDrain(client_fd);
  SendCreateChannelReq(client_fd, match_resp.dst_ep_handle, match_resp.channel_index);
  CreateChannelResp resp_body{};
  GetCreateChannelResp(client_fd, resp_body);

  (void)close(client_fd);

  // 等待所有预期的日志模式被捕获
  EXPECT_TRUE(log_capture->WaitForAllPatternsCaptured(kCaptureLogTimeoutMs));

  // 验证 CleanupClient 函数被执行（通过日志捕获）
  EXPECT_TRUE(log_capture->IsPatternCaptured("[HixlServer] detected client disconnect event"))
      << "Client disconnect event was not detected";
  EXPECT_TRUE(log_capture->IsPatternCaptured("[HixlServer] client disconnected"))
      << "CleanupClient was not called after client disconnection";
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
  // 恢复默认的 SlogStub，避免影响其他测试用例
  llm::SlogStub::SetInstance(nullptr);
}

TEST_F(HixlCSTest, TestHixlCSServerInvalidHeaderCleanup) {
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  log_capture->AddCapturePattern("[HixlServer] client disconnected");
  llm::SlogStub::SetInstance(log_capture);

  HixlServerHandle server_handle = nullptr;
  int32_t client_fd = -1;
  SetupServerAndSendMatchReq(server_handle, client_fd);

  MatchEndpointResp match_resp{};
  GetMatchEndpointResp(client_fd, match_resp);

  CtrlMsgHeader invalid_header{};
  invalid_header.magic = 0U;
  invalid_header.body_size = sizeof(CtrlMsgType);
  ASSERT_EQ(test::Connection(client_fd)->Send(&invalid_header, static_cast<uint64_t>(sizeof(invalid_header))), SUCCESS);

  EXPECT_TRUE(log_capture->WaitForAllPatternsCaptured(kCaptureLogTimeoutMs));
  timeval timeout{};
  timeout.tv_sec = 1;
  timeout.tv_usec = 0;
  ASSERT_EQ(setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)), 0);
  char buf = 0;
  EXPECT_EQ(recv(client_fd, &buf, sizeof(buf), 0), 0);

  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
  (void)close(client_fd);
  llm::SlogStub::SetInstance(nullptr);
}

TEST_F(HixlCSTest, FinalizeClosesConnectedClientSockets) {
  HixlServerHandle server_handle = nullptr;
  int32_t client_fd = -1;
  SetupServerAndSendMatchReq(server_handle, client_fd);
  MatchEndpointResp match_resp{};
  GetMatchEndpointResp(client_fd, match_resp);

  auto *server = static_cast<HixlCSServer *>(server_handle);
  ASSERT_FALSE(server->clients_.empty());
  EXPECT_EQ(server->clients_.begin()->first, server->clients_.begin()->second->Connection()->Fd());
  EXPECT_EQ(server->Finalize(), SUCCESS);
  EXPECT_TRUE(server->clients_.empty());

  timeval timeout{};
  timeout.tv_sec = 1;
  timeout.tv_usec = 0;
  EXPECT_EQ(setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)), 0);
  char buf = 0;
  const ssize_t n = recv(client_fd, &buf, 1, 0);
  EXPECT_EQ(n, 0);

  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
  (void)close(client_fd);
}

TEST_F(HixlCSTest, CloseAllClientsHandlesAlreadyClosedFd) {
  HixlServerConfig config{};
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = 0U;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  HixlServerHandle server_handle = nullptr;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  auto *server = static_cast<HixlCSServer *>(server_handle);
  int32_t closed_fd = socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(closed_fd, 0);
  ASSERT_EQ(close(closed_fd), 0);
  auto connection = test::Connection(-1);
  server->clients_[connection->Fd()] = std::make_shared<MsgReceiver>(connection);
  server->CloseAllClients();
  EXPECT_TRUE(server->clients_.empty());
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

// DestroyChannel 应在 chn_mutex_ 临界区内仅摘除表项，耗时的 channel 销毁在锁外执行
TEST_F(HixlCSTest, DestroyChannelReleasesChnMutexDuringEndpointDestroy) {
  HixlServerHandle server_handle = nullptr;
  ASSERT_NO_FATAL_FAILURE(CreateExportServer(server_handle));
  auto *server = static_cast<HixlCSServer *>(server_handle);

  auto handles = server->endpoint_store_.GetAllEndpointHandles();
  ASSERT_FALSE(handles.empty());
  auto ep = server->endpoint_store_.GetEndpoint(handles[0]);
  ASSERT_NE(ep, nullptr);
  ChannelDesc chn_desc{};
  chn_desc.remote_endpoint = default_eps[1];
  chn_desc.channel_type = ChannelType::kServer;
  chn_desc.channel_index = 1UL;
  ChannelHandle channel_handle = 0UL;
  ASSERT_EQ(ep->CreateChannel(chn_desc, channel_handle, kRecvTimeoutMs), SUCCESS);
  EndpointChannelInfo info{};
  info.endpoint_handle = handles[0];
  info.channel_handle = channel_handle;
  server->channels_[stub_connection_] = info;

  // 持有 endpoint::mutex_ 使 Endpoint::DestroyChannel 阻塞，用于观察此刻 chn_mutex_ 是否已释放
  std::unique_lock<std::mutex> ep_lock(ep->mutex_);
  Status destroy_ret = FAILED;
  std::thread worker(
      [&destroy_ret, server, this]() { destroy_ret = server->DestroyChannel(stub_connection_, nullptr, 0UL); });
  bool entry_erased = false;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kLockWaitTimeoutMs);
  while (std::chrono::steady_clock::now() < deadline) {
    if (server->chn_mutex_.try_lock()) {
      entry_erased = server->channels_.find(stub_connection_) == server->channels_.end();
      server->chn_mutex_.unlock();
    }
    if (entry_erased) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(kTimeSleepMs));
  }
  // worker 仍阻塞在销毁调用上，chn_mutex_ 必须可获取，否则说明销毁仍在临界区内
  EXPECT_TRUE(entry_erased) << "channel entry was not erased before the blocking destroy";
  bool chn_lock_free = server->chn_mutex_.try_lock();
  EXPECT_TRUE(chn_lock_free) << "chn_mutex_ is still held while destroying channel";
  if (chn_lock_free) {
    server->chn_mutex_.unlock();
  }
  ep_lock.unlock();
  worker.join();
  EXPECT_EQ(destroy_ret, SUCCESS);
  EXPECT_TRUE(server->channels_.empty());
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

// endpoint 已不存在时仍应摘除表项并返回 SUCCESS，不能残留孤儿表项
TEST_F(HixlCSTest, DestroyChannelErasesEntryWhenEndpointMissing) {
  HixlServerConfig config{};
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = 0U;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  HixlServerHandle server_handle = nullptr;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  auto *server = static_cast<HixlCSServer *>(server_handle);
  EndpointChannelInfo info{};
  info.endpoint_handle = reinterpret_cast<EndpointHandle>(0xDEADBEEFUL);
  info.channel_handle = 0x1234UL;
  server->channels_[stub_connection_] = info;

  EXPECT_EQ(server->DestroyChannel(stub_connection_, nullptr, 0UL), SUCCESS);
  EXPECT_TRUE(server->channels_.empty());
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

// fd 无对应表项时为 no-op
TEST_F(HixlCSTest, DestroyChannelUnknownFdIsNoOp) {
  HixlServerConfig config{};
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = 0U;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  HixlServerHandle server_handle = nullptr;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  auto *server = static_cast<HixlCSServer *>(server_handle);

  EXPECT_EQ(server->DestroyChannel(stub_connection_, nullptr, 0UL), SUCCESS);
  EXPECT_TRUE(server->channels_.empty());
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

}  // namespace hixl
