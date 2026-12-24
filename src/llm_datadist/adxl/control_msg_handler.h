/**
 * Copyright (c) 2025 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_ADXL_CONTROL_MSG_HANDLER_H_
#define CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_ADXL_CONTROL_MSG_HANDLER_H_

#include <chrono>
#include <cstring>
#include "common/ctrl_msg_plugin.h"

#include "nlohmann/json.hpp"
#include "acl/acl.h"
#include "adxl/adxl_types.h"
#include "adxl_checker.h"
#include "common/llm_log.h"

namespace adxl {
const uint32_t kMagicNumber = 0xA1B2C3D4;
struct ProtocolHeader {
  uint32_t magic;
  uint64_t body_size;
};

enum class ControlMsgType : int32_t {
  kHeartBeat = 1,
  kBufferReq = 2,
  kBufferResp = 3,
  kNotify = 4,
  kNotifyAck = 5,
  kRequestDisconnect = 6,
  kRequestDisconnectResp = 7,
  kDisconnect = 8,
  kDisconnectResp = 9,
  kEnd
};

struct HeartbeatMsg {
  char msg;
};

struct NotifyMsg {
  uint64_t req_id;
  std::string name;
  std::string notify_msg;
};

struct NotifyAck {
  uint64_t req_id;
};

inline void to_json(nlohmann::json &j, const NotifyAck &msg) {
  j = nlohmann::json{{"req_id", msg.req_id}};
}

inline void from_json(const nlohmann::json &j, NotifyAck &msg) {
  j.at("req_id").get_to(msg.req_id);
}

enum class TransferType : int32_t {
  kWriteH2RH = 1,
  kReadRH2H = 2,
  kWriteH2RD = 3,
  kReadRH2D = 4,
  kWriteD2RH = 5,
  kReadRD2H = 6,
  kWriteD2RD = 7,
  kReadRD2D = 8,
  kEnd
};

struct BufferReq {
  TransferType transfer_type{TransferType::kEnd};
  uint64_t req_id{0};
  uint64_t timeout{0};
  std::vector<uintptr_t> src_addrs{};
  uintptr_t buffer_addr{};
  std::vector<uintptr_t> dst_addrs{};
  std::vector<size_t> buffer_lens{};
  uint64_t total_buffer_len{0};
  // just use for local process
  uintptr_t local_buffer_addr{0};
  std::chrono::steady_clock::time_point recv_start_time{};
};

struct BufferResp {
  TransferType transfer_type{TransferType::kEnd};
  uint64_t req_id{0};
  uint64_t timeout{0};
  std::vector<uintptr_t> src_addrs{};
  uintptr_t buffer_addr{0};
  std::vector<size_t> buffer_lens{};
  uint64_t total_buffer_len{0};
};

inline void from_json(const nlohmann::json &j, BufferReq &req) {
  req.transfer_type = static_cast<TransferType>(j.at("transfer_type").get<int32_t>());
  j.at("req_id").get_to(req.req_id);
  j.at("timeout").get_to(req.timeout);
  j.at("src_addrs").get_to(req.src_addrs);
  j.at("buffer_addr").get_to(req.buffer_addr);
  j.at("dst_addrs").get_to(req.dst_addrs);
  j.at("buffer_lens").get_to(req.buffer_lens);
  j.at("total_buffer_len").get_to(req.total_buffer_len);
}

inline void to_json(nlohmann::json &j, const BufferReq &req) {
  j = nlohmann::json{{"transfer_type", static_cast<int32_t>(req.transfer_type)},
                     {"req_id", req.req_id},
                     {"timeout", req.timeout},
                     {"src_addrs", req.src_addrs},
                     {"buffer_addr", req.buffer_addr},
                     {"dst_addrs", req.dst_addrs},
                     {"buffer_lens", req.buffer_lens},
                     {"total_buffer_len", req.total_buffer_len}};
}

inline void to_json(nlohmann::json &j, const BufferResp &resp) {
  j = nlohmann::json{
      {"transfer_type", static_cast<int32_t>(resp.transfer_type)},
      {"req_id", resp.req_id},
      {"timeout", resp.timeout},
      {"src_addrs", resp.src_addrs},
      {"buffer_addr", resp.buffer_addr},
      {"buffer_lens", resp.buffer_lens},
      {"total_buffer_len", resp.total_buffer_len},
  };
}

inline void from_json(const nlohmann::json &j, BufferResp &resp) {
  resp.transfer_type = static_cast<TransferType>(j.at("transfer_type").get<int32_t>());
  j.at("req_id").get_to(resp.req_id);
  j.at("timeout").get_to(resp.timeout);
  j.at("src_addrs").get_to(resp.src_addrs);
  j.at("buffer_addr").get_to(resp.buffer_addr);
  j.at("buffer_lens").get_to(resp.buffer_lens);
  if (j.contains("total_buffer_len")) {
    j.at("total_buffer_len").get_to(resp.total_buffer_len);
  }
}

inline void to_json(nlohmann::json &j, const HeartbeatMsg &msg) {
  j = nlohmann::json{{"msg", msg.msg}};
}

inline void from_json(const nlohmann::json &j, HeartbeatMsg &msg) {
  j.at("msg").get_to(msg.msg);
}

inline void to_json(nlohmann::json &j, const NotifyMsg &msg) {
  j = nlohmann::json{{"req_id", msg.req_id}, {"name", msg.name}, {"notify_msg", msg.notify_msg}};
}

inline void from_json(const nlohmann::json &j, NotifyMsg &msg) {
  j.at("req_id").get_to(msg.req_id);
  j.at("name").get_to(msg.name);
  j.at("notify_msg").get_to(msg.notify_msg);
}

struct RequestDisconnectMsg {
  std::string channel_id;
  uint64_t timeout{1000};
  uint64_t req_id{0};
};

inline void to_json(nlohmann::json &j, const RequestDisconnectMsg &msg) {
  j = nlohmann::json{{"channel_id", msg.channel_id}, {"timeout", msg.timeout}, {"req_id", msg.req_id}};
}

inline void from_json(const nlohmann::json &j, RequestDisconnectMsg &msg) {
  j.at("channel_id").get_to(msg.channel_id);
  j.at("timeout").get_to(msg.timeout);
  if (j.contains("req_id")) {
    j.at("req_id").get_to(msg.req_id);
  }
}

struct RequestDisconnectResp {
  std::string channel_id;
  uint64_t req_id{0};
  bool can_disconnect{false};
  bool disconnected{false};
  uint32_t error_code{0};
  std::string error_message;
};

inline void to_json(nlohmann::json &j, const RequestDisconnectResp &resp) {
  j = nlohmann::json{{"channel_id", resp.channel_id},         {"req_id", resp.req_id},
                     {"can_disconnect", resp.can_disconnect}, {"disconnected", resp.disconnected},
                     {"error_code", resp.error_code},         {"error_message", resp.error_message}};
}

inline void from_json(const nlohmann::json &j, RequestDisconnectResp &resp) {
  j.at("channel_id").get_to(resp.channel_id);
  if (j.contains("req_id")) {
    j.at("req_id").get_to(resp.req_id);
  }
  j.at("can_disconnect").get_to(resp.can_disconnect);
  j.at("disconnected").get_to(resp.disconnected);
  j.at("error_code").get_to(resp.error_code);
  j.at("error_message").get_to(resp.error_message);
}

struct ChannelDisconnectMsg {
  std::string channel_id;
  uint64_t req_id{0};
};

inline void to_json(nlohmann::json &j, const ChannelDisconnectMsg &msg) {
  j = nlohmann::json{{"channel_id", msg.channel_id}, {"req_id", msg.req_id}};
}

inline void from_json(const nlohmann::json &j, ChannelDisconnectMsg &msg) {
  j.at("channel_id").get_to(msg.channel_id);
  j.at("req_id").get_to(msg.req_id);
}

struct ChannelDisconnectResp {
  std::string channel_id;
  uint64_t req_id{0};
  uint32_t error_code{0};
  std::string error_message;
};

inline void to_json(nlohmann::json &j, const ChannelDisconnectResp &resp) {
  j = nlohmann::json{{"channel_id", resp.channel_id},
                     {"req_id", resp.req_id},
                     {"error_code", resp.error_code},
                     {"error_message", resp.error_message}};
}

inline void from_json(const nlohmann::json &j, ChannelDisconnectResp &resp) {
  j.at("channel_id").get_to(resp.channel_id);
  j.at("req_id").get_to(resp.req_id);
  j.at("error_code").get_to(resp.error_code);
  j.at("error_message").get_to(resp.error_message);
}

std::string TransferTypeToString(TransferType type);

inline bool ValidateJsonNestingDepth(const char *data, size_t len, size_t max_depth, size_t &actual_depth) {
  size_t depth = 0U;
  actual_depth = 0U;
  bool in_string = false;
  bool escaped = false;
  for (size_t i = 0U; i < len; ++i) {
    const char ch = data[i];
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (ch == '\\') {
        escaped = true;
      } else if (ch == '"') {
        in_string = false;
      }
      continue;
    }
    if (ch == '"') {
      in_string = true;
    } else if (ch == '{' || ch == '[') {
      ++depth;
      if (depth > actual_depth) {
        actual_depth = depth;
      }
      if (depth > max_depth) {
        return false;
      }
    } else if (ch == '}' || ch == ']') {
      if (depth > 0U) {
        --depth;
      }
    }
  }
  return true;
}

class ControlMsgHandler {
 public:
  static constexpr size_t kMaxControlJsonDepth = 16U;

  template <typename T>
  static Status Deserialize(const char *msg_str, size_t msg_len, T &msg) {
    ADXL_CHK_BOOL_RET_STATUS(msg_str != nullptr, PARAM_INVALID, "Failed to load msg, msg_str is nullptr.");
    ADXL_CHK_BOOL_RET_STATUS(msg_len > 0U, PARAM_INVALID, "Failed to load msg, invalid msg_len:%zu B, must be > 0 B.",
                             msg_len);
    size_t actual_depth = 0U;
    ADXL_CHK_BOOL_RET_STATUS(ValidateJsonNestingDepth(msg_str, msg_len, kMaxControlJsonDepth, actual_depth),
                             PARAM_INVALID, "Failed to load msg, json nesting depth:%zu exceeds max:%zu", actual_depth,
                             kMaxControlJsonDepth);
    try {
      auto j = nlohmann::json::parse(msg_str, msg_str + msg_len);
      msg = j.get<T>();
    } catch (const nlohmann::json::exception &e) {
      LLMLOGE(PARAM_INVALID, "Failed to load msg, exception:%s", e.what());
      return PARAM_INVALID;
    }
    return SUCCESS;
  }

  template <typename T>
  static Status Deserialize(const char *msg_str, T &msg) {
    ADXL_CHK_BOOL_RET_STATUS(msg_str != nullptr, PARAM_INVALID, "Failed to load msg, msg_str is nullptr.");
    return Deserialize(msg_str, std::strlen(msg_str), msg);
  }

  template <typename T>
  static Status SendMsg(const hixl::CtrlMsgPluginPtr &connection, ControlMsgType msg_type, const T &msg,
                        uint64_t timeout) {
    std::string msg_str;
    ADXL_CHK_STATUS_RET(Serialize(msg, msg_str), "Failed to serialize msg");
    ADXL_CHK_STATUS_RET(SendMsgByProtocol(connection, msg_type, msg_str, timeout), "Failed to send msg");
    return SUCCESS;
  }

  template <typename T>
  static Status Serialize(const T &msg, std::string &msg_str) {
    try {
      nlohmann::json j = msg;
      msg_str = j.dump();
    } catch (const nlohmann::json::exception &e) {
      LLMLOGE(PARAM_INVALID, "Failed to dump msg to str, exception:%s", e.what());
      return PARAM_INVALID;
    }
    return SUCCESS;
  }

 private:
  static Status SendMsgByProtocol(const hixl::CtrlMsgPluginPtr &connection, ControlMsgType msg_type,
                                  const std::string &msg_str, uint64_t timeout);
  static Status Write(const hixl::CtrlMsgPluginPtr &connection, const void *buf, size_t len, uint64_t timeout,
                      std::chrono::steady_clock::time_point &start);
};
}  // namespace adxl

#endif  // CANN_GRAPH_ENGINE_RUNTIME_LLM_DATADIST_V2_ADXL_CONTROL_MSG_HANDLER_H_
