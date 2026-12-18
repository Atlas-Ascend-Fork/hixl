/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_CLIENT_TRANSPORT_FACTORY_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_CLIENT_TRANSPORT_FACTORY_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/ctrl_msg_plugin.h"
#include "common/hixl_inner_types.h"
#include "engine/transport/client_transport.h"
#include "engine/hixl_options.h"

namespace hixl {
// Which leaf transport implementation carries a route: one single-protocol channel (DIRECT) or the UB group.
enum class TransportKind { DIRECT, UB };

// One matched pair of endpoints: where the local side and the peer side meet, and the comm type they speak.
struct EndpointPair {
  EndpointConfig local;
  EndpointConfig remote;
  CommType type;
};

// What one leaf transport is built from: the implementation to use and the endpoint pairs it connects.
// The route layer fills one of these per route, so no route concept leaks into the leaf transports.
struct TransportRouteSpec {
  TransportKind transport_kind;
  std::vector<EndpointPair> pairs;
};

// Session level parameters shared by every route towards one peer. Filled once by the client layer; it never
// carries route state, so a single route cannot be described by it alone.
struct TransportSessionArgs {
  std::string server_ip;
  uint32_t server_port;
  std::optional<uint8_t> rdma_tc;
  std::optional<uint8_t> rdma_sl;
  GlobalResourceConfig global_config;
  bool is_lazy = false;
  uint32_t timeout_ms = 0;
  CtrlMsgPluginPtr connection;
  std::string local_engine;
  std::string remote_engine;

  uint32_t MultiWorkerNum() const {
    return global_config.comm_resource_config.multi_worker_num.value_or(1U);
  }
  uint32_t MultiChannelSplitBatchSize() const {
    return global_config.comm_resource_config.multi_channel_split_batch_size.value_or(kDefaultSplitBatchSize);
  }
  uint32_t MaxTransferCountPerBatch() const {
    return global_config.transfer_config.max_transfer_count_per_batch;
  }
};

class ClientTransportFactory {
 public:
  static Status Create(const TransportSessionArgs &args, const TransportRouteSpec &spec,
                       std::unique_ptr<IClientTransport> &out);
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_TRANSPORT_CLIENT_TRANSPORT_FACTORY_H_
