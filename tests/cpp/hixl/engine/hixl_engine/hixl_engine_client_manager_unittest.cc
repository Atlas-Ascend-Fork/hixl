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
 * @file hixl_engine_client_manager_unittest.cc
 * @brief HixlEngine 客户端管理、批量状态与链路池用例
 */

#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <cstddef>
#include <utility>
#include <chrono>
#include <optional>
#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

#include "depends/ctrl_msg_test_helper.h"

#define private public
#undef private
#include "engine/hixl_test_helpers.h"

#include "engine/hixl_engine/hixl_engine_test_helpers.h"

namespace hixl {

using namespace hixl_engine_test;

struct DisconnectedBatchStatusContext {
  ClientPtr client;
  TransferReq req1;
  TransferReq req2;
  const void *user_data1;
  const void *user_data2;
};

static void SetupDisconnectedEngineWithFailedTransferReqs(
    HixlEngine &engine, DisconnectedBatchStatusContext &ctx,
    const void *user_data1 = reinterpret_cast<const void *>(0x3000),
    const void *user_data2 = reinterpret_cast<const void *>(0x4000)) {
  engine.is_initialized_ = true;
  // These cases exercise batch status query, not the heartbeat. With auto-connect on, the heartbeat thread runs
  // its first round right away, finds the client without a control connection and destroys it, racing with the
  // assertions on the main thread.
  engine.auto_connect_ = false;
  ASSERT_EQ(engine.client_manager_.Initialize(false), SUCCESS);
  auto transport = std::make_unique<MockClientTransport>();
  transport->default_ret = FAILED;
  ctx.client = CreateMockClient(std::move(transport));
  ctx.req1 = reinterpret_cast<TransferReq>(0x1000);
  ctx.req2 = reinterpret_cast<TransferReq>(0x2000);
  ctx.user_data1 = user_data1;
  ctx.user_data2 = user_data2;
  RegisterMockTransferReq(engine, ctx.client, ctx.req1, ctx.user_data1);
  RegisterMockTransferReq(engine, ctx.client, ctx.req2, ctx.user_data2);
}

static bool AttachClosedCtrlSocket(const ClientPtr &client) {
  int32_t fds[2] = {-1, -1};
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
    return false;
  }
  client->connection_ = test::Connection(fds[0]);
  close(fds[1]);
  return true;
}

class ClientManagerTest : public hixl::test::PlainTlsTest {};

TEST_F(ClientManagerTest, HeartbeatInitializeStartsAndStopsThread) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(true), SUCCESS);
  EXPECT_TRUE(manager.health_monitor_.HeartbeatRunning());
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, HeartbeatInitializeWithoutAutoConnectDoesNotStartThread) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  EXPECT_FALSE(manager.health_monitor_.HeartbeatRunning());
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, RecoveryThreadRunsOnlyWhenFailoverEnabled) {
  ClientManager heartbeat_only;
  ASSERT_EQ(heartbeat_only.Initialize(true, std::nullopt, false, 1U), SUCCESS);
  EXPECT_TRUE(heartbeat_only.health_monitor_.HeartbeatRunning());
  EXPECT_FALSE(heartbeat_only.health_monitor_.RecoveryRunning());
  ASSERT_EQ(heartbeat_only.Finalize(), SUCCESS);
  EXPECT_FALSE(heartbeat_only.health_monitor_.HeartbeatRunning());

  // Failover without auto-connect: no heartbeat (as today) but the recovery round still runs.
  ClientManager recovering;
  ASSERT_EQ(recovering.Initialize(false, std::nullopt, true, 1U), SUCCESS);
  EXPECT_FALSE(recovering.health_monitor_.HeartbeatRunning());
  EXPECT_TRUE(recovering.health_monitor_.RecoveryRunning());
  ASSERT_EQ(recovering.Finalize(), SUCCESS);
  EXPECT_FALSE(recovering.health_monitor_.RecoveryRunning());
}

// The recovery thread does not inherit the context of the thread that initialized the engine, so the manager
// captures that context and restores it before every recovery round.
TEST_F(ClientManagerTest, RecoveryRoundRestoresTheContextCapturedAtInitialize) {
  const auto engine_ctx = reinterpret_cast<aclrtContext>(0x1U);
  const auto other_ctx = reinterpret_cast<aclrtContext>(0x2U);
  ASSERT_EQ(aclrtSetCurrentContext(engine_ctx), ACL_SUCCESS);
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false, std::nullopt, true, 1U), SUCCESS);
  ASSERT_EQ(manager.Finalize(), SUCCESS);  // the round is driven by hand so the check stays single threaded

  // The thread that runs the round starts with a context of its own.
  ASSERT_EQ(aclrtSetCurrentContext(other_ctx), ACL_SUCCESS);
  manager.RecoverClients();
  aclrtContext current = nullptr;
  ASSERT_EQ(aclrtGetCurrentContext(&current), ACL_SUCCESS);
  EXPECT_EQ(current, engine_ctx);
}

// Recovery relies on Recover()'s own try_lock, not on IsBusy(): a link pinned by the eviction thread or carrying
// unpolled async requests must still get its DOWN routes back, because recovery never touches in-flight requests.
TEST_F(ClientManagerTest, RecoverClientsRecoversEveryClientRegardlessOfUseCount) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false), SUCCESS);
  auto idle_transport = std::make_unique<MockClientTransport>();
  auto *idle_transport_ptr = idle_transport.get();
  auto idle = CreateMockClient(std::move(idle_transport));
  manager.clients_["127.0.0.1:26300"] = idle;
  auto pinned_transport = std::make_unique<MockClientTransport>();
  auto *pinned_transport_ptr = pinned_transport.get();
  auto pinned = CreateMockClient(std::move(pinned_transport));
  pinned->AcquireUse();
  manager.clients_["127.0.0.1:26301"] = pinned;

  manager.RecoverClients();
  EXPECT_EQ(idle_transport_ptr->recover_calls, 1U);
  EXPECT_EQ(pinned_transport_ptr->recover_calls, 1U);

  // A failing client is skipped and the round still moves on to the next client.
  idle_transport_ptr->recover_ret = FAILED;
  manager.RecoverClients();
  EXPECT_EQ(idle_transport_ptr->recover_calls, 2U);
  EXPECT_EQ(pinned_transport_ptr->recover_calls, 2U);
  pinned->ReleaseUse();
  ASSERT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, GetOrCreateClientReturnsExistingClient) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);

  auto client = CreateMockClient();
  manager.clients_["127.0.0.1:26300"] = client;

  ClientConfig config{};
  config.remote_engine = "127.0.0.1:26300";
  ClientPtr returned_client = nullptr;
  EXPECT_EQ(manager.GetOrCreateClient(config, {}, kTimeOut, returned_client), ALREADY_CONNECTED);
  EXPECT_EQ(returned_client, client);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, FinalizePropagatesFailureAfterFinalizingAllClients) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false), SUCCESS);

  auto failed_transport = std::make_unique<MockClientTransport>();
  failed_transport->finalize_ret = FAILED;
  auto *failed_transport_ptr = failed_transport.get();
  auto failed_client = CreateMockClient(std::move(failed_transport));

  auto successful_transport = std::make_unique<MockClientTransport>();
  auto *successful_transport_ptr = successful_transport.get();
  auto successful_client = CreateMockClient(std::move(successful_transport));

  manager.clients_["127.0.0.1:26300"] = failed_client;
  manager.clients_["127.0.0.1:26301"] = successful_client;

  EXPECT_EQ(manager.Finalize(), FAILED);
  EXPECT_EQ(failed_transport_ptr->finalize_calls, 1U);
  EXPECT_EQ(successful_transport_ptr->finalize_calls, 1U);
  EXPECT_TRUE(manager.IsEmpty());
}

TEST_F(ClientManagerTest, FinalizeClearsClientsUnderLockBeforeClientFinalize) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false), SUCCESS);

  std::promise<void> in_finalize;
  std::promise<void> allow_return;
  auto in_finalize_future = in_finalize.get_future();
  auto allow_return_future = allow_return.get_future().share();

  auto transport = std::make_unique<MockClientTransport>();
  transport->finalize_hook = [&in_finalize, allow_return_future]() mutable {
    in_finalize.set_value();
    allow_return_future.wait();
  };
  manager.clients_["127.0.0.1:26300"] = CreateMockClient(std::move(transport));

  auto finalize_future = std::async(std::launch::async, [&manager]() { return manager.Finalize(); });
  in_finalize_future.wait();

  EXPECT_EQ(manager.GetClient("127.0.0.1:26300"), nullptr);
  EXPECT_TRUE(manager.IsEmpty());

  {
    std::unique_lock<std::shared_mutex> lock(manager.mutex_);
    manager.clients_["probe"] = CreateMockClient();
  }
  allow_return.set_value();
  EXPECT_EQ(finalize_future.get(), SUCCESS);
  EXPECT_EQ(manager.clients_.count("probe"), 1U);
  manager.clients_.erase("probe");
}

class HookableClientManager : public ClientManager {
 public:
  std::function<Status(const ClientConfig &, ClientPtr &)> create_hook;

 private:
  Status CreateClient(const ClientConfig &config, ClientPtr &client_ptr) const override {
    {
      std::shared_lock<std::shared_mutex> lock(mutex_);
      if (finalized_) {
        return FAILED;
      }
    }
    return create_hook(config, client_ptr);
  }
};

TEST_F(ClientManagerTest, GetOrCreateClientConcurrentWithFinalizeFailsAndCleansUp) {
  HookableClientManager manager;
  ASSERT_EQ(manager.Initialize(false, 2U), SUCCESS);

  std::promise<void> in_connect;
  std::promise<void> allow_connect;
  auto in_connect_future = in_connect.get_future();
  auto allow_connect_future = allow_connect.get_future().share();

  auto transport = std::make_unique<MockClientTransport>();
  auto *transport_ptr = transport.get();
  transport->connect_hook = [&in_connect, allow_connect_future]() mutable {
    in_connect.set_value();
    allow_connect_future.wait();
  };
  auto mock_client = CreateMockClient(std::move(transport));
  mock_client->is_connected_ = false;
  manager.create_hook = [mock_client](const ClientConfig &, ClientPtr &client_ptr) {
    client_ptr = mock_client;
    return SUCCESS;
  };

  ClientConfig config{};
  config.remote_engine = "127.0.0.1:26300";
  config.server_addr = "127.0.0.1:26300";
  ClientPtr client = nullptr;
  auto get_future =
      std::async(std::launch::async, [&]() { return manager.GetOrCreateClient(config, {}, kTimeOut, client); });

  in_connect_future.wait();
  EXPECT_EQ(manager.creating_count_, 1U);
  ASSERT_EQ(manager.Finalize(), SUCCESS);
  allow_connect.set_value();

  EXPECT_EQ(get_future.get(), FAILED);
  EXPECT_EQ(client, nullptr);
  EXPECT_TRUE(manager.IsEmpty());
  EXPECT_EQ(manager.creating_count_, 0U);
  EXPECT_EQ(transport_ptr->connect_calls, 1U);
  EXPECT_EQ(transport_ptr->finalize_calls, 1U);
}

TEST_F(ClientManagerTest, HeartbeatDestroysUnhealthyClient) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  auto client = CreateMockClient();
  ASSERT_TRUE(AttachClosedCtrlSocket(client));
  manager.clients_["127.0.0.1:26300"] = client;
  manager.SendHeartbeat();
  EXPECT_EQ(manager.GetClient("127.0.0.1:26300"), nullptr);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, HeartbeatDestroysClientWithInvalidSocket) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  auto client = CreateMockClient();
  manager.clients_["127.0.0.1:26300"] = client;
  manager.SendHeartbeat();
  EXPECT_EQ(manager.GetClient("127.0.0.1:26300"), nullptr);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

// A failed push must not dirty the link; a successful retry does.
TEST_F(ClientManagerTest, FailedRegisterMemKeepsLinkClean) {
  auto transport = std::make_unique<MockClientTransport>();
  MockClientTransport *raw_transport = transport.get();
  raw_transport->register_ret = FAILED;
  const ClientPtr client = CreateMockClient(std::move(transport));
  const MemHandleInfo mem_info{reinterpret_cast<MemHandle>(0x3000), MemDesc{}, MEM_DEVICE};
  EXPECT_EQ(client->RegisterMem({mem_info}), FAILED);
  EXPECT_FALSE(client->local_mem_changed_);

  raw_transport->register_ret = SUCCESS;
  EXPECT_EQ(client->RegisterMem({mem_info}), SUCCESS);
  EXPECT_TRUE(client->local_mem_changed_);
}

// Busy links are left to the next heartbeat: a rebuild or transfer in progress is not torn down.
TEST_F(ClientManagerTest, HeartbeatSkipsBusyClient) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  const ClientPtr client = CreateMockClient();  // invalid socket: pruned when idle
  client->AcquireUse();
  manager.clients_["127.0.0.1:26300"] = client;
  manager.SendHeartbeat();
  EXPECT_EQ(manager.GetClient("127.0.0.1:26300"), client);

  client->ReleaseUse();
  manager.SendHeartbeat();
  EXPECT_EQ(manager.GetClient("127.0.0.1:26300"), nullptr);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

// Busy: reuse an in-sync md; reject a needed rebuild; a failed rebuild keeps the link.
TEST_F(ClientManagerTest, ImportRemoteMDWhileBusy) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  auto transport = std::make_unique<MockClientTransport>();
  MockClientTransport *raw = transport.get();
  const ClientPtr client = CreateMockClient(std::move(transport));
  manager.clients_["127.0.0.1:26300"] = client;
  ClientConfig config{};
  config.remote_engine = "127.0.0.1:26300";
  config.timeout_ms = 1000U;
  const std::string mem_text = R"([{"addr":"0x1000","size":256}])";
  const EngineMd md{kEngineMdVersion, "127.0.0.1:26300", "127.0.0.1:26300", mem_text};
  client->imported_mem_ = mem_text;

  // md matches the baseline: reuse while busy, transport untouched.
  client->AcquireUse();  // pool use / async in flight
  EXPECT_EQ(manager.ImportRemoteMD(config, md, {}), SUCCESS);
  EXPECT_EQ(raw->connect_calls, 0U);
  EXPECT_EQ(raw->disconnect_calls, 0U);

  // Rebuild needed while busy: rejected, link kept.
  client->local_mem_changed_ = true;
  EXPECT_EQ(manager.ImportRemoteMD(config, md, {}), FAILED);
  EXPECT_EQ(raw->disconnect_calls, 0U);
  EXPECT_EQ(manager.GetClient("127.0.0.1:26300"), client);

  // Rebuild fails when idle: the raw error is returned, and the disconnected client is evicted and finalized.
  client->ReleaseUse();
  raw->connect_ret = FAILED;
  EXPECT_EQ(manager.ImportRemoteMD(config, md, {}), FAILED);
  EXPECT_EQ(manager.GetClient("127.0.0.1:26300"), nullptr);
  EXPECT_EQ(raw->disconnect_calls, 1U);
  EXPECT_EQ(raw->connect_calls, 1U);
  EXPECT_EQ(raw->finalize_calls, 1U);
  EXPECT_TRUE(client->is_finalized_);
  EXPECT_FALSE(client->IsConnected());
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, ChannelPoolEvictsLeastRecentlyUsedClientWhenFull) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false, 2U), SUCCESS);
  manager.clients_["127.0.0.1:26301"] = CreateMockClient();
  manager.clients_["127.0.0.1:26302"] = CreateMockClient();
  // 先访问 26301 再访问 26302，26301 成为最久未使用的链路
  ASSERT_NE(manager.GetClient("127.0.0.1:26301"), nullptr);
  ASSERT_NE(manager.GetClient("127.0.0.1:26302"), nullptr);

  {
    ClientManager::ClientLock client_lock;
    bool reserved = false;
    ClientPtr client = nullptr;
    EXPECT_EQ(manager.ReserveChannelSlot("127.0.0.1:26303", client_lock, client, reserved), SUCCESS);
    EXPECT_TRUE(reserved);
    EXPECT_EQ(manager.creating_count_, 1U);
    EXPECT_EQ(manager.GetClient("127.0.0.1:26301"), nullptr);
    EXPECT_NE(manager.GetClient("127.0.0.1:26302"), nullptr);
    manager.ReleaseChannelSlot();
  }
  EXPECT_EQ(manager.creating_count_, 0U);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, ChannelPoolSkipsTransferringClientWhenEvicting) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false, 2U), SUCCESS);
  auto transferring_client = CreateMockClient();
  TransferReq req = nullptr;
  auto req_res = transferring_client->request_manager_.Reserve(req);
  ASSERT_TRUE(req_res.Valid());
  req_res.Publish(req);
  manager.clients_["127.0.0.1:26301"] = transferring_client;
  manager.clients_["127.0.0.1:26302"] = CreateMockClient();
  // 26301 最久未使用，但它正在传输，因此只能淘汰 26302
  ASSERT_NE(manager.GetClient("127.0.0.1:26301"), nullptr);
  ASSERT_NE(manager.GetClient("127.0.0.1:26302"), nullptr);

  {
    ClientManager::ClientLock client_lock;
    bool reserved = false;
    ClientPtr client = nullptr;
    EXPECT_EQ(manager.ReserveChannelSlot("127.0.0.1:26303", client_lock, client, reserved), SUCCESS);
    EXPECT_TRUE(reserved);
    EXPECT_NE(manager.GetClient("127.0.0.1:26301"), nullptr);
    EXPECT_EQ(manager.GetClient("127.0.0.1:26302"), nullptr);
    manager.ReleaseChannelSlot();
  }
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, ChannelPoolSkipsClientClaimedForTransfer) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false, 1U), SUCCESS);
  auto client = CreateMockClient();
  manager.clients_["127.0.0.1:26301"] = client;
  ASSERT_NE(manager.GetClient("127.0.0.1:26301"), nullptr);
  EXPECT_FALSE(client->IsBusy());

  bool transfer_use = false;
  ASSERT_NE(manager.GetClientForUse("127.0.0.1:26301", transfer_use), nullptr);
  EXPECT_TRUE(transfer_use);
  EXPECT_TRUE(client->IsBusy());

  ClientManager::ClientLock client_lock;
  bool reserved = false;
  ClientPtr created = nullptr;
  EXPECT_EQ(manager.ReserveChannelSlot("127.0.0.1:26302", client_lock, created, reserved, &transfer_use),
            RESOURCE_EXHAUSTED);
  EXPECT_FALSE(reserved);
  EXPECT_NE(manager.GetClient("127.0.0.1:26301"), nullptr);

  client->ReleaseUse();
  EXPECT_FALSE(client->IsBusy());
  EXPECT_EQ(manager.ReserveChannelSlot("127.0.0.1:26302", client_lock, created, reserved), SUCCESS);
  EXPECT_TRUE(reserved);
  EXPECT_EQ(manager.GetClient("127.0.0.1:26301"), nullptr);
  manager.ReleaseChannelSlot();
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, ChannelPoolDisabledDoesNotClaimTransferUse) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false), SUCCESS);
  auto client = CreateMockClient();
  manager.clients_["127.0.0.1:26301"] = client;
  bool transfer_use = false;
  manager.ClaimTransferUse(client, transfer_use);
  EXPECT_FALSE(transfer_use);
  EXPECT_FALSE(client->IsBusy());
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, ChannelPoolRejectsNewClientWhenAllClientsAreTransferring) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false, 1U), SUCCESS);
  auto transferring_client = CreateMockClient();
  TransferReq req = nullptr;
  auto req_res = transferring_client->request_manager_.Reserve(req);
  ASSERT_TRUE(req_res.Valid());
  req_res.Publish(req);
  manager.clients_["127.0.0.1:26301"] = transferring_client;

  ClientManager::ClientLock client_lock;
  bool reserved = false;
  ClientPtr client = nullptr;
  EXPECT_EQ(manager.ReserveChannelSlot("127.0.0.1:26302", client_lock, client, reserved), RESOURCE_EXHAUSTED);
  EXPECT_FALSE(reserved);
  EXPECT_EQ(manager.creating_count_, 0U);
  EXPECT_NE(manager.GetClient("127.0.0.1:26301"), nullptr);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, ChannelPoolKeepsAllClientsForAlreadyConnectedEngine) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false, 1U), SUCCESS);
  auto client = CreateMockClient();
  manager.clients_["127.0.0.1:26301"] = client;

  {
    ClientManager::ClientLock client_lock;
    bool reserved = false;
    ClientPtr returned = nullptr;
    EXPECT_EQ(manager.ReserveChannelSlot("127.0.0.1:26301", client_lock, returned, reserved), ALREADY_CONNECTED);
    EXPECT_FALSE(reserved);
    EXPECT_EQ(returned, client);
    EXPECT_EQ(manager.creating_count_, 0U);
  }
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, ChannelPoolDisabledNeverEvictsClient) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false), SUCCESS);
  manager.clients_["127.0.0.1:26301"] = CreateMockClient();
  manager.clients_["127.0.0.1:26302"] = CreateMockClient();

  {
    ClientManager::ClientLock client_lock;
    bool reserved = false;
    ClientPtr client = nullptr;
    EXPECT_EQ(manager.ReserveChannelSlot("127.0.0.1:26303", client_lock, client, reserved), SUCCESS);
    EXPECT_FALSE(reserved);
    EXPECT_EQ(manager.creating_count_, 0U);
    EXPECT_NE(manager.GetClient("127.0.0.1:26301"), nullptr);
    EXPECT_NE(manager.GetClient("127.0.0.1:26302"), nullptr);
  }
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, ChannelPoolReserveAfterEvictFinalizeFailureStillRespectsMax) {
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false, 1U), SUCCESS);
  auto failed_transport = std::make_unique<MockClientTransport>();
  failed_transport->finalize_ret = FAILED;
  manager.clients_["127.0.0.1:26301"] = CreateMockClient(std::move(failed_transport));

  ClientManager::ClientLock first_lock;
  bool first_reserved = false;
  ClientPtr first_client = nullptr;
  EXPECT_EQ(manager.ReserveChannelSlot("127.0.0.1:26302", first_lock, first_client, first_reserved), SUCCESS);
  EXPECT_TRUE(first_reserved);
  EXPECT_EQ(manager.GetClient("127.0.0.1:26301"), nullptr);
  EXPECT_EQ(manager.creating_count_, 1U);

  ClientManager::ClientLock second_lock;
  bool second_reserved = false;
  ClientPtr second_client = nullptr;
  EXPECT_EQ(manager.ReserveChannelSlot("127.0.0.1:26303", second_lock, second_client, second_reserved),
            RESOURCE_EXHAUSTED);
  EXPECT_FALSE(second_reserved);
  EXPECT_EQ(manager.creating_count_, 1U);

  manager.ReleaseChannelSlot();
  first_lock.guard.unlock();
  EXPECT_EQ(manager.creating_count_, 0U);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

namespace {

// 并发预留通道名额的结果
struct ChannelReserveResult {
  Status status = FAILED;
  bool reserved = false;
  ClientManager::ClientLock client_lock;
};

// 统计成功预留和资源耗尽的线程数，并校验各自的返回值
void CountReserveResults(const std::vector<ChannelReserveResult> &results, int32_t &reserved_count,
                         int32_t &exhausted_count) {
  reserved_count = 0;
  exhausted_count = 0;
  for (const auto &result : results) {
    if (result.reserved) {
      ++reserved_count;
      EXPECT_EQ(result.status, SUCCESS);
    } else {
      ++exhausted_count;
      EXPECT_EQ(result.status, RESOURCE_EXHAUSTED);
    }
  }
}

// 释放全部通道名额和客户端锁
void ReleaseReservations(ClientManager &manager, std::vector<ChannelReserveResult> &results) {
  for (auto &result : results) {
    if (result.reserved) {
      manager.ReleaseChannelSlot();
    }
    if (result.client_lock.guard.owns_lock()) {
      result.client_lock.guard.unlock();
    }
  }
}
}  // namespace

TEST_F(ClientManagerTest, ChannelPoolConcurrentReserveDoesNotExceedMaxChannel) {
  constexpr uint32_t kMaxChannel = 2U;
  constexpr int32_t kThreadCount = 8;
  ClientManager manager;
  ASSERT_EQ(manager.Initialize(false, kMaxChannel), SUCCESS);
  manager.clients_["127.0.0.1:26301"] = CreateMockClient();
  manager.clients_["127.0.0.1:26302"] = CreateMockClient();

  std::vector<ChannelReserveResult> results(static_cast<size_t>(kThreadCount));
  std::vector<std::thread> threads;
  threads.reserve(static_cast<size_t>(kThreadCount));
  for (int32_t i = 0; i < kThreadCount; ++i) {
    threads.emplace_back([&manager, &results, i]() {
      ClientPtr client = nullptr;
      const std::string remote_engine = "127.0.0.1:" + std::to_string(26400 + i);
      results[static_cast<size_t>(i)].status = manager.ReserveChannelSlot(
          remote_engine, results[static_cast<size_t>(i)].client_lock, client, results[static_cast<size_t>(i)].reserved);
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }

  int32_t reserved_count = 0;
  int32_t exhausted_count = 0;
  CountReserveResults(results, reserved_count, exhausted_count);
  {
    std::shared_lock<std::shared_mutex> lock(manager.mutex_);
    EXPECT_LE(manager.clients_.size() + manager.creating_count_, static_cast<size_t>(kMaxChannel));
    EXPECT_EQ(manager.creating_count_, static_cast<size_t>(reserved_count));
  }
  EXPECT_EQ(reserved_count, static_cast<int32_t>(kMaxChannel));
  EXPECT_EQ(exhausted_count, kThreadCount - static_cast<int32_t>(kMaxChannel));

  ReleaseReservations(manager, results);
  EXPECT_EQ(manager.creating_count_, 0U);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST(HixlClientBusyTest, UseCountKeepsClientBusyUntilReleased) {
  auto client = CreateMockClient();
  EXPECT_FALSE(client->IsBusy());
  client->AcquireUse();
  EXPECT_TRUE(client->IsBusy());
  client->AcquireUse();
  client->ReleaseUse();
  EXPECT_TRUE(client->IsBusy());
  client->ReleaseUse();
  EXPECT_FALSE(client->IsBusy());
}

TEST(HixlClientBusyTest, IsBusyWhenAnotherThreadHoldsTheClient) {
  auto client = CreateMockClient();
  EXPECT_FALSE(client->IsBusy());

  std::promise<void> locked;
  std::promise<void> release;
  auto release_future = release.get_future();
  std::thread holder([&client, &locked, &release_future]() {
    std::unique_lock<std::shared_mutex> lock(client->mutex_);
    locked.set_value();
    release_future.wait();
  });
  locked.get_future().wait();
  EXPECT_TRUE(client->IsBusy());

  release.set_value();
  holder.join();
  EXPECT_FALSE(client->IsBusy());
}

TEST_F(ClientManagerTest, TransferReqIndexKeepsSubmitOrderAndFindsClient) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  auto client = CreateMockClient();

  TransferReq req1 = reinterpret_cast<TransferReq>(0x1000);
  TransferReq req2 = reinterpret_cast<TransferReq>(0x2000);
  const void *user_data1 = reinterpret_cast<const void *>(0x3000);
  const void *user_data2 = reinterpret_cast<const void *>(0x4000);
  manager.RegisterTransferReq(req1, client, user_data1);
  manager.RegisterTransferReq(req2, client, user_data2);

  EXPECT_EQ(manager.GetClientByReq(req1), client);
  auto reqs = manager.GetOrderedReqs(0);
  ASSERT_EQ(reqs.size(), 2U);
  EXPECT_EQ(reqs[0].req, req1);
  EXPECT_EQ(reqs[0].client, client);
  EXPECT_EQ(reqs[0].user_data, user_data1);
  EXPECT_EQ(reqs[1].req, req2);
  EXPECT_EQ(reqs[1].client, client);
  EXPECT_EQ(reqs[1].user_data, user_data2);

  manager.EraseTransferReq(req1);
  EXPECT_EQ(manager.GetClientByReq(req1), nullptr);
  reqs = manager.GetOrderedReqs(0);
  ASSERT_EQ(reqs.size(), 1U);
  EXPECT_EQ(reqs[0].req, req2);
  EXPECT_EQ(reqs[0].client, client);
  EXPECT_EQ(reqs[0].user_data, user_data2);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, RegisterDuplicateTransferReqRemovesOldOrderNode) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  auto client = CreateMockClient();

  TransferReq req1 = reinterpret_cast<TransferReq>(0x1000);
  TransferReq req2 = reinterpret_cast<TransferReq>(0x2000);
  const void *user_data1 = reinterpret_cast<const void *>(0x3000);
  const void *user_data2 = reinterpret_cast<const void *>(0x4000);
  const void *updated_user_data1 = reinterpret_cast<const void *>(0x5000);
  manager.RegisterTransferReq(req1, client, user_data1);
  manager.RegisterTransferReq(req2, client, user_data2);
  manager.RegisterTransferReq(req1, client, updated_user_data1);

  auto reqs = manager.GetOrderedReqs(0);
  ASSERT_EQ(reqs.size(), 2U);
  EXPECT_EQ(reqs[0].req, req2);
  EXPECT_EQ(reqs[0].user_data, user_data2);
  EXPECT_EQ(reqs[1].req, req1);
  EXPECT_EQ(reqs[1].user_data, updated_user_data1);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST(HixlEngineBatchStatusTest, BusyClientReturnsWaitingAndBatchQueriesOtherClients) {
  HixlEngine engine("127.0.0.1:26200");
  ASSERT_EQ(engine.client_manager_.Initialize(false), SUCCESS);
  auto busy_transport = std::make_unique<MockClientTransport>();
  auto other_transport = std::make_unique<MockClientTransport>();
  busy_transport->default_status = TransferStatus::COMPLETED;
  other_transport->default_status = TransferStatus::COMPLETED;
  auto busy_client = CreateMockClient(std::move(busy_transport));
  auto other_client = CreateMockClient(std::move(other_transport));
  const auto busy_req = reinterpret_cast<TransferReq>(0x1000);
  const auto other_req = reinterpret_cast<TransferReq>(0x2000);
  RegisterMockTransferReq(engine, busy_client, busy_req, nullptr);
  RegisterMockTransferReq(engine, other_client, other_req, nullptr);

  TransferStatus status = TransferStatus::FAILED;
  std::vector<TransferResult> results;
  std::unique_lock<std::shared_mutex> lock(busy_client->mutex_);
  auto query = std::async(std::launch::async, [&] {
    const auto single_ret = engine.GetTransferStatus(busy_req, status);
    GetTransferStatusArgs args{};
    args.skip_waiting = true;
    return std::make_pair(single_ret, engine.GetTransferStatus(args, results));
  });
  const auto returned = query.wait_for(std::chrono::seconds(1));
  lock.unlock();
  EXPECT_EQ(returned, std::future_status::ready);
  const auto [single_ret, batch_ret] = query.get();
  EXPECT_EQ(single_ret, SUCCESS);
  EXPECT_EQ(batch_ret, SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);
  ASSERT_EQ(results.size(), 1U);
  EXPECT_EQ(results[0].req, other_req);
  EXPECT_EQ(results[0].status, TransferStatus::COMPLETED);
  EXPECT_EQ(engine.GetTransferStatus(busy_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, DestroyClientClearsTransferReqIndex) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  auto client = CreateMockClient();
  manager.clients_["127.0.0.1:26300"] = client;

  TransferReq req = reinterpret_cast<TransferReq>(0x1000);
  manager.RegisterTransferReq(req, client, nullptr);
  EXPECT_EQ(manager.DestroyClient("127.0.0.1:26300"), SUCCESS);
  EXPECT_EQ(manager.GetClientByReq(req), nullptr);
  EXPECT_TRUE(manager.GetOrderedReqs(0).empty());
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST(HixlEngineBatchStatusTest, ReturnsResultsInSubmitOrderWithUserData) {
  HixlEngine engine("127.0.0.1:26200");
  ASSERT_EQ(engine.client_manager_.Initialize(false), SUCCESS);
  auto transport = std::make_unique<MockClientTransport>();
  TransferReq req1 = reinterpret_cast<TransferReq>(0x1000);
  TransferReq req2 = reinterpret_cast<TransferReq>(0x2000);
  transport->status_by_req[req1] = TransferStatus::WAITING;
  transport->status_by_req[req2] = TransferStatus::COMPLETED;
  auto client = CreateMockClient(std::move(transport));

  const void *user_data1 = reinterpret_cast<const void *>(0x3000);
  const void *user_data2 = reinterpret_cast<const void *>(0x4000);
  RegisterMockTransferReq(engine, client, req1, user_data1);
  RegisterMockTransferReq(engine, client, req2, user_data2);

  GetTransferStatusArgs args{};
  std::vector<TransferResult> results;
  EXPECT_EQ(engine.GetTransferStatus(args, results), SUCCESS);

  ASSERT_EQ(results.size(), 2U);
  EXPECT_EQ(results[0].req, req1);
  EXPECT_EQ(results[0].user_data, user_data1);
  EXPECT_EQ(results[0].status, TransferStatus::WAITING);
  EXPECT_EQ(results[1].req, req2);
  EXPECT_EQ(results[1].user_data, user_data2);
  EXPECT_EQ(results[1].status, TransferStatus::COMPLETED);
  EXPECT_EQ(engine.client_manager_.GetClientByReq(req1), client);
  EXPECT_EQ(engine.client_manager_.GetClientByReq(req2), nullptr);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST(HixlEngineBatchStatusTest, SkipWaitingAndMaxQueryCountFilterResults) {
  HixlEngine engine("127.0.0.1:26200");
  ASSERT_EQ(engine.client_manager_.Initialize(false), SUCCESS);
  auto transport = std::make_unique<MockClientTransport>();
  TransferReq waiting_req = reinterpret_cast<TransferReq>(0x1000);
  TransferReq completed_req1 = reinterpret_cast<TransferReq>(0x2000);
  TransferReq completed_req2 = reinterpret_cast<TransferReq>(0x3000);
  transport->status_by_req[waiting_req] = TransferStatus::WAITING;
  transport->status_by_req[completed_req1] = TransferStatus::COMPLETED;
  transport->status_by_req[completed_req2] = TransferStatus::COMPLETED;
  auto client = CreateMockClient(std::move(transport));

  const void *waiting_user_data = reinterpret_cast<const void *>(0x4000);
  const void *completed_user_data1 = reinterpret_cast<const void *>(0x5000);
  const void *completed_user_data2 = reinterpret_cast<const void *>(0x6000);
  RegisterMockTransferReq(engine, client, waiting_req, waiting_user_data);
  RegisterMockTransferReq(engine, client, completed_req1, completed_user_data1);
  RegisterMockTransferReq(engine, client, completed_req2, completed_user_data2);

  GetTransferStatusArgs args{};
  args.skip_waiting = true;
  args.max_query_count = 1;
  std::vector<TransferResult> results;
  EXPECT_EQ(engine.GetTransferStatus(args, results), SUCCESS);

  ASSERT_EQ(results.size(), 1U);
  EXPECT_EQ(results[0].req, completed_req1);
  EXPECT_EQ(results[0].user_data, completed_user_data1);
  EXPECT_EQ(results[0].status, TransferStatus::COMPLETED);
  EXPECT_EQ(engine.client_manager_.GetClientByReq(waiting_req), client);
  EXPECT_EQ(engine.client_manager_.GetClientByReq(completed_req1), nullptr);
  EXPECT_EQ(engine.client_manager_.GetClientByReq(completed_req2), client);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

// Requests beyond max_query_count are not queried in a round. They stay registered with the client and with the
// engine, so the next round still reports them as completed instead of failing to find them.
TEST(HixlEngineBatchStatusTest, RequestsBeyondMaxQueryCountAreReportedByTheNextRound) {
  HixlEngine engine("127.0.0.1:26200");
  ASSERT_EQ(engine.client_manager_.Initialize(false), SUCCESS);
  auto transport = std::make_unique<MockClientTransport>();
  const TransferReq first = reinterpret_cast<TransferReq>(0x2000);
  const TransferReq second = reinterpret_cast<TransferReq>(0x3000);
  const TransferReq third = reinterpret_cast<TransferReq>(0x7000);
  transport->status_by_req[first] = TransferStatus::COMPLETED;
  transport->status_by_req[second] = TransferStatus::COMPLETED;
  transport->status_by_req[third] = TransferStatus::COMPLETED;
  auto client = CreateMockClient(std::move(transport));
  RegisterMockTransferReq(engine, client, first, nullptr);
  RegisterMockTransferReq(engine, client, second, nullptr);
  RegisterMockTransferReq(engine, client, third, nullptr);

  GetTransferStatusArgs args{};
  args.max_query_count = 2U;
  std::vector<TransferResult> results;
  ASSERT_EQ(engine.GetTransferStatus(args, results), SUCCESS);
  ASSERT_EQ(results.size(), 2U);
  EXPECT_EQ(results[0].req, first);
  EXPECT_EQ(results[0].status, TransferStatus::COMPLETED);
  EXPECT_EQ(results[1].req, second);
  EXPECT_EQ(results[1].status, TransferStatus::COMPLETED);
  // The third request was not queried, so it is still known to the engine and to the client.
  EXPECT_EQ(engine.client_manager_.GetClientByReq(third), client);
  EXPECT_FALSE(client->request_manager_.Empty());

  results.clear();
  ASSERT_EQ(engine.GetTransferStatus(args, results), SUCCESS);
  ASSERT_EQ(results.size(), 1U);
  EXPECT_EQ(results[0].req, third);
  EXPECT_EQ(results[0].status, TransferStatus::COMPLETED);
  EXPECT_EQ(engine.client_manager_.GetClientByReq(third), nullptr);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

// max_query_count limits the results of one call over all clients: every client only gets what the clients
// before it left over.
TEST(HixlEngineBatchStatusTest, MaxQueryCountIsSharedByAllClients) {
  HixlEngine engine("127.0.0.1:26200");
  ASSERT_EQ(engine.client_manager_.Initialize(false), SUCCESS);
  auto first_transport = std::make_unique<MockClientTransport>();
  const TransferReq first_a = reinterpret_cast<TransferReq>(0x2000);
  const TransferReq first_b = reinterpret_cast<TransferReq>(0x3000);
  first_transport->status_by_req[first_a] = TransferStatus::COMPLETED;
  first_transport->status_by_req[first_b] = TransferStatus::COMPLETED;
  auto first_client = CreateMockClient(std::move(first_transport));
  auto second_transport = std::make_unique<MockClientTransport>();
  const TransferReq second_a = reinterpret_cast<TransferReq>(0x7000);
  const TransferReq second_b = reinterpret_cast<TransferReq>(0x8000);
  second_transport->status_by_req[second_a] = TransferStatus::COMPLETED;
  second_transport->status_by_req[second_b] = TransferStatus::COMPLETED;
  auto second_client = CreateMockClient(std::move(second_transport));
  RegisterMockTransferReq(engine, first_client, first_a, nullptr);
  RegisterMockTransferReq(engine, first_client, first_b, nullptr);
  RegisterMockTransferReq(engine, second_client, second_a, nullptr);
  RegisterMockTransferReq(engine, second_client, second_b, nullptr);

  GetTransferStatusArgs args{};
  args.max_query_count = 3U;
  std::vector<TransferResult> results;
  ASSERT_EQ(engine.GetTransferStatus(args, results), SUCCESS);
  ASSERT_EQ(results.size(), 3U);
  for (const auto &result : results) {
    EXPECT_EQ(result.status, TransferStatus::COMPLETED) << result.req;
  }
  EXPECT_EQ(engine.client_manager_.GetClientByReq(second_b), second_client);
  EXPECT_FALSE(second_client->request_manager_.Empty());

  results.clear();
  ASSERT_EQ(engine.GetTransferStatus(args, results), SUCCESS);
  ASSERT_EQ(results.size(), 1U);
  EXPECT_EQ(results[0].req, second_b);
  EXPECT_EQ(results[0].status, TransferStatus::COMPLETED);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

// With interleaved clients the queried set and the reported set must still be the same: a request that is queried
// and already completed must be reported in the same round. Otherwise the client consumes it while the engine
// stops before its global position, and the next round reports the completed transfer as FAILED.
TEST(HixlEngineBatchStatusTest, InterleavedClientsQueryOnlyReportedRequests) {
  HixlEngine engine("127.0.0.1:26200");
  ASSERT_EQ(engine.client_manager_.Initialize(false), SUCCESS);
  auto first_transport = std::make_unique<MockClientTransport>();
  const TransferReq a1 = reinterpret_cast<TransferReq>(0x2000);
  const TransferReq a2 = reinterpret_cast<TransferReq>(0x3000);
  first_transport->status_by_req[a1] = TransferStatus::COMPLETED;
  first_transport->status_by_req[a2] = TransferStatus::COMPLETED;
  auto first_client = CreateMockClient(std::move(first_transport));
  auto second_transport = std::make_unique<MockClientTransport>();
  const TransferReq b1 = reinterpret_cast<TransferReq>(0x7000);
  second_transport->status_by_req[b1] = TransferStatus::COMPLETED;
  auto second_client = CreateMockClient(std::move(second_transport));
  // Global order is a1(client1), b1(client2), a2(client1).
  RegisterMockTransferReq(engine, first_client, a1, nullptr);
  RegisterMockTransferReq(engine, second_client, b1, nullptr);
  RegisterMockTransferReq(engine, first_client, a2, nullptr);

  GetTransferStatusArgs args{};
  args.max_query_count = 2U;
  std::vector<TransferResult> results;
  ASSERT_EQ(engine.GetTransferStatus(args, results), SUCCESS);
  ASSERT_EQ(results.size(), 2U);
  EXPECT_EQ(results[0].req, a1);
  EXPECT_EQ(results[1].req, b1);
  // a2 is beyond the round budget, so it must be neither queried nor consumed by the client.
  EXPECT_FALSE(first_client->request_manager_.Empty());
  EXPECT_EQ(engine.client_manager_.GetClientByReq(a2), first_client);

  results.clear();
  ASSERT_EQ(engine.GetTransferStatus(args, results), SUCCESS);
  ASSERT_EQ(results.size(), 1U);
  EXPECT_EQ(results[0].req, a2);
  EXPECT_EQ(results[0].status, TransferStatus::COMPLETED);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST(HixlEngineBatchStatusTest, DisconnectedEngineStopsAtMaxQueryCount) {
  HixlEngine engine("127.0.0.1:26200");
  DisconnectedBatchStatusContext ctx{};
  SetupDisconnectedEngineWithFailedTransferReqs(engine, ctx);

  GetTransferStatusArgs args{};
  args.max_query_count = 2;
  std::vector<TransferResult> results;
  EXPECT_EQ(engine.GetTransferStatus(args, results), SUCCESS);

  ASSERT_EQ(results.size(), 2U);
  EXPECT_EQ(results[0].req, ctx.req1);
  EXPECT_EQ(results[0].status, TransferStatus::FAILED);
  EXPECT_EQ(results[1].req, ctx.req2);
  EXPECT_EQ(results[1].status, TransferStatus::FAILED);
  EXPECT_EQ(engine.client_manager_.GetClientByReq(ctx.req1), nullptr);
  EXPECT_EQ(engine.client_manager_.GetClientByReq(ctx.req2), nullptr);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST(HixlEngineBatchStatusTest, SkipWaitingStillReturnsFailedAfterEngineDisconnect) {
  HixlEngine engine("127.0.0.1:26200");
  DisconnectedBatchStatusContext ctx{};
  SetupDisconnectedEngineWithFailedTransferReqs(engine, ctx);

  GetTransferStatusArgs args{};
  args.skip_waiting = true;
  std::vector<TransferResult> results;
  EXPECT_EQ(engine.GetTransferStatus(args, results), SUCCESS);

  ASSERT_EQ(results.size(), 2U);
  EXPECT_EQ(results[0].req, ctx.req1);
  EXPECT_EQ(results[0].user_data, ctx.user_data1);
  EXPECT_EQ(results[0].status, TransferStatus::FAILED);
  EXPECT_EQ(results[1].req, ctx.req2);
  EXPECT_EQ(results[1].user_data, ctx.user_data2);
  EXPECT_EQ(results[1].status, TransferStatus::FAILED);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

// failover 开启：批量查询失败后链路仍在，其余请求继续被查询而不是被整批判失败。
TEST(HixlEngineBatchStatusTest, FailedStatusKeepsEngineWhenFailoverEnabled) {
  HixlEngine engine("127.0.0.1:26200");
  DisconnectedBatchStatusContext ctx{};
  SetupDisconnectedEngineWithFailedTransferReqs(engine, ctx);
  engine.client_manager_.clients_["127.0.0.1:26300"] = ctx.client;
  engine.failover_enabled_ = true;

  GetTransferStatusArgs args{};
  std::vector<TransferResult> results;
  EXPECT_EQ(engine.GetTransferStatus(args, results), SUCCESS);
  ASSERT_EQ(results.size(), 2U);
  EXPECT_EQ(results[0].status, TransferStatus::FAILED);
  EXPECT_EQ(results[1].status, TransferStatus::FAILED);
  EXPECT_EQ(engine.client_manager_.GetClient("127.0.0.1:26300"), ctx.client);
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST(HixlEngineBatchStatusTest, StaleClientGetStatusDoesNotDestroyReplacementClient) {
  HixlEngine engine("127.0.0.1:26200");
  engine.is_initialized_ = true;
  engine.auto_connect_ = true;
  engine.failover_enabled_ = false;
  ASSERT_EQ(engine.client_manager_.Initialize(false), SUCCESS);

  auto stale_transport = std::make_unique<MockClientTransport>();
  stale_transport->default_ret = FAILED;
  auto stale_client = CreateMockClient(std::move(stale_transport), "127.0.0.1:26300");
  auto live_transport = std::make_unique<MockClientTransport>();
  live_transport->default_status = TransferStatus::COMPLETED;
  auto live_client = CreateMockClient(std::move(live_transport), "127.0.0.1:26300");
  engine.client_manager_.clients_["127.0.0.1:26300"] = live_client;

  const TransferReq stale_single = reinterpret_cast<TransferReq>(0x3100);
  RegisterMockTransferReq(engine, stale_client, stale_single, nullptr);
  TransferStatus single_status = TransferStatus::WAITING;
  EXPECT_EQ(engine.GetTransferStatus(stale_single, single_status), FAILED);
  EXPECT_EQ(single_status, TransferStatus::FAILED);
  EXPECT_EQ(engine.client_manager_.GetClient("127.0.0.1:26300"), live_client);
  EXPECT_TRUE(live_client->IsConnected());

  ASSERT_EQ(stale_client->Disconnect(), SUCCESS);
  const TransferReq stale_b1 = reinterpret_cast<TransferReq>(0x3200);
  const TransferReq stale_b2 = reinterpret_cast<TransferReq>(0x3300);
  const TransferReq live_b3 = reinterpret_cast<TransferReq>(0x3400);
  RegisterMockTransferReq(engine, stale_client, stale_b1, nullptr);
  RegisterMockTransferReq(engine, stale_client, stale_b2, nullptr);
  RegisterMockTransferReq(engine, live_client, live_b3, nullptr);

  GetTransferStatusArgs args{};
  std::vector<TransferResult> results;
  ASSERT_EQ(engine.GetTransferStatus(args, results), SUCCESS);
  ASSERT_EQ(results.size(), 3U);
  EXPECT_EQ(results[0].req, stale_b1);
  EXPECT_EQ(results[0].status, TransferStatus::FAILED);
  EXPECT_EQ(results[1].req, stale_b2);
  EXPECT_EQ(results[1].status, TransferStatus::FAILED);
  EXPECT_EQ(results[2].req, live_b3);
  EXPECT_EQ(results[2].status, TransferStatus::COMPLETED);
  EXPECT_EQ(engine.client_manager_.GetClient("127.0.0.1:26300"), live_client);
  EXPECT_TRUE(live_client->IsConnected());
  EXPECT_EQ(engine.client_manager_.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, DeregisterMemInvokesEveryClient) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  auto transport_a = std::make_unique<MockClientTransport>();
  auto transport_b = std::make_unique<MockClientTransport>();
  MockClientTransport *raw_a = transport_a.get();
  MockClientTransport *raw_b = transport_b.get();
  manager.clients_["engine-a"] = CreateMockClient(std::move(transport_a));
  manager.clients_["engine-b"] = CreateMockClient(std::move(transport_b));

  MemHandle mem_handle = reinterpret_cast<MemHandle>(0x2000);
  EXPECT_EQ(manager.DeregisterMem(mem_handle), SUCCESS);
  ASSERT_EQ(raw_a->deregistered_handles.size(), 1U);
  ASSERT_EQ(raw_b->deregistered_handles.size(), 1U);
  EXPECT_EQ(raw_a->deregistered_handles[0], mem_handle);
  EXPECT_EQ(raw_b->deregistered_handles[0], mem_handle);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST_F(ClientManagerTest, DeregisterMemStopsOnFailure) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  auto transport_a = std::make_unique<MockClientTransport>();
  auto transport_b = std::make_unique<MockClientTransport>();
  MockClientTransport *raw_a = transport_a.get();
  MockClientTransport *raw_b = transport_b.get();
  raw_a->deregister_ret = FAILED;
  manager.clients_["engine-a"] = CreateMockClient(std::move(transport_a));
  manager.clients_["engine-b"] = CreateMockClient(std::move(transport_b));

  EXPECT_EQ(manager.DeregisterMem(reinterpret_cast<MemHandle>(0x3000)), FAILED);
  EXPECT_EQ(raw_a->deregistered_handles.size(), 1U);
  EXPECT_EQ(raw_b->deregistered_handles.size(), 0U);
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

// A failed push rolls back every link already registered in this call; untouched links stay clean.
TEST_F(ClientManagerTest, RegisterMemFailureRollsBackAttemptedClients) {
  ClientManager manager;
  EXPECT_EQ(manager.Initialize(false), SUCCESS);
  auto transport_a = std::make_unique<MockClientTransport>();
  auto transport_b = std::make_unique<MockClientTransport>();
  auto transport_c = std::make_unique<MockClientTransport>();
  MockClientTransport *raw_a = transport_a.get();
  MockClientTransport *raw_b = transport_b.get();
  MockClientTransport *raw_c = transport_c.get();
  raw_b->register_ret = FAILED;
  manager.clients_["engine-a"] = CreateMockClient(std::move(transport_a));
  manager.clients_["engine-b"] = CreateMockClient(std::move(transport_b));
  manager.clients_["engine-c"] = CreateMockClient(std::move(transport_c));

  const MemHandleInfo mem_info{reinterpret_cast<MemHandle>(0x3000), MemDesc{}, MEM_DEVICE};
  EXPECT_EQ(manager.RegisterMem(mem_info), FAILED);
  EXPECT_EQ(raw_a->registered_mems.size(), 1U);
  EXPECT_EQ(raw_a->deregistered_handles.size(), 1U);
  EXPECT_EQ(raw_b->registered_mems.size(), 1U);
  EXPECT_EQ(raw_b->deregistered_handles.size(), 1U);
  EXPECT_TRUE(raw_c->registered_mems.empty());
  EXPECT_TRUE(raw_c->deregistered_handles.empty());
  EXPECT_EQ(manager.Finalize(), SUCCESS);
}

TEST(HixlClientDeregisterTest, DeregisterMemWithoutTransportSucceeds) {
  ClientConfig config{};
  HixlClient client("127.0.0.1", 26300, config);
  EXPECT_EQ(client.DeregisterMem(reinterpret_cast<MemHandle>(0x1000)), SUCCESS);
}

TEST(HixlClientDeregisterTest, DeregisterMemPropagatesTransportError) {
  auto transport = std::make_unique<MockClientTransport>();
  transport->deregister_ret = FAILED;
  ClientPtr client = CreateMockClient(std::move(transport));
  EXPECT_EQ(client->DeregisterMem(reinterpret_cast<MemHandle>(0x1000)), FAILED);
}

namespace {
// One memory of a remote md with the JSON text of its entry: a registration on one peer endpoint whose descriptor
// is the base64 of the raw bytes.
struct RemoteMem {
  std::string entry;
};
RemoteMem MakeRemoteMem(uint64_t addr, uint64_t size, const std::string &tag, uint64_t ep_handle,
                        const std::vector<uint8_t> &raw) {
  std::ostringstream entry;
  entry << R"({"addr":)" << addr << R"(,"size":)" << size << R"(,"type":"DEVICE","tag":")" << tag
        << R"(","endpoints":[{"ep":)" << ep_handle << R"(,"desc":")" << EncodeBase64(raw) << R"("}]})";
  return RemoteMem{entry.str()};
}
// An md whose mem text is the array of the given entries, in the given order.
EngineMd MakeRemoteMemMd(const std::vector<RemoteMem> &mem) {
  std::string text = "[";
  for (size_t i = 0U; i < mem.size(); ++i) {
    text += (i > 0U ? "," : "") + mem[i].entry;
  }
  return EngineMd{kEngineMdVersion, "127.0.0.1:26300", "127.0.0.1:26300", text + "]"};
}
}  // namespace

// ImportRemoteMD takes this path once HCOMM can import on an established link; the tests call it directly.
class HixlClientRemoteMemImportTest : public hixl::test::PlainTlsTest {};

// A connected mock link whose transport counts the calls it receives.
ClientPtr CreateImportLink(MockClientTransport *&raw) {
  auto transport = std::make_unique<MockClientTransport>();
  raw = transport.get();
  return CreateMockClient(std::move(transport));
}

// A connected link imports without rebuilding it, the mem text reaches the transport unchanged, and the link is
// held for the whole import. A failed import returns the raw error and keeps the link.
TEST_F(HixlClientRemoteMemImportTest, ConnectedLinkImportsMemsWithoutRebuild) {
  MockClientTransport *raw = nullptr;
  const ClientPtr client = CreateImportLink(raw);
  bool busy_during_import = false;
  raw->import_remote_mem_hook = [&client, &busy_during_import]() { busy_during_import = client->IsBusy(); };
  const EngineMd md = MakeRemoteMemMd({MakeRemoteMem(0x1000U, 0x200U, "w", 0x11U, {1U, 2U, 3U})});
  ASSERT_EQ(client->ImportRemoteMemWithoutRebuild(1000U, md), SUCCESS);
  EXPECT_EQ(raw->import_remote_mem_calls, 1U);
  EXPECT_EQ(raw->last_imported_mem_json, md.mem);
  EXPECT_TRUE(busy_during_import);
  EXPECT_FALSE(client->IsBusy());
  EXPECT_FALSE(client->local_mem_changed_);
  // Every import reaches the transport, and an extended md is passed on the same way; the link is never rebuilt.
  const EngineMd extended = MakeRemoteMemMd(
      {MakeRemoteMem(0x1000U, 0x200U, "same", 0x11U, {4U}), MakeRemoteMem(0x2000U, 0x100U, "new", 0x11U, {5U})});
  ASSERT_EQ(client->ImportRemoteMemWithoutRebuild(1000U, extended), SUCCESS);
  EXPECT_EQ(raw->import_remote_mem_calls, 2U);
  EXPECT_EQ(raw->last_imported_mem_json, extended.mem);
  EXPECT_EQ(raw->connect_calls, 0U);
  EXPECT_EQ(raw->disconnect_calls, 0U);
  raw->import_remote_mem_ret = FAILED;
  EXPECT_EQ(client->ImportRemoteMemWithoutRebuild(1000U, md), FAILED);
  EXPECT_TRUE(client->is_connected_);
  EXPECT_EQ(raw->disconnect_calls, 0U);
}

// A disconnected link rejects the import: no connect, no import, and the link state stays untouched.
TEST_F(HixlClientRemoteMemImportTest, DisconnectedLinkRejectsImportWithoutReconnect) {
  MockClientTransport *raw = nullptr;
  const ClientPtr client = CreateImportLink(raw);
  client->is_connected_ = false;
  client->local_mem_changed_ = true;
  const EngineMd md = MakeRemoteMemMd({MakeRemoteMem(0x3000U, 0x400U, "kv", 0x22U, {9U})});
  EXPECT_EQ(client->ImportRemoteMemWithoutRebuild(1000U, md), NOT_CONNECTED);
  EXPECT_EQ(raw->connect_calls, 0U);
  EXPECT_EQ(raw->import_remote_mem_calls, 0U);
  EXPECT_FALSE(client->is_connected_);
  EXPECT_FALSE(client->imported_mem_.has_value());
  EXPECT_TRUE(client->local_mem_changed_);
}

}  // namespace hixl
