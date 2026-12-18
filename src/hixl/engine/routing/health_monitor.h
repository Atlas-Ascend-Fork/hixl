/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_HEALTH_MONITOR_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_HEALTH_MONITOR_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

namespace hixl {
// Engine-level monitor owned by ClientManager. The heartbeat round checks control connections, the recovery
// round reconnects DOWN routes. One thread per enabled round for the whole engine, never one per client.
class HealthMonitor {
 public:
  using Round = std::function<void()>;

  HealthMonitor() = default;
  ~HealthMonitor();

  // heartbeat_round runs every 10 s while enabled; recovery_round runs every pause_seconds while enabled.
  // Each round starts right away and repeats after its interval.
  void Start(bool heartbeat_enabled, bool recovery_enabled, uint32_t recovery_pause_seconds, Round heartbeat_round,
             Round recovery_round);
  void Stop();

  bool HeartbeatRunning() const {
    return heartbeat_thread_.joinable();
  }
  bool RecoveryRunning() const {
    return recovery_thread_.joinable();
  }

 private:
  void RunLoop(const char *name, uint64_t interval_ms, const Round &round);

  std::thread heartbeat_thread_;
  std::thread recovery_thread_;
  std::atomic<bool> stop_signal_{false};
  std::mutex cv_mutex_;
  std::condition_variable cv_;
};
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_HEALTH_MONITOR_H_
