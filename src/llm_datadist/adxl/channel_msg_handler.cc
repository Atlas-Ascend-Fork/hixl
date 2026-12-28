/**
 * Copyright (c) 2025-2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "channel_msg_handler.h"
#include <algorithm>
#include <chrono>
#include "nlohmann/json.hpp"
#include "adxl/adxl_types.h"
#include "common/hixl_utils.h"
#include "common/rank_table_generator.h"
#include "common/msg_handler_plugin.h"
#include "comm_adapter/comm_adapter.h"
#include "common/llm_utils.h"
#include "common/tls/tls_manager.h"
#include "comm_channel.h"
#include "common/llm_checker.h"
#include "common/llm_scope_guard.h"
#include "common/def_types.h"
#include "adxl_utils.h"
#include "control_msg_handler.h"
#include "statistic_manager.h"

namespace adxl {

namespace {
constexpr int32_t kWaitRespTime = 20;
constexpr int32_t kCheckDisconnetPeriod = 10;
constexpr int32_t kMaxTrafficClassRange = 255;
constexpr int32_t kTrafficClassStep = 4;
constexpr int32_t kMaxServiceLevel = 7;
constexpr uint64_t kMillisToMicros = 1000ULL;

Status SendRequestDisconnectMsg(const ChannelPtr &channel, const RequestDisconnectMsg &req_msg) {
  const uint64_t send_timeout_us = req_msg.timeout * kMillisToMicros;
  return channel->SendControlMsg([&req_msg, send_timeout_us](const hixl::CtrlMsgPluginPtr &conn) {
    return ControlMsgHandler::SendMsg(conn, ControlMsgType::kRequestDisconnect, req_msg, send_timeout_us);
  });
}

}  // namespace

Status ChannelMsgHandler::GetPeerCertFingerprint(const hixl::CtrlMsgPluginPtr &connection,
                                                 std::string &fingerprint) const {
  fingerprint.clear();
  const auto config = hixl::TlsManager::GetInstance().GetConfig();
  if (!config.Enabled()) {
    // Peer identity is only enforced with TLS peer verification enabled.
    return SUCCESS;
  }
  HIXL_CHK_STATUS_RET(connection->GetPeerCertificateFingerprint(fingerprint),
                      "Failed to get peer certificate fingerprint, connection:%s", connection->Desc().c_str());
  HIXL_CHK_BOOL_RET_STATUS(!fingerprint.empty(), FAILED, "Peer certificate fingerprint is empty, connection:%s",
                           connection->Desc().c_str());
  return SUCCESS;
}

bool ChannelMsgHandler::PeerFingerprintMatches(const std::string &recorded, const std::string &provided) {
  return !recorded.empty() && !provided.empty() && recorded == provided;
}

static inline void from_json(const nlohmann::json &j, AddrInfo &op_desc) {
  j.at("mem_type").get_to(op_desc.mem_type);
  j.at("start_addr").get_to(op_desc.start_addr);
  j.at("end_addr").get_to(op_desc.end_addr);
}

static inline void to_json(nlohmann::json &j, const AddrInfo &op_desc) {
  j = nlohmann::json{
      {"mem_type", op_desc.mem_type}, {"start_addr", op_desc.start_addr}, {"end_addr", op_desc.end_addr}};
}

static void from_json(const nlohmann::json &j, ChannelConnectInfo &c) {
  j.at("channel_id").get_to(c.channel_id);
  j.at("comm_res").get_to(c.comm_res);
  j.at("timeout").get_to(c.timeout);
  j.at("addrs").get_to(c.addrs);
}

static void to_json(nlohmann::json &j, const ChannelConnectInfo &c) {
  j = nlohmann::json{};
  j["channel_id"] = c.channel_id;
  j["comm_res"] = c.comm_res;
  j["timeout"] = c.timeout;
  j["addrs"] = c.addrs;
  j["share_handles"] = nlohmann::json::array();
}

static void from_json(const nlohmann::json &j, ChannelStatus &c) {
  j.at("error_code").get_to(c.error_code);
  j.at("error_message").get_to(c.error_message);
}

static void to_json(nlohmann::json &j, const ChannelStatus &c) {
  j = nlohmann::json{};
  j["error_code"] = c.error_code;
  j["error_message"] = c.error_message;
}

template <typename T>
Status ChannelMsgHandler::Serialize(const T &msg, std::string &msg_str) {
  try {
    nlohmann::json j = msg;
    msg_str = j.dump();
  } catch (const nlohmann::json::exception &e) {
    LLMLOGE(PARAM_INVALID, "Failed to dump msg to str, exception:%s", e.what());
    return PARAM_INVALID;
  }
  return SUCCESS;
}

template <typename T>
Status ChannelMsgHandler::Deserialize(const char *msg_str, uint64_t msg_len, T &msg) {
  ADXL_CHK_BOOL_RET_STATUS(msg_str != nullptr, PARAM_INVALID, "Failed to deserialize msg, msg_str is nullptr.");
  ADXL_CHK_BOOL_RET_STATUS(msg_len > 0U, PARAM_INVALID,
                           "Failed to deserialize msg, invalid msg_len:%lu B, must be > 0 B.", msg_len);
  size_t len = static_cast<size_t>(msg_len);
  while (len > 0U && msg_str[len - 1U] == '\0') {
    --len;
  }
  size_t actual_depth = 0U;
  ADXL_CHK_BOOL_RET_STATUS(
      ValidateJsonNestingDepth(msg_str, len, ControlMsgHandler::kMaxControlJsonDepth, actual_depth), PARAM_INVALID,
      "Failed to deserialize msg, json nesting depth:%zu exceeds max:%zu", actual_depth,
      ControlMsgHandler::kMaxControlJsonDepth);
  try {
    auto j = nlohmann::json::parse(msg_str, msg_str + len);
    msg = j.get<T>();
  } catch (const nlohmann::json::exception &e) {
    LLMLOGE(PARAM_INVALID, "Failed to load msg, exception:%s", e.what());
    return PARAM_INVALID;
  }
  return SUCCESS;
}

template <typename T>
Status ChannelMsgHandler::SendMsg(const hixl::CtrlMsgPluginPtr &connection, ChannelMsgType msg_type, const T &msg) {
  std::string msg_str;
  ADXL_CHK_STATUS_RET(ChannelMsgHandler::Serialize(msg, msg_str), "Failed to serialize msg");
  ADXL_CHK_LLM_RET(llm::MsgHandlerPlugin::SendMsg(connection, static_cast<int32_t>(msg_type), msg_str),
                   "Failed to send msg");
  return SUCCESS;
}

template <typename T>
Status ChannelMsgHandler::RecvMsg(const hixl::CtrlMsgPluginPtr &connection, ChannelMsgType msg_type, T &msg,
                                  int32_t timeout_ms) {
  std::vector<char> msg_str;
  int32_t type = 0;
  ADXL_CHK_LLM_RET(llm::MsgHandlerPlugin::RecvMsg(connection, type, msg_str, timeout_ms), "Failed to recv msg");
  ADXL_CHK_BOOL_RET_STATUS(msg_type == static_cast<ChannelMsgType>(type), FAILED,
                           "Failed to check recv msg type:%d, expect type:%d", type, static_cast<int32_t>(msg_type));
  ADXL_CHK_STATUS_RET(ChannelMsgHandler::Deserialize(&msg_str[0], msg_str.size(), msg), "Failed to deserialize msg");
  return SUCCESS;
}

Status ChannelMsgHandler::ParseTrafficClass(const std::map<AscendString, AscendString> &options) {
  std::string traffic_class_str;
  const auto &traffic_it = options.find(hixl::OPTION_RDMA_TRAFFIC_CLASS);
  if (traffic_it != options.cend()) {
    traffic_class_str = traffic_it->second.GetString();
  } else {
    const auto &traffic_it2 = options.find(adxl::OPTION_RDMA_TRAFFIC_CLASS);
    if (traffic_it2 != options.cend()) {
      traffic_class_str = traffic_it2->second.GetString();
    }
  }

  if (!traffic_class_str.empty()) {
    int32_t traffic_class = 0;
    ADXL_CHK_LLM_RET(llm::LLMUtils::ToNumber(traffic_class_str, traffic_class), "%s is invalid, value = %s",
                     hixl::OPTION_RDMA_TRAFFIC_CLASS, traffic_class_str.c_str());
    ADXL_CHK_BOOL_RET_STATUS(
        traffic_class >= 0 && traffic_class <= kMaxTrafficClassRange && (traffic_class % kTrafficClassStep == 0),
        PARAM_INVALID, "%s is invalid, value = %d, must be in [0, %d] and a multiple of %d",
        hixl::OPTION_RDMA_TRAFFIC_CLASS, traffic_class, kMaxTrafficClassRange, kTrafficClassStep);
    comm_config_.hcclRdmaTrafficClass = traffic_class;
    LLMLOGI("set rdma traffic class to %d.", traffic_class);
  }
  return SUCCESS;
}

Status ChannelMsgHandler::ParseServiceLevel(const std::map<AscendString, AscendString> &options) {
  std::string service_level_str;
  const auto &service_it = options.find(hixl::OPTION_RDMA_SERVICE_LEVEL);
  if (service_it != options.cend()) {
    service_level_str = service_it->second.GetString();
  } else {
    const auto &service_it2 = options.find(adxl::OPTION_RDMA_SERVICE_LEVEL);
    if (service_it2 != options.cend()) {
      service_level_str = service_it2->second.GetString();
    }
  }

  if (!service_level_str.empty()) {
    int32_t service_level = 0;
    ADXL_CHK_LLM_RET(llm::LLMUtils::ToNumber(service_level_str, service_level), "%s is invalid, value = %s",
                     hixl::OPTION_RDMA_SERVICE_LEVEL, service_level_str.c_str());
    ADXL_CHK_BOOL_RET_STATUS(service_level >= 0 && service_level <= kMaxServiceLevel, PARAM_INVALID,
                             "%s is invalid, value = %d, must be in [0, %d]", hixl::OPTION_RDMA_SERVICE_LEVEL,
                             service_level, kMaxServiceLevel);
    comm_config_.hcclRdmaServiceLevel = service_level;
    LLMLOGI("set rdma service level to %d.", service_level);
  }
  return SUCCESS;
}

Status ChannelMsgHandler::Initialize(const std::map<AscendString, AscendString> &options, SegmentTable *segment_table) {
  ADXL_CHECK_NOTNULL(channel_manager_);
  ADXL_CHK_ACL_RET(aclrtGetCurrentContext(&aclrt_context_));
  ADXL_CHK_ACL_RET(aclrtGetDevice(&device_id_));
  HIXL_CHK_STATUS_RET(hixl::ParseListenInfo(listen_info_, local_ip_, listen_port_), "Failed to parse listen info");
  ADXL_CHK_LLM_RET(llm::LocalCommResGenerator::Generate(local_ip_, device_id_, local_comm_res_, device_port_),
                   "Failed to generate local comm res, local_ip:%s, device_id:%d", local_ip_.c_str(), device_id_);
  llm::CommAdapter::GetInstance().DlHcclCommConfigInit(&comm_config_);
  ADXL_CHK_STATUS_RET(ParseTrafficClass(options), "Failed to parse traffic class");
  ADXL_CHK_STATUS_RET(ParseServiceLevel(options), "Failed to parse service level");
  ADXL_CHK_LLM_RET(handler_plugin_.Initialize(), "Failed to initialize control listener");
  if (listen_port_ > 0) {
    ADXL_CHK_STATUS_RET(StartDaemon(local_ip_, listen_port_), "Failed to start listen daemon, ip:%s, port:%u",
                        local_ip_.c_str(), listen_port_);
    LLMEVENT("start daemon success, listen on %s:%u", local_ip_.c_str(), listen_port_);
  }
  segment_table_ = segment_table;
  channel_manager_->SetChannelDisconnectResponseCallback(
      [this](const std::string &channel_id, const ChannelDisconnectResp &resp) {
        std::lock_guard<std::mutex> lock(pending_req_mutex_);
        auto it = pending_channel_disconnects_.find(resp.req_id);
        if (it == pending_channel_disconnects_.end() || it->second->expected_channel_id != channel_id) {
          LLMLOGW("Ignore channel disconnect resp with mismatched or unknown channel:%s, req_id:%lu.",
                  channel_id.c_str(), resp.req_id);
          return;
        }
        it->second->resp = resp;
        it->second->received = true;
        it->second->cv.notify_one();
      });
  channel_manager_->SetChannelClosedCallback([this](const std::string &channel_id) {
    std::lock_guard<std::mutex> lock(pending_req_mutex_);
    for (auto &entry : pending_channel_disconnects_) {
      if (entry.second->expected_channel_id == channel_id) {
        entry.second->connection_closed = true;
        entry.second->cv.notify_one();
      }
    }
  });
  if (user_config_channel_pool_) {
    ADXL_CHK_STATUS_RET(InitChannelPool(), "Failed to Init ChannelPool.");
  }
  return SUCCESS;
}

void ChannelMsgHandler::Finalize() {
  if (eviction_thread_.joinable()) {
    stop_eviction_ = true;
    evict_cv_.notify_all();
    eviction_thread_.join();
  }

  StopDaemon();
  std::lock_guard<std::mutex> lock(mutex_);
  for (const auto &it : handle_to_addr_) {
    auto handle = it.first;
    (void)llm::CommAdapter::GetInstance().DlHcclDeregisterGlobalMem(handle);
  }
  handle_to_addr_.clear();
  if (segment_table_ != nullptr) {
    segment_table_->Clear();
  }
}

Status ChannelMsgHandler::RegisterMem(const MemDesc &mem, MemType type, MemHandle &mem_handle) {
  // mem.addr/mem.len come from the API caller; reject ranges whose end wraps around so the segment table never
  // stores a start > end range that would silently bypass later Contains() checks.
  uint64_t mem_end = 0U;
  ADXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(mem.addr, mem.len, mem_end), PARAM_INVALID,
                           "mem range overflow, addr:%lu, len:%zu.", mem.addr, mem.len);
  CommMem hccl_mem = {};
  hccl_mem.type = type == MEM_DEVICE ? COMM_MEM_TYPE_DEVICE : COMM_MEM_TYPE_HOST;
  hccl_mem.addr = reinterpret_cast<void *>(mem.addr);
  hccl_mem.size = mem.len;
  ADXL_CHK_HCCL_RET(llm::CommAdapter::GetInstance().DlHcclRegisterGlobalMem(&hccl_mem, &mem_handle));
  LLMLOGI("Add local mem range start:%lu, end:%lu, type:%s, channel:%s.", mem.addr, mem_end,
          hixl::MemTypeToString(static_cast<hixl::MemType>(type)).c_str(), listen_info_.c_str());
  // keep same lock order with DeregisterMem
  std::lock_guard<std::mutex> lock(mutex_);
  ADXL_CHK_BOOL_RET_STATUS(segment_table_ != nullptr, FAILED, "Segment table is null.");
  segment_table_->AddRange(listen_info_, mem.addr, mem_end, type);
  handle_to_addr_[mem_handle] = AddrInfo{mem.addr, mem_end, type};
  LLMLOGI("RegisterMem success: handle=%p, total registered handles=%zu.", mem_handle, handle_to_addr_.size());
  return SUCCESS;
}

Status ChannelMsgHandler::DeregisterMem(MemHandle mem_handle) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = handle_to_addr_.find(mem_handle);
  if (it == handle_to_addr_.end()) {
    LLMLOGW("handle:%p is not registered.", mem_handle);
    return SUCCESS;
  }
  auto &addr_info = it->second;
  ADXL_CHK_BOOL_RET_STATUS(segment_table_ != nullptr, FAILED, "Segment table is null.");
  segment_table_->RemoveRange(listen_info_, addr_info.start_addr, addr_info.end_addr, addr_info.mem_type);
  ADXL_CHK_HCCL_RET(llm::CommAdapter::GetInstance().DlHcclDeregisterGlobalMem(mem_handle));
  handle_to_addr_.erase(it);
  LLMLOGI("DeregisterMem success: handle=%p, total registered handles=%zu.", mem_handle, handle_to_addr_.size());
  return SUCCESS;
}

Status ChannelMsgHandler::RegisterCallbackProcessor(int32_t msg_type, CallbackProcessor processor) {
  std::lock_guard<std::mutex> lock(callback_mutex_);
  auto it = callbacks_.find(msg_type);
  ADXL_CHK_BOOL_RET_STATUS(it == callbacks_.cend(), PARAM_INVALID, "msg type:%d already exist.", msg_type);
  callbacks_[msg_type] = processor;
  return SUCCESS;
}

Status ChannelMsgHandler::StartDaemon(const std::string &ip, uint32_t listen_port) {
  handler_plugin_.RegisterConnectedProcess([this](const hixl::CtrlMsgPluginPtr &connection, bool &keep_connection) {
    (void)ConnectedProcess(connection, keep_connection);
  });
  ADXL_CHK_STATUS_RET(RegisterCallbackProcessor(static_cast<int32_t>(ChannelMsgType::kConnect),
                                                [this](const hixl::CtrlMsgPluginPtr &connection, const char *msg,
                                                       uint64_t msg_len, bool &keep_connection) -> Status {
                                                  ADXL_CHK_STATUS_RET(
                                                      ProcessConnectRequest(connection, msg, msg_len, keep_connection),
                                                      "Failed to process connect request");
                                                  return SUCCESS;
                                                }),
                      "Failed to register connect callback");
  ADXL_CHK_STATUS_RET(RegisterCallbackProcessor(static_cast<int32_t>(ChannelMsgType::kDisconnect),
                                                [this](const hixl::CtrlMsgPluginPtr &connection, const char *msg,
                                                       uint64_t msg_len, bool &keep_connection) -> Status {
                                                  ADXL_CHK_STATUS_RET(ProcessDisconnectRequest(connection, msg, msg_len,
                                                                                               keep_connection),
                                                                      "Failed to process disconnect request");
                                                  return SUCCESS;
                                                }),
                      "Failed to register connect callback");
  ADXL_CHK_LLM_RET(handler_plugin_.StartDaemon(ip, listen_port), "Failed to start daemon.");
  return SUCCESS;
}

Status ChannelMsgHandler::StopDaemon() {
  handler_plugin_.Finalize();
  return SUCCESS;
}

Status ChannelMsgHandler::ValidateExistingServerChannel(const std::string &channel_id,
                                                        const std::string &peer_cert_fingerprint) const {
  auto existing = channel_manager_->GetChannel(ChannelType::kServer, channel_id);
  if (existing == nullptr) {
    return SUCCESS;
  }
  const auto config = hixl::TlsManager::GetInstance().GetConfig();
  if (config.Enabled()) {
    // A reconnect may only replace the link when it comes from the same peer certificate; a different
    // certificate claiming this channel id must not tear down the existing link.
    ADXL_CHK_BOOL_RET_STATUS(
        PeerFingerprintMatches(existing->GetPeerCertFingerprint(), peer_cert_fingerprint), PARAM_INVALID,
        "Reject replacing channel:%s: peer certificate fingerprint mismatch, recorded:%s, provided:%s. Check: "
        "1) only one peer uses this engine name; 2) the peer certificate has not changed since the link was "
        "established.",
        channel_id.c_str(), existing->GetPeerCertFingerprint().c_str(), peer_cert_fingerprint.c_str());
    return SUCCESS;
  }
  // Without TLS, reject replacing a server channel whose control-plane TCP long connection is still alive;
  // allow replacement only after the previous peer has disconnected or timed out (e.g., crash-restart).
  ADXL_CHK_BOOL_RET_STATUS(!existing->IsConnectionAlive(), PARAM_INVALID,
                           "Reject replacing active server channel:%s while existing control connection is alive.",
                           channel_id.c_str());
  return SUCCESS;
}

Status ChannelMsgHandler::CreateChannel(const ChannelInfo &channel_info, bool is_client,
                                        const ChannelConnectInfo &peer_channel_info) {
  LLMLOGI("Start to create channel, channel_id:%s, local_rank:%u, peer_rank:%u, is_client:%d",
          channel_info.channel_id.c_str(), channel_info.local_rank_id, channel_info.peer_rank_id,
          static_cast<int32_t>(is_client));
  if (!is_client) {
    auto existing = channel_manager_->GetChannel(channel_info.channel_type, channel_info.channel_id);
    if (existing != nullptr) {
      ADXL_CHK_STATUS_RET(ValidateExistingServerChannel(channel_info.channel_id, channel_info.peer_cert_fingerprint),
                          "Existing server channel cannot be replaced, channel id:%s.",
                          channel_info.channel_id.c_str());
      LLMEVENT("channel:%s exist, begin to destroy, local_rank:%u, peer_rank:%u.", channel_info.channel_id.c_str(),
               channel_info.local_rank_id, channel_info.peer_rank_id);
      ADXL_CHK_STATUS_RET(channel_manager_->DestroyChannel(channel_info.channel_type, channel_info.channel_id),
                          "Failed to destroy previous channel, channel id:%s.", channel_info.channel_id.c_str());
    }
  }
  for (const auto &remote_addr : peer_channel_info.addrs) {
    ADXL_CHK_BOOL_RET_STATUS(remote_addr.start_addr <= remote_addr.end_addr, PARAM_INVALID,
                             "Invalid remote mem range, start:%lu > end:%lu.", remote_addr.start_addr,
                             remote_addr.end_addr);
  }
  ChannelPtr channel = nullptr;
  ADXL_CHK_STATUS_RET(channel_manager_->CreateChannel(channel_info, channel));
  // add remote addr to segment table
  for (const auto &remote_addr : peer_channel_info.addrs) {
    LLMLOGI("Add remote mem range start:%lu, end:%lu, type:%s.", remote_addr.start_addr, remote_addr.end_addr,
            hixl::MemTypeToString(static_cast<hixl::MemType>(remote_addr.mem_type)).c_str());
    ADXL_CHK_BOOL_RET_STATUS(segment_table_ != nullptr, FAILED, "Segment table is null.");
    segment_table_->AddRange(channel->GetChannelId(), remote_addr.start_addr, remote_addr.end_addr,
                             remote_addr.mem_type);
  }
  LLMLOGI("Success to create channel, channel_id:%s, local_rank:%u, peer_rank:%u, is_client:%d",
          channel_info.channel_id.c_str(), channel_info.local_rank_id, channel_info.peer_rank_id,
          static_cast<int32_t>(is_client));
  return SUCCESS;
}

Status ChannelMsgHandler::ParseRankTable(const ChannelConnectInfo &peer_channel_info, std::string &rank_table,
                                         int32_t &local_rank_id, int32_t &peer_rank_id) const {
  auto rank_table_generator = llm::RankTableGeneratorFactory::Create(local_comm_res_, peer_channel_info.comm_res);
  ADXL_CHK_BOOL_RET_STATUS(rank_table_generator != nullptr, PARAM_INVALID, "Failed to create rank table generator.");
  ADXL_CHK_STATUS_RET(rank_table_generator->Generate(device_id_, rank_table), "Failed to generate rank table");
  local_rank_id = rank_table_generator->GetLocalRankId();
  ADXL_CHK_BOOL_RET_STATUS(local_rank_id >= 0, PARAM_INVALID, "Failed to get local rank id, please check rank table.");
  peer_rank_id = rank_table_generator->GetPeerRankId();
  ADXL_CHK_BOOL_RET_STATUS(peer_rank_id >= 0, PARAM_INVALID,
                           "Failed to get peer rank id, please check rank table, "
                           "not support connect with self device.");
  return SUCCESS;
}

Status ChannelMsgHandler::ConnectInfoProcess(const ChannelConnectInfo &peer_channel_info, int32_t timeout,
                                             bool is_client, const std::string &peer_cert_fingerprint) {
  if (user_config_channel_pool_) {
    auto start_time = std::chrono::steady_clock::now();
    NotifyEviction();
    while (GetTotalChannelCount() >= max_channel_) {
      auto elapsed =
          std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_time).count();
      if (elapsed >= timeout) {
        LLMLOGE(RESOURCE_EXHAUSTED,
                "Failed to Connect %s after %d ms, channel resource exhausted, adjust channel pool config to avoid "
                "resource exhaustion",
                peer_channel_info.channel_id.c_str(), timeout);
        return RESOURCE_EXHAUSTED;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(kCheckDisconnetPeriod));
    }
  }
  std::string rank_table;
  int32_t local_rank_id = 0;
  int32_t peer_rank_id = 0;
  ADXL_CHK_STATUS_RET(ParseRankTable(peer_channel_info, rank_table, local_rank_id, peer_rank_id),
                      "Failed to parse rank table.");
  ChannelInfo channel_info{};
  channel_info.channel_type = is_client ? ChannelType::kClient : ChannelType::kServer;
  channel_info.channel_id = peer_channel_info.channel_id;
  channel_info.peer_cert_fingerprint = peer_cert_fingerprint;
  channel_info.peer_rank_id = peer_rank_id;
  channel_info.local_rank_id = local_rank_id;
  channel_info.comm_config = comm_config_;
  auto ret = strcpy_s(channel_info.comm_config.hcclCommName, COMM_NAME_MAX_LENGTH, peer_channel_info.comm_name.c_str());
  ADXL_CHK_BOOL_RET_STATUS(ret == EOK, FAILED, "Failed to copy comm name.");
  channel_info.rank_table = rank_table;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &addr_info : handle_to_addr_) {
      channel_info.registered_mems[addr_info.first] = reinterpret_cast<void *>(addr_info.second.start_addr);
    }
  }
  ADXL_CHK_BOOL_RET_STATUS(timeout >= 0, PARAM_INVALID, "Invalid connect timeout:%d ms, must be >= 0 ms.", timeout);
  constexpr int32_t kTimeInSec = 1000;
  const int32_t left_time = (timeout % kTimeInSec == 0) ? 0 : 1;
  channel_info.timeout_sec = timeout / kTimeInSec + left_time;
  ADXL_CHK_STATUS_RET(CreateChannel(channel_info, is_client, peer_channel_info), "Failed to create channel");
  return SUCCESS;
}

bool ChannelMsgHandler::TryBeginServerChannelConnect(const std::string &channel_id) {
  std::lock_guard<std::mutex> lock(connecting_channels_mutex_);
  return connecting_server_channels_.insert(channel_id).second;
}

void ChannelMsgHandler::EndServerChannelConnect(const std::string &channel_id) {
  std::lock_guard<std::mutex> lock(connecting_channels_mutex_);
  connecting_server_channels_.erase(channel_id);
}

Status ChannelMsgHandler::FillLocalConnectInfo(ChannelConnectInfo &channel_connect_info) const {
  channel_connect_info.channel_id = listen_info_;
  channel_connect_info.comm_res = local_comm_res_;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &addr_info : handle_to_addr_) {
      channel_connect_info.addrs.emplace_back(addr_info.second);
    }
  }
  return SUCCESS;
}

Status ChannelMsgHandler::StartChannelHeartbeat(const std::string &channel_id, ChannelType channel_type,
                                                const hixl::CtrlMsgPluginPtr &connection, bool &keep_connection) {
  auto channel = channel_manager_->GetChannel(channel_type, channel_id);
  ADXL_CHK_BOOL_RET_STATUS(channel != nullptr, FAILED, "Failed to get channel, local engine:%s, remote engine:%s.",
                           listen_info_.c_str(), channel_id.c_str());
  ADXL_CHK_STATUS_RET(channel->SetSocketNonBlocking(connection),
                      "Failed to start heartbeat, local engine:%s, remote engine:%s.", listen_info_.c_str(),
                      channel_id.c_str());
  ADXL_CHK_STATUS_RET(channel_manager_->AddSocketToEpoll(connection, channel),
                      "Failed to add fd to epoll, local engine:%s, remote engine:%s.", listen_info_.c_str(),
                      channel_id.c_str());
  keep_connection = true;
  return SUCCESS;
}

void ChannelMsgHandler::SendConnectRejectStatus(const hixl::CtrlMsgPluginPtr &connection, Status err_code,
                                                const char *err_msg) {
  ChannelStatus status{};
  status.error_code = static_cast<uint32_t>(err_code);
  status.error_message = err_msg;
  (void)ChannelMsgHandler::SendMsg(connection, ChannelMsgType::kStatus, status);
}

Status ChannelMsgHandler::ValidateConnectIdentityAndOwnership(const hixl::CtrlMsgPluginPtr &connection,
                                                              const ChannelConnectInfo &peer_connect_info,
                                                              std::string &peer_cert_fingerprint) const {
  // Capture the peer certificate identity and validate existing channel ownership/liveness before exchanging
  // local comm_res/addrs or touching any existing channel of the claimed engine.
  const Status identity_ret = GetPeerCertFingerprint(connection, peer_cert_fingerprint);
  if (identity_ret != SUCCESS) {
    ADXL_CHK_STATUS(identity_ret, "Failed to get peer certificate fingerprint, local engine:%s, claimed engine:%s.",
                    listen_info_.c_str(), peer_connect_info.channel_id.c_str());
    SendConnectRejectStatus(connection, identity_ret, "Peer identity validation failed");
    return identity_ret;
  }
  const Status existing_ret = ValidateExistingServerChannel(peer_connect_info.channel_id, peer_cert_fingerprint);
  if (existing_ret != SUCCESS) {
    SendConnectRejectStatus(connection, existing_ret, "Peer identity validation failed");
    return existing_ret;
  }
  return SUCCESS;
}

Status ChannelMsgHandler::FinishServerConnect(const hixl::CtrlMsgPluginPtr &connection,
                                              const ChannelConnectInfo &peer_connect_info,
                                              const std::chrono::steady_clock::time_point &start, Status connect_ret,
                                              bool &keep_connection) {
  if (connect_ret == SUCCESS) {
    LLMEVENT("Success to process connect info, local engine:%s, remote engine:%s, timeout:%d ms.", listen_info_.c_str(),
             peer_connect_info.channel_id.c_str(), peer_connect_info.timeout);
    ADXL_CHK_STATUS_RET(
        StartChannelHeartbeat(peer_connect_info.channel_id, ChannelType::kServer, connection, keep_connection),
        "Failed to start server channel heartbeat");
    const auto cost =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    StatisticManager::GetInstance().UpdateConnectTotalCost(
        StatisticManager::GetServerStatisticChannelId(peer_connect_info.channel_id), cost);
  } else {
    ADXL_CHK_STATUS(connect_ret, "Failed to process connect info, local engine:%s, remote engine:%s, timeout:%d ms.",
                    listen_info_.c_str(), peer_connect_info.channel_id.c_str(), peer_connect_info.timeout);
  }
  ChannelStatus status{};
  status.error_code = connect_ret;
  ChannelMsgHandler::SendMsg(connection, ChannelMsgType::kStatus, status);
  return connect_ret;
}

Status ChannelMsgHandler::ProcessConnectRequest(const hixl::CtrlMsgPluginPtr &connection, const char *msg,
                                                uint64_t msg_len, bool &keep_connection) {
  const auto start = std::chrono::steady_clock::now();
  ADXL_CHK_BOOL_RET_STATUS(msg != nullptr, PARAM_INVALID,
                           "Failed to check connect msg: msg buffer is nullptr, local engine:%s.",
                           listen_info_.c_str());
  ADXL_CHK_BOOL_RET_STATUS(msg_len > 0U, PARAM_INVALID,
                           "Invalid connect msg length:%lu B, must be > 0 B, local engine:%s.", msg_len,
                           listen_info_.c_str());
  ChannelConnectInfo peer_connect_info{};
  ADXL_CHK_STATUS_RET(ChannelMsgHandler::Deserialize(msg, msg_len, peer_connect_info),
                      "Failed to deserialize connect msg");
  if (peer_connect_info.timeout < 0) {
    LLMLOGW("Reject connect: invalid negative timeout:%d ms, must be >= 0 ms, local engine:%s, claimed engine:%s.",
            peer_connect_info.timeout, listen_info_.c_str(), peer_connect_info.channel_id.c_str());
    SendConnectRejectStatus(connection, PARAM_INVALID, "Invalid connect timeout");
    return PARAM_INVALID;
  }
  if (!TryBeginServerChannelConnect(peer_connect_info.channel_id)) {
    LLMLOGW("Reject connect: channel connect already in progress, local engine:%s, claimed engine:%s.",
            listen_info_.c_str(), peer_connect_info.channel_id.c_str());
    SendConnectRejectStatus(connection, PARAM_INVALID, "Channel connect already in progress");
    return PARAM_INVALID;
  }
  const std::string connecting_channel_id = peer_connect_info.channel_id;
  LLM_MAKE_GUARD(end_connect, ([this, connecting_channel_id]() { EndServerChannelConnect(connecting_channel_id); }));
  std::string peer_cert_fingerprint;
  const Status check_ret = ValidateConnectIdentityAndOwnership(connection, peer_connect_info, peer_cert_fingerprint);
  if (check_ret != SUCCESS) {
    return check_ret;
  }
  ChannelConnectInfo channel_connect_info = {};
  ADXL_CHK_STATUS_RET(FillLocalConnectInfo(channel_connect_info), "Failed to fill local connect info");
  ADXL_CHK_STATUS_RET(SendMsg(connection, ChannelMsgType::kConnect, channel_connect_info),
                      "Failed to send connect msg");
  LLMLOGI("Start to process connect info, local engine:%s, remote engine:%s, timeout:%d ms.", listen_info_.c_str(),
          peer_connect_info.channel_id.c_str(), peer_connect_info.timeout);
  peer_connect_info.comm_name = "hixl_" + peer_connect_info.channel_id + "_" + listen_info_;
  const auto ret = ConnectInfoProcess(peer_connect_info, peer_connect_info.timeout, false, peer_cert_fingerprint);
  return FinishServerConnect(connection, peer_connect_info, start, ret, keep_connection);
}

Status ChannelMsgHandler::DisconnectInfoProcess(ChannelType channel_type,
                                                const ChannelDisconnectInfo &peer_disconnect_info) {
  LLMLOGI("Destroy channel in disconnect process.");
  return channel_manager_->DestroyChannel(channel_type, peer_disconnect_info.channel_id);
}

Status ChannelMsgHandler::ProcessDisconnectRequest(const hixl::CtrlMsgPluginPtr &connection, const char *msg,
                                                   uint64_t msg_len, bool &keep_connection) {
  keep_connection = false;
  (void)msg;
  LLMLOGE(PARAM_INVALID,
          "Reject short-connection disconnect: channels must disconnect over the established control connection, "
          "local engine:%s, msg_len:%lu.",
          listen_info_.c_str(), msg_len);
  ChannelStatus status{};
  status.error_code = static_cast<uint32_t>(PARAM_INVALID);
  status.error_message = "Short-connection disconnect is not supported";
  (void)ChannelMsgHandler::SendMsg(connection, ChannelMsgType::kStatus, status);
  return PARAM_INVALID;
}

Status ChannelMsgHandler::ConnectedProcess(const hixl::CtrlMsgPluginPtr &connection, bool &keep_connection) {
  keep_connection = false;
  int32_t msg_type = 0;
  std::vector<char> msg;
  ADXL_CHK_LLM_RET(llm::MsgHandlerPlugin::RecvMsg(connection, msg_type, msg, llm::kServerReadTimeoutMs),
                   "Failed to recv msg");
  CallbackProcessor processor;
  {
    std::lock_guard<std::mutex> lock(callback_mutex_);
    auto iter = callbacks_.find(msg_type);
    ADXL_CHK_BOOL_RET_STATUS(iter != callbacks_.cend(), PARAM_INVALID, "Failed to check msg type:%d", msg_type);
    processor = iter->second;
  }
  ADXL_CHK_STATUS_RET(processor(connection, &msg[0], msg.size(), keep_connection), "Failed to process msg, type:%d",
                      msg_type);
  return SUCCESS;
}

Status ChannelMsgHandler::Connect(const std::string &remote_engine, int32_t timeout_in_millis) {
  auto channel = channel_manager_->GetChannel(ChannelType::kClient, remote_engine);
  ADXL_CHK_BOOL_RET_STATUS(channel == nullptr, ALREADY_CONNECTED, "remote_engine:%s is already connected.",
                           remote_engine.c_str());
  const auto start = std::chrono::steady_clock::now();
  ADXL_CHK_STATUS_RET(DoConnect(remote_engine, timeout_in_millis),
                      "Failed to connect, local engine:%s, remote engine:%s, timeout:%d ms.", listen_info_.c_str(),
                      remote_engine.c_str(), timeout_in_millis);
  const auto end = std::chrono::steady_clock::now();
  const auto cost = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
  StatisticManager::GetInstance().UpdateConnectTotalCost(StatisticManager::GetClientStatisticChannelId(remote_engine),
                                                         cost);
  LLMEVENT("Connect success, local engine:%s, remote engine:%s, time cost:%lu us.", listen_info_.c_str(),
           remote_engine.c_str(), cost);
  return SUCCESS;
}

Status ChannelMsgHandler::ConnectToPeer(const std::string &remote_engine, int32_t timeout_in_millis,
                                        hixl::CtrlMsgPluginPtr &connection) const {
  std::string remote_ip;
  int32_t remote_port = -1;
  HIXL_CHK_STATUS_RET(hixl::ParseListenInfo(remote_engine, remote_ip, remote_port), "Failed to parse listen info");
  const auto tcp_start = std::chrono::steady_clock::now();
  connection.reset();
  auto new_connection = llm::MakeShared<hixl::CtrlMsgPlugin>();
  ADXL_CHECK_NOTNULL(new_connection);
  const auto init_ret = new_connection->Initialize();
  ADXL_CHK_BOOL_RET_STATUS(init_ret == hixl::SUCCESS, FAILED,
                           "Call api:CtrlMsgPlugin::Initialize failed, local engine:%s, remote engine:%s, ret:%u",
                           listen_info_.c_str(), remote_engine.c_str(), init_ret);
  const auto connect_ret = new_connection->Connect(remote_ip, static_cast<uint32_t>(remote_port), timeout_in_millis);
  ADXL_CHK_BOOL_RET_STATUS(connect_ret == hixl::SUCCESS,
                           (connect_ret == hixl::PARAM_INVALID || connect_ret == hixl::TIMEOUT) ? connect_ret : FAILED,
                           "Call api:CtrlMsgPlugin::Connect failed, local engine:%s, remote engine:%s, "
                           "timeout:%d ms, hixl_status:%u",
                           listen_info_.c_str(), remote_engine.c_str(), timeout_in_millis, connect_ret);
  connection = std::move(new_connection);
  const auto tcp_end = std::chrono::steady_clock::now();
  const auto tcp_cost = std::chrono::duration_cast<std::chrono::microseconds>(tcp_end - tcp_start).count();
  StatisticManager::GetInstance().UpdateTcpConnectCost(StatisticManager::GetClientStatisticChannelId(remote_engine),
                                                       tcp_cost);
  return SUCCESS;
}

Status ChannelMsgHandler::ExchangeConnectInfo(const hixl::CtrlMsgPluginPtr &connection, int32_t timeout_in_millis,
                                              ChannelConnectInfo &peer_connect_info) const {
  ChannelConnectInfo connect_info = {};
  connect_info.channel_id = listen_info_;
  connect_info.comm_res = local_comm_res_;
  connect_info.timeout = timeout_in_millis;
  ADXL_CHK_STATUS_RET(SendMsg(connection, ChannelMsgType::kConnect, connect_info), "Failed to send connect msg");
  ADXL_CHK_STATUS_RET(RecvMsg(connection, ChannelMsgType::kConnect, peer_connect_info, timeout_in_millis),
                      "Failed to recv connect msg");
  peer_connect_info.comm_name = "hixl_" + listen_info_ + "_" + peer_connect_info.channel_id;
  return SUCCESS;
}

Status ChannelMsgHandler::DoConnect(const std::string &remote_engine, int32_t timeout_in_millis) {
  hixl::CtrlMsgPluginPtr connection;
  ADXL_CHK_STATUS_RET(ConnectToPeer(remote_engine, timeout_in_millis, connection), "Failed to connect peer");
  LLM_DISMISSABLE_GUARD(close_connection, ([connection, this, &remote_engine]() {
                          (void)connection->Close();
                          if (channel_manager_->GetChannel(ChannelType::kClient, remote_engine) != nullptr) {
                            (void)channel_manager_->DestroyChannel(ChannelType::kClient, remote_engine);
                          }
                        }));
  ChannelConnectInfo peer_connect_info = {};
  ADXL_CHK_STATUS_RET(ExchangeConnectInfo(connection, timeout_in_millis, peer_connect_info),
                      "Failed to exchange connect info");
  ADXL_CHK_BOOL_RET_STATUS(peer_connect_info.channel_id == remote_engine, PARAM_INVALID,
                           "Peer reported channel_id:%s mismatches expected remote_engine:%s, local engine:%s.",
                           peer_connect_info.channel_id.c_str(), remote_engine.c_str(), listen_info_.c_str());
  auto ret = ConnectInfoProcess(peer_connect_info, timeout_in_millis, true);
  ChannelStatus status{};
  ADXL_CHK_STATUS_RET(RecvMsg(connection, ChannelMsgType::kStatus, status, timeout_in_millis),
                      "Failed to recv status msg, local engine:%s, remote engine:%s, timeout:%d ms.",
                      listen_info_.c_str(), remote_engine.c_str(), timeout_in_millis);
  ADXL_CHK_STATUS_RET(status.error_code,
                      "Failed to check peer process ret status, error code[%u], err msg[%s], "
                      "local engine:%s, remote engine:%s, timeout:%d ms. Check: 1) peer log for the first error, "
                      "such as out of memory or RDMA resource errors.",
                      status.error_code, status.error_message.c_str(), listen_info_.c_str(), remote_engine.c_str(),
                      timeout_in_millis);
  ADXL_CHK_STATUS_RET(ret, "Failed to process connect info, timeout:%d", timeout_in_millis);
  auto channel = channel_manager_->GetChannel(ChannelType::kClient, remote_engine);
  ADXL_CHK_BOOL_RET_STATUS(channel != nullptr, FAILED,
                           "Failed to get channel, local engine:%s, remote engine:%s, timeout:%d ms.",
                           listen_info_.c_str(), remote_engine.c_str(), timeout_in_millis);
  ADXL_CHK_STATUS_RET(channel->SetSocketNonBlocking(connection), "Failed to start heartbeat, remote_engine:%s.",
                      remote_engine.c_str());
  ADXL_CHK_STATUS_RET(channel_manager_->AddSocketToEpoll(connection, channel),
                      "Failed to add fd to epoll, local engine:%s, remote engine:%s.", listen_info_.c_str(),
                      peer_connect_info.channel_id.c_str());
  LLM_DISMISS_GUARD(close_connection);
  return SUCCESS;
}

Status ChannelMsgHandler::CleanupDisconnectResources(const std::string &remote_engine) const {
  // Note: only remove remote channel here, local is clear when Finalize.
  if (segment_table_ != nullptr) {
    segment_table_->RemoveChannel(remote_engine);
  }
  return SUCCESS;
}

Status ChannelMsgHandler::WaitLongConnectionDisconnect(const ChannelPtr &channel, const std::string &remote_engine,
                                                       int32_t timeout_in_millis, Status &send_status, bool &received,
                                                       bool &conn_closed, ChannelDisconnectResp &resp) {
  const uint64_t req_id = next_req_id_.fetch_add(1ULL, std::memory_order_acq_rel);
  auto pending = std::make_shared<PendingChannelDisconnectRequest>();
  pending->expected_channel_id = remote_engine;
  {
    std::lock_guard<std::mutex> lock(pending_req_mutex_);
    pending_channel_disconnects_[req_id] = pending;
  }
  LLM_MAKE_GUARD(erase_pending, ([this, req_id]() {
                   std::lock_guard<std::mutex> lock(pending_req_mutex_);
                   pending_channel_disconnects_.erase(req_id);
                 }));
  ChannelDisconnectMsg req_msg{listen_info_, req_id};
  const uint64_t send_timeout_us = static_cast<uint64_t>(std::max(timeout_in_millis, 1)) * kMillisToMicros;
  send_status = channel->SendControlMsg([&req_msg, send_timeout_us](const hixl::CtrlMsgPluginPtr &conn) {
    return ControlMsgHandler::SendMsg(conn, ControlMsgType::kDisconnect, req_msg, send_timeout_us);
  });
  if (send_status != SUCCESS) {
    LLMLOGW("Long-connection disconnect send failed, peer may be down, continue local cleanup, local:%s, remote:%s.",
            listen_info_.c_str(), remote_engine.c_str());
    return SUCCESS;
  }
  std::unique_lock<std::mutex> lock(pending_req_mutex_);
  // Peer EOF can land after the caller checked IsPeerDisconnected and before this wait starts.
  (void)pending->cv.wait_for(lock, std::chrono::milliseconds(std::max(timeout_in_millis, 0)), [&pending, &channel]() {
    return pending->received || pending->connection_closed || channel->IsPeerDisconnected();
  });
  received = pending->received;
  conn_closed = pending->connection_closed || channel->IsPeerDisconnected();
  if (received) {
    resp = pending->resp;
  }
  return SUCCESS;
}

Status ChannelMsgHandler::DisconnectOverLongConnection(const ChannelPtr &channel, const std::string &remote_engine,
                                                       int32_t timeout_in_millis) {
  channel->StopHeartbeat();
  Status send_status = FAILED;
  bool received = false;
  bool conn_closed = false;
  ChannelDisconnectResp resp{};
  const auto long_conn = channel->Connection();
  if (!channel->IsPeerDisconnected() && long_conn != nullptr && long_conn->IsUsable()) {
    (void)WaitLongConnectionDisconnect(channel, remote_engine, timeout_in_millis, send_status, received, conn_closed,
                                       resp);
  }
  ADXL_CHK_STATUS_RET(CleanupDisconnectResources(remote_engine),
                      "Disconnect failed at cleanup_resources, local:%s, remote:%s.", listen_info_.c_str(),
                      remote_engine.c_str());
  ChannelDisconnectInfo local_info{};
  local_info.channel_id = remote_engine;
  ADXL_CHK_STATUS_RET(DisconnectInfoProcess(ChannelType::kClient, local_info),
                      "Disconnect failed at destroy_channel, local:%s, remote:%s.", listen_info_.c_str(),
                      remote_engine.c_str());
  if (!received) {
    if (send_status == SUCCESS && !conn_closed) {
      LLMLOGW(
          "Long-connection disconnect did not receive response, local channel closed; peer cleans up on EOF, "
          "local:%s, remote:%s.",
          listen_info_.c_str(), remote_engine.c_str());
    }
    return SUCCESS;
  }
  if (resp.error_code != SUCCESS) {
    LLMLOGE(resp.error_code, "Disconnect rejected by peer, local:%s, remote:%s, peer_error_code:%u, peer_msg:%s.",
            listen_info_.c_str(), remote_engine.c_str(), resp.error_code, resp.error_message.c_str());
    return static_cast<Status>(resp.error_code);
  }
  return SUCCESS;
}

Status ChannelMsgHandler::Disconnect(const std::string &remote_engine, int32_t timeout_in_millis) {
  LLMEVENT("Start to disconnect, local engine:%s, remote engine:%s, timeout:%d ms.", listen_info_.c_str(),
           remote_engine.c_str(), timeout_in_millis);
  std::string remote_ip;
  int32_t remote_port = -1;
  HIXL_CHK_STATUS_RET(hixl::ParseListenInfo(remote_engine, remote_ip, remote_port),
                      "Disconnect failed to parse listen info, remote:%s.", remote_engine.c_str());
  auto channel = channel_manager_->GetChannel(ChannelType::kClient, remote_engine);
  if (channel == nullptr) {
    (void)CleanupDisconnectResources(remote_engine);
    LLMLOGE(NOT_CONNECTED, "Disconnect failed, client channel not found, local:%s, remote:%s", listen_info_.c_str(),
            remote_engine.c_str());
    return NOT_CONNECTED;
  }
  ADXL_CHK_STATUS_RET(DisconnectOverLongConnection(channel, remote_engine, timeout_in_millis),
                      "Disconnect failed over control connection, local:%s, remote:%s.", listen_info_.c_str(),
                      remote_engine.c_str());
  LLMEVENT("Success to disconnect, local engine:%s, remote engine:%s, timeout:%d ms.", listen_info_.c_str(),
           remote_engine.c_str(), timeout_in_millis);
  return SUCCESS;
}

Status ChannelMsgHandler::InitChannelPool() {
  LLMLOGI("Waterline config: max_channel=%d, high_mark=%d, low_mark=%d", max_channel_, high_waterline_, low_waterline_);
  ADXL_CHK_STATUS_RET(StartEvictionThread(), "Failed to start eviction thread");
  ADXL_CHK_STATUS_RET(SetupChannelManagerCallbacks(), "Failed to setup channel manager callbacks");
  return SUCCESS;
}

Status ChannelMsgHandler::StartEvictionThread() {
  if (high_waterline_ > 0 && low_waterline_ > 0) {
    stop_eviction_ = false;
    eviction_thread_ = std::thread([this]() { EvictionLoop(); });
    LLMLOGI("Eviction thread started with: max=%d, high_mark=%d, low_mark=%d", max_channel_, high_waterline_,
            low_waterline_);
  }
  return SUCCESS;
}

Status ChannelMsgHandler::SetupChannelManagerCallbacks() {
  channel_manager_->SetDisconnectCallback([this](const ChannelPtr &client_channel, int32_t timeout_ms) {
    ADXL_CHK_BOOL_RET_STATUS(client_channel->GetChannelType() == ChannelType::kClient, NOT_CONNECTED,
                             "Channel %s is not a client channel", client_channel->GetChannelId().c_str());
    EvictItem item;
    item.channel_id = client_channel->GetChannelId();
    item.channel_type = ChannelType::kClient;
    client_channel->SetDisconnecting(true);
    item.timeout_ms = timeout_ms;
    {
      std::lock_guard<std::mutex> lock(evict_mutex_);
      evict_queue_.push(item);
    }
    evict_cv_.notify_one();
    return SUCCESS;
  });

  channel_manager_->SetDisconnectResponseCallback(
      [this](const std::string &channel_id, const RequestDisconnectResp &resp) {
        std::lock_guard<std::mutex> lock(pending_req_mutex_);
        auto it = pending_disconnect_requests_.find(resp.req_id);
        if (it == pending_disconnect_requests_.end() || it->second->expected_channel_id != channel_id) {
          LLMLOGW("Ignore request disconnect resp with mismatched or unknown channel:%s, req_id:%lu.",
                  channel_id.c_str(), resp.req_id);
          return;
        }
        it->second->resp = resp;
        it->second->received = true;
        it->second->cv.notify_one();
      });
  return SUCCESS;
}

int32_t ChannelMsgHandler::GetTotalChannelCount() const {
  auto client_channels = channel_manager_->GetAllClientChannel();
  auto server_channels = channel_manager_->GetAllServerChannel();
  return static_cast<int32_t>(client_channels.size() + server_channels.size());
}

bool ChannelMsgHandler::ShouldTriggerEviction() const {
  bool should_evict = GetTotalChannelCount() >= high_waterline_;
  if (should_evict) {
    LLMLOGI("Eviction triggered: current_channel_count(%d) >= high_mark(%d)", GetTotalChannelCount(), high_waterline_);
  }
  return should_evict;
}

Status ChannelMsgHandler::NotifyEviction() {
  if (!ShouldTriggerEviction()) {
    return SUCCESS;
  }

  int32_t current_count = GetTotalChannelCount();
  int32_t need_expire = current_count - low_waterline_;
  if (need_expire <= 0) {
    LLMLOGI("No need to evict channels: current_channel_count(%d) <= low_mark(%d)", current_count, low_waterline_);
    return SUCCESS;
  }

  std::vector<EvictItem> candidates = SelectEvictionCandidates(need_expire);
  LLMLOGI("Select %zu eviction candidates from %d total channels", candidates.size(), current_count);
  std::lock_guard<std::mutex> lock(evict_mutex_);
  for (const auto &item : candidates) {
    evict_queue_.push(item);
  }
  evict_cv_.notify_one();
  return SUCCESS;
}

std::vector<EvictItem> ChannelMsgHandler::SelectEvictionCandidates(int32_t need_expire) const {
  auto client_channels = channel_manager_->GetAllClientChannel();
  auto server_channels = channel_manager_->GetAllServerChannel();

  LLMLOGI("SelectEvictionCandidates: need_expire=%d, client_channels=%zu, server_channels=%zu", need_expire,
          client_channels.size(), server_channels.size());

  std::sort(client_channels.begin(), client_channels.end(), [](const ChannelPtr &a, const ChannelPtr &b) {
    if (a->GetHasTransferred() != b->GetHasTransferred()) {
      return !a->GetHasTransferred();
    }
    return false;
  });
  std::vector<EvictItem> target_items;
  target_items.reserve(need_expire);
  auto client_it = client_channels.begin();
  auto server_it = server_channels.begin();
  auto client_end = client_channels.end();
  auto server_end = server_channels.end();
  int32_t diff = std::abs(static_cast<int32_t>(client_channels.size() - server_channels.size()));
  int32_t pick_extra = std::min(diff, need_expire);
  bool pick_client_first = (client_channels.size() > server_channels.size());

  for (int32_t i = 0; i < pick_extra && need_expire > 0; i++) {
    if (pick_client_first && client_it != client_end) {
      target_items.push_back(EvictItem{(*client_it)->GetChannelId(), ChannelType::kClient});
      (*client_it)->SetDisconnecting(true);
      ++client_it;
    } else if (server_it != server_end) {
      target_items.push_back(EvictItem{(*server_it)->GetChannelId(), ChannelType::kServer});
      (*server_it)->SetDisconnecting(true);
      ++server_it;
    }
    need_expire--;
  }
  bool pick_client = true;
  while (need_expire > 0 && (client_it != client_end || server_it != server_end)) {
    if (pick_client && client_it != client_end) {
      target_items.push_back(EvictItem{(*client_it)->GetChannelId(), ChannelType::kClient});
      (*client_it)->SetDisconnecting(true);
      ++client_it;
    } else if (!pick_client && server_it != server_end) {
      target_items.push_back(EvictItem{(*server_it)->GetChannelId(), ChannelType::kServer});
      (*server_it)->SetDisconnecting(true);
      ++server_it;
    }
    need_expire--;
    pick_client = !pick_client;
  }

  return target_items;
}

void ChannelMsgHandler::EvictionLoop() {
  aclrtSetCurrentContext(aclrt_context_);
  while (true) {
    std::queue<EvictItem> pending_items;
    {
      std::unique_lock<std::mutex> lock(evict_mutex_);
      evict_cv_.wait(lock, [this] { return stop_eviction_ || !evict_queue_.empty(); });
      if (stop_eviction_) {
        break;
      }
      pending_items.swap(evict_queue_);
    }

    while (!pending_items.empty()) {
      EvictItem item = std::move(pending_items.front());
      pending_items.pop();
      ProcessEviction(item);
    }
    ResetAllTransferFlags();
  }
}

Status ChannelMsgHandler::ProcessEviction(const EvictItem &item) {
  auto channel = channel_manager_->GetChannel(item.channel_type, item.channel_id);
  if (channel == nullptr) {
    LLMLOGI("Skip eviction: channel %s (type:%d) not found", item.channel_id.c_str(),
            static_cast<int>(item.channel_type));
    return SUCCESS;
  }

  if (channel->GetTransferCount() > 0 || !channel->IsDisconnecting()) {
    LLMLOGI("Skip eviction: channel %s has unfinished transfers", item.channel_id.c_str());
    channel->SetDisconnecting(false);
    return SUCCESS;
  }
  if (item.channel_type == ChannelType::kServer) {
    return ProcessServerEviction(item.channel_id, channel);
  } else {
    return ProcessClientEviction(item.channel_id, item.timeout_ms);
  }
}

Status ChannelMsgHandler::ProcessServerEviction(const std::string &channel_id, ChannelPtr channel) {
  const auto connection = channel->Connection();
  if (connection == nullptr || connection->Fd() < 0) {
    LLMLOGW("Channel %s has invalid fd, cannot send request disconnect", channel_id.c_str());
    channel->SetDisconnecting(false);
    return SUCCESS;
  }
  uint64_t req_id = next_req_id_.fetch_add(1ULL, std::memory_order_acq_rel);
  auto pending_req = std::make_shared<PendingDisconnectRequest>();
  pending_req->expected_channel_id = channel_id;
  {
    std::lock_guard<std::mutex> lock(pending_req_mutex_);
    pending_disconnect_requests_[req_id] = pending_req;
  }
  RequestDisconnectMsg req_msg;
  req_msg.channel_id = listen_info_;
  req_msg.req_id = req_id;
  Status ret = SendRequestDisconnectMsg(channel, req_msg);
  if (ret != SUCCESS) {
    LLMLOGW("Failed to send request disconnect for channel: %s, ret=%d", channel_id.c_str(), ret);
    std::lock_guard<std::mutex> lock(pending_req_mutex_);
    pending_disconnect_requests_.erase(req_id);
    channel->SetDisconnecting(false);
    return ret;
  }
  LLMLOGI("Sent request disconnect to client for channel: %s, req_id=%lu", channel_id.c_str(), req_id);
  {
    std::unique_lock<std::mutex> lock(pending_req_mutex_);
    bool received = pending_req->cv.wait_for(lock, std::chrono::milliseconds(kWaitRespTime),
                                             [&pending_req] { return pending_req->received; });
    if (!received) {
      pending_disconnect_requests_.erase(req_id);
      channel->SetDisconnecting(false);
      LLMLOGW("No disconnect response from client for channel %s, req_id=%lu within %d ms", channel_id.c_str(), req_id,
              kWaitRespTime);
      return SUCCESS;
    }
    RequestDisconnectResp resp = pending_req->resp;
    pending_disconnect_requests_.erase(req_id);
    if (resp.error_code == 0U) {
      // The client only enqueues the eviction and disconnects asynchronously, this ack means "accepted", not
      // "already disconnected".
      LLMLOGI("Client accepted disconnect request for channel %s, req_id=%lu, evicting asynchronously",
              channel_id.c_str(), req_id);
    } else {
      LLMLOGW("Client refused or failed to disconnect channel %s, req_id=%lu, error_code=%u, error_message=%s",
              channel_id.c_str(), req_id, resp.error_code, resp.error_message.c_str());
    }
    channel->SetDisconnecting(false);
    return SUCCESS;
  }
}

Status ChannelMsgHandler::ProcessClientEviction(const std::string &channel_id, int32_t timeout_ms) {
  Status ret = Disconnect(channel_id, timeout_ms);
  if (ret == SUCCESS) {
    LLMLOGI("Evicted client channel: %s", channel_id.c_str());
  } else {
    LLMLOGE(ret, "Failed to evict client channel: %s, ret=%d", channel_id.c_str(), ret);
  }
  return ret;
}

Status ChannelMsgHandler::ResetAllTransferFlags() const {
  auto client_channels = channel_manager_->GetAllClientChannel();
  auto server_channels = channel_manager_->GetAllServerChannel();
  for (auto &channel : client_channels) {
    if (channel->GetTransferCount() == 0) {
      channel->SetHasTransferred(false);
    }
  }
  for (auto &channel : server_channels) {
    if (channel->GetTransferCount() == 0) {
      channel->SetHasTransferred(false);
    }
  }
  LLMLOGI("Reset transfer flags, client=%zu, server=%zu", client_channels.size(), server_channels.size());
  return SUCCESS;
}
}  // namespace adxl
