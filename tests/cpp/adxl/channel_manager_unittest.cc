/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED, INCLUDING
 * BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE. See LICENSE in the root of
 * the software repository for the full text of the License.
 */

#include <gtest/gtest.h>
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <thread>

#include "depends/ctrl_msg_test_helper.h"
#include "depends/slog/src/slog_stub.h"

#include "common/ctrl_msg_plugin.h"
#include "common/scope_guard.h"
#include "common/tls/tls_manager.h"
#include "cpp/hixl/common/tls/tls_test_helper.h"

#define private public
#include "adxl/channel_manager.h"
#undef private

namespace adxl {
namespace {
constexpr char kChannelId[] = "test_channel";
constexpr uint64_t kMaxControlMsgBodySizeInBytes = 4ULL * 1024ULL * 1024ULL;
constexpr size_t kMaxNotifyStorageSize = 4096;
std::atomic<int32_t> g_epoll_wait_entries{0};
// The wakeup fd the test wants observed, and how many epoll_wait calls returned it as ready.
std::atomic<int32_t> g_wakeup_event_fd{-1};
std::atomic<int32_t> g_epoll_wakeup_returns{0};

bool WaitForEpollWaitEntries(int32_t expected) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (g_epoll_wait_entries.load(std::memory_order_acquire) < expected) {
    if (std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

bool IsFdOpen(int fd) {
  return fd >= 0 && fcntl(fd, F_GETFD) != -1;
}

// One-shot fault injection for the wakeup fd setup of ChannelManager::Initialize. Arming makes exactly the next
// call fail, so an early ASSERT inside a test cannot leave the fault armed for later tests.
std::atomic<bool> g_fail_next_eventfd{false};
std::atomic<bool> g_fail_next_epoll_ctl{false};
std::atomic<int32_t> g_last_epoll_create_fd{-1};
std::atomic<int32_t> g_last_epoll_ctl_fd{-1};
}  // namespace

// The linker resolves --wrap references from every object file of the test binary, so these definitions must not sit
// in an anonymous namespace.
extern "C" int __real_epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout);

extern "C" int __wrap_epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout) {
  g_epoll_wait_entries.fetch_add(1, std::memory_order_release);
  const int ret = __real_epoll_wait(epfd, events, maxevents, timeout);
  const int32_t wakeup_fd = g_wakeup_event_fd.load(std::memory_order_acquire);
  for (int i = 0; wakeup_fd >= 0 && i < ret; ++i) {
    if (events[i].data.fd == wakeup_fd) {
      g_epoll_wakeup_returns.fetch_add(1, std::memory_order_release);
    }
  }
  return ret;
}

extern "C" int __real_eventfd(unsigned int initval, int flags);
extern "C" int __real_epoll_ctl(int epfd, int op, int fd, struct epoll_event *event);
extern "C" int __real_epoll_create1(int flags);

extern "C" int __wrap_eventfd(unsigned int initval, int flags) {
  if (g_fail_next_eventfd.exchange(false, std::memory_order_acq_rel)) {
    errno = EMFILE;
    return -1;
  }
  return __real_eventfd(initval, flags);
}

extern "C" int __wrap_epoll_ctl(int epfd, int op, int fd, struct epoll_event *event) {
  g_last_epoll_ctl_fd.store(fd, std::memory_order_release);
  if (g_fail_next_epoll_ctl.exchange(false, std::memory_order_acq_rel)) {
    errno = EINVAL;
    return -1;
  }
  return __real_epoll_ctl(epfd, op, fd, event);
}

extern "C" int __wrap_epoll_create1(int flags) {
  const int fd = __real_epoll_create1(flags);
  if (fd >= 0) {
    g_last_epoll_create_fd.store(fd, std::memory_order_release);
  }
  return fd;
}

class ChannelManagerUnitTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(tls_owner_.Initialize(), hixl::SUCCESS);
  }
  hixl::test::TlsOwner tls_owner_;

  ChannelPtr CreateChannelWithHeader(uint64_t body_size, uint32_t magic = kMagicNumber) {
    ChannelInfo channel_info{};
    channel_info.channel_type = ChannelType::kServer;
    channel_info.channel_id = kChannelId;
    auto channel = std::make_shared<CommChannel>(channel_info);
    ProtocolHeader header{magic, body_size};
    channel->recv_buffer_.resize(sizeof(header));
    memcpy_s(channel->recv_buffer_.data(), sizeof(header), &header, sizeof(header));
    channel->bytes_received_ = sizeof(header);
    channel->recv_state_ = RecvState::WAITING_FOR_HEADER;
    channel->expected_body_size_ = 0U;
    return channel;
  }

  std::string CreateNotifyMsgStr(uint64_t req_id, const std::string &name = "test_name",
                                 const std::string &msg = "test_msg") {
    NotifyMsg notify_msg{req_id, name, msg};
    std::string serialized_str;
    ControlMsgHandler::Serialize(notify_msg, serialized_str);
    return serialized_str;
  }

  ChannelManager manager_;
};

class ChannelManagerTlsTest : public ChannelManagerUnitTest {
 protected:
  void SetUp() override {
    dir_ = hixl::test::MakeTempDir();
    ASSERT_FALSE(dir_.empty());
    if (!hixl::test::GenerateSelfSignedCert(dir_)) {
      GTEST_SKIP() << "openssl is not available to generate test certificates";
    }
    ASSERT_EQ(hixl::TlsManager::GetInstance().Initialize(hixl::test::MakeTlsConfig(dir_)), hixl::SUCCESS);
    tls_initialized_ = true;
    ctx_ = hixl::TlsManager::GetInstance().GetContext();
    manager_.epoll_fd_ = epoll_create1(0);
    ASSERT_GE(manager_.epoll_fd_, 0);
  }

  void TearDown() override {
    for (const auto &channel : channels_) {
      channel->connection_ = nullptr;
    }
    manager_.fd_to_channel_map_.clear();
    for (const auto fd : fds_) {
      (void)close(fd);
    }
    ctx_.reset();
    if (tls_initialized_) {
      hixl::TlsManager::GetInstance().Finalize();
    }
    hixl::test::RemovePath(dir_ + "/cert.pem");
    hixl::test::RemovePath(dir_ + "/key.pem");
    hixl::test::RemovePath(dir_);
  }

  void CreateTlsChannel(ChannelPtr &channel, hixl::CtrlMsgPluginPtr &client_connection) {
    int fds[2] = {-1, -1};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);

    auto server_connection = hixl::CtrlMsgPluginTestAccess::Own(fds[0]);
    client_connection = hixl::CtrlMsgPluginTestAccess::Own(fds[1]);
    std::shared_ptr<hixl::TlsSession> server_session;
    std::shared_ptr<hixl::TlsSession> client_session;
    ASSERT_EQ(
        hixl::TlsContext::CreateSession(hixl::TlsManager::GetInstance().GetContext(), fds[0], true, server_session),
        hixl::SUCCESS);
    ASSERT_EQ(
        hixl::TlsContext::CreateSession(hixl::TlsManager::GetInstance().GetContext(), fds[1], false, client_session),
        hixl::SUCCESS);
    hixl::Status server_ret = hixl::FAILED;
    std::thread server([&]() { server_ret = server_session->HandshakeAsServer(2000); });
    EXPECT_EQ(client_session->HandshakeAsClient(2000), hixl::SUCCESS);
    server.join();
    ASSERT_EQ(server_ret, hixl::SUCCESS);
    hixl::CtrlMsgPluginTestAccess::SetSession(server_connection, server_session);
    hixl::CtrlMsgPluginTestAccess::SetSession(client_connection, client_session);
    ChannelInfo info{};
    info.channel_type = ChannelType::kServer;
    info.channel_id = std::to_string(fds[0]);
    channel = std::make_shared<CommChannel>(info);
    channels_.push_back(channel);
    ASSERT_EQ(channel->SetSocketNonBlocking(server_connection), SUCCESS);
    ASSERT_EQ(manager_.AddSocketToEpoll(server_connection, channel), SUCCESS);
  }

  void SendLargeNotify(const hixl::CtrlMsgPluginPtr &client_connection) {
    std::string body = CreateNotifyMsgStr(1U, "name", std::string(1024, 'x'));
    // Pad with legal JSON whitespace so one TLS frame still exceeds 8KB (3x 4KB reads) while
    // keeping notify_msg within the 1024-byte field limit.
    body.append(7200U, ' ');
    const ControlMsgType type = ControlMsgType::kNotify;
    const ProtocolHeader header{kMagicNumber, sizeof(type) + body.size()};
    std::string wire(sizeof(header) + sizeof(type) + body.size(), '\0');
    ASSERT_EQ(memcpy_s(wire.data(), wire.size(), &header, sizeof(header)), EOK);
    ASSERT_EQ(memcpy_s(wire.data() + sizeof(header), wire.size() - sizeof(header), &type, sizeof(type)), EOK);
    ASSERT_EQ(memcpy_s(wire.data() + sizeof(header) + sizeof(type), body.size(), body.data(), body.size()), EOK);
    ASSERT_EQ(hixl::test::Connection(client_connection)->Send(wire.data(), wire.size()), hixl::SUCCESS);
  }

  bool tls_initialized_ = false;
  std::string dir_;
  std::shared_ptr<hixl::TlsContext> ctx_;
  std::vector<int32_t> fds_;
  std::vector<ChannelPtr> channels_;
};

TEST_F(ChannelManagerTlsTest, EventLoopConsumesPendingWithoutAnotherKernelEvent) {
  ChannelPtr channel;
  hixl::CtrlMsgPluginPtr client_connection;
  CreateTlsChannel(channel, client_connection);
  ASSERT_NE(channel, nullptr);
  ASSERT_EQ(manager_.fd_to_channel_map_.count(channel->GetFd()), 1U);
  SendLargeNotify(client_connection);
  ASSERT_EQ(manager_.HandleEpoolEvents(), SUCCESS);
  ASSERT_TRUE(channel->Connection()->HasPending());
  epoll_event event{};
  ASSERT_EQ(epoll_wait(manager_.epoll_fd_, &event, 1, 0), 0);

  // Each pending scan performs one read; the next round continues without waiting for new peer data.
  EXPECT_EQ(manager_.HandleEpoolEvents(), SUCCESS);
  EXPECT_TRUE(channel->Connection()->HasPending());
  EXPECT_TRUE(channel->notify_messages_.empty());
  EXPECT_EQ(manager_.HandleEpoolEvents(), SUCCESS);
  ASSERT_EQ(channel->notify_messages_.size(), 1U);
  EXPECT_EQ(channel->notify_messages_[0].notify_msg, std::string(1024, 'x'));
  EXPECT_FALSE(channel->Connection()->HasPending());
  EXPECT_EQ(channel->bytes_received_, 0U);
}

TEST_F(ChannelManagerTlsTest, PendingScanReadsEachChannelOnce) {
  ChannelPtr first;
  ChannelPtr second;
  hixl::CtrlMsgPluginPtr first_client_connection;
  hixl::CtrlMsgPluginPtr second_client_connection;
  CreateTlsChannel(first, first_client_connection);
  CreateTlsChannel(second, second_client_connection);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  SendLargeNotify(first_client_connection);
  SendLargeNotify(second_client_connection);
  ASSERT_EQ(manager_.HandleSocketEvent(first->Connection()->Fd()), SUCCESS);
  ASSERT_EQ(manager_.HandleSocketEvent(second->Connection()->Fd()), SUCCESS);
  const auto first_received = first->bytes_received_;
  const auto second_received = second->bytes_received_;

  EXPECT_TRUE(manager_.ProcessPendingMsg());
  EXPECT_EQ(first->bytes_received_, first_received + 4096U);
  EXPECT_EQ(second->bytes_received_, second_received + 4096U);
  EXPECT_TRUE(first->Connection()->HasPending());
  EXPECT_TRUE(second->Connection()->HasPending());
  EXPECT_TRUE(manager_.ProcessPendingMsg());
  EXPECT_EQ(first->notify_messages_.size(), 1U);
  EXPECT_EQ(second->notify_messages_.size(), 1U);
  EXPECT_FALSE(manager_.ProcessPendingMsg());
}

TEST_F(ChannelManagerTlsTest, WriteTimeoutInvalidatesSessionAndOwnerReleasesChannel) {
  ChannelPtr channel;
  hixl::CtrlMsgPluginPtr peer;
  ASSERT_NO_FATAL_FAILURE(CreateTlsChannel(channel, peer));
  auto connection = channel->Connection();
  const int fd = connection->Fd();
  manager_.channels_[{channel->GetChannelType(), channel->GetChannelId()}] = channel;
  const int buffer_size = 4096;
  ASSERT_EQ(setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buffer_size, sizeof(buffer_size)), 0);
  const std::string payload(1024U * 1024U, 'x');
  auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(ControlMsgHandler::Write(connection, payload.data(), payload.size(), 100000U, start), TIMEOUT);
  EXPECT_FALSE(connection->IsUsable());
  EXPECT_EQ(connection->Fd(), fd);
  const char different[] = "next-message";
  start = std::chrono::steady_clock::now();
  EXPECT_EQ(ControlMsgHandler::Write(connection, different, sizeof(different), 1000000U, start), FAILED);
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(100));
  EXPECT_EQ(manager_.HandleEpoolEvents(), SUCCESS);
  EXPECT_TRUE(manager_.channels_.empty());
  EXPECT_TRUE(manager_.fd_to_channel_map_.empty());
  EXPECT_EQ(connection->Fd(), -1);
}

TEST_F(ChannelManagerTlsTest, IncompleteProtocolMessageInvalidatesTlsSession) {
  ChannelPtr channel;
  hixl::CtrlMsgPluginPtr peer;
  ASSERT_NO_FATAL_FAILURE(CreateTlsChannel(channel, peer));
  auto connection = channel->Connection();
  const int buffer_size = 4096;
  ASSERT_EQ(setsockopt(connection->Fd(), SOL_SOCKET, SO_SNDBUF, &buffer_size, sizeof(buffer_size)), 0);
  const std::string payload(1024U * 1024U, 'x');
  EXPECT_EQ(ControlMsgHandler::SendMsgByProtocol(connection, ControlMsgType::kNotify, payload, 100000U), TIMEOUT);
  EXPECT_FALSE(connection->IsUsable());
  EXPECT_EQ(ControlMsgHandler::SendMsgByProtocol(connection, ControlMsgType::kNotify, "different", 1000000U), FAILED);
}

TEST_F(ChannelManagerTlsTest, DeadlineBeforeFirstWriteKeepsSessionUsable) {
  ChannelPtr channel;
  hixl::CtrlMsgPluginPtr peer;
  ASSERT_NO_FATAL_FAILURE(CreateTlsChannel(channel, peer));
  auto connection = channel->Connection();
  const char byte = 'x';
  auto start = std::chrono::steady_clock::now() - std::chrono::seconds(1);
  EXPECT_EQ(ControlMsgHandler::Write(connection, &byte, 1U, 1U, start), TIMEOUT);
  EXPECT_TRUE(connection->IsUsable());
  start = std::chrono::steady_clock::now();
  EXPECT_EQ(ControlMsgHandler::Write(connection, &byte, 1U, 1000000U, start), SUCCESS);
  char received = 0;
  EXPECT_EQ(peer->Recv(&received, 1U, 1000U), hixl::SUCCESS);
  EXPECT_EQ(received, byte);
}

TEST_F(ChannelManagerTlsTest, OldFailureCannotDestroyReplacementChannel) {
  ChannelPtr old_channel, replacement;
  hixl::CtrlMsgPluginPtr old_peer, new_peer;
  ASSERT_NO_FATAL_FAILURE(CreateTlsChannel(old_channel, old_peer));
  ASSERT_NO_FATAL_FAILURE(CreateTlsChannel(replacement, new_peer));
  const auto id = old_channel->GetChannelId();
  replacement->channel_info_.channel_id = id;
  manager_.channels_[{ChannelType::kServer, id}] = replacement;
  ASSERT_EQ(old_channel->Connection()->InvalidateTlsSession(), hixl::SUCCESS);
  manager_.CleanupUnusableChannel(old_channel);
  EXPECT_EQ(manager_.GetChannel(ChannelType::kServer, id), replacement);
  EXPECT_TRUE(replacement->Connection()->IsUsable());
}

TEST_F(ChannelManagerTlsTest, PendingReadFailureRemovesFdAndContinuesScanning) {
  ChannelPtr bad;
  ChannelPtr good;
  hixl::CtrlMsgPluginPtr bad_client_connection;
  hixl::CtrlMsgPluginPtr good_client_connection;
  CreateTlsChannel(bad, bad_client_connection);
  CreateTlsChannel(good, good_client_connection);
  ASSERT_NE(bad, nullptr);
  ASSERT_NE(good, nullptr);
  std::string wire(8192, '\0');
  const ControlMsgType type = ControlMsgType::kHeartBeat;
  const ProtocolHeader header{kMagicNumber, 4096U - sizeof(ProtocolHeader)};
  ASSERT_EQ(memcpy_s(wire.data(), wire.size(), &header, sizeof(header)), EOK);
  ASSERT_EQ(memcpy_s(wire.data() + sizeof(header), wire.size() - sizeof(header), &type, sizeof(type)), EOK);
  ASSERT_EQ(hixl::test::Connection(bad_client_connection)->Send(wire.data(), wire.size()), hixl::SUCCESS);
  SendLargeNotify(good_client_connection);
  ASSERT_EQ(manager_.HandleSocketEvent(bad->Connection()->Fd()), SUCCESS);
  ASSERT_EQ(manager_.HandleSocketEvent(good->Connection()->Fd()), SUCCESS);

  EXPECT_TRUE(manager_.ProcessPendingMsg());
  EXPECT_EQ(manager_.fd_to_channel_map_.count(bad->Connection()->Fd()), 0U);
  EXPECT_EQ(manager_.fd_to_channel_map_.count(good->Connection()->Fd()), 1U);
  EXPECT_TRUE(manager_.ProcessPendingMsg());
  EXPECT_EQ(good->notify_messages_.size(), 1U);
}

TEST_F(ChannelManagerUnitTest, PendingScanDoesNotReadPlaintextSocket) {
  int fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  manager_.epoll_fd_ = epoll_create1(0);
  ASSERT_GE(manager_.epoll_fd_, 0);
  auto channel = CreateChannelWithHeader(sizeof(ControlMsgType));
  channel->recv_buffer_.clear();
  channel->bytes_received_ = 0U;
  ASSERT_EQ(channel->SetSocketNonBlocking(hixl::test::Connection(fds[0])), SUCCESS);
  ASSERT_EQ(manager_.AddSocketToEpoll(channel->Connection(), channel), SUCCESS);
  const ProtocolHeader header{kMagicNumber, sizeof(ControlMsgType)};
  const ControlMsgType type = ControlMsgType::kHeartBeat;
  ASSERT_EQ(write(fds[1], &header, sizeof(header)), static_cast<ssize_t>(sizeof(header)));
  ASSERT_EQ(write(fds[1], &type, sizeof(type)), static_cast<ssize_t>(sizeof(type)));
  EXPECT_FALSE(manager_.ProcessPendingMsg());
  EXPECT_EQ(channel->bytes_received_, 0U);
  EXPECT_EQ(manager_.HandleEpoolEvents(), SUCCESS);
  EXPECT_EQ(channel->bytes_received_, 0U);
  channel->connection_ = nullptr;
  manager_.fd_to_channel_map_.clear();
  close(fds[0]);
  close(fds[1]);
}

TEST_F(ChannelManagerUnitTest, ProcessReceivedDataAcceptsBodySizeAtLimit) {
  auto channel = CreateChannelWithHeader(kMaxControlMsgBodySizeInBytes);

  EXPECT_EQ(manager_.ProcessReceivedData(channel), SUCCESS);
  EXPECT_EQ(channel->recv_state_, RecvState::WAITING_FOR_BODY);
  EXPECT_EQ(channel->expected_body_size_, kMaxControlMsgBodySizeInBytes);
  EXPECT_EQ(channel->bytes_received_, 0U);
}

TEST_F(ChannelManagerUnitTest, ProcessReceivedDataRejectsOversizedBodySize) {
  auto channel = CreateChannelWithHeader(kMaxControlMsgBodySizeInBytes + 1U);

  EXPECT_EQ(manager_.ProcessReceivedData(channel), FAILED);
  EXPECT_EQ(channel->recv_state_, RecvState::WAITING_FOR_HEADER);
  EXPECT_EQ(channel->expected_body_size_, 0U);
  EXPECT_EQ(channel->bytes_received_, 0U);
  EXPECT_TRUE(channel->recv_buffer_.empty());
}

TEST_F(ChannelManagerUnitTest, ProcessReceivedDataRejectsInvalidMagicNumber) {
  auto channel = CreateChannelWithHeader(kMaxControlMsgBodySizeInBytes, kMagicNumber + 1U);

  EXPECT_EQ(manager_.ProcessReceivedData(channel), FAILED);
  EXPECT_EQ(channel->recv_state_, RecvState::WAITING_FOR_HEADER);
  EXPECT_EQ(channel->expected_body_size_, 0U);
  EXPECT_EQ(channel->bytes_received_, 0U);
  EXPECT_TRUE(channel->recv_buffer_.empty());
}

TEST_F(ChannelManagerUnitTest, HandleNotifyMessage_WhenStorageLimitExceeded_ReturnsFailed) {
  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kServer;
  channel_info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(channel_info);

  // Fill notify messages to reach limit
  for (size_t i = 0; i < kMaxNotifyStorageSize; ++i) {
    EXPECT_EQ(manager_.HandleNotifyMessage(channel, CreateNotifyMsgStr(i)), SUCCESS);
  }
  EXPECT_EQ(channel->notify_messages_.size(), kMaxNotifyStorageSize);

  // Attempt to add one more notify message
  EXPECT_EQ(manager_.HandleNotifyMessage(channel, CreateNotifyMsgStr(kMaxNotifyStorageSize)), FAILED);
  EXPECT_EQ(channel->notify_messages_.size(), kMaxNotifyStorageSize);
}

TEST_F(ChannelManagerUnitTest, HandleNotifyMessage_RejectsOversizedNameOrMessage) {
  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kServer;
  channel_info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(channel_info);

  EXPECT_EQ(manager_.HandleNotifyMessage(channel, CreateNotifyMsgStr(1U, std::string(1025U, 'n'), "ok")),
            PARAM_INVALID);
  EXPECT_EQ(manager_.HandleNotifyMessage(channel, CreateNotifyMsgStr(2U, "ok", std::string(1025U, 'm'))),
            PARAM_INVALID);
  EXPECT_TRUE(channel->notify_messages_.empty());
  EXPECT_TRUE(manager_.ack_queue_.empty());
}

TEST_F(ChannelManagerUnitTest, HandleNotifyMessage_EnforcesPerChannelPendingAckLimitWithoutBlockingHealthyChannel) {
  ChannelInfo slow_info{};
  slow_info.channel_type = ChannelType::kServer;
  slow_info.channel_id = "slow_channel";
  auto slow_channel = std::make_shared<CommChannel>(slow_info);

  ChannelInfo healthy_info{};
  healthy_info.channel_type = ChannelType::kServer;
  healthy_info.channel_id = "healthy_channel";
  auto healthy_channel = std::make_shared<CommChannel>(healthy_info);

  slow_channel->pending_ack_count_.store(kMaxNotifyStorageSize, std::memory_order_release);
  EXPECT_EQ(manager_.HandleNotifyMessage(slow_channel, CreateNotifyMsgStr(9999U)), RESOURCE_EXHAUSTED);
  EXPECT_TRUE(slow_channel->notify_messages_.empty());

  // A healthy channel is unaffected by another channel saturating its per-channel pending ACK quota.
  EXPECT_EQ(manager_.HandleNotifyMessage(healthy_channel, CreateNotifyMsgStr(1U)), SUCCESS);
  EXPECT_EQ(healthy_channel->notify_messages_.size(), 1U);
  EXPECT_EQ(healthy_channel->GetPendingAckCount(), 1U);
}

TEST_F(ChannelManagerUnitTest, RejectsWrongDirectionBufferAndNotifyMessagesAndDeepJson) {
  ChannelInfo client_info{};
  client_info.channel_type = ChannelType::kClient;
  client_info.channel_id = "client_chan";
  auto client_channel = std::make_shared<CommChannel>(client_info);

  ChannelInfo server_info{};
  server_info.channel_type = ChannelType::kServer;
  server_info.channel_id = "server_chan";
  auto server_channel = std::make_shared<CommChannel>(server_info);

  EXPECT_EQ(manager_.HandleBufferReqMessage(client_channel, "{}"), PARAM_INVALID);
  EXPECT_EQ(manager_.HandleNotifyMessage(client_channel, CreateNotifyMsgStr(1U)), PARAM_INVALID);
  EXPECT_EQ(manager_.HandleBufferRespMessage(server_channel, "{}"), PARAM_INVALID);

  const std::string deep_json = std::string(64U, '[') + std::string(64U, ']');
  EXPECT_EQ(manager_.HandleNotifyMessage(server_channel, deep_json), PARAM_INVALID);
  EXPECT_EQ(manager_.HandleBufferReqMessage(server_channel, deep_json), PARAM_INVALID);
}

// Helper function to create RequestDisconnectMsg string
std::string CreateRequestDisconnectMsgStr(uint64_t req_id, const std::string &channel_id, uint64_t timeout = 1000) {
  RequestDisconnectMsg msg;
  msg.req_id = req_id;
  msg.channel_id = channel_id;
  msg.timeout = timeout;
  std::string serialized_str;
  ControlMsgHandler::Serialize(msg, serialized_str);
  return serialized_str;
}

TEST_F(ChannelManagerUnitTest, HandleRequestDisconnectMessage_WhenDisconnectCallbackFails_LogsWarning) {
  // Set up a mock disconnect callback that returns failure
  bool callback_invoked = false;
  manager_.SetDisconnectCallback([&callback_invoked](const ChannelPtr &channel, int32_t timeout_ms) -> Status {
    callback_invoked = true;
    (void)channel;
    (void)timeout_ms;
    return FAILED;  // Return failure to trigger the LLMLOGW line
  });

  // Create a channel with zero transfer count so can_disconnect will be true
  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kServer;
  channel_info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(channel_info);

  // Verify transfer count is 0
  EXPECT_EQ(channel->GetTransferCount(), 0);

  // Create and handle the disconnect request message
  std::string msg_str = CreateRequestDisconnectMsgStr(1U, kChannelId, 1000);
  EXPECT_EQ(manager_.HandleRequestDisconnectMessage(channel, msg_str), SUCCESS);
  EXPECT_TRUE(callback_invoked);
}

TEST_F(ChannelManagerUnitTest, HandleRequestDisconnectMessage_RejectsTimeoutExceedingInt32Max) {
  // A peer-controlled timeout above INT32_MAX must be rejected, otherwise it is narrowed to a negative int32_t
  // which corrupts the downstream socket timeout and evicts the channel with a half-open connection.
  bool callback_invoked = false;
  manager_.SetDisconnectCallback([&callback_invoked](const ChannelPtr &channel, int32_t timeout_ms) -> Status {
    callback_invoked = true;
    (void)channel;
    (void)timeout_ms;
    return SUCCESS;
  });
  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kServer;
  channel_info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(channel_info);

  std::string msg_str = CreateRequestDisconnectMsgStr(1U, kChannelId, static_cast<uint64_t>(INT32_MAX) + 1U);
  EXPECT_EQ(manager_.HandleRequestDisconnectMessage(channel, msg_str), PARAM_INVALID);
  EXPECT_FALSE(callback_invoked);
}

TEST_F(ChannelManagerUnitTest, HandleRequestDisconnectMessage_AcceptsTimeoutAtInt32MaxBoundary) {
  int32_t received_timeout = 0;
  manager_.SetDisconnectCallback([&received_timeout](const ChannelPtr &channel, int32_t timeout_ms) -> Status {
    (void)channel;
    received_timeout = timeout_ms;
    return SUCCESS;
  });

  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kServer;
  channel_info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(channel_info);

  std::string msg_str = CreateRequestDisconnectMsgStr(1U, kChannelId, static_cast<uint64_t>(INT32_MAX));
  EXPECT_EQ(manager_.HandleRequestDisconnectMessage(channel, msg_str), SUCCESS);
  EXPECT_EQ(received_timeout, INT32_MAX);
}

TEST_F(ChannelManagerUnitTest, HandleRequestDisconnectMessage_WhenChannelIdMismatched_RejectsWithoutCallback) {
  bool callback_invoked = false;
  manager_.SetDisconnectCallback([&callback_invoked](const ChannelPtr &channel, int32_t timeout_ms) -> Status {
    callback_invoked = true;
    (void)channel;
    (void)timeout_ms;
    return SUCCESS;
  });
  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kServer;
  channel_info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(channel_info);

  // Forged target id: a disconnect request must only ever act on the channel it arrives on, so it is rejected
  // without invoking the disconnect callback.
  std::string forged = CreateRequestDisconnectMsgStr(2U, "127.0.0.1:28999", 1000);
  EXPECT_EQ(manager_.HandleRequestDisconnectMessage(channel, forged), SUCCESS);
  EXPECT_FALSE(callback_invoked);
}

// A successful enqueue must still reply with error_code=0: the server always waits for a
// kRequestDisconnectResp, staying silent costs it a full kWaitRespTime timeout per evicted channel (issue 959).
TEST_F(ChannelManagerUnitTest, HandleRequestDisconnectMessage_WhenCallbackSucceeds_SendsZeroErrorCodeResp) {
  manager_.SetDisconnectCallback([](const ChannelPtr &channel, int32_t timeout_ms) -> Status {
    (void)channel;
    (void)timeout_ms;
    return SUCCESS;  // Callback success means the eviction is enqueued, the actual disconnect is asynchronous
  });

  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kServer;
  channel_info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(channel_info);

  int socket_pair[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, socket_pair), 0);
  channel->connection_ = hixl::test::Connection(socket_pair[0]);

  constexpr uint64_t kReqId = 7U;
  std::string msg_str = CreateRequestDisconnectMsgStr(kReqId, kChannelId, 1000);
  ASSERT_EQ(manager_.HandleRequestDisconnectMessage(channel, msg_str), SUCCESS);

  // The response is sent synchronously inside the call above, so the full frame is already buffered on the peer
  // end: ProtocolHeader + ControlMsgType + JSON body.
  ProtocolHeader header{};
  ASSERT_EQ(read(socket_pair[1], &header, sizeof(header)), static_cast<ssize_t>(sizeof(header)));
  EXPECT_EQ(header.magic, kMagicNumber);
  ASSERT_GE(header.body_size, sizeof(ControlMsgType));

  int32_t msg_type = 0;
  ASSERT_EQ(read(socket_pair[1], &msg_type, sizeof(msg_type)), static_cast<ssize_t>(sizeof(msg_type)));
  EXPECT_EQ(msg_type, static_cast<int32_t>(ControlMsgType::kRequestDisconnectResp));

  std::string body(header.body_size - sizeof(ControlMsgType), '\0');
  ASSERT_EQ(read(socket_pair[1], body.data(), body.size()), static_cast<ssize_t>(body.size()));

  RequestDisconnectResp resp{};
  ASSERT_EQ(ControlMsgHandler::Deserialize(body.c_str(), resp), SUCCESS);
  EXPECT_EQ(resp.req_id, kReqId);
  EXPECT_EQ(resp.channel_id, kChannelId);
  EXPECT_EQ(resp.error_code, 0U);
  EXPECT_TRUE(resp.can_disconnect);
  EXPECT_FALSE(resp.disconnected);
  EXPECT_TRUE(resp.error_message.empty());

  close(socket_pair[0]);
  close(socket_pair[1]);
}

TEST_F(ChannelManagerUnitTest, HandleControlMessageRejectsBodySmallerThanMsgType) {
  ChannelInfo channel_info{};
  channel_info.channel_type = ChannelType::kServer;
  channel_info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(channel_info);
  channel->recv_buffer_.resize(sizeof(ControlMsgType));
  // A body shorter than ControlMsgType must be rejected so the payload length cannot underflow into a huge value.
  channel->expected_body_size_ = sizeof(ControlMsgType) - 1U;
  EXPECT_EQ(manager_.HandleControlMessage(channel), FAILED);
}

TEST_F(ChannelManagerUnitTest, CloseEpollFdReleasesDescriptor) {
  const int fd = epoll_create1(0);
  ASSERT_GE(fd, 0);
  const int wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  ASSERT_GE(wakeup_fd, 0);
  manager_.epoll_fd_ = fd;
  manager_.epoll_wakeup_fd_ = wakeup_fd;
  manager_.CloseEpollFd();
  EXPECT_EQ(manager_.epoll_fd_, -1);
  EXPECT_EQ(manager_.epoll_wakeup_fd_, -1);
  errno = 0;
  EXPECT_EQ(fcntl(fd, F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
  errno = 0;
  EXPECT_EQ(fcntl(wakeup_fd, F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
}

TEST_F(ChannelManagerUnitTest, CloseEpollFdIsIdempotent) {
  manager_.epoll_fd_ = -1;
  manager_.CloseEpollFd();
  EXPECT_EQ(manager_.epoll_fd_, -1);
}

TEST_F(ChannelManagerUnitTest, FinalizeClosesEpollFd) {
  const int fd = epoll_create1(0);
  ASSERT_GE(fd, 0);
  manager_.epoll_fd_ = fd;
  EXPECT_EQ(manager_.Finalize(), SUCCESS);
  EXPECT_EQ(manager_.epoll_fd_, -1);
  errno = 0;
  EXPECT_EQ(fcntl(fd, F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
}

TEST_F(ChannelManagerUnitTest, InitializeRollsBackEpollFdWhenWakeupEventfdFails) {
  g_last_epoll_create_fd.store(-1);
  g_fail_next_eventfd.store(true);
  HIXL_MAKE_GUARD(disarm, ([]() {
                    g_fail_next_eventfd.store(false);
                    g_fail_next_epoll_ctl.store(false);
                  }));

  EXPECT_EQ(manager_.Initialize(nullptr), FAILED);

  const int32_t epoll_fd = g_last_epoll_create_fd.load(std::memory_order_acquire);
  EXPECT_GE(epoll_fd, 0) << "the epoll fd created before the failure must have been observed";
  EXPECT_FALSE(IsFdOpen(epoll_fd)) << "the epoll fd must be closed when the wakeup eventfd cannot be created";
  EXPECT_EQ(manager_.epoll_fd_, -1);
  EXPECT_EQ(manager_.epoll_wakeup_fd_, -1);
  EXPECT_FALSE(manager_.msg_receiver_.joinable()) << "no worker thread may start when Initialize fails";
}

TEST_F(ChannelManagerUnitTest, InitializeRollsBackWakeupFdWhenEpollCtlFails) {
  g_last_epoll_create_fd.store(-1);
  g_last_epoll_ctl_fd.store(-1);
  g_fail_next_epoll_ctl.store(true);
  HIXL_MAKE_GUARD(disarm, ([]() {
                    g_fail_next_eventfd.store(false);
                    g_fail_next_epoll_ctl.store(false);
                  }));

  EXPECT_EQ(manager_.Initialize(nullptr), FAILED);

  const int32_t epoll_fd = g_last_epoll_create_fd.load(std::memory_order_acquire);
  const int32_t wakeup_fd = g_last_epoll_ctl_fd.load(std::memory_order_acquire);
  EXPECT_GE(epoll_fd, 0);
  EXPECT_GE(wakeup_fd, 0) << "the wakeup eventfd must have been created before epoll_ctl was called";
  EXPECT_FALSE(IsFdOpen(wakeup_fd)) << "the wakeup eventfd must be closed when it cannot be added to epoll";
  EXPECT_FALSE(IsFdOpen(epoll_fd)) << "the epoll fd must be closed as well";
  EXPECT_EQ(manager_.epoll_fd_, -1);
  EXPECT_EQ(manager_.epoll_wakeup_fd_, -1);
  EXPECT_FALSE(manager_.msg_receiver_.joinable()) << "no worker thread may start when Initialize fails";
}

TEST_F(ChannelManagerUnitTest, DestructorClosesEpollFd) {
  int fd = -1;
  int wakeup_fd = -1;
  {
    ChannelManager mgr;
    fd = epoll_create1(0);
    ASSERT_GE(fd, 0);
    wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    ASSERT_GE(wakeup_fd, 0);
    mgr.epoll_fd_ = fd;
    mgr.epoll_wakeup_fd_ = wakeup_fd;
  }
  errno = 0;
  EXPECT_EQ(fcntl(fd, F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
  errno = 0;
  EXPECT_EQ(fcntl(wakeup_fd, F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
}

TEST_F(ChannelManagerUnitTest, DestructorDoesNotPropagateExceptions) {
  // Finalize() allocates while collecting channels, so the destructor must swallow any exception it may throw.
  static_assert(std::is_nothrow_destructible<ChannelManager>::value,
                "ChannelManager destructor must not propagate exceptions");
  EXPECT_NO_THROW({ ChannelManager mgr; });
}

TEST_F(ChannelManagerUnitTest, DestructorExceptionsStillCloseEpollFd) {
  // 析构函数的 catch 分支会在 bad_alloc 下调用 CloseEpollFd()，它自身必须不抛异常，
  // 否则异常会从 noexcept 析构函数漏出并触发 std::terminate。
  static_assert(noexcept(std::declval<ChannelManager &>().CloseEpollFd()),
                "CloseEpollFd must be noexcept so the destructor's catch path cannot throw");
  // 模拟 Finalize() 被异常中断后的状态：epoll_fd_ 仍被持有，catch 分支需要兜底关闭它。
  const int fd = epoll_create1(0);
  ASSERT_GE(fd, 0);
  manager_.epoll_fd_ = fd;
  manager_.CloseEpollFd();
  EXPECT_EQ(manager_.epoll_fd_, -1);
  errno = 0;
  EXPECT_EQ(fcntl(fd, F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
  // Finalize() 已关闭 fd 时 catch 仍可能再调一次，重复调用必须安全。
  manager_.CloseEpollFd();
  EXPECT_EQ(manager_.epoll_fd_, -1);
}

TEST_F(ChannelManagerUnitTest, HandleEpollEventsDrainsWakeupFd) {
  manager_.epoll_fd_ = epoll_create1(0);
  ASSERT_GE(manager_.epoll_fd_, 0);
  manager_.epoll_wakeup_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  ASSERT_GE(manager_.epoll_wakeup_fd_, 0);
  HIXL_MAKE_GUARD(close_fds, ([this]() { manager_.CloseEpollFd(); }));
  epoll_event event{};
  event.events = EPOLLIN;
  event.data.fd = manager_.epoll_wakeup_fd_;
  ASSERT_EQ(epoll_ctl(manager_.epoll_fd_, EPOLL_CTL_ADD, manager_.epoll_wakeup_fd_, &event), 0);
  const uint64_t wake_val = 1ULL;
  ASSERT_EQ(write(manager_.epoll_wakeup_fd_, &wake_val, sizeof(wake_val)), static_cast<ssize_t>(sizeof(wake_val)));

  EXPECT_EQ(manager_.HandleEpoolEvents(), SUCCESS);

  uint64_t counter = 0ULL;
  errno = 0;
  EXPECT_EQ(read(manager_.epoll_wakeup_fd_, &counter, sizeof(counter)), -1);
  EXPECT_EQ(errno, EAGAIN);
}

TEST_F(ChannelManagerUnitTest, FinalizeWakesReceiverThreadBeforeEpollTimeout) {
  const int32_t epoll_wait_entries = g_epoll_wait_entries.load(std::memory_order_acquire);
  const int32_t wakeup_returns = g_epoll_wakeup_returns.load(std::memory_order_acquire);
  ASSERT_EQ(manager_.Initialize(nullptr), SUCCESS);
  ASSERT_GE(manager_.epoll_wakeup_fd_, 0);
  const int epoll_fd = manager_.epoll_fd_;
  const int wakeup_fd = manager_.epoll_wakeup_fd_;
  g_wakeup_event_fd.store(wakeup_fd, std::memory_order_release);
  HIXL_MAKE_GUARD(clear_wakeup_fd, ([]() { g_wakeup_event_fd.store(-1, std::memory_order_release); }));
  ASSERT_TRUE(WaitForEpollWaitEntries(epoll_wait_entries + 1));

  EXPECT_EQ(manager_.Finalize(), SUCCESS);

  EXPECT_GT(g_epoll_wakeup_returns.load(std::memory_order_acquire), wakeup_returns)
      << "the receiver thread must be woken up by the wakeup fd instead of waiting for the epoll timeout";
  EXPECT_FALSE(manager_.msg_receiver_.joinable());
  EXPECT_FALSE(manager_.heartbeat_sender_.joinable());
  EXPECT_FALSE(manager_.ack_processor_.joinable());
  EXPECT_EQ(manager_.epoll_wakeup_fd_, -1);
  EXPECT_EQ(manager_.epoll_fd_, -1);
  EXPECT_FALSE(IsFdOpen(epoll_fd));
  EXPECT_FALSE(IsFdOpen(wakeup_fd));
}

TEST_F(ChannelManagerUnitTest, RepeatedFinalizeAfterInitializeIsSafe) {
  ASSERT_EQ(manager_.Initialize(nullptr), SUCCESS);
  ASSERT_EQ(manager_.Finalize(), SUCCESS);

  EXPECT_EQ(manager_.Finalize(), SUCCESS);
  EXPECT_EQ(manager_.epoll_wakeup_fd_, -1);
  EXPECT_EQ(manager_.epoll_fd_, -1);
}

TEST_F(ChannelManagerUnitTest, HandleDisconnectMessageRejectsMismatchedOrClientChannel) {
  int fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  HIXL_MAKE_GUARD(close_fds, ([&fds]() {
                    close(fds[0]);
                    close(fds[1]);
                  }));

  ChannelInfo info{};
  info.channel_type = ChannelType::kServer;
  info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(info);
  channel->connection_ = hixl::test::Connection(fds[0]);
  HIXL_MAKE_GUARD(clear_conn, ([&channel]() { channel->connection_.reset(); }));

  ChannelDisconnectMsg forged{};
  forged.channel_id = "other_victim_channel";
  forged.req_id = 11U;
  std::string body;
  ASSERT_EQ(ControlMsgHandler::Serialize(forged, body), SUCCESS);

  EXPECT_EQ(manager_.HandleDisconnectMessage(channel, body), SUCCESS);
  EXPECT_FALSE(channel->IsPeerDisconnected());

  ProtocolHeader header{};
  ASSERT_EQ(read(fds[1], &header, sizeof(header)), static_cast<ssize_t>(sizeof(header)));
  EXPECT_EQ(header.magic, kMagicNumber);
  int32_t msg_type = 0;
  ASSERT_EQ(read(fds[1], &msg_type, sizeof(msg_type)), static_cast<ssize_t>(sizeof(msg_type)));
  EXPECT_EQ(msg_type, static_cast<int32_t>(ControlMsgType::kDisconnectResp));
  std::string resp_body(header.body_size - sizeof(ControlMsgType), '\0');
  ASSERT_EQ(read(fds[1], resp_body.data(), resp_body.size()), static_cast<ssize_t>(resp_body.size()));
  ChannelDisconnectResp resp{};
  ASSERT_EQ(ControlMsgHandler::Deserialize(resp_body.c_str(), resp), SUCCESS);
  EXPECT_EQ(resp.req_id, 11U);
  EXPECT_EQ(resp.error_code, static_cast<uint32_t>(PARAM_INVALID));
}

TEST_F(ChannelManagerUnitTest, HandleDisconnectMessageCompletesPeerDisconnectOnServerChannel) {
  int fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  HIXL_MAKE_GUARD(close_peer, ([&fds]() { close(fds[1]); }));
  manager_.epoll_fd_ = epoll_create1(0);
  ASSERT_GE(manager_.epoll_fd_, 0);

  ChannelInfo info{};
  info.channel_type = ChannelType::kServer;
  info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(info);
  auto server_conn = hixl::CtrlMsgPluginTestAccess::Own(fds[0]);
  ASSERT_EQ(channel->SetSocketNonBlocking(server_conn), SUCCESS);
  manager_.channels_[{ChannelType::kServer, kChannelId}] = channel;
  ASSERT_EQ(manager_.AddSocketToEpoll(server_conn, channel), SUCCESS);

  ChannelDisconnectMsg req{};
  req.channel_id = kChannelId;
  req.req_id = 42U;
  ASSERT_EQ(ControlMsgHandler::SendMsg(hixl::test::Connection(fds[1]), ControlMsgType::kDisconnect, req, 1000000U),
            SUCCESS);

  ASSERT_EQ(manager_.HandleEpoolEvents(), SUCCESS);
  EXPECT_EQ(manager_.GetChannel(ChannelType::kServer, kChannelId), nullptr);
  EXPECT_TRUE(channel->IsFinalized());
  EXPECT_EQ(server_conn->Fd(), -1);

  ProtocolHeader header{};
  ASSERT_EQ(read(fds[1], &header, sizeof(header)), static_cast<ssize_t>(sizeof(header)));
  EXPECT_EQ(header.magic, kMagicNumber);
  int32_t msg_type = 0;
  ASSERT_EQ(read(fds[1], &msg_type, sizeof(msg_type)), static_cast<ssize_t>(sizeof(msg_type)));
  EXPECT_EQ(msg_type, static_cast<int32_t>(ControlMsgType::kDisconnectResp));
  std::string resp_body(header.body_size - sizeof(ControlMsgType), '\0');
  ASSERT_EQ(read(fds[1], resp_body.data(), resp_body.size()), static_cast<ssize_t>(resp_body.size()));
  ChannelDisconnectResp resp{};
  ASSERT_EQ(ControlMsgHandler::Deserialize(resp_body.c_str(), resp), SUCCESS);
  EXPECT_EQ(resp.req_id, 42U);
  EXPECT_EQ(resp.error_code, static_cast<uint32_t>(SUCCESS));
}

TEST_F(ChannelManagerUnitTest, HandleReadEventCleansServerChannelOnPlaintextEof) {
  int fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  manager_.epoll_fd_ = epoll_create1(0);
  ASSERT_GE(manager_.epoll_fd_, 0);

  ChannelInfo info{};
  info.channel_type = ChannelType::kServer;
  info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(info);
  auto server_conn = hixl::CtrlMsgPluginTestAccess::Own(fds[0]);
  ASSERT_EQ(channel->SetSocketNonBlocking(server_conn), SUCCESS);
  manager_.channels_[{ChannelType::kServer, kChannelId}] = channel;
  ASSERT_EQ(manager_.AddSocketToEpoll(server_conn, channel), SUCCESS);

  close(fds[1]);
  ASSERT_EQ(manager_.HandleEpoolEvents(), SUCCESS);
  EXPECT_EQ(manager_.GetChannel(ChannelType::kServer, kChannelId), nullptr);
  EXPECT_TRUE(channel->IsPeerDisconnected());
  EXPECT_TRUE(channel->IsFinalized());
}

TEST_F(ChannelManagerUnitTest, HandleNotifyAckPassesReceivingChannelId) {
  std::string received_channel_id;
  uint64_t received_req_id = 0U;
  manager_.RegisterNotifyAckCallback([&](const std::string &channel_id, uint64_t req_id) {
    received_channel_id = channel_id;
    received_req_id = req_id;
  });
  ChannelInfo info{};
  info.channel_type = ChannelType::kClient;
  info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(info);
  NotifyAck ack{99U};
  std::string body;
  ASSERT_EQ(ControlMsgHandler::Serialize(ack, body), SUCCESS);

  EXPECT_EQ(manager_.HandleNotifyAckMessage(channel, body), SUCCESS);
  EXPECT_EQ(received_channel_id, kChannelId);
  EXPECT_EQ(received_req_id, 99U);
}

TEST_F(ChannelManagerUnitTest, HandleSocketEventKeepsServerChannelAliveWhenNotifyQueueFull) {
  int fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  hixl::ScopeGuard close_peer([&fds]() {
    if (fds[1] >= 0) {
      close(fds[1]);
    }
  });
  manager_.epoll_fd_ = epoll_create1(0);
  ASSERT_GE(manager_.epoll_fd_, 0);

  ChannelInfo info{};
  info.channel_type = ChannelType::kServer;
  info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(info);
  auto server_conn = hixl::CtrlMsgPluginTestAccess::Own(fds[0]);
  ASSERT_EQ(channel->SetSocketNonBlocking(server_conn), SUCCESS);
  manager_.channels_[{ChannelType::kServer, kChannelId}] = channel;
  ASSERT_EQ(manager_.AddSocketToEpoll(server_conn, channel), SUCCESS);

  for (size_t i = 0; i < kMaxNotifyStorageSize; ++i) {
    channel->notify_messages_.push_back(NotifyMsg{i, "n", "m"});
  }

  NotifyMsg extra_notify{kMaxNotifyStorageSize, "overflow", "msg"};
  ASSERT_EQ(ControlMsgHandler::SendMsg(hixl::test::Connection(fds[1]), ControlMsgType::kNotify, extra_notify, 1000000U),
            SUCCESS);

  // Recoverable per-message error (full notify queue) must drop only the message and keep the server channel alive.
  EXPECT_EQ(manager_.HandleSocketEvent(server_conn->Fd()), SUCCESS);
  EXPECT_EQ(manager_.GetChannel(ChannelType::kServer, kChannelId), channel);
  EXPECT_FALSE(channel->IsPeerDisconnected());
  EXPECT_FALSE(channel->IsFinalized());
  EXPECT_EQ(channel->notify_messages_.size(), kMaxNotifyStorageSize);
}

bool CreateLoopbackTcpPair(int &server_fd, int &client_fd) {
  server_fd = -1;
  client_fd = -1;
  int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (listen_fd < 0) {
    return false;
  }
  hixl::ScopeGuard close_listen([&listen_fd]() {
    if (listen_fd >= 0) {
      (void)close(listen_fd);
    }
  });
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || listen(listen_fd, 1) != 0) {
    return false;
  }
  socklen_t addr_len = sizeof(addr);
  if (getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &addr_len) != 0) {
    return false;
  }
  int cfd = socket(AF_INET, SOCK_STREAM, 0);
  if (cfd < 0) {
    return false;
  }
  if (connect(cfd, reinterpret_cast<sockaddr *>(&addr), addr_len) != 0) {
    (void)close(cfd);
    return false;
  }
  int sfd = accept(listen_fd, nullptr, nullptr);
  if (sfd < 0) {
    (void)close(cfd);
    return false;
  }
  server_fd = sfd;
  client_fd = cfd;
  return true;
}

void ResetTcpPeer(int &peer_fd) {
  linger l{1, 0};
  ASSERT_EQ(setsockopt(peer_fd, SOL_SOCKET, SO_LINGER, &l, sizeof(l)), 0);
  ASSERT_EQ(close(peer_fd), 0);
  peer_fd = -1;
}

class ScopedLogCapture {
 public:
  explicit ScopedLogCapture(int level = DLOG_INFO)
      : prev_level_(llm::SlogStub::GetInstance()->GetLevel()), stub_(std::make_shared<llm::LogCaptureStub>()) {
    stub_->SetLevel(level);
    llm::SlogStub::SetInstance(stub_);
  }

  ~ScopedLogCapture() {
    llm::SlogStub::SetInstance(nullptr);
    // Destroy stub_ before restoring prev_level_ because ~SlogStub() resets ge_log_level to DLOG_ERROR.
    stub_.reset();
    llm::SlogStub::GetInstance()->SetLevel(prev_level_);
  }

  bool Contains(const std::string &first, const std::string &second = "") const {
    for (const auto &line : stub_->GetCapturedLogs()) {
      if (line.find(first) != std::string::npos && (second.empty() || line.find(second) != std::string::npos)) {
        return true;
      }
    }
    return false;
  }

 private:
  int prev_level_;
  std::shared_ptr<llm::LogCaptureStub> stub_;
};

void CloseFdIfOpen(int &fd) {
  if (fd >= 0) {
    (void)close(fd);
    fd = -1;
  }
}

TEST_F(ChannelManagerUnitTest, HandleReadEventLogsInfoOnResetDuringDisconnect) {
  int server_fd = -1;
  int client_fd = -1;
  ASSERT_TRUE(CreateLoopbackTcpPair(server_fd, client_fd));
  hixl::ScopeGuard close_fds([&]() {
    CloseFdIfOpen(server_fd);
    CloseFdIfOpen(client_fd);
  });

  ScopedLogCapture log_capture(DLOG_INFO);
  manager_.epoll_fd_ = epoll_create1(0);
  ASSERT_GE(manager_.epoll_fd_, 0);
  bool closed_notified = false;
  manager_.SetChannelClosedCallback(
      [&closed_notified](const std::string &id) { closed_notified = (id == kChannelId); });

  ChannelInfo info{};
  info.channel_type = ChannelType::kClient;
  info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(info);
  auto client_conn = hixl::CtrlMsgPluginTestAccess::Own(client_fd);
  client_fd = -1;
  ASSERT_EQ(channel->SetSocketNonBlocking(client_conn), SUCCESS);
  ASSERT_EQ(manager_.AddSocketToEpoll(client_conn, channel), SUCCESS);
  channel->StopHeartbeat();
  ASSERT_TRUE(channel->IsDisconnecting());

  ASSERT_NO_FATAL_FAILURE(ResetTcpPeer(server_fd));
  ASSERT_EQ(manager_.HandleEpoolEvents(), SUCCESS);
  EXPECT_TRUE(channel->IsPeerDisconnected());
  EXPECT_TRUE(closed_notified);
  EXPECT_TRUE(log_capture.Contains("[INFO]", "Connection reset by peer during disconnect"));
  EXPECT_FALSE(log_capture.Contains("[WARNING]"));
  EXPECT_FALSE(log_capture.Contains("[ERROR]"));
}

TEST_F(ChannelManagerUnitTest, HandleReadEventLogsWarningOnUnexpectedPeerReset) {
  int server_fd = -1;
  int client_fd = -1;
  ASSERT_TRUE(CreateLoopbackTcpPair(server_fd, client_fd));
  hixl::ScopeGuard close_fds([&]() {
    CloseFdIfOpen(server_fd);
    CloseFdIfOpen(client_fd);
  });

  ScopedLogCapture log_capture(DLOG_INFO);
  manager_.epoll_fd_ = epoll_create1(0);
  ASSERT_GE(manager_.epoll_fd_, 0);
  ChannelInfo info{};
  info.channel_type = ChannelType::kServer;
  info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(info);
  auto server_conn = hixl::CtrlMsgPluginTestAccess::Own(server_fd);
  server_fd = -1;
  ASSERT_EQ(channel->SetSocketNonBlocking(server_conn), SUCCESS);
  manager_.channels_[{ChannelType::kServer, kChannelId}] = channel;
  ASSERT_EQ(manager_.AddSocketToEpoll(server_conn, channel), SUCCESS);

  ASSERT_NO_FATAL_FAILURE(ResetTcpPeer(client_fd));
  ASSERT_EQ(manager_.HandleEpoolEvents(), SUCCESS);
  EXPECT_EQ(manager_.GetChannel(ChannelType::kServer, kChannelId), nullptr);
  EXPECT_TRUE(channel->IsPeerDisconnected());
  EXPECT_TRUE(channel->IsFinalized());
  EXPECT_TRUE(log_capture.Contains("[WARNING]", "Connection reset by peer"));
  EXPECT_FALSE(log_capture.Contains("[ERROR]"));
}

TEST_F(ChannelManagerUnitTest, HandleReadEventLogsErrorOnNonResetRecvFailure) {
  const int raw_fd = socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(raw_fd, 0);

  ScopedLogCapture log_capture(DLOG_INFO);
  ChannelInfo info{};
  info.channel_type = ChannelType::kServer;
  info.channel_id = kChannelId;
  auto channel = std::make_shared<CommChannel>(info);
  auto conn = hixl::CtrlMsgPluginTestAccess::Own(raw_fd);
  ASSERT_EQ(channel->SetSocketNonBlocking(conn), SUCCESS);

  // An unconnected SOCK_STREAM socket returns ENOTCONN on recv(), exercising the non-ECONNRESET error path.
  EXPECT_EQ(manager_.HandleReadEvent(channel), FAILED);
  EXPECT_TRUE(channel->IsPeerDisconnected());
  EXPECT_TRUE(log_capture.Contains("[ERROR]", "Call api:recv failed"));
}
}  // namespace adxl
