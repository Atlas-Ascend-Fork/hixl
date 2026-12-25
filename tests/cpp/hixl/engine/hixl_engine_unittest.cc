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
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include <gtest/gtest.h>
#include "depends/host_roce_test_helper.h"

#include "depends/ctrl_msg_test_helper.h"

#include "ascendcl_stub.h"
#include "engine/endpoint_test_utils.h"
#define private public
#include "engine/hixl_engine.h"
#include "engine/transport/direct_client_transport.h"
#include "engine/transport/ub_client_transport.h"
#include "cs/hixl_cs_server.h"
#include "engine/routing/routing_client_transport.h"
#undef private
#include "engine/transport/client_transport.h"
#include "hixl/hixl_types.h"
#include "engine/engine_factory.h"
#include "common/ctrl_msg_plugin.h"
#include "engine/hixl_options.h"
#include "cs/hixl_cs_client.h"
#include "hixl/hixl.h"
#include "slog_stub.h"
#include "test_mmpa_utils.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "depends/mmpa/src/mmpa_stub.h"
#include "hixl_test_helpers.h"

#include "common/tls/tls_manager.h"
#include "engine/engine_md.h"
#include "engine/engine_md_test_helper.h"
#include "common/hixl_utils.h"
#include "common/tls/tls_test_helper.h"
#include "common/scope_guard.h"
#include "nlohmann/json.hpp"
#include "engine/hixl_engine/hixl_engine_test_helpers.h"

namespace hixl {

using namespace hixl_engine_test;

namespace {
std::string BuildDeviceRoceEndpoint(const std::string &comm_id) {
  std::ostringstream oss;
  oss << "      {\n";
  oss << "        \"protocol\": \"roce\",\n";
  oss << "        \"comm_id\": \"" << comm_id << "\",\n";
  oss << "        \"placement\": \"device\"\n";
  oss << "      }";
  return oss.str();
}
}  // namespace

TEST_F(HixlEngineTest, EngineFactoryUsesHixlEngineWhenProtocolDescConfigured) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.protocol_desc":"roce:device"})";
  HixlOptions parsed;
  auto engine = EngineFactory::CreateEngine("127.0.0.1:26000", options, parsed);
  ASSERT_NE(engine, nullptr);
  EXPECT_NE(dynamic_cast<HixlEngine *>(engine.get()), nullptr);
}

TEST_F(HixlEngineTest, InitializeSetsServerListenPortFromGlobalResourceConfig) {
  std::map<AscendString, AscendString> options = options1;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.listen_port":26301})";
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options);

  auto *cs_server = static_cast<hixl::HixlCSServer *>(engine.server_.server_handle_);
  ASSERT_NE(cs_server, nullptr);
  ASSERT_TRUE(cs_server->global_config_.ListenPort().has_value());
  EXPECT_EQ(*cs_server->global_config_.ListenPort(), 26301U);

  ClientConfig config{};
  engine.BuildClientConfig(AscendString("127.0.0.1:26300"), config, kTimeOut, false);
  EXPECT_FALSE(config.global_config.comm_resource_config.qos.has_value());
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeWithoutListenPortDoesNotSetServerListenPort) {
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);

  auto *cs_server = static_cast<hixl::HixlCSServer *>(engine.server_.server_handle_);
  ASSERT_NE(cs_server, nullptr);
  EXPECT_FALSE(cs_server->global_config_.ListenPort().has_value());
  engine.Finalize();
}

TEST_F(HixlEngineTest, CsSerializationOmitsTlsCredentials) {
  GlobalResourceConfig config{};
  config.tls_config.configured = true;
  config.tls_config.cert_file = "/cert.pem";
  config.tls_config.ca_file = "/ca.pem";
  config.tls_config.ciphers = "HIGH";
  config.tls_config.key_pem = std::string("-----BEGIN PRIVATE") + " KEY-----\nMIIB\n-----END PRIVATE" + " KEY-----\n";
  const std::vector<std::string> serialized{SerializeGlobalResourceConfigForServer(config),
                                            SerializeGlobalResourceConfigForClient(config, {}, {})};
  for (const auto &text : serialized) {
    EXPECT_EQ(text.find("tls_config."), std::string::npos);
    GlobalConfig parsed;
    ASSERT_EQ(GlobalConfig::Parse(text.c_str(), parsed), SUCCESS);
    EXPECT_FALSE(parsed.TlsCfg().Enabled());
  }
}

TEST_F(HixlEngineTest, SharedTlsConfigurationReachesServerAndClient) {
  const auto dir = test::MakeTempDir();
  HIXL_MAKE_GUARD(cleanup, ([&]() {
                    test::RemovePath(dir + "/cert.pem");
                    test::RemovePath(dir + "/key.pem");
                    test::RemovePath(dir);
                  }));
  ASSERT_FALSE(dir.empty());
  ASSERT_TRUE(test::GenerateSelfSignedCert(dir));
  const auto tls = test::MakeTlsConfig(dir);
  const nlohmann::json config{{"tls_config.cert_file", tls.cert_file},
                              {"tls_config.ca_file", tls.ca_file},
                              {"tls_config.key_pem", tls.key_pem}};
  auto opts = options1;
  opts[OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(config.dump().c_str());
  HixlEngine engine_a("127.0.0.1");
  HixlEngine engine_b("127.0.0.1");
  HIXL_MAKE_GUARD(finalize, ([&]() {
                    engine_b.Finalize();
                    engine_a.Finalize();
                  }));
  const std::vector<HixlEngine *> engines{&engine_a, &engine_b};
  for (auto *engine : engines) {
    CreateAndInitEngine(*engine, opts);
    auto *server = static_cast<HixlCSServer *>(engine->server_.server_handle_);
    ASSERT_NE(server, nullptr);
    EXPECT_TRUE(CtrlMsgPluginTestAccess::IsTlsEnabled(server->listener_connection_));
    EXPECT_EQ(TlsManager::GetInstance().GetConfig().ca_file, tls.ca_file);
    EXPECT_TRUE(TlsManager::GetInstance().GetConfig().key_pem.empty());
    ClientConfig client{};
    engine->BuildClientConfig(AscendString("127.0.0.1:26300"), client, kTimeOut, false);
    EXPECT_FALSE(client.global_config.tls_config.Enabled());
  }
  const auto context = TlsManager::GetInstance().GetContext();
  engine_a.Finalize();
  engine_a.Finalize();
  EXPECT_EQ(TlsManager::GetInstance().GetContext(), context);
  auto *server_b = static_cast<HixlCSServer *>(engine_b.server_.server_handle_);
  EXPECT_EQ(TlsManager::GetInstance().GetConfig().ca_file, tls.ca_file);
  EXPECT_TRUE(CtrlMsgPluginTestAccess::IsTlsEnabled(server_b->listener_connection_));
  EXPECT_EQ(server_b->listener_connection_->Close(), SUCCESS);
  EXPECT_EQ(TlsManager::GetInstance().GetContext(), context);
  engine_b.Finalize();
  EXPECT_FALSE(TlsManager::GetInstance().IsInitialized());
}

TEST_F(HixlEngineTest, ConflictingTlsEngineInitializationPreservesActiveEngine) {
  const auto dir = test::MakeTempDir();
  HIXL_MAKE_GUARD(cleanup, ([&]() {
                    test::RemovePath(dir + "/cert.pem");
                    test::RemovePath(dir + "/key.pem");
                    test::RemovePath(dir);
                  }));
  ASSERT_FALSE(dir.empty());
  ASSERT_TRUE(test::GenerateSelfSignedCert(dir));
  const auto tls = test::MakeTlsConfig(dir);
  nlohmann::json config{{"tls_config.cert_file", tls.cert_file},
                        {"tls_config.ca_file", tls.ca_file},
                        {"tls_config.key_pem", tls.key_pem}};
  auto opts = options1;
  opts[OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(config.dump().c_str());
  HixlEngine active("127.0.0.1");
  HixlEngine conflict("127.0.0.1");
  HIXL_MAKE_GUARD(finalize, ([&]() {
                    conflict.Finalize();
                    active.Finalize();
                  }));
  CreateAndInitEngine(active, opts);
  ASSERT_TRUE(active.IsInitialized());
  config["tls_config.key_pem"] = tls.key_pem + "\n";
  opts[OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(config.dump().c_str());
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(opts, parsed), SUCCESS);
  EXPECT_NE(conflict.Initialize(parsed), SUCCESS);
  EXPECT_FALSE(conflict.IsInitialized());
  const auto context = TlsManager::GetInstance().GetContext();
  conflict.Finalize();
  EXPECT_EQ(TlsManager::GetInstance().GetContext(), context);
  ASSERT_EQ(HixlOptions::Parse(options1, parsed), SUCCESS);
  EXPECT_NE(conflict.Initialize(parsed), SUCCESS);
  auto *server = static_cast<HixlCSServer *>(active.server_.server_handle_);
  ASSERT_NE(server, nullptr);
  EXPECT_TRUE(CtrlMsgPluginTestAccess::IsTlsEnabled(server->listener_connection_));
  EXPECT_EQ(TlsManager::GetInstance().GetConfig().cert_file, tls.cert_file);
  active.Finalize();
  EXPECT_EQ(conflict.Initialize(parsed), SUCCESS);
}

TEST_F(HixlEngineTest, FailedInitializationAndRepeatedFinalizeDoNotRetainTlsOwner) {
  HixlEngine failed("127.0.0.1:65536");
  HIXL_MAKE_GUARD(finalize, ([&]() { failed.Finalize(); }));
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options1, parsed), SUCCESS);
  EXPECT_FALSE(TlsManager::GetInstance().IsInitialized());
  EXPECT_NE(failed.Initialize(parsed), SUCCESS);
  EXPECT_FALSE(TlsManager::GetInstance().IsInitialized());
  failed.Finalize();
  EXPECT_FALSE(TlsManager::GetInstance().IsInitialized());
}

TEST_F(HixlEngineTest, InitializeRestoresCallerCurrentContext) {
  auto *const user_context = reinterpret_cast<aclrtContext>(static_cast<uintptr_t>(0xACEU));
  acl_stub_->current_context_ = user_context;

  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);

  aclrtContext current_context = nullptr;
  EXPECT_EQ(aclrtGetCurrentContext(&current_context), ACL_SUCCESS);
  EXPECT_EQ(current_context, user_context);
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeSetsClientQosFromGlobalResourceConfig) {
  std::map<AscendString, AscendString> options = options1;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.qos": 7})";
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options);

  ClientConfig config{};
  engine.BuildClientConfig(AscendString("127.0.0.1:26300"), config, kTimeOut, false);
  ASSERT_TRUE(config.global_config.comm_resource_config.qos.has_value());
  EXPECT_EQ(static_cast<uint32_t>(config.global_config.comm_resource_config.qos.value()), 7U);
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeWithoutQosDoesNotSetClientQos) {
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);

  ClientConfig config{};
  engine.BuildClientConfig(AscendString("127.0.0.1:26300"), config, kTimeOut, false);
  EXPECT_FALSE(config.global_config.comm_resource_config.qos.has_value());
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeSetsMaxActiveChannelsFromGlobalResourceConfig) {
  std::map<AscendString, AscendString> options = options1;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.max_active_channels":8192})";
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options);

  auto *cs_server = static_cast<hixl::HixlCSServer *>(engine.server_.server_handle_);
  ASSERT_NE(cs_server, nullptr);
  ASSERT_TRUE(cs_server->global_config_.MaxActiveChannels().has_value());
  EXPECT_EQ(*cs_server->global_config_.MaxActiveChannels(), 8192U);

  ClientConfig config{};
  engine.BuildClientConfig(AscendString("127.0.0.1:26300"), config, kTimeOut, false);
  ASSERT_TRUE(config.global_config.comm_resource_config.max_active_channels.has_value());
  EXPECT_EQ(config.global_config.comm_resource_config.max_active_channels.value(), 8192U);
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeWithoutMaxActiveChannelsDoesNotSetConfig) {
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);

  auto *cs_server = static_cast<hixl::HixlCSServer *>(engine.server_.server_handle_);
  ASSERT_NE(cs_server, nullptr);
  EXPECT_FALSE(cs_server->global_config_.MaxActiveChannels().has_value());

  ClientConfig config{};
  engine.BuildClientConfig(AscendString("127.0.0.1:26300"), config, kTimeOut, false);
  EXPECT_FALSE(config.global_config.comm_resource_config.max_active_channels.has_value());
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeSetsChannelPoolMaxChannelFromGlobalResourceConfig) {
  std::map<AscendString, AscendString> options = options1;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"channel_pool.max_channel":100})";
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options);

  ASSERT_TRUE(engine.client_manager_.max_channel_.has_value());
  EXPECT_EQ(engine.client_manager_.max_channel_.value(), 100U);
  engine.Finalize();
}

TEST_F(HixlEngineTest, InitializeWithoutChannelPoolDoesNotLimitChannelCount) {
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);

  EXPECT_FALSE(engine.client_manager_.max_channel_.has_value());
  engine.Finalize();
}

TEST_F(HixlEngineTest, TestHixl) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  Hixl engine1;
  EXPECT_EQ(engine1.Initialize("127.0.0.1", options1), SUCCESS);

  Hixl engine2;
  EXPECT_EQ(engine2.Initialize("127.0.0.1:26300", options2), SUCCESS);

  int32_t src = 1;
  MemHandle handle1 = nullptr;
  test_helpers::RegisterInt32DeviceMem(engine1, src, handle1);

  int32_t dst = 2;
  MemHandle handle2 = nullptr;
  test_helpers::RegisterInt32DeviceMem(engine2, dst, handle2);

  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);

  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {desc}), SUCCESS);
  EXPECT_EQ(src, 2);
  src = 1;
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", WRITE, {desc}), SUCCESS);
  EXPECT_EQ(dst, 1);

  NotifyDesc notify;
  std::string notify_name = "test_notify";
  notify.name = AscendString(notify_name.c_str());
  std::string notify_msg = "message";
  notify.notify_msg = AscendString(notify_msg.c_str());
  EXPECT_EQ(engine1.SendNotify("127.0.0.1:26300", notify, kTimeOut), SUCCESS);

  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(engine2.GetNotifies(notifies), SUCCESS);
  ASSERT_EQ(notifies.size(), 1U);
  EXPECT_EQ(std::string(notifies[0].name.GetString()), notify_name);
  EXPECT_EQ(std::string(notifies[0].notify_msg.GetString()), notify_msg);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300"), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, EngineFactoryUsesHixlEngineWhenBufferPoolDisabled) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_BUFFER_POOL] = "0:0";
  HixlOptions parsed;
  auto engine = EngineFactory::CreateEngine("127.0.0.1:26000", options, parsed);
  ASSERT_NE(engine, nullptr);
  EXPECT_NE(dynamic_cast<HixlEngine *>(engine.get()), nullptr);
}

TEST_F(HixlEngineTest, TestHixlEngineIPv4) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  TransferSyncTest("127.0.0.1", "127.0.0.1:26300", "127.0.0.1:26300");
}

TEST_F(HixlEngineTest, TestHixlEngineIPv6) {
  if (!test_helpers::CheckIpv6Supported()) {
    GTEST_SKIP() << "IPv6 not supported on this system";
  }
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  TransferSyncTest("[::1]", "[::1]:26302", "[::1]:26302");
}

TEST_F(HixlEngineTest, TestInitFailed) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  // invalid ip
  std::string local_engine = "ad.0.0.1:26302";
  HixlEngine engine(AscendString(local_engine.c_str()));
  {
    HixlOptions parsed;
    HixlOptions::Parse(options1, parsed);
    EXPECT_EQ(engine.Initialize(parsed), PARAM_INVALID);
  }
  engine.Finalize();
}

TEST_F(HixlEngineTest, TestNotListenFailed) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  std::string local_engine = "127.0.0.1:26300";
  HixlEngine engine(AscendString(local_engine.c_str()));
  CreateAndInitEngine(engine, options1);
  // not listen
  EXPECT_EQ(engine.Connect("127.0.0.1:26301", kTimeOut), FAILED);
  engine.Finalize();
}

TEST_F(HixlEngineTest, TestInitializeFillDeviceInfoForV2FullConfigured) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);

  const std::string local_comm_res =
      BuildLocalCommRes("sp_v2", "1.3", {BuildDeviceRoceEndpoint("127.0.0.1"), BuildDeviceHccsEndpoint("5")});

  HixlEngine engine("127.0.0.1");
  auto endpoints = InitEngineAndGetEndpoints(engine, local_comm_res);
  ASSERT_EQ(endpoints.size(), 2U);

  for (const auto &ep : endpoints) {
    EXPECT_EQ(ep.placement, kPlacementDevice);
    EXPECT_EQ(ep.device_info.phy_device_id, 12);
    EXPECT_EQ(ep.device_info.super_device_id, -1);
    EXPECT_EQ(ep.device_info.super_pod_id, -1);
  }

  engine.Finalize();
}

TEST_F(HixlEngineTest, TestInitializeFillDeviceInfoForV3FullConfigured) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);

  const std::string local_comm_res =
      BuildLocalCommRes("sp_v3", "1.3", {BuildDeviceRoceEndpoint("127.0.0.1"), BuildDeviceHccsEndpoint("7")});

  HixlEngine engine("127.0.0.1");
  auto endpoints = InitEngineAndGetEndpoints(engine, local_comm_res);
  ASSERT_EQ(endpoints.size(), 2U);

  for (const auto &ep : endpoints) {
    EXPECT_EQ(ep.placement, kPlacementDevice);
    EXPECT_EQ(ep.device_info.phy_device_id, 23);
    EXPECT_EQ(ep.device_info.super_device_id, 45);
    EXPECT_EQ(ep.device_info.super_pod_id, 67);
  }

  engine.Finalize();
}

TEST_F(HixlEngineTest, TestInitializeParsesConfiguredEndpointListRegardlessOfVersion) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);

  const std::string local_comm_res = BuildLocalCommRes("sp_old", "1.2", {BuildDeviceRoceEndpoint("127.0.0.1")});

  HixlEngine engine("127.0.0.1");
  auto endpoints = InitEngineAndGetEndpoints(engine, local_comm_res);
  ASSERT_EQ(endpoints.size(), 1U);
  EXPECT_EQ(endpoints[0].protocol, kProtocolRoce);
  EXPECT_EQ(endpoints[0].placement, kPlacementDevice);
  EXPECT_EQ(endpoints[0].net_instance_id, "sp_old");
  EXPECT_EQ(endpoints[0].device_info.phy_device_id, 23);
  EXPECT_EQ(endpoints[0].device_info.super_device_id, 45);
  EXPECT_EQ(endpoints[0].device_info.super_pod_id, 67);

  engine.Finalize();
}

TEST_F(HixlEngineTest, TestInitializeFillDeviceInfoOnlyForDevicePlacement) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);

  const std::string local_comm_res =
      BuildLocalCommRes("sp_mix", "1.3", {BuildHostRoceEndpoint("127.0.0.1"), BuildDeviceHccsEndpoint("7")});

  HixlEngine engine("127.0.0.1");
  auto endpoints = InitEngineAndGetEndpoints(engine, local_comm_res);
  ASSERT_EQ(endpoints.size(), 2U);

  const auto &host_ep = endpoints[0];
  EXPECT_EQ(host_ep.placement, kPlacementHost);
  EXPECT_EQ(host_ep.device_info.phy_device_id, -1);
  EXPECT_EQ(host_ep.device_info.super_device_id, -1);
  EXPECT_EQ(host_ep.device_info.super_pod_id, -1);

  const auto &device_ep = endpoints[1];
  EXPECT_EQ(device_ep.placement, kPlacementDevice);
  EXPECT_EQ(device_ep.device_info.phy_device_id, 23);
  EXPECT_EQ(device_ep.device_info.super_device_id, 45);
  EXPECT_EQ(device_ep.device_info.super_pod_id, 67);

  engine.Finalize();
}

TEST_F(HixlEngineTest, TestInitializeAutoGenerateForV2FillsDeviceInfo) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  SetHccnConfContent("address_12=10.10.10.12\n");

  HixlEngine engine("127.0.0.1");
  auto endpoints = InitEngineAndGetEndpoints(engine, BuildVersionOnlyLocalCommRes("1.3"));
  ASSERT_EQ(endpoints.size(), 2U);

  const auto &roce_ep = endpoints[0];
  EXPECT_EQ(roce_ep.protocol, kProtocolRoce);
  EXPECT_EQ(roce_ep.comm_id, "10.10.10.12");
  EXPECT_EQ(roce_ep.net_instance_id, "127.0.0.1");
  EXPECT_EQ(roce_ep.device_info.phy_device_id, 12);
  EXPECT_EQ(roce_ep.device_info.super_device_id, -1);
  EXPECT_EQ(roce_ep.device_info.super_pod_id, -1);

  const auto &hccs_ep = endpoints[1];
  EXPECT_EQ(hccs_ep.protocol, kProtocolHccs);
  EXPECT_EQ(hccs_ep.comm_id, "12");
  EXPECT_EQ(hccs_ep.net_instance_id, "127.0.0.1");
  EXPECT_EQ(hccs_ep.device_info.phy_device_id, 12);
  EXPECT_EQ(hccs_ep.device_info.super_device_id, -1);
  EXPECT_EQ(hccs_ep.device_info.super_pod_id, -1);

  engine.Finalize();
}

TEST_F(HixlEngineTest, TestInitializeAutoGenerateForV3FillsDeviceInfo) {
  SetSocStub("Ascend910_9391", 1, 23, 45, 67);
  SetHccnConfContent("address_23=10.10.10.23\n");

  HixlEngine engine("127.0.0.1");
  auto endpoints = InitEngineAndGetEndpoints(engine, BuildVersionOnlyLocalCommRes("1.3"));
  ASSERT_EQ(endpoints.size(), 2U);

  const auto &roce_ep = endpoints[0];
  EXPECT_EQ(roce_ep.protocol, kProtocolRoce);
  EXPECT_EQ(roce_ep.comm_id, "10.10.10.23");
  EXPECT_EQ(roce_ep.net_instance_id, "67");
  EXPECT_EQ(roce_ep.device_info.phy_device_id, 23);
  EXPECT_EQ(roce_ep.device_info.super_device_id, 45);
  EXPECT_EQ(roce_ep.device_info.super_pod_id, 67);

  const auto &hccs_ep = endpoints[1];
  EXPECT_EQ(hccs_ep.protocol, kProtocolHccs);
  EXPECT_EQ(hccs_ep.comm_id, "23");
  EXPECT_EQ(hccs_ep.net_instance_id, "67");
  EXPECT_EQ(hccs_ep.device_info.phy_device_id, 23);
  EXPECT_EQ(hccs_ep.device_info.super_device_id, 45);
  EXPECT_EQ(hccs_ep.device_info.super_pod_id, 67);

  engine.Finalize();
}

TEST(HixlEngineLifecycleTest, CheckInitializedRejectsConnectAndRegisterMem) {
  HixlEngine engine("127.0.0.1:26200");
  engine.is_initialized_ = false;

  MemHandle handle = nullptr;
  MemDesc mem{};
  mem.addr = 0x1000U;
  mem.len = 4096U;
  EXPECT_EQ(engine.RegisterMem(mem, MEM_HOST, handle), FAILED);
  EXPECT_EQ(engine.Connect(AscendString("127.0.0.1:26300"), kTimeOut), FAILED);
}

TEST(HixlEngineLifecycleTest, AutoConnectRejectsWhenNotInitialized) {
  HixlEngine engine("127.0.0.1:26200");
  engine.is_initialized_ = false;
  engine.auto_connect_ = true;
  ClientPtr client_ptr = nullptr;
  bool transfer_use = false;
  EXPECT_EQ(engine.AutoConnect(AscendString("127.0.0.1:26300"), kTimeOut, client_ptr, transfer_use), FAILED);
  EXPECT_EQ(client_ptr, nullptr);
}

}  // namespace hixl
