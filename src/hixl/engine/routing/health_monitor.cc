/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/routing/health_monitor.h"

#include <chrono>
#include <cinttypes>
#include <utility>

#include "common/hixl_log.h"

namespace hixl {
namespace {
constexpr uint32_t kHeartbeatIntervalMs = 10000U;  // 10 seconds
constexpr uint64_t kMillisecondsPerSecond = 1000U;
}  // namespace

HealthMonitor::~HealthMonitor() {
  Stop();
}

void HealthMonitor::RunLoop(const char *name, uint64_t interval_ms, const Round &round) {
  HIXL_EVENT("[HealthMonitor] %s loop start, interval:%" PRIu64 " ms", name, interval_ms);
  std::unique_lock<std::mutex> lock(cv_mutex_);
  while (!stop_signal_.load()) {
    lock.unlock();  // the round may block on a client; Stop() must still be able to wake the wait below
    round();
    lock.lock();
    cv_.wait_for(lock, std::chrono::milliseconds(static_cast<int64_t>(interval_ms)),
                 [this] { return stop_signal_.load(); });
  }
  HIXL_EVENT("[HealthMonitor] %s loop stop", name);
}

void HealthMonitor::Start(bool heartbeat_enabled, bool recovery_enabled, uint32_t recovery_pause_seconds,
                          Round heartbeat_round, Round recovery_round) {
  Stop();  // never assign over a thread that is still running
  stop_signal_.store(false);
  if (heartbeat_enabled) {
    heartbeat_thread_ = std::thread(
        [this, round = std::move(heartbeat_round)]() { RunLoop("heartbeat", kHeartbeatIntervalMs, round); });
  }
  if (recovery_enabled) {
    recovery_thread_ = std::thread([this, round = std::move(recovery_round), recovery_pause_seconds]() {
      RunLoop("recovery", static_cast<uint64_t>(recovery_pause_seconds) * kMillisecondsPerSecond, round);
    });
  }
}

void HealthMonitor::Stop() {
  // Hold the mutex for the store: RunLoop checks the stop flag under the same mutex right before it waits, so
  // a notification sent without the mutex could otherwise land between that check and the wait and be lost.
  {
    std::lock_guard<std::mutex> lock(cv_mutex_);
    stop_signal_.store(true);
  }
  cv_.notify_all();
  if (heartbeat_thread_.joinable()) {
    heartbeat_thread_.join();
  }
  if (recovery_thread_.joinable()) {
    recovery_thread_.join();
  }
}
}  // namespace hixl
