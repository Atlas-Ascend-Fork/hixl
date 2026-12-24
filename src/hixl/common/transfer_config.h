/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_COMMON_TRANSFER_CONFIG_H_
#define CANN_HIXL_SRC_HIXL_COMMON_TRANSFER_CONFIG_H_

#include <algorithm>
#include <cstdint>
#include <limits>

namespace hixl {

constexpr uint32_t kDefaultMaxTransferCountPerBatch = 1920U;
constexpr uint32_t kDefaultHostRoceMaxTransferCountPerBatch = 1022U;
constexpr uint32_t kMaxTransferCountPerBatch = 32766U;
constexpr uint32_t kMaxFixedQueueTransferCountPerBatch = 1920U;
constexpr uint32_t kMinTransportQueueDepth = 64U;

static_assert(kMaxTransferCountPerBatch <= std::numeric_limits<uint32_t>::max() - 2U,
              "max_transfer_count_per_batch + 2 must not overflow uint32_t.");
static_assert(kMaxTransferCountPerBatch + 2U <= (1U << 31U),
              "The required transport queue depth must fit in uint32_t after rounding up to a power of two.");

// transfer_config.max_inflight_desc: the maximum number of descriptors that may be in flight at the same time on
// a device. When unset, the pool pre-allocates a ~32 MiB spillable arena (kDefaultMaxInflightDesc) and falls back
// to temporary runtime allocation when exhausted. An explicit positive value enforces a strict upper bound
// (returning RESOURCE_EXHAUSTED when full); kMaxInflightDescDisabled (-1) turns the pool off explicitly.
// One slot holds the kernel arguments of one launch (up to kInflightDescPerSlot descriptors) and one completion
// flag, about 3.2 KiB in total.
constexpr int32_t kMaxInflightDescDisabled = -1;
constexpr int32_t kInflightDescPerSlot = 128;
constexpr int32_t kMaxInflightDesc = 42000000;
// 10240 slots * (3200 B kernel args + 8 B completion flag) = 32,849,920 B (~31.33 MiB <= 32 MiB),
// aligned to 64-slot bitmap words so no tail bits are wasted.
constexpr int32_t kDefaultKernelArgsPoolSlots = 10240;
constexpr int32_t kDefaultMaxInflightDesc = kDefaultKernelArgsPoolSlots * kInflightDescPerSlot;

inline bool IsValidMaxInflightDesc(int64_t value) {
  return value == kMaxInflightDescDisabled ||
         ((value >= kInflightDescPerSlot) && (value <= kMaxInflightDesc) && (value % kInflightDescPerSlot == 0));
}

// The depth leaves room for the descriptors of one batch plus completion-flag overhead (up to
// max_transfer_count_per_batch descriptors and two remote-flag reads in flight before the batch fence).
inline uint32_t CalculateTransportQueueDepth(uint32_t max_transfer_count_per_batch) {
  uint32_t depth = 1U;
  const uint32_t required = max_transfer_count_per_batch + 2U;
  while (depth < required) {
    depth <<= 1U;
  }
  return std::max(kMinTransportQueueDepth, depth);
}

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_COMMON_TRANSFER_CONFIG_H_
