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
 * @file hixl_engine_ubmem_unittest.cc
 * @brief HixlEngine UB 内存相关用例
 */

#include <cstdint>
#include <map>
#include <vector>
#include <gtest/gtest.h>

#define private public
#undef private
#include "engine/engine_factory.h"
#include "engine/hixl_test_helpers.h"

#include "engine/hixl_engine/hixl_engine_test_helpers.h"

namespace hixl {

using namespace hixl_engine_test;

// auto_connect=1 + 同实例（UB transport）：显式 Connect 后再 transfer
TEST_F(HixlEngineTest, TestAutoConnectUbExplicitConnectBeforeTransfer) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1, dst = 2;
  MemHandle handle1 = nullptr, handle2 = nullptr;
  InitAutoConnectEngines(engine1, engine2, src, dst, handle1, handle2, true);

  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);

  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {desc}, kTimeOut), SUCCESS);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

// auto_connect=1 + 同实例（UB transport 1条链路）：先 transfer 再显式 Connect 再 transfer
// 仅 D2D 一条链路，transfer 已建完，显式 Connect 无链路可补 → ALREADY_CONNECTED
TEST_F(HixlEngineTest, TestAutoConnectUbTransferThenExplicitConnect) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1, dst = 2;
  MemHandle handle1 = nullptr, handle2 = nullptr;
  InitAutoConnectEngines(engine1, engine2, src, dst, handle1, handle2, true);

  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {desc}, kTimeOut), SUCCESS);

  // 仅 1 条 D2D 链路，transfer 已建完，显式 Connect 返回 ALREADY_CONNECTED
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), ALREADY_CONNECTED);

  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", WRITE, {desc}, kTimeOut), SUCCESS);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

// auto_connect=1 + 同实例（UB transport 4条链路）：先 transfer 再显式 Connect 再 transfer
// client 已存在时，显式 Connect 直接返回 ALREADY_CONNECTED
TEST_F(HixlEngineTest, TestAutoConnectUb4LinksTransferThenExplicitConnect) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1, dst = 2;
  MemHandle handle1 = nullptr, handle2 = nullptr;
  // 使用 4 条 UB 链路配置
  std::map<AscendString, AscendString> auto_connect_opts = options_4ub;
  auto_connect_opts[hixl::OPTION_AUTO_CONNECT] = "1";
  CreateAndInitEngine(engine1, auto_connect_opts);
  CreateAndInitEngine(engine2, options_4ub_pair);
  Register(engine1, &src, handle1);
  Register(engine2, &dst, handle2);

  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {desc}, kTimeOut), SUCCESS);

  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), ALREADY_CONNECTED);

  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", WRITE, {desc}, kTimeOut), SUCCESS);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

// auto_connect=1 + 同实例（UB transport）：显式 Connect 两次
// 二次 Connect 返回 ALREADY_CONNECTED
TEST_F(HixlEngineTest, TestAutoConnectUbDoubleConnect) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1, dst = 2;
  MemHandle handle1 = nullptr, handle2 = nullptr;
  InitAutoConnectEngines(engine1, engine2, src, dst, handle1, handle2, true);

  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), ALREADY_CONNECTED);

  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {desc}, kTimeOut), SUCCESS);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, EngineFactoryUsesHixlEngineWhenUbmemProtocolDesc) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ubmem"]})";
  HixlOptions parsed;
  auto engine = EngineFactory::CreateEngine("127.0.0.1:26000", options, parsed);
  ASSERT_NE(engine, nullptr);
  EXPECT_NE(dynamic_cast<HixlEngine *>(engine.get()), nullptr);
  EXPECT_TRUE(parsed.EnableUbMem().value_or(false));
}

TEST_F(HixlEngineTest, EngineFactoryUsesHixlEngineWhenUbMemEnabled) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  HixlOptions parsed;
  auto engine = EngineFactory::CreateEngine("127.0.0.1:26000", options, parsed);
  ASSERT_NE(engine, nullptr);
  EXPECT_NE(dynamic_cast<HixlEngine *>(engine.get()), nullptr);
}

TEST_F(HixlEngineTest, InitializeUbMemSucceedsAndRegisterMem) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);
  SetHccnConfContent("address_23=10.10.10.23\n");
  std::map<AscendString, AscendString> options = BuildOptions(BuildVersionOnlyLocalCommRes("1.3"));
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"enable_aicpu_unfold":false}})";
  HixlEngine engine("127.0.0.1");
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  ASSERT_EQ(engine.Initialize(parsed), SUCCESS);
  EXPECT_TRUE(engine.enable_ubmem_);
  ASSERT_EQ(engine.endpoint_list_.size(), 1U);
  EXPECT_EQ(engine.endpoint_list_[0].protocol, kProtocolUbmem);
  EXPECT_EQ(engine.endpoint_list_[0].placement, kPlacementDevice);
  EXPECT_FALSE(engine.auto_connect_);
  EXPECT_FALSE(engine.client_manager_.health_monitor_.HeartbeatRunning());
  std::vector<uint8_t> buf(64, 0);
  MemDesc mem{};
  mem.addr = reinterpret_cast<uintptr_t>(buf.data());
  mem.len = buf.size();
  MemHandle handle = nullptr;
  EXPECT_EQ(engine.RegisterMem(mem, MEM_HOST, handle), SUCCESS);
  EXPECT_NE(handle, nullptr);
  ASSERT_EQ(engine.mem_map_.count(handle), 1U);
  EXPECT_EQ(engine.server_.handle_to_addr_.count(handle), 1U);
  std::vector<MemInfo> mem_info = engine.server_.GetRegisteredMemInfo();
  EXPECT_FALSE(mem_info.empty());
  MemHandle duplicate_handle = nullptr;
  EXPECT_EQ(engine.RegisterMem(mem, MEM_HOST, duplicate_handle), SUCCESS);
  EXPECT_EQ(duplicate_handle, handle);
  EXPECT_EQ(engine.DeregisterMem(handle), SUCCESS);
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeUbMemRegisterMemLocalOnlySkipsServerReg) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);
  SetHccnConfContent("address_23=10.10.10.23\n");
  std::map<AscendString, AscendString> options = BuildOptions(BuildVersionOnlyLocalCommRes("1.3"));
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"enable_aicpu_unfold":false}})";
  HixlEngine engine("127.0.0.1");
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  ASSERT_EQ(engine.Initialize(parsed), SUCCESS);
  ASSERT_EQ(engine.endpoint_list_.size(), 1U);
  EXPECT_EQ(engine.endpoint_list_[0].protocol, kProtocolUbmem);

  std::vector<uint8_t> buf(64, 0);
  MemDesc mem{};
  mem.addr = reinterpret_cast<uintptr_t>(buf.data());
  mem.len = buf.size();
  mem.local_only = true;
  MemHandle handle = nullptr;
  EXPECT_EQ(engine.RegisterMem(mem, MEM_HOST, handle), SUCCESS);
  EXPECT_NE(handle, nullptr);
  ASSERT_EQ(engine.mem_map_.count(handle), 1U);
  ASSERT_EQ(engine.server_.handle_to_addr_.count(handle), 1U);
  EXPECT_TRUE(engine.server_.handle_to_addr_.at(handle).local_only);
  EXPECT_TRUE(engine.server_.GetRegisteredMemInfo().empty());

  MemHandle duplicate_handle = nullptr;
  EXPECT_EQ(engine.RegisterMem(mem, MEM_HOST, duplicate_handle), SUCCESS);
  EXPECT_EQ(duplicate_handle, handle);
  EXPECT_EQ(engine.DeregisterMem(handle), SUCCESS);
  EXPECT_EQ(engine.server_.handle_to_addr_.count(handle), 0U);
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeUbMemRegisterMemRejectsLocalOnlyMismatch) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);
  SetHccnConfContent("address_23=10.10.10.23\n");
  std::map<AscendString, AscendString> options = BuildOptions(BuildVersionOnlyLocalCommRes("1.3"));
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"enable_aicpu_unfold":false}})";
  HixlEngine engine("127.0.0.1");
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  ASSERT_EQ(engine.Initialize(parsed), SUCCESS);

  std::vector<uint8_t> local_only_buf(64, 0);
  MemDesc local_only{};
  local_only.addr = reinterpret_cast<uintptr_t>(local_only_buf.data());
  local_only.len = local_only_buf.size();
  local_only.local_only = true;
  MemHandle local_only_handle = nullptr;
  ASSERT_EQ(engine.RegisterMem(local_only, MEM_HOST, local_only_handle), SUCCESS);

  // 已按 local-only 注册的内存，不允许再以 local_only=false 注册同一区间。
  MemDesc conflicting = local_only;
  conflicting.local_only = false;
  MemHandle conflicting_handle = nullptr;
  EXPECT_EQ(engine.RegisterMem(conflicting, MEM_HOST, conflicting_handle), PARAM_INVALID);
  EXPECT_EQ(conflicting_handle, nullptr);
  EXPECT_EQ(engine.server_.handle_to_addr_.count(local_only_handle), 1U);
  EXPECT_EQ(engine.DeregisterMem(local_only_handle), SUCCESS);
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeUbMemViaUbmemProtocolDesc) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);
  SetHccnConfContent("address_23=10.10.10.23\n");
  std::map<AscendString, AscendString> options = BuildOptions(BuildVersionOnlyLocalCommRes("1.3"));
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":["ubmem"]})";
  HixlEngine engine("127.0.0.1");
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  ASSERT_EQ(engine.Initialize(parsed), SUCCESS);
  EXPECT_TRUE(engine.enable_ubmem_);
  ASSERT_EQ(engine.endpoint_list_.size(), 1U);
  EXPECT_EQ(engine.endpoint_list_[0].protocol, kProtocolUbmem);
  EXPECT_EQ(engine.endpoint_list_[0].placement, kPlacementDevice);
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeUbMemIgnoresOtherProtocolDescWhenSwitchEnabled) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);
  SetHccnConfContent("address_23=10.10.10.23\n");
  std::map<AscendString, AscendString> options = BuildOptions(BuildVersionOnlyLocalCommRes("1.3"));
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"enable_aicpu_unfold":false},)"
                                                 R"("comm_resource_config.protocol_desc":["roce:device"]})";
  HixlEngine engine("127.0.0.1");
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  ASSERT_EQ(engine.Initialize(parsed), SUCCESS);
  ASSERT_EQ(engine.endpoint_list_.size(), 1U);
  EXPECT_EQ(engine.endpoint_list_[0].protocol, kProtocolUbmem);
  EXPECT_EQ(engine.endpoint_list_[0].placement, kPlacementDevice);
  engine.Finalize();
}

TEST_F(HixlEngineTest, UbMemAutoConnectStartsHeartbeat) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);
  SetHccnConfContent("address_23=10.10.10.23\n");
  std::map<AscendString, AscendString> options = BuildOptions(BuildVersionOnlyLocalCommRes("1.3"));
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  options[hixl::OPTION_AUTO_CONNECT] = "1";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"enable_aicpu_unfold":false}})";
  HixlEngine engine("127.0.0.1");
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  ASSERT_EQ(engine.Initialize(parsed), SUCCESS);
  EXPECT_TRUE(engine.auto_connect_);
  EXPECT_TRUE(engine.client_manager_.health_monitor_.HeartbeatRunning());
  engine.Finalize();
}

TEST_F(HixlEngineTest, UbMemCrossSuperPodKeepsUbmemAndRoceDevice) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);
  SetHccnConfContent("address_23=10.10.10.23\n");
  std::map<AscendString, AscendString> options = BuildOptions(BuildVersionOnlyLocalCommRes("1.3"));
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"enable_aicpu_unfold":false},)"
                                                 R"("comm_resource_config.protocol_desc":["ubmem","roce:device"]})";
  HixlEngine engine("127.0.0.1");
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  ASSERT_EQ(engine.Initialize(parsed), SUCCESS);
  EXPECT_TRUE(engine.enable_ubmem_);
  bool has_ubmem = false;
  bool has_roce_device = false;
  for (const auto &ep : engine.endpoint_list_) {
    has_ubmem = has_ubmem || (ep.protocol == kProtocolUbmem && ep.placement == kPlacementDevice);
    has_roce_device = has_roce_device || (ep.protocol == kProtocolRoce && ep.placement == kPlacementDevice);
  }
  EXPECT_TRUE(has_ubmem);
  EXPECT_TRUE(has_roce_device);
  std::vector<uint8_t> buf(64, 0);
  MemDesc mem{};
  mem.addr = reinterpret_cast<uintptr_t>(buf.data());
  mem.len = buf.size();
  MemHandle handle = nullptr;
  EXPECT_EQ(engine.RegisterMem(mem, MEM_HOST, handle), SUCCESS);
  EXPECT_NE(handle, nullptr);
  ASSERT_EQ(engine.mem_map_.count(handle), 1U);
  EXPECT_EQ(engine.mem_map_.at(handle).type, MEM_HOST);
  EXPECT_EQ(engine.server_.handle_to_addr_.count(handle), 1U);
  EXPECT_EQ(engine.DeregisterMem(handle), SUCCESS);
  engine.Finalize();
}

TEST_F(HixlEngineTest, UbMemCrossSuperPodKeepsUbmemWhenRoceDeviceMissing) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);
  SetHccnConfContent("address_23=10.10.10.23\n");
  std::map<AscendString, AscendString> options =
      BuildOptions(BuildLocalCommRes("superpod1_1", "1.3", {BuildHostRoceEndpoint("127.0.0.1")}));
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"enable_aicpu_unfold":false},)"
                                                 R"("comm_resource_config.protocol_desc":["ubmem","roce:device"]})";
  HixlEngine engine("127.0.0.1");
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
  ASSERT_EQ(engine.Initialize(parsed), SUCCESS);
  ASSERT_EQ(engine.endpoint_list_.size(), 1U);
  EXPECT_EQ(engine.endpoint_list_[0].protocol, kProtocolUbmem);
  EXPECT_EQ(engine.endpoint_list_[0].placement, kPlacementDevice);
  engine.Finalize();
}

}  // namespace hixl
