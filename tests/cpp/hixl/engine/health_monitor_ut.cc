/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <atomic>
#include <chrono>
#include <thread>

#include <gtest/gtest.h>

#include "engine/routing/health_monitor.h"

namespace hixl {
namespace {
// Waits (bounded) until the predicate holds; the rounds run on the monitor's own threads.
bool WaitUntil(const std::function<bool()> &done, uint32_t timeout_ms) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (!done() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return done();
}
}  // namespace

TEST(HealthMonitorUt, StartsNoThreadWhenBothRoundsAreDisabled) {
  HealthMonitor monitor;
  std::atomic<uint32_t> calls{0U};
  auto round = [&calls]() { ++calls; };
  monitor.Start(false, false, 1U, round, round);
  EXPECT_FALSE(monitor.HeartbeatRunning());
  EXPECT_FALSE(monitor.RecoveryRunning());
  EXPECT_EQ(calls.load(), 0U);
  monitor.Stop();
}

TEST(HealthMonitorUt, HeartbeatRoundStartsImmediatelyAndStopsWithMonitor) {
  HealthMonitor monitor;
  std::atomic<uint32_t> calls{0U};
  monitor.Start(true, false, 1U, [&calls]() { ++calls; }, []() {});
  EXPECT_TRUE(monitor.HeartbeatRunning());
  EXPECT_FALSE(monitor.RecoveryRunning());
  EXPECT_TRUE(WaitUntil([&calls]() { return calls.load() >= 1U; }, 2000U));

  monitor.Stop();
  EXPECT_FALSE(monitor.HeartbeatRunning());
  const uint32_t stopped_at = calls.load();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(calls.load(), stopped_at);
  monitor.Stop();  // stopping twice is harmless
}

TEST(HealthMonitorUt, RecoveryRoundRepeatsEveryPauseSeconds) {
  HealthMonitor monitor;
  std::atomic<uint32_t> recovery_calls{0U};
  std::atomic<uint32_t> heartbeat_calls{0U};
  monitor.Start(
      false, true, 1U, [&heartbeat_calls]() { ++heartbeat_calls; }, [&recovery_calls]() { ++recovery_calls; });
  EXPECT_TRUE(monitor.RecoveryRunning());
  EXPECT_FALSE(monitor.HeartbeatRunning());
  // The round runs once right away and again after each one-second pause.
  EXPECT_TRUE(WaitUntil([&recovery_calls]() { return recovery_calls.load() >= 2U; }, 3000U));
  EXPECT_EQ(heartbeat_calls.load(), 0U);
  monitor.Stop();
  EXPECT_FALSE(monitor.RecoveryRunning());
}

TEST(HealthMonitorUt, StopJoinsARoundThatIsStillRunning) {
  HealthMonitor monitor;
  std::atomic<bool> round_entered{false};
  std::atomic<bool> release_round{false};
  monitor.Start(
      true, false, 1U,
      [&]() {
        round_entered = true;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!release_round.load() && std::chrono::steady_clock::now() < deadline) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      },
      []() {});
  EXPECT_TRUE(WaitUntil([&round_entered]() { return round_entered.load(); }, 2000U));
  std::thread stopper([&monitor]() { monitor.Stop(); });
  release_round = true;
  stopper.join();
  EXPECT_FALSE(monitor.HeartbeatRunning());
}
}  // namespace hixl
