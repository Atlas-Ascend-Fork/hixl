/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "pcie_endpoint_generator.h"

#include <string>

#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "engine/engine_md.h"

namespace hixl {
namespace {
constexpr const char *kPcieTopoProtocol = "PCIE";

bool TopoHasProtocolForNpu(const TopoData &topo_data, int32_t phy_id, const char *protocol) {
  if (protocol == nullptr) {
    return false;
  }
  const std::string token(protocol);
  for (const auto &link : topo_data.links) {
    const bool on_a = link.local_a_present && link.local_a == phy_id;
    const bool on_b = link.local_b_present && link.local_b == phy_id;
    if (!on_a && !on_b) {
      continue;
    }
    for (const auto &edge_protocol : link.protocols) {
      if (edge_protocol == token) {
        return true;
      }
    }
  }
  return false;
}

EndpointConfig MakePcieEndpoint(int32_t phy_id, const std::string &net_instance_id, const std::string &server_id) {
  EndpointConfig edge{};
  edge.protocol = kProtocolPcie;
  edge.placement = kPlacementDevice;
  edge.comm_id = std::to_string(phy_id);
  edge.net_instance_id = net_instance_id;
  edge.server_id = server_id;
  edge.device_info.local_id = phy_id;
  edge.device_info.phy_device_id = phy_id;
  return edge;
}
}  // namespace

Status PcieEndpointGenerator::GeneratePcieEndpoints(int32_t phy_dev_id, const TopoData &topo_data,
                                                    std::vector<EndpointConfig> &endpoint_list) {
  if (topo_data.path.empty() || !TopoHasProtocolForNpu(topo_data, phy_dev_id, kPcieTopoProtocol)) {
    HIXL_LOGD("[PcieEndpointGenerator] no pcie edge, phy_id=%d, topo_path=%s", phy_dev_id, topo_data.path.c_str());
    return SUCCESS;
  }
  std::string net_instance_id;
  std::string server_id;
  HIXL_CHK_STATUS_RET(GetClosNetInstanceId(phy_dev_id, net_instance_id),
                      "[PcieEndpointGenerator] GetClosNetInstanceId failed, phy_id=%d", phy_dev_id);
  HIXL_CHK_STATUS_RET(EngineMd::GetLocalHostIp(server_id), "[PcieEndpointGenerator] GetLocalHostIp failed, phy_id=%d",
                      phy_dev_id);
  endpoint_list.push_back(MakePcieEndpoint(phy_dev_id, net_instance_id, server_id));
  const EndpointConfig &edge = endpoint_list.back();
  HIXL_LOGI(
      "[PcieEndpointGenerator] generated pcie edge: protocol=%s, comm_id=%s, placement=%s, dst_eid=%s, "
      "net_instance_id=%s, server_id=%s, phy_id=%d",
      edge.protocol.c_str(), edge.comm_id.c_str(), edge.placement.c_str(), edge.dst_eid.c_str(),
      edge.net_instance_id.c_str(), edge.server_id.c_str(), phy_dev_id);
  return SUCCESS;
}
}  // namespace hixl
