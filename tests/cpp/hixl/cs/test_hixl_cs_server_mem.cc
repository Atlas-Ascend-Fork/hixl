/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

/**
 * @file test_hixl_cs_server_mem.cc
 * @brief HixlCS 服务端内存注册、UB 端点映射与通道命名用例
 */

#include <cstdint>
#include <vector>
#include "cs/hixl_cs_server_test_helpers.h"

namespace hixl {

using namespace hixl_cs_server_test;

TEST_F(HixlCSTest, RegisterDeviceMemForUbEndpointsSkipsHostEndpoint) {
  EndpointDesc host_ep{};
  host_ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ep.protocol = COMM_PROTOCOL_UBC_CTP;
  host_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  host_ep.commAddr.eid[0] = 1U;
  EndpointDesc device_ep{};
  device_ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  device_ep.protocol = COMM_PROTOCOL_UBC_TP;
  device_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  device_ep.commAddr.eid[0] = 2U;
  std::vector<EndpointDesc> endpoints = {host_ep, device_ep};

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = endpoints.data();
  desc.endpoint_list_num = endpoints.size();
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  ResetMemRegRecord();

  CommMem mem{};
  mem.type = COMM_MEM_TYPE_DEVICE;
  mem.size = sizeof(int32_t);
  mem.addr = &kDeviceMems[0];
  MemHandle mem_handle = nullptr;
  EXPECT_EQ(HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle), SUCCESS);

  ASSERT_EQ(GetMemRegRecordCount(), 1U);
  EXPECT_EQ(GetMemRegRecordType(0U), static_cast<int32_t>(COMM_MEM_TYPE_DEVICE));

  EXPECT_EQ(HixlCSServerUnregMem(server_handle, mem_handle), SUCCESS);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, RegisterHostMemForUbEndpointsSkipsDeviceEndpoint) {
  EndpointDesc host_ep{};
  host_ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ep.protocol = COMM_PROTOCOL_UBC_CTP;
  host_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  host_ep.commAddr.eid[0] = 1U;
  EndpointDesc device_ep{};
  device_ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  device_ep.protocol = COMM_PROTOCOL_UBC_TP;
  device_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  device_ep.commAddr.eid[0] = 2U;
  std::vector<EndpointDesc> endpoints = {host_ep, device_ep};

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = endpoints.data();
  desc.endpoint_list_num = endpoints.size();
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  ResetMemRegRecord();

  CommMem mem{};
  mem.type = COMM_MEM_TYPE_HOST;
  mem.size = sizeof(int32_t);
  mem.addr = &kHostMems[0];
  MemHandle mem_handle = nullptr;
  EXPECT_EQ(HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle), SUCCESS);

  ASSERT_EQ(GetMemRegRecordCount(), 1U);
  EXPECT_EQ(GetMemRegRecordType(0U), static_cast<int32_t>(COMM_MEM_TYPE_HOST));

  EXPECT_EQ(HixlCSServerUnregMem(server_handle, mem_handle), SUCCESS);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

// 多 endpoint 部分注册失败时, RegisterMem 应回滚本次已成功注册的 endpoint:
// 两个 HOST UBC_CTP endpoint 均匹配 HOST 内存, 第 2 次 HcommMemReg 注入失败后,
// 第 1 个 endpoint 的成功注册需被注销, 接口失败时 mem_handle 不写出且无残留注册
TEST_F(HixlCSTest, RegisterMemRollsBackEarlierEndpointsWhenLaterEndpointFails) {
  EndpointDesc host_ep0{};
  host_ep0.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ep0.protocol = COMM_PROTOCOL_UBC_CTP;
  host_ep0.commAddr.type = COMM_ADDR_TYPE_EID;
  host_ep0.commAddr.eid[0] = 1U;
  EndpointDesc host_ep1{};
  host_ep1.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ep1.protocol = COMM_PROTOCOL_UBC_CTP;
  host_ep1.commAddr.type = COMM_ADDR_TYPE_EID;
  host_ep1.commAddr.eid[0] = 2U;
  std::vector<EndpointDesc> endpoints = {host_ep0, host_ep1};

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = endpoints.data();
  desc.endpoint_list_num = endpoints.size();
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  ResetMemRegRecord();
  SetMemRegFailureOnCall(2U, static_cast<int32_t>(HCCL_E_INTERNAL));

  CommMem mem{};
  mem.type = COMM_MEM_TYPE_HOST;
  mem.size = sizeof(int32_t);
  mem.addr = &kHostMems[0];
  MemHandle mem_handle = nullptr;
  EXPECT_NE(HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle), SUCCESS);

  // 发起 2 次注册(1 成功 1 失败), 成功的 1 次被回滚注销, 无残留句柄写出
  EXPECT_EQ(GetMemRegCallCount(), 2U);
  EXPECT_EQ(GetMemRegRecordCount(), 1U);
  EXPECT_EQ(GetMemUnregCallCount(), 1U);
  EXPECT_EQ(mem_handle, nullptr);

  // 回滚后 endpoint 无残留注册, 恢复 stub 后重新注册应成功
  SetMemRegFailureOnCall(0U, 0);
  MemHandle retry_handle = nullptr;
  EXPECT_EQ(HixlCSServerRegMem(server_handle, nullptr, &mem, &retry_handle), SUCCESS);
  EXPECT_EQ(HixlCSServerUnregMem(server_handle, retry_handle), SUCCESS);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

// 首个 endpoint 即注册失败时无已成功注册项, 回滚应为空操作
TEST_F(HixlCSTest, RegisterMemFirstEndpointFailureRollsBackNothing) {
  EndpointDesc host_ep0{};
  host_ep0.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ep0.protocol = COMM_PROTOCOL_UBC_CTP;
  host_ep0.commAddr.type = COMM_ADDR_TYPE_EID;
  host_ep0.commAddr.eid[0] = 1U;
  EndpointDesc host_ep1{};
  host_ep1.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ep1.protocol = COMM_PROTOCOL_UBC_CTP;
  host_ep1.commAddr.type = COMM_ADDR_TYPE_EID;
  host_ep1.commAddr.eid[0] = 2U;
  std::vector<EndpointDesc> endpoints = {host_ep0, host_ep1};

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = endpoints.data();
  desc.endpoint_list_num = endpoints.size();
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  ResetMemRegRecord();
  SetMemRegFailureOnCall(1U, static_cast<int32_t>(HCCL_E_INTERNAL));

  CommMem mem{};
  mem.type = COMM_MEM_TYPE_HOST;
  mem.size = sizeof(int32_t);
  mem.addr = &kHostMems[0];
  MemHandle mem_handle = nullptr;
  EXPECT_NE(HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle), SUCCESS);

  EXPECT_EQ(GetMemRegCallCount(), 1U);
  EXPECT_EQ(GetMemRegRecordCount(), 0U);
  EXPECT_EQ(GetMemUnregCallCount(), 0U);
  EXPECT_EQ(mem_handle, nullptr);

  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, RegisterHostMemForDeviceOnlyUbEndpointReturnsInvalid) {
  EndpointDesc device_ep{};
  device_ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  device_ep.protocol = COMM_PROTOCOL_UBC_TP;
  device_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  device_ep.commAddr.eid[0] = 1U;

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &device_ep;
  desc.endpoint_list_num = 1U;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  ResetMemRegRecord();

  CommMem mem{};
  mem.type = COMM_MEM_TYPE_HOST;
  mem.size = sizeof(int32_t);
  mem.addr = &kHostMems[0];
  MemHandle mem_handle = reinterpret_cast<MemHandle>(static_cast<uintptr_t>(1U));
  EXPECT_EQ(HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle), PARAM_INVALID);
  EXPECT_EQ(mem_handle, nullptr);
  EXPECT_EQ(GetMemRegRecordCount(), 0U);

  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, RegisterHostMemWhenUbCtpEndpointsAllDeviceUsesMappedDeviceMem) {
  EndpointDesc device_ep{};
  device_ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  device_ep.loc.device.devPhyId = 0U;
  device_ep.protocol = COMM_PROTOCOL_UBC_CTP;
  device_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  device_ep.commAddr.eid[0] = 1U;
  EndpointDesc device_ub_tp_ep{};
  device_ub_tp_ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  device_ub_tp_ep.loc.device.devPhyId = 0U;
  device_ub_tp_ep.protocol = COMM_PROTOCOL_UBC_TP;
  device_ub_tp_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  device_ub_tp_ep.commAddr.eid[0] = 2U;
  std::vector<EndpointDesc> endpoints = {device_ep, device_ub_tp_ep};

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = endpoints.data();
  desc.endpoint_list_num = endpoints.size();
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  ResetMemRegRecord();

  CommMem mem{};
  mem.type = COMM_MEM_TYPE_HOST;
  mem.size = sizeof(int32_t);
  mem.addr = &kHostMems[0];
  MemHandle mem_handle = nullptr;
  EXPECT_EQ(HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle), SUCCESS);
  ASSERT_EQ(GetMemRegRecordCount(), 1U);
  EXPECT_EQ(GetMemRegRecordType(0U), static_cast<int32_t>(COMM_MEM_TYPE_DEVICE));

  EXPECT_EQ(HixlCSServerUnregMem(server_handle, mem_handle), SUCCESS);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, RegisterHostMemForDeviceUbgUsesMappedDeviceMem) {
  EndpointDesc device_ep{};
  device_ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  device_ep.loc.device.devPhyId = 0U;
  device_ep.protocol = COMM_PROTOCOL_UBG;
  device_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  device_ep.commAddr.eid[0] = 1U;

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &device_ep;
  desc.endpoint_list_num = 1U;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  ResetMemRegRecord();

  CommMem mem{};
  mem.type = COMM_MEM_TYPE_HOST;
  mem.size = sizeof(int32_t);
  mem.addr = &kHostMems[0];
  MemHandle mem_handle = nullptr;
  EXPECT_EQ(HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle), SUCCESS);
  ASSERT_EQ(GetMemRegRecordCount(), 1U);
  EXPECT_EQ(GetMemRegRecordType(0U), static_cast<int32_t>(COMM_MEM_TYPE_DEVICE));

  EXPECT_EQ(HixlCSServerUnregMem(server_handle, mem_handle), SUCCESS);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, RegisterHostMemForDeviceAndHostUbCtpUsesHostEndpoint) {
  EndpointDesc device_ep{};
  device_ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  device_ep.loc.device.devPhyId = 0U;
  device_ep.protocol = COMM_PROTOCOL_UBC_CTP;
  device_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  device_ep.commAddr.eid[0] = 1U;
  EndpointDesc host_ep{};
  host_ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ep.protocol = COMM_PROTOCOL_UBC_CTP;
  host_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  host_ep.commAddr.eid[0] = 2U;
  std::vector<EndpointDesc> endpoints = {device_ep, host_ep};

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = endpoints.data();
  desc.endpoint_list_num = endpoints.size();
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  ResetMemRegRecord();

  CommMem mem{};
  mem.type = COMM_MEM_TYPE_HOST;
  mem.size = sizeof(int32_t);
  mem.addr = &kHostMems[0];
  MemHandle mem_handle = nullptr;
  EXPECT_EQ(HixlCSServerRegMem(server_handle, nullptr, &mem, &mem_handle), SUCCESS);
  ASSERT_EQ(GetMemRegRecordCount(), 1U);
  EXPECT_EQ(GetMemRegRecordType(0U), static_cast<int32_t>(COMM_MEM_TYPE_HOST));

  EXPECT_EQ(HixlCSServerUnregMem(server_handle, mem_handle), SUCCESS);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

// 验证 builtin trans-finished flag 只注册到对应位置类型的 endpoint：
// 1 个 HOST endpoint (UBC_CTP) + 1 个 DEVICE endpoint (UBOE)。
// 修复前 HOST flag 会额外注册到 UBOE DEVICE endpoint（触发 hostRegister），共 3 次 MemReg；
// 修复后 HOST flag 只注册到 HOST endpoint，DEVICE flag 只注册到 DEVICE endpoint，共 2 次 MemReg。
TEST_F(HixlCSTest, BuiltinFlagRegisteredOnlyOnMatchingEndpointType) {
  EndpointDesc host_ep{};
  host_ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ep.protocol = COMM_PROTOCOL_UBC_CTP;
  host_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  host_ep.commAddr.eid[0] = 1U;
  EndpointDesc device_ep{};
  device_ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  device_ep.protocol = COMM_PROTOCOL_UBOE;
  device_ep.commAddr.type = COMM_ADDR_TYPE_EID;
  device_ep.commAddr.eid[0] = 2U;
  std::vector<EndpointDesc> endpoints = {host_ep, device_ep};

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = endpoints.data();
  desc.endpoint_list_num = endpoints.size();
  ResetMemRegRecord();
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);

  // 期望只有 2 次 MemReg：1 次 HOST（host flag → host ep）、1 次 DEVICE（device flag → device ep）
  ASSERT_EQ(GetMemRegRecordCount(), 2U);
  EXPECT_EQ(GetMemRegRecordType(0U), static_cast<int32_t>(COMM_MEM_TYPE_HOST));
  EXPECT_EQ(GetMemRegRecordType(1U), static_cast<int32_t>(COMM_MEM_TYPE_DEVICE));

  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, CreateServerWithNonHccsDeviceEndpointResolvesNotifyAddress) {
  EndpointDesc ep{};
  ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  ep.protocol = COMM_PROTOCOL_UBC_TP;
  ep.commAddr.type = COMM_ADDR_TYPE_ID;
  ep.commAddr.id = kEpAddrId2;

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &ep;
  desc.endpoint_list_num = 1U;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);

  auto *pool = TransferPool::GetInstance(0);
  ASSERT_NE(pool, nullptr);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_FALSE(slots.empty());
  EXPECT_EQ(slots[0].notify_addr, kRuntimeNotifyAddr);
  EXPECT_EQ(slots[0].notify_len, sizeof(kRuntimeNotifyAddr));

  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, CreateServerWithHccsDeviceEndpointSkipsNotifyAddressResolve) {
  EndpointDesc ep{};
  ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  ep.protocol = COMM_PROTOCOL_HCCS;
  ep.commAddr.type = COMM_ADDR_TYPE_ID;
  ep.commAddr.id = kEpAddrId2;

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &ep;
  desc.endpoint_list_num = 1U;
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);

  auto *pool = TransferPool::GetInstance(0);
  ASSERT_NE(pool, nullptr);
  std::vector<TransferPool::SlotHandle> slots;
  ASSERT_EQ(pool->GetAllSlots(slots), SUCCESS);
  ASSERT_FALSE(slots.empty());
  EXPECT_EQ(slots[0].notify_addr, 0U);
  EXPECT_EQ(slots[0].notify_len, 0U);

  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

}  // namespace hixl
