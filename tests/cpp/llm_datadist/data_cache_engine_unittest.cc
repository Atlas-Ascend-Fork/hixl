/**
 * Copyright (c) 2025 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <cstdint>
#include <cstddef>
#include <map>
#include <utility>
#include <memory>
#include <dirent.h>
#include <sys/stat.h>
#include <gtest/gtest.h>
#include "cache_mgr/comm_mem_manager.h"
#include "common/transfer_request_validation.h"
#include "transfer_engine/comm_transfer_engine.h"
#include "data_transfer/d2h_data_transfer_job.h"
#include "data_transfer/data_transfer_client.h"
#include "llm_datadist_v2.h"
#include "depends/mmpa/src/mmpa_stub.h"
#include "depends/llm_datadist/src/data_cache_engine_test_helper.h"
#include "depends/ascendcl/src/ascendcl_stub.h"
#define private public
#include "utils/cache_access_table.h"
#undef private
#include "utils/task_batcher.h"
#include "acl/acl.h"
#include "llm_datadist/llm_engine_types.h"
#include "data_cache_engine/data_cache_engine_test_helpers.h"

namespace llm {

using namespace data_cache_engine_test;

namespace {
int32_t FindFsmThreadId() {
  DIR *dir = opendir("/proc/self/task");
  if (dir == nullptr) {
    return -1;
  }
  int32_t found = -1;
  const dirent *entry = nullptr;
  while ((entry = readdir(dir)) != nullptr) {
    if (entry->d_name[0] == '.') {
      continue;
    }
    const std::string tid(entry->d_name);
    std::ifstream comm("/proc/self/task/" + tid + "/comm");
    std::string name;
    if (std::getline(comm, name) && name == "ge_llm_fsm") {
      found = std::stoi(tid);
      break;
    }
  }
  closedir(dir);
  return found;
}
bool ReadThreadCpuTicks(int32_t tid, uint64_t &ticks) {
  std::ifstream stat("/proc/" + std::to_string(tid) + "/stat");
  std::string line;
  if (!std::getline(stat, line)) {
    return false;
  }
  const auto comm_end = line.rfind(") ");
  if (comm_end == std::string::npos) {
    return false;
  }
  std::istringstream fields(line.substr(comm_end + 2U));
  std::string skip;
  for (int32_t i = 0; i < 11; ++i) {
    if (!(fields >> skip)) {
      return false;
    }
  }
  uint64_t utime = 0U;
  uint64_t stime = 0U;
  if (!(fields >> utime >> stime)) {
    return false;
  }
  ticks = utime + stime;
  return true;
}
}  // namespace

TEST(DataTransferTaskGeneratorTest, LargeBlockPreservesTailRange) {
  constexpr uint32_t kBufferSize = 32U * 1024U * 1024U;
  constexpr uint32_t kBlockSize = kBufferSize + 4U;
  constexpr int64_t kTensorSize = static_cast<int64_t>(kBlockSize) + kBufferSize;

  DataTransferTaskGenerator generator(1U, 2U, kBufferSize);
  std::vector<TransferBlocksTask> tasks;
  ASSERT_EQ(generator.GenerateTasks(kTensorSize, kBlockSize, tasks), ge::SUCCESS);
  std::vector<TransferBlockSpan> transfer_spans;
  for (const auto &task : tasks) {
    if (task.task_type == 1) {
      transfer_spans.emplace_back(task.block_span);
    }
  }

  ASSERT_EQ(transfer_spans.size(), 3U);
  EXPECT_EQ(transfer_spans[0].tensor_offset, 0U);
  EXPECT_EQ(transfer_spans[0].size, kBufferSize);
  EXPECT_EQ(transfer_spans[1].tensor_offset, kBufferSize);
  EXPECT_EQ(transfer_spans[1].size, 4U);
  EXPECT_EQ(transfer_spans[2].tensor_offset, kBlockSize);
  EXPECT_EQ(transfer_spans[2].size, kBufferSize);
}

TEST(DataTransferTaskGeneratorTest, RejectsNegativeTensorSizeAndZeroBlockSize) {
  DataTransferTaskGenerator generator(1U, 2U, 4096U);
  std::vector<TransferBlocksTask> tasks;
  EXPECT_EQ(generator.GenerateTasks(-1024, 512U, tasks), ge::LLM_PARAM_INVALID);
  EXPECT_EQ(generator.GenerateTasks(1024, 0U, tasks), ge::LLM_PARAM_INVALID);
  EXPECT_EQ(generator.GenerateTasks(static_cast<int64_t>(60 * 1024U) + 1, 1U, tasks), ge::LLM_PARAM_INVALID);
  uint64_t block_index = 0U;
  EXPECT_EQ(generator.GenerateTasks(0U, 1U, &block_index, tasks), ge::LLM_PARAM_INVALID);

  EXPECT_EQ(transfer_request_validation::CheckD2hBlockSize(UINT32_MAX), ge::SUCCESS);
  EXPECT_EQ(transfer_request_validation::CheckD2hBlockSize(static_cast<uint64_t>(UINT32_MAX) + 1ULL),
            ge::LLM_PARAM_INVALID);
  EXPECT_EQ(transfer_request_validation::CheckD2hPullSize(static_cast<uint64_t>(INT64_MAX)), ge::SUCCESS);
  EXPECT_EQ(transfer_request_validation::CheckD2hPullSize(static_cast<uint64_t>(INT64_MAX) + 1ULL),
            ge::LLM_PARAM_INVALID);
}

TEST(CommEntityManagerTest, IdleFsmThreadDoesNotBusySpin) {
  llm::MockMmpaForHcclApi::Install();
  llm::AclRuntimeStub::SetInstance(std::make_shared<llm::AclRuntimeStub>());
  llm::CommAdapter::GetInstance().Initialize();
  llm::CommEntityManager manager;
  llm::CacheManager cache_manager;
  llm::CommTransferEngine transfer_engine(0);
  llm::CommMemManager comm_mem_manager;
  transfer_engine.SetCommEntityManager(&manager);
  transfer_engine.SetCacheManager(&cache_manager);
  comm_mem_manager.Initialize(&transfer_engine);
  llm::GlobalMemManager::GetInstance().Initialize(&transfer_engine);
  ASSERT_EQ(transfer_engine.Initialize({}), ge::SUCCESS);
  ASSERT_EQ(manager.Initialize(true), ge::SUCCESS);

  int32_t tid = -1;
  const auto name_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (std::chrono::steady_clock::now() < name_deadline && tid < 0) {
    tid = FindFsmThreadId();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_GT(tid, 0);
  uint64_t before = 0U;
  ASSERT_TRUE(ReadThreadCpuTicks(tid, before));
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  uint64_t after = 0U;
  ASSERT_TRUE(ReadThreadCpuTicks(tid, after));
  // 300 ms at 100 Hz is 30 ticks on a busy core. An idle wait stays near zero.
  EXPECT_LT(after - before, 6U);

  const auto stop = std::chrono::steady_clock::now();
  manager.Finalize();
  const auto stop_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - stop).count();
  EXPECT_LT(stop_ms, 1000);

  llm::GlobalMemManager::GetInstance().Finalize();
  transfer_engine.Finalize();
  comm_mem_manager.Finalize();
  llm::CommAdapter::GetInstance().Finalize();
  llm::AclRuntimeStub::Reset();
  llm::MockMmpaForHcclApi::Reset();
}

class CountingEntity : public llm::CommEntity {
 public:
  using llm::CommEntity::CommEntity;
  ge::Status Finalize(bool force = false) override {
    (void)force;
    ++finalize_calls;
    return ge::SUCCESS;
  }
  int finalize_calls{0};
};

TEST(CommEntityManagerTest, DestroyEntityReclaimsEntitiesOfSameCluster) {
  llm::CommEntityManager manager;
  auto first = std::make_shared<llm::CommEntity>(0U, 1U, 0U, 0U, 0U);
  auto second = std::make_shared<llm::CommEntity>(2U, 1U, 0U, 0U, 0U);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(manager.AddEntity(1U, first), ge::SUCCESS);
  EXPECT_EQ(manager.AddEntity(1U, second), ge::SUCCESS);
  // 同一 cluster 的两个 entity 都保留在 entity_map_（cluster 映射仅指向最新）
  EXPECT_EQ(manager.GetEntitySize(), 2U);
  EXPECT_EQ(manager.DestroyEntity(1U), ge::SUCCESS);
  // 全部回收，不留下无法按 cluster 触达的孤儿
  EXPECT_EQ(manager.GetEntitySize(), 0U);
}

TEST(CommEntityManagerTest, DeleteEntitiesKeepsLiveMappingForSameCluster) {
  llm::CommEntityManager manager;
  auto destroyed = std::make_shared<llm::CommEntity>(0U, 1U, 0U, 0U, 0U);
  auto live = std::make_shared<llm::CommEntity>(2U, 1U, 0U, 0U, 0U);
  ASSERT_NE(destroyed, nullptr);
  ASSERT_NE(live, nullptr);
  destroyed->MarkEntityDestroyed();
  live->MarkEntityIdle();
  EXPECT_EQ(manager.AddEntity(1U, destroyed), ge::SUCCESS);
  EXPECT_EQ(manager.AddEntity(1U, live), ge::SUCCESS);
  manager.DeleteEntities();
  EXPECT_EQ(manager.GetEntitySize(), 1U);
  EXPECT_EQ(manager.GetEntityByRemoteClusterId(1U), live);
}

TEST(CommEntityManagerTest, DestroyEntitySkipsAlreadyDestroyedEntity) {
  llm::CommEntityManager manager;
  auto destroyed = std::make_shared<CountingEntity>(0U, 1U, 0U, 0U, 0U);
  destroyed->MarkEntityDestroyed();
  EXPECT_EQ(manager.AddEntity(1U, destroyed), ge::SUCCESS);
  EXPECT_EQ(manager.DestroyEntity(1U), ge::SUCCESS);
  EXPECT_EQ(destroyed->finalize_calls, 0);
  EXPECT_EQ(manager.GetEntitySize(), 0U);
}

TEST_F(DataCacheEngineTest, LlmDataDistV2ApiTest) {
  llm::CommAdapter::GetInstance().Finalize();
  llm::LLMDataDistV2 llm_data_dist(2);
  std::map<ge::AscendString, ge::AscendString> default_options{
      {llm::LLM_OPTION_ROLE, llm::kDecoder},
      {ge::OPTION_EXEC_DEVICE_ID, "0"},
      {llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME, "600000"},
      {llm::LLM_OPTION_MEM_POOL_CONFIG, "{\"memory_size\": 102428800}"}};

  EXPECT_EQ(llm_data_dist.LLMDataDistInitialize(default_options), ge::SUCCESS);
  llm::Cache cache;
  llm::CacheDesc cache_desc{};
  cache_desc.num_tensors = 8;
  cache_desc.shape = {4, 128};
  cache_desc.data_type = ge::DT_INT32;
  cache_desc.placement = 1;
  std::vector<llm::CacheKey> cache_keys;
  EXPECT_EQ(llm_data_dist.AllocateCache(cache_desc, cache, cache_keys), ge::SUCCESS);

  cache_desc.shape = {1, 10 * 1024 * 1024};
  EXPECT_EQ(llm_data_dist.AllocateCache(cache_desc, cache, cache_keys), ge::LLM_OUT_OF_MEMORY);

  llm::CacheKey cache_key{};
  cache_key.prompt_cluster_id = 0;
  cache_key.prompt_cache_id = 1;
  llm::PullCacheParam pull_cache_param{};
  pull_cache_param.size = 128 * 4;
  pull_cache_param.batch_index = 1;
  EXPECT_EQ(llm_data_dist.PullCache(cache.cache_id, cache_key, pull_cache_param), ge::LLM_NOT_YET_LINK);
  EXPECT_EQ(llm_data_dist.DeallocateCache(cache.cache_id), ge::SUCCESS);
  EXPECT_EQ(llm_data_dist.RemoveCacheKey(cache_key), ge::SUCCESS);

  EXPECT_EQ(llm_data_dist.CheckCapacity(1024), ge::SUCCESS);
}

namespace {
struct TestCacheIndex {
  int64_t cache_id;
  uint64_t req_id;
  uint64_t model_id;
};
std::vector<uint8_t> MakeCacheTable(uint64_t version, const std::vector<int64_t> &cache_ids,
                                    const std::vector<TestCacheIndex> &indices) {
  const size_t header_size = sizeof(TestCacheTableHeader);
  const size_t summary_size = sizeof(TestCacheSummary) * cache_ids.size();
  const size_t index_size = sizeof(TestCacheIndex) * indices.size();
  std::vector<uint8_t> buffer(header_size + summary_size + index_size, 0U);
  auto *header = reinterpret_cast<TestCacheTableHeader *>(buffer.data());
  header->version_num = version;
  header->num_caches = cache_ids.size();
  header->num_cache_indices = indices.size();
  for (size_t i = 0U; i < cache_ids.size(); ++i) {
    auto *summary = reinterpret_cast<TestCacheSummary *>(buffer.data() + header_size + i * sizeof(TestCacheSummary));
    summary->cache_id = cache_ids[i];
    summary->batch_size = 1U;
    summary->tensor_size = 64U;
    summary->stride = 64U;
    summary->placement = 1U;
    summary->remote_accessible = true;
    summary->cache_mem_type = 0U;
  }
  auto *cache_indices = reinterpret_cast<TestCacheIndex *>(buffer.data() + header_size + summary_size);
  for (size_t i = 0U; i < indices.size(); ++i) {
    cache_indices[i] = indices[i];
  }
  return buffer;
}
std::vector<uint8_t> MakeTruncatedSummaryTable(uint64_t version, int64_t first_cache_id, int64_t second_cache_id) {
  auto buffer = MakeCacheTable(version, {first_cache_id, second_cache_id}, {});
  auto *second_summary =
      reinterpret_cast<TestCacheSummary *>(buffer.data() + sizeof(TestCacheTableHeader) + sizeof(TestCacheSummary));
  second_summary->num_tensors = 1U;
  return buffer;
}
void ExpectCacheTableState(const llm::CacheAccessTable &cache_table, uint64_t version, int64_t cache_id,
                           uint64_t req_id, uint64_t model_id) {
  EXPECT_EQ(cache_table.version_num_, version);
  ASSERT_EQ(cache_table.cache_id_to_entry_.size(), 1U);
  EXPECT_EQ(cache_table.cache_id_to_entry_.count(cache_id), 1U);
  ASSERT_EQ(cache_table.cache_key_to_cache_id_.size(), 1U);
  EXPECT_EQ(cache_table.cache_key_to_cache_id_.at(std::make_pair(req_id, model_id)), cache_id);
}
}  // namespace

TEST(CacheAccessTableTest, LoadFromBufferSummaryFailureKeepsSnapshot) {
  llm::CacheAccessTable cache_table;
  auto valid_table = MakeCacheTable(7U, {101}, {{101, 11U, 22U}});
  ASSERT_EQ(cache_table.LoadFromBuffer(valid_table.data(), valid_table.size()), ge::SUCCESS);

  std::vector<uint8_t> short_header(sizeof(TestCacheTableHeader) - 1U, 0U);
  EXPECT_EQ(cache_table.LoadFromBuffer(short_header.data(), short_header.size()), ge::LLM_PARAM_INVALID);
  ExpectCacheTableState(cache_table, 7U, 101, 11U, 22U);

  auto invalid_table = MakeTruncatedSummaryTable(8U, 202, 303);
  EXPECT_EQ(cache_table.LoadFromBuffer(invalid_table.data(), invalid_table.size()), ge::LLM_PARAM_INVALID);
  ExpectCacheTableState(cache_table, 7U, 101, 11U, 22U);
  EXPECT_EQ(cache_table.cache_id_to_entry_.count(202), 0U);
  EXPECT_EQ(cache_table.cache_id_to_entry_.count(303), 0U);
}

TEST(CacheAccessTableTest, LoadFromBufferRejectsTruncatedSubsequentSummaryHeader) {
  llm::CacheAccessTable cache_table;
  auto valid_table = MakeCacheTable(7U, {101}, {{101, 11U, 22U}});
  ASSERT_EQ(cache_table.LoadFromBuffer(valid_table.data(), valid_table.size()), ge::SUCCESS);

  EXPECT_EQ(cache_table.LoadFromBuffer(nullptr, sizeof(TestCacheTableHeader)), ge::LLM_PARAM_INVALID);
  ExpectCacheTableState(cache_table, 7U, 101, 11U, 22U);

  auto exhausted_table = MakeCacheTable(8U, {202, 303}, {});
  auto *first_summary = reinterpret_cast<TestCacheSummary *>(exhausted_table.data() + sizeof(TestCacheTableHeader));
  first_summary->num_tensors = sizeof(TestCacheSummary) / sizeof(uint64_t);
  EXPECT_EQ(cache_table.LoadFromBuffer(exhausted_table.data(), exhausted_table.size()), ge::LLM_PARAM_INVALID);
  ExpectCacheTableState(cache_table, 7U, 101, 11U, 22U);

  auto partial_table = MakeCacheTable(9U, {202, 303}, {});
  auto *partial_first = reinterpret_cast<TestCacheSummary *>(partial_table.data() + sizeof(TestCacheTableHeader));
  partial_first->num_tensors = 1U;
  EXPECT_EQ(cache_table.LoadFromBuffer(partial_table.data(), partial_table.size()), ge::LLM_PARAM_INVALID);
  ExpectCacheTableState(cache_table, 7U, 101, 11U, 22U);
}

TEST(CacheAccessTableTest, LoadFromBufferIndexFailureKeepsSnapshot) {
  llm::CacheAccessTable cache_table;
  auto valid_table = MakeCacheTable(7U, {101}, {{101, 11U, 22U}});
  ASSERT_EQ(cache_table.LoadFromBuffer(valid_table.data(), valid_table.size()), ge::SUCCESS);

  auto invalid_table = MakeCacheTable(8U, {202}, {{202, 33U, 44U}, {999, 55U, 66U}});
  EXPECT_EQ(cache_table.LoadFromBuffer(invalid_table.data(), invalid_table.size()), ge::FAILED);
  ExpectCacheTableState(cache_table, 7U, 101, 11U, 22U);
  EXPECT_EQ(cache_table.cache_id_to_entry_.count(202), 0U);
  EXPECT_EQ(cache_table.cache_key_to_cache_id_.count(std::make_pair(33U, 44U)), 0U);
}

TEST(CacheAccessTableTest, LoadFromBufferAllowsSameIdRetryAfterSummaryFailure) {
  llm::CacheAccessTable cache_table;
  auto invalid_table = MakeTruncatedSummaryTable(8U, 101, 202);
  ASSERT_EQ(cache_table.LoadFromBuffer(invalid_table.data(), invalid_table.size()), ge::LLM_PARAM_INVALID);

  auto retry_table = MakeCacheTable(9U, {101}, {{101, 11U, 22U}});
  ASSERT_EQ(cache_table.LoadFromBuffer(retry_table.data(), retry_table.size()), ge::SUCCESS);
  ExpectCacheTableState(cache_table, 9U, 101, 11U, 22U);
  EXPECT_EQ(cache_table.cache_id_to_entry_.count(202), 0U);
}

TEST(CacheAccessTableTest, LoadFromBufferAllowsDifferentIdRetryAfterSummaryFailure) {
  llm::CacheAccessTable cache_table;
  auto invalid_table = MakeTruncatedSummaryTable(8U, 101, 202);
  ASSERT_EQ(cache_table.LoadFromBuffer(invalid_table.data(), invalid_table.size()), ge::LLM_PARAM_INVALID);

  auto retry_table = MakeCacheTable(9U, {202}, {{202, 33U, 44U}});
  ASSERT_EQ(cache_table.LoadFromBuffer(retry_table.data(), retry_table.size()), ge::SUCCESS);
  ExpectCacheTableState(cache_table, 9U, 202, 33U, 44U);
  EXPECT_EQ(cache_table.cache_id_to_entry_.count(101), 0U);
}

TEST(CacheAccessTableTest, LoadFromBufferValidSnapshotControl) {
  llm::CacheAccessTable cache_table;
  auto valid_table = MakeCacheTable(7U, {101}, {{101, 11U, 22U}});
  ASSERT_EQ(cache_table.LoadFromBuffer(valid_table.data(), valid_table.size()), ge::SUCCESS);
  ExpectCacheTableState(cache_table, 7U, 101, 11U, 22U);

  auto replacement_table = MakeCacheTable(8U, {202}, {{202, 33U, 44U}});
  ASSERT_EQ(cache_table.LoadFromBuffer(replacement_table.data(), replacement_table.size()), ge::SUCCESS);
  ExpectCacheTableState(cache_table, 8U, 202, 33U, 44U);
  EXPECT_EQ(cache_table.cache_id_to_entry_.count(101), 0U);
}

namespace {
struct ScopedAclRuntimeStub {
  explicit ScopedAclRuntimeStub(AclRuntimeStub *stub) : stub_(stub) {
    AclRuntimeStub::Install(stub_);
  }
  ~ScopedAclRuntimeStub() {
    AclRuntimeStub::UnInstall(stub_);
  }
  AclRuntimeStub *stub_;
};

class CacheAccessTableAclStub final : public AclRuntimeStub {
 public:
  aclError aclrtMalloc(void **devPtr, size_t size, aclrtMemMallocPolicy policy) override {
    const aclError ret = AclRuntimeStub::aclrtMalloc(devPtr, size, policy);
    if (ret == ACL_SUCCESS) {
      ++malloc_count;
      last_malloc_size = size;
    }
    return ret;
  }

  aclError aclrtFree(void *devPtr) override {
    ++free_count;
    if (events != nullptr) {
      events->emplace_back("aclrtFree");
    }
    return AclRuntimeStub::aclrtFree(devPtr);
  }

  aclError aclrtMemcpy(void *dst, size_t dest_max, const void *src, size_t count, aclrtMemcpyKind kind) override {
    ++memcpy_count;
    if (fail_next_memcpy) {
      fail_next_memcpy = false;
      return ACL_ERROR_RT_INTERNAL_ERROR;
    }
    return AclRuntimeStub::aclrtMemcpy(dst, dest_max, src, count, kind);
  }

  bool fail_next_memcpy = false;
  int malloc_count = 0;
  int free_count = 0;
  int memcpy_count = 0;
  size_t last_malloc_size = 0U;
  std::vector<std::string> *events = nullptr;
};

class RecordingOrderTransferEngine final : public CommTransferEngine {
 public:
  explicit RecordingOrderTransferEngine(std::vector<std::string> &events) : CommTransferEngine(0U), events_(events) {}

  ge::Status RegisterMem(void *addr, uint64_t size, CommMemType type, void *&handle) override {
    (void)size;
    (void)type;
    handle = addr;
    events_.emplace_back("RegisterMem");
    return ge::SUCCESS;
  }

  ge::Status UnregisterMem(void *handle) override {
    (void)handle;
    events_.emplace_back("UnregisterMem");
    if (fail_next_unregister) {
      fail_next_unregister = false;
      return ge::FAILED;
    }
    return ge::SUCCESS;
  }

  bool fail_next_unregister = false;

 private:
  std::vector<std::string> &events_;
};
}  // namespace

TEST(CacheAccessTableTest, UpdaterInitializeFreesBufferAndAllowsRetryWhenMemcpyFails) {
  CacheAccessTableAclStub acl_stub;
  acl_stub.fail_next_memcpy = true;
  ScopedAclRuntimeStub stub_guard(&acl_stub);

  CacheAccessTableUpdater updater;
  EXPECT_NE(updater.Initialize(false), ge::SUCCESS);
  EXPECT_EQ(acl_stub.malloc_count, 1);
  EXPECT_EQ(acl_stub.free_count, 1);
  EXPECT_EQ(updater.GetDevBufferAndSize().first, nullptr);
  EXPECT_EQ(updater.GetDevBufferAndSize().second, 0U);

  // Retry with enable=true must allocate a full 1 MiB buffer instead of returning early with stale state.
  ASSERT_EQ(updater.Initialize(true), ge::SUCCESS);
  EXPECT_EQ(acl_stub.malloc_count, 2);
  EXPECT_EQ(acl_stub.last_malloc_size, kCacheAccessTableBufferSize);
  EXPECT_NE(updater.GetDevBufferAndSize().first, nullptr);
  EXPECT_EQ(updater.GetDevBufferAndSize().second, kCacheAccessTableBufferSize);

  updater.Finalize();
  EXPECT_EQ(acl_stub.free_count, 2);
  EXPECT_EQ(updater.GetDevBufferAndSize().first, nullptr);
  EXPECT_EQ(updater.GetDevBufferAndSize().second, 0U);
}

TEST(CacheAccessTableTest, UpdaterInitializeDisabledRetryWritesSentinelAfterMemcpyFailure) {
  CacheAccessTableAclStub acl_stub;
  acl_stub.fail_next_memcpy = true;
  ScopedAclRuntimeStub stub_guard(&acl_stub);

  CacheAccessTableUpdater updater;
  EXPECT_NE(updater.Initialize(false), ge::SUCCESS);
  ASSERT_EQ(updater.Initialize(false), ge::SUCCESS);
  EXPECT_EQ(acl_stub.malloc_count, 2);
  EXPECT_EQ(acl_stub.free_count, 1);
  EXPECT_EQ(acl_stub.memcpy_count, 2);
  const auto buf_and_size = updater.GetDevBufferAndSize();
  ASSERT_NE(buf_and_size.first, nullptr);
  ASSERT_EQ(buf_and_size.second, sizeof(TestCacheTableHeader));
  const auto *header = reinterpret_cast<const TestCacheTableHeader *>(buf_and_size.first);
  EXPECT_EQ(header->version_num, UINT64_MAX);
}

TEST(CacheAccessTableTest, SharedDevBufferUnrefUnregistersMemBeforeFree) {
  std::vector<std::string> events;
  CacheAccessTableAclStub acl_stub;
  acl_stub.events = &events;
  ScopedAclRuntimeStub stub_guard(&acl_stub);
  RecordingOrderTransferEngine transfer_engine(events);
  ASSERT_EQ(GlobalMemManager::GetInstance().Initialize(&transfer_engine), ge::SUCCESS);

  SharedDevBuffer shared_buffer;
  void *buf = shared_buffer.GetOrCreateBuffer(64U, &transfer_engine);
  ASSERT_NE(buf, nullptr);
  shared_buffer.Unref();
  GlobalMemManager::GetInstance().Finalize(&transfer_engine);

  const std::vector<std::string> expected = {"RegisterMem", "UnregisterMem", "aclrtFree"};
  EXPECT_EQ(events, expected);
  EXPECT_EQ(shared_buffer.buffer_, nullptr);
  EXPECT_EQ(shared_buffer.mem_register_handle_, nullptr);
}

TEST(CacheAccessTableTest, SharedDevBufferUnrefKeepsBufferAndHandleWhenUnregisterFails) {
  std::vector<std::string> events;
  CacheAccessTableAclStub acl_stub;
  acl_stub.events = &events;
  ScopedAclRuntimeStub stub_guard(&acl_stub);
  RecordingOrderTransferEngine transfer_engine(events);
  transfer_engine.fail_next_unregister = true;
  ASSERT_EQ(GlobalMemManager::GetInstance().Initialize(&transfer_engine), ge::SUCCESS);

  SharedDevBuffer shared_buffer;
  void *buf = shared_buffer.GetOrCreateBuffer(64U, &transfer_engine);
  ASSERT_NE(buf, nullptr);
  shared_buffer.Unref();

  EXPECT_EQ(acl_stub.free_count, 0);
  EXPECT_EQ(shared_buffer.buffer_, buf);
  EXPECT_NE(shared_buffer.mem_register_handle_, nullptr);

  // Subsequent acquisition reuses the still-registered buffer and succeeds on Unref retry.
  EXPECT_EQ(shared_buffer.GetOrCreateBuffer(64U, &transfer_engine), buf);
  shared_buffer.Unref();
  GlobalMemManager::GetInstance().Finalize(&transfer_engine);

  const std::vector<std::string> expected = {"RegisterMem", "UnregisterMem", "UnregisterMem", "aclrtFree"};
  EXPECT_EQ(events, expected);
  EXPECT_EQ(acl_stub.free_count, 1);
  EXPECT_EQ(shared_buffer.buffer_, nullptr);
  EXPECT_EQ(shared_buffer.mem_register_handle_, nullptr);
}
}  // namespace llm
