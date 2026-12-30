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
 * @file test_hixl_cs_server_config.cc
 * @brief HixlCS 服务端配置校验、消息配额与内存导出用例
 */

#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <sys/socket.h>
#include <unistd.h>

#include "common/scope_guard.h"
#include "cs/hixl_cs_server_test_helpers.h"

namespace hixl {

using namespace hixl_cs_server_test;

// 覆盖 EndpointGetListenPort 返回 HCCL_SUCCESS 分支：验证端口号正确设置
TEST_F(HixlCSTest, TestEndpointGetListenPortSuccess) {
  HixlServerHandle server_handle = nullptr;
  int32_t client_fd = -1;
  SetupServerAndSendMatchReq(server_handle, client_fd);

  MatchEndpointResp match_resp{};
  GetMatchEndpointResp(client_fd, match_resp);
  EXPECT_EQ(match_resp.port, 8080U);
  (void)close(client_fd);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, TestConfiguredListenPortInServerConfig) {
  HixlServerConfig config{};
  config.global_resource_config = R"({"comm_resource_config.listen_port":65535})";
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
  EXPECT_EQ(ret, SUCCESS);
  ret = HixlCSServerListen(server_handle, kBackLog);
  EXPECT_EQ(ret, SUCCESS);

  int32_t client_fd = -1;
  ret = test::Connect("127.0.0.1", kPort, client_fd, 1);
  EXPECT_EQ(ret, SUCCESS);
  SendMatchEndpointReq(client_fd);
  MatchEndpointResp match_resp{};
  GetMatchEndpointResp(client_fd, match_resp);
  EXPECT_EQ(match_resp.port, kConfiguredListenPort);

  (void)close(client_fd);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, TestCreateServerRejectsInvalidListenPortConfig) {
  for (const char *config_str :
       {R"({"comm_resource_config.listen_port":0})", R"({"comm_resource_config.listen_port":65536})",
        R"({"comm_resource_config.listen_port":-1})", "{invalid json"}) {
    HixlServerConfig config{};
    config.global_resource_config = config_str;
    HixlServerHandle server_handle = reinterpret_cast<HixlServerHandle>(this);
    HixlServerDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = kPort;
    desc.endpoint_list = &default_eps[0];
    desc.endpoint_list_num = default_eps.size();
    auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
    EXPECT_NE(ret, SUCCESS) << "config_str=" << config_str;
    EXPECT_EQ(server_handle, nullptr) << "config_str=" << config_str;
  }
}

TEST_F(HixlCSTest, TestConfiguredMaxActiveChannelsInServerConfig) {
  HixlServerConfig config{};
  config.global_resource_config = R"({"comm_resource_config.max_active_channels":8192})";
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  HixlServerHandle server_handle = nullptr;
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
  ASSERT_EQ(ret, SUCCESS);
  ASSERT_NE(server_handle, nullptr);
  auto *server = static_cast<HixlCSServer *>(server_handle);
  ASSERT_TRUE(server->global_config_.MaxActiveChannels().has_value());
  EXPECT_EQ(server->global_config_.MaxActiveChannels().value(), 8192U);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, TestCreateServerRejectsInvalidMaxActiveChannelsConfig) {
  for (const char *config_str :
       {R"({"comm_resource_config.max_active_channels":0})", R"({"comm_resource_config.max_active_channels":-1})",
        R"({"comm_resource_config.max_active_channels":8193})",
        R"({"comm_resource_config.max_active_channels":"invalid"})"}) {
    HixlServerConfig config{};
    config.global_resource_config = config_str;
    HixlServerHandle server_handle = reinterpret_cast<HixlServerHandle>(this);
    HixlServerDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = kPort;
    desc.endpoint_list = &default_eps[0];
    desc.endpoint_list_num = default_eps.size();
    auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
    EXPECT_NE(ret, SUCCESS) << "config_str=" << config_str;
    EXPECT_EQ(server_handle, nullptr) << "config_str=" << config_str;
  }
}

TEST_F(HixlCSTest, TestCreateServerRejectsClientTransferConfig) {
  for (const char *config_str :
       {R"({"transfer_config.max_transfer_count_per_batch":1022})",
        R"({"comm_resource_config.listen_port":65535,"transfer_config.max_transfer_count_per_batch":"1022"})"}) {
    HixlServerConfig config{};
    config.global_resource_config = config_str;
    HixlServerHandle server_handle = reinterpret_cast<HixlServerHandle>(this);
    HixlServerDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = kPort;
    desc.endpoint_list = &default_eps[0];
    desc.endpoint_list_num = default_eps.size();
    EXPECT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), HIXL_PARAM_INVALID) << "config_str=" << config_str;
    EXPECT_EQ(server_handle, nullptr) << "config_str=" << config_str;
  }
}

TEST_F(HixlCSTest, TestCreateServerRejectsInvalidUbMemoryConfig) {
  for (const char *config_str : {R"({"fabric_memory.max_capacity":0})", R"({"fabric_memory.max_capacity":1025})",
                                 R"({"fabric_memory.start_address":-1})", R"({"fabric_memory.start_address":1025})",
                                 R"({"fabric_memory.task_stream_num":0})", R"({"fabric_memory.task_stream_num":9})",
                                 R"({"fabric_memory.enable_aicpu_unfold":"true"})"}) {
    HixlServerConfig config{};
    config.global_resource_config = config_str;
    HixlServerHandle server_handle = reinterpret_cast<HixlServerHandle>(this);
    HixlServerDesc desc{};
    desc.server_ip = "127.0.0.1";
    desc.server_port = kPort;
    desc.endpoint_list = &default_eps[0];
    desc.endpoint_list_num = default_eps.size();
    EXPECT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), HIXL_PARAM_INVALID) << "config_str=" << config_str;
    EXPECT_EQ(server_handle, nullptr) << "config_str=" << config_str;
  }
}

// 覆盖 EndpointGetListenPort 返回 HCCL_E_NOT_SUPPORT 分支：记录警告日志，端口号保持为0
TEST_F(HixlCSTest, TestEndpointGetListenPortNotSupported) {
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  log_capture->SetLevel(DLOG_WARN);
  log_capture->AddCapturePattern("EndpointGetListenPort is not supported");
  llm::SlogStub::SetInstance(log_capture);
  SetListenPortResult(static_cast<int32_t>(HCCL_E_NOT_SUPPORT));

  HixlServerHandle server_handle = nullptr;
  int32_t client_fd = -1;
  SetupServerAndSendMatchReq(server_handle, client_fd);

  MatchEndpointResp match_resp{};
  GetMatchEndpointResp(client_fd, match_resp);
  EXPECT_EQ(match_resp.port, 0U);
  (void)close(client_fd);

  EXPECT_TRUE(log_capture->WaitForAllPatternsCaptured(kCaptureLogTimeoutMs));
  EXPECT_TRUE(log_capture->IsPatternCaptured("EndpointGetListenPort is not supported"));
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
  llm::SlogStub::SetInstance(nullptr);
}

// 覆盖 EndpointGetListenPort 返回其他错误分支（HIXL_CHK_HCCL_RET 返回错误，触发 DISMISSABLE_GUARD 发送 FAILED 响应）
TEST_F(HixlCSTest, TestEndpointGetListenPortError) {
  SetListenPortResult(static_cast<int32_t>(HCCL_E_INTERNAL));

  HixlServerHandle server_handle = nullptr;
  int32_t client_fd = -1;
  SetupServerAndSendMatchReq(server_handle, client_fd);

  MatchEndpointResp match_resp{};
  RecvMatchEndpointResp(client_fd, match_resp);
  EXPECT_EQ(match_resp.result, FAILED);
  (void)close(client_fd);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, TestCreateServerRejectsNullConfig) {
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  auto ret = HixlCSServerCreate(&desc, nullptr, &server_handle);
  EXPECT_EQ(ret, HIXL_PARAM_INVALID);
  EXPECT_EQ(server_handle, nullptr);
}

TEST_F(HixlCSTest, TestCreateServerRejectsNullServerIp) {
  HixlServerHandle server_handle = nullptr;
  HixlServerConfig config{};
  HixlServerDesc desc{};
  desc.server_ip = nullptr;
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
  EXPECT_EQ(ret, HIXL_PARAM_INVALID);
}

TEST_F(HixlCSTest, TestServerRegMemRejectsNullMemHandle) {
  HixlServerHandle server_handle = nullptr;
  HixlServerConfig config{};
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
  EXPECT_EQ(ret, SUCCESS);
  CommMem mem{};
  mem.size = sizeof(int32_t);
  mem.addr = &kDeviceMems[0];
  ret = HixlCSServerRegMem(server_handle, nullptr, &mem, nullptr);
  EXPECT_EQ(ret, HIXL_PARAM_INVALID);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, TestCreateServerPropagatesMsgHandlerRuntimeFailure) {
  auto acl_stub = endpoint_test::CreateAclRuntimeStub("Ascend910_9391", 0, 3, 0, 8);
  acl_stub->device_count_failed_ = true;
  llm::AclRuntimeStub::SetInstance(acl_stub);

  EndpointDesc ep{};
  ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  ep.protocol = COMM_PROTOCOL_UBC_CTP;
  ep.commAddr.type = COMM_ADDR_TYPE_ID;
  ep.commAddr.id = kEpAddrId0;

  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = kPort;
  desc.endpoint_list = &ep;
  desc.endpoint_list_num = 1U;
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);

  EXPECT_NE(ret, HIXL_SUCCESS);
  EXPECT_EQ(server_handle, nullptr);
  EXPECT_EQ(acl_stub->get_device_count_calls_, 1);
  EXPECT_EQ(acl_stub->get_current_context_calls_, 0);
  llm::AclRuntimeStub::Reset();
}

TEST_F(HixlCSTest, TestStructSize) {
  EXPECT_EQ(sizeof(HixlClientDesc), 128) << "HixlClientDesc size should be 128 bytes";
  EXPECT_EQ(sizeof(HixlServerDesc), 128) << "HixlServerDesc size should be 128 bytes";
  EXPECT_EQ(sizeof(HixlClientConfig), 128) << "HixlClientConfig size should be 128 bytes";
  EXPECT_EQ(sizeof(HixlServerConfig), 128) << "HixlServerConfig size should be 128 bytes";
}

TEST_F(HixlCSTest, CtrlMsgPluginSendEpipe) {
  int fds[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  close(fds[1]);

  CtrlMsgHeader header{};
  header.magic = kMagicNumber;
  header.body_size = sizeof(CtrlMsgType);
  int32_t err_no = 0;
  Status ret = test::Connection(fds[0])->Send(&header, sizeof(header), CtrlMsgPlugin::kDefaultCtrlTimeoutMs, err_no);
  EXPECT_EQ(ret, FAILED);
  EXPECT_EQ(err_no, EPIPE);

  close(fds[0]);
}

TEST_F(HixlCSTest, TestCreateServerRejectsPortOutOfRange) {
  HixlServerHandle server_handle = nullptr;
  HixlServerConfig config{};
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = 65536U;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  auto ret = HixlCSServerCreate(&desc, &config, &server_handle);
  EXPECT_EQ(ret, HIXL_PARAM_INVALID);
  EXPECT_EQ(server_handle, nullptr);
}

TEST_F(HixlCSTest, MsgHandlerConcurrentRegisterAndSubmit) {
  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = 0U;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  auto *server = static_cast<HixlCSServer *>(server_handle);
  std::atomic<int32_t> hits{0};
  auto proc = [&hits](const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len) -> Status {
    (void)connection;
    (void)msg;
    (void)msg_len;
    hits.fetch_add(1);
    return SUCCESS;
  };
  constexpr int32_t kExtraTypes = 8;
  std::thread registrar([server, &proc]() {
    for (int32_t i = 0; i < kExtraTypes; ++i) {
      (void)server->msg_handler_.RegisterMsgProcessor(static_cast<CtrlMsgType>(kCtrlMsgType + i), proc);
    }
  });
  std::thread submitter([server]() {
    for (int32_t i = 0; i < 32; ++i) {
      auto msg = std::make_shared<CtrlMsg>();
      msg->msg_type = static_cast<CtrlMsgType>(kCtrlMsgType + (i % kExtraTypes));
      server->msg_handler_.SubmitMsg(test::Connection(-1), msg);
    }
  });
  registrar.join();
  submitter.join();
  std::this_thread::sleep_for(std::chrono::milliseconds(kTimeSleepMs));
  EXPECT_EQ(server->msg_handler_.RegisterMsgProcessor(static_cast<CtrlMsgType>(kCtrlMsgType), proc), PARAM_INVALID);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, MsgHandlerThreadPoolMaxSizeCappedAt256) {
  HixlServerConfig config{};
  HixlServerHandle server_handle = nullptr;
  HixlServerDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = 0U;
  desc.endpoint_list = &default_eps[0];
  desc.endpoint_list_num = default_eps.size();
  ASSERT_EQ(HixlCSServerCreate(&desc, &config, &server_handle), SUCCESS);
  auto *server = static_cast<HixlCSServer *>(server_handle);
  ASSERT_NE(server->msg_handler_.thread_pool_, nullptr);
  EXPECT_EQ(server->msg_handler_.thread_pool_->min_thrd_num_, 4U);
  EXPECT_EQ(server->msg_handler_.thread_pool_->max_thrd_num_, 256U);
  EXPECT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

// Without a registration the export is an empty array and an unknown handle is rejected. A registered memory is
// exported with its address, length, type, tag and one descriptor per endpoint it is on; entries are sorted by
// address, and a handle listed twice gives one entry.
TEST_F(HixlCSTest, ExportRemoteMemDescribesRegisteredMemory) {
  HixlServerHandle server_handle = nullptr;
  ASSERT_NO_FATAL_FAILURE(CreateExportServer(server_handle));
  std::string mem_json;
  ASSERT_EQ(HixlCSServerExportMem(server_handle, {}, mem_json), SUCCESS);
  EXPECT_EQ(mem_json, "[]");
  const MemHandle unknown = reinterpret_cast<MemHandle>(0x1234);
  mem_json = "untouched";
  EXPECT_EQ(HixlCSServerExportMem(server_handle, {unknown}, mem_json), PARAM_INVALID);
  EXPECT_EQ(mem_json, "untouched");

  CommMem mem{};
  mem.type = COMM_MEM_TYPE_HOST;
  mem.size = sizeof(int32_t);
  mem.addr = &kHostMems[0];
  MemHandle mem_handle = nullptr;
  ASSERT_EQ(HixlCSServerRegMem(server_handle, "weight", &mem, &mem_handle), SUCCESS);
  // kHostMems grows with the index, so the second memory has the larger address.
  mem.addr = &kHostMems[1];
  MemHandle later_handle = nullptr;
  ASSERT_EQ(HixlCSServerRegMem(server_handle, "kv", &mem, &later_handle), SUCCESS);

  ASSERT_EQ(HixlCSServerExportMem(server_handle, {later_handle, mem_handle, mem_handle}, mem_json), SUCCESS);
  const nlohmann::json mems = nlohmann::json::parse(mem_json);
  ASSERT_EQ(mems.size(), 2U);
  const nlohmann::json &entry = mems[0];
  EXPECT_EQ(entry["addr"].get<uint64_t>(), reinterpret_cast<uintptr_t>(&kHostMems[0]));
  EXPECT_EQ(entry["size"], sizeof(int32_t));
  EXPECT_EQ(entry["type"], "HOST");
  EXPECT_EQ(entry["tag"], "weight");
  // Host memory is registered on the two host endpoints of the fixture.
  ASSERT_EQ(entry["endpoints"].size(), 2U);
  for (const auto &ep : entry["endpoints"]) {
    EXPECT_TRUE(ep["ep"].is_number_unsigned());
    EXPECT_FALSE(ep["desc"].get<std::string>().empty());
  }
  EXPECT_EQ(mems[1]["addr"].get<uint64_t>(), reinterpret_cast<uintptr_t>(&kHostMems[1]));

  // The same handles in another order give the same text, and the whole table holds both memories.
  std::string by_handle;
  ASSERT_EQ(HixlCSServerExportMem(server_handle, {mem_handle, later_handle}, by_handle), SUCCESS);
  EXPECT_EQ(by_handle, mem_json);
  std::string all;
  ASSERT_EQ(HixlCSServerExportMem(server_handle, {}, all), SUCCESS);
  EXPECT_EQ(all, mem_json);
  ASSERT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

// A device memory is exported as DEVICE on the device endpoint only, and without a tag when registered without
// one. A memory registered under two handles is exported once, keeping the entry of the handle given first.
TEST_F(HixlCSTest, ExportRemoteMemDescribesDeviceMemoryAndDuplicateHandles) {
  HixlServerHandle server_handle = nullptr;
  ASSERT_NO_FATAL_FAILURE(CreateExportServer(server_handle));
  CommMem mem{};
  mem.size = sizeof(int32_t);
  mem.type = COMM_MEM_TYPE_DEVICE;
  mem.addr = &kDeviceMems[0];
  MemHandle device_handle = nullptr;
  ASSERT_EQ(HixlCSServerRegMem(server_handle, nullptr, &mem, &device_handle), SUCCESS);

  std::string mem_json;
  ASSERT_EQ(HixlCSServerExportMem(server_handle, {device_handle}, mem_json), SUCCESS);
  const nlohmann::json mems = nlohmann::json::parse(mem_json);
  ASSERT_EQ(mems.size(), 1U);
  const nlohmann::json &entry = mems[0];
  EXPECT_EQ(entry["type"], "DEVICE");
  EXPECT_EQ(entry["addr"].get<uint64_t>(), reinterpret_cast<uintptr_t>(&kDeviceMems[0]));
  EXPECT_FALSE(entry.contains("tag"));
  // Device memory is registered on the one device endpoint of the fixture.
  ASSERT_EQ(entry["endpoints"].size(), 1U);

  mem.type = COMM_MEM_TYPE_HOST;
  mem.addr = &kHostMems[0];
  MemHandle first_handle = nullptr;
  MemHandle second_handle = nullptr;
  ASSERT_EQ(HixlCSServerRegMem(server_handle, nullptr, &mem, &first_handle), SUCCESS);
  ASSERT_EQ(HixlCSServerRegMem(server_handle, "second", &mem, &second_handle), SUCCESS);
  // The sort is stable, so the entry kept does not depend on the sort implementation. A failed export or an
  // export with other than one entry marks the test failed and leaves the tag empty.
  const auto export_tag = [&](const std::vector<MemHandle> &handles, std::string &tag) {
    std::string text;
    ASSERT_EQ(HixlCSServerExportMem(server_handle, handles, text), SUCCESS);
    const nlohmann::json exported = nlohmann::json::parse(text, nullptr, false, false);
    ASSERT_TRUE(exported.is_array());
    ASSERT_EQ(exported.size(), 1U);
    tag = exported[0].contains("tag") ? exported[0]["tag"].get<std::string>() : "";
  };
  std::string tag;
  export_tag({first_handle, second_handle}, tag);
  EXPECT_EQ(tag, "");
  export_tag({second_handle, first_handle}, tag);
  EXPECT_EQ(tag, "second");
  ASSERT_EQ(HixlCSServerDestroy(server_handle), SUCCESS);
}

TEST_F(HixlCSTest, MsgHandlerEnforcesPerConnectionAndGlobalByteQuotasWhileAllowingInternalCleanup) {
  MsgHandler handler;
  handler.running_.store(true, std::memory_order_release);
  auto other_conn = test::Connection(-1);
  auto large_conn = test::Connection(-1);

  auto ext_msg = MakeShared<CtrlMsg>();
  ext_msg->msg_type = CtrlMsgType::kHeartBeat;
  for (size_t i = 0U; i < 128U; ++i) {
    EXPECT_EQ(handler.TrySubmitMsg(stub_connection_, ext_msg), SUCCESS);
  }
  // 129th in-flight message on the same connection is rejected, while another healthy connection is unaffected.
  EXPECT_EQ(handler.TrySubmitMsg(stub_connection_, ext_msg), RESOURCE_EXHAUSTED);
  EXPECT_EQ(handler.TrySubmitMsg(other_conn, ext_msg), SUCCESS);

  // Per-connection 64MB byte cap prevents one large-frame connection from exhausting the 512MB global budget.
  {
    std::lock_guard<std::mutex> lock(handler.req_mutex_);
    handler.conn_inflight_[large_conn.get()] = {1U, 64U * 1024U * 1024U};
  }
  EXPECT_EQ(handler.TrySubmitMsg(large_conn, ext_msg), RESOURCE_EXHAUSTED);
  EXPECT_EQ(handler.TrySubmitMsg(other_conn, ext_msg), SUCCESS);

  // Global 512MB byte ceiling rejects new external messages once saturated.
  {
    std::lock_guard<std::mutex> lock(handler.req_mutex_);
    handler.inflight_bytes_ = 512U * 1024U * 1024U;
  }
  EXPECT_EQ(handler.TrySubmitMsg(other_conn, ext_msg), RESOURCE_EXHAUSTED);

  // Internal disconnect cleanup remains unbounded even when per-conn and global byte caps are hit.
  auto destroy_msg = MakeShared<CtrlMsg>();
  destroy_msg->msg_type = CtrlMsgType::kDestroyChannelReq;
  handler.SubmitMsg(stub_connection_, destroy_msg);
  {
    std::lock_guard<std::mutex> lock(handler.req_mutex_);
    EXPECT_EQ(handler.req_queue_.size(), 131U);
    EXPECT_FALSE(handler.req_queue_.back().counted);
  }
  handler.running_.store(false, std::memory_order_release);
}

TEST_F(HixlCSTest, ProClientMsgDropsExcessFramesWithoutDisconnectingAndPropagatesNonQuotaFailure) {
  HixlCSServer server("127.0.0.1", 0U, GlobalConfig{});
  server.msg_handler_.running_.store(true, std::memory_order_release);
  int fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  auto connection = CtrlMsgPluginTestAccess::Own(fds[0]);
  const int peer_fd = fds[1];
  HIXL_MAKE_GUARD(close_peer, ([peer_fd]() { close(peer_fd); }));
  auto receiver = std::make_shared<MsgReceiver>(connection);

  auto send_heartbeat = [peer_fd]() {
    CtrlMsgHeader header{};
    header.magic = kMagicNumber;
    header.body_size = static_cast<uint64_t>(sizeof(CtrlMsgType));
    const CtrlMsgType type = CtrlMsgType::kHeartBeat;
    ASSERT_EQ(send(peer_fd, &header, sizeof(header), 0), static_cast<ssize_t>(sizeof(header)));
    ASSERT_EQ(send(peer_fd, &type, sizeof(type), 0), static_cast<ssize_t>(sizeof(type)));
  };

  // Saturate per-connection in-flight quota (128), then feed a coalesced batch of excess frames.
  auto ext_msg = MakeShared<CtrlMsg>();
  ext_msg->msg_type = CtrlMsgType::kHeartBeat;
  for (size_t i = 0U; i < 128U; ++i) {
    ASSERT_EQ(server.msg_handler_.TrySubmitMsg(connection, ext_msg), SUCCESS);
  }
  send_heartbeat();
  send_heartbeat();
  send_heartbeat();
  EXPECT_EQ(server.ProClientMsg(connection, receiver), SUCCESS);
  EXPECT_TRUE(connection->IsUsable());
  EXPECT_GE(connection->Fd(), 0);
  {
    std::lock_guard<std::mutex> lock(server.msg_handler_.req_mutex_);
    EXPECT_EQ(server.msg_handler_.req_queue_.size(), 128U);
  }

  // Non-RESOURCE_EXHAUSTED submit failure (handler stopped) must still propagate error.
  server.msg_handler_.running_.store(false, std::memory_order_release);
  send_heartbeat();
  EXPECT_EQ(server.ProClientMsg(connection, receiver), FAILED);
}

}  // namespace hixl
