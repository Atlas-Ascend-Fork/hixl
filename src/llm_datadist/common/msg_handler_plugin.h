/**
 * Copyright (c) 2025-2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_MSG_HANDLER_PLUGIN_H_
#define CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_MSG_HANDLER_PLUGIN_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "acl/acl.h"
#include "common/ctrl_msg_plugin.h"
#include "llm_datadist/llm_error_codes.h"
#include "common/llm_thread_pool.h"

namespace llm {
constexpr int32_t kServerReadTimeoutMs = 10000;

enum class MsgFrameStatus { kNeedMore, kReady, kFatal };

using ConnectedProcess = std::function<void(const hixl::CtrlMsgPluginPtr &connection, bool &keep_connection)>;
class MsgHandlerPlugin {
 public:
  MsgHandlerPlugin() = default;
  ~MsgHandlerPlugin();
  ge::Status Initialize();
  void Finalize();
  ge::Status StartDaemon(const std::string &ip, uint32_t listen_port);
  void RegisterConnectedProcess(ConnectedProcess proc);
  static ge::Status SendMsg(const hixl::CtrlMsgPluginPtr &connection, int32_t msg_type, const std::string &msg_str);
  static ge::Status RecvMsg(const hixl::CtrlMsgPluginPtr &connection, int32_t &msg_type, std::vector<char> &msg,
                            int32_t timeout_ms);
  // Consume one frame from a partial buffer. kNeedMore leaves pending unchanged.
  static MsgFrameStatus TryDecodeMsg(std::vector<uint8_t> &pending, int32_t &msg_type, std::vector<char> &msg);

 private:
  void ListenClose();
  bool WaitForInflightSlot();
  bool TryAcquireInflightSlot();
  void ReleaseInflightSlot();
  ge::Status DoConnectedProcess(const hixl::CtrlMsgPluginPtr &connection);
  ge::Status DoAccept();

  hixl::CtrlMsgPluginPtr listener_connection_;
  std::atomic<bool> listener_running_{false};
  // Written by Finalize() and polled by the listener thread without a lock. Closing it in ListenClose() must stay
  // after listener_.join(), otherwise the listener thread would poll a closed descriptor.
  int32_t listener_wakeup_fd_{-1};
  std::mutex inflight_mutex_;
  std::condition_variable inflight_cv_;
  std::atomic<uint32_t> inflight_connections_{0U};
  std::thread listener_;
  std::unique_ptr<LLMThreadPool> thread_pool_ = nullptr;
  ConnectedProcess connected_process_;
  aclrtContext aclrt_context_ = nullptr;
};
}  // namespace llm
#endif  // CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_MSG_HANDLER_PLUGIN_H_
