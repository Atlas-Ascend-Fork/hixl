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
 * @file hixl_client_connect_unittest.cc
 * @brief HixlClient 懒连接、保活与链路故障处理用例
 */

#include <memory>
#include <vector>
#include <cstdint>
#include <thread>
#include <chrono>
#include <string>
#include <utility>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "engine/endpoint_test_utils.h"
#define private public
#undef private
#include "profiling/prof_reporter.h"
#include "depends/slog/src/slog_stub.h"
#include "engine/hixl_client/hixl_client_test_helpers.h"
#include <time.h>

using namespace ::testing;

namespace hixl {

using namespace hixl_client_test;

TEST_F(HixlClientUTest, CheckAliveWritesControlSocket) {
  ClientConfig config{};
  config.remote_engine = "127.0.0.1:16001";
  HixlClient client("127.0.0.1", kServerPort, config);
  int32_t fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  client.connection_ = CtrlMsgPluginTestAccess::Own(fds[0]);

  Status ret = client.CheckAlive();
  EXPECT_EQ(ret, SUCCESS);

  CtrlMsgHeader header{};
  ASSERT_EQ(read(fds[1], &header, sizeof(header)), static_cast<ssize_t>(sizeof(header)));
  EXPECT_EQ(header.magic, kMagicNumber);
  EXPECT_EQ(header.body_size, sizeof(CtrlMsgType));
  CtrlMsgType msg_type{};
  ASSERT_EQ(read(fds[1], &msg_type, sizeof(msg_type)), static_cast<ssize_t>(sizeof(msg_type)));
  EXPECT_EQ(msg_type, CtrlMsgType::kHeartBeat);

  EXPECT_EQ(client.Finalize(), SUCCESS);
  close(fds[1]);
}

TEST_F(HixlClientUTest, CheckAliveBrokenPipeReturnsFailed) {
  ClientConfig config{};
  config.remote_engine = "127.0.0.1:16001";
  HixlClient client("127.0.0.1", kServerPort, config);
  int32_t fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  client.connection_ = CtrlMsgPluginTestAccess::Own(fds[0]);
  close(fds[1]);

  Status ret = client.CheckAlive();
  EXPECT_EQ(ret, FAILED);
  EXPECT_EQ(client.connection_, nullptr);
}

TEST_F(HixlClientUTest, CheckAliveNonDisconnectedSendFailureKeepsClient) {
  ClientConfig config{};
  config.remote_engine = "127.0.0.1:16001";
  HixlClient client("127.0.0.1", kServerPort, config);
  int32_t timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
  ASSERT_GE(timer_fd, 0);
  client.connection_ = CtrlMsgPluginTestAccess::Own(timer_fd);

  Status ret = client.CheckAlive();
  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(client.connection_->Fd(), timer_fd);

  EXPECT_EQ(client.Finalize(), SUCCESS);
}

TEST_F(HixlClientUTest, CheckAliveInvalidControlSocketFails) {
  ClientConfig config{};
  config.remote_engine = "127.0.0.1:16001";
  HixlClient client("127.0.0.1", kServerPort, config);

  Status ret = client.CheckAlive();
  EXPECT_EQ(ret, FAILED);
}

TEST_F(HixlClientUTest, CheckAliveFailsWhenPeerStopsAcknowledging) {
  CtrlMsgPlugin listener;
  ASSERT_EQ(listener.Initialize(), SUCCESS);
  ASSERT_EQ(listener.Listen("127.0.0.1", 0, 1), SUCCESS);
  // 对端不接受数据时，小接收缓冲让窗口尽快关闭，剩余数据停留在未确认状态。
  int rcvbuf = 2048;
  ASSERT_EQ(setsockopt(listener.Fd(), SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)), 0);
  sockaddr_in address{};
  socklen_t size = sizeof(address);
  ASSERT_EQ(getsockname(listener.Fd(), reinterpret_cast<sockaddr *>(&address), &size), 0);

  ClientConfig config{};
  config.remote_engine = "127.0.0.1:16001";
  HixlClient client("127.0.0.1", ntohs(address.sin_port), config);
  client.connection_ = std::make_shared<CtrlMsgPlugin>();
  ASSERT_EQ(client.connection_->Initialize(), SUCCESS);
  ASSERT_EQ(client.connection_->Connect("127.0.0.1", ntohs(address.sin_port), kDefaultTimeoutMs), SUCCESS);
  ASSERT_EQ(client.connection_->SetTcpUserTimeout(200U), SUCCESS);
  CtrlMsgPluginPtr accepted;
  ASSERT_EQ(listener.Accept(accepted), SUCCESS);
  ASSERT_NE(accepted, nullptr);

  const std::vector<char> payload(256U * 1024U, 'x');
  EXPECT_THAT(client.connection_->Send(payload.data(), payload.size(), 100U), AnyOf(SUCCESS, TIMEOUT));

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  Status ret = SUCCESS;
  while (ret == SUCCESS && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ret = client.CheckAlive();
  }
  EXPECT_EQ(ret, FAILED);
  EXPECT_EQ(client.connection_, nullptr);
  EXPECT_EQ(client.Finalize(), SUCCESS);
}

TEST_F(HixlClientUTest, RecvNotifyAckValidatesResultField) {
  struct NotifyAckCase {
    const char *name;
    const char *json;
    Status expected;
  };
  const NotifyAckCase cases[] = {
      {"missing_result", "{}", PARAM_INVALID},
      {"valid_success", R"({"result":0})", SUCCESS},
      {"valid_failure", R"({"result":103900})", PARAM_INVALID},
      {"malformed", "{", PARAM_INVALID},
  };

  for (const auto &test_case : cases) {
    const std::string json = test_case.json;
    int32_t fds[2] = {-1, -1};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0) << test_case.name;

    CtrlMsgHeader header{};
    header.magic = kMagicNumber;
    header.body_size = sizeof(CtrlMsgType) + json.size();
    CtrlMsgType msg_type = CtrlMsgType::kNotifyAck;
    ASSERT_EQ(test::Connection(fds[1])->Send(&header, sizeof(header)), SUCCESS) << test_case.name;
    ASSERT_EQ(test::Connection(fds[1])->Send(&msg_type, sizeof(msg_type)), SUCCESS) << test_case.name;
    ASSERT_EQ(test::Connection(fds[1])->Send(json.data(), json.size()), SUCCESS) << test_case.name;

    EXPECT_EQ(client_->RecvNotifyAck(test::Connection(fds[0]), kDefaultTimeoutMs), test_case.expected)
        << test_case.name;
    close(fds[0]);
    close(fds[1]);
  }
}

class FailClientTransport : public IClientTransport {
 public:
  Status Connect(uint32_t) override {
    return FAILED;
  }
  Status Disconnect() override {
    return FAILED;
  }
  Status RegisterMem(const MemHandleInfo &) override {
    return SUCCESS;
  }
  Status DeregisterMem(MemHandle) override {
    return SUCCESS;
  }
  Status ImportRemoteMem(const std::string &, uint32_t) override {
    return UNSUPPORTED;
  }
  Status TransferAsync(const std::vector<TransferOpDesc> &, TransferOp, TransferReq &) override {
    return FAILED;
  }
  Status TransferSync(const std::vector<TransferOpDesc> &, TransferOp, uint32_t) override {
    return FAILED;
  }
  Status GetTransferStatus(const TransferReq &, TransferStatus &status) override {
    status = TransferStatus::FAILED;
    return SUCCESS;
  }
  Status Finalize() override {
    return SUCCESS;
  }
  void Dump(const char *, DumpLogLevel) const override {}
};

TEST_F(HixlClientUTest, GetTransferStatusFailureDestroysProfRange) {
  llm::AclProfStampEnabled acl_prof_stamp;
  client_->client_transport_ = std::make_unique<FailClientTransport>();
  client_->is_connected_ = true;
  const uint64_t create_count = llm::GetAclProfStampCreateCount();
  const uint64_t destroy_count = llm::GetAclProfStampDestroyCount();
  auto prof_start = GetProfStart(HixlProfType::HixlOpBatchWrite);
  EXPECT_EQ(llm::GetAclProfStampCreateCount(), create_count + 1U);
  TransferReq req = nullptr;
  auto reservation = client_->request_manager_.Reserve(req, std::move(prof_start));
  ASSERT_TRUE(reservation.Valid());
  reservation.Publish(req);

  TransferStatus status = TransferStatus::WAITING;
  EXPECT_EQ(client_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::FAILED);
  EXPECT_TRUE(client_->request_manager_.Empty());
  EXPECT_EQ(llm::GetAclProfStampDestroyCount(), destroy_count + 1U);
}

static bool ReadHeartbeatFromPeer(int32_t fd) {
  CtrlMsgHeader header{};
  if (read(fd, &header, sizeof(header)) != static_cast<ssize_t>(sizeof(header))) {
    return false;
  }
  CtrlMsgType msg_type{};
  if (read(fd, &msg_type, sizeof(msg_type)) != static_cast<ssize_t>(sizeof(msg_type))) {
    return false;
  }
  return header.magic == kMagicNumber && header.body_size == sizeof(CtrlMsgType) && msg_type == CtrlMsgType::kHeartBeat;
}

static void ConfigureFailClient(HixlClient &client, int32_t ctrl_fd) {
  client.client_transport_ = MakeUnique<FailClientTransport>();
  client.is_connected_ = true;
  client.connection_ = CtrlMsgPluginTestAccess::Own(ctrl_fd);
}

TEST_F(HixlClientUTest, ConnectFailureChecksLinkAlive) {
  int32_t fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  ClientConfig config{};
  config.remote_engine = "127.0.0.1:16001";
  HixlClient client("127.0.0.1", kServerPort, config);
  ConfigureFailClient(client, fds[0]);

  EXPECT_NE(client.Connect(kDefaultTimeoutMs), SUCCESS);
  EXPECT_TRUE(ReadHeartbeatFromPeer(fds[1]));
  EXPECT_NE(client.connection_, nullptr);

  EXPECT_EQ(client.Finalize(), SUCCESS);
  close(fds[1]);
}

TEST_F(HixlClientUTest, TransferSyncFailureChecksLinkAlive) {
  int32_t fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  ClientConfig config{};
  config.remote_engine = "127.0.0.1:16001";
  HixlClient client("127.0.0.1", kServerPort, config);
  ConfigureFailClient(client, fds[0]);
  uint32_t local_mem = 1;
  uint32_t remote_mem = 2;
  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&local_mem), reinterpret_cast<uintptr_t>(&remote_mem),
                      sizeof(uint32_t)};

  EXPECT_NE(client.TransferSync({desc}, READ, kDefaultTimeoutMs), SUCCESS);
  EXPECT_TRUE(ReadHeartbeatFromPeer(fds[1]));
  EXPECT_NE(client.connection_, nullptr);

  EXPECT_EQ(client.Finalize(), SUCCESS);
  close(fds[1]);
}

TEST_F(HixlClientUTest, TransferAsyncFailureChecksLinkAlive) {
  llm::AclProfStampEnabled acl_prof_stamp;
  int32_t fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  ClientConfig config{};
  config.remote_engine = "127.0.0.1:16001";
  HixlClient client("127.0.0.1", kServerPort, config);
  ConfigureFailClient(client, fds[0]);
  uint32_t local_mem = 1;
  uint32_t remote_mem = 2;
  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&local_mem), reinterpret_cast<uintptr_t>(&remote_mem),
                      sizeof(uint32_t)};
  TransferReq req = nullptr;
  const uint64_t create_count = llm::GetAclProfStampCreateCount();
  const uint64_t destroy_count = llm::GetAclProfStampDestroyCount();

  EXPECT_NE(client.TransferAsync({desc}, READ, {}, req), SUCCESS);
  EXPECT_EQ(llm::GetAclProfStampCreateCount(), create_count + 1U);
  EXPECT_EQ(llm::GetAclProfStampDestroyCount(), destroy_count + 1U);
  EXPECT_TRUE(ReadHeartbeatFromPeer(fds[1]));
  EXPECT_NE(client.connection_, nullptr);

  EXPECT_EQ(client.Finalize(), SUCCESS);
  close(fds[1]);
}

TEST_F(HixlClientUTest, ConnectFailureDeadLinkLogsErrorAndClosesCtrlSocket) {
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  const std::string pattern = "HixlClient link alive check after connect failure, ctrl link is dead";
  log_capture->AddCapturePattern(pattern);
  log_capture->SetLevelInfo();
  llm::SlogStub::SetInstance(log_capture);

  int32_t fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  ClientConfig config{};
  config.remote_engine = "127.0.0.1:16001";
  HixlClient client("127.0.0.1", kServerPort, config);
  ConfigureFailClient(client, fds[0]);
  close(fds[1]);

  EXPECT_NE(client.Connect(kDefaultTimeoutMs), SUCCESS);
  EXPECT_EQ(client.connection_, nullptr);
  EXPECT_TRUE(log_capture->WaitForAllPatternsCaptured(kCaptureLogTimeoutMs));
  EXPECT_TRUE(log_capture->IsPatternCaptured(pattern));
  llm::SlogStub::SetInstance(nullptr);
}

TEST_F(HixlClientUTest, LazyConnectIncremental) {
  SetupLazyTransferTest(true);

  auto *ub_transport = dynamic_cast<UbClientTransport *>(PrimaryTransportOf(*client_));
  ASSERT_NE(ub_transport, nullptr);

  // 首次：D2D 传输
  auto d2d_ops = CreateTransferOps(1, &kLocalMems[0], &kRemoteMems[2]);
  Status st = client_->TransferSync(d2d_ops, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(ub_transport->connected_types_.size(), 1U);
  EXPECT_TRUE((ub_transport->connected_types_.count(CommType::COMM_TYPE_UB_D2D) > 0U));

  // 二次：H2D 传输（本端 host → 对端 device）
  auto h2d_ops = CreateTransferOps(1, &kLocalMems[4], &kRemoteMems[2]);
  st = client_->TransferSync(h2d_ops, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(ub_transport->connected_types_.size(), 2U);
  EXPECT_TRUE((ub_transport->connected_types_.count(CommType::COMM_TYPE_UB_H2D) > 0U));
}

TEST_F(HixlClientUTest, LazyConnectSkipsAlreadyConnected) {
  SetupLazyTransferTest(true);

  auto *ub_transport = dynamic_cast<UbClientTransport *>(PrimaryTransportOf(*client_));
  ASSERT_NE(ub_transport, nullptr);

  // 首次 D2D 传输
  auto op_descs = CreateTransferOps(1, &kLocalMems[0], &kRemoteMems[2]);
  Status st = client_->TransferSync(op_descs, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(ub_transport->connected_types_.size(), 1U);
  EXPECT_TRUE((ub_transport->connected_types_.count(CommType::COMM_TYPE_UB_D2D) > 0U));

  // 再次 D2D 传输，不应新增连接
  st = client_->TransferSync(op_descs, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(ub_transport->connected_types_.size(), 1U);
}

TEST_F(HixlClientUTest, LazyConnectOnTransferAsync) {
  SetupLazyTransferTest(true);

  auto *ub_transport = dynamic_cast<UbClientTransport *>(PrimaryTransportOf(*client_));
  ASSERT_NE(ub_transport, nullptr);

  auto op_descs = CreateTransferOps(1, &kLocalMems[0], &kRemoteMems[2]);
  auto req = CreateAsyncTransfer(op_descs, WRITE);
  EXPECT_EQ(ub_transport->connected_types_.size(), 1U);
  EXPECT_TRUE((ub_transport->connected_types_.count(CommType::COMM_TYPE_UB_D2D) > 0U));
}

TEST_F(HixlClientUTest, LazyConnectNoRemoteMem) {
  // 使用 k2UbNormal 但不在 mock server 上注册内存
  server_->SetMode(MockHixlServerMode::k2UbNormal);
  auto st = server_->CreateServer(Make4UbRemoteEpList());
  ASSERT_EQ(st, SUCCESS);
  // 不调用 RegMem，registered_mem_ 为空
  server_->ListenServer();

  std::vector<EndpointConfig> local_list;
  local_list.push_back(MakeRoceHostLocalEp());
  local_list.push_back(MakeUbHostLocalEp1());
  local_list.push_back(MakeUbDeviceLocalEp3());

  st = client_->Initialize(local_list, kDefaultTimeoutMs, true);
  EXPECT_EQ(st, SUCCESS);

  auto *ub_transport = dynamic_cast<UbClientTransport *>(PrimaryTransportOf(*client_));
  ASSERT_NE(ub_transport, nullptr);
  // remote_segments_ 应为空（对端无注册内存）
  EXPECT_EQ(ub_transport->remote_segments_.size(), 0U);

  st = client_->RegisterMem(MakeMemInfoList());
  EXPECT_EQ(st, SUCCESS);
  st = client_->Connect(kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);

  // 传输应对端地址无法分类而失败
  auto op_descs = CreateTransferOps(1);
  st = client_->TransferSync(op_descs, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, PARAM_INVALID);
}

TEST_F(HixlClientUTest, LazyConnectNoMatchingEndpoint) {
  // server 端注册全部 4 种 UB remote endpoint，client 端仅提供 2 种 local endpoint
  StartServerReg4Ub(MockHixlServerMode::k4UbNormal);
  std::vector<EndpointConfig> local_ep_list = {MakeUbHostLocalEp1(), MakeUbDeviceLocalEp3()};
  Status st = client_->Initialize(local_ep_list, kDefaultTimeoutMs, true);  // is_lazy=true
  EXPECT_EQ(st, SUCCESS);
  st = client_->RegisterMem(MakeMemInfoList());
  EXPECT_EQ(st, SUCCESS);
  st = client_->Connect(kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);

  auto *ub_transport = dynamic_cast<UbClientTransport *>(PrimaryTransportOf(*client_));
  ASSERT_NE(ub_transport, nullptr);
  // handles_ 仅含匹配到的 2 种类型，H2D 自然缺失
  EXPECT_LT(ub_transport->handles_.size(), 4U);

  // 构造 H2D 传输（local=HOST, remote=DEVICE），因 H2D handle 缺失，TransferSync 应返回 FAILED
  TransferOpDesc op;
  op.local_addr = reinterpret_cast<uintptr_t>(&kLocalMems[2]);    // HOST
  op.remote_addr = reinterpret_cast<uintptr_t>(&kRemoteMems[2]);  // DEVICE
  op.len = sizeof(uint32_t);
  st = client_->TransferSync({op}, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, FAILED);
}

// auto_connect 模式：lazy 首次延迟建链 → transfer 按需触发 D2D → 再次 Connect 返回 ALREADY_CONNECTED
TEST_F(HixlClientUTest, ExplicitConnectAfterLazyConnect) {
  SetupLazyTransferTest(true);

  auto *ub_transport = dynamic_cast<UbClientTransport *>(PrimaryTransportOf(*client_));
  ASSERT_NE(ub_transport, nullptr);
  EXPECT_TRUE(ub_transport->lazy_mode_);
  // 首次 Connect（SetupLazyTransferTest 内部）延迟建链
  EXPECT_EQ(ub_transport->connected_types_.size(), 0U);
  // 懒建链触发位内聚于 connector_（Auto-connect 模式语义由 Connect/传输行为覆盖）

  // 首次 transfer：按需触发 D2D 建链
  auto d2d_ops = CreateTransferOps(1, &kLocalMems[0], &kRemoteMems[2]);
  Status st = client_->TransferSync(d2d_ops, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_TRUE((ub_transport->connected_types_.count(CommType::COMM_TYPE_UB_D2D) > 0U));
  EXPECT_EQ(ub_transport->connected_types_.size(), 1U);

  // 再次调 Connect：不补齐剩余链路
  st = client_->Connect(kDefaultTimeoutMs);
  EXPECT_EQ(st, ALREADY_CONNECTED);
  EXPECT_EQ(ub_transport->connected_types_.size(), 1U);
}

// 非 lazy UB transport 已建链后再次 Connect 正常返回 ALREADY_CONNECTED
TEST_F(HixlClientUTest, UbNonLazyTransportDoubleConnect) {
  SetupTransferTest(true, false);

  auto *ub_transport = dynamic_cast<UbClientTransport *>(PrimaryTransportOf(*client_));
  ASSERT_NE(ub_transport, nullptr);
  EXPECT_FALSE(ub_transport->lazy_mode_);
  // 首次 Connect 已全量建链
  EXPECT_EQ(ub_transport->connected_types_.size(), 4U);

  // 二次 Connect：返回 ALREADY_CONNECTED
  Status st = client_->Connect(kDefaultTimeoutMs);
  EXPECT_EQ(st, ALREADY_CONNECTED);
  EXPECT_EQ(ub_transport->connected_types_.size(), 4U);
}

}  // namespace hixl
