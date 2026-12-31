/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "cs/hixl_cs_server.h"
#include "common/hixl_checker.h"
#include "common/ctrl_msg.h"
#include "common/scope_guard.h"

namespace hixl {
namespace {
constexpr size_t kMaxInflightMsgsPerConnection = 128U;
constexpr size_t kMaxInflightBytesPerConnection = 64U * 1024U * 1024U;
constexpr size_t kMaxInflightBytes = 512U * 1024U * 1024U;

size_t AccountedMsgBytes(const CtrlMsgPtr &msg) {
  return sizeof(CtrlMsg) + (msg != nullptr ? msg->msg.size() : 0U);
}
}  // namespace

bool MsgHandler::TryAcquireInflightQuotaLocked(const CtrlMsgPlugin *conn_key, size_t msg_bytes,
                                               const char *&reject_reason) {
  if (msg_bytes > kMaxInflightBytes || inflight_bytes_ > kMaxInflightBytes - msg_bytes) {
    reject_reason = "global_bytes";
    return false;
  }
  if (conn_key != nullptr) {
    const auto it = conn_inflight_.find(conn_key);
    const size_t conn_count = (it != conn_inflight_.end()) ? it->second.count : 0U;
    const size_t conn_bytes = (it != conn_inflight_.end()) ? it->second.bytes : 0U;
    if (conn_count >= kMaxInflightMsgsPerConnection) {
      reject_reason = "per_conn_count";
      return false;
    }
    if (msg_bytes > kMaxInflightBytesPerConnection || conn_bytes > kMaxInflightBytesPerConnection - msg_bytes) {
      reject_reason = "per_conn_bytes";
      return false;
    }
    auto &stats = conn_inflight_[conn_key];
    stats.count += 1U;
    stats.bytes += msg_bytes;
  }
  inflight_bytes_ += msg_bytes;
  return true;
}

void MsgHandler::ReleaseInflightQuotaLocked(const CtrlMsgPlugin *conn_key, size_t msg_bytes) {
  inflight_bytes_ = (inflight_bytes_ >= msg_bytes) ? (inflight_bytes_ - msg_bytes) : 0U;
  if (conn_key == nullptr) {
    return;
  }
  const auto it = conn_inflight_.find(conn_key);
  if (it == conn_inflight_.end()) {
    return;
  }
  if (it->second.count <= 1U) {
    conn_inflight_.erase(it);
  } else {
    --(it->second.count);
    it->second.bytes = (it->second.bytes >= msg_bytes) ? (it->second.bytes - msg_bytes) : 0U;
  }
}

void MsgHandler::ReleaseInflightQuota(const CtrlMsgPlugin *conn_key, size_t msg_bytes) {
  std::lock_guard<std::mutex> lock(req_mutex_);
  ReleaseInflightQuotaLocked(conn_key, msg_bytes);
}

void MsgHandler::SubmitMsg(const CtrlMsgPluginPtr &connection, const CtrlMsgPtr &msg) {
  {
    std::lock_guard<std::mutex> lock(req_mutex_);
    req_queue_.emplace(QueuedMsg{connection, msg, 0U, false});
  }
  req_cv_.notify_one();
}

Status MsgHandler::TrySubmitMsg(const CtrlMsgPluginPtr &connection, const CtrlMsgPtr &msg) {
  const size_t msg_bytes = AccountedMsgBytes(msg);
  const CtrlMsgPlugin *conn_key = connection.get();
  {
    std::lock_guard<std::mutex> lock(req_mutex_);
    if (!running_.load(std::memory_order_acquire)) {
      return FAILED;
    }
    const char *reason = "quota";
    if (!TryAcquireInflightQuotaLocked(conn_key, msg_bytes, reason)) {
      const auto it = (conn_key != nullptr) ? conn_inflight_.find(conn_key) : conn_inflight_.end();
      const size_t conn_count = (it != conn_inflight_.end()) ? it->second.count : 0U;
      const size_t conn_bytes = (it != conn_inflight_.end()) ? it->second.bytes : 0U;
      HIXL_LOGW(
          "[HixlServer] drop excess external msg: inflight quota reached, reason:%s, global_bytes:%zu/%zu B, "
          "per_conn_bytes:%zu/%zu B, msg_bytes:%zu B, per_conn_count:%zu/%zu, msg_type:%d, connection:%s",
          reason, inflight_bytes_, kMaxInflightBytes, conn_bytes, kMaxInflightBytesPerConnection, msg_bytes, conn_count,
          kMaxInflightMsgsPerConnection, msg != nullptr ? static_cast<int32_t>(msg->msg_type) : -1,
          connection != nullptr ? connection->Desc().c_str() : "null");
      return RESOURCE_EXHAUSTED;
    }
    HIXL_DISMISSABLE_GUARD(rollback_quota,
                           ([this, conn_key, msg_bytes]() { ReleaseInflightQuotaLocked(conn_key, msg_bytes); }));
    req_queue_.emplace(QueuedMsg{connection, msg, msg_bytes, true});
    HIXL_DISMISS_GUARD(rollback_quota);
  }
  req_cv_.notify_one();
  return SUCCESS;
}

Status MsgHandler::Initialize() {
  constexpr uint32_t kMinThreadPoolSize = 4U;
  constexpr uint32_t kMaxThreadPoolSize = 256U;
  thread_pool_ = MakeUnique<ThreadPool>("cs_server", kMinThreadPoolSize, kMaxThreadPoolSize);
  HIXL_CHECK_NOTNULL(thread_pool_);
  {
    std::lock_guard<std::mutex> lock(req_mutex_);
    conn_inflight_.clear();
    inflight_bytes_ = 0U;
  }
  running_ = true;

  HIXL_CHK_STATUS_RET(ctx_.GetCurrentContext(), "Failed to get current context for msg handler initialization");
  listener_ = std::thread([this]() { HandleMsg(); });
  return SUCCESS;
}

void MsgHandler::Finalize() {
  {
    std::lock_guard<std::mutex> lock(req_mutex_);
    if (!running_.exchange(false)) {
      return;
    }
  }
  req_cv_.notify_one();
  if (listener_.joinable()) {
    listener_.join();
  }
  if (thread_pool_ != nullptr) {
    thread_pool_->Destroy();
    thread_pool_.reset();
  }
  std::lock_guard<std::mutex> lock(req_mutex_);
  decltype(req_queue_) empty;
  req_queue_.swap(empty);
  conn_inflight_.clear();
  inflight_bytes_ = 0U;
}

MsgHandler::~MsgHandler() {
  if (running_.load()) {
    Finalize();
  }
}

Status MsgHandler::HandleMsg(const CtrlMsgPluginPtr &connection, CtrlMsgPtr msg, MsgProcessor proc) {
  HIXL_EVENT("[HixlServer] handle msg begin, msg type:%d, msg size:%zu bytes", static_cast<int32_t>(msg->msg_type),
             msg->msg.size());
  HIXL_CHK_STATUS_RET(proc(connection, msg->msg.c_str(), msg->msg.size()),
                      "Failed to handle msg, msg type:%d, msg size:%zu bytes", static_cast<int32_t>(msg->msg_type),
                      msg->msg.size());
  HIXL_EVENT("[HixlServer] handle msg success, msg type:%d, msg size:%zu bytes", static_cast<int32_t>(msg->msg_type),
             msg->msg.size());
  return SUCCESS;
}

Status MsgHandler::RegisterMsgProcessor(CtrlMsgType msg_type, MsgProcessor msg_processor) {
  std::lock_guard<std::mutex> lock(processors_mutex_);
  const auto it = processors_.find(msg_type);
  HIXL_CHK_BOOL_RET_STATUS(it == processors_.cend(), PARAM_INVALID,
                           "Failed to register msg processor, msg_type:%d is already registered",
                           static_cast<int32_t>(msg_type));
  processors_[msg_type] = msg_processor;
  return SUCCESS;
}

void MsgHandler::DispatchQueuedMsg(QueuedMsg &&req) {
  const bool counted = req.counted;
  const size_t accounted_bytes = req.accounted_bytes;
  auto connection = std::move(req.connection);
  auto msg = std::move(req.msg);
  const CtrlMsgPlugin *conn_key = connection.get();
  HIXL_DISMISSABLE_GUARD(release_quota, ([this, counted, conn_key, accounted_bytes]() {
                           if (counted) {
                             ReleaseInflightQuota(conn_key, accounted_bytes);
                           }
                         }));
  MsgProcessor proc;
  {
    std::lock_guard<std::mutex> lock(processors_mutex_);
    const auto it = processors_.find(msg->msg_type);
    if (it == processors_.cend()) {
      HIXL_LOGW("[HixlServer] received unregistered msg type:%d, drop msg", static_cast<int32_t>(msg->msg_type));
      return;
    }
    proc = it->second;
  }
  const auto future = thread_pool_->commit([this, connection, msg, proc, counted, conn_key, accounted_bytes]() {
    HIXL_MAKE_GUARD(release_task_quota, ([this, counted, conn_key, accounted_bytes]() {
                      if (counted) {
                        ReleaseInflightQuota(conn_key, accounted_bytes);
                      }
                    }));
    const Status ctx_status = ctx_.SetCurrentContext();
    if (ctx_status != SUCCESS) {
      HIXL_LOGW("[HixlServer] Call ctx_.SetCurrentContext() failed, ret:%u, msg type:%d",
                static_cast<uint32_t>(ctx_status), static_cast<int32_t>(msg->msg_type));
    }
    (void)HandleMsg(connection, msg, proc);
  });
  if (!future.valid()) {
    HIXL_LOGE(FAILED, "[HixlServer] Call api:ThreadPool::commit failed, msg type:%d, msg size:%zu bytes",
              static_cast<int32_t>(msg->msg_type), msg->msg.size());
  } else {
    HIXL_DISMISS_GUARD(release_quota);
  }
}

void MsgHandler::HandleMsg() {
  while (true) {
    QueuedMsg req;
    {
      std::unique_lock<std::mutex> lock(req_mutex_);
      req_cv_.wait(lock, [this] { return !req_queue_.empty() || !running_.load(); });
      if (!running_.load()) {
        break;
      }
      req = std::move(req_queue_.front());
      req_queue_.pop();
    }
    DispatchQueuedMsg(std::move(req));
  }
}
}  // namespace hixl
