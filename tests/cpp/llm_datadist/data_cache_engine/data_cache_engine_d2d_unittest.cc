/**
 * Copyright (c) 2025 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

/**
 * @file data_cache_engine_d2d_unittest.cc
 * @brief DataCacheEngine 设备之间的拉取与传输用例
 */

#include <vector>
#include <cstdint>
#include <utility>
#include <memory>
#include <algorithm>
#include <numeric>
#include <gtest/gtest.h>
#define private public
#undef private
#include "data_cache_engine/data_cache_engine_test_helpers.h"

namespace llm {

using namespace data_cache_engine_test;

namespace {
class BatchPutLengthRecorder : public HcclApiStub {
 public:
  HcclResult HcclBatchPut(HcclComm comm, uint32_t remoteRank, HcclOneSideOpDesc *desc, uint32_t descNum,
                          aclrtStream stream) override {
    (void)comm;
    (void)remoteRank;
    (void)stream;
    counts.clear();
    for (uint32_t i = 0U; i < descNum; ++i) {
      counts.emplace_back(desc[i].count);
    }
    return HCCL_SUCCESS;
  }

  std::vector<uint64_t> counts;
};
class MockRuntime : public llm::AclRuntimeStub {
 public:
  aclError aclrtSynchronizeStreamWithTimeout(aclrtStream stm, int32_t timeout) override {
    return count_++ == 1 ? ACL_ERROR_RT_STREAM_SYNC_TIMEOUT : ACL_SUCCESS;
  }

  int32_t count_ = 0;
};
}  // namespace

TEST_F(DataCacheEngineTest, PullCache_D2D_C2C) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {4, 128};

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.batch_index = 1;

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  std::vector<int32_t> pull_result(4 * 128);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2D_C2C_with_layer_range) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {4, 128};

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.batch_index = 1;
  pull_cache_param.src_tensor_indices = {0, 1, 2, 3};
  pull_cache_param.dst_tensor_indices = {0, 1, 2, 3};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  std::vector<int32_t> pull_result(4 * 128);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2D_C2C_with_out_of_range_source_layer_range) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 4;
  src_cache_desc.shape = {1, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {4, 128};

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.batch_index = 1;
  pull_cache_param.src_tensor_indices = {8, 9, 10, 11};
  pull_cache_param.dst_tensor_indices = {0, 1, 2, 3};

  DataCacheEngineTestRunner test_runner(100 * 1024 * 1024, false, true);
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, TransferCache_D2D_C2C) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {4, 128};

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.batch_index = 1;

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  const auto &src_cache = test_runner.GetSrcCache();
  const auto &dst_cache = test_runner.GetDstCache();
  llm::TransferCacheConfig transfer_cache_config{};
  transfer_cache_config.src_cache_id = src_cache.cache_id;
  transfer_cache_config.layer_index = 0;
  uint64_t layer_index = 2U;
  transfer_cache_config.dst_addrs =
      std::vector<uintptr_t>(dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2,
                             dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2 + 2);
  llm::TransferBlockConfig transfer_block_config{};
  ASSERT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::SUCCESS);

  std::vector<int32_t> pull_result(4 * 128);
  test_runner.GetTransferCacheData(transfer_cache_config, pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2D_B2B) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);

  std::vector<int32_t> pull_result(128 * 128);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2D_B2B_BatchGet) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9};

  DataCacheEngineTestRunner test_runner(2 * 1024 * 1024, false, true);
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);

  llm::AclRuntimeStub::SetInstance(std::make_shared<MockRuntime>());
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_TIMEOUT);
  llm::AclRuntimeStub::Reset();
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  std::vector<int32_t> pull_result(128 * 128);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2D_B2B_CheckFailed) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;
  dst_cache_desc.shape = {64, 128};

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 127, 128};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 62, 63};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6, 127};
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 63, 64};
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9, 63, 62};
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, PullCache_D2D_B2B_over_1024_task) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 1;
  src_cache_desc.shape = {2048, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  std::vector<uint64_t> block_table(1024);
  std::iota(block_table.begin(), block_table.end(), 0);
  std::reverse(block_table.begin(), block_table.end());

  pull_cache_param.prompt_blocks = block_table;
  pull_cache_param.decoder_blocks = block_table;

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);

  std::vector<int32_t> pull_result(2048 * 128);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, TransferCache_D2D_B2B_over_1024_task) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 2;
  src_cache_desc.shape = {2048, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  std::vector<uint64_t> block_table(1024);
  std::iota(block_table.begin(), block_table.end(), 0);
  std::reverse(block_table.begin(), block_table.end());

  pull_cache_param.prompt_blocks = block_table;
  pull_cache_param.decoder_blocks = block_table;

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);

  const auto &src_cache = test_runner.GetSrcCache();
  const auto &dst_cache = test_runner.GetDstCache();
  llm::TransferCacheConfig transfer_cache_config{};
  transfer_cache_config.src_cache_id = src_cache.cache_id;
  transfer_cache_config.layer_index = 0;
  uint64_t layer_index = 0U;
  transfer_cache_config.dst_addrs =
      std::vector<uintptr_t>(dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2,
                             dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2 + 2);
  llm::TransferBlockConfig transfer_block_config{};
  transfer_block_config.src_blocks = block_table;
  transfer_block_config.dst_blocks = block_table;
  ASSERT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::SUCCESS);

  std::vector<int32_t> pull_result(2048 * 128);
  test_runner.GetTransferCacheData(transfer_cache_config, pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2D_B2B_REG) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9};

  std::vector<CacheKey> src_cache_keys;
  CacheKey cache_key{};
  cache_key.req_id = UINT64_MAX;
  cache_key.model_id = 1;
  cache_key.is_allocate_blocks = true;
  src_cache_keys.emplace_back(cache_key);

  DataCacheEngineTestRunner test_runner;
  test_runner.SetRegisterDevMem(true);
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param, &src_cache_keys);

  std::vector<int32_t> pull_result(128 * 128);
  ASSERT_EQ(test_runner.Run(pull_cache_param, &cache_key), ge::SUCCESS);

  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2D_C2B) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  auto dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 2};
  dst_cache_desc.placement = 1;
  dst_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.decoder_blocks = {1, 3, 5, 7};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
  std::vector<int32_t> pull_result(64 * 2);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[8]);
  EXPECT_EQ(actual, (std::vector<int32_t>{0, 0, 1, 2, 0, 0, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullDataCache_D2D_C2B_with_remaider) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 7};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  auto dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 2};
  dst_cache_desc.placement = 1;
  dst_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.decoder_blocks = {1, 3, 5, 7};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
  std::vector<int32_t> pull_result(64 * 2);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[8]);
  EXPECT_EQ(actual, (std::vector<int32_t>{0, 0, 1, 2, 0, 0, 3, 4}));
}

TEST_F(DataCacheEngineTest, TransferDataCache_D2D_C2B_with_remaider) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 7};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  auto dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 2};
  dst_cache_desc.placement = 1;
  dst_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::PullCacheParam pull_cache_param{};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  const auto &src_cache = test_runner.GetSrcCache();
  const auto &dst_cache = test_runner.GetDstCache();
  llm::TransferCacheConfig transfer_cache_config{};
  transfer_cache_config.src_cache_id = src_cache.cache_id;
  transfer_cache_config.layer_index = 0;
  uint64_t layer_index = 2U;
  transfer_cache_config.dst_addrs =
      std::vector<uintptr_t>(dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2,
                             dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2 + 2);
  llm::TransferBlockConfig transfer_block_config{};
  transfer_block_config.block_mem_size = 8;
  transfer_block_config.dst_blocks = {1, 3, 5, 7};
  ASSERT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::SUCCESS);

  std::vector<int32_t> pull_result(64 * 2);
  test_runner.GetTransferCacheData(transfer_cache_config, pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[8]);
  EXPECT_EQ(actual, (std::vector<int32_t>{0, 0, 1, 2, 0, 0, 3, 4}));
}

TEST_F(DataCacheEngineTest, TransferDataCache_D2D_C2B_with_batch_index) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {2, 7};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  auto dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 2};
  dst_cache_desc.placement = 1;
  dst_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::PullCacheParam pull_cache_param{};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  auto recorder = std::make_unique<BatchPutLengthRecorder>();
  auto *recorder_ptr = recorder.get();
  HcclApiStub::SetStub(std::move(recorder));

  const auto &src_cache = test_runner.GetSrcCache();
  const auto &dst_cache = test_runner.GetDstCache();
  llm::TransferCacheConfig transfer_cache_config{};
  transfer_cache_config.src_cache_id = src_cache.cache_id;
  transfer_cache_config.batch_index = 1;
  transfer_cache_config.layer_index = 0;
  uint64_t layer_index = 1U;
  transfer_cache_config.dst_addrs =
      std::vector<uintptr_t>(dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2,
                             dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2 + 2);
  llm::TransferBlockConfig transfer_block_config{};
  transfer_block_config.block_mem_size = 8;
  transfer_block_config.dst_blocks = {1, 3, 5, 7};
  ASSERT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::SUCCESS);

  EXPECT_EQ(recorder_ptr->counts, (std::vector<uint64_t>{8, 8, 8, 4, 8, 8, 8, 4}));
}

TEST_F(DataCacheEngineTest, TransferDataCache_D2D_C2B_RejectsBlockMemSizeAboveBatchStride) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 2;
  src_cache_desc.shape = {2, 2};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  auto dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 3};
  dst_cache_desc.placement = 1;
  dst_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::PullCacheParam pull_cache_param{};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  auto recorder = std::make_unique<BatchPutLengthRecorder>();
  auto *recorder_ptr = recorder.get();
  HcclApiStub::SetStub(std::move(recorder));

  const auto &src_cache = test_runner.GetSrcCache();
  const auto &dst_cache = test_runner.GetDstCache();
  llm::TransferCacheConfig transfer_cache_config{};
  transfer_cache_config.src_cache_id = src_cache.cache_id;
  transfer_cache_config.batch_index = 1;
  transfer_cache_config.layer_index = 0;
  transfer_cache_config.dst_addrs = dst_cache.per_device_tensor_addrs[0];
  llm::TransferBlockConfig transfer_block_config{};
  transfer_block_config.block_mem_size = 12;
  transfer_block_config.dst_blocks = {0};

  EXPECT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::LLM_PARAM_INVALID);
  EXPECT_TRUE(recorder_ptr->counts.empty());
}

TEST_F(DataCacheEngineTest, PullCache_D2D_C2C_ByKey) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = 128 * 4;
  pull_cache_param.batch_index = 1;

  DataCacheEngineTestRunner test_runner;
  std::vector<CacheKey> src_cache_keys;
  for (int32_t i = 0; i < 4; ++i) {
    src_cache_keys.emplace_back(MakeCacheKey(1000 + i, 1, UINT64_MAX));
  }
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param, &src_cache_keys);
  ASSERT_EQ(test_runner.Run(pull_cache_param, &src_cache_keys[1]), ge::SUCCESS);
  pull_cache_param.batch_index = 0;
  ASSERT_EQ(test_runner.Run(pull_cache_param, &src_cache_keys[2]), ge::SUCCESS);

  std::vector<int32_t> pull_result(2 * 128);
  test_runner.GetCacheData(pull_result);

  std::vector<int32_t> expected_value(2 * 128);
  std::iota(expected_value.begin(), expected_value.begin() + 128, 128 * 2 + 1);
  std::iota(expected_value.begin() + 128, expected_value.end(), 128 + 1);
  EXPECT_EQ(pull_result, expected_value);

  ASSERT_EQ(test_runner.Run(pull_cache_param, &src_cache_keys[1]), ge::LLM_KV_CACHE_NOT_EXIST);
  ASSERT_EQ(test_runner.Run(pull_cache_param, &src_cache_keys[2]), ge::LLM_KV_CACHE_NOT_EXIST);
}

TEST_F(DataCacheEngineTest, TransferCache_D2D_B2B_with_cache_key) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 2;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;
  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  DataCacheEngineTestRunner test_runner(2 * 1024 * 1024, false, true);
  llm::PullCacheParam pull_cache_param{};
  CacheKey cache_key{};
  cache_key.prompt_cluster_id = 0;
  cache_key.req_id = UINT64_MAX;
  cache_key.model_id = 0;
  std::vector<llm::CacheKey> dst_cache_keys{cache_key};
  test_runner.InitializeV2(src_cache_desc, dst_cache_desc, pull_cache_param, dst_cache_keys);

  const auto &src_cache = test_runner.GetSrcCache();
  const auto &dst_cache = test_runner.GetDstCache();
  llm::TransferCacheConfig transfer_cache_config{};
  transfer_cache_config.src_cache_id = src_cache.cache_id;
  auto layer_index = 0;
  transfer_cache_config.layer_index = layer_index;
  transfer_cache_config.type = 1U;
  transfer_cache_config.model_id_or_cache_id = 0;
  llm::TransferBlockConfig transfer_block_config{};
  transfer_block_config.src_blocks = {0};
  transfer_block_config.dst_blocks = {1};
  ASSERT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::SUCCESS);

  std::vector<int32_t> pull_result(128 * 128);
  llm::TransferCacheConfig ret_config{};
  ret_config.dst_addrs = std::vector<uintptr_t>(dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2,
                                                dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2 + 2);
  test_runner.GetTransferCacheData(ret_config, pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, TransferCache_D2D_B2B_with_cache_key_by_index) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 4;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;
  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  DataCacheEngineTestRunner test_runner(2 * 1024 * 1024, false, true);
  llm::PullCacheParam pull_cache_param{};
  std::vector<llm::CacheKey> dst_cache_keys{};
  test_runner.InitializeV2(src_cache_desc, dst_cache_desc, pull_cache_param, dst_cache_keys);

  const auto &src_cache = test_runner.GetSrcCache();
  const auto &dst_cache = test_runner.GetDstCache();
  llm::TransferCacheConfig transfer_cache_config{};
  transfer_cache_config.src_cache_id = src_cache.cache_id;
  auto layer_index = 0;
  transfer_cache_config.layer_index = layer_index;
  transfer_cache_config.type = 2U;
  transfer_cache_config.model_id_or_cache_id = dst_cache.cache_id;
  llm::TransferBlockConfig transfer_block_config{};
  transfer_block_config.src_blocks = {0};
  transfer_block_config.dst_blocks = {1};
  transfer_cache_config.dst_layer_index = 1;
  // set val
  auto dst_layer_k_tensor_addr_ptr = reinterpret_cast<int32_t *>(dst_cache.per_device_tensor_addrs[0][2]);
  for (int i = 0; i < 2 * 128; ++i) {
    *(dst_layer_k_tensor_addr_ptr + i) = 0;
  }
  ASSERT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::SUCCESS);

  std::vector<int32_t> pull_result(128 * 128);
  llm::TransferCacheConfig ret_config{};
  ret_config.dst_addrs = std::vector<uintptr_t>(dst_cache.per_device_tensor_addrs[0].begin() + 1 * 2,
                                                dst_cache.per_device_tensor_addrs[0].begin() + 1 * 2 + 2);
  test_runner.GetTransferCacheData(ret_config, pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
  std::vector<int32_t> actual1(&pull_result[0], &pull_result[4]);
  EXPECT_EQ(actual1, (std::vector<int32_t>{0, 0, 0, 0}));
}

TEST_F(DataCacheEngineTest, TransferCache_D2D_B2B_invalid_dst_layer_index) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 4;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;
  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  DataCacheEngineTestRunner test_runner(2 * 1024 * 1024, false, true);
  llm::PullCacheParam pull_cache_param{};
  std::vector<llm::CacheKey> dst_cache_keys{};
  test_runner.InitializeV2(src_cache_desc, dst_cache_desc, pull_cache_param, dst_cache_keys);

  const auto &src_cache = test_runner.GetSrcCache();
  const auto &dst_cache = test_runner.GetDstCache();
  llm::TransferCacheConfig transfer_cache_config{};
  transfer_cache_config.src_cache_id = src_cache.cache_id;
  auto layer_index = 0;
  transfer_cache_config.layer_index = layer_index;
  transfer_cache_config.type = 2U;
  transfer_cache_config.model_id_or_cache_id = dst_cache.cache_id;
  llm::TransferBlockConfig transfer_block_config{};
  transfer_block_config.src_blocks = {0};
  transfer_block_config.dst_blocks = {1};
  transfer_cache_config.dst_layer_index = 2;
  ASSERT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::LLM_PARAM_INVALID);
}

}  // namespace llm
