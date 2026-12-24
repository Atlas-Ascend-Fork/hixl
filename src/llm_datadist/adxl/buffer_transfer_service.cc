/**
 * Copyright (c) 2025 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "buffer_transfer_service.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <thread>
#include <mutex>
#include "adxl/adxl_checker.h"
#include "adxl/adxl_types.h"
#include "common/def_types.h"
#include "base/err_msg.h"
#include "common/llm_utils.h"
#include "common/llm_scope_guard.h"
#include "adxl/adxl_utils.h"
#include "statistic_manager.h"

namespace adxl {
namespace {
constexpr int32_t kMillisToMicros = 1000;
constexpr uint64_t kTimeoutLoss = 100U;
constexpr uint64_t kBlockSize = 512 * 1024U;
constexpr size_t kServerPoolIndex = 1U;
constexpr size_t kMemcpyBatchLimit = 4096;
constexpr size_t kMemcpyBatchMinTime = 100000;
constexpr uint64_t kMaxBufferTimeoutUs =
    static_cast<uint64_t>(std::numeric_limits<int32_t>::max()) * static_cast<uint64_t>(kMillisToMicros);
constexpr uint64_t kMaxSendRespTimeoutUs = 5000000U;
constexpr size_t kMaxPendingBufferReqsPerChannel = 64U;
constexpr size_t kMaxPendingBufferReqsGlobal = 65536U;
constexpr size_t kMaxBufferSliceCount = 65536U;

void NotifyUnderLock(std::mutex &mtx, std::condition_variable &cv) {
  std::unique_lock<std::mutex> lock(mtx);
  lock.unlock();
  cv.notify_all();
}

bool IsReadTransferType(TransferType type) {
  return type == TransferType::kReadRH2H || type == TransferType::kReadRD2H || type == TransferType::kReadRH2D ||
         type == TransferType::kReadRD2D;
}

bool IsValidTransferType(TransferType type) {
  const auto value = static_cast<int32_t>(type);
  return value >= static_cast<int32_t>(TransferType::kWriteH2RH) && value < static_cast<int32_t>(TransferType::kEnd);
}

Status SumBufferLens(const std::vector<size_t> &buffer_lens, uint64_t &sum) {
  sum = 0U;
  for (size_t i = 0U; i < buffer_lens.size(); ++i) {
    ADXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(sum, buffer_lens[i], sum), PARAM_INVALID,
                             "buffer_lens overflow at index:%zu.", i);
  }
  return SUCCESS;
}

Status CheckCopySliceSizes(const std::vector<uintptr_t> &src_addrs, const std::vector<uintptr_t> &dst_addrs,
                           const std::vector<size_t> &sizes) {
  ADXL_CHK_BOOL_RET_STATUS(src_addrs.size() == dst_addrs.size(), PARAM_INVALID,
                           "src_addrs.size():%zu != dst_addrs.size():%zu.", src_addrs.size(), dst_addrs.size());
  ADXL_CHK_BOOL_RET_STATUS(src_addrs.size() == sizes.size(), PARAM_INVALID, "src_addrs.size():%zu != sizes.size():%zu.",
                           src_addrs.size(), sizes.size());
  return SUCCESS;
}
}  // namespace

Status BufferTransferService::Initialize() {
  ADXL_CHK_ACL_RET(aclrtGetCurrentContext(&aclrt_context_));
  ADXL_CHK_ACL_RET(aclrtGetDevice(&device_id_));
  buffer_req_processor_ = std::thread([this]() { ProcessBufferReqFirstStep(); });
  buffer_resp_processor_ = std::thread([this]() { ProcessBufferResp(); });
  buffer_second_step_processor_ = std::thread([this]() { ProcessBufferReqSecondStep(); });
  ctrl_msg_processor_ = std::thread([this]() { ProcessCtrlMsg(); });
  buff_addr_idles_.resize(npu_mem_pools_.size());
  for (size_t i = 0; i < npu_mem_pools_.size(); ++i) {
    auto &npu_mem_pool = npu_mem_pools_[i];
    while (true) {
      auto dev_buffer = npu_mem_pool->Alloc(buffer_size_);
      if (dev_buffer == nullptr) {
        LLMLOGI("Allocated buff num:%zu.", buff_addr_idles_[i].size());
        break;
      }
      buff_addr_idles_[i].emplace(dev_buffer, true);
    }
  }
  return SUCCESS;
}

void BufferTransferService::StopProcessorThreads() {
  NotifyUnderLock(buff_idle_mutex_, buff_idle_cv_);
  NotifyUnderLock(server_buff_idle_mutex_, server_buff_idle_cv_);
  auto stop_worker = [](std::mutex &mtx, std::condition_variable &cv, std::thread &worker) {
    NotifyUnderLock(mtx, cv);
    if (worker.joinable()) {
      worker.join();
    }
  };
  stop_worker(buffer_req_mutex_, buffer_req_cv_, buffer_req_processor_);
  stop_worker(buffer_resp_mutex_, buffer_resp_cv_, buffer_resp_processor_);
  stop_worker(buffer_second_step_mutex_, buffer_second_step_cv_, buffer_second_step_processor_);
  stop_worker(buffer_ctrl_msg_mutex_, ctrl_msg_cv_, ctrl_msg_processor_);
}

void BufferTransferService::DrainPendingQueuesAndFreePools() {
  {
    std::lock_guard<std::mutex> lock(buffer_req_mutex_);
    decltype(buffer_req_queue_) empty;
    buffer_req_queue_.swap(empty);
    channel_pending_reqs_.clear();
  }
  {
    std::lock_guard<std::mutex> lock(buffer_resp_mutex_);
    decltype(buffer_resp_queue_) empty;
    buffer_resp_queue_.swap(empty);
  }
  {
    std::lock_guard<std::mutex> lock(buffer_second_step_mutex_);
    while (!buffer_second_step_queue_.empty()) {
      ReleaseServerBuffer(llm::ValueToPtr(buffer_second_step_queue_.front().second.local_buffer_addr));
      buffer_second_step_queue_.pop();
    }
  }
  {
    std::lock_guard<std::mutex> lock(buffer_ctrl_msg_mutex_);
    while (!buffer_ctrl_msg_queue_.empty()) {
      ReleaseServerBuffer(llm::ValueToPtr(buffer_ctrl_msg_queue_.front().second.local_buffer_addr));
      buffer_ctrl_msg_queue_.pop();
    }
  }
  for (size_t i = 0; i < npu_mem_pools_.size(); ++i) {
    auto &npu_mem_pool = npu_mem_pools_[i];
    for (auto &dev_buffer : buff_addr_idles_[i]) {
      npu_mem_pool->Free(dev_buffer.first);
    }
  }
  buff_addr_idles_.clear();
}

void BufferTransferService::Finalize() {
  stop_signal_.store(true);
  StopProcessorThreads();
  DrainPendingQueuesAndFreePools();
}

Status BufferTransferService::CalcTimeoutUs(int32_t timeout_in_millis, uint64_t &timeout_us) {
  ADXL_CHK_BOOL_RET_STATUS(timeout_in_millis > 0, PARAM_INVALID, "timeout_in_millis:%d ms must be > 0 ms.",
                           timeout_in_millis);
  timeout_us = static_cast<uint64_t>(timeout_in_millis) * static_cast<uint64_t>(kMillisToMicros);
  return SUCCESS;
}

int32_t BufferTransferService::ClampTimeoutMs(uint64_t timeout_us) {
  const uint64_t timeout_ms = timeout_us / static_cast<uint64_t>(kMillisToMicros);
  return static_cast<int32_t>(
      std::min<uint64_t>(timeout_ms, static_cast<uint64_t>(std::numeric_limits<int32_t>::max())));
}

Status BufferTransferService::Transfer(const ChannelPtr &channel, TransferType type,
                                       const std::vector<TransferOpDesc> &op_descs, int32_t timeout_in_millis) {
  uint64_t timeout = 0U;
  ADXL_CHK_STATUS_RET(CalcTimeoutUs(timeout_in_millis, timeout), "Invalid transfer timeout:%d ms", timeout_in_millis);
  const auto start = std::chrono::steady_clock::now();
  auto req_id = next_req_id_.fetch_add(1);
  {
    std::lock_guard<std::mutex> lock(req_id_mutex_);
    req_id_buffers_.emplace(req_id, std::set<void *>());
  }
  LLM_MAKE_GUARD(req_id_guard, ([this, req_id]() { CleanupTransferReq(req_id); }));
  uint64_t time_cost =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
  auto left_timeout = timeout - time_cost;
  auto ret = DoTransferTask(channel, op_descs, left_timeout, type, req_id);
  LLMLOGI("DoTransferTask ret:%d.", ret);
  // wait until timeout to clear task in server
  time_cost = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
  left_timeout = timeout - time_cost;
  ADXL_CHK_STATUS_RET(CheckReqFinishStatus(left_timeout, req_id), "Transfer failed.");
  ADXL_CHK_STATUS_RET(ret, "DoTransferTask failed, channel_id:%s, transfer_type:%s, req_id:%lu.",
                      channel->GetChannelId().c_str(), TransferTypeToString(type).c_str(), req_id);
  LLMLOGI("Success to transfer with buffer type:%s, channel id:%s.", TransferTypeToString(type).c_str(),
          channel->GetChannelId().c_str());
  time_cost = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  StatisticManager::GetInstance().UpdateBufferTransferCost(
      channel->GetStatisticChannelId(), time_cost, GetTransferBytes(op_descs), GetTransferOpDescCount(op_descs));
  return SUCCESS;
}

Status BufferTransferService::DoTransferTask(const ChannelPtr &channel, const std::vector<TransferOpDesc> &op_descs,
                                             uint64_t timeout, TransferType type, uint64_t req_id) {
  const auto start = std::chrono::steady_clock::now();
  std::vector<TransferOpDesc> current_batch;
  size_t current_batch_size = 0;
  for (const auto &op_desc : op_descs) {
    uint64_t time_cost =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
    auto left_timeout = timeout - time_cost;
    if (op_desc.len >= buffer_size_) {
      ADXL_CHK_STATUS_RET(TransferLargeData(channel, op_desc, left_timeout, req_id, type),
                          "Transfer large data failed");
      continue;
    }
    // small data, add to batch until buffer is full
    if (current_batch_size + op_desc.len > buffer_size_) {
      ADXL_CHK_STATUS_RET(FlushBatch(channel, current_batch, left_timeout, req_id, type), "Flush batch failed.");
      current_batch.clear();
      current_batch_size = 0;
    }
    current_batch.push_back(op_desc);
    current_batch_size += op_desc.len;
  }
  if (!current_batch.empty()) {
    uint64_t time_cost =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
    auto left_timeout = timeout - time_cost;
    ADXL_CHK_STATUS_RET(FlushBatch(channel, current_batch, left_timeout, req_id, type), "Flush batch failed.");
  }
  return SUCCESS;
}

Status BufferTransferService::CheckReqFinishStatus(uint64_t timeout, uint64_t req_id) {
  const auto start = std::chrono::steady_clock::now();
  std::unique_lock<std::mutex> lock(req_id_mutex_);
  while (true) {
    auto it = req_id_buffers_.find(req_id);
    if (it == req_id_buffers_.end() || it->second.empty()) {
      break;
    }
    uint64_t time_cost =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
    req_id_cv_.wait_for(lock, std::chrono::microseconds(timeout - time_cost), [this, req_id]() {
      auto it = req_id_buffers_.find(req_id);
      return it == req_id_buffers_.end() || it->second.empty();
    });
  }
  return SUCCESS;
}

void BufferTransferService::TrackReqBuffer(uint64_t req_id, void *dev_buffer) {
  std::lock_guard<std::mutex> lock(req_id_mutex_);
  req_id_buffers_[req_id].emplace(dev_buffer);
}

void BufferTransferService::RecordBufferContext(uint64_t req_id, void *dev_buffer, const ChannelPtr &channel,
                                                const BufferReq &buffer_req) {
  std::lock_guard<std::mutex> lock(req_id_mutex_);
  req_buffer_contexts_[{req_id, dev_buffer}] = BufferReqContext{channel, buffer_req.transfer_type, buffer_req.src_addrs,
                                                                buffer_req.buffer_lens, buffer_req.total_buffer_len};
}

void BufferTransferService::CancelTrackedBuffer(uint64_t req_id, void *dev_buffer) {
  std::lock_guard<std::mutex> lock(req_id_mutex_);
  bool was_tracked = false;
  auto it = req_id_buffers_.find(req_id);
  if (it != req_id_buffers_.end()) {
    was_tracked = it->second.erase(dev_buffer) > 0U;
  }
  req_buffer_contexts_.erase({req_id, dev_buffer});
  if (was_tracked) {
    ReleaseBuffer(dev_buffer);
  }
}

Status BufferTransferService::FlushBatch(const ChannelPtr &channel, const std::vector<TransferOpDesc> &op_descs,
                                         uint64_t timeout, uint64_t req_id, TransferType type) {
  auto start = std::chrono::steady_clock::now();
  void *dev_buffer = nullptr;
  ADXL_CHK_STATUS_RET(TryGetBuffer(dev_buffer, timeout), "Failed to get buffer.");
  TrackReqBuffer(req_id, dev_buffer);
  LLM_DISMISSABLE_GUARD(buffer_guard, ([this, req_id, dev_buffer]() { CancelTrackedBuffer(req_id, dev_buffer); }));
  auto buffer_addr = llm::PtrToValue(dev_buffer);

  BufferReq buffer_req{};
  buffer_req.req_id = req_id;
  buffer_req.dst_addrs.reserve(op_descs.size());
  buffer_req.buffer_addr = buffer_addr;
  buffer_req.buffer_lens.reserve(op_descs.size());
  buffer_req.transfer_type = type;
  std::vector<uintptr_t> src_addrs;
  std::vector<uintptr_t> buffer_addrs;
  src_addrs.reserve(op_descs.size());
  buffer_addrs.reserve(op_descs.size());
  size_t total_buffer_len = 0;
  for (const auto &op_desc : op_descs) {
    buffer_req.dst_addrs.emplace_back(op_desc.remote_addr);
    buffer_req.buffer_lens.emplace_back(op_desc.len);
    src_addrs.emplace_back(op_desc.local_addr);
    buffer_addrs.emplace_back(buffer_addr);
    buffer_addr += op_desc.len;
    total_buffer_len += op_desc.len;
  }
  buffer_req.total_buffer_len = total_buffer_len;
  uint64_t time_cost =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
  auto left_timeout = timeout - time_cost;
  if (type == TransferType::kReadRH2H || type == TransferType::kReadRD2H || type == TransferType::kReadRH2D ||
      type == TransferType::kReadRD2D) {
    buffer_req.src_addrs = std::move(src_addrs);
  } else {
    auto kind = (type == TransferType::kWriteD2RH || type == TransferType::kWriteD2RD) ? ACL_MEMCPY_DEVICE_TO_DEVICE
                                                                                       : ACL_MEMCPY_HOST_TO_DEVICE;
    ADXL_CHK_STATUS_RET(
        ProcessCopy(channel, src_addrs, buffer_addrs, buffer_req.buffer_lens, std::make_pair(kind, left_timeout)),
        "Copy failed");
    time_cost = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    StatisticManager::GetInstance().UpdateClientCopyCost(channel->GetStatisticChannelId(), time_cost);
  }
  RecordBufferContext(req_id, dev_buffer, channel, buffer_req);
  ADXL_CHK_STATUS_RET(SendBufferReq(channel, buffer_req, timeout, start), "Send req failed.");
  LLM_DISMISS_GUARD(buffer_guard);
  return SUCCESS;
}

Status BufferTransferService::TransferLargeData(const ChannelPtr &channel, const TransferOpDesc &op_desc,
                                                uint64_t timeout, uint64_t req_id, TransferType type) {
  auto start = std::chrono::steady_clock::now();
  auto left_size = op_desc.len;
  auto addr = op_desc.local_addr;
  auto remote_addr = op_desc.remote_addr;
  auto left_timeout = timeout;
  while (left_size > 0) {
    void *dev_buffer = nullptr;
    ADXL_CHK_STATUS_RET(TryGetBuffer(dev_buffer, left_timeout), "Failed to get buffer.");
    TrackReqBuffer(req_id, dev_buffer);
    LLM_DISMISSABLE_GUARD(buffer_guard, ([this, req_id, dev_buffer]() { CancelTrackedBuffer(req_id, dev_buffer); }));
    auto count = std::min(buffer_size_, left_size);
    auto dev_buffer_addr = llm::PtrToValue(dev_buffer);
    BufferReq buffer_req{type,  req_id,          0,    {addr}, dev_buffer_addr, {dev_buffer_addr}, {count},
                         count, dev_buffer_addr, start};
    auto buffer_addrs = GenerateBufferReq(buffer_req, addr, remote_addr, dev_buffer_addr, count);
    uint64_t time_cost =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
    left_timeout = timeout - time_cost;
    if (type == TransferType::kWriteH2RH || type == TransferType::kWriteH2RD || type == TransferType::kWriteD2RH ||
        type == TransferType::kWriteD2RD) {
      auto kind = (type == TransferType::kWriteD2RH || type == TransferType::kWriteD2RD) ? ACL_MEMCPY_DEVICE_TO_DEVICE
                                                                                         : ACL_MEMCPY_HOST_TO_DEVICE;
      ADXL_CHK_STATUS_RET(ProcessCopy(channel, buffer_req.src_addrs, buffer_addrs, buffer_req.buffer_lens,
                                      std::make_pair(kind, left_timeout)),
                          "Copy failed");
      time_cost =
          std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
      StatisticManager::GetInstance().UpdateClientCopyCost(channel->GetStatisticChannelId(), time_cost);
      buffer_req.src_addrs = {};
    }
    RecordBufferContext(req_id, dev_buffer, channel, buffer_req);
    ADXL_CHK_STATUS_RET(SendBufferReq(channel, buffer_req, timeout, start), "Send req failed.");
    LLM_DISMISS_GUARD(buffer_guard);
    left_size -= count;
    addr += count;
    remote_addr += count;
    time_cost = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
    left_timeout = timeout - time_cost;
  }
  return SUCCESS;
}

std::vector<uintptr_t> BufferTransferService::GenerateBufferReq(BufferReq &buffer_req, uintptr_t addr,
                                                                uintptr_t remote_addr, uintptr_t dev_buffer_addr,
                                                                uint64_t count) {
  std::vector<uintptr_t> buffer_addrs = {dev_buffer_addr};
  buffer_addrs.clear();
  buffer_req.src_addrs.clear();
  buffer_req.dst_addrs.clear();
  buffer_req.buffer_lens.clear();
  auto src_addr = addr;
  auto dst_addr = remote_addr;
  while (count > 0) {
    auto block_count = std::min(kBlockSize, count);
    buffer_req.src_addrs.emplace_back(src_addr);
    buffer_req.buffer_lens.emplace_back(block_count);
    buffer_req.dst_addrs.emplace_back(dst_addr);
    buffer_addrs.emplace_back(dev_buffer_addr);
    count -= block_count;
    src_addr += block_count;
    dst_addr += block_count;
    dev_buffer_addr += block_count;
  }
  return buffer_addrs;
}

void BufferTransferService::ProcessBufferReqFirstStep() {
  aclrtSetCurrentContext(aclrt_context_);
  while (!stop_signal_.load()) {
    std::pair<ChannelPtr, BufferReq> req;
    {
      std::unique_lock<std::mutex> lock(buffer_req_mutex_);
      buffer_req_cv_.wait(lock, [this] { return !buffer_req_queue_.empty() || stop_signal_.load(); });
      if (stop_signal_.load()) {
        break;
      }
      req = std::move(buffer_req_queue_.front());
      buffer_req_queue_.pop();
      ReleasePendingChannelReqLocked(req.first.get());
    }
    auto &channel = req.first;
    auto &buffer_req = req.second;
    if (channel->IsFinalized()) {
      LLMLOGW("Skip first step, channel is finalized, channel_id:%s.", channel->GetChannelId().c_str());
      continue;
    }
    if (!CheckTimeout(buffer_req)) {
      auto type = buffer_req.transfer_type;
      (type == TransferType::kReadRH2H || type == TransferType::kReadRD2H || type == TransferType::kReadRH2D ||
       type == TransferType::kReadRD2D)
          ? HandleBufferCopy(channel, req.second)
          : HandleBufferD2D(channel, req.second);
    }
  }
}

void BufferTransferService::ProcessBufferReqSecondStep() {
  aclrtSetCurrentContext(aclrt_context_);
  while (!stop_signal_.load()) {
    std::pair<ChannelPtr, BufferReq> req;
    {
      std::unique_lock<std::mutex> lock(buffer_second_step_mutex_);
      buffer_second_step_cv_.wait(lock, [this] { return !buffer_second_step_queue_.empty() || stop_signal_.load(); });
      if (stop_signal_.load()) {
        break;
      }
      req = std::move(buffer_second_step_queue_.front());
      buffer_second_step_queue_.pop();
    }
    auto &channel = req.first;
    auto &buffer_req = req.second;
    if (channel->IsFinalized()) {
      LLMLOGW("Skip second step, channel is finalized, channel_id:%s.", channel->GetChannelId().c_str());
      ReleaseServerBuffer(llm::ValueToPtr(buffer_req.local_buffer_addr));
      continue;
    }
    if (!CheckTimeout(buffer_req)) {
      auto type = buffer_req.transfer_type;
      (type == TransferType::kReadRH2H || type == TransferType::kReadRD2H || type == TransferType::kReadRH2D ||
       type == TransferType::kReadRD2D)
          ? HandleBufferD2D(channel, req.second)
          : HandleBufferCopy(channel, req.second);
    } else {
      ReleaseServerBuffer(llm::ValueToPtr(buffer_req.local_buffer_addr));
    }
  }
}

Status BufferTransferService::HandleBufferD2D(const ChannelPtr &channel, BufferReq &buffer_req) {
  LLMLOGI("Processing BufferReq for channel:%s, type:%s", channel->GetChannelId().c_str(),
          TransferTypeToString(buffer_req.transfer_type).c_str());
  ADXL_CHK_STATUS_RET(ValidatePeerBufferReq(buffer_req), "Invalid peer BufferReq.");
  LLM_DISMISSABLE_GUARD(
      failed_guard, ([this, &buffer_req]() { ReleaseServerBuffer(llm::ValueToPtr(buffer_req.local_buffer_addr)); }));
  const auto start = std::chrono::steady_clock::now();
  const auto timeout = buffer_req.timeout;

  auto type = buffer_req.transfer_type;
  auto is_write = (type == TransferType::kWriteH2RH || type == TransferType::kWriteH2RD ||
                   type == TransferType::kWriteD2RH || type == TransferType::kWriteD2RD);
  TransferOp op = TransferOp::WRITE;
  if (is_write) {
    op = TransferOp::READ;
    void *dev_buffer = nullptr;
    ADXL_CHK_STATUS_RET(TryGetServerBuffer(dev_buffer, timeout));
    buffer_req.local_buffer_addr = llm::PtrToValue(dev_buffer);
  } else {
    ADXL_CHK_BOOL_RET_STATUS(IsOwnedActiveBuffer(llm::ValueToPtr(buffer_req.local_buffer_addr), kServerPoolIndex),
                             PARAM_INVALID,
                             "Invalid server relay HBM buffer addr:0x%lx for D2D read transfer, req_id:%lu.",
                             static_cast<unsigned long>(buffer_req.local_buffer_addr), buffer_req.req_id);
  }
  uint64_t time_cost =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
  auto left_time = timeout - time_cost;
  std::vector<TransferOpDesc> op_descs{
      TransferOpDesc{buffer_req.local_buffer_addr, buffer_req.buffer_addr, buffer_req.total_buffer_len}};
  ADXL_CHK_STATUS_RET(D2DTransfer(channel, op, op_descs, left_time), "D2D transfer failed.");
  time_cost = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  LLMLOGI("D2D time cost:%lu us, data num:%zu.", time_cost, op_descs.size());
  StatisticManager::GetInstance().UpdateServerD2DCost(channel->GetStatisticChannelId(), time_cost);
  ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
  left_time = timeout - time_cost;
  buffer_req.timeout = left_time;
  if (is_write) {
    ADXL_CHK_STATUS_RET(PushSecondStepReq(channel, buffer_req), "Push second step req failed.");
  } else {
    PushCtrlMsg(channel, buffer_req);
  }
  LLM_DISMISS_GUARD(failed_guard);
  return SUCCESS;
}

Status BufferTransferService::D2DTransfer(const ChannelPtr &channel, TransferOp transfer_op,
                                          const std::vector<TransferOpDesc> &op_descs, uint64_t timeout) {
  // `timeout` is the remaining budget (μs) handed down by the caller; RunSyncOnSlot expects milliseconds.
  // The HcclBatch issue runs inside RunSyncOnSlot's lambda, so nothing is spent here before the sync —
  // convert the full budget.
  const int32_t timeout_in_millis = ClampTimeoutMs(timeout);
  ADXL_CHK_BOOL_RET_STATUS(timeout_in_millis > 0, TIMEOUT, "Transfer timeout.");
  auto issue_fn = [&channel, transfer_op, &op_descs, timeout](aclrtStream stream) -> Status {
    return channel->TransferAsyncWithTimeout(transfer_op, op_descs, stream, timeout);
  };
  ADXL_CHK_STATUS_RET(channel->RunSyncOnSlot(issue_fn, timeout_in_millis), "transfer failed.");
  return SUCCESS;
}

Status BufferTransferService::PrepareServerCopyBuffer(BufferReq &buffer_req, bool is_read, uint64_t &left_timeout,
                                                      const std::chrono::steady_clock::time_point &start) {
  if (!is_read) {
    return SUCCESS;
  }
  void *dev_buffer = nullptr;
  ADXL_CHK_STATUS_RET(TryGetServerBuffer(dev_buffer, buffer_req.timeout), "Failed to get server buffer.");
  buffer_req.local_buffer_addr = llm::PtrToValue(dev_buffer);
  const uint64_t time_cost =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  ADXL_CHK_BOOL_RET_STATUS(time_cost < buffer_req.timeout, TIMEOUT, "Transfer timeout.");
  left_timeout = buffer_req.timeout - time_cost;
  return SUCCESS;
}

Status BufferTransferService::BuildBufferSliceAddrs(uintptr_t base_addr, const std::vector<size_t> &buffer_lens,
                                                    size_t count, uint64_t max_total_len,
                                                    std::vector<uintptr_t> &addrs) const {
  ADXL_CHK_BOOL_RET_STATUS(buffer_lens.size() >= count, PARAM_INVALID,
                           "buffer_lens size:%zu is smaller than required count:%zu.", buffer_lens.size(), count);
  addrs.clear();
  addrs.reserve(count);
  // buffer_lens are peer-controlled; accumulate offsets with overflow detection and keep within max_total_len
  // (local pool size for server copy, or server-reported total for client resp handling).
  uint64_t accumulated = 0U;
  for (size_t i = 0U; i < count; ++i) {
    uintptr_t slice_addr = 0U;
    ADXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(base_addr, accumulated, slice_addr), PARAM_INVALID,
                             "base_addr + accumulated overflow at index:%zu.", i);
    addrs.emplace_back(slice_addr);
    ADXL_CHK_BOOL_RET_STATUS(
        !ge::AddOverflow(accumulated, buffer_lens[i], accumulated) && (accumulated <= max_total_len), PARAM_INVALID,
        "accumulated buffer length out of range at index:%zu, max_total_len:%lu.", i, max_total_len);
  }
  return SUCCESS;
}

Status BufferTransferService::ProcessBufferCopyByType(const ChannelPtr &channel, BufferReq &buffer_req,
                                                      const std::vector<uintptr_t> &copy_buff_addrs,
                                                      uint64_t left_timeout) {
  const auto type = buffer_req.transfer_type;
  if (type == TransferType::kReadRH2H || type == TransferType::kReadRD2H || type == TransferType::kReadRH2D ||
      type == TransferType::kReadRD2D) {
    auto kind = (type == TransferType::kReadRD2H || type == TransferType::kReadRD2D) ? ACL_MEMCPY_DEVICE_TO_DEVICE
                                                                                     : ACL_MEMCPY_HOST_TO_DEVICE;
    return ProcessCopy(channel, buffer_req.dst_addrs, copy_buff_addrs, buffer_req.buffer_lens,
                       std::make_pair(kind, left_timeout));
  }
  auto kind = (type == TransferType::kWriteH2RD || type == TransferType::kWriteD2RD) ? ACL_MEMCPY_DEVICE_TO_DEVICE
                                                                                     : ACL_MEMCPY_DEVICE_TO_HOST;
  return ProcessCopy(channel, copy_buff_addrs, buffer_req.dst_addrs, buffer_req.buffer_lens,
                     std::make_pair(kind, left_timeout));
}

Status BufferTransferService::ValidatePeerBufferReq(const BufferReq &buffer_req) const {
  ADXL_CHK_BOOL_RET_STATUS(IsValidTransferType(buffer_req.transfer_type), PARAM_INVALID, "Invalid transfer_type:%d.",
                           static_cast<int32_t>(buffer_req.transfer_type));
  ADXL_CHK_BOOL_RET_STATUS(buffer_req.dst_addrs.size() == buffer_req.buffer_lens.size(), PARAM_INVALID,
                           "dst_addrs.size():%zu != buffer_lens.size():%zu.", buffer_req.dst_addrs.size(),
                           buffer_req.buffer_lens.size());
  ADXL_CHK_BOOL_RET_STATUS(buffer_req.dst_addrs.size() <= kMaxBufferSliceCount, PARAM_INVALID,
                           "dst_addrs.size():%zu exceeds max:%zu.", buffer_req.dst_addrs.size(), kMaxBufferSliceCount);
  ADXL_CHK_BOOL_RET_STATUS(buffer_req.total_buffer_len > 0U && buffer_req.total_buffer_len <= buffer_size_,
                           PARAM_INVALID, "Total buffer length:%lu B must be in (0, %lu B].",
                           buffer_req.total_buffer_len, buffer_size_);
  uint64_t lens_sum = 0U;
  ADXL_CHK_STATUS_RET(SumBufferLens(buffer_req.buffer_lens, lens_sum), "Failed to sum buffer_lens.");
  ADXL_CHK_BOOL_RET_STATUS(lens_sum == buffer_req.total_buffer_len, PARAM_INVALID,
                           "sum(buffer_lens):%lu B != total_buffer_len:%lu B.", lens_sum, buffer_req.total_buffer_len);
  ADXL_CHK_BOOL_RET_STATUS(buffer_req.buffer_addr != 0U, PARAM_INVALID,
                           "Invalid null remote relay buffer_addr with total_buffer_len:%lu B.",
                           buffer_req.total_buffer_len);
  uintptr_t remote_end = 0U;
  ADXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(buffer_req.buffer_addr, buffer_req.total_buffer_len, remote_end),
                           PARAM_INVALID,
                           "remote relay buffer_addr:0x%lx range overflow with total_buffer_len:%lu B, max_addr:0x%lx.",
                           static_cast<unsigned long>(buffer_req.buffer_addr), buffer_req.total_buffer_len,
                           static_cast<unsigned long>(std::numeric_limits<uintptr_t>::max()));
  for (size_t i = 0U; i < buffer_req.dst_addrs.size(); ++i) {
    if (buffer_req.buffer_lens[i] == 0U) {
      continue;
    }
    ADXL_CHK_BOOL_RET_STATUS(buffer_req.dst_addrs[i] != 0U, PARAM_INVALID,
                             "Invalid null dst_addr at index:%zu with non-zero len:%zu.", i, buffer_req.buffer_lens[i]);
    uintptr_t dst_end = 0U;
    ADXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(buffer_req.dst_addrs[i], buffer_req.buffer_lens[i], dst_end),
                             PARAM_INVALID, "dst_addr range overflow at index:%zu, len:%zu.", i,
                             buffer_req.buffer_lens[i]);
    uintptr_t conflict_start = 0U;
    uintptr_t conflict_end = 0U;
    ADXL_CHK_BOOL_RET_STATUS(
        !OverlapsLocalRelayPool(buffer_req.dst_addrs[i], buffer_req.buffer_lens[i], conflict_start, conflict_end),
        PARAM_INVALID, "dst_addr:0x%lx len:%zu B at index:%zu overlaps local relay HBM pool [0x%lx, 0x%lx).",
        static_cast<unsigned long>(buffer_req.dst_addrs[i]), buffer_req.buffer_lens[i], i,
        static_cast<unsigned long>(conflict_start), static_cast<unsigned long>(conflict_end));
  }
  return SUCCESS;
}

Status BufferTransferService::HandleBufferCopy(const ChannelPtr &channel, BufferReq &buffer_req) {
  ADXL_CHK_STATUS_RET(ValidatePeerBufferReq(buffer_req), "Invalid peer BufferReq.");
  LLM_DISMISSABLE_GUARD(
      failed_guard, ([this, &buffer_req]() { ReleaseServerBuffer(llm::ValueToPtr(buffer_req.local_buffer_addr)); }));
  auto start = std::chrono::steady_clock::now();
  auto left_timeout = buffer_req.timeout;
  auto type = buffer_req.transfer_type;
  auto is_read = (type == TransferType::kReadRH2H || type == TransferType::kReadRD2H ||
                  type == TransferType::kReadRH2D || type == TransferType::kReadRD2D);
  ADXL_CHK_STATUS_RET(PrepareServerCopyBuffer(buffer_req, is_read, left_timeout, start),
                      "Failed to prepare server copy buffer.");
  if (!is_read) {
    ADXL_CHK_BOOL_RET_STATUS(IsOwnedActiveBuffer(llm::ValueToPtr(buffer_req.local_buffer_addr), kServerPoolIndex),
                             PARAM_INVALID, "Invalid server relay HBM buffer addr:0x%lx for write copy, req_id:%lu.",
                             static_cast<unsigned long>(buffer_req.local_buffer_addr), buffer_req.req_id);
  }
  std::vector<uintptr_t> copy_buff_addrs;
  ADXL_CHK_STATUS_RET(BuildBufferSliceAddrs(buffer_req.local_buffer_addr, buffer_req.buffer_lens,
                                            buffer_req.dst_addrs.size(), buffer_size_, copy_buff_addrs),
                      "Failed to build copy buffer addrs.");
  ADXL_CHK_STATUS_RET(ProcessBufferCopyByType(channel, buffer_req, copy_buff_addrs, left_timeout), "Copy failed.");
  const uint64_t time_cost =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  LLMLOGI("Copy time cost:%lu us", time_cost);
  StatisticManager::GetInstance().UpdateServerCopyCost(channel->GetStatisticChannelId(), time_cost);
  ADXL_CHK_BOOL_RET_STATUS(time_cost < buffer_req.timeout, TIMEOUT, "Transfer timeout.");
  buffer_req.timeout -= time_cost;
  if (is_read) {
    ADXL_CHK_STATUS_RET(PushSecondStepReq(channel, buffer_req), "Push second step req failed.");
  } else {
    PushCtrlMsg(channel, buffer_req);
  }
  LLM_DISMISS_GUARD(failed_guard);
  return SUCCESS;
}

Status BufferTransferService::ProcessCopy(const ChannelPtr &channel, const std::vector<uintptr_t> &src_addrs,
                                          const std::vector<uintptr_t> &dst_addrs, std::vector<size_t> &sizes,
                                          CopyExtraInfo extra_info) {
  ADXL_CHK_STATUS_RET(CheckCopySliceSizes(src_addrs, dst_addrs, sizes), "Copy slice sizes are inconsistent.");
  auto &kind = extra_info.first;
  if ((kind == ACL_MEMCPY_DEVICE_TO_DEVICE) || !support_batch_copy_batch_) {
    return ProcessCopyWithAsync(channel, src_addrs, dst_addrs, sizes, extra_info);
  } else {
    auto start = std::chrono::steady_clock::now();
    auto &timeout = extra_info.second;
    auto left_num = src_addrs.size();
    size_t slice_index = 0;
    while (left_num > 0) {
      auto batch_num = std::min(left_num, kMemcpyBatchLimit);
      uint64_t time_cost =
          std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
      ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
      auto left_timeout = timeout - time_cost;
      ADXL_CHK_BOOL_RET_STATUS(left_timeout > kMemcpyBatchMinTime, TIMEOUT, "Timeout is not enough.");
      auto ret = ProcessCopyWithBatch(SliceInfo{src_addrs, dst_addrs, sizes}, batch_num, slice_index, extra_info);
      ADXL_CHK_BOOL_RET_STATUS(ret != FAILED, FAILED, "Batch copy failed.");
      if (ret == UNSUPPORTED) {
        support_batch_copy_batch_ = false;
        return ProcessCopyWithAsync(channel, src_addrs, dst_addrs, sizes, extra_info);
      }
      LLMLOGI("Batch copy time cost:%lu us",
              std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
      left_num -= batch_num;
      slice_index += batch_num;
    }
  }
  return SUCCESS;
}

Status BufferTransferService::ProcessCopyWithBatch(const SliceInfo &slice_info, uint64_t batch_num,
                                                   uint64_t slice_index, CopyExtraInfo extra_info) const {
  auto &kind = extra_info.first;
  std::vector<void *> void_dst_addrs(batch_num);
  std::vector<void *> void_src_addrs(batch_num);
  std::vector<size_t> sizes(batch_num);
  std::vector<aclrtMemcpyBatchAttr> attrs(batch_num);
  std::vector<size_t> attrsIds(batch_num);
  size_t idx = 0;
  for (uint64_t i = 0; i < batch_num; i++) {
    auto loc = aclrtMemLocation{static_cast<uint32_t>(device_id_), aclrtMemLocationType::ACL_MEM_LOCATION_TYPE_DEVICE};
    auto another_loc = aclrtMemLocation{0, aclrtMemLocationType::ACL_MEM_LOCATION_TYPE_HOST};
    if (kind == ACL_MEMCPY_DEVICE_TO_HOST) {
      attrs[i] = aclrtMemcpyBatchAttr{another_loc, loc, {}};
    } else {
      attrs[i] = aclrtMemcpyBatchAttr{loc, another_loc, {}};
    }
    attrsIds[i] = idx++;
    void_src_addrs[i] = llm::ValueToPtr(slice_info.src_addrs[slice_index + i]);
    void_dst_addrs[i] = llm::ValueToPtr(slice_info.dst_addrs[slice_index + i]);
    sizes[i] = slice_info.sizes[slice_index + i];
  }
  size_t fail_idx;
  auto ret = aclrtMemcpyBatch(void_dst_addrs.data(), sizes.data(), void_src_addrs.data(), sizes.data(), batch_num,
                              attrs.data(), attrsIds.data(), batch_num, &fail_idx);
  ADXL_CHK_BOOL_RET_SPECIAL_STATUS(ret == ACL_ERROR_RT_FEATURE_NOT_SUPPORT, UNSUPPORTED,
                                   "aclrtMemcpyBatch is not supported.");
  return ret == ACL_SUCCESS ? SUCCESS : FAILED;
}

Status BufferTransferService::ProcessCopyWithAsync(const ChannelPtr &channel, const std::vector<uintptr_t> &src_addrs,
                                                   const std::vector<uintptr_t> &dst_addrs, std::vector<size_t> &sizes,
                                                   CopyExtraInfo extra_info) {
  auto timeout = extra_info.second;
  auto memcpy_kind = extra_info.first;
  auto start = std::chrono::steady_clock::now();
  // extra_info.second carries the copy budget in microseconds; RunSyncOnSlot expects milliseconds. The memcpy issue
  // runs inside RunSyncOnSlot's lambda, so nothing is spent here before the sync — convert the full budget directly.
  const int32_t timeout_in_millis = ClampTimeoutMs(timeout);
  ADXL_CHK_BOOL_RET_STATUS(timeout_in_millis > 0, TIMEOUT, "Transfer timeout.");
  auto issue_fn = [&src_addrs, &dst_addrs, &sizes, memcpy_kind](aclrtStream stream) -> Status {
    for (size_t i = 0; i < src_addrs.size(); ++i) {
      ADXL_CHK_ACL_RET(aclrtMemcpyAsync(llm::ValueToPtr(dst_addrs[i]), sizes[i], llm::ValueToPtr(src_addrs[i]),
                                        sizes[i], memcpy_kind, stream));
    }
    return SUCCESS;
  };
  ADXL_CHK_STATUS_RET(channel->RunSyncOnSlot(issue_fn, timeout_in_millis), "Async copy failed.");
  LLMLOGI("Async copy time cost:%lu us",
          std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
  return SUCCESS;
}

void BufferTransferService::ProcessCtrlMsg() {
  while (!stop_signal_.load()) {
    std::pair<ChannelPtr, BufferReq> buffer_req;
    {
      std::unique_lock<std::mutex> lock(buffer_ctrl_msg_mutex_);
      ctrl_msg_cv_.wait(lock, [this] { return !buffer_ctrl_msg_queue_.empty() || stop_signal_.load(); });
      if (stop_signal_.load()) {
        break;
      }
      buffer_req = std::move(buffer_ctrl_msg_queue_.front());
      buffer_ctrl_msg_queue_.pop();
    }
    auto &channel = buffer_req.first;
    if (channel->IsFinalized()) {
      LLMLOGW("Skip ctrl msg, channel is finalized, channel_id:%s.", channel->GetChannelId().c_str());
      ReleaseServerBuffer(llm::ValueToPtr(buffer_req.second.local_buffer_addr));
      continue;
    }
    HandleCtrlMsg(channel, buffer_req.second);
  }
}

Status BufferTransferService::HandleCtrlMsg(const ChannelPtr &channel, const BufferReq &buffer_req) {
  auto start = std::chrono::steady_clock::now();
  // free local buffer
  ReleaseServerBuffer(llm::ValueToPtr(buffer_req.local_buffer_addr));
  BufferResp buffer_resp{};
  buffer_resp.transfer_type = buffer_req.transfer_type;
  buffer_resp.req_id = buffer_req.req_id;
  buffer_resp.buffer_addr = buffer_req.buffer_addr;
  buffer_resp.src_addrs = std::move(buffer_req.src_addrs);
  buffer_resp.buffer_lens = std::move(buffer_req.buffer_lens);
  buffer_resp.total_buffer_len = buffer_req.total_buffer_len;
  buffer_resp.timeout = buffer_req.timeout;
  auto func = [&buffer_resp, &buffer_req, &start](const hixl::CtrlMsgPluginPtr &connection) {
    uint64_t time_cost =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    ADXL_CHK_BOOL_RET_STATUS(time_cost < buffer_req.timeout, TIMEOUT, "Transfer timeout.");
    const uint64_t send_timeout = std::min<uint64_t>(buffer_req.timeout - time_cost, kMaxSendRespTimeoutUs);
    return ControlMsgHandler::SendMsg(connection, ControlMsgType::kBufferResp, buffer_resp, send_timeout);
  };
  ADXL_CHK_STATUS_RET(channel->SendControlMsg(func), "Send resp msg failed.");
  return SUCCESS;
}

void BufferTransferService::ProcessBufferResp() {
  aclrtSetCurrentContext(aclrt_context_);
  while (!stop_signal_.load()) {
    std::pair<ChannelPtr, BufferResp> resp;
    {
      std::unique_lock<std::mutex> lock(buffer_resp_mutex_);
      buffer_resp_cv_.wait(lock, [this] { return !buffer_resp_queue_.empty() || stop_signal_.load(); });
      if (stop_signal_.load()) {
        break;
      }
      resp = std::move(buffer_resp_queue_.front());
      buffer_resp_queue_.pop();
    }
    if (resp.first == nullptr || resp.first->IsFinalized()) {
      LLMLOGD("Skip buffer resp, channel is finalized, req_id:%lu.", resp.second.req_id);
      continue;
    }
    HandleBufferResp(resp.first, resp.second);
  }
}

Status BufferTransferService::ResolveReadCopyTotalLen(const BufferResp &buffer_resp, uint64_t &max_total_len) const {
  uint64_t lens_sum = 0U;
  ADXL_CHK_STATUS_RET(SumBufferLens(buffer_resp.buffer_lens, lens_sum), "Failed to sum buffer_lens.");
  if (buffer_resp.total_buffer_len == 0U) {
    max_total_len = lens_sum;
    return SUCCESS;
  }
  ADXL_CHK_BOOL_RET_STATUS(buffer_resp.total_buffer_len == lens_sum, PARAM_INVALID,
                           "total_buffer_len:%lu != sum(buffer_lens):%lu.", buffer_resp.total_buffer_len, lens_sum);
  max_total_len = buffer_resp.total_buffer_len;
  return SUCCESS;
}

Status BufferTransferService::ProcessBufferReadCopyResp(const ChannelPtr &channel, BufferResp &buffer_resp) {
  auto start = std::chrono::steady_clock::now();
  ADXL_CHK_BOOL_RET_STATUS(buffer_resp.src_addrs.size() == buffer_resp.buffer_lens.size(), FAILED, "Addr not valid.");
  uint64_t max_total_len = 0U;
  ADXL_CHK_STATUS_RET(ResolveReadCopyTotalLen(buffer_resp, max_total_len), "Failed to resolve read copy total length.");
  ADXL_CHK_BOOL_RET_STATUS(max_total_len <= buffer_size_, PARAM_INVALID,
                           "max_total_len:%lu exceeds local buffer_size_:%lu.", max_total_len, buffer_size_);
  std::vector<uintptr_t> buffer_addrs;
  ADXL_CHK_STATUS_RET(BuildBufferSliceAddrs(buffer_resp.buffer_addr, buffer_resp.buffer_lens,
                                            buffer_resp.src_addrs.size(), max_total_len, buffer_addrs),
                      "Failed to build buffer addrs.");
  auto type = buffer_resp.transfer_type;
  auto kind = (type == TransferType::kReadRH2D || type == TransferType::kReadRD2D) ? ACL_MEMCPY_DEVICE_TO_DEVICE
                                                                                   : ACL_MEMCPY_DEVICE_TO_HOST;
  ADXL_CHK_STATUS_RET(ProcessCopy(channel, buffer_addrs, buffer_resp.src_addrs, buffer_resp.buffer_lens,
                                  std::make_pair(kind, buffer_resp.timeout)),
                      "Copy failed.");
  uint64_t time_cost =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  StatisticManager::GetInstance().UpdateClientCopyCost(channel->GetStatisticChannelId(), time_cost);
  return SUCCESS;
}

void BufferTransferService::CleanupTransferReq(uint64_t req_id) {
  std::unique_lock<std::mutex> lock(req_id_mutex_);
  req_id_cv_.wait(lock, [this, req_id]() {
    const auto it = req_id_buffers_.find(req_id);
    if (it == req_id_buffers_.end()) {
      return true;
    }
    for (void *buf : it->second) {
      const auto ctx_it = req_buffer_contexts_.find({req_id, buf});
      if (ctx_it != req_buffer_contexts_.end() && ctx_it->second.copy_in_progress) {
        return false;
      }
    }
    return true;
  });
  for (auto &buffer_addr : req_id_buffers_[req_id]) {
    req_buffer_contexts_.erase({req_id, buffer_addr});
    ReleaseBuffer(buffer_addr);
  }
  req_id_buffers_.erase(req_id);
}

Status BufferTransferService::ValidateAndPrepareRespLocked(const ChannelPtr &channel, BufferResp &buffer_resp,
                                                           void *&ptr, bool &is_read_with_src) {
  ptr = nullptr;
  is_read_with_src = false;
  auto req_it = req_id_buffers_.find(buffer_resp.req_id);
  if (req_it == req_id_buffers_.end()) {
    LLMLOGI("Recv resp with unknown req id:%lu.", buffer_resp.req_id);
    return SUCCESS;
  }

  ptr = llm::ValueToPtr(buffer_resp.buffer_addr);
  const auto &buf_set = req_it->second;
  ADXL_CHK_BOOL_RET_STATUS(buf_set.find(ptr) != buf_set.end(), PARAM_INVALID,
                           "buffer_addr:0x%lx not found in tracked buffers for req_id:%lu.",
                           static_cast<unsigned long>(buffer_resp.buffer_addr), buffer_resp.req_id);
  ADXL_CHK_BOOL_RET_STATUS(IsOwnedActiveBuffer(ptr, 0U), PARAM_INVALID,
                           "buffer_addr:0x%lx is not an active client relay HBM buffer for req_id:%lu.",
                           static_cast<unsigned long>(buffer_resp.buffer_addr), buffer_resp.req_id);

  // Require an exact recorded context before accepting a response: a forged response arriving between
  // TrackReqBuffer and RecordBufferContext must not bypass ownership/type validation or release an in-use buffer.
  const auto ctx_it = req_buffer_contexts_.find({buffer_resp.req_id, ptr});
  ADXL_CHK_BOOL_RET_STATUS(ctx_it != req_buffer_contexts_.end(), PARAM_INVALID,
                           "Reject BufferResp without recorded context for req_id:%lu, buffer_addr:0x%lx.",
                           buffer_resp.req_id, static_cast<unsigned long>(buffer_resp.buffer_addr));
  auto &ctx = ctx_it->second;
  // Deliberately keep ptr in req_id_buffers_/req_buffer_contexts_ on mismatch: releasing early on a
  // spoofed response would cause UAF while the real peer is still RDMA-writing and make
  // CheckReqFinishStatus report a false SUCCESS. Transfer()'s req_id_guard reclaims on timeout/exit.
  ADXL_CHK_BOOL_RET_STATUS(ctx.channel == channel, PARAM_INVALID,
                           "Reject BufferResp from mismatched channel for req_id:%lu, expected:%s, actual:%s.",
                           buffer_resp.req_id, ctx.channel != nullptr ? ctx.channel->GetChannelId().c_str() : "null",
                           channel != nullptr ? channel->GetChannelId().c_str() : "null");
  ADXL_CHK_BOOL_RET_STATUS(ctx.transfer_type == buffer_resp.transfer_type, PARAM_INVALID,
                           "Reject BufferResp with mismatched transfer_type for req_id:%lu, expected:%d, actual:%d.",
                           buffer_resp.req_id, static_cast<int32_t>(ctx.transfer_type),
                           static_cast<int32_t>(buffer_resp.transfer_type));
  if (IsReadTransferType(ctx.transfer_type)) {
    buffer_resp.src_addrs = ctx.src_addrs;
    buffer_resp.buffer_lens = ctx.buffer_lens;
    buffer_resp.total_buffer_len = ctx.total_buffer_len;
  }

  is_read_with_src = IsReadTransferType(buffer_resp.transfer_type) && !buffer_resp.src_addrs.empty();
  if (is_read_with_src) {
    ctx.copy_in_progress = true;
    return SUCCESS;
  }
  CompleteRespAfterCopyLocked(buffer_resp.req_id, ptr, SUCCESS);
  return SUCCESS;
}

void BufferTransferService::CompleteRespAfterCopyLocked(uint64_t req_id, void *ptr, Status copy_ret) {
  const auto ctx_it = req_buffer_contexts_.find({req_id, ptr});
  if (copy_ret != SUCCESS) {
    if (ctx_it != req_buffer_contexts_.end()) {
      ctx_it->second.copy_in_progress = false;
    }
    req_id_cv_.notify_all();
    return;
  }
  if (ctx_it != req_buffer_contexts_.end()) {
    req_buffer_contexts_.erase(ctx_it);
  }
  ReleaseBuffer(ptr);
  const auto req_it = req_id_buffers_.find(req_id);
  if (req_it != req_id_buffers_.end()) {
    req_it->second.erase(ptr);
  }
  req_id_cv_.notify_all();
  LLMLOGI("Recv resp, req id:%lu.", req_id);
}

Status BufferTransferService::HandleBufferResp(const ChannelPtr &channel, BufferResp &buffer_resp) {
  void *ptr = nullptr;
  bool is_read_with_src = false;
  {
    std::lock_guard<std::mutex> req_id_lock(req_id_mutex_);
    ADXL_CHK_STATUS_RET(ValidateAndPrepareRespLocked(channel, buffer_resp, ptr, is_read_with_src),
                        "Failed to validate buffer resp.");
  }
  if (!is_read_with_src) {
    return SUCCESS;
  }
  // Execute cross-device copy outside req_id_mutex_ so ChannelManager's recv/cleanup path is never blocked
  // on stream synchronization; copy_in_progress keeps ptr and user src_addrs pinned until completion.
  Status copy_ret = FAILED;
  LLM_MAKE_GUARD(complete_guard, ([this, req_id = buffer_resp.req_id, ptr, &copy_ret]() {
                   std::lock_guard<std::mutex> req_id_lock(req_id_mutex_);
                   CompleteRespAfterCopyLocked(req_id, ptr, copy_ret);
                 }));
  copy_ret = ProcessBufferReadCopyResp(channel, buffer_resp);
  ADXL_CHK_STATUS_RET(copy_ret, "Failed to process read buffer resp.");
  return SUCCESS;
}

void BufferTransferService::ReleasePendingChannelReqLocked(const CommChannel *channel_key) {
  if (channel_key == nullptr) {
    return;
  }
  const auto it = channel_pending_reqs_.find(channel_key);
  if (it == channel_pending_reqs_.end()) {
    return;
  }
  if (it->second <= 1U) {
    channel_pending_reqs_.erase(it);
  } else {
    --(it->second);
  }
}

Status BufferTransferService::PushBufferReq(const ChannelPtr &channel, BufferReq &buffer_req) {
  ADXL_CHK_BOOL_RET_STATUS(buffer_req.timeout > kTimeoutLoss, TIMEOUT, "Time is not enough to push req.");
  ADXL_CHK_BOOL_RET_STATUS(buffer_req.timeout <= kMaxBufferTimeoutUs, PARAM_INVALID,
                           "BufferReq timeout:%lu us exceeds max:%lu us.", buffer_req.timeout, kMaxBufferTimeoutUs);
  {
    std::lock_guard<std::mutex> lock(buffer_req_mutex_);
    ADXL_CHK_BOOL_RET_STATUS(!stop_signal_.load(), FAILED, "BufferTransferService is stopping.");
    ADXL_CHK_BOOL_RET_STATUS(buffer_req_queue_.size() < kMaxPendingBufferReqsGlobal, RESOURCE_EXHAUSTED,
                             "BufferReq global queue is full, size:%zu, max:%zu.", buffer_req_queue_.size(),
                             kMaxPendingBufferReqsGlobal);
    const CommChannel *channel_key = channel.get();
    if (channel_key != nullptr) {
      const auto it = channel_pending_reqs_.find(channel_key);
      const size_t current_count = (it == channel_pending_reqs_.end()) ? 0U : it->second;
      ADXL_CHK_BOOL_RET_STATUS(current_count < kMaxPendingBufferReqsPerChannel, RESOURCE_EXHAUSTED,
                               "BufferReq per-channel queue is full for channel:%s, size:%zu, max:%zu.",
                               channel->GetChannelId().c_str(), current_count, kMaxPendingBufferReqsPerChannel);
    }
    buffer_req.recv_start_time = std::chrono::steady_clock::now();
    buffer_req.timeout = buffer_req.timeout - kTimeoutLoss;
    buffer_req_queue_.emplace(channel, buffer_req);
    if (channel_key != nullptr) {
      channel_pending_reqs_[channel_key] += 1U;
    }
  }
  buffer_req_cv_.notify_one();
  return SUCCESS;
}

Status BufferTransferService::PushSecondStepReq(const ChannelPtr &channel, BufferReq &buffer_req) {
  ADXL_CHK_BOOL_RET_STATUS(buffer_req.timeout > kTimeoutLoss, TIMEOUT, "Time is not enough to push req.");
  {
    std::lock_guard<std::mutex> lock(buffer_second_step_mutex_);
    buffer_req.recv_start_time = std::chrono::steady_clock::now();
    buffer_req.timeout = buffer_req.timeout - kTimeoutLoss;
    buffer_second_step_queue_.emplace(channel, buffer_req);
  }
  buffer_second_step_cv_.notify_one();
  return SUCCESS;
}

void BufferTransferService::PushCtrlMsg(const ChannelPtr &channel, BufferReq &buffer_req) {
  {
    std::lock_guard<std::mutex> lock(buffer_ctrl_msg_mutex_);
    buffer_ctrl_msg_queue_.emplace(channel, buffer_req);
  }
  ctrl_msg_cv_.notify_one();
}

Status BufferTransferService::ValidateAndMarkRespQueued(const ChannelPtr &channel, const BufferResp &buffer_resp) {
  std::lock_guard<std::mutex> req_id_lock(req_id_mutex_);
  const auto req_it = req_id_buffers_.find(buffer_resp.req_id);
  ADXL_CHK_BOOL_RET_STATUS(req_it != req_id_buffers_.end(), PARAM_INVALID, "Reject BufferResp for unknown req_id:%lu.",
                           buffer_resp.req_id);
  void *ptr = llm::ValueToPtr(buffer_resp.buffer_addr);
  ADXL_CHK_BOOL_RET_STATUS(req_it->second.find(ptr) != req_it->second.end(), PARAM_INVALID,
                           "Reject BufferResp with untracked buffer_addr:0x%lx for req_id:%lu.",
                           static_cast<unsigned long>(buffer_resp.buffer_addr), buffer_resp.req_id);
  ADXL_CHK_BOOL_RET_STATUS(IsOwnedActiveBuffer(ptr, 0U), PARAM_INVALID,
                           "Reject BufferResp with unowned/idle client relay buffer addr:0x%lx for req_id:%lu.",
                           static_cast<unsigned long>(buffer_resp.buffer_addr), buffer_resp.req_id);
  const auto ctx_it = req_buffer_contexts_.find({buffer_resp.req_id, ptr});
  ADXL_CHK_BOOL_RET_STATUS(ctx_it != req_buffer_contexts_.end(), PARAM_INVALID,
                           "Reject BufferResp without recorded context for req_id:%lu, buffer_addr:0x%lx.",
                           buffer_resp.req_id, static_cast<unsigned long>(buffer_resp.buffer_addr));
  auto &ctx = ctx_it->second;
  ADXL_CHK_BOOL_RET_STATUS(ctx.channel == channel, PARAM_INVALID,
                           "Reject BufferResp with mismatched channel for req_id:%lu, expected:%s, actual:%s.",
                           buffer_resp.req_id, ctx.channel != nullptr ? ctx.channel->GetChannelId().c_str() : "null",
                           channel != nullptr ? channel->GetChannelId().c_str() : "null");
  ADXL_CHK_BOOL_RET_STATUS(ctx.transfer_type == buffer_resp.transfer_type, PARAM_INVALID,
                           "Reject BufferResp with mismatched transfer_type for req_id:%lu, expected:%d, actual:%d.",
                           buffer_resp.req_id, static_cast<int32_t>(ctx.transfer_type),
                           static_cast<int32_t>(buffer_resp.transfer_type));
  ADXL_CHK_BOOL_RET_STATUS(!ctx.resp_queued, PARAM_INVALID,
                           "Reject duplicate BufferResp for req_id:%lu, buffer_addr:0x%lx.", buffer_resp.req_id,
                           static_cast<unsigned long>(buffer_resp.buffer_addr));
  ctx.resp_queued = true;
  return SUCCESS;
}

void BufferTransferService::ClearRespQueued(uint64_t req_id, void *buffer_ptr) {
  std::lock_guard<std::mutex> req_id_lock(req_id_mutex_);
  const auto ctx_it = req_buffer_contexts_.find({req_id, buffer_ptr});
  if (ctx_it != req_buffer_contexts_.end()) {
    ctx_it->second.resp_queued = false;
  }
}

Status BufferTransferService::PushBufferResp(const ChannelPtr &channel, BufferResp &buffer_resp) {
  ADXL_CHK_BOOL_RET_STATUS(buffer_resp.timeout > kTimeoutLoss, TIMEOUT, "Time is not enough to push req.");
  ADXL_CHK_BOOL_RET_STATUS(buffer_resp.timeout <= kMaxBufferTimeoutUs, PARAM_INVALID,
                           "BufferResp timeout:%lu us exceeds max:%lu us.", buffer_resp.timeout, kMaxBufferTimeoutUs);
  // Validate against active tracked client relay buffers before enqueuing: forged/duplicate responses are rejected
  // at the gate, while legitimate responses are naturally bounded by local relay buffers and never silently dropped.
  ADXL_CHK_STATUS_RET(ValidateAndMarkRespQueued(channel, buffer_resp), "Reject invalid BufferResp before enqueue.");
  bool stopping = false;
  {
    std::lock_guard<std::mutex> lock(buffer_resp_mutex_);
    if (stop_signal_.load()) {
      stopping = true;
    } else {
      buffer_resp.timeout = buffer_resp.timeout - kTimeoutLoss;
      buffer_resp_queue_.emplace(channel, buffer_resp);
    }
  }
  if (stopping) {
    ClearRespQueued(buffer_resp.req_id, llm::ValueToPtr(buffer_resp.buffer_addr));
    LLMLOGW("BufferTransferService is stopping, dropping BufferResp for req_id:%lu.", buffer_resp.req_id);
    return FAILED;
  }
  buffer_resp_cv_.notify_one();
  return SUCCESS;
}

bool BufferTransferService::IsOwnedActiveBuffer(void *buffer_addr, size_t pool_index) const {
  if (buffer_addr == nullptr || pool_index >= buff_addr_idles_.size()) {
    return false;
  }
  auto &mutex = (pool_index == 0U) ? buff_idle_mutex_ : server_buff_idle_mutex_;
  std::lock_guard<std::mutex> lock(mutex);
  const auto &pool = buff_addr_idles_[pool_index];
  const auto it = pool.find(buffer_addr);
  return it != pool.end() && !it->second;
}

bool BufferTransferService::OverlapsLocalRelayPool(uintptr_t start, size_t len, uintptr_t &conflict_start,
                                                   uintptr_t &conflict_end) const {
  conflict_start = 0U;
  conflict_end = 0U;
  if (len == 0U || buffer_size_ == 0U) {
    return false;
  }
  uintptr_t end = 0U;
  if (ge::AddOverflow(start, len, end)) {
    conflict_start = start;
    conflict_end = std::numeric_limits<uintptr_t>::max();
    return true;
  }
  for (size_t pool_index = 0U; pool_index < buff_addr_idles_.size(); ++pool_index) {
    auto &mutex = (pool_index == 0U) ? buff_idle_mutex_ : server_buff_idle_mutex_;
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto &entry : buff_addr_idles_[pool_index]) {
      const uintptr_t pool_start = llm::PtrToValue(entry.first);
      uintptr_t pool_end = 0U;
      if (ge::AddOverflow(pool_start, buffer_size_, pool_end)) {
        pool_end = std::numeric_limits<uintptr_t>::max();
      }
      if (start < pool_end && pool_start < end) {
        conflict_start = pool_start;
        conflict_end = pool_end;
        return true;
      }
    }
  }
  return false;
}

Status BufferTransferService::TryGetBuffer(void *&buffer_addr, uint64_t timeout, size_t pool_index) {
  ADXL_CHK_BOOL_RET_STATUS(pool_index < buff_addr_idles_.size(), FAILED,
                           "Buffer pool index:%zu out of range, size:%zu.", pool_index, buff_addr_idles_.size());
  const auto start = std::chrono::steady_clock::now();
  auto &mutex = (pool_index == 0U) ? buff_idle_mutex_ : server_buff_idle_mutex_;
  auto &cv = (pool_index == 0U) ? buff_idle_cv_ : server_buff_idle_cv_;
  std::unique_lock<std::mutex> lock(mutex);
  while (!stop_signal_.load()) {
    for (auto &dev_buffer : buff_addr_idles_[pool_index]) {
      if (dev_buffer.second) {
        dev_buffer.second = false;
        buffer_addr = dev_buffer.first;
        return SUCCESS;
      }
    }
    const uint64_t time_cost =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Get buffer addr timeout.");
    const uint64_t wait_us = std::min<uint64_t>(timeout - time_cost, 10000U);
    cv.wait_for(lock, std::chrono::microseconds(wait_us));
  }
  return FAILED;
}

void BufferTransferService::ReleaseBuffer(void *buffer_addr, size_t pool_index) {
  if (buffer_addr == nullptr || pool_index >= buff_addr_idles_.size()) {
    return;
  }
  auto &mutex = (pool_index == 0U) ? buff_idle_mutex_ : server_buff_idle_mutex_;
  auto &cv = (pool_index == 0U) ? buff_idle_cv_ : server_buff_idle_cv_;
  {
    std::lock_guard<std::mutex> buff_idle_lock(mutex);
    auto &buff_addr_idle = buff_addr_idles_[pool_index];
    if (buff_addr_idle.find(buffer_addr) != buff_addr_idle.end()) {
      buff_addr_idle[buffer_addr] = true;
    }
  }
  cv.notify_one();
}

Status BufferTransferService::TryGetServerBuffer(void *&buffer_addr, uint64_t timeout) {
  return TryGetBuffer(buffer_addr, timeout, kServerPoolIndex);
}

void BufferTransferService::ReleaseServerBuffer(void *buffer_addr) {
  return ReleaseBuffer(buffer_addr, kServerPoolIndex);
}

Status BufferTransferService::SendBufferReq(const ChannelPtr &channel, BufferReq &buffer_req, uint64_t timeout,
                                            std::chrono::steady_clock::time_point start) {
  uint64_t time_cost =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  LLMLOGI("Time cost:%lu us.", time_cost);
  ADXL_CHK_BOOL_RET_STATUS(time_cost < timeout, TIMEOUT, "Transfer timeout.");
  buffer_req.timeout = timeout - time_cost;
  auto func = [&buffer_req](const hixl::CtrlMsgPluginPtr &connection) {
    return ControlMsgHandler::SendMsg(connection, ControlMsgType::kBufferReq, buffer_req, buffer_req.timeout);
  };
  ADXL_CHK_STATUS_RET(channel->SendControlMsg(func), "Send req msg failed.");
  LLMLOGI("End send buffer req control msg, req id:%lu.", buffer_req.req_id);
  return SUCCESS;
}

bool BufferTransferService::CheckTimeout(const BufferReq &req) {
  uint64_t time_cost =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - req.recv_start_time)
          .count();
  return time_cost >= req.timeout;
}
}  // namespace adxl
