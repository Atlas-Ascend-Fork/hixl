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
 * @file hixl_options_validation_unittest.cc
 * @brief HixlOptions 选项校验、QoS 与文件路径配置用例
 */

#include <cstdint>
#include <map>
#include <string>
#include <unordered_set>
#include <sys/stat.h>
#include <unistd.h>

#include "engine/hixl_options_test_helpers.h"
#include "test_mmpa_utils.h"

namespace hixl {

using namespace hixl_options_test;

TEST_F(HixlOptionsUTest, ParseUbMemCapacityOutOfRange) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"max_capacity":"2048"}})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseUbMemStartAddressOutOfRange) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"start_address":"1025"}})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseUbMemTaskStreamNumOutOfRange) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"fabric_memory":{"task_stream_num":"16"}})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, CheckSupportedOptionsAllSupported) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "132";
  options[hixl::OPTION_LOCAL_COMM_RES] = "{}";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  std::unordered_set<std::string> whitelist = {hixl::OPTION_RDMA_TRAFFIC_CLASS, hixl::OPTION_LOCAL_COMM_RES};
  EXPECT_EQ(result.CheckSupportedOptions(whitelist), SUCCESS);
}

TEST_F(HixlOptionsUTest, CheckSupportedOptionsUnsupported) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "132";
  options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  std::unordered_set<std::string> whitelist = {hixl::OPTION_RDMA_TRAFFIC_CLASS};
  EXPECT_EQ(result.CheckSupportedOptions(whitelist), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, CheckSupportedOptionsEmpty) {
  std::map<AscendString, AscendString> options;
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  std::unordered_set<std::string> whitelist = {hixl::OPTION_RDMA_TRAFFIC_CLASS};
  EXPECT_EQ(result.CheckSupportedOptions(whitelist), SUCCESS);
}

TEST_F(HixlOptionsUTest, RawOptionsPreserved) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "132";
  options[hixl::OPTION_LOCAL_COMM_RES] = "test_value";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_EQ(result.RawOptions().size(), 2U);
  EXPECT_EQ(result.RawOptions().at(hixl::OPTION_RDMA_TRAFFIC_CLASS).GetString(), std::string("132"));
}

TEST_F(HixlOptionsUTest, ParseConfigQosMin) {
  std::map<ge::AscendString, ge::AscendString> options;
  std::string json_str = R"({"comm_resource_config.qos": 0})";
  options[ge::AscendString(hixl::OPTION_GLOBAL_RESOURCE_CONFIG)] = ge::AscendString(json_str.c_str());

  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(static_cast<uint32_t>(result.GlobalResourceCfg()->comm_resource_config.qos.value()), 0U);
}

TEST_F(HixlOptionsUTest, ParseConfigQosMax) {
  std::map<ge::AscendString, ge::AscendString> options;
  std::string json_str = R"({"comm_resource_config.qos": 7})";
  options[ge::AscendString(hixl::OPTION_GLOBAL_RESOURCE_CONFIG)] = ge::AscendString(json_str.c_str());

  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_TRUE(result.GlobalResourceCfg().has_value());
  EXPECT_EQ(static_cast<uint32_t>(result.GlobalResourceCfg()->comm_resource_config.qos.value()), 7U);
}

TEST_F(HixlOptionsUTest, ParseConfigQosInValidMin) {
  std::map<ge::AscendString, ge::AscendString> options;
  std::string json_str = R"({"comm_resource_config.qos": -1})";
  options[ge::AscendString(hixl::OPTION_GLOBAL_RESOURCE_CONFIG)] = ge::AscendString(json_str.c_str());

  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseConfigQosInValidMax) {
  std::map<ge::AscendString, ge::AscendString> options;
  std::string json_str = R"({"comm_resource_config.qos": 8})";
  options[ge::AscendString(hixl::OPTION_GLOBAL_RESOURCE_CONFIG)] = ge::AscendString(json_str.c_str());

  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseConfigQosInValidInt8) {
  std::map<ge::AscendString, ge::AscendString> options;
  std::string json_str = R"({"comm_resource_config.qos": 8888})";
  options[ge::AscendString(hixl::OPTION_GLOBAL_RESOURCE_CONFIG)] = ge::AscendString(json_str.c_str());

  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseConfigQosInValidPartString) {
  std::map<ge::AscendString, ge::AscendString> options;
  std::string json_str = R"({"comm_resource_config.qos": "0invalid"})";
  options[ge::AscendString(hixl::OPTION_GLOBAL_RESOURCE_CONFIG)] = ge::AscendString(json_str.c_str());

  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseConfigQosInValidAllString) {
  std::map<ge::AscendString, ge::AscendString> options;
  std::string json_str = R"({"comm_resource_config.qos": "invalid"})";
  options[ge::AscendString(hixl::OPTION_GLOBAL_RESOURCE_CONFIG)] = ge::AscendString(json_str.c_str());

  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseLocalCommResFromFilePath) {
  const std::string content = R"({"version":"1.3","net_instance_id":"from_file"})";
  const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_lcr_XXXXXX", content);
  ASSERT_FALSE(file_path.empty());

  const std::string grc = std::string(R"({"local_comm_res_path":")") + file_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.LocalCommRes().has_value());
  EXPECT_EQ(*result.LocalCommRes(), content);
  ASSERT_TRUE(result.GlobalResourceCfg().has_value());
  ASSERT_TRUE(result.GlobalResourceCfg()->local_comm_res_path.has_value());
  EXPECT_EQ(*result.GlobalResourceCfg()->local_comm_res_path, file_path);
  unlink(file_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseLocalCommResOptionTakesPrecedenceOverFilePath) {
  const std::string option_content = R"({"version":"1.3","net_instance_id":"from_option"})";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = AscendString(option_content.c_str());
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"local_comm_res_path":"/tmp/hixl_lcr_ignored.json"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.LocalCommRes().has_value());
  EXPECT_EQ(*result.LocalCommRes(), option_content);
}

TEST_F(HixlOptionsUTest, ParseEmptyLocalCommResOptionFromFilePath) {
  const std::string content = R"({"version":"1.3","net_instance_id":"from_file"})";
  const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_lcr_XXXXXX", content);
  ASSERT_FALSE(file_path.empty());

  const std::string grc = std::string(R"({"local_comm_res_path":")") + file_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = "";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.LocalCommRes().has_value());
  EXPECT_EQ(*result.LocalCommRes(), content);
  unlink(file_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseAdxlLocalCommResOptionTakesPrecedenceOverFilePath) {
  const std::string option_content = R"({"version":"1.3","net_instance_id":"from_adxl_option"})";
  std::map<AscendString, AscendString> options;
  options[adxl::OPTION_LOCAL_COMM_RES] = AscendString(option_content.c_str());
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"local_comm_res_path":"/tmp/hixl_lcr_ignored.json"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.LocalCommRes().has_value());
  EXPECT_EQ(*result.LocalCommRes(), option_content);
}

TEST_F(HixlOptionsUTest, ParseLocalCommResFilePathNotExistInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"local_comm_res_path":"/tmp/hixl_lcr_not_exist_12345.json"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseLocalCommResFilePathEmptyInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"local_comm_res_path":""})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathSuccess) {
  const std::string content = R"({"version":"2.0","peer_count":8,"edge_list":[{}]})";
  const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_topo_XXXXXX", content);
  ASSERT_FALSE(file_path.empty());

  const std::string grc = std::string(R"({"topo_file_path":")") + file_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.TopoFilePath().has_value());
  EXPECT_EQ(*result.TopoFilePath(), file_path);
  unlink(file_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathMissingIsUnset) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.listen_port":26666})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_FALSE(result.TopoFilePath().has_value());
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathEmptyIsUnset) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"topo_file_path":""})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_FALSE(result.TopoFilePath().has_value());
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathTypeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"topo_file_path":123})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathNotExistInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"topo_file_path":"/tmp/hixl_topo_not_exist_12345.json"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathDirectoryInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"topo_file_path":"/tmp"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathFifoInvalid) {
  const std::string fifo_path = test::CreateTempFileWithContent("/tmp/hixl_topo_fifo_XXXXXX", "");
  ASSERT_FALSE(fifo_path.empty());
  ASSERT_EQ(unlink(fifo_path.c_str()), 0);
  ASSERT_EQ(mkfifo(fifo_path.c_str(), S_IRUSR | S_IWUSR), 0);

  const std::string grc = std::string(R"({"topo_file_path":")") + fifo_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
  unlink(fifo_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathEmptyFileInvalid) {
  const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_topo_empty_XXXXXX", "");
  ASSERT_FALSE(file_path.empty());

  const std::string grc = std::string(R"({"topo_file_path":")") + file_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
  unlink(file_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathOversizedFileInvalid) {
  constexpr off_t kOversizedFileSize = 1024U * 1024U + 1U;
  const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_topo_large_XXXXXX", "");
  ASSERT_FALSE(file_path.empty());
  ASSERT_EQ(truncate(file_path.c_str(), kOversizedFileSize), 0);

  const std::string grc = std::string(R"({"topo_file_path":")") + file_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
  unlink(file_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathSkippedWhenEndpointListProvided) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] =
      R"({"version":"1.3","net_instance_id":"superpod_0","endpoint_list":[{"protocol":"ub_ctp","comm_id":"eid0","placement":"device"}]})";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"topo_file_path":"/tmp/hixl_topo_not_exist_skip.json"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.TopoFilePath().has_value());
  EXPECT_EQ(*result.TopoFilePath(), "/tmp/hixl_topo_not_exist_skip.json");
}

TEST_F(HixlOptionsUTest, ParseNicTopoPathSuccess) {
  const std::string content = R"({"npu:0":[["mlx0"],[]]})";
  const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_nic_topo_XXXXXX", content);
  ASSERT_FALSE(file_path.empty());

  const std::string grc = std::string(R"({"comm_resource_config.nic_topo_path":")") + file_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.NicTopoPath().has_value());
  EXPECT_EQ(*result.NicTopoPath(), file_path);
  unlink(file_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseNicTopoPathEmptyIsUnset) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"comm_resource_config.nic_topo_path":""})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  EXPECT_FALSE(result.NicTopoPath().has_value());
}

TEST_F(HixlOptionsUTest, ParseNicTopoPathNotExistInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"comm_resource_config.nic_topo_path":"/tmp/hixl_nic_topo_not_exist_12345.json"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseNicTopoPathDoesNotCheckJsonContent) {
  const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_nic_topo_XXXXXX", "not-json");
  ASSERT_FALSE(file_path.empty());
  const std::string grc = std::string(R"({"comm_resource_config.nic_topo_path":")") + file_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.NicTopoPath().has_value());
  EXPECT_EQ(*result.NicTopoPath(), file_path);
  unlink(file_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseNicTopoPathSkippedWhenEndpointListProvided) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] =
      R"({"version":"1.3","net_instance_id":"superpod_0","endpoint_list":[{"protocol":"ub_ctp","comm_id":"eid0","placement":"device"}]})";
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"comm_resource_config.nic_topo_path":"/tmp/hixl_nic_topo_not_exist_skip.json"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.NicTopoPath().has_value());
  EXPECT_EQ(*result.NicTopoPath(), "/tmp/hixl_nic_topo_not_exist_skip.json");
}

TEST_F(HixlOptionsUTest, ParseTopoFilePathSkippedWhenEndpointListProvidedViaFile) {
  const std::string lcr =
      R"({"version":"1.3","net_instance_id":"superpod_0","endpoint_list":[{"protocol":"ub_ctp","comm_id":"eid0","placement":"device"}]})";
  const std::string lcr_path = test::CreateTempFileWithContent("/tmp/hixl_lcr_XXXXXX", lcr);
  ASSERT_FALSE(lcr_path.empty());

  const std::string grc = std::string(R"({"local_comm_res_path":")") + lcr_path +
                          R"(","topo_file_path":"/tmp/hixl_topo_not_exist_skip.json"})";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), SUCCESS);
  ASSERT_TRUE(result.TopoFilePath().has_value());
  EXPECT_EQ(*result.TopoFilePath(), "/tmp/hixl_topo_not_exist_skip.json");
  ASSERT_TRUE(result.LocalCommRes().has_value());
  EXPECT_EQ(*result.LocalCommRes(), lcr);
  unlink(lcr_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseLocalCommResFilePathTypeInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"local_comm_res_path":123})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseLocalCommResDirectoryPathInvalid) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"local_comm_res_path":"/tmp"})";
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
}

TEST_F(HixlOptionsUTest, ParseLocalCommResFifoPathInvalid) {
  const std::string fifo_path = test::CreateTempFileWithContent("/tmp/hixl_lcr_fifo_XXXXXX", "");
  ASSERT_FALSE(fifo_path.empty());
  ASSERT_EQ(unlink(fifo_path.c_str()), 0);
  ASSERT_EQ(mkfifo(fifo_path.c_str(), S_IRUSR | S_IWUSR), 0);

  const std::string grc = std::string(R"({"local_comm_res_path":")") + fifo_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
  unlink(fifo_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseLocalCommResEmptyFileInvalid) {
  const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_lcr_empty_XXXXXX", "");
  ASSERT_FALSE(file_path.empty());

  const std::string grc = std::string(R"({"local_comm_res_path":")") + file_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
  unlink(file_path.c_str());
}

TEST_F(HixlOptionsUTest, ParseLocalCommResOversizedFileInvalid) {
  constexpr off_t kOversizedFileSize = 1024U * 1024U + 1U;
  const std::string file_path = test::CreateTempFileWithContent("/tmp/hixl_lcr_large_XXXXXX", "");
  ASSERT_FALSE(file_path.empty());
  ASSERT_EQ(truncate(file_path.c_str(), kOversizedFileSize), 0);

  const std::string grc = std::string(R"({"local_comm_res_path":")") + file_path + "\"}";
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = AscendString(grc.c_str());
  HixlOptions result;
  EXPECT_EQ(HixlOptions::Parse(options, result), PARAM_INVALID);
  unlink(file_path.c_str());
}

}  // namespace hixl
