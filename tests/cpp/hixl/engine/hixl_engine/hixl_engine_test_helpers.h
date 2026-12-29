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
 * @file hixl_engine_test_helpers.h
 * @brief HixlEngine 各测试文件共用的桩、常量与夹具基类
 */

#ifndef CANN_HIXL_TESTS_ENGINE_HIXL_ENGINE_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_ENGINE_HIXL_ENGINE_TEST_HELPERS_H_

#include <gtest/gtest.h>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <cstddef>
#include <chrono>
#include <sys/stat.h>
#include <unistd.h>
#include "depends/host_roce_test_helper.h"
#include "engine/endpoint_test_utils.h"
#define private public
#include "engine/hixl_engine.h"
#undef private
#include "slog_stub.h"
#include "engine/hixl_engine/hixl_engine_mock_client.h"
#include "engine/test_mmpa_utils.h"
#include "engine/hixl_test_helpers.h"
#include "proxy/hccp_proxy_test_helpers.h"

namespace hixl {

namespace hixl_engine_test {

constexpr const int32_t kTimeOut = 1000;

constexpr const int32_t kMaxRetryCount = 10;

constexpr const int32_t kInterval = 10;

constexpr const uint32_t kCaptureLogTimeoutMs = 1000U;

inline constexpr const char kHccnToolPath[] = "/usr/local/Ascend/driver/tools/hccn_tool";

using MockEngineMmpaStub = test::TestMmpaStub;

inline std::string BuildDeviceHccsEndpoint(const std::string &comm_id) {
  std::ostringstream oss;
  oss << "      {\n";
  oss << "        \"protocol\": \"hccs\",\n";
  oss << "        \"comm_id\": \"" << comm_id << "\",\n";
  oss << "        \"placement\": \"device\"\n";
  oss << "      }";
  return oss.str();
}

inline std::string BuildHostRoceEndpoint(const std::string &comm_id) {
  std::ostringstream oss;
  oss << "      {\n";
  oss << "        \"protocol\": \"roce\",\n";
  oss << "        \"comm_id\": \"" << comm_id << "\",\n";
  oss << "        \"placement\": \"host\"\n";
  oss << "      }";
  return oss.str();
}

inline std::string BuildUbCtpEndpoint(const std::string &comm_id, const std::string &placement,
                                      const std::string &dst_eid) {
  std::ostringstream oss;
  oss << "      {\n";
  oss << "        \"protocol\": \"ub_ctp\",\n";
  oss << "        \"comm_id\": \"" << comm_id << "\",\n";
  oss << "        \"placement\": \"" << placement << "\",\n";
  oss << "        \"dst_eid\": \"" << dst_eid << "\"\n";
  oss << "      }";
  return oss.str();
}

inline std::string BuildLocalCommRes(const std::string &net_instance_id, const std::string &version,
                                     const std::vector<std::string> &endpoint_items) {
  std::ostringstream oss;
  oss << "{\n";
  oss << "  \"net_instance_id\": \"" << net_instance_id << "\",\n";
  oss << "  \"endpoint_list\": [\n";
  for (size_t i = 0; i < endpoint_items.size(); ++i) {
    oss << endpoint_items[i];
    if (i + 1 != endpoint_items.size()) {
      oss << ",";
    }
    oss << "\n";
  }
  oss << "  ],\n";
  oss << "  \"version\": \"" << version << "\"\n";
  oss << "}";
  return oss.str();
}

inline std::string BuildVersionOnlyLocalCommRes(const std::string &version) {
  std::ostringstream oss;
  oss << "{\n";
  oss << "  \"version\": \"" << version << "\"\n";
  oss << "}";
  return oss.str();
}

using MockEngineAclRuntimeStub = endpoint_test::MockAclRuntimeStub;

class HixlEngineTest : public ::testing::Test {
 private:
  class EngineSysApiStub : public test::TestMmpaStub {
   public:
    INT32 Access(const CHAR *path_name) override {
      if (path_name != nullptr && std::strcmp(path_name, kHccnToolPath) == 0) {
        return EN_ERROR;
      }
      return test::TestMmpaStub::Access(path_name);
    }
  };

 protected:
  std::map<AscendString, AscendString> options1;
  std::map<AscendString, AscendString> options2;
  std::map<AscendString, AscendString>
      options1_ub_pair;  // 与 options1 互补的 UB endpoint，用于同实例 UB 匹配（1条链路）
  std::map<AscendString, AscendString> options_4ub;       // 4条 UB 链路（D2D/D2H/H2D/H2H）
  std::map<AscendString, AscendString> options_4ub_pair;  // 与 options_4ub 互补的 UB endpoint
  std::shared_ptr<test::FakeHostRoceVerbs> native_verbs_;
  void SetUp() override {
    native_verbs_ = std::make_shared<test::FakeHostRoceVerbs>();
    SetHostRoceVerbsForTest(native_verbs_);
    ResetHcommVersionStub();
    SetSocStub("Ascend910B1", 0, 0, 9, 8);
    // TransferPool initialization loads device kernels, so MmpaStub must be ready before Create.
    mmpa_stub_ = std::make_shared<EngineSysApiStub>();
    mmpa_stub_->real_path_ok_ = true;
    mmpa_stub_->access_ok_ = true;
    // ResolveNotifyAddress loads libra; preload the stubs so this fixture does not depend on which cases ran before.
    hccp_proxy_test::EnsureLibRaStubLoaded();
    hixl_test::InstallSysApiHooks(mmpa_stub_);
    CreateHccnTool();
    const char *old_intra_roce_enable = std::getenv("HCCL_INTRA_ROCE_ENABLE");
    old_intra_roce_enable_ = (old_intra_roce_enable == nullptr) ? "" : old_intra_roce_enable;
    unsetenv("HCCL_INTRA_ROCE_ENABLE");

    const std::string kRoceHost = BuildHostRoceEndpoint("127.0.0.1");

    // options1: 1条 UB 链路 + RoCE
    options1[hixl::OPTION_LOCAL_COMM_RES] =
        AscendString(BuildLocalCommRes("superpod1_1", "1.3",
                                       {kRoceHost, BuildUbCtpEndpoint("000000000000000000000000c0a80463", "device",
                                                                      "000000000000000000000000c0a80563")})
                         .c_str());

    // options2: 不同 net_instance_id，UB + RoCE 顺序不同
    options2[hixl::OPTION_LOCAL_COMM_RES] = AscendString(
        BuildLocalCommRes(
            "superpod2_2", "1.3",
            {BuildUbCtpEndpoint("000000000000000000000000c0a80463", "device", "000000000000000000000000c0a80563"),
             kRoceHost})
            .c_str());

    // 与 options1 同 net_instance_id，UB endpoint 的 comm_id/dst_eid 互换，用于 UB 成对匹配（1条链路）
    options1_ub_pair[hixl::OPTION_LOCAL_COMM_RES] =
        AscendString(BuildLocalCommRes("superpod1_1", "1.3",
                                       {kRoceHost, BuildUbCtpEndpoint("000000000000000000000000c0a80563", "device",
                                                                      "000000000000000000000000c0a80463")})
                         .c_str());

    // 4 条 UB 链路（D2D/D2H/H2D/H2H）：2 device + 2 host placement
    options_4ub[hixl::OPTION_LOCAL_COMM_RES] = AscendString(
        BuildLocalCommRes(
            "superpod1_1", "1.3",
            {kRoceHost,
             BuildUbCtpEndpoint("000000000000000000000000c0a81001", "device", "000000000000000000000000c0a81002"),
             BuildUbCtpEndpoint("000000000000000000000000c0a81003", "device", "000000000000000000000000c0a81004"),
             BuildUbCtpEndpoint("000000000000000000000000c0a81005", "host", "000000000000000000000000c0a81006"),
             BuildUbCtpEndpoint("000000000000000000000000c0a81007", "host", "000000000000000000000000c0a81008")})
            .c_str());

    // 与 options_4ub 互补：comm_id/dst_eid 互换，placement 对应 D2D/D2H/H2D/H2H
    options_4ub_pair[hixl::OPTION_LOCAL_COMM_RES] = AscendString(
        BuildLocalCommRes(
            "superpod1_1", "1.3",
            {kRoceHost,
             BuildUbCtpEndpoint("000000000000000000000000c0a81002", "device", "000000000000000000000000c0a81001"),
             BuildUbCtpEndpoint("000000000000000000000000c0a81004", "host", "000000000000000000000000c0a81003"),
             BuildUbCtpEndpoint("000000000000000000000000c0a81006", "device", "000000000000000000000000c0a81005"),
             BuildUbCtpEndpoint("000000000000000000000000c0a81008", "host", "000000000000000000000000c0a81007")})
            .c_str());
  }

  void TearDown() override {
    SetHostRoceVerbsForTest(nullptr);
    llm::AclRuntimeStub::Reset();
    hixl_test::ResetSysApiHooks();
    for (const auto &path : temp_files_) {
      (void)remove(path.c_str());
    }
    if (had_path_) {
      setenv("PATH", old_path_.c_str(), 1);
    } else {
      unsetenv("PATH");
    }
    if (!hccn_tool_dir_.empty()) {
      (void)rmdir(hccn_tool_dir_.c_str());
    }
    if (old_intra_roce_enable_.empty()) {
      unsetenv("HCCL_INTRA_ROCE_ENABLE");
    } else {
      setenv("HCCL_INTRA_ROCE_ENABLE", old_intra_roce_enable_.c_str(), 1);
    }
    ResetHcommVersionStub();
  }

  void Register(HixlEngine &engine, int32_t *ptr, MemHandle &handle) {
    MemDesc mem{};
    mem.addr = reinterpret_cast<uintptr_t>(ptr);
    mem.len = sizeof(int32_t);
    EXPECT_EQ(engine.RegisterMem(mem, MEM_DEVICE, handle), SUCCESS);
  }

  void VerifyNativeRoceConfig(uint32_t tc, uint32_t sl) {
    ASSERT_FALSE(native_verbs_->created_configs.empty());
    for (const auto &config : native_verbs_->created_configs) {
      EXPECT_EQ(config.tc, tc);
      EXPECT_EQ(config.sl, sl);
    }
  }

  std::shared_ptr<llm::LogCaptureStub> SetupLogCapture(const std::vector<std::string> &patterns) {
    auto log_capture = std::make_shared<llm::LogCaptureStub>();
    for (const auto &pattern : patterns) {
      log_capture->AddCapturePattern(pattern);
    }
    log_capture->SetLevelInfo();
    llm::SlogStub::SetInstance(log_capture);
    return log_capture;
  }

  void VerifyLogCapture(const std::shared_ptr<llm::LogCaptureStub> &log_capture,
                        const std::vector<std::string> &patterns) {
    EXPECT_TRUE(log_capture->WaitForAllPatternsCaptured(kCaptureLogTimeoutMs));
    for (const auto &pattern : patterns) {
      EXPECT_TRUE(log_capture->IsPatternCaptured(pattern)) << "Log pattern capture failed: " << pattern;
    }
    llm::SlogStub::SetInstance(nullptr);
  }

  void InitializeAndConnectEngines(HixlEngine &engine1, const std::map<AscendString, AscendString> &opts1,
                                   HixlEngine &engine2, const std::map<AscendString, AscendString> &opts2) {
    CreateAndInitEngine(engine1, opts1);
    CreateAndInitEngine(engine2, opts2);
    EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);
  }

  // same_instance: true → 同 net_instance_id → UB transport; false → 不同 → Direct transport
  void InitAutoConnectEngines(HixlEngine &engine1, HixlEngine &engine2, int32_t &src, int32_t &dst, MemHandle &handle1,
                              MemHandle &handle2, bool same_instance = false) {
    std::map<AscendString, AscendString> auto_connect_options = options1;
    auto_connect_options[hixl::OPTION_AUTO_CONNECT] = "1";
    CreateAndInitEngine(engine1, auto_connect_options);
    CreateAndInitEngine(engine2, same_instance ? options1_ub_pair : options2);

    Register(engine1, &src, handle1);
    Register(engine2, &dst, handle2);
  }

  // 不开启 auto_connect，连接生命周期由用例显式管理（Connect/Disconnect）
  void InitEnginesWithRegisteredMem(HixlEngine &engine1, HixlEngine &engine2, int32_t &src, int32_t &dst,
                                    MemHandle &handle1, MemHandle &handle2, bool same_instance = false) {
    CreateAndInitEngine(engine1, options1);
    CreateAndInitEngine(engine2, same_instance ? options1_ub_pair : options2);

    Register(engine1, &src, handle1);
    Register(engine2, &dst, handle2);
  }

  // 触发首次 READ 传输以完成 auto-connect 内部建链，并验证传输结果
  TransferOpDesc TriggerAutoConnectReadTransfer(HixlEngine &engine, int32_t &src, const int32_t &dst) {
    TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
    EXPECT_EQ(engine.TransferSync("127.0.0.1:26300", READ, {desc}, kTimeOut), SUCCESS);
    EXPECT_EQ(src, 2);
    return desc;
  }

  void CreateAndInitEngine(HixlEngine &engine, const std::map<AscendString, AscendString> &opts) {
    HixlOptions parsed;
    EXPECT_EQ(HixlOptions::Parse(opts, parsed), SUCCESS);
    EXPECT_EQ(engine.Initialize(parsed), SUCCESS);
  }

  // A dialable "host:port" listen address for a named engine on this machine.
  std::string LocalListen(uint32_t port) {
    std::string ip;
    EXPECT_EQ(EngineMd::GetLocalHostIp(ip), SUCCESS);
    return (ip.find(':') == std::string::npos ? ip : "[" + ip + "]") + ":" + std::to_string(port);
  }

  // options2 with an explicit connect_config.listen_info.
  std::map<AscendString, AscendString> NamedListenOptions(const std::string &listen) {
    std::map<AscendString, AscendString> opts = options2;
    opts[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
        AscendString((std::string(R"({"connect_config.listen_info":")") + listen + R"("})").c_str());
    return opts;
  }

  TransferStatus WaitForTransferStatus(HixlEngine &engine, TransferReq req) {
    TransferStatus status = TransferStatus::WAITING;
    for (int32_t i = 0; i < kMaxRetryCount && status == TransferStatus::WAITING; i++) {
      engine.GetTransferStatus(req, status);
      std::this_thread::sleep_for(std::chrono::milliseconds(kInterval));
    }
    return status;
  }

  void TransferSyncTest(const std::string &addr1, const std::string &addr2, const std::string &connect_addr) {
    HixlEngine engine1(AscendString(addr1.c_str()));
    CreateAndInitEngine(engine1, options1);
    HixlEngine engine2(AscendString(addr2.c_str()));
    CreateAndInitEngine(engine2, options2);

    int32_t num1 = 1;
    MemHandle handle1 = nullptr;
    Register(engine1, &num1, handle1);

    int32_t num2 = 2;
    MemHandle handle2 = nullptr;
    Register(engine2, &num2, handle2);

    AscendString remote(connect_addr.c_str());
    EXPECT_EQ(engine1.Connect(remote, kTimeOut), SUCCESS);
    TransferOpDesc desc{reinterpret_cast<uintptr_t>(&num1), reinterpret_cast<uintptr_t>(&num2), sizeof(int32_t)};
    EXPECT_EQ(engine1.TransferSync(remote, READ, {desc}, kTimeOut), SUCCESS);
    EXPECT_EQ(num1, 2);
    num1 = 1;
    EXPECT_EQ(engine1.TransferSync(remote, WRITE, {desc}, kTimeOut), SUCCESS);
    EXPECT_EQ(num2, 1);

    EXPECT_EQ(engine1.Disconnect(remote, kTimeOut), SUCCESS);
    EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
    EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
    engine1.Finalize();
    engine2.Finalize();
  }

  void CleanupEngines(HixlEngine &engine1, HixlEngine &engine2) {
    engine1.Disconnect();
    engine1.Finalize();
    engine2.Disconnect();
    engine2.Finalize();
  }

  std::vector<EndpointConfig> InitEngineAndGetEndpoints(HixlEngine &engine, const std::string &local_comm_res) {
    CreateAndInitEngine(engine, BuildOptions(local_comm_res));
    return engine.endpoint_list_;
  }

  std::shared_ptr<MockEngineAclRuntimeStub> acl_stub_;

  void SetSocStub(const std::string &soc_name, int32_t device_id, int32_t phy_device_id, int64_t super_device_id,
                  int64_t super_pod_id) {
    acl_stub_ = endpoint_test::CreateAclRuntimeStub(soc_name, device_id, phy_device_id, super_device_id, super_pod_id);
    llm::AclRuntimeStub::SetInstance(acl_stub_);
  }

  std::map<AscendString, AscendString> BuildOptions(const std::string &local_comm_res) {
    std::map<AscendString, AscendString> options;
    options[adxl::OPTION_LOCAL_COMM_RES] = AscendString(local_comm_res.c_str());
    return options;
  }

  void SetHccnConfContent(const std::string &content) {
    const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_engine_ut_XXXXXX", content);
    ASSERT_FALSE(file_path.empty());
    temp_files_.emplace_back(file_path);
    mmpa_stub_->real_path_ok_ = true;
    mmpa_stub_->access_ok_ = true;
    mmpa_stub_->fake_real_path_ = file_path;
  }

  void CreateHccnTool() {
    char dir_template[] = "/tmp/hixl_engine_hccn_tool_XXXXXX";
    char *temp_dir = mkdtemp(dir_template);
    ASSERT_NE(temp_dir, nullptr);
    hccn_tool_dir_ = temp_dir;
    const std::string tool_path = hccn_tool_dir_ + "/hccn_tool";
    std::ofstream tool(tool_path);
    ASSERT_TRUE(tool.is_open());
    tool << "#!/bin/sh\necho \"link status: UP\"\n";
    tool.close();
    ASSERT_EQ(chmod(tool_path.c_str(), 0755), 0);
    temp_files_.emplace_back(tool_path);

    const char *old_path = std::getenv("PATH");
    had_path_ = old_path != nullptr;
    old_path_ = had_path_ ? old_path : "";
    const std::string test_path = had_path_ ? hccn_tool_dir_ + ":" + old_path_ : hccn_tool_dir_;
    setenv("PATH", test_path.c_str(), 1);
  }

  std::shared_ptr<MockEngineMmpaStub> mmpa_stub_;
  std::vector<std::string> temp_files_;
  std::string old_intra_roce_enable_;
  std::string hccn_tool_dir_;
  std::string old_path_;
  bool had_path_ = false;
};

}  // namespace hixl_engine_test

}  // namespace hixl

#endif  // CANN_HIXL_TESTS_ENGINE_HIXL_ENGINE_TEST_HELPERS_H_
