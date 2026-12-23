/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>
#include "acl/acl.h"
#include "hixl/hixl.h"

using namespace hixl;
namespace {
constexpr size_t kXferBufSize = 8 * 1024 * 1024;
constexpr size_t kXferBlockSize = 16 * 1024;
constexpr size_t kXferBlockCount = kXferBufSize / kXferBlockSize;
constexpr int32_t kDefaultDevA = 0;
constexpr int32_t kDefaultDevB = 2;
constexpr int32_t kVersionLegacy = 0;
constexpr const char *kEngineA = "127.0.0.1:16000";
constexpr const char *kEngineB = "127.0.0.1:16001";
constexpr uint8_t kFillA = 0xAA;
constexpr uint8_t kFillB = 0xBB;
constexpr int32_t kConnTimeout = 5000;
constexpr int32_t kXferTimeout = 30000;
static const std::vector<std::string> kValidProtos = {"roce:device", "roce:host", "uboe:device", "ub_rtp:device",
                                                      "ub_ctp:device"};

#define CHECK_ACL(x)                                                                      \
  do {                                                                                    \
    aclError __acl_ret = x;                                                               \
    if (__acl_ret != ACL_SUCCESS) {                                                       \
      std::cerr << __FILE__ << ":" << __LINE__ << " aclError:" << __acl_ret << std::endl; \
    }                                                                                     \
  } while (0)

struct EngineCtx {
  Hixl engine;
  int32_t device_id = 0;
  const char *name = nullptr;
  bool initialized = false;
  bool connected = false;
  void *dev_buf = nullptr;
  MemHandle dev_handle = nullptr;
};

const char *GetRecentErrMsg() {
  const char *msg = aclGetRecentErrMsg();
  return (msg == nullptr) ? "no error" : msg;
}

void SplitProtocolString(const std::string &input, std::vector<std::string> &out) {
  size_t begin = 0;
  size_t comma = input.find(',');
  while (comma != std::string::npos) {
    out.push_back(input.substr(begin, comma - begin));
    begin = comma + 1;
    comma = input.find(',', begin);
  }
  out.push_back(input.substr(begin));
}

int32_t CheckProtocolValidity(const std::string &proto) {
  for (const auto &p : kValidProtos) {
    if (p == proto) {
      return 0;
    }
  }
  printf("[ERROR] Invalid protocol: %s\n", proto.c_str());
  printf("Supported:");
  for (const auto &p : kValidProtos) {
    printf(" %s", p.c_str());
  }
  printf("\n");
  return -1;
}

bool ParseInt(const std::string &s, int32_t &out) {
  try {
    size_t idx = 0;
    out = std::stoi(s, &idx);
    return idx == s.size();
  } catch (const std::exception &) {
    return false;
  }
}

static void LogParseArgsSuccess(int32_t device_a, int32_t device_b, int32_t version,
                                const std::vector<std::string> &protocols) {
  printf("[INFO] ParseArgs success: device_a=%d, device_b=%d, version=%d\n", device_a, device_b, version);
  for (const auto &p : protocols) {
    printf("[INFO]   protocol: %s\n", p.c_str());
  }
}

static int32_t CheckVersionConstraint(int32_t version, const std::vector<std::string> &protocols) {
  // 用法串限定 [--version=0|1]，先拒绝取值范围外的值，避免静默走 v2 路径
  if (version != kVersionLegacy && version != 1) {
    printf("[ERROR] Invalid --version format, expected 0 or 1, got %d\n", version);
    return -1;
  }
  if (version == kVersionLegacy && (protocols.size() != 1 || protocols[0] != "roce:device")) {
    printf("[ERROR] version 0 only supports roce:device\n");
    return -1;
  }
  return 0;
}

int32_t ParseDevicePair(const std::string &device_str, int32_t &device_a, int32_t &device_b) {
  const auto comma_pos = device_str.find(',');
  if (comma_pos == std::string::npos || !ParseInt(device_str.substr(0, comma_pos), device_a) ||
      !ParseInt(device_str.substr(comma_pos + 1), device_b)) {
    printf("[ERROR] Invalid --device format, expected id1,id2, got: %s\n", device_str.c_str());
    return -1;
  }
  if (device_a < 0 || device_b < 0) {
    printf("[ERROR] Invalid --device format, device id must be non-negative, got %d,%d\n", device_a, device_b);
    return -1;
  }
  return 0;
}

int32_t ParseArgs(int32_t argc, char **argv, int32_t &device_a, int32_t &device_b, std::vector<std::string> &protocols,
                  int32_t &version) {
  for (int32_t i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg.find("--device=") == 0) {
      if (ParseDevicePair(arg.substr(9), device_a, device_b) != 0) {
        return -1;
      }
    } else if (arg.find("--protocol=") == 0) {
      SplitProtocolString(arg.substr(11), protocols);
    } else if (arg.find("--version=") == 0) {
      if (!ParseInt(arg.substr(10), version)) {
        printf("[ERROR] Invalid --version format, expected 0 or 1, got: %s\n", arg.substr(10).c_str());
        return -1;
      }
    } else {
      printf("[ERROR] Unknown argument: %s\n", arg.c_str());
      printf("Usage: %s --protocol=<type>[,...] [--device=id1,id2] [--version=0|1]\n", argv[0]);
      return -1;
    }
  }

  if (protocols.empty()) {
    printf("[ERROR] --protocol is required\n");
    printf("Usage: %s --protocol=<type>[,...] [--device=id1,id2] [--version=0|1]\n", argv[0]);
    return -1;
  }

  for (const auto &p : protocols) {
    if (CheckProtocolValidity(p) != 0) {
      return -1;
    }
  }

  if (CheckVersionConstraint(version, protocols) != 0) {
    return -1;
  }

  LogParseArgsSuccess(device_a, device_b, version, protocols);
  return 0;
}

int32_t ConfigLegacyOptions(EngineCtx &ctx, const std::vector<std::string> &protocols,
                            std::map<AscendString, AscendString> &options) {
  printf("[INFO] %s using legacy flow (version=0)\n", ctx.name);
  std::string engine_name(ctx.name);
  const size_t colon_pos = engine_name.find(':');
  int32_t port_value = 0;
  if (colon_pos == std::string::npos || !ParseInt(engine_name.substr(colon_pos + 1), port_value)) {
    printf("[ERROR] Invalid engine address format, expected ip:port, got: %s\n", engine_name.c_str());
    return -1;
  }
  if (port_value < 0) {
    printf("[ERROR] Invalid engine address port, expected a non-negative integer, got %d\n", port_value);
    return -1;
  }
  const uint32_t port = static_cast<uint32_t>(port_value);
  const std::string comm_res = "{\"version\": \"1.2\"}";
  options[OPTION_LOCAL_COMM_RES] = comm_res.c_str();
  const std::string config = "{\"comm_resource_config.listen_port\": " + std::to_string(port) + "}";
  options[OPTION_GLOBAL_RESOURCE_CONFIG] = config.c_str();
  options[OPTION_BUFFER_POOL] = "0:0";
  if (protocols[0] == "roce:device") {
    setenv("HCCL_INTRA_ROCE_ENABLE", "1", 1);
  }
  return 0;
}

int32_t ConfigV2Options(const std::vector<std::string> &protocols, std::map<AscendString, AscendString> &options) {
  std::string desc_array;
  for (size_t i = 0; i < protocols.size(); ++i) {
    if (i > 0) {
      desc_array += ",";
    }
    desc_array += "\"" + protocols[i] + "\"";
  }
  const std::string config = "{\"comm_resource_config.protocol_desc\": [" + desc_array + "]}";
  options[OPTION_GLOBAL_RESOURCE_CONFIG] = config.c_str();
  return 0;
}

int32_t InitEngine(EngineCtx &ctx, const std::vector<std::string> &protocols, int32_t version, uint8_t fill_value) {
  CHECK_ACL(aclrtSetDevice(ctx.device_id));
  std::map<AscendString, AscendString> options;
  if (version == kVersionLegacy) {
    if (ConfigLegacyOptions(ctx, protocols, options) != 0) {
      return -1;
    }
  } else {
    ConfigV2Options(protocols, options);
  }
  auto ret = ctx.engine.Initialize(ctx.name, options);
  if (ret != SUCCESS) {
    printf("[ERROR] Initialize %s failed, ret=%u, errmsg:%s\n", ctx.name, ret, GetRecentErrMsg());
    return -1;
  }
  ctx.initialized = true;
  printf("[INFO] InitEngine %s success\n", ctx.name);
  uint8_t *dev_ptr = nullptr;
  CHECK_ACL(aclrtMalloc(reinterpret_cast<void **>(&dev_ptr), kXferBufSize, ACL_MEM_MALLOC_HUGE_ONLY));
  ctx.dev_buf = dev_ptr;
  MemDesc desc{};
  desc.addr = reinterpret_cast<uintptr_t>(ctx.dev_buf);
  desc.len = kXferBufSize;
  ret = ctx.engine.RegisterMem(desc, MEM_DEVICE, ctx.dev_handle);
  if (ret != SUCCESS) {
    printf("[ERROR] %s RegisterMem device failed, ret=%u, errmsg:%s\n", ctx.name, ret, GetRecentErrMsg());
    return -1;
  }
  std::vector<uint8_t> host_tmp(kXferBufSize, fill_value);
  CHECK_ACL(aclrtMemcpy(ctx.dev_buf, kXferBufSize, host_tmp.data(), kXferBufSize, ACL_MEMCPY_HOST_TO_DEVICE));
  printf("[INFO] %s InitEngine success, dev:%p\n", ctx.name, ctx.dev_buf);
  return 0;
}

int32_t Connect(EngineCtx &ctx_a, EngineCtx &ctx_b) {
  auto ret = ctx_a.engine.Connect(ctx_b.name, kConnTimeout);
  if (ret != SUCCESS) {
    printf("[ERROR] Connect %s->%s failed, ret=%u, errmsg:%s\n", ctx_a.name, ctx_b.name, ret, GetRecentErrMsg());
    return -1;
  }
  ctx_a.connected = true;
  printf("[INFO] Connect success\n");
  return 0;
}

int32_t Transfer(EngineCtx &ctx_a, EngineCtx &ctx_b) {
  std::vector<TransferOpDesc> descs;
  descs.reserve(kXferBlockCount);
  for (size_t i = 0; i < kXferBlockCount; ++i) {
    TransferOpDesc desc{};
    desc.local_addr = reinterpret_cast<uintptr_t>(ctx_a.dev_buf) + i * kXferBlockSize;
    desc.remote_addr = reinterpret_cast<uintptr_t>(ctx_b.dev_buf) + i * kXferBlockSize;
    desc.len = kXferBlockSize;
    descs.push_back(desc);
  }
  auto ret = ctx_a.engine.TransferSync(ctx_b.name, WRITE, descs, kXferTimeout);
  if (ret != SUCCESS) {
    printf("[ERROR] TransferSync %s->%s failed, ret=%u, errmsg:%s\n", ctx_a.name, ctx_b.name, ret, GetRecentErrMsg());
    return -1;
  }
  printf("[INFO] Transfer completed\n");
  return 0;
}

int32_t Verify(EngineCtx &ctx_b) {
  void *host_tmp = nullptr;
  CHECK_ACL(aclrtMallocHost(&host_tmp, kXferBufSize));
  CHECK_ACL(aclrtMemcpy(host_tmp, kXferBufSize, ctx_b.dev_buf, kXferBufSize, ACL_MEMCPY_DEVICE_TO_HOST));
  std::vector<uint8_t> expected(kXferBufSize, kFillA);
  if (std::memcmp(host_tmp, expected.data(), kXferBufSize) != 0) {
    printf("[ERROR] Verify %s dev_buf failed, expected 0xAA\n", ctx_b.name);
    CHECK_ACL(aclrtFreeHost(host_tmp));
    return -1;
  }
  CHECK_ACL(aclrtFreeHost(host_tmp));
  printf("[INFO] Verify success\n");
  return 0;
}

void Finalize(EngineCtx &ctx_a, EngineCtx &ctx_b) {
  if (ctx_a.connected) {
    auto ret = ctx_a.engine.Disconnect(ctx_b.name, kConnTimeout);
    if (ret != SUCCESS) {
      printf("[ERROR] Disconnect %s->%s failed, ret=%u, errmsg:%s\n", ctx_a.name, ctx_b.name, ret, GetRecentErrMsg());
    } else {
      printf("[INFO] Disconnect success\n");
    }
  }
  if (ctx_a.dev_handle != nullptr) {
    ctx_a.engine.DeregisterMem(ctx_a.dev_handle);
  }
  if (ctx_b.dev_handle != nullptr) {
    ctx_b.engine.DeregisterMem(ctx_b.dev_handle);
  }
  if (ctx_a.dev_buf != nullptr) {
    CHECK_ACL(aclrtSetDevice(ctx_a.device_id));
    CHECK_ACL(aclrtFree(ctx_a.dev_buf));
  }
  if (ctx_b.dev_buf != nullptr) {
    CHECK_ACL(aclrtSetDevice(ctx_b.device_id));
    CHECK_ACL(aclrtFree(ctx_b.dev_buf));
  }
  if (ctx_a.initialized) {
    ctx_a.engine.Finalize();
  }
  if (ctx_b.initialized) {
    ctx_b.engine.Finalize();
  }
  CHECK_ACL(aclrtResetDevice(ctx_a.device_id));
  CHECK_ACL(aclrtResetDevice(ctx_b.device_id));
}

int32_t Run(EngineCtx &ctx_a, EngineCtx &ctx_b, const std::vector<std::string> &protocols, int32_t version) {
  if (InitEngine(ctx_a, protocols, version, kFillA) != 0) {
    return -1;
  }
  if (InitEngine(ctx_b, protocols, version, kFillB) != 0) {
    return -1;
  }
  if (Connect(ctx_a, ctx_b) != 0) {
    return -1;
  }
  if (Transfer(ctx_a, ctx_b) != 0) {
    return -1;
  }
  return Verify(ctx_b);
}
}  // namespace

int main(int32_t argc, char **argv) {
  int32_t device_a = kDefaultDevA;
  int32_t device_b = kDefaultDevB;
  std::vector<std::string> protocols;
  int32_t version = 1;
  if (ParseArgs(argc, argv, device_a, device_b, protocols, version) != 0) {
    return -1;
  }
  EngineCtx ctx_a;
  EngineCtx ctx_b;
  ctx_a.device_id = device_a;
  ctx_a.name = kEngineA;
  ctx_b.device_id = device_b;
  ctx_b.name = kEngineB;
  int32_t ret = Run(ctx_a, ctx_b, protocols, version);
  Finalize(ctx_a, ctx_b);
  return ret;
}
