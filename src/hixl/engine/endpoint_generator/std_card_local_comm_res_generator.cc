/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "std_card_local_comm_res_generator.h"

#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "engine/engine_md.h"

namespace hixl {

constexpr uint32_t kStdCardMeshGroupSize = 4U;
constexpr uint32_t kMeshSuffixXor3 = 0x20U;
constexpr uint32_t kMeshSuffixXor2 = 0x28U;
constexpr uint32_t kMeshSuffixXor1 = 0x30U;
constexpr const char *kMeshCommIdPrefix = "000000000000000000100000dfdf";

// npu-to-npu comm_id suffix and dst xor taken from tests/e2e/localcommres_npu0.json to npu7.json.
// Those files are not packaged. The comm_id suffix is per 4-card group: phy 4-7 reuse phy 0-3 so
// 4->0, 5->1, 6->2, 7->3. The dst xor still uses the full phy id to reach the peer in its group.
struct StdCardMeshIdSpec {
  uint32_t suffix_base;
  int32_t dst_xor;
};

constexpr StdCardMeshIdSpec kStdCardMeshIdSpecs[] = {
    {kMeshSuffixXor3, 3},
    {kMeshSuffixXor2, 2},
    {kMeshSuffixXor1, 1},
};

struct StdCardMeshEndpointIds {
  std::string comm_id;
  std::string dst_eid;
};

static std::string MakeStdCardMeshCommId(uint32_t suffix) {
  std::ostringstream oss;
  oss << kMeshCommIdPrefix << std::hex << std::nouppercase << std::setw(4) << std::setfill('0') << suffix;
  return oss.str();
}

static StdCardMeshEndpointIds MakeStdCardMeshEndpointIds(int32_t phy_id, const StdCardMeshIdSpec &spec) {
  StdCardMeshEndpointIds ids;
  const uint32_t group_card_id = static_cast<uint32_t>(phy_id) % kStdCardMeshGroupSize;
  ids.comm_id = MakeStdCardMeshCommId(spec.suffix_base + group_card_id);
  ids.dst_eid = FormatNpuDstEid(phy_id ^ spec.dst_xor);
  return ids;
}

// 1p (0x68) and 2p (0x6a) emit no fullmesh yet. 4p and 8p share 0x6c and use the three-edge table.
static int32_t StdCardMeshCount(uint32_t mainboard_id) {
  if (mainboard_id == kMainboardIdCard4pMesh) {
    return static_cast<int32_t>(sizeof(kStdCardMeshIdSpecs) / sizeof(kStdCardMeshIdSpecs[0]));
  }
  return 0;
}

static void FillStdCardUbCtpMeshEdge(int32_t phy_id, const StdCardMeshEndpointIds &ids, EndpointConfig &edge) {
  edge = EndpointConfig{};
  edge.protocol = kProtocolUbCtp;
  edge.placement = kPlacementDevice;
  edge.comm_id = ids.comm_id;
  edge.dst_eid = ids.dst_eid;
  edge.device_info.local_id = phy_id;
  edge.device_info.phy_device_id = phy_id;
}

static void AppendStdCardFullMeshEdges(int32_t phy_id, std::vector<EndpointConfig> &edges) {
  for (const StdCardMeshIdSpec &spec : kStdCardMeshIdSpecs) {
    EndpointConfig edge;
    FillStdCardUbCtpMeshEdge(phy_id, MakeStdCardMeshEndpointIds(phy_id, spec), edge);
    edges.push_back(std::move(edge));
  }
}

static Status FillStdCardIdentity(int32_t phy_id, LocalCommRes &local_comm_res) {
  HIXL_CHK_STATUS_RET(GetClosNetInstanceId(phy_id, local_comm_res.net_instance_id),
                      "[GenerateStdCardLocalCommRes] GetClosNetInstanceId failed, phy_id=%d", phy_id);
  HIXL_CHK_STATUS_RET(EngineMd::GetLocalHostIp(local_comm_res.server_id),
                      "[GenerateStdCardLocalCommRes] GetLocalHostIp failed, phy_id=%d", phy_id);
  for (auto &edge : local_comm_res.endpoint_list) {
    edge.net_instance_id = local_comm_res.net_instance_id;
    edge.server_id = local_comm_res.server_id;
  }
  return SUCCESS;
}

Status GenerateStdCardLocalCommRes(int32_t phy_dev_id, uint32_t mainboard_id, LocalCommRes &local_comm_res) {
  HIXL_CHK_BOOL_RET_STATUS(IsStdCardMainboard(mainboard_id), PARAM_INVALID,
                           "[GenerateStdCardLocalCommRes] mainboard_id=0x%x is not a standard card, valid "
                           "mainboard_id:0x%x/0x%x/0x%x",
                           mainboard_id, kMainboardIdCardNoMesh, kMainboardIdCard2pMesh, kMainboardIdCard4pMesh);
  local_comm_res = LocalCommRes{};
  local_comm_res.version = "1.3";
  local_comm_res.local_id = phy_dev_id;
  local_comm_res.std_card_template = true;
  const int32_t mesh_count = StdCardMeshCount(mainboard_id);
  if (mesh_count > 0) {
    AppendStdCardFullMeshEdges(phy_dev_id, local_comm_res.endpoint_list);
  }
  HIXL_CHK_STATUS_RET(FillStdCardIdentity(phy_dev_id, local_comm_res),
                      "[GenerateStdCardLocalCommRes] failed to fill identity, phy_id=%d", phy_dev_id);
  HIXL_LOGI("[GenerateStdCardLocalCommRes] mainboard_id=0x%x, phy_id=%d, mesh_count=%d, endpoints=%zu", mainboard_id,
            phy_dev_id, mesh_count, local_comm_res.endpoint_list.size());
  LogEndpointList(local_comm_res.endpoint_list);
  return SUCCESS;
}

}  // namespace hixl
