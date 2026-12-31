/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "cs/channel/channel.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "common/ctrl_msg.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"
#include "cs/endpoint/endpoint.h"
#include "cs/endpoint/endpoint_pair_lock.h"
#include "cs/message/conn_msg_handler.h"
#include "cs/resource/hixl_mem_store.h"

namespace hixl {
namespace {
constexpr size_t kMaxChannelHandshakeSteps = 16U;
constexpr uint32_t kInitialPairLockBackoffMs = 5U;
constexpr uint32_t kMaxPairLockBackoffMs = 40U;
constexpr uint32_t kPairLockBackoffFactor = 2U;

uint32_t RemainingMs(std::chrono::steady_clock::time_point deadline) {
  const auto now = std::chrono::steady_clock::now();
  if (now >= deadline) {
    return 0U;
  }
  const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
  if (remaining <= 0) {
    return 1U;
  }
  return static_cast<uint32_t>(
      std::min<int64_t>(remaining, static_cast<int64_t>(std::numeric_limits<uint32_t>::max())));
}

Status RequireRemainingTimeout(std::chrono::steady_clock::time_point deadline, uint32_t total_timeout_ms,
                               const CtrlMsgPluginPtr &connection, const char *stage, uint32_t &out_ms) {
  out_ms = RemainingMs(deadline);
  if (out_ms == 0U) {
    HIXL_LOGE(TIMEOUT,
              "[Channel] Serialized connect timed out, stage=%s, connection=%s, timeout=%u ms, remaining=%u ms", stage,
              connection->Desc().c_str(), total_timeout_ms, out_ms);
    return TIMEOUT;
  }
  return SUCCESS;
}

CreateChannelReq BuildCreateChannelReq(const EndpointDesc &local_ep, const ChannelDesc &channel_desc,
                                       uint32_t timeout_ms) {
  return CreateChannelReq{local_ep,
                          channel_desc.remote_endpoint_handle,
                          channel_desc.tc,
                          channel_desc.sl,
                          channel_desc.retry_cnt,
                          channel_desc.retry_interval,
                          channel_desc.channel_index,
                          channel_desc.qos,
                          timeout_ms};
}
}  // namespace

Status Channel::CompleteClientConnect(const ChannelDesc &channel_desc, const CtrlMsgPluginPtr &connection,
                                      std::chrono::steady_clock::time_point deadline, uint32_t timeout_ms,
                                      bool enforce_deadline) {
  uint32_t connect_timeout = timeout_ms;
  if (enforce_deadline) {
    HIXL_CHK_STATUS_RET(RequireRemainingTimeout(deadline, timeout_ms, connection, "before DoConnect", connect_timeout),
                        "[Channel] Serialized connect timed out before DoConnect, connection=%s, timeout=%u ms",
                        connection->Desc().c_str(), timeout_ms);
  }
  HIXL_CHK_STATUS_RET(DoConnect(channel_desc, connect_timeout), "[Channel] Connect failed, dst_id=0x%x, timeout=%u ms",
                      channel_desc.remote_endpoint.commAddr.id, connect_timeout);
  HIXL_DISMISSABLE_GUARD(channel_rollback, ([this]() {
                           const Status ret = Disconnect();
                           if (ret != SUCCESS) {
                             HIXL_LOGW("[Channel] Rollback channel failed. ret=%u", static_cast<uint32_t>(ret));
                           }
                         }));
  uint32_t resp_timeout = timeout_ms;
  if (enforce_deadline) {
    HIXL_CHK_STATUS_RET(
        RequireRemainingTimeout(deadline, timeout_ms, connection, "before RecvCreateChannelResponse", resp_timeout),
        "[Channel] Serialized connect timed out before RecvCreateChannelResponse, connection=%s, timeout=%u ms",
        connection->Desc().c_str(), timeout_ms);
  }
  HIXL_CHK_STATUS_RET(ConnMsgHandler::RecvCreateChannelResponse(connection, resp_timeout),
                      "[Channel] RecvCreateChannelResponse failed. connection=%s, timeout=%u ms",
                      connection->Desc().c_str(), resp_timeout);
  HIXL_CHK_STATUS_RET(RunClientHandshake(channel_desc, connection, deadline),
                      "[Channel] Client handshake failed, connection=%s, timeout=%u ms", connection->Desc().c_str(),
                      timeout_ms);
  HIXL_DISMISS_GUARD(channel_rollback);
  return SUCCESS;
}

Status Channel::Connect(const ChannelDesc &channel_desc, uint32_t timeout_ms, const CtrlMsgPluginPtr &connection) {
  Status ret = FAILED;
  if (connection == nullptr) {
    ret = DoConnect(channel_desc, timeout_ms);
  } else {
    HIXL_CHK_STATUS_RET(EnsureInitialized("Connect"), "[Channel] EnsureInitialized failed, connection=%s",
                        connection->Desc().c_str());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    if (ctx_.local_endpoint->Capabilities().serialize_connect) {
      ret = ConnectSerialized(channel_desc, timeout_ms, connection, deadline);
    } else {
      const CreateChannelReq create_body =
          BuildCreateChannelReq(ctx_.local_endpoint->GetEndpoint(), channel_desc, timeout_ms);
      HIXL_CHK_STATUS_RET(ConnMsgHandler::SendCreateChannelRequest(connection, create_body),
                          "[Channel] SendCreateChannelRequest failed, connection=%s, timeout=%u ms",
                          connection->Desc().c_str(), timeout_ms);
      ret = CompleteClientConnect(channel_desc, connection, deadline, timeout_ms, false);
    }
  }
  if (ret == SUCCESS) {
    ClearTransferFailureLatch();
  }
  return ret;
}

Status Channel::Disconnect() {
  const Status ret = DoDisconnect();
  if (ret == SUCCESS) {
    ClearTransferFailureLatch();
  }
  return ret;
}

Status Channel::ConnectSerialized(const ChannelDesc &channel_desc, uint32_t timeout_ms,
                                  const CtrlMsgPluginPtr &connection, std::chrono::steady_clock::time_point deadline) {
  EndpointPairLease pair_lease;
  HIXL_CHK_STATUS_RET(AcquireSerializedPermit(channel_desc, timeout_ms, connection, deadline, pair_lease),
                      "[Channel] AcquireSerializedPermit failed, connection=%s, timeout=%u ms",
                      connection->Desc().c_str(), timeout_ms);
  return CompleteClientConnect(channel_desc, connection, deadline, timeout_ms, true);
}

Status Channel::RequestSerializedPermitOnce(const ChannelDesc &channel_desc, uint32_t timeout_ms,
                                            const CtrlMsgPluginPtr &connection,
                                            std::chrono::steady_clock::time_point deadline, bool &peer_busy) const {
  peer_busy = false;
  uint32_t req_timeout = 0U;
  HIXL_CHK_STATUS_RET(RequireRemainingTimeout(deadline, timeout_ms, connection, "before send request", req_timeout),
                      "[Channel] Serialized connect timed out before send request, connection=%s, timeout=%u ms",
                      connection->Desc().c_str(), timeout_ms);
  const CreateChannelReq create_body =
      BuildCreateChannelReq(ctx_.local_endpoint->GetEndpoint(), channel_desc, req_timeout);
  HIXL_CHK_STATUS_RET(ConnMsgHandler::SendCreateChannelRequest(connection, create_body),
                      "[Channel] SendCreateChannelRequest failed, connection=%s, timeout=%u ms",
                      connection->Desc().c_str(), req_timeout);
  uint32_t recv_timeout = 0U;
  HIXL_CHK_STATUS_RET(RequireRemainingTimeout(deadline, timeout_ms, connection, "before recv permit", recv_timeout),
                      "[Channel] Serialized connect timed out before recv permit, connection=%s, timeout=%u ms",
                      connection->Desc().c_str(), timeout_ms);
  Status permit_result = FAILED;
  bool received_final_resp = false;
  HIXL_CHK_STATUS_RET(
      ConnMsgHandler::RecvCreateChannelPermitOrResult(connection, recv_timeout, permit_result, received_final_resp),
      "[Channel] RecvCreateChannelPermitOrResult failed. connection=%s, timeout=%u ms", connection->Desc().c_str(),
      recv_timeout);
  if (!received_final_resp && permit_result == RESOURCE_EXHAUSTED) {
    peer_busy = true;
    return SUCCESS;
  }
  if (received_final_resp || permit_result != SUCCESS) {
    const Status err = (permit_result != SUCCESS) ? permit_result : FAILED;
    HIXL_LOGE(err, "[Channel] CreateChannel permit rejected, connection=%s, final_resp=%s, result=%u, timeout=%u ms",
              connection->Desc().c_str(), received_final_resp ? "true" : "false", static_cast<uint32_t>(permit_result),
              timeout_ms);
    return err;
  }
  return SUCCESS;
}

Status Channel::AcquireSerializedPermit(const ChannelDesc &channel_desc, uint32_t timeout_ms,
                                        const CtrlMsgPluginPtr &connection,
                                        std::chrono::steady_clock::time_point deadline,
                                        EndpointPairLease &pair_lease) const {
  const EndpointDesc &local_ep = ctx_.local_endpoint->GetEndpoint();
  const bool high_prio = EndpointPairLockManager::IsHighPriorityDirection(local_ep, channel_desc.remote_endpoint);
  uint32_t backoff_ms = kInitialPairLockBackoffMs;
  while (true) {
    uint32_t wait_ms = 0U;
    HIXL_CHK_STATUS_RET(RequireRemainingTimeout(deadline, timeout_ms, connection, "waiting for pair lock", wait_ms),
                        "[Channel] Serialized connect timed out waiting for pair lock, connection=%s, timeout=%u ms",
                        connection->Desc().c_str(), timeout_ms);
    const PairAcquireOptions opts{high_prio, wait_ms, {}};
    HIXL_CHK_STATUS_RET(
        EndpointPairLockManager::Instance().Acquire(local_ep, channel_desc.remote_endpoint, opts, pair_lease),
        "[Channel] Acquire endpoint pair lock failed. connection=%s, timeout=%u ms", connection->Desc().c_str(),
        wait_ms);
    bool peer_busy = false;
    HIXL_CHK_STATUS_RET(RequestSerializedPermitOnce(channel_desc, timeout_ms, connection, deadline, peer_busy),
                        "[Channel] RequestSerializedPermitOnce failed, connection=%s, timeout=%u ms",
                        connection->Desc().c_str(), timeout_ms);
    if (!peer_busy) {
      return SUCCESS;
    }
    pair_lease.ReleaseAndWaitBackoff(backoff_ms, deadline);
    backoff_ms = std::min(backoff_ms * kPairLockBackoffFactor, kMaxPairLockBackoffMs);
  }
}

Status Channel::RunClientHandshake(const ChannelDesc &channel_desc, const CtrlMsgPluginPtr &connection,
                                   std::chrono::steady_clock::time_point deadline) {
  const auto deadline_ms =
      static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline.time_since_epoch()).count());
  std::vector<uint8_t> in_payload;
  std::vector<uint8_t> out_payload;
  bool done = false;
  bool exchanged = false;
  bool last_server_done = false;
  for (size_t step = 0U; step < kMaxChannelHandshakeSteps; ++step) {
    out_payload.clear();
    HIXL_CHK_STATUS_RET(StepClientHandshake(channel_desc, in_payload, out_payload, done),
                        "[Channel] StepClientHandshake failed. step=%zu", step);
    HIXL_CHK_BOOL_RET_STATUS(!out_payload.empty() || done, FAILED,
                             "[Channel] Handshake step produced no payload and did not complete, step=%zu", step);
    if (!out_payload.empty()) {
      const uint32_t remaining_ms = RemainingMs(deadline);
      HIXL_CHK_BOOL_RET_STATUS(remaining_ms > 0U, TIMEOUT,
                               "[Channel] Handshake deadline expired before send, step=%zu, remaining=%u ms, "
                               "deadline=%" PRIu64 " ms, expect remaining > 0 ms",
                               step, remaining_ms, deadline_ms);
      HIXL_CHK_STATUS_RET(ConnMsgHandler::SendChannelHandshakeRequest(connection, out_payload),
                          "[Channel] SendChannelHandshakeRequest failed. connection=%s, step=%zu",
                          connection->Desc().c_str(), step);
      const uint32_t recv_timeout = RemainingMs(deadline);
      HIXL_CHK_BOOL_RET_STATUS(recv_timeout > 0U, TIMEOUT,
                               "[Channel] Handshake deadline expired before recv, step=%zu, remaining=%u ms, "
                               "deadline=%" PRIu64 " ms, expect remaining > 0 ms",
                               step, recv_timeout, deadline_ms);
      in_payload.clear();
      bool server_done = false;
      HIXL_CHK_STATUS_RET(
          ConnMsgHandler::RecvChannelHandshakeResponse(connection, recv_timeout, in_payload, server_done),
          "[Channel] RecvChannelHandshakeResponse failed. connection=%s, step=%zu", connection->Desc().c_str(), step);
      exchanged = true;
      last_server_done = server_done;
    }
    if (done) {
      HIXL_CHK_BOOL_RET_STATUS(!exchanged || last_server_done, FAILED,
                               "[Channel] Handshake completed on client before server signaled done, step=%zu", step);
      return SUCCESS;
    }
  }
  HIXL_LOGE(UNSUPPORTED,
            "[Channel] Handshake did not complete within max_steps=%zu, completed_steps=%zu, exchanged=%s, "
            "last_server_done=%s, expect done=true",
            kMaxChannelHandshakeSteps, kMaxChannelHandshakeSteps, exchanged ? "true" : "false",
            last_server_done ? "true" : "false");
  return UNSUPPORTED;
}

Status Channel::StepClientHandshake(const ChannelDesc &channel_desc, const std::vector<uint8_t> &in_payload,
                                    std::vector<uint8_t> &out_payload, bool &done) {
  (void)channel_desc;
  (void)in_payload;
  out_payload.clear();
  done = true;
  return SUCCESS;
}

Status Channel::StepServerHandshake(const std::vector<uint8_t> &in_payload, std::vector<uint8_t> &out_payload,
                                    bool &done) {
  (void)in_payload;
  out_payload.clear();
  done = false;
  return UNSUPPORTED;
}

Status Channel::InitContext(const ChannelContext &ctx) {
  ctx_ = ctx;
  HIXL_CHK_BOOL_RET_STATUS(ctx_.local_endpoint != nullptr, FAILED, "[Channel] Initialize with null local endpoint");
  HIXL_CHK_BOOL_RET_STATUS(ctx_.mem_store != nullptr, FAILED, "[Channel] Initialize with null mem store");
  HIXL_CHK_BOOL_RET_STATUS(ctx_.global_config != nullptr, FAILED, "[Channel] Initialize with null global config");
  initialized_ = true;
  return SUCCESS;
}

Status Channel::EnsureInitialized(const char *op) const {
  HIXL_CHK_BOOL_RET_STATUS(initialized_, FAILED,
                           "[Channel] %s rejected, channel is not initialized; call Initialize() first", op);
  return SUCCESS;
}

bool Channel::NeedLocalMemValidation() const {
  // hccs/pcie/ubmem:device链路不经hcomm注册本地内存，跳过本地内存校验
  const EndpointDesc &local_ep = ctx_.local_endpoint->GetEndpoint();
  return !((local_ep.protocol == COMM_PROTOCOL_HCCS || local_ep.protocol == COMM_PROTOCOL_PCIE ||
            IsUbMemProtocol(local_ep.protocol)) &&
           local_ep.loc.locType == ENDPOINT_LOC_TYPE_DEVICE);
}

Status Channel::ValidateAddress(uint32_t list_num, const HixlOneSideOpDesc *desc_list) const {
  HIXL_CHK_STATUS_RET(ctx_.mem_store->BatchValidateMemoryAccess(list_num, desc_list, NeedLocalMemValidation()),
                      "Validate address failed, list_num=%u", list_num);
  return SUCCESS;
}

void Channel::LatchTransferFailure(Status ret) {
  if (transfer_failure_latched_) {
    return;
  }
  transfer_failure_latched_ = true;
  transfer_failure_status_ = ret;
  HIXL_LOGE(ret, "[Channel] Transfer failure latched, status=%u, expect SUCCESS", static_cast<uint32_t>(ret));
}

void Channel::ClearTransferFailureLatch() {
  transfer_failure_latched_ = false;
  transfer_failure_status_ = SUCCESS;
}

Status Channel::LatchTransferFailureIfNeeded(Status ret) {
  // UNSUPPORTED and RESOURCE_EXHAUSTED go back to the caller and leave the channel usable.
  if (ret != SUCCESS && !IsCallerTransferResult(ret)) {
    LatchTransferFailure(ret);
  }
  return ret;
}

Status Channel::BatchTransferSync(bool is_get, const char *op, const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                                  uint32_t timeout_ms) {
  HIXL_CHK_STATUS_RET(EnsureInitialized(op), "[Channel] EnsureInitialized failed, op=%s, list_num=%u", op, list_num);
  HIXL_CHK_BOOL_RET_STATUS(!transfer_failure_latched_, FAILED,
                           "[Channel] %s rejected after prior transfer failure. last_status=%u, list_num=%u", op,
                           static_cast<uint32_t>(transfer_failure_status_), list_num);
  const Status direction_ret = CheckTransferSupported(is_get);
  if (direction_ret == UNSUPPORTED) {
    // The channel already logged the error. Do not report an inner error or latch the channel.
    return direction_ret;
  }
  HIXL_CHK_STATUS_RET(direction_ret, "[Channel] %s rejected: transfer direction unsupported, is_get=%d, list_num=%u",
                      op, static_cast<int32_t>(is_get), list_num);
  if (list_num > 0U && desc_list != nullptr && ctx_.local_endpoint->NeedHostVaMapping()) {
    std::vector<HixlOneSideOpDesc> converted_descs;
    const HixlOneSideOpDesc *effective_descs = desc_list;
    HIXL_CHK_STATUS_RET(ctx_.mem_store->BatchValidateAndConvertIfNeeded(list_num, desc_list, converted_descs,
                                                                        effective_descs, NeedLocalMemValidation()),
                        "[Channel] ValidateAndConvertHostAddr failed, op=%s, list_num=%u", op, list_num);
    return LatchTransferFailureIfNeeded(DoBatchTransferSync(is_get, effective_descs, list_num, timeout_ms));
  }
  HIXL_CHK_STATUS_RET(ValidateAddress(list_num, desc_list), "[Channel] ValidateAddress failed, op=%s, list_num=%u", op,
                      list_num);
  return LatchTransferFailureIfNeeded(DoBatchTransferSync(is_get, desc_list, list_num, timeout_ms));
}

Status Channel::BatchTransferAsync(bool is_get, const char *op, const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                                   void **complete_handle) {
  HIXL_CHK_STATUS_RET(EnsureInitialized(op), "[Channel] EnsureInitialized failed, op=%s, list_num=%u", op, list_num);
  HIXL_CHK_BOOL_RET_STATUS(!transfer_failure_latched_, FAILED,
                           "[Channel] %s rejected after prior transfer failure. last_status=%u, list_num=%u", op,
                           static_cast<uint32_t>(transfer_failure_status_), list_num);
  const Status direction_ret = CheckTransferSupported(is_get);
  if (direction_ret == UNSUPPORTED) {
    // The channel already logged the error. Do not report an inner error or latch the channel.
    return direction_ret;
  }
  HIXL_CHK_STATUS_RET(direction_ret, "[Channel] %s rejected: transfer direction unsupported, is_get=%d, list_num=%u",
                      op, static_cast<int32_t>(is_get), list_num);
  if (list_num > 0U && desc_list != nullptr && ctx_.local_endpoint->NeedHostVaMapping()) {
    std::vector<HixlOneSideOpDesc> converted_descs;
    const HixlOneSideOpDesc *effective_descs = desc_list;
    HIXL_CHK_STATUS_RET(ctx_.mem_store->BatchValidateAndConvertIfNeeded(list_num, desc_list, converted_descs,
                                                                        effective_descs, NeedLocalMemValidation()),
                        "[Channel] ValidateAndConvertHostAddr failed, op=%s, list_num=%u", op, list_num);
    return LatchTransferFailureIfNeeded(DoBatchTransferAsync(is_get, effective_descs, list_num, complete_handle));
  }
  HIXL_CHK_STATUS_RET(ValidateAddress(list_num, desc_list), "[Channel] ValidateAddress failed, op=%s, list_num=%u", op,
                      list_num);
  return LatchTransferFailureIfNeeded(DoBatchTransferAsync(is_get, desc_list, list_num, complete_handle));
}

Status Channel::BatchPutSync(const HixlOneSideOpDesc *desc_list, uint32_t list_num, uint32_t timeout_ms) {
  return BatchTransferSync(false, "BatchPutSync", desc_list, list_num, timeout_ms);
}

Status Channel::BatchGetSync(const HixlOneSideOpDesc *desc_list, uint32_t list_num, uint32_t timeout_ms) {
  return BatchTransferSync(true, "BatchGetSync", desc_list, list_num, timeout_ms);
}

Status Channel::BatchPutAsync(const HixlOneSideOpDesc *desc_list, uint32_t list_num, void **complete_handle) {
  return BatchTransferAsync(false, "BatchPutAsync", desc_list, list_num, complete_handle);
}

Status Channel::BatchGetAsync(const HixlOneSideOpDesc *desc_list, uint32_t list_num, void **complete_handle) {
  return BatchTransferAsync(true, "BatchGetAsync", desc_list, list_num, complete_handle);
}

}  // namespace hixl
