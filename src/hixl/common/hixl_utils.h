/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_COMMON_HIXL_UTILS_H_
#define CANN_HIXL_SRC_HIXL_COMMON_HIXL_UTILS_H_

#include <cstdint>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <sstream>
#include "cs/hixl_cs.h"
#include "hccl/hccl_types.h"
#include "hixl/hixl_types.h"
#include "adxl/adxl_types.h"
#include "hixl_checker.h"
#include "hixl_inner_types.h"
#include "acl/acl_rt.h"

namespace hixl {
template <typename _Tp, typename... _Args>
static inline std::shared_ptr<_Tp> MakeShared(_Args &&...__args) {
  using _Tp_nc = typename std::remove_const<_Tp>::type;
  const std::shared_ptr<_Tp> ret(new (std::nothrow) _Tp_nc(std::forward<_Args>(__args)...));
  return ret;
}

template <typename T>
struct MakeUniq {
  using unique_obj = std::unique_ptr<T>;
};

template <typename T, typename... Args>
inline auto MakeUnique(Args &&...args) -> typename MakeUniq<T>::unique_obj {
  using T_nc = typename std::remove_const<T>::type;
  return std::unique_ptr<T>(new (std::nothrow) T_nc(std::forward<Args>(args)...));
}

template <typename T, typename... Args>
inline typename MakeUniq<T>::invalid_type MakeUnique(Args &&...) = delete;

template <typename T>
static hixl::Status ToNumber(const std::string &num_str, T &value) {
  std::stringstream ss(num_str);
  ss >> value;
  HIXL_CHK_BOOL_RET_STATUS(!ss.fail(), hixl::PARAM_INVALID, "Failed to convert [%s] to number", num_str.c_str());
  HIXL_CHK_BOOL_RET_STATUS(ss.eof(), hixl::PARAM_INVALID, "Failed to convert [%s] to number", num_str.c_str());
  return hixl::SUCCESS;
}

template <typename Container>
std::string ToString(const Container &c) {
  bool first = true;
  std::stringstream ss;
  ss << "[";
  for (const auto &x : c) {
    if (first) {
      first = false;
    } else {
      ss << ", ";
    }
    ss << x;
  }
  ss << "]";
  return ss.str();
}

inline uint64_t PtrToValue(const void *const ptr) {
  return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(ptr));
}

inline void *ValueToPtr(const uint64_t value) {
  return reinterpret_cast<void *>(static_cast<uintptr_t>(value));
}

Status CheckIp(const std::string &ip);

Status GetDeviceIp(int32_t phy_device_id, std::string &device_ip);

Status GetBondIpAddress(int32_t dev_logic_id, uint32_t slot_id, std::string &ip);

std::vector<std::string, std::allocator<std::string>> Split(const std::string &str, const char delim);

Status ParseListenInfo(const std::string &listen_info, std::string &listen_ip, int32_t &listen_port);

// Normalize an IPv4/IPv6 address into a canonical textual form so different representations of the same
// address (e.g. uppercase hex or uncompressed IPv6 groups) compare equal. IPv4 and IPv6 are not mixed, so
// addresses of different families are never expected to compare equal.
Status CanonicalizeIp(const std::string &ip, std::string &canonical_ip);

// Resolve the source ip of a connected socket in the canonical form produced by inet_ntop.
Status GetPeerIp(int32_t fd, std::string &peer_ip);

Status CheckAddrOverlap(const AddrInfo &cur_info, const std::map<MemHandle, AddrInfo> &addr_map, bool &is_duplicate,
                        MemHandle &existing_handle);

std::string MemTypeToString(MemType type);
std::string TransferOpToString(TransferOp op);
std::string FormatCommAddr(const CommAddr &addr);
std::string ProtocolToString(CommProtocol protocol);
std::string EndpointToString(const EndpointDesc &ep);

inline bool IsUbMemProtocol(CommProtocol protocol) {
  return protocol == COMM_PROTOCOL_UB_MEM;
}

inline bool IsUbHcommProtocol(CommProtocol protocol) {
  return protocol == COMM_PROTOCOL_UBC_CTP || protocol == COMM_PROTOCOL_UBC_TP || protocol == COMM_PROTOCOL_UBOE ||
         protocol == COMM_PROTOCOL_UBG;
}

bool IsIntraRoceEnabled();

const char *IntraRoceEnableStatusStr();

// Returns zero if the HCOMM version cannot be queried.
int32_t GetHcommVersion();
bool IsHcommConfigurableTransferSupported();
// Direct import of remote memories on an established link stays closed until the HCOMM release that supports it.
bool IsHcommDirectMemImportSupported();

// Base64 codec for opaque binary data carried in text.
std::string EncodeBase64(const std::vector<uint8_t> &in);
bool DecodeBase64(const std::string &in, std::vector<uint8_t> &out);

// Non-blocking liveness probe on a connected socket fd (returns false on EOF, peer close, or socket error).
bool IsSocketPeerAlive(int32_t fd);
// Probe an idle control connection after 60s, then every 10s, and drop it after 6 failed probes.
// Returns FAILED when fd is invalid or any setsockopt fails. Callers that only need best-effort may ignore it.
constexpr int32_t kTcpKeepIdleSec = 60;
constexpr int32_t kTcpKeepIntvlSec = 10;
constexpr int32_t kTcpKeepCnt = 6;
Status EnableTcpKeepAlive(int32_t fd);

class TemporaryRtContext {
 public:
  explicit TemporaryRtContext(aclrtContext context);
  ~TemporaryRtContext();

 private:
  aclrtContext prev_context_ = nullptr;
  bool needs_restore_ = false;
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_COMMON_HIXL_UTILS_H_
