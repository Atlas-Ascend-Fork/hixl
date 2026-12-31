/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "endpoint_generator_v2.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iterator>
#include <set>
#include <sstream>
#include <string>

#include "acl/acl.h"
#include "acl/acl_rt.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "dcmi_proxy.h"
#include "dsmi_proxy.h"
#include "endpoint_generator_base.h"
#include "host_roce_endpoint_generator.h"
#include "local_comm_res_generator_v1.h"
#include "pcie_endpoint_generator.h"

namespace hixl {
namespace {

constexpr size_t kUbgEidMarkerByteIndex = 7U;
constexpr uint8_t kUbgEidMarkerMask = 0xC0U;
constexpr uint8_t kUbgEidMarkerValue = 0x80U;
constexpr size_t kEidHexStrLen = COMM_ADDR_EID_LEN * 2U;
constexpr int32_t kSetwWidth = 2;
constexpr const char kRoceHostProtocolDesc[] = "roce:host";

// protocol_desc parsing mode, only relevant to the default (ScaleOut) generation flow.
enum class ProtocolDescMode { kNone, kUboe, kUbg, kConflict };

constexpr uint32_t kInterconTypeUboeOverSwitch = 0U;  // SWITCH David -> UB_RTP -> 5808 UBoE superplane.
constexpr uint32_t kInterconTypeRoceOverNpu = 1U;     // NPU 1825 RoCE, also the driver default.
constexpr uint32_t kInterconTypeUboeOverNpu = 2U;     // NPU David UBoE.
constexpr uint32_t kInterconTypeRoceOverCpu = 3U;     // CPU Host NIC RoCE.
constexpr uint32_t kInterconTypeUbgOverNpu = 4U;      // NPU David UB_RTP.

bool IsRoceInterconType(uint32_t intercon_type) {
  return intercon_type == kInterconTypeRoceOverNpu || intercon_type == kInterconTypeRoceOverCpu;
}

bool IsUboeInterconType(uint32_t intercon_type) {
  return intercon_type == kInterconTypeUboeOverSwitch || intercon_type == kInterconTypeUboeOverNpu;
}

bool IsUbgInterconType(uint32_t intercon_type) {
  return intercon_type == kInterconTypeUbgOverNpu;
}

ProtocolDescMode ParseProtocolDescMode(const std::vector<std::string> &protocol_desc) {
  if (protocol_desc.empty()) {
    return ProtocolDescMode::kNone;
  }
  const bool has_uboe = std::find(protocol_desc.begin(), protocol_desc.end(), kUboeProtocolDesc) != protocol_desc.end();
  const bool has_ub_rtp =
      std::find(protocol_desc.begin(), protocol_desc.end(), kUbRtpProtocolDesc) != protocol_desc.end();
  if (has_uboe && has_ub_rtp) {
    return ProtocolDescMode::kConflict;
  }
  if (has_uboe) {
    return ProtocolDescMode::kUboe;
  }
  if (has_ub_rtp) {
    return ProtocolDescMode::kUbg;
  }
  return ProtocolDescMode::kNone;
}

Status GetScaleOutNetInstanceId(int32_t logic_dev_id, std::string &net_instance_id) {
  DcmiSpodInfo spod_info = {};
  uint32_t buf_size = sizeof(DcmiSpodInfo);
  HIXL_CHK_STATUS_RET(DcmiProxy::GetDeviceInfo(static_cast<uint32_t>(logic_dev_id), kDcmiMainCmdChipInf,
                                               kDcmiSubCmdSpodInfo, &spod_info, &buf_size),
                      "Failed to get spod info for ScaleOut net_instance_id, logic_dev_id=%d", logic_dev_id);
  net_instance_id = std::string(kSuperPodNetInstancePrefix) + std::to_string(spod_info.super_pod_id);
  return SUCCESS;
}

std::string ConvertEidToString(const unsigned char *raw, size_t len) {
  std::ostringstream oss;
  oss << std::hex << std::setfill('0');
  for (size_t i = 0; i < len; ++i) {
    oss << std::setw(kSetwWidth) << static_cast<uint32_t>(raw[i]);
  }
  return oss.str();
}

bool IsUbgEid(const DcmiUrmaEidInfo &eid_info) {
  // Example: ...0a80... has marker byte 0x80. High two bits 10 means UB_RTP, 11 means UBoE.
  return (eid_info.eid.raw[kUbgEidMarkerByteIndex] & kUbgEidMarkerMask) == kUbgEidMarkerValue;
}

Status GetUbgEidFromDcmi(uint32_t logic_id, std::string &eid) {
  HIXL_LOGI("[GetUbgEidFromDcmi] start, logic_id=%u", logic_id);
  uint32_t dev_cnt = 0;
  HIXL_CHK_STATUS_RET(DcmiProxy::GetUrmaDeviceCnt(logic_id, &dev_cnt), "GetUrmaDeviceCnt failed, logic_id=%u",
                      logic_id);
  for (uint32_t dev_index = 0; dev_index < dev_cnt; ++dev_index) {
    DcmiUrmaEidInfo eid_list[kMaxEidPerUe];
    int32_t eid_cnt = kMaxEidPerUe;
    HIXL_CHK_STATUS_RET(DcmiProxy::GetEidList(logic_id, static_cast<int32_t>(dev_index), eid_list, &eid_cnt),
                        "GetEidList failed, logic_id=%u, urma_dev_index=%u", logic_id, dev_index);
    HIXL_CHK_BOOL_RET_STATUS(eid_cnt >= 0 && eid_cnt <= kMaxEidPerUe, FAILED,
                             "GetEidList returned invalid eid_cnt=%d, expected range:[0, %d], logic_id=%u, "
                             "urma_dev_index=%u",
                             eid_cnt, kMaxEidPerUe, logic_id, dev_index);
    for (int32_t eid_index = 0; eid_index < eid_cnt; ++eid_index) {
      if (std::all_of(eid_list[eid_index].eid.raw, eid_list[eid_index].eid.raw + kDcmiUrmaEidSize,
                      [](uint8_t byte) { return byte == 0; })) {
        continue;
      }
      if (IsUbgEid(eid_list[eid_index])) {
        eid = ConvertEidToString(eid_list[eid_index].eid.raw, sizeof(eid_list[eid_index].eid.raw));
        HIXL_LOGI("[GetUbgEidFromDcmi] found UB_RTP EID, logic_id=%u, eid=%s", logic_id, eid.c_str());
        return SUCCESS;
      }
    }
  }
  HIXL_EVENT("[EndpointGeneratorV2] UB_RTP EID not found, logic_id=%u, dev_cnt=%u", logic_id, dev_cnt);
  return FAILED;
}

Status GetUboeIp(std::string &ip) {
  int32_t dev_id = 0;
  HIXL_CHK_ACL_RET(aclrtGetDevice(&dev_id));

  int32_t dev_logic_id = dev_id;
  HIXL_CHK_ACL_RET(aclrtGetLogicDevIdByUserDevId(dev_id, &dev_logic_id));

  uint32_t slot_id = 0;
  auto get_ret = DsmiProxy::GetDevSlotId(dev_logic_id, slot_id);
  if (get_ret != SUCCESS) {
    HIXL_LOGW("failed to get dev slot_id, use dev_logic_id instead, ret=%u, dev_logic_id=%d", get_ret, dev_logic_id);
    slot_id = static_cast<uint32_t>(dev_logic_id);
  }
  return GetBondIpAddress(dev_logic_id, slot_id, ip);
}

Status GenDefaultUboeEndpointConfig(int32_t logic_dev_id, EndpointConfig &endpoint_config) {
  std::string uboe_ip;
  if (GetUboeIp(uboe_ip) != SUCCESS) {
    return FAILED;
  }
  endpoint_config.protocol = kProtocolUboe;
  endpoint_config.comm_id = uboe_ip;
  endpoint_config.placement = kPlacementDevice;
  HIXL_CHK_STATUS_RET(GetScaleOutNetInstanceId(logic_dev_id, endpoint_config.net_instance_id),
                      "GetScaleOutNetInstanceId failed");
  HIXL_EVENT("[EndpointGeneratorV2] GenDefaultUboeEndpointConfig, ip=%s, net_instance_id=%s", uboe_ip.c_str(),
             endpoint_config.net_instance_id.c_str());
  return SUCCESS;
}

Status GenDefaultUbgEndpointConfig(int32_t logic_dev_id, EndpointConfig &endpoint_config) {
  uint32_t logic_id = static_cast<uint32_t>(logic_dev_id);
  std::string eid;
  if (GetUbgEidFromDcmi(logic_id, eid) != SUCCESS) {
    return FAILED;
  }
  endpoint_config.protocol = kProtocolUbRtp;
  endpoint_config.comm_id = eid;
  endpoint_config.placement = kPlacementDevice;
  HIXL_CHK_STATUS_RET(GetScaleOutNetInstanceId(logic_dev_id, endpoint_config.net_instance_id),
                      "GetScaleOutNetInstanceId failed");
  HIXL_EVENT("[EndpointGeneratorV2] GenDefaultUbRtpEndpointConfig, eid=%s, net_instance_id=%s", eid.c_str(),
             endpoint_config.net_instance_id.c_str());
  return SUCCESS;
}

Status GenerateScaleOutEndpointByInterconType(int32_t user_dev_id, std::vector<EndpointConfig> &endpoint_list) {
  int32_t logic_dev_id = 0;
  HIXL_CHK_ACL_RET(aclrtGetLogicDevIdByUserDevId(user_dev_id, &logic_dev_id));
  // When DSMI InterconType is not ready, fall back to UB auto-gen; empty endpoint_list is handled by the caller.
  if (!DsmiProxy::IsInterconTypeSupported()) {
    HIXL_LOGW(
        "[EndpointGeneratorV2] DSMI InterconType not supported yet, fallback to existing UB generation, "
        "user_dev_id=%d, logic_dev_id=%d",
        user_dev_id, logic_dev_id);
    return SUCCESS;
  }
  uint32_t intercon_type = 0U;
  HIXL_CHK_STATUS_RET(DsmiProxy::GetInterconType(logic_dev_id, intercon_type), "GetInterconType failed");
  HIXL_EVENT("[EndpointGeneratorV2] DSMI InterconType=%u for user_dev_id=%d, logic_dev_id=%d", intercon_type,
             user_dev_id, logic_dev_id);
  if (IsUbgInterconType(intercon_type)) {
    EndpointConfig ubg_endpoint{};
    if (GenDefaultUbgEndpointConfig(logic_dev_id, ubg_endpoint) != SUCCESS) {
      HIXL_LOGW("[EndpointGeneratorV2] UB_RTP not available, skip ScaleOut, fallback to UB, logic_dev_id=%d",
                logic_dev_id);
      return SUCCESS;
    }
    endpoint_list.emplace_back(std::move(ubg_endpoint));
    return SUCCESS;
  }
  if (IsUboeInterconType(intercon_type)) {
    EndpointConfig uboe_endpoint{};
    if (GenDefaultUboeEndpointConfig(logic_dev_id, uboe_endpoint) != SUCCESS) {
      HIXL_LOGW("[EndpointGeneratorV2] UBoE not available, skip ScaleOut, fallback to UB, logic_dev_id=%d",
                logic_dev_id);
      return SUCCESS;
    }
    endpoint_list.emplace_back(std::move(uboe_endpoint));
    return SUCCESS;
  }
  if (IsRoceInterconType(intercon_type)) {
    HIXL_EVENT("[EndpointGeneratorV2] InterconType=%u is RoCE, keep existing UB generation", intercon_type);
    return SUCCESS;
  }
  HIXL_LOGE(FAILED,
            "Unsupported DSMI InterconType=%u for ScaleOut auto endpoint generation, user_dev_id=%d, "
            "logic_dev_id=%d, supported range:[0, 4]",
            intercon_type, user_dev_id, logic_dev_id);
  return FAILED;
}

Status GenScaleOutByProtocolDesc(int32_t device_id, const std::vector<std::string> &protocol_desc,
                                 std::vector<EndpointConfig> &endpoint_list) {
  const ProtocolDescMode mode = ParseProtocolDescMode(protocol_desc);
  HIXL_CHK_BOOL_RET_STATUS(mode != ProtocolDescMode::kConflict, PARAM_INVALID,
                           "protocol_desc cannot contain both %s and %s", kUbRtpProtocolDesc, kUboeProtocolDesc);
  if (mode != ProtocolDescMode::kUboe && mode != ProtocolDescMode::kUbg) {
    return SUCCESS;
  }
  int32_t logic_dev_id = 0;
  HIXL_CHK_ACL_RET(aclrtGetLogicDevIdByUserDevId(device_id, &logic_dev_id));
  if (DsmiProxy::IsInterconTypeSupported()) {
    uint32_t intercon_type = 0U;
    HIXL_CHK_STATUS_RET(DsmiProxy::GetInterconType(logic_dev_id, intercon_type), "GetInterconType failed");
    const bool match =
        (mode == ProtocolDescMode::kUbg) ? IsUbgInterconType(intercon_type) : IsUboeInterconType(intercon_type);
    const char *desc = (mode == ProtocolDescMode::kUbg) ? kUbRtpProtocolDesc : kUboeProtocolDesc;
    HIXL_CHK_BOOL_RET_STATUS(match, FAILED, "protocol_desc=%s conflicts with InterconType=%u", desc, intercon_type);
  }
  EndpointConfig endpoint{};
  if (mode == ProtocolDescMode::kUbg) {
    HIXL_CHK_STATUS_RET(GenDefaultUbgEndpointConfig(logic_dev_id, endpoint), "GenDefaultUbgEndpointConfig failed");
  } else {
    HIXL_CHK_STATUS_RET(GenDefaultUboeEndpointConfig(logic_dev_id, endpoint), "GenDefaultUboeEndpointConfig failed");
  }
  endpoint_list.emplace_back(std::move(endpoint));
  return SUCCESS;
}

// Generate ScaleOut endpoints from protocol_desc (auto-select by InterconType when empty).
Status GenAutoScaleOutEndpoints(int32_t device_id, const std::vector<std::string> &protocol_desc,
                                std::vector<EndpointConfig> &endpoint_list) {
  if (protocol_desc.empty()) {
    return GenerateScaleOutEndpointByInterconType(device_id, endpoint_list);
  }
  return GenScaleOutByProtocolDesc(device_id, protocol_desc, endpoint_list);
}

struct ProtocolDescNeeds {
  bool pcie = false;
  bool ub_ctp = false;
  LocalCommResGenerateMode ub_mode = LocalCommResGenerateMode::kDeviceOnly;
};

Status ResolveProtocolDescNeeds(const std::vector<std::string> &protocol_desc, ProtocolDescNeeds &needs) {
  if (protocol_desc.empty()) {
    needs.pcie = true;
    needs.ub_ctp = true;
    return SUCCESS;
  }
  std::set<std::string> desc_set;
  HIXL_CHK_STATUS_RET(EndpointGeneratorBase::ParseProtocolDesc(protocol_desc, desc_set), "ParseProtocolDesc failed");
  needs.pcie = desc_set.count(EndpointGeneratorBase::BuildProtocolDescKey(kProtocolPcie, kPlacementDevice)) > 0U;
  const std::string device_key = EndpointGeneratorBase::BuildProtocolDescKey(kProtocolUbCtp, kPlacementDevice);
  const std::string host_key = EndpointGeneratorBase::BuildProtocolDescKey(kProtocolUbCtp, kPlacementHost);
  needs.ub_ctp = desc_set.count(device_key) > 0U || desc_set.count(host_key) > 0U;
  if (desc_set.count(host_key) > 0U) {
    needs.ub_mode = LocalCommResGenerateMode::kDeviceAndHost;
  }
  return SUCCESS;
}

// Best effort applies only when the caller did not supply a topo file.
// GetMainboardId is only used to choose that default file. A caller-supplied path skips the query,
// and a failed parse of that path fails the caller even when protocol_desc is empty.
Status LoadAutoGenDeviceTopo(int32_t phy_id, const std::string &explicit_path, bool best_effort, TopoData &topo_data,
                             Fm16SpodSnapshot &snapshot) {
  topo_data = TopoData{};
  snapshot = Fm16SpodSnapshot{};
  std::string resolved = explicit_path;
  Status ret = SUCCESS;
  if (resolved.empty()) {
    ret = ResolveDefaultLocalCommResPaths(phy_id, resolved, snapshot);
  }
  if (ret == SUCCESS) {
    ret = ParseTopoFile(resolved, topo_data);
  }
  if (ret == SUCCESS) {
    if (explicit_path.empty()) {
      HIXL_CHK_STATUS_RET(GetMainboardId(phy_id, topo_data.mainboard_id),
                          "[EndpointGeneratorV2] GetMainboardId failed, phy_id=%d", phy_id);
    }
    if (topo_data.is_fm16 && !snapshot.loaded) {
      HIXL_CHK_STATUS_RET(LoadFm16SpodSnapshot(phy_id, snapshot),
                          "[EndpointGeneratorV2] failed to load FM16 SPOD snapshot, phy_id=%d", phy_id);
    }
    return SUCCESS;
  }
  topo_data = TopoData{};
  snapshot = Fm16SpodSnapshot{};
  if (best_effort) {
    HIXL_EVENT("[EndpointGeneratorV2] device topo is unavailable, continue auto generation, phy_id=%d, path=%s", phy_id,
               resolved.c_str());
    return SUCCESS;
  }
  HIXL_LOGE(ret, "[EndpointGeneratorV2] device topo parse failed, phy_id=%d, path=%s", phy_id, resolved.c_str());
  return ret;
}

void MergeLocalCommRes(LocalCommRes &local_comm_res, std::vector<EndpointConfig> &endpoint_list) {
  for (auto &ep : local_comm_res.endpoint_list) {
    if (ep.server_id.empty()) {
      ep.server_id = local_comm_res.server_id;
    }
    endpoint_list.emplace_back(std::move(ep));
  }
}

// Append a device ubmem endpoint when protocol_desc requests ubmem.
// comm_id is the physical device id. net_instance_id always comes from the local SuperPoD, the
// same contract the generated ScaleOut device endpoints follow; server_id is inherited from the
// already generated list when it is not empty.
Status AppendRequestedUbMemEndpoint(int32_t user_dev_id, int32_t phy_id, const std::vector<std::string> &protocol_desc,
                                    std::vector<EndpointConfig> &endpoint_list) {
  if (std::find(protocol_desc.begin(), protocol_desc.end(), kProtocolUbmem) == protocol_desc.end()) {
    return SUCCESS;
  }
  int32_t logic_dev_id = 0;
  HIXL_CHK_ACL_RET(aclrtGetLogicDevIdByUserDevId(user_dev_id, &logic_dev_id));
  EndpointConfig ub{};
  ub.protocol = kProtocolUbmem;
  ub.placement = kPlacementDevice;
  ub.comm_id = std::to_string(phy_id);
  // Keep the device endpoint contract: resolve the local SuperPoD id instead of borrowing the
  // value from endpoint_list.front(); server_id is still inherited for list consistency.
  HIXL_CHK_STATUS_RET(GetScaleOutNetInstanceId(logic_dev_id, ub.net_instance_id),
                      "[EndpointGeneratorV2] failed to resolve ubmem net_instance_id, logic_dev_id=%d", logic_dev_id);
  if (!endpoint_list.empty()) {
    ub.server_id = endpoint_list.front().server_id;
  }
  endpoint_list.emplace_back(std::move(ub));
  HIXL_LOGI("[EndpointGeneratorV2] appended ubmem endpoint, comm_id=%s, net_instance_id=%s",
            endpoint_list.back().comm_id.c_str(), endpoint_list.back().net_instance_id.c_str());
  return SUCCESS;
}

struct UbCtpAppendInput {
  int32_t phy_id;
  const TopoData &topo_data;
  const ProtocolDescNeeds &needs;
  const std::string &user_local_comm_res;
  const Fm16SpodSnapshot &snapshot;
  bool user_provided_topo;
};

// Generate ub_ctp from a parsed topo. With no user topo, a standard card still gets its fixed mesh.
// A user-supplied topo is not replaced by another GetMainboardId query.
Status AppendUbCtpEndpoints(const UbCtpAppendInput &input, std::vector<EndpointConfig> &endpoint_list,
                            size_t &std_card_begin, size_t &std_card_count) {
  if (!input.needs.ub_ctp) {
    return SUCCESS;
  }
  LocalCommRes ub_res;
  if (input.topo_data.path.empty()) {
    if (input.user_provided_topo) {
      HIXL_EVENT("[EndpointGeneratorV2] skip ub_ctp, user topo is unavailable, phy_id=%d", input.phy_id);
      return SUCCESS;
    }
    uint32_t mainboard_id = 0U;
    HIXL_CHK_STATUS_RET(GetMainboardId(input.phy_id, mainboard_id),
                        "[EndpointGeneratorV2] GetMainboardId failed, phy_id=%d", input.phy_id);
    if (!IsStdCardMainboard(mainboard_id)) {
      HIXL_EVENT("[EndpointGeneratorV2] skip ub_ctp, device topo is unavailable, phy_id=%d", input.phy_id);
      return SUCCESS;
    }
    HIXL_CHK_STATUS_RET(GenerateLocalCommRes(input.phy_id, input.needs.ub_mode, input.user_local_comm_res, ub_res),
                        "[EndpointGeneratorV2] standard card UB CTP generation failed, phy_id=%d", input.phy_id);
  } else {
    LocalCommResTopoInput topo_input{input.phy_id, input.topo_data, input.needs.ub_mode, input.user_local_comm_res,
                                     input.snapshot};
    HIXL_CHK_STATUS_RET(GenerateLocalCommResFromTopo(topo_input, ub_res),
                        "[EndpointGeneratorV2] UB CTP generation from topo failed, phy_id=%d", input.phy_id);
  }
  const bool preserve = ub_res.std_card_template;
  const size_t added = ub_res.endpoint_list.size();
  const size_t begin = endpoint_list.size();
  MergeLocalCommRes(ub_res, endpoint_list);
  if (preserve && added > 0U) {
    std_card_begin = begin;
    std_card_count = added;
  }
  return SUCCESS;
}

Status LoadDeviceTopoIfNeeded(int32_t phy_id, const std::string &topo_path,
                              const std::vector<std::string> &protocol_desc, const ProtocolDescNeeds &needs,
                              TopoData &topo_data, Fm16SpodSnapshot &snapshot) {
  if (!needs.pcie && !needs.ub_ctp) {
    return SUCCESS;
  }
  // The mainboard id only selects the default topo file. A user path does not need the query,
  // and a failed query stops generation instead of continuing without a topo.
  // An explicit path is never best effort: illegal JSON must fail Initialize.
  bool best_effort = false;
  if (topo_path.empty()) {
    best_effort = protocol_desc.empty();
    uint32_t mainboard_id = 0U;
    HIXL_CHK_STATUS_RET(GetMainboardId(phy_id, mainboard_id), "[EndpointGeneratorV2] GetMainboardId failed, phy_id=%d",
                        phy_id);
    if (IsStdCardMainboard(mainboard_id) && !needs.pcie) {
      best_effort = true;
    }
  }
  return LoadAutoGenDeviceTopo(phy_id, topo_path, best_effort, topo_data, snapshot);
}

void AppendMovedEndpoints(std::vector<EndpointConfig> &dst, std::vector<EndpointConfig> &src) {
  dst.insert(dst.end(), std::make_move_iterator(src.begin()), std::make_move_iterator(src.end()));
}

// Standard-card template edges stay even when protocol_desc asks for ub_ctp:host. Other endpoints
// are still filtered. An empty remainder is allowed because the template is put back.
Status FilterAutoGenEndpoints(const std::vector<std::string> &protocol_desc, std::vector<EndpointConfig> &endpoint_list,
                              size_t preserve_begin, size_t preserve_count) {
  if (preserve_count == 0U || protocol_desc.empty()) {
    return EndpointGeneratorBase::FilterEndpointsByProtocolDescList(protocol_desc, endpoint_list);
  }
  const size_t preserve_end = preserve_begin + preserve_count;
  HIXL_CHK_BOOL_RET_STATUS(preserve_end <= endpoint_list.size(), FAILED,
                           "[EndpointGeneratorV2] standard card endpoint range is invalid, begin=%zu, count=%zu, "
                           "size=%zu, valid range is begin+count<=size",
                           preserve_begin, preserve_count, endpoint_list.size());
  const auto mesh_begin = endpoint_list.begin() + static_cast<std::ptrdiff_t>(preserve_begin);
  const auto mesh_end = endpoint_list.begin() + static_cast<std::ptrdiff_t>(preserve_end);
  std::vector<EndpointConfig> prefix(endpoint_list.begin(), mesh_begin);
  std::vector<EndpointConfig> mesh(mesh_begin, mesh_end);
  std::vector<EndpointConfig> suffix(mesh_end, endpoint_list.end());
  HIXL_CHK_STATUS_RET(EndpointGeneratorBase::FilterEndpointsByProtocolDescList(protocol_desc, prefix, true),
                      "[EndpointGeneratorV2] filter auto-generated prefix endpoints failed");
  HIXL_CHK_STATUS_RET(EndpointGeneratorBase::FilterEndpointsByProtocolDescList(protocol_desc, suffix, true),
                      "[EndpointGeneratorV2] filter auto-generated suffix endpoints failed");
  endpoint_list.clear();
  endpoint_list.reserve(prefix.size() + mesh.size() + suffix.size());
  AppendMovedEndpoints(endpoint_list, prefix);
  AppendMovedEndpoints(endpoint_list, mesh);
  AppendMovedEndpoints(endpoint_list, suffix);
  return SUCCESS;
}

Status GenerateHostRoceOnlyEndpoints(const HixlOptions &options, int32_t device_id,
                                     std::vector<EndpointConfig> &endpoint_list) {
  HIXL_LOGI("[EndpointGeneratorV2] HCCL_INTRA_ROCE_ENABLE=1, generate Host RoCE only");
  HIXL_CHK_STATUS_RET(HostRoceEndpointGenerator::GenerateHostRoceEndpoints(options, endpoint_list),
                      "[EndpointGeneratorV2] Host RoCE generation failed, device_id=%d", device_id);
  return SUCCESS;
}

Status AppendOptionalHostRoceEndpoints(const HixlOptions &options, std::vector<EndpointConfig> &endpoint_list) {
  if (!options.HasProtocolDesc(kRoceHostProtocolDesc)) {
    return SUCCESS;
  }
  return HostRoceEndpointGenerator::GenerateHostRoceEndpoints(options, endpoint_list);
}
}  // namespace

Status EndpointGeneratorV2::AutoGen(const HixlOptions &options, const std::string & /* local_engine */,
                                    std::vector<EndpointConfig> &endpoint_list) const {
  int32_t device_id = 0;
  HIXL_CHK_ACL_RET(aclrtGetDevice(&device_id));
  int32_t phy_id = 0;
  HIXL_CHK_ACL_RET(aclrtGetPhyDevIdByLogicDevId(device_id, &phy_id));

  HIXL_LOGI("[EndpointGeneratorV2] auto-generate: device_id=%d, phy_id=%d", device_id, phy_id);
  endpoint_list.clear();
  if (IsIntraRoceEnabled()) {
    return GenerateHostRoceOnlyEndpoints(options, device_id, endpoint_list);
  }

  std::vector<std::string> protocol_desc = options.GetProtocolDesc();
  const std::string topo_path = options.TopoFilePath().value_or("");
  const std::string user_local_comm_res = options.LocalCommRes().value_or("");
  ProtocolDescNeeds needs;
  HIXL_CHK_STATUS_RET(ResolveProtocolDescNeeds(protocol_desc, needs),
                      "[EndpointGeneratorV2] failed to resolve protocol_desc needs");
  TopoData topo_data;
  Fm16SpodSnapshot snapshot;
  HIXL_CHK_STATUS_RET(LoadDeviceTopoIfNeeded(phy_id, topo_path, protocol_desc, needs, topo_data, snapshot),
                      "[EndpointGeneratorV2] device topo parse failed, phy_id=%d", phy_id);
  // ScaleOut does not use the device topo. A default-scene topo miss still reaches it.
  HIXL_CHK_STATUS_RET(GenAutoScaleOutEndpoints(device_id, protocol_desc, endpoint_list),
                      "[EndpointGeneratorV2] ScaleOut generation failed, device_id=%d, phy_id=%d", device_id, phy_id);
  size_t std_card_begin = 0U;
  size_t std_card_count = 0U;
  UbCtpAppendInput ub_input{phy_id, topo_data, needs, user_local_comm_res, snapshot, !topo_path.empty()};
  HIXL_CHK_STATUS_RET(AppendUbCtpEndpoints(ub_input, endpoint_list, std_card_begin, std_card_count),
                      "[EndpointGeneratorV2] UB CTP generation failed, phy_id=%d", phy_id);
  // Empty protocol_desc sets needs.pcie. A named list generates PCIe only for pcie:device.
  if (needs.pcie) {
    HIXL_CHK_STATUS_RET(PcieEndpointGenerator::GeneratePcieEndpoints(phy_id, topo_data, endpoint_list),
                        "[EndpointGeneratorV2] PCIe generation failed, phy_id=%d", phy_id);
  }
  HIXL_CHK_STATUS_RET(AppendOptionalHostRoceEndpoints(options, endpoint_list),
                      "[EndpointGeneratorV2] Host RoCE generation failed, device_id=%d, phy_id=%d", device_id, phy_id);
  HIXL_CHK_STATUS_RET(AppendRequestedUbMemEndpoint(device_id, phy_id, protocol_desc, endpoint_list),
                      "[EndpointGeneratorV2] ubmem endpoint generation failed, device_id=%d, phy_id=%d", device_id,
                      phy_id);
  HIXL_CHK_STATUS_RET(FilterAutoGenEndpoints(protocol_desc, endpoint_list, std_card_begin, std_card_count),
                      "[EndpointGeneratorV2] FilterAutoGenEndpoints failed, device_id=%d, phy_id=%d", device_id,
                      phy_id);
  return SUCCESS;
}

}  // namespace hixl
