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
 * @file hixl_engine_mock_client.h
 * @brief HIXL 引擎测试使用的模拟客户端传输层与链路注入辅助函数
 */

#ifndef CANN_HIXL_TESTS_ENGINE_HIXL_ENGINE_MOCK_CLIENT_H_
#define CANN_HIXL_TESTS_ENGINE_HIXL_ENGINE_MOCK_CLIENT_H_

#include <gtest/gtest.h>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <utility>
#include <shared_mutex>
#define private public
#include "engine/hixl_engine.h"
#undef private

namespace hixl {
namespace hixl_engine_test {

class MockClientTransport : public IClientTransport {
 public:
  Status Connect(uint32_t) override {
    ++connect_calls;
    if (connect_hook != nullptr) {
      connect_hook();
    }
    return connect_ret;
  }
  Status Disconnect() override {
    ++disconnect_calls;
    return disconnect_ret;
  }
  Status RegisterMem(const MemHandleInfo &mem_info) override {
    registered_mems.push_back(mem_info);
    return register_ret;
  }
  Status DeregisterMem(MemHandle mem_handle) override {
    deregistered_handles.push_back(mem_handle);
    return deregister_ret;
  }
  Status ImportRemoteMem(const std::string &mem_json, uint32_t timeout_ms) override {
    (void)timeout_ms;
    ++import_remote_mem_calls;
    last_imported_mem_json = mem_json;
    if (import_remote_mem_hook != nullptr) {
      import_remote_mem_hook();
    }
    return import_remote_mem_ret;
  }
  Status TransferAsync(const std::vector<TransferOpDesc> &, TransferOp, TransferReq &) override {
    ++transfer_async_calls;
    return transfer_async_ret;
  }
  Status transfer_async_ret = SUCCESS;
  uint32_t transfer_async_calls = 0U;
  Status TransferSync(const std::vector<TransferOpDesc> &, TransferOp, uint32_t) override {
    ++transfer_sync_calls;
    return transfer_async_ret;
  }
  uint32_t transfer_sync_calls = 0U;
  Status GetTransferStatus(const TransferReq &req, TransferStatus &status) override {
    auto it = status_by_req.find(req);
    if (it == status_by_req.end()) {
      status = default_status;
      return default_ret;
    }
    status = it->second;
    return SUCCESS;
  }
  Status Finalize() override {
    ++finalize_calls;
    if (finalize_hook != nullptr) {
      finalize_hook();
    }
    return finalize_ret;
  }
  Status RecoverRoutes() override {
    ++recover_calls;
    return recover_ret;
  }
  void Dump(const char *, DumpLogLevel = DumpLogLevel::EVENT) const override {}

  std::map<TransferReq, TransferStatus> status_by_req;
  TransferStatus default_status = TransferStatus::WAITING;
  Status default_ret = SUCCESS;
  Status deregister_ret = SUCCESS;
  Status import_remote_mem_ret = SUCCESS;
  uint32_t import_remote_mem_calls = 0U;
  std::string last_imported_mem_json;
  std::function<void()> import_remote_mem_hook;
  std::function<void()> connect_hook;
  std::function<void()> finalize_hook;
  Status finalize_ret = SUCCESS;
  Status recover_ret = SUCCESS;
  uint32_t finalize_calls = 0U;
  uint32_t recover_calls = 0U;
  Status register_ret = SUCCESS;
  Status connect_ret = SUCCESS;
  uint32_t connect_calls = 0U;
  Status disconnect_ret = SUCCESS;
  uint32_t disconnect_calls = 0U;
  std::vector<MemHandle> deregistered_handles;
  std::vector<MemHandleInfo> registered_mems;
};

inline ClientPtr CreateMockClient(std::unique_ptr<MockClientTransport> transport,
                                  const std::string &remote_engine = "127.0.0.1:26300") {
  ClientConfig config{};
  config.remote_engine = remote_engine;
  auto client = std::make_shared<HixlClient>("127.0.0.1", 26300, config);
  client->client_transport_ = std::move(transport);
  client->is_connected_ = true;
  return client;
}

inline ClientPtr CreateMockClient() {
  return CreateMockClient(std::make_unique<MockClientTransport>());
}

inline void RegisterMockTransferReq(HixlEngine &engine, const ClientPtr &client, TransferReq req,
                                    const void *user_data) {
  auto [it, inserted] = client->request_manager_.requests_.try_emplace(req);
  (void)inserted;
  it->second.backend_req = req;
  it->second.ready.store(true, std::memory_order_release);
  engine.client_manager_.RegisterTransferReq(req, client, user_data);
}

// Bind `listener` to an OS-assigned loopback port. Nothing accepts on it: the kernel completes
// handshakes into its backlog, which is all the injected clients need.
inline bool StartLoopbackListener(CtrlMsgPlugin &listener) {
  return listener.Initialize() == SUCCESS && listener.Listen("127.0.0.1", 0U, 1) == SUCCESS;
}

// Reserve a loopback port then release it, so connect() gets an instant ECONNREFUSED. Needs the TLS
// manager, so call it only after an engine has been initialized. Returns 0, failing the test, when no
// port can be reserved.
inline uint16_t RequireFreeLoopbackPort() {
  CtrlMsgPlugin probe;
  const uint16_t port = StartLoopbackListener(probe) ? static_cast<uint16_t>(probe.GetListenPort()) : 0U;
  EXPECT_GT(port, 0U);
  return port;
}

// Inject a client into the link table. Given a listener it owns a real loopback control connection
// and reads as an idle, alive link; otherwise it was never connected and reads as a dead link.
// `dial_ip`/`dial_port` are the address the link claims to have dialed; `imported` becomes the
// link's import baseline (a link injected without it reads as built before its first import).
inline ClientPtr InjectClient(HixlEngine &engine, const std::string &remote_engine,
                              const CtrlMsgPlugin *listener = nullptr, uint32_t dial_port = 0U,
                              const char *dial_ip = "127.0.0.1", const EngineMd *imported = nullptr) {
  ClientConfig cfg{};
  cfg.local_engine = "127.0.0.1";
  cfg.remote_engine = remote_engine;
  const auto client = std::make_shared<HixlClient>(dial_ip, dial_port, cfg);
  if (imported != nullptr) {
    client->imported_mem_ = imported->mem;
  }
  // A real link always has endpoint pairs, and roce needs local memory registered per link.
  EndpointPair pair{};
  pair.local.protocol = kProtocolRoce;
  pair.local.placement = kPlacementHost;
  client->link_pairs_.push_back(pair);
  if (listener != nullptr) {
    auto connection = std::make_shared<CtrlMsgPlugin>();
    const uint32_t port = listener->GetListenPort();
    if (connection->Initialize() != SUCCESS || connection->Connect("127.0.0.1", port, 1000) != SUCCESS) {
      return nullptr;
    }
    client->connection_ = connection;
    client->is_connected_ = true;
  }
  // A link in the pool always comes from Import or by-name Connect, both of which registered the
  // dial address first; keep the injected link consistent with that invariant.
  {
    std::unique_lock<std::shared_mutex> lock(engine.mutex_);
    const std::string host(dial_ip);
    const bool is_ipv6 = host.find(':') != std::string::npos && (host.empty() || host.front() != '[');
    const std::string formatted_host = is_ipv6 ? ("[" + host + "]") : host;
    engine.remote_listen_addrs_[remote_engine] = formatted_host + ":" + std::to_string(dial_port);
  }
  engine.client_manager_.clients_[remote_engine] = client;
  return client;
}

// Injects a live link synced with `baseline` and gives it a mock transport. `transport` keeps pointing
// at the mock after the unique_ptr is moved into the link.
inline ClientPtr InjectLiveLink(HixlEngine &engine, const std::string &remote_engine, const CtrlMsgPlugin &listener,
                                uint16_t port, const EngineMd &baseline, std::unique_ptr<MockClientTransport> transport,
                                MockClientTransport *&raw_transport) {
  const ClientPtr client = InjectClient(engine, remote_engine, &listener, port, "127.0.0.1", &baseline);
  if (client == nullptr) {
    return nullptr;
  }
  raw_transport = transport.get();
  client->client_transport_ = std::move(transport);
  return client;
}

}  // namespace hixl_engine_test

}  // namespace hixl

#endif  // CANN_HIXL_TESTS_ENGINE_HIXL_ENGINE_MOCK_CLIENT_H_
