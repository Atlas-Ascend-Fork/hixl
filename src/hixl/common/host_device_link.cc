/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "common/host_device_link.h"

#include <cinttypes>

#include "acl/acl.h"
#include "common/hixl_log.h"
#include "common/soc_type.h"

namespace hixl {

Status QueryHostDeviceLink(int32_t device_id, HostDeviceLink &link) {
  link = HostDeviceLink::kUnknown;
  int64_t connect_type = 0;
  const aclError query_ret =
      aclrtGetDeviceInfo(static_cast<uint32_t>(device_id), ACL_DEV_ATTR_HD_CONNECT_TYPE, &connect_type);
  if (query_ret != ACL_SUCCESS) {
    // Drivers without INFO_TYPE_HD_CONNECT_TYPE reject the query; that is a missing capability, not an error.
    HIXL_LOGW("[HostDeviceLink] aclrtGetDeviceInfo failed, link type unknown. device_id=%d ret=%d", device_id,
              static_cast<int32_t>(query_ret));
    return SUCCESS;
  }
  if (connect_type == ACL_HOST_DEVICE_CONNECT_TYPE_PCIE) {
    link = HostDeviceLink::kPcie;
  } else if (connect_type == ACL_HOST_DEVICE_CONNECT_TYPE_UB) {
    link = HostDeviceLink::kUb;
  } else {
    HIXL_LOGW("[HostDeviceLink] Unsupported connect_type:%" PRId64
              ", expected PCIe or UB, device_id=%d, link type "
              "unknown",
              connect_type, device_id);
  }
  HIXL_LOGI("[HostDeviceLink] device_id=%d connect_type=%" PRId64 " link=%d", device_id, connect_type,
            static_cast<int32_t>(link));
  return SUCCESS;
}

Status SharedMemOwnedByDevice(int32_t device_id, bool &from_device) {
  SocType soc_type = SocType::kDefault;
  HIXL_CHK_STATUS_RET(SocTypeUtil::GetSocType(soc_type), "[HostDeviceLink] GetSocType failed. device_id=%d", device_id);
  // Gen1/Gen2 drivers do not report the link type, and their boards are PCIe-attached, so the SoC rule stands.
  from_device = (soc_type == SocType::kGen1) || (soc_type == SocType::kGen2);
  if (from_device) {
    return SUCCESS;
  }
  HostDeviceLink link = HostDeviceLink::kUnknown;
  HIXL_CHK_STATUS_RET(QueryHostDeviceLink(device_id, link), "[HostDeviceLink] QueryHostDeviceLink failed. device_id=%d",
                      device_id);
  // Only a positive PCIe report moves the block to the device; UB and unknown links keep it on the host.
  from_device = link == HostDeviceLink::kPcie;
  return SUCCESS;
}

}  // namespace hixl
