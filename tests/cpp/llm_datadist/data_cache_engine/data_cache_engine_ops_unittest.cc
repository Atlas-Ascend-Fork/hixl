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
 * @file data_cache_engine_ops_unittest.cc
 * @brief DataCacheEngine 缓存操作、任务分批与初始化用例
 */

#include <chrono>
#include <limits>
#include <string>
#include <vector>
#include <cstdint>
#include <cstddef>
#include <map>
#include <memory>
#include <utility>
#include <numeric>
#include <cstring>
#include <iostream>
#include <gtest/gtest.h>
#include "acl/acl.h"
#include "data_transfer/d2h_data_transfer_job.h"
#include "llm_datadist_v2.h"
#include "transfer_engine/comm_transfer_engine.h"
#define private public
#undef private
#include "utils/task_batcher.h"
#include "llm_datadist/llm_engine_types.h"
#include "data_cache_engine/data_cache_engine_test_helpers.h"

namespace llm {

using namespace data_cache_engine_test;

namespace {
void DrainTaskBatcher(llm::TaskBatcher &generator) {
  std::vector<llm::BufferSlice> buffer_slices;
  while (true) {
    EXPECT_NO_THROW(buffer_slices = generator.NextBatch());
    if (buffer_slices.empty()) {
      break;
    }
    std::cout << "batch start" << std::endl;
    for (auto &task : buffer_slices) {
      std::cout << "buffer offset = " << task.buffer_offset << ", data_index = " << task.data_index
                << ", data_offset = " << task.data_offset << ", data_size = " << task.data_size << std::endl;
    }
    std::cout << "batch end" << std::endl;
  }
}
std::map<ge::AscendString, ge::AscendString> DefaultSwapTestOptions() {
  return {{llm::LLM_OPTION_ROLE, llm::kDecoder},
          {ge::OPTION_EXEC_DEVICE_ID, "0"},
          {llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME, "600000"},
          {llm::LLM_OPTION_MEM_POOL_CONFIG, "{\"memory_size\": 102428800}"}};
}
llm::CacheDesc DefaultSwapTestCacheDesc() {
  llm::CacheDesc kv_desc{};
  kv_desc.num_tensors = 10;
  kv_desc.data_type = ge::DT_FLOAT16;
  kv_desc.shape = {10, 128};
  return kv_desc;
}
void InitSwapTestDataDist(llm::LLMDataDistV2 &llm_data_dist) {
  llm::CommAdapter::GetInstance().Finalize();
  EXPECT_EQ(llm_data_dist.LLMDataDistInitialize(DefaultSwapTestOptions()), ge::SUCCESS);
}
}  // namespace

TEST_F(DataCacheEngineTest, CacheOps) {
  std::map<ge::AscendString, ge::AscendString> options;
  // 4 * 64K
  options[llm::LLM_OPTION_MEM_POOL_CONFIG] = "{\"memory_size\": 262144}";
  EXPECT_EQ(cache_engine_.Initialize(options), ge::SUCCESS);
  CacheDesc cache_desc{};
  cache_desc.num_tensors = 4;
  cache_desc.placement = 1;
  cache_desc.shape = {4, 4096};
  cache_desc.data_type = ge::DT_INT32;
  Cache cache{};
  Cache cache_2{};
  std::vector<CacheKey> cache_keys;
  for (int32_t i = 0; i < 3; ++i) {
    cache_keys.emplace_back(MakeCacheKey(1000 + i, 1, UINT64_MAX));
  }
  cache_keys[1].req_id = UINT64_MAX;
  EXPECT_EQ(cache_engine_.CheckCapacity(262144), ge::SUCCESS);
  EXPECT_EQ(cache_engine_.Allocate(cache_desc, cache_keys, cache), ge::SUCCESS);
  cache_keys.emplace_back(MakeCacheKey(1003, 1, UINT64_MAX));
  EXPECT_EQ(cache_engine_.CheckCapacity(1), ge::LLM_OUT_OF_MEMORY);
  EXPECT_EQ(cache_engine_.Allocate(cache_desc, {}, cache_2), ge::LLM_OUT_OF_MEMORY);

  CacheEntry cache_entry;
  EXPECT_TRUE(cache_manager_.GetCacheEntry(cache.cache_id, cache_entry));
  EXPECT_EQ(cache_entry.id_to_batch_index_and_size.size(), 2);
  EXPECT_FALSE(cache_manager_.GetCacheEntry(666, cache_entry));
  DataCacheKey data_cache_key;
  // 测试延迟释放
  EXPECT_EQ(cache_engine_.Deallocate(cache.cache_id), ge::SUCCESS);
  EXPECT_TRUE(cache_manager_.GetCacheKey(std::make_pair(cache.cache_id, 0UL), data_cache_key));
  EXPECT_TRUE(cache_manager_.GetCacheEntry(data_cache_key, false, cache_entry));
  EXPECT_FALSE(cache_manager_.GetCacheKey(std::make_pair(cache.cache_id, 1UL), data_cache_key));
  EXPECT_TRUE(cache_manager_.GetCacheKey(std::make_pair(cache.cache_id, 2UL), data_cache_key));
  EXPECT_TRUE(cache_manager_.GetCacheEntry(data_cache_key, false, cache_entry));
  EXPECT_FALSE(cache_manager_.GetCacheKey(std::make_pair(cache.cache_id, 3UL), data_cache_key));

  EXPECT_EQ(cache_engine_.RemoveCacheKey(cache_keys[0]), ge::SUCCESS);
  EXPECT_TRUE(cache_manager_.GetCacheEntry(cache.cache_id, cache_entry));
  EXPECT_EQ(cache_entry.id_to_batch_index_and_size.size(), 1);
  cache_entry = {};

  EXPECT_EQ(cache_engine_.RemoveCacheKey(cache_keys[1]), ge::SUCCESS);
  EXPECT_EQ(cache_engine_.RemoveCacheKey(cache_keys[2]), ge::SUCCESS);
  EXPECT_EQ(cache_engine_.RemoveCacheKey(cache_keys[3]), ge::SUCCESS);
  EXPECT_FALSE(cache_manager_.GetCacheKey(std::make_pair(cache.cache_id, 0UL), data_cache_key));
  EXPECT_FALSE(cache_manager_.GetCacheKey(std::make_pair(cache.cache_id, 2UL), data_cache_key));
  EXPECT_FALSE(cache_manager_.GetCacheEntry(cache.cache_id, cache_entry));

  EXPECT_EQ(cache_engine_.CheckCapacity(262144), ge::SUCCESS);
  EXPECT_EQ(cache_engine_.Allocate(cache_desc, {}, cache_2), ge::SUCCESS);
  EXPECT_EQ(cache_engine_.Deallocate(cache_2.cache_id), ge::SUCCESS);
  cache_engine_.Finalize();
}

TEST_F(DataCacheEngineTest, RemoveCacheIndices_PrefixKey) {
  std::map<ge::AscendString, ge::AscendString> options;
  options[llm::LLM_OPTION_MEM_POOL_CONFIG] = "{\"memory_size\": 262144}";
  EXPECT_EQ(cache_engine_.Initialize(options), ge::SUCCESS);

  CacheDesc cache_desc{};
  cache_desc.num_tensors = 4;
  cache_desc.placement = 0;
  cache_desc.shape = {4, 4096};
  cache_desc.data_type = ge::DT_INT32;
  // cache_mem_type defaults to CACHE, so num_blocks == 0

  // Prepare host buffers and fill per_device_tensor_addrs (required by Register)
  size_t num_elements = 1;
  for (auto dim : cache_desc.shape) {
    num_elements *= dim;
  }
  std::vector<std::vector<int32_t>> host_buffers(cache_desc.num_tensors, std::vector<int32_t>(num_elements));
  Cache cache{};
  cache.per_device_tensor_addrs.resize(1);
  for (auto &host_buffer : host_buffers) {
    cache.per_device_tensor_addrs[0].emplace_back(reinterpret_cast<uintptr_t>(&host_buffer[0]));
  }

  std::vector<CacheKey> cache_keys;
  // Create a prefix cache key: prefix_id != UINT64_MAX
  cache_keys.emplace_back(MakeCacheKey(UINT64_MAX, 1, 100));

  // Register cache entry with prefix key
  // This should populate:
  // 1. prefix_key_to_id_ (because is_prefix = true)
  // 2. cache_id_and_batch_id_to_cache_key_ (because data_cache_key.first = 100 != UINT64_MAX)
  // 3. cache_id_to_tensor_indices_
  EXPECT_EQ(cache_engine_.Register(cache_desc, cache_keys, cache), ge::SUCCESS);

  // Verify prefix key lookup works
  CacheEntry cache_entry;
  DataCacheKey data_cache_key = std::make_pair(static_cast<uint64_t>(100), static_cast<int64_t>(1));
  EXPECT_TRUE(cache_manager_.GetCacheEntry(data_cache_key, true, cache_entry));
  EXPECT_EQ(cache_entry.cache_addrs.size(), cache_desc.num_tensors);

  // Verify batch index lookup works
  DataCacheKey retrieved_key;
  EXPECT_TRUE(cache_manager_.GetCacheKey(std::make_pair(cache.cache_id, 0UL), retrieved_key));
  EXPECT_EQ(retrieved_key.first, static_cast<uint64_t>(100));
  EXPECT_EQ(retrieved_key.second, static_cast<int64_t>(1));

  // Unregister cache entry - this calls RemoveCacheIndices
  // which should clean up prefix_key_to_id_, cache_id_and_batch_id_to_cache_key_,
  // and cache_id_to_tensor_indices_
  EXPECT_EQ(cache_engine_.Unregister(cache.cache_id), ge::SUCCESS);

  // Verify prefix key lookup no longer works (stale mapping cleaned up)
  EXPECT_FALSE(cache_manager_.GetCacheEntry(data_cache_key, true, cache_entry));

  // Verify batch index lookup no longer works (stale mapping cleaned up)
  EXPECT_FALSE(cache_manager_.GetCacheKey(std::make_pair(cache.cache_id, 0UL), retrieved_key));

  // Verify cache entry no longer exists
  EXPECT_FALSE(cache_manager_.GetCacheEntry(cache.cache_id, cache_entry));

  cache_engine_.Finalize();
}

TEST_F(DataCacheEngineTest, CacheOps_UsesBatchDimIndex) {
  std::map<ge::AscendString, ge::AscendString> options;
  options[llm::LLM_OPTION_MEM_POOL_CONFIG] = "{\"memory_size\": 262144}";
  EXPECT_EQ(cache_engine_.Initialize(options), ge::SUCCESS);

  CacheDesc cache_desc{};
  cache_desc.num_tensors = 1;
  cache_desc.placement = 1;
  cache_desc.shape = {2, 3};
  cache_desc.data_type = ge::DT_INT8;
  cache_desc.batch_dim_index = 1;
  std::vector<CacheKey> cache_keys;
  for (int32_t i = 0; i < 3; ++i) {
    cache_keys.emplace_back(MakeCacheKey(1000 + i, 1, UINT64_MAX));
  }

  Cache cache{};
  ASSERT_EQ(cache_engine_.Allocate(cache_desc, cache_keys, cache), ge::SUCCESS);

  CacheEntry cache_entry;
  ASSERT_TRUE(cache_manager_.GetCacheEntry(cache.cache_id, cache_entry));
  EXPECT_EQ(cache_entry.batch_size, 3U);
  EXPECT_EQ(cache_entry.stride, 2U);
  EXPECT_EQ(cache_entry.id_to_batch_index_and_size.size(), 3U);

  EXPECT_EQ(cache_engine_.Deallocate(cache.cache_id), ge::SUCCESS);
  cache_engine_.Finalize();
}

TEST_F(DataCacheEngineTest, CopyCache_C2C) {
  std::map<ge::AscendString, ge::AscendString> options;
  // 4 * 64K
  options[llm::LLM_OPTION_MEM_POOL_CONFIG] = "{\"memory_size\": 10000000}";
  EXPECT_EQ(cache_engine_.Initialize(options), ge::SUCCESS);

  CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 4;
  src_cache_desc.placement = 1;
  src_cache_desc.shape = {4, 4};
  src_cache_desc.data_type = ge::DT_INT32;

  CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {4, 8};

  Cache src_cache;
  Cache dst_cache;
  EXPECT_EQ(cache_engine_.Allocate(src_cache_desc, {}, src_cache), ge::SUCCESS);
  EXPECT_EQ(cache_engine_.Allocate(dst_cache_desc, {}, dst_cache), ge::SUCCESS);

  CopyCacheParam copy_cache_param{};
  copy_cache_param.src_cache_id = src_cache.cache_id;
  copy_cache_param.dst_cache_id = dst_cache.cache_id;
  copy_cache_param.src_batch_index = 1;
  copy_cache_param.dst_batch_index = 2;

  auto src_tensor_base = reinterpret_cast<int32_t *>(src_cache.per_device_tensor_addrs[0][0]);
  auto dst_tensor_base = reinterpret_cast<int32_t *>(dst_cache.per_device_tensor_addrs[0][0]);
  std::iota(src_tensor_base, src_tensor_base + 4 * 4, 0);
  EXPECT_EQ(cache_engine_.CopyCache(copy_cache_param), ge::SUCCESS);
  std::vector<int32_t> expected(4 * 8);
  std::iota(expected.begin() + 8 * 2, expected.begin() + 8 * 2 + 4, 4);
  std::vector<int32_t> dst_value(dst_tensor_base, dst_tensor_base + 4 * 8);
  EXPECT_EQ(dst_value, expected);

  copy_cache_param.size = 8;
  copy_cache_param.src_batch_index = 0;
  copy_cache_param.dst_batch_index = 1;
  EXPECT_EQ(cache_engine_.CopyCache(copy_cache_param), ge::SUCCESS);
  dst_value = std::vector<int32_t>(dst_tensor_base + 8, dst_tensor_base + 12);
  expected = {0, 1, 0, 0};
  EXPECT_EQ(dst_value, expected);

  copy_cache_param.offset = 4;
  copy_cache_param.src_batch_index = 2;
  copy_cache_param.dst_batch_index = 0;
  EXPECT_EQ(cache_engine_.CopyCache(copy_cache_param), ge::SUCCESS);
  dst_value = std::vector<int32_t>(dst_tensor_base, dst_tensor_base + 4);
  expected = {0, 9, 10, 0};
  EXPECT_EQ(dst_value, expected);
  cache_engine_.Finalize();
}

TEST_F(DataCacheEngineTest, CopyCache_C2C_Big) {
  std::map<ge::AscendString, ge::AscendString> options;
  // 4 * 64K
  options[llm::LLM_OPTION_MEM_POOL_CONFIG] = "{\"memory_size\": 10000000}";
  EXPECT_EQ(cache_engine_.Initialize(options), ge::SUCCESS);

  int64_t big_dim = 1024 * 1024 + 128;
  CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 1;
  src_cache_desc.placement = 1;
  src_cache_desc.shape = {1, big_dim};
  src_cache_desc.data_type = ge::DT_INT32;

  CacheDesc dst_cache_desc = src_cache_desc;

  Cache src_cache;
  Cache dst_cache;
  EXPECT_EQ(cache_engine_.Allocate(src_cache_desc, {}, src_cache), ge::SUCCESS);
  EXPECT_EQ(cache_engine_.Allocate(dst_cache_desc, {}, dst_cache), ge::SUCCESS);

  CopyCacheParam copy_cache_param{};
  copy_cache_param.src_cache_id = src_cache.cache_id;
  copy_cache_param.dst_cache_id = dst_cache.cache_id;

  auto src_tensor_base = reinterpret_cast<int32_t *>(src_cache.per_device_tensor_addrs[0][0]);
  auto dst_tensor_base = reinterpret_cast<int32_t *>(dst_cache.per_device_tensor_addrs[0][0]);
  std::iota(src_tensor_base, src_tensor_base + big_dim, 0);
  EXPECT_EQ(cache_engine_.CopyCache(copy_cache_param), ge::SUCCESS);
  EXPECT_EQ(memcmp(src_tensor_base, dst_tensor_base, 4 * big_dim), 0);
  cache_engine_.Finalize();
}

TEST_F(DataCacheEngineTest, CopyCache_B2B) {
  std::map<ge::AscendString, ge::AscendString> options;
  // 4 * 64K
  options[llm::LLM_OPTION_MEM_POOL_CONFIG] = "{\"memory_size\": 10000000}";
  EXPECT_EQ(cache_engine_.Initialize(options), ge::SUCCESS);

  CacheDesc src_cache_desc{};
  src_cache_desc.num_tensors = 4;
  src_cache_desc.placement = 1;
  src_cache_desc.shape = {128, 4};
  src_cache_desc.data_type = ge::DT_INT32;
  src_cache_desc.cache_mem_type = CacheMemType::BLOCKS;

  CacheDesc dst_cache_desc = src_cache_desc;
  dst_cache_desc.shape = {64, 4};

  Cache src_cache;
  Cache dst_cache;
  CacheKey src_cache_key{};
  src_cache_key.is_allocate_blocks = true;
  CacheKey dst_cache_key = src_cache_key;
  dst_cache_key.req_id = 1;

  ASSERT_EQ(cache_engine_.Allocate(src_cache_desc, {src_cache_key}, src_cache), ge::SUCCESS);
  ASSERT_EQ(cache_engine_.Allocate(dst_cache_desc, {dst_cache_key}, dst_cache), ge::SUCCESS);

  CopyCacheParam cache_param{};
  cache_param.src_cache_id = src_cache.cache_id;
  cache_param.dst_cache_id = dst_cache.cache_id;
  cache_param.copy_block_infos.emplace_back(2, 1);
  cache_param.copy_block_infos.emplace_back(3, 2);
  cache_param.copy_block_infos.emplace_back(4, 0);
  cache_param.copy_block_infos.emplace_back(0, 3);

  auto src_tensor_base = reinterpret_cast<int32_t *>(src_cache.per_device_tensor_addrs[0][0]);
  auto dst_tensor_base = reinterpret_cast<int32_t *>(dst_cache.per_device_tensor_addrs[0][0]);
  std::iota(src_tensor_base, src_tensor_base + 4 * 128, 0);
  EXPECT_EQ(cache_engine_.CopyCache(cache_param), ge::SUCCESS);
  std::vector<int32_t> expected{16, 17, 18, 19, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3};
  std::vector<int32_t> dst_value(dst_tensor_base, dst_tensor_base + 4 * 4);
  EXPECT_EQ(dst_value, expected);
  cache_engine_.Finalize();
}

TEST_F(DataCacheEngineTest, InitializeMemoryPool_Failed) {
  DataCacheEngine cache_engine;
  CacheManager cache_manager;
  cache_engine.SetCacheManager(&cache_manager);
  std::map<ge::AscendString, ge::AscendString> options;
  llm::CommEntityManager comm_entity_manager;
  llm::CommMemManager comm_mem_manager;
  llm::CommTransferEngine comm_transfer_engine(0);
  comm_transfer_engine.SetCommEntityManager(&comm_entity_manager);
  comm_transfer_engine.SetCacheManager(&cache_manager);
  comm_mem_manager.Initialize(&comm_transfer_engine);
  GlobalMemManager::GetInstance().Initialize(&comm_transfer_engine);
  comm_transfer_engine.Initialize(options);
  options[llm::LLM_OPTION_MEM_POOL_CONFIG] = "{}";
  EXPECT_EQ(cache_engine.Initialize(options), ge::LLM_PARAM_INVALID);
  options[llm::LLM_OPTION_MEM_POOL_CONFIG] = "{memory_size}";
  EXPECT_EQ(cache_engine.Initialize(options), ge::LLM_PARAM_INVALID);
  {
    ScalableConfig config{};
    config.page_idem_num = 9;
    config.page_mem_size_total_threshold = 20UL * 1024 * 1024 * 1024;
    llm::LlmMemPool llm_mem_pool(config);
    EXPECT_EQ(llm_mem_pool.Initialize((void *)0x1000000000, config.page_mem_size_total_threshold),
              ge::LLM_PARAM_INVALID);
  }
  {
    ScalableConfig config{};
    config.page_idem_num = 16;
    config.page_mem_size_total_threshold = (1UL << 16) - 1;
    llm::LlmMemPool llm_mem_pool(config);
    EXPECT_EQ(llm_mem_pool.Initialize((void *)0x1000000000, config.page_mem_size_total_threshold),
              ge::LLM_PARAM_INVALID);
  }
  // SIZE_MAX (2^64 - 1): memory_size >> page_shift 截断为 uint32_t 后为 UINT32_MAX，
  // ScalableAllocator 内部 1 + UINT32_MAX 回绕为 0，导致 span_layer_capacity_ = 0。
  // 修复后在 ParseMemoryPoolConfig 阶段校验 pool_size >> page_shift < UINT32_MAX，直接拒绝。
  options[llm::LLM_OPTION_MEM_POOL_CONFIG] = ("{\"memory_size\": " + std::to_string(SIZE_MAX) + "}").c_str();
  EXPECT_EQ(cache_engine.Initialize(options), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, SyncFlagTimeout) {
  uint8_t flag = 0;
  SyncFlag sync_flag(&flag);
  auto tp = std::chrono::steady_clock::now();
  EXPECT_EQ(sync_flag.Wait(&tp), 0);
}

TEST_F(DataCacheEngineTest, TaskBatcher_Cont) {
  llm::TaskBatcher generator(10 * 1024 * 1024);
  std::vector<llm::TransferInfo> transfer_infos(1);
  transfer_infos[0].buffer_info.block_start_index = 0;
  transfer_infos[0].buffer_info.buffer_len = 3 * 1024 * 1024;
  generator.Initialize(8, 1024 * 1024, transfer_infos.size(), transfer_infos.data());
  DrainTaskBatcher(generator);
}

TEST_F(DataCacheEngineTest, TaskBatcher_Blocks) {
  std::vector<llm::TransferInfo> transfer_infos(2);
  transfer_infos[0].buffer_info.block_start_index = 1;
  transfer_infos[0].buffer_info.buffer_len = 2 * 128;
  transfer_infos[1].buffer_info.block_start_index = 4;
  transfer_infos[1].buffer_info.buffer_len = 3 * 128;
  llm::TaskBatcher generator(12 * 128);
  generator.Initialize(8, 128, transfer_infos.size(), transfer_infos.data());
  DrainTaskBatcher(generator);
}

TEST_F(DataCacheEngineTest, TaskBatcher_ZeroBufferLen_NoInfiniteLoop) {
  std::vector<llm::TransferInfo> transfer_infos(1);
  transfer_infos[0].buffer_info.block_start_index = 0;
  transfer_infos[0].buffer_info.buffer_len = 0;
  llm::TaskBatcher generator(1024);
  generator.Initialize(8, 128, transfer_infos.size(), transfer_infos.data());

  std::vector<llm::BufferSlice> buffer_slices;
  EXPECT_NO_THROW(buffer_slices = generator.NextBatch());
  EXPECT_TRUE(buffer_slices.empty());
}

TEST_F(DataCacheEngineTest, TaskBatcher_ZeroTransferInfoCount_NoInfiniteLoop) {
  llm::TaskBatcher generator(1024);
  generator.Initialize(8, 128, 0, nullptr);

  std::vector<llm::BufferSlice> buffer_slices;
  EXPECT_NO_THROW(buffer_slices = generator.NextBatch());
  EXPECT_TRUE(buffer_slices.empty());
}

TEST_F(DataCacheEngineTest, SwapBlocks) {
  llm::LLMDataDistV2 llm_data_dist(1);
  InitSwapTestDataDist(llm_data_dist);

  llm::CacheKey cache_key{};
  cache_key.prompt_cluster_id = 0;
  cache_key.req_id = 1;
  cache_key.model_id = 0;

  llm::Cache cached_tensors;
  EXPECT_EQ(llm_data_dist.AllocateCache(DefaultSwapTestCacheDesc(), cached_tensors, {cache_key}), ge::SUCCESS);
  EXPECT_EQ(cached_tensors.cache_id, 1);
  EXPECT_EQ(cached_tensors.per_device_tensor_addrs.size(), 1U);

  llm::Cache cached_tensors_2;
  EXPECT_EQ(llm_data_dist.AllocateCache(DefaultSwapTestCacheDesc(), cached_tensors_2), ge::SUCCESS);
  EXPECT_EQ(cached_tensors_2.cache_id, 2);

  std::vector<std::pair<int64_t, int64_t>> block_mapping{{3, 4}, {0, 0}, {1, 1}, {2, 2}, {5, 6}, {6, 7}, {9, 9}};
  // swap in
  EXPECT_EQ(llm_data_dist.SwapBlocks(cached_tensors, cached_tensors_2, 128,
                                     static_cast<uint32_t>(llm::SwapType::kSwapIn), block_mapping),
            ge::SUCCESS);
  // swap out
  EXPECT_EQ(llm_data_dist.SwapBlocks(cached_tensors_2, cached_tensors, 128,
                                     static_cast<uint32_t>(llm::SwapType::kSwapOut), block_mapping),
            ge::SUCCESS);

  constexpr uint32_t kUnknownSwapType = 2U;
  EXPECT_EQ(llm_data_dist.SwapBlocks(cached_tensors, cached_tensors_2, 128, kUnknownSwapType, block_mapping),
            ge::LLM_PARAM_INVALID);
  EXPECT_EQ(llm_data_dist.SwapBlocks(cached_tensors, cached_tensors_2, 128, std::numeric_limits<uint32_t>::max(),
                                     block_mapping),
            ge::LLM_PARAM_INVALID);

  // test deallocate success
  EXPECT_EQ(llm_data_dist.DeallocateCache(cached_tensors.cache_id), ge::SUCCESS);
  EXPECT_EQ(llm_data_dist.DeallocateCache(cached_tensors_2.cache_id), ge::SUCCESS);
}

TEST_F(DataCacheEngineTest, SwapBlocksWithAddressOnlyCacheId) {
  llm::LLMDataDistV2 llm_data_dist(1);
  InitSwapTestDataDist(llm_data_dist);

  llm::Cache cached_tensors;
  EXPECT_EQ(llm_data_dist.AllocateCache(DefaultSwapTestCacheDesc(), cached_tensors), ge::SUCCESS);
  llm::Cache cached_tensors_2;
  EXPECT_EQ(llm_data_dist.AllocateCache(DefaultSwapTestCacheDesc(), cached_tensors_2), ge::SUCCESS);

  llm::Cache addr_only_src{};
  addr_only_src.cache_id = -1;
  addr_only_src.per_device_tensor_addrs = cached_tensors.per_device_tensor_addrs;
  llm::Cache addr_only_dst{};
  addr_only_dst.cache_id = -1;
  addr_only_dst.per_device_tensor_addrs = cached_tensors_2.per_device_tensor_addrs;

  const std::vector<std::pair<int64_t, int64_t>> block_mapping{{0, 0}, {1, 1}};
  EXPECT_EQ(llm_data_dist.SwapBlocks(addr_only_src, addr_only_dst, 128, 0, block_mapping), ge::SUCCESS);
  EXPECT_EQ(llm_data_dist.SwapBlocks(addr_only_dst, addr_only_src, 128, 1, block_mapping), ge::SUCCESS);

  EXPECT_EQ(llm_data_dist.DeallocateCache(cached_tensors.cache_id), ge::SUCCESS);
  EXPECT_EQ(llm_data_dist.DeallocateCache(cached_tensors_2.cache_id), ge::SUCCESS);
}

TEST_F(DataCacheEngineTest, SwapBlocksInvalidMapping) {
  llm::CommAdapter::GetInstance().Finalize();
  llm::LLMDataDistV2 llm_data_dist(1);
  std::map<ge::AscendString, ge::AscendString> default_options{
      {llm::LLM_OPTION_ROLE, llm::kDecoder},
      {ge::OPTION_EXEC_DEVICE_ID, "0"},
      {llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME, "600000"},
      {llm::LLM_OPTION_MEM_POOL_CONFIG, "{\"memory_size\": 102428800}"}};

  EXPECT_EQ(llm_data_dist.LLMDataDistInitialize(default_options), ge::SUCCESS);

  llm::CacheDesc kv_desc{};
  kv_desc.num_tensors = 1;
  kv_desc.data_type = ge::DT_FLOAT16;
  kv_desc.shape = {10, 128};

  llm::Cache src_cache;
  EXPECT_EQ(llm_data_dist.AllocateCache(kv_desc, src_cache), ge::SUCCESS);
  llm::Cache dst_cache;
  EXPECT_EQ(llm_data_dist.AllocateCache(kv_desc, dst_cache), ge::SUCCESS);

  const std::vector<std::pair<int64_t, int64_t>> negative_src_mapping{{-1, 0}};
  EXPECT_EQ(llm_data_dist.SwapBlocks(src_cache, dst_cache, 128, 0, negative_src_mapping), ge::LLM_PARAM_INVALID);

  const std::vector<std::pair<int64_t, int64_t>> out_of_range_mapping{{10, 0}};
  EXPECT_EQ(llm_data_dist.SwapBlocks(src_cache, dst_cache, 128, 0, out_of_range_mapping), ge::LLM_PARAM_INVALID);

  const std::vector<std::pair<int64_t, int64_t>> valid_mapping{{0, 0}};
  EXPECT_EQ(llm_data_dist.SwapBlocks(src_cache, dst_cache, 0, 0, valid_mapping), ge::LLM_PARAM_INVALID);

  llm::Cache invalid_cache_id_cache{};
  invalid_cache_id_cache.cache_id = -1;
  invalid_cache_id_cache.per_device_tensor_addrs = src_cache.per_device_tensor_addrs;
  EXPECT_EQ(llm_data_dist.SwapBlocks(invalid_cache_id_cache, dst_cache, 128, 0, valid_mapping), ge::LLM_PARAM_INVALID);

  EXPECT_EQ(llm_data_dist.DeallocateCache(src_cache.cache_id), ge::SUCCESS);
  const std::vector<std::pair<int64_t, int64_t>> deallocated_mapping{{0, 0}};
  EXPECT_EQ(llm_data_dist.SwapBlocks(src_cache, dst_cache, 128, 0, deallocated_mapping), ge::LLM_KV_CACHE_NOT_EXIST);
  EXPECT_EQ(llm_data_dist.DeallocateCache(dst_cache.cache_id), ge::SUCCESS);
}

TEST_F(DataCacheEngineTest, ConvertCommErrorToStatus) {
  ASSERT_EQ(CommUtils::ConvertCommErrorToStatus(HCCL_E_PARA), ge::LLM_PARAM_INVALID);
  ASSERT_EQ(CommUtils::ConvertCommErrorToStatus(HCCL_E_TIMEOUT), ge::LLM_TIMEOUT);
  ASSERT_EQ(CommUtils::ConvertCommErrorToStatus(HCCL_E_INTERNAL, ge::LLM_PARAM_INVALID), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, LoadFromBufferOverflowNumTensors) {
  llm::CacheAccessTable cache_table;
  std::vector<uint8_t> buffer(1024, 0);
  auto *header = reinterpret_cast<TestCacheTableHeader *>(buffer.data());
  header->version_num = 1;
  header->num_caches = 1;
  header->num_cache_indices = 0;
  auto *summary = reinterpret_cast<TestCacheSummary *>(buffer.data() + sizeof(TestCacheTableHeader));
  summary->cache_id = 1;
  summary->num_tensors = UINT64_MAX / sizeof(uint64_t) + 1;
  EXPECT_EQ(cache_table.LoadFromBuffer(buffer.data(), buffer.size()), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, LoadFromBufferOverflowNumCacheIndices) {
  llm::CacheAccessTable cache_table;
  std::vector<uint8_t> buffer(1024, 0);
  auto *header = reinterpret_cast<TestCacheTableHeader *>(buffer.data());
  header->version_num = 1;
  header->num_caches = 0;
  header->num_cache_indices = UINT64_MAX;
  EXPECT_EQ(cache_table.LoadFromBuffer(buffer.data(), buffer.size()), ge::LLM_PARAM_INVALID);
}

TEST_F(DataCacheEngineTest, InitFailureFinalizesManagersBeforeDestroyingAclContext) {
  class InitRollbackOrderMock : public DataCacheEngineRuntimeMock {
   public:
    aclError aclrtCreateStreamWithConfig(aclrtStream *, uint32_t, uint32_t) override {
      return ACL_ERROR_RT_INTERNAL_ERROR;
    }
    aclError aclrtFree(void *devPtr) override {
      ++free_calls;
      if (destroy_context_called || reset_device_called) {
        free_after_destroy_or_reset = true;
      }
      return DataCacheEngineRuntimeMock::aclrtFree(devPtr);
    }
    aclError aclrtDestroyContext(aclrtContext context) override {
      destroy_context_called = true;
      return DataCacheEngineRuntimeMock::aclrtDestroyContext(context);
    }
    aclError aclrtResetDevice(int32_t deviceId) override {
      reset_device_called = true;
      return DataCacheEngineRuntimeMock::aclrtResetDevice(deviceId);
    }

    size_t free_calls{0U};
    bool destroy_context_called{false};
    bool reset_device_called{false};
    bool free_after_destroy_or_reset{false};
  };

  auto mock = std::make_shared<InitRollbackOrderMock>();
  llm::AclRuntimeStub::SetInstance(mock);
  llm::CommAdapter::GetInstance().Finalize();

  llm::LLMDataDistV2 llm_data_dist(1);
  std::map<ge::AscendString, ge::AscendString> options{{llm::LLM_OPTION_ROLE, llm::kDecoder},
                                                       {ge::OPTION_EXEC_DEVICE_ID, "0"},
                                                       {llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME, "600000"},
                                                       {llm::LLM_OPTION_MEM_POOL_CONFIG, "{\"memory_size\": 262144}"}};
  EXPECT_NE(llm_data_dist.LLMDataDistInitialize(options), ge::SUCCESS);
  EXPECT_GT(mock->free_calls, 0U);
  EXPECT_TRUE(mock->destroy_context_called);
  EXPECT_TRUE(mock->reset_device_called);
  EXPECT_FALSE(mock->free_after_destroy_or_reset);
  EXPECT_EQ(llm_data_dist.device_id_, -1);
  EXPECT_EQ(llm_data_dist.aclrt_context_, nullptr);
  auto *comm_engine = dynamic_cast<llm::CommTransferEngine *>(llm_data_dist.transfer_engine_.get());
  ASSERT_NE(comm_engine, nullptr);
  ASSERT_NE(comm_engine->llm_link_mgr_, nullptr);
  EXPECT_FALSE(comm_engine->llm_link_mgr_->running_.load());
}

}  // namespace llm
