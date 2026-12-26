/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_PCIE_ENDPOINT_GENERATOR_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_PCIE_ENDPOINT_GENERATOR_H_

#include <vector>

#include "local_comm_res_generator_v1.h"

namespace hixl {

/**
 * @brief Generator for device PCIe endpoints.
 *        Consumes a topo already parsed by EndpointGeneratorV2::AutoGen.
 *        An empty topo adds nothing and does not fail the caller.
 */
class PcieEndpointGenerator {
 public:
  PcieEndpointGenerator() = delete;

  /**
   * @brief Append one device PCIe endpoint when topo_data lists PCIE for this NPU.
   * @param [in] phy_dev_id Physical device id
   * @param [in] topo_data Parsed device topo. An empty path means topo is unavailable
   * @param [in,out] endpoint_list Endpoint list to append to
   * @return SUCCESS. A topo without a PCIE edge for this NPU leaves the list unchanged
   */
  static Status GeneratePcieEndpoints(int32_t phy_dev_id, const TopoData &topo_data,
                                      std::vector<EndpointConfig> &endpoint_list);
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_PCIE_ENDPOINT_GENERATOR_H_
