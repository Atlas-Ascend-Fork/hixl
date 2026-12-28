/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "cs/endpoint/endpoint_pair_lock.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

#include <securec.h>

#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"

namespace hixl {

struct CanonicalEndpointKey {
  int32_t protocol{0};
  uint8_t addr_kind{0U};
  std::array<uint8_t, COMM_ADDR_EID_LEN> addr_bytes{};

  bool operator==(const CanonicalEndpointKey &other) const {
    return std::tie(protocol, addr_kind, addr_bytes) == std::tie(other.protocol, other.addr_kind, other.addr_bytes);
  }
  bool operator<(const CanonicalEndpointKey &other) const {
    return std::tie(protocol, addr_kind, addr_bytes) < std::tie(other.protocol, other.addr_kind, other.addr_bytes);
  }
};

using EndpointPairKey = std::pair<CanonicalEndpointKey, CanonicalEndpointKey>;

struct EndpointPairTable : std::enable_shared_from_this<EndpointPairTable> {
  std::shared_ptr<EndpointPairSlot> GetOrCreateSlot(const EndpointPairKey &key);

  std::mutex mutex;
  std::map<EndpointPairKey, std::weak_ptr<EndpointPairSlot>> slots;
};

struct EndpointPairSlot {
  EndpointPairSlot(std::shared_ptr<EndpointPairTable> owner_table, const EndpointPairKey &pair_key)
      : table(std::move(owner_table)), key(pair_key) {}
  ~EndpointPairSlot() noexcept;
  EndpointPairSlot(const EndpointPairSlot &) = delete;
  EndpointPairSlot &operator=(const EndpointPairSlot &) = delete;
  EndpointPairSlot(EndpointPairSlot &&) = delete;
  EndpointPairSlot &operator=(EndpointPairSlot &&) = delete;

  std::shared_ptr<EndpointPairTable> table;
  EndpointPairKey key;
  std::mutex mutex;
  std::condition_variable cv;
  uint32_t lock_depth{0U};
  std::thread::id owner_tid{};
  bool holder_high_prio{false};
  uint32_t waiters{0U};
  uint32_t high_prio_waiters{0U};
  uint64_t high_prio_release_seq{0U};
};

namespace {
constexpr auto kAbortPollSlice = std::chrono::milliseconds(20);
constexpr uint8_t kAddrKindEid = 1U;
constexpr uint8_t kAddrKindIpv4 = 2U;
constexpr uint8_t kAddrKindIpv6 = 3U;
constexpr uint8_t kAddrKindId = 4U;

template <typename T>
void CopyAddrBytes(const T &src, uint8_t kind, CanonicalEndpointKey &key) {
  if (memcpy_s(key.addr_bytes.data(), key.addr_bytes.size(), &src, sizeof(T)) == EOK) {
    key.addr_kind = kind;
  }
}

bool UsesUbEidAddr(const EndpointDesc &ep) {
  return ep.protocol == COMM_PROTOCOL_UBC_CTP || ep.protocol == COMM_PROTOCOL_UBC_TP ||
         ep.protocol == COMM_PROTOCOL_UBG || ep.commAddr.type == COMM_ADDR_TYPE_EID;
}

CanonicalEndpointKey MakeCanonicalKey(const EndpointDesc &ep) {
  CanonicalEndpointKey key{};
  key.protocol = static_cast<int32_t>(ep.protocol);
  if (UsesUbEidAddr(ep)) {
    key.addr_kind = kAddrKindEid;
    std::copy_n(ep.commAddr.eid, COMM_ADDR_EID_LEN, key.addr_bytes.begin());
    return key;
  }
  switch (ep.commAddr.type) {
    case COMM_ADDR_TYPE_IP_V4:
      CopyAddrBytes(ep.commAddr.addr, kAddrKindIpv4, key);
      break;
    case COMM_ADDR_TYPE_IP_V6:
      CopyAddrBytes(ep.commAddr.addr6, kAddrKindIpv6, key);
      break;
    case COMM_ADDR_TYPE_ID:
      CopyAddrBytes(ep.commAddr.id, kAddrKindId, key);
      break;
    default:
      break;
  }
  return key;
}

bool IsAborted(const PairAcquireOptions &opts) {
  return opts.should_abort && opts.should_abort();
}

bool CanAcquireSlotLocked(const EndpointPairSlot &slot, bool high_prio) {
  return (slot.lock_depth == 0U) && (high_prio || (slot.high_prio_waiters == 0U));
}

void LeaveWaiterQueueLocked(EndpointPairSlot &slot, bool high_prio, bool &notify_low_prio) {
  if (slot.waiters > 0U) {
    --slot.waiters;
  }
  if (!high_prio || slot.high_prio_waiters == 0U) {
    return;
  }
  --slot.high_prio_waiters;
  if (slot.high_prio_waiters == 0U && slot.lock_depth == 0U && slot.waiters > 0U) {
    notify_low_prio = true;
  }
}

Status WaitForSlotLocked(std::unique_lock<std::mutex> &lock, EndpointPairSlot &slot, const PairAcquireOptions &opts,
                         std::chrono::steady_clock::time_point deadline) {
  const auto can_acquire = [&slot, high_prio = opts.high_prio]() { return CanAcquireSlotLocked(slot, high_prio); };
  while (!can_acquire()) {
    if (IsAborted(opts)) {
      return FAILED;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      return TIMEOUT;
    }
    const auto wake_at = opts.should_abort ? std::min(deadline, now + kAbortPollSlice) : deadline;
    (void)slot.cv.wait_until(lock, wake_at, can_acquire);
  }
  return IsAborted(opts) ? FAILED : SUCCESS;
}

Status AcquireSlot(EndpointPairSlot &slot, const PairAcquireOptions &opts,
                   std::chrono::steady_clock::time_point deadline, bool &notify_low_prio) {
  std::unique_lock<std::mutex> lock(slot.mutex);
  if (IsAborted(opts)) {
    return FAILED;
  }
  ++slot.waiters;
  if (opts.high_prio) {
    ++slot.high_prio_waiters;
  }
  ScopeGuard guard([&slot, high_prio = opts.high_prio, &notify_low_prio]() {
    LeaveWaiterQueueLocked(slot, high_prio, notify_low_prio);
  });
  const Status ret = WaitForSlotLocked(lock, slot, opts, deadline);
  if (ret == SUCCESS) {
    slot.lock_depth = 1U;
    slot.owner_tid = std::this_thread::get_id();
    slot.holder_high_prio = opts.high_prio;
  }
  return ret;
}

void AcquireSlotForTeardown(EndpointPairSlot &slot) {
  std::unique_lock<std::mutex> lock(slot.mutex);
  const std::thread::id tid = std::this_thread::get_id();
  if (slot.lock_depth > 0U && slot.owner_tid == tid) {
    ++slot.lock_depth;
    return;
  }
  ++slot.waiters;
  ++slot.high_prio_waiters;
  slot.cv.wait(lock, [&slot]() { return slot.lock_depth == 0U; });
  if (slot.waiters > 0U) {
    --slot.waiters;
  }
  if (slot.high_prio_waiters > 0U) {
    --slot.high_prio_waiters;
  }
  slot.lock_depth = 1U;
  slot.owner_tid = tid;
  slot.holder_high_prio = true;
}

bool ReleaseSlotLocked(EndpointPairSlot &slot, bool &notify) {
  if (slot.lock_depth > 1U) {
    --slot.lock_depth;
    notify = false;
    return false;
  }
  slot.lock_depth = 0U;
  slot.owner_tid = std::thread::id{};
  if (slot.holder_high_prio) {
    slot.holder_high_prio = false;
    ++slot.high_prio_release_seq;
    notify = true;
  } else {
    notify = slot.waiters > 0U;
  }
  return true;
}
}  // namespace

std::shared_ptr<EndpointPairSlot> EndpointPairTable::GetOrCreateSlot(const EndpointPairKey &key) {
  std::lock_guard<std::mutex> lock(mutex);
  const auto it = slots.find(key);
  if (it != slots.end()) {
    auto existing = it->second.lock();
    if (existing != nullptr) {
      return existing;
    }
  }
  auto slot = std::make_shared<EndpointPairSlot>(shared_from_this(), key);
  slots[key] = slot;
  return slot;
}

EndpointPairSlot::~EndpointPairSlot() noexcept {
  if (table == nullptr) {
    return;
  }
  try {
    std::lock_guard<std::mutex> lock(table->mutex);
    const auto it = table->slots.find(key);
    if (it != table->slots.end() && it->second.expired()) {
      table->slots.erase(it);
    }
  } catch (const std::exception &e) {
    HIXL_LOGW("[EndpointPairLock] Slot cleanup caught exception: %s", e.what());
  }
}

EndpointPairLease::EndpointPairLease() noexcept = default;
EndpointPairLease::EndpointPairLease(std::shared_ptr<EndpointPairSlot> slot) noexcept : slot_(std::move(slot)) {}
EndpointPairLease::~EndpointPairLease() noexcept {
  Release();
}
EndpointPairLease::EndpointPairLease(EndpointPairLease &&other) noexcept = default;
EndpointPairLease &EndpointPairLease::operator=(EndpointPairLease &&other) noexcept {
  if (this != &other) {
    Release();
    slot_ = std::move(other.slot_);
  }
  return *this;
}

void EndpointPairLease::Release() noexcept {
  if (slot_ == nullptr) {
    return;
  }
  const auto slot = std::move(slot_);
  try {
    bool notify = false;
    {
      std::lock_guard<std::mutex> lock(slot->mutex);
      (void)ReleaseSlotLocked(*slot, notify);
    }
    if (notify) {
      slot->cv.notify_all();
    }
  } catch (const std::exception &e) {
    HIXL_LOGW("[EndpointPairLock] Release caught exception: %s", e.what());
  }
}

void EndpointPairLease::ReleaseAndWaitBackoff(uint32_t backoff_ms, std::chrono::steady_clock::time_point deadline) {
  if (slot_ == nullptr) {
    return;
  }
  const auto slot = std::move(slot_);
  std::unique_lock<std::mutex> lock(slot->mutex);
  const auto wake_at = std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(backoff_ms));
  bool notify = false;
  if (!ReleaseSlotLocked(*slot, notify)) {
    return;
  }
  const uint64_t wait_base_seq = slot->high_prio_release_seq;
  if (notify) {
    slot->cv.notify_all();
  }
  (void)slot->cv.wait_until(lock, wake_at,
                            [&slot, wait_base_seq]() { return slot->high_prio_release_seq != wait_base_seq; });
}

EndpointPairLockManager::EndpointPairLockManager() : table_(std::make_shared<EndpointPairTable>()) {}
EndpointPairLockManager::~EndpointPairLockManager() noexcept = default;

EndpointPairLockManager &EndpointPairLockManager::Instance() {
  static EndpointPairLockManager instance;
  return instance;
}

bool EndpointPairLockManager::IsHighPriorityDirection(const EndpointDesc &src, const EndpointDesc &dst) {
  return MakeCanonicalKey(src) < MakeCanonicalKey(dst);
}

Status EndpointPairLockManager::Acquire(const EndpointDesc &local_ep, const EndpointDesc &remote_ep,
                                        const PairAcquireOptions &options, EndpointPairLease &lease) const {
  lease.Release();
  const CanonicalEndpointKey local_key = MakeCanonicalKey(local_ep);
  const CanonicalEndpointKey remote_key = MakeCanonicalKey(remote_ep);
  if (local_key == remote_key) {
    return IsAborted(options) ? FAILED : SUCCESS;
  }
  auto slot = table_->GetOrCreateSlot(EndpointPairKey{local_key, remote_key});
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(options.timeout_ms);
  bool notify_low_prio = false;
  const Status ret = AcquireSlot(*slot, options, deadline, notify_low_prio);
  if (notify_low_prio) {
    slot->cv.notify_all();
  }
  if (ret != SUCCESS) {
    HIXL_LOGW("[EndpointPairLock] Acquire failed, ret=%u, timeout=%u ms, local=%s, remote=%s",
              static_cast<uint32_t>(ret), options.timeout_ms, FormatCommAddr(local_ep.commAddr).c_str(),
              FormatCommAddr(remote_ep.commAddr).c_str());
    return ret;
  }
  lease = EndpointPairLease(std::move(slot));
  return SUCCESS;
}

Status EndpointPairLockManager::AcquireForTeardown(const EndpointDesc &local_ep, const EndpointDesc &remote_ep,
                                                   EndpointPairLease &lease) const {
  lease.Release();
  const CanonicalEndpointKey local_key = MakeCanonicalKey(local_ep);
  const CanonicalEndpointKey remote_key = MakeCanonicalKey(remote_ep);
  if (local_key == remote_key) {
    return SUCCESS;
  }
  auto slot = table_->GetOrCreateSlot(EndpointPairKey{local_key, remote_key});
  AcquireSlotForTeardown(*slot);
  lease = EndpointPairLease(std::move(slot));
  return SUCCESS;
}

bool EndpointPairLockManager::TryAcquire(const EndpointDesc &local_ep, const EndpointDesc &remote_ep, bool high_prio,
                                         EndpointPairLease &lease) const {
  lease.Release();
  const CanonicalEndpointKey local_key = MakeCanonicalKey(local_ep);
  const CanonicalEndpointKey remote_key = MakeCanonicalKey(remote_ep);
  if (local_key == remote_key) {
    return true;
  }
  auto slot = table_->GetOrCreateSlot(EndpointPairKey{local_key, remote_key});
  {
    std::lock_guard<std::mutex> lock(slot->mutex);
    if (!CanAcquireSlotLocked(*slot, high_prio)) {
      return false;
    }
    slot->lock_depth = 1U;
    slot->owner_tid = std::this_thread::get_id();
    slot->holder_high_prio = high_prio;
  }
  lease = EndpointPairLease(std::move(slot));
  return true;
}

}  // namespace hixl
