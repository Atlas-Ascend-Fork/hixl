/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <map>
#include <memory>
#include <string>
#include <gtest/gtest.h>
#include "llm_datadist_v2.h"
#include "depends/mmpa/src/mmpa_stub.h"
#include "depends/llm_datadist/src/data_cache_engine_test_helper.h"
#include "depends/ascendcl/src/ascendcl_stub.h"
#include "depends/slog/src/slog_stub.h"

namespace llm {
class CacheCopyLogBoundTest : public ::testing::Test {
 public:
  CacheCopyLogBoundTest() : transfer_engine_(0) {}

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

TEST_F(CacheCopyLogBoundTest, DstBlockOutOfRangeLogsDstBlockCount) {
  std::map<ge::AscendString, ge::AscendString> options;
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

  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  const std::string kExpectedLog = "dst_block_index:64 out of range [0, 64)";
  log_capture->AddCapturePattern(kExpectedLog);
  log_capture->SetLevelInfo();
  llm::SlogStub::SetInstance(log_capture);

  CopyCacheParam cache_param{};
  cache_param.src_cache_id = src_cache.cache_id;
  cache_param.dst_cache_id = dst_cache.cache_id;
  cache_param.copy_block_infos.emplace_back(0, 64);
  EXPECT_EQ(cache_engine_.CopyCache(cache_param), ge::LLM_PARAM_INVALID);
  EXPECT_TRUE(log_capture->IsPatternCaptured(kExpectedLog));
  llm::SlogStub::SetInstance(nullptr);
}
}  // namespace llm
