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
 * @file hixl_options_tls_connect_unittest.cc
 * @brief HixlOptions TLS、密钥脱敏与连接配置用例
 */

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include "engine/hixl_options_test_helpers.h"

namespace hixl {

using namespace hixl_options_test;

namespace {
constexpr const char *kTestCertFile = "/tmp/cert.pem";
constexpr const char *kTestCaFile = "/tmp/ca.pem";

std::string TestKeyPem() {
  return std::string("-----BEGIN PRIVATE") + " KEY-----\nMIIB\n-----END PRIVATE" + " KEY-----\n";
}

std::string TestRsaKeyPem() {
  return std::string("-----BEGIN RSA PRIVATE") + " KEY-----\nMIIB\n-----END RSA PRIVATE" + " KEY-----\n";
}

std::string TestEcKeyPem() {
  return std::string("-----BEGIN EC PRIVATE") + " KEY-----\nMIIB\n-----END EC PRIVATE" + " KEY-----\n";
}
}  // namespace

TEST_F(HixlOptionsUTest, ParseTlsConfigKeyPem) {
  const nlohmann::json json{{"tls_config.cert_file", kTestCertFile},
                            {"tls_config.ca_file", kTestCaFile},
                            {"tls_config.key_pem", TestKeyPem()}};
  const std::string text = json.dump();
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(text.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_TRUE(result.GlobalResourceCfg()->tls_config.Enabled());
  EXPECT_EQ(result.GlobalResourceCfg()->tls_config.cert_file, kTestCertFile);
  EXPECT_EQ(result.GlobalResourceCfg()->tls_config.ca_file, kTestCaFile);
  EXPECT_EQ(result.GlobalResourceCfg()->tls_config.key_pem, TestKeyPem());
  EXPECT_EQ(result.GlobalResourceCfg()->tls_config.key_fingerprint.size(), 64U);
}

TEST_F(HixlOptionsUTest, ParseTlsConfigAcceptsTraditionalPrivateKeyHeaders) {
  for (const auto &key : {TestRsaKeyPem(), TestEcKeyPem()}) {
    const nlohmann::json json{
        {"tls_config.cert_file", kTestCertFile}, {"tls_config.ca_file", kTestCaFile}, {"tls_config.key_pem", key}};
    const std::string text = json.dump();
    std::map<AscendString, AscendString> options;
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(text.c_str());
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  }
}

TEST_F(HixlOptionsUTest, ParseTlsConfigMissingCaRejected) {
  const nlohmann::json json{{"tls_config.cert_file", kTestCertFile}, {"tls_config.key_pem", TestKeyPem()}};
  const std::string text = json.dump();
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(text.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseTlsConfigMissingKeyPemRejected) {
  const nlohmann::json json{{"tls_config.cert_file", kTestCertFile}, {"tls_config.ca_file", kTestCaFile}};
  const std::string text = json.dump();
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(text.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseTlsConfigIgnoresDeprecatedFields) {
  const nlohmann::json json{{"tls_config.cert_file", kTestCertFile}, {"tls_config.ca_file", kTestCaFile},
                            {"tls_config.key_pem", TestKeyPem()},    {"tls_config.key_file", "/tmp/key.pem"},
                            {"tls_config.verify_peer", false},       {"tls_config.enable_cert_refresh", true}};
  const std::string text = json.dump();
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(text.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigSanitizesRawKeyPem) {
  const nlohmann::json json{{"comm_resource_config.listen_port", 1234},
                            {"tls_config.cert_file", kTestCertFile},
                            {"tls_config.ca_file", kTestCaFile},
                            {"tls_config.key_pem", TestKeyPem()}};
  const std::string text = json.dump();
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(text.c_str());
  HixlOptions result;
  ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  const std::string raw = result.RawOptions().at(hixl::OPTION_GLOBAL_RESOURCE_CONFIG).GetString();
  EXPECT_EQ(raw.find("key_pem"), std::string::npos);
  EXPECT_NE(raw.find("cert_file"), std::string::npos);
  EXPECT_NE(raw.find("ca_file"), std::string::npos);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_FALSE(result.GlobalResourceCfg()->tls_config.key_pem.empty());
  result.WipeTlsKey();
  EXPECT_TRUE(result.GlobalResourceCfg()->tls_config.key_pem.empty());
  EXPECT_EQ(result.RawOptions().find(hixl::OPTION_GLOBAL_RESOURCE_CONFIG), result.RawOptions().end());
}

TEST_F(HixlOptionsUTest, GlobalConfigWipeTlsKey) {
  const nlohmann::json json{{"tls_config.cert_file", kTestCertFile},
                            {"tls_config.ca_file", kTestCaFile},
                            {"tls_config.key_pem", TestKeyPem()}};
  const std::string text = json.dump();
  GlobalConfig cfg;
  ASSERT_EQ(GlobalConfig::Parse(text.c_str(), cfg), SUCCESS);
  EXPECT_FALSE(cfg.TlsCfg().key_pem.empty());
  cfg.WipeTlsKey();
  EXPECT_TRUE(cfg.TlsCfg().key_pem.empty());
}

TEST_F(HixlOptionsUTest, ParseRedactsKeyPemInOptionLog) {
  const nlohmann::json json{{"tls_config.cert_file", kTestCertFile},
                            {"tls_config.ca_file", kTestCaFile},
                            {"tls_config.key_pem", TestKeyPem()}};
  const std::string text = json.dump();
  auto capture = std::make_shared<llm::LogCaptureStub>();
  capture->SetLevelDebug();
  llm::SlogStub::SetInstance(capture);
  HixlOptions result;
  const Status ret = HixlOptions::Parse({{hixl::OPTION_GLOBAL_RESOURCE_CONFIG, text.c_str()}}, result);
  llm::SlogStub::SetInstance(nullptr);
  EXPECT_EQ(ret, SUCCESS);
  bool redacted = false;
  for (const auto &line : capture->GetCapturedLogs()) {
    EXPECT_EQ(line.find("MIIB"), std::string::npos);
    EXPECT_EQ(line.find("PRIVATE KEY"), std::string::npos);
    if (line.find("<redacted>") != std::string::npos) {
      redacted = true;
    }
  }
  EXPECT_TRUE(redacted);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigErrorDoesNotLogInput) {
  std::string text = R"({"tls_config.key_pem":"-----BEGIN CERTIFICATE-----)";
  text += "\nMIIB\n";
  text += R"("})";
  auto capture = std::make_shared<llm::LogCaptureStub>();
  capture->SetLevelInfo();
  llm::SlogStub::SetInstance(capture);
  HixlOptions result;
  const Status ret = HixlOptions::Parse({{hixl::OPTION_GLOBAL_RESOURCE_CONFIG, text.c_str()}}, result);
  llm::SlogStub::SetInstance(nullptr);
  EXPECT_EQ(ret, PARAM_INVALID);
  for (const auto &line : capture->GetCapturedLogs()) {
    EXPECT_EQ(line.find("MIIB"), std::string::npos);
    EXPECT_EQ(line.find("BEGIN"), std::string::npos);
  }
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigRoceFieldsAndRoundTrip) {
  for (const char *json : {
           R"({"roce_config.retry_cnt":1,"roce_config.timeout":5})",
           R"({"roce_config.retry_cnt":"7","roce_config.timeout":"20"})",
       }) {
    std::map<AscendString, AscendString> options{{OPTION_GLOBAL_RESOURCE_CONFIG, json}};
    HixlOptions result;
    ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS) << json;
    ASSERT_TRUE(result.GlobalResourceCfg().has_value());
    const auto cfg = *result.GlobalResourceCfg();
    ASSERT_TRUE(cfg.comm_resource_config.roce_retry_cnt.has_value());
    ASSERT_TRUE(cfg.comm_resource_config.roce_timeout.has_value());

    GlobalConfig client_cfg;
    GlobalConfig server_cfg;
    ASSERT_EQ(GlobalConfig::Parse(SerializeGlobalResourceConfigForClient(cfg, {}, {}).c_str(), client_cfg,
                                  GlobalConfig::ParseTarget::kClient),
              SUCCESS);
    ASSERT_EQ(GlobalConfig::Parse(SerializeGlobalResourceConfigForServer(cfg).c_str(), server_cfg,
                                  GlobalConfig::ParseTarget::kServer),
              SUCCESS);
    EXPECT_EQ(client_cfg.RoceRetryCnt(), cfg.comm_resource_config.roce_retry_cnt);
    EXPECT_EQ(client_cfg.RoceTimeout(), cfg.comm_resource_config.roce_timeout);
    EXPECT_EQ(server_cfg.RoceRetryCnt(), cfg.comm_resource_config.roce_retry_cnt);
    EXPECT_EQ(server_cfg.RoceTimeout(), cfg.comm_resource_config.roce_timeout);
  }

  // Unconfigured roce_config.retry_cnt / timeout are omitted from serialized configs.
  GlobalResourceConfig default_cfg{};
  const std::string client_json = SerializeGlobalResourceConfigForClient(default_cfg, {}, {});
  const std::string server_json = SerializeGlobalResourceConfigForServer(default_cfg);
  EXPECT_EQ(client_json.find(kGlobalResCfgRoceRetryCnt), std::string::npos);
  EXPECT_EQ(client_json.find(kGlobalResCfgRoceTimeout), std::string::npos);
  EXPECT_EQ(server_json.find(kGlobalResCfgRoceRetryCnt), std::string::npos);
  EXPECT_EQ(server_json.find(kGlobalResCfgRoceTimeout), std::string::npos);
}

TEST_F(HixlOptionsUTest, ParseGlobalResourceConfigRoceRejectsInvalidValues) {
  for (const char *json : {
           R"({"roce_config.retry_cnt":0})",
           R"({"roce_config.retry_cnt":8})",
           R"({"roce_config.retry_cnt":-1})",
           R"({"roce_config.retry_cnt":"invalid"})",
           R"({"roce_config.retry_cnt":false})",
           R"({"roce_config.timeout":0})",
           R"({"roce_config.timeout":4})",
           R"({"roce_config.timeout":21})",
           R"({"roce_config.timeout":-1})",
           R"({"roce_config.timeout":"invalid"})",
           R"({"roce_config.timeout":null})",
       }) {
    std::map<AscendString, AscendString> options{{OPTION_GLOBAL_RESOURCE_CONFIG, json}};
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID) << json;
    GlobalConfig cfg;
    EXPECT_EQ(GlobalConfig::Parse(json, cfg, GlobalConfig::ParseTarget::kClient), PARAM_INVALID) << json;
  }
}
// ==================== connect_config.listen_info / connect_config.timeout ====================

TEST_F(HixlOptionsUTest, ParseListenInfo) {
  // IPv4, IPv6 and both boundary ports
  for (const char *listen_info : {"10.0.0.12:38521", "[fd00::1]:38521", "10.0.0.12:1", "10.0.0.12:65535"}) {
    std::map<AscendString, AscendString> options;
    const std::string config = std::string(R"({"connect_config.listen_info":")") + listen_info + R"("})";
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = config.c_str();
    HixlOptions result;
    ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS) << listen_info;
    ASSERT_TRUE(result.GlobalResourceCfg().has_value());
    ASSERT_TRUE(result.GlobalResourceCfg()->listen_info.has_value());
    EXPECT_EQ(*result.GlobalResourceCfg()->listen_info, listen_info);
  }
  // port 0, missing port, port out of range, non-string
  for (const char *json : {
           R"({"connect_config.listen_info":"10.0.0.12:0"})",
           R"({"connect_config.listen_info":"10.0.0.12"})",
           R"({"connect_config.listen_info":"10.0.0.12:65536"})",
           R"({"connect_config.listen_info":123})",
       }) {
    std::map<AscendString, AscendString> options{{hixl::OPTION_GLOBAL_RESOURCE_CONFIG, json}};
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID) << json;
  }
}

TEST_F(HixlOptionsUTest, ParseConnectTimeout) {
  // integer, numeric string, and both boundaries in either form
  const std::vector<std::pair<const char *, int32_t>> cases{
      {"5000", 5000}, {R"("6000")", 6000}, {"1", 1}, {"3600000", 3600000}, {R"("1")", 1}, {R"("3600000")", 3600000}};
  for (const auto &value : cases) {
    std::map<AscendString, AscendString> options;
    const std::string config = std::string(R"({"connect_config.timeout":)") + value.first + "}";
    options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = config.c_str();
    HixlOptions result;
    ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS) << value.first;
    ASSERT_TRUE(result.GlobalResourceCfg()->connect_timeout_ms.has_value());
    EXPECT_EQ(*result.GlobalResourceCfg()->connect_timeout_ms, value.second) << value.first;
  }
  // zero, negative, out of range, non-numeric string, float, bool
  for (const char *json : {
           R"({"connect_config.timeout":0})",
           R"({"connect_config.timeout":-100})",
           R"({"connect_config.timeout":3600001})",
           R"({"connect_config.timeout":"abc"})",
           R"({"connect_config.timeout":3.5})",
           R"({"connect_config.timeout":true})",
       }) {
    std::map<AscendString, AscendString> options{{hixl::OPTION_GLOBAL_RESOURCE_CONFIG, json}};
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID) << json;
  }
}

TEST_F(HixlOptionsUTest, ParseConnectConfigAbsentAndPresent) {
  // Neither key configured: both stay unset
  std::map<AscendString, AscendString> options{{hixl::OPTION_GLOBAL_RESOURCE_CONFIG, R"({"fabric_memory":{}})"}};
  HixlOptions absent;
  ASSERT_EQ(HixlOptions::Parse(options, absent), SUCCESS);
  ASSERT_TRUE(absent.GlobalResourceCfg().has_value());
  EXPECT_FALSE(absent.GlobalResourceCfg()->listen_info.has_value());
  EXPECT_FALSE(absent.GlobalResourceCfg()->connect_timeout_ms.has_value());

  // Both configured: both are filled
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"connect_config.listen_info":"10.0.0.12:38521","connect_config.timeout":5000})";
  HixlOptions present;
  ASSERT_EQ(HixlOptions::Parse(options, present), SUCCESS);
  EXPECT_EQ(*present.GlobalResourceCfg()->listen_info, "10.0.0.12:38521");
  EXPECT_EQ(*present.GlobalResourceCfg()->connect_timeout_ms, 5000);
}

TEST_F(HixlOptionsUTest, ParseRouteConfigDefaultsUnset) {
  std::map<AscendString, AscendString> options{{hixl::OPTION_GLOBAL_RESOURCE_CONFIG, R"({"fabric_memory":{}})"}};
  HixlOptions result;
  ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  const auto &comm = result.GlobalResourceCfgRef()->comm_resource_config;
  EXPECT_FALSE(comm.failover_enable.has_value());
  EXPECT_FALSE(comm.failover_pause_seconds.has_value());
}

TEST_F(HixlOptionsUTest, ParseRouteConfigValues) {
  const std::vector<std::tuple<const char *, bool, uint32_t>> cases{
      {R"({"comm_resource_config.failover.enable":true,"comm_resource_config.failover.pause_seconds":1})", true, 1U},
      {R"({"comm_resource_config.failover.enable":false,"comm_resource_config.failover.pause_seconds":3600})", false,
       3600U},
      {R"({"comm_resource_config.failover.enable":true,"comm_resource_config.failover.pause_seconds":86400})", true,
       86400U},
      {R"({"comm_resource_config.failover.enable":true,"comm_resource_config.failover.pause_seconds":86401})", true,
       86401U},
      {R"({"comm_resource_config.failover.enable":true,"comm_resource_config.failover.pause_seconds":4294967295})",
       true, 4294967295U},
  };
  for (const auto &value : cases) {
    std::map<AscendString, AscendString> options{{hixl::OPTION_GLOBAL_RESOURCE_CONFIG, std::get<0>(value)}};
    HixlOptions result;
    ASSERT_EQ(HixlOptions::Parse(options, result), SUCCESS) << std::get<0>(value);
    const auto &comm = result.GlobalResourceCfgRef()->comm_resource_config;
    ASSERT_TRUE(comm.failover_enable.has_value());
    ASSERT_TRUE(comm.failover_pause_seconds.has_value());
    EXPECT_EQ(*comm.failover_enable, std::get<1>(value));
    EXPECT_EQ(*comm.failover_pause_seconds, std::get<2>(value));
  }
}

TEST_F(HixlOptionsUTest, ParseRouteConfigRejectsInvalidValues) {
  for (const char *json : {
           R"({"comm_resource_config.failover.enable":"false"})",
           R"({"comm_resource_config.failover.enable":0})",
           R"({"comm_resource_config.failover.pause_seconds":0})",
           R"({"comm_resource_config.failover.pause_seconds":4294967296})",
           R"({"comm_resource_config.failover.pause_seconds":3.5})",
           R"({"comm_resource_config.failover.pause_seconds":true})",
       }) {
    std::map<AscendString, AscendString> options{{hixl::OPTION_GLOBAL_RESOURCE_CONFIG, json}};
    HixlOptions result;
    EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID) << json;
  }
}

}  // namespace hixl
