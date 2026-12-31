/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <cinttypes>
#include <securec.h>
#include "cs/hixl_cs_server.h"
#include "common/hixl_checker.h"
#include "common/ctrl_msg_plugin.h"

namespace hixl {
namespace {
constexpr size_t kRecvChunkSizeInBytes = 4096U;             // 异步recv的默认buffer size
constexpr size_t kMaxBodySizeInBytes = 4U * 1024U * 1024U;  // 消息体的最大长度
}  // namespace

Status MsgReceiver::RecvHeader() {
  const CtrlMsgHeader *header = reinterpret_cast<const CtrlMsgHeader *>(recv_buffer_.data());
  HIXL_CHK_BOOL_RET_STATUS(header->magic == kMagicNumber, PARAM_INVALID,
                           "Invalid magic number received, expect:0x%X, actual:0x%X", kMagicNumber, header->magic);
  HIXL_CHK_BOOL_RET_STATUS(header->body_size >= sizeof(CtrlMsgType), PARAM_INVALID,
                           "Invalid body size:%" PRIu64 " bytes received, must be >= %zu bytes.", header->body_size,
                           sizeof(CtrlMsgType));
  expected_size_ = header->body_size;
  HIXL_CHK_BOOL_RET_STATUS(expected_size_ <= kMaxBodySizeInBytes, PARAM_INVALID,
                           "Invalid body size:%zu bytes received, must be <= %zu bytes.", expected_size_,
                           kMaxBodySizeInBytes);
  recv_state_ = RecvState::WAITING_FOR_BODY;
  if (received_size_ > sizeof(CtrlMsgHeader)) {
    const size_t remaining = received_size_ - sizeof(CtrlMsgHeader);
    const size_t buffer_size = recv_buffer_.size();
    auto ret = memmove_s(recv_buffer_.data(), buffer_size, recv_buffer_.data() + sizeof(CtrlMsgHeader), remaining);
    HIXL_CHK_BOOL_RET_STATUS(ret == EOK, FAILED,
                             "Call api:memmove_s failed, ret:%d, dst_addr:%p, dst_max:%zu, src_addr:%p, count:%zu",
                             static_cast<int32_t>(ret), static_cast<void *>(recv_buffer_.data()), buffer_size,
                             static_cast<void *>(recv_buffer_.data() + sizeof(CtrlMsgHeader)), remaining);
    received_size_ = remaining;
  } else {
    received_size_ = 0U;
  }
  return SUCCESS;
}

Status MsgReceiver::CheckRecv(ssize_t recv_size) const {
  if (recv_size < 0) {
    const int saved_errno = errno;
    HIXL_CHK_BOOL_RET_STATUS(saved_errno == EAGAIN || saved_errno == EWOULDBLOCK || saved_errno == EINTR, FAILED,
                             "Call api:recv failed, ret:%ld, fd:%d, errno:%d, error_msg:%s", recv_size,
                             connection_->Fd(), saved_errno, strerror(saved_errno));
    return SUCCESS;
  }
  if (recv_size == 0) {
    HIXL_LOGW("Peer closed connection, fd:%d", connection_->Fd());
    return FAILED;
  }
  return SUCCESS;
}

Status MsgReceiver::IRecv(std::vector<CtrlMsgPtr> &msgs) {
  if (recv_buffer_.size() < received_size_ + kRecvChunkSizeInBytes) {
    recv_buffer_.resize(received_size_ + kRecvChunkSizeInBytes);
  }
  auto buffer = recv_buffer_.data() + received_size_;
  auto buffer_size = recv_buffer_.size() - received_size_;
  ssize_t n = 0;
  HIXL_CHK_STATUS_RET(connection_->Recv(buffer, buffer_size, n),
                      "Failed to receive control message, fd:%d, buffer_size:%zu bytes", connection_->Fd(),
                      buffer_size);
  if (n <= 0) {
    return CheckRecv(n);
  }
  received_size_ += static_cast<size_t>(n);
  return ParseBufferedMsgs(msgs);
}

Status MsgReceiver::ParseBufferedMsgs(std::vector<CtrlMsgPtr> &msgs) {
  while (true) {
    if (recv_state_ == RecvState::WAITING_FOR_HEADER) {
      if (received_size_ < sizeof(CtrlMsgHeader)) {
        break;
      }
      HIXL_CHK_STATUS_RET(RecvHeader(), "Failed to recv header, fd:%d, received_size:%zu bytes", connection_->Fd(),
                          received_size_);
    }
    if (recv_state_ == RecvState::WAITING_FOR_BODY) {
      if (received_size_ < expected_size_) {
        break;
      }
      auto ctrl_msg = MakeShared<CtrlMsg>();
      HIXL_CHECK_NOTNULL(ctrl_msg);
      ctrl_msg->msg_type = *reinterpret_cast<CtrlMsgType *>(recv_buffer_.data());
      ctrl_msg->msg = std::string(recv_buffer_.data() + sizeof(CtrlMsgType), expected_size_ - sizeof(CtrlMsgType));
      msgs.emplace_back(ctrl_msg);
      HIXL_LOGD("[HixlServer] recv ctrl msg, msg type:%d, msg body size:%zu bytes",
                static_cast<int32_t>(ctrl_msg->msg_type), ctrl_msg->msg.size());
      if (received_size_ > expected_size_) {
        const size_t remaining = received_size_ - expected_size_;
        const size_t buffer_size = recv_buffer_.size();
        auto ret = memmove_s(recv_buffer_.data(), buffer_size, recv_buffer_.data() + expected_size_, remaining);
        HIXL_CHK_BOOL_RET_STATUS(ret == EOK, FAILED,
                                 "Call api:memmove_s failed, ret:%d, dst_addr:%p, dst_max:%zu, src_addr:%p, count:%zu",
                                 static_cast<int32_t>(ret), static_cast<void *>(recv_buffer_.data()), buffer_size,
                                 static_cast<void *>(recv_buffer_.data() + expected_size_), remaining);
        received_size_ = remaining;
        recv_state_ = RecvState::WAITING_FOR_HEADER;
      } else {
        received_size_ = 0U;
        recv_state_ = RecvState::WAITING_FOR_HEADER;
        break;
      }
    }
  }
  return SUCCESS;
}
}  // namespace hixl
