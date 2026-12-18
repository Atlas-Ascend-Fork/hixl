/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/transport/client_transport_factory.h"

#include <utility>

#include "common/hixl_checker.h"
#include "common/hixl_inner_types.h"
#include "common/hixl_log.h"
#include "engine/transport/direct_client_transport.h"
#include "engine/transport/direct_multi_channel_transport.h"
#include "engine/transport/ub_client_transport.h"
#include "engine/transport/ub_multi_channel_transport.h"

namespace hixl {
Status ClientTransportFactory::Create(const TransportSessionArgs &args, const TransportRouteSpec &spec,
                                      std::unique_ptr<IClientTransport> &out) {
  out.reset();
  if (spec.transport_kind == TransportKind::DIRECT) {
    const auto &pair = spec.pairs[0];
    if (args.MultiWorkerNum() > 1U && pair.type != CommType::COMM_TYPE_UBMEM) {
      std::unique_ptr<DirectMultiChannelTransport> transport;
      HIXL_CHK_STATUS_RET(DirectMultiChannelTransport::Create(args, spec, transport),
                          "ClientTransportFactory create DirectMultiChannelTransport failed");
      out = std::move(transport);
      return SUCCESS;
    }
    std::unique_ptr<DirectClientTransport> transport;
    HIXL_CHK_STATUS_RET(DirectClientTransport::Create(args, spec, transport),
                        "ClientTransportFactory create DirectClientTransport failed");
    out = std::move(transport);
    return SUCCESS;
  }
  if (args.MultiWorkerNum() > 1U) {
    std::unique_ptr<UbMultiChannelTransport> transport;
    HIXL_CHK_STATUS_RET(UbMultiChannelTransport::Create(args, spec, transport),
                        "ClientTransportFactory create UbMultiChannelTransport failed");
    out = std::move(transport);
    return SUCCESS;
  }
  std::unique_ptr<UbClientTransport> transport;
  HIXL_CHK_STATUS_RET(UbClientTransport::Create(args, spec, transport),
                      "ClientTransportFactory create UbClientTransport failed");
  out = std::move(transport);
  return SUCCESS;
}

}  // namespace hixl
