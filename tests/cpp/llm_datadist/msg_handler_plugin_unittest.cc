/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE. See LICENSE
 * in the root of the software repository for the full text of the License.
 */

#include <arpa/inet.h>
#include <fcntl.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "depends/ctrl_msg_test_helper.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"
#include "cpp/hixl/common/tls/tls_test_helper.h"
#include "nlohmann/json.hpp"

#define private public
#include "common/msg_handler_plugin.h"
#include "link_mgr/link_msg_handler.h"
#undef private

namespace {
constexpr int32_t kReadTimeoutMs = 1000;
int g_accepted_fd = -1;
std::atomic<int32_t> g_poll_entries{0};
// Number of poll() calls that returned with the wakeup fd readable; the listener polls it as the second descriptor.
std::atomic<int32_t> g_poll_wakeup_returns{0};
// One-shot fault injection for the wakeup eventfd of MsgHandlerPlugin::StartDaemon. Arming makes exactly the next
// call fail, so an early ASSERT inside a test cannot leave the fault armed for later tests.
std::atomic<bool> g_fail_next_eventfd{false};
}  // namespace

// The linker resolves --wrap references from every object file of the test binary, so these definitions must not sit
// in an anonymous namespace.
extern "C" int __real_accept(int socket_fd, struct sockaddr *address, socklen_t *address_length);

extern "C" int __wrap_accept(int socket_fd, struct sockaddr *address, socklen_t *address_length) {
  g_accepted_fd = __real_accept(socket_fd, address, address_length);
  return g_accepted_fd;
}

extern "C" int __real_poll(struct pollfd *fds, nfds_t nfds, int timeout);

extern "C" int __wrap_poll(struct pollfd *fds, nfds_t nfds, int timeout) {
  g_poll_entries.fetch_add(1, std::memory_order_release);
  const int ret = __real_poll(fds, nfds, timeout);
  if (ret > 0 && nfds > 1 && (fds[1].revents & POLLIN) != 0) {
    g_poll_wakeup_returns.fetch_add(1, std::memory_order_release);
  }
  return ret;
}

extern "C" int __real_eventfd(unsigned int initval, int flags);

extern "C" int __wrap_eventfd(unsigned int initval, int flags) {
  if (g_fail_next_eventfd.exchange(false, std::memory_order_acq_rel)) {
    errno = EMFILE;
    return -1;
  }
  return __real_eventfd(initval, flags);
}

namespace {

bool WaitForPollEntries(int32_t expected) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (g_poll_entries.load(std::memory_order_acquire) < expected) {
    if (std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

int CreateListener(uint16_t &port) {
  const int listener_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (listener_fd < 0) {
    return -1;
  }

  int reuse = 1;
  if (setsockopt(listener_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) != 0) {
    close(listener_fd);
    return -1;
  }

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(listener_fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 || listen(listener_fd, 1) != 0) {
    close(listener_fd);
    return -1;
  }

  socklen_t address_length = sizeof(address);
  if (getsockname(listener_fd, reinterpret_cast<sockaddr *>(&address), &address_length) != 0) {
    close(listener_fd);
    return -1;
  }
  port = ntohs(address.sin_port);
  return listener_fd;
}

int ConnectClient(const uint16_t port) {
  const int client_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (client_fd < 0) {
    return -1;
  }

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(port);
  if (connect(client_fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
    close(client_fd);
    return -1;
  }
  return client_fd;
}

bool IsOpen(const int fd) {
  errno = 0;
  return fd >= 0 && fcntl(fd, F_GETFD) != -1;
}

void CloseFd(int &fd) {
  if (fd < 0) {
    return;
  }
  (void)close(fd);
  fd = -1;
}

void CloseSocketPair(int (&fds)[2]) {
  CloseFd(fds[0]);
  CloseFd(fds[1]);
}

bool OpenSocketPair(int (&fds)[2]) {
  fds[0] = -1;
  fds[1] = -1;
  return socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0;
}

std::vector<char> BuildConnectMsg(uint64_t cluster_id, bool force_link) {
  nlohmann::json body;
  body["cache_table_addr"] = 0;
  body["cache_table_size"] = 0;
  body["req_addr"] = 0;
  body["req_size"] = 0;
  body["resp_addr"] = 0;
  body["resp_size"] = 0;
  body["cluster_id"] = cluster_id;
  body["comm_res"] = "dummy";
  body["timeout"] = kReadTimeoutMs;
  body["force_link"] = force_link;
  const std::string text = body.dump();
  return std::vector<char>(text.begin(), text.end());
}

llm::EntityPtr AddIdleEntity(llm::CommEntityManager &entity_mgr, uint64_t cluster_id) {
  auto entity = std::make_shared<llm::CommEntity>(1U, cluster_id, 0U, 0U, 0U);
  entity->cur_state_.store(llm::FsmState::FSM_IDLE_STATE, std::memory_order_release);
  if (entity_mgr.AddEntity(cluster_id, entity) != ge::SUCCESS) {
    return nullptr;
  }
  return entity;
}

bool RecvLinkStatusCode(const hixl::CtrlMsgPluginPtr &peer, uint32_t &error_code, int32_t timeout_ms) {
  int32_t msg_type = 0;
  std::vector<char> body;
  if (llm::MsgHandlerPlugin::RecvMsg(peer, msg_type, body, timeout_ms) != ge::SUCCESS) {
    return false;
  }
  if (msg_type != static_cast<int32_t>(llm::LinkMsgType::kStatus)) {
    return false;
  }
  try {
    const auto status = nlohmann::json::parse(body.begin(), body.end());
    error_code = status.at("error_code").get<uint32_t>();
  } catch (const nlohmann::json::exception &) {
    return false;
  }
  return true;
}

ge::Status SendDisconnectMsg(const hixl::CtrlMsgPluginPtr &peer, uint64_t cluster_id) {
  const std::string body = nlohmann::json{{"cluster_id", cluster_id}, {"timeout", kReadTimeoutMs}}.dump();
  return llm::MsgHandlerPlugin::SendMsg(peer, static_cast<int32_t>(llm::LinkMsgType::kDisconnect), body);
}

bool WaitUntilServerControlRemoved(llm::LinkMsgHandler &handler, uint64_t cluster_id) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (std::chrono::steady_clock::now() < deadline) {
    if (!handler.IsServerControlConnectionAlive(cluster_id)) {
      std::lock_guard<std::mutex> lock(handler.ctrl_conn_mutex_);
      if (handler.server_connections_.empty()) {
        return true;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}
}  // namespace

class MsgHandlerPluginTest : public hixl::test::PlainTlsTest {};

TEST_F(MsgHandlerPluginTest, ClosesAcceptedFdWhenTaskSubmissionFails) {
  uint16_t port = 0;
  const int listener_fd = CreateListener(port);
  ASSERT_GE(listener_fd, 0);
  const int client_fd = ConnectClient(port);
  ASSERT_GE(client_fd, 0);

  llm::MsgHandlerPlugin plugin;
  plugin.thread_pool_ = std::make_unique<llm::LLMThreadPool>("test", 1U);
  plugin.thread_pool_->Destroy();
  plugin.listener_connection_ = hixl::CtrlMsgPluginTestAccess::Own(dup(listener_fd));
  plugin.listener_running_ = true;
  g_accepted_fd = -1;

  EXPECT_EQ(plugin.DoAccept(), ge::FAILED);
  ASSERT_GE(g_accepted_fd, 0);
  EXPECT_FALSE(IsOpen(g_accepted_fd));

  plugin.listener_running_ = false;
  plugin.listener_connection_.reset();
  close(client_fd);
  close(listener_fd);
}

TEST_F(MsgHandlerPluginTest, PreservesMessageWireFormat) {
  int fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  const int32_t expected_type = 7;
  const std::string expected_body = "control message";
  EXPECT_EQ(llm::MsgHandlerPlugin::SendMsg(hixl::test::Connection(fds[0]), expected_type, expected_body), ge::SUCCESS);

  uint32_t magic = 0;
  uint64_t length = 0;
  int32_t type = 0;
  std::string body(expected_body.size(), '\0');
  EXPECT_EQ(read(fds[1], &magic, sizeof(magic)), static_cast<ssize_t>(sizeof(magic)));
  EXPECT_EQ(read(fds[1], &length, sizeof(length)), static_cast<ssize_t>(sizeof(length)));
  EXPECT_EQ(read(fds[1], &type, sizeof(type)), static_cast<ssize_t>(sizeof(type)));
  EXPECT_EQ(read(fds[1], body.data(), body.size()), static_cast<ssize_t>(body.size()));
  EXPECT_EQ(magic, 0xA4B3C2D1U);
  EXPECT_EQ(length, expected_body.size() + sizeof(expected_type));
  EXPECT_EQ(type, expected_type);
  EXPECT_EQ(body, expected_body);

  close(fds[0]);
  close(fds[1]);
}

TEST_F(MsgHandlerPluginTest, RejectsMissingAndClosedConnections) {
  int32_t type = 0;
  std::vector<char> body;
  EXPECT_EQ(llm::MsgHandlerPlugin::SendMsg(nullptr, 7, "message"), ge::LLM_PARAM_INVALID);
  EXPECT_EQ(llm::MsgHandlerPlugin::RecvMsg(nullptr, type, body, kReadTimeoutMs), ge::FAILED);
  const auto connection = hixl::test::Connection(-1);
  ASSERT_NE(connection, nullptr);
  EXPECT_EQ(llm::MsgHandlerPlugin::SendMsg(connection, 7, "message"), ge::FAILED);
  EXPECT_EQ(llm::MsgHandlerPlugin::RecvMsg(connection, type, body, kReadTimeoutMs), ge::FAILED);
}

TEST_F(MsgHandlerPluginTest, ClosesConnectionAfterCallbackWithoutEofRead) {
  uint16_t port = 0;
  const int listener_fd = CreateListener(port);
  ASSERT_GE(listener_fd, 0);
  const int client_fd = ConnectClient(port);
  ASSERT_GE(client_fd, 0);
  const int accepted_fd = accept(listener_fd, nullptr, nullptr);
  ASSERT_GE(accepted_fd, 0);

  llm::MsgHandlerPlugin plugin;
  bool called = false;
  plugin.RegisterConnectedProcess(
      [&called, accepted_fd](const hixl::CtrlMsgPluginPtr &connection, bool &keep_connection) {
        EXPECT_EQ(connection->Fd(), accepted_fd);
        called = true;
        keep_connection = false;
      });
  EXPECT_EQ(plugin.DoConnectedProcess(hixl::CtrlMsgPluginTestAccess::Own(accepted_fd)), ge::SUCCESS);
  EXPECT_TRUE(called);
  EXPECT_FALSE(IsOpen(accepted_fd));
  close(client_fd);
  close(listener_fd);
}

TEST(LinkMsgHandlerLifecycleTest, DestructorReleasesTlsOwnerAfterListenerCloses) {
  auto &manager = hixl::TlsManager::GetInstance();
  EXPECT_FALSE(manager.IsInitialized());
  {
    llm::LinkMsgHandler handler(0, 0, nullptr, nullptr);
    ASSERT_EQ(handler.InitializeControlListener({}), ge::SUCCESS);
    EXPECT_TRUE(manager.IsInitialized());
    handler.handler_plugin_.Finalize();
    EXPECT_TRUE(manager.IsInitialized());
  }
  EXPECT_FALSE(manager.IsInitialized());
}

TEST(LinkMsgHandlerLifecycleTest, RepeatedFinalizeDoesNotReleaseAnotherOwner) {
  auto &manager = hixl::TlsManager::GetInstance();
  {
    ASSERT_EQ(manager.Initialize({}), hixl::SUCCESS);
    HIXL_MAKE_GUARD(finalize, ([&]() { manager.Finalize(); }));
    {
      llm::LinkMsgHandler handler(0, 0, nullptr, nullptr);
      ASSERT_EQ(handler.InitializeControlListener({}), ge::SUCCESS);
      handler.Finalize();
      handler.Finalize();
      EXPECT_TRUE(manager.IsInitialized());
    }
    EXPECT_TRUE(manager.IsInitialized());
  }
  EXPECT_FALSE(manager.IsInitialized());
}

TEST(LinkMsgHandlerLifecycleTest, LinkAndUnlinkPreserveConnectionFailureAndReleaseOwner) {
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(fd, 0);
  HIXL_MAKE_GUARD(close_fd, ([fd]() { (void)close(fd); }));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ASSERT_EQ(bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)), 0);
  socklen_t size = sizeof(addr);
  ASSERT_EQ(getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &size), 0);
  auto &manager = hixl::TlsManager::GetInstance();
  ASSERT_FALSE(manager.IsInitialized());
  {
    llm::LinkMsgHandler handler(0, 0, nullptr, nullptr);
    ASSERT_EQ(handler.InitializeControlListener({}), ge::SUCCESS);
    handler.local_comm_res_ = "configured-local-comm-res";
    llm::ClusterInfo cluster;
    cluster.remote_ip_infos.push_back({0x0100007FU, ntohs(addr.sin_port)});
    EXPECT_EQ(handler.LinkCluster(cluster, kReadTimeoutMs), ge::LLM_LINK_FAILED);
    EXPECT_EQ(handler.UnlinkCluster(cluster, kReadTimeoutMs, false), ge::LLM_UNLINK_FAILED);
    EXPECT_TRUE(manager.IsInitialized());
  }
  EXPECT_FALSE(manager.IsInitialized());
}

TEST(LinkMsgHandlerLifecycleTest, InitializationFailurePreservesLinkAndUnlinkErrorCodes) {
  auto &manager = hixl::TlsManager::GetInstance();
  ASSERT_FALSE(manager.IsInitialized());
  llm::LinkMsgHandler handler(0, 0, nullptr, nullptr);
  handler.local_comm_res_ = "configured-local-comm-res";
  llm::ClusterInfo cluster;
  cluster.remote_ip_infos.push_back({0x0100007FU, 28101});
  EXPECT_EQ(handler.LinkCluster(cluster, kReadTimeoutMs), ge::LLM_LINK_FAILED);
  EXPECT_EQ(handler.UnlinkCluster(cluster, kReadTimeoutMs, false), ge::LLM_UNLINK_FAILED);
  EXPECT_FALSE(manager.IsInitialized());
}

class MsgHandlerReadTimeoutTest : public ::testing::TestWithParam<bool> {
 protected:
  void SetUp() override {
    int fds[2] = {-1, -1};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    HIXL_MAKE_GUARD(close_fds, ([&]() {
                      (void)close(fds[0]);
                      (void)close(fds[1]);
                    }));
    hixl::TlsConfig config;
    if (GetParam()) {
      dir_ = hixl::test::MakeTempDir();
      ASSERT_FALSE(dir_.empty());
      if (!hixl::test::GenerateSelfSignedCert(dir_)) {
        GTEST_SKIP() << "openssl is not available to generate test certificates";
      }
      config = hixl::test::MakeTlsConfig(dir_);
    }
    ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize(config), hixl::SUCCESS);
    tls_initialized_ = true;
    connection_ = hixl::CtrlMsgPluginTestAccess::Own(dup(fds[0]));
    peer_ = hixl::CtrlMsgPluginTestAccess::Own(dup(fds[1]));
    ASSERT_NE(connection_, nullptr);
    ASSERT_NE(peer_, nullptr);
    ASSERT_GE(connection_->Fd(), 0);
    ASSERT_GE(peer_->Fd(), 0);
    if (GetParam()) {
      ASSERT_NO_FATAL_FAILURE(Handshake());
    }
  }

  void TearDown() override {
    connection_.reset();
    peer_.reset();
    if (tls_initialized_) {
      hixl::TlsManager::GetInstance().Finalize();
    }
    if (!dir_.empty()) {
      hixl::test::RemovePath(dir_ + "/cert.pem");
      hixl::test::RemovePath(dir_ + "/key.pem");
      hixl::test::RemovePath(dir_);
    }
  }

  void Handshake() {
    std::shared_ptr<hixl::TlsSession> server_session, client_session;
    ASSERT_EQ(hixl::TlsContext::CreateSession(hixl::TlsManager::GetInstance().GetContext(), connection_->Fd(), true,
                                              server_session),
              hixl::SUCCESS);
    ASSERT_EQ(hixl::TlsContext::CreateSession(hixl::TlsManager::GetInstance().GetContext(), peer_->Fd(), false,
                                              client_session),
              hixl::SUCCESS);
    hixl::Status server_ret = hixl::FAILED;
    std::thread server([&]() { server_ret = server_session->HandshakeAsServer(kReadTimeoutMs); });
    const auto client_ret = client_session->HandshakeAsClient(kReadTimeoutMs);
    server.join();
    ASSERT_EQ(client_ret, hixl::SUCCESS);
    ASSERT_EQ(server_ret, hixl::SUCCESS);
    hixl::CtrlMsgPluginTestAccess::SetSession(connection_, server_session);
    hixl::CtrlMsgPluginTestAccess::SetSession(peer_, client_session);
  }

  bool tls_initialized_ = false;
  hixl::CtrlMsgPluginPtr connection_, peer_;
  std::string dir_;
};

TEST_P(MsgHandlerReadTimeoutTest, ConnectionReceiveUsesCallerTimeout) {
  std::thread sender([&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const char byte = 'x';
    EXPECT_EQ(peer_->Send(&byte, sizeof(byte)), hixl::SUCCESS);
  });
  char byte = 0;
  const auto start = std::chrono::steady_clock::now();
  const auto result = connection_->Recv(&byte, sizeof(byte), 50);
  const auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  sender.join();
  EXPECT_EQ(result, hixl::TIMEOUT);
  EXPECT_GE(elapsed, 40);
  EXPECT_LT(elapsed, 2000);
}

TEST_P(MsgHandlerReadTimeoutTest, RecvMsgUsesCallerTimeoutForEveryField) {
  const uint32_t magic = 0xA4B3C2D1U;
  const uint64_t length = sizeof(int32_t) + 1U;
  const int32_t type = 7;
  for (int field = 0; field < 4; ++field) {
    SCOPED_TRACE(field);
    if (field > 0) {
      ASSERT_EQ(peer_->Send(&magic, sizeof(magic)), hixl::SUCCESS);
    }
    if (field > 1) {
      ASSERT_EQ(peer_->Send(&length, sizeof(length)), hixl::SUCCESS);
    }
    if (field > 2) {
      ASSERT_EQ(peer_->Send(&type, sizeof(type)), hixl::SUCCESS);
    }
    int32_t received_type = 0;
    std::vector<char> body;
    const auto start = std::chrono::steady_clock::now();
    EXPECT_EQ(llm::MsgHandlerPlugin::RecvMsg(connection_, received_type, body, 50), ge::FAILED);
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    EXPECT_GE(elapsed, 40);
    EXPECT_LT(elapsed, 2000);
  }
}

TEST_P(MsgHandlerReadTimeoutTest, RejectsNonPositiveTimeout) {
  int32_t type = 0;
  std::vector<char> body;
  for (const int32_t timeout_ms : {0, -1}) {
    EXPECT_EQ(llm::MsgHandlerPlugin::RecvMsg(connection_, type, body, timeout_ms), ge::FAILED);
  }
}

TEST_P(MsgHandlerReadTimeoutTest, RejectsInvalidMagicAndMessageLengths) {
  const uint32_t invalid_magic = 0U;
  ASSERT_EQ(peer_->Send(&invalid_magic, sizeof(invalid_magic)), hixl::SUCCESS);
  int32_t type = -1;
  std::vector<char> body;
  EXPECT_EQ(llm::MsgHandlerPlugin::RecvMsg(connection_, type, body, kReadTimeoutMs), ge::FAILED);
  const uint32_t magic = 0xA4B3C2D1U;
  for (const uint64_t length : {0ULL, 3ULL, (1ULL << 20) + 1ULL}) {
    SCOPED_TRACE(length);
    ASSERT_EQ(peer_->Send(&magic, sizeof(magic)), hixl::SUCCESS);
    ASSERT_EQ(peer_->Send(&length, sizeof(length)), hixl::SUCCESS);
    EXPECT_EQ(llm::MsgHandlerPlugin::RecvMsg(connection_, type, body, kReadTimeoutMs), ge::FAILED);
    EXPECT_EQ(type, -1);
    EXPECT_TRUE(body.empty());
  }
}

TEST_P(MsgHandlerReadTimeoutTest, ReceivesNormalAndEmptyMessages) {
  for (const auto &payload : {std::string("message"), std::string()}) {
    ASSERT_EQ(llm::MsgHandlerPlugin::SendMsg(peer_, 7, payload), ge::SUCCESS);
    int32_t type = 0;
    std::vector<char> body;
    ASSERT_EQ(llm::MsgHandlerPlugin::RecvMsg(connection_, type, body, kReadTimeoutMs), ge::SUCCESS);
    EXPECT_EQ(type, 7);
    EXPECT_EQ(std::string(body.data()), payload);
  }
}

TEST_P(MsgHandlerReadTimeoutTest, DuplicateLinkPreservesServerRejection) {
  constexpr uint64_t kPeerId = 2002U;
  llm::CommEntityManager entity_mgr;
  const auto entity = AddIdleEntity(entity_mgr, kPeerId);
  ASSERT_NE(entity, nullptr);
  llm::LinkMsgHandler server(0U, 0, &entity_mgr, nullptr);
  bool keep_connection = true;
  ASSERT_EQ(server.ProcessConnectRequest(connection_, BuildConnectMsg(kPeerId, false), keep_connection),
            ge::LLM_ALREADY_LINK);
  EXPECT_FALSE(keep_connection);

  llm::LLMExchangeInfo info{};
  EXPECT_EQ(llm::LinkMsgHandler::RecvConnectResponse(peer_, info, kReadTimeoutMs), ge::LLM_ALREADY_LINK);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kPeerId), entity);
}

TEST_P(MsgHandlerReadTimeoutTest, ConnectResponseAcceptsExchangeInfo) {
  const auto msg = BuildConnectMsg(2002U, false);
  ASSERT_EQ(llm::MsgHandlerPlugin::SendMsg(connection_, static_cast<int32_t>(llm::LinkMsgType::kConnect),
                                           std::string(msg.begin(), msg.end())),
            ge::SUCCESS);
  llm::LLMExchangeInfo info{};
  ASSERT_EQ(llm::LinkMsgHandler::RecvConnectResponse(peer_, info, kReadTimeoutMs), ge::SUCCESS);
  EXPECT_EQ(info.cluster_id, 2002U);
  EXPECT_FALSE(info.force_link);
}

TEST_P(MsgHandlerReadTimeoutTest, ConnectResponseRejectsInvalidFirstMessage) {
  const auto status_type = static_cast<int32_t>(llm::LinkMsgType::kStatus);
  const auto success = nlohmann::json{{"error_code", ge::SUCCESS}, {"error_message", ""}}.dump();
  llm::LLMExchangeInfo info{};
  ASSERT_EQ(llm::MsgHandlerPlugin::SendMsg(connection_, status_type, success), ge::SUCCESS);
  EXPECT_EQ(llm::LinkMsgHandler::RecvConnectResponse(peer_, info, kReadTimeoutMs), ge::FAILED);
  ASSERT_EQ(llm::MsgHandlerPlugin::SendMsg(connection_, status_type, "{}"), ge::SUCCESS);
  EXPECT_EQ(llm::LinkMsgHandler::RecvConnectResponse(peer_, info, kReadTimeoutMs), ge::LLM_PARAM_INVALID);
  ASSERT_EQ(SendDisconnectMsg(connection_, 2002U), ge::SUCCESS);
  EXPECT_EQ(llm::LinkMsgHandler::RecvConnectResponse(peer_, info, kReadTimeoutMs), ge::FAILED);
}

TEST_P(MsgHandlerReadTimeoutTest, LinkServerReceivesDelayedRequest) {
  llm::LinkMsgHandler handler(0, 0, nullptr, nullptr);
  std::thread sender([&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_EQ(llm::MsgHandlerPlugin::SendMsg(peer_, static_cast<int32_t>(llm::LinkMsgType::kEnd), ""), ge::SUCCESS);
  });
  bool keep_connection = true;
  const auto result = handler.ConnectedProcess(connection_, keep_connection);
  sender.join();
  // An unsupported type is rejected after the delayed frame is received, before accessing link resources.
  EXPECT_EQ(result, ge::LLM_PARAM_INVALID);
  EXPECT_FALSE(keep_connection);
}

INSTANTIATE_TEST_SUITE_P(PlaintextAndTls, MsgHandlerReadTimeoutTest, ::testing::Bool());

TEST(LinkMsgHandlerSecurityTest, ProcessDisconnectRejectsShortConnectionWithoutTouchingEntity) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  int fds[2] = {-1, -1};
  ASSERT_TRUE(OpenSocketPair(fds));
  HIXL_MAKE_GUARD(close_fds, ([&fds]() { CloseSocketPair(fds); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kVictimClusterId = 1001U;
  const auto entity = AddIdleEntity(entity_mgr, kVictimClusterId);
  ASSERT_NE(entity, nullptr);

  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  auto server_conn = hixl::test::Connection(fds[0]);
  auto peer_conn = hixl::test::Connection(fds[1]);
  ASSERT_NE(server_conn, nullptr);
  ASSERT_NE(peer_conn, nullptr);
  const std::string disconnect_str =
      nlohmann::json{{"cluster_id", kVictimClusterId}, {"timeout", kReadTimeoutMs}}.dump();
  const std::vector<char> disconnect_msg(disconnect_str.begin(), disconnect_str.end());
  EXPECT_EQ(handler.ProcessDisconnectRequest(server_conn, disconnect_msg), ge::LLM_PARAM_INVALID);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kVictimClusterId), entity);
  EXPECT_EQ(entity->GetCurState(), llm::FsmState::FSM_IDLE_STATE);

  uint32_t error_code = 0U;
  ASSERT_TRUE(RecvLinkStatusCode(peer_conn, error_code, kReadTimeoutMs));
  EXPECT_EQ(error_code, static_cast<uint32_t>(ge::LLM_PARAM_INVALID));
}

TEST(LinkMsgHandlerSecurityTest, ProcessConnectRejectsExistingLinkBeforeExposingLocalAddrs) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  int fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  HIXL_MAKE_GUARD(close_fds, ([&fds]() {
                    close(fds[0]);
                    close(fds[1]);
                  }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kVictimClusterId = 2002U;
  auto entity = std::make_shared<llm::CommEntity>(2U, kVictimClusterId, 1U, 0U, 0U);
  entity->cur_state_.store(llm::FsmState::FSM_IDLE_STATE, std::memory_order_release);
  ASSERT_EQ(entity_mgr.AddEntity(kVictimClusterId, entity), ge::SUCCESS);

  // cache_manager_ is nullptr: if validation ran AFTER SendMsg(kConnect), dereferencing cache_manager_ would crash.
  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  const auto connect_msg = BuildConnectMsg(kVictimClusterId, false);
  bool keep_connection = true;
  EXPECT_EQ(handler.ProcessConnectRequest(hixl::test::Connection(fds[0]), connect_msg, keep_connection),
            ge::LLM_ALREADY_LINK);
  EXPECT_FALSE(keep_connection);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kVictimClusterId), entity);

  int32_t msg_type = 0;
  std::vector<char> resp;
  ASSERT_EQ(llm::MsgHandlerPlugin::RecvMsg(hixl::test::Connection(fds[1]), msg_type, resp, kReadTimeoutMs),
            ge::SUCCESS);
  EXPECT_EQ(msg_type, static_cast<int32_t>(llm::LinkMsgType::kStatus));
}

TEST(LinkMsgHandlerSecurityTest, NonTlsForceLinkRejectsLiveServerControlConnectionAndAllowsDeadPeer) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  int control_fds[2] = {-1, -1};
  int request_fds[2] = {-1, -1};
  ASSERT_TRUE(OpenSocketPair(control_fds));
  ASSERT_TRUE(OpenSocketPair(request_fds));
  HIXL_MAKE_GUARD(close_control, ([&control_fds]() { CloseSocketPair(control_fds); }));
  HIXL_MAKE_GUARD(close_request, ([&request_fds]() { CloseSocketPair(request_fds); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kVictimClusterId = 303U;
  const auto entity = AddIdleEntity(entity_mgr, kVictimClusterId);
  ASSERT_NE(entity, nullptr);
  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  auto control_conn = hixl::test::Connection(control_fds[0]);
  ASSERT_NE(control_conn, nullptr);
  handler.server_connections_[kVictimClusterId] = control_conn;
  ASSERT_TRUE(handler.IsServerControlConnectionAlive(kVictimClusterId));

  const auto connect_msg = BuildConnectMsg(kVictimClusterId, true);
  bool keep_connection = true;
  EXPECT_EQ(handler.ProcessConnectRequest(hixl::test::Connection(request_fds[0]), connect_msg, keep_connection),
            ge::LLM_PARAM_INVALID);
  EXPECT_FALSE(keep_connection);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kVictimClusterId), entity);
  EXPECT_EQ(entity->GetCurState(), llm::FsmState::FSM_IDLE_STATE);

  CloseFd(control_fds[1]);
  llm::LLMExchangeInfo recovery_info{};
  recovery_info.cluster_id = kVictimClusterId;
  recovery_info.force_link = true;
  EXPECT_EQ(handler.ValidateConnectRequestOwner(recovery_info, ""), ge::SUCCESS);

  int error_fds[2] = {-1, -1};
  ASSERT_TRUE(OpenSocketPair(error_fds));
  HIXL_MAKE_GUARD(close_error, ([&error_fds]() { CloseSocketPair(error_fds); }));
  auto error_conn = hixl::test::Connection(error_fds[0]);
  ASSERT_NE(error_conn, nullptr);
  handler.server_connections_[kVictimClusterId] = error_conn;
  entity->MarkEntityError();
  EXPECT_TRUE(handler.IsServerControlConnectionAlive(kVictimClusterId));
  EXPECT_EQ(handler.ValidateConnectRequestOwner(recovery_info, ""), ge::SUCCESS);
}

TEST(LinkMsgHandlerSecurityTest, ServerControlMonitorHandlesLongConnectionDisconnectAndRejectsMismatchedClusterId) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  int fds[2] = {-1, -1};
  ASSERT_TRUE(OpenSocketPair(fds));
  HIXL_MAKE_GUARD(close_fds, ([&fds]() { CloseSocketPair(fds); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kVictimClusterId = 505U;
  const auto entity = AddIdleEntity(entity_mgr, kVictimClusterId);
  ASSERT_NE(entity, nullptr);
  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  ASSERT_EQ(handler.StartControlMonitor(), ge::SUCCESS);
  auto server_conn = hixl::test::Connection(fds[0]);
  auto peer_conn = hixl::test::Connection(fds[1]);
  ASSERT_NE(server_conn, nullptr);
  ASSERT_NE(peer_conn, nullptr);
  HIXL_MAKE_GUARD(stop_monitor, ([&handler]() { handler.StopControlMonitor(); }));
  ASSERT_EQ(handler.RegisterServerControlConnection(kVictimClusterId, server_conn), ge::SUCCESS);

  constexpr int32_t kMonitorTimeoutMs = 3000;
  ASSERT_EQ(SendDisconnectMsg(peer_conn, kVictimClusterId + 1U), ge::SUCCESS);
  uint32_t error_code = 0U;
  ASSERT_TRUE(RecvLinkStatusCode(peer_conn, error_code, kMonitorTimeoutMs));
  EXPECT_EQ(error_code, static_cast<uint32_t>(ge::LLM_PARAM_INVALID));
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kVictimClusterId), entity);

  ASSERT_EQ(SendDisconnectMsg(peer_conn, kVictimClusterId), ge::SUCCESS);
  ASSERT_TRUE(RecvLinkStatusCode(peer_conn, error_code, kMonitorTimeoutMs));
  EXPECT_EQ(error_code, static_cast<uint32_t>(ge::SUCCESS));
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kVictimClusterId), nullptr);
  {
    std::lock_guard<std::mutex> lock(handler.ctrl_conn_mutex_);
    EXPECT_TRUE(handler.server_connections_.find(kVictimClusterId) == handler.server_connections_.end());
  }
  handler.StopControlMonitor();
}

TEST(LinkMsgHandlerSecurityTest, ServerControlMonitorRemovesClosedConnectionOnPeerEof) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  int fds[2] = {-1, -1};
  ASSERT_TRUE(OpenSocketPair(fds));
  HIXL_MAKE_GUARD(close_fds, ([&fds]() { CloseSocketPair(fds); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kVictimClusterId = 606U;
  const auto entity = AddIdleEntity(entity_mgr, kVictimClusterId);
  ASSERT_NE(entity, nullptr);
  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  ASSERT_EQ(handler.StartControlMonitor(), ge::SUCCESS);
  auto server_conn = hixl::test::Connection(fds[0]);
  ASSERT_NE(server_conn, nullptr);
  HIXL_MAKE_GUARD(stop_monitor, ([&handler]() { handler.StopControlMonitor(); }));
  ASSERT_EQ(handler.RegisterServerControlConnection(kVictimClusterId, server_conn), ge::SUCCESS);
  ASSERT_TRUE(handler.IsServerControlConnectionAlive(kVictimClusterId));

  // Drop the only peer-end descriptor. Passive EOF must not destroy the CommEntity.
  CloseFd(fds[1]);
  EXPECT_TRUE(WaitUntilServerControlRemoved(handler, kVictimClusterId));
  EXPECT_FALSE(handler.IsServerControlConnectionAlive(kVictimClusterId));
  {
    std::lock_guard<std::mutex> lock(handler.ctrl_conn_mutex_);
    EXPECT_TRUE(handler.server_connections_.empty());
  }
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kVictimClusterId), entity);
  EXPECT_EQ(entity->GetCurState(), llm::FsmState::FSM_IDLE_STATE);
  handler.StopControlMonitor();
}

TEST(LinkMsgHandlerSecurityTest, NonTlsForceLinkRejectsLiveClientControlConnectionAndAllowsDeadPeer) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  int client_fds[2] = {-1, -1};
  int request_fds[2] = {-1, -1};
  ASSERT_TRUE(OpenSocketPair(client_fds));
  ASSERT_TRUE(OpenSocketPair(request_fds));
  HIXL_MAKE_GUARD(close_client, ([&client_fds]() { CloseSocketPair(client_fds); }));
  HIXL_MAKE_GUARD(close_request, ([&request_fds]() { CloseSocketPair(request_fds); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kVictimClusterId = 707U;
  const auto entity = AddIdleEntity(entity_mgr, kVictimClusterId);
  ASSERT_NE(entity, nullptr);

  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  auto client_conn = hixl::test::Connection(client_fds[0]);
  ASSERT_NE(client_conn, nullptr);
  handler.StoreClientControlConnection("127.0.0.1:28707", kVictimClusterId, client_conn);
  ASSERT_TRUE(handler.IsClientControlConnectionAlive(kVictimClusterId));

  const auto connect_msg = BuildConnectMsg(kVictimClusterId, true);
  bool keep_connection = true;
  EXPECT_EQ(handler.ProcessConnectRequest(hixl::test::Connection(request_fds[0]), connect_msg, keep_connection),
            ge::LLM_PARAM_INVALID);
  EXPECT_FALSE(keep_connection);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kVictimClusterId), entity);
  EXPECT_EQ(entity->GetCurState(), llm::FsmState::FSM_IDLE_STATE);

  CloseFd(client_fds[1]);
  EXPECT_FALSE(handler.IsClientControlConnectionAlive(kVictimClusterId));
  llm::LLMExchangeInfo recovery_info{};
  recovery_info.cluster_id = kVictimClusterId;
  recovery_info.force_link = true;
  EXPECT_EQ(handler.ValidateConnectRequestOwner(recovery_info, ""), ge::SUCCESS);
}

TEST(LinkMsgHandlerSecurityTest, ServerSideUnlinkCleansUpServerConnectionAndResidualEntity) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  int active_fds[2] = {-1, -1};
  int force_fds[2] = {-1, -1};
  ASSERT_TRUE(OpenSocketPair(active_fds));
  ASSERT_TRUE(OpenSocketPair(force_fds));
  HIXL_MAKE_GUARD(close_active, ([&active_fds]() { CloseSocketPair(active_fds); }));
  HIXL_MAKE_GUARD(close_force, ([&force_fds]() { CloseSocketPair(force_fds); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kActiveServerCluster = 801U;
  constexpr uint64_t kResidualCluster = 802U;
  constexpr uint64_t kForceServerCluster = 803U;
  ASSERT_NE(AddIdleEntity(entity_mgr, kActiveServerCluster), nullptr);
  ASSERT_NE(AddIdleEntity(entity_mgr, kResidualCluster), nullptr);
  ASSERT_NE(AddIdleEntity(entity_mgr, kForceServerCluster), nullptr);

  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  ASSERT_EQ(handler.StartControlMonitor(), ge::SUCCESS);
  HIXL_MAKE_GUARD(stop_monitor, ([&handler]() { handler.StopControlMonitor(); }));
  auto active_conn = hixl::test::Connection(active_fds[0]);
  auto force_conn = hixl::test::Connection(force_fds[0]);
  ASSERT_NE(active_conn, nullptr);
  ASSERT_NE(force_conn, nullptr);
  ASSERT_EQ(handler.RegisterServerControlConnection(kActiveServerCluster, active_conn), ge::SUCCESS);
  ASSERT_EQ(handler.RegisterServerControlConnection(kForceServerCluster, force_conn), ge::SUCCESS);

  llm::ClusterInfo active_cluster{};
  active_cluster.remote_cluster_id = kActiveServerCluster;
  active_cluster.remote_ip_infos.push_back({0x0100007FU, 28801});
  EXPECT_EQ(handler.UnlinkCluster(active_cluster, kReadTimeoutMs, false), ge::SUCCESS);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kActiveServerCluster), nullptr);
  EXPECT_FALSE(handler.IsServerControlConnectionAlive(kActiveServerCluster));

  llm::ClusterInfo residual_cluster{};
  residual_cluster.remote_cluster_id = kResidualCluster;
  residual_cluster.remote_ip_infos.push_back({0x0100007FU, 28802});
  EXPECT_EQ(handler.UnlinkCluster(residual_cluster, kReadTimeoutMs, false), ge::SUCCESS);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kResidualCluster), nullptr);

  llm::ClusterInfo force_cluster{};
  force_cluster.remote_cluster_id = kForceServerCluster;
  EXPECT_EQ(handler.UnlinkCluster(force_cluster, kReadTimeoutMs, true), ge::SUCCESS);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kForceServerCluster), nullptr);
  EXPECT_FALSE(handler.IsServerControlConnectionAlive(kForceServerCluster));

  handler.StopControlMonitor();
}

TEST(LinkMsgHandlerSecurityTest, DeadClientControlConnectionUnlinkRemovesLocalEntityAndFails) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  int client_fds[2] = {-1, -1};
  ASSERT_TRUE(OpenSocketPair(client_fds));
  HIXL_MAKE_GUARD(close_client, ([&client_fds]() { CloseSocketPair(client_fds); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kClusterId = 911U;
  ASSERT_NE(AddIdleEntity(entity_mgr, kClusterId), nullptr);

  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  auto client_conn = hixl::test::Connection(client_fds[0]);
  ASSERT_NE(client_conn, nullptr);
  handler.StoreClientControlConnection("127.0.0.1:28811", kClusterId, client_conn);
  ASSERT_TRUE(handler.IsClientControlConnectionAlive(kClusterId));

  CloseFd(client_fds[1]);
  ASSERT_FALSE(handler.IsClientControlConnectionAlive(kClusterId));

  llm::ClusterInfo cluster{};
  cluster.remote_cluster_id = kClusterId;
  cluster.remote_ip_infos.push_back({0x0100007FU, 28811});
  EXPECT_EQ(handler.UnlinkCluster(cluster, kReadTimeoutMs, false), ge::LLM_UNLINK_FAILED);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kClusterId), nullptr);
  EXPECT_FALSE(handler.IsClientControlConnectionAlive(kClusterId));
}

TEST_F(MsgHandlerPluginTest, TryDecodeMsgAssemblesSplitFrameAndRejectsBadMagic) {
  int fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  HIXL_MAKE_GUARD(close_fds, ([&fds]() { CloseSocketPair(fds); }));
  ASSERT_EQ(SendDisconnectMsg(hixl::test::Connection(fds[0]), 42U), ge::SUCCESS);

  std::vector<uint8_t> frame(512U);
  const ssize_t nread = recv(fds[1], frame.data(), frame.size(), 0);
  ASSERT_GT(nread, 1);
  frame.resize(static_cast<size_t>(nread));

  std::vector<uint8_t> pending;
  int32_t msg_type = 0;
  std::vector<char> msg;
  for (size_t i = 0; i + 1U < frame.size(); ++i) {
    pending.push_back(frame[i]);
    EXPECT_EQ(llm::MsgHandlerPlugin::TryDecodeMsg(pending, msg_type, msg), llm::MsgFrameStatus::kNeedMore);
  }
  pending.push_back(frame.back());
  EXPECT_EQ(llm::MsgHandlerPlugin::TryDecodeMsg(pending, msg_type, msg), llm::MsgFrameStatus::kReady);
  EXPECT_EQ(msg_type, static_cast<int32_t>(llm::LinkMsgType::kDisconnect));
  EXPECT_TRUE(pending.empty());

  std::vector<uint8_t> short_header(sizeof(uint32_t) + sizeof(uint64_t) - 1U, 0U);
  EXPECT_EQ(llm::MsgHandlerPlugin::TryDecodeMsg(short_header, msg_type, msg), llm::MsgFrameStatus::kNeedMore);
  short_header.push_back(0U);
  EXPECT_EQ(llm::MsgHandlerPlugin::TryDecodeMsg(short_header, msg_type, msg), llm::MsgFrameStatus::kFatal);
}

TEST(LinkMsgHandlerSecurityTest, PartialControlFrameDoesNotBlockOtherConnectionsOrFinalize) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  int stalled_fds[2] = {-1, -1};
  int active_fds[2] = {-1, -1};
  ASSERT_TRUE(OpenSocketPair(stalled_fds));
  ASSERT_TRUE(OpenSocketPair(active_fds));
  HIXL_MAKE_GUARD(close_stalled, ([&stalled_fds]() { CloseSocketPair(stalled_fds); }));
  HIXL_MAKE_GUARD(close_active, ([&active_fds]() { CloseSocketPair(active_fds); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kStalledClusterId = 921U;
  constexpr uint64_t kActiveClusterId = 922U;
  ASSERT_NE(AddIdleEntity(entity_mgr, kStalledClusterId), nullptr);
  ASSERT_NE(AddIdleEntity(entity_mgr, kActiveClusterId), nullptr);

  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  ASSERT_EQ(handler.StartControlMonitor(), ge::SUCCESS);
  HIXL_MAKE_GUARD(stop_monitor, ([&handler]() { handler.StopControlMonitor(); }));
  auto stalled_conn = hixl::test::Connection(stalled_fds[0]);
  auto active_conn = hixl::test::Connection(active_fds[0]);
  auto active_peer = hixl::test::Connection(active_fds[1]);
  ASSERT_NE(stalled_conn, nullptr);
  ASSERT_NE(active_conn, nullptr);
  ASSERT_NE(active_peer, nullptr);
  ASSERT_EQ(handler.RegisterServerControlConnection(kStalledClusterId, stalled_conn), ge::SUCCESS);
  ASSERT_EQ(handler.RegisterServerControlConnection(kActiveClusterId, active_conn), ge::SUCCESS);

  const uint8_t partial = 0x11U;
  ASSERT_EQ(write(stalled_fds[1], &partial, sizeof(partial)), static_cast<ssize_t>(sizeof(partial)));
  const auto partial_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  bool saw_partial = false;
  while (std::chrono::steady_clock::now() < partial_deadline) {
    {
      std::lock_guard<std::mutex> lock(handler.ctrl_conn_mutex_);
      const auto it = handler.fd_to_server_conn_.find(stalled_conn->Fd());
      if (it != handler.fd_to_server_conn_.end() && !it->second.rx_buf.empty()) {
        saw_partial = true;
      }
    }
    if (saw_partial) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_TRUE(saw_partial);

  ASSERT_EQ(SendDisconnectMsg(active_peer, kActiveClusterId), ge::SUCCESS);
  uint32_t error_code = 0U;
  ASSERT_TRUE(RecvLinkStatusCode(active_peer, error_code, kReadTimeoutMs));
  EXPECT_EQ(error_code, static_cast<uint32_t>(ge::SUCCESS));
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kActiveClusterId), nullptr);
  EXPECT_NE(entity_mgr.GetEntityByRemoteClusterId(kStalledClusterId), nullptr);

  const auto stop_began = std::chrono::steady_clock::now();
  handler.StopControlMonitor();
  const auto stop_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - stop_began).count();
  EXPECT_LT(stop_ms, 1000);
}

TEST_F(MsgHandlerPluginTest, InflightConnectionSlotLimitPausesAcceptWithoutClosingBacklog) {
  EXPECT_EQ(llm::kServerReadTimeoutMs, 10000);
  llm::MsgHandlerPlugin plugin;
  plugin.listener_running_.store(true, std::memory_order_release);
  plugin.inflight_connections_.store(128U, std::memory_order_release);
  EXPECT_FALSE(plugin.TryAcquireInflightSlot());
  // DoAccept must pause before calling listener_connection_->Accept() when at capacity.
  EXPECT_EQ(plugin.DoAccept(), ge::SUCCESS);
  plugin.ReleaseInflightSlot();
  EXPECT_TRUE(plugin.TryAcquireInflightSlot());
  EXPECT_FALSE(plugin.TryAcquireInflightSlot());
  plugin.listener_running_.store(false, std::memory_order_release);
}

TEST_F(MsgHandlerPluginTest, FinalizeWakesListenerBeforePollTimeout) {
  llm::MsgHandlerPlugin plugin;
  const int32_t poll_entries = g_poll_entries.load(std::memory_order_acquire);
  const int32_t wakeup_returns = g_poll_wakeup_returns.load(std::memory_order_acquire);
  ASSERT_EQ(plugin.StartDaemon("127.0.0.1", 0U), ge::SUCCESS);
  HIXL_MAKE_GUARD(finalize, ([&plugin]() { plugin.Finalize(); }));
  ASSERT_TRUE(plugin.listener_.joinable());
  const int listen_fd = plugin.listener_connection_->Fd();
  const int wakeup_fd = plugin.listener_wakeup_fd_;
  ASSERT_GE(listen_fd, 0);
  ASSERT_GE(wakeup_fd, 0);
  ASSERT_TRUE(WaitForPollEntries(poll_entries + 1));

  plugin.Finalize();

  EXPECT_GT(g_poll_wakeup_returns.load(std::memory_order_acquire), wakeup_returns)
      << "the listener thread must be woken up by the wakeup fd instead of waiting for the poll timeout";
  EXPECT_FALSE(plugin.listener_.joinable());
  EXPECT_EQ(plugin.listener_wakeup_fd_, -1);
  EXPECT_FALSE(IsOpen(listen_fd));
  EXPECT_FALSE(IsOpen(wakeup_fd));
  EXPECT_NO_THROW(plugin.Finalize());
}

TEST_F(MsgHandlerPluginTest, FinalizeRejectsNewConnectionsAfterReturn) {
  llm::MsgHandlerPlugin plugin;
  ASSERT_EQ(plugin.StartDaemon("127.0.0.1", 0U), ge::SUCCESS);
  HIXL_MAKE_GUARD(finalize, ([&plugin]() { plugin.Finalize(); }));
  const auto port = static_cast<uint16_t>(plugin.listener_connection_->GetListenPort());
  ASSERT_GT(port, 0U);
  const int32_t poll_entries = g_poll_entries.load(std::memory_order_acquire);
  ASSERT_TRUE(WaitForPollEntries(poll_entries + 1));

  const int established_fd = ConnectClient(port);
  ASSERT_GE(established_fd, 0) << "the listener must accept connections before Finalize";
  close(established_fd);

  // Finalize is idempotent, so the guard may call it a second time when the test ends.
  plugin.Finalize();

  errno = 0;
  const int rejected_fd = ConnectClient(port);
  EXPECT_LT(rejected_fd, 0) << "connections arriving after Finalize must be rejected";
  EXPECT_EQ(errno, ECONNREFUSED) << "the rejection must come from the kernel, not from a timeout";
}

TEST_F(MsgHandlerPluginTest, StartDaemonRollsBackListenerWhenWakeupEventfdFails) {
  llm::MsgHandlerPlugin plugin;
  HIXL_MAKE_GUARD(finalize, ([&plugin]() { plugin.Finalize(); }));
  g_fail_next_eventfd.store(true);
  HIXL_MAKE_GUARD(disarm, ([]() { g_fail_next_eventfd.store(false); }));

  EXPECT_EQ(plugin.StartDaemon("127.0.0.1", 0U), ge::FAILED);

  EXPECT_EQ(plugin.listener_wakeup_fd_, -1) << "no wakeup fd may be kept when it cannot be created";
  EXPECT_FALSE(plugin.listener_.joinable()) << "no listener thread may start when StartDaemon fails";
  EXPECT_FALSE(plugin.listener_running_);
  EXPECT_EQ(plugin.listener_connection_->Fd(), -1) << "the listening socket must be closed by the rollback";
  // The port must be free again: binding it right away proves the rollback released the listening socket.
  auto port = static_cast<uint16_t>(plugin.listener_connection_->GetListenPort());
  ASSERT_GT(port, 0U);
  const int rebind_fd = CreateListener(port);
  EXPECT_GE(rebind_fd, 0) << "the listening port must be released when StartDaemon fails";
  if (rebind_fd >= 0) {
    close(rebind_fd);
  }
}

TEST(LinkMsgHandlerSecurityTest, ValidateConnectRequestOwnerRejectsFsmInitStateAndNegativeTimeout) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kInitClusterId = 951U;
  auto init_entity = llm::MakeShared<llm::CommEntity>(UINT64_MAX, kInitClusterId, 1U, 0U, 0U);
  ASSERT_NE(init_entity, nullptr);
  ASSERT_EQ(init_entity->GetCurState(), llm::FsmState::FSM_INIT_STATE);
  ASSERT_EQ(entity_mgr.AddEntity(kInitClusterId, init_entity), ge::SUCCESS);
  EXPECT_EQ(entity_mgr.GetEntityByRemoteClusterId(kInitClusterId), nullptr);
  EXPECT_EQ(entity_mgr.FindActiveEntityByRemoteClusterId(kInitClusterId), init_entity);

  llm::LinkMsgHandler handler(0U, 0, &entity_mgr, nullptr);
  llm::LLMExchangeInfo non_force{};
  non_force.cluster_id = kInitClusterId;
  non_force.force_link = false;
  EXPECT_EQ(handler.ValidateConnectRequestOwner(non_force, ""), ge::LLM_ALREADY_LINK);

  llm::LLMExchangeInfo force_req{};
  force_req.cluster_id = kInitClusterId;
  force_req.force_link = true;
  EXPECT_EQ(handler.ValidateConnectRequestOwner(force_req, ""), ge::LLM_PARAM_INVALID);

  llm::EntityMemInfoPtr mem_info = nullptr;
  EXPECT_EQ(handler.ExchangeInfoProcess(force_req, -1, false, "", mem_info), ge::LLM_PARAM_INVALID);

  llm::ClusterInfo cluster{};
  cluster.remote_cluster_id = kInitClusterId;
  cluster.remote_ip_infos.push_back({0x0100007FU, 28951});
  EXPECT_EQ(handler.LinkCluster(cluster, -1), ge::LLM_PARAM_INVALID);
}

TEST(LinkMsgHandlerSecurityTest, LinkingGuardSerializesSameDirectionAndProtectsInflightClientEntity) {
  ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize({}), hixl::SUCCESS);
  HIXL_MAKE_GUARD(finalize_tls, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));

  llm::CommEntityManager entity_mgr;
  constexpr uint64_t kLocalClusterId = 10U;
  constexpr uint64_t kRemoteClusterId = 20U;
  llm::LinkMsgHandler handler(kLocalClusterId, 0, &entity_mgr, nullptr);

  // Same-direction concurrent connects for the same peer are serialized, while opposite directions
  // (simultaneous bidirectional link_clusters and self-link) are allowed when no entity is hijacked.
  ASSERT_TRUE(handler.TryBeginClientClusterLink(kRemoteClusterId));
  EXPECT_FALSE(handler.TryBeginClientClusterLink(kRemoteClusterId));
  EXPECT_TRUE(handler.TryBeginServerClusterLink(kRemoteClusterId));
  EXPECT_FALSE(handler.TryBeginServerClusterLink(kRemoteClusterId));

  // While a client link is in flight (e.g. between AddEntity and StoreClientControlConnection),
  // ValidateConnectRequestOwner must reject force_link replacement of the newly added entity.
  const auto entity = AddIdleEntity(entity_mgr, kRemoteClusterId);
  ASSERT_NE(entity, nullptr);
  llm::LLMExchangeInfo force_req{};
  force_req.cluster_id = kRemoteClusterId;
  force_req.force_link = true;
  EXPECT_EQ(handler.ValidateConnectRequestOwner(force_req, ""), ge::LLM_PARAM_INVALID);

  handler.EndServerClusterLink(kRemoteClusterId);
  handler.EndClientClusterLink(kRemoteClusterId);
  // Once no client link is in flight and no control connection is live, stale recovery is allowed.
  EXPECT_EQ(handler.ValidateConnectRequestOwner(force_req, ""), ge::SUCCESS);
}
