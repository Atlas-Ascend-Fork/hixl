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
 * @file hixl_cs_client_mini_server.h
 * @brief HixlCSClient 测试使用的模拟服务端 MiniServer
 */

#ifndef CANN_HIXL_TESTS_CS_HIXL_CS_CLIENT_MINI_SERVER_H_
#define CANN_HIXL_TESTS_CS_HIXL_CS_CLIENT_MINI_SERVER_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "common/ctrl_msg.h"

namespace hixl {

namespace hixl_cs_client_test {

static constexpr uint32_t kPort = 26370;
static constexpr int kMemReqCnt = 0U;
static constexpr uint32_t kZero = 0U;
static constexpr int kMilliSeconds10 = 10;
static constexpr int kMilliSeconds1 = 11;
static constexpr int kListenN = 16;
static constexpr int kGetMemReqCnt = 2;
static constexpr uint64_t kMatchChannelIndex = 7UL;

enum class MiniSrvMode : uint32_t {
  kNormal = 0,

  // --- Connect：MatchEndpointResp 正常；CreateChannelResp 相关异常 ---
  kConnectResp_BadMagic,
  kConnectResp_BadBodySize,
  kConnectResp_BadMsgType,
  kConnectResp_FailResult,

  // --- GetRemoteMemResp 相关异常 ---
  kGetRemoteMemResp_BadMagic,
  kGetRemoteMemResp_BadMsgType,
  kGetRemoteMemResp_BadBodySizeTooSmall,  // body_size <= sizeof(CtrlMsgType)
  kGetRemoteMemResp_BadJson,
  kGetRemoteMemResp_MissingFieldResult,
  kGetRemoteMemResp_MissingFieldMemDescs,
  kGetRemoteMemResp_FailResult,

  // --- ImportRemoteMem 触发的校验/冲突 ---
  kGetRemoteMemResp_EmptyList,        // result=0, mem_descs=[]
  kGetRemoteMemResp_ExportDescEmpty,  // export_desc="" -> handler 会让解析后 export_len=0
  kGetRemoteMemResp_DuplicateAddr,    // 两个 mem 用同 addr -> RecordMemory(true) 冲突
  kGetRemoteMemResp_MemImportFail,
  kGetRemoteMemResp_PartialArrayFail,      // 数组中途解析失败 (覆盖资源释放)
  kGetRemoteMemResp_ExportDescOutOfRange,  // export_desc 值超过 UINT8_MAX (255)
  kGetRemoteMemResp_ExportDescNotInt       // export_desc 里面不是整数
};

class MiniServer {
 public:
  MiniServer() = default;
  ~MiniServer();

  void EnableAltMemResp(bool on) {
    mem_resp_use_alt_ = on;
  }
  void SetConnectMode(MiniSrvMode m) {
    connect_mode_ = m;
  }
  void SetGetRemoteMemMode(MiniSrvMode m) {
    mem_mode_ = m;
  }
  bool GetLastCreateChannelReq(CreateChannelReq &req) const;

  uint16_t Start();
  void Stop();

 private:
  static void SetNonBlock(int fd);
  static bool IsEagainOrWouldBlock(int err) noexcept;
  static bool HandleRetryableErrno(int err);
  static bool SendAll(int fd, void *buf, size_t n);
  static bool RecvAll(int fd, void *buf, size_t n);
  static bool PackCtrlTypeAndPayload(std::vector<uint8_t> &body, uint64_t total_body_bytes, CtrlMsgType msg_type,
                                     const void *payload, size_t payload_size);
  static void SendCtrlResponse(int fd, CtrlMsgHeader &hdr, std::vector<uint8_t> &body);
  static std::string GetRemoteMemJsonNormal();
  static std::string GetRemoteMemJsonAlt();

  bool SetupListenSocket();
  bool AcceptOnce();
  bool RecvOneMessage(CtrlMsgHeader &hdr, std::vector<uint8_t> &body);
  bool DispatchMessage(const std::vector<uint8_t> &body);
  void HandleRequestsLoop();
  void ThreadMain();
  void HandleMatchEndpoint(int fd);
  bool SendCreateChannelPermitIfNeeded(int fd, const CreateChannelReq &req) const;
  void ApplyConnectMode(CtrlMsgHeader &resp_hdr, CtrlMsgType &resp_type, CreateChannelResp &resp) const;
  void HandleCreateChannel(int fd, const std::vector<uint8_t> &req_body);
  std::string BuildGetRemoteMemJson() const;
  void ApplySpecialMemJsonByMode(std::string &json_str) const;
  bool HandleGetRemoteMemExceptionModes(int fd, CtrlMsgHeader &resp_hdr, CtrlMsgType &resp_type, std::string &json_str);
  void SendBodySizeTooSmall(int fd, CtrlMsgHeader &resp_hdr, const CtrlMsgType &resp_type);
  void SendGetRemoteMemResponse(int fd, CtrlMsgHeader &resp_hdr, const CtrlMsgType &resp_type,
                                const std::string &json_str);
  void HandleGetRemoteMem(int fd);

  std::atomic<bool> stop_{false};
  uint32_t port_{0};
  std::thread worker_;
  int listen_fd_{-1};
  int conn_fd_{-1};

  int get_mem_req_cnt_{0};
  bool mem_resp_use_alt_{false};
  bool has_last_create_channel_req_{false};
  CreateChannelReq last_create_channel_req_{};

  MiniSrvMode connect_mode_{MiniSrvMode::kNormal};
  MiniSrvMode mem_mode_{MiniSrvMode::kNormal};
};

}  // namespace hixl_cs_client_test

}  // namespace hixl

#endif  // CANN_HIXL_TESTS_CS_HIXL_CS_CLIENT_MINI_SERVER_H_
