/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_COMMON_HOST_DEVICE_LINK_H_
#define CANN_HIXL_SRC_HIXL_COMMON_HOST_DEVICE_LINK_H_

#include <cstdint>

#include "hixl/hixl_types.h"
#include "hixl_checker.h"

namespace hixl {

enum class SocType;

// Physical link between the host and one device, as reported by the driver. A SoC can ship in both PCIe- and
// UB-attached boards, so the link, not the SoC generation, decides which side owns a host/device shared block
// whenever the driver reports it.
enum class HostDeviceLink {
  kPcie,
  kUb,
  // The driver does not report the link type for this device (A2/A3 drivers reject the query).
  kUnknown,
};

// Queries the host-device link type of a user device id. The query is best effort: a driver without the attribute
// yields kUnknown instead of a failure, and the caller keeps its SoC-based default.
Status QueryHostDeviceLink(int32_t device_id, HostDeviceLink &link);

// Decides which side owns a block of memory that the host and the device share (kernel arguments, error flags).
// Gen1/Gen2 boards are PCIe-attached, so the block lives in device memory and is mapped to the host. Other SoCs
// keep the block in host memory mapped to the device, unless the driver reports a PCIe link, in which case the
// block moves to device memory like on Gen1/Gen2.
Status SharedMemOwnedByDevice(int32_t device_id, bool &from_device);

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_COMMON_HOST_DEVICE_LINK_H_
