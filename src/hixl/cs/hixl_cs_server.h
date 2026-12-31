/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_CS_HIXL_CS_SERVER_H_
#define CANN_HIXL_SRC_HIXL_CS_HIXL_CS_SERVER_H_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>
#include <map>
#include <set>
#include <vector>
#include <mutex>
#include <memory>
#include "hixl/hixl_types.h"
#include "common/hixl_utils.h"
#include "cs/endpoint/endpoint_store.h"
#include "cs/global_config.h"
#include "nlohmann/json.hpp"
#include "cs/message/msg_handler.h"
#include "cs/message/msg_receiver.h"

namespace hixl {
class EndpointPairLease;
struct EndpointMemInfo {
  EndpointHandle endpoint_handle;
  MemHandle mem_handle;
};

struct EndpointChannelInfo {
  EndpointHandle endpoint_handle;
  ChannelHandle channel_handle;
};

class HixlCSServer {
 public:
  HixlCSServer(const char *ip, uint32_t port, const GlobalConfig &global_config);

  ~HixlCSServer() = default;

  Status Initialize(const EndpointDesc *endpoint_list, uint32_t list_num);
  Status Finalize();
  Status RegisterMem(const char *mem_tag, const CommMem *mem, MemHandle *mem_handle);
  Status DeregisterMem(MemHandle mem_handle);
  Status Listen(uint32_t backlog);
  Status GetListenPort(uint32_t &port) const;
  // Exports the registration of the given memories, or of every registered memory when handles is empty, as the
  // JSON text of an md "mem" array. Entries are sorted by address and a memory is written once.
  Status ExportRemoteMem(const std::vector<MemHandle> &handles, std::string &mem_json);
  Status RegProc(CtrlMsgType msg_type, MsgProcessor proc);

 private:
  struct PendingHandshake {
    CtrlMsgPluginPtr connection;
    std::chrono::steady_clock::time_point deadline;
  };
  // One md "mem" entry: {addr,size,type,[tag],endpoints:[{ep,desc,[dev]}]}. addr is the memory address, used to sort.
  // max_desc_len keeps the longest descriptor seen, in bytes.
  Status BuildRemoteMemEntry(const std::vector<EndpointMemInfo> &ep_mem_infos, uint64_t &addr, nlohmann::json &entry,
                             uint32_t &max_desc_len);
  enum class TrackChannelResult : uint8_t {
    kTracked = 0,
    kDisconnected,
    kRejected,
  };
  struct PairPermitContext {
    CtrlMsgPluginPtr connection;
    EndpointPtr ep;
    ChannelDesc channel_desc{};
    uint32_t timeout_ms{0U};
  };
  static constexpr size_t kMaxPendingHandshakes = 128U;
  static constexpr uint32_t kChannelHandshakeTimeoutSec = 30U;
  static constexpr uint32_t kMaxCreateChannelTimeoutMs = 3600U * 1000U;

  template <typename T>
  static Status Serialize(const T &msg, std::string &msg_str);
  Status RegisterMsgProcessors();
  Status MatchEndpointMsg(const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len) const;
  ChannelDesc BuildServerChannelDesc(const CreateChannelReq &req, const EndpointPtr &endpoint) const;
  Status PrepareChannelCreation(const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len,
                                PairPermitContext &ctx);
  void ClearCreatingState(const CtrlMsgPluginPtr &connection, bool release_handshake);
  bool ShouldAbortChannelCreate(const CtrlMsgPluginPtr &connection) const;
  bool CheckAbortChannelCreate(const CtrlMsgPluginPtr &connection, const char *stage) const;
  Status AcquireHighPrioPairLock(PairPermitContext &ctx, EndpointPairLease &pair_lease) const;
  Status AcquireServerPairPermit(PairPermitContext &ctx, EndpointPairLease &pair_lease, bool &handled_without_create);
  Status CreateChannelAfterPrepare(PairPermitContext &ctx, Status &fail_status, bool &suppress_resp);
  Status CreateChannel(const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len);
  Status HandleChannelHandshake(const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len);
  static Status ParseChannelHandshakePayload(const char *msg, uint64_t msg_len, std::vector<uint8_t> &in_payload);
  Status AdvanceChannelHandshake(const CtrlMsgPluginPtr &connection, const std::vector<uint8_t> &in_payload,
                                 std::vector<uint8_t> &out_payload, bool &done, bool &concurrent_in_flight);
  TrackChannelResult TrackChannelIfConnected(const CtrlMsgPluginPtr &connection, const EndpointPtr &endpoint,
                                             ChannelHandle channel);
  Status DestroyChannel(const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len);
  Status HandleDestroyChannelTask(const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len);
  Status ExportMem(const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len) const;

  Status DoWait();
  Status AcceptClient();
  Status AdvanceHandshake(int32_t fd);
  Status UpdateClientEvents(int32_t fd, uint32_t events) const;
  void HandleClientEvent(int32_t fd, uint32_t events);
  void ExpireHandshakes();
  Status ProClientMsg(const CtrlMsgPluginPtr &connection, std::shared_ptr<MsgReceiver> receiver);
  bool ProcessPendingMsg();
  Status InitTransFinishedFlag();
  Status RegisterHostTransFinishedFlag(const std::vector<EndpointPtr> &host_endpoints);
  Status RegisterDeviceFlagMemory(const std::vector<EndpointPtr> &endpoints);
  Status RegisterDeviceTransFinishedFlag(const std::vector<EndpointPtr> &device_endpoints, bool needs_transfer_pool,
                                         bool resolve_notify_addr);
  static Status SendCreateChannelStatusMsg(const CtrlMsgPluginPtr &connection, CtrlMsgType msg_type,
                                           const CreateChannelResp &resp);
  static Status SendCreateChannelResp(const CtrlMsgPluginPtr &connection, const CreateChannelResp &resp);
  static Status SendChannelHandshakeResp(const CtrlMsgPluginPtr &connection, Status result, bool done,
                                         const std::vector<uint8_t> &payload);
  static Status SendMatchEndpointResp(const CtrlMsgPluginPtr &connection, const MatchEndpointResp &resp);
  static Status SendRemoteMemResp(const CtrlMsgPluginPtr &connection, const GetRemoteMemResp &resp);
  static void FreeDeviceMem(void *&ptr);
  void CleanupClient(const CtrlMsgPluginPtr &connection);
  void CloseClientSocket(const CtrlMsgPluginPtr &connection) const;
  void ShutdownAllClients();
  void CloseAllClients();

  // 获取 context 切换 guard，用于对外接口的 context 管理
  std::unique_ptr<hixl::TemporaryRtContext> GetContextGuard() const;

  std::string ip_;
  uint32_t port_ = 0U;
  bool tls_enabled_ = false;
  CtrlMsgPluginPtr listener_connection_;
  int32_t epoll_fd_ = -1;
  std::atomic<bool> listener_running_{false};
  std::atomic<bool> finalizing_{false};
  std::thread listener_;

  std::mutex client_mutex_;
  std::map<int32_t, std::shared_ptr<MsgReceiver>> clients_;
  // Owned by the listener thread; Finalize clears it only after joining that thread.
  std::map<int32_t, PendingHandshake> pending_handshakes_;

  std::mutex reg_mutex_;
  std::map<MemHandle, std::vector<EndpointMemInfo>> reg_mems_;

  std::mutex chn_mutex_;
  std::condition_variable chn_cv_;
  std::map<CtrlMsgPluginPtr, EndpointChannelInfo> channels_;
  std::set<CtrlMsgPluginPtr> creating_channels_;
  std::map<CtrlMsgPluginPtr, std::chrono::steady_clock::time_point> channel_handshake_deadlines_;
  std::set<CtrlMsgPluginPtr> channel_handshakes_in_flight_;
  std::atomic<size_t> pending_channel_handshakes_{0U};

  MsgHandler msg_handler_;
  EndpointStore endpoint_store_;
  GlobalConfig global_config_;
  bool configurable_transfer_supported_{false};

  void *host_trans_flag_ = nullptr;  // Host 侧 Flag 内存指针

  void *dev_trans_flag_ = nullptr;  // Device 侧 Flag 内存指针
  aclrtContext dev_flag_context_ = nullptr;

  int32_t device_id_{-1};  // has_device_ep 时初始化 TransferPool，Finalize 时释放
  // Protected by client_mutex_; retained until cleanup runs or Finalize closes the connection.
  std::set<CtrlMsgPluginPtr> disconnected_clients_;
};
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_CS_HIXL_CS_SERVER_H_
