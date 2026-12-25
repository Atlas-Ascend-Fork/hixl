/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <queue>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "common/hixl_inner_types.h"
#include "engine/routing/routing_client_transport.h"
#include "engine/routing/endpoint_matcher.h"

namespace hixl {
namespace {
constexpr uint32_t kTimeoutMs = 1000U;

EndpointConfig MakeEp(const char *protocol, const char *comm_id) {
  EndpointConfig ep{};
  ep.protocol = protocol;
  ep.comm_id = comm_id;
  ep.placement = kPlacementDevice;
  ep.net_instance_id = "sp-ut";
  ep.device_info.phy_device_id = 0;
  return ep;
}

std::vector<TransferOpDesc> MakeDescs(size_t count) {
  std::vector<TransferOpDesc> descs;
  for (size_t i = 0U; i < count; ++i) {
    descs.push_back(TransferOpDesc{0x1000U + i, 0x2000U + i, 0x40U + i});
  }
  return descs;
}

bool SameDescs(const std::vector<TransferOpDesc> &left, const std::vector<TransferOpDesc> &right) {
  return left.size() == right.size() &&
         std::equal(left.begin(), left.end(), right.begin(), [](const TransferOpDesc &a, const TransferOpDesc &b) {
           return a.local_addr == b.local_addr && a.remote_addr == b.remote_addr && a.len == b.len;
         });
}

// Scripted behavior of one leaf transport; every call is recorded.
struct FakeRoute {
  std::queue<Status> sync_results;
  Status connect_result = SUCCESS;
  Status register_result = SUCCESS;
  Status deregister_result = SUCCESS;
  Status disconnect_result = SUCCESS;
  Status async_result = SUCCESS;
  bool link_up = true;  // what IsConnected() reports for the leaf
  Status poll_result = SUCCESS;
  TransferStatus poll_status = TransferStatus::COMPLETED;
  std::vector<std::vector<TransferOpDesc>> sync_descs;
  std::vector<std::vector<TransferOpDesc>> async_descs;
  size_t connect_calls = 0U;
  size_t poll_calls = 0U;
  size_t disconnect_calls = 0U;
  size_t register_calls = 0U;
  size_t deregister_calls = 0U;
  size_t import_calls = 0U;
  Status import_result = SUCCESS;
  size_t finalize_calls = 0U;
  std::function<void()> on_sync_enter;

  void FailSync(Status status) {
    sync_results.push(status);
  }
};

class FakeTransport : public IClientTransport {
 public:
  explicit FakeTransport(FakeRoute &route) : route_(route) {}

  Status Connect(uint32_t) override {
    ++route_.connect_calls;
    return route_.connect_result;
  }
  Status Disconnect() override {
    ++route_.disconnect_calls;
    return route_.disconnect_result;
  }
  bool IsConnected() const override {
    return route_.link_up;
  }
  Status RegisterMem(const MemHandleInfo &) override {
    ++route_.register_calls;
    return route_.register_result;
  }
  Status DeregisterMem(MemHandle) override {
    ++route_.deregister_calls;
    return route_.deregister_result;
  }
  Status ImportRemoteMem(const std::string &, uint32_t) override {
    ++route_.import_calls;
    return route_.import_result;
  }
  Status TransferAsync(const std::vector<TransferOpDesc> &descs, TransferOp, TransferReq &req) override {
    route_.async_descs.push_back(descs);
    if (route_.async_result != SUCCESS) {
      return route_.async_result;
    }
    req = reinterpret_cast<void *>(0x7000U + route_.async_descs.size());
    return SUCCESS;
  }
  Status TransferSync(const std::vector<TransferOpDesc> &descs, TransferOp, uint32_t) override {
    route_.sync_descs.push_back(descs);
    if (route_.on_sync_enter != nullptr) {
      route_.on_sync_enter();
    }
    if (route_.sync_results.empty()) {
      return SUCCESS;
    }
    const Status ret = route_.sync_results.front();
    route_.sync_results.pop();
    return ret;
  }
  Status GetTransferStatus(const TransferReq &, TransferStatus &status) override {
    ++route_.poll_calls;
    status = route_.poll_status;
    return route_.poll_result;
  }
  Status Finalize() override {
    ++route_.finalize_calls;
    return SUCCESS;
  }
  void Dump(const char *, DumpLogLevel) const override {}

 private:
  FakeRoute &route_;
};

class RoutingClientTransportUt : public ::testing::Test {
 protected:
  void SetUp() override {
    table_[kProtocolHccs] = std::make_shared<FakeRoute>();
    table_[kProtocolRoce] = std::make_shared<FakeRoute>();
    const std::vector<EndpointConfig> local{MakeEp(kProtocolHccs, "0"), MakeEp(kProtocolRoce, "192.168.1.10")};
    const std::vector<EndpointConfig> remote{MakeEp(kProtocolHccs, "1"), MakeEp(kProtocolRoce, "192.168.1.11")};
    ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans_), SUCCESS);
    ASSERT_EQ(plans_.size(), 2U);
    args_.server_ip = "127.0.0.1";
    args_.server_port = 26665U;
    args_.timeout_ms = kTimeoutMs;
    args_.local_engine = "local";
    args_.remote_engine = "remote";
  }

  // Builds the transport; the transport of each route is looked up by the protocol of its pair. fail_factory_at
  // makes the n-th factory call fail (1-based); pool is the slice pool the router launches slices on.
  void Build(bool failover, size_t fail_factory_at = 0U) {
    auto &comm = args_.global_config.comm_resource_config;
    comm.failover_enable = failover;
    comm.failover_pause_seconds = 60U;
    factory_calls_ = 0U;
    TransportFactory factory = [this, fail_factory_at](const TransportSessionArgs &, const TransportRouteSpec &spec,
                                                       std::unique_ptr<IClientTransport> &out) {
      ++factory_calls_;
      if (factory_calls_ == fail_factory_at) {
        return FAILED;
      }
      out = std::make_unique<FakeTransport>(*table_.at(spec.pairs[0].local.protocol));
      return SUCCESS;
    };
    // A failing factory is the scenario under test, so Create is expected to report it.
    ASSERT_EQ(RoutingClientTransport::Create(args_, plans_, transport_, factory),
              fail_factory_at == 0U ? SUCCESS : FAILED);
    if (fail_factory_at == 0U) {
      ASSERT_NE(transport_, nullptr);
    }
  }

  RoutingClientTransport *Routing() {
    return static_cast<RoutingClientTransport *>(transport_.get());
  }
  Route &Hccs() {
    return Routing()->group_->RouteAt(0U);
  }
  Route &Roce() {
    return Routing()->group_->RouteAt(1U);
  }
  static void ExpireProbe(Route &route) {
    route.next_probe = std::chrono::steady_clock::now() - std::chrono::seconds(1);
  }
  static size_t DescCount(const std::vector<std::vector<TransferOpDesc>> &batches) {
    size_t count = 0U;
    for (const auto &batch : batches) {
      count += batch.size();
    }
    return count;
  }

  std::map<std::string, std::shared_ptr<FakeRoute>> table_;
  TransportSessionArgs args_{};
  std::vector<RoutePlan> plans_;
  std::unique_ptr<IClientTransport> transport_;
  size_t factory_calls_ = 0U;
};
}  // namespace

TEST_F(RoutingClientTransportUt, ProtocolDescOrderDecidesThePrimaryRoute) {
  const std::vector<EndpointConfig> local{MakeEp(kProtocolHccs, "0"), MakeEp(kProtocolRoce, "192.168.1.10")};
  const std::vector<EndpointConfig> remote{MakeEp(kProtocolHccs, "1"), MakeEp(kProtocolRoce, "192.168.1.11")};
  args_.global_config.comm_resource_config.protocol_desc = std::vector<std::string>{"roce:device", "hccs:device"};
  ASSERT_EQ(EndpointMatcher::MatchRoutePlans(local, remote, plans_, args_.global_config), SUCCESS);
  Build(true);
  ASSERT_EQ(Routing()->group_->Size(), 2U);
  EXPECT_EQ(Routing()->group_->RouteAt(0U).key.protocol, "roce:device");
  EXPECT_EQ(Routing()->group_->RouteAt(0U).state, RouteState::ACTIVE);
  EXPECT_EQ(Routing()->group_->RouteAt(1U).key.protocol, "hccs:device");
  EXPECT_EQ(Routing()->group_->RouteAt(1U).state, RouteState::STANDBY);

  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 1U);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 0U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, SingleRoutePassthroughBuildsOnlyThePrimaryTransport) {
  Build(false);
  EXPECT_EQ(factory_calls_, 1U);
  ASSERT_EQ(Routing()->group_->Size(), 1U);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_NE(dynamic_cast<FakeTransport *>(Routing()->group_->RouteAt(0U).transport.get()), nullptr);

  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 1U);
  EXPECT_EQ(transport_->Connect(kTimeoutMs), ALREADY_CONNECTED);

  // The call and its result reach the transport unchanged.
  table_[kProtocolHccs]->FailSync(FAILED);
  const auto descs = MakeDescs(4U);
  EXPECT_EQ(transport_->TransferSync(descs, WRITE, kTimeoutMs), FAILED);
  ASSERT_EQ(table_[kProtocolHccs]->sync_descs.size(), 1U);
  EXPECT_TRUE(SameDescs(table_[kProtocolHccs]->sync_descs[0], descs));
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_EQ(table_[kProtocolHccs]->disconnect_calls, 0U);

  TransferReq req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(descs, READ, req), SUCCESS);
  EXPECT_EQ(req, reinterpret_cast<void *>(0x7001U));
  TransferStatus status = TransferStatus::FAILED;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  EXPECT_TRUE(SameDescs(table_[kProtocolHccs]->async_descs[0], descs));

  ASSERT_EQ(transport_->Disconnect(), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->disconnect_calls, 1U);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 2U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->finalize_calls, 1U);
}

TEST_F(RoutingClientTransportUt, RegisterMemFansOutToEveryRouteAndRollsBack) {
  Build(true);
  MemHandleInfo mem_info{};
  mem_info.mem_handle = reinterpret_cast<MemHandle>(0x1U);
  mem_info.mem.addr = 0x10000U;
  mem_info.mem.len = 0x1000U;
  ASSERT_EQ(transport_->RegisterMem(mem_info), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->register_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->register_calls, 1U);
  ASSERT_EQ(transport_->DeregisterMem(mem_info.mem_handle), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->deregister_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->deregister_calls, 1U);

  // A route that rejects the memory undoes the routes that already recorded it.
  table_[kProtocolRoce]->register_result = FAILED;
  EXPECT_EQ(transport_->RegisterMem(mem_info), FAILED);
  EXPECT_EQ(table_[kProtocolHccs]->deregister_calls, 2U);
  // The route that rejected the memory never recorded it, so it is not deregistered during the rollback.
  EXPECT_EQ(table_[kProtocolRoce]->deregister_calls, 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, StandbyRouteIsNotConnectedUntilFailoverPicksIt) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 0U);
  EXPECT_EQ(Roce().state, RouteState::STANDBY);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, FailoverDisabledKeepsFailureAndLinkState) {
  Build(false);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->FailSync(FAILED);
  EXPECT_EQ(transport_->TransferSync(MakeDescs(2U), WRITE, kTimeoutMs), FAILED);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_TRUE(Hccs().connected);
  EXPECT_EQ(table_[kProtocolHccs]->disconnect_calls, 0U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, FailoverReSubmitsTheSliceOnStandbyAndPromotesIt) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->FailSync(FAILED);
  const auto descs = MakeDescs(3U);
  ASSERT_EQ(transport_->TransferSync(descs, WRITE, kTimeoutMs), SUCCESS);

  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  EXPECT_FALSE(Hccs().connected);
  EXPECT_EQ(table_[kProtocolHccs]->disconnect_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 1U);  // standby connected lazily
  ASSERT_EQ(table_[kProtocolRoce]->sync_descs.size(), 1U);
  EXPECT_TRUE(SameDescs(table_[kProtocolRoce]->sync_descs[0], descs));
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);

  // Later requests use the promoted route only.
  ASSERT_EQ(transport_->TransferSync(descs, WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->sync_descs.size(), 1U);
  EXPECT_EQ(table_[kProtocolRoce]->sync_descs.size(), 2U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, ParameterErrorReturnsWithoutMarkingTheRouteDown) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->FailSync(PARAM_INVALID);
  EXPECT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), PARAM_INVALID);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_TRUE(Hccs().connected);
  EXPECT_EQ(table_[kProtocolHccs]->disconnect_calls, 0U);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 0U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, ExhaustedFailoverReportsFailureAndLaterRequestsWaitForTheProbe) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->FailSync(FAILED);
  table_[kProtocolRoce]->connect_result = FAILED;
  EXPECT_EQ(transport_->TransferSync(MakeDescs(2U), WRITE, kTimeoutMs), FAILED);
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  EXPECT_EQ(Roce().state, RouteState::DOWN);

  // Every route is DOWN and no probe is due: fail fast instead of reconnecting on every request.
  EXPECT_EQ(transport_->TransferSync(MakeDescs(2U), WRITE, kTimeoutMs), NOT_CONNECTED);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 1U);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 1U);

  // Once the probe is due the request reconnects the route itself and proceeds.
  table_[kProtocolRoce]->connect_result = SUCCESS;
  ExpireProbe(Roce());
  EXPECT_EQ(transport_->TransferSync(MakeDescs(2U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 2U);
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, SingleRouteReconnectsItselfOnceWhenFailoverIsEnabled) {
  // One plan only: a single executable route, so the only candidate left is the failed route itself.
  plans_.resize(1U);
  Build(true);
  ASSERT_EQ(Routing()->group_->Size(), 1U);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->FailSync(FAILED);
  EXPECT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 2U);
  EXPECT_EQ(table_[kProtocolHccs]->sync_descs.size(), 2U);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, AsyncRequestFailsOverAFailedSliceWithoutBlockingThePoll) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->poll_status = TransferStatus::FAILED;
  const auto descs = MakeDescs(2U);
  TransferReq req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(descs, WRITE, req), SUCCESS);
  ASSERT_NE(req, nullptr);

  TransferStatus status = TransferStatus::FAILED;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);  // re-submitted on RoCE, still in flight
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  ASSERT_EQ(table_[kProtocolRoce]->async_descs.size(), 1U);
  EXPECT_TRUE(SameDescs(table_[kProtocolRoce]->async_descs[0], descs));

  status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  EXPECT_EQ(Routing()->router_->reqs_.size(), 0U);  // composite request released
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, AsyncRequestOnATornDownRouteIsFailedOverWithoutPollingTheOldHandle) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  const auto descs = MakeDescs(2U);
  TransferReq failed_req = nullptr;
  TransferReq other_req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(descs, WRITE, failed_req), SUCCESS);
  ASSERT_EQ(transport_->TransferAsync(descs, WRITE, other_req), SUCCESS);
  ASSERT_NE(failed_req, nullptr);
  ASSERT_NE(other_req, nullptr);
  ASSERT_EQ(table_[kProtocolHccs]->poll_calls, 0U);

  // The first request finds the HCCS slice failing and tears the route down.
  table_[kProtocolHccs]->poll_result = SUCCESS;
  table_[kProtocolHccs]->poll_status = TransferStatus::FAILED;
  TransferStatus status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(failed_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  const size_t hccs_polls = table_[kProtocolHccs]->poll_calls;
  ASSERT_EQ(hccs_polls, 1U);

  // The second request still holds a handle from the old HCCS transport. It must be failed over without being
  // polled against the reconnected transport, whose completion handle would never become ready.
  ASSERT_EQ(transport_->GetTransferStatus(other_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);
  EXPECT_EQ(table_[kProtocolHccs]->poll_calls, hccs_polls);

  table_[kProtocolHccs]->poll_status = TransferStatus::COMPLETED;
  table_[kProtocolRoce]->poll_status = TransferStatus::COMPLETED;
  status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(other_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, AsyncRequestPassthroughKeepsTheTransportStatus) {
  Build(false);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  // Passthrough hands the transport request to the caller, so its status and release are the transport's too.
  table_[kProtocolHccs]->poll_status = TransferStatus::TIMEOUT;
  TransferReq req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(MakeDescs(1U), WRITE, req), SUCCESS);
  TransferStatus status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::TIMEOUT);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, RecoverRestoresThePrimaryAndDemotesThePromotedStandby) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->FailSync(FAILED);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  ASSERT_EQ(Roce().state, RouteState::ACTIVE);

  // Probe not due yet: nothing happens.
  ASSERT_EQ(Routing()->RecoverRoutes(), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 1U);

  ExpireProbe(Hccs());
  ASSERT_EQ(Routing()->RecoverRoutes(), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 2U);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_EQ(Roce().state, RouteState::STANDBY);
  EXPECT_TRUE(Roce().connected);  // stays up for the next failover
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->sync_descs.size(), 2U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, DisconnectReleasesCompositeRequestsAndResetsRouteStates) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  TransferReq req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(MakeDescs(1U), WRITE, req), SUCCESS);
  ASSERT_EQ(Routing()->router_->reqs_.size(), 1U);
  Hccs().state = RouteState::DOWN;

  ASSERT_EQ(transport_->Disconnect(), SUCCESS);
  EXPECT_EQ(Routing()->router_->reqs_.size(), 0U);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_EQ(Roce().state, RouteState::STANDBY);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);  // a reconnect retries every planned active route
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, AsyncSubmitFailureOnEveryRouteReturnsTheError) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->async_result = FAILED;
  table_[kProtocolRoce]->async_result = FAILED;
  TransferReq req = nullptr;
  EXPECT_EQ(transport_->TransferAsync(MakeDescs(2U), WRITE, req), FAILED);
  EXPECT_EQ(req, nullptr);
  EXPECT_EQ(Routing()->router_->reqs_.size(), 0U);
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  EXPECT_EQ(Roce().state, RouteState::DOWN);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, ParameterErrorOnTheFailoverRouteIsReturnedWithoutTryingFurther) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->FailSync(FAILED);
  table_[kProtocolRoce]->FailSync(UNSUPPORTED);
  EXPECT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), UNSUPPORTED);
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  // The route itself is healthy, only the request is wrong: it was connected for the failover and now
  // carries the link, otherwise the group would be left without an active route.
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  EXPECT_TRUE(Roce().connected);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, AsyncParameterErrorFromTheTransportFailsTheSliceWithoutFailover) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->poll_result = PARAM_INVALID;
  table_[kProtocolHccs]->poll_status = TransferStatus::FAILED;
  TransferReq req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(MakeDescs(1U), WRITE, req), SUCCESS);
  TransferStatus status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::FAILED);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 0U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, ResourceExhaustedFromTheActiveRouteIsReturnedWithoutMarkingItDown) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->FailSync(RESOURCE_EXHAUSTED);
  EXPECT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), RESOURCE_EXHAUSTED);
  // A full transfer pool is backpressure on a healthy link: the route stays up and no failover is attempted.
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_TRUE(Hccs().connected);
  EXPECT_EQ(table_[kProtocolHccs]->disconnect_calls, 0U);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 0U);

  // The caller retries on the same link without a reconnect.
  EXPECT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->sync_descs.size(), 2U);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, ResourceExhaustedFromAsyncSubmitIsReturnedWithoutMarkingTheRouteDown) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->async_result = RESOURCE_EXHAUSTED;
  TransferReq req = nullptr;
  EXPECT_EQ(transport_->TransferAsync(MakeDescs(1U), WRITE, req), RESOURCE_EXHAUSTED);
  EXPECT_EQ(req, nullptr);
  EXPECT_EQ(Routing()->router_->reqs_.size(), 0U);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_EQ(table_[kProtocolHccs]->disconnect_calls, 0U);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 0U);

  // The caller retries on the same link without a reconnect.
  table_[kProtocolHccs]->async_result = SUCCESS;
  ASSERT_EQ(transport_->TransferAsync(MakeDescs(1U), WRITE, req), SUCCESS);
  EXPECT_NE(req, nullptr);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 1U);
  TransferStatus status = TransferStatus::FAILED;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, ResourceExhaustedOnTheFailoverRouteIsReturnedWithoutMarkingItDown) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->FailSync(FAILED);
  table_[kProtocolRoce]->FailSync(RESOURCE_EXHAUSTED);
  EXPECT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), RESOURCE_EXHAUSTED);
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  // The standby was connected for the failover and is healthy: only its pool is full, so it is not torn down
  // and stays active for the next transfer.
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  EXPECT_TRUE(Roce().connected);
  EXPECT_EQ(table_[kProtocolRoce]->disconnect_calls, 0U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, ResourceExhaustedFromStatusPollingFailsTheSliceWithoutFailover) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->poll_result = RESOURCE_EXHAUSTED;
  table_[kProtocolHccs]->poll_status = TransferStatus::FAILED;
  TransferReq req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(MakeDescs(1U), WRITE, req), SUCCESS);
  TransferStatus status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::FAILED);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 0U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, ImportRemoteMemReachesConnectedRoutesOnly) {
  Build(true);
  table_[kProtocolRoce]->import_result = FAILED;
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  // The standby is not connected yet: it pulls the whole table when a failover connects it, so it is skipped.
  EXPECT_EQ(transport_->ImportRemoteMem("[]", kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->import_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->import_calls, 0U);
  // Once the standby carries traffic its own import result is reported.
  table_[kProtocolHccs]->FailSync(FAILED);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(transport_->ImportRemoteMem("[]", kTimeoutMs), FAILED);
  EXPECT_EQ(table_[kProtocolRoce]->import_calls, 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, LifecycleFanOutReportsTheFirstTransportError) {
  Build(true);
  table_[kProtocolRoce]->deregister_result = FAILED;
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  MemHandleInfo mem_info{};
  mem_info.mem_handle = reinterpret_cast<MemHandle>(0x1U);
  ASSERT_EQ(transport_->RegisterMem(mem_info), SUCCESS);
  EXPECT_EQ(transport_->DeregisterMem(mem_info.mem_handle), FAILED);
  // A failing route must not stop the other routes from deregistering, or their registration state would drift.
  EXPECT_EQ(table_[kProtocolHccs]->deregister_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->deregister_calls, 1U);
  // Bring the standby up through a failover so the disconnect fan-out has a connected route that fails.
  table_[kProtocolRoce]->disconnect_result = FAILED;
  table_[kProtocolHccs]->FailSync(FAILED);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  EXPECT_EQ(transport_->Disconnect(), FAILED);
  EXPECT_EQ(table_[kProtocolRoce]->disconnect_calls, 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, RecoverAndDumpAreHarmlessWithoutFailover) {
  Build(false);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  ASSERT_EQ(Routing()->RecoverRoutes(), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 1U);
  transport_->Dump("unit test", DumpLogLevel::EVENT);
  transport_->Dump("unit test", DumpLogLevel::ERROR);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, AsyncSingleActiveRouteWithFailoverSubmitsTheWholeBatchOnce) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  const auto descs = MakeDescs(4U);
  TransferReq req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(descs, READ, req), SUCCESS);
  ASSERT_NE(req, nullptr);
  // Only the primary is active, so the fast path forwards the whole batch instead of splitting it.
  ASSERT_EQ(table_[kProtocolHccs]->async_descs.size(), 1U);
  EXPECT_TRUE(SameDescs(table_[kProtocolHccs]->async_descs[0], descs));
  EXPECT_TRUE(table_[kProtocolRoce]->async_descs.empty());
  TransferStatus status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, FailoverOnlyFallsBackToStandbyWhenThePrimaryNeverConnects) {
  Build(true);
  table_[kProtocolHccs]->connect_result = FAILED;
  // The primary protocol is down at first connect: the standby must serve the link, otherwise the recovery
  // thread never runs because the transport stays disconnected.
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  EXPECT_FALSE(Hccs().connected);
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 1U);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(2U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolRoce]->sync_descs.size(), 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, FailoverOnlyReportsThePrimaryErrorWhenEveryRouteIsDownAtConnect) {
  Build(true);
  table_[kProtocolHccs]->connect_result = FAILED;
  table_[kProtocolRoce]->connect_result = NOT_CONNECTED;
  EXPECT_EQ(transport_->Connect(kTimeoutMs), FAILED);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 1U);
  // Nothing is left half-built: the retry starts from a clean group.
  EXPECT_EQ(transport_->Disconnect(), SUCCESS);
  table_[kProtocolRoce]->connect_result = SUCCESS;
  table_[kProtocolHccs]->connect_result = SUCCESS;
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, BuildReleasesTheRoutesCreatedBeforeAFailingFactory) {
  Build(true, 2U);
  // The second route's transport failed to build; the first one must not keep its CS handle.
  EXPECT_EQ(table_[kProtocolHccs]->finalize_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->finalize_calls, 0U);
}

TEST_F(RoutingClientTransportUt, FailoverWithoutCandidatesReturnsTheErrorThatStartedIt) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  // The other route is DOWN with a probe still pending: no candidate, so the original link error is reported.
  Roce().state = RouteState::DOWN;
  Roce().connected = false;
  Roce().next_probe = std::chrono::steady_clock::now() + std::chrono::seconds(60);
  table_[kProtocolHccs]->FailSync(TIMEOUT);
  EXPECT_EQ(transport_->TransferSync(MakeDescs(2U), WRITE, kTimeoutMs), TIMEOUT);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, FailoverKeepsTheConnectedBackupActiveWhenTheBatchIsRejected) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  // The primary fails with a link error; the backup connects but its pool is full for this batch.
  table_[kProtocolHccs]->FailSync(FAILED);
  table_[kProtocolRoce]->FailSync(RESOURCE_EXHAUSTED);
  EXPECT_EQ(transport_->TransferSync(MakeDescs(2U), WRITE, kTimeoutMs), RESOURCE_EXHAUSTED);
  // A caller error says nothing about the backup link: it stays connected and ACTIVE for the next transfer.
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  EXPECT_TRUE(Roce().connected);
  EXPECT_EQ(table_[kProtocolRoce]->disconnect_calls, 0U);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(2U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolRoce]->sync_descs.size(), 2U);
  EXPECT_EQ(table_[kProtocolHccs]->sync_descs.size(), 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, SingleRouteStaysActiveWhenTheRetriedBatchIsRejected) {
  plans_.resize(1U);
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  // The link error reconnects the only route; the retried batch is then rejected by the caller side.
  table_[kProtocolHccs]->FailSync(FAILED);
  table_[kProtocolHccs]->FailSync(PARAM_INVALID);
  EXPECT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), PARAM_INVALID);
  EXPECT_EQ(table_[kProtocolHccs]->connect_calls, 2U);
  // The reconnected route is healthy and must not be marked DOWN again.
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_TRUE(Hccs().connected);
  EXPECT_EQ(table_[kProtocolHccs]->disconnect_calls, 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, AnOldAsyncRequestNeverLeavesTwoRoutesActive) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  const auto descs = MakeDescs(1U);
  TransferReq stale_req = nullptr;
  TransferReq trigger_req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(descs, WRITE, stale_req), SUCCESS);
  ASSERT_EQ(transport_->TransferAsync(descs, WRITE, trigger_req), SUCCESS);
  // Another request tears the primary down: the stale request keeps the old epoch of the primary.
  table_[kProtocolHccs]->poll_status = TransferStatus::FAILED;
  TransferStatus status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(trigger_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);  // re-submitted on the promoted standby
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);

  // The recovery loop brings the primary back; the standby yields to it but stays connected.
  ExpireProbe(Hccs());
  ASSERT_EQ(Routing()->RecoverRoutes(), SUCCESS);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_EQ(Roce().state, RouteState::STANDBY);
  EXPECT_TRUE(Roce().connected);

  // Polling the stale request picks the connected standby, which becomes the only ACTIVE route.
  table_[kProtocolRoce]->poll_status = TransferStatus::COMPLETED;
  status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(stale_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  EXPECT_EQ(Hccs().state, RouteState::STANDBY);
  status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(stale_req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);

  // New transfers still find exactly one active route.
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolRoce]->sync_descs.size(), 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, ImportRemoteMemRefreshesAnUnconnectedUbStandby) {
  // A UB standby keeps its own copy of the peer table, so it must see every import even before it connects.
  plans_[1].transport_kind = TransportKind::UB;
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  EXPECT_FALSE(Roce().connected);
  EXPECT_EQ(transport_->ImportRemoteMem("[]", kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->import_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->import_calls, 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, RecoveredPrimaryKeepsTheStandbyReadyForTheNextFailover) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  const auto descs = MakeDescs(1U);
  TransferReq req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(descs, WRITE, req), SUCCESS);
  // The primary fails and the standby takes over, so the request is now in flight on the standby.
  table_[kProtocolHccs]->poll_status = TransferStatus::FAILED;
  TransferStatus status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::WAITING);
  ASSERT_EQ(table_[kProtocolRoce]->connect_calls, 1U);

  // The primary recovers: the standby yields to it but keeps its link, and its request is still polled there.
  ExpireProbe(Hccs());
  ASSERT_EQ(Routing()->RecoverRoutes(), SUCCESS);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_EQ(Roce().state, RouteState::STANDBY);
  EXPECT_TRUE(Roce().connected);
  table_[kProtocolRoce]->poll_status = TransferStatus::COMPLETED;
  status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);

  // The next failover reuses that link instead of reconnecting or submitting on a torn-down one.
  table_[kProtocolHccs]->FailSync(FAILED);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->sync_descs.size(), 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, EnsureConnectedReconnectsWhenTheTransportReportsTheLinkDown) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  // The route still counts the standby as connected, but its leaf reports the link as down.
  Roce().connected = true;
  table_[kProtocolRoce]->link_up = false;
  table_[kProtocolHccs]->FailSync(FAILED);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 1U);
  EXPECT_EQ(table_[kProtocolRoce]->sync_descs.size(), 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, LinkErrorOnThePromotedCandidateRestoresThePreviousActiveRoute) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  const auto descs = MakeDescs(1U);
  TransferReq stale_req = nullptr;
  TransferReq trigger_req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(descs, WRITE, stale_req), SUCCESS);
  ASSERT_EQ(transport_->TransferAsync(descs, WRITE, trigger_req), SUCCESS);
  table_[kProtocolHccs]->poll_status = TransferStatus::FAILED;
  TransferStatus status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(trigger_req, status), SUCCESS);
  // The primary is back and active again; the standby is connected but only STANDBY.
  ExpireProbe(Hccs());
  ASSERT_EQ(Routing()->RecoverRoutes(), SUCCESS);
  ASSERT_EQ(Hccs().state, RouteState::ACTIVE);
  ASSERT_EQ(Roce().state, RouteState::STANDBY);
  ASSERT_TRUE(Roce().connected);

  // Failing the stale request over promotes the standby, whose link then rejects the batch.
  table_[kProtocolRoce]->async_result = FAILED;
  status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(stale_req, status), SUCCESS);
  // The standby is DOWN; the primary it displaced must be ACTIVE again instead of leaving the group unusable.
  EXPECT_EQ(Roce().state, RouteState::DOWN);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  EXPECT_EQ(table_[kProtocolHccs]->sync_descs.size(), 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, MarkDownSkipsAStandbyWhoseLeafReportsTheLinkDown) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  // The standby takes over once and then yields to the recovered primary, so it is a connected standby.
  table_[kProtocolHccs]->FailSync(FAILED);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  ExpireProbe(Hccs());
  ASSERT_EQ(Routing()->RecoverRoutes(), SUCCESS);
  EXPECT_EQ(Hccs().state, RouteState::ACTIVE);
  EXPECT_EQ(Roce().state, RouteState::STANDBY);
  ASSERT_EQ(table_[kProtocolRoce]->connect_calls, 1U);

  // The standby's link went down behind the route layer: the connected flag alone must not promote it.
  table_[kProtocolRoce]->link_up = false;
  table_[kProtocolHccs]->FailSync(FAILED);
  ASSERT_EQ(transport_->TransferSync(MakeDescs(1U), WRITE, kTimeoutMs), SUCCESS);
  // The standby is reconnected before it carries the batch.
  EXPECT_EQ(table_[kProtocolRoce]->connect_calls, 2U);
  EXPECT_EQ(table_[kProtocolRoce]->sync_descs.size(), 2U);
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

TEST_F(RoutingClientTransportUt, TransferAsyncSubmitFailoverReturnsTrackableRequest) {
  Build(true);
  ASSERT_EQ(transport_->Connect(kTimeoutMs), SUCCESS);
  table_[kProtocolHccs]->async_result = FAILED;
  const auto descs = MakeDescs(2U);
  TransferReq req = nullptr;
  ASSERT_EQ(transport_->TransferAsync(descs, WRITE, req), SUCCESS);
  ASSERT_NE(req, nullptr);
  EXPECT_EQ(Hccs().state, RouteState::DOWN);
  EXPECT_EQ(Roce().state, RouteState::ACTIVE);
  ASSERT_EQ(table_[kProtocolRoce]->async_descs.size(), 1U);
  EXPECT_TRUE(SameDescs(table_[kProtocolRoce]->async_descs[0], descs));

  TransferStatus status = TransferStatus::WAITING;
  ASSERT_EQ(transport_->GetTransferStatus(req, status), SUCCESS);
  EXPECT_EQ(status, TransferStatus::COMPLETED);
  EXPECT_EQ(table_[kProtocolRoce]->poll_calls, 1U);
  ASSERT_EQ(transport_->Finalize(), SUCCESS);
}

}  // namespace hixl
