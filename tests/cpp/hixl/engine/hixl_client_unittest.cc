/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <memory>
#include <vector>
#include <cstdint>
#include <string>
#include <utility>
#include <iostream>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "depends/ctrl_msg_test_helper.h"

#include "cs/hixl_cs.h"
#include "cs/hixl_cs_client.h"
#include "cs/hixl_cs_inner.h"
#include "cs/channel/hcomm_host_channel.h"
#include "engine/endpoint_test_utils.h"
#define private public
#include "engine/session/hixl_client.h"
#include "engine/transport/direct_client_transport.h"
#include "engine/transport/direct_multi_channel_transport.h"
#include "engine/transport/ub_client_transport.h"
#include "engine/transport/ub_multi_channel_transport.h"
#include "engine/routing/routing_client_transport.h"
#undef private
#include "engine/transport/client_transport_factory.h"
#include "engine/endpoint_generator/endpoint_generator.h"
#include "engine/routing/endpoint_matcher.h"
#include "common/hixl_inner_types.h"
#include "profiling/prof_reporter.h"
#include "depends/ascendcl/src/ascendcl_stub.h"
#include "depends/mmpa/src/mmpa_stub.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "depends/runtime/src/runtime_stub.h"
#include "depends/slog/src/slog_stub.h"
#include "engine/test_mmpa_utils.h"
#include "common/hixl_utils.h"
#include "common/ctrl_msg_plugin.h"
#include "common/segment.h"
#include "engine/hixl_client/hixl_client_test_helpers.h"

using namespace ::testing;

namespace hixl {

using namespace hixl_client_test;

namespace {
uint32_t g_client_destroy_count = 0U;
}

extern "C" HixlStatus __real_HixlCSClientDestroy(HixlClientHandle client_handle);

extern "C" HixlStatus __wrap_HixlCSClientDestroy(HixlClientHandle client_handle) {
  ++g_client_destroy_count;
  return __real_HixlCSClientDestroy(client_handle);
}

// Initialize 接口测试：正常场景 创建 ub 链路4条
TEST_F(HixlClientUTest, Initialize4UBTest) {
  // 启动模拟服务端
  StartServer(MockHixlServerMode::k4UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeRoceHostLocalEp());
  local_endpoint_list.push_back(MakeUbHostLocalEp1());
  local_endpoint_list.push_back(MakeUbHostLocalEp2());
  local_endpoint_list.push_back(MakeUbDeviceLocalEp3());
  local_endpoint_list.push_back(MakeUbDeviceLocalEp4());
  Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_NE(client_->connection_, nullptr);
  EXPECT_EQ(client_->Finalize(), SUCCESS);
}

TEST_F(HixlClientUTest, InitializeUsesParsedLinkPriority) {
  auto local_pg = MakeUbDeviceLocalEp3();
  auto remote_pg = MakeUbDeviceRemoteEp3();
  local_pg.plane = remote_pg.plane = "plane_pg_0";
  auto local_direct = MakeUbDeviceLocalEp4();
  auto remote_direct = MakeUbHostRemoteEp4();
  remote_direct.placement = "device";
  remote_direct.device_info = remote_pg.device_info;
  local_direct.plane = remote_direct.plane = "mesh";
  local_direct.dst_eid = remote_direct.comm_id;
  remote_direct.dst_eid = local_direct.comm_id;
  ASSERT_EQ(server_->CreateServer({remote_pg, remote_direct}), SUCCESS);
  ASSERT_EQ(server_->SetEndpointResponse({remote_pg, remote_direct}), SUCCESS);
  server_->ListenServer();
  for (const auto *json : {"{}", R"({"comm_resource_config.link_priority":"PEER2NET"})",
                           R"({"comm_resource_config.link_priority":"PEER2PEER"})"}) {
    SCOPED_TRACE(json);
    HixlOptions options;
    ASSERT_EQ(HixlOptions::Parse({{OPTION_GLOBAL_RESOURCE_CONFIG, json}}, options), SUCCESS);
    ClientConfig config{};
    config.global_config = options.GlobalResourceCfg().value();
    HixlClient client("127.0.0.1", kServerPort, config);
    ASSERT_EQ(client.Initialize({local_direct, local_pg}, kDefaultTimeoutMs, true), SUCCESS);
    ASSERT_EQ(client.link_pairs_.size(), 1U);
    EXPECT_EQ(client.link_pairs_[0].local.comm_id,
              std::string(json).find("PEER2PEER") != std::string::npos ? local_direct.comm_id : local_pg.comm_id);
    EXPECT_EQ(client.Finalize(), SUCCESS);
  }
}

TEST_F(HixlClientUTest, InitializeUsesProtocolDescOrder) {
  auto local_hccs = MakeDirectEp(kProtocolHccs, "superpod1-1");
  auto local_roce = MakeDirectEp(kProtocolRoce, "superpod1-1");
  auto remote_hccs = MakeDirectEp(kProtocolHccs, "superpod1-1");
  auto remote_roce = MakeDirectEp(kProtocolRoce, "superpod1-1");
  for (auto *ep : {&local_hccs, &local_roce}) {
    ep->device_info.phy_device_id = 0;
  }
  for (auto *ep : {&remote_hccs, &remote_roce}) {
    ep->device_info.phy_device_id = 1;
  }
  local_hccs.comm_id = "0";
  remote_hccs.comm_id = "1";
  ASSERT_EQ(server_->CreateServer({remote_hccs, remote_roce}), SUCCESS);
  ASSERT_EQ(server_->SetEndpointResponse({remote_hccs, remote_roce}), SUCCESS);
  server_->ListenServer();
  const std::pair<const char *, const char *> cases[] = {
      {R"({"comm_resource_config.protocol_desc":["roce:device","hccs:device"]})", kProtocolRoce},
      {R"({"comm_resource_config.protocol_desc":["hccs:device","roce:device"]})", kProtocolHccs}};
  for (const auto &entry : cases) {
    SCOPED_TRACE(entry.second);
    HixlOptions options;
    ASSERT_EQ(HixlOptions::Parse({{OPTION_GLOBAL_RESOURCE_CONFIG, entry.first}}, options), SUCCESS);
    ClientConfig config{};
    config.global_config = options.GlobalResourceCfg().value();
    HixlClient client("127.0.0.1", kServerPort, config);
    ASSERT_EQ(client.Initialize({local_hccs, local_roce}, kDefaultTimeoutMs, true), SUCCESS);
    ASSERT_EQ(client.link_pairs_.size(), 1U);
    EXPECT_EQ(client.link_pairs_[0].local.protocol, entry.second);
    EXPECT_EQ(client.Finalize(), SUCCESS);
  }
}

TEST_F(HixlClientUTest, InitializeSetsTcpUserTimeoutOnControlSocket) {
  StartServer(MockHixlServerMode::k4UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeRoceDiffNetLocalEp());

  Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);

  ASSERT_EQ(st, SUCCESS);
  uint32_t user_timeout = 0;
  socklen_t opt_len = sizeof(user_timeout);
  ASSERT_EQ(getsockopt(client_->connection_->Fd(), IPPROTO_TCP, TCP_USER_TIMEOUT, &user_timeout, &opt_len), 0);
  EXPECT_EQ(user_timeout, 120000U);
  EXPECT_EQ(client_->Finalize(), SUCCESS);
}

// Initialize 失败（对端无监听）时 connection_ 必须被置为 nullptr，Finalize 不得误关复用该 fd 号的无关资源
TEST_F(HixlClientUTest, InitializeConnectFailClearsCtrlSocket) {
  std::vector<EndpointConfig> local_endpoint_list(1);
  const Status ret = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
  EXPECT_NE(ret, SUCCESS);
  EXPECT_EQ(client_->connection_, nullptr);

  const int reused_fd = ::socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(reused_fd, 0);
  EXPECT_EQ(client_->Finalize(), SUCCESS);
  EXPECT_NE(::fcntl(reused_fd, F_GETFD), -1);
  EXPECT_EQ(::close(reused_fd), 0);
}

// CtrlMsgPlugin::Connect 失败时输出 fd 必须被清理为 -1
TEST_F(HixlClientUTest, CtrlMsgPluginConnectClearsFdOnFailure) {
  int32_t client_fd = -1;
  const Status ret = test::Connect("127.0.0.1", kServerPort, client_fd, kDefaultTimeoutMs);
  EXPECT_NE(ret, SUCCESS);
  EXPECT_EQ(client_fd, -1);
}

// Initialize 接口测试：正常场景 创建 ub 链路2条
TEST_F(HixlClientUTest, Initialize2UBTest) {
  // 启动模拟服务端
  StartServer(MockHixlServerMode::k4UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeRoceHostLocalEp());
  local_endpoint_list.push_back(MakeUbHostLocalEp1());
  local_endpoint_list.push_back(MakeUbHostLocalEp2());
  Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
}

// Initialize 接口测试：正常场景 创建 ub 链路1条
TEST_F(HixlClientUTest, Initialize1UBTest) {
  // 启动模拟服务端
  StartServer(MockHixlServerMode::k2UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeRoceHostLocalEp());
  local_endpoint_list.push_back(MakeUbHostLocalEp1());
  local_endpoint_list.push_back(MakeUbDeviceLocalEp3());
  Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
}

// Initialize 接口测试：正常场景 环境变量设为1，不影响endpoint匹配策略
TEST_F(HixlClientUTest, InitializeEnvTest) {
  StartServer(MockHixlServerMode::k2UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeRoceHostLocalEp());
  local_endpoint_list.push_back(MakeUbHostLocalEp1());
  local_endpoint_list.push_back(MakeUbHostLocalEp2());
  {
    EnvGuard env_guard("HCCL_INTRA_ROCE_ENABLE", "1");
    Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
    EXPECT_EQ(st, SUCCESS);
    st = client_->Finalize();
    EXPECT_EQ(st, SUCCESS);
    server_->DestroyServerAndUnreg();
  }
}

// Initialize 接口测试：正常场景 两端不在同一节点，创建ROCE链路
TEST_F(HixlClientUTest, InitializeDiffNetTest) {
  StartServer(MockHixlServerMode::k2UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeRoceDiffNetLocalEp());
  local_endpoint_list.push_back(MakeUbDiffNetLocalEp1());
  local_endpoint_list.push_back(MakeUbDiffNetLocalEp2());
  Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
  st = client_->Finalize();
  EXPECT_EQ(st, SUCCESS);
  server_->DestroyServerAndUnreg();
}

// Initialize 接口测试：异常场景 没有roce但必需roce(两端不在同一节点)
TEST_F(HixlClientUTest, InitializeNoRoceTest) {
  StartServer(MockHixlServerMode::k2UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeUbDiffNetLocalEp1());
  local_endpoint_list.push_back(MakeUbDiffNetLocalEp2());
  Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
  EXPECT_EQ(st, PARAM_INVALID);  // 重构后 transport 创建失败返回 PARAM_INVALID
  st = client_->Finalize();
  EXPECT_EQ(st, SUCCESS);
  server_->DestroyServerAndUnreg();
}

// Initialize 接口测试：异常场景 没有可配对的 endpoint
TEST_F(HixlClientUTest, InitializeNoPairTest) {
  StartServer(MockHixlServerMode::k2UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeDirectEp(kProtocolRoce, "superpod1-1"));
  local_endpoint_list.push_back(MakeUbDeviceLocalEp3());
  local_endpoint_list.push_back(MakeUbDeviceLocalEp4());
  Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
  EXPECT_EQ(st, PARAM_INVALID);  // 重构后 transport 创建失败返回 PARAM_INVALID
  st = client_->Finalize();
  EXPECT_EQ(st, SUCCESS);
  server_->DestroyServerAndUnreg();
}

// Initialize 接口测试：异常场景 错误的magic响应
TEST_F(HixlClientUTest, InitializeBadMagicTest) {
  InitializeBadJson(MockHixlServerMode::kGetEndpointInfoResp_BadMagic);
}

// Initialize 接口测试：异常场景 错误的msg_type响应
TEST_F(HixlClientUTest, InitializeBadMsgTypeTest) {
  InitializeBadJson(MockHixlServerMode::kGetEndpointInfoResp_BadMsgType);
}

// Initialize 接口测试：异常场景 错误的body_size响应
TEST_F(HixlClientUTest, InitializeBadBodySizeTest) {
  InitializeBadJson(MockHixlServerMode::kGetEndpointInfoResp_BadBodySizeTooSmall);
}

// Initialize 接口测试：异常场景 错误的json响应
TEST_F(HixlClientUTest, InitializeBadJsonTest) {
  InitializeBadJson(MockHixlServerMode::kGetEndpointInfoResp_BadJson);
}

// Initialize 接口测试：异常场景 json 不是数组
TEST_F(HixlClientUTest, InitializeJsonIsNotArrayTest) {
  InitializeBadJson(MockHixlServerMode::kGetEndpointInfoResp_JsonIsNotArray);
}

// Initialize 接口测试：异常场景 json 缺少字段
TEST_F(HixlClientUTest, InitializeJsonMissingFieldTest) {
  InitializeBadJson(MockHixlServerMode::kGetEndpointInfoResp_MissingField);
}

// Connect 接口测试：异常场景 - 未初始化
TEST_F(HixlClientUTest, ConnectNotInitializedTest) {
  StartServer(MockHixlServerMode::k4UbNormal);
  // 未初始化客户端
  Status st = client_->Connect(kDefaultTimeoutMs);
  EXPECT_EQ(st, FAILED);
  st = client_->Finalize();
  EXPECT_EQ(st, SUCCESS);
  server_->DestroyServerAndUnreg();
}

// TransferSync 接口测试：正常场景 - roce
TEST_F(HixlClientUTest, TransferSyncSuccessTest) {
  SetupTransferTest();
  auto op_descs = CreateTransferOps();
  Status st = client_->TransferSync(op_descs, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
  std::cout << kRemoteMems[0] << std::endl;

  st = client_->TransferSync(op_descs, READ, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
  std::cout << kLocalMems[0] << std::endl;
}

// TransferSync 接口测试：正常场景 - UB协议传输 (D2D, D2H, H2D, H2H)
TEST_F(HixlClientUTest, TransferSyncSuccessWithUbTest) {
  SetupTransferTest(true);  // use_4ub = true, 启用 UB 协议传输
  auto op_descs = CreateTransferOps(4, &kLocalMems[0], &kRemoteMems[0]);

  // WRITE 操作：测试 UB 协议的 D2D, D2H, H2D, H2H 传输
  Status st = client_->TransferSync(op_descs, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);

  // READ 操作：测试 UB 协议的反向传输
  st = client_->TransferSync(op_descs, READ, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);
}

// TransferAsync 接口测试：正常场景 - UB协议异步传输
TEST_F(HixlClientUTest, TransferAsyncSuccessWithUbTest) {
  SetupTransferTest(true);
  auto op_descs = CreateTransferOps(4, &kLocalMems[0], &kRemoteMems[0]);
  CreateAsyncTransfer(op_descs, WRITE);
  CreateAsyncTransfer(op_descs, READ);
}

// TransferSync 接口测试：异常场景 - 未建链
TEST_F(HixlClientUTest, TransferSyncNoConnectTest) {
  StartServer(MockHixlServerMode::k4UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeRoceDiffNetLocalEp());
  Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);

  st = client_->RegisterMem(MakeMemInfoList());
  EXPECT_EQ(st, SUCCESS);

  auto op_descs = CreateTransferOps();
  st = client_->TransferSync(op_descs, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, NOT_CONNECTED);
}

// TransferSync 接口测试：异常场景 - 未RegisterMem
TEST_F(HixlClientUTest, TransferSyncNoRegisterMemTest) {
  StartServer(MockHixlServerMode::k4UbNormal);
  std::vector<EndpointConfig> local_endpoint_list;
  local_endpoint_list.push_back(MakeRoceDiffNetLocalEp());
  Status st = client_->Initialize(local_endpoint_list, kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);

  st = client_->Connect(kDefaultTimeoutMs);
  EXPECT_EQ(st, SUCCESS);

  auto op_descs = CreateTransferOps();
  st = client_->TransferSync(op_descs, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, PARAM_INVALID);
}

// TransferSync 接口测试：异常场景 - 空的op_descs列表
TEST_F(HixlClientUTest, TransferSyncEmptyOpDescsTest) {
  SetupTransferTest();
  std::vector<TransferOpDesc> op_descs;
  Status st = client_->TransferSync(op_descs, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, PARAM_INVALID);
}

// TransferSync 接口测试：异常场景 - 内存未注册
TEST_F(HixlClientUTest, TransferSyncMemMismatchTest) {
  SetupTransferTest();
  std::vector<TransferOpDesc> op_descs1;
  uint32_t tmp = 10;
  auto op_desc = CreateTransferOp(0, &tmp, &kRemoteMems[0]);
  op_descs1.push_back(op_desc);

  Status st = client_->TransferSync(op_descs1, WRITE, kDefaultTimeoutMs);
  EXPECT_EQ(st, PARAM_INVALID);

  std::vector<TransferOpDesc> op_descs2;
  op_desc = CreateTransferOp(0, &kLocalMems[0], &tmp);
  op_descs2.push_back(op_desc);

  st = client_->TransferSync(op_descs2, READ, kDefaultTimeoutMs);
  EXPECT_EQ(st, PARAM_INVALID);
}

// TransferSync 接口测试：异常场景 - 传输超时
TEST_F(HixlClientUTest, TransferSyncTimeoutTest) {
  SetupTransferTest();

  auto op_descs = CreateTransferOps();
  // 0ms 预算：BatchTransferSync 在发起传输前即判定超时，避免桩快速完成导致无法覆盖 TIMEOUT 路径
  Status st = client_->TransferSync(op_descs, WRITE, 0U);
  EXPECT_EQ(st, TIMEOUT);
}

// GetTransferStatus 接口测试：正常场景 - WAITING 和 COMPLETED
TEST_F(HixlClientUTest, GetTransferStatusSuccessTest) {
  SetupTransferTest();
  auto op_descs = CreateTransferOps();
  auto req = CreateAsyncTransfer(op_descs, WRITE);
  TransferStatus status = TransferStatus::TIMEOUT;
  Status st = client_->GetTransferStatus(req, status);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  std::cout << "TransferStatus: " << static_cast<int>(status) << std::endl;
}

// GetTransferStatus 接口测试：异常场景 - 未传输
TEST_F(HixlClientUTest, GetTransferStatusNoTransferTest) {
  SetupTransferTest();
  TransferReq req = nullptr;
  TransferStatus status;
  Status st = client_->GetTransferStatus(req, status);
  EXPECT_EQ(st, PARAM_INVALID);
  EXPECT_EQ(status, TransferStatus::FAILED);
}

// GetTransferStatus 接口测试：异常场景 - req不对
TEST_F(HixlClientUTest, GetTransferStatusReqInvalidTest) {
  SetupTransferTest();
  auto op_descs = CreateTransferOps();
  auto req = CreateAsyncTransfer(op_descs, WRITE);
  TransferStatus status = TransferStatus::TIMEOUT;
  Status st = client_->GetTransferStatus(static_cast<void *>(static_cast<char *>(req) + 1), status);
  EXPECT_EQ(st, PARAM_INVALID);
  std::cout << "TransferStatus: " << static_cast<int>(status) << std::endl;
}

// Segment::AddRange 函数测试：正常场景 - 添加单个内存范围
TEST_F(HixlClientUTest, SegmentAddRangeSuccessTest) {
  Segment segment(MemType::MEM_DEVICE);

  // 测试添加单个内存范围
  Status st = segment.AddRange(0x1000, 0x100);
  EXPECT_EQ(st, SUCCESS);

  // 验证范围是否被正确添加
  EXPECT_TRUE(segment.Contains(0x1000, 0x1100));
}

// Segment::AddRange 函数测试：异常场景 - 地址溢出
TEST_F(HixlClientUTest, SegmentAddRangeOverflowTest) {
  Segment segment(MemType::MEM_DEVICE);

  // 测试添加导致地址溢出的内存范围
  uint64_t start = UINT64_MAX - 0x100;
  uint64_t len = 0x200;
  Status st = segment.AddRange(start, len);
  EXPECT_EQ(st, PARAM_INVALID);
}

TEST_F(HixlClientUTest, DeserializePreservesDeviceInfoAfterSerializeRoundTrip) {
  std::vector<EndpointConfig> input_list = {endpoint_test::BuildSampleDeviceRoceEndpoint()};

  std::string msg_str;
  EXPECT_EQ(EndpointGenerator::SerializeEndpointConfigList(input_list, msg_str), SUCCESS);

  std::vector<EndpointConfig> output_list;
  EXPECT_EQ(EndpointGenerator::DeserializeEndpointConfigList(msg_str, output_list), SUCCESS);
  ASSERT_EQ(output_list.size(), 1U);

  const auto &out = output_list[0];
  EXPECT_EQ(out.protocol, kProtocolRoce);
  EXPECT_EQ(out.comm_id, "127.0.0.1");
  EXPECT_EQ(out.placement, kPlacementDevice);
  EXPECT_EQ(out.plane, "plane-a");
  EXPECT_EQ(out.dst_eid, "00010002000300040005000600070008");
  EXPECT_EQ(out.net_instance_id, "superpod_1");
  EXPECT_EQ(out.device_info.phy_device_id, 3);
  EXPECT_EQ(out.device_info.super_device_id, 7);
  EXPECT_EQ(out.device_info.super_pod_id, 9);
}

TEST_F(HixlClientUTest, DeserializeOldFormatWithoutDeviceInfoSuccess) {
  const std::string json_str = endpoint_test::BuildLegacyEndpointListJson();

  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(EndpointGenerator::DeserializeEndpointConfigList(json_str, endpoint_list), SUCCESS);
  ASSERT_EQ(endpoint_list.size(), 1U);

  const auto &ep = endpoint_list[0];
  EXPECT_EQ(ep.protocol, kProtocolRoce);
  EXPECT_EQ(ep.comm_id, "127.0.0.1");
  EXPECT_EQ(ep.placement, kPlacementDevice);
  EXPECT_EQ(ep.plane, "plane-a");
  EXPECT_EQ(ep.dst_eid, "00010002000300040005000600070008");
  EXPECT_EQ(ep.net_instance_id, "superpod_legacy");
  EXPECT_EQ(ep.device_info.phy_device_id, -1);
  EXPECT_EQ(ep.device_info.super_device_id, -1);
  EXPECT_EQ(ep.device_info.super_pod_id, -1);
}

TEST_F(HixlClientUTest, UbClientTransportCreateReleasesHandlesWhenLaterPairFails) {
  TransportSessionArgs args{};
  args.server_ip = "127.0.0.1";
  args.server_port = kServerPort;
  args.rdma_tc = kDefaultRdmaTc;
  args.rdma_sl = kDefaultRdmaSl;
  TransportRouteSpec spec{};
  spec.transport_kind = TransportKind::UB;
  spec.pairs = {
      {MakeRoceHostLocalEp(), MakeRoceHostRemoteEp(), CommType::COMM_TYPE_ROCE},
      {EndpointConfig{}, EndpointConfig{}, CommType::COMM_TYPE_UB_D2D},
  };

  std::unique_ptr<UbClientTransport> transport;
  g_client_destroy_count = 0U;
  const Status ret = UbClientTransport::Create(args, spec, transport);
  const uint32_t destroy_count = g_client_destroy_count;
  g_client_destroy_count = 0U;

  EXPECT_EQ(ret, PARAM_INVALID);
  EXPECT_NE(transport, nullptr);
  EXPECT_EQ(destroy_count, 1U);
}

}  // namespace hixl
