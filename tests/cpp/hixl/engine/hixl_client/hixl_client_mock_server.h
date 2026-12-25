/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

/**
 * @file hixl_client_mock_server.h
 * @brief HixlClient 测试使用的模拟服务端 MockHixlServer
 */

#ifndef CANN_HIXL_TESTS_ENGINE_HIXL_CLIENT_MOCK_SERVER_H_
#define CANN_HIXL_TESTS_ENGINE_HIXL_CLIENT_MOCK_SERVER_H_

#include <vector>
#include <cstdint>
#include <thread>
#include <chrono>
#include <cstddef>
#include <string>
#include <iostream>
#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include "depends/ctrl_msg_test_helper.h"
#include "cs/hixl_cs_inner.h"
#define private public
#undef private
#include "engine/endpoint_generator/endpoint_generator.h"

using namespace ::testing;

namespace hixl {

namespace hixl_client_test {

static constexpr uint32_t kServerPort = 26380;

static constexpr uint32_t kBackLog = 1024U;

static constexpr uint32_t kSleepMs = 10;

enum class MockHixlServerMode : uint32_t {
  k4UbNormal = 0,
  k2UbNormal,
  // GetEndpointInfoResp 相关异常
  kGetEndpointInfoResp_BadMagic,
  kGetEndpointInfoResp_BadMsgType,
  kGetEndpointInfoResp_BadBodySizeTooSmall,  // body_size <= sizeof(CtrlMsgType)
  kGetEndpointInfoResp_BadJson,
  kGetEndpointInfoResp_JsonIsNotArray,
  kGetEndpointInfoResp_MissingField,
};

class MockHixlServer {
 public:
  MockHixlServer() : mode_(MockHixlServerMode::k4UbNormal) {}
  ~MockHixlServer() {
    DestroyServerAndUnreg();
  }
  void SetMode(MockHixlServerMode m) {
    mode_ = m;
  }

  Status CreateServer(const std::vector<EndpointConfig> &remote_endpoint_list) {
    HixlServerConfig config{};
    std::vector<EndpointDesc> endpointInfoList;
    for (const auto &ep : remote_endpoint_list) {
      EndpointDesc endpointInfo;
      EndpointGenerator::ConvertToEndpointDesc(ep, endpointInfo);
      endpointInfoList.push_back(endpointInfo);
    }
    HixlServerDesc server_desc{};
    server_desc.server_ip = "127.0.0.1";
    server_desc.server_port = kServerPort;
    server_desc.endpoint_list = endpointInfoList.data();
    server_desc.endpoint_list_num = static_cast<uint32_t>(endpointInfoList.size());
    HixlStatus ret = HixlCSServerCreate(&server_desc, &config, &server_handle_);
    if (ret != HIXL_SUCCESS) {
      std::cerr << "Failed to create CsServer" << std::endl;
      return FAILED;
    }
    std::cout << "Created CsServer successfully" << std::endl;
    return SUCCESS;
  }

  void RegMem(CommMem *mem_list, size_t size) {
    for (size_t i = 0; i < size; ++i) {
      MemHandle mem_handle = nullptr;
      HixlStatus ret = HixlCSServerRegMem(server_handle_, std::to_string(i).c_str(), &mem_list[i], &mem_handle);
      if (ret != HIXL_SUCCESS) {
        std::cerr << "Failed to register memory on CsServer" << std::endl;
        return;
      }
      mem_handles_.emplace_back(mem_handle);
      // 跟踪已注册内存信息，用于构建端点响应中的 mem_info 字段
      MemInfo info;
      info.type = (mem_list[i].type == COMM_MEM_TYPE_DEVICE) ? MEM_DEVICE : MEM_HOST;
      info.addr = reinterpret_cast<uintptr_t>(mem_list[i].addr);
      info.size = mem_list[i].size;
      registered_mem_.push_back(info);
    }
  }

  Status SetEndpointResponse(const std::vector<EndpointConfig> &endpoints) {
    return EndpointGenerator::SerializeEndpointConfigList(endpoints, endpoint_response_);
  }

  void ListenServer() {
    MsgProcessor send_endpoint_cb = [this](const CtrlMsgPluginPtr &connection, const char *msg,
                                           uint64_t msg_len) -> Status {
      (void)msg;
      (void)msg_len;
      connection_ = connection;
      SendResponse();
      return SUCCESS;
    };
    HixlStatus ret = HixlCSServerRegProc(server_handle_, CtrlMsgType::kGetEndpointInfoReq, send_endpoint_cb);
    if (ret != HIXL_SUCCESS) {
      std::cerr << "Failed to register endpoint processor for CsServer" << std::endl;
      return;
    }

    MsgProcessor send_mem_info_cb = [this](const CtrlMsgPluginPtr &connection, const char *msg,
                                           uint64_t msg_len) -> Status {
      (void)msg;
      (void)msg_len;
      connection_ = connection;
      SendMemInfoResponse();
      return SUCCESS;
    };
    ret = HixlCSServerRegProc(server_handle_, CtrlMsgType::kGetMemInfoReq, send_mem_info_cb);
    if (ret != HIXL_SUCCESS) {
      std::cerr << "Failed to register memory info processor for CsServer" << std::endl;
      return;
    }

    ret = HixlCSServerListen(server_handle_, kBackLog);
    if (ret != HIXL_SUCCESS) {
      std::cerr << "Failed to listen on CsServer" << std::endl;
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(kSleepMs));
  }

  void DestroyServerAndUnreg() {
    if (server_handle_ == nullptr) {
      return;
    }

    for (auto mem_handle : mem_handles_) {
      HixlStatus ret = HixlCSServerUnregMem(server_handle_, mem_handle);
      if (ret != HIXL_SUCCESS) {
        std::cerr << "Failed to unregister memory on CsServer" << std::endl;
        return;
      }
    }
    // 清空内存句柄列表
    mem_handles_.clear();

    // 销毁服务器
    HixlStatus ret = HixlCSServerDestroy(server_handle_);
    server_handle_ = nullptr;
    if (ret != HIXL_SUCCESS) {
      std::cerr << "Failed to destroy CsServer" << std::endl;
      return;
    }
  }

 private:
  HixlServerHandle server_handle_ = nullptr;
  std::vector<MemHandle> mem_handles_{};
  std::vector<MemInfo> registered_mem_{};
  CtrlMsgPluginPtr connection_;
  MockHixlServerMode mode_;
  std::string endpoint_response_;

  // JSON字符串常量
  static const std::string kErrorJson;
  static const std::string kRoceEndpointJson;
  static const std::string kUbCtpHostEndpointJson;
  static const std::string kUbCtpDeviceEndpointJson;
  static const std::string kUbCtpPlaneAEndpointJson;
  static const std::string kUbCtpPlaneBEndpointJson;
  static const std::string k2UbJson;
  static const std::string k4UbJson;
  static const std::string kNotArrayJson;
  static const std::string kMissingFieldJson;

  // 通用响应发送方法
  void SendResponseImpl(uint32_t magic, CtrlMsgType msg_type, size_t body_size, const std::string &json_content) {
    // 发送头部
    CtrlMsgHeader header{};
    header.magic = magic;
    header.body_size = body_size;
    test::Connection(connection_)->Send(&header, sizeof(header));

    // 发送消息体
    test::Connection(connection_)->Send(&msg_type, sizeof(msg_type));
    if (!json_content.empty()) {
      test::Connection(connection_)->Send(json_content.data(), json_content.size());
    }
  }

  void SendResponse() {
    if (!endpoint_response_.empty()) {
      SendResponseImpl(kMagicNumber, CtrlMsgType::kGetEndpointInfoResp, sizeof(CtrlMsgType) + endpoint_response_.size(),
                       endpoint_response_);
      return;
    }
    switch (mode_) {
      case MockHixlServerMode::k4UbNormal:
        SendResponseImpl(kMagicNumber, CtrlMsgType::kGetEndpointInfoResp, sizeof(CtrlMsgType) + k4UbJson.size(),
                         k4UbJson);
        break;
      case MockHixlServerMode::k2UbNormal:
        SendResponseImpl(kMagicNumber, CtrlMsgType::kGetEndpointInfoResp, sizeof(CtrlMsgType) + k2UbJson.size(),
                         k2UbJson);
        break;
      case MockHixlServerMode::kGetEndpointInfoResp_BadMagic:
        SendResponseImpl(0xDEADBEEF, CtrlMsgType::kGetEndpointInfoResp, sizeof(CtrlMsgType) + k4UbJson.size(),
                         k4UbJson);
        break;
      case MockHixlServerMode::kGetEndpointInfoResp_BadMsgType:
        SendResponseImpl(kMagicNumber, CtrlMsgType::kCreateChannelReq, sizeof(CtrlMsgType) + k4UbJson.size(), k4UbJson);
        break;
      case MockHixlServerMode::kGetEndpointInfoResp_BadBodySizeTooSmall:
        SendResponseImpl(kMagicNumber, CtrlMsgType::kGetEndpointInfoResp, sizeof(CtrlMsgType) - 1, "");
        break;
      case MockHixlServerMode::kGetEndpointInfoResp_BadJson:
        SendResponseImpl(kMagicNumber, CtrlMsgType::kGetEndpointInfoResp, sizeof(CtrlMsgType) + kErrorJson.size(),
                         kErrorJson);
        break;
      case MockHixlServerMode::kGetEndpointInfoResp_JsonIsNotArray:
        SendResponseImpl(kMagicNumber, CtrlMsgType::kGetEndpointInfoResp, sizeof(CtrlMsgType) + kNotArrayJson.size(),
                         kNotArrayJson);
        break;
      case MockHixlServerMode::kGetEndpointInfoResp_MissingField:
        SendResponseImpl(kMagicNumber, CtrlMsgType::kGetEndpointInfoResp,
                         sizeof(CtrlMsgType) + kMissingFieldJson.size(), kMissingFieldJson);
        break;
      default:
        SendResponseImpl(kMagicNumber, CtrlMsgType::kGetEndpointInfoResp, sizeof(CtrlMsgType) + k4UbJson.size(),
                         k4UbJson);
        break;
    }
  }

  void SendMemInfoResponse() {
    std::string mem_info_json = "[";
    for (size_t i = 0; i < registered_mem_.size(); ++i) {
      if (i > 0) mem_info_json += ",";
      mem_info_json += R"({"type":)" + std::to_string(static_cast<int>(registered_mem_[i].type));
      mem_info_json += R"(,"addr":)" + std::to_string(registered_mem_[i].addr);
      mem_info_json += R"(,"size":)" + std::to_string(registered_mem_[i].size);
      mem_info_json += R"(,"share_handle":[0]})";
    }
    mem_info_json += "]";
    SendResponseImpl(kMagicNumber, CtrlMsgType::kGetMemInfoResp, sizeof(CtrlMsgType) + mem_info_json.size(),
                     mem_info_json);
  }
};

inline const std::string MockHixlServer::kErrorJson = R"({ invalid json )";

inline const std::string MockHixlServer::kRoceEndpointJson = R"({
      "protocol": "roce",
      "comm_id": "127.0.0.1",
      "dst_eid": "",
      "plane": "",
      "placement": "host",
      "net_instance_id": "superpod1-1"
    })";

inline const std::string MockHixlServer::kUbCtpHostEndpointJson = R"({
      "protocol": "ub_ctp",
      "comm_id": "000000000000000000000000c0a80463",
      "dst_eid" : "000000000000000000000000c0a80563",
      "plane": "",
      "placement" : "host",
      "net_instance_id" : "superpod1-1"
    })";

inline const std::string MockHixlServer::kUbCtpDeviceEndpointJson = R"({
      "protocol": "ub_ctp",
      "comm_id": "000000000000000000000000c0a80663",
      "dst_eid" : "000000000000000000000000c0a80763",
      "plane": "",
      "placement" : "device",
      "net_instance_id" : "superpod1-1",
      "device_info": {
        "phy_device_id": 12,
        "super_device_id": -1,
        "super_pod_id": -1
      }
    })";

inline const std::string MockHixlServer::kUbCtpPlaneAEndpointJson = R"({
      "protocol": "ub_ctp",
      "comm_id": "000000000000000000000000c0a80063",
      "dst_eid": "",
      "plane" : "plane-a",
      "placement" : "device",
      "net_instance_id" : "superpod1-1",
      "device_info": {
        "phy_device_id": 12,
        "super_device_id": -1,
        "super_pod_id": -1
      }
    })";

inline const std::string MockHixlServer::kUbCtpPlaneBEndpointJson = R"({
      "protocol": "ub_ctp",
      "comm_id": "000000000000000000000000c0a80163",
      "dst_eid": "",
      "plane" : "plane-b",
      "placement" : "host",
      "net_instance_id" : "superpod1-1"
    })";

// 使用原始字符串字面量构建k2UbJson和k4UbJson
inline const std::string MockHixlServer::k2UbJson =
    R"([)" + kRoceEndpointJson + R"(,)" + kUbCtpHostEndpointJson + R"(,)" + kUbCtpDeviceEndpointJson + R"(])";

inline const std::string MockHixlServer::k4UbJson =
    R"([)" + kRoceEndpointJson + R"(,)" + kUbCtpHostEndpointJson + R"(,)" + kUbCtpDeviceEndpointJson + R"(,)" +
    kUbCtpPlaneAEndpointJson + R"(,)" + kUbCtpPlaneBEndpointJson + R"(])";

inline const std::string MockHixlServer::kNotArrayJson = R"(
    {
      "protocol": "roce",
      "comm_id": "127.0.0.1",
      "dst_eid": "",
      "plane": "",
      "placement": "device",
      "net_instance_id": "superpod1-1"
    }
  )";

inline const std::string MockHixlServer::kMissingFieldJson = R"([
    {
      "comm_id": "127.0.0.1",
      "dst_eid": "",
      "plane": "",
      "placement": "device",
      "net_instance_id": "superpod1-1"
    }
  ])";

}  // namespace hixl_client_test

}  // namespace hixl

#endif  // CANN_HIXL_TESTS_ENGINE_HIXL_CLIENT_MOCK_SERVER_H_
