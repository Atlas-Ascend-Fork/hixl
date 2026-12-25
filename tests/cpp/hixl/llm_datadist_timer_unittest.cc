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
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <utility>
#include <set>
#include <thread>
#include <vector>
#include "gtest/gtest.h"
#include "llm_datadist_timer.h"

namespace {
constexpr int32_t kCreateTimerThreads = 8;
constexpr int32_t kTimersPerThread = 32;
constexpr int32_t kTimerLoopWaitMs = 10;
constexpr int32_t kCallbackWaitSec = 5;

void CreateTimersOnThread(llm::LlmDatadistTimer &timer, std::mutex &mu, std::set<uint32_t> &ids,
                          std::vector<void *> &handles, std::atomic<int32_t> &null_handles) {
  for (int32_t i = 0; i < kTimersPerThread; ++i) {
    void *handle = timer.CreateTimer([]() {});
    if (handle == nullptr) {
      null_handles.fetch_add(1);
      continue;
    }
    auto *info = static_cast<llm::TimerInfo *>(handle);
    std::lock_guard<std::mutex> lock(mu);
    ids.insert(info->timer_id);
    handles.push_back(handle);
  }
}
}  // namespace

TEST(LlmDatadistTimerUt, ConcurrentCreateTimerAssignsUniqueIds) {
  auto &timer = llm::LlmDatadistTimer::Instance();
  std::mutex mu;
  std::set<uint32_t> ids;
  std::vector<void *> handles;
  std::atomic<int32_t> null_handles{0};
  std::vector<std::thread> threads;
  threads.reserve(static_cast<size_t>(kCreateTimerThreads));
  for (int32_t t = 0; t < kCreateTimerThreads; ++t) {
    threads.emplace_back([&timer, &mu, &ids, &handles, &null_handles]() {
      CreateTimersOnThread(timer, mu, ids, handles, null_handles);
    });
  }
  for (auto &th : threads) {
    th.join();
  }
  EXPECT_EQ(null_handles.load(), 0);
  EXPECT_EQ(ids.size(), static_cast<size_t>(kCreateTimerThreads * kTimersPerThread));
  for (void *handle : handles) {
    EXPECT_EQ(timer.DeleteTimer(handle), ge::SUCCESS);
  }
}

namespace {
// Stops the process-wide timer thread and removes the timer on every exit path of a test that starts the thread,
// so an early ASSERT return leaves neither the thread nor the timer behind for the tests that follow.
class TimerThreadGuard {
 public:
  explicit TimerThreadGuard(llm::LlmDatadistTimer &timer) : timer_(timer) {}

  ~TimerThreadGuard() {
    timer_.Finalize();
    if (handle_ != nullptr) {
      (void)timer_.StopTimer(handle_);
      (void)timer_.DeleteTimer(handle_);
    }
    timer_.WaitCallbacksDone();
  }

  void SetHandle(void *handle) {
    handle_ = handle;
  }

 private:
  llm::LlmDatadistTimer &timer_;
  void *handle_{nullptr};
};
}  // namespace

TEST(LlmDatadistTimerUt, InitFinalizeStopsTimerThread) {
  auto &timer = llm::LlmDatadistTimer::Instance();
  timer.Init();
  TimerThreadGuard guard(timer);
  auto callback_times = std::make_shared<std::atomic<int32_t>>(0);
  void *handle = timer.CreateTimer([callback_times]() { callback_times->fetch_add(1); });
  ASSERT_NE(handle, nullptr);
  guard.SetHandle(handle);
  ASSERT_EQ(timer.StartTimer(handle, 1U, false), ge::SUCCESS);

  // The timer fires while the timer thread runs.
  const auto wait_for = [&callback_times](int32_t expected) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kCallbackWaitSec);
    while (callback_times->load() < expected && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(kTimerLoopWaitMs));
    }
    return callback_times->load();
  };
  const int32_t fired = wait_for(1);
  ASSERT_GE(fired, 1);

  // A second Finalize on the stopped timer is harmless, and no callback runs afterwards.
  timer.Finalize();
  timer.Finalize();
  const int32_t stopped_at = callback_times->load();
  std::this_thread::sleep_for(std::chrono::milliseconds(kTimerLoopWaitMs) * 10);
  EXPECT_EQ(callback_times->load(), stopped_at);
}

namespace {
// Releases a blocking callback and removes its timer on every exit path, so an early ASSERT return never
// leaves the process-wide timer thread running a callback which refers to destroyed test state.
class TimerGuard {
 public:
  TimerGuard(llm::LlmDatadistTimer &timer, void *handle, std::shared_ptr<std::promise<void>> release_callback)
      : timer_(timer), handle_(handle), release_callback_(std::move(release_callback)) {}

  ~TimerGuard() {
    Release();
    RemoveTimer();
  }

  void Release() {
    if (!released_.exchange(true)) {
      release_callback_->set_value();
    }
  }

  // Stops and deletes the timer, then waits for a possibly running invocation of its callback.
  void RemoveTimer() {
    if (handle_ != nullptr) {
      (void)timer_.StopTimer(handle_);
      (void)timer_.DeleteTimer(handle_);
      handle_ = nullptr;
    }
    timer_.WaitCallbacksDone();
  }

 private:
  llm::LlmDatadistTimer &timer_;
  void *handle_;
  std::shared_ptr<std::promise<void>> release_callback_;
  std::atomic<bool> released_{false};
};
}  // namespace

TEST(LlmDatadistTimerUt, WaitCallbacksDoneBlocksUntilRunningCallbackFinishes) {
  auto &timer = llm::LlmDatadistTimer::Instance();
  timer.Init();
  auto callback_entered = std::make_shared<std::promise<void>>();
  auto release_callback = std::make_shared<std::promise<void>>();
  const std::shared_future<void> release_future = release_callback->get_future();
  void *handle = timer.CreateTimer([callback_entered, release_future]() {
    callback_entered->set_value();
    release_future.wait();
  });
  TimerGuard guard(timer, handle, release_callback);
  ASSERT_EQ(timer.StartTimer(handle, 1U, true), ge::SUCCESS);
  auto entered_future = callback_entered->get_future();
  ASSERT_EQ(entered_future.wait_for(std::chrono::seconds(kCallbackWaitSec)), std::future_status::ready);
  std::promise<void> waiter_entered;
  auto waiter_entered_future = waiter_entered.get_future();
  std::promise<void> wait_returned;
  auto wait_returned_future = wait_returned.get_future();
  std::thread waiter([&timer, &waiter_entered, &wait_returned]() {
    waiter_entered.set_value();
    timer.WaitCallbacksDone();
    wait_returned.set_value();
  });
  // The waiter thread runs while the callback is still blocked, so WaitCallbacksDone() must not have returned.
  auto wait_timeout = std::chrono::milliseconds(kTimerLoopWaitMs * 10);
  EXPECT_EQ(waiter_entered_future.wait_for(std::chrono::seconds(kCallbackWaitSec)), std::future_status::ready);
  EXPECT_EQ(wait_returned_future.wait_for(wait_timeout), std::future_status::timeout);
  guard.Release();
  EXPECT_EQ(wait_returned_future.wait_for(std::chrono::seconds(kCallbackWaitSec)), std::future_status::ready);
  waiter.join();
  timer.Finalize();
}

TEST(LlmDatadistTimerUt, DeletedTimerIsNotInvokedAfterWaitCallbacksDone) {
  auto &timer = llm::LlmDatadistTimer::Instance();
  timer.Init();
  auto callback_times = std::make_shared<std::atomic<int32_t>>(0);
  void *handle = timer.CreateTimer([callback_times]() { callback_times->fetch_add(1); });
  TimerGuard guard(timer, handle, std::make_shared<std::promise<void>>());
  ASSERT_EQ(timer.StartTimer(handle, 1U, false), ge::SUCCESS);
  std::this_thread::sleep_for(std::chrono::milliseconds(kTimerLoopWaitMs * 5));
  guard.RemoveTimer();
  const int32_t times_after_wait = callback_times->load();
  std::this_thread::sleep_for(std::chrono::milliseconds(kTimerLoopWaitMs * 5));
  EXPECT_GT(times_after_wait, 0);
  EXPECT_EQ(callback_times->load(), times_after_wait);
  timer.Finalize();
}
