/**
 * Copyright (c) 2025-2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <cstdint>
#include <gtest/gtest.h>
#include <fcntl.h>
#include <future>
#include <string>
#include <limits>
#include <memory>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#include "depends/ctrl_msg_test_helper.h"

#include "common/llm_utils.h"
#include "common/ctrl_msg_plugin.h"
#include "common/llm_checker.h"
#include "common/hixl_utils.h"
#include "llm_datadist/llm_engine_types.h"

using namespace std;
using namespace ::testing;

namespace llm {
namespace {
constexpr int32_t kReadTimeoutMs = 1000;
bool WaitForChildSuccess(const pid_t child) {
  int status = 0;
  for (int32_t i = 0; i < 1000; ++i) {
    const pid_t wait_ret = waitpid(child, &status, WNOHANG);
    if (wait_ret == child) {
      return WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS;
    }
    if (wait_ret < 0) {
      return false;
    }
    usleep(5000);
  }
  (void)kill(child, SIGKILL);
  (void)waitpid(child, &status, 0);
  return false;
}

bool SetNonBlocking(const int fd) {
  const int flags = fcntl(fd, F_GETFL, 0);
  return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool FillSocket(const int fd) {
  char data[4096] = {};
  while (true) {
    const ssize_t write_ret = write(fd, data, sizeof(data));
    if (write_ret > 0) {
      continue;
    }
    if (write_ret < 0 && errno == EINTR) {
      continue;
    }
    return write_ret < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
  }
}

void NoopSignalHandler(const int) {}

class ScopedSignalHandler {
 public:
  explicit ScopedSignalHandler(const int signal_number) : signal_number_(signal_number) {
    struct sigaction action {};
    action.sa_handler = NoopSignalHandler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0;
    installed_ = sigaction(signal_number_, &action, &old_action_) == 0;
  }

  ~ScopedSignalHandler() {
    if (installed_) {
      (void)sigaction(signal_number_, &old_action_, nullptr);
    }
  }

  bool IsInstalled() const {
    return installed_;
  }

 private:
  int signal_number_;
  struct sigaction old_action_ {};
  bool installed_{false};
};
}  // namespace

class LLMUtilsTest : public hixl::test::PlainTlsTest {
 protected:
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(hixl::test::PlainTlsTest::SetUp());
  }
  // 在测试类中进行清理工作，如果需要的话
  void TearDown() override {}
};

TEST_F(LLMUtilsTest, CalcTensorMemSize) {
  int64_t mem_size = -1;
  EXPECT_EQ(LLMUtils::CalcTensorMemSize({1}, ge::DT_INT32, mem_size), ge::SUCCESS);
  EXPECT_EQ(mem_size, 4);
  EXPECT_EQ(LLMUtils::CalcTensorMemSize({1}, ge::DT_STRING, mem_size), ge::SUCCESS);
  EXPECT_EQ(mem_size, 16);
  EXPECT_EQ(LLMUtils::CalcTensorMemSize({1}, ge::DT_INT4, mem_size), ge::SUCCESS);
  EXPECT_EQ(mem_size, 1);
  EXPECT_EQ(LLMUtils::CalcTensorMemSize({3}, ge::DT_INT4, mem_size), ge::SUCCESS);
  EXPECT_EQ(mem_size, 2);
  EXPECT_EQ(LLMUtils::CalcTensorMemSize({3}, ge::DT_UNDEFINED, mem_size), ge::LLM_PARAM_INVALID);
}

TEST_F(LLMUtilsTest, GetSizeInBytes_BitPackedCountBeyondInt32) {
  const int64_t element_count = static_cast<int64_t>(std::numeric_limits<int32_t>::max() / 4) + 1;
  const int64_t expected_size = (element_count * 4 + ge::kBitNumOfOneByte - 1) / ge::kBitNumOfOneByte;
  int64_t mem_size = -1;

  EXPECT_EQ(LLMUtils::GetSizeInBytes(element_count, ge::DT_INT4, mem_size), ge::SUCCESS);
  EXPECT_EQ(mem_size, expected_size);
}

TEST_F(LLMUtilsTest, SplitSuccess) {
  auto ret = hixl::Split("", ',');
  EXPECT_EQ(ret.size(), 1);
  EXPECT_EQ(ret[0], "");
  ret = hixl::Split("abcd", 'b');
  EXPECT_EQ(ret.size(), 2);
  EXPECT_EQ(ret[0], "a");
  EXPECT_EQ(ret[1], "cd");
  ret = hixl::Split("abcd", 'd');
  EXPECT_EQ(ret.size(), 2);
  EXPECT_EQ(ret[0], "abc");
  EXPECT_EQ(ret[1], "");
}

TEST_F(LLMUtilsTest, CheckMultiplyOverflowInt64) {
  // Test case 1: a > 0, b > 0, no overflow
  EXPECT_FALSE(LLMUtils::CheckMultiplyOverflowInt64(100, 200));
  // Test case 2: a > 0, b > 0, overflow
  EXPECT_TRUE(LLMUtils::CheckMultiplyOverflowInt64(std::numeric_limits<int64_t>::max() / 2 + 1, 2));
  // Test case 3: a > 0, b < 0, no overflow
  EXPECT_FALSE(LLMUtils::CheckMultiplyOverflowInt64(100, -200));
  // Test case 4: a > 0, b < 0, overflow
  EXPECT_TRUE(LLMUtils::CheckMultiplyOverflowInt64(std::numeric_limits<int64_t>::max(), -2));
  // Test case 5: a < 0, b > 0, no overflow
  EXPECT_FALSE(LLMUtils::CheckMultiplyOverflowInt64(-100, 200));
  // Test case 6: a < 0, b > 0, overflow
  EXPECT_TRUE(LLMUtils::CheckMultiplyOverflowInt64(std::numeric_limits<int64_t>::min(), 2));
  // Test case 7: a < 0, b < 0, no overflow
  EXPECT_FALSE(LLMUtils::CheckMultiplyOverflowInt64(-100, -200));
  // Test case 8: a < 0, b < 0, overflow (a != 0, b < max/a)
  EXPECT_TRUE(LLMUtils::CheckMultiplyOverflowInt64(std::numeric_limits<int64_t>::min(), -1));
  // Test case 9: a == 0 (special case in last branch)
  EXPECT_FALSE(LLMUtils::CheckMultiplyOverflowInt64(0, std::numeric_limits<int64_t>::min()));
}

TEST_F(LLMUtilsTest, TestParserOptions) {
  // 构建选项参数
  const std::map<ge::AscendString, ge::AscendString> llm_options = {
      {"ge.socVersion", "Ascend910B1"},
      {"ge.graphRunMode", "0"},
      {llm::LLM_OPTION_ROLE, "decoder"},
      {"ge.distributed_cluster_build", "1"},
      {"RESOURCE_CONFIG_PATH", "/tmp/numa_config_path"},
      {llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME, "20"},
  };

  DecoderWaitTimeInfo wait_time_info;
  ge::Status ret;
  ret = LLMUtils::ParserWaitTimeInfo(llm_options, wait_time_info);
  EXPECT_EQ(ret, ge::SUCCESS);

  std::vector<int32_t> device_ids;
  ret = LLMUtils::ParseDeviceId(llm_options, device_ids, ge::OPTION_EXEC_DEVICE_ID);
  EXPECT_EQ(ret, ge::SUCCESS);
}

TEST_F(LLMUtilsTest, ParserWaitTimeInfoRejectsNonPositiveAndOutOfRangeValues) {
  std::map<ge::AscendString, ge::AscendString> options = {
      {llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME, "0"},
  };
  DecoderWaitTimeInfo wait_time_info;
  EXPECT_EQ(LLMUtils::ParserWaitTimeInfo(options, wait_time_info), ge::LLM_PARAM_INVALID);
  EXPECT_EQ(wait_time_info.sync_kv_wait_time, kDefaultSyncKvWaitTime);

  options[llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME] =
      ge::AscendString(std::to_string(std::numeric_limits<int32_t>::max()).c_str());
  EXPECT_EQ(LLMUtils::ParserWaitTimeInfo(options, wait_time_info), ge::SUCCESS);
  EXPECT_EQ(wait_time_info.sync_kv_wait_time, std::numeric_limits<int32_t>::max());

  options[llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME] =
      ge::AscendString(std::to_string(static_cast<int64_t>(std::numeric_limits<int32_t>::max()) + 1).c_str());
  EXPECT_EQ(LLMUtils::ParserWaitTimeInfo(options, wait_time_info), ge::LLM_PARAM_INVALID);
  EXPECT_EQ(wait_time_info.sync_kv_wait_time, std::numeric_limits<int32_t>::max());

  options[llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME] = ge::AscendString("-1");
  EXPECT_EQ(LLMUtils::ParserWaitTimeInfo(options, wait_time_info), ge::LLM_PARAM_INVALID);

  options[llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME] = ge::AscendString("12a");
  EXPECT_EQ(LLMUtils::ParserWaitTimeInfo(options, wait_time_info), ge::LLM_PARAM_INVALID);

  options[llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME] = ge::AscendString("00");
  EXPECT_EQ(LLMUtils::ParserWaitTimeInfo(options, wait_time_info), ge::LLM_PARAM_INVALID);

  options[llm::LLM_OPTION_SYNC_KV_CACHE_WAIT_TIME] = ge::AscendString("");
  EXPECT_EQ(LLMUtils::ParserWaitTimeInfo(options, wait_time_info), ge::LLM_PARAM_INVALID);

  options.clear();
  DecoderWaitTimeInfo default_wait_time_info;
  EXPECT_EQ(LLMUtils::ParserWaitTimeInfo(options, default_wait_time_info), ge::SUCCESS);
  EXPECT_EQ(default_wait_time_info.sync_kv_wait_time, kDefaultSyncKvWaitTime);
}

TEST_F(LLMUtilsTest, ControlConnectionRejectsClosedFd) {
  int32_t fd = socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(fd, 0);
  ASSERT_EQ(close(fd), 0);
  char data[1] = {};
  size_t len = 1;
  const auto connection = hixl::test::Connection(fd);
  EXPECT_EQ(connection->Recv(data, len, kReadTimeoutMs), hixl::FAILED);
  EXPECT_EQ(connection->Send(data, len), hixl::FAILED);
}

TEST_F(LLMUtilsTest, ConnectFailureLeavesInvalidFd) {
  const int32_t bound_fd = socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(bound_fd, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  ASSERT_EQ(bind(bound_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)), 0);
  socklen_t addr_len = sizeof(addr);
  ASSERT_EQ(getsockname(bound_fd, reinterpret_cast<sockaddr *>(&addr), &addr_len), 0);

  auto connection = std::make_shared<hixl::CtrlMsgPlugin>();
  ASSERT_EQ(connection->Initialize(), hixl::SUCCESS);
  EXPECT_EQ(connection->Connect("127.0.0.1", ntohs(addr.sin_port), 1000), hixl::FAILED);
  EXPECT_EQ(connection->Fd(), -1);
  close(bound_fd);
}

TEST_F(LLMUtilsTest, ControlConnectionReadRejectsEarlyEof) {
  int fds[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);

  char write_data[2] = {'a', 'b'};
  ASSERT_EQ(write(fds[0], write_data, sizeof(write_data)), static_cast<ssize_t>(sizeof(write_data)));
  close(fds[0]);

  char read_buf[10];
  const auto ret = hixl::test::Connection(fds[1])->Recv(read_buf, sizeof(read_buf), kReadTimeoutMs);
  EXPECT_EQ(ret, hixl::FAILED);
  EXPECT_EQ(read_buf[0], write_data[0]);
  EXPECT_EQ(read_buf[1], write_data[1]);

  close(fds[1]);
}

TEST_F(LLMUtilsTest, ControlConnectionReadWaitsForDataOnNonBlockingSocket) {
  int fds[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  ASSERT_TRUE(SetNonBlocking(fds[1]));

  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    char data = 0;
    const auto ret = hixl::test::Connection(fds[1])->Recv(&data, sizeof(data), kReadTimeoutMs);
    _exit(ret == hixl::SUCCESS && data == 'a' ? EXIT_SUCCESS : EXIT_FAILURE);
  }

  usleep(10000);
  const char data = 'a';
  EXPECT_EQ(write(fds[0], &data, sizeof(data)), static_cast<ssize_t>(sizeof(data)));
  EXPECT_TRUE(WaitForChildSuccess(child));
  close(fds[0]);
  close(fds[1]);
}

TEST_F(LLMUtilsTest, ControlConnectionWriteRetriesOnEagain) {
  int fds[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  ASSERT_TRUE(SetNonBlocking(fds[0]));
  ASSERT_TRUE(FillSocket(fds[0]));

  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    const char data = 0;
    const auto ret = hixl::test::Connection(fds[0])->Send(&data, sizeof(data));
    _exit(ret == hixl::SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE);
  }

  usleep(10000);
  char data[65536] = {};
  EXPECT_GT(read(fds[1], data, sizeof(data)), 0);
  EXPECT_TRUE(WaitForChildSuccess(child));
  close(fds[0]);
  close(fds[1]);
}

TEST_F(LLMUtilsTest, ControlConnectionReadRetriesOnEintr) {
  int fds[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  ScopedSignalHandler signal_handler(SIGUSR1);
  ASSERT_TRUE(signal_handler.IsInstalled());

  const pthread_t test_thread = pthread_self();
  std::promise<void> ready;
  std::atomic<int> signal_ret{-1};
  auto ready_future = ready.get_future();
  std::thread signaler([test_thread, peer_fd = fds[0], future = std::move(ready_future), &signal_ret]() mutable {
    future.wait();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    signal_ret.store(pthread_kill(test_thread, SIGUSR1), std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const char data = 'a';
    (void)write(peer_fd, &data, sizeof(data));
  });

  ready.set_value();
  char data = 0;
  const auto read_ret = hixl::test::Connection(fds[1])->Recv(&data, sizeof(data), kReadTimeoutMs);
  signaler.join();

  EXPECT_EQ(signal_ret.load(std::memory_order_acquire), 0);
  EXPECT_EQ(read_ret, hixl::SUCCESS);
  EXPECT_EQ(data, 'a');
  close(fds[0]);
  close(fds[1]);
}

TEST_F(LLMUtilsTest, ControlConnectionWriteRetriesOnEintr) {
  int fds[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  constexpr int kSmallSendBuffer = 4096;
  ASSERT_EQ(setsockopt(fds[0], SOL_SOCKET, SO_SNDBUF, &kSmallSendBuffer, sizeof(kSmallSendBuffer)), 0);
  ASSERT_TRUE(SetNonBlocking(fds[0]));
  ASSERT_TRUE(FillSocket(fds[0]));
  const int flags = fcntl(fds[0], F_GETFL, 0);
  ASSERT_GE(flags, 0);
  ASSERT_EQ(fcntl(fds[0], F_SETFL, flags & ~O_NONBLOCK), 0);

  ScopedSignalHandler signal_handler(SIGUSR1);
  ASSERT_TRUE(signal_handler.IsInstalled());
  const pthread_t test_thread = pthread_self();
  std::promise<void> ready;
  std::atomic<int> signal_ret{-1};
  auto ready_future = ready.get_future();
  std::thread signaler([test_thread, peer_fd = fds[1], future = std::move(ready_future), &signal_ret]() mutable {
    future.wait();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    signal_ret.store(pthread_kill(test_thread, SIGUSR1), std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    char data[65536] = {};
    (void)read(peer_fd, data, sizeof(data));
  });

  ready.set_value();
  const char data = 0;
  const auto write_ret = hixl::test::Connection(fds[0])->Send(&data, sizeof(data));
  signaler.join();

  EXPECT_EQ(signal_ret.load(std::memory_order_acquire), 0);
  EXPECT_EQ(write_ret, hixl::SUCCESS);
  close(fds[0]);
  close(fds[1]);
}

static ge::Status TestLogTooLong() {
  std::string testlog(MSG_LENGTH * 2, 'c');
  LLM_ASSERT_TRUE(false, "TestLogTooLong:%s", testlog.c_str());
  return ge::SUCCESS;
}

TEST_F(LLMUtilsTest, TestLogTooLong) {
  ge::Status ret = TestLogTooLong();
  EXPECT_NE(ret, ge::SUCCESS);
}
}  // namespace llm
