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
 * @file host_roce_qos_unittest.cc
 * @brief HostRoce QoS 与重试参数配置用例
 */

#include <gtest/gtest.h>
#include <stdlib.h>
#include <unistd.h>
#include <cstdint>
#include <string>
#include <memory>
#include <cstdlib>
#include "ascendcl_stub.h"
#include "common/scope_guard.h"
#include "cs/host_roce/host_roce_test_helpers.h"

namespace hixl {

using namespace host_roce_test;

namespace {
TEST_F(HostRoceUt, IgnoresHcclExecTimeout) {
  ScopeGuard restore([] { unsetenv("HCCL_EXEC_TIMEOUT"); });
  for (const char *value : {"-1", "invalid", "1.234", "2147483648", "0"}) {
    ASSERT_EQ(setenv("HCCL_EXEC_TIMEOUT", value, 1), 0);
    auto channel = NewChannel();
    Ready(channel);
  }
}
std::string WriteQosCfg(const std::string &body) {
  char name[] = "/tmp/hixl_host_roce_qos_XXXXXX";
  const int fd = mkstemp(name);
  EXPECT_GE(fd, 0);
  if (fd < 0) return {};
  const ssize_t wrote = write(fd, body.data(), body.size());
  EXPECT_EQ(wrote, static_cast<ssize_t>(body.size()));
  EXPECT_EQ(close(fd), 0);
  return name;
}
void ExpectSlTc(uint32_t qos, uint32_t phy_id, const std::string &path, uint8_t sl, uint8_t tc) {
  uint8_t actual_tc = 0xFF;
  uint8_t actual_sl = 0xFF;
  EXPECT_EQ(ResolveHostRoceQos(qos, phy_id, path, actual_tc, actual_sl), SUCCESS);
  EXPECT_EQ(actual_sl, sl);
  EXPECT_EQ(actual_tc, tc);
}
TEST(HostRoceQosUt, QosDscpMapsBusinessQosToSlAndTc) {
  const std::string path = WriteQosCfg(
      "# comment\n"
      "qos_dscp_0=0:33,1:65\n"
      "qos_dscp_2=1:no\n"
      "qos_dscp_3=\n"
      "qos_dscp_4=0:1,1:2,2:3,3:4,4:5,5:6,6:7,7:8,0:9\n"
      "qos_dscp_5=0:33, 1:65\n"
      "qos_dscp_6=1:40\r\n"
      "qos_dscp_7=0:33,\n"
      "qos_dscp_8=8:1\n"
      "qos_dscp_9=0:256\n"
      "qos_dscp_10=0:1,0:2,0:3,0:4,0:5,0:6,0:7,0:8,1:65\n");
  ASSERT_FALSE(path.empty());
  ScopeGuard remove([&] { unlink(path.c_str()); });
  ExpectSlTc(1, 0, path, 1, static_cast<uint8_t>(65U << 2));
  ExpectSlTc(2, 0, path, 2, 132);
  ExpectSlTc(1, 1, path, 1, 132);
  ExpectSlTc(1, 3, path, 1, 132);
  ExpectSlTc(0, 4, path, 0, 4);
  uint8_t tc = 0;
  uint8_t sl = 0;
  ExpectSlTc(1, 6, path, 1, static_cast<uint8_t>(40U << 2));
  ExpectSlTc(1, 10, path, 1, 132);
  EXPECT_EQ(ResolveHostRoceQos(1, 2, path, tc, sl), PARAM_INVALID);
  EXPECT_EQ(ResolveHostRoceQos(1, 5, path, tc, sl), PARAM_INVALID);
  EXPECT_EQ(ResolveHostRoceQos(1, 7, path, tc, sl), PARAM_INVALID);
  EXPECT_EQ(ResolveHostRoceQos(1, 8, path, tc, sl), PARAM_INVALID);
  EXPECT_EQ(ResolveHostRoceQos(1, 9, path, tc, sl), PARAM_INVALID);
  EXPECT_EQ(ResolveHostRoceQos(8, 0, path, tc, sl), PARAM_INVALID);
  EXPECT_EQ(ResolveHostRoceQos(1, 0, "/tmp/hixl_host_roce_qos_missing", tc, sl), SUCCESS);
  EXPECT_EQ(sl, 1);
  EXPECT_EQ(tc, 132);
  EXPECT_EQ(ResolveHostRoceQos(1, 0, "/tmp", tc, sl), SUCCESS);
  EXPECT_EQ(sl, 1);
  EXPECT_EQ(tc, 132);
  const std::string huge = WriteQosCfg("qos_dscp_0=" + std::string(2200, '1') + "\n");
  ASSERT_FALSE(huge.empty());
  ScopeGuard remove_huge([&] { unlink(huge.c_str()); });
  EXPECT_EQ(ResolveHostRoceQos(1, 0, huge, tc, sl), PARAM_INVALID);
}
class PhyIdFailStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtGetPhyDevIdByUserDevId(const int32_t, int32_t *const) override {
    return ACL_ERROR_RT_INTERNAL_ERROR;
  }
};
TEST(HostRoceQosUt, DeviceLookupFailureKeepsDefaultDscp) {
  uint8_t tc = 9;
  uint8_t sl = 3;
  EXPECT_EQ(ApplyHostRoceQos(kHostRoceQosNotSet, tc, sl), SUCCESS);
  EXPECT_EQ(tc, 9);
  EXPECT_EQ(sl, 3);
  llm::GetAclStubMock() = "aclrtGetDevice";
  ScopeGuard clear_mock([] { llm::GetAclStubMock().clear(); });
  EXPECT_EQ(ApplyHostRoceQos(1, tc, sl), SUCCESS);
  EXPECT_EQ(sl, 1);
  EXPECT_EQ(tc, 132);
  EXPECT_EQ(ApplyHostRoceQos(8, tc, sl), PARAM_INVALID);
  clear_mock.Dismiss();
  llm::GetAclStubMock().clear();
  auto runtime = std::make_shared<PhyIdFailStub>();
  llm::AclRuntimeStub::SetInstance(runtime);
  ScopeGuard reset([] { llm::AclRuntimeStub::Reset(); });
  EXPECT_EQ(ApplyHostRoceQos(2, tc, sl), SUCCESS);
  EXPECT_EQ(sl, 2);
  EXPECT_EQ(tc, 132);
}
TEST_F(HostRoceUt, ConfiguredQosReplacesTcSlFromLocalQosDscp) {
  const std::string path = WriteQosCfg("qos_dscp_0=1:65\n");
  ASSERT_FALSE(path.empty());
  ScopeGuard remove([&] {
    SetHostRoceQosCfgPathForTest("");
    unlink(path.c_str());
  });
  SetHostRoceQosCfgPathForTest(path);
  ChannelDesc kept{};
  kept.remote_endpoint = NativeEndpoint("127.0.0.2");
  kept.tc = 132;
  kept.sl = 4;
  ChannelHandle kept_handle = 0;
  ASSERT_EQ(ep->CreateChannel(kept, kept_handle, 1000), SUCCESS);
  ChannelDesc mapped{};
  mapped.remote_endpoint = NativeEndpoint("127.0.0.3");
  mapped.tc = 132;
  mapped.sl = 4;
  mapped.qos = 1;
  ChannelHandle mapped_handle = 0;
  ASSERT_EQ(ep->CreateChannel(mapped, mapped_handle, 1000), SUCCESS);
  ASSERT_EQ(verbs->created_configs.size(), 2);
  EXPECT_EQ(verbs->created_configs[0].tc, 132);
  EXPECT_EQ(verbs->created_configs[0].sl, 4);
  EXPECT_EQ(verbs->created_configs[1].tc, static_cast<uint8_t>(65U << 2));
  EXPECT_EQ(verbs->created_configs[1].sl, 1);
  SetHostRoceQosCfgPathForTest("");
  const std::string invalid = WriteQosCfg("qos_dscp_0=1:xx\n");
  ASSERT_FALSE(invalid.empty());
  ScopeGuard remove_invalid([&] { unlink(invalid.c_str()); });
  SetHostRoceQosCfgPathForTest(invalid);
  ChannelDesc bad = mapped;
  bad.remote_endpoint = NativeEndpoint("127.0.0.4");
  ChannelHandle bad_handle = 0;
  EXPECT_EQ(ep->CreateChannel(bad, bad_handle, 1000), PARAM_INVALID);
  EXPECT_EQ(verbs->created, 2);
}
TEST_F(HostRoceUt, BothPeersMapBusinessQosWithLocalQosDscp) {
  const std::string path = WriteQosCfg("qos_dscp_0=1:65\nqos_dscp_1=1:33\n");
  ASSERT_FALSE(path.empty());
  ScopeGuard remove([&] {
    SetHostRoceQosCfgPathForTest("");
    unlink(path.c_str());
  });
  SetHostRoceQosCfgPathForTest(path);
  constexpr uint32_t kPort = 26623;
  HixlCSServer server("127.0.0.1", kPort, NativeConfig());
  const auto endpoint = NativeEndpoint("127.0.0.2");
  ASSERT_EQ(server.Initialize(&endpoint, 1), SUCCESS);
  ScopeGuard cleanup([&] { (void)server.Finalize(); });
  char remote[16]{};
  CommMem memory{};
  memory.type = COMM_MEM_TYPE_HOST;
  memory.addr = remote;
  memory.size = sizeof(remote);
  MemHandle mem = nullptr;
  ASSERT_EQ(server.RegisterMem("data", &memory, &mem), SUCCESS);
  ASSERT_EQ(server.Listen(8), SUCCESS);
  HixlCSClient client;
  ScopeGuard destroy([&] { (void)client.Destroy(); });
  const auto local_endpoint = NativeEndpoint();
  HixlClientDesc desc{};
  desc.local_endpoint = &local_endpoint;
  desc.remote_endpoint = &endpoint;
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.tc = 132;
  desc.sl = 4;
  const char *qos_json = "{\"comm_resource_config.qos\":1,\"roce_config.hixl_backend\":true}";
  HixlClientConfig config{};
  config.global_resource_config = qos_json;
  ASSERT_EQ(client.Create(&desc, &config), SUCCESS);
  ASSERT_EQ(client.Connect(3000), SUCCESS);
  ASSERT_EQ(verbs->created_configs.size(), 2);
  for (const auto &created : verbs->created_configs) {
    EXPECT_EQ(created.sl, 1);
    EXPECT_EQ(created.tc, static_cast<uint8_t>(65U << 2));
  }
}
TEST_F(HostRoceUt, RoceRetryCntAndTimeoutConfigOverrideEnvAndValidateBounds) {
  setenv("HCCL_RDMA_RETRY_CNT", "2", 1);
  setenv("HCCL_RDMA_TIMEOUT", "10", 1);
  ScopeGuard env_cleanup([] {
    unsetenv("HCCL_RDMA_RETRY_CNT");
    unsetenv("HCCL_RDMA_TIMEOUT");
  });

  EndpointDesc local_ep = NativeEndpoint("127.0.0.1");
  EndpointDesc remote_ep = NativeEndpoint("127.0.0.2");
  HixlClientDesc client_desc{};
  client_desc.server_ip = "127.0.0.1";
  client_desc.server_port = 18080;
  client_desc.local_endpoint = &local_ep;
  client_desc.remote_endpoint = &remote_ep;

  HixlClientConfig cfg{};
  cfg.global_resource_config =
      R"({"roce_config.hixl_backend":true,"roce_config.retry_cnt":5,"roce_config.timeout":"16"})";
  HixlCSClient client;
  ASSERT_EQ(client.Create(&client_desc, &cfg), SUCCESS);
  EXPECT_EQ(client.retry_cnt_, 5U);
  EXPECT_EQ(client.retry_interval_, 16U);
  EXPECT_EQ(client.Destroy(), SUCCESS);

  // With the RoCE fields omitted, the environment variables take effect.
  HixlClientConfig env_cfg{};
  env_cfg.global_resource_config = R"({"roce_config.hixl_backend":true})";
  HixlCSClient env_client;
  ASSERT_EQ(env_client.Create(&client_desc, &env_cfg), SUCCESS);
  EXPECT_EQ(env_client.retry_cnt_, 2U);
  EXPECT_EQ(env_client.retry_interval_, 10U);
  EXPECT_EQ(env_client.Destroy(), SUCCESS);

  // Out-of-range values in roce_config.* are rejected.
  for (const char *bad_json : {
           R"({"roce_config.retry_cnt":0})",
           R"({"roce_config.retry_cnt":8})",
           R"({"roce_config.timeout":4})",
           R"({"roce_config.timeout":21})",
       }) {
    HixlClientConfig bad_cfg{};
    bad_cfg.global_resource_config = bad_json;
    HixlCSClient bad_client;
    EXPECT_EQ(bad_client.Create(&client_desc, &bad_cfg), PARAM_INVALID) << bad_json;
  }
}
}  // namespace

}  // namespace hixl
