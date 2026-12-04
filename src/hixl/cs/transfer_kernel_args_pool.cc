/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "transfer_kernel_args_pool.h"

#include <vector>

#include <securec.h>

#include "acl/acl.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/host_device_link.h"
#include "common/scope_guard.h"
#include "proxy/ascend_hal_proxy.h"

namespace hixl {

TransferKernelArgsPool::TransferKernelArgsPool(int32_t device_id) : device_id_(device_id) {}

TransferKernelArgsPool::~TransferKernelArgsPool() {
  Finalize();
}

Status TransferKernelArgsPool::Initialize() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (arena_ready_) {
    return SUCCESS;
  }
  return AllocateArena();
}

void TransferKernelArgsPool::Finalize() {
  std::lock_guard<std::mutex> lock(mutex_);
  FreeArena();
}

Status TransferKernelArgsPool::AllocateArena() {
  const uint64_t total_bytes = static_cast<uint64_t>(SlotCount()) * static_cast<uint64_t>(SlotBytes());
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
  slot_in_use_.assign(SlotCount(), 0U);
  free_slots_.clear();
  free_slots_.reserve(SlotCount());
  for (uint32_t i = SlotCount(); i > 0U; --i) {
    free_slots_.push_back(i - 1U);
  }
  arena_ready_ = true;
  HIXL_LOGI(
      "[TransferKernelArgsPool] arena ready. device_id=%d slots=%u slot_bytes=%u total_bytes=%llu "
      "from_device=%d host=%p device=%p",
      device_id_, SlotCount(), SlotBytes(), static_cast<unsigned long long>(total_bytes),
      static_cast<int32_t>(from_device), host_va, device_va);
  return SUCCESS;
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
    HIXL_LOGE(reg_ret, "[TransferKernelArgsPool] halHostRegister DEV_SVM_MAP_HOST failed. device_id=%d size=%llu bytes",
              device_id_, static_cast<unsigned long long>(total_bytes));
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
              "[TransferKernelArgsPool] halHostRegister HOST_MEM_MAP_DEV_PCIE_TH failed. device_id=%d size=%llu bytes",
              device_id_, static_cast<unsigned long long>(total_bytes));
    return reg_ret;
  }
  return SUCCESS;
}

void TransferKernelArgsPool::FreeArena() {
  if ((arena_host_ == nullptr) && (arena_dev_ == nullptr)) {
    arena_ready_ = false;
    slot_in_use_.clear();
    free_slots_.clear();
    return;
  }
  void *host_va = arena_host_;
  void *device_va = arena_dev_;
  const bool from_device = arena_from_device_;
  arena_host_ = nullptr;
  arena_dev_ = nullptr;
  arena_from_device_ = false;
  arena_ready_ = false;
  slot_in_use_.clear();
  free_slots_.clear();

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
      HIXL_CHK_ACL(aclrtFree(device_va));
    }
  } else if (host_va != nullptr) {
    HIXL_CHK_ACL(aclrtFreeHost(host_va));
  }
  HIXL_LOGI("[TransferKernelArgsPool] arena released. device_id=%d slots=%u", device_id_, SlotCount());
}

Status TransferKernelArgsPool::Acquire(const HixlOneSideOpDesc *descs, uint32_t desc_num,
                                       const HixlOneSideOpParam &param, TransferKernelArgsBuffer &args_buffer,
                                       void *&param_dev) {
  const uint64_t desc_bytes = static_cast<uint64_t>(desc_num) * sizeof(HixlOneSideOpDesc);
  HIXL_CHK_BOOL_RET_STATUS((descs != nullptr) && (desc_num > 0U) && (desc_bytes <= DescBytes()), PARAM_INVALID,
                           "[TransferKernelArgsPool] invalid descriptors, desc_num=%u desc_bytes=%llu", desc_num,
                           static_cast<unsigned long long>(desc_bytes));

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (arena_ready_ && !free_slots_.empty()) {
      return AcquirePooled(descs, desc_num, param, args_buffer, param_dev);
    }
  }
  return AcquireRuntime(descs, desc_num, param, args_buffer, param_dev);
}

Status TransferKernelArgsPool::AcquirePooled(const HixlOneSideOpDesc *descs, uint32_t desc_num,
                                             const HixlOneSideOpParam &param, TransferKernelArgsBuffer &args_buffer,
                                             void *&param_dev) {
  const uint32_t index = free_slots_.back();
  free_slots_.pop_back();
  if (index >= slot_in_use_.size()) {
    return FAILED;
  }
  slot_in_use_[index] = 1U;
  HIXL_DISMISSABLE_GUARD(rollback_guard, ([this, index]() {
                           slot_in_use_[index] = 0U;
                           free_slots_.push_back(index);
                         }));

  const uint64_t offset = static_cast<uint64_t>(index) * static_cast<uint64_t>(SlotBytes());
  auto *host_base = static_cast<uint8_t *>(arena_host_) + offset;
  auto *dev_base = static_cast<uint8_t *>(arena_dev_) + offset;
  HIXL_CHK_STATUS_RET(WriteArgs(host_base, dev_base, descs, desc_num, param, !arena_from_device_),
                      "[TransferKernelArgsPool] write pooled kernel args failed. device_id=%d slot=%u", device_id_,
                      index);
  HIXL_DISMISS_GUARD(rollback_guard);

  args_buffer.slot_index_ = static_cast<int32_t>(index);
  args_buffer.temporary_dev_ = nullptr;
  param_dev = dev_base;
  return SUCCESS;
}

Status TransferKernelArgsPool::WriteArgs(uint8_t *host_base, uint8_t *dev_base, const HixlOneSideOpDesc *descs,
                                         uint32_t desc_num, const HixlOneSideOpParam &param, bool args_on_host) const {
  const uint64_t desc_bytes = static_cast<uint64_t>(desc_num) * sizeof(HixlOneSideOpDesc);
  const errno_t desc_ret = memcpy_s(host_base + ParamBytes(), DescBytes(), descs, desc_bytes);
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
  const uint32_t bytes = SlotBytes();
  std::vector<uint8_t> staging(bytes);
  void *device_va = nullptr;
  HIXL_CHK_ACL_RET(aclrtMalloc(&device_va, bytes, ACL_MEM_MALLOC_NORMAL_ONLY),
                   "[TransferKernelArgsPool] temporary buffer. device_id=%d size=%u bytes", device_id_, bytes);
  HIXL_DISMISSABLE_GUARD(free_guard, ([&device_va]() {
                           if (device_va != nullptr) {
                             HIXL_CHK_ACL(aclrtFree(device_va));
                             device_va = nullptr;
                           }
                         }));
  // The temporary buffer is device memory, so the kernel reads it in place.
  HIXL_CHK_STATUS_RET(WriteArgs(staging.data(), static_cast<uint8_t *>(device_va), descs, desc_num, param, false),
                      "[TransferKernelArgsPool] write temporary kernel args failed. device_id=%d", device_id_);
  // aclrtMemcpy is synchronous, so the staging buffer is no longer referenced once it returns.
  HIXL_CHK_ACL_RET(aclrtMemcpy(device_va, bytes, staging.data(), bytes, ACL_MEMCPY_HOST_TO_DEVICE),
                   "[TransferKernelArgsPool] temporary buffer. device_id=%d size=%u bytes", device_id_, bytes);
  HIXL_DISMISS_GUARD(free_guard);

  args_buffer.slot_index_ = -1;
  args_buffer.temporary_dev_ = device_va;
  param_dev = device_va;
  return SUCCESS;
}

void TransferKernelArgsPool::Release(TransferKernelArgsBuffer &args_buffer) {
  if (args_buffer.temporary_dev_ != nullptr) {
    HIXL_CHK_ACL(aclrtFree(args_buffer.temporary_dev_));
    args_buffer.temporary_dev_ = nullptr;
    return;
  }

  const int32_t slot_index = args_buffer.slot_index_;
  args_buffer.slot_index_ = -1;
  std::lock_guard<std::mutex> lock(mutex_);
  if (!arena_ready_ || (slot_index < 0) || (static_cast<uint32_t>(slot_index) >= slot_in_use_.size())) {
    return;
  }
  const uint32_t index = static_cast<uint32_t>(slot_index);
  if (slot_in_use_[index] == 0U) {
    HIXL_LOGW("[TransferKernelArgsPool] release kernel args that are not in use. device_id=%d slot=%u", device_id_,
              index);
    return;
  }
  slot_in_use_[index] = 0U;
  free_slots_.push_back(index);
}

#ifdef HIXL_ENABLE_TEST_HOOKS
uint32_t TransferKernelArgsPool::BorrowedSlotCountForTest() {
  std::lock_guard<std::mutex> lock(mutex_);
  uint32_t count = 0U;
  for (const uint8_t in_use : slot_in_use_) {
    if (in_use != 0U) {
      ++count;
    }
  }
  return count;
}
#endif

}  // namespace hixl
