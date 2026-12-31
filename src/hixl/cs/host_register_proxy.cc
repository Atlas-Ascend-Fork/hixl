/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "cs/host_register_proxy.h"
#include "acl/acl_rt.h"
#include "common/hixl_checker.h"
#include "common/hixl_log.h"

namespace hixl {

namespace {
std::array<HostRegisterProxy, kMaxDevPhyId> g_proxies;
}  // namespace

HostRegisterProxy *HostRegisterProxy::GetInstance(uint32_t dev_phy_id) {
  if (dev_phy_id >= kMaxDevPhyId) {
    HIXL_LOGE(PARAM_INVALID, "dev_phy_id=%u is invalid, valid range=[0, %u].", dev_phy_id, kMaxDevPhyId - 1U);
    return nullptr;
  }
  return &g_proxies[dev_phy_id];
}

HostRegisterProxy::~HostRegisterProxy() {
  std::lock_guard<std::shared_mutex> lock(mutex_);
  for (auto &pair : registered_mems_) {
    void *host_addr = pair.first;
    HIXL_LOGD("host_addr has not been unregistered. host_addr=%p, ref_cnt=%d.", host_addr, pair.second.ref_cnt);
    const aclError ret = aclrtHostUnregister(host_addr);
    if (ret != ACL_SUCCESS) {
      HIXL_LOGE(ret, "Failed to unregister host memory in destructor. host_addr=%p", host_addr);
    }
  }
  registered_mems_.clear();
}

Status HostRegisterProxy::RegisterByDev(uint32_t dev_phy_id, void *host_addr, uint64_t size, void *&device_addr) {
  auto proxy = GetInstance(dev_phy_id);
  HIXL_CHECK_NOTNULL(proxy);
  return proxy->Register(host_addr, size, device_addr);
}

Status HostRegisterProxy::UnregisterByDev(uint32_t dev_phy_id, void *host_addr) {
  auto proxy = GetInstance(dev_phy_id);
  HIXL_CHECK_NOTNULL(proxy);
  return proxy->Unregister(host_addr);
}

Status HostRegisterProxy::GetRegisteredDeviceAddrByDev(uint32_t dev_phy_id, void *host_addr, void *&device_addr) {
  auto proxy = GetInstance(dev_phy_id);
  HIXL_CHECK_NOTNULL(proxy);
  return proxy->GetRegisteredDeviceAddr(host_addr, device_addr);
}

Status HostRegisterProxy::GetRegisteredDeviceAddr(void *host_addr, void *&device_addr) const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  auto it = registered_mems_.find(host_addr);
  if (it != registered_mems_.end()) {
    device_addr = it->second.device_addr;
    return SUCCESS;
  }
  return FAILED;
}

Status HostRegisterProxy::Register(void *host_addr, uint64_t size, void *&device_addr) {
  HIXL_CHECK_NOTNULL(host_addr);

  std::lock_guard<std::shared_mutex> lock(mutex_);
  auto it = registered_mems_.find(host_addr);
  if (it != registered_mems_.end()) {
    if (it->second.size != size) {
      HIXL_LOGE(PARAM_INVALID,
                "Host memory already registered with different size. host_addr=%p, cached_size=%lu bytes, "
                "request_size=%lu bytes",
                host_addr, it->second.size, size);
      return PARAM_INVALID;
    }
    it->second.ref_cnt++;
    device_addr = it->second.device_addr;
    HIXL_LOGI("Host memory already registered, host_addr=%p, device_addr=%p, size=%lu bytes, ref_cnt=%d.", host_addr,
              device_addr, size, it->second.ref_cnt);
    return SUCCESS;
  }
  void *dev_ptr = nullptr;
  HIXL_CHK_ACL_RET(aclrtHostRegister(host_addr, size, ACL_HOST_REGISTER_MAPPED, &dev_ptr),
                   "Failed to register host memory, host_addr:%p, size:%lu bytes", host_addr, size);
  HostMemInfo info(host_addr, size, dev_ptr);
  info.ref_cnt++;
  registered_mems_[host_addr] = info;

  device_addr = dev_ptr;
  HIXL_LOGI("Host memory registered successfully. host_addr=%p, device_addr=%p, size=%lu bytes", host_addr, dev_ptr,
            size);
  return SUCCESS;
}

Status HostRegisterProxy::Unregister(void *host_addr) {
  HIXL_CHECK_NOTNULL(host_addr);

  std::lock_guard<std::shared_mutex> lock(mutex_);
  auto it = registered_mems_.find(host_addr);
  if (it == registered_mems_.end()) {
    HIXL_LOGI("Host memory not registered, returning success. host_addr=%p.", host_addr);
    return SUCCESS;
  }
  auto &mem_info = it->second;
  if (mem_info.ref_cnt > 1) {
    mem_info.ref_cnt--;
    HIXL_LOGI("Host mem has reference, no need to call aclrtHostUnregister. host_addr=%p, ref_cnt=%d.", host_addr,
              mem_info.ref_cnt);
    return SUCCESS;
  }
  HIXL_CHK_ACL_RET(aclrtHostUnregister(host_addr), "Failed to unregister host memory, host_addr:%p", host_addr);

  registered_mems_.erase(it);
  HIXL_LOGI("Host memory unregistered successfully. host_addr=%p", host_addr);
  return SUCCESS;
}

}  // namespace hixl
