/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_CS_MESSAGE_MSG_RECEIVER_H_
#define CANN_HIXL_SRC_HIXL_CS_MESSAGE_MSG_RECEIVER_H_

#include <sys/types.h>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "hixl/hixl_types.h"
#include "common/ctrl_msg.h"

namespace hixl {
enum class RecvState : int32_t { WAITING_FOR_HEADER, WAITING_FOR_BODY };

class MsgReceiver {
 public:
  explicit MsgReceiver(CtrlMsgPluginPtr connection) : connection_(connection) {}
  CtrlMsgPluginPtr Connection() const {
    return connection_;
  }
  Status IRecv(std::vector<CtrlMsgPtr> &msgs);

 private:
  Status RecvHeader();
  Status ParseBufferedMsgs(std::vector<CtrlMsgPtr> &msgs);
  Status CheckRecv(ssize_t recv_size) const;

  CtrlMsgPluginPtr connection_;
  RecvState recv_state_ = RecvState::WAITING_FOR_HEADER;
  std::vector<char> recv_buffer_;
  size_t received_size_ = 0U;
  size_t expected_size_ = 0U;
};
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_CS_MESSAGE_MSG_RECEIVER_H_
