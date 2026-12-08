/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_CS_HCOMM_DEVICE_CHANNEL_H_
#define CANN_HIXL_SRC_HIXL_CS_HCOMM_DEVICE_CHANNEL_H_

#include <atomic>
#include <memory>
#include <unordered_set>
#include <vector>

#include "cs/hcomm_channel.h"
#include "cs/transfer_pool.h"
#include "cs/transfer_kernel_args_pool.h"

namespace hixl {

// Completion handle for the device (AICPU kernel) data plane. host_flag is the D2H copy of the slot's
// completion flag. kernel_args owns the borrowed launch buffers (param + descriptors each) and is
// released once the stream has consumed the descriptors.
struct DeviceCompleteHandle {
  uint32_t magic;
  std::shared_ptr<TransferPool::SlotHandle> shared_slot;
  void *host_flag;
  std::vector<TransferKernelArgsBuffer> kernel_args;
  // Pooled completion flag (non-HCCS read-remote path): index into the client args pool flag block and its
  // device address (used as the kernel's local read target and as the target of the boundary fence wait).
  uint32_t flag_index{0xFFFFFFFFU};
  bool pooled_flag{false};
  uint64_t local_flag_dev{0U};
};

// What to enqueue on the stream after launching one chunk.
//   kNone              - no wait. Pooled final chunk below the batch boundary: the host polls the completion flag.
//   kSlotWaitAndReset  - wait on the slot's notify/value primitive and reset it. Batch fence, or the completion
//                        wait the non-pooled path needs before publishing the D2H done flag.
//   kPooledFlagWaitKeep- wait on this transfer's pooled completion flag without resetting it, so the host still
//                        observes 1. Batch fence when the boundary chunk is a pooled final chunk.
enum class WaitKind { kNone, kSlotWaitAndReset, kPooledFlagWaitKeep };

// One chunk of a transfer: its descriptor count, whether it is the last chunk of the transfer, whether it
// carries the flag operation, and what to enqueue on the stream after its kernel.
struct ChunkPlan {
  uint32_t list_num{0U};
  bool last_chunk{false};
  bool need_flag_op{false};
  WaitKind wait{WaitKind::kNone};
};

// HCCS and legacy devices use notify wait; non-HCCS devices with host callbacks use value wait.
// LaunchDeviceKernel 将等待任务入队。同步路径等待 stream 完成，异步路径通过后续 D2H 拷贝发布完成状态。
class CompletionWait {
 public:
  virtual ~CompletionWait() = default;
  virtual Status WaitAndReset(const TransferPool::SlotHandle &slot, aclrtStream stream) const = 0;
  // Waits for the pooled completion flag of a transfer without resetting it, which is the batch fence of a pooled
  // final chunk. The kernel fills that flag through a remote-flag read, which is not bound to the notify of the
  // slot, so it is waited on as a value whichever primitive the channel uses for WaitAndReset.
  Status WaitKeep(const DeviceCompleteHandle &handle, aclrtStream stream) const;
};

class NotifyWait : public CompletionWait {
 public:
  Status WaitAndReset(const TransferPool::SlotHandle &slot, aclrtStream stream) const override;
};

class ValueWait : public CompletionWait {
 public:
  Status WaitAndReset(const TransferPool::SlotHandle &slot, aclrtStream stream) const override;
};

// Device HCOMM channel: the shared AICPU batch kernel path. Protocol specific notify resources and the
// notify-record flag are the only differences, so they are overridden by the small subclasses below.
class HcommDeviceChannel : public HcommChannel {
 public:
  explicit HcommDeviceChannel(Endpoint &local_endpoint);
  ~HcommDeviceChannel() override;

  Status Initialize(const ChannelContext &ctx) override;
  Status Destroy() override;
  Status QueryCompleteStatus(void *complete_handle, HixlCompleteStatus *status) override;
  Status SetRemoteMemInfo(const CommMem &trans_flag) override;

 protected:
  // Protocol-specific notify setup. Device protocols with nothing to resolve keep the no-op default.
  virtual Status InitNotifyResources() {
    return SUCCESS;
  }
  // Only HCCS records the notify inside the kernel; the other device protocols wait on it from the host.
  virtual bool UseNotifyRecord() const {
    return false;
  }

  Status DoBatchTransferSync(bool is_get, const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                             uint32_t timeout_ms) override;
  Status DoBatchTransferAsync(bool is_get, const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                              void **complete_handle) override;
  Status InitRdmaNotifyResources(bool register_notify_mem);
  Status RegisterFlagBlock(TransferPool &pool);
  Status RegisterNotifyMemForAllSlots(const std::vector<TransferPool::SlotHandle> &slots);

 private:
  Status TransferSyncInternal(bool is_get, const HixlOneSideOpDesc *desc_list, uint32_t list_num, uint32_t timeout_ms);
  Status TransferAsyncInternal(bool is_get, const HixlOneSideOpDesc *desc_list, uint32_t list_num,
                               void **complete_handle);
  Status EnsureDeviceRemoteFlagInited();
  Status ValidateDeviceInputs(uint32_t list_num, const HixlOneSideOpDesc *desc_list) const;
  Status ConvertHostMappedDescs(uint32_t list_num, HixlOneSideOpDesc *desc_list) const;
  Status AcquireSharedSlot(std::shared_ptr<TransferPool::SlotHandle> &slot_out);
  void ReleaseSharedSlotRef(std::shared_ptr<TransferPool::SlotHandle> &slot_ref);
  Status ReleaseDevCompleteHandle(DeviceCompleteHandle *handle);
  Status AcquireCompletionFlag(void *&host_flag, uint32_t &flag_index, bool &pooled_flag) const;
  // Return the resources of a handle once no kernel can run for it any more. A pooled completion flag and the
  // kernel arguments of a failed transfer go back only when the slot stream is stopped; otherwise they are parked
  // until later. slot_ctx is the context of the slot stream, which the runtime calls of these paths switch to.
  void ReleaseCompletionFlag(DeviceCompleteHandle *handle, bool stream_stopped, aclrtContext slot_ctx);
  void ReleaseKernelArgs(std::vector<TransferKernelArgsBuffer> &kernel_args, int32_t device_id, int32_t slot_index,
                         bool stream_stopped, aclrtContext slot_ctx);
  void ReturnQuarantinedKernelArgs(aclrtContext slot_ctx);
  void ReleaseBuffers(std::vector<TransferKernelArgsBuffer> &buffers, aclrtContext slot_ctx) const;
  Status AllocateHostFlag(void *&host_flag) const;
  Status PrepareDeviceRemoteFlagAndKernel(void *&remote_flag) const;
  Status BuildDeviceChunkParam(DeviceCompleteHandle &handle, uint32_t chunk_list_num, bool need_flag_op,
                               bool final_chunk, HixlOneSideOpParam &param) const;
  // Launches the kernels of one transfer. launched_count receives the number of kernels that reached the slot
  // stream, which tells the caller whether a failure left work behind.
  Status LaunchDeviceChunkedKernels(bool is_get, DeviceCompleteHandle &handle, uint32_t list_num,
                                    const HixlOneSideOpDesc *desc_list, uint32_t &launched_count);
  // Claims every kernel argument slot of a transfer up front when a shortage is an error, so that the shortage
  // is found before the first kernel is launched. Without such an arena nothing is reserved.
  Status ReserveKernelArgs(const DeviceCompleteHandle &handle, uint32_t list_num, uint32_t batch_size,
                           std::vector<TransferKernelArgsBuffer> &reserved) const;
  Status LaunchAndCopyDoneFlag(bool is_get, DeviceCompleteHandle &handle, uint32_t list_num,
                               const HixlOneSideOpDesc *desc_list);
  // Prepares the kernel argument package for one chunk (copy descriptors, build param) and launches it. The
  // package goes into reserved_slot when the transfer reserved its slots up front, otherwise into a slot that is
  // claimed here. kernel_launched tells whether the kernel may already be on the slot stream.
  Status LaunchDeviceChunk(bool is_get, DeviceCompleteHandle &handle, const HixlOneSideOpDesc *descs,
                           const ChunkPlan &chunk, TransferKernelArgsBuffer *reserved_slot,
                           bool &kernel_launched) const;
  // Drops the reserved slot of a chunk, returning it to the pool when the chunk failed before taking it over.
  void PopReservedSlot(std::vector<TransferKernelArgsBuffer> &reserved, Status chunk_ret) const;
  // Launches the kernels of a synchronous transfer and waits for its stream.
  Status LaunchAndSynchronizeStream(bool is_get, DeviceCompleteHandle &handle, const HixlOneSideOpDesc *desc_list,
                                    uint32_t list_num, uint32_t timeout_ms);
  // Gives back a completion flag that was acquired for a transfer which did not take it.
  void ReleaseAcquiredCompletionFlag(void *host_flag, bool pooled_flag, uint32_t flag_index) const;
  // Issues the kernel with an already prepared device-side argument package.
  Status LaunchDeviceKernel(bool is_get, DeviceCompleteHandle &handle, const HixlOneSideOpParam &param,
                            void *param_dev_addr, WaitKind wait) const;
  // Registers the pooled completion-flag block with the client endpoint so the kernel's remote-flag read
  // (non-HCCS path) can target it. No-op when the args pool has no flags (HCCS keeps the legacy path).
  Status RegisterPooledFlagBlock();
  void UnregisterPooledFlagBlock();
  Status CheckStatusDevice(DeviceCompleteHandle &query_handle, HixlCompleteStatus &status);
  void CleanupActiveSlot();
  void AbortAllPendingDeviceHandles();
  void ReleaseDeviceResources();

  bool device_remote_flag_inited_{false};
  void *device_remote_flag_addr_{nullptr};
  bool use_value_wait_{false};
  // Non-HCCS pooled-flag completion: completion is a remote-flag read into a host-visible flag from the
  // client args pool, so there is no D2H copy and the host polls the flag directly.
  bool use_pooled_flag_{false};
  MemHandle pooled_flag_mem_handle_{nullptr};
  // Descriptors (plus one per remote-flag read) dispatched since the last batch fence. When it reaches
  // max_transfer_count_per_batch the current chunk carries the fence and the count restarts from zero. Pooled
  // transfers below the boundary do not fence, so the count carries over to the next transfer.
  uint32_t dispatched_desc_{0U};
  MemHandle flag_mem_handle_{nullptr};
  std::vector<MemHandle> notify_mem_handles_{};
  std::unordered_set<DeviceCompleteHandle *> pending_device_handles_{};
  std::shared_ptr<TransferPool::SlotHandle> active_slot_;
  // The active slot is returned by one Abort when its last reference drops.
  bool abort_active_slot_{false};
  // Kernel argument buffers of a failed handle whose slot stream could not be aborted while other handles
  // still shared the slot. They stay out of the pool until that stream is confirmed stopped.
  std::vector<TransferKernelArgsBuffer> quarantined_kernel_args_{};
  // Pooled completion flags of the same failed handles, returned together with the buffers.
  std::vector<uint32_t> quarantined_flags_{};
};

// HCCS device channel: the peer addresses local memory directly, so notify addresses are not resolved
// and notify memory is not registered; the kernel records its own notify.
class HccsDeviceChannel : public HcommDeviceChannel {
 public:
  explicit HccsDeviceChannel(Endpoint &local_endpoint) : HcommDeviceChannel(local_endpoint) {}
  ~HccsDeviceChannel() override = default;

 protected:
  bool UseNotifyRecord() const override {
    return true;
  }
};

// RoCE device channel: registers the pool flag block when host exception callbacks are supported;
// otherwise resolves notify addresses for the legacy completion path.
class RoceDeviceChannel : public HcommDeviceChannel {
 public:
  explicit RoceDeviceChannel(Endpoint &local_endpoint) : HcommDeviceChannel(local_endpoint) {}
  ~RoceDeviceChannel() override = default;

 protected:
  Status InitNotifyResources() override;
};

// UB (ub_ctp / uboe / ubg) device channel: registers the pool flag block when host exception callbacks
// are supported; otherwise resolves and registers notify memory on this side.
class UbDeviceChannel : public HcommDeviceChannel {
 public:
  explicit UbDeviceChannel(Endpoint &local_endpoint) : HcommDeviceChannel(local_endpoint) {}
  ~UbDeviceChannel() override = default;

 protected:
  Status InitNotifyResources() override;
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_CS_HCOMM_DEVICE_CHANNEL_H_
