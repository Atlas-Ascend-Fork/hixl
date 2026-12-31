/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "cs/resource/transfer_kernel_args_pool.h"

#include <vector>

#include <securec.h>

#include "acl/acl.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/host_device_link.h"
#include "common/scope_guard.h"
#include "common/transfer_config.h"
#include "proxy/ascend_hal_proxy.h"

namespace hixl {

namespace {
// The count is validated before any descriptor is read, so a caller can never make the copy read past its array.
Status ValidateDescriptors(const HixlOneSideOpDesc *descs, uint32_t desc_num, uint32_t max_desc_bytes) {
  const uint64_t desc_bytes = static_cast<uint64_t>(desc_num) * sizeof(HixlOneSideOpDesc);
  HIXL_CHK_BOOL_RET_STATUS((descs != nullptr) && (desc_num > 0U) && (desc_bytes <= max_desc_bytes), PARAM_INVALID,
                           "[TransferKernelArgsPool] invalid descriptors, descs=%p desc_num=%u desc_bytes=%llu "
                           "max_desc_bytes=%u",
                           descs, desc_num, static_cast<unsigned long long>(desc_bytes), max_desc_bytes);
  return SUCCESS;
}
}  // namespace

TransferKernelArgsPool::TransferKernelArgsPool(int32_t device_id) : device_id_(device_id) {}

TransferKernelArgsPool::~TransferKernelArgsPool() {
  Finalize();
}

Status TransferKernelArgsPool::Initialize(std::optional<int32_t> max_inflight_desc) {
  if (max_inflight_desc == std::optional<int32_t>(kMaxInflightDescDisabled)) {
    strict_limit_ = false;
    HIXL_LOGI("[TransferKernelArgsPool] arena disabled by option, runtime path. device_id=%d", device_id_);
    return SUCCESS;
  }
  const bool is_default = !max_inflight_desc.has_value();
  const int64_t desc_num = is_default ? kDefaultMaxInflightDesc : *max_inflight_desc;
  HIXL_CHK_BOOL_RET_STATUS(IsValidMaxInflightDesc(desc_num), PARAM_INVALID,
                           "[TransferKernelArgsPool] invalid max_inflight_desc=%lld. device_id=%d "
                           "valid range=[%d, %d] or %d to disable",
                           static_cast<long long>(desc_num), device_id_, kInflightDescPerSlot, kMaxInflightDesc,
                           kMaxInflightDescDisabled);
  // One slot holds the kernel arguments of one launch (kInflightDescPerSlot descriptors); one completion flag is
  // appended per slot. Set strict_limit_ before AllocateArena() so explicit host-mapped pools skip dev_mirror_.
  slot_count_ = static_cast<uint32_t>(desc_num / kInflightDescPerSlot);
  strict_limit_ = !is_default;
  const Status alloc_ret = AllocateArena();
  if (alloc_ret != SUCCESS) {
    slot_count_ = 0U;
    strict_limit_ = false;
    if (is_default) {
      HIXL_LOGW(
          "[TransferKernelArgsPool] Failed to allocate default arena (ret=%u), falling back to runtime path. "
          "device_id=%d",
          static_cast<uint32_t>(alloc_ret), device_id_);
      return SUCCESS;
    }
    HIXL_LOGE(alloc_ret, "[TransferKernelArgsPool] Failed to allocate arena. device_id=%d max_inflight_desc=%lld",
              device_id_, static_cast<long long>(desc_num));
    return alloc_ret;
  }
  // Publish the fully initialized arena only after its memory and bitmap are ready.
  enabled_.store(true, std::memory_order_release);
  return SUCCESS;
}

void TransferKernelArgsPool::Finalize() {
  // Stop new borrows first; finalization runs after the last channel stopped launching kernels, so no Acquire is
  // in flight and the arena can be released without a lock.
  enabled_.store(false, std::memory_order_release);
  strict_limit_ = false;
  FreeArena();
  slot_count_ = 0U;
}

Status TransferKernelArgsPool::AllocateArena() {
  const uint64_t arg_bytes_raw = static_cast<uint64_t>(slot_count_) * static_cast<uint64_t>(SlotBytes());
  // 64B-align the completion-flag sub-block that follows the kernel-argument slots in the same arena.
  const uint64_t arg_bytes = (arg_bytes_raw + 63U) & ~static_cast<uint64_t>(63U);
  const uint64_t flag_bytes = static_cast<uint64_t>(slot_count_) * static_cast<uint64_t>(sizeof(uint64_t));
  const uint64_t total_bytes = arg_bytes + flag_bytes;
  int32_t logic_dev_id = 0;
  HIXL_CHK_ACL_RET(aclrtGetLogicDevIdByUserDevId(device_id_, &logic_dev_id),
                   "[TransferKernelArgsPool] aclrtGetLogicDevIdByUserDevId failed. device_id=%d", device_id_);
  bool from_device = false;
  HIXL_CHK_STATUS_RET(SharedMemOwnedByDevice(device_id_, from_device),
                      "[TransferKernelArgsPool] SharedMemOwnedByDevice failed. device_id=%d", device_id_);
  // A device-owned block is mapped to the host (SVM); a host-owned block is mapped to the device.
  void *host_va = nullptr;
  void *device_va = nullptr;
  const Status alloc_ret =
      from_device ? AllocDeviceMappedArena(total_bytes, static_cast<uint32_t>(logic_dev_id), host_va, device_va)
                  : AllocHostMappedArena(total_bytes, static_cast<uint32_t>(logic_dev_id), host_va, device_va);
  if (alloc_ret != SUCCESS) {
    // The helper already reported the failing call and released its memory.
    return alloc_ret;
  }

  arena_host_ = host_va;
  arena_dev_ = device_va;
  arena_from_device_ = from_device;
  if (!from_device && !strict_limit_) {
    TryAllocDeviceMirror();
  }
  flag_host_base_ = reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(host_va) + arg_bytes);
  flag_dev_base_ = static_cast<uint8_t *>(device_va) + arg_bytes;
  flag_count_ = slot_count_;
  for (uint32_t i = 0U; i < flag_count_; ++i) {
    flag_host_base_[i] = 0U;
  }
  InitSlotBitmap();
  InitFlagBitmap();
  HIXL_EVENT(
      "[TransferKernelArgsPool] arena ready. device_id=%d slots=%u slot_bytes=%u bytes total_bytes=%llu bytes "
      "from_device=%d dev_mirror=%d host=%p device=%p",
      device_id_, slot_count_, SlotBytes(), static_cast<unsigned long long>(total_bytes),
      static_cast<int32_t>(from_device), static_cast<int32_t>(dev_mirror_ != nullptr), host_va, device_va);
  return SUCCESS;
}

void TransferKernelArgsPool::TryAllocDeviceMirror() {
  // Default spillable pool only: best-effort device HBM mirror (~32 MiB budget) for multi-descriptor
  // batches so AICPU reads descriptors from local HBM via async H2D instead of crossing host-device link
  // per descriptor. Explicit max_inflight_desc keeps the original host-mapped device-copy path.
  const uint32_t mirror_slots = slot_count_;
  const uint64_t mirror_bytes = static_cast<uint64_t>(mirror_slots) * static_cast<uint64_t>(SlotBytes());
  if (mirror_bytes == 0U) {
    return;
  }
  void *mirror = nullptr;
  const aclError mirror_ret =
      aclrtMalloc(&mirror, mirror_bytes, static_cast<aclrtMemMallocPolicy>(ACL_MEM_TYPE_HIGH_BAND_WIDTH));
  if (mirror_ret == ACL_SUCCESS) {
    dev_mirror_ = mirror;
    dev_mirror_slot_count_ = mirror_slots;
    return;
  }
  HIXL_LOGW(
      "[TransferKernelArgsPool] Failed to allocate default device mirror (ret=%d, size=%llu bytes), falling back to "
      "host-mapped arena. device_id=%d",
      static_cast<int32_t>(mirror_ret), static_cast<unsigned long long>(mirror_bytes), device_id_);
}

Status TransferKernelArgsPool::AllocDeviceMappedArena(uint64_t total_bytes, uint32_t logic_dev_id, void *&host_va,
                                                      void *&device_va) {
  HIXL_CHK_ACL_RET(
      aclrtMalloc(&device_va, total_bytes, static_cast<aclrtMemMallocPolicy>(ACL_MEM_TYPE_HIGH_BAND_WIDTH)),
      "[TransferKernelArgsPool] aclrtMalloc failed. device_id=%d size=%llu bytes", device_id_,
      static_cast<unsigned long long>(total_bytes));
  const Status reg_ret = AscendHalProxy::HostRegister(device_va, total_bytes, kDevSvmMapHost, logic_dev_id, &host_va);
  if (reg_ret != SUCCESS) {
    HIXL_CHK_ACL(aclrtFree(device_va));
    device_va = nullptr;
    HIXL_LOGE(reg_ret,
              "[TransferKernelArgsPool] halHostRegister DEV_SVM_MAP_HOST failed. device_id=%d logic_dev_id=%u "
              "size=%llu bytes",
              device_id_, logic_dev_id, static_cast<unsigned long long>(total_bytes));
    return reg_ret;
  }
  return SUCCESS;
}

Status TransferKernelArgsPool::AllocHostMappedArena(uint64_t total_bytes, uint32_t logic_dev_id, void *&host_va,
                                                    void *&device_va) {
  HIXL_CHK_ACL_RET(aclrtMallocHost(&host_va, total_bytes),
                   "[TransferKernelArgsPool] aclrtMallocHost failed. device_id=%d size=%llu bytes", device_id_,
                   static_cast<unsigned long long>(total_bytes));
  const Status reg_ret =
      AscendHalProxy::HostRegister(host_va, total_bytes, kHostMemMapDevPcieTh, logic_dev_id, &device_va);
  if (reg_ret != SUCCESS) {
    HIXL_CHK_ACL(aclrtFreeHost(host_va));
    host_va = nullptr;
    HIXL_LOGE(reg_ret,
              "[TransferKernelArgsPool] halHostRegister HOST_MEM_MAP_DEV_PCIE_TH failed. device_id=%d logic_dev_id=%u "
              "size=%llu bytes",
              device_id_, logic_dev_id, static_cast<unsigned long long>(total_bytes));
    return reg_ret;
  }
  return SUCCESS;
}

void TransferKernelArgsPool::InitSlotBitmap() {
  slot_bits_.Init(slot_count_);
}

void TransferKernelArgsPool::FreeArena() {
  slot_bits_.Reset();
  flag_bits_.Reset();
  flag_host_base_ = nullptr;
  flag_dev_base_ = nullptr;
  flag_count_ = 0U;
  if ((arena_host_ == nullptr) && (arena_dev_ == nullptr)) {
    return;
  }
  void *host_va = arena_host_;
  void *device_va = arena_dev_;
  const bool from_device = arena_from_device_;
  arena_host_ = nullptr;
  arena_dev_ = nullptr;
  arena_from_device_ = false;
  if (dev_mirror_ != nullptr) {
    HIXL_CHK_ACL(aclrtFree(dev_mirror_), "[TransferKernelArgsPool] Failed to free dev_mirror. device_id=%d",
                 device_id_);
    dev_mirror_ = nullptr;
    dev_mirror_slot_count_ = 0U;
  }

  int32_t logic_dev_id = 0;
  const aclError logic_ret = aclrtGetLogicDevIdByUserDevId(device_id_, &logic_dev_id);
  if (logic_ret == ACL_SUCCESS) {
    void *reg_src = from_device ? device_va : host_va;
    HIXL_CHK_STATUS(AscendHalProxy::HostUnregister(reg_src, static_cast<uint32_t>(logic_dev_id)),
                    "[TransferKernelArgsPool] HostUnregister failed. device_id=%d logic_dev_id=%d", device_id_,
                    logic_dev_id);
  } else {
    HIXL_LOGW(
        "[TransferKernelArgsPool] aclrtGetLogicDevIdByUserDevId failed on free, skip HostUnregister. ret=%d "
        "device_id=%d",
        static_cast<int32_t>(logic_ret), device_id_);
  }
  if (from_device) {
    if (device_va != nullptr) {
      HIXL_CHK_ACL(aclrtFree(device_va), "[TransferKernelArgsPool] aclrtFree device arena failed. device_id=%d",
                   device_id_);
    }
  } else if (host_va != nullptr) {
    HIXL_CHK_ACL(aclrtFreeHost(host_va), "[TransferKernelArgsPool] aclrtFreeHost host arena failed. device_id=%d",
                 device_id_);
  }
  HIXL_LOGI("[TransferKernelArgsPool] arena released. device_id=%d slots=%u", device_id_, slot_count_);
}

int32_t TransferKernelArgsPool::TryAcquireSlot() {
  return slot_bits_.TryClaim();
}

void TransferKernelArgsPool::ReleaseSlot(uint32_t index) {
  if (!slot_bits_.Release(index)) {
    HIXL_LOGW("[TransferKernelArgsPool] release kernel args that are not in use. device_id=%d slot=%u", device_id_,
              index);
  }
}

void TransferKernelArgsPool::InitFlagBitmap() {
  flag_bits_.Init(flag_count_);
}

int32_t TransferKernelArgsPool::TryAcquireFlag() {
  return flag_bits_.TryClaim();
}

void TransferKernelArgsPool::ReleaseFlagIndex(uint32_t index) {
  if (!flag_bits_.Release(index)) {
    HIXL_LOGW("[TransferKernelArgsPool] release completion flag that is not in use. device_id=%d flag=%u", device_id_,
              index);
  }
}

Status TransferKernelArgsPool::AcquireFlag(uint32_t &flag_index) {
  if (!FlagsEnabled() || (flag_host_base_ == nullptr)) {
    return FAILED;
  }
  const int32_t index = TryAcquireFlag();
  if (index < 0) {
    if (strict_limit_) {
      HIXL_LOGW("[TransferKernelArgsPool] no free completion flags (retryable). device_id=%d flags=%u", device_id_,
                flag_count_);
    }
    return RESOURCE_EXHAUSTED;
  }
  flag_index = static_cast<uint32_t>(index);
  flag_host_base_[flag_index] = 0U;
  return SUCCESS;
}

void TransferKernelArgsPool::ReleaseFlag(uint32_t flag_index) {
  ReleaseFlagIndex(flag_index);
}

uint64_t *TransferKernelArgsPool::FlagHostPtr(uint32_t flag_index) const {
  if ((flag_host_base_ == nullptr) || (flag_index >= flag_count_)) {
    return nullptr;
  }
  return flag_host_base_ + flag_index;
}

uint64_t TransferKernelArgsPool::FlagDevAddr(uint32_t flag_index) const {
  if ((flag_dev_base_ == nullptr) || (flag_index >= flag_count_)) {
    return 0U;
  }
  return reinterpret_cast<uint64_t>(static_cast<uint8_t *>(flag_dev_base_) + flag_index * sizeof(uint64_t));
}

Status TransferKernelArgsPool::Acquire(const HixlOneSideOpDesc *descs, uint32_t desc_num,
                                       const HixlOneSideOpParam &param, TransferKernelArgsBuffer &args_buffer,
                                       void *&param_dev, aclrtStream stream) {
  HIXL_CHK_STATUS_RET(ValidateDescriptors(descs, desc_num, DescBytes()),
                      "[TransferKernelArgsPool] invalid descriptors. device_id=%d", device_id_);

  if (enabled_.load(std::memory_order_acquire)) {
    const int32_t index = TryAcquireSlot();
    if (index >= 0) {
      return AcquirePooled(static_cast<uint32_t>(index), descs, desc_num, param, args_buffer, param_dev, stream);
    }
    if (strict_limit_) {
      // An explicitly configured pool is strictly bounded: report shortage instead of spilling.
      HIXL_LOGW("[TransferKernelArgsPool] no free slots (retryable). device_id=%d slots=%u desc_num=%u", device_id_,
                slot_count_, desc_num);
      return RESOURCE_EXHAUSTED;
    }
  }
  return AcquireRuntime(descs, desc_num, param, args_buffer, param_dev);
}

Status TransferKernelArgsPool::AcquireSlots(uint32_t count, std::vector<TransferKernelArgsBuffer> &args_buffers) {
  args_buffers.clear();
  // Only strictly bounded pools need upfront all-or-nothing reservation; spillable pools claim per chunk and
  // transparently spill to temporary allocations if exhausted.
  if (!Enabled() || !strict_limit_) {
    return SUCCESS;
  }
  args_buffers.reserve(count);
  for (uint32_t i = 0U; i < count; ++i) {
    const int32_t index = slot_bits_.TryClaim();
    if (index < 0) {
      // Give back what was claimed: the caller has not launched anything and reports a plain shortage.
      for (const auto &args_buffer : args_buffers) {
        ReleaseSlot(static_cast<uint32_t>(args_buffer.slot_index_));
      }
      args_buffers.clear();
      HIXL_LOGW("[TransferKernelArgsPool] no free slots for %u kernels, %u claimed (retryable). device_id=%d", count, i,
                device_id_);
      return RESOURCE_EXHAUSTED;
    }
    TransferKernelArgsBuffer args_buffer;
    args_buffer.slot_index_ = index;
    args_buffers.push_back(std::move(args_buffer));
  }
  return SUCCESS;
}

Status TransferKernelArgsPool::FillReservedSlot(TransferKernelArgsBuffer &args_buffer, const HixlOneSideOpDesc *descs,
                                                uint32_t desc_num, const HixlOneSideOpParam &param, void *&param_dev) {
  HIXL_CHK_BOOL_RET_STATUS((args_buffer.slot_index_ >= 0) && (args_buffer.temporary_dev_ == nullptr), PARAM_INVALID,
                           "[TransferKernelArgsPool] buffer does not hold a reserved slot. device_id=%d, "
                           "slot_index=%d, temporary_dev=%p, expect slot_index>=0 and temporary_dev==nullptr",
                           device_id_, args_buffer.slot_index_, args_buffer.temporary_dev_);
  HIXL_CHK_STATUS_RET(ValidateDescriptors(descs, desc_num, DescBytes()),
                      "[TransferKernelArgsPool] invalid descriptors. device_id=%d", device_id_);
  const int32_t index = args_buffer.slot_index_;
  const Status ret =
      AcquirePooled(static_cast<uint32_t>(index), descs, desc_num, param, args_buffer, param_dev, nullptr);
  if (ret != SUCCESS) {
    // AcquirePooled has returned the slot, so the buffer must not return it a second time.
    args_buffer = TransferKernelArgsBuffer{};
  }
  return ret;
}

Status TransferKernelArgsPool::AcquirePooled(uint32_t index, const HixlOneSideOpDesc *descs, uint32_t desc_num,
                                             const HixlOneSideOpParam &param, TransferKernelArgsBuffer &args_buffer,
                                             void *&param_dev, aclrtStream stream) {
  if ((index >= slot_count_) || (arena_host_ == nullptr) || (arena_dev_ == nullptr)) {
    HIXL_LOGE(FAILED,
              "[TransferKernelArgsPool] invalid slot or arena not ready. device_id=%d slot=%u slot_count=%u "
              "arena_host=%p arena_dev=%p",
              device_id_, index, slot_count_, arena_host_, arena_dev_);
    ReleaseSlot(index);
    return FAILED;
  }
  const uint64_t offset = static_cast<uint64_t>(index) * static_cast<uint64_t>(SlotBytes());
  auto *host_base = static_cast<uint8_t *>(arena_host_) + offset;
  // Small descriptor batches write straight into the host-mapped slot for minimum launch latency;
  // larger batches stage asynchronously into the pre-allocated device HBM mirror on the same stream.
  constexpr uint32_t kInlineHostMappedMaxDescs = 4U;
  const bool use_dev_mirror = (!strict_limit_) && (!arena_from_device_) && (dev_mirror_ != nullptr) &&
                              (index < dev_mirror_slot_count_) && (stream != nullptr) &&
                              (desc_num > kInlineHostMappedMaxDescs);
  auto *dev_base = static_cast<uint8_t *>(use_dev_mirror ? dev_mirror_ : arena_dev_) + offset;
  const bool args_on_host = !arena_from_device_ && !use_dev_mirror;
  const Status write_ret = WriteArgs(host_base, dev_base, DescBytes(), descs, desc_num, param, args_on_host);
  if (write_ret != SUCCESS) {
    ReleaseSlot(index);
    HIXL_LOGE(write_ret, "[TransferKernelArgsPool] write pooled kernel args failed. device_id=%d slot=%u", device_id_,
              index);
    return write_ret;
  }
  if (use_dev_mirror) {
    const uint32_t copy_bytes = ParamBytes() + desc_num * static_cast<uint32_t>(sizeof(HixlOneSideOpDesc));
    const aclError copy_ret =
        aclrtMemcpyAsync(dev_base, copy_bytes, host_base, copy_bytes, ACL_MEMCPY_HOST_TO_DEVICE, stream);
    if (copy_ret != ACL_SUCCESS) {
      ReleaseSlot(index);
      HIXL_LOGE(FAILED,
                "[TransferKernelArgsPool] Call api:aclrtMemcpyAsync failed, ret=%d, device_id=%d, slot=%u, "
                "size=%u bytes",
                static_cast<int32_t>(copy_ret), device_id_, index, copy_bytes);
      return FAILED;
    }
  }

  args_buffer.slot_index_ = static_cast<int32_t>(index);
  args_buffer.temporary_dev_ = nullptr;
  param_dev = dev_base;
  return SUCCESS;
}

Status TransferKernelArgsPool::WriteArgs(uint8_t *host_base, uint8_t *dev_base, uint32_t desc_capacity,
                                         const HixlOneSideOpDesc *descs, uint32_t desc_num,
                                         const HixlOneSideOpParam &param, bool args_on_host) const {
  const uint64_t desc_bytes = static_cast<uint64_t>(desc_num) * sizeof(HixlOneSideOpDesc);
  const errno_t desc_ret = memcpy_s(host_base + ParamBytes(), desc_capacity, descs, desc_bytes);
  HIXL_CHK_BOOL_RET_STATUS(desc_ret == EOK, FAILED,
                           "[TransferKernelArgsPool] Call api:memcpy_s failed, ret=%d, device_id=%d "
                           "desc_bytes=%llu bytes",
                           static_cast<int32_t>(desc_ret), device_id_, static_cast<unsigned long long>(desc_bytes));
  HixlOneSideOpParam local_param = param;
  local_param.op_desc_list_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(dev_base + ParamBytes()));
  local_param.args_on_host = args_on_host;
  const errno_t param_ret = memcpy_s(host_base, ParamBytes(), &local_param, sizeof(local_param));
  HIXL_CHK_BOOL_RET_STATUS(param_ret == EOK, FAILED,
                           "[TransferKernelArgsPool] Call api:memcpy_s failed, ret=%d, device_id=%d "
                           "param_bytes=%u bytes",
                           static_cast<int32_t>(param_ret), device_id_, ParamBytes());
  return SUCCESS;
}

Status TransferKernelArgsPool::AcquireRuntime(const HixlOneSideOpDesc *descs, uint32_t desc_num,
                                              const HixlOneSideOpParam &param, TransferKernelArgsBuffer &args_buffer,
                                              void *&param_dev) {
  const uint32_t desc_bytes = desc_num * static_cast<uint32_t>(sizeof(HixlOneSideOpDesc));
  const uint32_t bytes = ParamBytes() + desc_bytes;
  std::vector<uint8_t> staging(bytes);
  void *device_va = nullptr;
  HIXL_CHK_ACL_RET(aclrtMalloc(&device_va, bytes, ACL_MEM_MALLOC_NORMAL_ONLY),
                   "[TransferKernelArgsPool] aclrtMalloc temporary kernel args buffer failed. device_id=%d "
                   "size=%u bytes",
                   device_id_, bytes);
  HIXL_DISMISSABLE_GUARD(free_guard, ([&device_va]() {
                           if (device_va != nullptr) {
                             HIXL_CHK_ACL(aclrtFree(device_va),
                                          "[TransferKernelArgsPool] aclrtFree temporary buffer failed");
                             device_va = nullptr;
                           }
                         }));
  // The temporary buffer is device memory, so the kernel reads it in place.
  HIXL_CHK_STATUS_RET(
      WriteArgs(staging.data(), static_cast<uint8_t *>(device_va), desc_bytes, descs, desc_num, param, false),
      "[TransferKernelArgsPool] write temporary kernel args failed. device_id=%d", device_id_);
  // aclrtMemcpy is synchronous, so the staging buffer is no longer referenced once it returns.
  HIXL_CHK_ACL_RET(aclrtMemcpy(device_va, bytes, staging.data(), bytes, ACL_MEMCPY_HOST_TO_DEVICE),
                   "[TransferKernelArgsPool] aclrtMemcpy temporary kernel args buffer failed. device_id=%d "
                   "size=%u bytes",
                   device_id_, bytes);
  HIXL_DISMISS_GUARD(free_guard);

  args_buffer.slot_index_ = -1;
  args_buffer.temporary_dev_ = device_va;
  param_dev = device_va;
  return SUCCESS;
}

void TransferKernelArgsPool::Release(TransferKernelArgsBuffer &args_buffer) {
  if (args_buffer.temporary_dev_ != nullptr) {
    HIXL_CHK_ACL(aclrtFree(args_buffer.temporary_dev_),
                 "[TransferKernelArgsPool] aclrtFree temporary kernel args buffer failed. device_id=%d", device_id_);
    args_buffer.temporary_dev_ = nullptr;
    return;
  }

  const int32_t slot_index = args_buffer.slot_index_;
  args_buffer.slot_index_ = -1;
  if (slot_index < 0) {
    return;
  }
  ReleaseSlot(static_cast<uint32_t>(slot_index));
}

}  // namespace hixl
