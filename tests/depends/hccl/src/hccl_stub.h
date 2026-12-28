/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef AIR_TESTS_DEPENDS_HCCL_SRC_HCCL_STUB_H_
#define AIR_TESTS_DEPENDS_HCCL_SRC_HCCL_STUB_H_

#include <cstdint>
#ifdef __cplusplus
#include <functional>
#endif
#include "hcomm/hcomm_exception.h"
#include "hcomm/hcomm_res_defs.h"

#ifdef __cplusplus
namespace hixl_test {
using DeviceExceptionCallback = HcommExceptionCallback;
struct ChannelEndpointPairInfo {
  EndpointHandle local_ep_handle{nullptr};
  EndpointDesc local_ep{};
  EndpointDesc remote_ep{};
  HcommSocketRole role{HCOMM_SOCKET_ROLE_CLIENT};
};
using ChannelCreateHook =
    std::function<HcommResult(EndpointHandle, CommEngine, const HcommChannelDesc *, ChannelHandle)>;
using ChannelGetStatusHook = std::function<HcommResult(ChannelHandle, int32_t *)>;
using ChannelDestroyHook = std::function<HcommResult(ChannelHandle, const ChannelEndpointPairInfo *)>;
void SetChannelConnectHooks(ChannelCreateHook create_hook, ChannelGetStatusHook status_hook);
void SetChannelDestroyHook(ChannelDestroyHook destroy_hook);
bool GetRecordedEndpointDesc(EndpointHandle handle, EndpointDesc *desc);
void ResetChannelConnectHooks();
}  // namespace hixl_test

extern "C" {
#endif

void SetNextNbiFailure(int32_t ret);
void SetNextFenceFailure(int32_t ret);
void SetNextThreadFreeFailure(int32_t ret);
void SetEndpointCreateResult(int32_t ret);
void SetNextEndpointDestroyFailure(int32_t ret);
void SetNextBatchModeStartFailure(int32_t ret);
void SetNextBatchModeEndFailure(int32_t ret);
void SetListenPortResult(int32_t ret);
void SetChannelGetStatusPendingCount(uint32_t count);
uint32_t GetChannelGetStatusCallCount();
void SetChannelGetStatusFailValue(int32_t status);
uint32_t GetNbiCallCount();
uint32_t GetFenceCallCount();
// 打开或关闭对 HcommReadOnThread 目的地址的记录；打开时清空已有记录
void SetReadCallRecording(bool enable);
uint32_t GetReadCallCount();
void *GetReadCallDst(uint32_t index);
void SetTransferRetryThreshold(uint32_t threshold);
void ResetChannelDescRecord();
uint32_t GetLastChannelSqDepth();
uint32_t GetLastChannelScqDepth();
void ResetTransferCounter();
void ResetMemRegRecord();
uint32_t GetMemRegRecordCount();
int32_t GetMemRegRecordType(uint32_t index);
void SetMemRegFailureOnCall(uint32_t call_index, int32_t ret);
uint32_t GetMemRegCallCount();
uint32_t GetMemUnregCallCount();
uint32_t GetMemUnimportCallCount();
void ResetChannelCreateRecord();
bool GetLastChannelCreateDesc(HcommChannelDesc *desc);

int32_t HcommDeviceExceptionRegisterCallbackStub(hixl_test::DeviceExceptionCallback cb, void *user_data);
int32_t HcommDeviceExceptionUnregisterCallbackStub(hixl_test::DeviceExceptionCallback cb);
void SetRegisterExceptionResult(int32_t ret);
void SetUnregisterExceptionResult(int32_t ret);
hixl_test::DeviceExceptionCallback GetRegisteredExceptionCallback();
void *GetRegisteredExceptionUserData();
void ResetExceptionCallbackStub();

#ifdef __cplusplus
}
#endif

#endif
