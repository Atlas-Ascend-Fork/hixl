/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/session/hixl_server.h"

#include <limits>

#include "utils/extern_math_util.h"

#include "cs/hixl_cs_inner.h"
#include "nlohmann/json.hpp"
#include "common/hixl_checker.h"
#include "common/ctrl_msg.h"
#include "common/ctrl_msg_plugin.h"
#include "engine/endpoint_generator/endpoint_generator.h"
#include "engine/hixl_options.h"
#include "common/hixl_inner_types.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"

namespace hixl {
namespace {
constexpr uint32_t kDefaultBackLog = 1024U;
constexpr size_t kMaxNotifyJsonLen = 16U * 1024U;
constexpr size_t kMaxNotifyJsonDepth = 16U;

bool ValidateJsonNestingDepth(const char *msg, uint64_t msg_len, size_t max_depth, size_t &actual_depth) {
  size_t depth = 0U;
  actual_depth = 0U;
  bool in_string = false;
  bool escaped = false;
  for (uint64_t i = 0U; i < msg_len; ++i) {
    const char ch = msg[i];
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

Status SerializeMemInfoList(const std::vector<MemInfo> &list, std::string &msg_str) {
  nlohmann::json j = nlohmann::json::array();
  try {
    for (const auto &mi : list) {
      nlohmann::json item;
      item["type"] = mi.type;
      item["addr"] = mi.addr;
      item["size"] = mi.size;
      j.push_back(item);
    }
    msg_str = j.dump();
  } catch (const nlohmann::json::exception &e) {
    HIXL_LOGE(PARAM_INVALID, "Failed to dump mem info list, exception:%s", e.what());
    return PARAM_INVALID;
  }
  return SUCCESS;
}

Status SendResponseMsg(const CtrlMsgPluginPtr &connection, CtrlMsgType msg_type, const std::string &msg_str,
                       const char *desc) {
  CtrlMsgHeader header{};
  header.magic = kMagicNumber;
  header.body_size = static_cast<uint64_t>(sizeof(CtrlMsgType) + msg_str.size());
  HIXL_CHK_STATUS_RET(connection->Send(&header, static_cast<uint64_t>(sizeof(header))),
                      "Failed to send %s header, connection:%s", desc, connection->Desc().c_str());
  HIXL_CHK_STATUS_RET(connection->Send(&msg_type, static_cast<uint64_t>(sizeof(msg_type))),
                      "Failed to send %s msg_type, connection:%s", desc, connection->Desc().c_str());
  HIXL_CHK_STATUS_RET(connection->Send(msg_str.c_str(), static_cast<uint64_t>(msg_str.size())),
                      "Failed to send %s body, body_size:%zu bytes, connection:%s", desc, msg_str.size(),
                      connection->Desc().c_str());
  return SUCCESS;
}

Status ParseNotifyMsg(const char *msg, uint64_t msg_len, NotifyMsg &notify_msg) {
  HIXL_CHK_BOOL_RET_STATUS(msg != nullptr, PARAM_INVALID, "Invalid NotifyMsg json buffer: msg is nullptr");
  HIXL_CHK_BOOL_RET_STATUS(msg_len > 0U && msg_len <= kMaxNotifyJsonLen, PARAM_INVALID,
                           "Invalid NotifyMsg json length:%" PRIu64 " bytes, expected in (0, %zu] bytes", msg_len,
                           kMaxNotifyJsonLen);
  size_t actual_depth = 0U;
  HIXL_CHK_BOOL_RET_STATUS(ValidateJsonNestingDepth(msg, msg_len, kMaxNotifyJsonDepth, actual_depth), PARAM_INVALID,
                           "NotifyMsg json nesting depth:%zu exceeds max:%zu", actual_depth, kMaxNotifyJsonDepth);
  try {
    auto j = nlohmann::json::parse(msg, msg + msg_len);
    HIXL_CHK_BOOL_RET_STATUS(j.is_object(), PARAM_INVALID, "NotifyMsg json root must be an object, actual type:%s",
                             j.type_name());
    j.at("name").get_to(notify_msg.name);
    j.at("notify_msg").get_to(notify_msg.notify_msg);
  } catch (const nlohmann::json::exception &e) {
    HIXL_LOGE(PARAM_INVALID, "Failed to parse NotifyMsg, exception:%s", e.what());
    return PARAM_INVALID;
  }
  return SUCCESS;
}

std::string SerializeNotifyAck(Status result) {
  nlohmann::json j{{"result", result}};
  return j.dump();
}

struct NotifyEnqueueRecord {
  bool enqueued = false;
  uint64_t seq = 0U;
};

Status EnqueueNotify(std::vector<NotifyDesc> &queue, std::mutex &mutex, uint64_t &enqueue_seq,
                     const NotifyMsg &notify_msg, NotifyEnqueueRecord &record) {
  record = {};
  std::lock_guard<std::mutex> lock(mutex);
  if (queue.size() >= kMaxNotifyQueueSize) {
    HIXL_LOGE(RESOURCE_EXHAUSTED, "Notify queue is full, size:%zu, max:%zu", queue.size(), kMaxNotifyQueueSize);
    return RESOURCE_EXHAUSTED;
  }
  if (notify_msg.name.size() > kMaxNotifyNameLen) {
    HIXL_LOGE(PARAM_INVALID, "Notify name length invalid, size:%zu, max:%zu", notify_msg.name.size(),
              kMaxNotifyNameLen);
    return PARAM_INVALID;
  }
  if (notify_msg.notify_msg.size() > kMaxNotifyMsgLen) {
    HIXL_LOGE(PARAM_INVALID, "Notify message too long, size:%zu, max:%zu", notify_msg.notify_msg.size(),
              kMaxNotifyMsgLen);
    return PARAM_INVALID;
  }
  NotifyDesc notify_desc;
  notify_desc.name = AscendString(notify_msg.name.c_str());
  notify_desc.notify_msg = AscendString(notify_msg.notify_msg.c_str());
  queue.push_back(notify_desc);
  record.enqueued = true;
  record.seq = ++enqueue_seq;
  return SUCCESS;
}

void RollbackNotify(std::vector<NotifyDesc> &queue, std::mutex &mutex, uint64_t &enqueue_seq,
                    const NotifyEnqueueRecord &record) {
  if (!record.enqueued) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex);
  if (enqueue_seq != record.seq) {
    HIXL_LOGW("Skip notify rollback because a later notify was enqueued, seq:%" PRIu64 ", current:%" PRIu64 ".",
              record.seq, enqueue_seq);
    return;
  }
  if (queue.empty()) {
    HIXL_LOGW("Skip notify rollback because the queue was already drained, seq:%" PRIu64 ".", record.seq);
    return;
  }
  queue.pop_back();
}

Status SendNotifyAck(const CtrlMsgPluginPtr &connection, Status result) {
  std::string ack_str;
  try {
    ack_str = SerializeNotifyAck(result);
  } catch (const nlohmann::json::exception &e) {
    HIXL_LOGE(FAILED, "Failed to serialize NotifyAck, exception:%s", e.what());
    return FAILED;
  }
  CtrlMsgHeader header{};
  header.magic = kMagicNumber;
  header.body_size = static_cast<uint64_t>(sizeof(CtrlMsgType) + ack_str.size());
  CtrlMsgType msg_type = CtrlMsgType::kNotifyAck;
  HIXL_CHK_STATUS_RET(connection->Send(&header, static_cast<uint64_t>(sizeof(header))),
                      "Failed to send NotifyAck header, connection:%s", connection->Desc().c_str());
  HIXL_CHK_STATUS_RET(connection->Send(&msg_type, static_cast<uint64_t>(sizeof(msg_type))),
                      "Failed to send NotifyAck msg_type, connection:%s", connection->Desc().c_str());
  HIXL_CHK_STATUS_RET(connection->Send(ack_str.c_str(), static_cast<uint64_t>(ack_str.size())),
                      "Failed to send NotifyAck body, body_size:%zu bytes, connection:%s", ack_str.size(),
                      connection->Desc().c_str());
  return SUCCESS;
}
Status BuildRegisterAddrInfo(const MemDesc &mem, MemType type, AddrInfo &cur_info) {
  HIXL_CHK_BOOL_RET_STATUS(type == MemType::MEM_HOST || type == MemType::MEM_DEVICE, PARAM_INVALID,
                           "Invalid mem type:%d in RegisterMem, expect MEM_HOST(%d) or MEM_DEVICE(%d), "
                           "addr:0x%lx, len:%zu bytes.",
                           static_cast<int32_t>(type), static_cast<int32_t>(MemType::MEM_HOST),
                           static_cast<int32_t>(MemType::MEM_DEVICE), mem.addr, mem.len);
  cur_info.start_addr = mem.addr;
  HIXL_CHK_BOOL_RET_STATUS(!ge::AddOverflow(mem.addr, mem.len, cur_info.end_addr), PARAM_INVALID,
                           "Address overflow in RegisterMem, addr:0x%lx, len:%zu bytes, "
                           "expected addr + len <= 0x%lx bytes.",
                           mem.addr, mem.len, std::numeric_limits<uintptr_t>::max());
  cur_info.mem_type = type;
  cur_info.local_only = mem.local_only;
  return SUCCESS;
}
}  // namespace

Status HixlServer::Initialize(const std::string &ip, int32_t port,
                              const std::vector<EndpointConfig> &data_endpoint_config_list,
                              const GlobalResourceConfig &global_config, bool listen) {
  data_endpoint_config_list_ = data_endpoint_config_list;
  std::vector<EndpointDesc> data_end_point_list;
  for (const auto &it : data_endpoint_config_list) {
    EndpointDesc end_point_info{};
    HIXL_CHK_STATUS_RET(EndpointGenerator::ConvertToEndpointDesc(it, end_point_info),
                        "Failed to convert endpoint config to endpoint info.");
    data_end_point_list.emplace_back(end_point_info);
  }
  const EndpointDesc *endpoints = data_end_point_list.data();
  if (port < 0) {
    port = 0;
  }
  HixlServerConfig config{};
  const std::string global_resource_config = SerializeGlobalResourceConfigForServer(global_config);
  if (!global_resource_config.empty()) {
    config.global_resource_config = global_resource_config.c_str();
  }
  HixlServerDesc server_desc{};
  server_desc.server_ip = ip.c_str();
  server_desc.server_port = static_cast<uint32_t>(port);
  server_desc.endpoint_list = endpoints;
  server_desc.endpoint_list_num = static_cast<uint32_t>(data_endpoint_config_list.size());
  HIXL_CHK_STATUS_RET(HixlCSServerCreate(&server_desc, &config, &server_handle_),
                      "Failed to create hixl server, ip:%s, port:%d, endpoint_count:%u.", ip.c_str(), port,
                      server_desc.endpoint_list_num);
  HIXL_DISMISSABLE_GUARD(fail_guard, ([this]() {
                           if (server_handle_ != nullptr) {
                             (void)HixlCSServerDestroy(server_handle_);
                             server_handle_ = nullptr;
                           }
                         }));
  if (port > 0 || listen) {
    HIXL_CHK_STATUS_RET(RegisterProcessors(), "Failed to register processors.");
  }
  HIXL_DISMISS_GUARD(fail_guard);
  return SUCCESS;
}

Status HixlServer::ExportRemoteMem(const std::vector<MemHandle> &handles, std::string &mem_json) const {
  HIXL_CHK_STATUS_RET(HixlCSServerExportMem(server_handle_, handles, mem_json),
                      "Failed to export remote mem, count:%zu", handles.size());
  return SUCCESS;
}

Status HixlServer::GetListenPort(uint32_t &port) const {
  HIXL_CHECK_NOTNULL(server_handle_, "HixlServer is not created");
  HIXL_CHK_STATUS_RET(HixlCSServerGetListenPort(server_handle_, &port), "Failed to get server listen port");
  return SUCCESS;
}

Status HixlServer::RegisterMem(const MemDesc &mem, MemType type, MemHandle &mem_handle) {
  AddrInfo cur_info{};
  const Status info_ret = BuildRegisterAddrInfo(mem, type, cur_info);
  if (info_ret != SUCCESS) {
    return info_ret;
  }
  std::lock_guard<std::mutex> lk(mtx_);
  HIXL_CHECK_NOTNULL(server_handle_, "Failed to register mem, server is not created, addr:0x%lx, len:%zu bytes",
                     mem.addr, mem.len);

  bool is_duplicate = false;
  MemHandle existing_handle = nullptr;
  HIXL_CHK_STATUS_RET(CheckAddrOverlap(cur_info, handle_to_addr_, is_duplicate, existing_handle),
                      "Failed to check address overlap.");
  if (is_duplicate) {
    // A duplicated range must keep the same local_only to avoid inconsistent remote visibility.
    const AddrInfo &existing = handle_to_addr_.at(existing_handle);
    HIXL_CHK_BOOL_RET_STATUS(existing.local_only == cur_info.local_only, PARAM_INVALID,
                             "Mem is already registered with a different local_only, addr:0x%lx, "
                             "len:%zu bytes, registered:%d, requested:%d.",
                             mem.addr, mem.len, static_cast<int32_t>(existing.local_only),
                             static_cast<int32_t>(cur_info.local_only));
    mem_handle = existing_handle;
    HIXL_LOGI("Memory already registered, returning existing handle:%p", mem_handle);
    return SUCCESS;
  }

  if (cur_info.local_only) {
    // local_only=true: skip server-side registration (no retain/export) and only keep the
    // bookkeeping so Unreg and duplicate detection still work. The memory stays local-only.
    mem_handle = reinterpret_cast<MemHandle>(mem.addr);
    handle_to_addr_[mem_handle] = cur_info;
    HIXL_LOGI("Memory registered as local-only, returning handle:%p", mem_handle);
    return SUCCESS;
  }

  CommMem hccl_mem{};
  hccl_mem.type = (type == MemType::MEM_DEVICE) ? COMM_MEM_TYPE_DEVICE : COMM_MEM_TYPE_HOST;
  hccl_mem.addr = reinterpret_cast<void *>(mem.addr);
  hccl_mem.size = mem.len;
  HIXL_CHK_STATUS_RET(HixlCSServerRegMem(server_handle_, nullptr, &hccl_mem, &mem_handle),
                      "Failed to register mem, addr:0x%lx, size:%zu bytes, type:%d.", mem.addr, mem.len,
                      static_cast<int32_t>(type));
  handle_to_addr_[mem_handle] = cur_info;
  return SUCCESS;
}

Status HixlServer::DeregisterMem(MemHandle mem_handle) {
  // 判断mem_handle是否存在
  std::lock_guard<std::mutex> lk(mtx_);
  HIXL_CHECK_NOTNULL(server_handle_, "Failed to deregister mem, server is not created, mem_handle:%p", mem_handle);
  auto it = handle_to_addr_.find(mem_handle);
  if (it == handle_to_addr_.end()) {
    HIXL_LOGW("mem_handle:%p is not registered.", mem_handle);
    return SUCCESS;
  }
  if (!it->second.local_only) {
    HIXL_CHK_STATUS_RET(HixlCSServerUnregMem(server_handle_, mem_handle), "Failed to deregister mem, handle:%p.",
                        mem_handle);
  } else {
    HIXL_LOGI("Deregister local-only mem, handle:%p.", mem_handle);
  }
  handle_to_addr_.erase(it);
  return SUCCESS;
}

Status HixlServer::Finalize() {
  std::lock_guard<std::mutex> finalize_lk(finalize_mtx_);
  void *server_handle = nullptr;
  {
    std::lock_guard<std::mutex> lk(mtx_);
    if (server_handle_ == nullptr) {
      return SUCCESS;
    }
    server_handle = server_handle_;
    server_handle_ = nullptr;
    handle_to_addr_.clear();
  }
  // Release mtx_ before destroying the CS server so in-flight kGetMemInfoReq handlers running on
  // HixlCSServer's thread pool can acquire mtx_ and exit cleanly without AB-BA deadlock.
  // HixlCSServerDestroy stops the listener and drains msg_handler_ workers first, then tears down
  // channels and unregisters all registered memory in Endpoint::Finalize() with no concurrent RPCs.
  HIXL_CHK_STATUS_RET(HixlCSServerDestroy(server_handle), "Failed to destroy hixl server, server_handle:%p.",
                      server_handle);
  return SUCCESS;
}

Status HixlServer::RegisterCallbackProcessor(int32_t msg_type, CallbackProcessor processor) const {
  MsgProcessor callback = [this, processor, msg_type](const CtrlMsgPluginPtr &connection, const char *msg,
                                                      uint64_t msg_len) -> Status {
    bool keep_connection = false;
    HIXL_CHK_STATUS_RET(processor(connection, msg, msg_len, keep_connection),
                        "Failed to process msg, type:%d, msg_len:%" PRIu64 " bytes", msg_type, msg_len);
    return SUCCESS;
  };
  HIXL_CHK_STATUS_RET(HixlCSServerRegProc(server_handle_, static_cast<CtrlMsgType>(msg_type), callback),
                      "Failed to register callback processor, msg_type:%d", msg_type);
  return SUCCESS;
}

Status HixlServer::GetNotifies(std::vector<NotifyDesc> &notifies) {
  std::lock_guard<std::mutex> lock(notify_mutex_);
  HIXL_EVENT("HixlServer GetNotifies, count:%zu", notify_messages_.size());
  notifies = std::move(notify_messages_);
  return SUCCESS;
}

Status HixlServer::RegisterNotifyHandlers() {
  MsgProcessor notify_processor = [this](const CtrlMsgPluginPtr &connection, const char *msg,
                                         uint64_t msg_len) -> Status {
    return ProcessNotifyMsg(connection, msg, msg_len);
  };
  HIXL_CHK_STATUS_RET(HixlCSServerRegProc(server_handle_, CtrlMsgType::kNotify, notify_processor),
                      "Failed to register kNotify processor.");
  return SUCCESS;
}

Status HixlServer::ProcessNotifyMsg(const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len) {
  NotifyMsg notify_msg{};
  HIXL_CHK_STATUS_RET(ParseNotifyMsg(msg, msg_len, notify_msg), "Failed to parse NotifyMsg, msg_len:%" PRIu64 " bytes",
                      msg_len);
  NotifyEnqueueRecord record;
  const Status result = EnqueueNotify(notify_messages_, notify_mutex_, notify_enqueue_seq_, notify_msg, record);
  const Status send_ret = SendNotifyAck(connection, result);
  if (send_ret != SUCCESS) {
    RollbackNotify(notify_messages_, notify_mutex_, notify_enqueue_seq_, record);
    return send_ret;
  }
  if (result == SUCCESS) {
    HIXL_LOGI("Received NotifyMsg and sent NotifyAck");
  } else {
    HIXL_LOGI("Rejected NotifyMsg and sent NotifyAck, result:%u", result);
  }
  return result;
}

std::vector<MemInfo> HixlServer::GetRegisteredMemInfo() const {
  std::lock_guard<std::mutex> lk(mtx_);
  std::vector<MemInfo> result;
  for (const auto &kv : handle_to_addr_) {
    const auto &addr_info = kv.second;
    if (addr_info.local_only) {
      continue;
    }
    MemInfo mi{};
    mi.type = addr_info.mem_type;
    mi.addr = addr_info.start_addr;
    mi.size = addr_info.end_addr - addr_info.start_addr;
    result.push_back(mi);
  }
  return result;
}

Status HixlServer::RegisterProcessors() {
  MsgProcessor send_endpoint_cb = [this](const CtrlMsgPluginPtr &connection, const char *msg,
                                         uint64_t msg_len) -> Status {
    (void)msg;
    (void)msg_len;
    std::string msg_str;
    HIXL_CHK_STATUS_RET(EndpointGenerator::SerializeEndpointConfigList(data_endpoint_config_list_, msg_str),
                        "Failed to serialize endpoint config.");
    return SendResponseMsg(connection, CtrlMsgType::kGetEndpointInfoResp, msg_str, "endpoint info");
  };
  HIXL_CHK_STATUS_RET(HixlCSServerRegProc(server_handle_, CtrlMsgType::kGetEndpointInfoReq, send_endpoint_cb),
                      "Failed to register send endpoint info processor.");

  MsgProcessor send_mem_info_cb = [this](const CtrlMsgPluginPtr &connection, const char *msg,
                                         uint64_t msg_len) -> Status {
    (void)msg;
    (void)msg_len;
    std::string msg_str;
    HIXL_CHK_STATUS_RET(SerializeMemInfoList(GetRegisteredMemInfo(), msg_str), "Failed to serialize mem info list.");
    return SendResponseMsg(connection, CtrlMsgType::kGetMemInfoResp, msg_str, "mem info");
  };
  HIXL_CHK_STATUS_RET(HixlCSServerRegProc(server_handle_, CtrlMsgType::kGetMemInfoReq, send_mem_info_cb),
                      "Failed to register send mem info processor.");
  MsgProcessor heartbeat_cb = [](const CtrlMsgPluginPtr &connection, const char *msg, uint64_t msg_len) -> Status {
    (void)connection;
    (void)msg;
    (void)msg_len;
    return SUCCESS;
  };
  HIXL_CHK_STATUS_RET(HixlCSServerRegProc(server_handle_, CtrlMsgType::kHeartBeat, heartbeat_cb),
                      "Failed to register heartbeat processor.");
  HIXL_CHK_STATUS_RET(RegisterNotifyHandlers(), "Failed to register notify handlers.");
  HIXL_CHK_STATUS_RET(HixlCSServerListen(server_handle_, kDefaultBackLog), "HixlServer listen failed, backlog:%u.",
                      kDefaultBackLog);
  return SUCCESS;
}

}  // namespace hixl
