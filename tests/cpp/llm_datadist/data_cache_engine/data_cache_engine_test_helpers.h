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
 * @file data_cache_engine_test_helpers.h
 * @brief DataCacheEngine 各测试文件共用的桩、常量与夹具基类
 */

#ifndef CANN_LLM_DATADIST_TESTS_DATA_CACHE_ENGINE_TEST_HELPERS_H_
#define CANN_LLM_DATADIST_TESTS_DATA_CACHE_ENGINE_TEST_HELPERS_H_

#include <cstdint>
#include <map>
#include <memory>
#include <gtest/gtest.h>
#include "depends/llm_datadist/src/data_cache_engine_test_helper.h"
namespace llm {

namespace data_cache_engine_test {

class DataCacheEngineTest : public ::testing::Test {
 public:
  DataCacheEngineTest() : transfer_engine_(0) {};

 protected:
  void SetUp() override {
    llm::MockMmpaForHcclApi::Install();
    llm::AclRuntimeStub::SetInstance(std::make_shared<DataCacheEngineRuntimeMock>());
    llm::CommAdapter::GetInstance().Initialize();

    cache_engine_.SetCommEntityManager(&comm_entity_manager_);
    cache_engine_.SetCommMemManager(&comm_mem_manager_);
    cache_engine_.SetCacheManager(&cache_manager_);
    std::map<ge::AscendString, ge::AscendString> options;
    transfer_engine_.SetCommEntityManager(&comm_entity_manager_);
    transfer_engine_.SetCacheManager(&cache_manager_);
    comm_mem_manager_.Initialize(&transfer_engine_);
    GlobalMemManager::GetInstance().Initialize(&transfer_engine_);
    transfer_engine_.Initialize(options);
  }

  void TearDown() override {
    llm::AclRuntimeStub::Reset();
    llm::CommAdapter::GetInstance().Finalize();
    llm::MockMmpaForHcclApi::Reset();

    comm_entity_manager_.Finalize();
    comm_mem_manager_.Finalize();
    cache_engine_.Finalize();
    GlobalMemManager::GetInstance().Finalize();
    transfer_engine_.Finalize();
  }

 private:
  CommEntityManager comm_entity_manager_;
  CommMemManager comm_mem_manager_;
  DataCacheEngine cache_engine_;
  CacheManager cache_manager_;
  llm::CommTransferEngine transfer_engine_;
};

inline CacheKey MakeCacheKey(int64_t req_id, int64_t model_id, uint64_t prefix_id) {
  CacheKey key{};
  key.req_id = req_id;
  key.model_id = model_id;
  key.prefix_id = prefix_id;
  return key;
}

struct TestCacheTableHeader {
  uint64_t version_num;
  uint64_t num_caches;
  uint64_t num_cache_indices;
};

struct TestCacheSummary {
  int64_t cache_id;
  uint64_t num_blocks;
  uint64_t batch_size;
  uint64_t tensor_size;
  uint64_t stride;
  uint64_t placement;
  uint64_t num_tensors;
  bool remote_accessible;
  uint32_t cache_mem_type;
  uint64_t tensor_addresses[0];
};

}  // namespace data_cache_engine_test

}  // namespace llm

#endif  // CANN_LLM_DATADIST_TESTS_DATA_CACHE_ENGINE_TEST_HELPERS_H_
