/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_SESSION_HIXL_CLIENT_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_SESSION_HIXL_CLIENT_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>
#include "cs/hixl_cs.h"
#include "common/ctrl_msg_plugin.h"
#include "engine/engine_md.h"
#include "common/hixl_inner_types.h"
#include "common/ctrl_msg.h"
#include "engine/transport/client_transport.h"
#include "engine/transport/client_transport_factory.h"
#include "engine/hixl_options.h"
#include "engine/session/transfer_request_manager.h"

namespace hixl {

struct ClientConfig {
  std::vector<EndpointConfig> endpoint_list;
  std::string local_engine;
  std::string remote_engine;
  // 拨号地址，由 BuildClientConfig 统一解析
  std::string server_addr;
  std::optional<uint8_t> rdma_tc;
  std::optional<uint8_t> rdma_sl;
  uint32_t timeout_ms;
  GlobalResourceConfig global_config;
  bool is_lazy = false;
};

class HixlClient {
 public:
  /**
   * @brief HixlClient  构造函数
   * @param [in] server_ip  服务端监听 IPv4 地址
   * @param [in] server_port  服务端监听端口号
   */
  HixlClient(const std::string &server_ip, uint32_t server_port, const ClientConfig &config)
      : server_ip_(server_ip),
        server_port_(server_port),
        local_engine_(config.local_engine),
        remote_engine_(config.remote_engine),
        rdma_tc_(config.rdma_tc),
        rdma_sl_(config.rdma_sl),
        global_config_(config.global_config) {}
  ~HixlClient() = default;

  /**
   * @brief 注册本端内存，在 TransferSync 和 TransferAsync 之前需要调用
   * @param [in] mem_info_list 本端注册内存信息列表
   * @return 操作结果状态码
   */
  Status RegisterMem(const std::vector<MemHandleInfo> &mem_info_list);

  /**
   * @brief 解注册本端内存
   * @param [in] mem_handle 注册内存返回的内存handle
   * @return 操作结果状态码
   */
  Status DeregisterMem(MemHandle mem_handle);

  /**
   * @brief client初始化
   * @param [in] local_endpoint_list 客户端本地 endpoint_list
   * @param [in] timeout_ms          超时时间（ms）
   * @param [in] is_lazy             是否懒惰建链模式
   * @return 操作结果状态码
   */
  Status Initialize(const std::vector<EndpointConfig> &local_endpoint_list, uint32_t timeout_ms, bool is_lazy = false);

  /**
   * @brief 建链
   * @param [in] timeout_ms       超时时间（ms）
   * @return 操作结果状态码
   */
  Status Connect(uint32_t timeout_ms);

  /**
   * @brief 断链&销毁
   * @return 操作结果状态码
   */
  Status Finalize();

  /**
   * @brief 同步传输
   * @param [in] op_descs         批量操作的本地以及远端地址以及读取内存大小，
   * 批量操作的个数
   * @param [in] operation        读操作/写操作
   * @param [in] timeout_ms       超时时间
   * @return 操作结果状态码
   */
  Status TransferSync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation, uint32_t timeout_ms);

  /**
   * @brief 异步传输
   * @param [in] op_descs         批量操作的本地以及远端地址以及写入内存大小，
   * 批量操作的个数
   * @param [in] operation        读操作/写操作
   * @param [out] req             请求的handle，用于查询请求状态
   * @return 操作结果状态码
   */
  Status TransferAsync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                       const TransferArgs &optional_args, TransferReq &req);

  /**
   * @brief 查询异步传输状态
   * @param [in] req      请求的handle，用于查询请求状态
   * @param [out] status  传输状态
   * @return 操作结果状态码
   */
  Status GetTransferStatus(const TransferReq &req, TransferStatus &status);

  Status SendNotify(const NotifyDesc &notify, int32_t timeout_ms) const;

  Status CheckAlive();

  /**
   * @brief 重连已 DOWN 且探测到期的 Route。仅 failover 开启时有效，由 ClientManager 恢复线程周期调用。
   *        链路正被占用时跳过，不阻塞恢复线程。
   * @return 操作结果状态码
   */
  Status Recover();

  /**
   * @brief 本次传输占用这条链路。只在链路池开启时由 ClientManager 调用。
   */
  void AcquireUse();

  /**
   * @brief 本次传输结束，释放 AcquireUse 加上的占用。
   */
  void ReleaseUse();

  /**
   * @brief 判断链路是否正在传输，用于链路池回收时跳过繁忙链路
   * @return 占用计数大于 0、有未完成的异步请求，或有其他线程正在操作该链路时返回 true
   */
  bool IsBusy() const;

  /**
   * @brief 判断链路是否处于已建链且未销毁状态
   * @return 已建链且未销毁返回 true，否则返回 false
   */
  bool IsConnected() const;

  // Returns the underlying error as-is. Busy (in-flight transfers / lock contention) or address-mismatch validation
  // failures leave an existing connected link intact. Once rebuild tears down the old link, any Disconnect/Connect
  // failure leaves the link disconnected (IsConnected() == false) so ClientManager evicts and finalizes it rather
  // than leaving a zombie in the pool.
  // link_built_for_md is true when the caller built the link for this md; that link synced the peer's memories as
  // it connected.
  Status ImportRemoteMD(uint32_t timeout_ms, const EngineMd &md, bool link_built_for_md = false);

  const std::string &GetRemoteEngine() const;
  void SetLastAccessSeq(uint64_t seq) {
    last_access_seq_.store(seq, std::memory_order_relaxed);
  }
  uint64_t GetLastAccessSeq() const {
    return last_access_seq_.load(std::memory_order_relaxed);
  }

 private:
  bool MatchesDialAddr(const std::string &listen_info) const;

  // 只拆传输通道；endpoint 与已注册内存保留。
  Status Disconnect();
  Status DisconnectLocked();
  Status ConnectLocked(uint32_t timeout_ms);
  Status RebuildLinkForMD(uint32_t timeout_ms, const EngineMd &md);

  Status SendEndpointInfoReq(const CtrlMsgPluginPtr &connection, CtrlMsgType msg_type, uint32_t timeout_ms) const;
  Status RecvEndpointInfoResp(const CtrlMsgPluginPtr &connection, std::vector<EndpointConfig> &remote_endpoint_list,
                              uint32_t timeout_ms) const;
  Status RecvNotifyAck(const CtrlMsgPluginPtr &connection, int32_t timeout_ms) const;
  void CloseCtrlSocket();
  Status CheckAliveLocked();
  bool IsCtrlSocketWritable() const;
  void CheckAliveAndLogLocked(const char *operation);
  void CheckAliveAndLog(Status transfer_ret, const char *operation);
  void ClearTransferReqs();
  void LogLinkPairs(const char *phase) const;
  TransportSessionArgs BuildSessionArgs(uint32_t timeout_ms, bool is_lazy) const;

  std::string server_ip_;
  uint32_t server_port_;
  std::string local_engine_;
  std::string remote_engine_;
  std::optional<uint8_t> rdma_tc_;
  std::optional<uint8_t> rdma_sl_;
  bool is_connected_{false};  // true为已建链；false未建链
  bool is_finalized_{false};
  CtrlMsgPluginPtr connection_;
  std::unique_ptr<IClientTransport> client_transport_;
  std::vector<EndpointPair> link_pairs_;
  // Lifecycle and control-plane mutations (including SendNotify and CheckAlive) hold unique_lock; data-plane
  // TransferSync/TransferAsync/GetTransferStatus hold shared_lock so polling and multi-thread data operations do
  // not serialize on a single link mutex.
  mutable std::shared_mutex mutex_;
  // 链路池开启时，一次传输从取到 client 到调用返回之间的占用。未开启时保持 0，不参与判断。
  std::atomic<uint32_t> use_count_{0};
  std::atomic<uint64_t> last_access_seq_{0U};
  TransferRequestManager request_manager_;
  GlobalResourceConfig global_config_;
  // The md "mem" text of the last import; no value means never imported. Equal memory sets give equal text.
  // Read and written by the reuse-and-rebuild path of ImportRemoteMD only.
  std::optional<std::string> imported_mem_;
  // A live link has registrations not yet synced to the channel; a reconnect is needed to access them.
  bool local_mem_changed_ = false;

  // Imports the memories of an md into the established link without rebuilding it.
  Status ImportRemoteMemWithoutRebuild(uint32_t timeout_ms, const EngineMd &md);
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_SESSION_HIXL_CLIENT_H_
