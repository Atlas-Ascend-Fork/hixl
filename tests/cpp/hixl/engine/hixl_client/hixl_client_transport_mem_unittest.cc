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
 * @file hixl_client_transport_mem_unittest.cc
 * @brief HixlClient 传输层内存注册与注销用例
 */

#include <memory>
#include <vector>
#include <map>
#include <cstdint>
#include <gtest/gtest.h>
#include <gmock/gmock.h>

#define private public
#include "engine/transport/direct_client_transport.h"
#include "engine/transport/direct_multi_channel_transport.h"
#undef private
#include "engine/hixl_client/hixl_client_test_helpers.h"

using namespace ::testing;

namespace hixl {

using namespace hixl_client_test;

TEST_F(HixlClientUTest, DirectClientTransportDeregisterMemMissingHandleSucceeds) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client));
  EXPECT_EQ(transport.DeregisterMem(reinterpret_cast<MemHandle>(0x1000)), SUCCESS);
}

TEST_F(HixlClientUTest, DirectClientTransportDeregisterMemClearsOnlyTarget) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client));
  int32_t buf1 = 0;
  int32_t buf2 = 0;
  const auto info1 = MakeHostMemInfo(&buf1);
  const auto info2 = MakeHostMemInfo(&buf2);
  ASSERT_EQ(transport.RegisterMem(info1), SUCCESS);
  ASSERT_EQ(transport.RegisterMem(info2), SUCCESS);
  ASSERT_EQ(transport.handle_to_mem_handle_.size(), 2U);

  EXPECT_EQ(transport.DeregisterMem(info1.mem_handle), SUCCESS);
  EXPECT_EQ(transport.handle_to_mem_handle_.count(info1.mem_handle), 0U);
  EXPECT_EQ(transport.handle_to_mem_handle_.count(info2.mem_handle), 1U);
  EXPECT_EQ(transport.mem_handles_.size(), 1U);
  EXPECT_EQ(transport.DeregisterMem(info1.mem_handle), SUCCESS);
  EXPECT_EQ(transport.DeregisterMem(info2.mem_handle), SUCCESS);
}

TEST_F(HixlClientUTest, DirectClientTransportDeregisterMemUnregFailKeepsMapping) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client));
  MemHandle engine_handle = reinterpret_cast<MemHandle>(0x2000);
  MemHandle fake_handle = reinterpret_cast<MemHandle>(0xDEAD);
  transport.handle_to_mem_handle_[engine_handle] = fake_handle;
  transport.mem_handles_.push_back(fake_handle);

  EXPECT_EQ(transport.DeregisterMem(engine_handle), PARAM_INVALID);
  EXPECT_EQ(transport.handle_to_mem_handle_.count(engine_handle), 1U);
  EXPECT_EQ(transport.mem_handles_.size(), 1U);
}

TEST_F(HixlClientUTest, DirectClientTransportDeregisterMemIsolatesHandle) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client));
  int32_t buf = 0;
  const auto host_info = MakeHostMemInfo(&buf);
  ASSERT_EQ(transport.RegisterMem(host_info), SUCCESS);
  MemHandle other_handle = reinterpret_cast<MemHandle>(0xBEEF);
  MemHandle fake_device_handle = reinterpret_cast<MemHandle>(0xBEEF);
  transport.handle_to_mem_handle_[other_handle] = fake_device_handle;

  EXPECT_EQ(transport.DeregisterMem(host_info.mem_handle), SUCCESS);
  EXPECT_EQ(transport.handle_to_mem_handle_.count(host_info.mem_handle), 0U);
  EXPECT_EQ(transport.handle_to_mem_handle_.count(other_handle), 1U);
  EXPECT_TRUE(transport.mem_handles_.empty());
}

TEST_F(HixlClientUTest, DirectClientTransportRegisterMemSameHandleIsIdempotent) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client));
  int32_t buf = 0;
  const auto info = MakeHostMemInfo(&buf);
  ASSERT_EQ(transport.RegisterMem(info), SUCCESS);
  ASSERT_EQ(transport.RegisterMem(info), SUCCESS);
  EXPECT_EQ(transport.handle_to_mem_handle_.size(), 1U);
  EXPECT_EQ(transport.mem_handles_.size(), 1U);
  EXPECT_EQ(transport.DeregisterMem(info.mem_handle), SUCCESS);
}

TEST_F(HixlClientUTest, DirectMultiChannelTransportDeregisterMemMissingHandleSucceeds) {
  HixlCSClient client1;
  HixlCSClient client2;
  ASSERT_EQ(CreateStatusHostClient(client1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(client2), SUCCESS);
  DirectMultiChannelTransport transport;
  transport.dispatcher_.handles_ = {static_cast<HixlClientHandle>(&client1), static_cast<HixlClientHandle>(&client2)};
  EXPECT_EQ(transport.DeregisterMem(reinterpret_cast<MemHandle>(0x1000)), SUCCESS);
}

TEST_F(HixlClientUTest, DirectMultiChannelTransportDeregisterMemClearsOnlyTarget) {
  HixlCSClient client1;
  HixlCSClient client2;
  ASSERT_EQ(CreateStatusHostClient(client1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(client2), SUCCESS);
  DirectMultiChannelTransport transport;
  transport.dispatcher_.handles_ = {static_cast<HixlClientHandle>(&client1), static_cast<HixlClientHandle>(&client2)};
  int32_t buf1 = 0;
  int32_t buf2 = 0;
  const auto info1 = MakeHostMemInfo(&buf1);
  const auto info2 = MakeHostMemInfo(&buf2);
  ASSERT_EQ(transport.RegisterMem(info1), SUCCESS);
  ASSERT_EQ(transport.RegisterMem(info2), SUCCESS);
  ASSERT_EQ(transport.handle_to_mem_handles_.size(), 2U);
  EXPECT_EQ(transport.mem_handles_.size(), 4U);

  EXPECT_EQ(transport.DeregisterMem(info1.mem_handle), SUCCESS);
  EXPECT_EQ(transport.handle_to_mem_handles_.count(info1.mem_handle), 0U);
  EXPECT_EQ(transport.handle_to_mem_handles_.count(info2.mem_handle), 1U);
  EXPECT_EQ(transport.handle_to_mem_handles_[info2.mem_handle].size(), 2U);
  EXPECT_EQ(transport.mem_handles_.size(), 2U);
  EXPECT_EQ(transport.DeregisterMem(info1.mem_handle), SUCCESS);
  EXPECT_EQ(transport.DeregisterMem(info2.mem_handle), SUCCESS);
}

TEST_F(HixlClientUTest, DirectMultiChannelTransportDeregisterMemUnregFailKeepsMapping) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  DirectMultiChannelTransport transport;
  transport.dispatcher_.handles_ = {static_cast<HixlClientHandle>(&client)};
  MemHandle engine_handle = reinterpret_cast<MemHandle>(0x2000);
  MemHandle fake_handle = reinterpret_cast<MemHandle>(0xDEAD);
  auto handle = static_cast<HixlClientHandle>(&client);
  transport.handle_to_mem_handles_[engine_handle] = {{handle, fake_handle}};
  transport.mem_handles_.push_back({handle, fake_handle});

  EXPECT_EQ(transport.DeregisterMem(engine_handle), PARAM_INVALID);
  EXPECT_EQ(transport.handle_to_mem_handles_.count(engine_handle), 1U);
  EXPECT_EQ(transport.mem_handles_.size(), 1U);
}

TEST_F(HixlClientUTest, DirectMultiChannelTransportDeregisterMemPartialUnregFailKeepsFailedHandle) {
  HixlCSClient client1;
  HixlCSClient client2;
  ASSERT_EQ(CreateStatusHostClient(client1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(client2), SUCCESS);
  DirectMultiChannelTransport transport;
  transport.dispatcher_.handles_ = {static_cast<HixlClientHandle>(&client1), static_cast<HixlClientHandle>(&client2)};
  int32_t buf = 0;
  const auto info = MakeHostMemInfo(&buf);
  ASSERT_EQ(transport.RegisterMem(info), SUCCESS);
  ASSERT_EQ(transport.handle_to_mem_handles_[info.mem_handle].size(), 2U);
  MemHandle fake_handle = reinterpret_cast<MemHandle>(0xDEAD);
  transport.handle_to_mem_handles_[info.mem_handle][1].second = fake_handle;
  transport.mem_handles_[1].second = fake_handle;

  EXPECT_EQ(transport.DeregisterMem(info.mem_handle), PARAM_INVALID);
  ASSERT_EQ(transport.handle_to_mem_handles_.count(info.mem_handle), 1U);
  ASSERT_EQ(transport.handle_to_mem_handles_[info.mem_handle].size(), 1U);
  EXPECT_EQ(transport.handle_to_mem_handles_[info.mem_handle][0].second, fake_handle);
  ASSERT_EQ(transport.mem_handles_.size(), 1U);
  EXPECT_EQ(transport.mem_handles_[0].second, fake_handle);
}

TEST_F(HixlClientUTest, DirectMultiChannelTransportDeregisterMemIsolatesHandle) {
  HixlCSClient client1;
  HixlCSClient client2;
  ASSERT_EQ(CreateStatusHostClient(client1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(client2), SUCCESS);
  DirectMultiChannelTransport transport;
  transport.dispatcher_.handles_ = {static_cast<HixlClientHandle>(&client1), static_cast<HixlClientHandle>(&client2)};
  int32_t buf = 0;
  const auto host_info = MakeHostMemInfo(&buf);
  ASSERT_EQ(transport.RegisterMem(host_info), SUCCESS);
  MemHandle other_handle = reinterpret_cast<MemHandle>(0xBEEF);
  MemHandle fake_device_handle = reinterpret_cast<MemHandle>(0xBEEF);
  transport.handle_to_mem_handles_[other_handle] = {{static_cast<HixlClientHandle>(&client1), fake_device_handle}};

  EXPECT_EQ(transport.DeregisterMem(host_info.mem_handle), SUCCESS);
  EXPECT_EQ(transport.handle_to_mem_handles_.count(host_info.mem_handle), 0U);
  EXPECT_EQ(transport.handle_to_mem_handles_.count(other_handle), 1U);
  EXPECT_TRUE(transport.mem_handles_.empty());
}

TEST_F(HixlClientUTest, DirectMultiChannelTransportRegisterMemSameHandleIsIdempotent) {
  HixlCSClient client1;
  HixlCSClient client2;
  ASSERT_EQ(CreateStatusHostClient(client1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(client2), SUCCESS);
  DirectMultiChannelTransport transport;
  transport.dispatcher_.handles_ = {static_cast<HixlClientHandle>(&client1), static_cast<HixlClientHandle>(&client2)};
  int32_t buf = 0;
  const auto info = MakeHostMemInfo(&buf);
  ASSERT_EQ(transport.RegisterMem(info), SUCCESS);
  ASSERT_EQ(transport.RegisterMem(info), SUCCESS);
  EXPECT_EQ(transport.handle_to_mem_handles_.size(), 1U);
  EXPECT_EQ(transport.mem_handles_.size(), 2U);
  EXPECT_EQ(transport.DeregisterMem(info.mem_handle), SUCCESS);
}

TEST_F(HixlClientUTest, UbClientTransportDeregisterMemMissingHandleSucceeds) {
  UbClientTransport transport({});
  EXPECT_EQ(transport.DeregisterMem(reinterpret_cast<MemHandle>(0x1000)), SUCCESS);
}

TEST_F(HixlClientUTest, UbClientTransportDeregisterMemNullHandleClearsTarget) {
  UbClientTransport transport({});
  SetupUbTransportWithSegments(transport);
  const uintptr_t addr = 0x1000U;
  constexpr uint64_t kRangeLen = 0x2000U;
  MemHandle engine_handle = reinterpret_cast<MemHandle>(addr);
  UbClientTransport::AddrMemRecord rec{};
  rec.addr = addr;
  rec.len = kRangeLen;
  rec.type = MEM_DEVICE;
  transport.handle_to_mem_record_[engine_handle] = rec;
  EXPECT_EQ(transport.DeregisterMem(engine_handle), SUCCESS);
  EXPECT_FALSE((transport.handle_to_mem_record_.count(engine_handle) > 0U));
  EXPECT_FALSE(LocalSegContains(transport, addr, kRangeLen));
  ASSERT_EQ(transport.local_segments_.size(), 1U);
  EXPECT_EQ(transport.local_segments_[0]->GetMemType(), MEM_HOST);
}

TEST_F(HixlClientUTest, UbClientTransportDeregisterMemClearsOnlyTarget) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto handle = static_cast<HixlClientHandle>(&client);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_H2H, handle}});
  int32_t buf1 = 0;
  int32_t buf2 = 0;
  const auto info1 = MakeHostMemInfo(&buf1);
  const auto info2 = MakeHostMemInfo(&buf2);
  ASSERT_EQ(transport.RegisterMem(info1), SUCCESS);
  ASSERT_EQ(transport.RegisterMem(info2), SUCCESS);
  ASSERT_EQ(transport.handle_to_mem_record_.size(), 2U);

  const uintptr_t addr1 = reinterpret_cast<uintptr_t>(&buf1);
  const uintptr_t addr2 = reinterpret_cast<uintptr_t>(&buf2);
  EXPECT_EQ(transport.DeregisterMem(info1.mem_handle), SUCCESS);
  EXPECT_FALSE((transport.handle_to_mem_record_.count(info1.mem_handle) > 0U));
  EXPECT_TRUE((transport.handle_to_mem_record_.count(info2.mem_handle) > 0U));
  EXPECT_EQ(transport.handle_to_mem_record_.at(info2.mem_handle).handles.size(), 1U);
  EXPECT_FALSE(LocalSegContains(transport, addr1, sizeof(buf1)));
  EXPECT_TRUE(LocalSegContains(transport, addr2, sizeof(buf2)));
  EXPECT_EQ(transport.DeregisterMem(info2.mem_handle), SUCCESS);
  EXPECT_FALSE(LocalSegContains(transport, addr2, sizeof(buf2)));
  EXPECT_TRUE(transport.local_segments_.empty());
}

TEST_F(HixlClientUTest, UbClientTransportDeregisterMemUnregFailKeepsMapping) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto handle = static_cast<HixlClientHandle>(&client);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_H2H, handle}});
  const uintptr_t addr = 0x2000U;
  MemHandle engine_handle = reinterpret_cast<MemHandle>(addr);
  MemHandle fake_handle = reinterpret_cast<MemHandle>(0xDEAD);
  UbClientTransport::AddrMemRecord rec{};
  rec.addr = addr;
  rec.len = sizeof(int32_t);
  rec.type = MEM_HOST;
  rec.handles[handle] = fake_handle;
  transport.handle_to_mem_record_[engine_handle] = rec;

  EXPECT_EQ(transport.DeregisterMem(engine_handle), PARAM_INVALID);
  ASSERT_TRUE((transport.handle_to_mem_record_.count(engine_handle) > 0U));
  EXPECT_EQ(transport.handle_to_mem_record_.at(engine_handle).handles.size(), 1U);
}

TEST_F(HixlClientUTest, UbClientTransportRollbackKeepsHandleWhenUnregFails) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto handle = static_cast<HixlClientHandle>(&client);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_H2H, handle}});
  MemHandle fake_handle = reinterpret_cast<MemHandle>(0xDEAD);
  transport.mem_handles_[CommType::COMM_TYPE_UB_H2H].push_back(fake_handle);

  const std::map<HixlClientHandle, MemHandle> addr_handles{{handle, fake_handle}};
  EXPECT_EQ(transport.RollbackRegisteredHandles(addr_handles, 0x1000U), PARAM_INVALID);
  ASSERT_EQ(transport.mem_handles_[CommType::COMM_TYPE_UB_H2H].size(), 1U);
  EXPECT_EQ(transport.mem_handles_[CommType::COMM_TYPE_UB_H2H][0], fake_handle);
}

TEST_F(HixlClientUTest, UbClientTransportRollbackNullHandleClearsMemHandle) {
  UbClientTransport transport({});
  transport.mem_handles_[CommType::COMM_TYPE_UB_D2D].push_back(nullptr);

  const std::map<HixlClientHandle, MemHandle> addr_handles{{reinterpret_cast<HixlClientHandle>(0x1000U), nullptr}};
  EXPECT_EQ(transport.RollbackRegisteredHandles(addr_handles, 0x1000U), SUCCESS);
  EXPECT_TRUE(transport.mem_handles_[CommType::COMM_TYPE_UB_D2D].empty());
}

TEST_F(HixlClientUTest, UbClientTransportRollbackUnregsSucceededHandle) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto handle = static_cast<HixlClientHandle>(&client);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_H2H, handle}});
  int32_t buf = 0;
  const auto info = MakeHostMemInfo(&buf);
  ASSERT_EQ(transport.RegisterMem(info), SUCCESS);
  ASSERT_EQ(transport.mem_handles_[CommType::COMM_TYPE_UB_H2H].size(), 1U);
  const MemHandle mh = transport.mem_handles_[CommType::COMM_TYPE_UB_H2H][0];

  const std::map<HixlClientHandle, MemHandle> addr_handles{{handle, mh}};
  EXPECT_EQ(transport.RollbackRegisteredHandles(addr_handles, info.mem.addr), SUCCESS);
  EXPECT_TRUE(transport.mem_handles_[CommType::COMM_TYPE_UB_H2H].empty());
}

TEST_F(HixlClientUTest, UbClientTransportSameAddrDifferentTypeKeepsBoth) {
  HixlCSClient host_client;
  HixlCSClient device_client;
  ASSERT_EQ(CreateStatusHostClient(host_client), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(device_client), SUCCESS);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_H2H, static_cast<HixlClientHandle>(&host_client)},
                               {CommType::COMM_TYPE_UB_D2D, static_cast<HixlClientHandle>(&device_client)}});
  int32_t src = 1;
  int32_t dst = 2;
  const auto host_info = MakeHostMemInfo(&src);
  const auto device_info = MakeDeviceMemInfo(&src);
  ASSERT_EQ(transport.RegisterMem(host_info), SUCCESS);
  ASSERT_EQ(transport.RegisterMem(device_info), SUCCESS);

  const uintptr_t addr = reinterpret_cast<uintptr_t>(&src);
  EXPECT_EQ(transport.handle_to_mem_record_.size(), 2U);
  EXPECT_TRUE((transport.handle_to_mem_record_.count(host_info.mem_handle) > 0U));
  EXPECT_TRUE((transport.handle_to_mem_record_.count(device_info.mem_handle) > 0U));
  EXPECT_TRUE(LocalSegContainsType(transport, addr, sizeof(src), MEM_HOST));
  EXPECT_TRUE(LocalSegContainsType(transport, addr, sizeof(src), MEM_DEVICE));

  auto remote_seg = std::make_shared<Segment>(MEM_DEVICE);
  ASSERT_EQ(remote_seg->AddRange(reinterpret_cast<uintptr_t>(&dst), sizeof(dst)), SUCCESS);
  transport.remote_segments_.push_back(remote_seg);

  EXPECT_EQ(transport.DeregisterMem(host_info.mem_handle), SUCCESS);
  EXPECT_FALSE((transport.handle_to_mem_record_.count(host_info.mem_handle) > 0U));
  EXPECT_TRUE((transport.handle_to_mem_record_.count(device_info.mem_handle) > 0U));
  EXPECT_FALSE(LocalSegContainsType(transport, addr, sizeof(src), MEM_HOST));
  EXPECT_TRUE(LocalSegContainsType(transport, addr, sizeof(src), MEM_DEVICE));

  TransferOpDesc op{addr, reinterpret_cast<uintptr_t>(&dst), sizeof(src)};
  std::map<CommType, std::vector<TransferOpDesc>> table;
  EXPECT_EQ(transport.ClassifyTransfers({op}, table), SUCCESS);
  ASSERT_EQ(table[CommType::COMM_TYPE_UB_D2D].size(), 1U);
  EXPECT_EQ(transport.DeregisterMem(device_info.mem_handle), SUCCESS);
}

TEST_F(HixlClientUTest, UbClientTransportRegisterMemSameHandleIsIdempotent) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto handle = static_cast<HixlClientHandle>(&client);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_H2H, handle}});
  int32_t buf = 0;
  const auto info = MakeHostMemInfo(&buf);
  ASSERT_EQ(transport.RegisterMem(info), SUCCESS);
  ASSERT_EQ(transport.RegisterMem(info), SUCCESS);
  EXPECT_EQ(transport.handle_to_mem_record_.size(), 1U);
  EXPECT_EQ(transport.handle_to_mem_record_.at(info.mem_handle).handles.size(), 1U);
  EXPECT_EQ(transport.DeregisterMem(info.mem_handle), SUCCESS);
}

TEST_F(HixlClientUTest, UbTransportClassifyLocalAddrOverflow) {
  UbClientTransport transport({});
  SetupUbTransportWithSegments(transport);

  TransferOpDesc op{static_cast<uintptr_t>(UINTPTR_MAX) - 10U, 0x3100, 20U};
  std::map<CommType, std::vector<TransferOpDesc>> table;
  EXPECT_EQ(transport.ClassifyTransfers({op}, table), PARAM_INVALID);

  transport.local_segments_.clear();
  transport.remote_segments_.clear();
  transport.handles_.clear();
}

}  // namespace hixl
