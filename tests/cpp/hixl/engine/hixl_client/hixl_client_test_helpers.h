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
 * @file hixl_client_test_helpers.h
 * @brief HixlClient 各测试文件共用的常量与夹具基类
 */

#ifndef CANN_HIXL_TESTS_ENGINE_HIXL_CLIENT_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_ENGINE_HIXL_CLIENT_TEST_HELPERS_H_

#include <memory>
#include <vector>
#include <map>
#include <cstdint>
#include <cstddef>
#include <string>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include "cs/hixl_cs_client.h"
#include "cs/channel/hcomm_host_channel.h"
#define private public
#include "engine/session/hixl_client.h"
#include "engine/transport/ub_client_transport.h"
#include "engine/routing/routing_client_transport.h"
#undef private
#include "engine/routing/endpoint_matcher.h"
#include "engine/test_mmpa_utils.h"

#include "engine/hixl_client/hixl_client_mock_server.h"

using namespace ::testing;

namespace hixl {

namespace hixl_client_test {

static constexpr uint32_t kDefaultTimeoutMs = 5000;

static constexpr uint32_t kShortMs = 1;

static constexpr uint32_t kMilliSeconds1 = 1;

static constexpr uint32_t kSleepLongTimeMs = 30000;

static constexpr uint32_t kCaptureLogTimeoutMs = 1000U;

static constexpr uint32_t kMemNum = 100U;

static constexpr uint32_t kNum1 = 1;

static constexpr uint32_t kNum2 = 2;

static constexpr uint32_t default_list_num = 2;

static constexpr uint32_t list_num_4ub = 4;

static constexpr uint8_t kDefaultRdmaTc = 132;

static constexpr uint8_t kDefaultRdmaSl = 4;

inline std::vector<uint32_t> kLocalMems(kMemNum, kNum1);

inline std::vector<uint32_t> kRemoteMems(kMemNum, kNum2);

// HixlClient always holds a RoutingClientTransport; tests inspecting a leaf transport reach it through the
// primary route (hixl_test is built with -fno-access-control, so no test accessor is needed in production code).
inline IClientTransport *PrimaryTransportOf(const HixlClient &client) {
  const auto *routing = dynamic_cast<const RoutingClientTransport *>(client.client_transport_.get());
  return routing != nullptr ? routing->group_->RouteAt(0U).transport.get() : client.client_transport_.get();
}

// server 内存信息
inline CommMem default_remote_mem_list[] = {{COMM_MEM_TYPE_HOST, &kRemoteMems[0], sizeof(uint32_t)},
                                            {COMM_MEM_TYPE_DEVICE, &kRemoteMems[2], sizeof(uint32_t)}};

inline CommMem remote_mem_list_4ub[] = {{COMM_MEM_TYPE_HOST, &kRemoteMems[0], sizeof(uint32_t)},
                                        {COMM_MEM_TYPE_DEVICE, &kRemoteMems[2], sizeof(uint32_t)},
                                        {COMM_MEM_TYPE_HOST, &kRemoteMems[4], sizeof(uint32_t)},
                                        {COMM_MEM_TYPE_DEVICE, &kRemoteMems[6], sizeof(uint32_t)}};

// client 内存信息
inline CommMem default_local_mem_list[] = {{COMM_MEM_TYPE_HOST, &kLocalMems[0], sizeof(uint32_t)},
                                           {COMM_MEM_TYPE_DEVICE, &kLocalMems[2], sizeof(uint32_t)}};

inline CommMem local_mem_list_4ub[] = {{COMM_MEM_TYPE_DEVICE, &kLocalMems[0], sizeof(uint32_t)},
                                       {COMM_MEM_TYPE_DEVICE, &kLocalMems[2], sizeof(uint32_t)},
                                       {COMM_MEM_TYPE_HOST, &kLocalMems[4], sizeof(uint32_t)},
                                       {COMM_MEM_TYPE_HOST, &kLocalMems[6], sizeof(uint32_t)}};

// Use common KernelJsonMmpaStub from test_mmpa_utils.h
using ClientMmpaStub = hixl::test::KernelJsonMmpaStub;

class HixlClientUTest : public hixl::test::PlainTlsTest {
 protected:
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(hixl::test::PlainTlsTest::SetUp());
    // TransferPool initialization loads device kernels, so MmpaStub must be ready before Create.
    hixl_test::InstallSysApiHooks(std::make_shared<ClientMmpaStub>());
    ClientConfig config{};
    config.rdma_tc = kDefaultRdmaTc;
    config.rdma_sl = kDefaultRdmaSl;
    server_ = MakeUnique<MockHixlServer>();
    client_ = MakeUnique<HixlClient>("127.0.0.1", kServerPort, config);
  }

  void TearDown() override {
    client_->Finalize();
    server_->DestroyServerAndUnreg();
    hixl_test::ResetSysApiHooks();
  }

  void StartServer(MockHixlServerMode mode) {
    server_->SetMode(mode);
    auto st = server_->CreateServer(Make4UbRemoteEpList());
    ASSERT_EQ(st, SUCCESS) << "Failed to start mock server";
    server_->RegMem(default_remote_mem_list, default_list_num);
    server_->ListenServer();
  }

  void StartServerReg4Ub(MockHixlServerMode mode) {
    server_->SetMode(mode);
    auto st = server_->CreateServer(Make4UbRemoteEpList());
    ASSERT_EQ(st, SUCCESS) << "Failed to start mock server";
    server_->RegMem(remote_mem_list_4ub, list_num_4ub);
    server_->ListenServer();
  }

  std::unique_ptr<HixlClient> client_;
  std::unique_ptr<MockHixlServer> server_;

  EndpointConfig MakeRoceHostLocalEp() {
    EndpointConfig ep{};
    ep.protocol = "roce";
    ep.comm_id = "127.0.0.1";
    ep.placement = "host";
    ep.net_instance_id = "superpod1-1";
    return ep;
  }

  EndpointConfig MakeRoceHostRemoteEp() {
    EndpointConfig ep{};
    ep.protocol = "roce";
    ep.comm_id = "127.0.0.1";
    ep.placement = "host";
    ep.net_instance_id = "superpod1-1";
    return ep;
  }

  EndpointConfig MakeUbHostLocalEp1() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80563";
    ep.dst_eid = "000000000000000000000000c0a80463";
    ep.placement = "host";
    ep.net_instance_id = "superpod1-1";
    return ep;
  }

  EndpointConfig MakeUbHostRemoteEp1() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80463";
    ep.dst_eid = "000000000000000000000000c0a80563";
    ep.placement = "host";
    ep.net_instance_id = "superpod1-1";
    return ep;
  }

  EndpointConfig MakeUbHostLocalEp2() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80763";
    ep.dst_eid = "000000000000000000000000c0a80663";
    ep.placement = "host";
    ep.net_instance_id = "superpod1-1";
    return ep;
  }

  EndpointConfig MakeUbDeviceRemoteEp2() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80663";
    ep.dst_eid = "000000000000000000000000c0a80763";
    ep.placement = "device";
    ep.net_instance_id = "superpod1-1";
    ep.device_info.phy_device_id = 12;
    return ep;
  }

  EndpointConfig MakeUbDeviceLocalEp3() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80363";
    ep.plane = "plane-a";
    ep.placement = "device";
    ep.net_instance_id = "superpod1-1";
    ep.device_info.phy_device_id = 12;
    return ep;
  }

  EndpointConfig MakeUbDeviceRemoteEp3() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80063";
    ep.plane = "plane-a";
    ep.placement = "device";
    ep.net_instance_id = "superpod1-1";
    ep.device_info.phy_device_id = 12;
    return ep;
  }

  EndpointConfig MakeUbDeviceLocalEp4() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80263";
    ep.plane = "plane-b";
    ep.placement = "device";
    ep.net_instance_id = "superpod1-1";
    ep.device_info.phy_device_id = 12;
    return ep;
  }

  EndpointConfig MakeUbHostRemoteEp4() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80163";
    ep.plane = "plane-b";
    ep.placement = "host";
    ep.net_instance_id = "superpod1-1";
    return ep;
  }

  EndpointConfig MakeUbDiffNetLocalEp1() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80563";
    ep.dst_eid = "000000000000000000000000c0a80463";
    ep.placement = "host";
    ep.net_instance_id = "superpod2-2";
    return ep;
  }

  EndpointConfig MakeUbDiffNetLocalEp2() {
    EndpointConfig ep{};
    ep.protocol = "ub_ctp";
    ep.comm_id = "000000000000000000000000c0a80763";
    ep.dst_eid = "000000000000000000000000c0a80663";
    ep.placement = "host";
    ep.net_instance_id = "superpod2-2";
    return ep;
  }

  EndpointConfig MakeRoceDiffNetLocalEp() {
    EndpointConfig ep{};
    ep.protocol = "roce";
    ep.comm_id = "127.0.0.1";
    ep.placement = "host";
    ep.net_instance_id = "superpod2-2";
    return ep;
  }

  std::vector<EndpointConfig> Make4UbRemoteEpList() {
    std::vector<EndpointConfig> ep_list;
    ep_list.push_back(MakeRoceHostRemoteEp());
    ep_list.push_back(MakeUbHostRemoteEp1());
    ep_list.push_back(MakeUbDeviceRemoteEp2());
    ep_list.push_back(MakeUbDeviceRemoteEp3());
    ep_list.push_back(MakeUbHostRemoteEp4());
    return ep_list;
  }

  static MemHandleInfo MakeMemInfo(uint32_t *buf, MemType type) {
    MemHandleInfo info{};
    info.mem_handle = reinterpret_cast<MemHandle>(buf);
    info.mem.addr = reinterpret_cast<uintptr_t>(buf);
    info.mem.len = sizeof(uint32_t);
    info.type = type;
    return info;
  }

  std::vector<MemHandleInfo> MakeMemInfoList() {
    return {MakeMemInfo(&kLocalMems[0], MEM_DEVICE), MakeMemInfo(&kLocalMems[2], MEM_HOST)};
  }

  std::vector<MemHandleInfo> Make4UbMemInfoList() {
    return {MakeMemInfo(&kLocalMems[0], MEM_DEVICE), MakeMemInfo(&kLocalMems[2], MEM_DEVICE),
            MakeMemInfo(&kLocalMems[4], MEM_HOST), MakeMemInfo(&kLocalMems[6], MEM_HOST)};
  }

  void InitializeBadJson(MockHixlServerMode bad_json_mode) {
    StartServer(bad_json_mode);
    std::vector<EndpointConfig> local_endpoint_list;
    local_endpoint_list.push_back(MakeRoceDiffNetLocalEp());
    Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
    EXPECT_EQ(st, PARAM_INVALID);
    st = client_->Finalize();
    EXPECT_EQ(st, SUCCESS);
    server_->DestroyServerAndUnreg();
  }

  void SetupTransferTest(bool use_4ub = false, bool is_lazy = false) {
    if (use_4ub) {
      StartServerReg4Ub(MockHixlServerMode::k4UbNormal);
    } else {
      StartServer(MockHixlServerMode::k4UbNormal);
    }

    std::vector<EndpointConfig> local_endpoint_list;
    if (use_4ub) {
      local_endpoint_list.push_back(MakeRoceHostLocalEp());
      local_endpoint_list.push_back(MakeUbHostLocalEp1());
      local_endpoint_list.push_back(MakeUbHostLocalEp2());
      local_endpoint_list.push_back(MakeUbDeviceLocalEp3());
      local_endpoint_list.push_back(MakeUbDeviceLocalEp4());
    } else {
      local_endpoint_list.push_back(MakeRoceDiffNetLocalEp());
    }

    Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs, is_lazy);
    EXPECT_EQ(st, SUCCESS);

    st = client_->RegisterMem(use_4ub ? Make4UbMemInfoList() : MakeMemInfoList());
    EXPECT_EQ(st, SUCCESS);

    st = client_->Connect(kDefaultTimeoutMs);
    EXPECT_EQ(st, SUCCESS);
  }

  void SetupLazyTransferTest(bool use_4ub = true) {
    SetupTransferTest(use_4ub, true);
  }

  // 创建单个传输操作
  TransferOpDesc CreateTransferOp(uint32_t index = 0, uint32_t *local_mem = &kLocalMems[0],
                                  uint32_t *remote_mem = &kRemoteMems[0]) {
    TransferOpDesc op_desc;
    op_desc.local_addr = reinterpret_cast<uintptr_t>(local_mem + index);
    op_desc.remote_addr = reinterpret_cast<uintptr_t>(remote_mem + index);
    op_desc.len = sizeof(uint32_t);
    return op_desc;
  }

  // 创建多个传输操作
  std::vector<TransferOpDesc> CreateTransferOps(size_t count = 1, uint32_t *local_mem = &kLocalMems[0],
                                                uint32_t *remote_mem = &kRemoteMems[0]) {
    std::vector<TransferOpDesc> op_descs;
    for (size_t i = 0; i < count; ++i) {
      op_descs.push_back(CreateTransferOp(i * 2, local_mem, remote_mem));
    }
    return op_descs;
  }

  // 创建异步传输请求
  TransferReq CreateAsyncTransfer(const std::vector<TransferOpDesc> &op_descs, TransferOp operation) {
    TransferReq req = nullptr;
    Status st = client_->TransferAsync(op_descs, operation, {}, req);
    EXPECT_EQ(st, SUCCESS);
    EXPECT_NE(req, nullptr);
    return req;
  }

  void SetupUbTransportWithSegments(UbClientTransport &transport) {
    transport.handles_[CommType::COMM_TYPE_UB_D2D] = reinterpret_cast<HixlClientHandle>(0x1000);
    transport.handles_[CommType::COMM_TYPE_UB_D2H] = reinterpret_cast<HixlClientHandle>(0x2000);
    transport.handles_[CommType::COMM_TYPE_UB_H2D] = reinterpret_cast<HixlClientHandle>(0x3000);
    transport.handles_[CommType::COMM_TYPE_UB_H2H] = reinterpret_cast<HixlClientHandle>(0x4000);
    auto dev_seg = std::make_shared<Segment>(MEM_DEVICE);
    EXPECT_EQ(dev_seg->AddRange(0x1000, 0x2000), SUCCESS);
    transport.local_segments_.push_back(dev_seg);
    transport.remote_segments_.push_back(std::make_shared<Segment>(MEM_DEVICE));
    EXPECT_EQ(transport.remote_segments_[0]->AddRange(0x3000, 0x2000), SUCCESS);

    auto host_seg = std::make_shared<Segment>(MEM_HOST);
    EXPECT_EQ(host_seg->AddRange(0x5000, 0x2000), SUCCESS);
    transport.local_segments_.push_back(host_seg);
    transport.remote_segments_.push_back(std::make_shared<Segment>(MEM_HOST));
    EXPECT_EQ(transport.remote_segments_[1]->AddRange(0x7000, 0x2000), SUCCESS);
  }

  static bool LocalSegContains(const UbClientTransport &transport, uintptr_t addr, size_t len) {
    for (const auto &seg : transport.local_segments_) {
      if (seg->Contains(addr, addr + len)) {
        return true;
      }
    }
    return false;
  }

  static bool LocalSegContainsType(const UbClientTransport &transport, uintptr_t addr, size_t len, MemType type) {
    for (const auto &seg : transport.local_segments_) {
      if (seg->GetMemType() == type && seg->Contains(addr, addr + len)) {
        return true;
      }
    }
    return false;
  }

  void VerifyClassifyResult(const std::map<CommType, std::vector<TransferOpDesc>> &table, CommType type,
                            uintptr_t expected_addr) {
    ASSERT_EQ(table.at(type).size(), 1U);
    EXPECT_EQ(table.at(type)[0].local_addr, expected_addr);
  }

  static EndpointDesc MakeStatusHostEndpoint() {
    EndpointDesc ep{};
    ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
    ep.protocol = COMM_PROTOCOL_ROCE;
    ep.commAddr.type = COMM_ADDR_TYPE_IP_V4;
    inet_pton(AF_INET, "127.0.0.1", &ep.commAddr.addr);
    return ep;
  }

  static Status CreateStatusHostClient(HixlCSClient &client) {
    EndpointDesc local = MakeStatusHostEndpoint();
    EndpointDesc remote = MakeStatusHostEndpoint();
    HixlClientConfig config{};
    HixlClientDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = kServerPort;
    desc.local_endpoint = &local;
    desc.remote_endpoint = &remote;
    return client.Create(&desc, &config);
  }

  static MemHandleInfo MakeHostMemInfo(int32_t *buf) {
    MemHandleInfo info{};
    info.mem.addr = reinterpret_cast<uintptr_t>(buf);
    info.mem.len = sizeof(*buf);
    info.type = MEM_HOST;
    info.mem_handle = reinterpret_cast<MemHandle>(buf);
    return info;
  }

  static MemHandleInfo MakeDeviceMemInfo(int32_t *buf) {
    MemHandleInfo info = MakeHostMemInfo(buf);
    info.type = MEM_DEVICE;
    info.mem_handle = reinterpret_cast<MemHandle>(reinterpret_cast<uintptr_t>(buf) | 1U);
    return info;
  }

  static CompleteHandleInfo *MakeHostCompleteHandle(uint64_t *flag) {
    constexpr uint32_t kRoceCompleteMagicForTest = 0x524F4345U;
    auto *complete_handle = new CompleteHandleInfo{};
    complete_handle->magic = kRoceCompleteMagicForTest;
    complete_handle->flag_index = 0;
    complete_handle->flag_address = flag;
    return complete_handle;
  }

  // EndpointMatcher helpers
  static GlobalResourceConfig MakeLinkPriorityConfig(LinkType priority) {
    GlobalResourceConfig config;
    config.comm_resource_config.link_priority = std::vector<LinkType>{priority};
    return config;
  }

  static EndpointConfig MakeUbEp(const std::string &comm_id, const std::string &dst_eid, const std::string &placement,
                                 const std::string &plane = "") {
    EndpointConfig ep;
    ep.protocol = "ub_ctp";
    ep.comm_id = comm_id;
    ep.dst_eid = dst_eid;
    ep.plane = plane;
    ep.placement = placement;
    ep.net_instance_id = "superpod1-1";
    return ep;
  }

  static EndpointConfig MakeUbHostEpWithServerId(const std::string &comm_id, const std::string &server_id) {
    EndpointConfig ep = MakeUbEp(comm_id, "", kPlacementHost, "plane-a");
    ep.server_id = server_id;
    return ep;
  }

  static EndpointConfig MakeDirectEp(const std::string &protocol, const std::string &net_instance_id) {
    EndpointConfig ep{};
    ep.protocol = protocol;
    ep.comm_id = (protocol == kProtocolUbRtp) ? "0000000000ff0ac0000000000a140200" : "127.0.0.1";
    ep.placement = kPlacementDevice;
    ep.net_instance_id = net_instance_id;
    return ep;
  }

  void MatchAndVerify(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                      size_t expected_pair_count, TransportKind expected_type) {
    std::vector<EndpointPair> matched_pairs;
    TransportKind transport_kind;
    Status st = EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind);
    EXPECT_EQ(st, SUCCESS);
    EXPECT_EQ(transport_kind, expected_type);
    ASSERT_EQ(matched_pairs.size(), expected_pair_count);
  }

  void MatchAndVerifyCommType(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                              CommType expected_comm_type) {
    std::vector<EndpointPair> matched_pairs;
    TransportKind transport_kind;
    Status st = EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind);
    EXPECT_EQ(st, SUCCESS);
    EXPECT_EQ(transport_kind, TransportKind::DIRECT);
    ASSERT_EQ(matched_pairs.size(), 1U);
    EXPECT_EQ(matched_pairs[0].type, expected_comm_type);
  }

  void MatchSingleDirectAndVerify(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                                  CommType expected_comm_type, EndpointPair &matched_pair) {
    std::vector<EndpointPair> matched_pairs;
    TransportKind transport_kind;
    ASSERT_EQ(EndpointMatcher::MatchEndpoints(local, remote, matched_pairs, transport_kind), SUCCESS);
    EXPECT_EQ(transport_kind, TransportKind::DIRECT);
    ASSERT_EQ(matched_pairs.size(), 1U);
    EXPECT_EQ(matched_pairs[0].type, expected_comm_type);
    matched_pair = matched_pairs[0];
  }
};

}  // namespace hixl_client_test

}  // namespace hixl

#endif  // CANN_HIXL_TESTS_ENGINE_HIXL_CLIENT_TEST_HELPERS_H_
