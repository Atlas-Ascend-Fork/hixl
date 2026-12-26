/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <cstdint>
#include <memory>
#include <limits>
#include <string>

#include "securec.h"
#include "hccl_stub.h"
#include "common/scope_guard.h"

#include "gtest/gtest.h"
#include "cs/channel/channel_factory.h"
#include "cs/global_config.h"
#include "cs/resource/hixl_mem_store.h"
#include "cs/endpoint/endpoint.h"
#include "cs/channel/hcomm_device_channel.h"
#include "cs/channel/hcomm_host_channel.h"
#include "cs/host_roce/host_roce_channel.h"
#include "cs/ubmem/ubmem_channel.h"

namespace hixl {
namespace {

EndpointDesc MakeEndpoint(EndpointLocType loc, CommProtocol protocol) {
  EndpointDesc ep{};
  ep.loc.locType = loc;
  ep.protocol = protocol;
  ep.commAddr.type = COMM_ADDR_TYPE_ID;
  ep.commAddr.id = 1U;
  return ep;
}

bool IsUbMemChannel(const ChannelPtr &channel) {
  return std::dynamic_pointer_cast<UbMemChannel>(channel) != nullptr;
}

bool IsHostChannel(const ChannelPtr &channel) {
  return std::dynamic_pointer_cast<HcommHostChannel>(channel) != nullptr;
}

bool IsHccsDeviceChannel(const ChannelPtr &channel) {
  return std::dynamic_pointer_cast<HccsDeviceChannel>(channel) != nullptr;
}

bool IsPcieDeviceChannel(const ChannelPtr &channel) {
  return std::dynamic_pointer_cast<PcieDeviceChannel>(channel) != nullptr;
}

class TestPcieDeviceChannel : public PcieDeviceChannel {
 public:
  explicit TestPcieDeviceChannel(Endpoint &local_endpoint) : PcieDeviceChannel(local_endpoint) {}
  Status CheckTransferSupportedForTest(bool is_get) const {
    return CheckTransferSupported(is_get);
  }
};

// Counts transport entries. A rejected PCIe write must not call the transport or latch the channel.
class PcieTransferProbe : public PcieDeviceChannel {
 public:
  explicit PcieTransferProbe(Endpoint &local_endpoint) : PcieDeviceChannel(local_endpoint) {}
  Status Initialize(const ChannelContext &ctx) override {
    return InitContext(ctx);
  }
  Status Destroy() override {
    initialized_ = false;
    return SUCCESS;
  }
  int32_t transport_calls() const {
    return transport_calls_;
  }
  bool last_is_get() const {
    return last_is_get_;
  }

 protected:
  Status DoBatchTransferSync(bool is_get, const HixlOneSideOpDesc *, uint32_t, uint32_t) override {
    ++transport_calls_;
    last_is_get_ = is_get;
    return SUCCESS;
  }

 private:
  int32_t transport_calls_{0};
  bool last_is_get_{false};
};

HixlOneSideOpDesc MakeOneSideDesc(void *local_buf, void *remote_buf, uint64_t len) {
  HixlOneSideOpDesc desc{};
  desc.local_buf = local_buf;
  desc.remote_buf = remote_buf;
  desc.len = len;
  return desc;
}

bool IsRoceDeviceChannel(const ChannelPtr &channel) {
  return std::dynamic_pointer_cast<RoceDeviceChannel>(channel) != nullptr;
}

bool IsUbDeviceChannel(const ChannelPtr &channel) {
  return std::dynamic_pointer_cast<UbDeviceChannel>(channel) != nullptr;
}

TEST(ChannelFactoryUt, SelectsUbMemChannelForUbMemProtocol) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_UB_MEM));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsUbMemChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, HostRoceDefaultsToHcomm) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_HOST, COMM_PROTOCOL_ROCE));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsHostChannel(ChannelFactory::Create(*endpoint)));
  GlobalConfig config;
  ASSERT_EQ(GlobalConfig::Parse(R"({"roce_config.hixl_backend":false})", config), SUCCESS);
  endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_HOST, COMM_PROTOCOL_ROCE), config);
  EXPECT_TRUE(IsHostChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, SelectsNativeChannelForHostRoceEndpoint) {
  GlobalConfig config;
  ASSERT_EQ(GlobalConfig::Parse(R"({"roce_config.hixl_backend":true})", config), SUCCESS);
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_HOST, COMM_PROTOCOL_ROCE), config);
  ASSERT_NE(endpoint, nullptr);
  EXPECT_NE(std::dynamic_pointer_cast<HostRoceChannel>(ChannelFactory::Create(*endpoint)), nullptr);
}

TEST(ChannelFactoryUt, SelectsHcommChannelForOtherHostProtocols) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_HOST, COMM_PROTOCOL_UBOE));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsHostChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, SelectsUbMemChannelForHostUbMemProtocol) {
  // Protocol comes first: a host-located UB_MEM endpoint stays the logical channel, not the host channel.
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_HOST, COMM_PROTOCOL_UB_MEM));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsUbMemChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, SelectsHccsDeviceChannelForHccs) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_HCCS));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsHccsDeviceChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, SelectsRoceDeviceChannelForDeviceRoce) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_ROCE));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsRoceDeviceChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, SelectsUbDeviceChannelForUbCtp) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_UBC_CTP));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsUbDeviceChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, SelectsUbDeviceChannelForUbTp) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_UBC_TP));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsUbDeviceChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, SelectsUbDeviceChannelForUboe) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_UBOE));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsUbDeviceChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, SelectsUbDeviceChannelForUbg) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_UBG));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsUbDeviceChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, SelectsPcieDeviceChannelForPcie) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_PCIE));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_TRUE(IsPcieDeviceChannel(ChannelFactory::Create(*endpoint)));
}

TEST(ChannelFactoryUt, PcieDeviceChannelSupportsReadOnly) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_PCIE));
  ASSERT_NE(endpoint, nullptr);
  TestPcieDeviceChannel channel(*endpoint);
  EXPECT_EQ(channel.CheckTransferSupportedForTest(true), SUCCESS);
  EXPECT_EQ(channel.CheckTransferSupportedForTest(false), UNSUPPORTED);
}

// Same order as the benchmark mix step: read, then write, then read again.
// PCIe write returns UNSUPPORTED and must leave the following read on the same channel usable.
TEST(ChannelFactoryUt, PcieReadThenWriteThenReadKeepsTheChannel) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_PCIE));
  ASSERT_NE(endpoint, nullptr);
  GlobalConfig config;
  HixlMemStore store;
  uint8_t local_buf[16] = {};
  uint8_t remote_buf[16] = {};
  ASSERT_EQ(store.RecordMemory(true, remote_buf, sizeof(remote_buf)), SUCCESS);
  PcieTransferProbe channel(*endpoint);
  ChannelContext ctx{};
  ctx.local_endpoint = endpoint.get();
  ctx.device_id = 0;
  ctx.global_config = &config;
  ctx.mem_store = &store;
  ASSERT_EQ(channel.Initialize(ctx), SUCCESS);

  const HixlOneSideOpDesc desc = MakeOneSideDesc(local_buf, remote_buf, sizeof(local_buf));
  EXPECT_EQ(channel.BatchGetSync(&desc, 1U, 1000U), SUCCESS);
  EXPECT_EQ(channel.transport_calls(), 1);
  EXPECT_TRUE(channel.last_is_get());
  EXPECT_EQ(channel.BatchPutSync(&desc, 1U, 1000U), UNSUPPORTED);
  EXPECT_EQ(channel.transport_calls(), 1);
  EXPECT_EQ(channel.BatchGetSync(&desc, 1U, 1000U), SUCCESS);
  EXPECT_EQ(channel.transport_calls(), 2);
  EXPECT_TRUE(channel.last_is_get());
}

TEST(ChannelFactoryUt, RejectsUnsupportedDeviceProtocol) {
  auto endpoint = Endpoint::Create(MakeEndpoint(ENDPOINT_LOC_TYPE_DEVICE, COMM_PROTOCOL_SIO));
  ASSERT_NE(endpoint, nullptr);
  EXPECT_EQ(ChannelFactory::Create(*endpoint), nullptr);
}

}  // namespace
TEST(ChannelNameUt, HixlControlPortSeparatesRestartedChannels) {
  auto client_desc = MakeEndpoint(ENDPOINT_LOC_TYPE_HOST, COMM_PROTOCOL_ROCE);
  auto server_desc = client_desc;
  client_desc.commAddr.type = COMM_ADDR_TYPE_IP_V6;
  server_desc.commAddr.type = COMM_ADDR_TYPE_IP_V6;
  ASSERT_EQ(memset_s(&client_desc.commAddr.addr6, sizeof(client_desc.commAddr.addr6), 0xFF,
                     sizeof(client_desc.commAddr.addr6)),
            EOK);
  ASSERT_EQ(memset_s(&server_desc.commAddr.addr6, sizeof(server_desc.commAddr.addr6), 0xEE,
                     sizeof(server_desc.commAddr.addr6)),
            EOK);
  auto client = Endpoint::Create(client_desc);
  auto server = Endpoint::Create(server_desc);
  ASSERT_NE(client, nullptr);
  ASSERT_NE(server, nullptr);
  ASSERT_EQ(client->Initialize(), SUCCESS);
  HIXL_MAKE_GUARD(client_cleanup, [&] { (void)client->Finalize(); });
  ASSERT_EQ(server->Initialize(), SUCCESS);
  HIXL_MAKE_GUARD(server_cleanup, [&] { (void)server->Finalize(); });
  client->SetPort(65535U);
  server->SetPort(65535U);
  ChannelDesc desc{};
  desc.remote_endpoint = server_desc;
  desc.channel_index = 0U;
  desc.hixl_server_port = 26000U;
  ChannelHandle handle = 0U;
  ASSERT_EQ(client->CreateChannel(desc, handle, 1000U), SUCCESS);
  HcommChannelDesc recorded{};
  ASSERT_TRUE(GetLastChannelCreateDesc(&recorded));
  ASSERT_NE(recorded.channelName, nullptr);
  const std::string before = recorded.channelName;
  EXPECT_LE(before.size(), HCOMM_CHANNEL_NAME_MAX_LEN);
  desc.remote_endpoint = client_desc;
  desc.channel_type = ChannelType::kServer;
  ASSERT_EQ(server->CreateChannel(desc, handle, 1000U), SUCCESS);
  ASSERT_TRUE(GetLastChannelCreateDesc(&recorded));
  EXPECT_EQ(before, recorded.channelName);
  desc.hixl_server_port = 26001U;
  ASSERT_EQ(server->CreateChannel(desc, handle, 1000U), SUCCESS);
  ASSERT_TRUE(GetLastChannelCreateDesc(&recorded));
  EXPECT_NE(before, recorded.channelName);
  desc.hixl_server_port = 65535U;
  desc.channel_index = std::numeric_limits<uint64_t>::max() - 1U;
  ASSERT_EQ(server->CreateChannel(desc, handle, 1000U), SUCCESS);
  ASSERT_TRUE(GetLastChannelCreateDesc(&recorded));
  EXPECT_LE(std::string(recorded.channelName).size(), HCOMM_CHANNEL_NAME_MAX_LEN);
}

}  // namespace hixl
