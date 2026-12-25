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
 * @file host_roce_test_helpers.h
 * @brief HostRoce 各测试文件共用的桩、常量与夹具基类
 */

#ifndef CANN_HIXL_TESTS_CS_HOST_ROCE_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_CS_HOST_ROCE_TEST_HELPERS_H_

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <sys/socket.h>
#include <cstdint>
#include <string>
#include <memory>
#include <chrono>
#include <thread>
#include "cs/host_roce/host_roce_channel.h"
#include "cs/host_roce/host_roce_qos.h"
#include "cs/hixl_cs_server.h"
#include "cs/hixl_cs_client.h"
#include "depends/host_roce_test_helper.h"
#include "depends/ctrl_msg_test_helper.h"

namespace hixl {

namespace host_roce_test {

constexpr const char *kRoceHixlBackendJson = R"({"roce_config.hixl_backend":true})";

inline GlobalConfig NativeConfig() {
  GlobalConfig config;
  EXPECT_EQ(GlobalConfig::Parse(kRoceHixlBackendJson, config), SUCCESS);
  return config;
}

inline EndpointDesc NativeEndpoint(const char *ip = "127.0.0.1") {
  EndpointDesc ep{};
  ep.protocol = COMM_PROTOCOL_ROCE;
  ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  ep.commAddr.type = COMM_ADDR_TYPE_IP_V4;
  inet_pton(AF_INET, ip, &ep.commAddr.addr);
  return ep;
}

class HostRoceUt : public test::PlainTlsTest {
 protected:
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(test::PlainTlsTest::SetUp());
    verbs = std::make_shared<test::FakeHostRoceVerbs>();
    SetHostRoceVerbsForTest(verbs);
    transfer_config = NativeConfig();
    transfer_flag = 1ULL;
    transfer_flag_imported = false;
    ep = Endpoint::Create(NativeEndpoint(), NativeConfig());
    ASSERT_EQ(ep->Initialize(), SUCCESS);
  }
  void TearDown() override {
    SetHostRoceQosCfgPathForTest("");
    EXPECT_EQ(ep->Finalize(), SUCCESS);
    SetHostRoceVerbsForTest(nullptr);
  }
  std::shared_ptr<HostRoceChannel> NewChannel() {
    ChannelDesc desc{};
    desc.remote_endpoint = NativeEndpoint("127.0.0.2");
    ChannelHandle handle = 0;
    if (ep->CreateChannel(desc, handle, 1000) != SUCCESS) return nullptr;
    return std::dynamic_pointer_cast<HostRoceChannel>(ep->GetChannel(handle));
  }
  void Ready(const std::shared_ptr<HostRoceChannel> &channel) {
    ASSERT_NE(channel, nullptr);
    auto peer = channel->LocalPeer();
    peer.qpn += 100;
    peer.gid[15] = 2;
    ASSERT_EQ(channel->SetPeer(peer), SUCCESS);
    peer.plane = channel->LocalPeer().plane;
    ASSERT_EQ(channel->Negotiate(peer), SUCCESS);
    ASSERT_EQ(channel->ConnectPeer(), SUCCESS);
    ASSERT_EQ(channel->MarkReady(), SUCCESS);
  }
  std::shared_ptr<HostRoceChannel> NewTransferChannel() {
    auto channel = std::make_shared<HostRoceChannel>(*ep);
    const ChannelContext context{ep.get(), -1, &transfer_config, &transfer_store, true};
    if (channel->Initialize(context) != SUCCESS) return nullptr;
    ChannelDesc desc{};
    desc.remote_endpoint = NativeEndpoint("127.0.0.2");
    desc.tc = 132;
    desc.sl = 4;
    desc.retry_cnt = 7;
    desc.retry_interval = 20;
    if (channel->Connect(desc, 1000) != SUCCESS) return nullptr;
    Ready(channel);
    if (!transfer_flag_imported) {
      const auto wire = EncodeHostRoceMem(
          {reinterpret_cast<uint64_t>(&transfer_flag), sizeof(transfer_flag), 99, 100, COMM_MEM_TYPE_DEVICE});
      CommMem imported{};
      if (ep->ImportMem(wire.data(), wire.size(), imported) != SUCCESS) return nullptr;
      transfer_flag_imported = true;
    }
    CommMem flag_mem{COMM_MEM_TYPE_DEVICE, &transfer_flag, sizeof(transfer_flag)};
    if (channel->SetRemoteMemInfo(flag_mem) != SUCCESS) return nullptr;
    return channel;
  }
  void Memory(char *local, char *remote, uint64_t size, MemHandle &handle, CommMemType type = COMM_MEM_TYPE_HOST) {
    CommMem mem{};
    mem.type = type;
    mem.addr = local;
    mem.size = size;
    ASSERT_EQ(ep->RegisterMem("local", mem, handle), SUCCESS);
    ASSERT_EQ(transfer_store.RecordMemory(false, local, size, true), SUCCESS);
    const auto wire = EncodeHostRoceMem({reinterpret_cast<uint64_t>(remote), size, 19, 20, COMM_MEM_TYPE_HOST});
    CommMem imported{};
    ASSERT_EQ(ep->ImportMem(wire.data(), wire.size(), imported), SUCCESS);
    ASSERT_EQ(transfer_store.RecordMemory(true, remote, size, true), SUCCESS);
  }
  Status WaitChannelAsync(const std::shared_ptr<HostRoceChannel> &channel, void *handle, HixlCompleteStatus &status,
                          uint32_t timeout_ms = 2000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool waiting = true;
    while (waiting) {
      status = HIXL_COMPLETE_STATUS_WAITING;
      const Status ret = channel->QueryCompleteStatus(handle, &status);
      waiting = (ret == SUCCESS && status == HIXL_COMPLETE_STATUS_WAITING);
      if (!waiting) {
        return ret;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        return TIMEOUT;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    return TIMEOUT;
  }
  void ConnectPair(HixlCSServer &server, HixlCSClient &client, uint32_t port, const char *json) {
    const auto endpoint = NativeEndpoint("127.0.0.2");
    ASSERT_EQ(server.Initialize(&endpoint, 1), SUCCESS);
    ASSERT_EQ(server.Listen(8), SUCCESS);
    const auto local_endpoint = NativeEndpoint();
    HixlClientDesc desc{};
    desc.local_endpoint = &local_endpoint;
    desc.remote_endpoint = &endpoint;
    desc.server_ip = "127.0.0.1";
    desc.server_port = port;
    desc.tc = 132;
    desc.sl = 4;
    HixlClientConfig config{};
    auto parsed = json == nullptr ? nlohmann::json::object() : nlohmann::json::parse(json);
    parsed["roce_config.hixl_backend"] = true;
    const std::string client_json = parsed.dump();
    config.global_resource_config = client_json.c_str();
    ASSERT_EQ(client.Create(&desc, &config), SUCCESS);
    ASSERT_EQ(client.Connect(3000), SUCCESS);
  }
  void RegisterPairMemory(HixlCSServer &server, HixlCSClient &client, char *local, char *remote, uint64_t size,
                          CommMemType local_type = COMM_MEM_TYPE_HOST, CommMemType remote_type = COMM_MEM_TYPE_HOST) {
    CommMem memory{};
    memory.type = remote_type;
    memory.addr = remote;
    memory.size = size;
    MemHandle mem = nullptr;
    ASSERT_EQ(server.RegisterMem("data", &memory, &mem), SUCCESS);
    CommMem *mems = nullptr;
    char **tags = nullptr;
    uint32_t count = 0;
    ASSERT_EQ(client.GetRemoteMem(&mems, &tags, &count, 1000), SUCCESS);
    memory.addr = local;
    memory.type = local_type;
    ASSERT_EQ(client.RegMem("local", &memory, &mem), SUCCESS);
  }
  Status WaitAsyncStatus(HixlCSClient &client, void *handle, HixlCompleteStatus &status, uint32_t timeout_ms = 2000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool waiting = true;
    while (waiting) {
      status = HIXL_COMPLETE_STATUS_WAITING;
      const Status ret = client.QueryCompleteStatus(handle, &status);
      waiting = (ret == SUCCESS && status == HIXL_COMPLETE_STATUS_WAITING);
      if (!waiting) {
        return ret;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        return TIMEOUT;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    return TIMEOUT;
  }
  EndpointPtr ep;
  std::shared_ptr<test::FakeHostRoceVerbs> verbs;
  GlobalConfig transfer_config;
  HixlMemStore transfer_store;
  uint64_t transfer_flag{1ULL};
  bool transfer_flag_imported{false};
};

}  // namespace host_roce_test

}  // namespace hixl

#endif  // CANN_HIXL_TESTS_CS_HOST_ROCE_TEST_HELPERS_H_
