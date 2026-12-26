/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ENDPOINT_MATCHER_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ENDPOINT_MATCHER_H_

#include <map>
#include <string>
#include <vector>
#include "common/hixl_inner_types.h"
#include "engine/transport/client_transport.h"
#include "engine/transport/client_transport_factory.h"
#include "engine/hixl_options.h"
#include "engine/routing/route_types.h"

namespace hixl {

struct MatchRule;

struct MatchKey {
  std::string dst_eid;
  std::string plane;
  std::string placement;
  int32_t local_id = -1;    // device_info.local_id; negative means unset
  std::string own_dst_eid;  // query only: the querying endpoint's own dst_eid
  std::string server_id;    // compared by the npu dst/local match and map ordering

  bool operator<(const MatchKey &other) const {
    if (dst_eid != other.dst_eid) {
      return dst_eid < other.dst_eid;
    }
    if (plane != other.plane) {
      return plane < other.plane;
    }
    if (placement != other.placement) {
      return placement < other.placement;
    }
    if (local_id != other.local_id) {
      return local_id < other.local_id;
    }
    return server_id < other.server_id;
  }

  // Both non-empty dst_eid values match on comm_id, or on mutual npu:<local_id>.
  // A npu match does not compare plane. CLOS keeps an empty dst_eid and skips both.
  bool Matches(const MatchKey &query) const;
};

class EndpointMatcher {
 public:
  // ---------- Primary matching API ----------
  static Status MatchEndpoints(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                               std::vector<EndpointPair> &matched_pairs, TransportKind &transport_kind,
                               const GlobalResourceConfig &global_config = {});

  // Collects the transports the configured rules provide, ordered by match rule priority. A non-empty
  // protocol_desc in global_config limits the candidate rules to the configured entries and orders them by its
  // writing order; unconfigured rules do not take part. plans[0] is the transport MatchEndpoints selects; the
  // remaining plans are the failover targets.
  static Status MatchRoutePlans(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                                std::vector<RoutePlan> &plans, const GlobalResourceConfig &global_config = {});

  // ---------- Type utility functions ----------
  static CommType ParseCommType(const std::string &local, const std::string &remote);
  static bool IsUbProtocol(const std::string &protocol);
  static const char *TransportKindToString(TransportKind type);

  // ---------- Endpoint lookup tools ----------
  static void BuildMatchMap(const std::vector<EndpointConfig> &endpoints, std::map<MatchKey, EndpointConfig> &out);

 private:
  EndpointMatcher() = delete;

  static bool IsCrossInstance(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote);

  // Shared by MatchEndpoints and MatchRoutePlans: resolves the link priority and the protocol_desc writing
  // order (empty when not configured) and validates both endpoint lists.
  static Status PrepareMatch(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                             const GlobalResourceConfig &global_config, LinkType &priority,
                             std::vector<std::string> &protocol_desc);

  static std::map<MatchKey, EndpointConfig>::const_iterator FindMatchingKey(
      const std::map<MatchKey, EndpointConfig> &map, const MatchKey &query);

  static Status TryMatchSingle(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                               const std::string &protocol, const std::string &placement, CommType type,
                               std::vector<EndpointPair> &pairs);

  static Status TryMatchGroup(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                              std::vector<EndpointPair> &pairs, LinkType priority);

  static void MatchD2D(const std::vector<EndpointConfig> &local, const std::map<MatchKey, EndpointConfig> &peers,
                       LinkType priority, std::vector<EndpointPair> &pairs);

  static Status TryMatchUbCtpD2DOnlyByGroup(const std::vector<EndpointConfig> &local,
                                            const std::vector<EndpointConfig> &remote, std::vector<EndpointPair> &pairs,
                                            LinkType priority);

  static Status TryMatchH2rHLoopback(const EndpointConfig &local, const std::vector<EndpointConfig> &remote,
                                     std::map<CommType, bool> &expected, uint32_t &count,
                                     std::vector<EndpointPair> &pairs);

  static Status TryOneMatchRule(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                                std::vector<EndpointPair> &pairs, TransportKind &transport_kind, LinkType priority,
                                const MatchRule &rule, bool log_selected = true);

  static Status TryMatchByPriority(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                                   std::vector<EndpointPair> &pairs, TransportKind &transport_kind, LinkType priority,
                                   const std::vector<std::string> &protocol_desc);

  static void LogMatchedEndpoints(const std::vector<EndpointPair> &pairs, TransportKind transport_kind);

  static Status TryMatchUb(const EndpointConfig &local, const std::map<MatchKey, EndpointConfig> &peers,
                           std::map<CommType, bool> &expected, uint32_t &count, std::vector<EndpointPair> &pairs);
};
}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_ROUTING_ENDPOINT_MATCHER_H_
