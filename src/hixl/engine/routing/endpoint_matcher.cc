/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/routing/endpoint_matcher.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <utility>
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "engine/transport/client_transport_factory.h"
#include "engine/endpoint_generator/endpoint_generator_base.h"
#include "engine/endpoint_generator/local_comm_res_generator_v1.h"

namespace hixl {

enum class MatchRuleType {
  GROUP,
  SINGLE,
};

struct MatchRule {
  MatchRuleType rule_type;
  TransportKind transport_kind;
  const char *protocol;
  const char *placement;
  CommType type;
  const char *reason;
};

namespace {
constexpr uint32_t kMaxUbCsClientNum = 4U;

constexpr MatchRule kCrossInstanceRules[] = {
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolUboe, kPlacementDevice, CommType::COMM_TYPE_UBOE,
     "cross-instance prefers device uboe"},
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolUbRtp, kPlacementDevice, CommType::COMM_TYPE_UBG,
     "cross-instance falls back to device ub_rtp"},
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolRoce, kPlacementDevice, CommType::COMM_TYPE_ROCE,
     "cross-instance falls back to device roce"},
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolRoce, kPlacementHost, CommType::COMM_TYPE_ROCE,
     "cross-instance falls back to host roce"},
};

constexpr MatchRule kSameInstanceRules[] = {
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolUbmem, kPlacementDevice, CommType::COMM_TYPE_UBMEM,
     "same-instance prefers device ubmem"},
    {MatchRuleType::GROUP, TransportKind::UB, nullptr, nullptr, CommType::COMM_TYPE_UB_D2D,
     "same-instance prefers ub group"},
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolHccs, kPlacementDevice, CommType::COMM_TYPE_HCCS,
     "same-instance falls back to device hccs"},
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolPcie, kPlacementDevice, CommType::COMM_TYPE_PCIE,
     "same-instance falls back to device pcie"},
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolUboe, kPlacementDevice, CommType::COMM_TYPE_UBOE,
     "same-instance falls back to device uboe"},
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolUbRtp, kPlacementDevice, CommType::COMM_TYPE_UBG,
     "same-instance falls back to device ub_rtp"},
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolRoce, kPlacementDevice, CommType::COMM_TYPE_ROCE,
     "same-instance falls back to device roce"},
    {MatchRuleType::SINGLE, TransportKind::DIRECT, kProtocolRoce, kPlacementHost, CommType::COMM_TYPE_ROCE,
     "same-instance falls back to host roce"},
};

const char *EndpointLinkType(const EndpointConfig &ep) {
  if (!ep.dst_eid.empty()) {
    return "PEER2PEER";
  }
  return !ep.plane.empty() ? "PEER2NET" : "OTHER";
}

const char *LinkTypeName(LinkType priority) {
  return priority == LinkType::PEER2NET ? "PEER2NET" : "PEER2PEER";
}

int32_t LinkRank(const EndpointConfig &ep, LinkType priority) {
  const std::string type = EndpointLinkType(ep);
  if (type == LinkTypeName(priority)) {
    return 0;
  }
  return priority == LinkType::PEER2NET && type == "OTHER" ? 2 : 1;
}

const char *PreferredLinkStatus(size_t local_count, size_t remote_count, const std::string &preferred,
                                const char *selected) {
  if (preferred == selected) {
    return "matched";
  }
  if (local_count == 0U) {
    return "no_local_candidate";
  }
  return remote_count == 0U ? "no_remote_candidate" : "no_matching_pair";
}

void LogD2DSelection(const std::vector<EndpointConfig> &local, const std::map<MatchKey, EndpointConfig> &peers,
                     LinkType priority, const char *selected) {
  std::map<std::string, size_t> local_counts{{"PEER2NET", 0U}, {"PEER2PEER", 0U}};
  auto remote_counts = local_counts;
  for (const auto &ep : local) {
    ++local_counts[EndpointLinkType(ep)];
  }
  for (const auto &entry : peers) {
    if (entry.second.placement == kPlacementDevice) {
      ++remote_counts[EndpointLinkType(entry.second)];
    }
  }
  const std::string preferred = LinkTypeName(priority);
  HIXL_EVENT(
      "EndpointMatcher D2D priority:%s, local PEER2NET candidates:%zu, local PEER2PEER candidates:%zu, "
      "remote PEER2NET candidates:%zu, remote PEER2PEER candidates:%zu, selected:%s, preferred_status:%s",
      preferred.c_str(), local_counts["PEER2NET"], local_counts["PEER2PEER"], remote_counts["PEER2NET"],
      remote_counts["PEER2PEER"], selected,
      PreferredLinkStatus(local_counts[preferred], remote_counts[preferred], preferred, selected));
}

void LogEndpointMatchFailure(const std::vector<EndpointConfig> &local, const std::vector<EndpointConfig> &remote,
                             bool cross_instance) {
  HIXL_LOGE(PARAM_INVALID, "EndpointMatcher failed, cross_instance:%d, local_count:%zu, remote_count:%zu",
            static_cast<int32_t>(cross_instance), local.size(), remote.size());
  for (size_t i = 0; i < local.size(); ++i) {
    HIXL_LOGE(PARAM_INVALID, "local endpoint[%zu]:{%s}", i, local[i].ToString().c_str());
  }
  for (size_t i = 0; i < remote.size(); ++i) {
    HIXL_LOGE(PARAM_INVALID, "remote endpoint[%zu]:{%s}", i, remote[i].ToString().c_str());
  }
}

constexpr MatchRule kSameInstanceUbCtpDeviceOnlyRule = {
    MatchRuleType::SINGLE, TransportKind::DIRECT,      kProtocolUbCtp,
    kPlacementDevice,      CommType::COMM_TYPE_UB_D2D, "same-instance device-only ub ctp"};
}  // namespace

CommType EndpointMatcher::ParseCommType(const std::string &local, const std::string &remote) {
  if (local == kPlacementDevice && remote == kPlacementDevice) {
    return CommType::COMM_TYPE_UB_D2D;
  }
  if (local == kPlacementDevice && remote == kPlacementHost) {
    return CommType::COMM_TYPE_UB_D2H;
  }
  if (local == kPlacementHost && remote == kPlacementHost) {
    return CommType::COMM_TYPE_UB_H2H;
  }
  return CommType::COMM_TYPE_UB_H2D;
}

bool EndpointMatcher::IsUbProtocol(const std::string &protocol) {
  return protocol == kProtocolUbCtp;
}

static bool IsUbCtpEndpoint(const EndpointConfig &endpoint) {
  return endpoint.protocol == kProtocolUbCtp;
}

static bool AreUbCtpEndpointsAllDevice(const std::vector<EndpointConfig> &endpoints) {
  return std::all_of(endpoints.begin(), endpoints.end(), [](const EndpointConfig &endpoint) {
    return !IsUbCtpEndpoint(endpoint) || endpoint.placement == kPlacementDevice;
  });
}

namespace {
// A protocol_desc entry maps to the rules for that transport. The device-only ub_ctp rule is ordered only when
// ub_ctp:device is configured, and it always stays ahead of the group rule at the same position.
bool RuleMatchesProtocolDesc(const MatchRule *rule, const std::string &entry, bool has_ub_device) {
  const auto split_pos = entry.find(':');
  const std::string protocol = entry.substr(0U, split_pos);
  if (protocol == kProtocolUbCtp) {
    if (rule->rule_type == MatchRuleType::GROUP) {
      return true;
    }
    return has_ub_device && rule == &kSameInstanceUbCtpDeviceOnlyRule;
  }
  if (protocol == kProtocolUbmem) {
    return rule->protocol != nullptr && rule->protocol == kProtocolUbmem && rule->placement == kPlacementDevice;
  }
  if (split_pos == std::string::npos) {
    return false;
  }
  return rule->protocol != nullptr && rule->protocol == protocol && rule->placement == entry.substr(split_pos + 1U);
}

// The rules the selection tries: the device-only rule when it applies, then the rule table of the instance
// relation. A non-empty protocol_desc reorders them by its writing order; rules with no configured entry do not
// take part in selection.
std::vector<const MatchRule *> OrderedCandidates(const std::vector<EndpointConfig> &local,
                                                 const std::vector<EndpointConfig> &remote, bool cross_instance,
                                                 const std::vector<std::string> &protocol_desc) {
  std::vector<const MatchRule *> candidates;
  if (!cross_instance && AreUbCtpEndpointsAllDevice(local) && AreUbCtpEndpointsAllDevice(remote)) {
    candidates.push_back(&kSameInstanceUbCtpDeviceOnlyRule);
  }
  const MatchRule *rules = cross_instance ? kCrossInstanceRules : kSameInstanceRules;
  const size_t rule_count = cross_instance ? sizeof(kCrossInstanceRules) / sizeof(kCrossInstanceRules[0])
                                           : sizeof(kSameInstanceRules) / sizeof(kSameInstanceRules[0]);
  for (size_t i = 0; i < rule_count; ++i) {
    candidates.push_back(&rules[i]);
  }
  if (protocol_desc.empty()) {
    return candidates;
  }
  const std::string ub_device_entry = EndpointGeneratorBase::BuildProtocolDescKey(kProtocolUbCtp, kPlacementDevice);
  const bool has_ub_device =
      std::find(protocol_desc.begin(), protocol_desc.end(), ub_device_entry) != protocol_desc.end();
  std::vector<const MatchRule *> ordered;
  ordered.reserve(candidates.size());
  std::vector<bool> added(candidates.size(), false);
  for (const auto &entry : protocol_desc) {
    for (size_t i = 0; i < candidates.size(); ++i) {
      if (!added[i] && RuleMatchesProtocolDesc(candidates[i], entry, has_ub_device)) {
        ordered.push_back(candidates[i]);
        added[i] = true;
      }
    }
  }
  return ordered;
}
}  // namespace

const char *EndpointMatcher::TransportKindToString(TransportKind type) {
  switch (type) {
    case TransportKind::DIRECT:
      return "DIRECT";
    case TransportKind::UB:
      return "UB";
    default:
      return "UNKNOWN";
  }
}

namespace {
bool NpuLocalIdsMatch(const MatchKey &stored, const MatchKey &query) {
  if (stored.local_id < 0 || query.local_id < 0 || stored.server_id != query.server_id) {
    return false;
  }
  return stored.dst_eid == FormatNpuDstEid(query.local_id) && query.own_dst_eid == FormatNpuDstEid(stored.local_id);
}
}  // namespace

bool MatchKey::Matches(const MatchKey &query) const {
  const bool both_dst = !dst_eid.empty() && !query.dst_eid.empty();
  const bool npu_hit = both_dst && dst_eid != query.dst_eid && NpuLocalIdsMatch(*this, query);
  if (both_dst && dst_eid != query.dst_eid && !npu_hit) {
    return false;
  }
  if (!npu_hit && plane != query.plane) {
    return false;
  }
  if (placement != query.placement) {
    return false;
  }
  return true;
}

void EndpointMatcher::BuildMatchMap(const std::vector<EndpointConfig> &endpoints,
                                    std::map<MatchKey, EndpointConfig> &out) {
  for (const auto &ep : endpoints) {
    if (IsUbProtocol(ep.protocol)) {
      MatchKey key{ep.dst_eid, ep.plane, ep.placement, ep.device_info.local_id, std::string{}, ep.server_id};
      out[key] = ep;
    }
  }
}

bool EndpointMatcher::IsCrossInstance(const std::vector<EndpointConfig> &local,
                                      const std::vector<EndpointConfig> &remote) {
  return local[0].net_instance_id != remote[0].net_instance_id;
}

std::map<MatchKey, EndpointConfig>::const_iterator EndpointMatcher::FindMatchingKey(
    const std::map<MatchKey, EndpointConfig> &map, const MatchKey &query) {
  for (auto it = map.begin(); it != map.end(); ++it) {
    if (it->first.Matches(query)) {
      return it;
    }
  }
  return map.end();
}

Status EndpointMatcher::TryMatchSingle(const std::vector<EndpointConfig> &local,
                                       const std::vector<EndpointConfig> &remote, const std::string &protocol,
                                       const std::string &placement, CommType type, std::vector<EndpointPair> &pairs) {
  auto is_matched = [&protocol, &placement](const EndpointConfig &endpoint) {
    return endpoint.protocol == protocol && endpoint.placement == placement;
  };
  auto local_it = std::find_if(local.begin(), local.end(), is_matched);
  if (local_it == local.end()) {
    return FAILED;
  }
  auto remote_it =
      std::find_if(remote.begin(), remote.end(), [&is_matched, &local_it, &protocol](const EndpointConfig &ep) {
        return is_matched(ep) && (protocol != kProtocolPcie || ep.server_id == local_it->server_id);
      });
  if (remote_it != remote.end()) {
    pairs.push_back({*local_it, *remote_it, type});
    return SUCCESS;
  }
  return FAILED;
}

Status EndpointMatcher::TryMatchUb(const EndpointConfig &local, const std::map<MatchKey, EndpointConfig> &peers,
                                   std::map<CommType, bool> &expected, uint32_t &count,
                                   std::vector<EndpointPair> &pairs) {
  if (!IsUbProtocol(local.protocol)) {
    return SUCCESS;
  }
  for (const auto &placement : {kPlacementDevice, kPlacementHost}) {
    MatchKey key{local.comm_id, local.plane, placement, local.device_info.local_id, local.dst_eid, local.server_id};
    auto it = FindMatchingKey(peers, key);
    if (it != peers.end()) {
      CommType type = ParseCommType(local.placement, it->second.placement);
      if (!expected[type]) {
        pairs.push_back({local, it->second, type});
        expected[type] = true;
        count++;
      }
    }
  }
  return SUCCESS;
}

Status EndpointMatcher::TryMatchH2rHLoopback(const EndpointConfig &local, const std::vector<EndpointConfig> &remote,
                                             std::map<CommType, bool> &expected, uint32_t &count,
                                             std::vector<EndpointPair> &pairs) {
  if (!IsUbProtocol(local.protocol) || local.placement != kPlacementHost || local.server_id.empty() ||
      expected[CommType::COMM_TYPE_UB_H2H]) {
    return SUCCESS;
  }
  auto is_loopback_peer = [&local](const EndpointConfig &peer) {
    return IsUbProtocol(peer.protocol) && peer.protocol == local.protocol && peer.placement == kPlacementHost &&
           peer.plane == local.plane && peer.server_id == local.server_id;
  };
  auto remote_it = std::find_if(remote.begin(), remote.end(), is_loopback_peer);
  if (remote_it == remote.end()) {
    return SUCCESS;
  }

  EndpointConfig loopback_local = local;
  loopback_local.comm_id = remote_it->comm_id;
  pairs.push_back({loopback_local, *remote_it, CommType::COMM_TYPE_UB_H2H});
  expected[CommType::COMM_TYPE_UB_H2H] = true;
  count++;
  return SUCCESS;
}

void EndpointMatcher::MatchD2D(const std::vector<EndpointConfig> &local,
                               const std::map<MatchKey, EndpointConfig> &peers, LinkType priority,
                               std::vector<EndpointPair> &pairs) {
  std::vector<EndpointConfig> candidates;
  for (const auto &ep : local) {
    if (IsUbCtpEndpoint(ep) && ep.placement == kPlacementDevice) {
      candidates.push_back(ep);
    }
  }
  std::stable_sort(candidates.begin(), candidates.end(), [priority](const EndpointConfig &a, const EndpointConfig &b) {
    const auto a_rank = LinkRank(a, priority);
    const auto b_rank = LinkRank(b, priority);
    return a_rank != b_rank ? a_rank < b_rank : a.plane < b.plane;
  });
  const char *selected = "NONE";
  for (const auto &ep : candidates) {
    MatchKey query{ep.comm_id, ep.plane, kPlacementDevice, ep.device_info.local_id, ep.dst_eid, ep.server_id};
    const auto it = FindMatchingKey(peers, query);
    if (it != peers.end()) {
      pairs.push_back({ep, it->second, CommType::COMM_TYPE_UB_D2D});
      selected = EndpointLinkType(ep);
      break;
    }
  }
  LogD2DSelection(candidates, peers, priority, selected);
}

Status EndpointMatcher::TryMatchGroup(const std::vector<EndpointConfig> &local,
                                      const std::vector<EndpointConfig> &remote, std::vector<EndpointPair> &pairs,
                                      LinkType priority) {
  std::map<CommType, bool> expected = {{CommType::COMM_TYPE_UB_D2D, false},
                                       {CommType::COMM_TYPE_UB_H2D, false},
                                       {CommType::COMM_TYPE_UB_D2H, false},
                                       {CommType::COMM_TYPE_UB_H2H, false}};
  std::map<MatchKey, EndpointConfig> peers;
  BuildMatchMap(remote, peers);
  MatchD2D(local, peers, priority, pairs);
  uint32_t count = static_cast<uint32_t>(pairs.size());
  // D2D has already been attempted in link priority order; preserve the old order for all other directions.
  expected[CommType::COMM_TYPE_UB_D2D] = true;
  auto sorted_local = local;
  // Prefer non-empty dst_eid, then ascending plane; preserve input order when both priorities are equal.
  std::stable_sort(sorted_local.begin(), sorted_local.end(), [](const EndpointConfig &a, const EndpointConfig &b) {
    if (a.dst_eid.empty() != b.dst_eid.empty()) {
      return !a.dst_eid.empty();
    }
    return a.plane < b.plane;
  });
  for (const auto &ep : sorted_local) {
    HIXL_CHK_STATUS_RET(TryMatchH2rHLoopback(ep, remote, expected, count, pairs),
                        "[EndpointMatcher] TryMatchH2rHLoopback failed, plane:%s, expected:%zu", ep.plane.c_str(),
                        expected.size());
    if (count == kMaxUbCsClientNum) {
      return SUCCESS;
    }
    HIXL_CHK_STATUS_RET(TryMatchUb(ep, peers, expected, count, pairs),
                        "[EndpointMatcher] TryMatchUb failed, plane:%s, expected:%zu", ep.plane.c_str(),
                        expected.size());
    if (count == kMaxUbCsClientNum) {
      return SUCCESS;
    }
  }
  return count > 0 ? SUCCESS : FAILED;
}

Status EndpointMatcher::TryMatchUbCtpD2DOnlyByGroup(const std::vector<EndpointConfig> &local,
                                                    const std::vector<EndpointConfig> &remote,
                                                    std::vector<EndpointPair> &pairs, LinkType priority) {
  std::vector<EndpointPair> group_pairs;
  if (TryMatchGroup(local, remote, group_pairs, priority) != SUCCESS) {
    return FAILED;
  }
  if (group_pairs.size() != 1U || group_pairs[0].type != CommType::COMM_TYPE_UB_D2D ||
      !IsUbCtpEndpoint(group_pairs[0].local) || !IsUbCtpEndpoint(group_pairs[0].remote)) {
    return FAILED;
  }
  pairs = std::move(group_pairs);
  return SUCCESS;
}

Status EndpointMatcher::TryOneMatchRule(const std::vector<EndpointConfig> &local,
                                        const std::vector<EndpointConfig> &remote, std::vector<EndpointPair> &pairs,
                                        TransportKind &transport_kind, LinkType priority, const MatchRule &rule,
                                        bool log_selected) {
  Status status = FAILED;
  pairs.clear();
  switch (rule.rule_type) {
    case MatchRuleType::GROUP:
      status = TryMatchGroup(local, remote, pairs, priority);
      break;
    case MatchRuleType::SINGLE:
      if (rule.protocol == kProtocolUbCtp && rule.type == CommType::COMM_TYPE_UB_D2D) {
        status = TryMatchUbCtpD2DOnlyByGroup(local, remote, pairs, priority);
      } else {
        status = TryMatchSingle(local, remote, rule.protocol, rule.placement, rule.type, pairs);
      }
      break;
    default:
      break;
  }
  if (status != SUCCESS) {
    return status;
  }
  transport_kind = rule.transport_kind;
  if (!log_selected) {
    return SUCCESS;
  }
  const char *selected_protocol = (rule.protocol == nullptr) ? "ub_group" : rule.protocol;
  const char *selected_placement = (rule.placement == nullptr) ? "mixed" : rule.placement;
  HIXL_EVENT("EndpointMatcher selected link, transport:%s, reason:%s, protocol:%s, placement:%s, comm_type:%s",
             TransportKindToString(rule.transport_kind), rule.reason, selected_protocol, selected_placement,
             CommTypeToString(rule.type));
  LogMatchedEndpoints(pairs, transport_kind);
  return SUCCESS;
}

Status EndpointMatcher::TryMatchByPriority(const std::vector<EndpointConfig> &local,
                                           const std::vector<EndpointConfig> &remote, std::vector<EndpointPair> &pairs,
                                           TransportKind &transport_kind, LinkType priority,
                                           const std::vector<std::string> &protocol_desc) {
  const bool cross_instance = IsCrossInstance(local, remote);
  const auto candidates = OrderedCandidates(local, remote, cross_instance, protocol_desc);
  for (const MatchRule *rule : candidates) {
    if (TryOneMatchRule(local, remote, pairs, transport_kind, priority, *rule) == SUCCESS) {
      return SUCCESS;
    }
  }
  LogEndpointMatchFailure(local, remote, cross_instance);
  HIXL_LOGE(PARAM_INVALID,
            "Failed to find matched endpoints. Check: 1) both ends use the same protocol; "
            "2) device ip is configured on both ends.");
  return PARAM_INVALID;
}

void EndpointMatcher::LogMatchedEndpoints(const std::vector<EndpointPair> &pairs, TransportKind transport_kind) {
  HIXL_EVENT("EndpointMatcher selected transport:%s, matched pairs:%zu", TransportKindToString(transport_kind),
             pairs.size());
  for (size_t i = 0; i < pairs.size(); ++i) {
    const auto &pair = pairs[i];
    HIXL_EVENT("EndpointMatcher pair[%zu], comm_type:%s, local_endpoint:{%s}, remote_endpoint:{%s}", i,
               CommTypeToString(pair.type), pair.local.ToString().c_str(), pair.remote.ToString().c_str());
  }
}

Status EndpointMatcher::PrepareMatch(const std::vector<EndpointConfig> &local,
                                     const std::vector<EndpointConfig> &remote,
                                     const GlobalResourceConfig &global_config, LinkType &priority,
                                     std::vector<std::string> &protocol_desc) {
  const auto &priorities = global_config.comm_resource_config.link_priority;
  priority = priorities.has_value() && !priorities->empty() ? priorities->front() : LinkType::PEER2NET;
  const auto &desc = global_config.comm_resource_config.protocol_desc;
  // HCCL_INTRA_ROCE_ENABLE=1 restricts transfers to RoCE; protocol_desc is then neither validated nor ordered.
  protocol_desc = IsIntraRoceEnabled() ? std::vector<std::string>{} : desc.value_or(std::vector<std::string>{});
  if (!protocol_desc.empty()) {
    std::string order;
    for (const auto &entry : protocol_desc) {
      order.append(order.empty() ? "" : ",").append(entry);
    }
    std::set<std::string> desc_set;
    HIXL_CHK_STATUS_RET(EndpointGeneratorBase::ParseProtocolDesc(protocol_desc, desc_set),
                        "EndpointMatcher invalid protocol_desc:%s, expect ub_ctp, ubmem or protocol:placement",
                        order.c_str());
    if (protocol_desc.size() > 1U) {
      HIXL_EVENT("EndpointMatcher protocol_desc order:%s", order.c_str());
    }
  }
  HIXL_CHK_BOOL_RET_STATUS(!local.empty() && !remote.empty(), PARAM_INVALID,
                           "EndpointMatcher requires non-empty local and remote endpoints, local_count:%zu, "
                           "remote_count:%zu",
                           local.size(), remote.size());
  size_t invalid_index = 0U;
  std::string invalid_eid;
  HIXL_CHK_BOOL_RET_STATUS(!FindInvalidFm16DstEid(local, invalid_index, invalid_eid), PARAM_INVALID,
                           "EndpointMatcher invalid local FM16 dst_eid, dst_eid=%s, expected npu:<topo id 0-15>, "
                           "index:%zu, local_count:%zu",
                           invalid_eid.c_str(), invalid_index, local.size());
  invalid_index = 0U;
  invalid_eid.clear();
  HIXL_CHK_BOOL_RET_STATUS(!FindInvalidFm16DstEid(remote, invalid_index, invalid_eid), PARAM_INVALID,
                           "EndpointMatcher invalid remote FM16 dst_eid, dst_eid=%s, expected npu:<topo id 0-15>, "
                           "index:%zu, remote_count:%zu",
                           invalid_eid.c_str(), invalid_index, remote.size());
  const bool cross_instance = IsCrossInstance(local, remote);
  HIXL_EVENT("EndpointMatcher select start, cross_instance:%d, local_net_instance:%s, remote_net_instance:%s",
             static_cast<int32_t>(cross_instance), local[0].net_instance_id.c_str(), remote[0].net_instance_id.c_str());
  return SUCCESS;
}

Status EndpointMatcher::MatchEndpoints(const std::vector<EndpointConfig> &local,
                                       const std::vector<EndpointConfig> &remote,
                                       std::vector<EndpointPair> &matched_pairs, TransportKind &transport_kind,
                                       const GlobalResourceConfig &global_config) {
  LinkType priority = LinkType::PEER2NET;
  std::vector<std::string> protocol_desc;
  HIXL_CHK_STATUS_RET(PrepareMatch(local, remote, global_config, priority, protocol_desc),
                      "EndpointMatcher prepare match failed");
  return TryMatchByPriority(local, remote, matched_pairs, transport_kind, priority, protocol_desc);
}

namespace {
std::string PlanProtocol(const MatchRule &rule) {
  if (rule.protocol == nullptr) {
    return "ub_group";
  }
  return EndpointGeneratorBase::BuildProtocolDescKey(rule.protocol, rule.placement);
}
}  // namespace

Status EndpointMatcher::MatchRoutePlans(const std::vector<EndpointConfig> &local,
                                        const std::vector<EndpointConfig> &remote, std::vector<RoutePlan> &plans,
                                        const GlobalResourceConfig &global_config) {
  plans.clear();
  LinkType priority = LinkType::PEER2NET;
  std::vector<std::string> protocol_desc;
  HIXL_CHK_STATUS_RET(PrepareMatch(local, remote, global_config, priority, protocol_desc),
                      "EndpointMatcher prepare match failed");
  const bool cross_instance = IsCrossInstance(local, remote);
  const auto candidates = OrderedCandidates(local, remote, cross_instance, protocol_desc);
  std::vector<EndpointPair> pairs;
  TransportKind transport_kind = TransportKind::DIRECT;
  bool device_only_matched = false;
  for (const MatchRule *rule : candidates) {
    // The device-only ub_ctp rule already covers the D2D group transport; the group rule would duplicate it.
    if (device_only_matched && rule->rule_type == MatchRuleType::GROUP) {
      continue;
    }
    const size_t log_index = plans.size();
    if (TryOneMatchRule(local, remote, pairs, transport_kind, priority, *rule, log_index == 0U) != SUCCESS) {
      continue;
    }
    device_only_matched = device_only_matched || rule == &kSameInstanceUbCtpDeviceOnlyRule;
    plans.push_back({PlanProtocol(*rule), transport_kind, pairs});
  }
  if (plans.empty()) {
    LogEndpointMatchFailure(local, remote, cross_instance);
    HIXL_LOGE(PARAM_INVALID,
              "Failed to find matched endpoints. Check: 1) both ends use the same protocol; "
              "2) device ip is configured on both ends.");
    return PARAM_INVALID;
  }
  HIXL_EVENT("EndpointMatcher route plans:%zu", plans.size());
  return SUCCESS;
}

}  // namespace hixl
