/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_CS_TRANSFER_KERNEL_ARGS_POOL_H_
#define CANN_HIXL_SRC_HIXL_CS_TRANSFER_KERNEL_ARGS_POOL_H_

#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include "common/hixl_inner_types.h"
#include "cs/hixl_cs.h"
#include "hixl/hixl_types.h"

namespace hixl {

// Opaque owner of one device kernel launch buffer (param + descriptors). Returned by
// TransferKernelArgsPool::Acquire and handed back on completion; callers never inspect it. The buffer is
// move-only and is emptied by Release and by being moved from, so an empty buffer can be handed back
// again without effect.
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

 private:
  friend class TransferKernelArgsPool;
  int32_t slot_index_{-1};
  void *temporary_dev_{nullptr};
};

// Pre-registered, per-device memory that supplies the kernel argument package and descriptor batch for
// one device kernel launch. Buffers are borrowed per launch and returned once the transfer completes,
// so the transfer hot path performs no aclrt allocation, copy, or mapping. If the arena is exhausted a
// temporary runtime buffer is used instead; callers do not distinguish the two paths.
class TransferKernelArgsPool {
 public:
  explicit TransferKernelArgsPool(int32_t device_id);
  ~TransferKernelArgsPool();
  TransferKernelArgsPool(const TransferKernelArgsPool &) = delete;
  TransferKernelArgsPool &operator=(const TransferKernelArgsPool &) = delete;

  // Registers the arena once for the device. Failure is reported to the caller, which must fail its
  // own initialization; there is no silent fallback at this stage.
  Status Initialize();
  void Finalize();

  // Copies the caller's (already host-address-converted) descriptors and param into a pooled or
  // runtime buffer, fills param.op_desc_list_addr, publishes it to the device when a runtime buffer is
  // used, and returns only the device launch address.
  Status Acquire(const HixlOneSideOpDesc *descs, uint32_t desc_num, const HixlOneSideOpParam &param,
                 TransferKernelArgsBuffer &args_buffer, void *&param_dev);
  // Returns a borrowed buffer to the pool and empties it.
  void Release(TransferKernelArgsBuffer &args_buffer);

#ifdef HIXL_ENABLE_TEST_HOOKS
  // Number of arena slots that are borrowed and not on the free list.
  uint32_t BorrowedSlotCountForTest();
#endif

 private:
  // Sized for 16 concurrent transfers, each up to 50k descriptors: about 6256 (param + 128 desc)
  // sets of 3200B (~19.1MiB), rounded up to 20MiB. Slot count is derived from this total.
  static constexpr uint32_t kArenaBytes = 20U * 1024U * 1024U;

  static constexpr uint32_t ParamBytes() {
    return static_cast<uint32_t>(sizeof(HixlOneSideOpParam));
  }
  static constexpr uint32_t DescBytes() {
    return kMaxDeviceKernelDescNum * static_cast<uint32_t>(sizeof(HixlOneSideOpDesc));
  }
  static constexpr uint32_t SlotBytes() {
    return ParamBytes() + DescBytes();
  }
  static constexpr uint32_t SlotCount() {
    return kArenaBytes / SlotBytes();
  }

  // These helpers assume mutex_ is held by the caller.
  Status AllocateArena();
  Status AllocDeviceMappedArena(uint64_t total_bytes, uint32_t logic_dev_id, void *&host_va, void *&device_va);
  Status AllocHostMappedArena(uint64_t total_bytes, uint32_t logic_dev_id, void *&host_va, void *&device_va);
  void FreeArena();
  Status AcquirePooled(const HixlOneSideOpDesc *descs, uint32_t desc_num, const HixlOneSideOpParam &param,
                       TransferKernelArgsBuffer &args_buffer, void *&param_dev);
  Status AcquireRuntime(const HixlOneSideOpDesc *descs, uint32_t desc_num, const HixlOneSideOpParam &param,
                        TransferKernelArgsBuffer &args_buffer, void *&param_dev);
  // Writes the argument package into the host view of one launch buffer: descriptors after the param, then the
  // param with op_desc_list_addr pointing at the device view of the descriptors and args_on_host telling the kernel
  // whether the buffer is host memory mapped to the device.
  Status WriteArgs(uint8_t *host_base, uint8_t *dev_base, const HixlOneSideOpDesc *descs, uint32_t desc_num,
                   const HixlOneSideOpParam &param, bool args_on_host) const;

  int32_t device_id_{-1};
  std::mutex mutex_{};
  void *arena_host_{nullptr};
  void *arena_dev_{nullptr};
  bool arena_from_device_{false};
  bool arena_ready_{false};
  std::vector<uint8_t> slot_in_use_{};
  std::vector<uint32_t> free_slots_{};
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_CS_TRANSFER_KERNEL_ARGS_POOL_H_
