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
 * @file hixl_engine_transfer_unittest.cc
 * @brief HixlEngine 自动连接、传输、通知与状态查询用例
 */

#include <cstdint>
#include <algorithm>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <cstddef>
#include <chrono>
#include <cstdarg>
#include <gtest/gtest.h>

#define private public
#undef private
#include "engine/hixl_test_helpers.h"

#include "engine/hixl_engine/hixl_engine_test_helpers.h"

namespace hixl {

using namespace hixl_engine_test;

TEST_F(HixlEngineTest, ChannelPoolEvictsIdleChannelAndRebuildsItOnTransfer) {
  std::map<AscendString, AscendString> client_options = options1;
  client_options[hixl::OPTION_AUTO_CONNECT] = "1";
  client_options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"channel_pool.max_channel":1})";
  HixlEngine client_engine("127.0.0.1:26200");
  CreateAndInitEngine(client_engine, client_options);
  HixlEngine server1("127.0.0.1:26300");
  CreateAndInitEngine(server1, options2);
  HixlEngine server2("127.0.0.1:26304");
  CreateAndInitEngine(server2, options2);

  int32_t local_num = 1;
  MemHandle local_handle = nullptr;
  Register(client_engine, &local_num, local_handle);
  int32_t remote_num = 2;
  MemHandle remote_handle = nullptr;
  Register(server1, &remote_num, remote_handle);

  const AscendString server1_engine("127.0.0.1:26300");
  EXPECT_EQ(client_engine.Connect(server1_engine, kTimeOut), SUCCESS);
  EXPECT_EQ(client_engine.Connect(AscendString("127.0.0.1:26304"), kTimeOut), SUCCESS);

  // max_channel=1，建立第二条链路前会淘汰第一条空闲链路
  ASSERT_EQ(client_engine.client_manager_.GetClient(server1_engine.GetString()), nullptr);
  EXPECT_NE(client_engine.client_manager_.GetClient("127.0.0.1:26304"), nullptr);

  // 被淘汰的链路在下次传输时重新建立
  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&local_num), reinterpret_cast<uintptr_t>(&remote_num),
                      sizeof(int32_t)};
  EXPECT_EQ(client_engine.TransferSync(server1_engine, READ, {desc}, kTimeOut), SUCCESS);
  EXPECT_EQ(local_num, 2);
  EXPECT_NE(client_engine.client_manager_.GetClient(server1_engine.GetString()), nullptr);

  client_engine.Disconnect();
  client_engine.Finalize();
  server1.Finalize();
  server2.Finalize();
}

TEST_F(HixlEngineTest, TestTransferAsync) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  HixlEngine engine1("127.0.0.1");
  CreateAndInitEngine(engine1, options1);
  HixlEngine engine2("127.0.0.1:26300");
  CreateAndInitEngine(engine2, options2);

  int32_t src = 1;
  MemHandle handle1 = nullptr;
  Register(engine1, &src, handle1);

  int32_t dst = 2;
  MemHandle handle2 = nullptr;
  Register(engine2, &dst, handle2);

  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);
  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  TransferReq req = nullptr;
  TransferStatus status;

  ASSERT_EQ(engine1.TransferAsync("127.0.0.1:26300", READ, {desc}, {}, req), SUCCESS);
  EXPECT_EQ(WaitForTransferStatus(engine1, req), TransferStatus::COMPLETED);
  EXPECT_EQ(src, 2);
  EXPECT_EQ(engine1.GetTransferStatus(req, status), PARAM_INVALID);
  EXPECT_EQ(status, TransferStatus::FAILED);

  src = 1;
  ASSERT_EQ(engine1.TransferAsync("127.0.0.1:26300", WRITE, {desc}, {}, req), SUCCESS);
  EXPECT_EQ(WaitForTransferStatus(engine1, req), TransferStatus::COMPLETED);
  EXPECT_EQ(dst, 1);
  EXPECT_EQ(engine1.GetTransferStatus(req, status), PARAM_INVALID);
  EXPECT_EQ(status, TransferStatus::FAILED);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, TestAlreadyConnectedFailed) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  HixlEngine engine1("127.0.0.1");
  CreateAndInitEngine(engine1, options1);
  HixlEngine engine2("127.0.0.1:26300");
  CreateAndInitEngine(engine2, options2);
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), ALREADY_CONNECTED);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, TestGetTransferStatusWithInterrupt) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  HixlEngine engine1("127.0.0.1");
  CreateAndInitEngine(engine1, options1);
  HixlEngine engine2("127.0.0.1:26300");
  CreateAndInitEngine(engine2, options2);

  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  Register(engine1, &src, handle1);
  Register(engine2, &dst, handle2);

  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);

  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  TransferReq req = nullptr;
  EXPECT_EQ(engine1.TransferAsync("127.0.0.1:26300", WRITE, {desc}, {}, req), SUCCESS);
  engine1.Disconnect("127.0.0.1:26300", kTimeOut);
  TransferStatus status = TransferStatus::WAITING;
  EXPECT_EQ(engine1.GetTransferStatus(req, status), PARAM_INVALID);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, TestSendAndGetNotifies) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  HixlEngine engine1("127.0.0.1");
  CreateAndInitEngine(engine1, options1);
  HixlEngine engine2("127.0.0.1:26300");
  CreateAndInitEngine(engine2, options2);

  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);
  auto client = engine1.client_manager_.GetClient("127.0.0.1:26300");
  ASSERT_NE(client, nullptr);
  EXPECT_NE(client->connection_, nullptr);
  NotifyDesc notify;
  std::string notify_name = "test_notify";
  notify.name = AscendString(notify_name.c_str());
  std::string notify_msg = "message";
  notify.notify_msg = AscendString(notify_msg.c_str());
  EXPECT_EQ(engine1.SendNotify("127.0.0.1:26300", notify, kTimeOut), SUCCESS);
  EXPECT_NE(client->connection_, nullptr);
  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(engine2.GetNotifies(notifies), SUCCESS);
  ASSERT_EQ(notifies.size(), 1U);
  EXPECT_EQ(std::string(notifies[0].name.GetString()), notify_name);
  EXPECT_EQ(std::string(notifies[0].notify_msg.GetString()), notify_msg);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, TestSendNotifyWithoutConnection) {
  HixlEngine engine1("127.0.0.1");
  CreateAndInitEngine(engine1, options1);

  NotifyDesc notify;
  notify.name = AscendString("test_notify");
  notify.notify_msg = AscendString("message");
  EXPECT_EQ(engine1.SendNotify("127.0.0.1:26300", notify, kTimeOut), NOT_CONNECTED);

  engine1.Finalize();
}

TEST_F(HixlEngineTest, TestMultipleNotifyMessages) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);

  constexpr size_t kNotifyCount = 5U;
  for (size_t i = 0; i < kNotifyCount; ++i) {
    NotifyDesc notify;
    const std::string notify_name = "test_notify" + std::to_string(i);
    const std::string notify_msg = "message " + std::to_string(i);
    notify.name = AscendString(notify_name.c_str());
    notify.notify_msg = AscendString(notify_msg.c_str());
    EXPECT_EQ(engine1.SendNotify("127.0.0.1:26300", notify, kTimeOut), SUCCESS);
  }

  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(engine2.GetNotifies(notifies), SUCCESS);
  ASSERT_EQ(notifies.size(), kNotifyCount);
  for (size_t i = 0; i < kNotifyCount; ++i) {
    EXPECT_EQ(std::string(notifies[i].name.GetString()), "test_notify" + std::to_string(i));
    EXPECT_EQ(std::string(notifies[i].notify_msg.GetString()), "message " + std::to_string(i));
  }

  notifies.clear();
  EXPECT_EQ(engine2.GetNotifies(notifies), SUCCESS);
  EXPECT_TRUE(notifies.empty());
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestNotifyWithTooLongMessage) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);

  NotifyDesc notify;
  notify.name = AscendString("test_notify");
  std::string long_msg(1025U, 'a');
  notify.notify_msg = AscendString(long_msg.c_str());

  EXPECT_EQ(engine1.SendNotify("127.0.0.1:26300", notify, kTimeOut), PARAM_INVALID);
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestNotifyWithTooLongName) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);

  NotifyDesc notify;
  std::string long_name(1025U, 'n');
  notify.name = AscendString(long_name.c_str());
  notify.notify_msg = AscendString("message");

  EXPECT_EQ(engine1.SendNotify("127.0.0.1:26300", notify, kTimeOut), PARAM_INVALID);
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestNotifyWithMaxLengthFields) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  InitializeAndConnectEngines(engine1, options1, engine2, options2);

  NotifyDesc notify;
  std::string max_name(1024U, 'n');
  std::string max_msg(1024U, 'm');
  notify.name = AscendString(max_name.c_str());
  notify.notify_msg = AscendString(max_msg.c_str());

  EXPECT_EQ(engine1.SendNotify("127.0.0.1:26300", notify, kTimeOut), SUCCESS);
  std::vector<NotifyDesc> notifies;
  EXPECT_EQ(engine2.GetNotifies(notifies), SUCCESS);
  ASSERT_EQ(notifies.size(), 1U);
  EXPECT_EQ(std::string(notifies[0].name.GetString()), max_name);
  EXPECT_EQ(std::string(notifies[0].notify_msg.GetString()), max_msg);
  CleanupEngines(engine1, engine2);
}

TEST_F(HixlEngineTest, TestAutoConnectSync) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  InitAutoConnectEngines(engine1, engine2, src, dst, handle1, handle2);

  TransferOpDesc desc = TriggerAutoConnectReadTransfer(engine1, src, dst);
  src = 3;
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", WRITE, {desc}, kTimeOut), SUCCESS);
  EXPECT_EQ(dst, 3);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, TestInitializeUsesParsedAutoConnectOption) {
  std::map<AscendString, AscendString> auto_connect_options = options1;
  auto_connect_options[hixl::OPTION_AUTO_CONNECT] = "1";
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, auto_connect_options);
  EXPECT_TRUE(engine.auto_connect_);
  engine.Finalize();
}

TEST_F(HixlEngineTest, TestConcurrentConnectReturnsSingleSuccess) {
  SetSocStub("Ascend910B1", 0, 12, 99, 88);
  HixlEngine engine1("127.0.0.1");
  CreateAndInitEngine(engine1, options1);
  HixlEngine engine2("127.0.0.1:26300");
  CreateAndInitEngine(engine2, options2);
  Status first_ret = FAILED;
  Status second_ret = FAILED;
  std::thread first_thread([&engine1, &first_ret]() { first_ret = engine1.Connect("127.0.0.1:26300", kTimeOut); });
  std::thread second_thread([&engine1, &second_ret]() { second_ret = engine1.Connect("127.0.0.1:26300", kTimeOut); });
  first_thread.join();
  second_thread.join();

  int32_t success_count = 0;
  int32_t already_connected_count = 0;
  for (Status ret : {first_ret, second_ret}) {
    if (ret == SUCCESS) {
      ++success_count;
    } else if (ret == ALREADY_CONNECTED) {
      ++already_connected_count;
    }
  }
  EXPECT_EQ(success_count, 1);
  EXPECT_EQ(already_connected_count, 1);
  EXPECT_NE(engine1.client_manager_.GetClient("127.0.0.1:26300"), nullptr);

  engine1.Finalize();
  engine2.Finalize();
}

TEST_F(HixlEngineTest, TestParseAutoConnectConfigInvalid) {
  for (const char *invalid_auto_connect : {"2", "invalid"}) {
    std::map<AscendString, AscendString> invalid_options = options1;
    invalid_options[hixl::OPTION_AUTO_CONNECT] = AscendString(invalid_auto_connect);
    HixlOptions parsed;
    EXPECT_EQ(HixlOptions::Parse(invalid_options, parsed), PARAM_INVALID);
  }
}

TEST_F(HixlEngineTest, TestAutoConnectAutoDisconnect) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  InitAutoConnectEngines(engine1, engine2, src, dst, handle1, handle2);

  int32_t unregistered = 3;
  TransferOpDesc invalid_desc{reinterpret_cast<uintptr_t>(&unregistered), reinterpret_cast<uintptr_t>(&dst),
                              sizeof(int32_t)};
  EXPECT_NE(engine1.TransferSync("127.0.0.1:26300", READ, {invalid_desc}, kTimeOut), SUCCESS);
  // 如果断链成功，显式 Disconnect 应返回失败（因为 client 已经不存在了）
  EXPECT_NE(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);

  engine1.Finalize();
  engine2.Finalize();
}

namespace {

// 让两次写请求都到达投递点后再继续，用来确认多通道确实是并发投递的
template <typename Verbs, typename Transfer>
Status RunWithParallelPosts(Verbs &verbs, Transfer transfer) {
  std::mutex mutex;
  std::condition_variable cv;
  size_t arrived = 0U;
  bool both_posting = true;
  verbs->before_write_post = [&] {
    std::unique_lock lock(mutex);
    ++arrived;
    cv.notify_all();
    if (!cv.wait_for(lock, std::chrono::seconds(2), [&] { return arrived >= 2U; })) {
      both_posting = false;
    }
  };
  const auto result = transfer();
  verbs->before_write_post = nullptr;
  EXPECT_EQ(arrived, 2U);
  EXPECT_TRUE(both_posting);
  return result;
}
}  // namespace

TEST_F(HixlEngineTest, TestNativeHostRoceMultiChannelPostsConcurrently) {
  options1[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({
    "roce_config.hixl_backend":true,
    "comm_resource_config.multi_channel.num_workers":2,
    "comm_resource_config.multi_channel.split_batch_size":1})";
  options2[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"roce_config.hixl_backend":true})";
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  uint32_t local[]{5U, 7U};
  uint32_t remote[2]{};
  MemHandle local_handle = nullptr;
  MemHandle remote_handle = nullptr;
  CreateAndInitEngine(engine1, options1);
  CreateAndInitEngine(engine2, options2);
  ASSERT_EQ(engine1.RegisterMem({reinterpret_cast<uintptr_t>(local), sizeof(local)}, MEM_HOST, local_handle), SUCCESS);
  ASSERT_EQ(engine2.RegisterMem({reinterpret_cast<uintptr_t>(remote), sizeof(remote)}, MEM_HOST, remote_handle),
            SUCCESS);
  ASSERT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);
  ASSERT_EQ(native_verbs_->created.load(), 4U);
  const std::vector<TransferOpDesc> ops{
      {reinterpret_cast<uintptr_t>(local), reinterpret_cast<uintptr_t>(remote), sizeof(local[0])},
      {reinterpret_cast<uintptr_t>(local + 1), reinterpret_cast<uintptr_t>(remote + 1), sizeof(local[1])}};
  ASSERT_EQ(RunWithParallelPosts(native_verbs_,
                                 [&] { return engine1.TransferSync("127.0.0.1:26300", WRITE, ops, kTimeOut); }),
            SUCCESS);
  TransferReq req = nullptr;
  ASSERT_EQ(RunWithParallelPosts(native_verbs_,
                                 [&] { return engine1.TransferAsync("127.0.0.1:26300", WRITE, ops, {}, req); }),
            SUCCESS);
  TransferStatus status = TransferStatus::WAITING;
  for (size_t i = 0U; i < 10U && status == TransferStatus::WAITING; ++i) {
    ASSERT_EQ(engine1.GetTransferStatus(req, status), SUCCESS);
  }
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  EXPECT_EQ(remote[0], local[0]);
  EXPECT_EQ(remote[1], local[1]);
  const auto posts = native_verbs_->PostsSnapshot();
  EXPECT_EQ(std::count_if(posts.begin(), posts.end(), [](const auto &post) { return !post.read; }), 4);
  CleanupEngines(engine1, engine2);
}

// Counts the ERROR level records of the run log, to check that an expected result is not reported as an error.
class ErrorCountingSlogStub : public llm::SlogStub {
 public:
  void Log(int module_id, int level, const char *fmt, va_list args) override {
    if (level == DLOG_ERROR) {
      ++error_count_;
    }
  }
  uint32_t error_count_{0U};
};

// failover 开启：传输失败后 client 保留，交给路由层与恢复线程；关闭：维持失败即断链销毁。
TEST_F(HixlEngineTest, TransferFailureKeepsClientOnlyWhenFailoverEnabled) {
  HixlEngine engine("127.0.0.1");
  engine.is_initialized_ = true;
  engine.auto_connect_ = true;
  ASSERT_EQ(engine.client_manager_.Initialize(true), SUCCESS);
  auto client = CreateMockClient();
  engine.client_manager_.clients_["127.0.0.1:26300"] = client;

  engine.failover_enabled_ = true;
  EXPECT_EQ(engine.HandleTransferFailure("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine.client_manager_.GetClient("127.0.0.1:26300"), client);

  engine.failover_enabled_ = false;
  EXPECT_EQ(engine.HandleTransferFailure("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine.client_manager_.GetClient("127.0.0.1:26300"), nullptr);
  engine.Finalize();
}

// auto_connect=1，显式 Connect 后再 transfer — 验证用户主动建链后传输正常
TEST_F(HixlEngineTest, TestAutoConnectExplicitConnectBeforeTransfer) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  InitAutoConnectEngines(engine1, engine2, src, dst, handle1, handle2);

  // 用户显式 Connect
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);

  // 传输正常
  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {desc}, kTimeOut), SUCCESS);
  EXPECT_EQ(src, 2);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

// auto_connect=1 + Direct transport：先 transfer 再显式 Connect
// Direct transport 在内部 AutoConnect 时已全量建链，显式 Connect 返回 ALREADY_CONNECTED
TEST_F(HixlEngineTest, TestAutoConnectTransferThenExplicitConnect) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  InitAutoConnectEngines(engine1, engine2, src, dst, handle1, handle2);

  // 首次 transfer：内部 AutoConnect 建链
  TransferOpDesc desc = TriggerAutoConnectReadTransfer(engine1, src, dst);

  // 显式 Connect：client 已存在且已全量建链，返回 ALREADY_CONNECTED
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), ALREADY_CONNECTED);

  // 传输仍正常（链路已连接）
  src = 1;
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", WRITE, {desc}, kTimeOut), SUCCESS);
  EXPECT_EQ(dst, 1);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

// auto_connect=1 显式 Connect 后再次 Connect — 验证返回 ALREADY_CONNECTED
TEST_F(HixlEngineTest, TestAutoConnectDoubleConnectReturnsAlreadyConnected) {
  HixlEngine engine1("127.0.0.1");
  HixlEngine engine2("127.0.0.1:26300");
  int32_t src = 1;
  int32_t dst = 2;
  MemHandle handle1 = nullptr;
  MemHandle handle2 = nullptr;
  InitAutoConnectEngines(engine1, engine2, src, dst, handle1, handle2);

  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), SUCCESS);
  // 显式 Connect 强制 is_lazy=false → SupportsReconnect=false → ALREADY_CONNECTED
  EXPECT_EQ(engine1.Connect("127.0.0.1:26300", kTimeOut), ALREADY_CONNECTED);

  // 传输仍然正常
  TransferOpDesc desc{reinterpret_cast<uintptr_t>(&src), reinterpret_cast<uintptr_t>(&dst), sizeof(int32_t)};
  EXPECT_EQ(engine1.TransferSync("127.0.0.1:26300", READ, {desc}, kTimeOut), SUCCESS);
  EXPECT_EQ(src, 2);

  EXPECT_EQ(engine1.Disconnect("127.0.0.1:26300", kTimeOut), SUCCESS);
  EXPECT_EQ(engine1.DeregisterMem(handle1), SUCCESS);
  EXPECT_EQ(engine2.DeregisterMem(handle2), SUCCESS);
  engine1.Finalize();
  engine2.Finalize();
}

// A full pool comes back to the caller as RESOURCE_EXHAUSTED and nothing else happens: the link stays up and
// nothing is logged as an error, so the caller retries once in-flight transfers complete.
TEST_F(HixlEngineTest, TransferAsyncKeepsTheLinkWhenThePoolIsExhausted) {
  CtrlMsgPlugin listener;  // declared first so it outlives the engine
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);
  ASSERT_TRUE(StartLoopbackListener(listener));
  const uint16_t free_port = RequireFreeLoopbackPort();
  const std::string addr = "127.0.0.1:" + std::to_string(free_port);
  const EngineMd baseline{kEngineMdVersion, "node-A", addr, {}};
  MockClientTransport *raw_transport = nullptr;
  const ClientPtr link = InjectLiveLink(engine, "node-A", listener, free_port, baseline,
                                        std::make_unique<MockClientTransport>(), raw_transport);
  ASSERT_NE(link, nullptr);
  // With automatic connections a failed transfer tears its link down; an exhausted pool must not.
  engine.auto_connect_ = true;
  raw_transport->transfer_async_ret = RESOURCE_EXHAUSTED;
  auto slog = std::make_shared<ErrorCountingSlogStub>();
  llm::SlogStub::SetInstance(slog);

  int32_t payload = 0;
  const TransferOpDesc desc{reinterpret_cast<uintptr_t>(&payload), reinterpret_cast<uintptr_t>(&payload),
                            sizeof(payload)};
  const std::vector<TransferOpDesc> descs = {desc};
  TransferReq req = nullptr;
  EXPECT_EQ(engine.TransferAsync(AscendString("node-A"), WRITE, descs, TransferArgs{}, req), RESOURCE_EXHAUSTED);
  EXPECT_EQ(slog->error_count_, 0U);
  EXPECT_EQ(raw_transport->disconnect_calls, 0U);
  EXPECT_EQ(engine.client_manager_.GetClient("node-A"), link);

  // Any other failure still tears the link down and is reported as an error.
  raw_transport->transfer_async_ret = FAILED;
  EXPECT_EQ(engine.TransferAsync(AscendString("node-A"), WRITE, descs, TransferArgs{}, req), FAILED);
  EXPECT_GE(slog->error_count_, 1U);
  EXPECT_EQ(engine.client_manager_.GetClient("node-A"), nullptr);
  llm::SlogStub::SetInstance(nullptr);
  engine.Finalize();
}

// The engine does not switch context for a transfer on an existing link: the CS layer runs the transfer in the
// context of its slot. Through a transport that never switches context, neither transfer interface switches.
TEST_F(HixlEngineTest, TransferOnExistingLinkDoesNotSwitchContext) {
  CtrlMsgPlugin listener;  // declared first so it outlives the engine
  HixlEngine engine("127.0.0.1");
  CreateAndInitEngine(engine, options1);
  ASSERT_TRUE(StartLoopbackListener(listener));
  const uint16_t free_port = RequireFreeLoopbackPort();
  const std::string addr = "127.0.0.1:" + std::to_string(free_port);
  const EngineMd baseline{kEngineMdVersion, "node-A", addr, {}};
  MockClientTransport *raw_transport = nullptr;
  const ClientPtr link = InjectLiveLink(engine, "node-A", listener, free_port, baseline,
                                        std::make_unique<MockClientTransport>(), raw_transport);
  ASSERT_NE(link, nullptr);
  ASSERT_NE(raw_transport, nullptr);
  int32_t payload = 0;
  const TransferOpDesc desc{reinterpret_cast<uintptr_t>(&payload), reinterpret_cast<uintptr_t>(&payload),
                            sizeof(payload)};
  const std::vector<TransferOpDesc> descs = {desc};
  TransferReq req = nullptr;
  const int32_t set_calls_before = acl_stub_->set_current_context_calls_;
  EXPECT_EQ(engine.TransferAsync(AscendString("node-A"), WRITE, descs, TransferArgs{}, req), SUCCESS);
  EXPECT_EQ(engine.TransferSync(AscendString("node-A"), WRITE, descs, kTimeOut), SUCCESS);
  // Both transfers reached the transport of the link; returning before it would keep the context untouched as well.
  EXPECT_EQ(raw_transport->transfer_async_calls, 1U);
  EXPECT_EQ(raw_transport->transfer_sync_calls, 1U);
  EXPECT_EQ(acl_stub_->set_current_context_calls_, set_calls_before);
  engine.Finalize();
}

}  // namespace hixl
