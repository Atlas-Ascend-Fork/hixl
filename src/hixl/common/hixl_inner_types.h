/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_COMMON_HIXL_INNER_TYPES_H_
#define CANN_HIXL_SRC_HIXL_COMMON_HIXL_INNER_TYPES_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <sstream>
#include "hixl/hixl_types.h"
#include "hcomm/hcomm_res_defs.h"

struct HixlOneSideOpParam {
  ThreadHandle thread;
  ChannelHandle channel;
  uint32_t list_num;
  uint32_t flag_size;
  uint64_t op_desc_list_addr;
  uint64_t remote_flag_addr;
  uint64_t local_flag_addr;
  uint32_t notify_id;
  uint32_t use_notify_record;
  // Host-visible completion flag of a pooled final chunk. Besides local_flag_addr the kernel also reads the
  // remote flag into it; 0 leaves it unused.
  uint64_t host_flag_addr;
  // 参数包及描述符位于 host 映射到 device 的内存时为 true，kernel 先整体拷贝到本地再访问，避免逐字段跨 host-device
  // 链路访问。
  bool args_on_host;
  uint8_t reserved[63] = {};  // host_flag_addr (8 bytes) comes out of the reserved field.
};

// host 与 device kernel 之间的内部 ABI：sizeof 必须保持不变。
static_assert(sizeof(HixlOneSideOpParam) == 128U, "HixlOneSideOpParam ABI must stay 128 bytes.");
// The 8-byte host_flag_addr stays ahead of the 1-byte args_on_host; the other order leaves 7 bytes of padding.
static_assert(offsetof(HixlOneSideOpParam, host_flag_addr) == 56U, "host_flag_addr must stay at offset 56.");
static_assert(offsetof(HixlOneSideOpParam, args_on_host) == 64U, "args_on_host must stay at offset 64.");

// Max descriptors one device kernel launch accepts; the host chunks transfers by it and sizes the pooled
// argument sets from it.
constexpr uint32_t kMaxDeviceKernelDescNum = 128U;

enum HixlTransferThreadState : uint32_t {
  TRANSFER_THREAD_STATE_INITIALIZED = 0U,
  TRANSFER_THREAD_STATE_DELETING = 1U,
  TRANSFER_THREAD_STATE_DELETED = 2U,
};

enum HixlTransferContextOp : uint32_t {
  TRANSFER_CONTEXT_OP_ADD = 0U,
  TRANSFER_CONTEXT_OP_DELETE = 1U,
};

struct HixlTransferContextSyncEntry {
  ThreadHandle thread;
  uint32_t op;
  uint32_t notify_id;
  uint64_t err_flag_dev_va;
  uint64_t dispatched_tasks{0};
  uint64_t reserved[12] = {};
};

constexpr uint32_t kHixlSyncParamVersion = 1U;

struct HixlTransferContextSyncParam {
  uint64_t entry_list_addr;
  uint64_t state_list_addr;
  uint32_t entry_num;
  uint32_t version;
  // host 侧已注册 hcomm host 异常回调时为 1，device 侧据此跳过 task 异常回调注册，避免两条通路重复处理。
  bool host_exception_enabled;
  uint8_t reserved[99] = {};  // The flag consumes one byte of the original 100-byte reserved field.
};

// host 与 device kernel 之间的内部 ABI：扩展字段只能复用 reserved，sizeof 必须保持不变。
static_assert(sizeof(HixlTransferContextSyncEntry) == 128U, "HixlTransferContextSyncEntry ABI must stay 128 bytes.");
static_assert(sizeof(HixlTransferContextSyncParam) == 128U, "HixlTransferContextSyncParam ABI must stay 128 bytes.");

namespace hixl {

// Comm type of one endpoint pair; the transport layer keys channels and log messages by it.
enum class CommType : uint32_t {
  COMM_TYPE_UB_D2D = 0U,
  COMM_TYPE_UB_H2D = 1U,
  COMM_TYPE_UB_D2H = 2U,
  COMM_TYPE_UB_H2H = 3U,
  COMM_TYPE_ROCE = 4U,
  COMM_TYPE_HCCS = 5U,
  COMM_TYPE_UBOE = 6U,
  COMM_TYPE_UBG = 7U,
  COMM_TYPE_UBMEM = 8U,
  COMM_TYPE_PCIE = 9U
};

inline const char *CommTypeToString(CommType type) {
  switch (type) {
    case CommType::COMM_TYPE_UB_D2D:
      return "UB_D2D";
    case CommType::COMM_TYPE_UB_H2D:
      return "UB_H2D";
    case CommType::COMM_TYPE_UB_D2H:
      return "UB_D2H";
    case CommType::COMM_TYPE_UB_H2H:
      return "UB_H2H";
    case CommType::COMM_TYPE_ROCE:
      return "ROCE";
    case CommType::COMM_TYPE_HCCS:
      return "HCCS";
    case CommType::COMM_TYPE_UBOE:
      return "UBOE";
    case CommType::COMM_TYPE_UBG:
      return "UB_RTP";
    case CommType::COMM_TYPE_UBMEM:
      return "UBMEM";
    case CommType::COMM_TYPE_PCIE:
      return "PCIE";
    default:
      return "UNKNOWN";
  }
}
class ProfStart;

constexpr const char *kProtocolRoce = "roce";
constexpr const char *kProtocolUbCtp = "ub_ctp";
constexpr const char *kProtocolPcie = "pcie";
constexpr const char *kProtocolHccs = "hccs";
constexpr const char *kProtocolUboe = "uboe";
constexpr const char *kProtocolUbRtp = "ub_rtp";
constexpr const char *kProtocolUbmem = "ubmem";
constexpr const char *kUboeProtocolDesc = "uboe:device";
constexpr const char *kUbRtpProtocolDesc = "ub_rtp:device";
constexpr const char *kPlacementDevice = "device";
constexpr const char *kPlacementHost = "host";
// Builtin tag names the server registers the client's transfer-completion flag under. The client
// channels look the flag up by the same names, so all sides must share these literals.
constexpr const char *kBuiltinHostTransFlagName = "_hixl_builtin_host_trans_flag";
constexpr const char *kBuiltinDeviceTransFlagName = "_hixl_builtin_dev_trans_flag";
constexpr int64_t kInvalidSuperPodServerId = 65535;  // 无效值，环境未配置
constexpr uint8_t kRdmaTrafficClass = 132;           // RDMA网卡的traffic class 默认值
constexpr uint8_t kRdmaServiceLevel = 4;             // RDMA网卡的service level 默认值
constexpr uint32_t kRdmaRetryCntDefault = 7U;
constexpr uint32_t kRdmaRetryIntervalDefault = 20U;
constexpr uint32_t kDefaultSplitBatchSize = 128U;
constexpr uint32_t kMaxMultiWorkerNum = 16U;

constexpr const char *kQosName = "comm_resource_config.qos";
constexpr uint8_t kQosDefault = 0U;
constexpr uint8_t kQosMin = 0U;
constexpr uint8_t kQosMax = 7U;
constexpr uint8_t kQosUnset = 0xFFU;

constexpr const char *kRoceHixlBackendName = "roce_config.hixl_backend";
constexpr const char *kRoceRetryCntName = "roce_config.retry_cnt";
constexpr uint32_t kRoceRetryCntMin = 1U;
constexpr uint32_t kRoceRetryCntMax = 7U;

constexpr const char *kRoceTimeoutName = "roce_config.timeout";
constexpr uint32_t kRoceTimeoutMin = 5U;
constexpr uint32_t kRoceTimeoutMax = 20U;

struct AddrInfo {
  uintptr_t start_addr{0};
  uintptr_t end_addr{0};
  MemType mem_type{MemType::MEM_DEVICE};
  bool local_only{false};
};

struct DeviceInfoConfig {
  int32_t phy_device_id = -1;
  int32_t local_id = -1;  // matching id: phy_device_id on normal products, FM16 topo id on FM16 ub_ctp endpoints
  int64_t super_device_id = -1;
  int64_t super_pod_id = -1;
  int64_t server_id = -1;  // -1 means invalid; filled from ACL super pod server id on SocType::kGen2

  std::string ToString() const {
    std::ostringstream oss;
    oss << "DeviceInfoConfig{";
    oss << "phy_device_id: " << phy_device_id << ", ";
    oss << "local_id: " << local_id << ", ";
    oss << "super_device_id: " << super_device_id << ", ";
    oss << "super_pod_id: " << super_pod_id << ", ";
    oss << "server_id: " << server_id;
    oss << "}";
    return oss.str();
  }
};

struct EndpointConfig {
  std::string protocol;
  std::string comm_id;
  std::string placement;
  std::string plane;
  std::string dst_eid;
  std::string net_instance_id;
  std::string server_id;
  DeviceInfoConfig device_info{};

  std::string ToString() const {
    std::ostringstream oss;
    oss << "EndpointConfig{";
    oss << "protocol: " << protocol << ", ";
    oss << "comm_id: " << comm_id << ", ";
    oss << "placement: " << placement << ", ";
    oss << "plane: " << plane << ", ";
    oss << "dst_eid: " << dst_eid << ", ";
    oss << "net_instance_id: " << net_instance_id << ", ";
    oss << "server_id: " << server_id << ", ";
    oss << "device_info: " << device_info.ToString();
    oss << "}";
    return oss.str();
  }
};

struct MemInfo {
  uintptr_t addr;  // 内存地址
  size_t size;     // 内存大小
  MemType type;    // 内存类型
};

struct MemHandleInfo {
  MemHandle mem_handle;
  MemDesc mem{};
  MemType type = MEM_DEVICE;
};

struct TransferInfo {
  std::shared_ptr<ProfStart> prof_start;
  TransferOp op_type;
  AscendString remote_engine;
};
}  // namespace hixl
#endif  // CANN_HIXL_SRC_HIXL_COMMON_HIXL_INNER_TYPES_H_
