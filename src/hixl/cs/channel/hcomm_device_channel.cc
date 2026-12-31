/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "cs/channel/hcomm_device_channel.h"

#include <algorithm>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "acl/acl.h"
#include "common/hixl_checker.h"
#include "common/hixl_inner_types.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"
#include "cs/endpoint/endpoint.h"
#include "cs/resource/hixl_mem_store.h"
#include "cs/global_config.h"

namespace hixl {
namespace {
constexpr uint32_t kDeviceCompleteMagic = 0x55425548U;
constexpr uint64_t kDeviceFlagDoneValue = 1ULL;
constexpr uint64_t kDeviceFlagInitValue = 0ULL;
constexpr const char *kDeviceFuncGet = "HixlBatchGet";
constexpr const char *kDeviceFuncPut = "HixlBatchPut";
constexpr uint32_t kCustomTimeoutMs = 1800;
// Max descriptors accepted by one device kernel launch; the pool sizes its argument sets from the same value.
constexpr uint32_t kMaxKernelBatchSize = kMaxDeviceKernelDescNum;
// ACL_RT_LAUNCH_KERNEL_ATTR_TIMEOUT uses seconds. The async path has no host-side completion timeout: a caller
// that waits too long is expected to observe it and destroy the link, which aborts the in-flight handles.
constexpr uint16_t kNotifyDefaultWaitTimeS = 27 * 68;

// Plans the chunk that starts at chunk_offset. A chunk never crosses max_desc: the chunk that lands on the
// boundary carries the fence and restarts dispatched_desc, otherwise the count carries over to the next chunk or
// transfer. A pooled final chunk leaves its completion-flag read counted for the next batch.
ChunkPlan PlanChunk(uint32_t list_num, uint32_t chunk_offset, uint32_t max_desc, bool pooled_completion,
                    uint32_t &dispatched_desc) {
  ChunkPlan plan;
  const uint32_t remaining = list_num - chunk_offset;
  const uint32_t budget = (dispatched_desc < max_desc) ? (max_desc - dispatched_desc) : 0U;
  plan.list_num = std::min(kMaxKernelBatchSize, remaining);
  if (budget > 0U) {
    plan.list_num = std::min(plan.list_num, budget);
  }
  plan.last_chunk = (chunk_offset + plan.list_num == list_num);
  const bool pooled_final = pooled_completion && plan.last_chunk;
  // Every remote-flag read occupies a queue slot. At the batch boundary the kernel of a pooled final chunk
  // reads the remote flag twice, into the slot primitive and then into the completion flag, so both reads
  // count towards the boundary.
  const uint32_t flag_extra = pooled_final ? 2U : 0U;
  const bool at_boundary = (budget == 0U) || (dispatched_desc + plan.list_num + flag_extra >= max_desc);
  plan.at_boundary = at_boundary;
  if (at_boundary) {
    plan.wait = WaitKind::kSlotWaitAndReset;
    // The fence waits for the slot primitive only. The read into the completion flag comes after it and is not
    // guaranteed to have completed when the fence returns, so it counts towards the next batch. The count stays
    // with the channel when its slot goes back to the pool: a transfer that continues on another slot then starts
    // with a budget that is one short.
    dispatched_desc = pooled_final ? 1U : 0U;
  } else if (plan.last_chunk && !pooled_final) {
    // Non-pooled completion: wait on the slot primitive before the D2H done-flag copy is published.
    plan.wait = WaitKind::kSlotWaitAndReset;
    dispatched_desc = 0U;
  } else {
    // Below the boundary: no fence. Count the descriptors and, for a pooled final chunk, the remote-flag read.
    dispatched_desc += plan.list_num + (plan.last_chunk ? 1U : 0U);
  }
  return plan;
}

// Number of kernels that LaunchDeviceChunkedKernels uses for a transfer, given how many descriptors were already
// dispatched since the last fence. Every kernel takes as many descriptors as fit into the rest of the current
// logical batch and into one kernel argument package; the chunk that lands on the batch size carries the fence and
// restarts the count. A pooled final chunk below the boundary also contributes its remote-flag read to the count,
// but it is the last chunk of the transfer, so it never changes the kernel count.
uint32_t CountKernels(uint32_t list_num, uint32_t batch_size, uint32_t dispatched) {
  uint32_t count = 0U;
  uint32_t chunk_offset = 0U;
  while (chunk_offset < list_num) {
    chunk_offset += PlanChunk(list_num, chunk_offset, batch_size, false, dispatched).list_num;
    ++count;
  }
  return count;
}

// The status query does not switch context, so a runtime call that returns the resources of a transfer switches to
// the context of the slot stream on its own.
void EmplaceSlotContextGuard(std::optional<hixl::TemporaryRtContext> &guard, aclrtContext slot_ctx) {
  if (!guard.has_value() && (slot_ctx != nullptr)) {
    guard.emplace(slot_ctx);
  }
}
}  // namespace

HcommDeviceChannel::HcommDeviceChannel(Endpoint &local_endpoint) : HcommChannel(local_endpoint) {}

HcommDeviceChannel::~HcommDeviceChannel() {
  (void)Destroy();
}

Status HcommDeviceChannel::Initialize(const ChannelContext &ctx) {
  HIXL_CHK_STATUS_RET(HcommChannel::Initialize(ctx), "[Channel] Base Initialize failed");
  // The kernel argument pool belongs to the TransferPool of the device and is shared by every channel on it.
  // The device data plane launches kernel arguments through it, so a channel must have one.
  HIXL_CHECK_NOTNULL(ctx_.args_pool, "[HcommDeviceChannel] kernel args pool is null. device_id=%d", ctx_.device_id);
  // HCCS keeps the legacy notify-record + D2H completion. Non-HCCS device channels use a pooled,
  // host-visible completion flag that the kernel fills by reading the peer's builtin const-1 flag.
  use_pooled_flag_ = !UseNotifyRecord() && ctx_.args_pool->FlagsEnabled();
  if (use_pooled_flag_) {
    const Status reg_ret = RegisterPooledFlagBlock();
    if (reg_ret != SUCCESS) {
      if (!ctx_.args_pool->AllowsSpill()) {
        HIXL_LOGE(reg_ret, "[HcommDeviceChannel] Failed to register pooled flag block. device_id=%d", ctx_.device_id);
        return reg_ret;
      }
      HIXL_LOGW(
          "[HcommDeviceChannel] Failed to register pooled flag block (ret=%u), falling back to legacy completion flag. "
          "device_id=%d",
          static_cast<uint32_t>(reg_ret), ctx_.device_id);
      UnregisterPooledFlagBlock();
      use_pooled_flag_ = false;
    }
  }
  return InitNotifyResources();
}

Status HcommDeviceChannel::SetRemoteMemInfo(const CommMem &trans_flag) {
  HIXL_CHK_STATUS_RET(HcommChannel::SetRemoteMemInfo(trans_flag),
                      "[Channel] Base SetRemoteMemInfo failed, device_id=%d", ctx_.device_id);
  // A new import may carry a different builtin flag address, so drop the cached one and re-resolve.
  // The client clears its remote mem info before every import, which the channel cannot observe.
  device_remote_flag_inited_ = false;
  device_remote_flag_addr_ = nullptr;
  return EnsureDeviceRemoteFlagInited();
}

aclrtContext HcommDeviceChannel::GetTransferPoolContext() const {
  if (ctx_.device_id < 0) {
    return nullptr;
  }
  auto *pool = TransferPool::GetInstance(ctx_.device_id);
  return (pool != nullptr) ? pool->GetContext() : nullptr;
}

Status HcommDeviceChannel::DoDisconnect() {
  // The link is going away, so the kernels already issued for it are abandoned together with their handles.
  AbortAllPendingDeviceHandles();
  CleanupActiveSlot();
  const Status ret = HcommChannel::DoDisconnect();
  if (ret == SUCCESS) {
    ReturnQuarantinedKernelArgs(GetTransferPoolContext());
  }
  return ret;
}

Status HcommDeviceChannel::Destroy() {
  AbortAllPendingDeviceHandles();
  ReleaseDeviceResources();
  // The active slot is torn down by now, so no kernel can still read buffers parked by a failed abort. Its
  // context may be gone as well, so the runtime calls run in the context of the TransferPool instead.
  ReturnQuarantinedKernelArgs(GetTransferPoolContext());
  return HcommChannel::Destroy();
}

Status HcommDeviceChannel::RegisterNotifyMemForAllSlots(const std::vector<TransferPool::SlotHandle> &slots) {
  notify_mem_handles_.clear();
  notify_mem_handles_.resize(slots.size());
  for (size_t i = 0U; i < slots.size(); ++i) {
    HIXL_CHK_BOOL_RET_STATUS(slots[i].notify_addr != 0U && slots[i].notify_len != 0U, FAILED,
                             "[HcommDeviceChannel] Invalid notify address for slot %zu, addr=0x%llx, len=%u bytes, "
                             "expect addr != 0 and len > 0 bytes",
                             i, static_cast<unsigned long long>(slots[i].notify_addr), slots[i].notify_len);
    CommMem mem{};
    mem.type = COMM_MEM_TYPE_DEVICE;
    mem.addr = reinterpret_cast<void *>(static_cast<uintptr_t>(slots[i].notify_addr));
    mem.size = slots[i].notify_len;
    HIXL_CHK_STATUS_RET(local_endpoint_.RegisterMem(nullptr, mem, notify_mem_handles_[i]),
                        "[HcommDeviceChannel] Register notify mem failed for slot %zu, addr=0x%llx, len=%u bytes", i,
                        static_cast<unsigned long long>(slots[i].notify_addr), slots[i].notify_len);
  }
  return SUCCESS;
}

Status HcommDeviceChannel::RegisterFlagBlock(TransferPool &pool) {
  if (flag_mem_handle_ != nullptr) {
    return SUCCESS;
  }
  std::vector<TransferPool::SlotHandle> slots;
  HIXL_CHK_STATUS_RET(pool.GetAllSlots(slots),
                      "[HcommDeviceChannel] get slots for flag block registration failed. device_id=%d",
                      ctx_.device_id);
  HIXL_CHK_BOOL_RET_STATUS(!slots.empty(), FAILED,
                           "[HcommDeviceChannel] No slots for flag block registration, slots_num=%zu, expect > 0, "
                           "device_id=%d",
                           slots.size(), ctx_.device_id);
  void *flag_base = reinterpret_cast<void *>(static_cast<uintptr_t>(slots.front().flag_dev_addr));
  const uint64_t flag_size = static_cast<uint64_t>(slots.size()) * sizeof(uint64_t);
  CommMem mem{};
  mem.type = COMM_MEM_TYPE_DEVICE;
  mem.addr = flag_base;
  mem.size = flag_size;
  HIXL_CHK_STATUS_RET(local_endpoint_.RegisterMem(nullptr, mem, flag_mem_handle_),
                      "[HcommDeviceChannel] register flag block failed. addr=%p size=%llu bytes devId=%d", flag_base,
                      static_cast<unsigned long long>(flag_size), ctx_.device_id);
  HIXL_LOGI("[HcommDeviceChannel] flag block registered. addr=%p size=%llu bytes devId=%d", flag_base,
            static_cast<unsigned long long>(flag_size), ctx_.device_id);
  return SUCCESS;
}

Status HcommDeviceChannel::InitRdmaNotifyResources(bool register_notify_mem) {
  auto *pool = TransferPool::GetInstance(ctx_.device_id);
  HIXL_CHECK_NOTNULL(pool, "[HcommDeviceChannel] InitRdmaNotifyResources TransferPool is null, device_id=%d",
                     ctx_.device_id);
  use_value_wait_ = pool->IsHostExceptionEnabled();
  if (use_value_wait_) {
    return RegisterFlagBlock(*pool);
  }
  HIXL_CHK_STATUS_RET(pool->ResolveNotifyAddr(), "[HcommDeviceChannel] TransferPool ResolveNotifyAddr failed. devId=%d",
                      ctx_.device_id);
  if (!register_notify_mem) {
    return SUCCESS;
  }
  std::vector<TransferPool::SlotHandle> all_slots;
  HIXL_CHK_STATUS_RET(pool->GetAllSlots(all_slots), "[HcommDeviceChannel] TransferPool GetAllSlots failed. devId=%d",
                      ctx_.device_id);
  return RegisterNotifyMemForAllSlots(all_slots);
}

Status PcieDeviceChannel::CheckTransferSupported(bool is_get) const {
  if (is_get) {
    return SUCCESS;
  }
  HIXL_LOGE(UNSUPPORTED, "[PcieDeviceChannel] PCIe only supports read transfer, reject write");
  return UNSUPPORTED;
}

Status RoceDeviceChannel::InitNotifyResources() {
  return InitRdmaNotifyResources(false);
}

Status UbDeviceChannel::InitNotifyResources() {
  return InitRdmaNotifyResources(true);
}

Status HcommDeviceChannel::EnsureDeviceRemoteFlagInited() {
  if (device_remote_flag_inited_) {
    return SUCCESS;
  }
  // The client passes the builtin flag registered by the peer. A missing flag stays uninitialized so
  // PrepareDeviceRemoteFlagAndKernel reports it at transfer time.
  const CommMem &mem = remote_trans_flag_;
  if (mem.addr == nullptr) {
    HIXL_LOGD("[HcommDeviceChannel] builtin remote_flag addr is null, skip initialization");
    return SUCCESS;
  }

  if (mem.size < static_cast<uint64_t>(sizeof(uint64_t))) {
    HIXL_LOGD("[HcommDeviceChannel] builtin remote_flag size too small, size=%" PRIu64
              " bytes, expect >= %zu bytes, skip initialization",
              mem.size, sizeof(uint64_t));
    return SUCCESS;
  }

  device_remote_flag_addr_ = mem.addr;
  device_remote_flag_inited_ = true;

  HIXL_LOGI("[HcommDeviceChannel] builtin remote_flag ready, addr=%p, u64=%p, size=%" PRIu64 " bytes", mem.addr,
            device_remote_flag_addr_, mem.size);
  return SUCCESS;
}

Status HcommDeviceChannel::ReleaseDevCompleteHandle(DeviceCompleteHandle *handle) {
  if (handle == nullptr) {
    return SUCCESS;
  }
  HIXL_LOGD("[HcommDeviceChannel] ReleaseDevCompleteHandle start, magic=0x%X", handle->magic);
  if (handle->magic != kDeviceCompleteMagic) {
    HIXL_LOGE(PARAM_INVALID, "[HcommDeviceChannel] ReleaseDevCompleteHandle bad magic=0x%X, expect=0x%X", handle->magic,
              kDeviceCompleteMagic);
    return PARAM_INVALID;
  }
  (void)pending_device_handles_.erase(handle);

  // A failed or timed-out kernel may still be reading its arguments, so the kernel argument buffers go back
  // to the pool only once no kernel can run on the slot stream any more.
  const int32_t device_id = (handle->shared_slot != nullptr) ? handle->shared_slot->device_id : -1;
  std::vector<TransferKernelArgsBuffer> kernel_args = std::move(handle->kernel_args);
  handle->kernel_args.clear();

  std::shared_ptr<TransferPool::SlotHandle> slot_ref = std::move(handle->shared_slot);
  const int32_t slot_index = (slot_ref != nullptr) ? static_cast<int32_t>(slot_ref->slot_index) : -1;
  const aclrtContext slot_ctx = (slot_ref != nullptr) ? slot_ref->ctx : nullptr;
  // Once the channel has failed, the kernels of every handle on the slot stream are obsolete, so stop the
  // stream at the first release instead of waiting for the slot teardown. This also keeps a failed or timed-out
  // kernel from reading kernel argument buffers that the next transfer could otherwise reuse.
  bool stream_stopped = true;
  if ((slot_ref != nullptr) && (transfer_failure_latched_ || abort_active_slot_)) {
    auto *shared_pool = TransferPool::GetInstance(slot_ref->device_id);
    stream_stopped = (shared_pool != nullptr) && (shared_pool->AbortSlotStream(*slot_ref) == SUCCESS);
  }
  // Release the kernel args and the completion flag while slot_ctx is still alive: both switch to slot_ctx
  // (via SlotContextGuard) to free host memory / temporary buffers. ReleaseSharedSlotRef must stay last
  // because, on the last handle reference of a failed transfer, it aborts the slot and destroys slot_ctx
  // (aclrtDestroyContext); releasing the args/flag after that would switch to a destroyed context.
  ReleaseKernelArgs(kernel_args, device_id, slot_index, stream_stopped, slot_ctx);

  ReleaseCompletionFlag(handle, stream_stopped, slot_ctx);

  ReleaseSharedSlotRef(slot_ref);

  handle->magic = 0U;
  delete handle;
  HIXL_LOGD("[HcommDeviceChannel] ReleaseDevCompleteHandle end");
  return SUCCESS;
}

void HcommDeviceChannel::ReturnQuarantinedKernelArgs(aclrtContext slot_ctx) {
  // Kernel arguments and pooled completion flags of failed handles whose slot stream could not be aborted
  // stay here until no kernel can run on that stream any more.
  if (ctx_.args_pool != nullptr) {
    ReleaseBuffers(quarantined_kernel_args_, slot_ctx);
    for (const uint32_t flag_index : quarantined_flags_) {
      ctx_.args_pool->ReleaseFlag(flag_index);
    }
  }
  quarantined_kernel_args_.clear();
  quarantined_flags_.clear();
}

// Returns kernel argument buffers to the pool. A pooled slot only touches the bitmap, while a temporary buffer is
// freed through the runtime in the context of the slot stream; the context is switched to once for all of them.
void HcommDeviceChannel::ReleaseBuffers(std::vector<TransferKernelArgsBuffer> &buffers, aclrtContext slot_ctx) const {
  std::optional<hixl::TemporaryRtContext> ctx_guard;
  for (auto &args : buffers) {
    if (args.IsTemporary()) {
      EmplaceSlotContextGuard(ctx_guard, slot_ctx);
    }
    ctx_.args_pool->Release(args);
  }
}

Status HcommDeviceChannel::AcquireSharedSlot(std::shared_ptr<TransferPool::SlotHandle> &slot_out) {
  if (active_slot_ != nullptr) {
    const long ref_before = active_slot_.use_count();
    slot_out = active_slot_;
    HIXL_LOGI("[HcommDeviceChannel] Reusing active slot. slot_index=%u ref_before=%ld ref_after=%ld",
              active_slot_->slot_index, ref_before, active_slot_.use_count());
    return SUCCESS;
  }

  TransferPool::SlotHandle new_slot{};
  auto *pool = TransferPool::GetInstance(ctx_.device_id);
  HIXL_CHECK_NOTNULL(pool, "[HcommDeviceChannel] AcquireSharedSlot TransferPool is null, device_id=%d", ctx_.device_id);
  const Status slot_ret = pool->Acquire(&new_slot);
  if (slot_ret == RESOURCE_EXHAUSTED) {
    return slot_ret;  // The pool is full; the caller retries.
  }
  HIXL_CHK_STATUS_RET(slot_ret, "[HcommDeviceChannel] Acquire slot from pool failed, device_id=%d", ctx_.device_id);
  active_slot_ = std::make_shared<TransferPool::SlotHandle>(new_slot);
  slot_out = active_slot_;
  HIXL_LOGI("[HcommDeviceChannel] Acquired new slot. slot_index=%u ref_count=%ld", new_slot.slot_index,
            active_slot_.use_count());
  return SUCCESS;
}

void HcommDeviceChannel::ReleaseSharedSlotRef(std::shared_ptr<TransferPool::SlotHandle> &slot_ref) {
  if (slot_ref == nullptr) {
    return;
  }
  if (active_slot_ == nullptr || active_slot_ != slot_ref) {
    slot_ref.reset();
    return;
  }

  const uint32_t slot_index = active_slot_->slot_index;
  const long ref_before = active_slot_.use_count();
  slot_ref.reset();
  HIXL_LOGI("[HcommDeviceChannel] ReleaseSharedSlotRef. slot_index=%u ref_before=%ld ref_after=%ld", slot_index,
            ref_before, active_slot_.use_count());
  if (active_slot_.use_count() == 1) {
    if (active_slot_->err_flag_host_addr != nullptr) {
      __atomic_store_n(active_slot_->err_flag_host_addr, 0U, __ATOMIC_RELEASE);
    }
    auto *pool = TransferPool::GetInstance(active_slot_->device_id);
    if (pool != nullptr) {
      if (transfer_failure_latched_ || abort_active_slot_) {
        pool->Abort(*active_slot_);
        HIXL_LOGI("[HcommDeviceChannel] Aborted slot on last ref. slot_index=%u", slot_index);
      } else {
        // Every completed non-aborted path leaves slot->flag_dev_addr at 0 before the next user of this slot
        // runs on the same FIFO stream (untouched below boundary, or reset by WaitAndReset on slot->stream).
        pool->Release(*active_slot_, false);
        HIXL_LOGI("[HcommDeviceChannel] Released slot to pool. slot_index=%u", slot_index);
      }
    }
    abort_active_slot_ = false;
    active_slot_.reset();
  }
}

void HcommDeviceChannel::CleanupActiveSlot() {
  if (active_slot_ != nullptr) {
    auto *abort_pool = TransferPool::GetInstance(active_slot_->device_id);
    if (abort_pool != nullptr) {
      abort_pool->Abort(*active_slot_);
    }
    HIXL_LOGI("[HcommDeviceChannel] Aborted active slot. slot_index=%u", active_slot_->slot_index);
    active_slot_.reset();
  }
  abort_active_slot_ = false;
  // The slot stream has been torn down, so its queued descriptors are gone.
  dispatched_desc_ = 0U;
}

Status HcommDeviceChannel::ValidateDeviceInputs(uint32_t list_num, const HixlOneSideOpDesc *desc_list) const {
  HIXL_CHK_BOOL_RET_STATUS(list_num > 0U, PARAM_INVALID, "[Channel] list_num must be > 0, list_num=%u", list_num);
  HIXL_CHECK_NOTNULL(desc_list, "[HcommDeviceChannel] ValidateDeviceInputs desc_list is null");
  return SUCCESS;
}

Status HcommDeviceChannel::PrepareDeviceRemoteFlagAndKernel(void *&remote_flag) const {
  HIXL_LOGD("[HcommDeviceChannel] PrepareDeviceRemoteFlagAndKernel start");
  remote_flag = device_remote_flag_addr_;
  HIXL_CHECK_NOTNULL(remote_flag, "[HcommDeviceChannel] remote_flag is nullptr");
  HIXL_LOGD("[HcommDeviceChannel] PrepareDeviceRemoteFlagAndKernel end, remote_flag=%p", remote_flag);
  return SUCCESS;
}

Status HcommDeviceChannel::AllocateHostFlag(void *&host_flag) const {
  host_flag = nullptr;
  HIXL_CHK_ACL_RET(aclrtMallocHost(&host_flag, sizeof(uint64_t)),
                   "[HcommDeviceChannel] aclrtMallocHost host_flag failed, size=%zu bytes", sizeof(uint64_t));
  *(static_cast<uint64_t *>(host_flag)) = kDeviceFlagInitValue;
  return SUCCESS;
}

Status HcommDeviceChannel::AcquireCompletionFlag(void *&host_flag, uint32_t &flag_index, bool &pooled_flag) const {
  host_flag = nullptr;
  flag_index = 0xFFFFFFFFU;
  pooled_flag = false;
  if (!use_pooled_flag_) {
    return AllocateHostFlag(host_flag);
  }
  const Status flag_ret = ctx_.args_pool->AcquireFlag(flag_index);
  if (flag_ret == RESOURCE_EXHAUSTED) {
    if (ctx_.args_pool->AllowsSpill()) {
      return AllocateHostFlag(host_flag);
    }
    return flag_ret;  // The strict flag pool is full; the caller retries.
  }
  HIXL_CHK_STATUS_RET(flag_ret, "[HcommDeviceChannel] Acquire pooled completion flag failed, device_id=%d",
                      ctx_.device_id);
  host_flag = ctx_.args_pool->FlagHostPtr(flag_index);
  HIXL_CHECK_NOTNULL(host_flag, "[HcommDeviceChannel] pooled completion flag host ptr is null. index=%u", flag_index);
  pooled_flag = true;
  return SUCCESS;
}

void HcommDeviceChannel::ReleaseCompletionFlag(DeviceCompleteHandle *handle, bool stream_stopped,
                                               aclrtContext slot_ctx) {
  if ((handle == nullptr) || (handle->host_flag == nullptr)) {
    return;
  }
  if (handle->pooled_flag && (ctx_.args_pool != nullptr)) {
    // The kernels of a failed transfer write their completion mark into this flag. While the slot stream is
    // still running they could do so after the flag was handed to a new transfer, which would then look
    // finished; the flag goes back only once the stream is stopped.
    if (stream_stopped) {
      ctx_.args_pool->ReleaseFlag(handle->flag_index);
    } else {
      quarantined_flags_.push_back(handle->flag_index);
    }
  } else {
    std::optional<hixl::TemporaryRtContext> ctx_guard;
    EmplaceSlotContextGuard(ctx_guard, slot_ctx);
    HIXL_CHK_ACL(aclrtFreeHost(handle->host_flag),
                 "[HcommDeviceChannel] aclrtFreeHost completion flag failed, host_flag=%p, device_id=%d",
                 handle->host_flag, ctx_.device_id);
  }
  handle->host_flag = nullptr;
  handle->pooled_flag = false;
}

void HcommDeviceChannel::ReleaseKernelArgs(std::vector<TransferKernelArgsBuffer> &kernel_args, int32_t device_id,
                                           int32_t slot_index, bool stream_stopped, aclrtContext slot_ctx) {
  auto *args_pool = ctx_.args_pool;
  if (!stream_stopped) {
    if (!kernel_args.empty()) {
      // The stream may still run the kernels of these buffers. Keep them out of the pool until a later
      // release confirms the stream is stopped or the slot is torn down.
      HIXL_LOGE(FAILED,
                "[HcommDeviceChannel] slot stream not stopped, quarantine %zu kernel argument buffers. device_id=%d "
                "slot=%d",
                kernel_args.size(), device_id, slot_index);
    }
    for (auto &args : kernel_args) {
      quarantined_kernel_args_.push_back(std::move(args));
    }
  } else if (args_pool != nullptr) {
    ReleaseBuffers(kernel_args, slot_ctx);
    // Buffers parked by an earlier failed abort belong to the same slot stream, which is stopped now.
    ReturnQuarantinedKernelArgs(slot_ctx);
  }
  kernel_args.clear();
}

Status HcommDeviceChannel::ReserveKernelArgs(const DeviceCompleteHandle &handle, uint32_t list_num, uint32_t batch_size,
                                             std::vector<TransferKernelArgsBuffer> &reserved) const {
  reserved.clear();
  auto *pool = ctx_.args_pool;
  HIXL_CHECK_NOTNULL(pool, "[HcommDeviceChannel] kernel args pool is null for device=%d",
                     handle.shared_slot->device_id);
  // Claiming every slot of the transfer before the first kernel is launched makes a shortage surface while
  // nothing of the transfer is on the stream, so the caller gets a plain RESOURCE_EXHAUSTED and the slot of other
  // transfers is left alone. When spilling is allowed, shortages fall back to runtime allocation without failing.
  if (!pool->IsStrictLimit()) {
    return SUCCESS;
  }
  return pool->AcquireSlots(CountKernels(list_num, batch_size, dispatched_desc_), reserved);
}

Status HcommDeviceChannel::LaunchDeviceChunkedKernels(bool is_get, DeviceCompleteHandle &handle, uint32_t list_num,
                                                      const HixlOneSideOpDesc *desc_list, uint32_t &launched_count) {
  launched_count = 0U;
  const uint32_t batch_size = ctx_.configurable_transfer_supported ? ctx_.global_config->MaxTransferCountPerBatch()
                                                                   : kDefaultMaxTransferCountPerBatch;
  const uint32_t max_desc = (batch_size == 0U) ? kDefaultMaxTransferCountPerBatch : batch_size;
  std::vector<TransferKernelArgsBuffer> reserved;
  const Status reserve_ret = ReserveKernelArgs(handle, list_num, max_desc, reserved);
  if (reserve_ret == RESOURCE_EXHAUSTED) {
    return reserve_ret;  // The pool is full; the caller retries.
  }
  HIXL_CHK_STATUS_RET(reserve_ret,
                      "[HcommDeviceChannel] Reserve kernel args failed, list_num=%u, slot=%u, device_id=%d", list_num,
                      handle.shared_slot->slot_index, handle.shared_slot->device_id);
  // Slots that are reserved but not launched when this function returns early go back through the handle, which
  // releases them together with the kernel arguments.
  HIXL_DISMISSABLE_GUARD(reserved_guard, ([&handle, &reserved]() {
                           for (auto &args_buffer : reserved) {
                             handle.kernel_args.push_back(std::move(args_buffer));
                           }
                           reserved.clear();
                         }));
  uint32_t chunk_offset = 0U;
  uint32_t chunk_idx = 0U;
  while (chunk_offset < list_num) {
    uint32_t next_dispatched = dispatched_desc_;
    const ChunkPlan chunk =
        PlanChunk(list_num, chunk_offset, max_desc, use_pooled_flag_ && handle.pooled_flag, next_dispatched);
    TransferKernelArgsBuffer *reserved_slot = reserved.empty() ? nullptr : &reserved.back();
    bool kernel_launched = false;
    const Status chunk_ret =
        LaunchDeviceChunk(is_get, handle, desc_list + chunk_offset, chunk, reserved_slot, kernel_launched);
    // A chunk that failed after its kernel reached the stream still counts, so the caller aborts the slot.
    if (kernel_launched) {
      dispatched_desc_ = next_dispatched;
      ++launched_count;
    }
    PopReservedSlot(reserved, chunk_ret);
    if (chunk_ret == RESOURCE_EXHAUSTED) {
      return chunk_ret;  // The pool is full; the caller retries.
    }
    HIXL_CHK_STATUS_RET(chunk_ret, "[HcommDeviceChannel] LaunchDeviceKernel failed, chunk_idx=%u, list_num=%u, slot=%u",
                        chunk_idx, list_num, handle.shared_slot->slot_index);
    chunk_offset += chunk.list_num;
    ++chunk_idx;
  }
  return SUCCESS;
}

Status HcommDeviceChannel::LaunchDeviceChunk(bool is_get, DeviceCompleteHandle &handle, const HixlOneSideOpDesc *descs,
                                             const ChunkPlan &chunk, TransferKernelArgsBuffer *reserved_slot,
                                             bool &kernel_launched) const {
  kernel_launched = false;
  auto *pool = ctx_.args_pool;
  HIXL_CHECK_NOTNULL(pool, "[HcommDeviceChannel] kernel args pool is null for device=%d",
                     handle.shared_slot->device_id);

  HixlOneSideOpParam param{};
  HIXL_CHK_STATUS_RET(BuildDeviceChunkParam(handle, chunk.list_num, chunk.last_chunk, chunk.at_boundary, param),
                      "[HcommDeviceChannel] BuildDeviceChunkParam failed, list_num=%u, slot=%u", chunk.list_num,
                      handle.shared_slot->slot_index);
  TransferKernelArgsBuffer args_buffer;
  void *param_dev_addr = nullptr;
  if (reserved_slot != nullptr) {
    HIXL_CHK_STATUS_RET(pool->FillReservedSlot(*reserved_slot, descs, chunk.list_num, param, param_dev_addr),
                        "[HcommDeviceChannel] Fill reserved kernel args failed, list_num=%u, slot=%u", chunk.list_num,
                        handle.shared_slot->slot_index);
    args_buffer = std::move(*reserved_slot);
  } else {
    const Status args_ret =
        pool->Acquire(descs, chunk.list_num, param, args_buffer, param_dev_addr, handle.shared_slot->stream);
    if (args_ret == RESOURCE_EXHAUSTED) {
      return args_ret;  // The pool is full; the caller retries.
    }
    HIXL_CHK_STATUS_RET(args_ret, "[HcommDeviceChannel] Acquire kernel args failed, list_num=%u, slot=%u",
                        chunk.list_num, handle.shared_slot->slot_index);
  }
  handle.kernel_args.push_back(std::move(args_buffer));
  // Everything below may fail after the kernel reached the stream, so the caller has to treat the slot as live.
  kernel_launched = true;
  return LaunchDeviceKernel(is_get, handle, param, param_dev_addr, chunk.wait);
}

// Drops the reserved slot of a chunk. A chunk can fail before it takes over its reserved slot (building the
// param, for example); the slot is then neither in reserved nor among the kernel arguments of the handle, so it
// goes back here. Release is a no-op once the slot was taken over or already returned, so it never goes back twice.
void HcommDeviceChannel::PopReservedSlot(std::vector<TransferKernelArgsBuffer> &reserved, Status chunk_ret) const {
  if (reserved.empty()) {
    return;
  }
  if (chunk_ret != SUCCESS) {
    ctx_.args_pool->Release(reserved.back());
  }
  reserved.pop_back();
}

Status HcommDeviceChannel::BuildDeviceChunkParam(DeviceCompleteHandle &handle, uint32_t chunk_list_num,
                                                 bool final_chunk, bool at_boundary, HixlOneSideOpParam &param) const {
  param.thread = handle.shared_slot->thread;
  param.channel = static_cast<uint64_t>(GetHandle());
  param.list_num = chunk_list_num;
  // op_desc_list_addr is filled by TransferKernelArgsPool when it copies the descriptors.
  if (final_chunk || at_boundary) {
    void *remote_flag = nullptr;
    HIXL_CHK_STATUS_RET(PrepareDeviceRemoteFlagAndKernel(remote_flag),
                        "[HcommDeviceChannel] PrepareDeviceRemoteFlagAndKernel failed, list_num=%u, slot=%u",
                        chunk_list_num, handle.shared_slot->slot_index);
    param.remote_flag_addr = PtrToValue(remote_flag);
    // Non-HCCS final chunk: the kernel RDMA-reads the peer's const-1 flag into the host-visible pooled flag,
    // which the host polls directly. Below the batch boundary that is the only flag operation, so there is no
    // device-side wait and no D2H copy.
    const bool pooled_final = use_pooled_flag_ && final_chunk && handle.pooled_flag;
    if (pooled_final) {
      param.host_flag_addr = handle.local_flag_dev;
    }
    if (!pooled_final || at_boundary) {
      // At the batch boundary the kernel writes the slot primitive before the completion flag, and the fence
      // waits on the slot primitive and resets it.
      if (!use_value_wait_) {
        // HCCS records the notify; legacy RDMA reads into the local notify address, the same read that a chunk
        // of the non-pooled path makes at the batch boundary. The length is the one of the local notify record
        // and of its registered memory: 4 bytes on Gen1 and Gen2 SoCs, the runtime-reported length otherwise.
        param.local_flag_addr = handle.shared_slot->notify_addr;
        param.flag_size = handle.shared_slot->notify_len;
        param.notify_id = handle.shared_slot->notify_id;
      } else {
        // 非 HCCS device：device kernel 对远端 flag 做 RDMA-read，写入本 slot 的 pool flag。
        param.local_flag_addr = handle.shared_slot->flag_dev_addr;
        param.flag_size = static_cast<uint32_t>(sizeof(uint64_t));
        param.notify_id = 0;
      }
    }
  } else {
    param.remote_flag_addr = 0;
    param.local_flag_addr = 0;
    param.flag_size = 0;
    param.notify_id = 0;
  }
  if (UseNotifyRecord()) {
    param.use_notify_record = 1;
  }
  return SUCCESS;
}

Status NotifyWait::WaitAndReset(const TransferPool::SlotHandle &slot, aclrtStream stream) const {
  HIXL_CHK_ACL_RET(aclrtWaitAndResetNotify(slot.notify, stream, kCustomTimeoutMs),
                   "[NotifyWait] aclrtWaitAndResetNotify failed, slot=%u, notify_id=%u, timeout=%u ms", slot.slot_index,
                   slot.notify_id, kCustomTimeoutMs);
  return SUCCESS;
}

Status ValueWait::WaitAndReset(const TransferPool::SlotHandle &slot, aclrtStream stream) const {
  HIXL_CHK_BOOL_RET_STATUS(slot.flag_dev_addr != 0U, FAILED,
                           "[ValueWait] flag address is null, slot=%u, expect flag_dev_addr != 0", slot.slot_index);
  // wait/write 按顺序入队。同步路径等待 stream 完成，异步路径通过随后入队的 D2H 拷贝发布完成状态。
  void *addr = reinterpret_cast<void *>(static_cast<uintptr_t>(slot.flag_dev_addr));
  HIXL_CHK_ACL_RET(aclrtValueWait(addr, kDeviceFlagDoneValue, 0U, stream),
                   "[ValueWait] aclrtValueWait failed, slot=%u, expect value=%" PRIu64, slot.slot_index,
                   kDeviceFlagDoneValue);
  HIXL_CHK_ACL_RET(aclrtValueWrite(addr, 0U, 0U, stream), "[ValueWait] aclrtValueWrite failed, slot=%u, value=0",
                   slot.slot_index);
  return SUCCESS;
}

Status HcommDeviceChannel::LaunchDeviceKernel(bool is_get, DeviceCompleteHandle &handle,
                                              const HixlOneSideOpParam &param, void *param_dev_addr,
                                              WaitKind wait) const {
  const char *kernel_name = is_get ? kDeviceFuncGet : kDeviceFuncPut;
  HIXL_CHECK_NOTNULL(handle.shared_slot.get(), "[HcommDeviceChannel] LaunchDeviceKernel shared_slot is null");
  HIXL_CHECK_NOTNULL(param_dev_addr, "[HcommDeviceChannel] kernel=%s param_dev_addr is null", kernel_name);
  const ThreadHandle thread = handle.shared_slot->thread;
  auto *pool = TransferPool::GetInstance(handle.shared_slot->device_id);
  HIXL_CHECK_NOTNULL(pool, "[HcommDeviceChannel] TransferPool is null for device=%d", handle.shared_slot->device_id);
  aclrtFuncHandle funcHandle = pool->GetDeviceKernelFunc(is_get);
  HIXL_CHECK_NOTNULL(funcHandle, "[HcommDeviceChannel] func is null for %s", kernel_name);
  constexpr uint32_t block_dim = 1U;

  aclrtLaunchKernelCfg cfg;
  aclrtLaunchKernelAttr attr;
  attr.id = ACL_RT_LAUNCH_KERNEL_ATTR_TIMEOUT;
  attr.value.timeout = kNotifyDefaultWaitTimeS;
  cfg.numAttrs = 1;
  cfg.attrs = &attr;

  // The kernel argument package already lives in device memory (pooled or temporary), so launch v2 skips
  // the runtime arg marshalling that aclrtKernelArgsInit/Append/Finalize performs per kernel.
  HIXL_CHK_ACL_RET(aclrtLaunchKernelV2(funcHandle, block_dim, param_dev_addr, sizeof(HixlOneSideOpParam), &cfg,
                                       handle.shared_slot->stream),
                   "[HcommDeviceChannel] aclrtLaunchKernelV2 failed, kernel=%s, slot=%u, thread=%" PRIu64
                   ", list_num=%u",
                   kernel_name, handle.shared_slot->slot_index, static_cast<uint64_t>(thread), param.list_num);
  handle.shared_slot->launched_tasks += param.list_num;
  // The primitive of the channel decides how a slot is waited for.
  static const NotifyWait kNotifyWait;
  static const ValueWait kValueWait;
  const CompletionWait &completion = use_value_wait_ ? static_cast<const CompletionWait &>(kValueWait)
                                                     : static_cast<const CompletionWait &>(kNotifyWait);
  if (wait == WaitKind::kSlotWaitAndReset) {
    HIXL_CHK_STATUS_RET(completion.WaitAndReset(*handle.shared_slot, handle.shared_slot->stream),
                        "[HcommDeviceChannel] Completion wait failed, kernel=%s, slot=%u, thread=%" PRIu64, kernel_name,
                        handle.shared_slot->slot_index, static_cast<uint64_t>(thread));
  }
  return SUCCESS;
}

Status HcommDeviceChannel::LaunchAndCopyDoneFlag(bool is_get, DeviceCompleteHandle &handle, uint32_t list_num,
                                                 const HixlOneSideOpDesc *desc_list) {
  // The caller's handle guard is the only return. Kernels that already reached the stream keep running after a
  // failure, so mark the slot before that guard releases it; a failure before the first kernel leaves the slot
  // untouched.
  uint32_t launched_count = 0U;
  const Status launch_ret = LaunchDeviceChunkedKernels(is_get, handle, list_num, desc_list, launched_count);
  if ((launch_ret != SUCCESS) && (launched_count > 0U)) {
    abort_active_slot_ = true;
  }
  if (launch_ret == RESOURCE_EXHAUSTED) {
    return launch_ret;  // The pool is full; the caller retries.
  }
  HIXL_CHK_STATUS_RET(launch_ret,
                      "[HcommDeviceChannel] LaunchDeviceChunkedKernels failed, is_get=%d, list_num=%u, slot=%u, "
                      "thread=%" PRIu64,
                      static_cast<int32_t>(is_get), list_num, handle.shared_slot->slot_index,
                      static_cast<uint64_t>(handle.shared_slot->thread));
  if (use_pooled_flag_ && handle.pooled_flag) {
    // Completion is published by the kernel's remote-flag read into the pooled host-visible flag; skip the
    // legacy device->host flag copy.
    return SUCCESS;
  }
  const aclError copy_ret = aclrtMemcpyAsync(handle.host_flag, sizeof(uint64_t), handle.shared_slot->dev_const_one,
                                             sizeof(uint64_t), ACL_MEMCPY_DEVICE_TO_HOST, handle.shared_slot->stream);
  if (copy_ret != ACL_SUCCESS) {
    abort_active_slot_ = true;
  }
  HIXL_CHK_ACL_RET(copy_ret,
                   "[HcommDeviceChannel] aclrtMemcpyAsync (Flag D2H) failed, is_get=%d, list_num=%u, slot=%u, "
                   "thread=%" PRIu64 ", size=%zu bytes",
                   static_cast<int32_t>(is_get), list_num, handle.shared_slot->slot_index,
                   static_cast<uint64_t>(handle.shared_slot->thread), sizeof(uint64_t));
  return SUCCESS;
}

void HcommDeviceChannel::InitDeviceCompleteHandle(DeviceCompleteHandle &handle, void *host_flag, uint32_t flag_index,
                                                  bool pooled_flag) {
  handle.host_flag = host_flag;
  handle.pooled_flag = pooled_flag;
  handle.flag_index = flag_index;
  handle.local_flag_dev = pooled_flag ? ctx_.args_pool->FlagDevAddr(flag_index) : 0U;
}

Status HcommDeviceChannel::AcquireTransferSlot(std::shared_ptr<TransferPool::SlotHandle> &slot_out) {
  const Status ret = AcquireSharedSlot(slot_out);
  if (ret != SUCCESS && ret != RESOURCE_EXHAUSTED) {
    HIXL_CHK_STATUS_RET(ret, "[HcommDeviceChannel] AcquireSharedSlot failed, device_id=%d", ctx_.device_id);
  }
  return ret;
}

Status HcommDeviceChannel::AcquireTransferCompletionFlag(void *&host_flag, uint32_t &flag_index,
                                                         bool &pooled_flag) const {
  const Status ret = AcquireCompletionFlag(host_flag, flag_index, pooled_flag);
  if (ret != SUCCESS && ret != RESOURCE_EXHAUSTED) {
    HIXL_CHK_STATUS_RET(ret, "[HcommDeviceChannel] Acquire completion flag failed, device_id=%d", ctx_.device_id);
  }
  return ret;
}

DeviceCompleteHandle *HcommDeviceChannel::CreateCompleteHandle(std::shared_ptr<TransferPool::SlotHandle> &slot,
                                                               void *host_flag, uint32_t flag_index, bool pooled_flag) {
  auto *handle = new (std::nothrow) DeviceCompleteHandle();
  if (handle == nullptr) {
    return nullptr;
  }
  handle->magic = kDeviceCompleteMagic;
  handle->shared_slot = std::move(slot);
  InitDeviceCompleteHandle(*handle, host_flag, flag_index, pooled_flag);
  return handle;
}

Status HcommDeviceChannel::LaunchTransfer(bool is_get, DeviceCompleteHandle &handle, uint32_t list_num,
                                          const HixlOneSideOpDesc *desc_list) {
  const Status ret = LaunchAndCopyDoneFlag(is_get, handle, list_num, desc_list);
  if (ret != SUCCESS && ret != RESOURCE_EXHAUSTED) {
    HIXL_CHK_STATUS_RET(ret, "[HcommDeviceChannel] LaunchAndCopyDoneFlag failed, is_get=%d, list_num=%u, slot=%u",
                        static_cast<int32_t>(is_get), list_num, handle.shared_slot->slot_index);
  }
  return ret;
}

Status HcommDeviceChannel::TransferAsyncInternal(bool is_get, const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                                                 void **complete_handle) {
  HIXL_CHK_STATUS_RET(ValidateDeviceInputs(list_num, desc_list),
                      "[HcommDeviceChannel] ValidateDeviceInputs failed, list_num=%u", list_num);

  std::shared_ptr<TransferPool::SlotHandle> slot;
  const Status shared_slot_ret = AcquireTransferSlot(slot);
  if (shared_slot_ret != SUCCESS) {
    return shared_slot_ret;
  }
  HIXL_DISMISSABLE_GUARD(slot_guard, ([this, &slot]() { ReleaseSharedSlotRef(slot); }));

  HIXL_CHECK_NOTNULL(slot->notify, "[HcommDeviceChannel] slot->notify is null");
  // One switch to the slot context covers the completion flag of the runtime path and the kernel launches.
  hixl::TemporaryRtContext ctx_guard(slot->ctx);

  void *host_flag = nullptr;
  uint32_t flag_index = 0xFFFFFFFFU;
  bool pooled_flag = false;
  const Status flag_ret = AcquireTransferCompletionFlag(host_flag, flag_index, pooled_flag);
  if (flag_ret != SUCCESS) {
    return flag_ret;
  }
  HIXL_DISMISSABLE_GUARD(flag_guard, ([this, &host_flag, pooled_flag, &flag_index]() {
                           ReleaseAcquiredCompletionFlag(host_flag, pooled_flag, flag_index);
                         }));

  DeviceCompleteHandle *handle = CreateCompleteHandle(slot, host_flag, flag_index, pooled_flag);
  HIXL_CHK_BOOL_RET_STATUS(handle != nullptr, FAILED,
                           "[HcommDeviceChannel] Allocate DeviceCompleteHandle failed, is_get=%d, list_num=%u",
                           static_cast<int32_t>(is_get), list_num);
  HIXL_DISMISSABLE_GUARD(handle_guard, ([this, handle]() { ReleaseDevCompleteHandle(handle); }));
  HIXL_DISMISS_GUARD(slot_guard);
  HIXL_DISMISS_GUARD(flag_guard);

  HIXL_LOGI("[HcommDeviceChannel] TransferAsyncInternal. is_get=%d list_num=%u slot=%u magic=%u pooled_flag=%d",
            static_cast<int32_t>(is_get), list_num, handle->shared_slot->slot_index, handle->magic,
            static_cast<int32_t>(pooled_flag));

  const Status copy_ret = LaunchTransfer(is_get, *handle, list_num, desc_list);
  if (copy_ret != SUCCESS) {
    return copy_ret;
  }
  *complete_handle = static_cast<void *>(handle);
  HIXL_DISMISS_GUARD(handle_guard);
  HIXL_LOGI("[HcommDeviceChannel] BatchTransfer submitted. is_get=%d list_num=%u slot=%u", static_cast<int32_t>(is_get),
            list_num, handle->shared_slot->slot_index);
  pending_device_handles_.insert(handle);
  return SUCCESS;
}

Status HcommDeviceChannel::TransferSyncInternal(bool is_get, const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                                                uint32_t timeout_ms) {
  HIXL_CHK_STATUS_RET(ValidateDeviceInputs(list_num, desc_list),
                      "[HcommDeviceChannel] ValidateDeviceInputs failed, list_num=%u", list_num);

  std::shared_ptr<TransferPool::SlotHandle> slot;
  const Status shared_slot_ret = AcquireSharedSlot(slot);
  if (shared_slot_ret == RESOURCE_EXHAUSTED) {
    return shared_slot_ret;  // The pool is full; the caller retries.
  }
  HIXL_CHK_STATUS_RET(shared_slot_ret, "[HcommDeviceChannel] AcquireSharedSlot failed, device_id=%d", ctx_.device_id);
  HIXL_DISMISSABLE_GUARD(slot_guard, ([this, &slot]() { ReleaseSharedSlotRef(slot); }));
  HIXL_CHECK_NOTNULL(slot->notify, "[HcommDeviceChannel] slot->notify is null");

  auto *handle = new (std::nothrow) DeviceCompleteHandle();
  HIXL_CHK_BOOL_RET_STATUS(handle != nullptr, FAILED,
                           "[HcommDeviceChannel] Allocate DeviceCompleteHandle failed, is_get=%d, list_num=%u",
                           static_cast<int32_t>(is_get), list_num);
  HIXL_MAKE_GUARD(handle_guard, ([this, handle]() { (void)ReleaseDevCompleteHandle(handle); }));
  handle->magic = kDeviceCompleteMagic;
  handle->shared_slot = std::move(slot);
  HIXL_DISMISS_GUARD(slot_guard);
  handle->host_flag = nullptr;

  HIXL_LOGI("[HcommDeviceChannel] TransferSyncInternal. is_get=%d list_num=%u slot=%u", static_cast<int32_t>(is_get),
            list_num, handle->shared_slot->slot_index);

  {
    hixl::TemporaryRtContext ctx_guard(handle->shared_slot->ctx);
    // The handle guard is the only return: a failure below marks the slot so that the guard aborts it.
    const Status stream_ret = LaunchAndSynchronizeStream(is_get, *handle, desc_list, list_num, timeout_ms);
    if (stream_ret == RESOURCE_EXHAUSTED) {
      return stream_ret;  // The pool is full; the caller retries.
    }
    HIXL_CHK_STATUS_RET(stream_ret,
                        "[HcommDeviceChannel] Synchronous transfer failed, is_get=%d, list_num=%u, slot=%u, "
                        "timeout=%u ms",
                        static_cast<int32_t>(is_get), list_num, handle->shared_slot->slot_index, timeout_ms);
  }

  HIXL_LOGI("[HcommDeviceChannel] TransferSyncInternal done. is_get=%d list_num=%u", static_cast<int32_t>(is_get),
            list_num);
  return SUCCESS;
}

// Launches the kernels of a synchronous transfer and waits for its stream. A failure after a kernel reached the
// stream, or a failed stream wait, marks the slot so that the handle guard of the caller aborts it.
Status HcommDeviceChannel::LaunchAndSynchronizeStream(bool is_get, DeviceCompleteHandle &handle,
                                                      const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                                                      uint32_t timeout_ms) {
  uint32_t launched_count = 0U;
  const Status launch_ret = LaunchDeviceChunkedKernels(is_get, handle, list_num, desc_list, launched_count);
  const ThreadHandle thread = handle.shared_slot->thread;
  const uint32_t slot_index = handle.shared_slot->slot_index;
  if ((launch_ret != SUCCESS) && (launched_count > 0U)) {
    abort_active_slot_ = true;
  }
  if (launch_ret == RESOURCE_EXHAUSTED) {
    return launch_ret;  // The pool is full; the caller retries.
  }
  HIXL_CHK_STATUS_RET(launch_ret,
                      "[HcommDeviceChannel] LaunchDeviceChunkedKernels failed, is_get=%d, list_num=%u, slot=%u, "
                      "thread=%" PRIu64,
                      static_cast<int32_t>(is_get), list_num, slot_index, static_cast<uint64_t>(thread));
  const aclError sync_ret = aclrtSynchronizeStreamWithTimeout(handle.shared_slot->stream, timeout_ms);
  if (sync_ret != ACL_SUCCESS) {
    abort_active_slot_ = true;
  }
  HIXL_CHK_ACL_RET(sync_ret,
                   "[HcommDeviceChannel] aclrtSynchronizeStreamWithTimeout failed, kernel=%s, list_num=%u, slot=%u, "
                   "thread=%" PRIu64 ", timeout=%u ms",
                   is_get ? kDeviceFuncGet : kDeviceFuncPut, list_num, slot_index, static_cast<uint64_t>(thread),
                   timeout_ms);
  // The synchronous stream is drained, so the dispatched counter restarts from zero.
  dispatched_desc_ = 0U;
  return SUCCESS;
}

// Gives back a completion flag that was acquired for a transfer which did not take it.
void HcommDeviceChannel::ReleaseAcquiredCompletionFlag(void *host_flag, bool pooled_flag, uint32_t flag_index) const {
  if (host_flag == nullptr) {
    return;
  }
  if (pooled_flag && (ctx_.args_pool != nullptr)) {
    ctx_.args_pool->ReleaseFlag(flag_index);
  } else {
    aclrtFreeHost(host_flag);
  }
}

Status HcommDeviceChannel::DoBatchTransferSync(bool is_get, const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                                               uint32_t timeout_ms) {
  return TransferSyncInternal(is_get, desc_list, list_num, timeout_ms);
}

Status HcommDeviceChannel::DoBatchTransferAsync(bool is_get, const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                                                void **complete_handle) {
  return TransferAsyncInternal(is_get, desc_list, list_num, complete_handle);
}

Status HcommDeviceChannel::CheckStatusDevice(DeviceCompleteHandle &query_handle, HixlCompleteStatus &status) {
  HIXL_CHK_BOOL_RET_STATUS(query_handle.magic == kDeviceCompleteMagic, PARAM_INVALID,
                           "[HcommDeviceChannel] CheckStatusDevice bad magic=0x%X, expect=0x%X", query_handle.magic,
                           kDeviceCompleteMagic);
  HIXL_CHECK_NOTNULL(query_handle.shared_slot.get(), "[HcommDeviceChannel] CheckStatusDevice shared_slot is null");
  HIXL_CHECK_NOTNULL(query_handle.host_flag, "[HcommDeviceChannel] CheckStatusDevice host_flag is null");

  const uint64_t flag_val = __atomic_load_n(static_cast<const uint64_t *>(query_handle.host_flag), __ATOMIC_ACQUIRE);
  HIXL_LOGD("[HcommDeviceChannel] CheckStatusDevice flag_val=%" PRIu64, flag_val);
  if (flag_val == kDeviceFlagDoneValue) {
    status = HixlCompleteStatus::HIXL_COMPLETE_STATUS_COMPLETED;
    HIXL_LOGI("[HcommDeviceChannel] Batch completed. slot=%u", query_handle.shared_slot->slot_index);
    return ReleaseDevCompleteHandle(&query_handle);
  }

  if (transfer_failure_latched_) {
    status = HixlCompleteStatus::HIXL_COMPLETE_STATUS_FAILED;
    HIXL_LOGE(transfer_failure_status_,
              "[HcommDeviceChannel] CheckStatusDevice failed due to latched transfer failure. status=%u slot=%u",
              static_cast<uint32_t>(transfer_failure_status_), query_handle.shared_slot->slot_index);
    return ReleaseDevCompleteHandle(&query_handle);
  }

  const uint8_t *err_flag = query_handle.shared_slot->err_flag_host_addr;
  const uint64_t err_flag_val = (err_flag != nullptr) ? __atomic_load_n(err_flag, __ATOMIC_ACQUIRE) : 0U;
  if (err_flag_val != 0U) {
    LatchTransferFailure(FAILED);
    status = HixlCompleteStatus::HIXL_COMPLETE_STATUS_FAILED;
    HIXL_LOGE(FAILED,
              "[HcommDeviceChannel] err_flag set, current err_flag=%" PRIu64
              ", expect err_flag=0, slot=%u, "
              "thread=%" PRIu64 ", channel=%" PRIu64,
              err_flag_val, query_handle.shared_slot->slot_index,
              static_cast<uint64_t>(query_handle.shared_slot->thread), static_cast<uint64_t>(GetHandle()));
    return ReleaseDevCompleteHandle(&query_handle);
  }

  status = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  return SUCCESS;
}

Status HcommDeviceChannel::QueryCompleteStatus(void *complete_handle, HixlCompleteStatus *status) {
  HIXL_CHECK_NOTNULL(complete_handle, "[HcommDeviceChannel] QueryCompleteStatus complete_handle is null");
  HIXL_CHECK_NOTNULL(status, "[HcommDeviceChannel] QueryCompleteStatus status is null");
  auto *handle = static_cast<DeviceCompleteHandle *>(complete_handle);
  return CheckStatusDevice(*handle, *status);
}

void HcommDeviceChannel::AbortAllPendingDeviceHandles() {
  if (pending_device_handles_.empty()) {
    return;
  }
  std::vector<DeviceCompleteHandle *> pending(pending_device_handles_.begin(), pending_device_handles_.end());
  pending_device_handles_.clear();
  // These handles share active_slot_. The last ReleaseDevCompleteHandle aborts that slot once.
  abort_active_slot_ = true;
  for (DeviceCompleteHandle *h : pending) {
    (void)ReleaseDevCompleteHandle(h);
  }
  // All pending handles have been aborted, so the dispatched counter restarts from zero.
  dispatched_desc_ = 0U;
}

Status HcommDeviceChannel::RegisterPooledFlagBlock() {
  if (ctx_.args_pool == nullptr) {
    return SUCCESS;
  }
  void *dev = ctx_.args_pool->FlagBlockDev();
  const uint64_t bytes = ctx_.args_pool->FlagBlockBytes();
  if ((dev == nullptr) || (bytes == 0U)) {
    return SUCCESS;
  }
  CommMem mem{};
  mem.type = COMM_MEM_TYPE_DEVICE;
  mem.addr = dev;
  mem.size = bytes;
  HIXL_CHK_STATUS_RET(local_endpoint_.RegisterMem(nullptr, mem, pooled_flag_mem_handle_),
                      "[HcommDeviceChannel] Register pooled flag block failed, addr=%p, size=%llu bytes, device_id=%d",
                      dev, static_cast<unsigned long long>(bytes), ctx_.device_id);
  HIXL_LOGI("[HcommDeviceChannel] pooled flag block registered. addr=%p size=%llu bytes flags=%u", dev,
            static_cast<unsigned long long>(bytes), ctx_.args_pool->FlagCount());
  return SUCCESS;
}

void HcommDeviceChannel::UnregisterPooledFlagBlock() {
  if (pooled_flag_mem_handle_ != nullptr) {
    local_endpoint_.DeregisterMem(pooled_flag_mem_handle_);
    pooled_flag_mem_handle_ = nullptr;
  }
}

void HcommDeviceChannel::ReleaseDeviceResources() {
  UnregisterPooledFlagBlock();
  use_pooled_flag_ = false;
  for (auto handle : notify_mem_handles_) {
    if (handle != nullptr) {
      local_endpoint_.DeregisterMem(handle);
    }
  }
  notify_mem_handles_.clear();
  if (flag_mem_handle_ != nullptr) {
    local_endpoint_.DeregisterMem(flag_mem_handle_);
    flag_mem_handle_ = nullptr;
  }
  use_value_wait_ = false;
  CleanupActiveSlot();
}

}  // namespace hixl
