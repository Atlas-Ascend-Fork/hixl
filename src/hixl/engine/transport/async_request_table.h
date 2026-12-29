/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_ASYNC_REQUEST_TABLE_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_ASYNC_REQUEST_TABLE_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <new>
#include <shared_mutex>
#include <unordered_map>
#include <utility>

#include "common/hixl_log.h"
#include "hixl/hixl_types.h"

namespace hixl {

// Thread-safe in-flight async request table keyed by globally unique opaque TransferReq tokens
// (allocated via TransferRequestManager::AllocateId to prevent ABA reuse when backend handles are recycled)
// with lock-free RAII per-request poll leases.
// Callers must hold an outer lifecycle lock in shared mode during Insert/BeginPoll and in exclusive mode
// during Clear() so a live PollLease never outlives the table entries.
template <typename T>
class AsyncRequestTable {
 private:
  struct Entry {
    T value{};
    std::atomic<bool> polling{false};

    Entry() = default;
    template <typename... Args>
    explicit Entry(Args &&...args) : value(std::forward<Args>(args)...) {}
  };

 public:
  enum class PollState : uint8_t { kAcquired = 0U, kAlreadyPolling, kEmpty, kNotFound };

  class PollLease {
   public:
    PollLease(const PollLease &) = delete;
    PollLease &operator=(const PollLease &) = delete;
    PollLease(PollLease &&) = delete;
    PollLease &operator=(PollLease &&) = delete;

    ~PollLease() {
      if (table_ == nullptr) {
        return;
      }
      if (!terminal_) {
        entry_->polling.store(false, std::memory_order_release);
        return;
      }
      std::unique_lock<std::shared_mutex> lock(table_->mutex_);
      table_->entries_.erase(req_);
    }

    PollState State() const {
      return state_;
    }
    T &Value() const {
      return entry_->value;
    }
    void MarkTerminal() {
      terminal_ = true;
    }

   private:
    friend class AsyncRequestTable<T>;
    explicit PollLease(PollState state) : state_(state) {}
    PollLease(AsyncRequestTable<T> *table, TransferReq req, Entry *entry)
        : table_(table), req_(req), entry_(entry), state_(PollState::kAcquired) {}

    AsyncRequestTable<T> *table_{nullptr};
    TransferReq req_{nullptr};
    Entry *entry_{nullptr};
    PollState state_{PollState::kNotFound};
    bool terminal_{false};
  };

  Status Insert(TransferReq req, T value) {
    if (req == nullptr) {
      HIXL_LOGE(PARAM_INVALID, "AsyncRequestTable Insert rejected null TransferReq id");
      return PARAM_INVALID;
    }
    std::unique_lock<std::shared_mutex> lock(mutex_);
    try {
      const bool inserted = entries_.try_emplace(req, std::move(value)).second;
      if (!inserted) {
        HIXL_LOGE(FAILED, "AsyncRequestTable Insert rejected duplicate TransferReq id, req:%p", req);
        return FAILED;
      }
    } catch (const std::bad_alloc &) {
      // Post-submit bookkeeping OOM must return FAILED (not RESOURCE_EXHAUSTED) so upper layers tear down the
      // link and reclaim already-submitted handles instead of leaving them orphaned via IsCallerTransferResult.
      HIXL_LOGE(FAILED, "AsyncRequestTable Insert failed to allocate entry, req:%p", req);
      return FAILED;
    }
    return SUCCESS;
  }

  PollLease BeginPoll(TransferReq req) {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (entries_.empty()) {
      return PollLease(PollState::kEmpty);
    }
    auto it = entries_.find(req);
    if (it == entries_.end()) {
      return PollLease(PollState::kNotFound);
    }
    if (it->second.polling.exchange(true, std::memory_order_acquire)) {
      return PollLease(PollState::kAlreadyPolling);
    }
    return PollLease(this, req, &it->second);
  }

  void Clear() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    entries_.clear();
  }

  size_t Size() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return entries_.size();
  }

 private:
  mutable std::shared_mutex mutex_;
  std::unordered_map<TransferReq, Entry> entries_;
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_ASYNC_REQUEST_TABLE_H_
