/**
 * Copyright (c) 2025-2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "link_msg_handler.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include "nlohmann/json.hpp"
#include "llm_datadist/llm_datadist.h"
#include "common/def_types.h"
#include "common/rank_table_generator.h"
#include "common/hixl_utils.h"
#include "common/tls/tls_manager.h"
#include "common/llm_utils.h"
#include "common/llm_checker.h"
#include "common/llm_scope_guard.h"
#include "cache_mgr/comm_mem_manager.h"

namespace llm {
namespace {
constexpr uint32_t kMaxLinkNum = 512;
constexpr const char kOptionRdmaTrafficClass[] = "llm.RdmaTrafficClass";
constexpr const char kOptionRdmaServiceLevel[] = "llm.RdmaServiceLevel";
constexpr uint64_t kDefaultReqBufferSize = 112U * 1024U;
constexpr uint64_t kDefaultRespBufferSize = 16U * 1024U;
constexpr int32_t kMaxControlEpollEvents = 32;
constexpr size_t kMaxControlRxBytes = sizeof(uint32_t) + sizeof(uint64_t) + (1ULL << 20);
constexpr size_t kMaxControlJsonDepth = 16U;

bool ValidateJsonNestingDepth(const char *data, size_t len, size_t max_depth, size_t &actual_depth) {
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

enum class ControlReadResult { kOpen, kPeerClosed, kIoError };

bool SetControlSocketNonBlocking(int32_t fd) {
  const int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  return fcntl(fd, F_SETFL, static_cast<uint32_t>(flags) | static_cast<uint32_t>(O_NONBLOCK)) == 0;
}

ControlReadResult DrainAvailable(const hixl::CtrlMsgPluginPtr &connection, std::vector<uint8_t> &rx_buf) {
  constexpr size_t kChunkBytes = 4096U;
  uint8_t chunk[kChunkBytes];
  bool retried_pending = false;
  while (true) {
    ssize_t nread = -1;
    const auto ret = connection->Recv(chunk, sizeof(chunk), nread);
    if (ret != hixl::SUCCESS) {
      return ControlReadResult::kIoError;
    }
    if (nread > 0) {
      retried_pending = false;
      if (rx_buf.size() + static_cast<size_t>(nread) > kMaxControlRxBytes) {
        return ControlReadResult::kIoError;
      }
      rx_buf.insert(rx_buf.end(), chunk, chunk + nread);
      continue;
    }
    if (nread == 0) {
      return ControlReadResult::kPeerClosed;
    }
    if (errno == EINTR) {
      continue;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      if (connection->HasPending() && !retried_pending) {
        retried_pending = true;
        continue;
      }
      return ControlReadResult::kOpen;
    }
    return ControlReadResult::kIoError;
  }
}

ge::Status ParseControlTlsConfig(const std::string &text, hixl::TlsConfig &config) {
  try {
    const auto status = hixl::ParseTlsConfig(nlohmann::json::parse(text), config);
    LLM_CHK_BOOL_RET_STATUS(status == hixl::SUCCESS, ge::LLM_PARAM_INVALID,
                            "Failed to parse TLS configuration, hixl_status:%u", status);
  } catch (const nlohmann::json::parse_error &error) {
    LLM_CHK_BOOL_RET_STATUS(false, ge::LLM_PARAM_INVALID,
                            "Failed to parse global resource configuration, parse_error_id:%d, byte:%zu", error.id,
                            error.byte);
  } catch (const nlohmann::json::exception &error) {
    LLM_CHK_BOOL_RET_STATUS(false, ge::LLM_PARAM_INVALID, "Failed to parse global resource configuration, error_id:%d",
                            error.id);
  }
  return ge::SUCCESS;
}

bool IsVersionOnlyCommRes(const std::string &comm_res) {
  if (comm_res.empty()) {
    return false;
  }
  try {
    auto json = nlohmann::json::parse(comm_res);
    if (!json.contains("version") || json.size() != 1) {
      return false;
    }
    const auto &ver = json["version"];
    return ver == "1.0" || ver == "1.2";
  } catch (const nlohmann::json::exception &e) {
    LLMLOGW("Failed to parse LocalCommRes as json: %s", e.what());
    return false;
  }
}

// A destroy request (force_link reconnect or kDisconnect) may only remove the entity of the cluster id it
// declares when the requester presents the same TLS peer certificate that created that entity, so a foreign
// peer cannot tear down someone else's link by claiming its cluster id. Entities created without peer TLS
// keep an empty fingerprint and are rejected under TLS peer verification instead of being destroyed blindly.
ge::Status ValidateEntityOwnerByCert(CommEntityManager *mgr, uint64_t claimed_cluster_id,
                                     const std::string &requester_fingerprint) {
  auto entity = mgr->FindActiveEntityByRemoteClusterId(claimed_cluster_id);
  if (entity == nullptr) {
    return ge::SUCCESS;
  }
  const std::string &recorded_fingerprint = entity->GetPeerCertFingerprint();
  if (recorded_fingerprint.empty()) {
    LLMLOGW("Reject entity destroy: claimed cluster id:%lu was not created with a peer certificate.",
            claimed_cluster_id);
    return ge::LLM_PARAM_INVALID;
  }
  if (recorded_fingerprint != requester_fingerprint) {
    LLMLOGW(
        "Reject entity destroy: claimed cluster id:%lu certificate fingerprint mismatch, recorded:%s, "
        "requester:%s.",
        claimed_cluster_id, recorded_fingerprint.c_str(), requester_fingerprint.c_str());
    return ge::LLM_PARAM_INVALID;
  }
  return ge::SUCCESS;
}
}  // namespace

static void from_json(const nlohmann::json &j, LLMExchangeInfo &l) {
  j.at("cache_table_addr").get_to(l.cache_table_addr);
  j.at("cache_table_size").get_to(l.cache_table_size);
  j.at("req_addr").get_to(l.req_addr);
  j.at("req_size").get_to(l.req_size);
  j.at("resp_addr").get_to(l.resp_addr);
  j.at("resp_size").get_to(l.resp_size);
  j.at("cluster_id").get_to(l.cluster_id);
  j.at("comm_res").get_to(l.comm_res);
  j.at("timeout").get_to(l.timeout);
  j.at("force_link").get_to(l.force_link);
}

static void to_json(nlohmann::json &j, const LLMExchangeInfo &l) {
  j = nlohmann::json{};
  j["cache_table_addr"] = l.cache_table_addr;
  j["cache_table_size"] = l.cache_table_size;
  j["req_addr"] = l.req_addr;
  j["req_size"] = l.req_size;
  j["resp_addr"] = l.resp_addr;
  j["resp_size"] = l.resp_size;
  j["cluster_id"] = l.cluster_id;
  j["comm_res"] = l.comm_res;
  j["timeout"] = l.timeout;
  j["force_link"] = l.force_link;
}

static void from_json(const nlohmann::json &j, LLMLinkStatus &l) {
  j.at("error_code").get_to(l.error_code);
  j.at("error_message").get_to(l.error_message);
}

static void to_json(nlohmann::json &j, const LLMLinkStatus &l) {
  j = nlohmann::json{};
  j["error_code"] = l.error_code;
  j["error_message"] = l.error_message;
}

static void from_json(const nlohmann::json &j, LLMDisconnectInfo &l) {
  j.at("cluster_id").get_to(l.cluster_id);
  j.at("timeout").get_to(l.timeout);
}

static void to_json(nlohmann::json &j, const LLMDisconnectInfo &l) {
  j = nlohmann::json{};
  j["cluster_id"] = l.cluster_id;
  j["timeout"] = l.timeout;
}

template <typename T>
ge::Status LinkMsgHandler::Serialize(const T &msg, std::string &msg_str) {
  try {
    nlohmann::json j = msg;
    msg_str = j.dump();
  } catch (const nlohmann::json::exception &e) {
    LLMLOGE(ge::LLM_PARAM_INVALID, "Failed to dump msg to str, exception:%s", e.what());
    return ge::LLM_PARAM_INVALID;
  }
  return ge::SUCCESS;
}

template <typename T>
ge::Status LinkMsgHandler::Deserialize(const std::vector<char> &msg_str, T &msg) {
  size_t len = msg_str.size();
  while (len > 0U && msg_str[len - 1U] == '\0') {
    --len;
  }
  size_t actual_depth = 0U;
  LLM_CHK_BOOL_RET_STATUS(ValidateJsonNestingDepth(msg_str.data(), len, kMaxControlJsonDepth, actual_depth),
                          ge::LLM_PARAM_INVALID, "Failed to load msg, json nesting depth:%zu exceeds max:%zu",
                          actual_depth, kMaxControlJsonDepth);
  try {
    auto j = nlohmann::json::parse(msg_str.data(), msg_str.data() + len);
    msg = j.get<T>();
  } catch (const nlohmann::json::exception &e) {
    LLMLOGE(ge::LLM_PARAM_INVALID, "Failed to load msg, exception:%s", e.what());
    return ge::LLM_PARAM_INVALID;
  }
  return ge::SUCCESS;
}

LinkMsgHandler::~LinkMsgHandler() {
  Finalize();
}

ge::Status LinkMsgHandler::Initialize(const std::map<ge::AscendString, ge::AscendString> &options) {
  LLM_CHECK_NOTNULL(comm_entity_manager_);
  LLM_CHECK_NOTNULL(cache_manager_);
  LLM_CHK_STATUS_RET(LLMUtils::ParseFlag(kLlmOptionEnableRemoteCacheAccessible, options, remote_cache_accessible_),
                     "Failed to parse option %s", kLlmOptionEnableRemoteCacheAccessible);
  const auto &ip_iter = options.find(kLlmOptionListenIp);
  if (ip_iter != options.cend()) {
    local_ip_ = ip_iter->second.GetString();
  }
  const auto &it = options.find(llm_datadist::OPTION_LOCAL_COMM_RES);
  if (it != options.cend()) {
    local_comm_res_ = it->second.GetString();
  }
  if (IsVersionOnlyCommRes(local_comm_res_)) {
    LLMEVENT("LocalCommRes only contains version, will auto-generate.");
    local_comm_res_.clear();
  }
  if (local_comm_res_.empty() && (!local_ip_.empty())) {
    LLM_CHK_STATUS_RET(LocalCommResGenerator::Generate(local_ip_, device_id_, local_comm_res_),
                       "Failed to generate local comm res, local_ip:%s, device_id:%d", local_ip_.c_str(), device_id_);
  }
  CommAdapter::GetInstance().DlHcclCommConfigInit(&comm_config_);
  const auto &traffic_it = options.find(kOptionRdmaTrafficClass);
  if (traffic_it != options.cend()) {
    uint32_t traffic_class = 0U;
    LLM_CHK_STATUS_RET(LLMUtils::ToNumber(traffic_it->second.GetString(), traffic_class),
                       "llm.RdmaTrafficClass is invalid, value = %s", traffic_it->second.GetString());
    comm_config_.hcclRdmaTrafficClass = traffic_class;
    LLMLOGI("set rdma traffic class to %u.", traffic_class);
  }
  const auto &service_it = options.find(kOptionRdmaServiceLevel);
  if (service_it != options.cend()) {
    uint32_t service_level = 0U;
    LLM_CHK_STATUS_RET(LLMUtils::ToNumber(service_it->second.GetString(), service_level),
                       "llm.RdmaServiceLevel is invalid, value = %s", service_it->second.GetString());
    comm_config_.hcclRdmaServiceLevel = service_level;
    LLMLOGI("set rdma service level to %u.", service_level);
  }
  LLM_ASSERT_RT_OK(aclrtGetCurrentContext(&aclrt_context_));
  return InitializeControlListener(options);
}

ge::Status LinkMsgHandler::InitializeControlListener(const std::map<ge::AscendString, ge::AscendString> &options) {
  LLM_CHK_BOOL_RET_STATUS(!tls_initialized_, ge::FAILED, "TLS is already initialized");
  tls_config_ = hixl::TlsConfig{};
  LLM_MAKE_GUARD(wipe_tls_key, ([this]() { tls_config_.WipeKey(); }));
  const auto config_it = options.find(llm_datadist::OPTION_GLOBAL_RESOURCE_CONFIG);
  if (config_it != options.end()) {
    LLM_CHK_STATUS_RET(ParseControlTlsConfig(config_it->second.GetString(), tls_config_),
                       "Failed to parse TLS configuration");
  }
  LLM_CHK_HIXL_RET(hixl::TlsManager::GetInstance().Initialize(tls_config_), "Failed to initialize TLS");
  LLM_DISMISSABLE_GUARD(tls_guard, ([this]() {
                          handler_plugin_.Finalize();
                          hixl::TlsManager::GetInstance().Finalize();
                        }));
  LLM_CHK_STATUS_RET(handler_plugin_.Initialize(), "Failed to initialize control listener");
  LLM_DISMISS_GUARD(tls_guard);
  tls_initialized_ = true;
  return ge::SUCCESS;
}

void LinkMsgHandler::Finalize() {
  (void)StopDaemon();
  CloseAllClientControlConnections();
  if (tls_initialized_) {
    tls_initialized_ = false;
    hixl::TlsManager::GetInstance().Finalize();
  }
  comm_entity_manager_ = nullptr;
  cache_manager_ = nullptr;
}

ge::Status LinkMsgHandler::StartControlMonitor() {
  if (ctrl_monitor_running_.load(std::memory_order_acquire)) {
    return ge::SUCCESS;
  }
  ctrl_epoll_fd_ = epoll_create1(EPOLL_CLOEXEC);
  LLM_CHK_BOOL_RET_STATUS(ctrl_epoll_fd_ >= 0, ge::FAILED, "Failed to create control epoll fd, errno:%d, msg:%s.",
                          errno, strerror(errno));
  ctrl_wakeup_fd_ = eventfd(0U, EFD_NONBLOCK | EFD_CLOEXEC);
  if (ctrl_wakeup_fd_ < 0) {
    LLMLOGE(ge::FAILED, "Failed to create control wakeup eventfd, errno:%d, msg:%s.", errno, strerror(errno));
    (void)close(ctrl_epoll_fd_);
    ctrl_epoll_fd_ = -1;
    return ge::FAILED;
  }
  epoll_event ev{};
  ev.events = EPOLLIN;
  ev.data.fd = ctrl_wakeup_fd_;
  if (epoll_ctl(ctrl_epoll_fd_, EPOLL_CTL_ADD, ctrl_wakeup_fd_, &ev) != 0) {
    LLMLOGE(ge::FAILED, "Failed to add wakeup fd to control epoll, errno:%d, msg:%s.", errno, strerror(errno));
    (void)close(ctrl_wakeup_fd_);
    ctrl_wakeup_fd_ = -1;
    (void)close(ctrl_epoll_fd_);
    ctrl_epoll_fd_ = -1;
    return ge::FAILED;
  }
  ctrl_monitor_running_.store(true, std::memory_order_release);
  ctrl_monitor_thread_ = std::thread([this]() { ControlMonitorLoop(); });
  return ge::SUCCESS;
}

void LinkMsgHandler::StopControlMonitor() {
  ctrl_monitor_running_.store(false, std::memory_order_release);
  if (ctrl_wakeup_fd_ >= 0) {
    const uint64_t wake_val = 1ULL;
    const ssize_t written = write(ctrl_wakeup_fd_, &wake_val, sizeof(wake_val));
    if (written < 0 && errno != EAGAIN && errno != EINTR) {
      LLMLOGW("Failed to write control wakeup fd:%d, errno:%d, msg:%s.", ctrl_wakeup_fd_, errno, strerror(errno));
    }
  }
  if (ctrl_monitor_thread_.joinable()) {
    ctrl_monitor_thread_.join();
  }
  std::vector<hixl::CtrlMsgPluginPtr> to_close;
  {
    std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
    for (auto &entry : server_connections_) {
      to_close.push_back(std::move(entry.second));
    }
    server_connections_.clear();
    fd_to_server_conn_.clear();
    if (ctrl_wakeup_fd_ >= 0) {
      (void)close(ctrl_wakeup_fd_);
      ctrl_wakeup_fd_ = -1;
    }
    if (ctrl_epoll_fd_ >= 0) {
      (void)close(ctrl_epoll_fd_);
      ctrl_epoll_fd_ = -1;
    }
  }
  for (auto &conn : to_close) {
    if (conn != nullptr) {
      (void)conn->Close();
    }
  }
}

void LinkMsgHandler::ControlMonitorLoop() {
  if (aclrt_context_ != nullptr) {
    (void)aclrtSetCurrentContext(aclrt_context_);
  }
  epoll_event events[kMaxControlEpollEvents]{};
  while (ctrl_monitor_running_.load(std::memory_order_acquire)) {
    const int n = epoll_wait(ctrl_epoll_fd_, events, kMaxControlEpollEvents, -1);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      LLMLOGW("Control epoll_wait exited with errno:%d, msg:%s.", errno, strerror(errno));
      break;
    }
    for (int i = 0; i < n; ++i) {
      const int32_t fd = events[i].data.fd;
      if (fd == ctrl_wakeup_fd_) {
        uint64_t drained = 0ULL;
        const ssize_t nread = read(ctrl_wakeup_fd_, &drained, sizeof(drained));
        if (nread < 0 && errno != EAGAIN && errno != EINTR) {
          LLMLOGW("Failed to drain control wakeup fd:%d, errno:%d, msg:%s.", ctrl_wakeup_fd_, errno, strerror(errno));
        }
        continue;
      }
      HandleServerControlEvent(fd, events[i].events);
    }
  }
}

ge::Status LinkMsgHandler::StartDaemon(const std::string &ip, uint32_t listen_port) {
  LLM_CHK_STATUS_RET(StartControlMonitor(), "Failed to start control connection monitor");
  LLM_DISMISSABLE_GUARD(stop_monitor, ([this]() { StopControlMonitor(); }));
  handler_plugin_.RegisterConnectedProcess([this](const hixl::CtrlMsgPluginPtr &connection, bool &keep_connection) {
    (void)ConnectedProcess(connection, keep_connection);
  });
  LLM_CHK_STATUS_RET(handler_plugin_.StartDaemon(ip, listen_port), "Failed to start link msg daemon");
  LLM_DISMISS_GUARD(stop_monitor);
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::StopDaemon() {
  handler_plugin_.Finalize();
  StopControlMonitor();
  return ge::SUCCESS;
}

template <typename T>
ge::Status LinkMsgHandler::SendMsg(const hixl::CtrlMsgPluginPtr &connection, LinkMsgType msg_type, const T &msg) {
  std::string msg_str;
  LLM_CHK_STATUS_RET(LinkMsgHandler::Serialize(msg, msg_str), "Failed to serialize msg");
  LLM_CHK_STATUS_RET(MsgHandlerPlugin::SendMsg(connection, static_cast<int32_t>(msg_type), msg_str),
                     "Failed to send msg");
  return ge::SUCCESS;
}

template <typename T>
ge::Status LinkMsgHandler::RecvMsg(const hixl::CtrlMsgPluginPtr &connection, LinkMsgType msg_type, T &msg,
                                   int32_t timeout_ms) {
  std::vector<char> msg_str;
  int32_t type = 0;
  LLM_CHK_STATUS_RET(MsgHandlerPlugin::RecvMsg(connection, type, msg_str, timeout_ms), "Failed to recv msg");
  LLM_CHK_BOOL_RET_STATUS(msg_type == static_cast<LinkMsgType>(type), ge::FAILED,
                          "Failed to check recv msg type:%d, expect type:%d", type, static_cast<int32_t>(msg_type));
  LLM_CHK_STATUS_RET(LinkMsgHandler::Deserialize(msg_str, msg), "Failed to deserialize msg");
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::RecvConnectResponse(const hixl::CtrlMsgPluginPtr &connection,
                                               LLMExchangeInfo &peer_exchange_info, int32_t timeout_ms) {
  int32_t type = 0;
  std::vector<char> body;
  LLM_CHK_STATUS_RET(MsgHandlerPlugin::RecvMsg(connection, type, body, timeout_ms),
                     "Failed to receive connect response, timeout:%d ms", timeout_ms);
  if (static_cast<LinkMsgType>(type) == LinkMsgType::kConnect) {
    return Deserialize(body, peer_exchange_info);
  }

  // Early rejection sends only kStatus, before the server discloses its exchange info.
  LLM_CHK_BOOL_RET_STATUS(static_cast<LinkMsgType>(type) == LinkMsgType::kStatus, ge::FAILED,
                          "Unexpected connect response type:%d, expected kConnect (%d) or kStatus (%d)", type,
                          static_cast<int32_t>(LinkMsgType::kConnect), static_cast<int32_t>(LinkMsgType::kStatus));
  LLMLinkStatus status{};
  LLM_CHK_STATUS_RET(Deserialize(body, status), "Failed to deserialize connect rejection");
  LLM_CHK_BOOL_RET_STATUS(status.error_code != ge::SUCCESS, ge::FAILED,
                          "Received status code:%u without peer exchange info, expected a nonzero error code",
                          status.error_code);
  LLMLOGW("Peer rejected connect request before exchange, error code:%u", status.error_code);
  return status.error_code;
}

ge::Status LinkMsgHandler::GetPeerCertFingerprint(const hixl::CtrlMsgPluginPtr &connection,
                                                  std::string &fingerprint) const {
  fingerprint.clear();
  if (!tls_config_.Enabled()) {
    return ge::SUCCESS;
  }
  const auto ret = connection->GetPeerCertificateFingerprint(fingerprint);
  if (ret != hixl::SUCCESS || fingerprint.empty()) {
    LLMLOGE(ge::LLM_PARAM_INVALID, "Failed to get peer certificate fingerprint, ret:%u, connection:%s.",
            static_cast<uint32_t>(ret), connection->Desc().c_str());
    return ge::LLM_PARAM_INVALID;
  }
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::RegisterServerControlConnection(uint64_t remote_cluster_id,
                                                           const hixl::CtrlMsgPluginPtr &connection) {
  LLM_CHECK_NOTNULL(connection);
  const int32_t fd = connection->Fd();
  LLM_CHK_BOOL_RET_STATUS(fd >= 0, ge::FAILED, "Invalid control fd for remote cluster id:%lu.", remote_cluster_id);
  (void)hixl::EnableTcpKeepAlive(fd);
  if (!SetControlSocketNonBlocking(fd)) {
    const int saved_errno = errno;
    LLMLOGE(ge::FAILED, "Failed to set O_NONBLOCK on server control fd:%d, errno:%d, msg:%s.", fd, saved_errno,
            strerror(saved_errno));
    return ge::FAILED;
  }
  hixl::CtrlMsgPluginPtr old_conn;
  bool added = false;
  {
    std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
    if (ctrl_epoll_fd_ < 0 || !ctrl_monitor_running_.load(std::memory_order_acquire)) {
      LLMLOGE(ge::FAILED, "Control monitor is not running, remote cluster id:%lu.", remote_cluster_id);
    } else {
      auto old_it = server_connections_.find(remote_cluster_id);
      if (old_it != server_connections_.end()) {
        old_conn = std::move(old_it->second);
        if (old_conn != nullptr && old_conn->Fd() >= 0) {
          (void)epoll_ctl(ctrl_epoll_fd_, EPOLL_CTL_DEL, old_conn->Fd(), nullptr);
          fd_to_server_conn_.erase(old_conn->Fd());
        }
        server_connections_.erase(old_it);
      }
      epoll_event ev{};
      ev.events = EPOLLIN | EPOLLERR | EPOLLHUP;
#ifdef EPOLLRDHUP
      ev.events |= EPOLLRDHUP;
#endif
      ev.data.fd = fd;
      if (epoll_ctl(ctrl_epoll_fd_, EPOLL_CTL_ADD, fd, &ev) != 0) {
        const int saved_errno = errno;
        LLMLOGE(ge::FAILED, "Failed to add server control fd:%d to epoll, errno:%d, msg:%s.", fd, saved_errno,
                strerror(saved_errno));
      } else {
        server_connections_[remote_cluster_id] = connection;
        fd_to_server_conn_[fd] = ServerControlSlot{remote_cluster_id, connection, {}};
        added = true;
      }
    }
  }
  if (old_conn != nullptr && old_conn != connection) {
    (void)old_conn->Close();
  }
  return added ? ge::SUCCESS : ge::FAILED;
}

void LinkMsgHandler::RemoveServerControlConnection(uint64_t remote_cluster_id,
                                                   const hixl::CtrlMsgPluginPtr &connection) {
  std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
  const auto it = server_connections_.find(remote_cluster_id);
  if (it != server_connections_.end() && it->second == connection) {
    server_connections_.erase(it);
  }
}

bool LinkMsgHandler::CloseServerControlConnection(uint64_t remote_cluster_id) const {
  hixl::CtrlMsgPluginPtr conn;
  bool can_close = false;
  {
    std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
    const auto it = server_connections_.find(remote_cluster_id);
    if (it == server_connections_.end()) {
      return false;
    }
    conn = std::move(it->second);
    server_connections_.erase(it);
    bool owned_by_epoll = false;
    if (conn != nullptr && conn->Fd() >= 0) {
      const auto fd_it = fd_to_server_conn_.find(conn->Fd());
      if (fd_it != fd_to_server_conn_.end() && fd_it->second.connection == conn) {
        if (ctrl_epoll_fd_ >= 0) {
          (void)epoll_ctl(ctrl_epoll_fd_, EPOLL_CTL_DEL, conn->Fd(), nullptr);
        }
        fd_to_server_conn_.erase(fd_it);
        owned_by_epoll = true;
      }
    }
    // Only close directly if we reclaimed ownership from epoll (or monitor is not running);
    // otherwise HandleServerControlEvent owns the active recv/send and will close it on exit.
    can_close = owned_by_epoll || !ctrl_monitor_running_.load(std::memory_order_acquire);
  }
  if (can_close && conn != nullptr) {
    (void)conn->Close();
  }
  return true;
}

void LinkMsgHandler::DetachServerControlConnection(uint64_t remote_cluster_id,
                                                   const hixl::CtrlMsgPluginPtr &connection) {
  std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
  const auto it = server_connections_.find(remote_cluster_id);
  if (it != server_connections_.end() && it->second == connection) {
    server_connections_.erase(it);
  }
  if (connection == nullptr || connection->Fd() < 0) {
    return;
  }
  const auto fd_it = fd_to_server_conn_.find(connection->Fd());
  if (fd_it == fd_to_server_conn_.end() || fd_it->second.connection != connection) {
    return;
  }
  if (ctrl_epoll_fd_ >= 0) {
    (void)epoll_ctl(ctrl_epoll_fd_, EPOLL_CTL_DEL, connection->Fd(), nullptr);
  }
  fd_to_server_conn_.erase(fd_it);
}

bool LinkMsgHandler::IsServerControlConnectionAlive(uint64_t remote_cluster_id) const {
  std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
  const auto it = server_connections_.find(remote_cluster_id);
  if (it == server_connections_.end() || it->second == nullptr || !it->second->IsUsable()) {
    return false;
  }
  return hixl::IsSocketPeerAlive(it->second->Fd());
}

bool LinkMsgHandler::IsClientControlConnectionAlive(uint64_t remote_cluster_id) const {
  std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
  const auto key_it = client_cluster_to_peer_key_.find(remote_cluster_id);
  if (key_it == client_cluster_to_peer_key_.end()) {
    return false;
  }
  const auto conn_it = client_connections_.find(key_it->second);
  if (conn_it == client_connections_.end() || conn_it->second == nullptr || !conn_it->second->IsUsable()) {
    return false;
  }
  return hixl::IsSocketPeerAlive(conn_it->second->Fd());
}

bool LinkMsgHandler::HasLiveControlConnection(uint64_t remote_cluster_id) const {
  std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
  const auto srv_it = server_connections_.find(remote_cluster_id);
  if (srv_it != server_connections_.end() && srv_it->second != nullptr && srv_it->second->IsUsable() &&
      hixl::IsSocketPeerAlive(srv_it->second->Fd())) {
    return true;
  }
  const auto key_it = client_cluster_to_peer_key_.find(remote_cluster_id);
  if (key_it == client_cluster_to_peer_key_.end()) {
    return false;
  }
  const auto conn_it = client_connections_.find(key_it->second);
  if (conn_it == client_connections_.end() || conn_it->second == nullptr || !conn_it->second->IsUsable()) {
    return false;
  }
  return hixl::IsSocketPeerAlive(conn_it->second->Fd());
}

bool LinkMsgHandler::TryBeginClientClusterLink(uint64_t remote_cluster_id) const {
  std::lock_guard<std::mutex> lock(linking_clusters_mutex_);
  return client_linking_clusters_.insert(remote_cluster_id).second;
}

void LinkMsgHandler::EndClientClusterLink(uint64_t remote_cluster_id) const {
  std::lock_guard<std::mutex> lock(linking_clusters_mutex_);
  client_linking_clusters_.erase(remote_cluster_id);
}

bool LinkMsgHandler::IsClientLinkingCluster(uint64_t remote_cluster_id) const {
  std::lock_guard<std::mutex> lock(linking_clusters_mutex_);
  return client_linking_clusters_.count(remote_cluster_id) != 0U;
}

bool LinkMsgHandler::TryBeginServerClusterLink(uint64_t remote_cluster_id) const {
  std::lock_guard<std::mutex> lock(linking_clusters_mutex_);
  return server_linking_clusters_.insert(remote_cluster_id).second;
}

void LinkMsgHandler::EndServerClusterLink(uint64_t remote_cluster_id) const {
  std::lock_guard<std::mutex> lock(linking_clusters_mutex_);
  server_linking_clusters_.erase(remote_cluster_id);
}

bool LinkMsgHandler::HasActiveEntity(uint64_t remote_cluster_id) const {
  return (comm_entity_manager_ != nullptr) &&
         (comm_entity_manager_->FindActiveEntityByRemoteClusterId(remote_cluster_id) != nullptr);
}

void LinkMsgHandler::HandleServerLongConnMessage(uint64_t bound_cluster_id, const hixl::CtrlMsgPluginPtr &connection,
                                                 int32_t msg_type, const std::vector<char> &msg, bool &keep_open) {
  keep_open = true;
  if (static_cast<LinkMsgType>(msg_type) != LinkMsgType::kDisconnect) {
    LLMLOGW("Reject unsupported msg type:%d on server control connection, bound cluster id:%lu.", msg_type,
            bound_cluster_id);
    LLMLinkStatus status{static_cast<uint32_t>(ge::LLM_PARAM_INVALID), "Unsupported msg type on control connection"};
    (void)SendMsg(connection, LinkMsgType::kStatus, status);
    return;
  }
  LLMDisconnectInfo peer_disconnect_info{};
  if (LinkMsgHandler::Deserialize(msg, peer_disconnect_info) != ge::SUCCESS ||
      peer_disconnect_info.cluster_id != bound_cluster_id) {
    LLMLOGW("Reject long-connection disconnect: claimed cluster id:%lu mismatches bound cluster id:%lu.",
            peer_disconnect_info.cluster_id, bound_cluster_id);
    LLMLinkStatus status{static_cast<uint32_t>(ge::LLM_PARAM_INVALID),
                         "Requested cluster id does not match the control connection"};
    (void)SendMsg(connection, LinkMsgType::kStatus, status);
    return;
  }
  const ge::Status ret = DisconnectInfoProcess(peer_disconnect_info);
  RemoveServerControlConnection(bound_cluster_id, connection);
  LLMLinkStatus status{static_cast<uint32_t>(ret), ""};
  (void)SendMsg(connection, LinkMsgType::kStatus, status);
  keep_open = false;
  LLMLOGI("Completed long-connection disconnect, local cluster_id:%lu, remote cluster_id:%lu, ret:%u.", cluster_id_,
          bound_cluster_id, ret);
}

void LinkMsgHandler::HandleServerControlEvent(int32_t fd, uint32_t events) {
  ServerControlSlot slot;
  {
    std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
    const auto it = fd_to_server_conn_.find(fd);
    if (it == fd_to_server_conn_.end()) {
      return;
    }
    slot = std::move(it->second);
    fd_to_server_conn_.erase(it);
    if (ctrl_epoll_fd_ >= 0) {
      (void)epoll_ctl(ctrl_epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
    }
  }
  hixl::CtrlMsgPluginPtr connection = slot.connection;
  const uint64_t bound_cluster_id = slot.cluster_id;
  auto close_record = [this, bound_cluster_id, &connection](const char *reason) {
    RemoveServerControlConnection(bound_cluster_id, connection);
    if (connection != nullptr) {
      (void)connection->Close();
    }
    LLMLOGI("%s, local cluster_id:%lu, remote cluster_id:%lu.", reason, cluster_id_, bound_cluster_id);
  };
  if (connection == nullptr) {
    return;
  }
  const bool readable = ((events & EPOLLIN) != 0U) || connection->HasPending();
  if (!readable) {
    close_record("Server control connection closed by peer");
    return;
  }
  const ControlReadResult read_result = DrainAvailable(connection, slot.rx_buf);
  if (read_result == ControlReadResult::kIoError) {
    close_record("Server control connection EOF/error");
    return;
  }
  while (true) {
    int32_t msg_type = 0;
    std::vector<char> msg;
    const MsgFrameStatus decoded = MsgHandlerPlugin::TryDecodeMsg(slot.rx_buf, msg_type, msg);
    if (decoded == MsgFrameStatus::kNeedMore) {
      break;
    }
    if (decoded == MsgFrameStatus::kFatal) {
      close_record("Server control connection rejected an invalid frame");
      return;
    }
    bool keep_open = false;
    HandleServerLongConnMessage(bound_cluster_id, connection, msg_type, msg, keep_open);
    if (!keep_open) {
      (void)connection->Close();
      return;
    }
  }
#ifdef EPOLLRDHUP
  const uint32_t kClosedMask = EPOLLERR | EPOLLHUP | EPOLLRDHUP;
#else
  const uint32_t kClosedMask = EPOLLERR | EPOLLHUP;
#endif
  if (read_result == ControlReadResult::kPeerClosed || (events & kClosedMask) != 0U) {
    close_record("Server control connection EOF/error");
    return;
  }
  bool rearmed = false;
  {
    std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
    const auto srv_it = server_connections_.find(bound_cluster_id);
    if (ctrl_epoll_fd_ >= 0 && ctrl_monitor_running_.load(std::memory_order_acquire) &&
        srv_it != server_connections_.end() && srv_it->second == connection && connection->Fd() >= 0) {
      epoll_event ev{};
      ev.events = EPOLLIN | EPOLLERR | EPOLLHUP;
#ifdef EPOLLRDHUP
      ev.events |= EPOLLRDHUP;
#endif
      ev.data.fd = connection->Fd();
      if (epoll_ctl(ctrl_epoll_fd_, EPOLL_CTL_ADD, connection->Fd(), &ev) == 0) {
        fd_to_server_conn_[connection->Fd()] = std::move(slot);
        rearmed = true;
      }
    }
    if (!rearmed && srv_it != server_connections_.end() && srv_it->second == connection) {
      server_connections_.erase(srv_it);
    }
  }
  if (!rearmed) {
    (void)connection->Close();
  }
}

ge::Status LinkMsgHandler::ValidateConnectRequestOwner(const LLMExchangeInfo &peer_exchange_info,
                                                       const std::string &requester_fingerprint) const {
  auto existing = comm_entity_manager_->FindActiveEntityByRemoteClusterId(peer_exchange_info.cluster_id);
  if (existing == nullptr) {
    return ge::SUCCESS;
  }
  if (!peer_exchange_info.force_link) {
    LLMLOGW("Reject connect: link already exists without force_link, local cluster id:%lu, claimed cluster id:%lu.",
            cluster_id_, peer_exchange_info.cluster_id);
    return ge::LLM_ALREADY_LINK;
  }
  const FsmState state = existing->GetCurState();
  if (state == FsmState::FSM_INIT_STATE) {
    LLMLOGW("Reject connect: existing link for claimed cluster id:%lu is still initializing.",
            peer_exchange_info.cluster_id);
    return ge::LLM_PARAM_INVALID;
  }
  if (!requester_fingerprint.empty()) {
    const ge::Status ret =
        ValidateEntityOwnerByCert(comm_entity_manager_, peer_exchange_info.cluster_id, requester_fingerprint);
    LLM_CHK_STATUS(ret,
                   "Failed to validate entity owner, local cluster id:%lu, claimed cluster id:%lu, "
                   "requester fingerprint:%s.",
                   cluster_id_, peer_exchange_info.cluster_id, requester_fingerprint.c_str());
    return ret;
  }
  // Without TLS, allow force_link replacement for errored/destroyed entities or after the peer's
  // control-plane TCP long connection has closed (crash-restart); reject hijacking a live peer.
  if (state == FsmState::FSM_ERROR_STATE || state == FsmState::FSM_DESTROYED_STATE) {
    return ge::SUCCESS;
  }
  const bool has_live_conn = HasLiveControlConnection(peer_exchange_info.cluster_id);
  const bool is_client_linking = IsClientLinkingCluster(peer_exchange_info.cluster_id);
  if (has_live_conn || is_client_linking) {
    LLMLOGW(
        "Reject force_link connect: claimed cluster id:%lu cannot be replaced, "
        "has_live_control_connection:%d, is_client_linking:%d.",
        peer_exchange_info.cluster_id, static_cast<int32_t>(has_live_conn), static_cast<int32_t>(is_client_linking));
    return ge::LLM_PARAM_INVALID;
  }
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::SendServerConnectExchangeInfo(const hixl::CtrlMsgPluginPtr &connection,
                                                         const EntityMemInfoPtr &mem_info_ptr) const {
  LLMExchangeInfo exchange_info = {};
  const auto &buffer_and_size = cache_manager_->GetCacheTableBufferAndSize();
  exchange_info.cache_table_addr = PtrToValue(buffer_and_size.first);
  exchange_info.cache_table_size = static_cast<uint64_t>(buffer_and_size.second);
  exchange_info.comm_res = local_comm_res_;
  exchange_info.cluster_id = cluster_id_;
  exchange_info.req_addr = PtrToValue(mem_info_ptr->req_);
  exchange_info.req_size = kDefaultReqBufferSize;
  exchange_info.resp_addr = PtrToValue(mem_info_ptr->resp_);
  exchange_info.resp_size = kDefaultRespBufferSize;
  return SendMsg(connection, LinkMsgType::kConnect, exchange_info);
}

ge::Status LinkMsgHandler::CompleteServerConnect(const hixl::CtrlMsgPluginPtr &connection, uint64_t remote_cluster_id,
                                                 bool &keep_connection, bool &status_sent) {
  status_sent = false;
  const ge::Status reg_ret = RegisterServerControlConnection(remote_cluster_id, connection);
  if (reg_ret != ge::SUCCESS) {
    (void)comm_entity_manager_->DestroyEntity(remote_cluster_id);
    LLM_CHK_STATUS(reg_ret,
                   "Failed to register server control connection, local cluster_id:%lu, remote cluster_id:%lu.",
                   cluster_id_, remote_cluster_id);
    return reg_ret;
  }
  LLMLinkStatus status{};
  status.error_code = static_cast<uint32_t>(ge::SUCCESS);
  const auto send_ret = LinkMsgHandler::SendMsg(connection, LinkMsgType::kStatus, status);
  if (send_ret != ge::SUCCESS) {
    DetachServerControlConnection(remote_cluster_id, connection);
    (void)comm_entity_manager_->DestroyEntity(remote_cluster_id);
    status_sent = true;
    LLM_CHK_STATUS(send_ret, "Failed to send link success status, local cluster_id:%lu, remote cluster_id:%lu.",
                   cluster_id_, remote_cluster_id);
    return send_ret;
  }
  status_sent = true;
  keep_connection = true;
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::ParseConnectRequestHeader(const hixl::CtrlMsgPluginPtr &connection,
                                                     const std::vector<char> &msg, LLMExchangeInfo &peer_exchange_info,
                                                     std::string &requester_fingerprint) const {
  const ge::Status ret = LinkMsgHandler::Deserialize(msg, peer_exchange_info);
  LLM_CHK_STATUS_RET(ret, "Failed to deserialize connect msg");
  if (peer_exchange_info.timeout < 0) {
    LLMLOGW("Reject connect: invalid negative timeout:%d ms, must be >= 0 ms, from claimed cluster id:%lu.",
            peer_exchange_info.timeout, peer_exchange_info.cluster_id);
    return ge::LLM_PARAM_INVALID;
  }
  return GetPeerCertFingerprint(connection, requester_fingerprint);
}

ge::Status LinkMsgHandler::EstablishServerEntity(const hixl::CtrlMsgPluginPtr &connection,
                                                 LLMExchangeInfo &peer_exchange_info,
                                                 const std::string &requester_fingerprint,
                                                 bool allow_self_coexist) const {
  EntityMemInfoPtr mem_info_ptr = nullptr;
  LLM_CHK_STATUS_RET(CreateEntityMemInfo(mem_info_ptr), "Failed to create entity mem info");
  LLM_CHK_STATUS_RET(SendServerConnectExchangeInfo(connection, mem_info_ptr), "Failed to send connect msg");
  LLMLOGI("Start to process link cluster, local cluster_id:%lu, remote cluster_id:%lu, timeout:%d ms.", cluster_id_,
          peer_exchange_info.cluster_id, peer_exchange_info.timeout);
  peer_exchange_info.comm_name =
      "llm_datadist_" + std::to_string(peer_exchange_info.cluster_id) + "_" + std::to_string(cluster_id_);
  const bool server_force_link = peer_exchange_info.force_link && !allow_self_coexist;
  const ge::Status ret = ExchangeInfoProcess(peer_exchange_info, peer_exchange_info.timeout, server_force_link,
                                             requester_fingerprint, mem_info_ptr, allow_self_coexist);
  LLM_CHK_STATUS(ret, "Failed to process peer exchange info, timeout:%d ms", peer_exchange_info.timeout);
  if (ret == ge::SUCCESS) {
    LLMLOGI("Successfully processed link cluster, local cluster_id:%lu, remote cluster_id:%lu.", cluster_id_,
            peer_exchange_info.cluster_id);
  }
  return ret;
}

ge::Status LinkMsgHandler::ProcessConnectRequest(const hixl::CtrlMsgPluginPtr &connection, const std::vector<char> &msg,
                                                 bool &keep_connection) {
  keep_connection = false;
  auto ret = ge::FAILED;
  LLM_DISMISSABLE_GUARD(send_status, ([connection, &ret]() {
                          LLMLinkStatus status{};
                          status.error_code = ret;
                          (void)LinkMsgHandler::SendMsg(connection, LinkMsgType::kStatus, status);
                        }));

  LLMExchangeInfo peer_exchange_info{};
  std::string requester_fingerprint;
  ret = ParseConnectRequestHeader(connection, msg, peer_exchange_info, requester_fingerprint);
  if (ret != ge::SUCCESS) {
    return ret;
  }
  // Serialize link establishment per remote cluster id across validation, entity replacement, and
  // control-connection registration so concurrent connects cannot race through ValidateConnectRequestOwner.
  if (!TryBeginServerClusterLink(peer_exchange_info.cluster_id)) {
    ret = ge::LLM_PARAM_INVALID;
    LLMLOGW("Reject connect: link establishment already in progress for claimed cluster id:%lu.",
            peer_exchange_info.cluster_id);
    return ret;
  }
  const uint64_t linking_cluster_id = peer_exchange_info.cluster_id;
  LLM_MAKE_GUARD(end_link, ([this, linking_cluster_id]() { EndServerClusterLink(linking_cluster_id); }));
  // Validate existing link ownership/liveness before allocating buffers or exposing local memory addresses.
  const bool had_existing_entity = HasActiveEntity(peer_exchange_info.cluster_id);
  ret = ValidateConnectRequestOwner(peer_exchange_info, requester_fingerprint);
  if (ret != ge::SUCCESS) {
    return ret;
  }
  const bool allow_self_coexist = (peer_exchange_info.cluster_id == cluster_id_) && !had_existing_entity;
  ret = EstablishServerEntity(connection, peer_exchange_info, requester_fingerprint, allow_self_coexist);
  if (ret != ge::SUCCESS) {
    return ret;
  }
  bool status_sent = false;
  ret = CompleteServerConnect(connection, peer_exchange_info.cluster_id, keep_connection, status_sent);
  if (status_sent) {
    LLM_DISMISS_GUARD(send_status);
  }
  return ret;
}

ge::Status LinkMsgHandler::ProcessDisconnectRequest(const hixl::CtrlMsgPluginPtr &connection,
                                                    const std::vector<char> &msg) const {
  (void)msg;
  LLMLOGW(
      "Reject short-connection disconnect: links must disconnect over the established control connection, "
      "local cluster_id:%lu.",
      cluster_id_);
  LLMLinkStatus status{};
  status.error_code = static_cast<uint32_t>(ge::LLM_PARAM_INVALID);
  status.error_message = "Short-connection disconnect is not supported";
  (void)LinkMsgHandler::SendMsg(connection, LinkMsgType::kStatus, status);
  return ge::LLM_PARAM_INVALID;
}

ge::Status LinkMsgHandler::ConnectedProcess(const hixl::CtrlMsgPluginPtr &connection, bool &keep_connection) {
  keep_connection = false;
  int32_t msg_type = 0;
  std::vector<char> msg;
  LLM_CHK_STATUS_RET(MsgHandlerPlugin::RecvMsg(connection, msg_type, msg, kServerReadTimeoutMs), "Failed to recv msg");
  LLM_CHK_BOOL_RET_STATUS(static_cast<LinkMsgType>(msg_type) == LinkMsgType::kConnect ||
                              static_cast<LinkMsgType>(msg_type) == LinkMsgType::kDisconnect,
                          ge::LLM_PARAM_INVALID, "Failed to check msg type:%d", msg_type);

  if (static_cast<LinkMsgType>(msg_type) == LinkMsgType::kConnect) {
    LLM_CHK_STATUS_RET(ProcessConnectRequest(connection, msg, keep_connection), "Failed to process connect request");
  } else {
    LLM_CHK_STATUS_RET(ProcessDisconnectRequest(connection, msg), "Failed to process disconnect request");
  }
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::SetEntityMemInfo(const LLMExchangeInfo &peer_exchange_info, EntityPtr entity,
                                            EntityMemInfoPtr &mem_info_ptr) const {
  // prepare mem
  entity->SetEntityMemInfo(mem_info_ptr);
  auto &remote_mems = entity->GetRemoteMems();
  CommMem remote_mem{};
  remote_mem.type = CommMemType::COMM_MEM_TYPE_DEVICE;
  remote_mem.addr = ValueToPtr(peer_exchange_info.cache_table_addr);
  remote_mem.size = peer_exchange_info.cache_table_size;
  remote_mems.emplace_back(remote_mem);
  remote_mem.type = CommMemType::COMM_MEM_TYPE_HOST;
  remote_mem.addr = ValueToPtr(peer_exchange_info.req_addr);
  remote_mem.size = peer_exchange_info.req_size;
  remote_mems.emplace_back(remote_mem);
  remote_mem.type = CommMemType::COMM_MEM_TYPE_HOST;
  remote_mem.addr = ValueToPtr(peer_exchange_info.resp_addr);
  remote_mem.size = peer_exchange_info.resp_size;
  remote_mems.emplace_back(remote_mem);
  LLM_CHK_STATUS_RET(entity->SetInfo(), "Failed to set entity mem info");
  entity->MarkEntityIdle();
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::GenerateRankInfo(const std::string &peer_comm_res, std::string &rank_table,
                                            int32_t &local_rank_id, int32_t &peer_rank_id) const {
  auto rank_table_generator = RankTableGeneratorFactory::Create(local_comm_res_, peer_comm_res);
  LLM_CHK_BOOL_RET_STATUS(rank_table_generator != nullptr, ge::LLM_PARAM_INVALID,
                          "Failed to create rank table generator.");
  LLM_CHK_STATUS_RET(rank_table_generator->Generate(device_id_, rank_table), "Failed to generate rank table");
  local_rank_id = rank_table_generator->GetLocalRankId();
  LLM_CHK_BOOL_RET_STATUS(local_rank_id >= 0, ge::LLM_PARAM_INVALID,
                          "Failed to get local rank id, please check rank table.");
  peer_rank_id = rank_table_generator->GetPeerRankId();
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::PrepareExistingEntityBeforeLink(const LLMExchangeInfo &peer_exchange_info, bool force_link,
                                                           bool allow_coexist,
                                                           const std::string &peer_cert_fingerprint) const {
  auto existing = comm_entity_manager_->FindActiveEntityByRemoteClusterId(peer_exchange_info.cluster_id);
  if (existing == nullptr) {
    return ge::SUCCESS;
  }
  if (force_link) {
    // Re-check ownership/liveness immediately before destroying so a concurrent AddEntity cannot be hijacked.
    LLM_CHK_STATUS_RET(ValidateConnectRequestOwner(peer_exchange_info, peer_cert_fingerprint),
                       "Existing entity cannot be replaced, peer cluster id:%lu.", peer_exchange_info.cluster_id);
    LLM_CHK_STATUS_RET(comm_entity_manager_->DestroyEntity(peer_exchange_info.cluster_id),
                       "Failed to destroy previous entity, peer cluster id:%lu.", peer_exchange_info.cluster_id);
    return ge::SUCCESS;
  }
  if (allow_coexist) {
    return ge::SUCCESS;
  }
  LLMLOGE(ge::LLM_ALREADY_LINK, "Link already exists, peer cluster id:%lu.", peer_exchange_info.cluster_id);
  return ge::LLM_ALREADY_LINK;
}

ge::Status LinkMsgHandler::ExchangeInfoProcess(const LLMExchangeInfo &peer_exchange_info, int32_t timeout,
                                               bool force_link, const std::string &peer_cert_fingerprint,
                                               EntityMemInfoPtr &mem_info_ptr, bool allow_coexist) const {
  LLM_CHK_BOOL_RET_STATUS(timeout >= 0, ge::LLM_PARAM_INVALID, "Invalid timeout:%d ms, must be >= 0 ms.", timeout);
  LLM_CHK_BOOL_RET_STATUS(peer_exchange_info.cache_table_size <= kCacheAccessTableBufferSize, ge::LLM_PARAM_INVALID,
                          "Remote cache_table_size %lu exceeds max %lu.", peer_exchange_info.cache_table_size,
                          kCacheAccessTableBufferSize);
  int32_t local_rank_id = -1;
  int32_t peer_rank_id = -1;
  std::string rank_table;
  LLM_CHK_STATUS_RET(GenerateRankInfo(peer_exchange_info.comm_res, rank_table, local_rank_id, peer_rank_id),
                     "Failed to generate rank info");
  LLM_CHK_STATUS_RET_NOLOG(
      PrepareExistingEntityBeforeLink(peer_exchange_info, force_link, allow_coexist, peer_cert_fingerprint));

  auto entity =
      MakeShared<CommEntity>(UINT64_MAX, peer_exchange_info.cluster_id, peer_rank_id, cluster_id_, local_rank_id);
  LLM_CHECK_NOTNULL(entity);
  // Record the peer certificate so later force_link requests claiming this cluster id can be authenticated.
  entity->SetPeerCertFingerprint(peer_cert_fingerprint);
  LLM_CHK_STATUS_RET(entity->Initialize(remote_cache_accessible_, comm_entity_manager_->GetTransferEngine()),
                     "Failed to init entity");
  ScopeGuard entity_guard([entity]() { entity->Finalize(); });
  EntityCommInfo::CommParams comm_params{};
  comm_params.rank_id = local_rank_id;
  comm_params.comm_config = comm_config_;
  LLM_ASSERT_EOK(
      strcpy_s(comm_params.comm_config.hcclCommName, COMM_NAME_MAX_LENGTH, peer_exchange_info.comm_name.c_str()));
  comm_params.rank_table = rank_table;
  comm_params.mem_handles = mem_handles_callback_();
  constexpr int32_t kTimeInSec = 1000;
  const int32_t left_time = (timeout % kTimeInSec == 0) ? 0 : 1;
  comm_params.timeout = timeout / kTimeInSec + left_time;
  auto comm_info_ptr = MakeShared<EntityCommInfo>(comm_params);
  LLM_CHECK_NOTNULL(comm_info_ptr);
  LLM_CHK_STATUS_RET(comm_info_ptr->Initialize(), "Failed to init communication.");
  entity->SetEntityCommInfo(comm_info_ptr);
  entity->SetContext(aclrt_context_);
  entity->SetCacheManager(cache_manager_);
  LLM_CHK_STATUS_RET(SetEntityMemInfo(peer_exchange_info, entity, mem_info_ptr), "Failed to set entity mem info");
  LLMLOGI("Success to create comm entity:%s", entity->GetDesc().c_str());
  LLM_CHK_STATUS_RET(comm_entity_manager_->AddEntity(peer_exchange_info.cluster_id, entity), "Failed to add entity");
  entity_guard.Dismiss();
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::GenerateLocalCommRes(const ClusterInfo &cluster) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!local_comm_res_.empty()) {
    return ge::SUCCESS;
  }
  LLM_CHK_BOOL_RET_STATUS(cluster.local_ip_infos.size() == 1U, ge::LLM_PARAM_INVALID,
                          "In scenarios where local comm res is not configured, "
                          "local_ip_infos must be specified and only supports a size of 1.");
  LLM_CHK_STATUS_RET(LLMUtils::IntToIp(cluster.local_ip_infos[0].ip, local_ip_), "Failed to convert local ip.");
  LLM_CHK_STATUS_RET(LocalCommResGenerator::Generate(local_ip_, device_id_, local_comm_res_),
                     "Failed to generate local comm res, local_ip:%s, device_id:%d", local_ip_.c_str(), device_id_);
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::DisconnectInfoProcess(const LLMDisconnectInfo &peer_disconnect_info) const {
  return comm_entity_manager_->DestroyEntity(peer_disconnect_info.cluster_id);
}

ge::Status LinkMsgHandler::CreateEntityMemInfo(EntityMemInfoPtr &mem_info_ptr) const {
  mem_info_ptr = MakeUnique<EntityMemInfo>(remote_cache_accessible_, comm_entity_manager_->GetHostRegPool(),
                                           comm_entity_manager_->GetDeviceRegPool());
  LLM_CHECK_NOTNULL(mem_info_ptr);
  LLM_CHK_STATUS_RET(mem_info_ptr->Initialize(), "Failed to init mem info");
  return ge::SUCCESS;
}

LLMExchangeInfo LinkMsgHandler::BuildExchangeInfo(const ClusterInfo &cluster, int32_t timeout,
                                                  const EntityMemInfoPtr &mem_info_ptr) const {
  LLMExchangeInfo exchange_info = {};
  const auto &buffer_and_size = cache_manager_->GetCacheTableBufferAndSize();
  exchange_info.cache_table_addr = PtrToValue(buffer_and_size.first);
  exchange_info.cache_table_size = static_cast<uint64_t>(buffer_and_size.second);
  exchange_info.comm_res = local_comm_res_;
  exchange_info.cluster_id = cluster_id_;
  exchange_info.timeout = timeout;
  // The local comm does not exist; force the peer link if the peer comm exists.
  exchange_info.force_link =
      comm_entity_manager_->FindActiveEntityByRemoteClusterId(cluster.remote_cluster_id) == nullptr;
  exchange_info.req_addr = PtrToValue(mem_info_ptr->req_);
  exchange_info.req_size = kDefaultReqBufferSize;
  exchange_info.resp_addr = PtrToValue(mem_info_ptr->resp_);
  exchange_info.resp_size = kDefaultRespBufferSize;
  return exchange_info;
}

void LinkMsgHandler::StoreClientControlConnection(const std::string &peer_key, uint64_t remote_cluster_id,
                                                  const hixl::CtrlMsgPluginPtr &connection) const {
  (void)hixl::EnableTcpKeepAlive(connection->Fd());
  hixl::CtrlMsgPluginPtr old_conn;
  {
    std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
    auto it = client_connections_.find(peer_key);
    if (it != client_connections_.end()) {
      old_conn = std::move(it->second);
    }
    client_connections_[peer_key] = connection;
    client_cluster_to_peer_key_[remote_cluster_id] = peer_key;
  }
  if (old_conn != nullptr && old_conn != connection) {
    (void)old_conn->Close();
  }
}

hixl::CtrlMsgPluginPtr LinkMsgHandler::TakeClientControlConnection(uint64_t remote_cluster_id,
                                                                   const std::string &peer_key) const {
  std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
  std::string resolved_key = peer_key;
  if (resolved_key.empty() || client_connections_.find(resolved_key) == client_connections_.end()) {
    const auto key_it = client_cluster_to_peer_key_.find(remote_cluster_id);
    if (key_it != client_cluster_to_peer_key_.end()) {
      resolved_key = key_it->second;
    }
  }
  const auto conn_it = client_connections_.find(resolved_key);
  if (conn_it == client_connections_.end()) {
    return nullptr;
  }
  hixl::CtrlMsgPluginPtr conn = std::move(conn_it->second);
  client_connections_.erase(conn_it);
  for (auto it = client_cluster_to_peer_key_.begin(); it != client_cluster_to_peer_key_.end();) {
    if (it->second == resolved_key) {
      it = client_cluster_to_peer_key_.erase(it);
    } else {
      ++it;
    }
  }
  return conn;
}

void LinkMsgHandler::CloseClientControlConnection(const ClusterInfo &cluster) const {
  std::string peer_key;
  if (!cluster.remote_ip_infos.empty()) {
    std::string remote_ip_str;
    if (LLMUtils::IntToIp(cluster.remote_ip_infos[0].ip, remote_ip_str) == ge::SUCCESS) {
      peer_key = remote_ip_str + ":" + std::to_string(static_cast<uint32_t>(cluster.remote_ip_infos[0].port));
    }
  }
  auto conn = TakeClientControlConnection(cluster.remote_cluster_id, peer_key);
  if (conn != nullptr) {
    (void)conn->Close();
  }
}

void LinkMsgHandler::CloseAllClientControlConnections() const {
  std::vector<hixl::CtrlMsgPluginPtr> to_close;
  {
    std::lock_guard<std::mutex> lock(ctrl_conn_mutex_);
    for (auto &entry : client_connections_) {
      to_close.push_back(std::move(entry.second));
    }
    client_connections_.clear();
    client_cluster_to_peer_key_.clear();
  }
  for (auto &conn : to_close) {
    if (conn != nullptr) {
      (void)conn->Close();
    }
  }
}

ge::Status LinkMsgHandler::ConnectToPeer(const std::string &remote_ip_str, uint32_t remote_port, int32_t timeout,
                                         hixl::CtrlMsgPluginPtr &connection) const {
  connection = MakeShared<hixl::CtrlMsgPlugin>();
  LLM_CHECK_NOTNULL(connection);
  LLMLOGI("Start to link cluster, local cluster_id:%lu, remote info %s:%u, timeout:%d ms.", cluster_id_,
          remote_ip_str.c_str(), remote_port, timeout);
  const auto init_ret = connection->Initialize();
  LLM_CHK_BOOL_RET_STATUS(init_ret == hixl::SUCCESS, ge::LLM_LINK_FAILED,
                          "Call api:CtrlMsgPlugin::Initialize failed, peer:%s:%u, ret:%u", remote_ip_str.c_str(),
                          remote_port, init_ret);
  const auto connect_ret = connection->Connect(remote_ip_str, remote_port, timeout);
  LLM_CHK_BOOL_RET_STATUS(connect_ret == hixl::SUCCESS,
                          (connect_ret == hixl::PARAM_INVALID || connect_ret == hixl::TIMEOUT)
                              ? ConvertHixlError2Ge(connect_ret)
                              : ge::LLM_LINK_FAILED,
                          "Call api:CtrlMsgPlugin::Connect failed, peer:%s:%u, timeout:%d ms, ret:%u",
                          remote_ip_str.c_str(), remote_port, timeout, connect_ret);
  LLMLOGI("connect to remote addr %s:%u success", remote_ip_str.c_str(), remote_port);
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::ValidatePeerLinkResponse(const ClusterInfo &cluster,
                                                    const hixl::CtrlMsgPluginPtr &connection,
                                                    const std::string &remote_ip_str, uint32_t remote_port,
                                                    const LLMExchangeInfo &peer_exchange_info, bool &linking_acquired,
                                                    uint64_t &linking_cluster_id, std::string &peer_fingerprint) const {
  if (cluster.remote_cluster_id != 0U) {
    LLM_CHK_BOOL_RET_STATUS(peer_exchange_info.cluster_id == cluster.remote_cluster_id, ge::LLM_PARAM_INVALID,
                            "Peer reported cluster_id:%lu mismatches expected remote_cluster_id:%lu, peer:%s:%u.",
                            peer_exchange_info.cluster_id, cluster.remote_cluster_id, remote_ip_str.c_str(),
                            remote_port);
  } else {
    LLM_CHK_BOOL_RET_STATUS(TryBeginClientClusterLink(peer_exchange_info.cluster_id), ge::LLM_PARAM_INVALID,
                            "Link establishment already in progress for remote cluster id:%lu.",
                            peer_exchange_info.cluster_id);
    linking_cluster_id = peer_exchange_info.cluster_id;
    linking_acquired = true;
  }
  LLM_CHK_STATUS_RET(GetPeerCertFingerprint(connection, peer_fingerprint),
                     "Failed to get peer certificate fingerprint, peer:%s:%u", remote_ip_str.c_str(), remote_port);
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::FinishClientLink(const hixl::CtrlMsgPluginPtr &connection, const std::string &remote_ip_str,
                                            uint32_t remote_port, uint64_t remote_cluster_id, int32_t timeout,
                                            ge::Status exchange_ret) const {
  LLMLinkStatus status{};
  LLM_CHK_STATUS_RET(RecvMsg(connection, LinkMsgType::kStatus, status, timeout), "Failed to recv status msg");
  LLM_CHK_STATUS_RET(status.error_code, "Failed to check peer process ret status, error code[%u], err msg[%s]",
                     status.error_code, status.error_message.c_str());
  LLM_CHK_STATUS_RET(exchange_ret, "Failed to process peer exchange info, timeout:%d ms", timeout);
  const std::string peer_key = remote_ip_str + ":" + std::to_string(remote_port);
  StoreClientControlConnection(peer_key, remote_cluster_id, connection);
  LLMLOGI("Link cluster success, local cluster_id:%lu, remote cluster_id:%lu, remote ip:%s, remote port:%u",
          cluster_id_, remote_cluster_id, remote_ip_str.c_str(), remote_port);
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::LinkCluster(const ClusterInfo &cluster, int32_t timeout) {
  LLM_CHK_BOOL_RET_STATUS(timeout >= 0, ge::LLM_PARAM_INVALID, "Invalid link timeout:%d ms, must be >= 0 ms.", timeout);
  LLM_CHK_BOOL_RET_STATUS(cluster.remote_ip_infos.size() == 1U, ge::LLM_PARAM_INVALID,
                          "remote_ip_infos size:%zu is unsupported, expected:1.", cluster.remote_ip_infos.size());
  bool linking_acquired = false;
  uint64_t linking_cluster_id = 0U;
  LLM_MAKE_GUARD(end_link, ([this, &linking_acquired, &linking_cluster_id]() {
                   if (linking_acquired) {
                     EndClientClusterLink(linking_cluster_id);
                   }
                 }));
  if (cluster.remote_cluster_id != 0U) {
    LLM_CHK_BOOL_RET_STATUS(TryBeginClientClusterLink(cluster.remote_cluster_id), ge::LLM_PARAM_INVALID,
                            "Link establishment already in progress for remote cluster id:%lu.",
                            cluster.remote_cluster_id);
    linking_cluster_id = cluster.remote_cluster_id;
    linking_acquired = true;
  }
  const bool had_self_entity = HasActiveEntity(cluster_id_);
  std::string remote_ip_str;
  LLM_CHK_STATUS_RET(LLMUtils::IntToIp(cluster.remote_ip_infos[0].ip, remote_ip_str), "Failed to convert remote ip.");
  LLM_CHK_STATUS_RET(GenerateLocalCommRes(cluster), "Failed to generate local comm res");
  const uint32_t remote_port = static_cast<uint32_t>(cluster.remote_ip_infos[0].port);
  hixl::CtrlMsgPluginPtr connection;
  LLM_CHK_STATUS_RET(ConnectToPeer(remote_ip_str, remote_port, timeout, connection), "Failed to connect to peer");

  LLM_DISMISSABLE_GUARD(close_connection, ([connection]() { (void)connection->Close(); }));
  EntityMemInfoPtr mem_info_ptr = nullptr;
  LLM_CHK_STATUS_RET(CreateEntityMemInfo(mem_info_ptr), "Failed to create entity mem info");
  const auto exchange_info = BuildExchangeInfo(cluster, timeout, mem_info_ptr);
  LLM_CHK_STATUS_RET(SendMsg(connection, LinkMsgType::kConnect, exchange_info), "Failed to send connect msg");
  LLMExchangeInfo peer_exchange_info = {};
  LLM_CHK_STATUS_RET_NOLOG(RecvConnectResponse(connection, peer_exchange_info, timeout));
  std::string peer_fingerprint;
  LLM_CHK_STATUS_RET_NOLOG(ValidatePeerLinkResponse(cluster, connection, remote_ip_str, remote_port, peer_exchange_info,
                                                    linking_acquired, linking_cluster_id, peer_fingerprint));
  peer_exchange_info.comm_name =
      "llm_datadist_" + std::to_string(cluster_id_) + "_" + std::to_string(peer_exchange_info.cluster_id);
  // Never destroy existing local entities on client side; coexist only on fresh bidirectional/self link.
  const bool allow_coexist =
      exchange_info.force_link &&
      (cluster.remote_cluster_id != 0U || (peer_exchange_info.cluster_id == cluster_id_ && !had_self_entity));
  const auto ret =
      ExchangeInfoProcess(peer_exchange_info, timeout, false, peer_fingerprint, mem_info_ptr, allow_coexist);
  LLM_CHK_STATUS_RET_NOLOG(
      FinishClientLink(connection, remote_ip_str, remote_port, peer_exchange_info.cluster_id, timeout, ret));
  LLM_DISMISS_GUARD(close_connection);
  return ge::SUCCESS;
}

ge::Status LinkMsgHandler::UnlinkCluster(const ClusterInfo &cluster, int32_t timeout, bool force_flag) const {
  LLMLOGI("Start to unlink cluster, local cluster_id:%lu, remote cluster_id:%lu, timeout:%d ms, force_flag:%d",
          cluster_id_, cluster.remote_cluster_id, timeout, static_cast<int32_t>(force_flag));
  LLM_CHK_BOOL_RET_STATUS(force_flag || cluster.remote_ip_infos.size() == 1U, ge::LLM_PARAM_INVALID,
                          "When force_flag=false, remote_ip_infos size != 1 is unsupported.");
  hixl::CtrlMsgPluginPtr connection;
  LLM_MAKE_GUARD(close_connection, ([&connection]() {
                   if (connection != nullptr) {
                     (void)connection->Close();
                   }
                 }));
  bool peer_notified = false;
  bool client_notify_failed = false;
  if (force_flag) {
    CloseClientControlConnection(cluster);
    (void)CloseServerControlConnection(cluster.remote_cluster_id);
  } else {
    std::string remote_ip_str;
    LLM_CHK_STATUS_RET(LLMUtils::IntToIp(cluster.remote_ip_infos[0].ip, remote_ip_str), "Failed to convert remote ip.");
    uint32_t remote_port = static_cast<uint32_t>(cluster.remote_ip_infos[0].port);
    const std::string peer_key = remote_ip_str + ":" + std::to_string(remote_port);
    connection = TakeClientControlConnection(cluster.remote_cluster_id, peer_key);
    if (connection != nullptr) {
      if (connection->IsUsable() && hixl::IsSocketPeerAlive(connection->Fd())) {
        LLMDisconnectInfo disconnect_info = {};
        disconnect_info.cluster_id = cluster_id_;
        disconnect_info.timeout = timeout;
        const auto send_ret = SendMsg(connection, LinkMsgType::kDisconnect, disconnect_info);
        if (send_ret != ge::SUCCESS) {
          client_notify_failed = true;
          LLMLOGW("Failed to send disconnect over control connection, peer:%s, remote cluster_id:%lu, ret:%u.",
                  peer_key.c_str(), cluster.remote_cluster_id, static_cast<uint32_t>(send_ret));
        } else {
          peer_notified = true;
        }
      } else {
        client_notify_failed = true;
        LLMLOGW("Control connection is not alive, local unlink cannot notify the peer, peer:%s, remote cluster_id:%lu.",
                peer_key.c_str(), cluster.remote_cluster_id);
      }
    } else {
      // Server/Prompt-side unlink or post-fault local entity cleanup: close any tracked inbound control
      // connection and destroy the local entity without sending unauthenticated short-connection requests.
      const bool closed_server_conn = CloseServerControlConnection(cluster.remote_cluster_id);
      const bool has_local_entity =
          (comm_entity_manager_ != nullptr) &&
          (comm_entity_manager_->GetEntityByRemoteClusterId(cluster.remote_cluster_id) != nullptr);
      LLM_CHK_BOOL_RET_STATUS(closed_server_conn || has_local_entity, ge::LLM_UNLINK_FAILED,
                              "No active control connection for unlink, peer:%s, remote cluster_id:%lu.",
                              peer_key.c_str(), cluster.remote_cluster_id);
      LLMLOGW(
          "No active client control connection for unlink, cleaning up local server entity, peer:%s, "
          "remote cluster_id:%lu, closed_server_conn:%d.",
          peer_key.c_str(), cluster.remote_cluster_id, static_cast<int32_t>(closed_server_conn));
    }
  }
  LLMDisconnectInfo peer_disconnect_info = {};
  peer_disconnect_info.cluster_id = cluster.remote_cluster_id;
  peer_disconnect_info.timeout = timeout;

  auto ret = DisconnectInfoProcess(peer_disconnect_info);
  if (peer_notified) {
    LLMLinkStatus status{};
    LLM_CHK_STATUS_RET(RecvMsg(connection, LinkMsgType::kStatus, status, timeout), "Failed to recv status msg");
    LLM_CHK_STATUS_RET(status.error_code, "Failed to check peer process ret status, error code[%u], err msg[%s]",
                       status.error_code, status.error_message.c_str());
  }
  LLM_CHK_STATUS_RET(ret, "Failed to unlink cluster:%lu", cluster.remote_cluster_id);
  if (client_notify_failed) {
    LLMLOGE(ge::LLM_UNLINK_FAILED,
            "Local entity was removed but the peer was not notified. Force-unlink the remote cluster if it is still "
            "alive, local cluster_id:%lu, remote cluster_id:%lu.",
            cluster_id_, cluster.remote_cluster_id);
    return ge::LLM_UNLINK_FAILED;
  }
  LLMLOGI("Unlink cluster success, local cluster_id:%lu, remote cluster_id:%lu, force_flag:%d", cluster_id_,
          cluster.remote_cluster_id, force_flag);
  return ge::SUCCESS;
}

size_t LinkMsgHandler::GetLinkSize() const {
  return comm_entity_manager_->GetEntitySize();
}

void LinkMsgHandler::SetMemHandlesCallback(GetMemHandles callback) {
  mem_handles_callback_ = callback;
}
}  // namespace llm
