/**
 * Copyright (c) 2025-2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "hccl_stub.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <securec.h>
#include "hccl/hccl_types.h"

namespace hixl_test {
namespace {
std::mutex g_hooks_mu;
ChannelCreateHook g_create_hook;
ChannelGetStatusHook g_status_hook;
ChannelDestroyHook g_destroy_hook;
std::mutex g_channel_info_mu;
std::map<EndpointHandle, EndpointDesc> g_endpoint_descs;
std::map<ChannelHandle, ChannelEndpointPairInfo> g_channel_infos;

void RecordEndpointDesc(EndpointHandle handle, const EndpointDesc *desc) {
  if (handle == nullptr || desc == nullptr) {
    return;
  }
  std::lock_guard<std::mutex> lock(g_channel_info_mu);
  g_endpoint_descs[handle] = *desc;
}

void EraseEndpointDesc(EndpointHandle handle) {
  if (handle == nullptr) {
    return;
  }
  std::lock_guard<std::mutex> lock(g_channel_info_mu);
  g_endpoint_descs.erase(handle);
}

void RecordChannelInfo(EndpointHandle ep, const HcommChannelDesc *descs, uint32_t num, ChannelHandle handle) {
  if (descs == nullptr || num == 0U) {
    return;
  }
  ChannelEndpointPairInfo info{};
  info.local_ep_handle = ep;
  info.remote_ep = descs[0].remoteEndpoint;
  info.role = descs[0].role;
  std::lock_guard<std::mutex> lock(g_channel_info_mu);
  const auto ep_it = g_endpoint_descs.find(ep);
  if (ep_it != g_endpoint_descs.end()) {
    info.local_ep = ep_it->second;
  }
  g_channel_infos[handle] = info;
}

void EraseChannelInfo(ChannelHandle handle) {
  std::lock_guard<std::mutex> lock(g_channel_info_mu);
  g_channel_infos.erase(handle);
}

bool TakeChannelInfo(ChannelHandle handle, ChannelEndpointPairInfo &info) {
  std::lock_guard<std::mutex> lock(g_channel_info_mu);
  const auto it = g_channel_infos.find(handle);
  if (it == g_channel_infos.end()) {
    return false;
  }
  info = it->second;
  g_channel_infos.erase(it);
  return true;
}

HcommResult RunCreateHook(EndpointHandle ep, CommEngine eng, const HcommChannelDesc *descs, uint32_t num,
                          ChannelHandle handle) {
  RecordChannelInfo(ep, descs, num, handle);
  ChannelCreateHook hook;
  {
    std::lock_guard<std::mutex> lock(g_hooks_mu);
    hook = g_create_hook;
  }
  if (hook && descs != nullptr && num > 0U) {
    const HcommResult ret = hook(ep, eng, &descs[0], handle);
    if (ret != static_cast<HcommResult>(HCCL_SUCCESS)) {
      EraseChannelInfo(handle);
    }
    return ret;
  }
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

bool RunStatusHook(const ChannelHandle *list, uint32_t num, int32_t *status_list, HcommResult &ret) {
  ChannelGetStatusHook hook;
  {
    std::lock_guard<std::mutex> lock(g_hooks_mu);
    hook = g_status_hook;
  }
  if (!hook || list == nullptr) {
    return false;
  }
  for (uint32_t i = 0U; i < num; ++i) {
    ret = hook(list[i], &status_list[i]);
    if (ret != static_cast<HcommResult>(HCCL_SUCCESS)) {
      return true;
    }
  }
  ret = static_cast<HcommResult>(HCCL_SUCCESS);
  return true;
}

HcommResult RunDestroyHook(const ChannelHandle *channels, uint32_t channel_num) {
  ChannelDestroyHook hook;
  {
    std::lock_guard<std::mutex> lock(g_hooks_mu);
    hook = g_destroy_hook;
  }
  if (channels == nullptr || channel_num == 0U) {
    return static_cast<HcommResult>(HCCL_SUCCESS);
  }
  HcommResult first_err = static_cast<HcommResult>(HCCL_SUCCESS);
  for (uint32_t i = 0U; i < channel_num; ++i) {
    ChannelEndpointPairInfo info{};
    const bool has_info = TakeChannelInfo(channels[i], info);
    if (hook) {
      const HcommResult ret = hook(channels[i], has_info ? &info : nullptr);
      if (ret != static_cast<HcommResult>(HCCL_SUCCESS) && first_err == static_cast<HcommResult>(HCCL_SUCCESS)) {
        first_err = ret;
      }
    }
  }
  return first_err;
}
}  // namespace

void SetChannelConnectHooks(ChannelCreateHook create_hook, ChannelGetStatusHook status_hook) {
  std::lock_guard<std::mutex> lock(g_hooks_mu);
  g_create_hook = std::move(create_hook);
  g_status_hook = std::move(status_hook);
}

void SetChannelDestroyHook(ChannelDestroyHook destroy_hook) {
  std::lock_guard<std::mutex> lock(g_hooks_mu);
  g_destroy_hook = std::move(destroy_hook);
}

bool GetRecordedEndpointDesc(EndpointHandle handle, EndpointDesc *desc) {
  if (handle == nullptr || desc == nullptr) {
    return false;
  }
  std::lock_guard<std::mutex> lock(g_channel_info_mu);
  const auto it = g_endpoint_descs.find(handle);
  if (it == g_endpoint_descs.end()) {
    return false;
  }
  *desc = it->second;
  return true;
}

void ResetChannelConnectHooks() {
  std::lock_guard<std::mutex> lock(g_hooks_mu);
  g_create_hook = nullptr;
  g_status_hook = nullptr;
  g_destroy_hook = nullptr;
}
}  // namespace hixl_test

#ifdef __cplusplus
extern "C" {
#endif

// 用于测试重试逻辑的全局计数器
// 当计数器达到故障注入阈值时，传输任务返回 HCCL_RETRY_REQUIRED (20)，触发重试
// 当执行 HcommChannelFenceOnThread 时，计数器重置为 0
static uint32_t g_transfer_retry_counter = 0;
static uint32_t g_transfer_retry_threshold = 0;
static ThreadHandle g_next_thread_handle = 999U;
static uint32_t g_thread_alloc_call_count = 0U;
static uint32_t g_thread_free_call_count = 0U;
static std::vector<std::string> g_thread_lifecycle_events;

// 控制失败模式的全局变量
// 设置后下一次调用会返回指定的错误码（既不是成功也不是重试所需）
static int32_t g_next_nbi_failure_ret = 0;    // 下一次NBI传输的返回值
static int32_t g_next_fence_failure_ret = 0;  // 下一次Fence的返回值
static int32_t g_next_thread_free_failure_ret = 0;
static std::atomic<int32_t> g_endpoint_create_ret{0};  // HcommEndpointCreate的返回值, 0表示使用默认行为
static std::atomic<int32_t> g_next_endpoint_destroy_failure_ret{0};  // 下一次EndpointDestroy的返回值
static int32_t g_next_batch_mode_start_failure_ret = 0;
static int32_t g_next_batch_mode_end_failure_ret = 0;
static std::atomic<int32_t> g_listen_port_ret{
    0};  // HcommEndpointGetListenPort的返回值, 0表示使用默认行为(返回HCCL_SUCCESS)
static std::atomic<uint32_t> g_channel_status_pending_count{0U};
static std::atomic<uint32_t> g_channel_get_status_call_count{0U};
static std::atomic<int32_t> g_channel_status_fail_value{-1};
static std::atomic<uint32_t> g_nbi_call_count{0U};
static std::atomic<uint32_t> g_fence_call_count{0U};
static std::atomic<uint32_t> g_last_channel_sq_depth{0U};
static std::atomic<uint32_t> g_last_channel_scq_depth{0U};
static bool g_record_read_calls = false;  // 打开后按调用顺序记录 HcommReadOnThread 的目的地址
static std::vector<void *> g_read_call_dsts;
static std::mutex g_mem_reg_mutex;
static std::vector<int32_t> g_mem_reg_types;
static std::atomic<uint32_t> g_mem_reg_call_count{0U};       // HcommMemReg发起次数(含注入失败的调用)
static std::atomic<uint32_t> g_mem_unreg_call_count{0U};     // HcommMemUnreg发起次数
static std::atomic<uint32_t> g_mem_unimport_call_count{0U};  // HcommMemUnimport发起次数
static uint32_t g_mem_reg_fail_on_call = 0U;                 // 第N次调用注入失败, 0表示不注入
static int32_t g_mem_reg_fail_ret = 0;                       // 注入失败时返回的错误码
static std::mutex g_last_channel_desc_mutex;
static HcommChannelDesc g_last_channel_desc{};
static char g_last_channel_name[HCOMM_CHANNEL_NAME_MAX_LEN + 1U] = {'\0'};
static bool g_has_last_channel_desc = false;

static bool ConsumeChannelStatusPending() {
  uint32_t pending = g_channel_status_pending_count.load(std::memory_order_relaxed);
  while (pending > 0U) {
    if (g_channel_status_pending_count.compare_exchange_weak(pending, pending - 1U, std::memory_order_relaxed)) {
      return true;
    }
  }
  return false;
}

// 辅助函数：执行 NBI 传输并处理重试逻辑
static int32_t DoNbiTransferWithRetry(void *dst, const void *src, uint64_t len) {
  if (dst == nullptr || src == nullptr || len == 0) {
    return HCCL_E_PARA;
  }
  // 模拟传输操作耗时 1ms
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
  memcpy_s(dst, len, src, len);

  // 重试故障注入：达到指定次数后返回需要重试的错误码
  g_transfer_retry_counter++;
  if (g_transfer_retry_threshold != 0U && g_transfer_retry_counter >= g_transfer_retry_threshold) {
    return 20;  // HCCL_RETRY_REQUIRED
  }
  return HCCL_SUCCESS;
}

HcommResult HcommMemReg(EndpointHandle endPointHandle, const char *memTag, const CommMem *mem,
                        HcommMemHandle *memHandle) {
  static std::atomic<uintptr_t> mem_num_stub{1U};
  (void)endPointHandle;
  (void)memTag;
  const uint32_t call_idx = g_mem_reg_call_count.fetch_add(1U, std::memory_order_relaxed) + 1U;
  {
    std::lock_guard<std::mutex> lock(g_mem_reg_mutex);
    if (g_mem_reg_fail_on_call != 0U && call_idx == g_mem_reg_fail_on_call) {
      return static_cast<HcommResult>(g_mem_reg_fail_ret);
    }
    if (mem != nullptr) {
      g_mem_reg_types.push_back(static_cast<int32_t>(mem->type));
    }
  }
  *memHandle = reinterpret_cast<void *>(mem_num_stub.fetch_add(1U, std::memory_order_relaxed));
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

HcommResult HcommMemUnreg(EndpointHandle endPointHandle, HcommMemHandle memHandle) {
  (void)endPointHandle;
  (void)memHandle;
  g_mem_unreg_call_count.fetch_add(1U, std::memory_order_relaxed);
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

HcommResult HcommMemExport(EndpointHandle endPointHandle, HcommMemHandle memHandle, void **memDesc,
                           uint32_t *memDescLen) {
  (void)endPointHandle;
  (void)memHandle;
  static const std::string desc = "test_desc2";
  *memDesc = const_cast<char *>(desc.c_str());
  *memDescLen = static_cast<uint32_t>(desc.size());
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

HcommResult HcommEndpointCreate(const EndpointDesc *endPoint, EndpointHandle *endPointHandle) {
  const int32_t fail_ret = g_endpoint_create_ret.exchange(0, std::memory_order_acq_rel);
  if (fail_ret != 0) {
    return static_cast<HcommResult>(fail_ret);
  }
  static std::atomic<uintptr_t> ep_num_stub{1U};
  *endPointHandle = reinterpret_cast<void *>(ep_num_stub.fetch_add(1U, std::memory_order_relaxed));
  hixl_test::RecordEndpointDesc(*endPointHandle, endPoint);
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

HcommResult HcommEndpointDestroy(EndpointHandle endPointHandle) {
  hixl_test::EraseEndpointDesc(endPointHandle);
  const int32_t fail_ret = g_next_endpoint_destroy_failure_ret.exchange(0, std::memory_order_acq_rel);
  if (fail_ret != 0) {
    return static_cast<HcommResult>(fail_ret);
  }
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

HcommResult HcommEndpointGetListenPort(EndpointHandle endpointHandle, uint32_t *port) {
  (void)endpointHandle;
  *port = 8080;
  const int32_t fail_ret = g_listen_port_ret.exchange(0, std::memory_order_acq_rel);
  if (fail_ret != 0) {
    return static_cast<HcommResult>(fail_ret);
  }
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

HcommResult HcommMemImport(EndpointHandle endpointHandle, const void *memDesc, uint32_t descLen, CommMem *outMem) {
  (void)endpointHandle;
  if (memDesc == nullptr || outMem == nullptr || descLen == 0) {
    return HCCL_E_INTERNAL;
  }

  if (descLen == 4 && std::memcmp(memDesc, "FAIL", 4) == 0) {
    return HCCL_E_INTERNAL;
  }

  outMem->addr = const_cast<void *>(memDesc);
  outMem->size = descLen;
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

HcommResult HcommMemUnimport(EndpointHandle endpointHandle, const void *memDesc, uint32_t descLen) {
  (void)endpointHandle;
  (void)memDesc;
  (void)descLen;
  g_mem_unimport_call_count.fetch_add(1U, std::memory_order_relaxed);
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

static void RecordLastChannelDesc(const HcommChannelDesc &desc) {
  {
    std::lock_guard<std::mutex> lock(g_last_channel_desc_mutex);
    g_last_channel_desc = desc;
    g_last_channel_name[0] = '\0';
    if (desc.channelName != nullptr && strncpy_s(g_last_channel_name, sizeof(g_last_channel_name), desc.channelName,
                                                 sizeof(g_last_channel_name) - 1U) != EOK) {
      g_last_channel_name[0] = '\0';
    }
    g_last_channel_desc.channelName = g_last_channel_name;
    g_has_last_channel_desc = true;
  }
  if (desc.remoteEndpoint.protocol == COMM_PROTOCOL_ROCE) {
    g_last_channel_sq_depth.store(desc.roceAttr.sqDepth, std::memory_order_relaxed);
    g_last_channel_scq_depth.store(desc.roceAttr.scqDepth, std::memory_order_relaxed);
  } else if (desc.remoteEndpoint.protocol == COMM_PROTOCOL_UBOE || desc.remoteEndpoint.protocol == COMM_PROTOCOL_UBG ||
             desc.remoteEndpoint.protocol == COMM_PROTOCOL_UBC_CTP) {
    g_last_channel_sq_depth.store(desc.ubAttr.sqDepth, std::memory_order_relaxed);
    g_last_channel_scq_depth.store(desc.ubAttr.scqDepth, std::memory_order_relaxed);
  }
}

HcommResult HcommChannelCreate(EndpointHandle endPointHandle, CommEngine engine, HcommChannelDesc *channelDescs,
                               uint32_t channelNum, ChannelHandle *channels) {
  if (channelDescs != nullptr && channelNum > 0U) {
    RecordLastChannelDesc(channelDescs[0]);
  }
  if (channels == nullptr) {
    return static_cast<HcommResult>(HCCL_E_PARA);
  }
  static std::atomic<uint64_t> chn_num_stub{1U};
  const ChannelHandle handle = static_cast<ChannelHandle>(chn_num_stub.fetch_add(1U, std::memory_order_relaxed));
  *channels = handle;
  return hixl_test::RunCreateHook(endPointHandle, engine, channelDescs, channelNum, handle);
}

void ResetChannelDescRecord() {
  g_last_channel_sq_depth.store(0U, std::memory_order_relaxed);
  g_last_channel_scq_depth.store(0U, std::memory_order_relaxed);
}

uint32_t GetLastChannelSqDepth() {
  return g_last_channel_sq_depth.load(std::memory_order_relaxed);
}

uint32_t GetLastChannelScqDepth() {
  return g_last_channel_scq_depth.load(std::memory_order_relaxed);
}

HcommResult HcommChannelDestroy(const ChannelHandle *channels, uint32_t channelNum) {
  return hixl_test::RunDestroyHook(channels, channelNum);
}

HcommResult HcommChannelGetStatus(const ChannelHandle *channelList, uint32_t listNum, int32_t *statusList) {
  if (statusList == nullptr) {
    return static_cast<HcommResult>(HCCL_E_PARA);
  }
  g_channel_get_status_call_count.fetch_add(1U, std::memory_order_relaxed);
  HcommResult hook_ret = static_cast<HcommResult>(HCCL_SUCCESS);
  if (hixl_test::RunStatusHook(channelList, listNum, statusList, hook_ret)) {
    return hook_ret;
  }
  const int32_t fail_value = g_channel_status_fail_value.load(std::memory_order_relaxed);
  const int32_t value = (fail_value >= 0) ? fail_value : (ConsumeChannelStatusPending() ? 1 : 0);
  for (uint32_t i = 0; i < listNum; ++i) {
    statusList[i] = value;
  }
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

// NBI传输公共辅助函数（处理失败注入）
static int32_t DoNbiTransferWithFailureInjection(void *dst, const void *src, uint64_t len) {
  g_nbi_call_count.fetch_add(1U, std::memory_order_relaxed);
  if (g_next_nbi_failure_ret != 0) {
    int32_t ret = g_next_nbi_failure_ret;
    g_next_nbi_failure_ret = 0;
    return ret;
  }
  return DoNbiTransferWithRetry(dst, src, len);
}

int32_t HcommWriteNbiOnThread(ThreadHandle thread, ChannelHandle channel, void *dst, void *src, uint64_t len) {
  (void)thread;
  (void)channel;
  return DoNbiTransferWithFailureInjection(dst, src, len);
}

int32_t HcommReadNbiOnThread(ThreadHandle thread, ChannelHandle channel, void *dst, void *src, uint64_t len) {
  (void)thread;
  (void)channel;
  return DoNbiTransferWithFailureInjection(dst, src, len);
}

HcommResult HcommThreadAlloc(CommEngine engine, uint32_t threadNum, const uint32_t *notifyNumPerThread,
                             ThreadHandle *threads) {
  (void)engine;
  (void)notifyNumPerThread;
  if (threads == nullptr) {
    return static_cast<HcommResult>(HCCL_E_PARA);
  }
  g_thread_alloc_call_count++;
  for (uint32_t i = 0; i < threadNum; ++i) {
    threads[i] = g_next_thread_handle++;
    g_thread_lifecycle_events.push_back("alloc:" + std::to_string(threads[i]));
  }
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

HcommResult HcommThreadFree(const ThreadHandle *threads, uint32_t threadNum) {
  g_thread_free_call_count++;
  if (g_next_thread_free_failure_ret != 0) {
    const int32_t ret = g_next_thread_free_failure_ret;
    g_next_thread_free_failure_ret = 0;
    return static_cast<HcommResult>(ret);
  }
  for (uint32_t i = 0; i < threadNum; ++i) {
    g_thread_lifecycle_events.push_back("free:" + std::to_string(threads == nullptr ? 0U : threads[i]));
  }
  return static_cast<HcommResult>(HCCL_SUCCESS);
}

int32_t HcommBatchModeStart(const char *batchTag) {
  (void)batchTag;
  if (g_next_batch_mode_start_failure_ret != 0) {
    const int32_t ret = g_next_batch_mode_start_failure_ret;
    g_next_batch_mode_start_failure_ret = 0;
    return ret;
  }
  return HCCL_SUCCESS;
}

int32_t HcommBatchModeEnd(const char *batchTag) {
  (void)batchTag;
  if (g_next_batch_mode_end_failure_ret != 0) {
    const int32_t ret = g_next_batch_mode_end_failure_ret;
    g_next_batch_mode_end_failure_ret = 0;
    return ret;
  }
  return HCCL_SUCCESS;
}

// 基本传输公共辅助函数
static int32_t DoBasicTransfer(void *dst, const void *src, uint64_t len) {
  if (dst == nullptr || src == nullptr || len == 0) {
    return HCCL_E_PARA;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
  memcpy_s(dst, len, src, len);
  return HCCL_SUCCESS;
}

int32_t HcommReadOnThread(ThreadHandle thread, ChannelHandle channel, void *dst, const void *src, uint64_t len) {
  (void)thread;
  (void)channel;
  if (g_record_read_calls) {
    g_read_call_dsts.push_back(dst);
  }
  return DoBasicTransfer(dst, src, len);
}

int32_t HcommWriteOnThread(ThreadHandle thread, ChannelHandle channel, void *dst, const void *src, uint64_t len) {
  (void)thread;
  (void)channel;
  return DoBasicTransfer(dst, src, len);
}

int32_t HcommChannelFenceOnThread(ThreadHandle thread, ChannelHandle channel) {
  (void)thread;
  (void)channel;
  g_fence_call_count.fetch_add(1U, std::memory_order_relaxed);
  // 检查是否设置了Fence失败模式
  if (g_next_fence_failure_ret != 0) {
    int32_t ret = g_next_fence_failure_ret;
    g_next_fence_failure_ret = 0;
    return ret;
  }
  // 重置传输计数器，允许传输任务重新开始计数
  g_transfer_retry_counter = 0;
  return HCCL_SUCCESS;
}

// 设置下一次NBI传输返回指定错误码
void SetNextNbiFailure(int32_t ret) {
  g_next_nbi_failure_ret = ret;
}

// 设置下一次Fence返回指定错误码
void SetNextFenceFailure(int32_t ret) {
  g_next_fence_failure_ret = ret;
}

// 设置 HcommEndpointCreate 的返回值
void SetEndpointCreateResult(int32_t ret) {
  g_endpoint_create_ret.store(ret, std::memory_order_release);
}

void SetNextEndpointDestroyFailure(int32_t ret) {
  g_next_endpoint_destroy_failure_ret.store(ret, std::memory_order_release);
}

void SetNextBatchModeStartFailure(int32_t ret) {
  g_next_batch_mode_start_failure_ret = ret;
}

void SetNextBatchModeEndFailure(int32_t ret) {
  g_next_batch_mode_end_failure_ret = ret;
}

// 设置 HcommEndpointGetListenPort 的返回值
void SetListenPortResult(int32_t ret) {
  g_listen_port_ret.store(ret, std::memory_order_release);
}

void SetChannelGetStatusPendingCount(uint32_t count) {
  g_channel_status_pending_count.store(count, std::memory_order_relaxed);
  g_channel_get_status_call_count.store(0U, std::memory_order_relaxed);
}

uint32_t GetChannelGetStatusCallCount() {
  return g_channel_get_status_call_count.load(std::memory_order_relaxed);
}

void SetChannelGetStatusFailValue(int32_t status) {
  g_channel_status_fail_value.store(status, std::memory_order_relaxed);
}

uint32_t GetNbiCallCount() {
  return g_nbi_call_count.load(std::memory_order_relaxed);
}

uint32_t GetFenceCallCount() {
  return g_fence_call_count.load(std::memory_order_relaxed);
}

void SetReadCallRecording(bool enable) {
  if (enable) {
    g_read_call_dsts.clear();
  }
  g_record_read_calls = enable;
}

uint32_t GetReadCallCount() {
  return static_cast<uint32_t>(g_read_call_dsts.size());
}

void *GetReadCallDst(uint32_t index) {
  return index < g_read_call_dsts.size() ? g_read_call_dsts[index] : nullptr;
}

void SetTransferRetryThreshold(uint32_t threshold) {
  g_transfer_retry_threshold = threshold;
}

// 重置传输计数器
void ResetTransferCounter() {
  g_transfer_retry_counter = 0;
  g_transfer_retry_threshold = 0;
  g_nbi_call_count.store(0U, std::memory_order_relaxed);
  g_fence_call_count.store(0U, std::memory_order_relaxed);
}

void ResetMemRegRecord() {
  std::lock_guard<std::mutex> lock(g_mem_reg_mutex);
  g_mem_reg_types.clear();
  g_mem_reg_call_count.store(0U, std::memory_order_relaxed);
  g_mem_unreg_call_count.store(0U, std::memory_order_relaxed);
  g_mem_unimport_call_count.store(0U, std::memory_order_relaxed);
  g_mem_reg_fail_on_call = 0U;
  g_mem_reg_fail_ret = 0;
}

uint32_t GetMemRegRecordCount() {
  std::lock_guard<std::mutex> lock(g_mem_reg_mutex);
  return static_cast<uint32_t>(g_mem_reg_types.size());
}

int32_t GetMemRegRecordType(uint32_t index) {
  std::lock_guard<std::mutex> lock(g_mem_reg_mutex);
  if (index >= g_mem_reg_types.size()) {
    return -1;
  }
  return g_mem_reg_types[index];
}

void SetMemRegFailureOnCall(uint32_t call_index, int32_t ret) {
  std::lock_guard<std::mutex> lock(g_mem_reg_mutex);
  g_mem_reg_fail_on_call = call_index;
  g_mem_reg_fail_ret = ret;
}

uint32_t GetMemRegCallCount() {
  return g_mem_reg_call_count.load(std::memory_order_relaxed);
}

uint32_t GetMemUnimportCallCount() {
  return g_mem_unimport_call_count.load(std::memory_order_relaxed);
}

uint32_t GetMemUnregCallCount() {
  return g_mem_unreg_call_count.load(std::memory_order_relaxed);
}

void ResetChannelCreateRecord() {
  std::lock_guard<std::mutex> lock(g_last_channel_desc_mutex);
  g_last_channel_desc = {};
  g_last_channel_name[0] = '\0';
  g_has_last_channel_desc = false;
}

bool GetLastChannelCreateDesc(HcommChannelDesc *desc) {
  std::lock_guard<std::mutex> lock(g_last_channel_desc_mutex);
  if (!g_has_last_channel_desc || desc == nullptr) {
    return false;
  }
  *desc = g_last_channel_desc;
  return true;
}

uint32_t GetThreadAllocCallCount() {
  return g_thread_alloc_call_count;
}

uint32_t GetThreadFreeCallCount() {
  return g_thread_free_call_count;
}

void ResetThreadLifecycleStats() {
  g_next_thread_handle = 999U;
  g_thread_alloc_call_count = 0U;
  g_thread_free_call_count = 0U;
  g_thread_lifecycle_events.clear();
  g_next_thread_free_failure_ret = 0;
}

void SetNextThreadFreeFailure(int32_t ret) {
  g_next_thread_free_failure_ret = ret;
}

// ---- Exception callback stub ----
static hixl_test::DeviceExceptionCallback g_registered_exception_callback = nullptr;
static void *g_registered_exception_user_data = nullptr;
static int32_t g_register_exception_ret = 0;
static int32_t g_unregister_exception_ret = 0;
int32_t HcommDeviceExceptionRegisterCallbackStub(hixl_test::DeviceExceptionCallback cb, void *user_data) {
  if (cb != nullptr && g_register_exception_ret == 0) {
    g_registered_exception_callback = cb;
    g_registered_exception_user_data = user_data;
  }
  return g_register_exception_ret;
}

int32_t HcommDeviceExceptionUnregisterCallbackStub(hixl_test::DeviceExceptionCallback cb) {
  if (g_unregister_exception_ret == 0 && g_registered_exception_callback == cb) {
    g_registered_exception_callback = nullptr;
    g_registered_exception_user_data = nullptr;
  }
  return g_unregister_exception_ret;
}

void SetRegisterExceptionResult(int32_t ret) {
  g_register_exception_ret = ret;
}

void SetUnregisterExceptionResult(int32_t ret) {
  g_unregister_exception_ret = ret;
}

hixl_test::DeviceExceptionCallback GetRegisteredExceptionCallback() {
  return g_registered_exception_callback;
}

void *GetRegisteredExceptionUserData() {
  return g_registered_exception_user_data;
}

void ResetExceptionCallbackStub() {
  g_registered_exception_callback = nullptr;
  g_registered_exception_user_data = nullptr;
  g_register_exception_ret = 0;
  g_unregister_exception_ret = 0;
}

#ifdef __cplusplus
}
#endif
