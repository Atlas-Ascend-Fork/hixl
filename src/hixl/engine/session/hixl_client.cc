/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/session/hixl_client.h"
#include <array>
#include <cerrno>
#include <unistd.h>
#include <sys/poll.h>
#include "securec.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/ctrl_msg.h"
#include "common/ctrl_msg_plugin.h"
#include "common/scope_guard.h"
#include "engine/transport/client_transport_factory.h"
#include "engine/endpoint_generator/endpoint_generator.h"
#include "engine/routing/endpoint_matcher.h"
#include "engine/routing/routing_client_transport.h"
#include "profiling/prof_reporter.h"
#include "nlohmann/json.hpp"

namespace hixl {
namespace {
constexpr uint64_t kMaxRecvRespBodySize = static_cast<uint64_t>(4ULL * 1024ULL * 1024ULL);
// Bound retransmission for a silent peer instead of waiting for tcp_retries2 (~15 min).
// 120 s avoids false unlink under batch D restart/congestion; A2 e2e detected the peer at ~130 s.
constexpr uint32_t kTcpUserTimeoutMs = 120000U;

std::string SerializeNotifyMsg(const NotifyMsg &msg) {
  nlohmann::json j{{"name", msg.name}, {"notify_msg", msg.notify_msg}};
  return j.dump();
}

Status ParseNotifyAckResult(const std::string &json_str) {
  Status result = PARAM_INVALID;
  auto j = nlohmann::json::parse(json_str);
  if (j.contains("result")) {
    j.at("result").get_to(result);
  }
  return result;
}

bool IsSocketDisconnectedErrno(int32_t err_no) {
  return err_no == EPIPE || err_no == EBADF || err_no == ECONNRESET || err_no == ENOTCONN || err_no == ESHUTDOWN ||
         err_no == ETIMEDOUT;
}
}  // namespace

Status HixlClient::Initialize(const std::vector<EndpointConfig> &local_endpoint_list, uint32_t timeout_ms,
                              bool is_lazy) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  HIXL_CHK_BOOL_RET_STATUS(!local_endpoint_list.empty(), PARAM_INVALID, "The input local_endpoint_list is empty");
  connection_ = MakeShared<CtrlMsgPlugin>();
  HIXL_CHECK_NOTNULL(connection_, "Failed to create control connection plugin, local_engine:%s, remote_engine:%s",
                     local_engine_.c_str(), remote_engine_.c_str());
  HIXL_DISMISSABLE_GUARD(close_ctrl_socket, [this] { CloseCtrlSocket(); });
  HIXL_CHK_STATUS_RET(connection_->Initialize(), "Failed to initialize control connection, peer_ip:%s, peer_port:%u",
                      server_ip_.c_str(), server_port_);
  std::vector<EndpointConfig> remote_endpoint_list;
  HIXL_CHK_STATUS_RET(connection_->Connect(server_ip_, server_port_, timeout_ms),
                      "Connect socket failed, peer_ip:%s, peer_port:%u, timeout:%u ms", server_ip_.c_str(),
                      server_port_, timeout_ms);
  HIXL_CHK_STATUS_RET(connection_->SetTcpUserTimeout(kTcpUserTimeoutMs),
                      "Failed to set TCP_USER_TIMEOUT, peer_ip:%s, peer_port:%u", server_ip_.c_str(), server_port_);
  HIXL_CHK_STATUS_RET(SendEndpointInfoReq(connection_, CtrlMsgType::kGetEndpointInfoReq, timeout_ms),
                      "HixlClient send GetEndpointInfoReq failed, connection:%s", connection_->Desc().c_str());
  HIXL_CHK_STATUS_RET(RecvEndpointInfoResp(connection_, remote_endpoint_list, timeout_ms),
                      "HixlClient receive GetEndpointInfoResp failed, connection:%s", connection_->Desc().c_str());
  HIXL_CHK_BOOL_RET_STATUS(!remote_endpoint_list.empty(), FAILED,
                           "HixlClient received empty remote_endpoint_list, local_engine:%s, remote_engine:%s",
                           local_engine_.c_str(), remote_engine_.c_str());
  std::vector<RoutePlan> plans;
  HIXL_CHK_STATUS_RET(
      EndpointMatcher::MatchRoutePlans(local_endpoint_list, remote_endpoint_list, plans, global_config_),
      "EndpointMatcher::MatchRoutePlans failed, local_engine:%s, remote_engine:%s, local_endpoints:%zu, "
      "remote_endpoints:%zu",
      local_engine_.c_str(), remote_engine_.c_str(), local_endpoint_list.size(), remote_endpoint_list.size());
  link_pairs_ = plans[0].pairs;
  HIXL_EVENT(
      "[HixlClient] link selected, local_engine:%s, remote_engine:%s, transport:%s, pair_count:%zu, route_count:%zu",
      local_engine_.c_str(), remote_engine_.c_str(), EndpointMatcher::TransportKindToString(plans[0].transport_kind),
      plans[0].pairs.size(), plans.size());
  LogLinkPairs("link");
  const TransportSessionArgs args = BuildSessionArgs(timeout_ms, is_lazy);
  HIXL_CHK_STATUS_RET(
      RoutingClientTransport::Create(args, plans, client_transport_),
      "RoutingClientTransport create transport failed, local_engine:%s, remote_engine:%s, route_count:%zu",
      local_engine_.c_str(), remote_engine_.c_str(), plans.size());
  HIXL_CHECK_NOTNULL(client_transport_,
                     "RoutingClientTransport create transport failed, local_engine:%s, remote_engine:%s",
                     local_engine_.c_str(), remote_engine_.c_str());
  HIXL_DISMISS_GUARD(close_ctrl_socket);
  return SUCCESS;
}

TransportSessionArgs HixlClient::BuildSessionArgs(uint32_t timeout_ms, bool is_lazy) const {
  TransportSessionArgs args{};
  args.server_ip = server_ip_;
  args.server_port = server_port_;
  args.rdma_tc = rdma_tc_;
  args.rdma_sl = rdma_sl_;
  args.global_config = global_config_;
  args.is_lazy = is_lazy;
  args.timeout_ms = timeout_ms;
  args.connection = connection_;
  args.local_engine = local_engine_;
  args.remote_engine = remote_engine_;
  return args;
}

Status HixlClient::SendEndpointInfoReq(const CtrlMsgPluginPtr &connection, CtrlMsgType msg_type,
                                       uint32_t timeout_ms) const {
  CtrlMsgHeader header{};
  header.magic = kMagicNumber;
  header.body_size = static_cast<uint64_t>(sizeof(CtrlMsgType));
  HIXL_CHK_STATUS_RET(connection->Send(&header, static_cast<uint64_t>(sizeof(header)), timeout_ms),
                      "HixlClient send header failed, connection:%s", connection->Desc().c_str());
  HIXL_CHK_STATUS_RET(connection->Send(&msg_type, static_cast<uint64_t>(sizeof(msg_type)), timeout_ms),
                      "HixlClient send msg_type failed, connection:%s", connection->Desc().c_str());
  return SUCCESS;
}

Status HixlClient::RecvEndpointInfoResp(const CtrlMsgPluginPtr &connection,
                                        std::vector<EndpointConfig> &remote_endpoint_list, uint32_t timeout_ms) const {
  CtrlMsgHeader header{};
  HIXL_CHK_STATUS_RET(connection->Recv(&header, static_cast<uint32_t>(sizeof(header)), timeout_ms),
                      "HixlClient receive header failed, connection:%s", connection->Desc().c_str());
  HIXL_CHK_BOOL_RET_STATUS(header.magic == kMagicNumber, PARAM_INVALID,
                           "Invalid magic for HixlClient RecvEndpointInfoResp, expect:0x%X, actual:0x%X", kMagicNumber,
                           header.magic);
  HIXL_CHK_BOOL_RET_STATUS(
      header.body_size > sizeof(CtrlMsgType) && header.body_size <= kMaxRecvRespBodySize, PARAM_INVALID,
      "Invalid body_size in HixlClient RecvEndpointInfoResp, body_size=%" PRIu64 ", must be in (%zu, %" PRIu64 "]",
      header.body_size, sizeof(CtrlMsgType), kMaxRecvRespBodySize);

  const uint64_t body_size = header.body_size;
  std::vector<uint8_t> body(body_size);
  HIXL_EVENT("[HixlClient] RecvEndpointInfoResp: receiving remote_endpoint_list body (%" PRIu64
             " bytes) from connection=%s begin",
             body_size, connection->Desc().c_str());
  HIXL_CHK_STATUS_RET(connection->Recv(body.data(), static_cast<uint32_t>(body_size), timeout_ms),
                      "HixlClient receive endpoint info body failed, body_size:%" PRIu64
                      " bytes, timeout:%u ms, "
                      "connection:%s",
                      body_size, timeout_ms, connection->Desc().c_str());
  HIXL_EVENT("[HixlClient] RecvEndpointInfoResp: receiving remote_endpoint_list body (%" PRIu64
             " bytes) from connection=%s success",
             body_size, connection->Desc().c_str());

  CtrlMsgType msg_type{};
  const void *src = static_cast<const void *>(body.data());
  errno_t rc = memcpy_s(&msg_type, sizeof(msg_type), src, sizeof(msg_type));
  HIXL_CHK_BOOL_RET_STATUS(rc == EOK, FAILED, "memcpy_s msg_type failed, rc=%d", static_cast<int32_t>(rc));
  HIXL_CHK_BOOL_RET_STATUS(msg_type == CtrlMsgType::kGetEndpointInfoResp, PARAM_INVALID,
                           "Unexpected msg_type=%d in RecvEndpointInfoResp, expect=%d", static_cast<int32_t>(msg_type),
                           static_cast<int32_t>(CtrlMsgType::kGetEndpointInfoResp));

  const size_t json_len = static_cast<size_t>(body_size - sizeof(CtrlMsgType));
  std::string json_str(reinterpret_cast<const char *>(body.data() + sizeof(msg_type)), json_len);
  return EndpointGenerator::DeserializeEndpointConfigList(json_str, remote_endpoint_list);
}

Status HixlClient::RegisterMem(const std::vector<MemHandleInfo> &mem_info_list) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  HIXL_CHK_BOOL_RET_STATUS(!is_finalized_, FAILED, "HixlClient is already finalized, remote_engine:%s",
                           remote_engine_.c_str());
  HIXL_CHK_BOOL_RET_STATUS(client_transport_ != nullptr, FAILED, "HixlClient is not initialized");
  for (const auto &mi : mem_info_list) {
    HIXL_CHK_STATUS_RET(client_transport_->RegisterMem(mi),
                        "HixlClient register memory failed, remote_engine:%s, mem_handle:%p, addr:0x%lx, "
                        "len:%zu bytes",
                        remote_engine_.c_str(), mi.mem_handle, mi.mem.addr, mi.mem.len);
  }
  if (is_connected_) {
    // 活链路上新增的注册：transport 已收到，传输通道需重连后才会拉取。失败推送不置脏。
    local_mem_changed_ = true;
  }
  return SUCCESS;
}

Status HixlClient::DeregisterMem(MemHandle mem_handle) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  if (client_transport_ == nullptr) {
    return SUCCESS;
  }
  HIXL_CHK_STATUS_RET(client_transport_->DeregisterMem(mem_handle),
                      "HixlClient deregister memory failed, mem_handle:%p", mem_handle);
  return SUCCESS;
}

bool HixlClient::MatchesDialAddr(const std::string &listen_info) const {
  std::string ip;
  std::string dialed_ip;
  int32_t port = 0;
  return ParseListenInfo(listen_info, ip, port) == SUCCESS && CanonicalizeIp(ip, ip) == SUCCESS &&
         CanonicalizeIp(server_ip_, dialed_ip) == SUCCESS && ip == dialed_ip &&
         port == static_cast<int32_t>(server_port_);
}

bool HixlClient::IsConnected() const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return is_connected_ && !is_finalized_;
}

Status HixlClient::DisconnectLocked() {
  if (is_finalized_ || !is_connected_) {
    return SUCCESS;
  }
  ClearTransferReqs();
  Status ret = (client_transport_ != nullptr) ? client_transport_->Disconnect() : SUCCESS;
  is_connected_ = false;
  return ret;
}

Status HixlClient::Disconnect() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  return DisconnectLocked();
}

Status HixlClient::RebuildLinkForMD(uint32_t timeout_ms, const EngineMd &md) {
  std::unique_lock<std::shared_mutex> lock(mutex_, std::try_to_lock);
  HIXL_CHK_BOOL_RET_STATUS(lock.owns_lock(), FAILED,
                           "[HixlClient] Link mutex is busy with concurrent operation, remote_engine:%s",
                           remote_engine_.c_str());
  HIXL_CHK_BOOL_RET_STATUS(!is_finalized_, FAILED, "HixlClient is already finalized, remote_engine:%s",
                           remote_engine_.c_str());
  if (!local_mem_changed_ && is_connected_ && imported_mem_.has_value() && *imported_mem_ == md.mem) {
    HIXL_EVENT("[HixlClient] metadata (md) import reuses link, mem_bytes:%zu bytes, remote_engine:%s", md.mem.size(),
               remote_engine_.c_str());
    return SUCCESS;
  }
  const uint32_t active_use_count = use_count_.load(std::memory_order_acquire);
  const bool requests_empty = request_manager_.Empty();
  HIXL_CHK_BOOL_RET_STATUS(active_use_count == 0U && requests_empty, FAILED,
                           "[HixlClient] Link is busy with in-flight transfers, remote_engine:%s, use_count:%u, "
                           "requests_empty:%d",
                           remote_engine_.c_str(), active_use_count, static_cast<int32_t>(requests_empty));
  AcquireUse();
  HIXL_DISMISSABLE_GUARD(use_guard, [this]() { ReleaseUse(); });
  HIXL_EVENT("[HixlClient] rebuild link, mem_bytes:%zu bytes, remote_engine:%s", md.mem.size(), remote_engine_.c_str());
  // Local additions were pushed on register; reconnect pulls the latest table while holding mutex_ continuously.
  // On failure, is_connected_ stays false so ClientManager evicts and finalizes the broken link.
  HIXL_CHK_STATUS_RET(DisconnectLocked(), "HixlClient disconnect before rebuild failed, remote_engine:%s",
                      remote_engine_.c_str());
  HIXL_CHK_STATUS_RET(ConnectLocked(timeout_ms), "HixlClient reconnect failed, remote_engine:%s",
                      remote_engine_.c_str());
  local_mem_changed_ = false;
  imported_mem_ = md.mem;
  return SUCCESS;
}

Status HixlClient::ImportRemoteMD(uint32_t timeout_ms, const EngineMd &md, bool link_built_for_md) {
  if (!MatchesDialAddr(md.listen_info)) {
    HIXL_LOGE(PARAM_INVALID,
              "[HixlClient] metadata (md) listen_info:%s differs from the dialed address %s:%u, remote_engine:%s",
              md.listen_info.c_str(), server_ip_.c_str(), server_port_, remote_engine_.c_str());
    return PARAM_INVALID;
  }
  // HCOMM cannot import memories on an established link yet, so an md is applied by the sync-and-rebuild logic
  // below. Once it can, every md takes the direct path and no md rebuilds the link.
  if (IsHcommDirectMemImportSupported()) {
    return ImportRemoteMemWithoutRebuild(timeout_ms, md);
  }
  if (link_built_for_md) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    HIXL_CHK_BOOL_RET_STATUS(!is_finalized_, FAILED, "HixlClient is already finalized, remote_engine:%s",
                             remote_engine_.c_str());
    imported_mem_ = md.mem;
    HIXL_EVENT("[HixlClient] metadata (md) import reuses link, mem_bytes:%zu bytes, remote_engine:%s", md.mem.size(),
               remote_engine_.c_str());
    return SUCCESS;
  }
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    HIXL_CHK_BOOL_RET_STATUS(!is_finalized_, FAILED, "HixlClient is already finalized, remote_engine:%s",
                             remote_engine_.c_str());
    // Reuse when no local registration is pending and md.mem equals the text of the last import. The CS layer
    // sorts the entries, so the same memory set always gives the same text.
    if (!local_mem_changed_ && is_connected_ && imported_mem_.has_value() && *imported_mem_ == md.mem) {
      HIXL_EVENT("[HixlClient] metadata (md) import reuses link, mem_bytes:%zu bytes, remote_engine:%s", md.mem.size(),
                 remote_engine_.c_str());
      return SUCCESS;
    }
  }
  return RebuildLinkForMD(timeout_ms, md);
}

Status HixlClient::ImportRemoteMemWithoutRebuild(uint32_t timeout_ms, const EngineMd &md) {
  // Take the use before reading the link state, so that idle eviction cannot destroy this client in between.
  AcquireUse();
  HIXL_DISMISSABLE_GUARD(use_guard, [this]() { ReleaseUse(); });
  // mutex_ is held exclusively across the transport call, like Connect(): the transport is destroyed by a concurrent
  // Finalize otherwise, and it exchanges control-plane messages that must not interleave with SendNotify.
  std::unique_lock<std::shared_mutex> lock(mutex_);
  HIXL_CHK_BOOL_RET_STATUS(!is_finalized_, FAILED, "HixlClient is already finalized, remote_engine:%s",
                           remote_engine_.c_str());
  HIXL_CHK_BOOL_RET_STATUS(client_transport_ != nullptr, FAILED, "HixlClient is not initialized");
  // Recovery is the caller's decision: Disconnect then import again.
  HIXL_CHK_BOOL_RET_STATUS(is_connected_, NOT_CONNECTED,
                           "[HixlClient] metadata (md) import rejected, link is not connected, remote_engine:%s",
                           remote_engine_.c_str());
  HIXL_CHK_STATUS_RET(client_transport_->ImportRemoteMem(md.mem, timeout_ms),
                      "Failed to import remote mem, remote_engine:%s", remote_engine_.c_str());
  HIXL_EVENT("[HixlClient] remote mem imported, mem_bytes:%zu, remote_engine:%s", md.mem.size(),
             remote_engine_.c_str());
  return SUCCESS;
}

Status HixlClient::ConnectLocked(uint32_t timeout_ms) {
  HIXL_CHK_BOOL_RET_STATUS(!is_finalized_, FAILED, "HixlClient is already finalized, remote_engine:%s",
                           remote_engine_.c_str());
  HIXL_CHK_BOOL_RET_STATUS(client_transport_ != nullptr, FAILED, "HixlClient is not initialized");
  HIXL_EVENT("[HixlClient] connect link start, local_engine:%s, remote_engine:%s, timeout_ms:%u", local_engine_.c_str(),
             remote_engine_.c_str(), timeout_ms);
  LogLinkPairs("connect link start");
  HIXL_DISMISSABLE_GUARD(dump_guard, [this]() { client_transport_->Dump("connect failed", DumpLogLevel::ERROR); });
  Status ret = client_transport_->Connect(timeout_ms);
  if (ret == ALREADY_CONNECTED) {
    HIXL_DISMISS_GUARD(dump_guard);
  } else if (ret != SUCCESS) {
    CheckAliveAndLogLocked("connect");
  }
  HIXL_CHK_STATUS_RET(ret, "HixlClient Connect failed, local_engine:%s, remote_engine:%s, timeout_ms:%u",
                      local_engine_.c_str(), remote_engine_.c_str(), timeout_ms);
  HIXL_DISMISS_GUARD(dump_guard);
  is_connected_ = true;
  HIXL_EVENT("[HixlClient] connect link success, local_engine:%s, remote_engine:%s, timeout_ms:%u",
             local_engine_.c_str(), remote_engine_.c_str(), timeout_ms);
  LogLinkPairs("connect link success");
  return SUCCESS;
}

Status HixlClient::Connect(uint32_t timeout_ms) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  return ConnectLocked(timeout_ms);
}

Status HixlClient::TransferSync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                uint32_t timeout_ms) {
  Status ret = SUCCESS;
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    HIXL_CHK_BOOL_RET_STATUS(!op_descs.empty(), PARAM_INVALID,
                             "HixlClient TransferSync failed, op_descs is empty, remote_engine:%s",
                             remote_engine_.c_str());
    HIXL_CHK_BOOL_RET_STATUS(client_transport_ != nullptr, FAILED, "HixlClient is not initialized, remote_engine:%s",
                             remote_engine_.c_str());
    HIXL_CHK_BOOL_RET_STATUS(is_connected_, NOT_CONNECTED, "HixlClient is not connected, remote_engine:%s",
                             remote_engine_.c_str());
    HIXL_DISMISSABLE_GUARD(dump_guard,
                           [this]() { client_transport_->Dump("transfer sync failed", DumpLogLevel::ERROR); });
    ret = client_transport_->TransferSync(op_descs, operation, timeout_ms);
    if ((ret == SUCCESS) || IsCallerTransferResult(ret)) {
      // A full pool or an unsupported direction leaves the link up, so there is nothing to dump.
      HIXL_DISMISS_GUARD(dump_guard);
      return ret;
    }
  }
  CheckAliveAndLog(ret, "transfer sync");
  return ret;
}

Status HixlClient::TransferAsync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                 const TransferArgs &optional_args, TransferReq &req) {
  req = nullptr;
  (void)optional_args;
  Status ret = SUCCESS;
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    HIXL_CHK_BOOL_RET_STATUS(!op_descs.empty(), PARAM_INVALID,
                             "HixlClient TransferAsync failed, op_descs is empty, remote_engine:%s",
                             remote_engine_.c_str());
    HIXL_CHK_BOOL_RET_STATUS(is_connected_, NOT_CONNECTED, "HixlClient is not connected, remote_engine:%s",
                             remote_engine_.c_str());
    HIXL_CHK_BOOL_RET_STATUS(client_transport_ != nullptr, FAILED, "HixlClient is not initialized, remote_engine:%s",
                             remote_engine_.c_str());
    HIXL_DISMISSABLE_GUARD(dump_guard,
                           [this]() { client_transport_->Dump("transfer async failed", DumpLogLevel::ERROR); });
    HixlProfType prof_type = (operation == READ ? HixlProfType::HixlOpBatchRead : HixlProfType::HixlOpBatchWrite);
    TransferReq id = nullptr;
    auto reservation = request_manager_.Reserve(id, GetProfStart(prof_type));
    HIXL_CHK_BOOL_RET_STATUS(reservation.Valid(), RESOURCE_EXHAUSTED,
                             "Failed to reserve transfer request, local_engine:%s, remote_engine:%s",
                             local_engine_.c_str(), remote_engine_.c_str());
    TransferReq backend_req = nullptr;
    ret = client_transport_->TransferAsync(op_descs, operation, backend_req);
    if (ret == SUCCESS) {
      reservation.Publish(backend_req);
      req = id;
      HIXL_DISMISS_GUARD(dump_guard);
      return SUCCESS;
    }
    if (IsCallerTransferResult(ret)) {
      // A full pool or an unsupported direction leaves the link up.
      HIXL_DISMISS_GUARD(dump_guard);
      return ret;
    }
  }
  CheckAliveAndLog(ret, "transfer async");
  HIXL_CHK_STATUS_RET(ret, "HixlClient TransferAsync failed, local_engine:%s, remote_engine:%s", local_engine_.c_str(),
                      remote_engine_.c_str());
  return ret;
}

Status HixlClient::GetTransferStatus(const TransferReq &req, TransferStatus &status) {
  std::shared_lock<std::shared_mutex> lock(mutex_, std::try_to_lock);
  if (!lock.owns_lock()) {
    status = TransferStatus::WAITING;
    return SUCCESS;
  }
  if (is_finalized_ || !is_connected_ || client_transport_ == nullptr) {
    status = TransferStatus::FAILED;
    const Status err = (!is_finalized_ && client_transport_ == nullptr) ? FAILED : NOT_CONNECTED;
    HIXL_LOGE(err,
              "HixlClient GetTransferStatus failed, finalized:%d, connected:%d, transport_null:%d, req:%p, "
              "local_engine:%s, remote_engine:%s",
              static_cast<int32_t>(is_finalized_), static_cast<int32_t>(is_connected_),
              static_cast<int32_t>(client_transport_ == nullptr), req, local_engine_.c_str(), remote_engine_.c_str());
    return err;
  }
  auto poll = request_manager_.TryBeginPoll(req);
  if (!poll.Found()) {
    status = TransferStatus::FAILED;
    HIXL_LOGD("HixlClient GetTransferStatus request not found, req:%p, local_engine:%s, remote_engine:%s", req,
              local_engine_.c_str(), remote_engine_.c_str());
    return PARAM_INVALID;
  }
  if (poll.AlreadyPolling()) {
    status = TransferStatus::WAITING;
    return SUCCESS;
  }
  HIXL_DISMISSABLE_GUARD(dump_guard,
                         [this]() { client_transport_->Dump("get transfer status failed", DumpLogLevel::ERROR); });
  const Status raw_ret = client_transport_->GetTransferStatus(poll.BackendReq(), status);
  const Status ret = (raw_ret == PARAM_INVALID) ? FAILED : raw_ret;
  if (ret != SUCCESS || status != TransferStatus::WAITING) {
    poll.MarkRemove();
    status = (ret == SUCCESS) ? status : TransferStatus::FAILED;
  }
  if (ret == SUCCESS && status == TransferStatus::COMPLETED) {
    HIXL_API_PROFILING_WITH_PROF_START(poll.ProfStart());
  }
  if (ret == SUCCESS && status != TransferStatus::FAILED) {
    HIXL_DISMISS_GUARD(dump_guard);
  }
  return ret;
}

void HixlClient::ClearTransferReqs() {
  request_manager_.Clear();
}

void HixlClient::AcquireUse() {
  use_count_.fetch_add(1U, std::memory_order_acq_rel);
}

void HixlClient::ReleaseUse() {
  use_count_.fetch_sub(1U, std::memory_order_acq_rel);
}

bool HixlClient::IsBusy() const {
  // 加一发生在 ClientManager 锁内。这里用 acquire，淘汰线程再次进这把锁后能看见本次传输已占用。
  // 先无独占锁检查 in-flight 异步请求表，避免后台心跳/淘汰检测抢占 mutex_ 独占锁而导致 GetTransferStatus 误返 WAITING。
  if (use_count_.load(std::memory_order_acquire) > 0U || !request_manager_.Empty()) {
    return true;
  }
  // A locked mutex_ (shared or unique) means another thread is running on this link, so do not wait here.
  std::unique_lock<std::shared_mutex> lock(mutex_, std::try_to_lock);
  if (!lock.owns_lock()) {
    return true;
  }
  return !request_manager_.Empty();
}

const std::string &HixlClient::GetRemoteEngine() const {
  return remote_engine_;
}

void HixlClient::CloseCtrlSocket() {
  if (connection_ != nullptr) {
    HIXL_LOGI("HixlClient close ctrl socket start, connection:%s", connection_->Desc().c_str());
    (void)connection_->Close();
    HIXL_LOGI("HixlClient close ctrl socket end, connection:%s", connection_->Desc().c_str());
    connection_.reset();
  }
}

Status HixlClient::Finalize() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  if (is_finalized_) {
    return SUCCESS;
  }
  is_finalized_ = true;
  ClearTransferReqs();
  HIXL_EVENT("[HixlClient] disconnect link start, local_engine:%s, remote_engine:%s", local_engine_.c_str(),
             remote_engine_.c_str());
  LogLinkPairs("disconnect link start");
  HIXL_DISMISSABLE_GUARD(dump_guard, [this]() {
    if (client_transport_ != nullptr) {
      client_transport_->Dump("disconnect failed", DumpLogLevel::ERROR);
    }
  });
  CloseCtrlSocket();
  Status ret = (client_transport_ != nullptr) ? client_transport_->Finalize() : SUCCESS;
  if (ret == SUCCESS) {
    HIXL_DISMISS_GUARD(dump_guard);
    HIXL_EVENT("[HixlClient] disconnect link success, local_engine:%s, remote_engine:%s", local_engine_.c_str(),
               remote_engine_.c_str());
    LogLinkPairs("disconnect link success");
  }
  is_connected_ = false;
  return ret;
}

void HixlClient::LogLinkPairs(const char *phase) const {
  for (size_t i = 0; i < link_pairs_.size(); ++i) {
    const auto &pair = link_pairs_[i];
    HIXL_EVENT(
        "[HixlClient] %s pair[%zu], local_engine:%s, remote_engine:%s, comm_type:%s, "
        "local_endpoint:{%s}, remote_endpoint:{%s}",
        phase, i, local_engine_.c_str(), remote_engine_.c_str(), CommTypeToString(pair.type),
        pair.local.ToString().c_str(), pair.remote.ToString().c_str());
  }
}

Status HixlClient::RecvNotifyAck(const CtrlMsgPluginPtr &connection, int32_t timeout_ms) const {
  CtrlMsgHeader header{};
  HIXL_CHK_STATUS_RET(connection->Recv(&header, static_cast<uint32_t>(sizeof(header)), timeout_ms),
                      "HixlClient receive NotifyAck header failed, connection:%s", connection->Desc().c_str());
  HIXL_CHK_BOOL_RET_STATUS(header.magic == kMagicNumber, PARAM_INVALID,
                           "Invalid magic for NotifyAck, expect:0x%X, actual:0x%X", kMagicNumber, header.magic);
  HIXL_CHK_BOOL_RET_STATUS(header.body_size > sizeof(CtrlMsgType) && header.body_size <= kMaxRecvRespBodySize,
                           PARAM_INVALID,
                           "Invalid body_size for NotifyAck, body_size:%" PRIu64 ", must be in (%zu, %" PRIu64 "]",
                           header.body_size, sizeof(CtrlMsgType), kMaxRecvRespBodySize);

  const uint64_t body_size = header.body_size;
  std::vector<uint8_t> body(body_size);
  HIXL_CHK_STATUS_RET(connection->Recv(body.data(), static_cast<uint32_t>(body_size), timeout_ms),
                      "HixlClient receive NotifyAck body failed, connection:%s", connection->Desc().c_str());

  CtrlMsgType msg_type{};
  const void *src = static_cast<const void *>(body.data());
  errno_t rc = memcpy_s(&msg_type, sizeof(msg_type), src, sizeof(msg_type));
  HIXL_CHK_BOOL_RET_STATUS(rc == EOK, FAILED, "memcpy_s msg_type failed, rc:%d", static_cast<int32_t>(rc));
  HIXL_CHK_BOOL_RET_STATUS(msg_type == CtrlMsgType::kNotifyAck, PARAM_INVALID,
                           "Unexpected msg_type=%d, expect kNotifyAck=%d", static_cast<int32_t>(msg_type),
                           static_cast<int32_t>(CtrlMsgType::kNotifyAck));

  const size_t json_len = static_cast<size_t>(body_size - sizeof(CtrlMsgType));
  std::string json_str(reinterpret_cast<const char *>(body.data() + sizeof(msg_type)), json_len);
  Status result = SUCCESS;
  try {
    result = ParseNotifyAckResult(json_str);
  } catch (const nlohmann::json::exception &e) {
    HIXL_LOGE(PARAM_INVALID, "Failed to parse NotifyAck, exception:%s", e.what());
    return PARAM_INVALID;
  }
  if (result != SUCCESS) {
    HIXL_LOGE(result, "NotifyAck result failed, result:%u", result);
    return result;
  }
  HIXL_LOGI("HixlClient received NotifyAck success");
  return SUCCESS;
}

Status HixlClient::CheckAlive() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  return CheckAliveLocked();
}

Status HixlClient::Recover() {
  // The recovery loop must never wait behind a long transfer: if this client is in use, its DOWN routes are
  // retried in a later round instead.
  std::unique_lock<std::shared_mutex> lock(mutex_, std::try_to_lock);
  if (!lock.owns_lock()) {
    return SUCCESS;
  }
  if (is_finalized_ || client_transport_ == nullptr) {
    return SUCCESS;
  }
  return client_transport_->RecoverRoutes();
}

bool HixlClient::IsCtrlSocketWritable() const {
  struct pollfd pfd = {};
  pfd.fd = connection_->Fd();
  pfd.events = POLLOUT;
  return poll(&pfd, 1, 0) > 0;
}

Status HixlClient::CheckAliveLocked() {
  HIXL_CHK_BOOL_RET_STATUS(connection_ != nullptr, FAILED,
                           "HixlClient CheckAlive failed, peer_ip:%s, peer_port:%u, control connection is null",
                           server_ip_.c_str(), server_port_);
  if (!connection_->IsUsable()) {
    HIXL_LOGE(FAILED, "HixlClient control connection is unusable, peer_ip:%s, peer_port:%u, fd:%d", server_ip_.c_str(),
              server_port_, connection_->Fd());
    CloseCtrlSocket();
    return FAILED;
  }
  CtrlMsgHeader header{};
  header.magic = kMagicNumber;
  header.body_size = sizeof(CtrlMsgType);
  CtrlMsgType msg_type = CtrlMsgType::kHeartBeat;
  std::array<uint8_t, sizeof(CtrlMsgHeader) + sizeof(CtrlMsgType)> heartbeat_msg{};
  errno_t rc = memcpy_s(heartbeat_msg.data(), heartbeat_msg.size(), &header, sizeof(header));
  HIXL_CHK_BOOL_RET_STATUS(rc == EOK, FAILED, "memcpy_s heartbeat header failed, rc=%d", static_cast<int32_t>(rc));
  rc = memcpy_s(heartbeat_msg.data() + sizeof(header), heartbeat_msg.size() - sizeof(header), &msg_type,
                sizeof(msg_type));
  HIXL_CHK_BOOL_RET_STATUS(rc == EOK, FAILED, "memcpy_s heartbeat msg_type failed, rc=%d", static_cast<int32_t>(rc));

  if (!IsCtrlSocketWritable()) {
    HIXL_LOGW(
        "HixlClient CheckAlive skipped heartbeat, ctrl socket is not writable, peer_ip:%s, peer_port:%u, connection:%s",
        server_ip_.c_str(), server_port_, connection_->Desc().c_str());
    return SUCCESS;
  }

  int32_t err_no = 0;
  Status ret =
      connection_->Send(heartbeat_msg.data(), heartbeat_msg.size(), CtrlMsgPlugin::kDefaultCtrlTimeoutMs, err_no);
  if (ret != SUCCESS) {
    if (!connection_->IsUsable() || IsSocketDisconnectedErrno(err_no)) {
      HIXL_LOGE(FAILED,
                "HixlClient CheckAlive send heartbeat failed, peer_ip:%s, peer_port:%u, connection=%s, errno=%d",
                server_ip_.c_str(), server_port_, connection_->Desc().c_str(), err_no);
      CloseCtrlSocket();
      return FAILED;
    }
    HIXL_LOGW("HixlClient CheckAlive send heartbeat failed, peer_ip:%s, peer_port:%u, connection=%s, errno=%d",
              server_ip_.c_str(), server_port_, connection_->Desc().c_str(), err_no);
    return SUCCESS;
  }
  return SUCCESS;
}

void HixlClient::CheckAliveAndLogLocked(const char *operation) {
  Status alive_ret = CheckAliveLocked();
  if (alive_ret != SUCCESS) {
    HIXL_LOGE(alive_ret,
              "HixlClient link alive check after %s failure, ctrl link is dead, local_engine:%s, remote_engine:%s, "
              "peer_ip:%s, peer_port:%u, check_alive_ret:%u",
              operation, local_engine_.c_str(), remote_engine_.c_str(), server_ip_.c_str(), server_port_,
              static_cast<uint32_t>(alive_ret));
  }
}

void HixlClient::CheckAliveAndLog(Status transfer_ret, const char *operation) {
  std::unique_lock<std::shared_mutex> ctrl_lock(mutex_, std::try_to_lock);
  if (!ctrl_lock.owns_lock()) {
    HIXL_LOGW(
        "HixlClient skipped link alive check after %s failure, link is busy, status:%u, "
        "local_engine:%s, remote_engine:%s, peer_ip:%s, peer_port:%u",
        operation, static_cast<uint32_t>(transfer_ret), local_engine_.c_str(), remote_engine_.c_str(),
        server_ip_.c_str(), server_port_);
    return;
  }
  if (is_finalized_) {
    HIXL_LOGW(
        "HixlClient skipped link alive check after %s failure, client is finalized, status:%u, "
        "local_engine:%s, remote_engine:%s, peer_ip:%s, peer_port:%u",
        operation, static_cast<uint32_t>(transfer_ret), local_engine_.c_str(), remote_engine_.c_str(),
        server_ip_.c_str(), server_port_);
    return;
  }
  CheckAliveAndLogLocked(operation);
}

Status HixlClient::SendNotify(const NotifyDesc &notify, int32_t timeout_ms) const {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  NotifyMsg notify_msg{notify.name.GetString(), notify.notify_msg.GetString()};

  HIXL_CHK_BOOL_RET_STATUS(notify_msg.name.size() <= kMaxNotifyNameLen, PARAM_INVALID,
                           "Notify name length invalid, size:%zu, max:%zu", notify_msg.name.size(), kMaxNotifyNameLen);
  HIXL_CHK_BOOL_RET_STATUS(notify_msg.notify_msg.size() <= kMaxNotifyMsgLen, PARAM_INVALID,
                           "Notify message too long, size:%zu, max:%zu", notify_msg.notify_msg.size(),
                           kMaxNotifyMsgLen);

  std::string msg_str;
  try {
    msg_str = SerializeNotifyMsg(notify_msg);
  } catch (const nlohmann::json::exception &e) {
    HIXL_LOGE(PARAM_INVALID, "Failed to serialize NotifyMsg, exception:%s", e.what());
    return PARAM_INVALID;
  }

  CtrlMsgHeader header{};
  header.magic = kMagicNumber;
  header.body_size = static_cast<uint64_t>(sizeof(CtrlMsgType) + msg_str.size());
  CtrlMsgType msg_type = CtrlMsgType::kNotify;

  HIXL_CHK_BOOL_RET_STATUS(connection_ != nullptr, FAILED,
                           "HixlClient SendNotify failed, control connection is null, peer_ip:%s, peer_port:%u",
                           server_ip_.c_str(), server_port_);

  HIXL_CHK_STATUS_RET(
      connection_->Send(&header, static_cast<uint64_t>(sizeof(header)), static_cast<uint32_t>(timeout_ms)),
      "HixlClient send NotifyMsg header failed, connection:%s", connection_->Desc().c_str());
  HIXL_CHK_STATUS_RET(
      connection_->Send(&msg_type, static_cast<uint64_t>(sizeof(msg_type)), static_cast<uint32_t>(timeout_ms)),
      "HixlClient send NotifyMsg msg_type failed, connection:%s", connection_->Desc().c_str());
  HIXL_CHK_STATUS_RET(
      connection_->Send(msg_str.c_str(), static_cast<uint64_t>(msg_str.size()), static_cast<uint32_t>(timeout_ms)),
      "HixlClient send NotifyMsg body failed, connection:%s", connection_->Desc().c_str());

  HIXL_LOGI("HixlClient sent NotifyMsg, name:%s, connection:%s", notify_msg.name.c_str(), connection_->Desc().c_str());
  HIXL_CHK_STATUS_RET(RecvNotifyAck(connection_, timeout_ms),
                      "HixlClient receive NotifyAck failed, timeout:%d ms, connection:%s", timeout_ms,
                      connection_->Desc().c_str());
  return SUCCESS;
}
}  // namespace hixl
