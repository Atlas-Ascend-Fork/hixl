/**
 * Copyright (c) 2025-2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_CHANNEL_MANAGER_H_
#define CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_CHANNEL_MANAGER_H_

#include <map>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <queue>
#include <atomic>
#include <functional>
#include "comm_channel.h"
#include "buffer_transfer_service.h"

namespace adxl {

using NotifyAckCallback = std::function<void(const std::string &channel_id, uint64_t req_id)>;

class ChannelManager {
 public:
  ChannelManager() = default;
  ~ChannelManager() noexcept;
  Status Initialize(BufferTransferService *buffer_transfer_service);
  Status Finalize();
  Status CreateChannel(const ChannelInfo &channel_info, ChannelPtr &channel_ptr);
  ChannelPtr GetChannel(ChannelType channel_type, const std::string &channel_id) const;
  Status DestroyChannel(ChannelType channel_type, const std::string &channel_id);
  void DestroyChannels();
  static void SetHeartbeatWaitTime(int32_t time_in_millis);

  void RegisterNotifyAckCallback(NotifyAckCallback callback) {
    notify_ack_callback_ = std::move(callback);
  }

  void SetSlotPool(TransferSlotPool *slot_pool);
  void SetFailFastEnabled(bool enabled);

  Status AddSocketToEpoll(const hixl::CtrlMsgPluginPtr &connection, ChannelPtr channel);

  std::vector<ChannelPtr> GetAllClientChannel() const;
  std::vector<ChannelPtr> GetAllServerChannel() const;

  void SetDisconnectCallback(std::function<Status(const ChannelPtr &, int32_t)> callback) {
    disconnect_callback_ = callback;
  }

  void SetDisconnectResponseCallback(std::function<void(const std::string &, const RequestDisconnectResp &)> callback) {
    disconnect_response_callback_ = std::move(callback);
  }

  void SetChannelDisconnectResponseCallback(
      std::function<void(const std::string &, const ChannelDisconnectResp &)> callback) {
    channel_disconnect_response_callback_ = std::move(callback);
  }

  void SetChannelClosedCallback(std::function<void(const std::string &)> callback) {
    channel_closed_callback_ = std::move(callback);
  }

  void SetAutoConnect(bool auto_connect);

 private:
  void SendHeartbeats();
  void CheckHeartbeatTimeouts();

  // this struct used for send notify message acks
  struct AckMsg {
    ChannelPtr channel;
    uint64_t req_id;
  };

  void ProcessAckMessages();
  mutable std::queue<AckMsg> ack_queue_;
  mutable std::mutex ack_queue_mutex_;
  mutable std::condition_variable ack_queue_cv_;
  std::thread ack_processor_;

  void StartWorkerThreads();
  void CloseEpollFd() noexcept;
  Status HandleEpoolEvents();
  bool ProcessPendingMsg();
  Status HandleSocketEvent(int32_t fd);
  Status HandleSocketEventLocked(int32_t fd);
  void CleanupUnusableChannel(const ChannelPtr &channel);
  bool CompletePeerDisconnect(const ChannelPtr &channel);
  Status DestroyChannelLocked(ChannelType channel_type, const std::string &channel_id);
  Status HandleReadEvent(const ChannelPtr &channel) const;
  void NotifyConnectionBroken(const ChannelPtr &channel) const;
  Status ProcessReceivedData(const ChannelPtr &channel) const;
  Status HandleControlMessage(const ChannelPtr &channel) const;
  Status HandleHeartBeatMessage(const ChannelPtr &channel) const;
  Status HandleBufferReqMessage(const ChannelPtr &channel, const std::string &msg_str) const;
  Status HandleBufferRespMessage(const ChannelPtr &channel, const std::string &msg_str) const;
  Status HandleNotifyMessage(const ChannelPtr &channel, const std::string &msg_str) const;
  Status HandleNotifyAckMessage(const ChannelPtr &channel, const std::string &msg_str) const;
  Status RemoveFd(const hixl::CtrlMsgPluginPtr &connection);

  NotifyAckCallback notify_ack_callback_;

  Status HandleRequestDisconnectMessage(const ChannelPtr &channel, const std::string &msg_str) const;
  Status HandleRequestDisconnectRespMessage(const ChannelPtr &channel, const std::string &msg_str) const;
  Status HandleDisconnectMessage(const ChannelPtr &channel, const std::string &msg_str) const;
  Status HandleDisconnectRespMessage(const ChannelPtr &channel, const std::string &msg_str) const;
  static void ResetRecvState(const ChannelPtr &channel);
  static Status ShiftRecvBuffer(const ChannelPtr &channel, size_t src_offset, size_t remaining);

  std::atomic<bool> stop_signal_{false};

  std::thread heartbeat_sender_;
  std::mutex cv_mutex_;
  std::condition_variable cv_;

  // Lock order: mutex_ before fd_mutex_. Never acquire mutex_ while holding fd_mutex_.
  mutable std::mutex mutex_;
  std::map<std::pair<ChannelType, std::string>, ChannelPtr> channels_;

  int epoll_fd_ = -1;
  // Written by Finalize() and read by the receiver thread without a lock. Closing it in CloseEpollFd() must stay
  // after the receiver thread has been joined, otherwise the thread would poll a closed descriptor.
  int32_t epoll_wakeup_fd_ = -1;
  static int64_t wait_time_in_millis_;
  BufferTransferService *buffer_transfer_service_ = nullptr;
  std::mutex fd_mutex_;
  std::map<int32_t, ChannelPtr> fd_to_channel_map_;
  TransferSlotPool *slot_pool_ = nullptr;
  bool fail_fast_enabled_{true};

  std::thread msg_receiver_;
  aclrtContext aclrt_context_{nullptr};

  std::function<Status(const ChannelPtr &, int32_t)> disconnect_callback_;
  std::function<void(const std::string &, const RequestDisconnectResp &)> disconnect_response_callback_;
  std::function<void(const std::string &, const ChannelDisconnectResp &)> channel_disconnect_response_callback_;
  std::function<void(const std::string &)> channel_closed_callback_;
  bool auto_connect_{false};
};
}  // namespace adxl

#endif  // CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_CHANNEL_MANAGER_H_
