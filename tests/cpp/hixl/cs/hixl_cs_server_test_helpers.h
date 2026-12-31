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
 * @file hixl_cs_server_test_helpers.h
 * @brief HixlCS 服务端各测试文件共用的桩、常量、测试通道与夹具
 */

#ifndef CANN_HIXL_TESTS_CS_HIXL_CS_SERVER_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_CS_HIXL_CS_SERVER_TEST_HELPERS_H_

#include <vector>
#include <thread>
#include <chrono>
#include <cstdint>
#include <memory>
#include <future>
#include <cstddef>
#include <gtest/gtest.h>

#include "depends/ctrl_msg_test_helper.h"

#include "cs/hixl_cs.h"
#include "cs/hixl_cs_inner.h"
#include "hixl/hixl_types.h"
#include "common/ctrl_msg.h"
#include "common/ctrl_msg_plugin.h"
#include "common/hixl_inner_types.h"
#include "engine/endpoint_test_utils.h"
#include "slog_stub.h"
#include "hccl_stub.h"
#include "hccl/hccl_types.h"
#include "cs/resource/transfer_pool.h"
#include "nlohmann/json.hpp"
#define private public
#include "cs/hixl_cs_server.h"
#undef private

namespace hixl {

namespace hixl_cs_server_test {

inline constexpr uint32_t kPort = 26360;
inline constexpr uint32_t kEpAddrId0 = 1U;
inline constexpr uint32_t kEpAddrId1 = 2U;
inline constexpr uint32_t kEpAddrId2 = 3U;
inline constexpr uint32_t kMemNum = 100U;
inline constexpr uint32_t kBackLog = 1024U;
inline constexpr uint32_t kConfiguredListenPort = 65535U;
inline constexpr uint32_t kRecvTimeoutMs = 1000U;
inline constexpr uint32_t kTimeSleepMs = 10U;
inline constexpr uint32_t kCaptureLogTimeoutMs = 1000U;
inline constexpr uint32_t kLockWaitTimeoutMs = 1000U;
inline constexpr uint64_t kRuntimeNotifyAddr = 0x88888888ULL;
inline constexpr int32_t kNum1 = 1;
inline constexpr int32_t kNum2 = 2;
inline constexpr uint64_t kInvalidChannelIndex = UINT64_MAX;
inline std::vector<int32_t> kHostMems(kMemNum, kNum1);
inline std::vector<int32_t> kDeviceMems(kMemNum, kNum2);

inline constexpr int32_t kCtrlMsgType = 1024;

class ContextCheckingChannel : public Channel {
 public:
  explicit ContextCheckingChannel(aclrtContext context) : context_(context) {
    channel_handle_ = 1UL;
  }
  std::promise<void> destroyed;

  Status Initialize(const ChannelContext &) override {
    return SUCCESS;
  }

  Status Destroy() override {
    aclrtContext current = nullptr;
    EXPECT_EQ(aclrtGetCurrentContext(&current), ACL_SUCCESS);
    EXPECT_EQ(current, context_);
    destroyed.set_value();
    return current == context_ ? SUCCESS : FAILED;
  }

  Status QueryCompleteStatus(void *, HixlCompleteStatus *) override {
    return SUCCESS;
  }

  Status RegMem(const char *, const CommMem *, MemHandle *) override {
    return SUCCESS;
  }

  Status UnregMem(MemHandle) override {
    return SUCCESS;
  }

  Status SetRemoteMemInfo(const CommMem &) override {
    return SUCCESS;
  }

 protected:
  Status DoConnect(const ChannelDesc &, uint32_t) override {
    return SUCCESS;
  }
  Status DoDisconnect() override {
    return SUCCESS;
  }
  Status DoBatchTransferSync(bool, const HixlOneSideOpDesc *, uint32_t, uint32_t) override {
    return SUCCESS;
  }

  Status DoBatchTransferAsync(bool, const HixlOneSideOpDesc *, uint32_t, void **) override {
    return SUCCESS;
  }

 private:
  aclrtContext context_;
};

class HixlCSTest : public hixl::test::PlainTlsTest {
 protected:
  CtrlMsgPluginPtr stub_connection_ = test::Connection(-1);

 protected:
  // 在测试类中设置一些准备工作，如果需要的话
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(hixl::test::PlainTlsTest::SetUp());
    ResetHcommVersionStub();
    ResetChannelDescRecord();
    EndpointDesc ep0{};
    ep0.loc.locType = ENDPOINT_LOC_TYPE_HOST;
    ep0.protocol = COMM_PROTOCOL_UBC_CTP;
    ep0.commAddr.type = COMM_ADDR_TYPE_ID;
    ep0.commAddr.id = kEpAddrId0;
    EndpointDesc ep1{};
    ep1.loc.locType = ENDPOINT_LOC_TYPE_HOST;
    ep1.protocol = COMM_PROTOCOL_UBC_CTP;
    ep1.commAddr.type = COMM_ADDR_TYPE_ID;
    ep1.commAddr.id = kEpAddrId1;
    EndpointDesc ep_dev{};
    ep_dev.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
    ep_dev.protocol = COMM_PROTOCOL_UBC_TP;
    ep_dev.commAddr.type = COMM_ADDR_TYPE_ID;
    ep_dev.commAddr.id = kEpAddrId2;

    default_eps.emplace_back(ep0);
    default_eps.emplace_back(ep1);
    default_eps.emplace_back(ep_dev);
  }
  // 在测试类中进行清理工作，如果需要的话
  void TearDown() override {
    ResetMemRegRecord();
    ResetHcommVersionStub();
  }

 private:
  std::vector<EndpointDesc> default_eps;

  void SendMatchEndpointReq(int32_t client_fd) {
    CtrlMsgHeader header{};
    header.magic = kMagicNumber;
    header.body_size = static_cast<uint64_t>(sizeof(CtrlMsgType) + sizeof(MatchEndpointReq));
    CtrlMsgType msg_type = CtrlMsgType::kMatchEndpointReq;
    MatchEndpointReq body{};
    body.dst = default_eps[1];
    auto ret = test::Connection(client_fd)->Send(&header, static_cast<uint64_t>(sizeof(header)));
    EXPECT_EQ(ret, SUCCESS);
    ret = test::Connection(client_fd)->Send(&msg_type, static_cast<uint64_t>(sizeof(msg_type)));
    EXPECT_EQ(ret, SUCCESS);
    ret = test::Connection(client_fd)->Send(&body, static_cast<uint64_t>(sizeof(body)));
    EXPECT_EQ(ret, SUCCESS);
  }

  void RecvMatchEndpointResp(int32_t client_fd, MatchEndpointResp &resp_body) {
    CtrlMsgHeader recv_header{};
    const uint64_t expect_body_size = static_cast<uint64_t>(sizeof(CtrlMsgType) + sizeof(MatchEndpointResp));
    recv_header.body_size = expect_body_size;
    auto ret =
        test::Connection(client_fd)->Recv(&recv_header, static_cast<uint64_t>(sizeof(recv_header)), kRecvTimeoutMs);
    EXPECT_EQ(ret, SUCCESS);
    EXPECT_EQ(recv_header.magic, kMagicNumber);
    EXPECT_EQ(recv_header.body_size, expect_body_size);
    CtrlMsgType resp_type{};
    ret = test::Connection(client_fd)->Recv(&resp_type, static_cast<uint64_t>(sizeof(resp_type)), kRecvTimeoutMs);
    EXPECT_EQ(ret, SUCCESS);
    EXPECT_EQ(resp_type, CtrlMsgType::kMatchEndpointResp);
    ret = test::Connection(client_fd)->Recv(&resp_body, static_cast<uint64_t>(sizeof(resp_body)), kRecvTimeoutMs);
    EXPECT_EQ(ret, SUCCESS);
  }

  void GetMatchEndpointResp(int32_t client_fd, MatchEndpointResp &resp_body) {
    RecvMatchEndpointResp(client_fd, resp_body);
    EXPECT_EQ(resp_body.result, SUCCESS);
    EXPECT_NE(resp_body.channel_index, kInvalidChannelIndex);
  }

  // A server on the fixture endpoints that does not listen; the export tests need no port.
  void CreateExportServer(HixlServerHandle &server_handle) {
    HixlServerConfig config{};
    HixlServerDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = 0U;
    desc.endpoint_list = &default_eps[0];
    desc.endpoint_list_num = default_eps.size();
    ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  }

  void SetupServerAndSendMatchReq(HixlServerHandle &server_handle, int32_t &client_fd) {
    HixlServerConfig config{};
    HixlServerDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = kPort;
    desc.endpoint_list = &default_eps[0];
    desc.endpoint_list_num = default_eps.size();
    auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
    EXPECT_EQ(ret, SUCCESS);
    ret = HixlCSServerListen(server_handle, kBackLog);
    EXPECT_EQ(ret, SUCCESS);
    ret = test::Connect("127.0.0.1", kPort, client_fd, 1);
    EXPECT_EQ(ret, SUCCESS);
    SendMatchEndpointReq(client_fd);
  }

  void SendCreateChannelReq(int32_t client_fd, uint64_t dst_ep_handle, uint64_t channel_index, uint8_t qos = 0U) {
    CtrlMsgHeader header{};
    header.magic = kMagicNumber;
    header.body_size = static_cast<uint64_t>(sizeof(CtrlMsgType) + sizeof(CreateChannelReq));
    CtrlMsgType msg_type = CtrlMsgType::kCreateChannelReq;
    CreateChannelReq body{};
    body.src = default_eps[0];
    body.dst_ep_handle = dst_ep_handle;
    body.channel_index = channel_index;
    body.qos = qos;
    auto ret = test::Connection(client_fd)->Send(&header, static_cast<uint64_t>(sizeof(header)));
    EXPECT_EQ(ret, SUCCESS);
    ret = test::Connection(client_fd)->Send(&msg_type, static_cast<uint64_t>(sizeof(msg_type)));
    EXPECT_EQ(ret, SUCCESS);
    ret = test::Connection(client_fd)->Send(&body, static_cast<uint64_t>(sizeof(body)));
    EXPECT_EQ(ret, SUCCESS);
  }

  static void RecvCreateChannelMsgByType(int32_t client_fd, CtrlMsgType expected_type, CreateChannelResp &resp_body) {
    CtrlMsgHeader recv_header{};
    constexpr uint64_t kExpectBodySize = static_cast<uint64_t>(sizeof(CtrlMsgType) + sizeof(CreateChannelResp));
    auto ret =
        test::Connection(client_fd)->Recv(&recv_header, static_cast<uint64_t>(sizeof(recv_header)), kRecvTimeoutMs);
    EXPECT_EQ(ret, SUCCESS);
    EXPECT_EQ(recv_header.magic, kMagicNumber);
    EXPECT_EQ(recv_header.body_size, kExpectBodySize);
    CtrlMsgType resp_type{};
    ret = test::Connection(client_fd)->Recv(&resp_type, static_cast<uint64_t>(sizeof(resp_type)), kRecvTimeoutMs);
    EXPECT_EQ(ret, SUCCESS);
    EXPECT_EQ(resp_type, expected_type);
    ret = test::Connection(client_fd)->Recv(&resp_body, static_cast<uint64_t>(sizeof(resp_body)), kRecvTimeoutMs);
    EXPECT_EQ(ret, SUCCESS);
  }

  static void RecvCreateChannelRespRaw(int32_t client_fd, CreateChannelResp &resp_body) {
    RecvCreateChannelMsgByType(client_fd, CtrlMsgType::kCreateChannelResp, resp_body);
  }

  static void GetCreateChannelResp(int32_t client_fd, CreateChannelResp &resp_body) {
    CreateChannelResp permit_body{};
    RecvCreateChannelMsgByType(client_fd, CtrlMsgType::kCreateChannelPermitResp, permit_body);
    EXPECT_EQ(permit_body.result, SUCCESS);
    RecvCreateChannelRespRaw(client_fd, resp_body);
    EXPECT_EQ(resp_body.result, SUCCESS);
  }

  void RecvGetRemoteMemRespDrain(int32_t client_fd) {
    CtrlMsgHeader recv_header{};
    auto ret =
        test::Connection(client_fd)->Recv(&recv_header, static_cast<uint64_t>(sizeof(recv_header)), kRecvTimeoutMs);
    EXPECT_EQ(ret, SUCCESS);
    EXPECT_EQ(recv_header.magic, kMagicNumber);
    EXPECT_GT(recv_header.body_size, static_cast<uint64_t>(sizeof(CtrlMsgType)));
    std::vector<uint8_t> body(static_cast<size_t>(recv_header.body_size));
    ret = test::Connection(client_fd)->Recv(body.data(), static_cast<uint64_t>(body.size()), kRecvTimeoutMs);
    EXPECT_EQ(ret, SUCCESS);
  }

  void SendGetRemoteMemReq(int32_t client_fd, uint64_t dst_ep_handle) {
    CtrlMsgHeader header{};
    header.magic = kMagicNumber;
    header.body_size = static_cast<uint64_t>(sizeof(CtrlMsgType) + sizeof(GetRemoteMemReq));
    CtrlMsgType msg_type = CtrlMsgType::kGetRemoteMemReq;
    GetRemoteMemReq body{};
    body.dst_ep_handle = dst_ep_handle;
    auto ret = test::Connection(client_fd)->Send(&header, static_cast<uint64_t>(sizeof(header)));
    EXPECT_EQ(ret, SUCCESS);
    ret = test::Connection(client_fd)->Send(&msg_type, static_cast<uint64_t>(sizeof(msg_type)));
    EXPECT_EQ(ret, SUCCESS);
    ret = test::Connection(client_fd)->Send(&body, static_cast<uint64_t>(sizeof(body)));
    EXPECT_EQ(ret, SUCCESS);
  }

  void CheckCleanupClientContext(aclrtContext previous, bool device_endpoint) {
    HixlServerConfig config{};
    HixlServerDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.endpoint_list = &default_eps[device_endpoint ? 2U : 0U];
    desc.endpoint_list_num = 1U;
    HixlServerHandle handle = nullptr;
    ASSERT_EQ(HixlCSServerCreate(&desc, &config, &handle), SUCCESS);
    auto *server = static_cast<HixlCSServer *>(handle);
    auto endpoint_handle = server->endpoint_store_.GetAllEndpointHandles().front();
    auto endpoint = server->endpoint_store_.GetEndpoint(endpoint_handle);
    aclrtContext expected = device_endpoint ? TransferPool::GetInstance(server->device_id_)->GetContext() : previous;
    if (!device_endpoint) {
      ASSERT_EQ(aclrtGetCurrentContext(&expected), ACL_SUCCESS);
    }
    auto channel = std::make_shared<ContextCheckingChannel>(expected);
    auto destroyed = channel->destroyed.get_future();
    endpoint->channels_[channel->GetHandle()] = channel;
    auto connection = test::Connection(-1);
    server->channels_[connection] = {endpoint_handle, channel->GetHandle()};
    server->clients_[connection->Fd()] = std::make_shared<MsgReceiver>(connection);

    std::thread worker([&]() {
      llm::AclRuntimeStub runtime;
      (void)runtime.aclrtSetCurrentContext(previous);
      llm::AclRuntimeStub::Install(&runtime);
      server->CleanupClient(connection);
      aclrtContext current = nullptr;
      EXPECT_EQ(aclrtGetCurrentContext(&current), ACL_SUCCESS);
      EXPECT_EQ(current, previous);
      llm::AclRuntimeStub::UnInstall(&runtime);
    });
    worker.join();
    EXPECT_EQ(destroyed.wait_for(std::chrono::milliseconds(kRecvTimeoutMs)), std::future_status::ready);
    server->msg_handler_.Finalize();

    EXPECT_TRUE(server->clients_.empty());
    EXPECT_TRUE(server->channels_.empty());
    EXPECT_TRUE(endpoint->channels_.empty());
    EXPECT_EQ(HixlCSServerDestroy(handle), SUCCESS);
  }
};

}  // namespace hixl_cs_server_test

}  // namespace hixl

#endif
