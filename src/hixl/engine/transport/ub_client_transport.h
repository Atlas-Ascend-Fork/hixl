/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_UB_CLIENT_TRANSPORT_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_UB_CLIENT_TRANSPORT_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <vector>
#include "engine/transport/async_request_table.h"
#include "engine/transport/client_transport.h"
#include "engine/transport/client_transport_factory.h"
#include "common/segment.h"

namespace hixl {
// Concurrency contract: lifecycle ops (Connect/Disconnect/RegisterMem/DeregisterMem/ImportRemoteMem/Finalize)
// acquire handle_mutex_ exclusively to drain in-flight data-plane ops; TransferAsync/TransferSync/GetTransferStatus
// acquire handle_mutex_ shared and coordinate per-request state via async_workers_.
class UbClientTransport : public IClientTransport {
 public:
  static Status Create(const TransportSessionArgs &args, const TransportRouteSpec &spec,
                       std::unique_ptr<UbClientTransport> &out);
  explicit UbClientTransport(std::map<CommType, HixlClientHandle> handles, const std::string &local_engine = "",
                             const std::string &remote_engine = "", std::map<CommType, EndpointPair> link_pairs = {});
  ~UbClientTransport() override = default;

  Status Connect(uint32_t timeout_ms) override;
  bool IsConnected() const override;
  Status Disconnect() override;
  Status RegisterMem(const MemHandleInfo &mem_info) override;
  Status DeregisterMem(MemHandle mem_handle) override;
  Status ImportRemoteMem(const std::string &mem_json, uint32_t timeout_ms) override;
  Status TransferAsync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation, TransferReq &req) override;
  Status TransferSync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation, uint32_t timeout_ms) override;
  Status GetTransferStatus(const TransferReq &req, TransferStatus &status) override;
  Status Finalize() override;
  void Dump(const char *reason, DumpLogLevel level = DumpLogLevel::EVENT) const override;

 protected:
  /** 异步子请求（终态缓存：收敛即删，已终态不再下查） */
  struct SubReq {
    CommType type;
    TransferReq req{nullptr};
    TransferStatus status{TransferStatus::WAITING};
    Status error{SUCCESS};
  };
  using SubReqList = std::vector<SubReq>;

  // ==================== 子类扩展点（钩子）====================
  // ---- 数据视图 ----
  virtual std::vector<HixlClientHandle> GetHandlesForType(CommType type) const;
  virtual std::map<CommType, std::vector<HixlClientHandle>> GetAllLinkHandles() const;

  // ---- 创建 ----
  virtual Status CreateHandlesForType(CommType type, const HixlClientDesc &desc, const HixlClientConfig &config,
                                      const TransportSessionArgs &args);

  // ---- 传输 ----
  /** 须持 handle_mutex_ 共享锁调用；is_async 回填 req，同步阻塞至完成 */
  virtual Status SubmitDescsForType(CommType type, const std::vector<TransferOpDesc> &descs, bool is_get,
                                    uint32_t timeout_ms, bool is_async, TransferReq &req);
  /** 须持 handle_mutex_ 共享锁调用 */
  virtual Status CheckSubReqStatus(const SubReq &sub, TransferStatus &sub_status);

  // ---- Finalize（调用方已持锁）----
  virtual void ClearTransferStateLocked();
  // 在途异步请求记账随断链释放：底层已回收完成句柄，这些请求不得再被查询
  virtual void ReleaseInflightRequestsLocked();
  virtual void DestroyHandlesLocked();

  // ==================== 公共实现（基类与子类共用）====================
  /** 只建句柄，不建连接 */
  Status InitLinkPairs(const TransportSessionArgs &args, const TransportRouteSpec &spec);
  /** Create 尾段：lazy 字段 + 对端段表 */
  Status InitRemoteState(const TransportSessionArgs &args);
  // 重连前用控制连接重拉对端内存映射（remote_segments_ 只在 Create 时建过）
  Status RefreshRemoteState(uint32_t timeout_ms);
  Status EnsureLinksConnected(const std::vector<CommType> &types, uint32_t timeout_ms);
  std::vector<CommType> CollectMissingTypesLocked(const std::map<CommType, std::vector<TransferOpDesc>> &table) const;
  Status CheckTypesConnectedLocked(const std::map<CommType, std::vector<TransferOpDesc>> &table, const char *op) const;
  /** 每类型可含多个 worker，并行连接 */
  Status ConnectHandles(const std::map<CommType, std::vector<HixlClientHandle>> &handles, uint32_t timeout_ms);
  Status ClassifyTransfers(const std::vector<TransferOpDesc> &op_descs,
                           std::map<CommType, std::vector<TransferOpDesc>> &table) const;
  Status GetMemType(const std::vector<SegmentPtr> &segments, uintptr_t addr, size_t len, MemType &mem_type) const;
  Status BuildRemoteSegmentsFromMemInfo(const std::vector<MemInfo> &mem_info_list);
  /** 须持 mem/handle 锁调用 */
  void UnregisterAllMemLocked();
  Status AddLocalRange(uintptr_t addr, uint64_t len, MemType type);
  void RemoveLocalRange(uintptr_t addr, uint64_t len, MemType type);
  Status RollbackRegisteredHandles(const std::map<HixlClientHandle, MemHandle> &addr_handles, uintptr_t addr);
  Status UnregOneHandle(HixlClientHandle client, MemHandle mh, uintptr_t addr);
  PartialSubmitDrainResult DrainSubReqSpan(SubReq *subs, size_t count, uint32_t timeout_ms);
  Status DrainPartialSubReqs(SubReq *subs, size_t count, Status err, uint32_t timeout_ms);
  Status SubmitAndRecordAsyncTable(const std::map<CommType, std::vector<TransferOpDesc>> &table, TransferOp operation,
                                   TransferReq token, TransferReq &req);
  Status PollSubReqs(SubReqList &sub_reqs, TransferStatus &status);
  void EraseMemHandle(MemHandle mh);

  // ==================== 状态 ====================
  struct AddrMemRecord {
    uintptr_t addr{0};
    uint64_t len{0};
    MemType type{MEM_DEVICE};
    std::map<HixlClientHandle, MemHandle> handles;
  };

  std::map<CommType, HixlClientHandle> handles_;
  std::string local_engine_;
  std::string remote_engine_;
  std::map<CommType, EndpointPair> link_pairs_;
  std::map<CommType, std::vector<MemHandle>> mem_handles_;
  std::map<MemHandle, AddrMemRecord> handle_to_mem_record_;
  std::vector<SegmentPtr> local_segments_;
  std::vector<SegmentPtr> remote_segments_;
  AsyncRequestTable<SubReqList> async_workers_;
  // Lifecycle mutations (Connect/Disconnect/RegisterMem/DeregisterMem/ImportRemoteMem/Finalize) hold unique_lock;
  // data-plane TransferAsync/TransferSync/GetTransferStatus hold shared_lock.
  mutable std::shared_mutex handle_mutex_;
  mutable std::mutex mem_handle_mutex_;
  mutable std::shared_mutex local_seg_mutex_;
  mutable std::shared_mutex remote_seg_mutex_;

  bool lazy_mode_ = false;
  bool connect_triggered_ = false;
  std::set<CommType> connected_types_;
  uint32_t connect_timeout_ms_ = 0;
  CtrlMsgPluginPtr ctrl_connection_;  // 重连前用它重拉对端内存映射
  bool remote_mem_changed_ = false;   // 置位表示 remote_segments_ 待刷新
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_UB_CLIENT_TRANSPORT_H_
