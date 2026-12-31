/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/session/transfer_request_manager.h"
#include <limits>
#include <mutex>
#include <new>
#include <shared_mutex>
#include <utility>
#include "common/hixl_checker.h"

namespace hixl {
std::atomic<uintptr_t> TransferRequestManager::next_id_{1U};

TransferRequestManager::Reservation::~Reservation() {
  if (manager_ != nullptr && !published_) {
    manager_->Remove(req_);
  }
}

void TransferRequestManager::Reservation::Publish(TransferReq backend_req) {
  if (entry_ == nullptr || published_) {
    return;
  }
  entry_->backend_req = backend_req;
  entry_->ready.store(true, std::memory_order_release);
  published_ = true;
}

TransferRequestManager::PollLease::~PollLease() {
  if (manager_ == nullptr || entry_ == nullptr) {
    return;
  }
  if (!remove_) {
    entry_->polling.store(false, std::memory_order_release);
    return;
  }
  std::unique_lock<std::shared_mutex> lock(manager_->mutex_);
  manager_->requests_.erase(req_);
}

Status TransferRequestManager::AllocateId(TransferReq &req) {
  auto id = next_id_.load(std::memory_order_relaxed);
  // Reserve the maximum value as a permanent exhaustion marker to prevent wraparound.
  while (id != std::numeric_limits<uintptr_t>::max()) {
    if (next_id_.compare_exchange_weak(id, id + 1U, std::memory_order_relaxed)) {
      // TransferReq is an opaque token. This value must never be dereferenced.
      req = reinterpret_cast<TransferReq>(id);
      return SUCCESS;
    }
  }
  HIXL_LOGE(RESOURCE_EXHAUSTED, "Transfer request ID space is exhausted, max_id:0x%zx",
            static_cast<size_t>(std::numeric_limits<uintptr_t>::max()));
  return RESOURCE_EXHAUSTED;
}

TransferRequestManager::Reservation TransferRequestManager::Reserve(TransferReq &req, ProfStartPtr prof_start) {
  req = nullptr;
  TransferReq id = nullptr;
  if (AllocateId(id) != SUCCESS) {
    return Reservation();
  }
  std::unique_lock<std::shared_mutex> lock(mutex_);
  try {
    auto [it, inserted] = requests_.try_emplace(id, std::move(prof_start));
    (void)inserted;
    req = id;
    return Reservation(this, id, &it->second);
  } catch (const std::bad_alloc &) {
    HIXL_LOGE(RESOURCE_EXHAUSTED, "Failed to allocate transfer request record, out of memory");
    return Reservation();
  }
}

TransferRequestManager::PollLease TransferRequestManager::TryBeginPoll(TransferReq req) {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  auto it = requests_.find(req);
  if (it == requests_.end() || !it->second.ready.load(std::memory_order_acquire)) {
    return PollLease(false, false);
  }
  if (it->second.polling.exchange(true, std::memory_order_acquire)) {
    return PollLease(true, true);
  }
  return PollLease(this, req, &it->second);
}

void TransferRequestManager::Remove(TransferReq req) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  requests_.erase(req);
}

bool TransferRequestManager::Empty() const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return requests_.empty();
}

void TransferRequestManager::Clear() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  requests_.clear();
}
}  // namespace hixl
