/**
 * Copyright (c) 2025-2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_LINK_MSG_HANDLER_H_
#define CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_LINK_MSG_HANDLER_H_

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>
#include "llm_datadist/llm_error_codes.h"
#include "common/llm_inner_types.h"
#include "comm_entity_manager.h"
#include "cache_mgr/cache_manager.h"
#include "common/msg_handler_plugin.h"
#include "common/tls/tls_config.h"

namespace llm {
enum class LinkMsgType : int32_t { kConnect = 1, kDisconnect = 2, kStatus = 3, kEnd };

struct LLMExchangeInfo {
  uint64_t cache_table_addr;
  uint64_t cache_table_size;
  uint64_t req_addr;
  uint64_t req_size;
  uint64_t resp_addr;
  uint64_t resp_size;
  uint64_t cluster_id;
  std::string comm_res;
  std::string comm_name;
  int32_t timeout;
  bool force_link;
};

struct LLMLinkStatus {
  uint32_t error_code;
  std::string error_message;
};

struct LLMDisconnectInfo {
  uint64_t cluster_id;
  int32_t timeout;
};

using GetMemHandles = std::function<std::vector<void *>()>;

class LinkMsgHandler {
 public:
  LinkMsgHandler(uint64_t cluster_id, int32_t device_id, CommEntityManager *comm_entity_manager,
                 CacheManager *cache_manager)
      : cluster_id_(cluster_id),
        device_id_(device_id),
        remote_cache_accessible_(true),
        comm_entity_manager_(comm_entity_manager),
        cache_manager_(cache_manager),
        comm_config_{},
        aclrt_context_(nullptr) {}
  ~LinkMsgHandler();
  ge::Status Initialize(const std::map<ge::AscendString, ge::AscendString> &options);
  void Finalize();

  ge::Status StartDaemon(const std::string &ip, uint32_t listen_port);
  ge::Status StopDaemon();
  ge::Status LinkCluster(const ClusterInfo &cluster, int32_t timeout);
  ge::Status UnlinkCluster(const ClusterInfo &cluster, int32_t timeout, bool force_flag) const;
  size_t GetLinkSize() const;
  void SetMemHandlesCallback(GetMemHandles callback);

 private:
  ge::Status InitializeControlListener(const std::map<ge::AscendString, ge::AscendString> &options);
  template <typename T>
  static ge::Status SendMsg(const hixl::CtrlMsgPluginPtr &connection, LinkMsgType msg_type, const T &msg);
  template <typename T>
  static ge::Status RecvMsg(const hixl::CtrlMsgPluginPtr &connection, LinkMsgType msg_type, T &msg, int32_t timeout_ms);
  static ge::Status RecvConnectResponse(const hixl::CtrlMsgPluginPtr &connection, LLMExchangeInfo &peer_exchange_info,
                                        int32_t timeout_ms);
  ge::Status ConnectedProcess(const hixl::CtrlMsgPluginPtr &connection, bool &keep_connection);
  ge::Status ExchangeInfoProcess(const LLMExchangeInfo &peer_exchange_info, int32_t timeout, bool force_link,
                                 const std::string &peer_cert_fingerprint, EntityMemInfoPtr &mem_info_ptr,
                                 bool allow_coexist = false) const;
  ge::Status PrepareExistingEntityBeforeLink(const LLMExchangeInfo &peer_exchange_info, bool force_link,
                                             bool allow_coexist, const std::string &peer_cert_fingerprint) const;
  ge::Status ValidateConnectRequestOwner(const LLMExchangeInfo &peer_exchange_info,
                                         const std::string &requester_fingerprint) const;
  ge::Status SendServerConnectExchangeInfo(const hixl::CtrlMsgPluginPtr &connection,
                                           const EntityMemInfoPtr &mem_info_ptr) const;
  ge::Status StartControlMonitor();
  void StopControlMonitor();
  void ControlMonitorLoop();
  ge::Status RegisterServerControlConnection(uint64_t remote_cluster_id, const hixl::CtrlMsgPluginPtr &connection);
  void RemoveServerControlConnection(uint64_t remote_cluster_id, const hixl::CtrlMsgPluginPtr &connection);
  bool CloseServerControlConnection(uint64_t remote_cluster_id) const;
  // Drop epoll ownership without closing. The accept path still owns the socket.
  void DetachServerControlConnection(uint64_t remote_cluster_id, const hixl::CtrlMsgPluginPtr &connection);
  bool IsServerControlConnectionAlive(uint64_t remote_cluster_id) const;
  bool IsClientControlConnectionAlive(uint64_t remote_cluster_id) const;
  bool HasLiveControlConnection(uint64_t remote_cluster_id) const;
  bool TryBeginClientClusterLink(uint64_t remote_cluster_id) const;
  void EndClientClusterLink(uint64_t remote_cluster_id) const;
  bool IsClientLinkingCluster(uint64_t remote_cluster_id) const;
  bool TryBeginServerClusterLink(uint64_t remote_cluster_id) const;
  void EndServerClusterLink(uint64_t remote_cluster_id) const;
  bool HasActiveEntity(uint64_t remote_cluster_id) const;
  void HandleServerControlEvent(int32_t fd, uint32_t events);
  void HandleServerLongConnMessage(uint64_t bound_cluster_id, const hixl::CtrlMsgPluginPtr &connection,
                                   int32_t msg_type, const std::vector<char> &msg, bool &keep_open);
  void StoreClientControlConnection(const std::string &peer_key, uint64_t remote_cluster_id,
                                    const hixl::CtrlMsgPluginPtr &connection) const;
  hixl::CtrlMsgPluginPtr TakeClientControlConnection(uint64_t remote_cluster_id, const std::string &peer_key) const;
  void CloseClientControlConnection(const ClusterInfo &cluster) const;
  void CloseAllClientControlConnections() const;
  ge::Status GenerateRankInfo(const std::string &peer_comm_res, std::string &rank_table, int32_t &local_rank_id,
                              int32_t &peer_rank_id) const;
  ge::Status DisconnectInfoProcess(const LLMDisconnectInfo &peer_disconnect_info) const;
  ge::Status ProcessDisconnectRequest(const hixl::CtrlMsgPluginPtr &connection, const std::vector<char> &msg) const;
  ge::Status ProcessConnectRequest(const hixl::CtrlMsgPluginPtr &connection, const std::vector<char> &msg,
                                   bool &keep_connection);
  ge::Status ParseConnectRequestHeader(const hixl::CtrlMsgPluginPtr &connection, const std::vector<char> &msg,
                                       LLMExchangeInfo &peer_exchange_info, std::string &requester_fingerprint) const;
  ge::Status EstablishServerEntity(const hixl::CtrlMsgPluginPtr &connection, LLMExchangeInfo &peer_exchange_info,
                                   const std::string &requester_fingerprint, bool allow_self_coexist) const;
  ge::Status CompleteServerConnect(const hixl::CtrlMsgPluginPtr &connection, uint64_t remote_cluster_id,
                                   bool &keep_connection, bool &status_sent);
  ge::Status ConnectToPeer(const std::string &remote_ip_str, uint32_t remote_port, int32_t timeout,
                           hixl::CtrlMsgPluginPtr &connection) const;
  ge::Status ValidatePeerLinkResponse(const ClusterInfo &cluster, const hixl::CtrlMsgPluginPtr &connection,
                                      const std::string &remote_ip_str, uint32_t remote_port,
                                      const LLMExchangeInfo &peer_exchange_info, bool &linking_acquired,
                                      uint64_t &linking_cluster_id, std::string &peer_fingerprint) const;
  ge::Status FinishClientLink(const hixl::CtrlMsgPluginPtr &connection, const std::string &remote_ip_str,
                              uint32_t remote_port, uint64_t remote_cluster_id, int32_t timeout,
                              ge::Status exchange_ret) const;
  // Reads the peer certificate fingerprint when TLS peer verification is enabled; returns SUCCESS with an
  // empty fingerprint when identity is not enforced. The error code and log fields live here so both daemon
  // entry points stay consistent.
  ge::Status GetPeerCertFingerprint(const hixl::CtrlMsgPluginPtr &connection, std::string &fingerprint) const;
  ge::Status GenerateLocalCommRes(const ClusterInfo &cluster);
  ge::Status CreateEntityMemInfo(EntityMemInfoPtr &mem_info_ptr) const;
  LLMExchangeInfo BuildExchangeInfo(const ClusterInfo &cluster, int32_t timeout,
                                    const EntityMemInfoPtr &mem_info_ptr) const;
  ge::Status SetEntityMemInfo(const LLMExchangeInfo &peer_exchange_info, EntityPtr entity,
                              EntityMemInfoPtr &mem_info_ptr) const;
  template <typename T>
  static ge::Status Serialize(const T &msg, std::string &msg_str);
  template <typename T>
  static ge::Status Deserialize(const std::vector<char> &msg_str, T &msg);

  uint64_t cluster_id_;
  int32_t device_id_;
  bool remote_cache_accessible_;
  CommEntityManager *comm_entity_manager_;
  CacheManager *cache_manager_;
  MsgHandlerPlugin handler_plugin_;
  hixl::TlsConfig tls_config_;
  bool tls_initialized_ = false;
  std::string local_comm_name_;
  HcclCommConfig comm_config_;
  aclrtContext aclrt_context_;
  std::mutex mutex_;
  std::string local_ip_;
  std::string local_comm_res_;
  GetMemHandles mem_handles_callback_;
  int32_t ctrl_epoll_fd_{-1};
  int32_t ctrl_wakeup_fd_{-1};
  std::atomic<bool> ctrl_monitor_running_{false};
  std::thread ctrl_monitor_thread_;
  struct ServerControlSlot {
    uint64_t cluster_id{0U};
    hixl::CtrlMsgPluginPtr connection;
    std::vector<uint8_t> rx_buf;
  };
  mutable std::mutex ctrl_conn_mutex_;
  mutable std::map<uint64_t, hixl::CtrlMsgPluginPtr> server_connections_;
  mutable std::map<int32_t, ServerControlSlot> fd_to_server_conn_;
  mutable std::map<std::string, hixl::CtrlMsgPluginPtr> client_connections_;
  mutable std::map<uint64_t, std::string> client_cluster_to_peer_key_;
  mutable std::mutex linking_clusters_mutex_;
  mutable std::set<uint64_t> client_linking_clusters_;
  mutable std::set<uint64_t> server_linking_clusters_;
};
}  // namespace llm
#endif  // CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_LINK_MSG_HANDLER_H_
