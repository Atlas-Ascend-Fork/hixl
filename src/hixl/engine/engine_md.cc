/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine_md.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <ifaddrs.h>
#include <net/if.h>
#include <string>

#include "nlohmann/json.hpp"
#include "securec.h"

#include "hixl/hixl_types.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"

namespace hixl {
namespace {

// 不打印日志的 IP 判定：CheckIp 失败会打 ERROR，而引擎名判定在成功路径也要用它
bool IsIp(const std::string &ip) {
  struct in_addr addr;
  struct sockaddr_in6 ipv6_addr;
  return inet_pton(AF_INET, ip.c_str(), &addr) == 1 || inet_pton(AF_INET6, ip.c_str(), &ipv6_addr.sin6_addr) == 1;
}

// up 状态且可作侦听地址时返回文本，否则空
std::string GetUsableIfAddr(const struct ifaddrs *ifa, int family) {
  if (ifa->ifa_addr == nullptr || ifa->ifa_addr->sa_family != family || (ifa->ifa_flags & IFF_UP) == 0U) {
    return "";
  }
  char buf[INET6_ADDRSTRLEN] = {0};
  const void *src = nullptr;
  if (family == AF_INET) {
    src = &reinterpret_cast<const struct sockaddr_in *>(ifa->ifa_addr)->sin_addr;
  } else {
    src = &reinterpret_cast<const struct sockaddr_in6 *>(ifa->ifa_addr)->sin6_addr;
  }
  if (inet_ntop(family, src, buf, sizeof(buf)) == nullptr) {
    return "";
  }
  const std::string candidate(buf);
  return EngineMd::IsUsableListenIp(candidate) ? candidate : "";
}

}  // namespace

Status EngineMd::ParseListenInfoRequirePort(const std::string &listen_info, std::string &listen_ip,
                                            int32_t &listen_port) {
  listen_port = -1;
  HIXL_CHK_STATUS_RET(ParseListenInfo(listen_info, listen_ip, listen_port), "listen info is invalid: %s",
                      listen_info.c_str());
  const bool colon_present = (listen_info.rfind(':') != std::string::npos);
  HIXL_CHK_BOOL_RET_STATUS(colon_present && listen_port >= 1, PARAM_INVALID,
                           "listen info must contain a port in [1,65535]: %s, expect ${ip}:${port}.",
                           listen_info.c_str());
  return SUCCESS;
}

bool EngineMd::ParseEngineAddress(const std::string &engine, std::string &ip, int32_t &port) {
  // 名字不含 ':' 且非裸地址，提前短路避免日志解析器误报
  return (engine.find(':') != std::string::npos || IsIp(engine)) && ParseListenInfo(engine, ip, port) == SUCCESS;
}

Status EngineMd::CheckEngineName(const std::string &engine) {
  std::string ip;
  int32_t port = 0;
  if (EngineMd::ParseEngineAddress(engine, ip, port)) {
    return SUCCESS;
  }
  HIXL_CHK_BOOL_RET_STATUS(engine.find(':') == std::string::npos, PARAM_INVALID,
                           "Engine name contains ':' but is not a valid address, name:%s. "
                           "If this is a named engine, ':' is not allowed in the name.",
                           engine.c_str());
  for (const char c : engine) {
    const auto ch = static_cast<unsigned char>(c);
    HIXL_CHK_BOOL_RET_STATUS(c != '/' && c != ' ' && c != '\t' && ch >= 0x20U && ch != 0x7FU, PARAM_INVALID,
                             "Engine name contains '/', space, tab or control character, name:%s.", engine.c_str());
  }
  HIXL_CHK_BOOL_RET_STATUS(!engine.empty() && engine.length() <= 255U, PARAM_INVALID,
                           "Engine name must be 1-255 bytes, current length:%zu.", engine.length());
  return SUCCESS;
}

bool EngineMd::IsUsableListenIp(const std::string &ip) {
  const auto usable_v4 = [](const struct in_addr &addr) {
    const uint32_t host = ntohl(addr.s_addr);
    return host != INADDR_ANY && (host >> 24) != 127U && (host >> 16) != 0xA9FEU;
  };
  struct in_addr v4_addr {};
  if (inet_pton(AF_INET, ip.c_str(), &v4_addr) == 1) {
    return usable_v4(v4_addr);
  }
  struct in6_addr v6_addr {};
  if (inet_pton(AF_INET6, ip.c_str(), &v6_addr) == 1) {
    if (IN6_IS_ADDR_V4MAPPED(&v6_addr)) {
      if (memcpy_s(&v4_addr, sizeof(v4_addr), &v6_addr.s6_addr[12], sizeof(v4_addr)) != EOK) {
        return false;
      }
      return usable_v4(v4_addr);
    }
    return !IN6_IS_ADDR_UNSPECIFIED(&v6_addr) && !IN6_IS_ADDR_LOOPBACK(&v6_addr) && !IN6_IS_ADDR_LINKLOCAL(&v6_addr);
  }
  return false;
}

Status EngineMd::GetLocalHostIp(std::string &ip) {
  struct ifaddrs *if_list = nullptr;
  HIXL_CHK_BOOL_RET_STATUS(getifaddrs(&if_list) == 0, FAILED, "Call api:getifaddrs failed, errno:%d, error_msg:%s.",
                           errno, strerror(errno));
  HIXL_DISMISSABLE_GUARD(free_ifs, ([&if_list]() { freeifaddrs(if_list); }));
  // 网卡分类对齐 hccl：docker/veth/br-/virbr 前缀为虚拟网卡
  const auto is_virtual_nic = [](const char *name) {
    const std::string n(name != nullptr ? name : "");
    return n.rfind("docker", 0) == 0 || n.rfind("veth", 0) == 0 || n.rfind("br-", 0) == 0 || n.rfind("virbr", 0) == 0;
  };
  const auto pick = [&ip, &if_list, &is_virtual_nic](int family, bool allow_virtual) -> bool {
    for (struct ifaddrs *ifa = if_list; ifa != nullptr; ifa = ifa->ifa_next) {
      const std::string candidate = GetUsableIfAddr(ifa, family);
      if (candidate.empty() || (!allow_virtual && is_virtual_nic(ifa->ifa_name))) {
        continue;
      }
      ip = candidate;
      return true;
    }
    return false;
  };
  // 物理网卡优先于虚拟网卡
  for (const bool allow_virtual : {false, true}) {
    for (const int family : {AF_INET, AF_INET6}) {
      if (pick(family, allow_virtual)) {
        return SUCCESS;  // 由 guard 释放 if_list
      }
    }
  }
  HIXL_LOGE(FAILED, "No usable IPv4/IPv6 interface found (loopback and link-local excluded).");
  return FAILED;
}

Status EngineMd::Serialize(std::string &out) const {
  try {
    const nlohmann::json root = {
        {"version", version}, {"engine_name", engine_name}, {"listen_info", listen_info}, {"mem", mem}};
    out = root.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    return SUCCESS;
  } catch (const nlohmann::json::exception &e) {
    HIXL_LOGE(PARAM_INVALID, "Failed to serialize engine md, json exception:%s.", e.what());
    return PARAM_INVALID;
  }
}

Status EngineMd::Deserialize(const std::string &in, EngineMd &md) {
  try {
    HIXL_CHK_BOOL_RET_STATUS(in.size() <= kMaxEngineMdSize, PARAM_INVALID,
                             "Engine md is too large, size:%zu bytes, max:%zu bytes.", in.size(), kMaxEngineMdSize);
    const nlohmann::json root = nlohmann::json::parse(in, nullptr, false, false);
    HIXL_CHK_BOOL_RET_STATUS(!root.is_discarded(), PARAM_INVALID, "Failed to parse engine md json, size:%zu bytes.",
                             in.size());
    // 未知字段忽略（前向兼容）
    if (!root.is_object() || !root.contains("version") || !root.contains("engine_name") ||
        !root.contains("listen_info") || !root.contains("mem")) {
      HIXL_LOGE(PARAM_INVALID, "Invalid engine md fields, expect version/engine_name/listen_info/mem, root type:%s.",
                root.type_name());
      return PARAM_INVALID;
    }
    if (!root["version"].is_string() || !root["engine_name"].is_string() || !root["listen_info"].is_string() ||
        !root["mem"].is_string()) {
      HIXL_LOGE(PARAM_INVALID,
                "Invalid engine md field types, expect string, got version:%s, engine_name:%s, listen_info:%s, mem:%s.",
                root["version"].type_name(), root["engine_name"].type_name(), root["listen_info"].type_name(),
                root["mem"].type_name());
      return PARAM_INVALID;
    }
    md.version = root["version"].get<std::string>();
    md.engine_name = root["engine_name"].get<std::string>();
    md.listen_info = root["listen_info"].get<std::string>();
    md.mem = root["mem"].get<std::string>();
    if (md.version != kEngineMdVersion) {
      HIXL_LOGE(PARAM_INVALID, "Unsupported engine md version:%s, expect:%s.", md.version.c_str(), kEngineMdVersion);
      return PARAM_INVALID;
    }
    HIXL_CHK_STATUS_RET(EngineMd::CheckEngineName(md.engine_name),
                        "Invalid engine md engine_name:%s, expect named engine (1-255 bytes, no '/', space, tab or "
                        "control chars) or valid ${ip}:${port} address.",
                        md.engine_name.c_str());
    std::string listen_ip;
    int32_t listen_port = -1;
    if (EngineMd::ParseListenInfoRequirePort(md.listen_info, listen_ip, listen_port) != SUCCESS) {
      HIXL_LOGE(PARAM_INVALID, "Invalid engine md listen_info:%s, expect ip:port.", md.listen_info.c_str());
      return PARAM_INVALID;
    }
    return SUCCESS;
  } catch (const nlohmann::json::exception &e) {
    HIXL_LOGE(PARAM_INVALID, "Failed to deserialize engine md, json exception:%s.", e.what());
    return PARAM_INVALID;
  }
}

}  // namespace hixl
