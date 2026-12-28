/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <gtest/gtest.h>

#include "common/ctrl_msg.h"
#include "common/ctrl_msg_plugin.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"
#include "cs/endpoint/endpoint.h"
#include "cs/endpoint/endpoint_pair_lock.h"
#include "cs/global_config.h"
#include "cs/hixl_cs.h"
#include "cs/hixl_cs_client.h"
#include "cs/hixl_cs_inner.h"
#define private public
#include "cs/hixl_cs_server.h"
#undef private
#include "cs/message/conn_msg_handler.h"
#include "depends/hccl/src/hccl_stub.h"
#include "hccl/hccl_types.h"
#include "hcomm/hcomm_res_defs.h"
#include "hixl/hixl_types.h"

namespace hixl {
namespace {
constexpr uint8_t kUbEidPrefixByte = 0x20U;
constexpr uint32_t kDefaultBacklog = 128U;
constexpr uint32_t kConnectTimeoutMs = 5000U;
constexpr uint32_t kShortTimeoutMs = 400U;
constexpr uint32_t kTinyTimeoutMs = 120U;
constexpr uint32_t kHighPrioBackoffMs = 45U;
constexpr int64_t kMinObservedBackoffMs = 25;
constexpr uint32_t kLongTimeoutMs = 10000U;
constexpr uint32_t kWaitSyncTimeoutMs = 2000U;
constexpr int32_t kCtrlConnectTimeoutMs = 2000;
constexpr int64_t kMaxPromptAbortMs = 1000;
constexpr auto kSimHoldDuration = std::chrono::milliseconds(30);
constexpr auto kParallelHoldDuration = std::chrono::milliseconds(5);
constexpr auto kChurnConnectHold = std::chrono::milliseconds(15);
constexpr auto kChurnDestroyHold = std::chrono::milliseconds(10);
constexpr auto kBackoffObserveHold = std::chrono::milliseconds(40);
constexpr auto kPollStep = std::chrono::milliseconds(1);
constexpr int32_t kUbBidirRounds = 4;
constexpr int32_t kRoceBidirRounds = 3;
constexpr int32_t kUboeBidirRounds = 3;
constexpr int32_t kChurnRounds = 6;
constexpr size_t kDirectionCount = 2U;
constexpr size_t kDualEndHandleCount = 2U;
constexpr size_t kExpectedSerializedDirs = 1U;
constexpr size_t kExpectedParallelDirs = 2U;
constexpr int32_t kDirUnknown = -1;
constexpr int32_t kDirFirst = 0;
constexpr int32_t kDirSecond = 1;
constexpr int32_t kTwoWorkers = 2;
constexpr uint32_t kDefaultDeviceId = 1U;
constexpr uint32_t kAltDeviceId = 2U;
constexpr uint8_t kTagCap = 0x01U;
constexpr uint8_t kTagPrioA = 0x11U;
constexpr uint8_t kTagPrioB = 0x12U;
constexpr uint8_t kTagPreemptA = 0x13U;
constexpr uint8_t kTagPreemptB = 0x14U;
constexpr uint8_t kTagTeardownA = 0x15U;
constexpr uint8_t kTagTeardownB = 0x16U;
constexpr uint8_t kTagUnitTimeoutA = 0x17U;
constexpr uint8_t kTagUnitTimeoutB = 0x18U;
constexpr uint8_t kTagReentrantA = 0x19U;
constexpr uint8_t kTagReentrantB = 0x1AU;
constexpr uint8_t kTagBidirA = 0x21U;
constexpr uint8_t kTagBidirB = 0x22U;
constexpr uint8_t kTagParA = 0x31U;
constexpr uint8_t kTagParB = 0x32U;
constexpr uint8_t kTagParC = 0x33U;
constexpr uint8_t kTagParD = 0x34U;
constexpr uint8_t kTagTimeoutA = 0x41U;
constexpr uint8_t kTagTimeoutB = 0x42U;
constexpr uint8_t kTagAbortA = 0x43U;
constexpr uint8_t kTagAbortB = 0x44U;
constexpr uint8_t kTagDiscA = 0x45U;
constexpr uint8_t kTagDiscB = 0x46U;
constexpr uint8_t kTagSrvDestroyA = 0x51U;
constexpr uint8_t kTagSrvDestroyB = 0x52U;
constexpr uint8_t kTagCliDiscB = 0x53U;
constexpr uint8_t kTagCliDiscA = 0x54U;
constexpr uint8_t kTagCliDestroyB = 0x55U;
constexpr uint8_t kTagCliDestroyA = 0x56U;
constexpr uint8_t kTagRollbackA = 0x57U;
constexpr uint8_t kTagRollbackB = 0x58U;
constexpr uint8_t kTagRollbackRespA = 0x5BU;
constexpr uint8_t kTagRollbackRespB = 0x5CU;
constexpr uint8_t kTagChurnA = 0x59U;
constexpr uint8_t kTagChurnB = 0x5AU;
constexpr uint8_t kTagFinalizeA = 0x61U;
constexpr uint8_t kTagFinalizeB = 0x62U;
constexpr uint8_t kTagBackoffA = 0x63U;
constexpr uint8_t kTagBackoffB = 0x64U;
constexpr uint8_t kTagProtoSepA = 0x65U;
constexpr uint8_t kTagProtoSepB = 0x66U;
constexpr uint8_t kTagHpBackoffA = 0x67U;
constexpr uint8_t kTagHpBackoffB = 0x68U;

EndpointDesc MakeUbEidEp(uint8_t tag, CommProtocol protocol, EndpointLocType loc_type) {
  EndpointDesc ep{};
  ep.protocol = protocol;
  ep.loc.locType = loc_type;
  ep.commAddr.type = COMM_ADDR_TYPE_EID;
  ep.commAddr.eid[0] = kUbEidPrefixByte;
  ep.commAddr.eid[COMM_ADDR_EID_LEN - 1U] = tag;
  return ep;
}

EndpointDesc MakeIpv4Ep(CommProtocol protocol, EndpointLocType loc_type, const char *ip) {
  EndpointDesc ep{};
  ep.protocol = protocol;
  ep.loc.locType = loc_type;
  ep.commAddr.type = COMM_ADDR_TYPE_IP_V4;
  EXPECT_EQ(inet_pton(AF_INET, ip, &ep.commAddr.addr), 1);
  return ep;
}

EndpointDesc MakeIpv6Ep(CommProtocol protocol, EndpointLocType loc_type, const char *ip) {
  EndpointDesc ep{};
  ep.protocol = protocol;
  ep.loc.locType = loc_type;
  ep.commAddr.type = COMM_ADDR_TYPE_IP_V6;
  EXPECT_EQ(inet_pton(AF_INET6, ip, &ep.commAddr.addr6), 1);
  return ep;
}

EndpointDesc MakeIdEp(CommProtocol protocol, uint32_t id) {
  EndpointDesc ep{};
  ep.protocol = protocol;
  ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  ep.commAddr.type = COMM_ADDR_TYPE_ID;
  ep.commAddr.id = id;
  return ep;
}

std::string MakePairKey(const EndpointDesc &local_ep, const EndpointDesc &remote_ep) {
  return std::to_string(static_cast<int32_t>(local_ep.protocol)) + ":" + FormatCommAddr(local_ep.commAddr) + "->" +
         FormatCommAddr(remote_ep.commAddr);
}

template <typename Pred>
bool WaitUntil(const Pred &pred, uint32_t timeout_ms) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (!pred()) {
    if (std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(kPollStep);
  }
  return true;
}

class ScopedThread {
 public:
  ScopedThread() = default;
  template <typename Fn, typename... Args>
  explicit ScopedThread(Fn &&fn, Args &&...args) : thread_(std::forward<Fn>(fn), std::forward<Args>(args)...) {}
  ~ScopedThread() noexcept {
    Join();
  }
  ScopedThread(const ScopedThread &) = delete;
  ScopedThread &operator=(const ScopedThread &) = delete;
  ScopedThread(ScopedThread &&other) noexcept = default;
  ScopedThread &operator=(ScopedThread &&other) noexcept {
    if (this != &other) {
      Join();
      thread_ = std::move(other.thread_);
    }
    return *this;
  }

  void Join() noexcept {
    if (thread_.joinable()) {
      thread_.join();
    }
  }

 private:
  std::thread thread_;
};

class TestServer {
 public:
  TestServer() = default;
  ~TestServer() noexcept {
    Stop();
  }
  TestServer(const TestServer &) = delete;
  TestServer &operator=(const TestServer &) = delete;
  TestServer(TestServer &&) = delete;
  TestServer &operator=(TestServer &&) = delete;

  void Start(const EndpointDesc &ep) {
    HixlServerDesc desc{};
    desc.endpoint_list = &ep;
    desc.server_ip = "127.0.0.1";
    desc.server_port = 0U;
    desc.endpoint_list_num = 1U;
    const HixlServerConfig cfg{};
    ASSERT_EQ(HixlCSServerCreate(&desc, &cfg, &handle_), SUCCESS);
    ASSERT_NE(handle_, nullptr);
    ASSERT_EQ(HixlCSServerListen(handle_, kDefaultBacklog), SUCCESS);
    ASSERT_EQ(HixlCSServerGetListenPort(handle_, &port_), SUCCESS);
    ASSERT_NE(port_, 0U);
  }

  void Stop() noexcept {
    if (handle_ == nullptr) {
      return;
    }
    try {
      (void)HixlCSServerDestroy(handle_);
    } catch (const std::exception &) {
      // Destructor cleanup must not propagate exceptions.
    }
    handle_ = nullptr;
  }

  uint32_t Port() const {
    return port_;
  }

  size_t CreatingChannelCount() const {
    if (handle_ == nullptr) {
      return 0U;
    }
    auto *server = static_cast<HixlCSServer *>(handle_);
    std::lock_guard<std::mutex> lock(server->chn_mutex_);
    return server->creating_channels_.size();
  }

 private:
  HixlServerHandle handle_{nullptr};
  uint32_t port_{0U};
};

class TestClient {
 public:
  void Init(const EndpointDesc &local_ep, const EndpointDesc &remote_ep, uint32_t server_port) {
    client_ = MakeUnique<HixlCSClient>();
    ASSERT_NE(client_, nullptr);
    HixlClientDesc desc{};
    desc.local_endpoint = &local_ep;
    desc.remote_endpoint = &remote_ep;
    desc.server_ip = "127.0.0.1";
    desc.server_port = server_port;
    const HixlClientConfig cfg{};
    ASSERT_EQ(client_->Create(&desc, &cfg), SUCCESS);
  }

  HixlCSClient &Client() const {
    return *client_;
  }

 private:
  std::unique_ptr<HixlCSClient> client_;
};

class DualEndHandshakeSim {
 public:
  DualEndHandshakeSim(std::chrono::milliseconds hold, std::string prefix_first, std::string prefix_second)
      : hold_(hold), prefix_first_(std::move(prefix_first)), prefix_second_(std::move(prefix_second)) {}

  void SetDestroyHold(std::chrono::milliseconds hold) {
    destroy_hold_ = hold;
  }

  void SetRequireParallelDirs(bool enable) {
    std::lock_guard<std::mutex> lock(mutex_);
    require_parallel_dirs_ = enable;
    ResetParallelGateLocked();
  }

  void ResetRoundParallelGate() {
    std::lock_guard<std::mutex> lock(mutex_);
    ResetParallelGateLocked();
  }

  void SetOnDestroyEnter(std::function<void(const hixl_test::ChannelEndpointPairInfo &)> cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    on_destroy_enter_ = std::move(cb);
  }

  HcommResult OnCreate(EndpointHandle ep_handle, CommEngine engine, const HcommChannelDesc *desc,
                       ChannelHandle handle) {
    (void)engine;
    if (desc == nullptr || desc->channelName == nullptr) {
      return static_cast<HcommResult>(HCCL_E_PARA);
    }
    EndpointDesc local_ep{};
    const bool has_local = hixl_test::GetRecordedEndpointDesc(ep_handle, &local_ep);
    const std::string name(desc->channelName);
    const int32_t dir = ClassifyDirection(name);
    std::lock_guard<std::mutex> lock(mutex_);
    if (has_local) {
      RecordPairCreateLocked(handle, MakePairKey(local_ep, desc->remoteEndpoint));
    }
    RecordDirAndEntryLocked(handle, name, dir);
    return static_cast<HcommResult>(HCCL_SUCCESS);
  }

  HcommResult OnGetStatus(ChannelHandle handle, int32_t *status) {
    if (status == nullptr) {
      return static_cast<HcommResult>(HCCL_E_PARA);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = names_.find(handle);
    if (it == names_.end()) {
      *status = 0;
      return static_cast<HcommResult>(HCCL_SUCCESS);
    }
    const auto now = std::chrono::steady_clock::now();
    const auto &entry = channels_[it->second];
    const bool waiting_parallel = require_parallel_dirs_ && !both_dirs_seen_ && now < parallel_deadline_;
    if (!entry.ready || now < entry.ready_at || waiting_parallel) {
      *status = 1;
      return static_cast<HcommResult>(HCCL_SUCCESS);
    }
    FinishCreateInFlightLocked(handle);
    *status = 0;
    return static_cast<HcommResult>(HCCL_SUCCESS);
  }

  HcommResult OnDestroy(ChannelHandle handle, const hixl_test::ChannelEndpointPairInfo *info) {
    const std::string pair_key = (info != nullptr) ? MakePairKey(info->local_ep, info->remote_ep) : "";
    std::function<void(const hixl_test::ChannelEndpointPairInfo &)> cb;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      FinishCreateInFlightLocked(handle);
      if (!pair_key.empty()) {
        ++pair_destroy_count_[pair_key];
        const size_t cur = ++pair_in_flight_[pair_key];
        pair_max_in_flight_[pair_key] = std::max(pair_max_in_flight_[pair_key], cur);
      }
      cb = on_destroy_enter_;
    }
    if (info != nullptr && cb) {
      cb(*info);
    }
    if (destroy_hold_.count() > 0) {
      std::this_thread::sleep_for(destroy_hold_);
    }
    if (!pair_key.empty()) {
      std::lock_guard<std::mutex> lock(mutex_);
      if (pair_in_flight_[pair_key] > 0U) {
        --pair_in_flight_[pair_key];
      }
    }
    return static_cast<HcommResult>(HCCL_SUCCESS);
  }

  size_t MaxConcurrentDirs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return max_dirs_;
  }

  size_t MaxInFlightForPair(const EndpointDesc &local_ep, const EndpointDesc &remote_ep) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = pair_max_in_flight_.find(MakePairKey(local_ep, remote_ep));
    return (it == pair_max_in_flight_.end()) ? 0U : it->second;
  }

  size_t CreateCountForPair(const EndpointDesc &local_ep, const EndpointDesc &remote_ep) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = pair_create_count_.find(MakePairKey(local_ep, remote_ep));
    return (it == pair_create_count_.end()) ? 0U : it->second;
  }

  size_t DestroyCountForPair(const EndpointDesc &local_ep, const EndpointDesc &remote_ep) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = pair_destroy_count_.find(MakePairKey(local_ep, remote_ep));
    return (it == pair_destroy_count_.end()) ? 0U : it->second;
  }

 private:
  struct Entry {
    std::set<ChannelHandle> handles;
    bool ready{false};
    std::chrono::steady_clock::time_point ready_at{};
  };

  void ResetParallelGateLocked() {
    both_dirs_seen_ = false;
    has_parallel_deadline_ = false;
    parallel_deadline_ = {};
  }

  void RecordPairCreateLocked(ChannelHandle handle, const std::string &pair_key) {
    handle_pair_key_[handle] = pair_key;
    ++pair_create_count_[pair_key];
    const size_t cur = ++pair_in_flight_[pair_key];
    pair_max_in_flight_[pair_key] = std::max(pair_max_in_flight_[pair_key], cur);
  }

  void RecordDirAndEntryLocked(ChannelHandle handle, const std::string &name, int32_t dir) {
    names_[handle] = name;
    dirs_[handle] = dir;
    auto &entry = channels_[name];
    entry.handles.insert(handle);
    if (dir >= 0) {
      active_[static_cast<size_t>(dir)].insert(handle);
      const size_t cur = static_cast<size_t>(!active_[0].empty()) + static_cast<size_t>(!active_[1].empty());
      max_dirs_ = std::max(max_dirs_, cur);
      if (require_parallel_dirs_ && !has_parallel_deadline_) {
        has_parallel_deadline_ = true;
        parallel_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(kWaitSyncTimeoutMs);
      }
      if (cur >= kExpectedParallelDirs) {
        both_dirs_seen_ = true;
      }
    }
    if (!entry.ready && entry.handles.size() >= kDualEndHandleCount) {
      entry.ready = true;
      entry.ready_at = std::chrono::steady_clock::now() + hold_;
    }
  }

  void FinishCreateInFlightLocked(ChannelHandle handle) {
    const auto dir_it = dirs_.find(handle);
    if (dir_it != dirs_.end() && dir_it->second >= 0) {
      active_[static_cast<size_t>(dir_it->second)].erase(handle);
    }
    const auto pair_it = handle_pair_key_.find(handle);
    if (pair_it != handle_pair_key_.end()) {
      if (pair_in_flight_[pair_it->second] > 0U) {
        --pair_in_flight_[pair_it->second];
      }
      handle_pair_key_.erase(pair_it);
    }
  }

  int32_t ClassifyDirection(const std::string &name) const {
    if (!prefix_first_.empty() && name.find(prefix_first_) == 0U) {
      return kDirFirst;
    }
    if (!prefix_second_.empty() && name.find(prefix_second_) == 0U) {
      return kDirSecond;
    }
    return kDirUnknown;
  }

  std::chrono::milliseconds hold_;
  std::chrono::milliseconds destroy_hold_{0};
  std::string prefix_first_;
  std::string prefix_second_;
  mutable std::mutex mutex_;
  bool require_parallel_dirs_{false};
  bool both_dirs_seen_{false};
  bool has_parallel_deadline_{false};
  std::chrono::steady_clock::time_point parallel_deadline_{};
  std::function<void(const hixl_test::ChannelEndpointPairInfo &)> on_destroy_enter_;
  std::map<ChannelHandle, std::string> names_;
  std::map<ChannelHandle, int32_t> dirs_;
  std::map<ChannelHandle, std::string> handle_pair_key_;
  std::map<std::string, Entry> channels_;
  std::array<std::set<ChannelHandle>, kDirectionCount> active_;
  std::map<std::string, size_t> pair_in_flight_;
  std::map<std::string, size_t> pair_max_in_flight_;
  std::map<std::string, size_t> pair_create_count_;
  std::map<std::string, size_t> pair_destroy_count_;
  size_t max_dirs_{0U};
};

class ScopedSimHooks {
 public:
  explicit ScopedSimHooks(DualEndHandshakeSim &sim) {
    hixl_test::SetChannelConnectHooks(
        [&sim](EndpointHandle ep, CommEngine eng, const HcommChannelDesc *desc, ChannelHandle handle) {
          return sim.OnCreate(ep, eng, desc, handle);
        },
        [&sim](ChannelHandle handle, int32_t *status) { return sim.OnGetStatus(handle, status); });
    hixl_test::SetChannelDestroyHook([&sim](ChannelHandle handle, const hixl_test::ChannelEndpointPairInfo *info) {
      return sim.OnDestroy(handle, info);
    });
  }
  ~ScopedSimHooks() noexcept {
    try {
      hixl_test::ResetChannelConnectHooks();
    } catch (const std::exception &) {
      // Destructor cleanup must not propagate exceptions.
    }
  }
  ScopedSimHooks(const ScopedSimHooks &) = delete;
  ScopedSimHooks &operator=(const ScopedSimHooks &) = delete;
  ScopedSimHooks(ScopedSimHooks &&) = delete;
  ScopedSimHooks &operator=(ScopedSimHooks &&) = delete;
};

class ScopedRawHooks {
 public:
  ScopedRawHooks(hixl_test::ChannelCreateHook create_hook, hixl_test::ChannelGetStatusHook status_hook,
                 hixl_test::ChannelDestroyHook destroy_hook) {
    hixl_test::SetChannelConnectHooks(std::move(create_hook), std::move(status_hook));
    hixl_test::SetChannelDestroyHook(std::move(destroy_hook));
  }
  ~ScopedRawHooks() noexcept {
    try {
      hixl_test::ResetChannelConnectHooks();
    } catch (const std::exception &) {
      // Destructor cleanup must not propagate exceptions.
    }
  }
  ScopedRawHooks(const ScopedRawHooks &) = delete;
  ScopedRawHooks &operator=(const ScopedRawHooks &) = delete;
  ScopedRawHooks(ScopedRawHooks &&) = delete;
  ScopedRawHooks &operator=(ScopedRawHooks &&) = delete;
};

class ScopedDestroyGate {
 public:
  ScopedDestroyGate(DualEndHandshakeSim &sim, const EndpointDesc &local_ep, const EndpointDesc &remote_ep)
      : sim_(sim), state_(std::make_shared<GateState>(MakePairKey(local_ep, remote_ep))) {
    auto state = state_;
    sim_.SetOnDestroyEnter([state](const hixl_test::ChannelEndpointPairInfo &info) {
      if (MakePairKey(info.local_ep, info.remote_ep) != state->target_key) {
        return;
      }
      state->entered.store(true, std::memory_order_release);
      (void)WaitUntil([state]() { return state->allow_exit.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs);
    });
  }
  ~ScopedDestroyGate() noexcept {
    Release();
  }
  ScopedDestroyGate(const ScopedDestroyGate &) = delete;
  ScopedDestroyGate &operator=(const ScopedDestroyGate &) = delete;
  ScopedDestroyGate(ScopedDestroyGate &&) = delete;
  ScopedDestroyGate &operator=(ScopedDestroyGate &&) = delete;

  bool WaitEntered() const {
    return WaitUntil([state = state_]() { return state->entered.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs);
  }

  void Release() noexcept {
    state_->allow_exit.store(true, std::memory_order_release);
    try {
      sim_.SetOnDestroyEnter(nullptr);
    } catch (const std::exception &) {
      // Destructor cleanup must not propagate exceptions.
    }
  }

 private:
  struct GateState {
    explicit GateState(std::string key) : target_key(std::move(key)) {}
    std::string target_key;
    std::atomic<bool> entered{false};
    std::atomic<bool> allow_exit{false};
  };

  DualEndHandshakeSim &sim_;
  std::shared_ptr<GateState> state_;
};

void RunTwoConnects(HixlCSClient &first_cli, HixlCSClient &second_cli, Status &first_ret, Status &second_ret) {
  std::atomic<bool> start_go{false};
  std::atomic<int32_t> ready_cnt{0};
  const auto worker = [&start_go, &ready_cnt](HixlCSClient &cli, Status &out) {
    ready_cnt.fetch_add(1, std::memory_order_release);
    while (!start_go.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    out = cli.Connect(kConnectTimeoutMs);
  };
  ScopedThread first_thread(worker, std::ref(first_cli), std::ref(first_ret));
  ScopedThread second_thread(worker, std::ref(second_cli), std::ref(second_ret));
  ScopeGuard release_go([&start_go]() { start_go.store(true, std::memory_order_release); });
  while (ready_cnt.load(std::memory_order_acquire) < kTwoWorkers) {
    std::this_thread::yield();
  }
  start_go.store(true, std::memory_order_release);
  first_thread.Join();
  second_thread.Join();
}

void RunBidirectionalRounds(const EndpointDesc &ep_a, const EndpointDesc &ep_b, int32_t rounds, size_t expected_dirs,
                            bool check_pair_in_flight) {
  const std::string addr_a = FormatCommAddr(ep_a.commAddr);
  const std::string addr_b = FormatCommAddr(ep_b.commAddr);
  const auto hold = (expected_dirs == kExpectedParallelDirs) ? kParallelHoldDuration : kSimHoldDuration;
  DualEndHandshakeSim sim(hold, addr_a + "_" + addr_b + "_", addr_b + "_" + addr_a + "_");
  sim.SetRequireParallelDirs(expected_dirs == kExpectedParallelDirs);
  const ScopedSimHooks hooks(sim);

  TestServer srv_a;
  TestServer srv_b;
  srv_a.Start(ep_a);
  srv_b.Start(ep_b);
  for (int32_t round_idx = 0; round_idx < rounds; ++round_idx) {
    sim.ResetRoundParallelGate();
    TestClient cli_ab;
    TestClient cli_ba;
    cli_ab.Init(ep_a, ep_b, srv_b.Port());
    cli_ba.Init(ep_b, ep_a, srv_a.Port());
    Status ret_ab = FAILED;
    Status ret_ba = FAILED;
    RunTwoConnects(cli_ab.Client(), cli_ba.Client(), ret_ab, ret_ba);
    ASSERT_EQ(ret_ab, SUCCESS) << "round=" << round_idx;
    ASSERT_EQ(ret_ba, SUCCESS) << "round=" << round_idx;
  }
  EXPECT_EQ(sim.MaxConcurrentDirs(), expected_dirs);
  if (check_pair_in_flight) {
    EXPECT_EQ(sim.MaxInFlightForPair(ep_a, ep_b), 1U);
    EXPECT_EQ(sim.MaxInFlightForPair(ep_b, ep_a), 1U);
  }
}

void ExpectSerializeConnect(const EndpointDesc &ep_desc, const GlobalConfig &cfg, bool expected) {
  const auto ep = Endpoint::Create(ep_desc, cfg);
  ASSERT_NE(ep, nullptr);
  EXPECT_EQ(ep->Capabilities().serialize_connect, expected);
}

void VerifyClientTeardownVsServerCreate(const EndpointDesc &ep_a, const EndpointDesc &ep_b, bool use_destroy) {
  DualEndHandshakeSim sim(kSimHoldDuration, "", "");
  const ScopedSimHooks hooks(sim);
  TestServer srv_a;
  TestServer srv_b;
  srv_a.Start(ep_a);
  srv_b.Start(ep_b);
  TestClient cli_ab;
  TestClient cli_ba;
  cli_ab.Init(ep_a, ep_b, srv_b.Port());
  cli_ba.Init(ep_b, ep_a, srv_a.Port());
  ASSERT_EQ(cli_ab.Client().Connect(kConnectTimeoutMs), SUCCESS);

  ScopedDestroyGate gate(sim, ep_a, ep_b);
  const size_t creates_before = sim.CreateCountForPair(ep_a, ep_b);
  Status teardown_ret = FAILED;
  ScopedThread teardown_thread([&cli_ab, &teardown_ret, use_destroy]() {
    teardown_ret = use_destroy ? cli_ab.Client().Destroy() : cli_ab.Client().Disconnect();
  });
  Status conn_ret = FAILED;
  ScopedThread conn_thread;
  ScopeGuard release_gate([&gate]() { gate.Release(); });
  ASSERT_TRUE(gate.WaitEntered());
  conn_thread = ScopedThread([&cli_ba, &conn_ret]() { conn_ret = cli_ba.Client().Connect(kConnectTimeoutMs); });
  ASSERT_TRUE(WaitUntil([&srv_a]() { return srv_a.CreatingChannelCount() == 1U; }, kWaitSyncTimeoutMs));
  std::this_thread::sleep_for(kBackoffObserveHold);
  EXPECT_EQ(sim.CreateCountForPair(ep_a, ep_b), creates_before);

  gate.Release();
  teardown_thread.Join();
  conn_thread.Join();
  EXPECT_EQ(teardown_ret, SUCCESS);
  EXPECT_EQ(conn_ret, SUCCESS);
  EXPECT_EQ(sim.MaxInFlightForPair(ep_a, ep_b), 1U);
  EXPECT_EQ(sim.CreateCountForPair(ep_a, ep_b), creates_before + 1U);
}

void RecordFirstError(Status &first_err, Status candidate) {
  if (first_err == SUCCESS && candidate != SUCCESS) {
    first_err = candidate;
  }
}

void AppendOrder(std::mutex &mu, std::vector<int32_t> &order, int32_t tag) {
  std::lock_guard<std::mutex> lock(mu);
  order.push_back(tag);
}

std::function<bool()> MakeWaitSignalCallback(std::atomic<bool> &entered) {
  return [&entered]() {
    entered.store(true, std::memory_order_release);
    return false;
  };
}

void RunChurnWorker(const EndpointDesc &local_ep, const EndpointDesc &remote_ep, uint32_t srv_port,
                    std::atomic<int32_t> &ready_cnt, std::atomic<bool> &go, Status &first_err) {
  TestClient reused_cli;
  reused_cli.Init(local_ep, remote_ep, srv_port);
  ready_cnt.fetch_add(1, std::memory_order_release);
  while (!go.load(std::memory_order_acquire)) {
    std::this_thread::yield();
  }
  for (int32_t idx = 0; idx < kChurnRounds; ++idx) {
    if ((idx % 2) == 0) {
      RecordFirstError(first_err, reused_cli.Client().Connect(kConnectTimeoutMs));
      RecordFirstError(first_err, reused_cli.Client().Disconnect());
    } else {
      TestClient temp_cli;
      temp_cli.Init(local_ep, remote_ep, srv_port);
      RecordFirstError(first_err, temp_cli.Client().Connect(kConnectTimeoutMs));
      RecordFirstError(first_err, temp_cli.Client().Destroy());
    }
  }
}

void VerifyClientRollbackCase(const EndpointDesc &ep_a, const EndpointDesc &ep_b,
                              hixl_test::ChannelCreateHook create_hook, hixl_test::ChannelGetStatusHook status_hook) {
  auto client_destroys = std::make_shared<std::atomic<uint32_t>>(0U);
  {
    const ScopedRawHooks hooks(std::move(create_hook), std::move(status_hook),
                               [client_destroys](ChannelHandle, const hixl_test::ChannelEndpointPairInfo *info) {
                                 if (info != nullptr && info->role == HCOMM_SOCKET_ROLE_CLIENT) {
                                   client_destroys->fetch_add(1U, std::memory_order_relaxed);
                                 }
                                 return static_cast<HcommResult>(HCCL_SUCCESS);
                               });
    TestServer srv_b;
    srv_b.Start(ep_b);
    TestClient cli;
    cli.Init(ep_a, ep_b, srv_b.Port());
    EXPECT_NE(cli.Client().Connect(kConnectTimeoutMs), SUCCESS);
    EXPECT_EQ(client_destroys->load(std::memory_order_relaxed), 1U);
  }
  EndpointPairLease probe;
  EXPECT_TRUE(EndpointPairLockManager::Instance().TryAcquire(ep_a, ep_b, false, probe));
  probe.Release();
}
}  // namespace

TEST(EndpointPairLockUt, SerializeConnectOnlyForUbHcomm) {
  const GlobalConfig cfg;
  for (CommProtocol proto : {COMM_PROTOCOL_UBC_CTP, COMM_PROTOCOL_UBC_TP, COMM_PROTOCOL_UBG}) {
    ExpectSerializeConnect(MakeUbEidEp(kTagCap, proto, ENDPOINT_LOC_TYPE_DEVICE), cfg, true);
  }
  ExpectSerializeConnect(MakeIpv4Ep(COMM_PROTOCOL_UBOE, ENDPOINT_LOC_TYPE_DEVICE, "10.0.0.1"), cfg, true);
  ExpectSerializeConnect(MakeIpv4Ep(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_DEVICE, "10.0.0.1"), cfg, false);
  ExpectSerializeConnect(MakeIdEp(COMM_PROTOCOL_HCCS, kDefaultDeviceId), cfg, false);
  ExpectSerializeConnect(MakeIdEp(COMM_PROTOCOL_UB_MEM, kDefaultDeviceId), cfg, false);
}

TEST(EndpointPairLockUt, KeyCanonicalizationPriorityAndSelfConnect) {
  const EndpointDesc ep_a = MakeUbEidEp(kTagPrioA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  EndpointDesc ep_a_host = MakeUbEidEp(kTagPrioA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  ep_a_host.commAddr.type = COMM_ADDR_TYPE_RESERVED;
  const EndpointDesc ep_b = MakeUbEidEp(kTagPrioB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  const EndpointDesc ipv6_lo = MakeIpv6Ep(COMM_PROTOCOL_UBOE, ENDPOINT_LOC_TYPE_DEVICE, "fd00::1");
  const EndpointDesc ipv6_hi = MakeIpv6Ep(COMM_PROTOCOL_UBOE, ENDPOINT_LOC_TYPE_DEVICE, "fd00::2");
  const EndpointDesc id_lo = MakeIdEp(COMM_PROTOCOL_HCCS, kDefaultDeviceId);
  const EndpointDesc id_hi = MakeIdEp(COMM_PROTOCOL_HCCS, kAltDeviceId);
  const auto &mgr = EndpointPairLockManager::Instance();

  EXPECT_TRUE(EndpointPairLockManager::IsHighPriorityDirection(ep_a, ep_b));
  EXPECT_FALSE(EndpointPairLockManager::IsHighPriorityDirection(ep_b, ep_a));
  EXPECT_FALSE(EndpointPairLockManager::IsHighPriorityDirection(ep_a, ep_a_host));
  EXPECT_TRUE(EndpointPairLockManager::IsHighPriorityDirection(ipv6_lo, ipv6_hi));
  EXPECT_TRUE(EndpointPairLockManager::IsHighPriorityDirection(id_lo, id_hi));

  EndpointPairLease lease_first;
  EndpointPairLease lease_second;
  ASSERT_EQ(mgr.Acquire(ep_a, ep_b, PairAcquireOptions{true, kShortTimeoutMs, {}}, lease_first), SUCCESS);
  EXPECT_FALSE(mgr.TryAcquire(ep_a_host, ep_b, false, lease_second));
  lease_first.Release();
  EXPECT_TRUE(mgr.TryAcquire(ep_a_host, ep_b, false, lease_second));
  lease_second.Release();

  EndpointPairLease self_lease;
  EndpointPairLease self_probe;
  EXPECT_EQ(mgr.Acquire(ep_a, ep_a_host, PairAcquireOptions{true, kShortTimeoutMs, {}}, self_lease), SUCCESS);
  EXPECT_TRUE(mgr.TryAcquire(ep_a, ep_a_host, false, self_probe));
  EXPECT_EQ(mgr.AcquireForTeardown(ep_a, ep_a_host, self_lease), SUCCESS);
  EXPECT_TRUE(mgr.TryAcquire(ep_a, ep_a_host, false, self_probe));
}

TEST(EndpointPairLockUt, HighPriorityPreemptsLowPriorityWaiter) {
  const auto &mgr = EndpointPairLockManager::Instance();
  const EndpointDesc ep_a = MakeUbEidEp(kTagPreemptA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  const EndpointDesc ep_b = MakeUbEidEp(kTagPreemptB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  EndpointPairLease holder;
  ASSERT_EQ(mgr.Acquire(ep_a, ep_b, PairAcquireOptions{false, kShortTimeoutMs, {}}, holder), SUCCESS);

  std::mutex order_mu;
  std::vector<int32_t> order;
  std::atomic<bool> low_waiting{false};
  std::atomic<bool> high_waiting{false};
  Status low_ret = FAILED;
  Status high_ret = FAILED;
  ScopedThread low_thr([&]() {
    EndpointPairLease lease;
    low_ret = mgr.Acquire(ep_a, ep_b, PairAcquireOptions{false, kConnectTimeoutMs, MakeWaitSignalCallback(low_waiting)},
                          lease);
    AppendOrder(order_mu, order, kDirFirst);
  });
  ScopedThread high_thr;
  ScopeGuard release_holder([&holder]() { holder.Release(); });
  ASSERT_TRUE(WaitUntil([&]() { return low_waiting.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs));
  high_thr = ScopedThread([&]() {
    EndpointPairLease lease;
    high_ret = mgr.Acquire(ep_a, ep_b,
                           PairAcquireOptions{true, kConnectTimeoutMs, MakeWaitSignalCallback(high_waiting)}, lease);
    AppendOrder(order_mu, order, kDirSecond);
  });
  ASSERT_TRUE(WaitUntil([&]() { return high_waiting.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs));
  holder.Release();
  low_thr.Join();
  high_thr.Join();
  ASSERT_EQ(low_ret, SUCCESS);
  ASSERT_EQ(high_ret, SUCCESS);
  ASSERT_EQ(order.size(), 2U);
  EXPECT_EQ(order[0], kDirSecond);
  EXPECT_EQ(order[1], kDirFirst);
}

TEST(EndpointPairLockUt, AcquireTimeoutAndAbortCallback) {
  const auto &mgr = EndpointPairLockManager::Instance();
  const EndpointDesc ep_a = MakeUbEidEp(kTagUnitTimeoutA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  const EndpointDesc ep_b = MakeUbEidEp(kTagUnitTimeoutB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  EndpointPairLease holder;
  ASSERT_EQ(mgr.Acquire(ep_a, ep_b, PairAcquireOptions{false, kShortTimeoutMs, {}}, holder), SUCCESS);

  EndpointPairLease timeout_lease;
  EXPECT_EQ(mgr.Acquire(ep_a, ep_b, PairAcquireOptions{true, kTinyTimeoutMs, {}}, timeout_lease), TIMEOUT);

  std::atomic<bool> entered_wait{false};
  std::atomic<bool> abort_flag{false};
  Status abort_ret = SUCCESS;
  ScopedThread abort_thr([&]() {
    EndpointPairLease lease;
    auto should_abort = [&entered_wait, &abort_flag]() {
      entered_wait.store(true, std::memory_order_release);
      return abort_flag.load(std::memory_order_acquire);
    };
    abort_ret = mgr.Acquire(ep_a, ep_b, PairAcquireOptions{true, kLongTimeoutMs, should_abort}, lease);
  });
  ScopeGuard unblock([&abort_flag, &holder]() {
    abort_flag.store(true, std::memory_order_release);
    holder.Release();
  });
  ASSERT_TRUE(WaitUntil([&]() { return entered_wait.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs));
  abort_flag.store(true, std::memory_order_release);
  abort_thr.Join();
  EXPECT_EQ(abort_ret, FAILED);
  holder.Release();
  EndpointPairLease probe;
  EXPECT_TRUE(mgr.TryAcquire(ep_a, ep_b, false, probe));
}

TEST(EndpointPairLockUt, ReleaseAndWaitBackoffWaitsEvenForHighPriorityHolder) {
  const auto &mgr = EndpointPairLockManager::Instance();
  const EndpointDesc ep_a = MakeUbEidEp(kTagHpBackoffA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  const EndpointDesc ep_b = MakeUbEidEp(kTagHpBackoffB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  EndpointPairLease high_lease;
  ASSERT_EQ(mgr.Acquire(ep_a, ep_b, PairAcquireOptions{true, kShortTimeoutMs, {}}, high_lease), SUCCESS);

  const auto start = std::chrono::steady_clock::now();
  const auto deadline = start + std::chrono::milliseconds(kShortTimeoutMs);
  high_lease.ReleaseAndWaitBackoff(kHighPrioBackoffMs, deadline);
  const auto elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  EXPECT_GE(elapsed_ms, kMinObservedBackoffMs);

  EndpointPairLease probe;
  EXPECT_TRUE(mgr.TryAcquire(ep_a, ep_b, false, probe));
}

TEST(EndpointPairLockUt, AcquireForTeardownPreemptsLowPrioAndWaitsUntilRelease) {
  const auto &mgr = EndpointPairLockManager::Instance();
  const EndpointDesc ep_a = MakeUbEidEp(kTagTeardownA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  const EndpointDesc ep_b = MakeUbEidEp(kTagTeardownB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  EndpointPairLease holder;
  ASSERT_EQ(mgr.Acquire(ep_a, ep_b, PairAcquireOptions{false, kShortTimeoutMs, {}}, holder), SUCCESS);

  std::mutex order_mu;
  std::vector<int32_t> order;
  std::atomic<bool> low_waiting{false};
  std::atomic<bool> teardown_started{false};
  std::atomic<bool> teardown_acquired{false};
  std::atomic<bool> release_teardown{false};
  Status low_ret = FAILED;
  Status teardown_ret = FAILED;
  ScopedThread low_thr([&]() {
    EndpointPairLease lease;
    low_ret = mgr.Acquire(ep_a, ep_b, PairAcquireOptions{false, kConnectTimeoutMs, MakeWaitSignalCallback(low_waiting)},
                          lease);
    AppendOrder(order_mu, order, kDirFirst);
  });
  ScopedThread teardown_thr;
  ScopeGuard unblock([&]() {
    holder.Release();
    release_teardown.store(true, std::memory_order_release);
  });
  ASSERT_TRUE(WaitUntil([&]() { return low_waiting.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs));
  teardown_thr = ScopedThread([&]() {
    EndpointPairLease lease;
    teardown_started.store(true, std::memory_order_release);
    teardown_ret = mgr.AcquireForTeardown(ep_a, ep_b, lease);
    AppendOrder(order_mu, order, kDirSecond);
    teardown_acquired.store(true, std::memory_order_release);
    (void)WaitUntil([&]() { return release_teardown.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs);
  });
  ASSERT_TRUE(WaitUntil([&]() { return teardown_started.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs));
  std::this_thread::sleep_for(kBackoffObserveHold);
  EXPECT_FALSE(teardown_acquired.load(std::memory_order_acquire));
  holder.Release();
  ASSERT_TRUE(WaitUntil([&]() { return teardown_acquired.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs));
  release_teardown.store(true, std::memory_order_release);
  teardown_thr.Join();
  low_thr.Join();
  EXPECT_EQ(teardown_ret, SUCCESS);
  EXPECT_EQ(low_ret, SUCCESS);
  ASSERT_EQ(order.size(), 2U);
  EXPECT_EQ(order[0], kDirSecond);
  EXPECT_EQ(order[1], kDirFirst);
}

TEST(EndpointPairLockUt, AcquireForTeardownIsReentrantOnOwningThread) {
  const auto &mgr = EndpointPairLockManager::Instance();
  const EndpointDesc ep_a = MakeUbEidEp(kTagReentrantA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  const EndpointDesc ep_b = MakeUbEidEp(kTagReentrantB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  EndpointPairLease outer_lease;
  ASSERT_EQ(mgr.Acquire(ep_a, ep_b, PairAcquireOptions{false, kShortTimeoutMs, {}}, outer_lease), SUCCESS);

  EndpointPairLease inner_lease;
  ASSERT_EQ(mgr.AcquireForTeardown(ep_a, ep_b, inner_lease), SUCCESS);

  std::atomic<bool> contender_waiting{false};
  std::atomic<bool> contender_acquired{false};
  Status contender_ret = FAILED;
  ScopedThread contender([&]() {
    EndpointPairLease lease;
    contender_ret = mgr.Acquire(
        ep_a, ep_b, PairAcquireOptions{true, kConnectTimeoutMs, MakeWaitSignalCallback(contender_waiting)}, lease);
    contender_acquired.store(contender_ret == SUCCESS, std::memory_order_release);
  });
  ScopeGuard release_all([&]() {
    inner_lease.Release();
    outer_lease.Release();
  });
  ASSERT_TRUE(WaitUntil([&]() { return contender_waiting.load(std::memory_order_acquire); }, kWaitSyncTimeoutMs));

  inner_lease.Release();
  EndpointPairLease probe;
  EXPECT_FALSE(mgr.TryAcquire(ep_a, ep_b, true, probe));
  EXPECT_FALSE(contender_acquired.load(std::memory_order_acquire));

  outer_lease.Release();
  contender.Join();
  EXPECT_EQ(contender_ret, SUCCESS);
  EXPECT_TRUE(contender_acquired.load(std::memory_order_acquire));
}

TEST(EndpointPairLockUt, BidirectionalUbSerializesAndRoceBypassesLock) {
  RunBidirectionalRounds(MakeUbEidEp(kTagBidirA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST),
                         MakeUbEidEp(kTagBidirB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST), kUbBidirRounds,
                         kExpectedSerializedDirs, true);
  const EndpointDesc roce_a = MakeIpv4Ep(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_HOST, "10.20.0.1");
  const EndpointDesc roce_b = MakeIpv4Ep(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_HOST, "10.20.0.2");
  const auto &mgr = EndpointPairLockManager::Instance();
  EndpointPairLease hold_ab;
  EndpointPairLease hold_ba;
  ASSERT_EQ(mgr.Acquire(roce_a, roce_b, PairAcquireOptions{true, kShortTimeoutMs, {}}, hold_ab), SUCCESS);
  ASSERT_EQ(mgr.Acquire(roce_b, roce_a, PairAcquireOptions{true, kShortTimeoutMs, {}}, hold_ba), SUCCESS);
  RunBidirectionalRounds(roce_a, roce_b, kRoceBidirRounds, kExpectedParallelDirs, false);
}

TEST(EndpointPairLockUt, DistinctUbPairsConnectInParallel) {
  const EndpointDesc ep_a = MakeUbEidEp(kTagParA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagParB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_c = MakeUbEidEp(kTagParC, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_d = MakeUbEidEp(kTagParD, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  DualEndHandshakeSim sim(kParallelHoldDuration,
                          FormatCommAddr(ep_a.commAddr) + "_" + FormatCommAddr(ep_b.commAddr) + "_",
                          FormatCommAddr(ep_c.commAddr) + "_" + FormatCommAddr(ep_d.commAddr) + "_");
  sim.SetRequireParallelDirs(true);
  const ScopedSimHooks hooks(sim);

  TestServer srv_b;
  TestServer srv_d;
  srv_b.Start(ep_b);
  srv_d.Start(ep_d);
  TestClient cli_ab;
  TestClient cli_cd;
  cli_ab.Init(ep_a, ep_b, srv_b.Port());
  cli_cd.Init(ep_c, ep_d, srv_d.Port());
  Status ret_ab = FAILED;
  Status ret_cd = FAILED;
  RunTwoConnects(cli_ab.Client(), cli_cd.Client(), ret_ab, ret_cd);
  ASSERT_EQ(ret_ab, SUCCESS);
  ASSERT_EQ(ret_cd, SUCCESS);
  EXPECT_EQ(sim.MaxConcurrentDirs(), kExpectedParallelDirs);
}

TEST(EndpointPairLockUt, ConcurrentClientConnectAndServerDestroyChannelSerialize) {
  const EndpointDesc ep_a = MakeUbEidEp(kTagSrvDestroyA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagSrvDestroyB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  DualEndHandshakeSim sim(kSimHoldDuration, "", "");
  const ScopedSimHooks hooks(sim);
  TestServer srv_a;
  TestServer srv_b;
  srv_a.Start(ep_a);
  srv_b.Start(ep_b);
  TestClient cli_ba;
  TestClient cli_ab;
  cli_ba.Init(ep_b, ep_a, srv_a.Port());
  cli_ab.Init(ep_a, ep_b, srv_b.Port());
  ASSERT_EQ(cli_ba.Client().Connect(kConnectTimeoutMs), SUCCESS);

  ScopedDestroyGate gate(sim, ep_a, ep_b);
  const size_t creates_before = sim.CreateCountForPair(ep_a, ep_b);
  ASSERT_EQ(cli_ba.Client().Disconnect(), SUCCESS);
  ASSERT_TRUE(gate.WaitEntered());

  Status ret_ab = FAILED;
  ScopedThread conn_thread([&cli_ab, &ret_ab]() { ret_ab = cli_ab.Client().Connect(kConnectTimeoutMs); });
  ScopeGuard release_gate([&gate]() { gate.Release(); });
  std::this_thread::sleep_for(kBackoffObserveHold);
  EXPECT_EQ(sim.CreateCountForPair(ep_a, ep_b), creates_before);

  gate.Release();
  conn_thread.Join();
  EXPECT_EQ(ret_ab, SUCCESS);
  EXPECT_EQ(sim.MaxInFlightForPair(ep_a, ep_b), 1U);
  EXPECT_GE(sim.DestroyCountForPair(ep_a, ep_b), 1U);
  EXPECT_EQ(sim.CreateCountForPair(ep_a, ep_b), creates_before + 1U);
}

TEST(EndpointPairLockUt, ConcurrentClientDisconnectAndServerCreateChannelSerialize) {
  const EndpointDesc ep_a = MakeUbEidEp(kTagCliDiscA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagCliDiscB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  VerifyClientTeardownVsServerCreate(ep_a, ep_b, false);
}

TEST(EndpointPairLockUt, ConcurrentClientDestroyWithoutDisconnectAndServerCreateSerialize) {
  const EndpointDesc ep_a = MakeUbEidEp(kTagCliDestroyA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagCliDestroyB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  VerifyClientTeardownVsServerCreate(ep_a, ep_b, true);
}

TEST(EndpointPairLockUt, ServerFinalizeSerializesAgainstConcurrentClientConnect) {
  const EndpointDesc ep_a = MakeUbEidEp(kTagFinalizeA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagFinalizeB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  DualEndHandshakeSim sim(kSimHoldDuration, "", "");
  const ScopedSimHooks hooks(sim);
  TestServer srv_a;
  TestServer srv_b;
  srv_a.Start(ep_a);
  srv_b.Start(ep_b);
  TestClient cli_ba;
  TestClient cli_ab;
  cli_ba.Init(ep_b, ep_a, srv_a.Port());
  cli_ab.Init(ep_a, ep_b, srv_b.Port());
  ASSERT_EQ(cli_ba.Client().Connect(kConnectTimeoutMs), SUCCESS);

  ScopedDestroyGate gate(sim, ep_a, ep_b);
  const size_t creates_before = sim.CreateCountForPair(ep_a, ep_b);
  ScopedThread finalize_thr([&srv_a]() { srv_a.Stop(); });
  Status ret_ab = FAILED;
  ScopedThread conn_thr;
  ScopeGuard release_gate([&gate]() { gate.Release(); });
  ASSERT_TRUE(gate.WaitEntered());
  conn_thr = ScopedThread([&cli_ab, &ret_ab]() { ret_ab = cli_ab.Client().Connect(kConnectTimeoutMs); });
  std::this_thread::sleep_for(kBackoffObserveHold);
  EXPECT_EQ(sim.CreateCountForPair(ep_a, ep_b), creates_before);

  gate.Release();
  finalize_thr.Join();
  conn_thr.Join();
  EXPECT_EQ(ret_ab, SUCCESS);
  EXPECT_EQ(sim.MaxInFlightForPair(ep_a, ep_b), 1U);
  EXPECT_GE(sim.DestroyCountForPair(ep_a, ep_b), 1U);
  EXPECT_EQ(sim.CreateCountForPair(ep_a, ep_b), creates_before + 1U);
}

TEST(EndpointPairLockUt, ClientConnectFailureRollbackHasNoSelfDeadlock) {
  const EndpointDesc ep_a = MakeUbEidEp(kTagRollbackA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagRollbackB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  VerifyClientRollbackCase(ep_a, ep_b, nullptr, [](ChannelHandle, int32_t *status) {
    *status = -1;
    return static_cast<HcommResult>(HCCL_SUCCESS);
  });

  const EndpointDesc ep_resp_a = MakeUbEidEp(kTagRollbackRespA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_resp_b = MakeUbEidEp(kTagRollbackRespB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  VerifyClientRollbackCase(
      ep_resp_a, ep_resp_b,
      [](EndpointHandle, CommEngine, const HcommChannelDesc *desc, ChannelHandle) {
        const bool is_server = (desc != nullptr && desc->role == HCOMM_SOCKET_ROLE_SERVER);
        return static_cast<HcommResult>(is_server ? HCCL_E_INTERNAL : HCCL_SUCCESS);
      },
      [](ChannelHandle, int32_t *status) {
        *status = 0;
        return static_cast<HcommResult>(HCCL_SUCCESS);
      });
}

TEST(EndpointPairLockUt, LowPrioBackoffRetriesToSuccessAndTimeout) {
  const auto &mgr = EndpointPairLockManager::Instance();
  const EndpointDesc ep_a = MakeUbEidEp(kTagBackoffA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagBackoffB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  ASSERT_FALSE(EndpointPairLockManager::IsHighPriorityDirection(ep_b, ep_a));
  TestServer srv_a;
  srv_a.Start(ep_a);

  EndpointPairLease hold_a;
  ASSERT_EQ(mgr.Acquire(ep_a, ep_b, PairAcquireOptions{true, kShortTimeoutMs, {}}, hold_a), SUCCESS);
  TestClient cli_retry;
  cli_retry.Init(ep_b, ep_a, srv_a.Port());
  std::atomic<bool> retry_done{false};
  Status retry_ret = FAILED;
  ScopedThread retry_thr([&]() {
    retry_ret = cli_retry.Client().Connect(kConnectTimeoutMs);
    retry_done.store(true, std::memory_order_release);
  });
  ScopeGuard release_hold([&hold_a]() { hold_a.Release(); });
  std::this_thread::sleep_for(kBackoffObserveHold);
  EXPECT_FALSE(retry_done.load(std::memory_order_acquire));
  hold_a.Release();
  retry_thr.Join();
  EXPECT_EQ(retry_ret, SUCCESS);

  ASSERT_EQ(mgr.Acquire(ep_a, ep_b, PairAcquireOptions{true, kShortTimeoutMs, {}}, hold_a), SUCCESS);
  TestClient cli_timeout;
  cli_timeout.Init(ep_b, ep_a, srv_a.Port());
  EXPECT_EQ(cli_timeout.Client().Connect(kTinyTimeoutMs), TIMEOUT);
  hold_a.Release();
}

TEST(EndpointPairLockUt, UboeIpv4BidirectionalSerializesAndSeparatesProtocols) {
  const auto &mgr = EndpointPairLockManager::Instance();
  const EndpointDesc uboe_a = MakeIpv4Ep(COMM_PROTOCOL_UBOE, ENDPOINT_LOC_TYPE_HOST, "10.30.0.1");
  const EndpointDesc uboe_b = MakeIpv4Ep(COMM_PROTOCOL_UBOE, ENDPOINT_LOC_TYPE_HOST, "10.30.0.2");
  const EndpointDesc roce_a = MakeIpv4Ep(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_HOST, "10.30.0.1");
  const EndpointDesc roce_b = MakeIpv4Ep(COMM_PROTOCOL_ROCE, ENDPOINT_LOC_TYPE_HOST, "10.30.0.2");
  const EndpointDesc ctp_a = MakeUbEidEp(kTagProtoSepA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  const EndpointDesc ctp_b = MakeUbEidEp(kTagProtoSepB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_DEVICE);
  const EndpointDesc tp_a = MakeUbEidEp(kTagProtoSepA, COMM_PROTOCOL_UBC_TP, ENDPOINT_LOC_TYPE_DEVICE);
  const EndpointDesc tp_b = MakeUbEidEp(kTagProtoSepB, COMM_PROTOCOL_UBC_TP, ENDPOINT_LOC_TYPE_DEVICE);

  EndpointPairLease uboe_lease;
  EndpointPairLease roce_lease;
  ASSERT_EQ(mgr.Acquire(uboe_a, uboe_b, PairAcquireOptions{true, kShortTimeoutMs, {}}, uboe_lease), SUCCESS);
  EXPECT_TRUE(mgr.TryAcquire(roce_a, roce_b, true, roce_lease));
  uboe_lease.Release();
  roce_lease.Release();

  EndpointPairLease ctp_lease;
  EndpointPairLease tp_lease;
  ASSERT_EQ(mgr.Acquire(ctp_a, ctp_b, PairAcquireOptions{true, kShortTimeoutMs, {}}, ctp_lease), SUCCESS);
  EXPECT_TRUE(mgr.TryAcquire(tp_a, tp_b, true, tp_lease));
  ctp_lease.Release();
  tp_lease.Release();

  RunBidirectionalRounds(uboe_a, uboe_b, kUboeBidirRounds, kExpectedSerializedDirs, true);
}

TEST(EndpointPairLockUt, BidirectionalConnectDisconnectChurnStress) {
  const EndpointDesc ep_a = MakeUbEidEp(kTagChurnA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagChurnB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  DualEndHandshakeSim sim(kChurnConnectHold, "", "");
  sim.SetDestroyHold(kChurnDestroyHold);
  const ScopedSimHooks hooks(sim);

  TestServer srv_a;
  TestServer srv_b;
  srv_a.Start(ep_a);
  srv_b.Start(ep_b);

  std::atomic<int32_t> ready_cnt{0};
  std::atomic<bool> go{false};
  Status err_ab = SUCCESS;
  Status err_ba = SUCCESS;
  ScopedThread t_ab(RunChurnWorker, std::cref(ep_a), std::cref(ep_b), srv_b.Port(), std::ref(ready_cnt), std::ref(go),
                    std::ref(err_ab));
  ScopedThread t_ba(RunChurnWorker, std::cref(ep_b), std::cref(ep_a), srv_a.Port(), std::ref(ready_cnt), std::ref(go),
                    std::ref(err_ba));
  ScopeGuard release_go([&go]() { go.store(true, std::memory_order_release); });
  ASSERT_TRUE(
      WaitUntil([&]() { return ready_cnt.load(std::memory_order_acquire) >= kTwoWorkers; }, kWaitSyncTimeoutMs));
  go.store(true, std::memory_order_release);
  t_ab.Join();
  t_ba.Join();

  EXPECT_EQ(err_ab, SUCCESS);
  EXPECT_EQ(err_ba, SUCCESS);
  EXPECT_EQ(sim.MaxInFlightForPair(ep_a, ep_b), 1U);
  EXPECT_EQ(sim.MaxInFlightForPair(ep_b, ep_a), 1U);
  EXPECT_GE(sim.DestroyCountForPair(ep_a, ep_b), static_cast<size_t>(kChurnRounds));
  EXPECT_GE(sim.DestroyCountForPair(ep_b, ep_a), static_cast<size_t>(kChurnRounds));
}

TEST(EndpointPairLockUt, TimeoutAndServerFinalizeAbort) {
  const auto &mgr = EndpointPairLockManager::Instance();
  const EndpointDesc ep_to_a = MakeUbEidEp(kTagTimeoutA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_to_b = MakeUbEidEp(kTagTimeoutB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  EndpointPairLease hold_to;
  ASSERT_EQ(mgr.Acquire(ep_to_b, ep_to_a, PairAcquireOptions{false, kShortTimeoutMs, {}}, hold_to), SUCCESS);
  TestServer srv_to;
  srv_to.Start(ep_to_b);
  TestClient cli_timeout;
  cli_timeout.Init(ep_to_a, ep_to_b, srv_to.Port());
  EXPECT_EQ(cli_timeout.Client().Connect(kTinyTimeoutMs), TIMEOUT);

  const EndpointDesc ep_a = MakeUbEidEp(kTagAbortA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagAbortB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  EndpointPairLease hold_b;
  ASSERT_EQ(mgr.Acquire(ep_b, ep_a, PairAcquireOptions{false, kShortTimeoutMs, {}}, hold_b), SUCCESS);
  TestServer srv_b;
  srv_b.Start(ep_b);
  TestClient cli_abort;
  cli_abort.Init(ep_a, ep_b, srv_b.Port());
  Status abort_ret = SUCCESS;
  ScopedThread worker([&abort_ret, &cli_abort]() { abort_ret = cli_abort.Client().Connect(kLongTimeoutMs); });
  ScopeGuard unblock([&hold_b, &srv_b]() {
    hold_b.Release();
    srv_b.Stop();
  });
  ASSERT_TRUE(WaitUntil([&srv_b]() { return srv_b.CreatingChannelCount() == 1U; }, kWaitSyncTimeoutMs));

  const auto start_time = std::chrono::steady_clock::now();
  srv_b.Stop();
  worker.Join();
  const auto elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_time).count();
  EXPECT_LT(elapsed_ms, kMaxPromptAbortMs);
  EXPECT_NE(abort_ret, SUCCESS);
  hold_b.Release();
  EndpointPairLease probe;
  EXPECT_TRUE(mgr.TryAcquire(ep_b, ep_a, false, probe));
}

TEST(EndpointPairLockUt, ClientDisconnectAbortsServerPairLockWait) {
  const auto &mgr = EndpointPairLockManager::Instance();
  const EndpointDesc ep_a = MakeUbEidEp(kTagDiscA, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  const EndpointDesc ep_b = MakeUbEidEp(kTagDiscB, COMM_PROTOCOL_UBC_CTP, ENDPOINT_LOC_TYPE_HOST);
  EndpointPairLease hold_b;
  ASSERT_EQ(mgr.Acquire(ep_b, ep_a, PairAcquireOptions{false, kShortTimeoutMs, {}}, hold_b), SUCCESS);

  TestServer srv_b;
  srv_b.Start(ep_b);
  auto conn = std::make_shared<CtrlMsgPlugin>();
  ASSERT_EQ(conn->Initialize(), SUCCESS);
  ASSERT_EQ(conn->Connect("127.0.0.1", srv_b.Port(), kCtrlConnectTimeoutMs), SUCCESS);
  ASSERT_EQ(ConnMsgHandler::SendMatchEndpointRequest(conn, ep_b), SUCCESS);
  uint64_t remote_ep_handle = 0UL;
  uint32_t remote_listen_port = 0U;
  uint64_t channel_index = 0UL;
  ASSERT_EQ(ConnMsgHandler::RecvMatchEndpointResponse(conn, remote_ep_handle, remote_listen_port, channel_index,
                                                      kConnectTimeoutMs),
            SUCCESS);
  const CreateChannelReq req{ep_a, remote_ep_handle, 0U, 0U, 0U, 0U, channel_index, kQosUnset, kLongTimeoutMs};
  ASSERT_EQ(ConnMsgHandler::SendCreateChannelRequest(conn, req), SUCCESS);
  ASSERT_TRUE(WaitUntil([&srv_b]() { return srv_b.CreatingChannelCount() == 1U; }, kWaitSyncTimeoutMs));

  const auto start_time = std::chrono::steady_clock::now();
  ASSERT_EQ(conn->Close(), SUCCESS);
  EXPECT_TRUE(
      WaitUntil([&srv_b]() { return srv_b.CreatingChannelCount() == 0U; }, static_cast<uint32_t>(kMaxPromptAbortMs)));
  const auto elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_time).count();
  EXPECT_LT(elapsed_ms, kMaxPromptAbortMs);
}

}  // namespace hixl
