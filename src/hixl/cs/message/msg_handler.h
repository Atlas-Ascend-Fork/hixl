/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_CS_MESSAGE_MSG_HANDLER_H_
#define CANN_HIXL_SRC_HIXL_CS_MESSAGE_MSG_HANDLER_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <unordered_map>
#include <utility>
#include <queue>
#include <mutex>
#include <map>
#include <condition_variable>
#include "hixl/hixl_types.h"
#include "common/thread_pool.h"
#include "common/ctrl_msg.h"
#include "common/optional_aclrt_context.h"

namespace hixl {
class MsgHandler {
 public:
  ~MsgHandler();
  Status Initialize();
  void Finalize();
  // Unbounded internal control-plane submission (e.g. kDestroyChannelReq) so disconnect cleanup
  // cannot be starved under network overload.
  void SubmitMsg(const CtrlMsgPluginPtr &connection, const CtrlMsgPtr &msg);
  // Bounded submission for external peer messages: enforces per-connection in-flight count/bytes and global OOM cap.
  Status TrySubmitMsg(const CtrlMsgPluginPtr &connection, const CtrlMsgPtr &msg);
  Status RegisterMsgProcessor(CtrlMsgType msg_type, MsgProcessor msg_processor);

 private:
  struct QueuedMsg {
    CtrlMsgPluginPtr connection;
    CtrlMsgPtr msg;
    size_t accounted_bytes{0U};
    bool counted{false};
  };

  struct ConnInflightStats {
    size_t count{0U};
    size_t bytes{0U};
  };

  bool TryAcquireInflightQuotaLocked(const CtrlMsgPlugin *conn_key, size_t msg_bytes, const char *&reject_reason);
  void ReleaseInflightQuotaLocked(const CtrlMsgPlugin *conn_key, size_t msg_bytes);
  void ReleaseInflightQuota(const CtrlMsgPlugin *conn_key, size_t msg_bytes);
  void DispatchQueuedMsg(QueuedMsg &&req);
  void HandleMsg();
  static Status HandleMsg(const CtrlMsgPluginPtr &connection, CtrlMsgPtr msg, MsgProcessor proc);

  std::mutex req_mutex_;
  std::queue<QueuedMsg> req_queue_;
  std::unordered_map<const CtrlMsgPlugin *, ConnInflightStats> conn_inflight_;
  size_t inflight_bytes_{0U};
  std::condition_variable req_cv_;
  std::mutex processors_mutex_;
  std::map<CtrlMsgType, MsgProcessor> processors_;

  std::unique_ptr<ThreadPool> thread_pool_ = nullptr;
  std::atomic<bool> running_{false};
  std::thread listener_;
  OptionalAclrtContext ctx_;
};
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_CS_MESSAGE_MSG_HANDLER_H_
