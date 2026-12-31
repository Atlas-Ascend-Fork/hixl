/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <memory>
#include <vector>
#include <map>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <gtest/gtest.h>
#include <gmock/gmock.h>

#define private public
#include "cs/channel/hcomm_host_channel.h"
#include "cs/hixl_cs_client.h"
#include "engine/session/transfer_request_manager.h"
#include "engine/transport/ub_multi_channel_transport.h"
#undef private
#include "engine/hixl_client/hixl_client_test_helpers.h"

using namespace ::testing;

namespace hixl {

using namespace hixl_client_test;

// ===================== UbMultiChannelTransport 用例 =====================
class UbMultiChannelTransportUTest : public HixlClientUTest {};

static std::unique_ptr<UbMultiChannelTransport> MakeUbMultiTransport(
    const std::map<CommType, std::pair<HixlCSClient *, HixlCSClient *>> &clients) {
  auto transport =
      hixl::MakeUnique<UbMultiChannelTransport>("local_engine", "remote_engine", std::map<CommType, EndpointPair>{});
  for (const auto &[type, pair] : clients) {
    MultiChannelDispatcher &dispatcher = transport->dispatchers_[type];
    dispatcher.handles_ = {static_cast<HixlClientHandle>(pair.first), static_cast<HixlClientHandle>(pair.second)};
    EXPECT_EQ(dispatcher.InitPool(kDefaultSplitBatchSize), SUCCESS);
  }
  return transport;
}

TEST_F(UbMultiChannelTransportUTest, RegisterMemTargetsAllWorkerHandles) {
  HixlCSClient d2d_client1, d2d_client2, h2h_client1, h2h_client2;
  ASSERT_EQ(CreateStatusHostClient(d2d_client1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(d2d_client2), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(h2h_client1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(h2h_client2), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_D2D, {&d2d_client1, &d2d_client2}},
                                         {CommType::COMM_TYPE_UB_H2H, {&h2h_client1, &h2h_client2}}});
  int32_t buf = 0;
  const auto info = MakeHostMemInfo(&buf);
  ASSERT_EQ(transport->RegisterMem(info), SUCCESS);
  // 本用例只验证多 worker 视图定位：host 内存注册到 H2H 链路的全部 worker（2 个）
  // 幂等/精确注销/段清理与基类同路径，由基类套件及 RollsBackCleanly 用例覆盖
  EXPECT_EQ(transport->handle_to_mem_record_.at(info.mem_handle).handles.size(), 2U);
}

TEST_F(UbMultiChannelTransportUTest, RegisterMemDeviceMemTargetsD2DAndD2H) {
  HixlCSClient d2d_a, d2d_b, d2h_a, d2h_b;
  ASSERT_EQ(CreateStatusHostClient(d2d_a), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(d2d_b), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(d2h_a), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(d2h_b), SUCCESS);
  auto transport = MakeUbMultiTransport(
      {{CommType::COMM_TYPE_UB_D2D, {&d2d_a, &d2d_b}}, {CommType::COMM_TYPE_UB_D2H, {&d2h_a, &d2h_b}}});
  int32_t buf = 0;
  const auto info = MakeDeviceMemInfo(&buf);
  ASSERT_EQ(transport->RegisterMem(info), SUCCESS);
  // device 内存注册到 D2H + D2D 两条链路各 2 个 worker
  EXPECT_EQ(transport->handle_to_mem_record_.at(info.mem_handle).handles.size(), 4U);
  EXPECT_EQ(transport->DeregisterMem(info.mem_handle), SUCCESS);
}

TEST_F(UbMultiChannelTransportUTest, AsyncAllCompletedConvergesToCompleted) {
  HixlCSClient d2d_client, h2h_client;
  ASSERT_EQ(CreateStatusHostClient(d2d_client), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(h2h_client), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_D2D, {&d2d_client, &d2d_client}},
                                         {CommType::COMM_TYPE_UB_H2H, {&h2h_client, &h2h_client}}});
  // 全部子请求终态为 COMPLETED → COMPLETED 并整笔淘汰
  TransferReq fake_req = reinterpret_cast<TransferReq>(0x5000);
  TransferReq fake_sub_req2 = reinterpret_cast<TransferReq>(0x5001);
  UbMultiChannelTransport::SubReqList sub_reqs;
  sub_reqs.push_back({CommType::COMM_TYPE_UB_D2D, fake_req, TransferStatus::COMPLETED});
  sub_reqs.push_back({CommType::COMM_TYPE_UB_H2H, fake_sub_req2, TransferStatus::COMPLETED});
  ASSERT_EQ(transport->async_workers_.Insert(fake_req, std::move(sub_reqs)), SUCCESS);

  TransferStatus status = TransferStatus::FAILED;
  EXPECT_EQ(transport->GetTransferStatus(fake_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  EXPECT_EQ(transport->async_workers_.Size(), 0U);
}

TEST_F(UbMultiChannelTransportUTest, AsyncPartialWaitingReturnsWaiting) {
  HixlCSClient d2d_client, h2h_client;
  ASSERT_EQ(CreateStatusHostClient(d2d_client), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(h2h_client), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_D2D, {&d2d_client, &d2d_client}},
                                         {CommType::COMM_TYPE_UB_H2H, {&h2h_client, &h2h_client}}});
  // 向 d2d dispatcher 注入已完成 WorkerEntry，向 h2h dispatcher 注入 PENDING WorkerEntry
  // （transport 对所有非 COMPLETED 子请求都会下查 dispatcher；WAITING 非终态，
  //   H2H 的 PENDING entry 经 HixlCSClientQueryCompleteStatus 查到 WAITING）
  TransferReq d2d_sub_req = reinterpret_cast<TransferReq>(0x6000);
  MultiChannelDispatcher::WorkerEntry done_entry{};
  done_entry.client_idx = 0U;
  done_entry.handle = reinterpret_cast<CompleteHandle>(d2d_sub_req);
  done_entry.state = MultiChannelDispatcher::WorkerState::COMPLETED;
  ASSERT_EQ(transport->dispatchers_[CommType::COMM_TYPE_UB_D2D].async_workers_.Insert(
                d2d_sub_req, std::vector<MultiChannelDispatcher::WorkerEntry>{done_entry}),
            SUCCESS);

  uint64_t h2h_flag = 0U;
  std::unique_ptr<CompleteHandleInfo> pending_handle(MakeHostCompleteHandle(&h2h_flag));
  TransferReq h2h_sub_req = reinterpret_cast<TransferReq>(0x6600);
  MultiChannelDispatcher::WorkerEntry pending_entry{};
  pending_entry.client_idx = 0U;
  pending_entry.handle = pending_handle.get();
  pending_entry.state = MultiChannelDispatcher::WorkerState::PENDING;
  ASSERT_EQ(transport->dispatchers_[CommType::COMM_TYPE_UB_H2H].async_workers_.Insert(
                h2h_sub_req, std::vector<MultiChannelDispatcher::WorkerEntry>{pending_entry}),
            SUCCESS);

  TransferReq fake_req = reinterpret_cast<TransferReq>(0x6500);
  UbMultiChannelTransport::SubReqList sub_reqs;
  sub_reqs.push_back({CommType::COMM_TYPE_UB_D2D, d2d_sub_req, TransferStatus::WAITING});
  sub_reqs.push_back({CommType::COMM_TYPE_UB_H2H, h2h_sub_req, TransferStatus::WAITING});
  ASSERT_EQ(transport->async_workers_.Insert(fake_req, std::move(sub_reqs)), SUCCESS);

  TransferStatus status = TransferStatus::FAILED;
  EXPECT_EQ(transport->GetTransferStatus(fake_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);
  EXPECT_EQ(transport->async_workers_.Size(), 1U);
  transport->dispatchers_[CommType::COMM_TYPE_UB_H2H].async_workers_.Clear();
}

TEST_F(UbMultiChannelTransportUTest, AsyncAnyFailureConvergesToFailed) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_D2D, {&client, &client}}});
  TransferReq fake_req = reinterpret_cast<TransferReq>(0x6000);
  TransferReq failed_sub_req = reinterpret_cast<TransferReq>(0x6001);
  // sub1 已终态缓存；sub2 走自然失败路径：dispatcher 级收敛返回 SUCCESS + FAILED
  UbMultiChannelTransport::SubReqList sub_reqs;
  sub_reqs.push_back({CommType::COMM_TYPE_UB_D2D, fake_req, TransferStatus::COMPLETED});
  sub_reqs.push_back({CommType::COMM_TYPE_UB_D2D, failed_sub_req, TransferStatus::WAITING});
  ASSERT_EQ(transport->async_workers_.Insert(fake_req, std::move(sub_reqs)), SUCCESS);
  MultiChannelDispatcher::WorkerEntry failed_entry{};
  failed_entry.client_idx = 0U;
  failed_entry.state = MultiChannelDispatcher::WorkerState::FAILED;
  ASSERT_EQ(transport->dispatchers_[CommType::COMM_TYPE_UB_D2D].async_workers_.Insert(
                failed_sub_req, std::vector<MultiChannelDispatcher::WorkerEntry>{failed_entry}),
            SUCCESS);

  TransferStatus status = TransferStatus::WAITING;
  EXPECT_EQ(transport->GetTransferStatus(fake_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::FAILED);
  EXPECT_EQ(transport->async_workers_.Size(), 0U);
}

TEST_F(UbMultiChannelTransportUTest, FinalizeClearsAllState) {
  HixlCSClient client1, client2;
  ASSERT_EQ(CreateStatusHostClient(client1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(client2), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_D2D, {&client1, &client2}}});
  int32_t buf = 0;
  const auto info = MakeHostMemInfo(&buf);
  ASSERT_EQ(transport->RegisterMem(info), SUCCESS);
  EXPECT_EQ(transport->handle_to_mem_record_.size(), 1U);

  EXPECT_EQ(transport->Finalize(), SUCCESS);
  EXPECT_EQ(transport->handle_to_mem_record_.size(), 0U);
  EXPECT_EQ(transport->connected_types_.size(), 0U);
  EXPECT_EQ(transport->local_segments_.size(), 0U);
  EXPECT_EQ(transport->remote_segments_.size(), 0U);
}

TEST_F(UbMultiChannelTransportUTest, CheckStatusEmptyReturnsFailed) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_D2D, {&client, &client}}});
  TransferStatus status = TransferStatus::COMPLETED;
  EXPECT_EQ(transport->GetTransferStatus(reinterpret_cast<TransferReq>(0x7777), status), FAILED);
  EXPECT_EQ(status, TransferStatus::FAILED);
}

TEST_F(UbMultiChannelTransportUTest, CheckStatusInvalidReqReturnsParamInvalid) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_D2D, {&client, &client}}});
  // 先放一条非目标记录，使 async_workers_ 非空，才能走到 find 分支
  ASSERT_EQ(transport->async_workers_.Insert(reinterpret_cast<TransferReq>(0x1111), {}), SUCCESS);
  TransferStatus status = TransferStatus::COMPLETED;
  EXPECT_EQ(transport->GetTransferStatus(reinterpret_cast<TransferReq>(0x7777), status), PARAM_INVALID);
}

TEST_F(UbMultiChannelTransportUTest, ConnectWithoutDispatchersReturnsFailed) {
  auto transport = MakeUbMultiTransport({});
  EXPECT_EQ(transport->Connect(kDefaultTimeoutMs), FAILED);
}

TEST_F(UbMultiChannelTransportUTest, ConnectNonLazyAlreadyConnectedShortCircuits) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_D2D, {&client, &client}}});
  transport->connected_types_.insert(CommType::COMM_TYPE_UB_D2D);
  EXPECT_EQ(transport->Connect(kDefaultTimeoutMs), ALREADY_CONNECTED);
}

TEST_F(UbMultiChannelTransportUTest, ConnectLazyDefersAndRejectsRepeat) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_H2H, {&client, &client}}});
  transport->lazy_mode_ = true;
  EXPECT_EQ(transport->Connect(kDefaultTimeoutMs), SUCCESS);
  EXPECT_EQ(transport->connect_triggered_, true);
  EXPECT_EQ(transport->Connect(kDefaultTimeoutMs), ALREADY_CONNECTED);
}

TEST_F(UbMultiChannelTransportUTest, EnsureLinksConnectedUnknownTypeFails) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_H2H, {&client, &client}}});
  EXPECT_EQ(transport->EnsureLinksConnected({CommType::COMM_TYPE_UB_D2D}, kDefaultTimeoutMs), FAILED);
  EXPECT_TRUE(transport->connected_types_.empty());
}

TEST_F(UbMultiChannelTransportUTest, EnsureLinksConnectedKnownTypeIsNoopWhenConnected) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_H2H, {&client, &client}}});
  transport->connected_types_.insert(CommType::COMM_TYPE_UB_H2H);
  EXPECT_EQ(transport->EnsureLinksConnected({CommType::COMM_TYPE_UB_H2H}, kDefaultTimeoutMs), SUCCESS);
  EXPECT_EQ(transport->connected_types_.size(), 1U);
}

TEST_F(UbMultiChannelTransportUTest, RegisterMemPartialFailureRollsBackCleanly) {
  HixlCSClient ok_client;
  HixlCSClient fail_client;
  ASSERT_EQ(CreateStatusHostClient(ok_client), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(fail_client), SUCCESS);
  // 预注册重叠区间，使 fail_client 的 RegMem 因内存重叠返回 PARAM_INVALID
  MemHandle pre_handle = nullptr;
  CommMem pre_mem{};
  pre_mem.type = COMM_MEM_TYPE_HOST;
  pre_mem.addr = reinterpret_cast<void *>(0x5000U);
  pre_mem.size = sizeof(int32_t);
  ASSERT_EQ(fail_client.RegMem(nullptr, &pre_mem, &pre_handle), SUCCESS);

  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_H2H, {&ok_client, &fail_client}}});
  const auto info = MakeHostMemInfo(reinterpret_cast<int32_t *>(0x5000U));
  EXPECT_EQ(transport->RegisterMem(info), PARAM_INVALID);
  // P2-1：部分失败回滚后 mem_handles_ 无孤儿句柄
  EXPECT_TRUE(transport->mem_handles_[CommType::COMM_TYPE_UB_H2H].empty());
  // 不留半注册记录，本地段同步清理
  EXPECT_TRUE(transport->handle_to_mem_record_.empty());
  EXPECT_TRUE(transport->local_segments_.empty());
  // 回滚后 ok_client 已干净，与另一个干净 client 组成双 worker 重新注册成功
  HixlCSClient ok_client2;
  ASSERT_EQ(CreateStatusHostClient(ok_client2), SUCCESS);
  auto transport2 = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_H2H, {&ok_client, &ok_client2}}});
  ASSERT_EQ(transport2->RegisterMem(info), SUCCESS);
  EXPECT_EQ(transport2->handle_to_mem_record_.at(info.mem_handle).handles.size(), 2U);
}

TEST_F(UbMultiChannelTransportUTest, RecordAsyncWorkersAllNullRejected) {
  MultiChannelDispatcher dispatcher;
  dispatcher.handles_ = {reinterpret_cast<HixlClientHandle>(0x1000)};
  TransferReq req = reinterpret_cast<TransferReq>(0x7777);
  TransferReq token = nullptr;
  ASSERT_EQ(TransferRequestManager::AllocateId(token), SUCCESS);
  std::vector<MultiChannelDispatcher::WorkerEntry> entries(2U);
  entries[0].client_idx = 0U;
  entries[1].client_idx = 1U;
  EXPECT_EQ(dispatcher.RecordAsyncWorkers(req, entries, token), PARAM_INVALID);
  EXPECT_EQ(dispatcher.async_workers_.Size(), 0U);
}

TEST_F(UbMultiChannelTransportUTest, RecordAsyncWorkersReusedHandleDoesNotOverwriteInflightReq) {
  MultiChannelDispatcher dispatcher;
  dispatcher.handles_ = {reinterpret_cast<HixlClientHandle>(0x1000), reinterpret_cast<HixlClientHandle>(0x2000)};
  CompleteHandle reused_handle = reinterpret_cast<CompleteHandle>(0x3001);
  CompleteHandle req1_worker1 = reinterpret_cast<CompleteHandle>(0x3002);
  CompleteHandle req2_worker1 = reinterpret_cast<CompleteHandle>(0x3003);

  TransferReq token1 = nullptr;
  ASSERT_EQ(TransferRequestManager::AllocateId(token1), SUCCESS);
  TransferReq req1 = nullptr;
  std::vector<MultiChannelDispatcher::WorkerEntry> entries1 = {{0U, reused_handle}, {1U, req1_worker1}};
  ASSERT_EQ(dispatcher.RecordAsyncWorkers(req1, std::move(entries1), token1), SUCCESS);
  ASSERT_NE(req1, nullptr);

  TransferReq token2 = nullptr;
  ASSERT_EQ(TransferRequestManager::AllocateId(token2), SUCCESS);
  TransferReq req2 = nullptr;
  std::vector<MultiChannelDispatcher::WorkerEntry> entries2 = {{0U, reused_handle}, {1U, req2_worker1}};
  ASSERT_EQ(dispatcher.RecordAsyncWorkers(req2, std::move(entries2), token2), SUCCESS);
  ASSERT_NE(req2, nullptr);

  EXPECT_NE(req1, req2);
  ASSERT_EQ(dispatcher.async_workers_.Size(), 2U);
  ASSERT_EQ(dispatcher.async_workers_.entries_.count(req1), 1U);
  ASSERT_EQ(dispatcher.async_workers_.entries_.count(req2), 1U);
  EXPECT_EQ(dispatcher.async_workers_.entries_.at(req1).value[1].handle, req1_worker1);
  EXPECT_EQ(dispatcher.async_workers_.entries_.at(req2).value[1].handle, req2_worker1);
}

TEST_F(HixlClientUTest, UbClientTransportTransferAsyncReusedSubReqDoesNotOverwriteInflightReq) {
  class ReusingSubReqUbTransport : public UbClientTransport {
   public:
    explicit ReusingSubReqUbTransport(std::map<CommType, HixlClientHandle> handles)
        : UbClientTransport(std::move(handles)) {}

   protected:
    Status SubmitDescsForType(CommType type, const std::vector<TransferOpDesc> &, bool, uint32_t, bool,
                              TransferReq &req) override {
      if (type == CommType::COMM_TYPE_UB_D2D) {
        req = reused_d2d_req_;
      } else {
        req = (h2h_calls_++ == 0U) ? h2h_req1_ : h2h_req2_;
      }
      return SUCCESS;
    }

   private:
    TransferReq reused_d2d_req_{reinterpret_cast<TransferReq>(0x4001)};
    TransferReq h2h_req1_{reinterpret_cast<TransferReq>(0x4002)};
    TransferReq h2h_req2_{reinterpret_cast<TransferReq>(0x4003)};
    size_t h2h_calls_{0U};
  };

  ReusingSubReqUbTransport transport({});
  SetupUbTransportWithSegments(transport);
  const std::vector<TransferOpDesc> descs = {{0x1000, 0x3000, 64U}, {0x5000, 0x7000, 64U}};

  TransferReq req1 = nullptr;
  ASSERT_EQ(transport.TransferAsync(descs, WRITE, req1), SUCCESS);
  ASSERT_NE(req1, nullptr);

  TransferReq req2 = nullptr;
  ASSERT_EQ(transport.TransferAsync(descs, WRITE, req2), SUCCESS);
  ASSERT_NE(req2, nullptr);

  EXPECT_NE(req1, req2);
  ASSERT_EQ(transport.async_workers_.Size(), 2U);
  EXPECT_EQ(transport.async_workers_.entries_.at(req1).value.size(), 2U);
  EXPECT_EQ(transport.async_workers_.entries_.at(req2).value.size(), 2U);
  EXPECT_NE(transport.async_workers_.entries_.at(req1).value[1].req,
            transport.async_workers_.entries_.at(req2).value[1].req);
}

namespace {
class ScopedNextIdExhaustion {
 public:
  ScopedNextIdExhaustion() : saved_(TransferRequestManager::next_id_.load(std::memory_order_relaxed)) {
    TransferRequestManager::next_id_.store(std::numeric_limits<uintptr_t>::max(), std::memory_order_relaxed);
  }
  ~ScopedNextIdExhaustion() {
    TransferRequestManager::next_id_.store(saved_, std::memory_order_relaxed);
  }

 private:
  uintptr_t saved_;
};
}  // namespace

TEST_F(HixlClientUTest, UbClientTransportTransferAsyncAllocatesTokenBeforeSubmit) {
  class CountingUbTransport : public UbClientTransport {
   public:
    explicit CountingUbTransport(std::map<CommType, HixlClientHandle> handles)
        : UbClientTransport(std::move(handles)) {}
    size_t submit_calls{0U};

   protected:
    Status SubmitDescsForType(CommType, const std::vector<TransferOpDesc> &, bool, uint32_t, bool,
                              TransferReq &req) override {
      ++submit_calls;
      req = reinterpret_cast<TransferReq>(0x4100);
      return SUCCESS;
    }
  };

  ScopedNextIdExhaustion exhausted;
  CountingUbTransport transport({});
  SetupUbTransportWithSegments(transport);
  const std::vector<TransferOpDesc> descs = {{0x1000, 0x3000, 64U}, {0x5000, 0x7000, 64U}};
  TransferReq req = nullptr;
  EXPECT_EQ(transport.TransferAsync(descs, WRITE, req), RESOURCE_EXHAUSTED);
  EXPECT_EQ(transport.submit_calls, 0U);
  EXPECT_EQ(req, nullptr);
  EXPECT_EQ(transport.async_workers_.Size(), 0U);
}

TEST_F(UbMultiChannelTransportUTest, MultiChannelDispatcherSubmitAsyncAllocatesTokenBeforeSubmit) {
  ScopedNextIdExhaustion exhausted;
  MultiChannelDispatcher dispatcher;
  dispatcher.handles_ = {nullptr};
  TransferReq req = nullptr;
  const std::vector<TransferOpDesc> one_desc = {{0x1000, 0x2000, 64U}};
  EXPECT_EQ(dispatcher.Submit(one_desc, false, 0U, MultiChannelDispatcher::SubmitMode::ASYNC, &req),
            RESOURCE_EXHAUSTED);
  EXPECT_EQ(req, nullptr);
  EXPECT_EQ(dispatcher.async_workers_.Size(), 0U);

  dispatcher.handles_ = {nullptr, nullptr};
  dispatcher.split_batch_size_ = 1U;
  const std::vector<TransferOpDesc> two_descs = {{0x1000, 0x2000, 64U}, {0x3000, 0x4000, 64U}};
  EXPECT_EQ(dispatcher.Submit(two_descs, false, 0U, MultiChannelDispatcher::SubmitMode::ASYNC, &req),
            RESOURCE_EXHAUSTED);
  EXPECT_EQ(req, nullptr);
  EXPECT_EQ(dispatcher.async_workers_.Size(), 0U);
}

TEST_F(UbMultiChannelTransportUTest, FinalizeUnregistersMemBeforeDestroy) {
  HixlCSClient c1;
  HixlCSClient c2;
  ASSERT_EQ(CreateStatusHostClient(c1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(c2), SUCCESS);
  // 若 Finalize 只清记账不 Unreg，c1/c2 上残留 0x5000 注册，第二次注册将因重叠失败
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_H2H, {&c1, &c2}}});
  const auto info = MakeHostMemInfo(reinterpret_cast<int32_t *>(0x5000U));
  ASSERT_EQ(transport->RegisterMem(info), SUCCESS);
  EXPECT_EQ(transport->Finalize(), SUCCESS);

  auto transport2 = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_H2H, {&c1, &c2}}});
  EXPECT_EQ(transport2->RegisterMem(info), SUCCESS);
}

TEST_F(UbMultiChannelTransportUTest, ImportRemoteMemTargetsAllWorkerHandles) {
  HixlCSClient c1;
  HixlCSClient c2;
  ASSERT_EQ(CreateStatusHostClient(c1), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(c2), SUCCESS);
  auto transport = MakeUbMultiTransport({{CommType::COMM_TYPE_UB_H2H, {&c1, &c2}}});
  transport->connected_types_.insert(CommType::COMM_TYPE_UB_H2H);
  EXPECT_EQ(transport->ImportRemoteMem("not-json", 1000U), PARAM_INVALID);
  EXPECT_TRUE(transport->remote_mem_changed_);

  // Valid empty JSON succeeds on worker 0; null worker 1 verifies every worker handle is visited.
  transport->dispatchers_[CommType::COMM_TYPE_UB_H2H].handles_[1] = nullptr;
  EXPECT_EQ(transport->ImportRemoteMem("[]", 1000U), PARAM_INVALID);
}

namespace {
CompleteHandleInfo *AllocateHostChannelSlot(HcommHostChannel &channel, uint64_t initial_flag, int32_t &out_idx) {
  constexpr uint32_t kRoceCompleteMagicForTest = 0x524F4345U;
  out_idx = channel.AcquireFlagIndex();
  EXPECT_GE(out_idx, 0);
  if (out_idx < 0) {
    return nullptr;
  }
  auto *handle = new CompleteHandleInfo{};
  handle->magic = kRoceCompleteMagicForTest;
  handle->flag_index = out_idx;
  handle->flag_address = &channel.flag_queue_[static_cast<size_t>(out_idx)];
  channel.live_handles_[static_cast<size_t>(out_idx)] = handle;
  channel.flag_queue_[static_cast<size_t>(out_idx)] = initial_flag;
  return handle;
}

class ControlledUbTransport : public UbClientTransport {
 public:
  ControlledUbTransport() : UbClientTransport({}) {}

  using UbClientTransport::DrainPartialSubReqs;
  using UbClientTransport::SubmitAndRecordAsyncTable;

  Status h2h_submit_ret{SUCCESS};
  Status d2d_check_ret{SUCCESS};
  Status h2h_check_ret{SUCCESS};
  TransferStatus d2d_status{TransferStatus::COMPLETED};
  TransferStatus h2h_status{TransferStatus::COMPLETED};
  uint32_t d2d_waiting_polls{0U};
  uint32_t h2h_waiting_polls{0U};
  uint32_t d2d_polls{0U};
  uint32_t h2h_polls{0U};
  bool d2d_always_waiting{false};

 protected:
  Status SubmitDescsForType(CommType type, const std::vector<TransferOpDesc> &, bool, uint32_t, bool,
                            TransferReq &req) override {
    if (type == CommType::COMM_TYPE_UB_D2D) {
      req = reinterpret_cast<TransferReq>(0x6101);
      return SUCCESS;
    }
    if (h2h_submit_ret != SUCCESS) {
      return h2h_submit_ret;
    }
    req = reinterpret_cast<TransferReq>(0x6102);
    return SUCCESS;
  }

  Status CheckSubReqStatus(const SubReq &sub, TransferStatus &sub_status) override {
    if (sub.type == CommType::COMM_TYPE_UB_D2D) {
      ++d2d_polls;
      if (d2d_always_waiting || d2d_polls <= d2d_waiting_polls) {
        sub_status = TransferStatus::WAITING;
        return SUCCESS;
      }
      sub_status = d2d_status;
      return d2d_check_ret;
    }
    ++h2h_polls;
    if (h2h_polls <= h2h_waiting_polls) {
      sub_status = TransferStatus::WAITING;
      return SUCCESS;
    }
    sub_status = h2h_status;
    return h2h_check_ret;
  }
};
}  // namespace

TEST_F(UbMultiChannelTransportUTest, MultiChannelDispatcherPartialSubmitDrainsHandlesAndReclaimsSlots) {
  HixlCSClient c0;
  HixlCSClient c1;
  ASSERT_EQ(CreateStatusHostClient(c0), SUCCESS);
  ASSERT_EQ(CreateStatusHostClient(c1), SUCCESS);
  auto *ch0 = dynamic_cast<HcommHostChannel *>(c0.client_channel_.get());
  ASSERT_NE(ch0, nullptr);
  MultiChannelDispatcher dispatcher;
  dispatcher.handles_ = {static_cast<HixlClientHandle>(&c0), static_cast<HixlClientHandle>(&c1)};

  int32_t idx0 = -1;
  CompleteHandleInfo *h0 = AllocateHostChannelSlot(*ch0, 1ULL, idx0);
  ASSERT_NE(h0, nullptr);
  std::vector<MultiChannelDispatcher::WorkerResult> partial_results = {{h0}, {nullptr}};
  TransferReq req = nullptr;
  EXPECT_EQ(
      dispatcher.CollectAsyncWorkers(RESOURCE_EXHAUSTED, partial_results, &req, reinterpret_cast<TransferReq>(0x9001)),
      RESOURCE_EXHAUSTED);
  EXPECT_EQ(req, nullptr);
  EXPECT_EQ(dispatcher.async_workers_.Size(), 0U);
  EXPECT_EQ(ch0->live_handles_[static_cast<size_t>(idx0)], nullptr);
  EXPECT_EQ(ch0->flag_queue_[static_cast<size_t>(idx0)], 0ULL);
  EXPECT_EQ(ch0->top_index_, ch0->live_handles_.size());

  int32_t idx1 = -1;
  CompleteHandleInfo *h1 = AllocateHostChannelSlot(*ch0, 1ULL, idx1);
  ASSERT_NE(h1, nullptr);
  std::vector<MultiChannelDispatcher::WorkerResult> record_fail_results = {{h1}};
  EXPECT_EQ(dispatcher.CollectAsyncWorkers(SUCCESS, record_fail_results, &req, nullptr), PARAM_INVALID);
  EXPECT_EQ(ch0->live_handles_[static_cast<size_t>(idx1)], nullptr);
  EXPECT_EQ(ch0->top_index_, ch0->live_handles_.size());
}

TEST_F(HixlClientUTest, UbClientTransportPartialAsyncSubmitDrainsEarlierSubReq) {
  ControlledUbTransport transport;
  SetupUbTransportWithSegments(transport);
  transport.h2h_submit_ret = RESOURCE_EXHAUSTED;
  transport.d2d_waiting_polls = 1U;
  const std::vector<TransferOpDesc> mixed_descs = {{0x1000, 0x3000, 64U}, {0x5000, 0x7000, 64U}};
  TransferReq req = nullptr;
  EXPECT_EQ(transport.TransferAsync(mixed_descs, WRITE, req), RESOURCE_EXHAUSTED);
  EXPECT_EQ(req, nullptr);
  EXPECT_EQ(transport.async_workers_.Size(), 0U);
  EXPECT_EQ(transport.d2d_polls, 2U);

  transport.d2d_always_waiting = true;
  UbClientTransport::SubReq waiting_sub{CommType::COMM_TYPE_UB_D2D, reinterpret_cast<TransferReq>(0x6101)};
  EXPECT_EQ(transport.DrainPartialSubReqs(&waiting_sub, 1U, RESOURCE_EXHAUSTED, 20U), TIMEOUT);
  EXPECT_EQ(transport.DrainPartialSubReqs(&waiting_sub, 1U, UNSUPPORTED, 10U), TIMEOUT);
  EXPECT_EQ(transport.DrainPartialSubReqs(&waiting_sub, 1U, FAILED, 10U), FAILED);

  transport.d2d_always_waiting = false;
  transport.d2d_waiting_polls = 0U;
  transport.d2d_check_ret = PARAM_INVALID;
  UbClientTransport::SubReq err_sub{CommType::COMM_TYPE_UB_D2D, reinterpret_cast<TransferReq>(0x6101)};
  EXPECT_EQ(transport.DrainPartialSubReqs(&err_sub, 1U, RESOURCE_EXHAUSTED, 10U), FAILED);
  err_sub.status = TransferStatus::WAITING;
  EXPECT_EQ(transport.DrainPartialSubReqs(&err_sub, 1U, UNSUPPORTED, 10U), FAILED);
  transport.d2d_check_ret = SUCCESS;

  transport.h2h_submit_ret = SUCCESS;
  transport.d2d_polls = 0U;
  transport.h2h_polls = 0U;
  const TransferReq dup_token = reinterpret_cast<TransferReq>(0x6200);
  ASSERT_EQ(transport.async_workers_.Insert(dup_token, {}), SUCCESS);
  std::map<CommType, std::vector<TransferOpDesc>> table;
  ASSERT_EQ(transport.ClassifyTransfers(mixed_descs, table), SUCCESS);
  EXPECT_EQ(transport.SubmitAndRecordAsyncTable(table, WRITE, dup_token, req), FAILED);
  EXPECT_EQ(transport.d2d_polls, 1U);
  EXPECT_EQ(transport.h2h_polls, 1U);
}

TEST_F(HixlClientUTest, UbClientTransportPollSubReqsPreservesTimeoutStatus) {
  ControlledUbTransport transport;
  SetupUbTransportWithSegments(transport);
  const std::vector<TransferOpDesc> mixed_descs = {{0x1000, 0x3000, 64U}, {0x5000, 0x7000, 64U}};

  transport.d2d_status = TransferStatus::TIMEOUT;
  transport.h2h_waiting_polls = 1U;
  TransferReq req = nullptr;
  ASSERT_EQ(transport.TransferAsync(mixed_descs, WRITE, req), SUCCESS);
  TransferStatus status = TransferStatus::COMPLETED;
  EXPECT_EQ(transport.GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);
  EXPECT_EQ(transport.GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::TIMEOUT);
  EXPECT_EQ(transport.async_workers_.Size(), 0U);

  // TIMEOUT takes precedence over sibling FAILED and sibling query error.
  transport.h2h_polls = 0U;
  transport.h2h_waiting_polls = 0U;
  transport.h2h_status = TransferStatus::FAILED;
  TransferReq req_failed = nullptr;
  ASSERT_EQ(transport.TransferAsync(mixed_descs, WRITE, req_failed), SUCCESS);
  EXPECT_EQ(transport.GetTransferStatus(req_failed, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::TIMEOUT);

  transport.h2h_status = TransferStatus::COMPLETED;
  transport.h2h_check_ret = FAILED;
  TransferReq req_err = nullptr;
  ASSERT_EQ(transport.TransferAsync(mixed_descs, WRITE, req_err), SUCCESS);
  EXPECT_EQ(transport.GetTransferStatus(req_err, status), FAILED);
  EXPECT_EQ(status, TransferStatus::TIMEOUT);
}

}  // namespace hixl
