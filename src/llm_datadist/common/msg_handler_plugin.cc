/**
 * Copyright (c) 2025-2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "msg_handler_plugin.h"
#include <unistd.h>
#include <cstring>
#include <cerrno>
#include <sys/eventfd.h>
#include <sys/poll.h>
#include <sys/socket.h>
#include <securec.h>
#include "common/llm_utils.h"
#include "common/llm_checker.h"
#include "common/llm_scope_guard.h"
#include "common/ctrl_msg_plugin.h"

namespace llm {
namespace {
constexpr int32_t kListenBacklog = 1024;
constexpr uint32_t kMaxInflightConnections = 128U;
constexpr int64_t kDefaultSleepTime = 1;
constexpr uint32_t kMagicNumber = 0xA4B3C2D1;
constexpr int32_t kAcceptPollTimeoutMs = 1000;
constexpr int32_t kInflightWaitMs = 100;

ge::Status ToGeStatus(hixl::Status status, ge::Status default_err) {
  if (status == hixl::SUCCESS) {
    return ge::SUCCESS;
  }
  if (status == hixl::TIMEOUT) {
    return ge::LLM_TIMEOUT;
  }
  if (status == hixl::PARAM_INVALID) {
    return ge::LLM_PARAM_INVALID;
  }
  return default_err;
}
}  // namespace

ge::Status MsgHandlerPlugin::Initialize() {
  listener_connection_ = MakeShared<hixl::CtrlMsgPlugin>();
  LLM_CHECK_NOTNULL(listener_connection_);
  return ToGeStatus(listener_connection_->Initialize(), ge::FAILED);
}

void MsgHandlerPlugin::ListenClose() {
  if (listener_connection_ != nullptr) {
    (void)listener_connection_->Close();
  }
  if (listener_wakeup_fd_ >= 0) {
    const int32_t wakeup_fd = listener_wakeup_fd_;
    listener_wakeup_fd_ = -1;
    (void)close(wakeup_fd);
  }
}

void MsgHandlerPlugin::RegisterConnectedProcess(ConnectedProcess proc) {
  connected_process_ = proc;
}

ge::Status MsgHandlerPlugin::DoConnectedProcess(const hixl::CtrlMsgPluginPtr &connection) {
  LLM_DISMISSABLE_GUARD(close_connection, ([connection]() { connection->Close(); }));
  LLM_CHK_BOOL_RET_STATUS(aclrtSetCurrentContext(aclrt_context_) == ACL_SUCCESS, ge::LLM_PARAM_INVALID,
                          "Set aclrt context failed.");
  constexpr int32_t kMillisPerSecond = 1000;
  struct timeval timeout;
  timeout.tv_sec = kServerReadTimeoutMs / kMillisPerSecond;
  timeout.tv_usec = 0;
  auto socket_ret = setsockopt(connection->Fd(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  LLM_CHK_BOOL_RET_STATUS(socket_ret == 0, ge::FAILED,
                          "Failed to setsockopt(SO_RCVTIMEO), socket_ret:%d, error msg:%s, errno:%d", socket_ret,
                          strerror(errno), errno);
  LLM_CHK_STATUS_RET(ToGeStatus(connection->SetTcpNoDelay(), ge::FAILED), "Failed to set TCP_NODELAY, connection:%s",
                     connection->Desc().c_str());
  LLM_CHK_STATUS_RET(ToGeStatus(connection->HandshakeServer(), ge::FAILED),
                     "Failed to finish TLS handshake, connection:%s", connection->Desc().c_str());
  bool keep_connection = false;
  connected_process_(connection, keep_connection);
  if (keep_connection) {
    LLM_DISMISS_GUARD(close_connection);
    return ge::SUCCESS;
  }
  socket_ret = shutdown(connection->Fd(), SHUT_RDWR);
  LLM_CHK_BOOL_RET_STATUS(socket_ret == 0, ge::FAILED,
                          "Failed to shutdown conn_fd, connection may be incomplete, "
                          "socket_ret:%d, error msg:%s, errno:%d",
                          socket_ret, strerror(errno), errno);
  return ge::SUCCESS;
}

bool MsgHandlerPlugin::WaitForInflightSlot() {
  if (inflight_connections_.load(std::memory_order_acquire) < kMaxInflightConnections) {
    return listener_running_.load(std::memory_order_acquire);
  }
  std::unique_lock<std::mutex> lock(inflight_mutex_);
  (void)inflight_cv_.wait_for(lock, std::chrono::milliseconds(kInflightWaitMs), [this]() {
    return !listener_running_.load(std::memory_order_acquire) ||
           inflight_connections_.load(std::memory_order_acquire) < kMaxInflightConnections;
  });
  return listener_running_.load(std::memory_order_acquire) &&
         inflight_connections_.load(std::memory_order_acquire) < kMaxInflightConnections;
}

bool MsgHandlerPlugin::TryAcquireInflightSlot() {
  uint32_t current = inflight_connections_.load(std::memory_order_relaxed);
  while (current < kMaxInflightConnections) {
    if (inflight_connections_.compare_exchange_weak(current, current + 1U, std::memory_order_acq_rel,
                                                    std::memory_order_relaxed)) {
      return true;
    }
  }
  return false;
}

void MsgHandlerPlugin::ReleaseInflightSlot() {
  std::unique_lock<std::mutex> lock(inflight_mutex_);
  uint32_t current = inflight_connections_.load(std::memory_order_relaxed);
  while (current > 0U) {
    if (inflight_connections_.compare_exchange_weak(current, current - 1U, std::memory_order_acq_rel,
                                                    std::memory_order_relaxed)) {
      break;
    }
  }
  lock.unlock();
  inflight_cv_.notify_one();
}

ge::Status MsgHandlerPlugin::DoAccept() {
  if (!listener_running_) {
    return ge::SUCCESS;
  }
  // Pause accept before pulling sockets from the kernel listen backlog when at capacity so pending peers
  // stay queued cleanly in the kernel instead of being accepted and closed.
  if (!TryAcquireInflightSlot()) {
    return ge::SUCCESS;
  }
  LLM_DISMISSABLE_GUARD(release_slot, ([this]() { ReleaseInflightSlot(); }));
  hixl::CtrlMsgPluginPtr connection;
  const auto status = listener_connection_->Accept(connection);
  LLM_CHK_BOOL_RET_STATUS(status == hixl::SUCCESS, ge::FAILED, "Failed to accept, hixl_status:%u", status);
  if (connection == nullptr) {
    return ge::SUCCESS;
  }
  LLM_DISMISSABLE_GUARD(close_connection, ([connection]() { (void)connection->Close(); }));
  auto task = thread_pool_->commit([this, connection]() {
    LLM_MAKE_GUARD(release_task_slot, ([this]() { ReleaseInflightSlot(); }));
    (void)DoConnectedProcess(connection);
  });
  LLM_CHK_BOOL_RET_STATUS(task.valid(), ge::FAILED, "Failed to submit connection task");
  LLM_DISMISS_GUARD(release_slot);
  LLM_DISMISS_GUARD(close_connection);
  return ge::SUCCESS;
}

ge::Status MsgHandlerPlugin::StartDaemon(const std::string &ip, uint32_t listen_port) {
  LLM_CHK_BOOL_RET_STATUS(!listener_running_, ge::FAILED, "Control listener is already running");
  LLM_ASSERT_RT_OK(aclrtGetCurrentContext(&aclrt_context_));
  LLM_CHK_STATUS_RET(Initialize(), "Failed to initialize control listener");
  LLM_CHK_STATUS_RET(ToGeStatus(listener_connection_->Listen(ip, listen_port, kListenBacklog), ge::FAILED),
                     "Failed to listen on %s:%u", ip.c_str(), listen_port);
  LLM_DISMISSABLE_GUARD(fail_guard, ([this]() { ListenClose(); }));
  listener_wakeup_fd_ = eventfd(0U, EFD_NONBLOCK | EFD_CLOEXEC);
  const int32_t wakeup_errno = errno;
  LLM_CHK_BOOL_RET_STATUS(listener_wakeup_fd_ >= 0, ge::FAILED,
                          "Failed to create listener wakeup eventfd, errno:%d, msg:%s.", wakeup_errno,
                          strerror(wakeup_errno));
  constexpr uint32_t kThreadPoolSize = 16U;
  thread_pool_ = MakeUnique<LLMThreadPool>("ge_llm_mhp", kThreadPoolSize);
  LLM_CHECK_NOTNULL(thread_pool_);
  inflight_connections_.store(0U, std::memory_order_release);
  listener_running_ = true;
  listener_ = std::thread([this]() {
    while (listener_running_) {
      if (!WaitForInflightSlot()) {
        continue;
      }
      struct pollfd pfds[2] = {};
      pfds[0].fd = listener_connection_->Fd();
      pfds[0].events = POLLIN;
      pfds[1].fd = listener_wakeup_fd_;
      pfds[1].events = POLLIN;
      const int pret = poll(pfds, 2, kAcceptPollTimeoutMs);
      if (pret <= 0) {
        continue;
      }
      if (pfds[1].revents != 0) {
        uint64_t drained = 0ULL;
        const ssize_t nread = read(listener_wakeup_fd_, &drained, sizeof(drained));
        if (nread < 0 && errno != EAGAIN && errno != EINTR) {
          const int32_t drain_errno = errno;
          LLMLOGW("Failed to drain listener wakeup fd:%d, errno:%d, msg:%s.", listener_wakeup_fd_, drain_errno,
                  strerror(drain_errno));
        }
        continue;
      }
      auto ret = DoAccept();
      if (ret != ge::SUCCESS && listener_running_) {
        std::this_thread::sleep_for(std::chrono::seconds(kDefaultSleepTime));
      }
    }
  });
  LLM_DISMISS_GUARD(fail_guard);
  return ge::SUCCESS;
}

ge::Status MsgHandlerPlugin::SendMsg(const hixl::CtrlMsgPluginPtr &connection, int32_t msg_type,
                                     const std::string &msg_str) {
  LLM_CHECK_NOTNULL(connection);
  auto ret = connection->Send(&kMagicNumber, sizeof(kMagicNumber));
  LLM_CHK_BOOL_RET_STATUS(ret == hixl::SUCCESS, ge::FAILED,
                          "Call api:CtrlMsgPlugin::Send magic number failed, hixl_status:%u, connection:%s", ret,
                          connection->Desc().c_str());
  uint64_t length = msg_str.size() + sizeof(msg_type);
  ret = connection->Send(&length, sizeof(length));
  LLM_CHK_BOOL_RET_STATUS(ret == hixl::SUCCESS, ge::FAILED,
                          "Call api:CtrlMsgPlugin::Send message length failed, hixl_status:%u, connection:%s", ret,
                          connection->Desc().c_str());
  ret = connection->Send(&msg_type, sizeof(msg_type));
  LLM_CHK_BOOL_RET_STATUS(ret == hixl::SUCCESS, ge::FAILED,
                          "Call api:CtrlMsgPlugin::Send message type failed, hixl_status:%u, connection:%s, type:%d",
                          ret, connection->Desc().c_str(), msg_type);
  ret = connection->Send(msg_str.data(), msg_str.size());
  LLM_CHK_BOOL_RET_STATUS(ret == hixl::SUCCESS, ge::FAILED,
                          "Call api:CtrlMsgPlugin::Send message body failed, hixl_status:%u, connection:%s, "
                          "size:%zu bytes",
                          ret, connection->Desc().c_str(), msg_str.size());
  return ge::SUCCESS;
}

ge::Status MsgHandlerPlugin::RecvMsg(const hixl::CtrlMsgPluginPtr &connection, int32_t &msg_type,
                                     std::vector<char> &msg, int32_t timeout_ms) {
  LLM_CHK_BOOL_RET_STATUS(connection != nullptr, ge::FAILED, "Cannot receive message: control connection is null");
  LLM_CHK_BOOL_RET_STATUS(timeout_ms > 0, ge::FAILED, "Invalid receive timeout:%d ms, must be positive", timeout_ms);
  uint32_t magic_number = 0U;
  auto ret = connection->Recv(&magic_number, sizeof(magic_number), static_cast<uint32_t>(timeout_ms));
  LLM_CHK_BOOL_RET_STATUS(ret == hixl::SUCCESS, ge::FAILED,
                          "Call api:CtrlMsgPlugin::Recv magic number failed, hixl_status:%u, connection:%s, "
                          "timeout:%d ms",
                          ret, connection->Desc().c_str(), timeout_ms);
  LLM_CHK_BOOL_RET_STATUS(magic_number == kMagicNumber, ge::FAILED, "Failed to check recv magic num:%u", magic_number);
  const static size_t kMaxLength = 1ULL << 20;
  uint64_t length = 0;
  ret = connection->Recv(&length, sizeof(length), static_cast<uint32_t>(timeout_ms));
  LLM_CHK_BOOL_RET_STATUS(ret == hixl::SUCCESS, ge::FAILED,
                          "Call api:CtrlMsgPlugin::Recv message length failed, hixl_status:%u, connection:%s, "
                          "timeout:%d ms",
                          ret, connection->Desc().c_str(), timeout_ms);
  LLM_CHK_BOOL_RET_STATUS(length <= kMaxLength && length >= sizeof(int32_t), ge::FAILED,
                          "Failed to check msg len:%lu, must in range: [%zu, %zu]", length, sizeof(int32_t),
                          kMaxLength);
  int32_t type = 0;
  ret = connection->Recv(&type, sizeof(type), static_cast<uint32_t>(timeout_ms));
  LLM_CHK_BOOL_RET_STATUS(ret == hixl::SUCCESS, ge::FAILED,
                          "Call api:CtrlMsgPlugin::Recv message type failed, hixl_status:%u, connection:%s, "
                          "timeout:%d ms",
                          ret, connection->Desc().c_str(), timeout_ms);
  msg_type = type;
  size_t msg_len = static_cast<size_t>(length) - sizeof(int32_t);
  msg.resize(msg_len + 1U);
  ret = connection->Recv(msg.data(), msg_len, static_cast<uint32_t>(timeout_ms));
  LLM_CHK_BOOL_RET_STATUS(ret == hixl::SUCCESS, ge::FAILED,
                          "Call api:CtrlMsgPlugin::Recv message body failed, hixl_status:%u, connection:%s, "
                          "size:%zu bytes, timeout:%d ms",
                          ret, connection->Desc().c_str(), msg_len, timeout_ms);
  msg[msg_len] = '\0';
  return ge::SUCCESS;
}

MsgFrameStatus MsgHandlerPlugin::TryDecodeMsg(std::vector<uint8_t> &pending, int32_t &msg_type,
                                              std::vector<char> &msg) {
  constexpr size_t kMagicBytes = sizeof(uint32_t);
  constexpr size_t kLengthBytes = sizeof(uint64_t);
  constexpr size_t kHeaderBytes = kMagicBytes + kLengthBytes;
  constexpr size_t kMaxLength = 1ULL << 20;
  if (pending.size() < kHeaderBytes) {
    return MsgFrameStatus::kNeedMore;
  }
  uint32_t magic = 0U;
  uint64_t length = 0U;
  if (memcpy_s(&magic, sizeof(magic), pending.data(), sizeof(magic)) != EOK) {
    return MsgFrameStatus::kFatal;
  }
  if (memcpy_s(&length, sizeof(length), pending.data() + kMagicBytes, sizeof(length)) != EOK) {
    return MsgFrameStatus::kFatal;
  }
  if (magic != kMagicNumber || length < sizeof(int32_t) || length > kMaxLength) {
    return MsgFrameStatus::kFatal;
  }
  const size_t frame_bytes = kHeaderBytes + static_cast<size_t>(length);
  if (pending.size() < frame_bytes) {
    return MsgFrameStatus::kNeedMore;
  }
  int32_t type = 0;
  if (memcpy_s(&type, sizeof(type), pending.data() + kHeaderBytes, sizeof(type)) != EOK) {
    return MsgFrameStatus::kFatal;
  }
  const size_t body_bytes = static_cast<size_t>(length) - sizeof(int32_t);
  msg.resize(body_bytes + 1U);
  if (body_bytes > 0U) {
    if (memcpy_s(msg.data(), msg.size(), pending.data() + kHeaderBytes + sizeof(type), body_bytes) != EOK) {
      return MsgFrameStatus::kFatal;
    }
  }
  msg[body_bytes] = '\0';
  using Diff = std::vector<uint8_t>::difference_type;
  pending.erase(pending.begin(), pending.begin() + static_cast<Diff>(frame_bytes));
  msg_type = type;
  return MsgFrameStatus::kReady;
}

MsgHandlerPlugin::~MsgHandlerPlugin() {
  if (listener_running_) {
    Finalize();
  }
}

void MsgHandlerPlugin::Finalize() {
  {
    std::lock_guard<std::mutex> lock(inflight_mutex_);
    listener_running_.store(false, std::memory_order_release);
  }
  inflight_cv_.notify_all();
  if (listener_wakeup_fd_ >= 0) {
    const uint64_t wake_val = 1ULL;
    const ssize_t written = write(listener_wakeup_fd_, &wake_val, sizeof(wake_val));
    if (written < 0 && errno != EAGAIN && errno != EINTR) {
      const int32_t wakeup_errno = errno;
      LLMLOGW("Failed to write listener wakeup fd:%d, errno:%d, msg:%s.", listener_wakeup_fd_, wakeup_errno,
              strerror(wakeup_errno));
    }
  }
  // Stop accepting new connections right away, as before the wakeup fd was introduced. The listener socket itself
  // is closed in ListenClose() after the listener thread has exited, so the thread never polls a closed descriptor.
  if (listener_connection_ != nullptr) {
    const hixl::Status shutdown_ret = listener_connection_->ShutdownSocket();
    if (shutdown_ret != hixl::SUCCESS) {
      LLMLOGW("Failed to shut down listener socket after stop, hixl_status:%u.", shutdown_ret);
    }
  }
  if (listener_.joinable()) {
    listener_.join();
  }
  ListenClose();
  if (thread_pool_ != nullptr) {
    thread_pool_->Destroy();
    thread_pool_.reset();
  }
  inflight_connections_.store(0U, std::memory_order_release);
}
}  // namespace llm
