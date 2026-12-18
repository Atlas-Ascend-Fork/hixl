/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ROUTING_CLIENT_TRANSPORT_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ROUTING_CLIENT_TRANSPORT_H_

#include <memory>
#include <string>
#include <vector>

#include "engine/transport/client_transport.h"
#include "engine/transport/client_transport_factory.h"
#include "engine/routing/route_group.h"
#include "engine/routing/transfer_router.h"

namespace hixl {
// IClientTransport facade over the routes of one remote engine. HixlClient talks to it instead of a single
// Direct*/Ub* transport; each route owns one leaf transport and TransferRouter forwards to the active route and
// fails a transfer over to the next one.

class RoutingClientTransport : public IClientTransport {
 public:
  // Builds one route per plan. factory creates the leaf transports and defaults to ClientTransportFactory.
  static Status Create(const TransportSessionArgs &args, const std::vector<RoutePlan> &plans,
                       std::unique_ptr<IClientTransport> &out,
                       const TransportFactory &factory = ClientTransportFactory::Create);

  Status Connect(uint32_t timeout_ms) override;
  Status Disconnect() override;
  Status RegisterMem(const MemHandleInfo &mem_info) override;
  Status DeregisterMem(MemHandle mem_handle) override;
  Status ImportRemoteMem(const std::string &mem_json, uint32_t timeout_ms) override;
  Status TransferAsync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation, TransferReq &req) override;
  Status TransferSync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation, uint32_t timeout_ms) override;
  Status GetTransferStatus(const TransferReq &req, TransferStatus &status) override;
  Status Finalize() override;
  Status RecoverRoutes() override;
  void Dump(const char *reason, DumpLogLevel level = DumpLogLevel::EVENT) const override;

  RoutingClientTransport() = default;

 private:
  std::unique_ptr<RouteGroup> group_;
  std::unique_ptr<TransferRouter> router_;
  bool is_connected_{false};
  std::string local_engine_;
  std::string remote_engine_;
};
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ROUTING_CLIENT_TRANSPORT_H_
