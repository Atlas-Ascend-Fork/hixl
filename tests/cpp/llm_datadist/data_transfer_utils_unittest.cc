/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#define private public
#include "data_transfer/data_transfer_utils.h"
#include "data_transfer/h2d_data_transfer_job.h"
#undef private
#include "depends/ascendcl/src/ascendcl_stub.h"
#include "depends/llm_datadist/src/data_cache_engine_test_helper.h"
#include "llm_datadist/llm_engine_types.h"

namespace llm {
namespace {
class BatchPutStub : public HcclApiStub {
 public:
  explicit BatchPutStub(uint32_t fail_batch) : fail_batch_(fail_batch) {}

  HcclResult HcclBatchPut(HcclComm comm, uint32_t remote_rank, HcclOneSideOpDesc *desc, uint32_t desc_num,
                          aclrtStream stream) override {
    (void)comm;
    (void)remote_rank;
    (void)stream;
    batch_sizes_.push_back(desc_num);
    first_task_ids_.push_back(reinterpret_cast<uintptr_t>(desc[0].localAddr));
    return (fail_batch_ != 0U && batch_sizes_.size() == fail_batch_) ? HCCL_E_INTERNAL : HCCL_SUCCESS;
  }

  void DisableFailure() {
    fail_batch_ = 0U;
  }

  const std::vector<uint32_t> &BatchSizes() const {
    return batch_sizes_;
  }

  const std::vector<uintptr_t> &FirstTaskIds() const {
    return first_task_ids_;
  }

 private:
  uint32_t fail_batch_;
  std::vector<uint32_t> batch_sizes_;
  std::vector<uintptr_t> first_task_ids_;
};

std::list<HcclOneSideOpDesc> MakeTasks(size_t task_num) {
  std::list<HcclOneSideOpDesc> tasks;
  for (size_t i = 0U; i < task_num; ++i) {
    tasks.emplace_back(HcclOneSideOpDesc{reinterpret_cast<void *>(i + 1U), nullptr, 1U, HCCL_DATA_TYPE_INT8});
  }
  return tasks;
}
}  // namespace

class DataTransferUtilsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    MockMmpaForHcclApi::Install();
    AclRuntimeStub::SetInstance(std::make_shared<AclRuntimeStub>());
    auto stub = std::make_unique<BatchPutStub>(0U);
    stub_ = stub.get();
    HcclApiStub::SetStub(std::move(stub));
    ASSERT_EQ(CommAdapter::GetInstance().Initialize(), ge::SUCCESS);

    entity_.SetEntityCommInfo(
        std::make_shared<EntityCommInfo>(reinterpret_cast<HcclComm>(1U), std::vector<void *>{}, 1, 1));
  }

  void TearDown() override {
    entity_.Finalize();
    CommAdapter::GetInstance().Finalize();
    HcclApiStub::ResetStub();
    AclRuntimeStub::Reset();
    MockMmpaForHcclApi::Reset();
  }

  BatchPutStub *stub_ = nullptr;
  CommEntity entity_{0U, 1U, 0U, 0U, 0U};
};

TEST_F(DataTransferUtilsTest, SendsAllTasksWhenEveryBatchSucceeds) {
  auto tasks = MakeTasks(128U);
  aclrtEvent event = nullptr;

  EXPECT_EQ(DataTransferUtils::SendCache(nullptr, entity_, tasks, event), ge::SUCCESS);
  EXPECT_TRUE(tasks.empty());
  ASSERT_NE(event, nullptr);
  EXPECT_EQ(stub_->BatchSizes(), (std::vector<uint32_t>{64U, 64U}));
  EXPECT_EQ(stub_->FirstTaskIds(), (std::vector<uintptr_t>{1U, 65U}));
  EXPECT_EQ(aclrtDestroyEvent(event), ACL_SUCCESS);
}

TEST_F(DataTransferUtilsTest, RetainsFailedBatchAndRetriesOnlyUnsubmittedTasks) {
  auto stub = std::make_unique<BatchPutStub>(2U);
  stub_ = stub.get();
  HcclApiStub::SetStub(std::move(stub));
  auto tasks = MakeTasks(128U);
  aclrtEvent event = nullptr;

  EXPECT_NE(DataTransferUtils::SendCache(nullptr, entity_, tasks, event), ge::SUCCESS);
  EXPECT_EQ(tasks.size(), 64U);
  EXPECT_EQ(stub_->BatchSizes(), (std::vector<uint32_t>{64U, 64U}));
  EXPECT_EQ(stub_->FirstTaskIds(), (std::vector<uintptr_t>{1U, 65U}));

  stub_->DisableFailure();
  EXPECT_EQ(DataTransferUtils::SendCache(nullptr, entity_, tasks, event), ge::SUCCESS);
  EXPECT_TRUE(tasks.empty());
  ASSERT_NE(event, nullptr);
  EXPECT_EQ(stub_->BatchSizes(), (std::vector<uint32_t>{64U, 64U, 64U}));
  EXPECT_EQ(stub_->FirstTaskIds(), (std::vector<uintptr_t>{1U, 65U, 65U}));
  EXPECT_EQ(aclrtDestroyEvent(event), ACL_SUCCESS);
}

namespace {
class H2DEventTrackingAclStub : public AclRuntimeStub {
 public:
  explicit H2DEventTrackingAclStub(bool fail_record, uint32_t fail_destroy_count = 0U)
      : fail_record_(fail_record), fail_destroy_count_(fail_destroy_count) {}

  aclError aclrtCreateEvent(aclrtEvent *event) override {
    const auto ret = AclRuntimeStub::aclrtCreateEvent(event);
    if (ret == ACL_SUCCESS) {
      created_events_.fetch_add(1U);
    }
    return ret;
  }

  aclError aclrtDestroyEvent(aclrtEvent event) override {
    const uint32_t attempt = destroy_attempts_.fetch_add(1U);
    if (attempt < fail_destroy_count_) {
      return ACL_ERROR_RT_INTERNAL_ERROR;
    }
    destroyed_events_.fetch_add(1U);
    return AclRuntimeStub::aclrtDestroyEvent(event);
  }

  aclError aclrtRecordEvent(aclrtEvent event, aclrtStream stream) override {
    (void)event;
    (void)stream;
    return fail_record_ ? ACL_ERROR_RT_INTERNAL_ERROR : ACL_SUCCESS;
  }

  aclError aclrtQueryEventStatus(aclrtEvent event, aclrtEventRecordedStatus *status) override {
    (void)event;
    *status = ACL_EVENT_RECORDED_STATUS_NOT_READY;
    return ACL_SUCCESS;
  }

  aclError aclrtMemcpy(void *dst, size_t dest_max, const void *src, size_t count, aclrtMemcpyKind kind) override {
    (void)dst;
    (void)dest_max;
    (void)src;
    (void)count;
    (void)kind;
    return ACL_SUCCESS;
  }

  uint32_t CreatedEvents() const {
    return created_events_.load();
  }

  uint32_t DestroyAttempts() const {
    return destroy_attempts_.load();
  }

  uint32_t DestroyedEvents() const {
    return destroyed_events_.load();
  }

 private:
  bool fail_record_;
  uint32_t fail_destroy_count_;
  std::atomic<uint32_t> created_events_{0U};
  std::atomic<uint32_t> destroy_attempts_{0U};
  std::atomic<uint32_t> destroyed_events_{0U};
};

std::vector<uint8_t> MakeH2DRequestBuffer(uint64_t block_size) {
  constexpr size_t kNumTransferInfos = 3U;
  std::vector<uint8_t> req_buf(sizeof(TransferCacheReq) + kNumTransferInfos * sizeof(TransferInfo), 0U);
  auto *req = reinterpret_cast<TransferCacheReq *>(req_buf.data());
  req->is_pull_block = 1U;
  req->block_size = block_size;
  req->dst_addr_count = 1U;
  req->buffer_info_count = 1U;
  req->transfer_infos[0].dst_addr = reinterpret_cast<void *>(0x20000000U);
  req->transfer_infos[1].buffer_info = BufferInfo{0U, 1U};
  req->transfer_infos[2].buffer_info = BufferInfo{0U, 1U};
  return req_buf;
}

CacheEntry MakeH2DHostCacheEntry(uint64_t block_size) {
  CacheEntry entry{};
  entry.num_blocks = 1U;
  entry.batch_size = 1U;
  entry.stride = block_size;
  entry.tensor_size = block_size;
  entry.placement = CachePlacement::HOST;
  entry.cache_addrs.emplace_back(
      std::shared_ptr<void>(new uint8_t[block_size](), [](void *p) { delete[] static_cast<uint8_t *>(p); }));
  return entry;
}
}  // namespace

TEST_F(DataTransferUtilsTest, H2DDataTransferJobDestroysPendingEventOnEarlyDestruction) {
  constexpr uint64_t kBlockSize = 4096U;
  constexpr size_t kPoolSize = 64UL * 1024UL * 1024UL;
  auto acl_stub = std::make_shared<H2DEventTrackingAclStub>(false);
  AclRuntimeStub::SetInstance(acl_stub);

  LlmMemPool npu_pool;
  ASSERT_EQ(npu_pool.Initialize(reinterpret_cast<void *>(0x10000000U), kPoolSize), ge::SUCCESS);
  CacheManager cache_manager;
  cache_manager.SetNpuMemPool(&npu_pool);
  auto req_buf = MakeH2DRequestBuffer(kBlockSize);
  entity_.SetCacheManager(&cache_manager);
  entity_.info_.local_req_ptr = req_buf.data();

  auto cache_entry = MakeH2DHostCacheEntry(kBlockSize);
  {
    H2DDataTransferJob job;
    ASSERT_EQ(job.Initialize(cache_entry, entity_, 0U), ge::SUCCESS);
    bool is_done = false;
    for (int32_t i = 0; i < 200 && acl_stub->CreatedEvents() == 0U; ++i) {
      ASSERT_EQ(job.Process(is_done), ge::SUCCESS);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_FALSE(is_done);
    ASSERT_GT(acl_stub->CreatedEvents(), 0U);
    EXPECT_EQ(acl_stub->DestroyedEvents(), 0U);
  }
  EXPECT_EQ(acl_stub->DestroyedEvents(), acl_stub->CreatedEvents());
  entity_.SetCacheManager(nullptr);
  entity_.info_.local_req_ptr = nullptr;
}

TEST_F(DataTransferUtilsTest, H2DDataTransferJobDestroysEventOnRecordFailure) {
  constexpr uint64_t kBlockSize = 4096U;
  constexpr size_t kPoolSize = 64UL * 1024UL * 1024UL;
  auto acl_stub = std::make_shared<H2DEventTrackingAclStub>(true);
  AclRuntimeStub::SetInstance(acl_stub);

  LlmMemPool npu_pool;
  ASSERT_EQ(npu_pool.Initialize(reinterpret_cast<void *>(0x10000000U), kPoolSize), ge::SUCCESS);
  CacheManager cache_manager;
  cache_manager.SetNpuMemPool(&npu_pool);
  auto req_buf = MakeH2DRequestBuffer(kBlockSize);
  entity_.SetCacheManager(&cache_manager);
  entity_.info_.local_req_ptr = req_buf.data();

  auto cache_entry = MakeH2DHostCacheEntry(kBlockSize);
  {
    H2DDataTransferJob job;
    ASSERT_EQ(job.Initialize(cache_entry, entity_, 0U), ge::SUCCESS);
    bool is_done = false;
    ge::Status status = ge::SUCCESS;
    for (int32_t i = 0; i < 200 && status == ge::SUCCESS; ++i) {
      status = job.Process(is_done);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_NE(status, ge::SUCCESS);
    ASSERT_GT(acl_stub->CreatedEvents(), 0U);
    for (const auto &buffer_context : job.buffers_) {
      EXPECT_EQ(buffer_context.event, nullptr);
    }
  }
  EXPECT_EQ(acl_stub->DestroyAttempts(), acl_stub->CreatedEvents());
  EXPECT_EQ(acl_stub->DestroyedEvents(), acl_stub->CreatedEvents());
  entity_.SetCacheManager(nullptr);
  entity_.info_.local_req_ptr = nullptr;
}

TEST_F(DataTransferUtilsTest, H2DDataTransferJobRetriesEventDestroyInDestructorAfterRecordFailure) {
  constexpr uint64_t kBlockSize = 4096U;
  constexpr size_t kPoolSize = 64UL * 1024UL * 1024UL;
  auto acl_stub = std::make_shared<H2DEventTrackingAclStub>(true, 1U);
  AclRuntimeStub::SetInstance(acl_stub);

  LlmMemPool npu_pool;
  ASSERT_EQ(npu_pool.Initialize(reinterpret_cast<void *>(0x10000000U), kPoolSize), ge::SUCCESS);
  CacheManager cache_manager;
  cache_manager.SetNpuMemPool(&npu_pool);
  auto req_buf = MakeH2DRequestBuffer(kBlockSize);
  entity_.SetCacheManager(&cache_manager);
  entity_.info_.local_req_ptr = req_buf.data();

  auto cache_entry = MakeH2DHostCacheEntry(kBlockSize);
  {
    H2DDataTransferJob job;
    ASSERT_EQ(job.Initialize(cache_entry, entity_, 0U), ge::SUCCESS);
    bool is_done = false;
    ge::Status status = ge::SUCCESS;
    for (int32_t i = 0; i < 200 && status == ge::SUCCESS; ++i) {
      status = job.Process(is_done);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_NE(status, ge::SUCCESS);
    ASSERT_EQ(acl_stub->CreatedEvents(), 1U);
    EXPECT_EQ(acl_stub->DestroyAttempts(), 1U);
    EXPECT_EQ(acl_stub->DestroyedEvents(), 0U);
    bool has_pending_event = false;
    for (const auto &buffer_context : job.buffers_) {
      if (buffer_context.event != nullptr) {
        has_pending_event = true;
      }
    }
    EXPECT_TRUE(has_pending_event);
  }
  EXPECT_EQ(acl_stub->DestroyAttempts(), 2U);
  EXPECT_EQ(acl_stub->DestroyedEvents(), acl_stub->CreatedEvents());
  entity_.SetCacheManager(nullptr);
  entity_.info_.local_req_ptr = nullptr;
}
}  // namespace llm
