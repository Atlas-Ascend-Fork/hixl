/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <algorithm>
#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <sys/socket.h>
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <array>
#include <memory>
#include <chrono>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <atomic>
#include "nlohmann/json.hpp"
#include "ascendcl_stub.h"
#include "cs/message/conn_msg_handler.h"
#include "cs/host_roce/host_roce_channel.h"
#include "cs/host_roce/host_roce_handshake.h"
#include "cs/host_roce/host_roce_qos.h"
#include "cs/hixl_cs_server.h"
#include "cs/hixl_cs_client.h"
#include "common/scope_guard.h"
#include "depends/host_roce_test_helper.h"
#include "depends/ctrl_msg_test_helper.h"
#include "depends/hccl/src/hccl_stub.h"
#include "slog_stub.h"
#include "cs/host_roce/host_roce_test_helpers.h"

namespace hixl {

using namespace host_roce_test;

namespace {
TEST(HostRoceWireUt, VersionAndBoundsAreStrict) {
  HostRoceHandshake in;
  in.step = HostRoceHandshakeStep::kPrepare;
  in.index = 0x0102030405060708ULL;
  in.peer.mtu = 6;
  auto bytes = EncodeHostRoceHandshake(in);
  ASSERT_EQ(bytes.size(), 128U);
  EXPECT_EQ(bytes[12], 1);
  EXPECT_EQ(bytes[19], 8);
  HostRoceHandshake out;
  ASSERT_EQ(DecodeHostRoceHandshake(bytes.data(), bytes.size(), out), SUCCESS);
  EXPECT_EQ(out.step, HostRoceHandshakeStep::kPrepare);
  EXPECT_EQ(out.index, in.index);
  EXPECT_EQ(out.peer.mtu, 6U);
  in.step = HostRoceHandshakeStep::kReady;
  in.peer.has_feature = true;
  in.peer.more = true;
  bytes = EncodeHostRoceHandshake(in);
  ASSERT_EQ(DecodeHostRoceHandshake(bytes.data(), bytes.size(), out), SUCCESS);
  EXPECT_EQ(out.step, HostRoceHandshakeStep::kReady);
  EXPECT_TRUE(out.peer.has_feature);
  EXPECT_TRUE(out.peer.more);
  bytes[7] = 2;
  EXPECT_EQ(DecodeHostRoceHandshake(bytes.data(), bytes.size(), out), PARAM_INVALID);
  bytes = EncodeHostRoceHandshake(in);
  bytes[11] = 9;
  EXPECT_EQ(DecodeHostRoceHandshake(bytes.data(), bytes.size(), out), PARAM_INVALID);
  EXPECT_EQ(DecodeHostRoceHandshake(nullptr, 128U, out), PARAM_INVALID);
  EXPECT_FALSE(HostRoceContains(UINT64_MAX - 1, 8, UINT64_MAX - 1, 1));
  EXPECT_FALSE(HostRoceContains(100, 10, 109, 2));
  EXPECT_TRUE(HostRoceContains(100, 10, 110, 0));
  HostRoceMemDesc mem;
  bytes = EncodeHostRoceMem({100, 10, 1, 2, COMM_MEM_TYPE_HOST});
  EXPECT_EQ(bytes.size(), 44);
  EXPECT_EQ(DecodeHostRoceMem(bytes.data(), bytes.size(), mem), SUCCESS);
  EXPECT_EQ(DecodeHostRoceMem(bytes.data(), bytes.size() - 1, mem), PARAM_INVALID);
}
TEST_F(HostRoceUt, OneQpPerChannelAndPlaneStaysFixed) {
  EXPECT_NE(dynamic_cast<HostRoceEndpoint *>(ep.get()), nullptr);
  for (uint32_t i = 0; i < 9; ++i) {
    auto channel = NewChannel();
    Ready(channel);
    ASSERT_NE(channel, nullptr);
    EXPECT_EQ(channel->LocalPeer().plane, i % 4);
    EXPECT_EQ(channel->SetPeer(channel->LocalPeer()), PARAM_INVALID);
    EXPECT_EQ(channel->LocalPeer().plane, i % 4);
    EXPECT_EQ(ep->DestroyChannel(channel->GetHandle()), SUCCESS);
  }
  EXPECT_EQ(verbs->created, 9);
  EXPECT_EQ(verbs->stopped, 9);
}
TEST_F(HostRoceUt, FailedQpSetupRetainsTeardownError) {
  HostRoceChannel channel(*ep);
  const ChannelContext context{ep.get(), -1, &transfer_config, &transfer_store, true};
  ASSERT_EQ(channel.Initialize(context), SUCCESS);
  ChannelDesc desc{};
  desc.remote_endpoint = NativeEndpoint("127.0.0.2");
  verbs->create_qp_result = FAILED;
  verbs->stop_result = UNSUPPORTED;
  EXPECT_EQ(channel.Connect(desc, 1000), FAILED);
  EXPECT_EQ(channel.Disconnect(), UNSUPPORTED);
  EXPECT_EQ(verbs->created.load(), 1U);
  EXPECT_EQ(verbs->stopped.load(), 0U);
}
TEST_F(HostRoceUt, EndpointPassesNumericIpv4AndIpv6AddressesToVerbs) {
  const auto ipv4 = NativeEndpoint("10.1.0.122");
  auto ipv6 = NativeEndpoint();
  ipv6.commAddr.type = COMM_ADDR_TYPE_IP_V6;
  ASSERT_EQ(inet_pton(AF_INET6, "2001:0db8:0:0:0:0:0:0122", &ipv6.commAddr.addr6), 1);
  for (const auto &desc : {ipv4, ipv6}) {
    auto endpoint = Endpoint::Create(desc, NativeConfig());
    ASSERT_NE(endpoint, nullptr);
    ASSERT_EQ(endpoint->Initialize(), SUCCESS);
    EXPECT_EQ(endpoint->Finalize(), SUCCESS);
  }
  EXPECT_EQ(verbs->devices.count("10.1.0.122"), 1);
  EXPECT_EQ(verbs->devices.count("2001:db8::122"), 1);
}
#if defined(__linux__)
TEST_F(HostRoceUt, NativeVerbsRejectsDisplayAddressesBeforeDeviceDiscovery) {
  SetHostRoceVerbsForTest(nullptr);
  ScopeGuard restore([&] { SetHostRoceVerbsForTest(verbs); });
  auto native = GetHostRoceVerbs();
  std::shared_ptr<HostRoceDevice> device;
  for (const char *ip : {"IPv4:10.1.0.122", "IPv6:2001:db8::122", "10.1.0.1.122", ""})
    EXPECT_EQ(native->Open(ip, device), PARAM_INVALID);
  EXPECT_EQ(device, nullptr);
}
#endif
TEST_F(HostRoceUt, StandardNicAndPlaneCapabilityMismatch) {
  auto channel = NewChannel();
  ASSERT_NE(channel, nullptr);
  auto peer = channel->LocalPeer();
  peer.plane_count = 2;
  EXPECT_EQ(channel->SetPeer(peer), PARAM_INVALID);
  EXPECT_EQ(channel->MarkReady(), FAILED);
  verbs->planes = 0;
  auto standard = Endpoint::Create(NativeEndpoint("127.0.0.3"), NativeConfig());
  ASSERT_EQ(standard->Initialize(), SUCCESS);
  ChannelDesc desc{};
  desc.remote_endpoint = NativeEndpoint();
  ChannelHandle handle = 0;
  ASSERT_EQ(standard->CreateChannel(desc, handle, 1000), SUCCESS);
  auto q = std::dynamic_pointer_cast<HostRoceChannel>(standard->GetChannel(handle));
  Ready(q);
  EXPECT_EQ(q->LocalPeer().plane, kHostRoceNoPlane);
  EXPECT_EQ(standard->Finalize(), SUCCESS);
}
TEST_F(HostRoceUt, ConcurrentChannelsShareNicRoundRobin) {
  std::vector<uint32_t> planes(32);
  std::vector<std::thread> threads;
  for (size_t i = 0; i < planes.size(); ++i) {
    threads.emplace_back([&, i] {
      auto channel = NewChannel();
      ASSERT_NE(channel, nullptr);
      planes[i] = channel->LocalPeer().plane;
    });
  }
  for (auto &thread : threads) thread.join();
  std::sort(planes.begin(), planes.end());
  for (size_t i = 0; i < planes.size(); ++i) EXPECT_EQ(planes[i], i / 8);
  EXPECT_EQ(verbs->created, planes.size());
}
TEST_F(HostRoceUt, ExpiredPartialHandshakeDestroysPreparedQp) {
  HixlCSServer server("127.0.0.1", 26597, NativeConfig());
  auto desc = NativeEndpoint("127.0.0.2");
  ASSERT_EQ(server.Initialize(&desc, 1), SUCCESS);
  ScopeGuard cleanup([&] { (void)server.Finalize(); });
  ASSERT_EQ(server.Listen(8), SUCCESS);
  auto connection = std::make_shared<CtrlMsgPlugin>();
  ASSERT_EQ(connection->Initialize(), SUCCESS);
  ASSERT_EQ(connection->Connect("127.0.0.1", 26597, 1000), SUCCESS);
  ASSERT_EQ(ConnMsgHandler::SendMatchEndpointRequest(connection, desc), SUCCESS);
  uint64_t remote_ep_handle = 0U;
  uint32_t remote_port = 0U;
  uint64_t channel_index = 0U;
  ASSERT_EQ(ConnMsgHandler::RecvMatchEndpointResponse(connection, remote_ep_handle, remote_port, channel_index, 1000),
            SUCCESS);
  CreateChannelReq create_req{desc, remote_ep_handle, 0U, 0U, 0U, 0U, channel_index, kQosUnset, 1000U};
  ASSERT_EQ(ConnMsgHandler::SendCreateChannelRequest(connection, create_req), SUCCESS);
  ASSERT_EQ(ConnMsgHandler::RecvCreateChannelResponse(connection, 1000), SUCCESS);
  {
    std::lock_guard<std::mutex> lock(server.chn_mutex_);
    ASSERT_EQ(server.channel_handshake_deadlines_.size(), 1U);
    EXPECT_EQ(server.pending_channel_handshakes_.load(), 1U);
    server.channel_handshake_deadlines_.begin()->second = std::chrono::steady_clock::now() - std::chrono::seconds(1);
  }
  server.ExpireHandshakes();
  EXPECT_EQ(server.pending_channel_handshakes_.load(), 0U);
  for (int i = 0; i < 100 && verbs->stopped == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  EXPECT_EQ(verbs->stopped, 1);
}
TEST_F(HostRoceUt, DuplicateCreateChannelRejectedBeforeCreatingQp) {
  constexpr uint32_t kPort = 26671;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  auto desc = NativeEndpoint("127.0.0.2");
  ASSERT_EQ(server.Initialize(&desc, 1), SUCCESS);
  ScopeGuard cleanup([&] { (void)server.Finalize(); });
  ASSERT_EQ(server.Listen(8), SUCCESS);
  auto connection = std::make_shared<CtrlMsgPlugin>();
  ASSERT_EQ(connection->Initialize(), SUCCESS);
  ASSERT_EQ(connection->Connect("127.0.0.1", kPort, 1000), SUCCESS);
  ASSERT_EQ(ConnMsgHandler::SendMatchEndpointRequest(connection, desc), SUCCESS);
  uint64_t remote_ep_handle = 0U;
  uint32_t remote_port = 0U;
  uint64_t channel_index = 0U;
  ASSERT_EQ(ConnMsgHandler::RecvMatchEndpointResponse(connection, remote_ep_handle, remote_port, channel_index, 1000),
            SUCCESS);
  CreateChannelReq create_req{desc, remote_ep_handle, 0U, 0U, 0U, 0U, channel_index, kQosUnset, 1000U};
  ASSERT_EQ(ConnMsgHandler::SendCreateChannelRequest(connection, create_req), SUCCESS);
  ASSERT_EQ(ConnMsgHandler::RecvCreateChannelResponse(connection, 1000), SUCCESS);
  const uint32_t created_after_first = verbs->created.load();
  EXPECT_EQ(created_after_first, 1U);
  ASSERT_EQ(ConnMsgHandler::SendCreateChannelRequest(connection, create_req), SUCCESS);
  EXPECT_NE(ConnMsgHandler::RecvCreateChannelResponse(connection, 1000), SUCCESS);
  EXPECT_EQ(verbs->created.load(), created_after_first);
}
TEST_F(HostRoceUt, CreateChannelAtHandshakeLimitRejectedBeforeCreatingQp) {
  constexpr uint32_t kPort = 26672;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  auto desc = NativeEndpoint("127.0.0.2");
  ASSERT_EQ(server.Initialize(&desc, 1), SUCCESS);
  ScopeGuard cleanup([&] { (void)server.Finalize(); });
  ASSERT_EQ(server.Listen(8), SUCCESS);
  auto connection = std::make_shared<CtrlMsgPlugin>();
  ASSERT_EQ(connection->Initialize(), SUCCESS);
  ASSERT_EQ(connection->Connect("127.0.0.1", kPort, 1000), SUCCESS);
  ASSERT_EQ(ConnMsgHandler::SendMatchEndpointRequest(connection, desc), SUCCESS);
  uint64_t remote_ep_handle = 0U;
  uint32_t remote_port = 0U;
  uint64_t channel_index = 0U;
  ASSERT_EQ(ConnMsgHandler::RecvMatchEndpointResponse(connection, remote_ep_handle, remote_port, channel_index, 1000),
            SUCCESS);
  {
    std::lock_guard<std::mutex> lock(server.chn_mutex_);
    const auto future = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    for (size_t i = 0; i < HixlCSServer::kMaxPendingHandshakes; ++i) {
      server.channel_handshake_deadlines_[std::make_shared<CtrlMsgPlugin>()] = future;
    }
    server.pending_channel_handshakes_.store(server.channel_handshake_deadlines_.size(), std::memory_order_release);
  }
  CreateChannelReq create_req{desc, remote_ep_handle, 0U, 0U, 0U, 0U, channel_index, kQosUnset, 1000U};
  ASSERT_EQ(ConnMsgHandler::SendCreateChannelRequest(connection, create_req), SUCCESS);
  EXPECT_NE(ConnMsgHandler::RecvCreateChannelResponse(connection, 1000), SUCCESS);
  EXPECT_EQ(verbs->created.load(), 0U);
}
TEST_F(HostRoceUt, CreateChannelFailureRollsBackReservedHandshakeSlot) {
  constexpr uint32_t kPort = 26673;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  auto desc = NativeEndpoint("127.0.0.2");
  ASSERT_EQ(server.Initialize(&desc, 1), SUCCESS);
  ScopeGuard cleanup([&] { (void)server.Finalize(); });
  ASSERT_EQ(server.Listen(8), SUCCESS);
  auto connection = std::make_shared<CtrlMsgPlugin>();
  ASSERT_EQ(connection->Initialize(), SUCCESS);
  ASSERT_EQ(connection->Connect("127.0.0.1", kPort, 1000), SUCCESS);
  ASSERT_EQ(ConnMsgHandler::SendMatchEndpointRequest(connection, desc), SUCCESS);
  uint64_t remote_ep_handle = 0U;
  uint32_t remote_port = 0U;
  uint64_t channel_index = 0U;
  ASSERT_EQ(ConnMsgHandler::RecvMatchEndpointResponse(connection, remote_ep_handle, remote_port, channel_index, 1000),
            SUCCESS);
  verbs->create_qp_result = FAILED;
  CreateChannelReq create_req{desc, remote_ep_handle, 0U, 0U, 0U, 0U, channel_index, kQosUnset, 1000U};
  ASSERT_EQ(ConnMsgHandler::SendCreateChannelRequest(connection, create_req), SUCCESS);
  EXPECT_NE(ConnMsgHandler::RecvCreateChannelResponse(connection, 1000), SUCCESS);
  std::lock_guard<std::mutex> lock(server.chn_mutex_);
  EXPECT_TRUE(server.channel_handshake_deadlines_.empty());
  EXPECT_EQ(server.pending_channel_handshakes_.load(), 0U);
}
TEST_F(HostRoceUt, HandshakeBeforeCreateChannelIsRejected) {
  HixlCSServer server("127.0.0.1", 26598, NativeConfig());
  auto desc = NativeEndpoint("127.0.0.2");
  ASSERT_EQ(server.Initialize(&desc, 1), SUCCESS);
  ScopeGuard cleanup([&] { (void)server.Finalize(); });
  ASSERT_EQ(server.Listen(8), SUCCESS);
  auto conn = std::make_shared<CtrlMsgPlugin>();
  ASSERT_EQ(conn->Initialize(), SUCCESS);
  ASSERT_EQ(conn->Connect("127.0.0.1", 26598, 1000), SUCCESS);
  HostRoceHandshake wire;
  wire.step = HostRoceHandshakeStep::kPrepare;
  ASSERT_EQ(ConnMsgHandler::SendChannelHandshakeRequest(conn, EncodeHostRoceHandshake(wire)), SUCCESS);
  std::vector<uint8_t> resp_payload;
  bool server_done = false;
  EXPECT_EQ(ConnMsgHandler::RecvChannelHandshakeResponse(conn, 1000, resp_payload, server_done), PARAM_INVALID);
}
TEST_F(HostRoceUt, NativeTimeoutRejectsValuesOutsideVerbsEncoding) {
  ASSERT_EQ(setenv("HCCL_RDMA_TIMEOUT", "100", 1), 0);
  ScopeGuard restore([] { unsetenv("HCCL_RDMA_TIMEOUT"); });
  HixlCSClient client;
  ScopeGuard destroy([&] { (void)client.Destroy(); });
  const auto endpoint = NativeEndpoint();
  HixlClientDesc desc{};
  desc.local_endpoint = &endpoint;
  desc.remote_endpoint = &endpoint;
  desc.server_ip = "127.0.0.1";
  desc.server_port = 26597;
  HixlClientConfig config{};
  config.global_resource_config = kRoceHixlBackendJson;
  EXPECT_EQ(client.Create(&desc, &config), PARAM_INVALID);
}
constexpr size_t kClients = 4;

// 自研后端不调用 HCCL 注册和 RDMA 原语；两个通道使用相同的优先级，并连接到同一个 plane
void ExpectNativeBackendChannels(const std::shared_ptr<test::FakeHostRoceVerbs> &verbs) {
  EXPECT_EQ(GetMemRegCallCount(), 0);
  EXPECT_EQ(GetNbiCallCount(), 0);
  EXPECT_EQ(GetFenceCallCount(), 0);
  HcommChannelDesc recorded{};
  EXPECT_FALSE(GetLastChannelCreateDesc(&recorded));
  EXPECT_EQ(verbs->created, 2);
  ASSERT_EQ(verbs->created_configs.size(), 2);
  EXPECT_EQ(verbs->created_configs[0].tc, 132);
  EXPECT_EQ(verbs->created_configs[0].sl, 4);
  EXPECT_EQ(verbs->created_configs[1].tc, 132);
  EXPECT_EQ(verbs->created_configs[1].sl, 4);
  ASSERT_EQ(verbs->connected_planes.size(), 2);
  EXPECT_EQ(verbs->connected_planes[0], verbs->connected_planes[1]);
}

// 服务端发出的第一轮协商报文中 feature1 取 0xA5
void ExpectServerFirstNegoFeature(const std::shared_ptr<test::FakeHostRoceVerbs> &verbs) {
  uint8_t server_first_input = 0;
  bool saw_server = false;
  for (const auto &input : verbs->nego_inputs) {
    if (input.local_qpn != 2) continue;
    server_first_input = input.feature1;
    saw_server = true;
    break;
  }
  ASSERT_TRUE(saw_server);
  EXPECT_EQ(server_first_input, 0xA5);
}

// 服务端为每个客户端注册一段远端内存，然后开始监听
void RegisterRemoteBuffersAndListen(HixlCSServer &server, std::array<std::array<char, 32>, kClients> &remote_bufs) {
  for (size_t c = 0; c < kClients; ++c) {
    CommMem mem{COMM_MEM_TYPE_HOST, remote_bufs[c].data(), remote_bufs[c].size()};
    MemHandle mh = nullptr;
    ASSERT_EQ(server.RegisterMem(("data_" + std::to_string(c)).c_str(), &mem, &mh), SUCCESS);
  }
  ASSERT_EQ(server.Listen(16), SUCCESS);
}

// 每个客户端连接服务端、获取远端内存，并注册自己的本地内存
void ConnectClientsAndRegisterLocalMemory(std::vector<std::unique_ptr<HixlCSClient>> &clients,
                                          std::array<std::array<char, 32>, kClients> &local_bufs,
                                          const EndpointDesc &remote_ep, const EndpointDesc &local_ep, uint32_t port) {
  for (size_t c = 0; c < kClients; ++c) {
    clients[c] = std::make_unique<HixlCSClient>();
    HixlClientDesc desc{};
    desc.local_endpoint = &local_ep;
    desc.remote_endpoint = &remote_ep;
    desc.server_ip = "127.0.0.1";
    desc.server_port = port;
    desc.tc = 132;
    desc.sl = 4;
    HixlClientConfig cfg{};
    cfg.global_resource_config = kRoceHixlBackendJson;
    ASSERT_EQ(clients[c]->Create(&desc, &cfg), SUCCESS);
    ASSERT_EQ(clients[c]->Connect(3000), SUCCESS);
    CommMem *mems = nullptr;
    char **tags = nullptr;
    uint32_t cnt = 0;
    ASSERT_EQ(clients[c]->GetRemoteMem(&mems, &tags, &cnt, 1000), SUCCESS);
    CommMem lmem{COMM_MEM_TYPE_HOST, local_bufs[c].data(), local_bufs[c].size()};
    MemHandle lmh = nullptr;
    ASSERT_EQ(clients[c]->RegMem("local", &lmem, &lmh), SUCCESS);
  }
}

// 在工作线程中交替执行异步写和异步读，每次都校验读回的数据与远端一致
void RunClientAsyncTransfers(HostRoceUt &self, HixlCSClient &client, size_t client_index,
                             std::array<char, 32> &remote_buf, std::array<char, 32> &local_buf, size_t iters) {
  const HixlOneSideOpDesc op{remote_buf.data(), local_buf.data(), local_buf.size()};
  for (size_t i = 0; i < iters; ++i) {
    std::fill(local_buf.begin(), local_buf.end(), static_cast<char>('a' + ((client_index + i) % 26)));
    void *h_put = nullptr;
    ASSERT_EQ(client.BatchPutAsync(&op, 1, &h_put), SUCCESS);
    HixlCompleteStatus st{};
    ASSERT_EQ(self.WaitAsyncStatus(client, h_put, st), SUCCESS);
    ASSERT_EQ(st, HIXL_COMPLETE_STATUS_COMPLETED);
    EXPECT_EQ(std::memcmp(local_buf.data(), remote_buf.data(), local_buf.size()), 0);

    std::fill(local_buf.begin(), local_buf.end(), 0);
    void *h_get = nullptr;
    ASSERT_EQ(client.BatchGetAsync(&op, 1, &h_get), SUCCESS);
    ASSERT_EQ(self.WaitAsyncStatus(client, h_get, st), SUCCESS);
    ASSERT_EQ(st, HIXL_COMPLETE_STATUS_COMPLETED);
    EXPECT_EQ(std::memcmp(local_buf.data(), remote_buf.data(), local_buf.size()), 0);
  }
  ASSERT_EQ(client.BatchPutSync(&op, 1, 2000), SUCCESS);
}

TEST_F(HostRoceUt, FullClientServerControlAndReadWriteUseNativeBackend) {
  verbs->more_rounds = 2;
  ResetMemRegRecord();
  ResetTransferCounter();
  ResetChannelCreateRecord();
  HixlCSServer server("127.0.0.1", 26597, NativeConfig());
  const auto endpoint = NativeEndpoint("127.0.0.2");
  ASSERT_EQ(server.Initialize(&endpoint, 1), SUCCESS);
  ScopeGuard cleanup([&] { (void)server.Finalize(); });
  char remote[16]{};
  CommMem memory{};
  memory.type = COMM_MEM_TYPE_HOST;
  memory.addr = remote;
  memory.size = sizeof(remote);
  MemHandle mem = nullptr;
  ASSERT_EQ(server.RegisterMem("data", &memory, &mem), SUCCESS);
  ASSERT_EQ(server.Listen(8), SUCCESS);
  HixlCSClient client;
  ScopeGuard destroy([&] { (void)client.Destroy(); });
  const auto local_endpoint = NativeEndpoint();
  HixlClientDesc desc{};
  desc.local_endpoint = &local_endpoint;
  desc.remote_endpoint = &endpoint;
  desc.server_ip = "127.0.0.1";
  desc.server_port = 26597;
  desc.tc = 132;
  desc.sl = 4;
  HixlClientConfig config{};
  config.global_resource_config = kRoceHixlBackendJson;
  ASSERT_EQ(client.Create(&desc, &config), SUCCESS);
  ASSERT_EQ(client.Connect(3000), SUCCESS);
  char local[] = "0123456789abcde";
  memory.addr = local;
  ASSERT_EQ(client.RegMem("local", &memory, &mem), SUCCESS);
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  ASSERT_EQ(client.BatchPutSync(&op, 1, 1000), SUCCESS);
  EXPECT_STREQ(local, remote);
  std::fill(local, local + sizeof(local), 0);
  ASSERT_EQ(client.BatchGetSync(&op, 1, 1000), SUCCESS);
  EXPECT_STREQ(local, remote);
  ASSERT_NO_FATAL_FAILURE(ExpectNativeBackendChannels(verbs));
  ASSERT_NO_FATAL_FAILURE(ExpectServerFirstNegoFeature(verbs));
}
TEST_F(HostRoceUt, ProviderMtuSixCompletesHandshakeAndReadWrite) {
  verbs->mtu = 6;
  verbs->more_rounds = 2;
  dynamic_cast<HostRoceEndpoint *>(ep.get())->Device()->local.mtu = 6;
  HixlCSServer server("127.0.0.1", 26630, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, 26630, nullptr));
  char local[] = "provider mtu 6";
  char remote[sizeof(local)]{};
  ASSERT_NO_FATAL_FAILURE(RegisterPairMemory(server, client, local, remote, sizeof(local)));
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  ASSERT_EQ(client.BatchPutSync(&op, 1, 1000), SUCCESS);
  EXPECT_STREQ(local, remote);
  std::fill(local, local + sizeof(local), 0);
  ASSERT_EQ(client.BatchGetSync(&op, 1, 1000), SUCCESS);
  EXPECT_STREQ(local, remote);
  ASSERT_EQ(verbs->connected_mtus.size(), 2);
  for (const auto &mtu : verbs->connected_mtus) {
    EXPECT_EQ(mtu.first, 6U);
    EXPECT_EQ(mtu.second, 6U);
  }
}
TEST_F(HostRoceUt, ZeroPeerMtuIsRejectedWithoutConsumingPeerState) {
  auto channel = NewChannel();
  ASSERT_NE(channel, nullptr);
  auto peer = channel->LocalPeer();
  peer.qpn += 100;
  peer.mtu = 0;
  EXPECT_EQ(channel->SetPeer(peer), PARAM_INVALID);
  EXPECT_TRUE(verbs->connected_mtus.empty());
  peer.mtu = channel->LocalPeer().mtu;
  EXPECT_EQ(channel->SetPeer(peer), SUCCESS);
}
TEST_F(HostRoceUt, DisconnectKeepsChannelContextAndRegistrationForRetry) {
  HixlMemStore store;
  GlobalConfig config;
  auto channel = std::make_shared<HostRoceChannel>(*ep);
  const ChannelContext context{ep.get(), -1, &config, &store, true};
  ASSERT_EQ(channel->Initialize(context), SUCCESS);
  ChannelDesc desc{};
  desc.remote_endpoint = NativeEndpoint();
  desc.tc = 132;
  desc.sl = 4;
  desc.retry_cnt = 7;
  desc.retry_interval = 20;
  ASSERT_EQ(channel->Connect(desc, 1000), SUCCESS);
  Ready(channel);
  EXPECT_EQ(channel->Disconnect(), SUCCESS);
  char local[8]{};
  CommMem memory{};
  memory.type = COMM_MEM_TYPE_HOST;
  memory.addr = local;
  memory.size = sizeof(local);
  MemHandle handle = nullptr;
  ASSERT_EQ(channel->RegMem("retry", &memory, &handle), SUCCESS);
  ASSERT_EQ(channel->Connect(desc, 1000), SUCCESS);
  Ready(channel);
  EXPECT_EQ(channel->UnregMem(handle), SUCCESS);
  EXPECT_EQ(channel->SetRemoteMemInfo(CommMem{}), SUCCESS);
  EXPECT_EQ(channel->Destroy(), SUCCESS);
  EXPECT_EQ(channel->RegMem("destroyed", &memory, &handle), FAILED);
  EXPECT_EQ(channel->Destroy(), SUCCESS);
}
TEST_F(HostRoceUt, ZeroMaxMessageSizeFailsInsteadOfSpinning) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  native->Device()->max_message_size = 0;
  char local[4]{};
  char remote[4]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  EXPECT_EQ(channel->BatchPutSync(&op, 1, 1000), PARAM_INVALID);
  EXPECT_EQ(verbs->PostCount(), 0U);
  EXPECT_EQ(verbs->stopped.load(), 1U);
}
TEST_F(HostRoceUt, ConcurrentDisconnectDuringWaitReturnsNotConnected) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[4]{};
  char remote[4]{};
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  verbs->hold_completions = true;
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  Status wait_ret = SUCCESS;
  std::thread waiter([&] { wait_ret = channel->BatchPutSync(&op, 1, 5000); });
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (verbs->PostCount() == 0U) {
    ASSERT_LT(std::chrono::steady_clock::now(), deadline);
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }
  EXPECT_EQ(channel->Disconnect(), SUCCESS);
  waiter.join();
  EXPECT_EQ(wait_ret, NOT_CONNECTED);
}
TEST_F(HostRoceUt, ConfigureRejectsOutOfRangeVerbsAttributes) {
  ChannelDesc bad{};
  bad.remote_endpoint = NativeEndpoint("127.0.0.2");
  bad.sl = 8;
  ChannelHandle handle = 0;
  EXPECT_EQ(ep->CreateChannel(bad, handle, 1000), PARAM_INVALID);
  bad.sl = 4;
  bad.retry_cnt = 8;
  EXPECT_EQ(ep->CreateChannel(bad, handle, 1000), PARAM_INVALID);
  bad.retry_cnt = 7;
  bad.retry_interval = 32;
  EXPECT_EQ(ep->CreateChannel(bad, handle, 1000), PARAM_INVALID);
  EXPECT_EQ(verbs->created, 0U);
}
TEST_F(HostRoceUt, ChannelDisconnectFailsInFlightAsyncHandleAndReleasesMemory) {
  verbs->qp_capacity = 8;
  verbs->hold_completions = true;
  HixlMemStore store;
  GlobalConfig config = NativeConfig();
  auto channel = std::make_shared<HostRoceChannel>(*ep);
  const ChannelContext context{ep.get(), -1, &config, &store, true};
  ASSERT_EQ(channel->Initialize(context), SUCCESS);
  ChannelDesc desc{};
  desc.remote_endpoint = NativeEndpoint("127.0.0.2");
  desc.tc = 132;
  desc.sl = 4;
  desc.retry_cnt = 7;
  desc.retry_interval = 20;
  ASSERT_EQ(channel->Connect(desc, 1000), SUCCESS);
  Ready(channel);

  char local[16] = "disconnect-test";
  char remote[16]{};
  uint64_t remote_flag_val = 1ULL;
  CommMem local_mem{COMM_MEM_TYPE_HOST, local, sizeof(local)};
  MemHandle local_handle = nullptr;
  ASSERT_EQ(channel->RegMem("local", &local_mem, &local_handle), SUCCESS);
  const auto remote_wire =
      EncodeHostRoceMem({reinterpret_cast<uint64_t>(remote), sizeof(remote), 31, 41, COMM_MEM_TYPE_HOST});
  const auto flag_wire = EncodeHostRoceMem(
      {reinterpret_cast<uint64_t>(&remote_flag_val), sizeof(remote_flag_val), 32, 42, COMM_MEM_TYPE_DEVICE});
  CommMem imported{};
  ASSERT_EQ(ep->ImportMem(remote_wire.data(), remote_wire.size(), imported), SUCCESS);
  ASSERT_EQ(store.RecordMemory(true, remote, sizeof(remote), true), SUCCESS);
  ASSERT_EQ(ep->ImportMem(flag_wire.data(), flag_wire.size(), imported), SUCCESS);
  ASSERT_EQ(channel->SetRemoteMemInfo(imported), SUCCESS);

  const HixlOneSideOpDesc op{remote, local, sizeof(local)};
  void *handle = nullptr;
  ASSERT_EQ(channel->BatchPutAsync(&op, 1, &handle), SUCCESS);
  ASSERT_NE(handle, nullptr);
  const auto post_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (verbs->PostCount() == 0U) {
    ASSERT_LT(std::chrono::steady_clock::now(), post_deadline);
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }

  EXPECT_EQ(channel->Disconnect(), SUCCESS);
  EXPECT_EQ(verbs->stopped.load(), 1U);
  // MRs pinned by the aborted async task must be released immediately after Disconnect stops the QP.
  EXPECT_EQ(channel->UnregMem(local_handle), SUCCESS);
  HixlCompleteStatus status = HIXL_COMPLETE_STATUS_WAITING;
  EXPECT_EQ(channel->QueryCompleteStatus(handle, &status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_FAILED);
  EXPECT_EQ(channel->Destroy(), SUCCESS);
}
TEST_F(HostRoceUt, MultiChannelConcurrentAsyncAndDisconnectAreRaceFree) {
  verbs->qp_capacity = 32;
  verbs->defer_copies = true;
  constexpr uint32_t kPort = 26646;
  constexpr size_t kIters = 12;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  const auto remote_ep = NativeEndpoint("127.0.0.2");
  ASSERT_EQ(server.Initialize(&remote_ep, 1), SUCCESS);
  ScopeGuard server_cleanup([&] { (void)server.Finalize(); });

  std::array<std::array<char, 32>, kClients> remote_bufs{};
  ASSERT_NO_FATAL_FAILURE(RegisterRemoteBuffersAndListen(server, remote_bufs));

  std::vector<std::unique_ptr<HixlCSClient>> clients(kClients);
  std::array<std::array<char, 32>, kClients> local_bufs{};
  const auto local_ep = NativeEndpoint();
  ASSERT_NO_FATAL_FAILURE(ConnectClientsAndRegisterLocalMemory(clients, local_bufs, remote_ep, local_ep, kPort));
  ScopeGuard clients_cleanup([&] {
    for (auto &c : clients) {
      if (c != nullptr) (void)c->Destroy();
    }
  });

  // Drive concurrent async and sync transfers across all four clients.
  std::vector<std::thread> workers;
  for (size_t c = 0; c < kClients; ++c) {
    workers.emplace_back([&, c] {
      ASSERT_NO_FATAL_FAILURE(RunClientAsyncTransfers(*this, *clients[c], c, remote_bufs[c], local_bufs[c], kIters));
    });
  }
  for (auto &t : workers) t.join();

  // Now stall completions on all 4 clients and tear them down concurrently.
  verbs->hold_completions = true;
  for (size_t c = 0; c < kClients; ++c) {
    const HixlOneSideOpDesc op{remote_bufs[c].data(), local_bufs[c].data(), local_bufs[c].size()};
    void *h = nullptr;
    ASSERT_EQ(clients[c]->BatchPutAsync(&op, 1, &h), SUCCESS);
  }
  std::vector<std::thread> destroyers;
  for (size_t c = 0; c < kClients; ++c) {
    destroyers.emplace_back([&, c] { EXPECT_EQ(clients[c]->Destroy(), SUCCESS); });
  }
  for (auto &t : destroyers) t.join();
}
TEST_F(HostRoceUt, ServerPassiveQpUsesMinQueueDepthOnNativePath) {
  constexpr uint16_t kPort = 26661;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  HixlCSClient client;
  ScopeGuard cleanup([&] {
    (void)client.Destroy();
    (void)server.Finalize();
  });
  ASSERT_NO_FATAL_FAILURE(ConnectPair(server, client, kPort, nullptr));
  ASSERT_EQ(verbs->created_configs.size(), 2U);
  // Client is created first, then server passive QP on Prepare.
  EXPECT_EQ(verbs->created_configs[0].queue_depth,
            CalculateTransportQueueDepth(kDefaultHostRoceMaxTransferCountPerBatch));
  EXPECT_EQ(verbs->created_configs[1].queue_depth, kMinTransportQueueDepth);
}
}  // namespace

}  // namespace hixl
