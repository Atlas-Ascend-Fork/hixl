/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <algorithm>
#include <cstdint>
#include <limits>
#include "utils/extern_math_util.h"
#include "hixl/hixl_types.h"
#include "common/hixl_checker.h"
#include "cs/resource/hixl_mem_store.h"

namespace hixl {
namespace {
bool ContainsRange(const MemoryRegion &region, uintptr_t s, uintptr_t e) {
  const uintptr_t rs = reinterpret_cast<uintptr_t>(region.addr);
  return (s >= rs) && (e <= rs + region.size);
}

// 检查内存区域是否可合并（addr连续、内存类型与Host映射属性一致、register_dev_addr连续）
bool CheckRegionsContiguous(const MemoryRegion &prev, const MemoryRegion &curr) {
  // 首先检查addr连续性（这是基本前提）
  const uintptr_t prev_end = reinterpret_cast<uintptr_t>(prev.addr) + prev.size;
  const uintptr_t curr_start = reinterpret_cast<uintptr_t>(curr.addr);
  if (prev_end != curr_start) {
    return false;  // addr不连续，直接返回 false
  }

  // 内存类型不同（host/device）的区域不可合并，避免跨界descriptor通过校验后被错误转换
  if (prev.is_host_mem != curr.is_host_mem) {
    return false;
  }
  // Host VA映射属性不同（一方有register_dev_addr一方没有）的区域不可合并
  const bool prev_has_dev_addr = prev.register_dev_addr != nullptr;
  const bool curr_has_dev_addr = curr.register_dev_addr != nullptr;
  if (prev_has_dev_addr != curr_has_dev_addr) {
    return false;
  }

  // 如果addr连续，检查register_dev_addr连续性（当有register_dev_addr地址时）
  if (prev_has_dev_addr) {
    const uintptr_t prev_dev_end = reinterpret_cast<uintptr_t>(prev.register_dev_addr) + prev.size;
    const uintptr_t curr_dev_start = reinterpret_cast<uintptr_t>(curr.register_dev_addr);
    return prev_dev_end == curr_dev_start;  // register_dev_addr也必须连续
  }

  // 如果没有 register_dev_addr 地址，addr地址连续即可
  return true;
}

bool ComputeAccessEnd(const void *addr, size_t size, uintptr_t &s, uintptr_t &e) {
  s = reinterpret_cast<uintptr_t>(addr);
  if (size > std::numeric_limits<uintptr_t>::max() - s) {
    return false;
  }
  e = s + size;
  return true;
}
}  // namespace

void HixlMemStore::RebuildRegionVectorLocked(bool is_server) const {
  const auto &src = is_server ? server_regions_ : client_regions_;
  auto &dst = is_server ? server_region_vec_ : client_region_vec_;
  dst.clear();
  dst.reserve(src.size());
  for (const auto &kv : src) {
    dst.push_back(kv.second);
  }
  (is_server ? server_vec_dirty_ : client_vec_dirty_) = false;
}

void HixlMemStore::EnsureRegionVectorLocked(bool is_server) const {
  if (is_server ? server_vec_dirty_ : client_vec_dirty_) {
    RebuildRegionVectorLocked(is_server);
  }
}

Status HixlMemStore::RecordMemory(bool is_server, const void *addr, size_t size, bool is_host_mem,
                                  void *register_dev_addr) {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHK_BOOL_RET_STATUS(addr != nullptr && size != size_t{0}, PARAM_INVALID,
                           "Memory region address must be non-null and size must be non-zero, addr:%p, "
                           "size:%zu bytes",
                           addr, size);
  const uintptr_t start = reinterpret_cast<uintptr_t>(addr);
  uintptr_t end = 0;
  HIXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(start, size, end), PARAM_INVALID,
                           "Memory region address overflows, addr:%p, size:%zu bytes, "
                           "expected addr + size <= 0x%lx bytes",
                           addr, size, std::numeric_limits<uintptr_t>::max());
  if (register_dev_addr != nullptr) {
    const uintptr_t dev_start = reinterpret_cast<uintptr_t>(register_dev_addr);
    uintptr_t dev_end = 0;
    HIXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(dev_start, size, dev_end), PARAM_INVALID,
                             "Registered device memory address overflows, addr:%p, size:%zu bytes, "
                             "expected addr + size <= 0x%lx bytes",
                             register_dev_addr, size, std::numeric_limits<uintptr_t>::max());
  }
  const MemoryRegion new_region(addr, size, is_host_mem, register_dev_addr);
  if (is_server) {  // server侧内存注册
    auto it = server_regions_.find(addr);
    if (it != server_regions_.end()) {
      HIXL_LOGI("This server mem is already registered, addr:%p, size:%zu bytes.", addr, size);
      return SUCCESS;  // 内存已注册，此时不做处理，直接返回。
    }
    server_regions_[addr] = new_region;
    HIXL_LOGI("Server mem registered successfully, addr:%p, size:%zu bytes.", addr, size);
  } else {  // client侧内存注册
    auto it = client_regions_.find(addr);
    if (it != client_regions_.end()) {
      HIXL_LOGW(
          "This client mem is already registered, duplicate registration is rejected, addr:%p, "
          "size:%zu bytes.",
          addr, size);
      return PARAM_INVALID;  // 内存已注册
    }
    client_regions_[addr] = new_region;
    HIXL_LOGI("Client mem registered successfully, addr:%p, size:%zu bytes.", addr, size);
  }
  (is_server ? server_vec_dirty_ : client_vec_dirty_) = true;
  if (is_host_mem) {
    ++host_region_count_;
  }
  return SUCCESS;
}

Status HixlMemStore::UnrecordMemory(bool is_server, const void *addr) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto &regions = is_server ? server_regions_ : client_regions_;
  auto it = regions.find(addr);
  HIXL_CHK_BOOL_RET_STATUS(it != regions.end(), PARAM_INVALID,
                           "The memory has not been registered and cannot be deleted, buf_addr:%p", addr);
  const bool was_host = it->second.is_host_mem;
  regions.erase(it);
  (is_server ? server_vec_dirty_ : client_vec_dirty_) = true;
  if (was_host && host_region_count_ > 0U) {
    --host_region_count_;
  }
  HIXL_LOGI("This mem has been deleted, addr:%p.", addr);
  return SUCCESS;
}

bool HixlMemStore::CheckMemoryForRegister(bool is_server, const void *check_addr, size_t check_size) const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto &regions = is_server ? server_regions_ : client_regions_;
  HIXL_CHECK_NOTNULL(check_addr, "[HixlMemStore] CheckMemoryForRegister check_addr is null");
  if (check_size == size_t{0}) {
    return true;
  }  // 地址大小为0，无效，视为不允许注册
  const uintptr_t s = reinterpret_cast<uintptr_t>(check_addr);
  uintptr_t e = 0;
  if (ge::AddOverflow(s, check_size, e)) {
    HIXL_LOGE(PARAM_INVALID,
              "Address overflow in CheckMemoryForRegister, addr:%p, size:%zu bytes, "
              "expected addr + size <= 0x%lx bytes.",
              check_addr, check_size, std::numeric_limits<uintptr_t>::max());
    return true;
  }
  if (regions.empty()) {
    return false;
  }  // regions为空，没有已注册，允许注册

  auto overlaps = [s, e, is_server](const MemoryRegion &r) {
    auto rs = reinterpret_cast<uintptr_t>(r.addr);
    uintptr_t re = 0;
    if (ge::AddOverflow(rs, r.size, re)) {
      return true;
    }
    const bool is_overlap = (s < re) && (rs < e);  // 内存重叠，返回true
    // Server registration is idempotent; reject duplicate client ranges before endpoint registration.
    const bool is_same = (s == rs) && (e == re);
    return is_overlap && (!is_same || !is_server);
  };

  auto it = regions.lower_bound(check_addr);
  if (it != regions.end() && overlaps(it->second)) {
    HIXL_LOGE(PARAM_INVALID,
              "%s memory registration failed; the parameters overlap with the already registered memory. "
              "Requested buf_addr:%p, buf_len:%zu bytes; overlapping buf_addr:%p, buf_len:%zu bytes",
              is_server ? "Server" : "Client", check_addr, check_size, it->second.addr, it->second.size);
    return true;  // 与后一个起点>=s的区间重叠
  }
  if (it != regions.begin()) {
    const auto &prev = std::prev(it)->second;  // 与前一个区间可能重叠
    if (overlaps(prev)) {
      HIXL_LOGE(PARAM_INVALID,
                "%s memory registration failed; the parameters overlap with the already registered memory. "
                "Requested buf_addr:%p, buf_len:%zu bytes; overlapping buf_addr:%p, buf_len:%zu bytes",
                is_server ? "Server" : "Client", check_addr, check_size, prev.addr, prev.size);
      return true;
    }
  }
  return false;  // No overlap; an identical range is allowed only for server registration.
}

const MemoryRegion *HixlMemStore::CheckMergedRegionsAccess(const std::vector<MemoryRegion> &regions, uintptr_t s,
                                                           uintptr_t e, size_t idx) {
  size_t start_idx = idx;
  while (start_idx > 0U && CheckRegionsContiguous(regions[start_idx - 1U], regions[start_idx])) {
    --start_idx;
  }
  size_t end_idx = idx;
  while (end_idx + 1U < regions.size() && CheckRegionsContiguous(regions[end_idx], regions[end_idx + 1U])) {
    ++end_idx;
  }
  if (start_idx == end_idx) {
    return nullptr;
  }
  const uintptr_t merged_start = reinterpret_cast<uintptr_t>(regions[start_idx].addr);
  const uintptr_t merged_end = reinterpret_cast<uintptr_t>(regions[end_idx].addr) + regions[end_idx].size;
  if ((s >= merged_start) && (e <= merged_end)) {
    HIXL_LOGD("Merged regions for access check: [%p, 0x%lx)", regions[start_idx].addr, merged_end);
    return &regions[start_idx];
  }
  return nullptr;
}

const MemoryRegion *HixlMemStore::FindAccessRegion(const std::vector<MemoryRegion> &regions, uintptr_t s, uintptr_t e,
                                                   const MemoryRegion *&last_hit) {
  if ((last_hit != nullptr) && ContainsRange(*last_hit, s, e)) {
    return last_hit;
  }
  if (regions.empty()) {
    return nullptr;
  }
  if (regions.size() == 1U) {
    if (ContainsRange(regions[0], s, e)) {
      last_hit = &regions[0];
      return last_hit;
    }
    return nullptr;
  }
  const void *addr = reinterpret_cast<const void *>(s);
  auto it = std::lower_bound(regions.begin(), regions.end(), addr,
                             [](const MemoryRegion &r, const void *target) { return r.addr < target; });
  if ((it != regions.end()) && ContainsRange(*it, s, e)) {
    last_hit = &(*it);
    return last_hit;
  }
  if (it != regions.begin()) {
    const MemoryRegion &prev = *(it - 1);
    if (ContainsRange(prev, s, e)) {
      last_hit = &prev;
      return last_hit;
    }
  }
  if (it != regions.end()) {
    return CheckMergedRegionsAccess(regions, s, e, static_cast<size_t>(it - regions.begin()));
  }
  return nullptr;
}

bool HixlMemStore::CheckMemoryForAccess(bool is_server, const void *check_addr, size_t check_size) const {
  if ((check_addr == nullptr) || (check_size == size_t{0})) {
    return false;
  }
  uintptr_t s = 0U;
  uintptr_t e = 0U;
  if (!ComputeAccessEnd(check_addr, check_size, s, e)) {
    return false;
  }
  EnsureRegionVectorLocked(is_server);
  const MemoryRegion *last_hit = nullptr;
  const auto &regions = is_server ? server_region_vec_ : client_region_vec_;
  return FindAccessRegion(regions, s, e, last_hit) != nullptr;
}

Status HixlMemStore::ValidateMemoryAccess(const void *server_addr, size_t mem_size, const void *client_addr) const {
  std::lock_guard<std::mutex> lock(mutex_);
  HIXL_CHK_BOOL_RET_STATUS(server_addr != nullptr && client_addr != nullptr && mem_size != size_t{0}, PARAM_INVALID,
                           "Memory access validation failed, server_addr:%p, client_addr:%p, buf_len:%zu bytes",
                           server_addr, client_addr, mem_size);
  HIXL_CHK_BOOL_RET_STATUS(CheckMemoryForAccess(true, server_addr, mem_size), PARAM_INVALID,
                           "Server memory verification failed, memory is not registered, server_addr:%p, "
                           "buf_len:%zu bytes",
                           server_addr, mem_size);
  HIXL_CHK_BOOL_RET_STATUS(CheckMemoryForAccess(false, client_addr, mem_size), PARAM_INVALID,
                           "Client memory verification failed, memory is not registered, client_addr:%p, "
                           "buf_len:%zu bytes",
                           client_addr, mem_size);
  return SUCCESS;
}

Status HixlMemStore::BatchValidateMemoryAccessLocked(uint32_t list_num, const HixlOneSideOpDesc *desc_list,
                                                     bool check_local_mem) const {
  if (list_num == 0U) {
    return SUCCESS;
  }
  HIXL_CHECK_NOTNULL(desc_list, "[HixlMemStore] BatchValidateMemoryAccessLocked desc_list is null");
  EnsureRegionVectorLocked(true);
  if (check_local_mem) {
    EnsureRegionVectorLocked(false);
  }
  const MemoryRegion *last_server = nullptr;
  const MemoryRegion *last_client = nullptr;
  for (uint32_t i = 0; i < list_num; ++i) {
    const void *server_addr = desc_list[i].remote_buf;
    const void *client_addr = desc_list[i].local_buf;
    const size_t mem_size = static_cast<size_t>(desc_list[i].len);
    HIXL_CHK_BOOL_RET_STATUS(server_addr != nullptr && client_addr != nullptr && mem_size != size_t{0}, PARAM_INVALID,
                             "Batch validation failed, idx:%u, server_addr:%p, client_addr:%p, buf_len:%zu bytes", i,
                             server_addr, client_addr, mem_size);
    uintptr_t server_s = 0U;
    uintptr_t server_e = 0U;
    const bool server_valid = ComputeAccessEnd(server_addr, mem_size, server_s, server_e) &&
                              (FindAccessRegion(server_region_vec_, server_s, server_e, last_server) != nullptr);
    HIXL_CHK_BOOL_RET_STATUS(server_valid, PARAM_INVALID,
                             "Server memory verification failed, memory is not registered, idx:%u, server_addr:%p, "
                             "buf_len:%zu bytes",
                             i, server_addr, mem_size);
    if (!check_local_mem) {
      continue;
    }
    uintptr_t client_s = 0U;
    uintptr_t client_e = 0U;
    const bool client_valid = ComputeAccessEnd(client_addr, mem_size, client_s, client_e) &&
                              (FindAccessRegion(client_region_vec_, client_s, client_e, last_client) != nullptr);
    HIXL_CHK_BOOL_RET_STATUS(client_valid, PARAM_INVALID,
                             "Client memory verification failed, memory is not registered, idx:%u, client_addr:%p, "
                             "buf_len:%zu bytes",
                             i, client_addr, mem_size);
  }
  return SUCCESS;
}

Status HixlMemStore::BatchValidateMemoryAccess(uint32_t list_num, const HixlOneSideOpDesc *desc_list,
                                               bool check_local_mem) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return BatchValidateMemoryAccessLocked(list_num, desc_list, check_local_mem);
}

Status HixlMemStore::ConvertSingleAddr(const MemoryRegion &region, void *&buf) {
  if (!region.is_host_mem) {
    return SUCCESS;
  }
  HIXL_CHECK_NOTNULL(region.register_dev_addr,
                     "[HixlMemStore] ConvertSingleAddr register_dev_addr is null, region_size:%zu bytes", region.size);
  const void *host_addr = buf;
  const uintptr_t offset = reinterpret_cast<uintptr_t>(buf) - reinterpret_cast<uintptr_t>(region.addr);
  buf = static_cast<void *>(static_cast<char *>(region.register_dev_addr) + offset);
  HIXL_LOGD("[HixlMemStore] Convert host addr: %p -> %p, region_size=%zu bytes", host_addr, buf, region.size);
  return SUCCESS;
}

Status HixlMemStore::BatchValidateAndConvertHostAddrLocked(uint32_t list_num, const HixlOneSideOpDesc *src_list,
                                                           HixlOneSideOpDesc *dst_list, bool check_local_mem) const {
  EnsureRegionVectorLocked(true);
  if (check_local_mem) {
    EnsureRegionVectorLocked(false);
  }
  const MemoryRegion *last_server = nullptr;
  const MemoryRegion *last_client = nullptr;
  for (uint32_t i = 0; i < list_num; ++i) {
    const void *server_addr = src_list[i].remote_buf;
    const void *client_addr = src_list[i].local_buf;
    const size_t mem_size = static_cast<size_t>(src_list[i].len);
    HIXL_CHK_BOOL_RET_STATUS(server_addr != nullptr && client_addr != nullptr && mem_size != size_t{0}, PARAM_INVALID,
                             "Batch validation failed, idx:%u, server_addr:%p, client_addr:%p, buf_len:%zu bytes", i,
                             server_addr, client_addr, mem_size);
    uintptr_t server_s = 0U;
    uintptr_t server_e = 0U;
    const MemoryRegion *server_region = ComputeAccessEnd(server_addr, mem_size, server_s, server_e)
                                            ? FindAccessRegion(server_region_vec_, server_s, server_e, last_server)
                                            : nullptr;
    HIXL_CHK_BOOL_RET_STATUS(server_region != nullptr, PARAM_INVALID,
                             "Server memory verification failed, memory is not registered, idx:%u, server_addr:%p, "
                             "buf_len:%zu bytes",
                             i, server_addr, mem_size);
    dst_list[i] = src_list[i];
    HIXL_CHK_STATUS_RET(ConvertSingleAddr(*server_region, dst_list[i].remote_buf),
                        "[HixlMemStore] Failed to convert server addr, idx=%u, addr=%p", i, server_addr);
    if (!check_local_mem) {
      continue;
    }
    uintptr_t client_s = 0U;
    uintptr_t client_e = 0U;
    const MemoryRegion *client_region = ComputeAccessEnd(client_addr, mem_size, client_s, client_e)
                                            ? FindAccessRegion(client_region_vec_, client_s, client_e, last_client)
                                            : nullptr;
    HIXL_CHK_BOOL_RET_STATUS(client_region != nullptr, PARAM_INVALID,
                             "Client memory verification failed, memory is not registered, idx:%u, client_addr:%p, "
                             "buf_len:%zu bytes",
                             i, client_addr, mem_size);
    HIXL_CHK_STATUS_RET(ConvertSingleAddr(*client_region, dst_list[i].local_buf),
                        "[HixlMemStore] Failed to convert client addr, idx=%u, addr=%p", i, client_addr);
  }
  return SUCCESS;
}

Status HixlMemStore::BatchValidateAndConvertIfNeeded(uint32_t list_num, const HixlOneSideOpDesc *src_list,
                                                     std::vector<HixlOneSideOpDesc> &converted_descs,
                                                     const HixlOneSideOpDesc *&effective_list,
                                                     bool check_local_mem) const {
  effective_list = src_list;
  if (list_num == 0U) {
    return SUCCESS;
  }
  HIXL_CHECK_NOTNULL(src_list, "[HixlMemStore] BatchValidateAndConvertIfNeeded src_list is null");
  std::lock_guard<std::mutex> lock(mutex_);
  if (host_region_count_ == 0U) {
    return BatchValidateMemoryAccessLocked(list_num, src_list, check_local_mem);
  }
  converted_descs.resize(list_num);
  HIXL_CHK_STATUS_RET(
      BatchValidateAndConvertHostAddrLocked(list_num, src_list, converted_descs.data(), check_local_mem),
      "[HixlMemStore] Failed to batch validate and convert host addr, list_num=%u, check_local_mem=%d", list_num,
      static_cast<int32_t>(check_local_mem));
  effective_list = converted_descs.data();
  return SUCCESS;
}
}  // namespace hixl
