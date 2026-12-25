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
 * @file hixl_engine_netcfg_unittest.cc
 * @brief HixlEngine 网络参数（优先级、重试、传输数量上限）配置用例
 */

#include <cstdlib>
#include <map>
#include <string>
#include <gtest/gtest.h>

#define private public
#undef private
#include "engine/hixl_test_helpers.h"

#include "engine/hixl_engine/hixl_engine_test_helpers.h"

namespace hixl {

using namespace hixl_engine_test;

TEST_F(HixlEngineTest, TestParseTcAndSlWithValidValue) {
  std::string tc_log_pattern = "Set rdma traffic class to 128";
  std::string sl_log_pattern = "Set rdma service level to 5";
  std::string channel_desc_log_pattern = "[channel] ROCE attributes set, tc=128, sl=5";
  auto log_capture = SetupLogCapture({tc_log_pattern, sl_log_pattern, channel_desc_log_pattern});

  mmSetEnv("HCCL_RDMA_TC", "120", 1);
  mmSetEnv("HCCL_RDMA_SL", "3", 1);
  options1[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "128";
  options1[adxl::OPTION_RDMA_SERVICE_LEVEL] = "5";

  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);
  EXPECT_TRUE(native_verbs_->created_configs.empty());
  CleanupEngines(engine1, engine2);

  unsetenv("HCCL_RDMA_TC");
  unsetenv("HCCL_RDMA_SL");

  VerifyLogCapture(log_capture, {tc_log_pattern, sl_log_pattern, channel_desc_log_pattern});
}

TEST_F(HixlEngineTest, TestHcommPathPropagatesConfiguredRoceRetryAndKeepsUnsetDefault) {
  const std::string configured_log = "[channel] ROCE attributes set, tc=132, sl=4, retryCnt=4, retryInterval=15";
  auto log_capture = SetupLogCapture({configured_log});

  options1[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"roce_config.retry_cnt":4,"roce_config.timeout":15})";
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);
  EXPECT_TRUE(native_verbs_->created_configs.empty());
  CleanupEngines(engine1, engine2);

  VerifyLogCapture(log_capture, {configured_log});
}

TEST_F(HixlEngineTest, TestHostRoceAcceptsGlobalMaxTransferCount) {
  options1[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"transfer_config.max_transfer_count_per_batch":32766})";
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");

  InitializeAndConnectEngines(engine1, options1, engine2, options2);
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestLegacyHcommRejectsExplicitMaxTransferCountWhenCreatingClient) {
  SetHcommVersionNum(90199999);
  options1[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"transfer_config.max_transfer_count_per_batch":1024})";
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");

  CreateAndInitEngine(engine1, options1);
  CreateAndInitEngine(engine2, options2);
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), PARAM_INVALID);
  EXPECT_TRUE(engine1.client_manager_.IsEmpty());
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestNativeHostRoceExplicitMaxTransferCountDoesNotRequireHcomm) {
  SetHcommVersionNum(90199999);
  options1[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"roce_config.hixl_backend":true,"transfer_config.max_transfer_count_per_batch":1024})";
  options2[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"roce_config.hixl_backend":true})";
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");

  CreateAndInitEngine(engine1, options1);
  CreateAndInitEngine(engine2, options2);
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_FALSE(engine1.client_manager_.IsEmpty());
  EXPECT_FALSE(native_verbs_->created_configs.empty());
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestUrmaAcceptsGlobalMaxTransferCount) {
  options1[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"transfer_config.max_transfer_count_per_batch":32766})";
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");

  InitializeAndConnectEngines(engine1, options1, engine2, options1_ub_pair);
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestHccsAcceptsFixedQueueTransferCountLimit) {
  const std::string local_comm_res = BuildLocalCommRes("superpod1_1", "1.3", {BuildDeviceHccsEndpoint("5")});
  auto hccs_options = BuildOptions(local_comm_res);
  hccs_options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"transfer_config.max_transfer_count_per_batch":1920})";
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");

  InitializeAndConnectEngines(engine1, hccs_options, engine2, BuildOptions(local_comm_res));
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestHccsRejectsTransferCountAboveFixedQueueLimit) {
  const std::string local_comm_res = BuildLocalCommRes("superpod1_1", "1.3", {BuildDeviceHccsEndpoint("5")});
  auto hccs_options = BuildOptions(local_comm_res);
  hccs_options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"transfer_config.max_transfer_count_per_batch":1921})";
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");

  CreateAndInitEngine(engine1, hccs_options);
  CreateAndInitEngine(engine2, BuildOptions(local_comm_res));
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), PARAM_INVALID);
  EXPECT_TRUE(engine1.client_manager_.IsEmpty());
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestParseTcSlInvalidValue) {
  options1[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "-1";
  {
    HixlOptions parsed;
    EXPECT_EQ(HixlOptions::Parse(options1, parsed), PARAM_INVALID);
  }
  options1[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "256";
  {
    HixlOptions parsed;
    EXPECT_EQ(HixlOptions::Parse(options1, parsed), PARAM_INVALID);
  }
  options1[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "invalid";
  {
    HixlOptions parsed;
    EXPECT_EQ(HixlOptions::Parse(options1, parsed), PARAM_INVALID);
  }
  options2[hixl::OPTION_RDMA_SERVICE_LEVEL] = "8";
  {
    HixlOptions parsed;
    EXPECT_EQ(HixlOptions::Parse(options2, parsed), PARAM_INVALID);
  }
  options2[hixl::OPTION_RDMA_SERVICE_LEVEL] = "-1";
  {
    HixlOptions parsed;
    EXPECT_EQ(HixlOptions::Parse(options2, parsed), PARAM_INVALID);
  }
}

TEST_F(HixlEngineTest, TestParseTcAndSlWithEnv) {
  std::string tc_log_pattern = "Set rdma traffic class to 128";
  std::string sl_log_pattern = "Set rdma service level to 5";
  std::string channel_desc_log_pattern = "[channel] ROCE attributes set, tc=128, sl=5";
  auto log_capture = SetupLogCapture({tc_log_pattern, sl_log_pattern, channel_desc_log_pattern});

  mmSetEnv("HCCL_RDMA_TC", "128", 1);
  mmSetEnv("HCCL_RDMA_SL", "5", 1);

  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);
  EXPECT_TRUE(native_verbs_->created_configs.empty());
  CleanupEngines(engine1, engine2);

  unsetenv("HCCL_RDMA_TC");
  unsetenv("HCCL_RDMA_SL");

  VerifyLogCapture(log_capture, {tc_log_pattern, sl_log_pattern, channel_desc_log_pattern});
}

TEST_F(HixlEngineTest, TestParseTcAndSlWithDefault) {
  std::string channel_desc_log_pattern = "[channel] ROCE attributes set, tc=132, sl=4";
  auto log_capture = SetupLogCapture({channel_desc_log_pattern});

  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);
  EXPECT_TRUE(native_verbs_->created_configs.empty());
  CleanupEngines(engine1, engine2);

  VerifyLogCapture(log_capture, {channel_desc_log_pattern});
}

TEST_F(HixlEngineTest, TestNativeHostRoceParseTcAndSlWithValidValue) {
  options1[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "128";
  options1[adxl::OPTION_RDMA_SERVICE_LEVEL] = "5";
  options1[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"roce_config.hixl_backend":true})";
  options2[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"roce_config.hixl_backend":true})";

  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);
  VerifyNativeRoceConfig(128, 5);
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestNativeHostRoceParseTcAndSlWithDefault) {
  options1[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"roce_config.hixl_backend":true})";
  options2[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"roce_config.hixl_backend":true})";

  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);
  // With no explicit TC/SL, the engine supplies QoS 0; the backend maps it to SL 0 and DSCP 33.
  VerifyNativeRoceConfig(132, kQosDefault);
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestTcAndSlWithUb) {
  std::string channel_desc_log_pattern = "[channel] ROCE attributes set";
  auto log_capture = SetupLogCapture({channel_desc_log_pattern});

  std::map<AscendString, AscendString> options3;
  options3[hixl::OPTION_LOCAL_COMM_RES] = R"(
    {
        "net_instance_id": "superpod1_1",
        "endpoint_list": [
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000000000c0a80563",
                "placement": "device",
                "dst_eid": "000000000000000000000000c0a80463"
            }
        ],
        "version": "1.3"
    }
    )";
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options3);
  CleanupEngines(engine1, engine2);

  EXPECT_FALSE(log_capture->WaitForAllPatternsCaptured(kCaptureLogTimeoutMs));
  llm::SlogStub::SetInstance(nullptr);
}

}  // namespace hixl
