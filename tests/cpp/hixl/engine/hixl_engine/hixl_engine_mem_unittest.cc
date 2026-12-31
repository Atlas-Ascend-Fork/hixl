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
 * @file hixl_engine_mem_unittest.cc
 * @brief HixlEngine 内存注册注销与内存描述符导入导出用例
 */

#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <utility>
#include <optional>
#include <gtest/gtest.h>
#include "acl/acl.h"
#include "common/ctrl_msg_plugin.h"

#define private public
#include "engine/transport/direct_client_transport.h"
#include "engine/transport/ub_client_transport.h"
#include "engine/routing/routing_client_transport.h"
#undef private
#include "engine/hixl_test_helpers.h"

#include "engine/engine_md_test_helper.h"
#include "engine/hixl_engine/hixl_engine_test_helpers.h"

namespace hixl {

using namespace hixl_engine_test;

using test_helpers::MakeMd;

TEST_F(HixlEngineTest, TestDeregisterUnregisteredMem) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  std::string local_engine = "127.0.0.1";
  HixlEngine engine(AscendString(local_engine.c_str()));
  CreateAndInitEngine(engine, options1);
  MemHandle handle = (MemHandle)0x100;
  // deregister unregister mem
  EXPECT_EQ(engine.DeregisterMem(handle), SUCCESS);
  engine.Finalize();
}

static bool ClientHasLocalMem(const ClientPtr &client, MemHandle mem_handle) {
  if (client == nullptr || client->client_transport_ == nullptr) {
    return false;
  }
  // HixlClient always holds a RoutingClientTransport; the leaf transport sits on its primary route.
  IClientTransport *primary = client->client_transport_.get();
  const auto *routing = dynamic_cast<const RoutingClientTransport *>(primary);
  if (routing != nullptr) {
    primary = routing->group_->RouteAt(0U).transport.get();
  }
  auto *direct = dynamic_cast<DirectClientTransport *>(primary);
  if (direct != nullptr) {
    return direct->handle_to_mem_handle_.count(mem_handle) != 0U;
  }
  auto *ub = dynamic_cast<UbClientTransport *>(primary);
  if (ub != nullptr) {
    return ub->handle_to_mem_record_.count(mem_handle) != 0U;
  }
  return false;
}

TEST_F(HixlEngineTest, DeregisterMemWhileConnectedReturnsSuccess) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  InitEnginesWithRegisteredMem(engine1, engine2, src, dst, handle1, handle2);

  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);

  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);

  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {desc}, kTimeOut), PARAM_INVALID);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, DeregisterMemWhileUbConnectedReturnsSuccess) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  InitEnginesWithRegisteredMem(engine1, engine2, src, dst, handle1, handle2, true);
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);

  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_FALSE(engine1.client_manager_.IsEmpty());
  EXPECT_EQ(engine1.mem_map_.count(handle1), 0U);

  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {desc}, kTimeOut), PARAM_INVALID);
  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, DeregisterOneMemKeepsOtherMemTransferable) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src_keep = 1;
  int32_t dst_keep = 2;
  int32_t src_drop = 3;
  int32_t dst_drop = 4;
  MemHandle handle_keep1 = nullptr;
  MemHandle handle_keep2 = nullptr;
  MemHandle handle_drop1 = nullptr;
  MemHandle handle_drop2 = nullptr;
  InitEnginesWithRegisteredMem(engine1, engine2, src_keep, dst_keep, handle_keep1, handle_keep2);
  Register(engine1, &src_drop, handle_drop1);
  Register(engine2, &dst_drop, handle_drop2);
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);

  EXPECT_EQ(engine1.DeregisterMem(handle_drop1), SUCCESS);
  EXPECT_EQ(engine1.mem_map_.count(handle_keep1), 1U);
  EXPECT_FALSE(engine1.client_manager_.IsEmpty());

  TransferOpDesc keep_desc{reinterpret_cast<uintptr_t>(&src_keep), reinterpret_cast<uintptr_t>(&dst_keep),
                           sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {keep_desc}, kTimeOut), SUCCESS);
  EXPECT_EQ(src_keep, 2);
  TransferOpDesc drop_desc{reinterpret_cast<uintptr_t>(&src_drop), reinterpret_cast<uintptr_t>(&dst_drop),
                           sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {drop_desc}, kTimeOut), PARAM_INVALID);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle_keep1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle_keep2), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle_drop2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, DeregisterMemTwiceWhileConnectedIsIdempotent) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  InitAutoConnectEngines(engine1, engine2, src, dst, handle1, handle2);
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);

  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_FALSE(engine1.client_manager_.IsEmpty());

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, DeregisterMemConcurrentWithConnectRemovesMemFromNewClient) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  InitEnginesWithRegisteredMem(engine1, engine2, src, dst, handle1, handle2);

  Status connect_ret = FAILED;
  std::thread connect_thread(
      [&engine1, &connect_ret]() { connect_ret = engine1.Connect("127.0.0.1:26300", kTimeOut); });
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  connect_thread.join();
  EXPECT_EQ(engine1.mem_map_.count(handle1), 0U);

  ClientPtr client = engine1.client_manager_.GetClient("127.0.0.1:26300");
  if (connect_ret == SUCCESS || connect_ret == ALREADY_CONNECTED) {
    ASSERT_NE(client, nullptr);
    EXPECT_FALSE(ClientHasLocalMem(client, handle1));
    EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  }

  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

// ==================== ImportRemoteMD lifecycle ====================

// Invalid md input and self-import are rejected without registering anything.
TEST_F(HixlEngineTest, ImportRemoteMDRejectsInvalidMdAndSelfImport) {
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);
  const std::vector<std::string> bad_mds = {
      "not json",
      "",
      R"({"version":"2.0"})",
      // A valid md carrying our own engine name
      MakeMd("127.0.0.1", "127.0.0.1:26300"),
  };
  for (const auto &md : bad_mds) {
    std::string remote_engine;
    EXPECT_EQ(engine.ImportRemoteMD(md, remote_engine), PARAM_INVALID) << "md: " << md;
  }
  EXPECT_TRUE(engine.client_manager_.IsEmpty());
  engine.Finalize();
}

// The engine registers a remote engine's listen address once an import succeeds; read it for tests.
static std::optional<std::string> GetListenAddr(const HixlEngine &engine, const std::string &remote_engine) {
  const auto it = engine.remote_listen_addrs_.find(remote_engine);
  if (it == engine.remote_listen_addrs_.cend()) {
    return std::nullopt;
  }
  return it->second;
}

TEST_F(HixlEngineTest, ImportedMdsLifecycle) {
  const std::string listen = LocalListen(26315);
  HixlEngine exporter(AscendString("node-A"));
  CreateAndInitEngine(exporter, NamedListenOptions(listen));
  HixlEngine engine(AscendString("127.0.0.1"));
  CreateAndInitEngine(engine, options1);

  // Not imported yet: no dial address.
  EXPECT_FALSE(GetListenAddr(engine, "node-A").has_value());

  std::string md;
  ASSERT_EQ(exporter.ExportLocalMD(md), SUCCESS);
  std::string remote_engine;
  ASSERT_EQ(engine.ImportRemoteMD(md, remote_engine), SUCCESS);
  const ClientPtr link = engine.client_manager_.GetClient("node-A");
  ASSERT_NE(link, nullptr);
  auto dial = GetListenAddr(engine, "node-A");
  ASSERT_TRUE(dial.has_value());
  EXPECT_EQ(*dial, listen);

  // Disconnect drops the link but keeps the registration: Connect dials the registered address.
  EXPECT_EQ(engine.Disconnect(AscendString("node-A"), kTimeOut), SUCCESS);
  EXPECT_EQ(engine.client_manager_.GetClient("node-A"), nullptr);
  EXPECT_EQ(engine.Connect(AscendString("node-A"), kTimeOut), SUCCESS);
  const ClientPtr rebuilt = engine.client_manager_.GetClient("node-A");
  ASSERT_NE(rebuilt, nullptr);
  EXPECT_NE(rebuilt, link);

  // Finalize is the only point that clears the registration.
  engine.Finalize();
  EXPECT_FALSE(GetListenAddr(engine, "node-A").has_value());
  exporter.Finalize();
}

// A changed remote memory set reconnects the same link in place; in-flight requests die with the old
// transport and their index entries are dropped.
TEST_F(HixlEngineTest, ImportRemoteMDChangedMemSetRebuildsLink) {
  CtrlMsgPlugin listener;  // declared first so it outlives the engine
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);
  ASSERT_TRUE(StartLoopbackListener(listener));
  const uint16_t free_port = RequireFreeLoopbackPort();
  const std::string addr = "127.0.0.1:" + std::to_string(free_port);
  const EngineMd baseline{kEngineMdVersion, "node-B", addr, ""};
  MockClientTransport *raw_transport = nullptr;
  const ClientPtr link = InjectLiveLink(engine, "node-B", listener, free_port, baseline,
                                        std::make_unique<MockClientTransport>(), raw_transport);
  ASSERT_NE(link, nullptr);
  const TransferReq stale_req = reinterpret_cast<TransferReq>(0x5150);
  RegisterMockTransferReq(engine, link, stale_req, nullptr);
  std::string remote_engine;
  const std::string md = MakeMd("node-B", addr, R"([{"addr":"0x1000","size":4096}])");
  // In-flight transfer: rebuild rejected, link and request untouched.
  EXPECT_EQ(engine.ImportRemoteMD(md, remote_engine), FAILED);
  EXPECT_EQ(engine.client_manager_.GetClientByReq(stale_req), link);
  EXPECT_EQ(engine.client_manager_.GetClient("node-B"), link);
  EXPECT_EQ(raw_transport->disconnect_calls, 0U);
  EXPECT_EQ(raw_transport->connect_calls, 0U);
  // Baseline unchanged (empty set at injection).
  ASSERT_TRUE(link->imported_mem_.has_value());
  EXPECT_TRUE(link->imported_mem_->empty());

  // After the request completes: rebuild and update the baseline.
  link->request_manager_.requests_.erase(stale_req);
  engine.client_manager_.EraseTransferReq(stale_req);
  ASSERT_EQ(engine.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_EQ(engine.client_manager_.GetClient("node-B"), link);
  EXPECT_EQ(raw_transport->disconnect_calls, 1U);
  EXPECT_EQ(raw_transport->connect_calls, 1U);
  EXPECT_TRUE(raw_transport->registered_mems.empty());
  ASSERT_TRUE(link->imported_mem_.has_value());
  EXPECT_EQ(*link->imported_mem_, R"([{"addr":"0x1000","size":4096}])");

  engine.Finalize();
}

// A live link pins the announced address; once the link is gone the address change is accepted.
// Address rules for a live link: an md whose address differs is rejected (link kept, no address
// recorded); a baseline-less link, as built by Connect, is rebuilt by its first import, and so is one whose
// registration predates the md; with no link the address is adopted.
TEST_F(HixlEngineTest, ImportRemoteMDExistingLinkAddressRules) {
  CtrlMsgPlugin listener;  // declared first so it outlives the engine
  HixlEngine engine(AscendString("127.0.0.1"));
  CreateAndInitEngine(engine, options1);
  ASSERT_TRUE(StartLoopbackListener(listener));
  std::string remote_engine;

  // node-A: registered baseline, md address differs — rejected, link kept.
  const EngineMd baseline{kEngineMdVersion, "node-A", "10.0.0.1:1000", R"([{"addr":"0x1000","size":4096}])"};
  const ClientPtr live_client = InjectClient(engine, "node-A", &listener, 1000U, "10.0.0.1", &baseline);
  ASSERT_NE(live_client, nullptr);
  EXPECT_EQ(engine.ImportRemoteMD(MakeMd("node-A", "10.0.0.2:2000"), remote_engine), PARAM_INVALID);
  EXPECT_EQ(engine.client_manager_.GetClient("node-A"), live_client);
  // The announced address is not adopted: the link keeps dialing the address it was created with.
  EXPECT_EQ(GetListenAddr(engine, "node-A"), "10.0.0.1:1000");

  // node-B: a live link without a baseline, as built by Connect, is rebuilt by the first import; the link object
  // stays and the address is recorded.
  const uint16_t free_port = RequireFreeLoopbackPort();
  const std::string dial_addr = "127.0.0.1:" + std::to_string(free_port);
  const ClientPtr link = InjectClient(engine, "node-B", &listener, free_port);
  ASSERT_NE(link, nullptr);
  auto node_b_transport = std::make_unique<MockClientTransport>();
  MockClientTransport *node_b_raw = node_b_transport.get();
  link->client_transport_ = std::move(node_b_transport);
  EXPECT_EQ(engine.ImportRemoteMD(MakeMd("node-B", dial_addr, R"([{"addr":"0x1000","size":4096}])"), remote_engine),
            SUCCESS);
  EXPECT_EQ(node_b_raw->disconnect_calls, 1U);
  EXPECT_EQ(node_b_raw->connect_calls, 1U);
  EXPECT_FALSE(link->is_finalized_);
  EXPECT_EQ(engine.client_manager_.GetClient("node-B"), link);
  EXPECT_EQ(GetListenAddr(engine, "node-B"), dial_addr);
  ASSERT_TRUE(link->imported_mem_.has_value());
  EXPECT_EQ(*link->imported_mem_, R"([{"addr":"0x1000","size":4096}])");

  // node-C: no link — the create fails fast on the released port and adopts nothing; the address
  // is registered only after a successful import.
  const std::string new_addr = "127.0.0.1:" + std::to_string(RequireFreeLoopbackPort());
  EXPECT_NE(engine.ImportRemoteMD(MakeMd("node-C", new_addr), remote_engine), PARAM_INVALID);
  EXPECT_FALSE(GetListenAddr(engine, "node-C").has_value());

  engine.Finalize();
}

// A memory registered after the link was built is registered on the reconnected link, nowhere else.
TEST_F(HixlEngineTest, ImportRemoteMDNewLocalMemTriggersRebuild) {
  CtrlMsgPlugin listener;  // declared first so it outlives the engine
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);
  const uint16_t free_port = RequireFreeLoopbackPort();
  const std::string addr = "127.0.0.1:" + std::to_string(free_port);
  ASSERT_TRUE(StartLoopbackListener(listener));
  const EngineMd baseline{kEngineMdVersion, "node-A", addr, R"([{"addr":"0x1000","size":4096}])"};
  const std::string md = MakeMd("node-A", addr, R"([{"addr":"0x1000","size":4096}])");
  MockClientTransport *raw_transport = nullptr;
  const ClientPtr client = InjectLiveLink(engine, "node-A", listener, free_port, baseline,
                                          std::make_unique<MockClientTransport>(), raw_transport);
  ASSERT_NE(client, nullptr);
  std::string remote_engine;
  int32_t late_mem = 0;
  MemHandle late_handle = nullptr;
  Register(engine, &late_mem, late_handle);
  // Local additions are pushed on register, so the transport sees them before import.
  ASSERT_EQ(raw_transport->registered_mems.size(), 1U);
  EXPECT_EQ(raw_transport->registered_mems[0].mem_handle, late_handle);
  ASSERT_EQ(engine.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_EQ(raw_transport->disconnect_calls, 1U);
  EXPECT_EQ(raw_transport->connect_calls, 1U);
  ASSERT_EQ(raw_transport->registered_mems.size(), 1U);
  EXPECT_EQ(raw_transport->registered_mems[0].mem_handle, late_handle);
  EXPECT_EQ(engine.client_manager_.GetClient("node-A"), client);

  engine.Finalize();
}

TEST_F(HixlEngineTest, ImportRemoteMDFailsWhenTeardownFails) {
  CtrlMsgPlugin listener;  // declared first so it outlives the engine
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);
  ASSERT_TRUE(StartLoopbackListener(listener));
  const uint16_t port = RequireFreeLoopbackPort();
  const std::string addr = "127.0.0.1:" + std::to_string(port);
  const EngineMd baseline{kEngineMdVersion, "node-A", addr, R"([{"addr":"0x1000","size":4096}])"};
  auto transport = std::make_unique<MockClientTransport>();
  transport->disconnect_ret = FAILED;
  MockClientTransport *raw_transport = nullptr;
  const ClientPtr client =
      InjectLiveLink(engine, "node-A", listener, port, baseline, std::move(transport), raw_transport);
  ASSERT_NE(client, nullptr);

  const std::string md = MakeMd("node-A", addr, R"([{"addr":"0x2000","size":8192}])");
  std::string remote_engine;
  // A failed teardown leaves the link disconnected, so ClientManager evicts and finalizes it
  // instead of keeping a zombie; the address stays resolvable for a subsequent Connect or retry.
  EXPECT_EQ(engine.ImportRemoteMD(md, remote_engine), FAILED);
  EXPECT_EQ(raw_transport->disconnect_calls, 1U);
  EXPECT_EQ(raw_transport->finalize_calls, 1U);
  EXPECT_TRUE(client->is_finalized_);
  EXPECT_FALSE(client->IsConnected());
  EXPECT_EQ(engine.client_manager_.GetClient("node-A"), nullptr);
  EXPECT_EQ(GetListenAddr(engine, "node-A"), addr);

  engine.Finalize();
}

TEST_F(HixlEngineTest, ImportRemoteMDFailedRebuildEvictsZombieAndAllowsConnectRetry) {
  std::string listen_ip;
  ASSERT_EQ(EngineMd::GetLocalHostIp(listen_ip), SUCCESS);
  constexpr uint32_t kPort = 26322U;
  const std::string listen =
      (listen_ip.find(':') == std::string::npos ? listen_ip : "[" + listen_ip + "]") + ":" + std::to_string(kPort);
  HixlEngine exporter(AscendString("node-R"));
  CreateAndInitEngine(exporter, NamedListenOptions(listen));
  HixlEngine peer(AscendString("127.0.0.1"));
  CreateAndInitEngine(peer, options1);

  CtrlMsgPlugin listener;
  ASSERT_TRUE(StartLoopbackListener(listener));
  auto broken_transport = std::make_unique<MockClientTransport>();
  broken_transport->connect_ret = FAILED;
  MockClientTransport *raw_transport = broken_transport.get();
  const ClientPtr old_link = InjectClient(peer, "node-R", &listener, kPort, listen_ip.c_str());
  ASSERT_NE(old_link, nullptr);
  old_link->client_transport_ = std::move(broken_transport);

  std::string md;
  ASSERT_EQ(exporter.ExportLocalMD(md), SUCCESS);
  std::string remote_engine;
  EXPECT_EQ(peer.ImportRemoteMD(md, remote_engine), FAILED);
  EXPECT_EQ(raw_transport->disconnect_calls, 1U);
  EXPECT_EQ(raw_transport->connect_calls, 1U);
  EXPECT_EQ(raw_transport->finalize_calls, 1U);
  EXPECT_TRUE(old_link->is_finalized_);
  EXPECT_EQ(peer.client_manager_.GetClient("node-R"), nullptr);

  // Zombie was evicted, so subsequent Connect succeeds instead of returning ALREADY_CONNECTED.
  EXPECT_EQ(peer.Connect(AscendString("node-R"), kTimeOut), SUCCESS);
  const ClientPtr new_link = peer.client_manager_.GetClient("node-R");
  ASSERT_NE(new_link, nullptr);
  EXPECT_NE(new_link, old_link);
  EXPECT_TRUE(new_link->IsConnected());

  peer.Finalize();
  exporter.Finalize();
}

TEST_F(HixlEngineTest, ExportLocalMDRestoresAclContextOnContextlessThread) {
  HixlEngine engine(AscendString("node-ctx"));
  CreateAndInitEngine(engine, NamedListenOptions(LocalListen(26323)));
  int32_t data = 42;
  MemHandle handle = nullptr;
  Register(engine, &data, handle);
  const aclrtContext engine_ctx = engine.aclrt_context_.ctx_;
  ASSERT_NE(engine_ctx, nullptr);

  ASSERT_EQ(aclrtSetCurrentContext(nullptr), ACL_SUCCESS);
  const int32_t set_calls_before = acl_stub_->set_current_context_calls_;
  Status export_ret = FAILED;
  std::string md;
  aclrtContext after_ctx = nullptr;
  std::thread caller([&]() {
    export_ret = engine.ExportLocalMD(md);
    (void)aclrtGetCurrentContext(&after_ctx);
  });
  caller.join();
  EXPECT_EQ(export_ret, SUCCESS);
  EXPECT_FALSE(md.empty());
  EXPECT_GT(acl_stub_->set_current_context_calls_, set_calls_before);
  EXPECT_EQ(after_ctx, engine_ctx);

  const auto other_ctx = reinterpret_cast<aclrtContext>(0x1234U);
  ASSERT_EQ(aclrtSetCurrentContext(other_ctx), ACL_SUCCESS);
  EXPECT_EQ(engine.ExportLocalMD(md), SUCCESS);
  aclrtContext restored_ctx = nullptr;
  ASSERT_EQ(aclrtGetCurrentContext(&restored_ctx), ACL_SUCCESS);
  EXPECT_EQ(restored_ctx, other_ctx);

  EXPECT_EQ(engine.DeregisterMem(handle), SUCCESS);
  engine.Finalize();
}

// An in-sync link (the same memory set, which the CS layer always writes in address order) is reused without
// touching the transport.
TEST_F(HixlEngineTest, ImportRemoteMDReusesInSyncLink) {
  CtrlMsgPlugin listener;  // declared first so it outlives the engine
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);
  ASSERT_TRUE(StartLoopbackListener(listener));
  const uint16_t port = RequireFreeLoopbackPort();
  const std::string addr = "127.0.0.1:" + std::to_string(port);
  const EngineMd baseline{kEngineMdVersion, "node-A", addr,
                          R"([{"addr":"0x1000","size":4096},{"addr":"0x2000","size":8192}])"};
  MockClientTransport *raw_transport = nullptr;
  const ClientPtr client = InjectLiveLink(engine, "node-A", listener, port, baseline,
                                          std::make_unique<MockClientTransport>(), raw_transport);
  ASSERT_NE(client, nullptr);
  std::string remote_engine;
  EXPECT_EQ(
      engine.ImportRemoteMD(MakeMd("node-A", addr, R"([{"addr":"0x1000","size":4096},{"addr":"0x2000","size":8192}])"),
                            remote_engine),
      SUCCESS);
  EXPECT_EQ(raw_transport->connect_calls, 0U);
  EXPECT_EQ(raw_transport->disconnect_calls, 0U);
  EXPECT_EQ(raw_transport->finalize_calls, 0U);
  EXPECT_TRUE(raw_transport->registered_mems.empty());
  EXPECT_EQ(engine.client_manager_.GetClient("node-A"), client);
  EXPECT_FALSE(client->is_finalized_);

  engine.Finalize();
}

// Only a listening engine exports metadata; a finalized engine is no longer initialized; the
// registered memory count is capped at what any peer can import.
TEST_F(HixlEngineTest, ExportLocalMDRejectsInvalidState) {
  HixlEngine engine(AscendString("127.0.0.1"));
  CreateAndInitEngine(engine, options1);
  std::string md = "stale";
  EXPECT_EQ(engine.ExportLocalMD(md), UNSUPPORTED);
  EXPECT_EQ(md, "stale");
  engine.Finalize();
  EXPECT_EQ(engine.ExportLocalMD(md), FAILED);

  HixlEngine named(AscendString("node-D"));
  CreateAndInitEngine(named, NamedListenOptions(LocalListen(26316)));
  std::vector<int32_t> nums(kMaxEngineMdMemCount + 1U);
  MemHandle handle = nullptr;
  for (auto &num : nums) {
    Register(named, &num, handle);
  }
  std::string named_md;
  EXPECT_EQ(named.ExportLocalMD(named_md), PARAM_INVALID);
  named.Finalize();
}

// Handle export contains only the requested handles; an empty list exports everything, and unknown handles or more
// handles than the import limit are rejected.
TEST_F(HixlEngineTest, ExportLocalMDFiltersByHandles) {
  HixlEngine engine(AscendString("node-E"));
  CreateAndInitEngine(engine, NamedListenOptions(LocalListen(26318)));
  int32_t first = 1;
  int32_t second = 2;
  MemHandle first_handle = nullptr;
  MemHandle second_handle = nullptr;
  Register(engine, &first, first_handle);
  Register(engine, &second, second_handle);
  std::string md;
  // Exports the given handles into entries; a failed export or a mem text that is not an array marks the test
  // failed and leaves entries empty.
  const auto export_entries = [&](const std::vector<MemHandle> &handles, nlohmann::json &entries) {
    std::string md;
    ASSERT_EQ(engine.ExportLocalMD(md, handles), SUCCESS);
    EngineMd parsed{};
    ASSERT_EQ(EngineMd::Deserialize(md, parsed), SUCCESS);
    entries = nlohmann::json::parse(parsed.mem, nullptr, false, false);
    ASSERT_TRUE(entries.is_array());
  };
  nlohmann::json entries;
  export_entries({}, entries);
  EXPECT_EQ(entries.size(), 2U);
  export_entries({first_handle}, entries);
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_EQ(entries[0]["addr"].get<uint64_t>(), reinterpret_cast<uintptr_t>(&first));
  EXPECT_EQ(entries[0]["size"], sizeof(int32_t));
  EXPECT_EQ(engine.ExportLocalMD(md, {reinterpret_cast<MemHandle>(0x1234)}), PARAM_INVALID);
  EXPECT_EQ(engine.ExportLocalMD(md, std::vector<MemHandle>(kMaxEngineMdMemCount + 1U, first_handle)), PARAM_INVALID);
  engine.Finalize();
}

// A link built without a baseline, as by Connect or by a transfer, has no record of the memories it synced: the
// first import rebuilds it, so memory the peer registered after the link was built becomes reachable. The same md
// imported again reuses the link; Disconnect followed by an import builds a new link.
TEST_F(HixlEngineTest, ImportRemoteMDRebuildsLinkBuiltWithoutBaseline) {
  // The exporter is the real peer: a link built after the Disconnect completes its handshake with it.
  std::string listen_ip;
  ASSERT_EQ(EngineMd::GetLocalHostIp(listen_ip), SUCCESS);
  constexpr uint32_t listen_port = 26319U;
  const std::string listen = (listen_ip.find(':') == std::string::npos ? listen_ip : "[" + listen_ip + "]") + ":" +
                             std::to_string(listen_port);
  HixlEngine exporter(AscendString("node-G"));
  CreateAndInitEngine(exporter, NamedListenOptions(listen));
  HixlEngine peer(AscendString("127.0.0.1"));
  CreateAndInitEngine(peer, options1);
  // The injected link claims to have dialed the exporter's address, which the md announces.
  CtrlMsgPlugin listener;  // declared first so it outlives the engine
  ASSERT_TRUE(StartLoopbackListener(listener));
  MockClientTransport *raw_transport = nullptr;
  auto transport = std::make_unique<MockClientTransport>();
  raw_transport = transport.get();
  const ClientPtr link = InjectClient(peer, "node-G", &listener, listen_port, listen_ip.c_str());
  ASSERT_NE(link, nullptr);
  link->client_transport_ = std::move(transport);
  std::string md;
  std::string remote_engine;
  ASSERT_EQ(exporter.ExportLocalMD(md), SUCCESS);
  EngineMd parsed;
  ASSERT_EQ(EngineMd::Deserialize(md, parsed), SUCCESS);

  EXPECT_EQ(peer.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_EQ(raw_transport->disconnect_calls, 1U);
  EXPECT_EQ(raw_transport->connect_calls, 1U);
  EXPECT_EQ(peer.client_manager_.GetClient("node-G"), link);
  ASSERT_TRUE(link->imported_mem_.has_value());
  EXPECT_EQ(*link->imported_mem_, parsed.mem);

  EXPECT_EQ(peer.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_EQ(raw_transport->connect_calls, 1U);
  EXPECT_EQ(raw_transport->disconnect_calls, 1U);

  EXPECT_EQ(peer.Disconnect(AscendString("node-G"), 1000), SUCCESS);
  EXPECT_EQ(peer.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_NE(peer.client_manager_.GetClient("node-G"), link);
  peer.Finalize();
  exporter.Finalize();
}

// A named engine exports its name, listen_info and registered memory; a peer importing that md
// registers the same data, dials the announced address and reuses the link on a repeated import.
TEST_F(HixlEngineTest, ExportedMdRoundTripsIntoPeer) {
  const std::string listen = LocalListen(26310);
  HixlEngine exporter(AscendString("node-A"));
  CreateAndInitEngine(exporter, NamedListenOptions(listen));
  HixlEngine peer(AscendString("127.0.0.1"));
  CreateAndInitEngine(peer, options1);

  int32_t num = 7;
  MemHandle handle = nullptr;
  Register(exporter, &num, handle);
  std::string md;
  ASSERT_EQ(exporter.ExportLocalMD(md), SUCCESS);
  std::string remote_engine;
  ASSERT_EQ(peer.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_EQ(remote_engine, "node-A");
  const ClientPtr link = peer.client_manager_.GetClient("node-A");
  ASSERT_NE(link, nullptr);
  EXPECT_EQ(GetListenAddr(peer, "node-A"), listen);
  EXPECT_EQ(peer.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_EQ(peer.client_manager_.GetClient("node-A"), link);

  // A peer-side memory change rebuilds the link in place: the same client object survives and
  // still dials the registered address.
  int32_t late_num = 8;
  MemHandle late_handle = nullptr;
  Register(exporter, &late_num, late_handle);
  ASSERT_EQ(exporter.ExportLocalMD(md), SUCCESS);
  ASSERT_EQ(peer.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_EQ(peer.client_manager_.GetClient("node-A"), link);
  EXPECT_FALSE(link->is_finalized_);
  EXPECT_EQ(GetListenAddr(peer, "node-A"), listen);

  // An md of a handle subset differs from the last import, so the link is rebuilt in place: the same client object
  // is reused, the recorded md text is the subset text, and it is not the text of the full md.
  ASSERT_TRUE(link->imported_mem_.has_value());
  const std::string full_mem = *link->imported_mem_;
  std::vector<MemHandle> handles{handle};
  ASSERT_EQ(exporter.ExportLocalMD(md, handles), SUCCESS);
  ASSERT_EQ(peer.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_EQ(peer.client_manager_.GetClient("node-A"), link);
  EngineMd subset{};
  ASSERT_EQ(EngineMd::Deserialize(md, subset), SUCCESS);
  ASSERT_NE(subset.mem, full_mem);
  ASSERT_TRUE(link->imported_mem_.has_value());
  EXPECT_EQ(*link->imported_mem_, subset.mem);
  // Importing the full md again rebuilds once more: its text differs from the recorded subset text.
  ASSERT_EQ(exporter.ExportLocalMD(md), SUCCESS);
  ASSERT_EQ(peer.ImportRemoteMD(md, remote_engine), SUCCESS);
  EXPECT_EQ(peer.client_manager_.GetClient("node-A"), link);
  ASSERT_TRUE(link->imported_mem_.has_value());
  ASSERT_NE(*link->imported_mem_, subset.mem);

  EXPECT_EQ(exporter.DeregisterMem(late_handle), SUCCESS);
  EXPECT_EQ(exporter.DeregisterMem(handle), SUCCESS);
  peer.Finalize();
  exporter.Finalize();
}

}  // namespace hixl
