/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_SESSION_TRANSFER_REQUEST_MANAGER_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_SESSION_TRANSFER_REQUEST_MANAGER_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <shared_mutex>
#include <unordered_map>
#include <utility>
#include "common/hixl_inner_types.h"

namespace hixl {
// Per-client table mapping public TransferReq IDs to backend transport requests.
// Concurrency contract: callers must hold HixlClient::mutex_ in shared mode across Reserve..~Reservation and
// TryBeginPoll..~PollLease, and in exclusive mode for Clear(), so stable unordered_map node pointers never
// outlive their entries.
class TransferRequestManager {
 public:
  using ProfStartPtr = std::shared_ptr<hixl::ProfStart>;

 private:
  struct RequestEntry {
    TransferReq backend_req{nullptr};
    ProfStartPtr prof_start;
    // Reserve() inserts with ready = false until Publish() attaches backend_req.
    std::atomic<bool> ready{false};
    std::atomic<bool> polling{false};

    RequestEntry() = default;
    explicit RequestEntry(ProfStartPtr prof) : prof_start(std::move(prof)) {}
  };

 public:
  class Reservation {
   public:
    Reservation(const Reservation &) = delete;
    Reservation &operator=(const Reservation &) = delete;
    Reservation(Reservation &&) = delete;
    Reservation &operator=(Reservation &&) = delete;
    ~Reservation();

    bool Valid() const {
      return entry_ != nullptr;
    }
    void Publish(TransferReq backend_req);

   private:
    friend class TransferRequestManager;
    Reservation() = default;
    Reservation(TransferRequestManager *manager, TransferReq req, RequestEntry *entry)
        : manager_(manager), req_(req), entry_(entry) {}

    TransferRequestManager *manager_{nullptr};
    TransferReq req_{nullptr};
    RequestEntry *entry_{nullptr};
    bool published_{false};
  };

  class PollLease {
   public:
    PollLease(const PollLease &) = delete;
    PollLease &operator=(const PollLease &) = delete;
    PollLease(PollLease &&) = delete;
    PollLease &operator=(PollLease &&) = delete;
    ~PollLease();

    bool Found() const {
      return found_;
    }
    bool AlreadyPolling() const {
      return already_polling_;
    }
    TransferReq BackendReq() const {
      return (entry_ != nullptr) ? entry_->backend_req : nullptr;
    }
    const ProfStartPtr &ProfStart() const {
      static const ProfStartPtr kEmpty;
      return (entry_ != nullptr) ? entry_->prof_start : kEmpty;
    }
    void MarkRemove() {
      remove_ = true;
    }

   private:
    friend class TransferRequestManager;
    PollLease(bool found, bool already_polling) : found_(found), already_polling_(already_polling) {}
    PollLease(TransferRequestManager *manager, TransferReq req, RequestEntry *entry)
        : manager_(manager), req_(req), entry_(entry), found_(true) {}

    TransferRequestManager *manager_{nullptr};
    TransferReq req_{nullptr};
    RequestEntry *entry_{nullptr};
    bool found_{false};
    bool already_polling_{false};
    bool remove_{false};
  };

  // Allocates a globally unique, non-null opaque TransferReq token.
  // The returned token must never be dereferenced; returns RESOURCE_EXHAUSTED if exhausted.
  static Status AllocateId(TransferReq &req);
  // Reserves an ID and slot before backend submission so allocation/ID exhaustion fails without leaking work.
  // Unpublished reservations automatically remove their slot on destruction.
  Reservation Reserve(TransferReq &req, ProfStartPtr prof_start = nullptr);
  // Claims exclusive polling ownership for req. Released lock-free on destruction unless MarkRemove() is called.
  PollLease TryBeginPoll(TransferReq req);
  void Remove(TransferReq req);
  bool Empty() const;
  void Clear();

 private:
  // Shared by all clients; never reset on removal, Finalize or client reconstruction.
  static std::atomic<uintptr_t> next_id_;
  mutable std::shared_mutex mutex_;
  std::unordered_map<TransferReq, RequestEntry> requests_;
};
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_SESSION_TRANSFER_REQUEST_MANAGER_H_
