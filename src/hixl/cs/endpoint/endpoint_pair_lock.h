/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_CS_ENDPOINT_ENDPOINT_PAIR_LOCK_H_
#define CANN_HIXL_SRC_HIXL_CS_ENDPOINT_ENDPOINT_PAIR_LOCK_H_

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>

#include "hcomm/hcomm_res_defs.h"
#include "hixl/hixl_types.h"

namespace hixl {

struct EndpointPairSlot;
struct EndpointPairTable;

// Options passed to EndpointPairLockManager::Acquire.
// should_abort, when provided, must be lock-free (invoked while holding slot->mutex).
struct PairAcquireOptions {
  bool high_prio{false};
  uint32_t timeout_ms{0U};
  std::function<bool()> should_abort{};
};

// Thread-affine RAII guard holding exclusive connect/teardown ownership for one directed endpoint pair (local ->
// remote). Must be released on the acquiring thread.
class EndpointPairLease {
 public:
  EndpointPairLease() noexcept;
  explicit EndpointPairLease(std::shared_ptr<EndpointPairSlot> slot) noexcept;
  ~EndpointPairLease() noexcept;
  EndpointPairLease(const EndpointPairLease &) = delete;
  EndpointPairLease &operator=(const EndpointPairLease &) = delete;
  EndpointPairLease(EndpointPairLease &&other) noexcept;
  EndpointPairLease &operator=(EndpointPairLease &&other) noexcept;

  void Release() noexcept;
  void ReleaseAndWaitBackoff(uint32_t backoff_ms, std::chrono::steady_clock::time_point deadline);

 private:
  std::shared_ptr<EndpointPairSlot> slot_;
};

// Serializes UB HCOMM bidirectional connects and teardowns per directed endpoint pair (A->B vs B->A).
// Acquire()/TryAcquire() are non-re-entrant; AcquireForTeardown() is same-thread re-entrant and waits unboundedly.
class EndpointPairLockManager {
 public:
  static EndpointPairLockManager &Instance();
  EndpointPairLockManager(const EndpointPairLockManager &) = delete;
  EndpointPairLockManager &operator=(const EndpointPairLockManager &) = delete;
  EndpointPairLockManager(EndpointPairLockManager &&) = delete;
  EndpointPairLockManager &operator=(EndpointPairLockManager &&) = delete;

  static bool IsHighPriorityDirection(const EndpointDesc &src, const EndpointDesc &dst);

  Status Acquire(const EndpointDesc &local_ep, const EndpointDesc &remote_ep, const PairAcquireOptions &options,
                 EndpointPairLease &lease) const;
  Status AcquireForTeardown(const EndpointDesc &local_ep, const EndpointDesc &remote_ep,
                            EndpointPairLease &lease) const;
  bool TryAcquire(const EndpointDesc &local_ep, const EndpointDesc &remote_ep, bool high_prio,
                  EndpointPairLease &lease) const;

 private:
  EndpointPairLockManager();
  ~EndpointPairLockManager() noexcept;

  std::shared_ptr<EndpointPairTable> table_;
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_CS_ENDPOINT_ENDPOINT_PAIR_LOCK_H_
