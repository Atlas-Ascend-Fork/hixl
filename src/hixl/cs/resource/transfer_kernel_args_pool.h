/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_CS_RESOURCE_TRANSFER_KERNEL_ARGS_POOL_H_
#define CANN_HIXL_SRC_HIXL_CS_RESOURCE_TRANSFER_KERNEL_ARGS_POOL_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "acl/acl.h"
#include "common/atomic_slot_bitmap.h"
#include "common/hixl_inner_types.h"
#include "common/transfer_config.h"
#include "cs/hixl_cs.h"
#include "hixl/hixl_types.h"

namespace hixl {

// Opaque owner of one device kernel launch buffer (param + descriptors). Returned by
// TransferKernelArgsPool::Acquire and handed back on completion; callers never inspect it. The buffer is
// move-only and is emptied by Release and by being moved from, so an empty buffer can be handed back
// again without effect.
// One slot of the arena carries exactly one kernel launch, so the slot granularity of the descriptor limit is the
// descriptor capacity of a launch.
static_assert(kInflightDescPerSlot == kMaxDeviceKernelDescNum);

class TransferKernelArgsBuffer {
 public:
  TransferKernelArgsBuffer() = default;
  TransferKernelArgsBuffer(const TransferKernelArgsBuffer &) = delete;
  TransferKernelArgsBuffer &operator=(const TransferKernelArgsBuffer &) = delete;
  // The move leaves the source empty; a default move would leave it holding the same slot or device
  // pointer, so releasing both would free the temporary buffer twice.
  TransferKernelArgsBuffer(TransferKernelArgsBuffer &&other) noexcept
      : slot_index_(std::exchange(other.slot_index_, -1)),
        temporary_dev_(std::exchange(other.temporary_dev_, nullptr)) {}
  TransferKernelArgsBuffer &operator=(TransferKernelArgsBuffer &&other) noexcept {
    if (this != &other) {
      slot_index_ = std::exchange(other.slot_index_, -1);
      temporary_dev_ = std::exchange(other.temporary_dev_, nullptr);
    }
    return *this;
  }
  // True while the buffer holds a temporary runtime allocation instead of a pooled slot; returning it is a
  // runtime call, while a pooled slot goes back through the bitmap only.
  bool IsTemporary() const {
    return temporary_dev_ != nullptr;
  }

 private:
  friend class TransferKernelArgsPool;
  int32_t slot_index_{-1};
  void *temporary_dev_{nullptr};
};

// Pre-registered memory that supplies the kernel argument package and descriptor batch for one device kernel
// launch. The pool belongs to the TransferPool of a device, so every server and client on that device shares it.
// Buffers are borrowed per launch and returned once the transfer completes, so the pooled hot path performs no
// aclrt allocation, copy, or mapping.
//
// The arena follows the shared-memory ownership of the device, the same rule as the error flags of the
// TransferPool. Where the device owns the block (A2/A3 and PCIe-attached 950) it is device memory mapped to
// the host, because the AICPU kernels of these SoCs cannot read their arguments from host memory; otherwise it
// is host memory mapped to the device.
//
// The pool supports three modes:
//   - Unset (default): pre-allocates a ~32 MiB arena (kDefaultMaxInflightDesc) and spills to temporary runtime
//     allocation when all pooled slots or completion flags are busy.
//   - Explicit positive limit: registers a strictly bounded arena; a full pool reports RESOURCE_EXHAUSTED.
//   - kMaxInflightDescDisabled (-1): leaves the arena unregistered and uses the runtime path for every launch.
//
// Slot ownership is tracked with an atomic bitmap and claimed/released with compare-exchange, so the hot path
// takes no mutex. The arena is registered before any channel starts launching kernels and released after the
// last one stopped, which keeps its lifetime free of concurrent Acquire/Release.
class TransferKernelArgsPool {
 public:
  explicit TransferKernelArgsPool(int32_t device_id);
  ~TransferKernelArgsPool();
  TransferKernelArgsPool(const TransferKernelArgsPool &) = delete;
  TransferKernelArgsPool &operator=(const TransferKernelArgsPool &) = delete;

  // Sizes the arena from transfer_config.max_inflight_desc, one slot per kInflightDescPerSlot descriptors.
  // - std::nullopt: pre-allocates the default ~32 MiB spillable arena (kDefaultMaxInflightDesc); if arena
  //   allocation fails, logs a warning and falls back gracefully to the runtime path.
  // - kMaxInflightDescDisabled (-1): leaves the arena unregistered (runtime path).
  // - Explicit positive limit: registers a strictly bounded arena; an allocation failure fails initialization.
  Status Initialize(std::optional<int32_t> max_inflight_desc);
  void Finalize();

  // True once the arena is registered; false means every Acquire takes the runtime path.
  bool Enabled() const {
    return enabled_.load(std::memory_order_acquire);
  }
  // True when an explicit max_inflight_desc limit is active (exhaustion reports RESOURCE_EXHAUSTED).
  bool IsStrictLimit() const {
    return enabled_.load(std::memory_order_acquire) && strict_limit_;
  }
  // True when a registered arena falls back to temporary runtime allocations on exhaustion.
  bool AllowsSpill() const {
    return enabled_.load(std::memory_order_acquire) && !strict_limit_;
  }

  // Copies the caller's (already host-address-converted) descriptors and param into a pooled or
  // runtime buffer, fills param.op_desc_list_addr, publishes it to the device when a runtime buffer is
  // used, and returns only the device launch address.
  Status Acquire(const HixlOneSideOpDesc *descs, uint32_t desc_num, const HixlOneSideOpParam &param,
                 TransferKernelArgsBuffer &args_buffer, void *&param_dev, aclrtStream stream = nullptr);
  // Claims count slots for the kernels of one transfer before any work is queued. When fewer than count
  // slots are free, every claimed slot is given back and RESOURCE_EXHAUSTED is returned, so nothing of the
  // transfer is on a stream at that point. Without a strict-limit arena (disabled or spillable) nothing is
  // claimed and the buffers stay empty.
  Status AcquireSlots(uint32_t count, std::vector<TransferKernelArgsBuffer> &args_buffers);
  // Writes the argument package of one kernel into a slot claimed by AcquireSlots. On failure the slot is
  // returned and the buffer is emptied.
  Status FillReservedSlot(TransferKernelArgsBuffer &args_buffer, const HixlOneSideOpDesc *descs, uint32_t desc_num,
                          const HixlOneSideOpParam &param, void *&param_dev);
  // Returns a borrowed buffer to the pool and empties it.
  void Release(TransferKernelArgsBuffer &args_buffer);

  // Completion flags are managed in the same arena as the kernel-args slots. One flag is borrowed per
  // async transfer and returned on completion; borrowing zeroes the flag. Without an arena, or when every
  // flag is busy, AcquireFlag reports the reason to the caller.
  bool FlagsEnabled() const {
    return enabled_.load(std::memory_order_acquire) && (flag_count_ > 0U);
  }
  Status AcquireFlag(uint32_t &flag_index);
  void ReleaseFlag(uint32_t flag_index);
  uint64_t *FlagHostPtr(uint32_t flag_index) const;
  uint64_t FlagDevAddr(uint32_t flag_index) const;
  void *FlagBlockDev() const {
    return flag_dev_base_;
  }
  uint32_t FlagCount() const {
    return flag_count_;
  }
  uint64_t FlagBlockBytes() const {
    return static_cast<uint64_t>(flag_count_) * static_cast<uint64_t>(sizeof(uint64_t));
  }

 private:
  static constexpr uint32_t ParamBytes() {
    return static_cast<uint32_t>(sizeof(HixlOneSideOpParam));
  }
  static constexpr uint32_t DescBytes() {
    return kMaxDeviceKernelDescNum * static_cast<uint32_t>(sizeof(HixlOneSideOpDesc));
  }
  static constexpr uint32_t SlotBytes() {
    return ParamBytes() + DescBytes();
  }

  // Allocates the arena: device memory mapped to the host where the shared memory is device-owned, otherwise
  // host memory mapped to the device.
  Status AllocateArena();
  void TryAllocDeviceMirror();
  Status AllocDeviceMappedArena(uint64_t total_bytes, uint32_t logic_dev_id, void *&host_va, void *&device_va);
  Status AllocHostMappedArena(uint64_t total_bytes, uint32_t logic_dev_id, void *&host_va, void *&device_va);
  void FreeArena();
  void InitSlotBitmap();
  void InitFlagBitmap();
  int32_t TryAcquireFlag();
  void ReleaseFlagIndex(uint32_t index);
  // Claims one free slot and returns its index, or -1 when every slot is busy.
  int32_t TryAcquireSlot();
  void ReleaseSlot(uint32_t index);
  Status AcquirePooled(uint32_t index, const HixlOneSideOpDesc *descs, uint32_t desc_num,
                       const HixlOneSideOpParam &param, TransferKernelArgsBuffer &args_buffer, void *&param_dev,
                       aclrtStream stream);
  Status AcquireRuntime(const HixlOneSideOpDesc *descs, uint32_t desc_num, const HixlOneSideOpParam &param,
                        TransferKernelArgsBuffer &args_buffer, void *&param_dev);
  // Writes the argument package into the host view of one launch buffer: descriptors after the param, then the
  // param with op_desc_list_addr pointing at the device view of the descriptors and args_on_host telling the kernel
  // whether the buffer is host memory mapped to the device.
  Status WriteArgs(uint8_t *host_base, uint8_t *dev_base, uint32_t desc_capacity, const HixlOneSideOpDesc *descs,
                   uint32_t desc_num, const HixlOneSideOpParam &param, bool args_on_host) const;

  int32_t device_id_{-1};
  void *arena_host_{nullptr};
  void *arena_dev_{nullptr};
  void *dev_mirror_{nullptr};
  uint32_t dev_mirror_slot_count_{0U};
  bool arena_from_device_{false};
  bool strict_limit_{false};
  std::atomic<bool> enabled_{false};
  uint32_t slot_count_{0U};
  // One bit per slot: set means borrowed. The two levels keep a claim from walking over borrowed slots.
  AtomicSlotBitmap slot_bits_{};

  // Completion-flag sub-block: appended to the arena so it shares the same host/device mapping, but with
  // its own occupancy tracking because one flag is borrowed per async transfer while arg slots are
  // borrowed per kernel chunk.
  uint64_t *flag_host_base_{nullptr};
  void *flag_dev_base_{nullptr};
  uint32_t flag_count_{0U};
  AtomicSlotBitmap flag_bits_{};
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_CS_RESOURCE_TRANSFER_KERNEL_ARGS_POOL_H_
