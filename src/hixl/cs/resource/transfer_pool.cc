/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "cs/resource/transfer_pool.h"
#include "cs/resource/notify_addr_resolver.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <new>
#include <thread>

#include "acl/acl.h"
#include "acl/acl_rt.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/host_device_link.h"
#include "common/llm_utils.h"
#include "common/scope_guard.h"
#include "common/soc_type.h"
#include "cs/global_config.h"
#include "proxy/hcomm_proxy.h"
#include "cs/resource/load_kernel.h"
#include "proxy/ascend_hal_proxy.h"

namespace {
constexpr uint64_t kFlagInitValue = 0ULL;
constexpr CommEngine kDefaultEngine = CommEngine::COMM_ENGINE_AICPU_TS;
constexpr uint32_t kDefaultThreadNum = 1U;
constexpr uint32_t kDefaultNotifyNumPerThread = 0U;
constexpr uint32_t kSyncContextKernelTimeoutMs = 10U * 1000U;
constexpr uint32_t kSyncContextRetryTimeoutMs = 30U * 1000U;
constexpr uint32_t kSyncContextRetryIntervalMs = 100U;
constexpr int32_t kHcommHostExceptionMinVersion = 90300000;
constexpr const char *kDeviceFuncGet = "HixlBatchGet";
constexpr const char *kDeviceFuncPut = "HixlBatchPut";
constexpr const char *kDeviceFuncSyncContext = "HixlSyncTransferContext";
constexpr const char *kUbMemFuncRead = "HixlUbMemBatchRead";
constexpr const char *kUbMemFuncWrite = "HixlUbMemBatchWrite";

// host 异常回调（进程级）：kHixlCbMagic 作为 userData 传给 hcomm，回调按指针相等判定注册来源；
// g_host_cb_registered 缓存进程级注册结果，成功只注册一次，失败保持 false 以便下次 Initialize 重试。
char g_host_exc_magic[] = "hixl";
void *const kHixlCbMagic = g_host_exc_magic;
std::mutex g_host_cb_mu;
bool g_host_cb_registered = false;
// 进程级注册的引用计数：回调是进程级单例，注册生命周期应与所有存活且持引用的 pool 一致，
// 只有最后一个持引用的 pool 析构时才注销，避免收尾/析构单个 pool 时影响其它存活 pool。
uint32_t g_host_cb_ref_cnt = 0U;
}  // namespace

namespace hixl {

TransferPool *TransferPool::GetInstance(int32_t device_id) {
  // 一台服务器最多 32 个 device。合法 device_id（0..31）走无锁快路径：原子读命中后不再触碰任何全局互斥锁，
  // 这样可以避免同一进程内多个 HIXL 实例/设备在数据面互相串行。
  constexpr int32_t kMaxPoolDeviceId = 32;
  static std::atomic<TransferPool *> g_pools[kMaxPoolDeviceId];
  if ((device_id < 0) || (device_id >= kMaxPoolDeviceId)) {
    HIXL_LOGE(PARAM_INVALID, "[TransferPool] device_id=%d is out of range [0, %d)", device_id, kMaxPoolDeviceId);
    return nullptr;
  }
  TransferPool *pool = g_pools[device_id].load(std::memory_order_acquire);
  if (pool != nullptr) {
    return pool;
  }
  // 首次访问同样不加锁：调用方各自创建实例并用 CAS 抢占槽位，未抢到的实例直接释放，改用抢占成功的实例。
  auto *created = new (std::nothrow) TransferPool(device_id);
  TransferPool *expected = nullptr;
  if ((created != nullptr) && g_pools[device_id].compare_exchange_strong(expected, created, std::memory_order_acq_rel,
                                                                         std::memory_order_acquire)) {
    return created;
  }
  delete created;
  pool = g_pools[device_id].load(std::memory_order_acquire);
  if (pool == nullptr) {
    HIXL_LOGE(FAILED, "[TransferPool] create failed, device_id=%d", device_id);
  }
  return pool;
}

TransferPool::TransferPool(int32_t device_id)
    : device_id_(device_id), ref_cnt_(0U), inited_(false), pool_size_(0U), slots_() {}

bool TransferPool::TryEnterDataOp() {
  // This is a Dekker-style store-buffer handshake with EnterExclusiveLocked: both sides store then load the other
  // flag, so every access must be seq_cst. acquire/release does not forbid both sides from reading the other flag
  // as still clear on RCpc targets, which would let a data operation overlap an exclusive section.
  if (cold_mode_.load(std::memory_order_seq_cst)) {
    return false;
  }
  data_ops_.fetch_add(1U, std::memory_order_seq_cst);
  // An exclusive section may have started between the two reads; it must not overlap this data operation.
  if (cold_mode_.load(std::memory_order_seq_cst)) {
    LeaveDataOp();
    return false;
  }
  return true;
}

void TransferPool::LeaveDataOp() {
  data_ops_.fetch_sub(1U, std::memory_order_seq_cst);
}

void TransferPool::EnterExclusiveLocked() {
  cold_mode_.store(true, std::memory_order_seq_cst);
  // A data operation that already started has to finish first; it is short, so waiting is a bounded spin.
  while (data_ops_.load(std::memory_order_seq_cst) != 0U) {
    std::this_thread::yield();
  }
}

void TransferPool::LeaveExclusive() {
  cold_mode_.store(false, std::memory_order_seq_cst);
}

TransferPool::~TransferPool() {
  // 进程级回调只在这里注销（Finalize 不注销：pool 对象仍存活，回调靠 inited_ 自守）；必须在 mu_ 之外。
  DisableHostExceptionCallback();
  std::lock_guard<std::mutex> lock(mu_);
  try {
    DeinitAllSlotsLocked();
  } catch (const std::exception &e) {
    HIXL_LOGE(FAILED, "[TransferPool] DeinitAllSlotsLocked caught exception: %s, device_id=%d", e.what(), device_id_);
  } catch (...) {
    HIXL_LOGE(FAILED, "[TransferPool] DeinitAllSlotsLocked caught unknown exception, device_id=%d", device_id_);
  }
}

bool TransferPool::EnableHostExceptionCallback(SocType soc_type) {
  // A2/A3 keep device callbacks and NotifyWait.
  if (soc_type != SocType::kDefault || GetHcommVersion() < kHcommHostExceptionMinVersion) {
    return false;
  }
  std::lock_guard<std::mutex> lock(g_host_cb_mu);
  if (!g_host_cb_registered) {
    const int32_t ret = HcommProxy::RegisterExceptionCallback(&TransferPool::OnHostException, kHixlCbMagic);
    g_host_cb_registered = (ret == 0);
    if (g_host_cb_registered) {
      HIXL_LOGI("[TransferPool] host exception callback registered. device_id=%d", device_id_);
    } else {
      HIXL_LOGW("[TransferPool] host exception callback unavailable, fall back to device side. device_id=%d ret=%d",
                device_id_, ret);
    }
  }
  // 引用计数只用于 ~TransferPool：多个 pool 共享进程级注册，最后一个 pool 析构时才注销。
  if (g_host_cb_registered && !host_cb_ref_held_) {
    g_host_cb_ref_cnt += 1U;
    host_cb_ref_held_ = true;
  }
  return g_host_cb_registered;
}

void TransferPool::DisableHostExceptionCallback() {
  std::lock_guard<std::mutex> lock(g_host_cb_mu);
  if (!host_cb_ref_held_) {
    // 幂等：本 pool 未持引用（重复调用或注册失败）直接返回。
    return;
  }
  host_cb_ref_held_ = false;
  if (g_host_cb_ref_cnt > 0U) {
    g_host_cb_ref_cnt -= 1U;
  }
  // 仅最后一个持引用的 pool 析构时才注销，避免收尾单个 pool 影响其它存活 pool 的回调。
  if (g_host_cb_ref_cnt != 0U || !g_host_cb_registered) {
    return;
  }
  const int32_t ret = HcommProxy::UnregisterExceptionCallback(&TransferPool::OnHostException);
  if ((ret == 0) || (ret == static_cast<int32_t>(HCCL_E_NOT_SUPPORT))) {
    g_host_cb_registered = false;
    return;
  }
  HIXL_LOGW("[TransferPool] UnregisterExceptionCallback failed in destructor. device_id=%d ret=%d", device_id_, ret);
}

void TransferPool::OnHostException(const HcommExceptionInfo *raw_info, void *user_data) {
  // magic 校验：单 cb 会收到进程内所有组件（含 HCCL）的异常，只有 userData 恒为 hixl 自己时才受理。
  if (user_data != kHixlCbMagic || raw_info == nullptr) {
    return;
  }
  const auto &info = *raw_info;
  const auto &header = info.header;
  if (header.magicWord != HCOMM_EXCEPTION_MAGIC_WORD || header.version != HCOMM_EXCEPTION_VERSION) {
    HIXL_LOGW(
        "[TransferPool] Invalid Host exception ABI header. "
        "magic=0x%X expected_magic=0x%X version=%u expected_version=%u",
        header.magicWord, HCOMM_EXCEPTION_MAGIC_WORD, header.version, HCOMM_EXCEPTION_VERSION);
    return;
  }
  // HCOMM reports a logic device ID; pools are keyed by the ACL user device ID.
  int32_t user_device_id = -1;
  const aclError ret = aclrtGetUserDevIdByLogicDevId(static_cast<int32_t>(info.deviceId), &user_device_id);
  HIXL_CHK_ACL(ret, "[TransferPool] aclrtGetUserDevIdByLogicDevId failed. logic_device_id=%u ret=%d", info.deviceId,
               static_cast<int32_t>(ret));
  if (ret != ACL_SUCCESS) {
    return;
  }
  TransferPool *pool = TransferPool::GetInstance(user_device_id);
  if (pool == nullptr) {
    HIXL_LOGE(FAILED, "[TransferPool] GetInstance failed for host exception. logic_device_id=%u user_device_id=%d",
              info.deviceId, user_device_id);
    return;
  }
  std::lock_guard<std::mutex> lock(pool->mu_);
  // The callback runs on the Hcomm thread and rewrites slot state, so data operations of other threads stay out.
  pool->EnterExclusiveLocked();
  HIXL_DISMISSABLE_GUARD(exclusive_guard, ([pool]() { pool->LeaveExclusive(); }));
  if (!pool->inited_ || !pool->host_exception_enabled_) {
    HIXL_LOGD("[TransferPool] host exception ignored, pool host callback inactive. device_id=%d", pool->device_id_);
    return;
  }
  for (uint32_t i = 0U; i < pool->pool_size_; ++i) {
    Slot &slot = pool->slots_[i];
    if (pool->slot_bits_.IsTaken(i) && (slot.thread == info.thread) && !slot.broken) {
      pool->AbortSlotStreamOnHostExceptionLocked(i, info);
      return;
    }
  }
  HIXL_LOGW("[TransferPool] host exception thread=%lu not matched. device_id=%d", static_cast<uint64_t>(info.thread),
            pool->device_id_);
}

void TransferPool::AbortSlotStreamOnHostExceptionLocked(uint32_t idx, const HcommExceptionInfo &info) {
  Slot &slot = slots_[idx];
  if (slot.err_flag_host_addr != nullptr) {
    __atomic_store_n(slot.err_flag_host_addr, 1U, __ATOMIC_RELEASE);
  }
  // (2) 可观测性。
  HIXL_LOGE(FAILED, "[TransferPool] device kernel exception. device_id=%d slot=%u thread=%lu taskId=%u retCode=%u",
            device_id_, idx, static_cast<uint64_t>(info.thread), info.taskId, info.retCode);
  // (3) 解 host 阻塞：abort 本 slot 的 stream，让同步等待立即返回。runtime 允许重复 abort，故用 cb_aborted
  //     单次消费标志跳过用户路径的第二遍，避免二次 abort 的 E19999 误报与最坏 60s 轮询。
  if (slot.cb_aborted || slot.stream == nullptr || slot.ctx == nullptr) {
    return;
  }
  {
    const hixl::TemporaryRtContext ctx_guard(slot.ctx);
    const aclError ret = aclrtStreamAbort(slot.stream);
    if (ret != ACL_SUCCESS) {
      HIXL_LOGE(ret, "[TransferPool] aclrtStreamAbort failed in host exception. device_id=%d slot=%u ret=0x%X",
                device_id_, idx, static_cast<uint32_t>(ret));
      return;
    }
  }
  slot.cb_aborted = true;
}

void TransferPool::InitSlotBitmapLocked() {
  slot_bits_.Init(pool_size_);
}

static void RegisterDeviceAbortCallback();

Status TransferPool::Initialize(uint32_t pool_size, const GlobalConfig *config) {
  HIXL_LOGI("[TransferPool] Initialize start. device_id=%d pool_size=%u", device_id_, pool_size);
  if ((pool_size == 0U) || (pool_size > kMaxPoolSize)) {
    HIXL_LOGE(PARAM_INVALID, "[TransferPool] Initialize invalid pool_size=%u (device_id=%d, valid range=[1, %u])",
              pool_size, device_id_, kMaxPoolSize);
    return PARAM_INVALID;
  }
  SocType soc_type = SocType::kDefault;
  HIXL_CHK_STATUS_RET(SocTypeUtil::GetSocType(soc_type), "[TransferPool] GetSocType failed. device_id=%d", device_id_);
  // 进程级注册 host 异常回调：必须在 lock(mu_) 之前。
  // 注销只在 ~TransferPool 执行，Finalize 与 Initialize 失败都不注销，pool 对象存活期间回调靠 inited_ 自守。
  const bool host_exception_registered = EnableHostExceptionCallback(soc_type);
  std::lock_guard<std::mutex> lock(mu_);
  if (inited_) {
    if (pool_size != pool_size_) {
      HIXL_LOGE(PARAM_INVALID, "[TransferPool] Initialize pool_size mismatch. expected=%u got=%u (device_id=%d)",
                pool_size_, pool_size, device_id_);
      return PARAM_INVALID;
    }
    // The reference is taken only after the arena is in place, so a failed caller does not have to release one.
    HIXL_CHK_STATUS_RET(ConfigureKernelArgsPoolLocked(config),
                        "[TransferPool] ConfigureKernelArgsPool failed. device_id=%d", device_id_);
    ref_cnt_ += 1U;
    HIXL_LOGI("[TransferPool] Initialize success. device_id=%d pool_size=%u ref_cnt=%u already_inited=1", device_id_,
              pool_size_, ref_cnt_);
    return SUCCESS;
  }
  // Keep the callback route fixed for the lifetime of the device transfer contexts.
  host_exception_enabled_ = host_exception_registered;
  pool_size_ = pool_size;
  ResetSlotsLocked(pool_size_);
  HIXL_DISMISSABLE_GUARD(init_rollback, [this]() { RollbackInitializeLocked(); });
  HIXL_CHK_ACL_RET(aclrtCreateContext(&rts_context_, device_id_),
                   "[TransferPool] aclrtCreateContext rts_context_ failed, device_id=%d", device_id_);
  HIXL_CHK_STATUS_RET(InitializeResourcesLocked(), "[TransferPool] InitializeResourcesLocked failed. device_id=%d",
                      device_id_);
  HIXL_CHK_STATUS_RET(InitKernelArgsPoolLocked(config), "[TransferPool] init kernel args pool failed. device_id=%d",
                      device_id_);
  ref_cnt_ = 1U;
  inited_ = true;
  HIXL_DISMISS_GUARD(init_rollback);
  RegisterDeviceAbortCallback();
  HIXL_LOGI("[TransferPool] Initialize success. device_id=%d pool_size=%u ref_cnt=%u", device_id_, pool_size_,
            ref_cnt_);
  return SUCCESS;
}

// Undoes a failed Initialize: the arena is released while rts_context_ is still alive and current, then the
// slots are torn down, which destroys rts_context_.
void TransferPool::RollbackInitializeLocked() {
  if (kernel_args_pool_ != nullptr) {
    const hixl::TemporaryRtContext rts_guard(rts_context_);
    kernel_args_pool_.reset();
  }
  kernel_args_mode_.reset();
  DeinitAllSlotsLocked();
}

Status TransferPool::InitKernelArgsPoolLocked(const GlobalConfig *config) {
  kernel_args_pool_ = MakeUnique<TransferKernelArgsPool>(device_id_);
  HIXL_CHECK_NOTNULL(kernel_args_pool_, "[TransferPool] create kernel args pool failed. device_id=%d", device_id_);
  return ConfigureKernelArgsPoolLocked(config);
}

Status TransferPool::ConfigureKernelArgsPoolLocked(const GlobalConfig *config) {
  if (config == nullptr) {
    return SUCCESS;
  }
  const std::optional<int32_t> max_inflight_desc = config->MaxInflightDesc();
  const KernelArgsPoolMode requested{
      max_inflight_desc.value_or(kDefaultMaxInflightDesc),
      max_inflight_desc.has_value() && (*max_inflight_desc != kMaxInflightDescDisabled),
  };
  if (kernel_args_mode_.has_value()) {
    if (!(*kernel_args_mode_ == requested)) {
      HIXL_LOGW(
          "[TransferPool] kernel args pool already configured with max_inflight_desc=%d (strict=%d), ignore "
          "requested max_inflight_desc=%d (strict=%d). device_id=%d",
          kernel_args_mode_->max_inflight_desc, static_cast<int32_t>(kernel_args_mode_->strict_limit),
          requested.max_inflight_desc, static_cast<int32_t>(requested.strict_limit), device_id_);
    }
    return SUCCESS;
  }
  if (requested.max_inflight_desc == kMaxInflightDescDisabled) {
    kernel_args_mode_ = requested;
    HIXL_LOGI("[TransferPool] kernel args pool disabled by config. device_id=%d", device_id_);
    return SUCCESS;
  }
  {
    // Allocate and register the arena in the context its slots will use, so allocation and release agree.
    const hixl::TemporaryRtContext rts_guard(rts_context_);
    HIXL_CHK_STATUS_RET(kernel_args_pool_->Initialize(max_inflight_desc),
                        "[TransferPool] init kernel args pool failed. device_id=%d max_inflight_desc=%d "
                        "valid range=[%d, %d] or %d to disable",
                        device_id_, requested.max_inflight_desc, kInflightDescPerSlot, kMaxInflightDesc,
                        kMaxInflightDescDisabled);
  }
  if (kernel_args_pool_->Enabled()) {
    kernel_args_mode_ = requested;
  } else {
    // Default arena allocation fell back to the runtime path: lock the mode to disabled so later
    // clients never re-enter Initialize() concurrently with live channels on this device.
    kernel_args_mode_ = KernelArgsPoolMode{kMaxInflightDescDisabled, false};
  }
  return SUCCESS;
}

void TransferPool::ResetSlotsLocked(uint32_t pool_size) {
  slots_.clear();
  slots_.resize(pool_size);
  for (Slot &slot : slots_) {
    slot = Slot{};
  }
}

Status TransferPool::InitializeResourcesLocked() {
  Status ret = EnsureDeviceKernelsLocked();
  if (ret != SUCCESS) {
    return ret;
  }
  ret = EnsureErrFlagMemLocked();
  if (ret != SUCCESS) {
    return ret;
  }
  if (host_exception_enabled_) {
    HIXL_CHK_STATUS_RET(EnsureFlagBlockLocked(), "[TransferPool] initialize completion flag block failed. device_id=%d",
                        device_id_);
  }
  ret = InitAllSlotsLocked();
  if (ret != SUCCESS) {
    return ret;
  }
  ret = EnsureDevConstOneLocked();
  if (ret != SUCCESS) {
    return ret;
  }
  ret = AddTransferContextsLocked();
  if (ret != SUCCESS) {
    return ret;
  }
  return SUCCESS;
}

// stop_device 的 POST 回调：只置标志（独立锁，不抢 mu_），由后续接口重建线程。
static int32_t HixlDeviceAbortCallback(int32_t device_id, aclrtDeviceTaskAbortStage stage, uint32_t timeout,
                                       void *args) {
  (void)timeout;
  (void)args;
  if (stage != ACL_RT_DEVICE_TASK_ABORT_POST) {
    return 0;
  }
  auto *pool = TransferPool::GetInstance(device_id);
  if (pool == nullptr) {
    return 0;
  }
  pool->OnDeviceAbortPost();
  return 0;
}

static std::once_flag g_abort_cb_once;
static void RegisterDeviceAbortCallback() {
  std::call_once(g_abort_cb_once, []() {
    const aclError ret = aclrtSetDeviceTaskAbortCallback("hixl_transfer_pool", HixlDeviceAbortCallback, nullptr);
    if (ret != ACL_SUCCESS) {
      HIXL_LOGW("[TransferPool] Call api:aclrtSetDeviceTaskAbortCallback failed, ret=%d", static_cast<int32_t>(ret));
    }
  });
}

void TransferPool::OnDeviceAbortPost() {
  device_abort_post_.store(true);
  HIXL_LOGI("[TransferPool] OnDeviceAbortPost, threads need rebuild. device_id=%d", device_id_);
}

void TransferPool::EnsureThreadsRebuiltIfNeededLocked() {
  if (!device_abort_post_.load()) {
    return;
  }
  // The rebuild rewrites thread, context and notify of free slots, so they are parked in the bitmap first and
  // cannot be handed out until the rebuild is over.
  EnterExclusiveLocked();
  HIXL_DISMISSABLE_GUARD(exclusive_guard, ([this]() { LeaveExclusive(); }));
  std::vector<uint32_t> parked;
  slot_bits_.ClaimAllFree(parked);
  if (parked.empty()) {
    return;  // 无空闲 slot 可重建，保留标志待下次 Acquire 再消费
  }
  device_abort_post_.store(false);
  HIXL_LOGI("[TransferPool] Rebuilding threads after device abort. device_id=%d slots=%zu", device_id_, parked.size());
  HIXL_DISMISSABLE_GUARD(unpark_guard, ([this, &parked]() {
                           for (const uint32_t idx : parked) {
                             // A slot that failed to rebuild is marked broken and keeps its bit, so it is
                             // neither handed out again nor returned like a usable free slot.
                             if (!slots_[idx].broken) {
                               slot_bits_.Release(idx);
                             }
                           }
                         }));

  ResetAbortSlotNotifyLocked(slots_[parked.front()]);  // 探测设备已从 abort 恢复（一次）

  if (DeleteStaleSlotContextsLocked(parked) != SUCCESS) {
    // The stale contexts are still in place, so no thread can be rebuilt: keep the flag and retry on the next
    // Acquire instead of freeing and reallocating threads on top of them.
    device_abort_post_.store(true);
    return;
  }
  const std::vector<uint32_t> rebuilt_idx = RebuildSlotThreadsLocked(parked);
  if (AddRebuiltSlotContextsLocked(rebuilt_idx) != SUCCESS) {
    HIXL_LOGE(FAILED, "[TransferPool] thread rebuild batch add ctx failed, mark %zu slots broken. device_id=%d",
              rebuilt_idx.size(), device_id_);
    for (const uint32_t idx : rebuilt_idx) {
      // The new thread has no transfer context on the device, so the slot must not be handed out again.
      slots_[idx].broken = true;
    }
  }
}

Status TransferPool::DeleteStaleSlotContextsLocked(const std::vector<uint32_t> &slot_indices) {
  std::vector<HixlTransferContextSyncEntry> del_entries;
  for (const uint32_t idx : slot_indices) {
    if (slots_[idx].thread != 0U) {
      del_entries.push_back(BuildSyncEntry(slots_[idx], TRANSFER_CONTEXT_OP_DELETE));
    }
  }
  const Status del_ret = DeleteTransferContextsLocked(del_entries);
  if (del_ret != SUCCESS) {
    HIXL_LOGE(del_ret, "[TransferPool] thread rebuild batch delete ctx failed. device_id=%d", device_id_);
  }
  return del_ret;
}

std::vector<uint32_t> TransferPool::RebuildSlotThreadsLocked(const std::vector<uint32_t> &slot_indices) {
  std::vector<uint32_t> rebuilt_idx;
  rebuilt_idx.reserve(slot_indices.size());
  const hixl::TemporaryRtContext rts_guard(rts_context_);
  for (const uint32_t idx : slot_indices) {
    Slot &slot = slots_[idx];
    if (slot.thread != 0U) {
      const HcclResult free_ret = HcommProxy::ThreadFree(&slot.thread, 1U);
      if (free_ret != HCCL_SUCCESS) {
        // The stale context was already deleted, so this slot can no longer be used; keep it parked (broken)
        // instead of returning it to the free list, matching the user-abort reinit failure path.
        slot.broken = true;
        HIXL_LOGE(FAILED,
                  "[TransferPool] thread rebuild free failed, mark slot broken. device_id=%d slot=%u thread=%lu ret=%d",
                  device_id_, idx, static_cast<uint64_t>(slot.thread), static_cast<int32_t>(free_ret));
        continue;
      }
      slot.thread = 0U;
    }
    uint32_t notify_num = kDefaultNotifyNumPerThread;
    const HcclResult alloc_ret = HcommProxy::ThreadAlloc(kDefaultEngine, kDefaultThreadNum, &notify_num, &slot.thread);
    if (alloc_ret != HCCL_SUCCESS) {
      slot.broken = true;
      HIXL_LOGE(FAILED, "[TransferPool] thread rebuild alloc failed, mark slot broken. device_id=%d slot=%u ret=%d",
                device_id_, idx, static_cast<int32_t>(alloc_ret));
      continue;
    }
    rebuilt_idx.push_back(idx);
  }
  return rebuilt_idx;
}

Status TransferPool::AddRebuiltSlotContextsLocked(const std::vector<uint32_t> &rebuilt_idx) {
  std::vector<HixlTransferContextSyncEntry> add_entries;
  add_entries.reserve(rebuilt_idx.size());
  for (const uint32_t idx : rebuilt_idx) {
    add_entries.push_back(BuildSyncEntry(slots_[idx], TRANSFER_CONTEXT_OP_ADD));
  }
  return SyncContextsLocked(add_entries, TRANSFER_CONTEXT_OP_ADD, TRANSFER_THREAD_STATE_INITIALIZED);
}

void TransferPool::Finalize() {
  HIXL_LOGI("[TransferPool] Finalize start. device_id=%d", device_id_);
  std::lock_guard<std::mutex> lock(mu_);
  if (ref_cnt_ == 0U) {
    HIXL_LOGI("[TransferPool] Finalize success. device_id=%d ref_cnt=0 already_finalized=1", device_id_);
    return;
  }
  ref_cnt_ -= 1U;
  if (ref_cnt_ != 0U) {
    HIXL_LOGI("[TransferPool] Finalize success. device_id=%d ref_cnt=%u defer_deinit=1", device_id_, ref_cnt_);
    return;
  }
  if (inited_) {
    EnterExclusiveLocked();
    HIXL_DISMISSABLE_GUARD(exclusive_guard, ([this]() { LeaveExclusive(); }));
    AbortInUseStreamsLocked();
    // The slot streams are stopped, so no kernel reads the arena any more. Release it before DeinitAllSlotsLocked
    // destroys rts_context_, and under that same context, so aclrtFree / HostUnregister still have a current
    // context.
    if (kernel_args_pool_ != nullptr) {
      const hixl::TemporaryRtContext rts_guard(rts_context_);
      kernel_args_pool_.reset();
    }
    kernel_args_mode_.reset();
    DeinitAllSlotsLocked();
  }
  HIXL_LOGI("[TransferPool] Finalize success. device_id=%d ref_cnt=%u", device_id_, ref_cnt_);
}

Status TransferPool::Acquire(SlotHandle *handle) {
  HIXL_LOGD("[TransferPool] Acquire start. device_id=%d", device_id_);
  HIXL_CHECK_NOTNULL(handle, "[TransferPool] Acquire handle is null, device_id=%d", device_id_);
  HIXL_CHK_BOOL_RET_STATUS(inited_.load(std::memory_order_acquire), FAILED,
                           "[TransferPool] Acquire failed: not initialized, device_id:%d", device_id_);
  if (device_abort_post_.load(std::memory_order_acquire)) {
    // Only the recovery after a device abort needs the pool lock.
    std::lock_guard<std::mutex> lock(mu_);
    EnsureThreadsRebuiltIfNeededLocked();
  }
  return AcquireSlot(handle);
}

Status TransferPool::AcquireSlot(SlotHandle *handle) {
  const auto claim_and_fill = [this, handle]() -> Status {
    HIXL_CHK_BOOL_RET_STATUS(inited_.load(std::memory_order_acquire), FAILED,
                             "[TransferPool] Acquire failed: not initialized, device_id:%d", device_id_);
    const int32_t idx = slot_bits_.TryClaim();
    if (idx < 0) {
      HIXL_EVENT("[TransferPool] Acquire failed: no free slots (device_id=%d, pool_size=%u)", device_id_, pool_size_);
      return RESOURCE_EXHAUSTED;
    }
    Slot &slot = slots_[static_cast<uint32_t>(idx)];
    // Clear the callback abort marker for the next use of this slot.
    slot.cb_aborted = false;
    FillHandleFromSlot(device_id_, static_cast<uint32_t>(idx), slot, handle);
    handle->dev_const_one = dev_const_one_;
    HIXL_LOGD("[TransferPool] Acquire slot success. device_id=%d index=%u", device_id_, idx);
    return SUCCESS;
  };
  if (!TryEnterDataOp()) {
    // A section that rewrites slots is running; stay serialized with it through the pool lock.
    std::lock_guard<std::mutex> lock(mu_);
    return claim_and_fill();
  }
  HIXL_DISMISSABLE_GUARD(data_op_guard, ([this]() { LeaveDataOp(); }));
  return claim_and_fill();
}

void TransferPool::Release(const SlotHandle &handle, bool reset_completion_flag) {
  HIXL_LOGD("[TransferPool] Release start. device_id=%d slot=%u", handle.device_id, handle.slot_index);
  if (handle.device_id != device_id_) {
    HIXL_LOGW("[TransferPool] Release device_id mismatch. pool=%d handle=%d slot=%u", device_id_, handle.device_id,
              handle.slot_index);
    return;
  }
  if (!TryEnterDataOp()) {
    std::lock_guard<std::mutex> lock(mu_);
    ReleaseSlot(handle, reset_completion_flag);
    return;
  }
  HIXL_DISMISSABLE_GUARD(data_op_guard, ([this]() { LeaveDataOp(); }));
  ReleaseSlot(handle, reset_completion_flag);
}

void TransferPool::ReleaseSlot(const SlotHandle &handle, bool reset_completion_flag) {
  if (handle.slot_index >= pool_size_) {
    HIXL_LOGW("[TransferPool] Release invalid slot index %u, valid range=[0, %u) (device_id=%d)", handle.slot_index,
              pool_size_, device_id_);
    return;
  }
  Slot &slot = slots_[handle.slot_index];
  if (slot.broken) {
    // The slot failed to initialize again after an abort and stays out of circulation until the next Initialize.
    HIXL_LOGW("[TransferPool] Release skipped for broken slot %u (device_id=%d)", handle.slot_index, device_id_);
    return;
  }
  if (!slot_bits_.IsTaken(handle.slot_index)) {
    HIXL_LOGW("[TransferPool] Release slot %u not in use (device_id=%d)", handle.slot_index, device_id_);
    return;
  }
  slot.launched_tasks = handle.launched_tasks;
  ResetSlotErrFlagLocked(handle.slot_index);
  if (reset_completion_flag) {
    ResetSlotFlagLocked(slot);
  }
  // 清 host 异常回调单次消费标志，防止污染下一个使用者。
  slot.cb_aborted = false;
  // The flags are reset before the slot becomes visible to other acquirers.
  if (!slot_bits_.Release(handle.slot_index)) {
    HIXL_LOGW("[TransferPool] Release slot %u was freed concurrently (device_id=%d)", handle.slot_index, device_id_);
  }
  HIXL_LOGD("[TransferPool] Release success. device_id=%d slot=%u", device_id_, handle.slot_index);
}

void TransferPool::Abort(const SlotHandle &handle) {
  HIXL_LOGD("[TransferPool] Abort start. device_id=%d slot=%u", handle.device_id, handle.slot_index);
  std::lock_guard<std::mutex> lock(mu_);
  if (!inited_) {
    HIXL_LOGD("[TransferPool] Abort success. device_id=%d slot=%u inited=0", handle.device_id, handle.slot_index);
    return;
  }
  if (handle.device_id != device_id_) {
    HIXL_LOGW("[TransferPool] Abort device_id mismatch. pool=%d handle=%d", device_id_, handle.device_id);
    return;
  }
  if (handle.slot_index >= pool_size_) {
    HIXL_LOGW("[TransferPool] Abort invalid slot index %u, valid range=[0, %u) (device_id=%d)", handle.slot_index,
              pool_size_, device_id_);
    return;
  }
  // The abort rewrites the slot and returns it to circulation, which must not overlap a release of it.
  EnterExclusiveLocked();
  AbortSlotByIndexLocked(handle.slot_index, handle.launched_tasks);
  LeaveExclusive();
  HIXL_LOGD("[TransferPool] Abort success. device_id=%d slot=%u", device_id_, handle.slot_index);
}

Status TransferPool::AbortSlotStream(const SlotHandle &handle) {
  std::lock_guard<std::mutex> lock(mu_);
  // A finalized pool has destroyed every slot context, so no stream of it can still be running.
  if (!inited_) {
    return SUCCESS;
  }
  if ((handle.device_id != device_id_) || (handle.slot_index >= pool_size_)) {
    return FAILED;
  }
  Slot &slot = slots_[handle.slot_index];
  // A slot without a live stream, or one whose stream was already aborted, cannot run a kernel.
  if (!slot_bits_.IsTaken(handle.slot_index) || slot.cb_aborted || (slot.stream == nullptr) || (slot.ctx == nullptr)) {
    return SUCCESS;
  }
  EnterExclusiveLocked();
  HIXL_DISMISSABLE_GUARD(exclusive_guard, ([this]() { LeaveExclusive(); }));
  const hixl::TemporaryRtContext ctx_guard(slot.ctx);
  const aclError abort_ret = aclrtStreamAbort(slot.stream);
  if (abort_ret != ACL_SUCCESS) {
    // Leave cb_aborted untouched so the slot teardown retries the abort.
    HIXL_LOGE(abort_ret, "[TransferPool] aclrtStreamAbort failed. device_id=%d slot=%u ret=0x%X", device_id_,
              handle.slot_index, static_cast<uint32_t>(abort_ret));
    return FAILED;
  }
  // Mark it so the slot teardown that follows does not abort the same stream a second time.
  slot.cb_aborted = true;
  HIXL_LOGI("[TransferPool] slot stream aborted for shared release. device_id=%d slot=%u", device_id_,
            handle.slot_index);
  return SUCCESS;
}

Status TransferPool::GetAllSlots(std::vector<SlotHandle> &out) const {
  HIXL_LOGD("[TransferPool] GetAllSlots start. device_id=%d", device_id_);
  std::lock_guard<std::mutex> lock(mu_);
  if (!inited_) {
    HIXL_LOGW("[TransferPool] GetAllSlots failed: pool is not initialized, device_id=%d", device_id_);
    return FAILED;
  }
  out.clear();
  out.reserve(pool_size_);
  for (uint32_t i = 0U; i < pool_size_; ++i) {
    const Slot &slot = slots_[i];
    SlotHandle h{};
    FillHandleFromSlot(device_id_, i, slot, &h);
    out.push_back(h);
  }
  HIXL_LOGD("[TransferPool] GetAllSlots success. device_id=%d slot_count=%zu", device_id_, out.size());
  return SUCCESS;
}

Status TransferPool::ResolveNotifyAddr() {
  HIXL_LOGD("[TransferPool] ResolveNotifyAddr start. device_id=%d", device_id_);
  std::lock_guard<std::mutex> lock(mu_);
  HIXL_CHK_BOOL_RET_STATUS(inited_, FAILED, "[TransferPool] ResolveNotifyAddr failed: not initialized, device_id:%d",
                           device_id_);
  // Notify addresses of every slot are rewritten here, which must not overlap a slot being handed out.
  EnterExclusiveLocked();
  HIXL_DISMISSABLE_GUARD(exclusive_guard, ([this]() { LeaveExclusive(); }));
  for (Slot &slot : slots_) {
    if (slot.notify_addr != 0U && slot.notify_len != 0U) {
      continue;
    }
    HIXL_CHK_STATUS_RET(ResolveNotifyAddressLocked(slot), "[TransferPool] ResolveNotifyAddressLocked failed");
  }
  HIXL_LOGD("[TransferPool] ResolveNotifyAddr success. device_id=%d slot_count=%zu", device_id_, slots_.size());
  return SUCCESS;
}

void TransferPool::FillHandleFromSlot(int32_t device_id, uint32_t index, const Slot &slot, SlotHandle *handle) {
  handle->device_id = device_id;
  handle->slot_index = index;
  handle->ctx = slot.ctx;
  handle->stream = slot.stream;
  handle->thread = slot.thread;
  handle->notify = slot.notify;
  handle->dev_const_one = nullptr;
  handle->notify_id = slot.notify_id;
  handle->notify_addr = slot.notify_addr;
  handle->notify_len = slot.notify_len;
  handle->err_flag_host_addr = slot.err_flag_host_addr;
  handle->err_flag_dev_addr = slot.err_flag_dev_addr;
  handle->flag_dev_addr = slot.flag_dev_addr;
  handle->launched_tasks = slot.launched_tasks;
  handle->ubmem_stream = slot.ubmem_stream;
}

Status TransferPool::InitAllSlotsLocked() {
  InitSlotBitmapLocked();
  for (uint32_t i = 0U; i < pool_size_; ++i) {
    Status ret = InitOneSlotLocked(slots_[i], i);
    if (ret != SUCCESS) {
      return ret;
    }
  }
  return SUCCESS;
}

Status TransferPool::InitOneSlotLocked(Slot &slot, uint32_t slot_index) const {
  slot.launched_tasks = 0;
  HIXL_CHK_STATUS_RET(EnsureContextLocked(slot), "[TransferPool] EnsureContextLocked failed");
  HIXL_CHK_STATUS_RET(EnsureDefaultStreamLocked(slot), "[TransferPool] EnsureDefaultStreamLocked failed");
  HIXL_CHK_STATUS_RET(EnsureThreadLocked(slot), "[TransferPool] EnsureThreadLocked failed");
  HIXL_CHK_STATUS_RET(EnsureNotifyLocked(slot, slot_index),
                      "[TransferPool] EnsureNotifyLocked failed, slot:%u, "
                      "device_id:%d",
                      slot_index, device_id_);
  AssignSlotErrFlagLocked(slot, slot_index);
  return SUCCESS;
}

Status TransferPool::ResolveNotifyAddressLocked(Slot &slot) const {
  slot.notify_addr = 0U;
  slot.notify_len = 0U;
  HIXL_CHECK_NOTNULL(slot.notify, "[TransferPool] ResolveNotifyAddressLocked notify is null");
  HIXL_CHK_STATUS_RET(NotifyAddrResolver::Resolve(device_id_, slot.notify, slot.notify_addr, slot.notify_len),
                      "[TransferPool] resolve notify address failed. device_id=%d notify_id=%u", device_id_,
                      slot.notify_id);
  HIXL_LOGD("[TransferPool] Resolved notify address. notify_id=%u addr=0x%llx len=%u", slot.notify_id,
            static_cast<unsigned long long>(slot.notify_addr), slot.notify_len);
  return SUCCESS;
}

void TransferPool::AbortSlotByIndexLocked(uint32_t slot_index, uint64_t launched) {
  if (slot_index >= pool_size_) {
    return;
  }
  Slot &slot = slots_[slot_index];
  if (!slot_bits_.IsTaken(slot_index)) {
    return;
  }

  AbortSlotRuntimeLocked(slot);
  uint64_t dev_dispatched = 0;
  const Status sync_ret = DeleteSlotThreadContextForAbortLocked(slot, slot_index, &dev_dispatched);
  if (sync_ret == SUCCESS && launched != dev_dispatched) {
    HIXL_EVENT("[TransferPool] Slot task count mismatch on abort: slot=%u launched=%lu device_dispatched=%lu",
               slot_index, launched, dev_dispatched);
  }
  DestroySlotContextForAbortLocked(slot, slot_index);
  // aclrtCreateContext makes the rebuilt slot current. Restore the caller's context even if reinitialization fails.
  const hixl::TemporaryRtContext restore_caller(nullptr);
  Status ret = ReinitSlotAfterAbortLocked(slot, slot_index);
  if (ret == SUCCESS) {
    ReturnSlotToFreeListLocked(slot_index);
  }
}

void TransferPool::AbortInUseStreamsLocked() const {
  for (uint32_t i = 0U; i < pool_size_; ++i) {
    if (slot_bits_.IsTaken(i)) {
      AbortInUseStreamLocked(slots_[i]);
    }
  }
}

void TransferPool::AbortInUseStreamLocked(const Slot &slot) {
  hixl::TemporaryRtContext guard(slot.ctx);
  if (slot.ubmem_stream != nullptr) {
    HIXL_CHK_ACL(aclrtStreamStop(slot.ubmem_stream), "[TransferPool] aclrtStreamStop ubmem stream failed in Finalize");
  }
  // host 异常回调已 abort 过该 slot 的 stream 时跳过，避免二次 abort。
  if (!slot.cb_aborted && slot.stream != nullptr) {
    HIXL_CHK_ACL(aclrtStreamAbort(slot.stream), "[TransferPool] aclrtStreamAbort failed in Finalize");
  }
}

void TransferPool::AbortSlotRuntimeLocked(Slot &slot) const {
  // Abort drains the host-visible stream that memcpy submissions use. The device-only AICPU worker
  // stream has no host-visible completion, so destroying it releases the device resources after abort.
  {
    hixl::TemporaryRtContext guard(slot.ctx);
    if (!slot.cb_aborted && slot.stream != nullptr) {
      HIXL_CHK_ACL(aclrtStreamAbort(slot.stream), "[TransferPool] aclrtStreamAbort failed");
    }
  }
  (void)DestroyUbMemStreamLocked(slot);
  slot.stream = nullptr;
  ResetAbortSlotNotifyLocked(slot);
}

void TransferPool::ResetAbortSlotNotifyLocked(Slot &slot) {
  if (slot.notify == nullptr) {
    return;
  }
  const hixl::TemporaryRtContext guard(slot.ctx);
  aclrtNotify *notify_ptr = &slot.notify;
  // 设备在 stop/abort 窗口时 aclrtNotifyBatchReset 在 host 侧快速返 107022(DEVICE_TASK_ABORT)；
  // 隔 interval 重试，DeviceClean 恢复 status 后成功，再往下走销毁+重建。
  constexpr uint32_t kAbortRetryIntervalMs = 20U;
  constexpr uint32_t kAbortRetryTotalMs = 60000U;
  uint32_t waited = 0U;
  while (true) {
    const aclError reset_ret = aclrtNotifyBatchReset(notify_ptr, static_cast<size_t>(1));
    if (reset_ret == ACL_SUCCESS) {
      return;
    }
    if (reset_ret != ACL_ERROR_RT_DEVICE_TASK_ABORT || waited >= kAbortRetryTotalMs) {
      HIXL_LOGE(FAILED, "[TransferPool] aclrtNotifyBatchReset failed in abort, notify=%p ret=0x%X", slot.notify,
                static_cast<uint32_t>(reset_ret));
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(kAbortRetryIntervalMs));
    waited += kAbortRetryIntervalMs;
  }
}

Status TransferPool::DeleteSlotThreadContextForAbortLocked(Slot &slot, uint32_t slot_index,
                                                           uint64_t *out_dispatched) const {
  Status sync_ret = SUCCESS;
  if (slot.thread != 0U) {
    sync_ret =
        SyncOneTransferContextLocked(slot, TRANSFER_CONTEXT_OP_DELETE, TRANSFER_THREAD_STATE_DELETED, out_dispatched);
    HIXL_CHK_STATUS(sync_ret,
                    "[TransferPool] delete transfer context failed in AbortSlotByIndexLocked, slot=%u device_id=%d",
                    slot_index, device_id_);
  }
  if (slot.thread != 0U) {
    const ThreadHandle thread = slot.thread;
    const hixl::TemporaryRtContext rts_guard(rts_context_);
    const auto free_ret = HcommProxy::ThreadFree(&slot.thread, 1U);
    HIXL_CHK_ACL(free_ret, "[TransferPool] HcommThreadFree failed in AbortSlotByIndexLocked, device_id=%d, thread=%lu",
                 device_id_, static_cast<uint64_t>(thread));
    HIXL_EVENT("[TransferPool] slot thread free success, device_id=%d, thread=%lu, scene=abort", device_id_,
               static_cast<uint64_t>(thread));
    slot.thread = 0U;
  }
  return sync_ret;
}

void TransferPool::DestroySlotContextForAbortLocked(Slot &slot, uint32_t slot_index) const {
  if (slot.ctx != nullptr) {
    HIXL_CHK_ACL(aclrtDestroyContext(slot.ctx),
                 "[TransferPool] aclrtDestroyContext failed for slot, slot:%u, "
                 "device_id:%d",
                 slot_index, device_id_);
    slot.ctx = nullptr;
    slot.stream = nullptr;
    slot.cb_aborted = false;
  }
}

void TransferPool::CleanupSlotAfterAbortReinitFailureLocked(Slot &slot, uint32_t slot_index) const {
  ResetAbortSlotNotifyLocked(slot);
  (void)DeleteSlotThreadContextForAbortLocked(slot, slot_index);
  DestroySlotContextForAbortLocked(slot, slot_index);
  // The slot keeps its bit, so it is neither handed out nor returned by a later release of its owner.
  slot.broken = true;
}

Status TransferPool::ReinitSlotAfterAbortLocked(Slot &slot, uint32_t slot_index) const {
  Status ret = InitOneSlotLocked(slot, slot_index);
  if (ret != SUCCESS) {
    HIXL_LOGE(ret, "[TransferPool] AbortSlotByIndexLocked re-init failed slot=%u device_id=%d", slot_index, device_id_);
    CleanupSlotAfterAbortReinitFailureLocked(slot, slot_index);
    return ret;
  }
  ret = SyncOneTransferContextLocked(slot, TRANSFER_CONTEXT_OP_ADD, TRANSFER_THREAD_STATE_INITIALIZED);
  if (ret != SUCCESS) {
    HIXL_LOGE(ret, "[TransferPool] AbortSlotByIndexLocked add context failed slot=%u device_id=%d", slot_index,
              device_id_);
    CleanupSlotAfterAbortReinitFailureLocked(slot, slot_index);
    return ret;
  }
  return SUCCESS;
}

void TransferPool::ReturnSlotToFreeListLocked(uint32_t slot_index) {
  ResetSlotErrFlagLocked(slot_index);
  Slot &slot = slots_[slot_index];
  ResetSlotFlagLocked(slot);
  slot.broken = false;
  slot_bits_.Release(slot_index);
}

Status TransferPool::EnsureNotifyLocked(Slot &slot, uint32_t slot_index) const {
  if (slot.notify == nullptr) {
    ResetNotifyResourcesLocked(slot);
    HIXL_CHK_STATUS_RET(CreateNotifyLocked(slot, slot_index),
                        "[TransferPool] CreateNotifyLocked failed, slot:%u, device_id:%d", slot_index, device_id_);
  }
  return SUCCESS;
}

void TransferPool::ResetNotifyResourcesLocked(Slot &slot) const {
  if (slot.notify != nullptr) {
    HIXL_CHK_ACL(aclrtDestroyNotify(slot.notify), "[TransferPool] aclrtDestroyNotify slot notify failed. device_id=%d",
                 device_id_);
    slot.notify = nullptr;
  }
  slot.notify_id = 0U;
  slot.notify_addr = 0U;
  slot.notify_len = 0U;
}

Status TransferPool::CreateNotifyLocked(Slot &slot, uint32_t slot_index) const {
  HIXL_CHK_ACL_RET(aclrtCreateNotify(&slot.notify, ACL_NOTIFY_DEVICE_USE_ONLY),
                   "[TransferPool] aclrtCreateNotify failed, slot:%u, device_id:%d", slot_index, device_id_);
  HIXL_CHK_ACL_RET(aclrtGetNotifyId(slot.notify, &slot.notify_id),
                   "[TransferPool] aclrtGetNotifyId failed, slot:%u, device_id:%d", slot_index, device_id_);
  HIXL_LOGD("[TransferPool] Created notify. notify_id=%u", slot.notify_id);
  return SUCCESS;
}

void TransferPool::DeinitAllSlotsLocked() {
  std::vector<HixlTransferContextSyncEntry> entries = BuildSyncEntriesFromSlots(slots_, TRANSFER_CONTEXT_OP_DELETE);
  if (!entries.empty()) {
    HIXL_CHK_STATUS(DeleteTransferContextsLocked(entries),
                    "[TransferPool] delete transfer contexts failed in DeinitAllSlotsLocked, device_id=%d", device_id_);
  }
  if (dev_const_one_ != nullptr) {
    const hixl::TemporaryRtContext rts_guard(rts_context_);
    HIXL_CHK_ACL(aclrtFree(dev_const_one_), "[TransferPool] aclrtFree dev_const_one_ failed. device_id=%d", device_id_);
    dev_const_one_ = nullptr;
    HIXL_LOGI("[TransferPool] released dev_const_one_ on device %d", device_id_);
  }
  for (uint32_t i = 0U; i < pool_size_; ++i) {
    if ((slots_[i].ctx != nullptr) || (slots_[i].stream != nullptr) || (slots_[i].thread != 0U) ||
        (slots_[i].notify != nullptr) || (slots_[i].ubmem_stream != nullptr)) {
      HIXL_CHK_STATUS(DestroySlotLocked(slots_[i], false),
                      "[TransferPool] DeinitAllSlotsLocked destroy slot failed, idx=%u", i);
    }
    slots_[i] = Slot{};
  }
  if (flag_device_base_ != nullptr) {
    const hixl::TemporaryRtContext rts_guard(rts_context_);
    FreeFlagBlockLocked();
  }
  if ((err_flag_host_base_ != nullptr) || (err_flag_device_base_ != nullptr)) {
    const hixl::TemporaryRtContext rts_guard(rts_context_);
    FreeErrFlagMemLocked();
  }
  // Stop lock-free readers before unloading kernel binaries and tearing down resources.
  inited_.store(false, std::memory_order_release);
  atomic_batch_get_.store(nullptr, std::memory_order_release);
  atomic_batch_put_.store(nullptr, std::memory_order_release);
  atomic_ubmem_read_.store(nullptr, std::memory_order_release);
  atomic_ubmem_write_.store(nullptr, std::memory_order_release);
  if (kernel_bin_handle_ != nullptr) {
    const hixl::TemporaryRtContext rts_guard(rts_context_);
    HIXL_CHK_ACL(aclrtBinaryUnLoad(kernel_bin_handle_),
                 "[TransferPool] aclrtBinaryUnLoad kernel binary failed. device_id=%d", device_id_);
    kernel_bin_handle_ = nullptr;
    device_func_handles_ = {};
  }
  if (rts_context_ != nullptr) {
    HIXL_LOGI("[TransferPool] destroying rts context %p", rts_context_);
    HIXL_CHK_ACL(aclrtDestroyContext(rts_context_),
                 "[TransferPool] aclrtDestroyContext rts_context_ failed. device_id=%d", device_id_);
    rts_context_ = nullptr;
  }
  slots_.clear();
  pool_size_ = 0U;
  slot_bits_.Reset();
}

Status TransferPool::EnsureContextLocked(Slot &slot) const {
  if (slot.ctx != nullptr) {
    return SUCCESS;
  }
  aclrtContext ctx = nullptr;
  HIXL_CHK_ACL_RET(aclrtCreateContext(&ctx, device_id_),
                   "[TransferPool] aclrtCreateContext slot ctx failed. device_id=%d", device_id_);
  slot.ctx = ctx;
  return SUCCESS;
}

Status TransferPool::EnsureDefaultStreamLocked(Slot &slot) const {
  if (slot.stream != nullptr) {
    return SUCCESS;
  }
  HIXL_CHK_BOOL_RET_STATUS(slot.ctx != nullptr, FAILED, "[TransferPool] EnsureDefaultStreamLocked: slot.ctx is null");
  const hixl::TemporaryRtContext guard(slot.ctx);
  aclrtStream stream = nullptr;
  HIXL_CHK_ACL_RET(aclrtCtxGetCurrentDefaultStream(&stream),
                   "[TransferPool] aclrtCtxGetCurrentDefaultStream failed. device_id=%d", device_id_);
  HIXL_CHK_ACL_RET(aclrtSetStreamFailureMode(stream, ACL_STOP_ON_FAILURE),
                   "[TransferPool] aclrtSetStreamFailureMode failed. device_id=%d", device_id_);
  slot.stream = stream;
  return SUCCESS;
}

Status TransferPool::EnsureThreadLocked(Slot &slot) const {
  if (slot.thread != 0U) {
    return SUCCESS;
  }
  uint32_t notify_num = kDefaultNotifyNumPerThread;
  HIXL_CHK_HCCL_RET(HcommProxy::ThreadAlloc(kDefaultEngine, kDefaultThreadNum, &notify_num, &slot.thread));
  HIXL_EVENT("[TransferPool] slot thread alloc success, device_id=%d, thread=%lu", device_id_,
             static_cast<uint64_t>(slot.thread));
  return SUCCESS;
}

Status TransferPool::CreateUbMemStreamLocked(Slot &slot) const {
  if (slot.ubmem_stream != nullptr) {
    return SUCCESS;
  }
  HIXL_CHK_BOOL_RET_STATUS(slot.ctx != nullptr, FAILED, "[TransferPool] CreateUbMemStreamLocked: slot.ctx is null");
  const hixl::TemporaryRtContext guard(slot.ctx);
  aclrtStream stream = nullptr;
  HIXL_CHK_ACL_RET(aclrtCreateStreamWithConfig(&stream, 0U, ACL_STREAM_DEVICE_USE_ONLY),
                   "[TransferPool] aclrtCreateStreamWithConfig ubmem stream failed. device_id=%d", device_id_);
  slot.ubmem_stream = stream;
  return SUCCESS;
}

void TransferPool::DestroyUbMemStreamLocked(Slot &slot) const {
  if (slot.ubmem_stream == nullptr) {
    return;
  }
  const hixl::TemporaryRtContext guard(slot.ctx);
  HIXL_CHK_ACL(aclrtDestroyStream(slot.ubmem_stream),
               "[TransferPool] aclrtDestroyStream ubmem stream failed. device_id=%d", device_id_);
  slot.ubmem_stream = nullptr;
}

bool TransferPool::IsInitialized() const {
  std::lock_guard<std::mutex> lock(mu_);
  return inited_;
}

bool TransferPool::IsHostExceptionEnabled() const {
  std::lock_guard<std::mutex> lock(mu_);
  return host_exception_enabled_;
}

Status TransferPool::EnsureUbMemStream(SlotHandle &handle) {
  std::lock_guard<std::mutex> lock(mu_);
  HIXL_CHK_BOOL_RET_STATUS(inited_, FAILED, "[TransferPool] EnsureUbMemStream failed: not initialized, device_id:%d",
                           device_id_);
  HIXL_CHK_BOOL_RET_STATUS(handle.device_id == device_id_, PARAM_INVALID,
                           "[TransferPool] EnsureUbMemStream device_id mismatch. pool=%d handle=%d", device_id_,
                           handle.device_id);
  HIXL_CHK_BOOL_RET_STATUS(handle.slot_index < pool_size_, PARAM_INVALID,
                           "[TransferPool] EnsureUbMemStream invalid slot index %u, valid range=[0, %u) (device_id=%d)",
                           handle.slot_index, pool_size_, device_id_);
  Slot &slot = slots_[handle.slot_index];
  HIXL_CHK_BOOL_RET_STATUS(slot_bits_.IsTaken(handle.slot_index), FAILED,
                           "[TransferPool] EnsureUbMemStream slot %u is not in use", handle.slot_index);
  HIXL_CHK_STATUS_RET(CreateUbMemStreamLocked(slot), "[TransferPool] CreateUbMemStreamLocked failed, slot=%u",
                      handle.slot_index);
  handle.ubmem_stream = slot.ubmem_stream;
  return SUCCESS;
}

Status TransferPool::EnsureDevConstOneLocked() {
  if (dev_const_one_ != nullptr) {
    return SUCCESS;
  }
  HIXL_CHK_ACL_RET(aclrtMalloc(&dev_const_one_, sizeof(uint64_t), ACL_MEM_MALLOC_NORMAL_ONLY),
                   "[TransferPool] aclrtMalloc dev_const_one_ failed. device_id=%d size=%zu bytes", device_id_,
                   sizeof(uint64_t));
  constexpr uint64_t host_one = 1U;
  HIXL_CHK_ACL_RET(
      aclrtMemcpy(dev_const_one_, sizeof(uint64_t), &host_one, sizeof(uint64_t), ACL_MEMCPY_HOST_TO_DEVICE),
      "[TransferPool] aclrtMemcpy dev_const_one_ failed. device_id=%d size=%zu bytes", device_id_, sizeof(uint64_t));
  HIXL_LOGI("[TransferPool] dev_const_one initialized at %p on device %d", dev_const_one_, device_id_);
  return SUCCESS;
}

Status TransferPool::AllocErrFlagHostMappedLocked(uint64_t total_size, uint32_t logic_dev_id) {
  err_flag_from_device_ = false;
  void *host_va = nullptr;
  HIXL_CHK_ACL_RET(aclrtMallocHost(&host_va, total_size),
                   "[TransferPool] aclrtMallocHost err_flag failed. device_id=%d size=%lu bytes", device_id_,
                   total_size);
  HIXL_DISMISSABLE_GUARD(err_flag_guard, ([this, &host_va]() {
                           if (host_va != nullptr) {
                             HIXL_CHK_ACL(aclrtFreeHost(host_va),
                                          "[TransferPool] aclrtFreeHost err_flag failed. device_id=%d", device_id_);
                             host_va = nullptr;
                           }
                           err_flag_host_base_ = nullptr;
                           err_flag_device_base_ = nullptr;
                         }));
  HIXL_CHK_ACL_RET(aclrtMemset(host_va, total_size, 0, total_size),
                   "[TransferPool] aclrtMemset err_flag failed. device_id=%d size=%lu bytes", device_id_, total_size);

  void *device_va = nullptr;
  const Status reg_ret =
      AscendHalProxy::HostRegister(host_va, total_size, kHostMemMapDevPcieTh, logic_dev_id, &device_va);
  if (reg_ret != SUCCESS) {
    HIXL_LOGW(
        "[TransferPool] halHostRegister HOST_MEM_MAP_DEV_PCIE_TH failed, continue without device mapping. "
        "ret=%d size=%lu bytes device_id=%d logic_dev_id=%u",
        static_cast<int32_t>(reg_ret), total_size, device_id_, logic_dev_id);
    return SUCCESS;
  }

  err_flag_host_base_ = host_va;
  err_flag_device_base_ = device_va;
  HIXL_DISMISS_GUARD(err_flag_guard);
  return SUCCESS;
}

Status TransferPool::AllocErrFlagDeviceMappedLocked(uint64_t total_size, uint32_t logic_dev_id) {
  err_flag_from_device_ = true;
  void *device_va = nullptr;
  HIXL_DISMISSABLE_GUARD(err_flag_guard, ([this, &device_va]() {
                           if (device_va != nullptr) {
                             HIXL_CHK_ACL(aclrtFree(device_va),
                                          "[TransferPool] aclrtFree err_flag device failed. device_id=%d", device_id_);
                             device_va = nullptr;
                           }
                           err_flag_host_base_ = nullptr;
                           err_flag_device_base_ = nullptr;
                           err_flag_from_device_ = false;
                         }));
  HIXL_CHK_ACL_RET(aclrtMalloc(&device_va, total_size, static_cast<aclrtMemMallocPolicy>(ACL_MEM_TYPE_HIGH_BAND_WIDTH)),
                   "[TransferPool] aclrtMalloc err_flag device failed. device_id=%d size=%lu bytes", device_id_,
                   total_size);
  HIXL_CHK_ACL_RET(aclrtMemset(device_va, total_size, 0, total_size),
                   "[TransferPool] aclrtMemset err_flag failed. device_id=%d size=%lu bytes", device_id_, total_size);

  void *host_va = nullptr;
  const Status reg_ret = AscendHalProxy::HostRegister(device_va, total_size, kDevSvmMapHost, logic_dev_id, &host_va);
  if (reg_ret != SUCCESS) {
    HIXL_LOGW(
        "[TransferPool] halHostRegister DEV_SVM_MAP_HOST failed, continue without host mapping. "
        "ret=%d size=%lu bytes device_id=%d logic_dev_id=%u",
        static_cast<int32_t>(reg_ret), total_size, device_id_, logic_dev_id);
    return SUCCESS;
  }

  err_flag_device_base_ = device_va;
  err_flag_host_base_ = host_va;
  HIXL_DISMISS_GUARD(err_flag_guard);
  return SUCCESS;
}

Status TransferPool::EnsureErrFlagMemLocked() {
  if ((err_flag_host_base_ != nullptr) || (err_flag_device_base_ != nullptr)) {
    return SUCCESS;
  }
  const uint64_t total_size = static_cast<uint64_t>(pool_size_) * sizeof(uint8_t);
  int32_t logic_dev_id = 0;
  HIXL_CHK_ACL_RET(aclrtGetLogicDevIdByUserDevId(device_id_, &logic_dev_id),
                   "[TransferPool] aclrtGetLogicDevIdByUserDevId failed. device_id=%d logic_dev_id=%d", device_id_,
                   logic_dev_id);
  bool from_device = false;
  HIXL_CHK_STATUS_RET(SharedMemOwnedByDevice(device_id_, from_device),
                      "[TransferPool] SharedMemOwnedByDevice failed. device_id=%d", device_id_);
  // Same rule as the kernel argument arena.
  if (from_device) {
    HIXL_CHK_STATUS_RET(AllocErrFlagDeviceMappedLocked(total_size, static_cast<uint32_t>(logic_dev_id)),
                        "[TransferPool] AllocErrFlagDeviceMappedLocked failed. device_id=%d size=%lu bytes", device_id_,
                        total_size);
  } else {
    HIXL_CHK_STATUS_RET(AllocErrFlagHostMappedLocked(total_size, static_cast<uint32_t>(logic_dev_id)),
                        "[TransferPool] AllocErrFlagHostMappedLocked failed. device_id=%d size=%lu bytes", device_id_,
                        total_size);
  }
  HIXL_LOGI(
      "[TransferPool] err_flag block initialized. host=%p device_base=%p size=%lu bytes device_id=%d "
      "from_device=%d",
      err_flag_host_base_, err_flag_device_base_, total_size, device_id_, static_cast<int32_t>(err_flag_from_device_));
  return SUCCESS;
}

void TransferPool::FreeErrFlagMemLocked() {
  void *reg_src = err_flag_from_device_ ? err_flag_device_base_ : err_flag_host_base_;
  const bool mapped = (err_flag_host_base_ != nullptr) && (err_flag_device_base_ != nullptr);
  if (mapped && (reg_src != nullptr)) {
    int32_t logic_dev_id = 0;
    const aclError logic_ret = aclrtGetLogicDevIdByUserDevId(device_id_, &logic_dev_id);
    if (logic_ret == ACL_SUCCESS) {
      HIXL_CHK_STATUS(AscendHalProxy::HostUnregister(reg_src, static_cast<uint32_t>(logic_dev_id)),
                      "[TransferPool] HostUnregister failed. device_id=%d logic_dev_id=%d", device_id_, logic_dev_id);
    } else {
      HIXL_LOGW(
          "[TransferPool] aclrtGetLogicDevIdByUserDevId failed on free, skip HostUnregister. ret=%d "
          "device_id=%d logic_dev_id=%d",
          static_cast<int32_t>(logic_ret), device_id_, logic_dev_id);
    }
  }
  if (err_flag_from_device_) {
    if (err_flag_device_base_ != nullptr) {
      HIXL_CHK_ACL(aclrtFree(err_flag_device_base_), "[TransferPool] aclrtFree err_flag device failed. device_id=%d",
                   device_id_);
    }
  } else if (err_flag_host_base_ != nullptr) {
    HIXL_CHK_ACL(aclrtFreeHost(err_flag_host_base_), "[TransferPool] aclrtFreeHost err_flag failed. device_id=%d",
                 device_id_);
  }
  err_flag_host_base_ = nullptr;
  err_flag_device_base_ = nullptr;
  err_flag_from_device_ = false;
}

void TransferPool::AssignSlotErrFlagLocked(Slot &slot, uint32_t slot_index) const {
  if ((err_flag_host_base_ == nullptr) || (err_flag_device_base_ == nullptr)) {
    return;
  }
  uint8_t *host_base = static_cast<uint8_t *>(err_flag_host_base_);
  uint8_t *device_base = static_cast<uint8_t *>(err_flag_device_base_);
  slot.err_flag_host_addr = host_base + slot_index;
  slot.err_flag_dev_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(device_base + slot_index));
}

void TransferPool::ResetSlotErrFlagLocked(uint32_t slot_index) const {
  if (err_flag_host_base_ == nullptr) {
    return;
  }
  uint8_t *host_base = static_cast<uint8_t *>(err_flag_host_base_);
  __atomic_store_n(&host_base[slot_index], 0U, __ATOMIC_RELEASE);
}

Status TransferPool::EnsureFlagBlockLocked() {
  if (flag_device_base_ != nullptr) {
    return SUCCESS;
  }
  const uint64_t total_size = static_cast<uint64_t>(pool_size_) * sizeof(uint64_t);
  // RDMA reads and stream wait/write tasks access the flags in device memory.
  const aclError alloc_ret =
      aclrtMalloc(&flag_device_base_, total_size, static_cast<aclrtMemMallocPolicy>(ACL_MEM_TYPE_HIGH_BAND_WIDTH));
  if (alloc_ret != ACL_SUCCESS) {
    flag_device_base_ = nullptr;
    HIXL_LOGE(alloc_ret, "[TransferPool] aclrtMalloc flag block failed. ret=%d device_id=%d size=%lu bytes",
              static_cast<int32_t>(alloc_ret), device_id_, total_size);
    return static_cast<Status>(alloc_ret);
  }
  const aclError memset_ret = aclrtMemset(flag_device_base_, total_size, 0, total_size);
  if (memset_ret != ACL_SUCCESS) {
    HIXL_LOGE(memset_ret, "[TransferPool] aclrtMemset flag block failed. ret=%d device_id=%d size=%lu bytes",
              static_cast<int32_t>(memset_ret), device_id_, total_size);
    FreeFlagBlockLocked();
    return static_cast<Status>(memset_ret);
  }
  for (size_t i = 0U; i < slots_.size(); ++i) {
    slots_[i].flag_dev_addr = reinterpret_cast<uint64_t>(flag_device_base_) + i * sizeof(uint64_t);
  }
  HIXL_LOGI("[TransferPool] flag block initialized. device_base=%p size=%lu bytes device_id=%d", flag_device_base_,
            total_size, device_id_);
  return SUCCESS;
}

void TransferPool::ResetSlotFlagLocked(Slot &slot) const {
  if (slot.flag_dev_addr == 0U) {
    return;
  }
  void *addr = reinterpret_cast<void *>(static_cast<uintptr_t>(slot.flag_dev_addr));
  const hixl::TemporaryRtContext guard(slot.ctx != nullptr ? slot.ctx : rts_context_);
  HIXL_CHK_ACL(aclrtMemset(addr, sizeof(uint64_t), 0, sizeof(uint64_t)),
               "[TransferPool] reset slot flag failed. device_id=%d addr=%p size=%zu bytes", device_id_, addr,
               sizeof(uint64_t));
}

void TransferPool::FreeFlagBlockLocked() {
  if (flag_device_base_ != nullptr) {
    HIXL_CHK_ACL(aclrtFree(flag_device_base_), "[TransferPool] aclrtFree flag block failed. device_id=%d", device_id_);
  }
  flag_device_base_ = nullptr;
}

Status TransferPool::EnsureDeviceKernelsLocked() {
  if ((device_func_handles_.batch_get != nullptr) && (device_func_handles_.batch_put != nullptr) &&
      (device_func_handles_.sync_transfer_context != nullptr)) {
    return SUCCESS;
  }
  HIXL_CHECK_NOTNULL(rts_context_, "[TransferPool] rts_context_ is null when loading device kernels");
  const hixl::TemporaryRtContext rts_guard(rts_context_);
  HIXL_CHK_STATUS_RET(hixl::LoadDeviceKernelAndGetHandles(kDeviceFuncGet, kDeviceFuncPut, kernel_bin_handle_,
                                                          device_func_handles_, kDeviceFuncSyncContext),
                      "[TransferPool] LoadDeviceKernelAndGetHandles failed. device_id=%d", device_id_);
  HIXL_CHECK_NOTNULL(device_func_handles_.batch_get, "[TransferPool] batch get func is null");
  HIXL_CHECK_NOTNULL(device_func_handles_.batch_put, "[TransferPool] batch put func is null");
  HIXL_CHECK_NOTNULL(device_func_handles_.sync_transfer_context, "[TransferPool] sync transfer context func is null");
  atomic_batch_get_.store(device_func_handles_.batch_get, std::memory_order_release);
  atomic_batch_put_.store(device_func_handles_.batch_put, std::memory_order_release);
  HIXL_CHK_STATUS_RET(LoadOptionalUbMemKernelsLocked(),
                      "[TransferPool] LoadOptionalUbMemKernelsLocked failed. device_id=%d", device_id_);
  return SUCCESS;
}

Status TransferPool::LoadOptionalUbMemKernelsLocked() {
  std::vector<aclrtFuncHandle> handles;
  const Status ret = LoadDeviceKernelFunctions({kUbMemFuncRead, kUbMemFuncWrite}, kernel_bin_handle_, handles);
  if (ret != SUCCESS || handles.size() != 2U || handles[0U] == nullptr || handles[1U] == nullptr) {
    HIXL_LOGW("[TransferPool] UbMem AICPU kernels are unavailable, device_id=%d ret=%u handles=%zu", device_id_,
              static_cast<uint32_t>(ret), handles.size());
    device_func_handles_.ubmem_batch_read = nullptr;
    device_func_handles_.ubmem_batch_write = nullptr;
    atomic_ubmem_read_.store(nullptr, std::memory_order_release);
    atomic_ubmem_write_.store(nullptr, std::memory_order_release);
    return SUCCESS;
  }
  device_func_handles_.ubmem_batch_read = handles[0U];
  device_func_handles_.ubmem_batch_write = handles[1U];
  atomic_ubmem_read_.store(handles[0U], std::memory_order_release);
  atomic_ubmem_write_.store(handles[1U], std::memory_order_release);
  return SUCCESS;
}

Status TransferPool::LaunchSyncContextKernelLocked(std::vector<HixlTransferContextSyncEntry> &entries,
                                                   std::vector<uint32_t> &states, bool readback_entries) const {
  HIXL_CHECK_NOTNULL(device_func_handles_.sync_transfer_context,
                     "[TransferPool] sync transfer context func is null when launching sync context kernel");
  HIXL_CHECK_NOTNULL(rts_context_, "[TransferPool] rts_context_ is null when launching sync context kernel");
  HIXL_CHK_BOOL_RET_STATUS(!entries.empty(), PARAM_INVALID, "[TransferPool] sync context entries are empty");
  const hixl::TemporaryRtContext rts_guard(rts_context_);
  const size_t entry_bytes = entries.size() * sizeof(HixlTransferContextSyncEntry);
  void *dev_entries = nullptr;
  HIXL_CHK_ACL_RET(aclrtMalloc(&dev_entries, entry_bytes, ACL_MEM_MALLOC_NORMAL_ONLY),
                   "[TransferPool] aclrtMalloc sync context entries failed. size=%zu bytes device_id=%d", entry_bytes,
                   device_id_);
  HIXL_DISMISSABLE_GUARD(free_dev_entries, ([dev_entries]() {
                           HIXL_CHK_ACL(aclrtFree(dev_entries), "[TransferPool] aclrtFree sync context entries failed");
                         }));
  states.assign(entries.size(), TRANSFER_THREAD_STATE_DELETED);
  const size_t state_bytes = states.size() * sizeof(uint32_t);
  void *dev_states = nullptr;
  HIXL_CHK_ACL_RET(aclrtMalloc(&dev_states, state_bytes, ACL_MEM_MALLOC_NORMAL_ONLY),
                   "[TransferPool] aclrtMalloc sync context states failed. size=%zu bytes device_id=%d", state_bytes,
                   device_id_);
  HIXL_DISMISSABLE_GUARD(free_dev_states, ([dev_states]() {
                           HIXL_CHK_ACL(aclrtFree(dev_states), "[TransferPool] aclrtFree sync context states failed");
                         }));
  HIXL_CHK_ACL_RET(aclrtMemcpy(dev_entries, entry_bytes, entries.data(), entry_bytes, ACL_MEMCPY_HOST_TO_DEVICE),
                   "[TransferPool] aclrtMemcpy sync context entries H2D failed. size=%zu bytes device_id=%d",
                   entry_bytes, device_id_);
  HixlTransferContextSyncParam param{};
  param.entry_list_addr = PtrToValue(dev_entries);
  param.state_list_addr = PtrToValue(dev_states);
  param.entry_num = static_cast<uint32_t>(entries.size());
  param.version = kHixlSyncParamVersion;
  param.host_exception_enabled = host_exception_enabled_;
  HIXL_CHK_STATUS_RET(LaunchSyncContextKernelOnStreamLocked(param),
                      "[TransferPool] launch HixlSyncTransferContext kernel failed. entries=%u device_id=%d",
                      param.entry_num, device_id_);
  HIXL_CHK_ACL_RET(aclrtMemcpy(states.data(), state_bytes, dev_states, state_bytes, ACL_MEMCPY_DEVICE_TO_HOST),
                   "[TransferPool] aclrtMemcpy sync context states D2H failed. size=%zu bytes device_id=%d",
                   state_bytes, device_id_);
  if (readback_entries) {
    HIXL_CHK_ACL_RET(aclrtMemcpy(entries.data(), entry_bytes, dev_entries, entry_bytes, ACL_MEMCPY_DEVICE_TO_HOST),
                     "[TransferPool] aclrtMemcpy sync context entries D2H failed. size=%zu bytes device_id=%d",
                     entry_bytes, device_id_);
  }
  HIXL_LOGD("[TransferPool] Launch HixlSyncTransferContext end. entries=%zu device_id=%d", entries.size(), device_id_);
  return SUCCESS;
}

Status TransferPool::LaunchSyncContextKernelOnStreamLocked(HixlTransferContextSyncParam &param) const {
  aclrtArgsHandle args_handle = nullptr;
  HIXL_CHK_ACL_RET(aclrtKernelArgsInit(device_func_handles_.sync_transfer_context, &args_handle),
                   "[TransferPool] aclrtKernelArgsInit HixlSyncTransferContext failed. device_id=%d", device_id_);
  aclrtParamHandle para_handle = nullptr;
  HIXL_CHK_ACL_RET(aclrtKernelArgsAppend(args_handle, &param, sizeof(HixlTransferContextSyncParam), &para_handle),
                   "[TransferPool] aclrtKernelArgsAppend HixlSyncTransferContext failed. entries=%u device_id=%d",
                   param.entry_num, device_id_);
  HIXL_CHK_ACL_RET(aclrtKernelArgsFinalize(args_handle),
                   "[TransferPool] aclrtKernelArgsFinalize failed. entries=%u device_id=%d", param.entry_num,
                   device_id_);
  aclrtStream stream = nullptr;
  HIXL_CHK_ACL_RET(aclrtCtxGetCurrentDefaultStream(&stream),
                   "[TransferPool] aclrtCtxGetCurrentDefaultStream for HixlSyncTransferContext failed. device_id=%d",
                   device_id_);
  constexpr uint32_t kBlockDim = 1U;
  HIXL_LOGD("[TransferPool] Launch HixlSyncTransferContext start. entries=%u stream=%p device_id=%d", param.entry_num,
            stream, device_id_);
  HIXL_CHK_ACL_RET(aclrtLaunchKernelWithConfig(device_func_handles_.sync_transfer_context, kBlockDim, stream, nullptr,
                                               args_handle, nullptr),
                   "[TransferPool] aclrtLaunchKernelWithConfig HixlSyncTransferContext failed. entries=%u device_id=%d",
                   param.entry_num, device_id_);
  HIXL_CHK_ACL_RET(aclrtSynchronizeStreamWithTimeout(stream, static_cast<int32_t>(kSyncContextKernelTimeoutMs)),
                   "[TransferPool] aclrtSynchronizeStreamWithTimeout HixlSyncTransferContext failed. timeout=%u ms "
                   "device_id=%d",
                   kSyncContextKernelTimeoutMs, device_id_);
  return SUCCESS;
}

Status TransferPool::SyncContextsLocked(const std::vector<HixlTransferContextSyncEntry> &entries, uint32_t op,
                                        uint32_t expect_state, uint64_t *out_dispatched) const {
  if (entries.empty()) {
    return SUCCESS;
  }
  HIXL_CHK_BOOL_RET_STATUS(device_func_handles_.sync_transfer_context != nullptr, FAILED,
                           "[TransferPool] sync context func is null");
  std::vector<HixlTransferContextSyncEntry> pending = entries;
  const auto start = std::chrono::steady_clock::now();
  const auto deadline = start + std::chrono::milliseconds(kSyncContextRetryTimeoutMs);
  std::vector<uint32_t> pending_states;
  while (!pending.empty()) {
    std::vector<HixlTransferContextSyncEntry> retry_entries;
    std::vector<uint32_t> retry_states;
    HIXL_CHK_STATUS_RET(
        RunSyncContextOnceLocked(pending, op, expect_state, retry_entries, retry_states, out_dispatched),
        "[TransferPool] run sync context failed. op=%u pending=%zu device_id=%d", op, pending.size(), device_id_);
    pending.swap(retry_entries);
    pending_states.swap(retry_states);
    if (pending.empty()) {
      return SUCCESS;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
      return HandleSyncContextTimeout(pending, pending_states, op, static_cast<uint64_t>(elapsed_ms));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(kSyncContextRetryIntervalMs));
  }
  return SUCCESS;
}

Status TransferPool::RunSyncContextOnceLocked(std::vector<HixlTransferContextSyncEntry> &pending, uint32_t op,
                                              uint32_t expect_state,
                                              std::vector<HixlTransferContextSyncEntry> &retry_entries,
                                              std::vector<uint32_t> &retry_states, uint64_t *out_dispatched) const {
  std::vector<uint32_t> states;
  HIXL_CHK_STATUS_RET(LaunchSyncContextKernelLocked(pending, states, out_dispatched != nullptr),
                      "[TransferPool] launch sync context kernel failed");
  if (out_dispatched != nullptr && !states.empty() && states[0] == expect_state) {
    *out_dispatched = pending[0].dispatched_tasks;
  }
  retry_entries.reserve(pending.size());
  retry_states.reserve(pending.size());
  return CollectRetrySyncEntries(pending, states, op, expect_state, retry_entries, retry_states);
}

Status TransferPool::CollectRetrySyncEntries(const std::vector<HixlTransferContextSyncEntry> &entries,
                                             const std::vector<uint32_t> &states, uint32_t op, uint32_t expect_state,
                                             std::vector<HixlTransferContextSyncEntry> &retry_entries,
                                             std::vector<uint32_t> &retry_states) const {
  HIXL_CHK_BOOL_RET_STATUS(entries.size() == states.size(), FAILED,
                           "[TransferPool] sync context state size mismatch, entries=%zu states=%zu", entries.size(),
                           states.size());
  for (size_t i = 0U; i < entries.size(); ++i) {
    const uint32_t state = states[i];
    if (state == expect_state) {
      continue;
    }
    HIXL_CHK_BOOL_RET_STATUS(state == TRANSFER_THREAD_STATE_DELETING, FAILED,
                             "[TransferPool] unexpected transfer context state:%u, thread:%lu, op:%u, expect:%u, "
                             "expected_normal_state:%u",
                             state, static_cast<uint64_t>(entries[i].thread), op, TRANSFER_THREAD_STATE_DELETING,
                             expect_state);
    HixlTransferContextSyncEntry entry{};
    entry.thread = entries[i].thread;
    entry.op = op;
    entry.notify_id = entries[i].notify_id;
    entry.err_flag_dev_va = entries[i].err_flag_dev_va;
    retry_entries.push_back(entry);
    retry_states.push_back(state);
  }
  return SUCCESS;
}

Status TransferPool::HandleSyncContextTimeout(const std::vector<HixlTransferContextSyncEntry> &pending,
                                              const std::vector<uint32_t> &states, uint32_t op,
                                              uint64_t elapsed_ms) const {
  HIXL_CHK_BOOL_RET_STATUS(op == TRANSFER_CONTEXT_OP_DELETE, TIMEOUT,
                           "[TransferPool] sync transfer context timeout, pending:%zu, op:%u, elapsed:%lu ms, "
                           "timeout:%u ms, device_id:%d",
                           pending.size(), op, elapsed_ms, kSyncContextRetryTimeoutMs, device_id_);
  constexpr size_t kMaxTimeoutDetailLogs = 4U;
  const size_t detail_count = std::min(pending.size(), kMaxTimeoutDetailLogs);
  for (size_t i = 0U; i < detail_count; ++i) {
    const uint32_t state = (i < states.size()) ? states[i] : TRANSFER_THREAD_STATE_DELETING;
    HIXL_LOGD(
        "[TransferPool] delete transfer context timeout after %u ms, force cleanup. "
        "thread=%lu state=%u device_id=%d",
        kSyncContextRetryTimeoutMs, static_cast<uint64_t>(pending[i].thread), state, device_id_);
  }
  if (pending.size() > detail_count) {
    HIXL_LOGD("[TransferPool] delete transfer context timeout details omitted, omitted=%zu",
              pending.size() - detail_count);
  }
  HIXL_EVENT("[TransferPool] delete transfer context timeout after %u ms, force cleanup. pending=%zu device_id=%d",
             kSyncContextRetryTimeoutMs, pending.size(), device_id_);
  return SUCCESS;
}

Status TransferPool::AddTransferContextsLocked() const {
  std::vector<HixlTransferContextSyncEntry> entries = BuildSyncEntriesFromSlots(slots_, TRANSFER_CONTEXT_OP_ADD);
  return SyncContextsLocked(entries, TRANSFER_CONTEXT_OP_ADD, TRANSFER_THREAD_STATE_INITIALIZED);
}

Status TransferPool::DeleteTransferContextsLocked(const std::vector<HixlTransferContextSyncEntry> &entries) const {
  return SyncContextsLocked(entries, TRANSFER_CONTEXT_OP_DELETE, TRANSFER_THREAD_STATE_DELETED);
}

Status TransferPool::SyncOneTransferContextLocked(const Slot &slot, uint32_t op, uint32_t expect_state,
                                                  uint64_t *out_dispatched) const {
  if (slot.thread == 0U) {
    return SUCCESS;
  }
  HixlTransferContextSyncEntry entry{};
  entry.thread = slot.thread;
  entry.op = op;
  entry.notify_id = slot.notify_id;
  entry.err_flag_dev_va = slot.err_flag_dev_addr;
  std::vector<HixlTransferContextSyncEntry> entries{entry};
  return SyncContextsLocked(entries, op, expect_state, out_dispatched);
}

HixlTransferContextSyncEntry TransferPool::BuildSyncEntry(const Slot &slot, uint32_t op) {
  HixlTransferContextSyncEntry entry{};
  entry.thread = slot.thread;
  entry.op = op;
  entry.notify_id = slot.notify_id;
  entry.err_flag_dev_va = slot.err_flag_dev_addr;
  return entry;
}

std::vector<HixlTransferContextSyncEntry> TransferPool::BuildSyncEntriesFromSlots(const std::vector<Slot> &slots,
                                                                                  uint32_t op) {
  std::vector<HixlTransferContextSyncEntry> entries;
  entries.reserve(slots.size());
  for (const auto &slot : slots) {
    if (slot.thread == 0U) {
      continue;
    }
    entries.push_back(BuildSyncEntry(slot, op));
  }
  return entries;
}

Status TransferPool::DestroySlotLocked(Slot &slot, bool sync_context) const {
  DestroyUbMemStreamLocked(slot);
  if (sync_context) {
    Status ret = SyncOneTransferContextLocked(slot, TRANSFER_CONTEXT_OP_DELETE, TRANSFER_THREAD_STATE_DELETED);
    HIXL_CHK_STATUS(ret, "[TransferPool] delete transfer context failed before slot destroy. device_id=%d", device_id_);
  }
  {
    hixl::TemporaryRtContext with_context(slot.ctx);
    if (slot.notify != nullptr) {
      HIXL_CHK_ACL(aclrtDestroyNotify(slot.notify),
                   "[TransferPool] aclrtDestroyNotify slot notify failed. device_id=%d", device_id_);
      slot.notify = nullptr;
      slot.notify_id = 0U;
      slot.notify_addr = 0U;
      slot.notify_len = 0U;
    }
  }
  if (slot.thread != 0U) {
    const ThreadHandle thread = slot.thread;
    const hixl::TemporaryRtContext rts_guard(rts_context_);
    HIXL_CHK_ACL(HcommProxy::ThreadFree(&slot.thread, 1U),
                 "[TransferPool] HcommThreadFree failed in DestroySlotLocked, device_id=%d, thread=%lu", device_id_,
                 static_cast<uint64_t>(thread));
    HIXL_EVENT("[TransferPool] slot thread free success, device_id=%d, thread=%lu, scene=deinit", device_id_,
               static_cast<uint64_t>(thread));
    slot.thread = 0U;
  }
  if (slot.ctx != nullptr) {
    HIXL_LOGI("[TransferPool] destroying context %p", slot.ctx);
    HIXL_CHK_ACL(aclrtDestroyContext(slot.ctx), "[TransferPool] aclrtDestroyContext slot ctx failed. device_id=%d",
                 device_id_);
    slot.ctx = nullptr;
  }
  slot.stream = nullptr;
  return SUCCESS;
}

aclrtContext TransferPool::GetContext() const {
  return rts_context_;
}

aclrtFuncHandle TransferPool::GetDeviceKernelFunc(bool is_get, CommProtocol protocol) const {
  HIXL_LOGD("[TransferPool] GetDeviceKernelFunc start. device_id=%d is_get=%d protocol=%d", device_id_,
            static_cast<int>(is_get), static_cast<int>(protocol));
  if (!inited_.load(std::memory_order_acquire)) {
    return nullptr;
  }
  aclrtFuncHandle func = nullptr;
  if (IsUbMemProtocol(protocol)) {
    func = is_get ? atomic_ubmem_read_.load(std::memory_order_acquire)
                  : atomic_ubmem_write_.load(std::memory_order_acquire);
  } else {
    func =
        is_get ? atomic_batch_get_.load(std::memory_order_acquire) : atomic_batch_put_.load(std::memory_order_acquire);
  }
  HIXL_LOGD("[TransferPool] GetDeviceKernelFunc success. device_id=%d is_get=%d func=%p", device_id_,
            static_cast<int>(is_get), func);
  return func;
}

}  // namespace hixl
