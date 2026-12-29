/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include "depends/ctrl_msg_test_helper.h"
#include "cs/hixl_cs_client.h"
#include "cs/channel/hcomm_host_channel.h"
#define private public
#define protected public
#include "engine/hixl_engine.h"
#include "engine/routing/endpoint_matcher.h"
#include "engine/routing/routing_client_transport.h"
#include "engine/session/client_manager.h"
#include "engine/session/hixl_client.h"
#include "engine/transport/direct_multi_channel_transport.h"
#include "engine/transport/ub_client_transport.h"
#undef protected
#undef private
#include "common/hixl_inner_types.h"
#include "engine/hixl_engine/hixl_engine_mock_client.h"

namespace hixl {
namespace {
constexpr auto kWaitLimit = std::chrono::seconds(2);
const TransferOpDesc kSampleOp{0x100U, 0x200U, 64U};
const TransferOpDesc kUbD2DOp{0x100000U, 0x200000U, 64U};

struct SyncGate {
  std::atomic<bool> entered_flag{false};
  std::atomic<bool> released_flag{false};
  std::promise<void> entered;
  std::promise<void> allow;
  std::shared_future<void> allow_future{allow.get_future().share()};

  void NotifyAndWait() {
    if (!entered_flag.exchange(true)) {
      entered.set_value();
    }
    allow_future.wait();
  }
  bool WaitEntered() {
    return entered.get_future().wait_for(kWaitLimit) == std::future_status::ready;
  }
  void Release() {
    if (!released_flag.exchange(true)) {
      allow.set_value();
    }
  }
};

struct GateGuard {
  SyncGate &gate;
  ~GateGuard() {
    gate.Release();
  }
};

class BlockingMockTransport : public hixl_engine_test::MockClientTransport {
 public:
  Status RecoverRoutes() override {
    atomic_recover_calls.fetch_add(1U, std::memory_order_relaxed);
    return SUCCESS;
  }
  Status TransferSync(const std::vector<TransferOpDesc> &, TransferOp, uint32_t) override {
    if (on_sync) {
      on_sync();
    }
    return sync_ret.load(std::memory_order_acquire);
  }
  Status TransferAsync(const std::vector<TransferOpDesc> &, TransferOp, TransferReq &req) override {
    if (on_async) {
      on_async();
    }
    const Status ret = async_ret.load(std::memory_order_acquire);
    if (ret != SUCCESS) {
      return ret;
    }
    req = reinterpret_cast<TransferReq>(next_backend_req.fetch_add(1U, std::memory_order_relaxed));
    return SUCCESS;
  }
  Status GetTransferStatus(const TransferReq &, TransferStatus &status) override {
    query_calls.fetch_add(1U, std::memory_order_relaxed);
    if (on_query) {
      on_query();
    }
    const Status ret = query_ret.load(std::memory_order_acquire);
    status = (ret == SUCCESS) ? TransferStatus::COMPLETED : TransferStatus::FAILED;
    return ret;
  }
  void Dump(const char *, DumpLogLevel) const override {
    dump_calls.fetch_add(1U, std::memory_order_relaxed);
  }

  std::function<void()> on_sync;
  std::function<void()> on_async;
  std::function<void()> on_query;
  std::atomic<uintptr_t> next_backend_req{0x10000U};
  std::atomic<uint32_t> query_calls{0U};
  std::atomic<uint32_t> atomic_recover_calls{0U};
  mutable std::atomic<uint32_t> dump_calls{0U};
  std::atomic<Status> sync_ret{SUCCESS};
  std::atomic<Status> async_ret{SUCCESS};
  std::atomic<Status> query_ret{SUCCESS};
};

class HookedUbTransport : public UbClientTransport {
 public:
  HookedUbTransport() : UbClientTransport({}, "local", "remote", {}) {}

  void InitD2D() {
    ASSERT_EQ(AddLocalRange(0x100000U, 0x100000U, MEM_DEVICE), SUCCESS);
    ASSERT_EQ(BuildRemoteSegmentsFromMemInfo({MemInfo{0x200000U, 0x100000U, MEM_DEVICE}}), SUCCESS);
  }

  std::function<void()> on_submit_async;
  std::function<void()> on_check_sub;
  std::function<TransferStatus(const SubReq &)> check_status_fn;
  std::function<void()> on_release_inflight;
  TransferReq fixed_sub_req{nullptr};
  std::atomic<uint32_t> check_calls{0U};
  std::atomic<uintptr_t> next_req{0x4000U};

  Status SubmitDescsForType(CommType, const std::vector<TransferOpDesc> &, bool, uint32_t, bool,
                            TransferReq &req) override {
    if (on_submit_async) {
      on_submit_async();
    }
    req = (fixed_sub_req != nullptr) ? fixed_sub_req
                                     : reinterpret_cast<TransferReq>(next_req.fetch_add(1U, std::memory_order_relaxed));
    return SUCCESS;
  }
  Status CheckSubReqStatus(const SubReq &sub, TransferStatus &sub_status) override {
    check_calls.fetch_add(1U, std::memory_order_relaxed);
    if (on_check_sub) {
      on_check_sub();
    }
    sub_status = check_status_fn ? check_status_fn(sub) : TransferStatus::COMPLETED;
    return SUCCESS;
  }
  void ReleaseInflightRequestsLocked() override {
    if (on_release_inflight) {
      on_release_inflight();
    }
    UbClientTransport::ReleaseInflightRequestsLocked();
  }
};

ClientPtr CreateBlockingClient(BlockingMockTransport **mock_out = nullptr,
                               const std::string &remote = "127.0.0.1:26300") {
  auto transport = std::make_unique<BlockingMockTransport>();
  if (mock_out != nullptr) {
    *mock_out = transport.get();
  }
  return hixl_engine_test::CreateMockClient(std::move(transport), remote);
}

ClientPtr AddMockClient(HixlEngine &engine, const std::string &remote, BlockingMockTransport **mock_out = nullptr) {
  auto client = CreateBlockingClient(mock_out, remote);
  engine.client_manager_.clients_[remote] = client;
  return client;
}

void InitAutoConnectEngine(HixlEngine &engine) {
  engine.is_initialized_ = true;
  engine.auto_connect_ = true;
  ASSERT_EQ(engine.client_manager_.Initialize(false), SUCCESS);
}

TransferReq SubmitRead(HixlClient &client) {
  TransferReq req = nullptr;
  EXPECT_EQ(client.TransferAsync({kSampleOp}, READ, {}, req), SUCCESS);
  return req;
}

TransferReq SubmitUb(HookedUbTransport &transport, const std::vector<TransferOpDesc> &ops = {kUbD2DOp},
                     TransferOp op = READ) {
  TransferReq req = nullptr;
  EXPECT_EQ(transport.TransferAsync(ops, op, req), SUCCESS);
  return req;
}

template <typename Target>
void ExpectStatus(Target &target, TransferReq req, TransferStatus expected, Status expected_ret = SUCCESS) {
  TransferStatus status = (expected == TransferStatus::WAITING) ? TransferStatus::FAILED : TransferStatus::WAITING;
  EXPECT_EQ(target.GetTransferStatus(req, status), expected_ret);
  EXPECT_EQ(status, expected);
}

void ExpectSingleBatchResult(HixlEngine &engine, TransferReq req, TransferStatus expected,
                             const void *expected_user_data = nullptr) {
  std::vector<TransferResult> results;
  ASSERT_EQ(engine.GetTransferStatus(GetTransferStatusArgs{16U, true}, results), SUCCESS);
  ASSERT_EQ(results.size(), 1U);
  EXPECT_EQ(results[0].req, req);
  EXPECT_EQ(results[0].status, expected);
  if (expected_user_data != nullptr) {
    EXPECT_EQ(results[0].user_data, expected_user_data);
  }
}

void JoinAll(std::vector<std::thread> &threads) {
  for (auto &th : threads) {
    th.join();
  }
}

void RunConcurrentClientManagerWorkers(ClientManager &manager, const std::vector<std::string> &peer_names) {
  std::atomic<bool> stop_reader{false};
  std::thread reader([&]() {
    while (!stop_reader.load(std::memory_order_acquire)) {
      (void)manager.GetOrderedReqs(32U);
    }
  });
  std::vector<std::thread> workers;
  for (size_t t = 0U; t < peer_names.size(); ++t) {
    workers.emplace_back([&manager, &peer_names, t]() {
      for (size_t iter = 0U; iter < 300U; ++iter) {
        bool transfer_use = false;
        ClientPtr client = manager.GetClientForUse(peer_names[t], transfer_use);
        if ((client == nullptr) || !transfer_use) {
          ADD_FAILURE() << "GetClientForUse failed for peer " << peer_names[t];
          break;
        }
        auto req = reinterpret_cast<TransferReq>(((t + 1U) << 20U) + iter + 1U);
        manager.RegisterTransferReq(req, client, nullptr);
        EXPECT_EQ(manager.GetClientByReq(req), client);
        manager.EraseTransferReq(req);
        client->ReleaseUse();
      }
    });
  }
  JoinAll(workers);
  stop_reader.store(true, std::memory_order_release);
  reader.join();
}

void PollUntilCompleted(IClientTransport &transport, TransferReq req) {
  TransferStatus status = TransferStatus::WAITING;
  const auto deadline = std::chrono::steady_clock::now() + kWaitLimit;
  while (status == TransferStatus::WAITING && std::chrono::steady_clock::now() < deadline) {
    ASSERT_EQ(transport.GetTransferStatus(req, status), SUCCESS);
    if (status == TransferStatus::WAITING) {
      std::this_thread::yield();
    }
  }
  EXPECT_EQ(status, TransferStatus::COMPLETED);
}

void CreateMockRoutingTransport(bool failover, uint32_t server_port, std::unique_ptr<IClientTransport> &routing,
                                BlockingMockTransport **mock_out = nullptr) {
  EndpointConfig local_ep{};
  local_ep.protocol = kProtocolHccs;
  local_ep.comm_id = "0";
  local_ep.placement = kPlacementDevice;
  local_ep.net_instance_id = "sp-lock-ut";
  EndpointConfig remote_ep = local_ep;
  remote_ep.comm_id = "1";
  std::vector<RoutePlan> plans;
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans({local_ep}, {remote_ep}, plans), SUCCESS);

  TransportSessionArgs args{};
  args.server_ip = "127.0.0.1";
  args.server_port = server_port;
  args.timeout_ms = 1000U;
  args.local_engine = "local";
  args.remote_engine = "remote";
  args.global_config.comm_resource_config.failover_enable = failover;
  TransportFactory factory = [mock_out](const TransportSessionArgs &, const TransportRouteSpec &,
                                        std::unique_ptr<IClientTransport> &out) {
    auto transport = std::make_unique<BlockingMockTransport>();
    if (mock_out != nullptr) {
      *mock_out = transport.get();
    }
    out = std::move(transport);
    return SUCCESS;
  };
  ASSERT_EQ(RoutingClientTransport::Create(args, plans, routing, factory), SUCCESS);
  ASSERT_EQ(routing->Connect(1000U), SUCCESS);
}

Status CreateHostWorkerClient(HixlCSClient &client, uint32_t server_port) {
  EndpointDesc ep{};
  ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  ep.protocol = COMM_PROTOCOL_ROCE;
  ep.commAddr.type = COMM_ADDR_TYPE_IP_V4;
  inet_pton(AF_INET, "127.0.0.1", &ep.commAddr.addr);
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = server_port;
  desc.local_endpoint = &ep;
  desc.remote_endpoint = &ep;
  return client.Create(&desc, &config);
}

CompleteHandleInfo *MakeHostCompleteHandle(uint64_t *flag) {
  constexpr uint32_t kRoceCompleteMagicForTest = 0x524F4345U;
  auto *handle = new CompleteHandleInfo{};
  handle->magic = kRoceCompleteMagicForTest;
  handle->flag_index = 0;
  handle->flag_address = flag;
  return handle;
}

void RecordMultiWorkerDoneBatch(DirectMultiChannelTransport &transport, uint64_t *done_flag, size_t count,
                                std::vector<TransferReq> &reqs, std::mutex &reqs_mutex) {
  for (size_t i = 0U; i < count; ++i) {
    TransferReq token = nullptr;
    ASSERT_EQ(TransferRequestManager::AllocateId(token), SUCCESS);
    TransferReq req = nullptr;
    std::vector<MultiChannelDispatcher::WorkerEntry> entries = {
        {0U, MakeHostCompleteHandle(done_flag)},
        {1U, MakeHostCompleteHandle(done_flag)},
    };
    {
      std::shared_lock<std::shared_mutex> lock(transport.mutex_);
      ASSERT_EQ(transport.dispatcher_.RecordAsyncWorkers(req, std::move(entries), token), SUCCESS);
    }
    std::lock_guard<std::mutex> lock(reqs_mutex);
    reqs.push_back(req);
  }
}

void PollMultiWorkerBatch(DirectMultiChannelTransport &transport, const std::vector<TransferReq> &reqs,
                          std::mutex &reqs_mutex, const std::atomic<bool> &submit_done,
                          std::atomic<uint32_t> &completed_count) {
  std::unordered_set<TransferReq> done;
  while (!submit_done.load(std::memory_order_acquire) || transport.dispatcher_.async_workers_.Size() > 0U) {
    std::vector<TransferReq> snapshot;
    {
      std::lock_guard<std::mutex> lock(reqs_mutex);
      snapshot = reqs;
    }
    for (TransferReq req : snapshot) {
      if (done.count(req) != 0U) {
        continue;
      }
      TransferStatus status = TransferStatus::WAITING;
      const Status ret = transport.GetTransferStatus(req, status);
      if (ret == SUCCESS && status == TransferStatus::COMPLETED) {
        completed_count.fetch_add(1U, std::memory_order_relaxed);
      }
      if (ret != SUCCESS || status != TransferStatus::WAITING) {
        done.insert(req);
      }
    }
    std::this_thread::yield();
  }
}

void VerifyRoutingConcurrentPoll(bool failover) {
  std::unique_ptr<IClientTransport> routing;
  ASSERT_NO_FATAL_FAILURE(CreateMockRoutingTransport(failover, 26820U, routing));

  std::vector<TransferReq> reqs(32U, nullptr);
  for (TransferReq &req : reqs) {
    ASSERT_EQ(routing->TransferAsync({kSampleOp}, READ, req), SUCCESS);
  }
  std::vector<std::thread> pollers;
  for (size_t t = 0U; t < 4U; ++t) {
    pollers.emplace_back([&routing, &reqs, failover, t]() {
      for (size_t i = t; i < reqs.size(); i += 4U) {
        if (failover) {
          ASSERT_NO_FATAL_FAILURE(PollUntilCompleted(*routing, reqs[i]));
        } else {
          ExpectStatus(*routing, reqs[i], TransferStatus::COMPLETED);
        }
      }
    });
  }
  JoinAll(pollers);
  EXPECT_EQ(routing->Finalize(), SUCCESS);
}
}  // namespace

class HixlEngineConcurrencyTest : public test::PlainTlsTest {};

TEST_F(HixlEngineConcurrencyTest, GetTransferStatusCompletesWhileTransferSyncBlocks) {
  BlockingMockTransport *mock = nullptr;
  auto client = CreateBlockingClient(&mock);
  SyncGate gate;
  mock->on_sync = [&gate]() { gate.NotifyAndWait(); };
  const TransferReq req = SubmitRead(*client);

  auto sync_future = std::async(std::launch::async, [&]() { return client->TransferSync({kSampleOp}, READ, 1000U); });
  GateGuard release_gate{gate};
  ASSERT_TRUE(gate.WaitEntered());
  EXPECT_TRUE(client->IsBusy());
  EXPECT_EQ(client->Recover(), SUCCESS);
  EXPECT_EQ(mock->atomic_recover_calls.load(), 0U);
  ExpectStatus(*client, req, TransferStatus::COMPLETED);

  gate.Release();
  EXPECT_EQ(sync_future.get(), SUCCESS);
  EXPECT_EQ(client->Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, GetTransferStatusCompletesWhileTransferAsyncSubmits) {
  BlockingMockTransport *mock = nullptr;
  auto client = CreateBlockingClient(&mock);
  const TransferReq first_req = SubmitRead(*client);

  SyncGate gate;
  mock->on_async = [&gate]() { gate.NotifyAndWait(); };
  TransferReq second_req = nullptr;
  auto submit_future =
      std::async(std::launch::async, [&]() { return client->TransferAsync({kSampleOp}, READ, {}, second_req); });
  GateGuard release_gate{gate};
  ASSERT_TRUE(gate.WaitEntered());
  ExpectStatus(*client, first_req, TransferStatus::COMPLETED);

  gate.Release();
  EXPECT_EQ(submit_future.get(), SUCCESS);
  ASSERT_NE(second_req, nullptr);
  ExpectStatus(*client, second_req, TransferStatus::COMPLETED);
  EXPECT_EQ(client->Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, ConcurrentPollOnSameReqDoesNotDoublePollBackend) {
  BlockingMockTransport *mock = nullptr;
  auto client = CreateBlockingClient(&mock);
  const TransferReq req = SubmitRead(*client);

  SyncGate gate;
  mock->on_query = [&gate]() { gate.NotifyAndWait(); };
  TransferStatus first_status = TransferStatus::WAITING;
  auto first_poll = std::async(std::launch::async, [&]() { return client->GetTransferStatus(req, first_status); });
  GateGuard release_gate{gate};
  ASSERT_TRUE(gate.WaitEntered());

  ExpectStatus(*client, req, TransferStatus::WAITING);
  EXPECT_EQ(mock->query_calls.load(), 1U);
  gate.Release();
  EXPECT_EQ(first_poll.get(), SUCCESS);
  EXPECT_EQ(first_status, TransferStatus::COMPLETED);
  EXPECT_EQ(mock->query_calls.load(), 1U);
  EXPECT_EQ(client->Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, ReqIndexPreservesSubmitOrderUnderConcurrentAccess) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false, 16U), SUCCESS);
  constexpr size_t kPeers = 8U;
  constexpr size_t kOrderedCount = 128U;
  std::vector<std::string> peer_names;
  std::vector<ClientPtr> clients;
  for (size_t i = 0U; i < kPeers; ++i) {
    const std::string name = "127.0.0.1:" + std::to_string(27000U + i);
    auto client = hixl_engine_test::CreateMockClient(std::make_unique<hixl_engine_test::MockClientTransport>(), name);
    manager.clients_[name] = client;
    peer_names.push_back(name);
    clients.push_back(client);
  }
  std::vector<TransferReq> expected;
  for (size_t i = 1U; i <= kOrderedCount; ++i) {
    auto req = reinterpret_cast<TransferReq>(i * 0x1000U);
    manager.RegisterTransferReq(req, clients[i % kPeers], reinterpret_cast<const void *>(i));
    expected.push_back(req);
  }
  const auto ordered = manager.GetOrderedReqs(0U);
  ASSERT_EQ(ordered.size(), kOrderedCount);
  for (size_t i = 0U; i < kOrderedCount; ++i) {
    EXPECT_EQ(ordered[i].req, expected[i]);
    EXPECT_EQ(ordered[i].user_data, reinterpret_cast<const void *>(i + 1U));
  }
  EXPECT_EQ(manager.GetOrderedReqs(16U).size(), 16U);
  for (TransferReq req : expected) {
    manager.EraseTransferReq(req);
  }
  RunConcurrentClientManagerWorkers(manager, peer_names);
  EXPECT_TRUE(manager.GetOrderedReqs(0U).empty());
  for (const auto &client : clients) {
    EXPECT_FALSE(client->IsBusy());
    EXPECT_GT(client->GetLastAccessSeq(), 0U);
  }
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, UbTransportPollDoesNotBlockBehindTransferAsyncAndParallelClassify) {
  HookedUbTransport transport;
  ASSERT_NO_FATAL_FAILURE(transport.InitD2D());
  std::vector<TransferOpDesc> batch;
  for (size_t i = 0U; i < 128U; ++i) {
    batch.push_back(TransferOpDesc{0x100000U + i * 64U, 0x200000U + i * 64U, 64U});
  }
  std::vector<std::thread> classifiers;
  for (size_t t = 0U; t < 4U; ++t) {
    classifiers.emplace_back([&]() {
      for (size_t iter = 0U; iter < 50U; ++iter) {
        std::map<CommType, std::vector<TransferOpDesc>> table;
        ASSERT_EQ(transport.ClassifyTransfers(batch, table), SUCCESS);
        ASSERT_EQ(table[CommType::COMM_TYPE_UB_D2D].size(), batch.size());
      }
    });
  }
  JoinAll(classifiers);

  const TransferReq first_req = SubmitUb(transport, {batch[0]});
  SyncGate gate;
  transport.on_submit_async = [&gate]() { gate.NotifyAndWait(); };
  TransferReq second_req = nullptr;
  auto submit_future =
      std::async(std::launch::async, [&]() { return transport.TransferAsync({batch[0]}, READ, second_req); });
  GateGuard release_gate{gate};
  ASSERT_TRUE(gate.WaitEntered());
  ExpectStatus(transport, first_req, TransferStatus::COMPLETED);

  gate.Release();
  EXPECT_EQ(submit_future.get(), SUCCESS);
  ExpectStatus(transport, second_req, TransferStatus::COMPLETED);
}

TEST_F(HixlEngineConcurrencyTest, UbTransportResistsAbaHandleReuseAndConcurrentSameReqPoll) {
  HookedUbTransport transport;
  ASSERT_NO_FATAL_FAILURE(transport.InitD2D());
  transport.fixed_sub_req = reinterpret_cast<TransferReq>(0xDEAD0000U);
  const TransferReq req1 = SubmitUb(transport);

  SyncGate gate;
  std::atomic<bool> block_check{true};
  transport.on_check_sub = [&]() {
    if (block_check.load(std::memory_order_acquire)) {
      gate.NotifyAndWait();
    }
  };
  TransferStatus status1 = TransferStatus::WAITING;
  auto poll1 = std::async(std::launch::async, [&]() { return transport.GetTransferStatus(req1, status1); });
  GateGuard release_gate{gate};
  ASSERT_TRUE(gate.WaitEntered());

  ExpectStatus(transport, req1, TransferStatus::WAITING);
  EXPECT_EQ(transport.check_calls.load(), 1U);
  const TransferReq req2 = SubmitUb(transport);
  EXPECT_NE(req1, req2);

  block_check.store(false, std::memory_order_release);
  gate.Release();
  EXPECT_EQ(poll1.get(), SUCCESS);
  EXPECT_EQ(status1, TransferStatus::COMPLETED);
  ExpectStatus(transport, req2, TransferStatus::COMPLETED);
}

TEST_F(HixlEngineConcurrencyTest, UbTransportDisconnectWaitsForInFlightPoll) {
  HookedUbTransport transport;
  ASSERT_NO_FATAL_FAILURE(transport.InitD2D());
  const TransferReq req = SubmitUb(transport);

  SyncGate poll_gate;
  SyncGate disconnect_gate;
  std::atomic<bool> poll_unblocked{false};
  std::atomic<bool> saw_poll_unblocked{false};
  transport.on_check_sub = [&]() {
    poll_gate.NotifyAndWait();
    poll_unblocked.store(true, std::memory_order_release);
  };
  transport.check_status_fn = [](const UbClientTransport::SubReq &) { return TransferStatus::WAITING; };
  transport.on_release_inflight = [&]() {
    saw_poll_unblocked.store(poll_unblocked.load(std::memory_order_acquire), std::memory_order_release);
    disconnect_gate.NotifyAndWait();
  };

  TransferStatus poll_status = TransferStatus::FAILED;
  auto poll_future = std::async(std::launch::async, [&]() { return transport.GetTransferStatus(req, poll_status); });
  std::promise<void> disconnect_entered;
  std::future<Status> disconnect_future;
  GateGuard release_poll{poll_gate};
  GateGuard release_disconnect{disconnect_gate};
  ASSERT_TRUE(poll_gate.WaitEntered());

  disconnect_future = std::async(std::launch::async, [&]() {
    disconnect_entered.set_value();
    return transport.Disconnect();
  });
  ASSERT_EQ(disconnect_entered.get_future().wait_for(kWaitLimit), std::future_status::ready);
  EXPECT_EQ(disconnect_future.wait_for(std::chrono::seconds(0)), std::future_status::timeout);

  poll_gate.Release();
  EXPECT_EQ(poll_future.get(), SUCCESS);
  EXPECT_EQ(poll_status, TransferStatus::WAITING);
  ASSERT_TRUE(disconnect_gate.WaitEntered());
  EXPECT_TRUE(saw_poll_unblocked.load(std::memory_order_acquire));
  disconnect_gate.Release();
  EXPECT_EQ(disconnect_future.get(), SUCCESS);
  EXPECT_EQ(transport.async_workers_.Size(), 0U);
}

TEST_F(HixlEngineConcurrencyTest, UbTransportMultiCommTypePartialCompletionInPlace) {
  HookedUbTransport transport;
  ASSERT_NO_FATAL_FAILURE(transport.InitD2D());
  ASSERT_EQ(transport.AddLocalRange(0x300000U, 0x100000U, MEM_HOST), SUCCESS);

  std::atomic<bool> h2d_ready{false};
  std::atomic<uint32_t> d2d_polls{0U};
  std::atomic<uint32_t> h2d_polls{0U};
  transport.check_status_fn = [&](const UbClientTransport::SubReq &sub) {
    if (sub.type == CommType::COMM_TYPE_UB_D2D) {
      d2d_polls.fetch_add(1U, std::memory_order_relaxed);
      return TransferStatus::COMPLETED;
    }
    h2d_polls.fetch_add(1U, std::memory_order_relaxed);
    return h2d_ready.load(std::memory_order_acquire) ? TransferStatus::COMPLETED : TransferStatus::WAITING;
  };
  const TransferReq req = SubmitUb(transport, {kUbD2DOp, {0x300000U, 0x200100U, 64U}}, WRITE);
  ExpectStatus(transport, req, TransferStatus::WAITING);
  EXPECT_EQ(d2d_polls.load(), 1U);
  EXPECT_EQ(h2d_polls.load(), 1U);

  h2d_ready.store(true, std::memory_order_release);
  ExpectStatus(transport, req, TransferStatus::COMPLETED);
  EXPECT_EQ(d2d_polls.load(), 1U);
  EXPECT_EQ(h2d_polls.load(), 2U);
  EXPECT_EQ(transport.async_workers_.Size(), 0U);
}

TEST_F(HixlEngineConcurrencyTest, RoutingClientTransportNonFailoverAndFailoverConcurrentPoll) {
  ASSERT_NO_FATAL_FAILURE(VerifyRoutingConcurrentPoll(false));
  ASSERT_NO_FATAL_FAILURE(VerifyRoutingConcurrentPoll(true));
}

TEST_F(HixlEngineConcurrencyTest, RoutingClientTransportFailoverPollReturnsWaitingDuringSync) {
  BlockingMockTransport *mock = nullptr;
  std::unique_ptr<IClientTransport> routing;
  ASSERT_NO_FATAL_FAILURE(CreateMockRoutingTransport(true, 26821U, routing, &mock));
  ASSERT_NE(mock, nullptr);

  TransferReq req = nullptr;
  ASSERT_EQ(routing->TransferAsync({kSampleOp}, READ, req), SUCCESS);
  SyncGate gate;
  mock->on_sync = [&gate]() { gate.NotifyAndWait(); };
  auto sync_future = std::async(std::launch::async, [&]() { return routing->TransferSync({kSampleOp}, READ, 1000U); });
  GateGuard release_gate{gate};
  ASSERT_TRUE(gate.WaitEntered());
  ExpectStatus(*routing, req, TransferStatus::WAITING);

  gate.Release();
  EXPECT_EQ(sync_future.get(), SUCCESS);
  ExpectStatus(*routing, req, TransferStatus::COMPLETED);
  EXPECT_EQ(routing->Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, ClientManagerLazilyPrunesExpiredWeakReqEntries) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false), SUCCESS);
  const auto req1 = reinterpret_cast<TransferReq>(0x2001U);
  const auto req2 = reinterpret_cast<TransferReq>(0x2002U);
  {
    auto ephemeral = hixl_engine_test::CreateMockClient(std::make_unique<hixl_engine_test::MockClientTransport>(),
                                                        "127.0.0.1:26822");
    manager.RegisterTransferReq(req1, ephemeral, nullptr);
    manager.RegisterTransferReq(req2, ephemeral, nullptr);
    EXPECT_EQ(ephemeral->Finalize(), SUCCESS);
  }
  EXPECT_EQ(manager.GetClientByReq(req1), nullptr);
  EXPECT_EQ(manager.req_to_client_.count(req1), 0U);
  EXPECT_TRUE(manager.GetOrderedReqs(0U).empty());
  EXPECT_TRUE(manager.req_to_client_.empty());
  EXPECT_TRUE(manager.ordered_reqs_.empty());
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, EngineConcurrentDuplicatePollDoesNotDisconnectHealthyLink) {
  HixlEngine engine(AscendString("127.0.0.1:26810"));
  ASSERT_NO_FATAL_FAILURE(InitAutoConnectEngine(engine));
  auto client = AddMockClient(engine, "127.0.0.1:26811");
  const TransferReq stale_single = reinterpret_cast<TransferReq>(0x101U);
  const TransferReq stale_batch = reinterpret_cast<TransferReq>(0x102U);
  const TransferReq live_req = SubmitRead(*client);
  engine.client_manager_.RegisterTransferReq(stale_single, client, reinterpret_cast<const void *>(0x1U));
  engine.client_manager_.RegisterTransferReq(stale_batch, client, reinterpret_cast<const void *>(0x2U));
  engine.client_manager_.RegisterTransferReq(live_req, client, reinterpret_cast<const void *>(0x3U));

  ExpectStatus(engine, stale_single, TransferStatus::FAILED, PARAM_INVALID);
  EXPECT_NE(engine.client_manager_.GetClient("127.0.0.1:26811"), nullptr);
  ASSERT_NO_FATAL_FAILURE(ExpectSingleBatchResult(engine, live_req, TransferStatus::COMPLETED));
  EXPECT_NE(engine.client_manager_.GetClient("127.0.0.1:26811"), nullptr);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, EngineBatchPollReportsFailedWhenClientFinalized) {
  HixlEngine engine(AscendString("127.0.0.1:26812"));
  ASSERT_NO_FATAL_FAILURE(InitAutoConnectEngine(engine));
  auto client = AddMockClient(engine, "127.0.0.1:26813");
  const TransferReq req = SubmitRead(*client);
  const auto *tag = reinterpret_cast<const void *>(0x42U);
  engine.client_manager_.RegisterTransferReq(req, client, tag);

  ASSERT_EQ(client->Finalize(), SUCCESS);
  ASSERT_NO_FATAL_FAILURE(ExpectSingleBatchResult(engine, req, TransferStatus::FAILED, tag));
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, EngineBatchPollReportsFailedWhenClientDisconnected) {
  HixlEngine engine(AscendString("127.0.0.1:26817"));
  ASSERT_NO_FATAL_FAILURE(InitAutoConnectEngine(engine));
  auto client = AddMockClient(engine, "127.0.0.1:26818");
  const TransferReq req = SubmitRead(*client);
  const auto *tag = reinterpret_cast<const void *>(0x43U);
  engine.client_manager_.RegisterTransferReq(req, client, tag);

  ASSERT_EQ(client->Disconnect(), SUCCESS);
  ASSERT_NO_FATAL_FAILURE(ExpectSingleBatchResult(engine, req, TransferStatus::FAILED, tag));
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, EngineBackendParamInvalidTriggersDisconnectAndFailedResult) {
  HixlEngine engine(AscendString("127.0.0.1:26814"));
  ASSERT_NO_FATAL_FAILURE(InitAutoConnectEngine(engine));
  BlockingMockTransport *mock1 = nullptr;
  auto client1 = AddMockClient(engine, "127.0.0.1:26815", &mock1);
  const TransferReq single_req = SubmitRead(*client1);
  engine.client_manager_.RegisterTransferReq(single_req, client1, reinterpret_cast<const void *>(0x7U));
  mock1->query_ret.store(PARAM_INVALID, std::memory_order_release);
  ExpectStatus(engine, single_req, TransferStatus::FAILED, FAILED);
  EXPECT_EQ(engine.client_manager_.GetClient("127.0.0.1:26815"), nullptr);

  BlockingMockTransport *mock2 = nullptr;
  auto client2 = AddMockClient(engine, "127.0.0.1:26816", &mock2);
  mock2->query_ret.store(PARAM_INVALID, std::memory_order_release);
  const TransferReq batch_req = SubmitRead(*client2);
  engine.client_manager_.RegisterTransferReq(batch_req, client2, reinterpret_cast<const void *>(0x8U));
  ASSERT_NO_FATAL_FAILURE(ExpectSingleBatchResult(engine, batch_req, TransferStatus::FAILED));
  EXPECT_EQ(engine.client_manager_.GetClient("127.0.0.1:26816"), nullptr);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST_F(HixlEngineConcurrencyTest, TransferFailureCheckAliveSkipsWhenContendedAndRunsAfterUnlock) {
  BlockingMockTransport *mock = nullptr;
  auto client = CreateBlockingClient(&mock);
  client->connection_ = std::make_shared<CtrlMsgPlugin>();

  SyncGate gate;
  std::atomic<bool> block_first{true};
  mock->on_sync = [&]() {
    if (block_first.exchange(false, std::memory_order_acq_rel)) {
      gate.NotifyAndWait();
    }
  };
  auto sync_future = std::async(std::launch::async, [&]() { return client->TransferSync({kSampleOp}, READ, 1000U); });
  GateGuard release_gate{gate};
  ASSERT_TRUE(gate.WaitEntered());

  mock->sync_ret.store(FAILED, std::memory_order_release);
  mock->async_ret.store(FAILED, std::memory_order_release);
  EXPECT_EQ(client->TransferSync({kSampleOp}, READ, 1000U), FAILED);
  TransferReq failed_req = nullptr;
  EXPECT_EQ(client->TransferAsync({kSampleOp}, READ, {}, failed_req), FAILED);
  EXPECT_EQ(failed_req, nullptr);
  EXPECT_TRUE(client->request_manager_.Empty());
  EXPECT_EQ(mock->dump_calls.load(), 2U);
  EXPECT_NE(client->connection_, nullptr);

  mock->sync_ret.store(SUCCESS, std::memory_order_release);
  gate.Release();
  EXPECT_EQ(sync_future.get(), SUCCESS);
  mock->on_sync = nullptr;

  EXPECT_EQ(client->TransferAsync({kSampleOp}, READ, {}, failed_req), FAILED);
  EXPECT_EQ(client->connection_, nullptr);
  EXPECT_EQ(client->Finalize(), SUCCESS);
  client->CheckAliveAndLog(FAILED, "transfer async");
}

TEST_F(HixlEngineConcurrencyTest, UbTransportLazyHotPathRunsConcurrentlyWithoutExclusiveUpgrade) {
  HookedUbTransport transport;
  ASSERT_NO_FATAL_FAILURE(transport.InitD2D());
  transport.lazy_mode_ = true;
  transport.connected_types_.insert(CommType::COMM_TYPE_UB_D2D);
  const TransferReq first_req = SubmitUb(transport);

  SyncGate gate;
  std::atomic<bool> block_async{true};
  transport.on_submit_async = [&]() {
    if (block_async.exchange(false, std::memory_order_acq_rel)) {
      gate.NotifyAndWait();
    }
  };
  TransferReq second_req = nullptr;
  auto async_future =
      std::async(std::launch::async, [&]() { return transport.TransferAsync({kUbD2DOp}, READ, second_req); });
  GateGuard release_gate{gate};
  ASSERT_TRUE(gate.WaitEntered());

  EXPECT_EQ(transport.TransferSync({kUbD2DOp}, READ, 1000U), SUCCESS);
  ExpectStatus(transport, first_req, TransferStatus::COMPLETED);

  gate.Release();
  EXPECT_EQ(async_future.get(), SUCCESS);
  ASSERT_NE(second_req, nullptr);
  ExpectStatus(transport, second_req, TransferStatus::COMPLETED);
}

TEST_F(HixlEngineConcurrencyTest, DirectMultiChannelTransportConcurrentSubmitAndPollAcrossWorkers) {
  HixlCSClient worker0;
  HixlCSClient worker1;
  ASSERT_EQ(CreateHostWorkerClient(worker0, 26830U), SUCCESS);
  ASSERT_EQ(CreateHostWorkerClient(worker1, 26831U), SUCCESS);
  DirectMultiChannelTransport transport("local", "remote", EndpointPair{});
  transport.dispatcher_.handles_ = {static_cast<HixlClientHandle>(&worker0), static_cast<HixlClientHandle>(&worker1)};
  transport.is_connected_ = true;

  uint64_t done_flag = 1ULL;
  std::mutex reqs_mutex;
  std::vector<TransferReq> reqs;
  std::atomic<bool> submit_done{false};
  std::atomic<uint32_t> completed_count{0U};
  constexpr size_t kPerSubmitter = 16U;

  std::vector<std::thread> submitters;
  for (size_t s = 0U; s < 2U; ++s) {
    submitters.emplace_back(
        [&]() { RecordMultiWorkerDoneBatch(transport, &done_flag, kPerSubmitter, reqs, reqs_mutex); });
  }
  std::vector<std::thread> pollers;
  for (size_t p = 0U; p < 4U; ++p) {
    pollers.emplace_back([&]() { PollMultiWorkerBatch(transport, reqs, reqs_mutex, submit_done, completed_count); });
  }
  JoinAll(submitters);
  submit_done.store(true, std::memory_order_release);
  JoinAll(pollers);
  EXPECT_EQ(completed_count.load(), static_cast<uint32_t>(2U * kPerSubmitter));
  EXPECT_EQ(transport.dispatcher_.async_workers_.Size(), 0U);
  transport.dispatcher_.Reset();
  transport.dispatcher_.handles_.clear();
}
}  // namespace hixl
