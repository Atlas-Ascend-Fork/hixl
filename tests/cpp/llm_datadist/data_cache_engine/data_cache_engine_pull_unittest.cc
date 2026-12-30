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
 * @file data_cache_engine_pull_unittest.cc
 * @brief DataCacheEngine 主机与设备之间的拉取与传输用例
 */

#include <chrono>
#include <limits>
#include <thread>
#include <vector>
#include <cstdint>
#include <cstddef>
#include <memory>
#include <algorithm>
#include <numeric>
#include <gtest/gtest.h>
#include <securec.h>
#include "data_transfer/d2h_data_transfer_job.h"
#include "data_transfer/data_transfer_client.h"
#define private public
#undef private
#include "data_cache_engine/data_cache_engine_test_helpers.h"

namespace llm {

using namespace data_cache_engine_test;

TEST_F(DataCacheEngineTest, PullCache_D2H_C2C) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.placement = 0;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.batch_index = 1;

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  std::vector<int32_t> pull_result(2 * 128);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2H_C2C_with_layer_range) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.placement = 0;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.batch_index = 1;
  pull_cache_param.src_tensor_indices = {0, 1, 2, 3};
  pull_cache_param.dst_tensor_indices = {0, 1, 2, 3};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  std::vector<int32_t> pull_result(2 * 128);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, TransferCache_D2H_C2C) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.placement = 0;

  llm::PullCacheParam pull_cache_param{};

  DataCacheEngineTestRunner test_runner(2 * 1024 * 1024, true);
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

  std::vector<int32_t> pull_result(2 * 128);
  test_runner.GetTransferCacheData(transfer_cache_config, pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2H_C2C_CheckFailed) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 64};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.placement = 0;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.batch_index = 1;
  pull_cache_param.size = 128 * 4 + 1;

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.size = -1;
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.size = 64 * 4;
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  pull_cache_param.batch_index = 2;
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, PullCache_D2H_B2B_CheckFailed) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 0;
  dst_cache_desc.shape = {64, 128};

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6, 128};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9, 63};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6, 127};
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9, 64};
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9, 63, 62};
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, PullCache_D2H_C2C_ByKey) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.placement = 0;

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
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  ASSERT_EQ(test_runner.Run(pull_cache_param, &src_cache_keys[2]), ge::SUCCESS);

  std::vector<int32_t> pull_result(2 * 128);
  test_runner.GetCacheData(pull_result);

  std::vector<int32_t> expected_value(2 * 128);
  std::iota(expected_value.begin(), expected_value.begin() + 128, 128 * 2 + 1);
  std::iota(expected_value.begin() + 128, expected_value.end(), 128 + 1);
  EXPECT_EQ(pull_result, expected_value);

  ASSERT_EQ(test_runner.Run(pull_cache_param, &src_cache_keys[1]), ge::LLM_KV_CACHE_NOT_EXIST);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  ASSERT_EQ(test_runner.Run(pull_cache_param, &src_cache_keys[2]), ge::LLM_KV_CACHE_NOT_EXIST);
}

TEST_F(DataCacheEngineTest, PullCache_D2H_B2B) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 0;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  std::vector<int32_t> pull_result(128 * 128);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2H_B2B_with_layer_range) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 4;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 0;
  dst_cache_desc.num_tensors = 8;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9};
  pull_cache_param.dst_tensor_indices = {0, 1, 2, 3};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  std::vector<int32_t> pull_result(128 * 128);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, TransferCache_D2H_B2B) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 0;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9};

  DataCacheEngineTestRunner test_runner(2 * 1024 * 1024, true);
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
  transfer_block_config.src_blocks = {0, 1, 4, 5, 6};
  transfer_block_config.dst_blocks = {1, 2, 4, 6, 9};
  ASSERT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::SUCCESS);

  std::vector<int32_t> pull_result(128 * 128);
  test_runner.GetTransferCacheData(transfer_cache_config, pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2H_B2B_BigBlock) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 1;
  src_cache_desc.shape = {1, 10L * 1024 * 1024};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 0;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks.resize(32);
  pull_cache_param.decoder_blocks.resize(32);

  DataCacheEngineTestRunner test_runner(100 * 1024 * 1024);
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
}

TEST_F(DataCacheEngineTest, PullCache_D2H_B2B_MoreBlocks) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 1;
  src_cache_desc.shape = {256, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 0;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks.resize(256);
  pull_cache_param.decoder_blocks.resize(256);
  std::iota(pull_cache_param.prompt_blocks.begin(), pull_cache_param.prompt_blocks.end(), 0);
  std::iota(pull_cache_param.decoder_blocks.begin(), pull_cache_param.decoder_blocks.end(), 0);

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
}

TEST_F(DataCacheEngineTest, PullCache_D2H_C2B) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  auto dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 2};
  dst_cache_desc.placement = 0;
  dst_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.decoder_blocks = {1, 3, 5, 7};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
  std::vector<int32_t> pull_result(4 * 32);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[8]);
  EXPECT_EQ(actual, (std::vector<int32_t>{0, 0, 1, 2, 0, 0, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_D2H_C2B_with_layer_range) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  auto dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 2};
  dst_cache_desc.placement = 0;
  dst_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.decoder_blocks = {1, 3, 5, 7};
  pull_cache_param.src_tensor_indices = {0, 1, 2, 3};
  pull_cache_param.dst_tensor_indices = {0, 1, 2, 3};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
  std::vector<int32_t> pull_result(4 * 32);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[8]);
  EXPECT_EQ(actual, (std::vector<int32_t>{0, 0, 1, 2, 0, 0, 3, 4}));
}

TEST_F(DataCacheEngineTest, TransferCache_D2H_C2B) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  auto dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 2};
  dst_cache_desc.placement = 0;
  dst_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::PullCacheParam pull_cache_param{};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  const auto &src_cache = test_runner.GetSrcCache();
  const auto &dst_cache = test_runner.GetDstCache();
  llm::TransferCacheConfig transfer_cache_config{};
  transfer_cache_config.src_cache_id = src_cache.cache_id;
  transfer_cache_config.layer_index = 0;
  uint64_t layer_index = 1U;
  transfer_cache_config.dst_addrs =
      std::vector<uintptr_t>(dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2,
                             dst_cache.per_device_tensor_addrs[0].begin() + layer_index * 2 + 2);
  llm::TransferBlockConfig transfer_block_config{};
  transfer_block_config.block_mem_size = 8;
  transfer_block_config.dst_blocks = {1, 3, 5, 7};
  ASSERT_EQ(test_runner.RunTransfer(transfer_cache_config, transfer_block_config), ge::SUCCESS);

  std::vector<int32_t> pull_result(4 * 32);
  test_runner.GetTransferCacheData(transfer_cache_config, pull_result);
  std::vector<int32_t> actual(&pull_result[0], &pull_result[8]);
  EXPECT_EQ(actual, (std::vector<int32_t>{0, 0, 1, 2, 0, 0, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullDataCache_D2H_C2B_with_remaider) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {1, 7};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;

  auto dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 2};
  dst_cache_desc.placement = 0;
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

TEST_F(DataCacheEngineTest, PullCache_D2H_B2C_Failed) {
  CacheEntry cache_entry;
  CacheKey cache_key;
  PullCacheParam pull_cache_param{};
  pull_cache_param.decoder_blocks = {};
  pull_cache_param.prompt_blocks = {1, 2, 3};

  DataCacheEngineTestContext context;
  context.Initialize(false);
  D2HDataTransferClient client(context.GetCommEntry(), nullptr);
  EXPECT_EQ(client.PullCache(cache_entry, cache_key, pull_cache_param), ge::LLM_PARAM_INVALID);
  context.Finalize();
}

TEST_F(DataCacheEngineTest, PullCache_H2D_C2C) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.batch_index = 1;

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  std::vector<int32_t> pull_result(2 * 128);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_H2D_C2C_with_layer_range) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.placement = 1;
  dst_cache_desc.num_tensors = 4;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.batch_index = 1;
  pull_cache_param.src_tensor_indices = {0, 1, 2, 3};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  std::vector<int32_t> pull_result(2 * 128);
  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_H2D_C2C_CheckFailed) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 64};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.batch_index = 1;

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.size = -1;
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.size = 64 * 4;
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  pull_cache_param.batch_index = 2;
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, PullCache_H2D_C2B_CheckFailed) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {4, 64};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {2, 128};
  dst_cache_desc.cache_mem_type = CacheMemType::BLOCKS;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.decoder_blocks = {0};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, PullCache_H2D_B2B) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;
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

TEST_F(DataCacheEngineTest, PullCache_H2D_B2B_2) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 4;
  src_cache_desc.shape = {2, 4};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {1, 0};
  pull_cache_param.decoder_blocks = {1, 0};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  std::vector<int32_t> pull_result(2 * 4);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  test_runner.GetCacheData(pull_result, 3);
  EXPECT_EQ(pull_result, (std::vector<int32_t>{1, 2, 3, 4, 5, 6, 7, 8}));
}

TEST_F(DataCacheEngineTest, PullCache_H2D_B2B_with_layer_range) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9};
  pull_cache_param.src_tensor_indices = {0, 1, 2, 3};
  pull_cache_param.dst_tensor_indices = {0, 1, 2, 3};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);

  std::vector<int32_t> pull_result(128 * 128);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);

  test_runner.GetCacheData(pull_result);
  std::vector<int32_t> actual(&pull_result[128], &pull_result[128 + 4]);
  EXPECT_EQ(actual, (std::vector<int32_t>{1, 2, 3, 4}));
}

TEST_F(DataCacheEngineTest, PullCache_H2D_B2B_MoreBlocks) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 2;
  src_cache_desc.shape = {100, 128, 512};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  for (int i = 0; i < 64; ++i) {
    pull_cache_param.prompt_blocks.push_back(i);
    pull_cache_param.decoder_blocks.push_back(i);
  }
  std::reverse(pull_cache_param.decoder_blocks.begin(), pull_cache_param.decoder_blocks.end());

  DataCacheEngineTestRunner test_runner(100 * 1024 * 1024);
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
}

TEST_F(DataCacheEngineTest, PullCache_H2D_B2B_BigBlock) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 1;
  src_cache_desc.shape = {2, 10L * 1024 * 1024};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1};
  pull_cache_param.decoder_blocks = {1, 0};

  DataCacheEngineTestRunner test_runner(100 * 1024 * 1024);
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
}

TEST_F(DataCacheEngineTest, PullCache_H2D_B2B_CheckFailed) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 8;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 0;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 1;
  dst_cache_desc.shape = {64, 128};

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6, 128};
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9, 63};

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.prompt_blocks = {0, 1, 4, 5, 6, 127};
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9, 64};
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
  pull_cache_param.decoder_blocks = {1, 2, 4, 6, 9, 63, 62};
  ASSERT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);
}

constexpr int64_t kPullByGetCacheId = 21001;

std::shared_ptr<void> MakePullTestAddr(size_t size) {
  return std::shared_ptr<void>(new uint8_t[size](), [](void *p) { delete[] static_cast<uint8_t *>(p); });
}

llm::CacheEntry MakePullTestLocalCache() {
  llm::CacheEntry entry{};
  entry.cache_addrs.emplace_back(MakePullTestAddr(4096U));
  entry.tensor_size = 4096U;
  entry.stride = 1024U;
  entry.batch_size = 1U;
  entry.num_blocks = 0U;
  entry.placement = llm::CachePlacement::DEVICE;
  entry.remote_accessible = true;
  entry.cache_mem_type = llm::CacheMemType::MIX;
  return entry;
}

// 复用本文件已有的 TestCacheTableHeader/TestCacheSummary 布局，构造远端广播的访问表：
// 非块缓存（MIX），单 tensor，stride 由用例指定。
std::vector<uint8_t> MakePullRemoteTable(uint64_t stride) {
  TestCacheTableHeader header{};
  header.version_num = 1U;
  header.num_caches = 1U;
  header.num_cache_indices = 0U;
  TestCacheSummary summary{};
  summary.cache_id = kPullByGetCacheId;
  summary.batch_size = 1U;
  summary.tensor_size = 4096U;
  summary.stride = stride;
  summary.placement = static_cast<uint64_t>(llm::CachePlacement::DEVICE);
  summary.num_tensors = 1U;
  summary.remote_accessible = true;
  summary.cache_mem_type = static_cast<uint32_t>(llm::CacheMemType::MIX);
  // 柔性数组 tensor_addresses 不占用栈上 struct 的存储，地址需序列化到 summary 之后的缓冲区
  const uint64_t tensor_addr = 0x1000U;  // hccl stub 不解引用远端地址
  std::vector<uint8_t> buffer(sizeof(header) + sizeof(summary) + sizeof(tensor_addr), 0U);
  auto rc = memcpy_s(buffer.data(), buffer.size(), &header, sizeof(header));
  EXPECT_EQ(rc, EOK);
  rc = memcpy_s(buffer.data() + sizeof(header), buffer.size() - sizeof(header), &summary, sizeof(summary));
  EXPECT_EQ(rc, EOK);
  rc = memcpy_s(buffer.data() + sizeof(header) + sizeof(summary), buffer.size() - sizeof(header) - sizeof(summary),
                &tensor_addr, sizeof(tensor_addr));
  EXPECT_EQ(rc, EOK);
  return buffer;
}

// 回归用例(#1134)：对端广播 stride=0 时，PullCacheByGet 应在建 job、做整除前返回 LLM_PARAM_INVALID，
// 避免 GetSendTask 处 SIGFPE。正值路径不在此重复验证（既有 D2D/BatchGet 用例已覆盖）。
TEST_F(DataCacheEngineTest, PullCacheByGetRejectsZeroRemoteStride) {
  DataCacheEngineTestContext context;
  context.Initialize(102428800U, false, true);  // use_batch_get=true，访问表用完整共享缓冲
  auto &entity = context.GetCommEntry();
  // ConstructTransferInfo -> GetTransferCacheReq 要求 entity 已具备 mem_info（正常由 link/准备内存流程设置）。
  // 这里直接构造 remote_cache_accessible 形态的最小 mem_info（该形态不依赖 reg pool）。
  llm::EntityMemInfoPtr mem_info = std::make_unique<llm::EntityMemInfo>(true, nullptr, nullptr);
  ASSERT_EQ(mem_info->Initialize(), ge::SUCCESS);
  entity.SetEntityMemInfo(mem_info);

  llm::CacheEntry local_cache = MakePullTestLocalCache();
  llm::DataTransferClient client(entity, nullptr);
  llm::CacheKey cache_key{};
  cache_key.prompt_cache_id = kPullByGetCacheId;
  cache_key.prompt_cluster_id = 0U;
  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = 1024;  // <= 双端 stride，cont 拉取
  pull_cache_param.batch_index = 0U;

  auto table = MakePullRemoteTable(0U);  // 对端广播 stride=0
  ASSERT_EQ(entity.GetCacheAccessTable().LoadFromBuffer(table.data(), table.size()), ge::SUCCESS);

  EXPECT_EQ(client.PullCacheByGet(local_cache, cache_key, pull_cache_param, 1000), ge::LLM_PARAM_INVALID);
  context.Finalize();
}

TEST_F(DataCacheEngineTest, PullCacheRejectsNonAscendingTensorIndices) {
  llm::CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 4;
  src_cache_desc.shape = {128, 128};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.placement = 1;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  llm::CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.placement = 0;
  dst_cache_desc.num_tensors = 4;

  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = -1;
  pull_cache_param.prompt_blocks = {0, 1};
  pull_cache_param.decoder_blocks = {0, 1};
  pull_cache_param.tensor_num_per_layer = 2U;

  DataCacheEngineTestRunner test_runner;
  test_runner.Initialize(src_cache_desc, dst_cache_desc, pull_cache_param);

  // Permuted descending dst_tensor_indices would read past cache_addrs in SetDstAddr / GenerateTasks.
  pull_cache_param.dst_tensor_indices = {3, 2};
  EXPECT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.dst_tensor_indices = {1, 0};
  EXPECT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.dst_tensor_indices = {2, 3};
  pull_cache_param.src_tensor_indices = {3, 2};
  EXPECT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.src_tensor_indices = {1, 0};
  EXPECT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  // Overflow wraparound: UINT64_MAX + 1 wraps to 0, must be rejected.
  pull_cache_param.dst_tensor_indices = {std::numeric_limits<uint64_t>::max(), 0U};
  pull_cache_param.src_tensor_indices = {0, 1};
  EXPECT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  pull_cache_param.dst_tensor_indices = {2, 3};
  pull_cache_param.src_tensor_indices = {std::numeric_limits<uint64_t>::max(), 0U};
  EXPECT_EQ(test_runner.Run(pull_cache_param), ge::LLM_PARAM_INVALID);

  // Positive control: strictly ascending contiguous ranges succeed.
  pull_cache_param.src_tensor_indices = {0, 1};
  pull_cache_param.dst_tensor_indices = {2, 3};
  EXPECT_EQ(test_runner.Run(pull_cache_param), ge::SUCCESS);
}

}  // namespace llm
