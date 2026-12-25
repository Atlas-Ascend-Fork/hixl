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
 * @file endpoint_generator_test_helpers.h
 * @brief EndpointGenerator 各测试文件共用的桩、常量与夹具基类
 */

#ifndef CANN_HIXL_TESTS_ENGINE_ENDPOINT_GENERATOR_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_ENGINE_ENDPOINT_GENERATOR_TEST_HELPERS_H_

#include <gtest/gtest.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <vector>
#include "engine/endpoint_test_utils.h"
#include "engine/test_mmpa_utils.h"
#include "depends/dcmi/src/dcmi_stub.h"
#include "depends/ibverbs/src/ibverbs_stub.h"
#define private public
#include "engine/endpoint_generator/endpoint_generator.h"
#undef private

namespace hixl {

namespace endpoint_generator_test {

using MockLocCommResMmpaStub = test::TestMmpaStub;

using MockLocCommResAclRuntimeStub = endpoint_test::MockAclRuntimeStub;

inline constexpr const char kHccnToolPath[] = "/usr/local/Ascend/driver/tools/hccn_tool";

inline constexpr const char kEmptyPathDir[] = "/tmp/loc_comm_res_empty_path";

inline constexpr const char kHixlLocalCommResJson[] =
    R"({"version":"1.3","net_instance_id":"hixl_sp","endpoint_list":[)"
    R"({"protocol":"roce","comm_id":"127.0.0.1","placement":"host"}]})";

class UboeMmpaStub : public test::TestMmpaStub {
 public:
  INT32 Access(const CHAR *path_name) override {
    std::string path_str(path_name);
    if (path_str == kHccnToolPath) {
      return EN_ERROR;
    }
    return test::TestMmpaStub::Access(path_name);
  }
};

inline std::string CreateExecutableScript(const std::string &name, const std::string &content) {
  std::string path = "/tmp/" + name;
  std::ofstream ofs(path);
  EXPECT_TRUE(ofs.is_open());
  ofs << content;
  ofs.close();
  chmod(path.c_str(), 0755);
  return path;
}

inline void SetUbgProtocolDescOption(std::map<AscendString, AscendString> &options) {
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"(
    {
      "comm_resource_config.protocol_desc": ["ub_rtp:device"]
    }
  )";
}

inline void SetupDefaultUbgDcmiDefaults() {
  DcmiStubSetInitRet(0);
  DcmiStubSetMainboardId(0x3, 0);
  DcmiStubSetLogicId(0, 0);
  DcmiStubSetUrmaDeviceCnt(1, 0);
  DcmiStubSetSuperPodId(0, 0);
  DcmiStubSetEidCount(1);
  DcmiStubSetEnableUbgEid(true);
}

inline std::string GetEngineTestDataDir() {
#ifdef HIXL_TEST_SRC_DIR
  return std::string(HIXL_TEST_SRC_DIR) + "/engine/";
#else
  return "./";
#endif
}

inline void ResetEndpointGeneratorDcmiStub() {
  DcmiStubSetInitRet(0);
  DcmiStubSetMainboardId(0x3, 0);
  DcmiStubSetLogicId(0, 0);
  DcmiStubSetUrmaDeviceCnt(1, 0);
  DcmiStubSetSuperPodId(0, 0);
  DcmiStubSetEidCount(2);
  DcmiStubSetMeshDieId(-1);
  DcmiStubSetEnableUbgEid(false);
}

class EndpointGeneratorUTest : public ::testing::Test {
 protected:
  void SetUp() override {
    acl_stub_ = endpoint_test::CreateAclRuntimeStub("Ascend910_9391", 0, 3, 0, 8);
    llm::AclRuntimeStub::SetInstance(acl_stub_);

    mmpa_stub_ = std::make_shared<UboeMmpaStub>();
    hixl_test::InstallSysApiHooks(mmpa_stub_);

    IbverbsStubReset();
    const char *old_path = std::getenv("PATH");
    old_path_ = (old_path == nullptr) ? "" : old_path;
    (void)CreateExecutableScript("hccn_tool", "#!/bin/sh\necho \"link status: UP\"\n");
    const std::string test_path = old_path_.empty() ? "/tmp" : "/tmp:" + old_path_;
    setenv("PATH", test_path.c_str(), 1);
    old_intra_roce_enable_ = std::getenv("HCCL_INTRA_ROCE_ENABLE");
    unsetenv("HCCL_INTRA_ROCE_ENABLE");
  }

  void TearDown() override {
    llm::AclRuntimeStub::Reset();
    hixl_test::ResetSysApiHooks();
    IbverbsStubReset();
    DcmiStubSetEnableUbgEid(false);

    if (!old_path_.empty()) {
      setenv("PATH", old_path_.c_str(), 1);
    }
    if (old_intra_roce_enable_ != nullptr) {
      setenv("HCCL_INTRA_ROCE_ENABLE", old_intra_roce_enable_, 1);
    } else {
      unsetenv("HCCL_INTRA_ROCE_ENABLE");
    }
    (void)remove("/tmp/hccn_tool");
  }

  std::shared_ptr<MockLocCommResAclRuntimeStub> acl_stub_;
  std::shared_ptr<MockLocCommResMmpaStub> mmpa_stub_;
  std::string old_path_;
  const char *old_intra_roce_enable_ = nullptr;

  void CallBuildEndpointList(const std::map<AscendString, AscendString> &options, const std::string &local_addr,
                             std::string &local_comm_res, std::vector<EndpointConfig> &endpoint_list) {
    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);
    EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, local_addr, local_comm_res, endpoint_list), SUCCESS);
  }

  std::string BuildSingleEndpointLocalCommRes(const std::string &net_instance_id, const std::string &protocol,
                                              const std::string &comm_id, const std::string &placement) {
    return std::string(R"({"version":"1.3","net_instance_id":")") + net_instance_id +
           R"(","endpoint_list":[{"protocol":")" + protocol + R"(","comm_id":")" + comm_id + R"(","placement":")" +
           placement + R"("}]})";
  }

  Status BuildEndpointListFromLocalCommRes(std::string &local_comm_res, std::vector<EndpointConfig> &endpoint_list) {
    std::map<AscendString, AscendString> options;
    options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(local_comm_res.c_str());

    HixlOptions parsed;
    const Status parse_status = HixlOptions::Parse(options, parsed);
    if (parse_status != SUCCESS) {
      return parse_status;
    }
    return EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list);
  }

  void ExpectAutoGenerateRejectedWithoutDevice(const std::map<AscendString, AscendString> &options) {
    acl_stub_->device_count_ = 0;

    HixlOptions parsed;
    ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);

    std::string local_comm_res;
    std::vector<EndpointConfig> endpoint_list;
    EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
              PARAM_INVALID);
    EXPECT_EQ(acl_stub_->get_device_count_calls_, 1);
    EXPECT_EQ(acl_stub_->get_soc_name_calls_, 0);
    EXPECT_EQ(acl_stub_->get_device_calls_, 0);
    EXPECT_EQ(acl_stub_->get_phy_dev_calls_, 0);
  }
};

}  // namespace endpoint_generator_test

}  // namespace hixl

#endif  // CANN_HIXL_TESTS_ENGINE_ENDPOINT_GENERATOR_TEST_HELPERS_H_
