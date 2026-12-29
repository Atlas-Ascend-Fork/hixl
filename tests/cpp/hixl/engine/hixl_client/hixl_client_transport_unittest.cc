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
 * @file hixl_client_transport_unittest.cc
 * @brief HixlClient 传输层断连处理、状态查询与分类用例
 */

#include <memory>
#include <vector>
#include <map>
#include <cstdint>
#include <cstddef>
#include <string>
#include <gtest/gtest.h>
#include <gmock/gmock.h>

#define private public
#include "engine/transport/direct_client_transport.h"
#include "engine/transport/direct_multi_channel_transport.h"
#undef private
#include "depends/slog/src/slog_stub.h"
#include "engine/hixl_client/hixl_client_test_helpers.h"

using namespace ::testing;

namespace hixl {

using namespace hixl_client_test;

TEST_F(HixlClientUTest, DirectClientTransportGetTransferStatusWaiting) {
  constexpr uint32_t kRoceCompleteMagicForTest = 0x524F4345U;
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client));
  uint64_t flag = 0;
  CompleteHandleInfo complete_handle{};
  complete_handle.magic = kRoceCompleteMagicForTest;
  complete_handle.flag_index = 0;
  complete_handle.flag_address = &flag;
  auto req = reinterpret_cast<TransferReq>(0x1234);
  ASSERT_EQ(transport.complete_handles_.Insert(req, static_cast<CompleteHandle>(&complete_handle)), SUCCESS);
  TransferStatus status = TransferStatus::TIMEOUT;
  EXPECT_EQ(transport.GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);
  EXPECT_EQ(transport.complete_handles_.Size(), 1U);
}

TEST_F(HixlClientUTest, DirectClientTransportDisconnectDropsInflightRequests) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client));
  const auto req = reinterpret_cast<TransferReq>(0x1234);
  ASSERT_EQ(transport.complete_handles_.Insert(req, reinterpret_cast<CompleteHandle>(0x5678)), SUCCESS);
  transport.is_connected_ = true;
  // The channel released the handle on disconnect, so the transport must not hand it out for another poll.
  ASSERT_EQ(transport.Disconnect(), SUCCESS);
  EXPECT_EQ(transport.complete_handles_.Size(), 0U);
  TransferStatus status = TransferStatus::COMPLETED;
  EXPECT_EQ(transport.GetTransferStatus(req, status), FAILED);
}

TEST_F(HixlClientUTest, DirectMultiChannelTransportDisconnectDropsInflightRequests) {
  DirectMultiChannelTransport transport("local", "remote", EndpointPair{});
  const auto req = reinterpret_cast<TransferReq>(0x1234);
  ASSERT_EQ(transport.dispatcher_.async_workers_.Insert(req, {}), SUCCESS);
  transport.is_connected_ = true;
  ASSERT_EQ(transport.Disconnect(), SUCCESS);
  EXPECT_EQ(transport.dispatcher_.async_workers_.Size(), 0U);
}

TEST_F(HixlClientUTest, UbTransportDisconnectDropsInflightRequestsOfEveryLink) {
  UbClientTransport transport({}, "local", "remote", {});
  const auto req = reinterpret_cast<TransferReq>(0x1234);
  ASSERT_EQ(transport.async_workers_.Insert(req, {}), SUCCESS);
  transport.connected_types_.insert(CommType::COMM_TYPE_UB_D2D);
  ASSERT_EQ(transport.Disconnect(), SUCCESS);
  EXPECT_EQ(transport.async_workers_.Size(), 0U);
  EXPECT_TRUE(transport.connected_types_.empty());
}

TEST_F(HixlClientUTest, HostChannelDisconnectReleasesInflightCompleteHandles) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  auto *channel = dynamic_cast<HcommHostChannel *>(client.client_channel_.get());
  ASSERT_NE(channel, nullptr);
  // Two requests are in flight; the first one even completed without ever being polled.
  const int32_t first = channel->AcquireFlagIndex();
  const int32_t second = channel->AcquireFlagIndex();
  ASSERT_GE(first, 0);
  ASSERT_GE(second, 0);
  channel->live_handles_[static_cast<size_t>(first)] = new CompleteHandleInfo{};
  channel->live_handles_[static_cast<size_t>(second)] = new CompleteHandleInfo{};
  channel->flag_queue_[static_cast<size_t>(first)] = 1U;
  ASSERT_EQ(channel->Disconnect(), SUCCESS);
  EXPECT_EQ(channel->live_handles_[static_cast<size_t>(first)], nullptr);
  EXPECT_EQ(channel->live_handles_[static_cast<size_t>(second)], nullptr);
  // A flag left raised would report the next transfer on that index as done.
  EXPECT_EQ(channel->flag_queue_[static_cast<size_t>(first)], 0U);
  EXPECT_EQ(channel->top_index_, channel->live_handles_.size());
  // Both indices are back in the queue, so a later transfer gets one of them instead of running out.
  EXPECT_EQ(channel->AcquireFlagIndex(), first);
}

TEST_F(HixlClientUTest, DirectTransportDropsInflightRequestsEvenWhenTheLinkIsAlreadyDown) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client));
  const auto req = reinterpret_cast<TransferReq>(0x1234);
  ASSERT_EQ(transport.complete_handles_.Insert(req, reinterpret_cast<CompleteHandle>(0x5678)), SUCCESS);
  // A failed reconnect leaves the transport disconnected with entries still in its table.
  ASSERT_EQ(transport.Disconnect(), SUCCESS);
  EXPECT_EQ(transport.complete_handles_.Size(), 0U);
}

TEST_F(HixlClientUTest, DirectMultiChannelTransportDropsInflightRequestsEvenWhenTheLinkIsAlreadyDown) {
  DirectMultiChannelTransport transport("local", "remote", EndpointPair{});
  ASSERT_EQ(transport.dispatcher_.async_workers_.Insert(reinterpret_cast<TransferReq>(0x1234), {}), SUCCESS);
  ASSERT_EQ(transport.Disconnect(), SUCCESS);
  EXPECT_EQ(transport.dispatcher_.async_workers_.Size(), 0U);
}

TEST_F(HixlClientUTest, UbTransportImportWithoutALinkToleratesAClosedControlConnection) {
  // The control connection is closed, so the table cannot be re-read now: the import still succeeds and
  // the table stays marked as changed, to be re-read when the first link connects.
  UbClientTransport transport({}, "local", "remote", {});
  transport.remote_mem_changed_ = false;
  ASSERT_EQ(transport.ImportRemoteMem("[]", 1000U), SUCCESS);
  EXPECT_TRUE(transport.remote_mem_changed_);
}

TEST_F(HixlClientUTest, DirectClientTransportSkipsHccsClientRegWhenLocalOnly) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  EndpointPair pair{};
  pair.type = CommType::COMM_TYPE_HCCS;
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client), "", "", pair);
  int32_t buf = 0;
  auto info = MakeHostMemInfo(&buf);
  info.mem.local_only = true;
  EXPECT_EQ(transport.RegisterMem(info), SUCCESS);
  EXPECT_TRUE(transport.handle_to_mem_handle_.empty());
  EXPECT_TRUE(transport.mem_handles_.empty());
}

TEST_F(HixlClientUTest, DirectClientTransportSkipsUbmemClientRegWhenLocalOnly) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  EndpointPair pair{};
  pair.type = CommType::COMM_TYPE_UBMEM;
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client), "", "", pair);
  int32_t buf = 0;
  auto info = MakeHostMemInfo(&buf);
  info.mem.local_only = true;
  EXPECT_EQ(transport.RegisterMem(info), SUCCESS);
  EXPECT_TRUE(transport.handle_to_mem_handle_.empty());
  EXPECT_TRUE(transport.mem_handles_.empty());
}

TEST_F(HixlClientUTest, DirectClientTransportStillRegistersRoceWhenLocalOnly) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  EndpointPair pair{};
  pair.type = CommType::COMM_TYPE_ROCE;
  DirectClientTransport transport(static_cast<HixlClientHandle>(&client), "", "", pair);
  int32_t buf = 0;
  auto info = MakeHostMemInfo(&buf);
  info.mem.local_only = true;
  EXPECT_EQ(transport.RegisterMem(info), SUCCESS);
  EXPECT_EQ(transport.handle_to_mem_handle_.size(), 1U);
  EXPECT_EQ(transport.mem_handles_.size(), 1U);
  EXPECT_EQ(transport.DeregisterMem(info.mem_handle), SUCCESS);
}

TEST_F(HixlClientUTest, UbClientTransportGetTransferStatusNoTransfer) {
  UbClientTransport transport({});

  TransferStatus status = TransferStatus::WAITING;
  EXPECT_EQ(transport.GetTransferStatus(reinterpret_cast<TransferReq>(0x1234), status), FAILED);
  EXPECT_EQ(status, TransferStatus::FAILED);
}

TEST_F(HixlClientUTest, UbClientTransportDumpIncludesEndpointPair) {
  auto handle = reinterpret_cast<HixlClientHandle>(0x1234);
  EndpointPair pair{MakeUbEp("local_eid", "remote_eid", "device"), MakeUbEp("remote_eid", "local_eid", "device"),
                    CommType::COMM_TYPE_UB_D2D};
  UbClientTransport transport({{pair.type, handle}}, "local_engine", "remote_engine", {{pair.type, pair}});
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  const std::string local_pattern = "local_endpoint:{EndpointConfig{protocol: ub_ctp, comm_id: local_eid";
  const std::string remote_pattern = "remote_endpoint:{EndpointConfig{protocol: ub_ctp, comm_id: remote_eid";
  log_capture->AddCapturePattern(local_pattern);
  log_capture->AddCapturePattern(remote_pattern);
  log_capture->SetLevelInfo();
  llm::SlogStub::SetInstance(log_capture);

  transport.Dump("unit test");

  EXPECT_TRUE(log_capture->IsPatternCaptured(local_pattern));
  EXPECT_TRUE(log_capture->IsPatternCaptured(remote_pattern));
  llm::SlogStub::SetInstance(nullptr);
}

TEST_F(HixlClientUTest, UbClientTransportDumpHandlesMissingEndpointPair) {
  auto handle = reinterpret_cast<HixlClientHandle>(0x1234);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_D2D, handle}});
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  const std::string pattern = "local_endpoint:{}, remote_endpoint:{}";
  log_capture->AddCapturePattern(pattern);
  log_capture->SetLevelInfo();
  llm::SlogStub::SetInstance(log_capture);

  transport.Dump("unit test");

  EXPECT_TRUE(log_capture->IsPatternCaptured(pattern));
  llm::SlogStub::SetInstance(nullptr);
}

TEST_F(HixlClientUTest, UbClientTransportLazyTransferSyncLogsUnavailableType) {
  UbClientTransport transport({}, "local_engine", "remote_engine");
  SetupUbTransportWithSegments(transport);
  transport.handles_.erase(CommType::COMM_TYPE_UB_H2D);
  transport.handles_.erase(CommType::COMM_TYPE_UB_H2H);
  transport.lazy_mode_ = true;
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  const std::string pattern =
      "Requested communication type:UB_H2H is unavailable, available communication types:UB_D2D,UB_D2H";
  log_capture->AddCapturePattern(pattern);
  log_capture->SetLevelInfo();
  llm::SlogStub::SetInstance(log_capture);

  TransferOpDesc op{0x5100U, 0x7100U, 0x100U};
  EXPECT_EQ(transport.TransferSync({op}, WRITE, kDefaultTimeoutMs), FAILED);

  EXPECT_TRUE(log_capture->IsPatternCaptured(pattern));
  llm::SlogStub::SetInstance(nullptr);
}

TEST_F(HixlClientUTest, UbClientTransportTransferAsyncLogsUnavailableType) {
  UbClientTransport transport({}, "local_engine", "remote_engine");
  SetupUbTransportWithSegments(transport);
  transport.handles_.erase(CommType::COMM_TYPE_UB_H2H);
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  const std::string pattern = "Requested communication type:UB_H2H is unavailable";
  log_capture->AddCapturePattern(pattern);
  log_capture->SetLevelInfo();
  llm::SlogStub::SetInstance(log_capture);

  TransferReq req = nullptr;
  TransferOpDesc op{0x5100U, 0x7100U, 0x100U};
  EXPECT_EQ(transport.TransferAsync({op}, WRITE, req), FAILED);
  EXPECT_EQ(req, nullptr);

  EXPECT_TRUE(log_capture->IsPatternCaptured(pattern));
  llm::SlogStub::SetInstance(nullptr);
}

TEST_F(HixlClientUTest, UbClientTransportTransferLogsNoAvailableTypes) {
  UbClientTransport transport({}, "local_engine", "remote_engine");
  SetupUbTransportWithSegments(transport);
  transport.handles_.clear();
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  const std::string pattern = "Requested communication type:UB_H2H is unavailable, available communication types:none";
  log_capture->AddCapturePattern(pattern);
  log_capture->SetLevelInfo();
  llm::SlogStub::SetInstance(log_capture);

  TransferOpDesc op{0x5100U, 0x7100U, 0x100U};
  EXPECT_EQ(transport.TransferSync({op}, WRITE, kDefaultTimeoutMs), FAILED);

  EXPECT_TRUE(log_capture->IsPatternCaptured(pattern));
  llm::SlogStub::SetInstance(nullptr);
}

TEST_F(HixlClientUTest, UbClientTransportGetTransferStatusInvalidReq) {
  UbClientTransport transport({});
  ASSERT_EQ(transport.async_workers_.Insert(reinterpret_cast<TransferReq>(0x1234), {}), SUCCESS);

  TransferStatus status = TransferStatus::WAITING;
  EXPECT_EQ(transport.GetTransferStatus(reinterpret_cast<TransferReq>(0x5678), status), PARAM_INVALID);
  EXPECT_EQ(status, TransferStatus::FAILED);
  EXPECT_EQ(transport.async_workers_.Size(), 1U);
}

TEST_F(HixlClientUTest, UbClientTransportGetTransferStatusWaiting) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_D2D, static_cast<HixlClientHandle>(&client)}});
  uint64_t flag = 0;
  std::unique_ptr<CompleteHandleInfo> complete_handle(MakeHostCompleteHandle(&flag));
  auto req = reinterpret_cast<TransferReq>(0x1234);
  ASSERT_EQ(transport.async_workers_.Insert(
                req, UbClientTransport::SubReqList{{CommType::COMM_TYPE_UB_D2D,
                                                    reinterpret_cast<TransferReq>(complete_handle.get())}}),
            SUCCESS);

  TransferStatus status = TransferStatus::TIMEOUT;
  EXPECT_EQ(transport.GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);
  EXPECT_EQ(transport.async_workers_.Size(), 1U);

  transport.async_workers_.Clear();
}

TEST_F(HixlClientUTest, UbClientTransportTerminalCacheSkipsCompletedSub) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_D2D, static_cast<HixlClientHandle>(&client)}});
  // 跨子请求父记录：sub1 已终态（flag=1），sub2 未终态（flag=0）
  uint64_t flag1 = 1ULL;
  uint64_t flag2 = 0;
  auto *h1 = MakeHostCompleteHandle(&flag1);
  auto *h2 = MakeHostCompleteHandle(&flag2);
  auto req = reinterpret_cast<TransferReq>(0x1234);
  ASSERT_EQ(transport.async_workers_.Insert(
                req, UbClientTransport::SubReqList{{CommType::COMM_TYPE_UB_D2D, reinterpret_cast<TransferReq>(h1)},
                                                   {CommType::COMM_TYPE_UB_D2D, reinterpret_cast<TransferReq>(h2)}}),
            SUCCESS);

  TransferStatus status = TransferStatus::TIMEOUT;
  EXPECT_EQ(transport.GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);

  // sub1 首查即终态：CS 层在 CheckStatusHost 中已 delete 该句柄（hixl_cs_client.cc ReleaseCompleteHandle）。
  // 终态缓存保证后续查询不再下查 sub1——若无缓存，下次查询将触碰已释放内存（UAF）
  flag2 = 1ULL;
  EXPECT_EQ(transport.GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  EXPECT_EQ(transport.async_workers_.Size(), 0U);
}

TEST_F(HixlClientUTest, UbClientTransportGetTransferStatusCompleted) {
  HixlCSClient client;
  ASSERT_EQ(CreateStatusHostClient(client), SUCCESS);
  UbClientTransport transport({{CommType::COMM_TYPE_UB_D2D, static_cast<HixlClientHandle>(&client)}});
  uint64_t flag = 1ULL;
  auto req = reinterpret_cast<TransferReq>(0x1234);
  ASSERT_EQ(transport.async_workers_.Insert(
                req, UbClientTransport::SubReqList{{CommType::COMM_TYPE_UB_D2D,
                                                    reinterpret_cast<TransferReq>(MakeHostCompleteHandle(&flag))}}),
            SUCCESS);

  TransferStatus status = TransferStatus::TIMEOUT;
  EXPECT_EQ(transport.GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  EXPECT_EQ(transport.async_workers_.Size(), 0U);
}

TEST_F(HixlClientUTest, UbTransportClassifyD2D) {
  UbClientTransport transport({});
  SetupUbTransportWithSegments(transport);

  TransferOpDesc op{0x1100, 0x3100, 0x100};
  std::map<CommType, std::vector<TransferOpDesc>> table;
  EXPECT_EQ(transport.ClassifyTransfers({op}, table), SUCCESS);
  VerifyClassifyResult(table, CommType::COMM_TYPE_UB_D2D, 0x1100U);

  transport.local_segments_.clear();
  transport.remote_segments_.clear();
  transport.handles_.clear();
}

TEST_F(HixlClientUTest, UbTransportClassifyD2H) {
  UbClientTransport transport({});
  SetupUbTransportWithSegments(transport);

  TransferOpDesc op{0x1100, 0x7100, 0x100};
  std::map<CommType, std::vector<TransferOpDesc>> table;
  EXPECT_EQ(transport.ClassifyTransfers({op}, table), SUCCESS);
  VerifyClassifyResult(table, CommType::COMM_TYPE_UB_D2H, 0x1100U);

  transport.local_segments_.clear();
  transport.remote_segments_.clear();
  transport.handles_.clear();
}

TEST_F(HixlClientUTest, UbTransportClassifyH2D) {
  UbClientTransport transport({});
  SetupUbTransportWithSegments(transport);

  TransferOpDesc op{0x5100, 0x3100, 0x100};
  std::map<CommType, std::vector<TransferOpDesc>> table;
  EXPECT_EQ(transport.ClassifyTransfers({op}, table), SUCCESS);
  VerifyClassifyResult(table, CommType::COMM_TYPE_UB_H2D, 0x5100U);

  transport.local_segments_.clear();
  transport.remote_segments_.clear();
  transport.handles_.clear();
}

TEST_F(HixlClientUTest, UbTransportClassifyH2H) {
  UbClientTransport transport({});
  SetupUbTransportWithSegments(transport);

  TransferOpDesc op{0x5100, 0x7100, 0x100};
  std::map<CommType, std::vector<TransferOpDesc>> table;
  EXPECT_EQ(transport.ClassifyTransfers({op}, table), SUCCESS);
  VerifyClassifyResult(table, CommType::COMM_TYPE_UB_H2H, 0x5100U);

  transport.local_segments_.clear();
  transport.remote_segments_.clear();
  transport.handles_.clear();
}

// DirectTransport 已建链后再次 Connect 返回 ALREADY_CONNECTED
TEST_F(HixlClientUTest, DirectTransportDoubleConnectReturnsAlreadyConnected) {
  SetupTransferTest(false);

  // 首次 Connect 成功
  auto *direct_transport = dynamic_cast<DirectClientTransport *>(PrimaryTransportOf(*client_));
  ASSERT_NE(direct_transport, nullptr);
  EXPECT_TRUE(client_->is_connected_);

  // 二次 Connect：DirectClientTransport 不支持重复建链，返回 ALREADY_CONNECTED
  Status st = client_->Connect(kDefaultTimeoutMs);
  EXPECT_EQ(st, ALREADY_CONNECTED);
}

}  // namespace hixl
