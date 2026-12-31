/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "cs/hixl_cs.h"
#include "cs/hixl_cs_inner.h"
#include "hixl/hixl_types.h"
#include "common/hixl_log.h"
#include "common/ctrl_msg.h"
#include "common/hixl_checker.h"
#include "common/scope_guard.h"
#include "common/tls/tls_manager.h"
#include "cs/hixl_cs_server.h"
#include "cs/hixl_cs_client.h"
#include <mutex>
#include <unordered_set>

namespace {
constexpr uint32_t kMinClientPort = 1U;
constexpr uint32_t kMaxPort = 65535U;

template <typename T>
class HandleRegistry {
 public:
  static void Register(T *handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    handles_.insert(handle);
  }

  static bool TryUnregister(T *handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    return handles_.erase(handle) > 0;
  }

 private:
  static std::mutex mutex_;
  static std::unordered_set<T *> handles_;
};

template <typename T>
std::mutex HandleRegistry<T>::mutex_;

template <typename T>
std::unordered_set<T *> HandleRegistry<T>::handles_;

using ServerRegistry = HandleRegistry<hixl::HixlCSServer>;
using ClientRegistry = HandleRegistry<hixl::HixlCSClient>;

}  // namespace

HixlStatus HixlCSServerCreate(const HixlServerDesc *server_desc, const HixlServerConfig *config,
                              HixlServerHandle *server_handle) {
  HIXL_CHECK_NOTNULL(server_handle);
  *server_handle = nullptr;
  HIXL_CHECK_NOTNULL(server_desc);
  HIXL_CHECK_NOTNULL(server_desc->server_ip);
  HIXL_CHECK_NOTNULL(config);
  HIXL_CHK_BOOL_RET_STATUS(server_desc->server_port <= kMaxPort, HIXL_PARAM_INVALID,
                           "[HixlCSServerCreate] server_port out of range: %u, must be in [0, %u]",
                           server_desc->server_port, kMaxPort);
  if (server_desc->endpoint_list_num > 0U) {
    HIXL_CHECK_NOTNULL(server_desc->endpoint_list);
  }
  for (uint32_t i = 0U; i < server_desc->endpoint_list_num; ++i) {
    const EndpointDesc &endpoint = server_desc->endpoint_list[i];
    HIXL_CHK_BOOL_RET_STATUS(
        endpoint.protocol != COMM_PROTOCOL_UB_MEM || endpoint.loc.locType == ENDPOINT_LOC_TYPE_DEVICE,
        HIXL_PARAM_INVALID,
        "[HixlCSServerCreate] UB_MEM endpoint must be DEVICE, endpoint index:%u, locType:%d, expected:%d", i,
        static_cast<int32_t>(endpoint.loc.locType), static_cast<int32_t>(ENDPOINT_LOC_TYPE_DEVICE));
  }
  hixl::GlobalConfig global_config;
  HIXL_CHK_STATUS_RET(hixl::GlobalConfig::Parse(config->global_resource_config, global_config,
                                                hixl::GlobalConfig::ParseTarget::kServer),
                      "Failed to parse hixl cs server global_resource_config");
  const hixl::Status tls_ret = hixl::TlsManager::GetInstance().InitializeOrRetain(global_config.TlsCfg());
  global_config.WipeTlsKey();
  HIXL_CHK_STATUS_RET(tls_ret, "Failed to initialize TLS from hixl cs server global_resource_config");
  HIXL_DISMISSABLE_GUARD(tls_guard, ([]() { hixl::TlsManager::GetInstance().Finalize(); }));
  auto server = new (std::nothrow) hixl::HixlCSServer(server_desc->server_ip, server_desc->server_port, global_config);
  HIXL_CHECK_NOTNULL(server);
  HIXL_DISMISSABLE_GUARD(rollback, ([server]() { delete server; }));
  HIXL_CHK_STATUS_RET(server->Initialize(server_desc->endpoint_list, server_desc->endpoint_list_num),
                      "Failed to init hixl cs server, ip:%s, port:%u", server_desc->server_ip,
                      server_desc->server_port);
  HIXL_DISMISS_GUARD(rollback);
  HIXL_DISMISS_GUARD(tls_guard);
  *server_handle = server;
  ServerRegistry::Register(server);
  HIXL_EVENT("[HixlCSServer] create server success, server_handle:%p", *server_handle);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSServerDestroy(HixlServerHandle server_handle) {
  HIXL_CHECK_NOTNULL(server_handle);
  if (!ServerRegistry::TryUnregister(static_cast<hixl::HixlCSServer *>(server_handle))) {
    HIXL_LOGE(HIXL_PARAM_INVALID, "[HixlCSServer] invalid server_handle:%p, not found in registry or already destroyed",
              server_handle);
    return HIXL_PARAM_INVALID;
  }
  auto server = static_cast<hixl::HixlCSServer *>(server_handle);
  HIXL_MAKE_GUARD(release, ([server]() {
                    delete server;
                    hixl::TlsManager::GetInstance().Finalize();
                  }));
  HIXL_CHK_STATUS_RET(server->Finalize(), "Failed to finalize hixl cs server, server_handle:%p", server_handle);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSServerRegMem(HixlServerHandle server_handle, const char *mem_tag, const CommMem *mem,
                              MemHandle *mem_handle) {
  HIXL_CHECK_NOTNULL(mem_handle);
  *mem_handle = nullptr;
  auto server = static_cast<hixl::HixlCSServer *>(server_handle);
  HIXL_CHECK_NOTNULL(server, "Please use handle generated by HixlCSServerCreate");
  HIXL_CHECK_NOTNULL(mem);
  MemHandle registered_handle = nullptr;
  HIXL_CHK_STATUS_RET(server->RegisterMem(mem_tag, mem, &registered_handle),
                      "Failed to register server mem, mem_tag:%s, mem_addr:%p, mem_size:%lu bytes",
                      (mem_tag != nullptr ? mem_tag : "(null)"), mem->addr, mem->size);
  *mem_handle = registered_handle;
  return HIXL_SUCCESS;
}

HixlStatus HixlCSServerUnregMem(HixlServerHandle server_handle, MemHandle mem_handle) {
  auto server = static_cast<hixl::HixlCSServer *>(server_handle);
  HIXL_CHECK_NOTNULL(server, "Please use handle generated by HixlCSServerCreate");
  HIXL_CHECK_NOTNULL(mem_handle);
  HIXL_CHK_STATUS_RET(server->DeregisterMem(mem_handle), "Failed to deregister server mem, mem_handle:%p", mem_handle);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSServerListen(HixlServerHandle server_handle, uint32_t backlog) {
  auto server = static_cast<hixl::HixlCSServer *>(server_handle);
  HIXL_CHECK_NOTNULL(server, "Please use handle generated by HixlCSServerCreate");
  HIXL_CHK_STATUS_RET(server->Listen(backlog), "Failed to start server listen, backlog:%u", backlog);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientCreate(const HixlClientDesc *client_desc, const HixlClientConfig *config,
                              HixlClientHandle *client_handle) {
  HIXL_CHECK_NOTNULL(client_handle);
  *client_handle = nullptr;
  HIXL_CHECK_NOTNULL(client_desc);
  HIXL_CHECK_NOTNULL(client_desc->server_ip);
  HIXL_CHECK_NOTNULL(client_desc->local_endpoint);
  HIXL_CHECK_NOTNULL(client_desc->remote_endpoint);
  HIXL_CHECK_NOTNULL(config);
  HIXL_CHK_BOOL_RET_STATUS(client_desc->server_port >= kMinClientPort && client_desc->server_port <= kMaxPort,
                           HIXL_PARAM_INVALID, "[HixlCSClientCreate] server_port out of range: %u, must be in [%u, %u]",
                           client_desc->server_port, kMinClientPort, kMaxPort);
  const EndpointDesc &local_endpoint = *client_desc->local_endpoint;
  HIXL_CHK_BOOL_RET_STATUS(
      local_endpoint.protocol != COMM_PROTOCOL_UB_MEM || local_endpoint.loc.locType == ENDPOINT_LOC_TYPE_DEVICE,
      HIXL_PARAM_INVALID, "[HixlCSClientCreate] UB_MEM local endpoint must be DEVICE, locType:%d, expected:%d",
      static_cast<int32_t>(local_endpoint.loc.locType), static_cast<int32_t>(ENDPOINT_LOC_TYPE_DEVICE));
  const EndpointDesc &remote_endpoint = *client_desc->remote_endpoint;
  HIXL_CHK_BOOL_RET_STATUS(
      remote_endpoint.protocol != COMM_PROTOCOL_UB_MEM || remote_endpoint.loc.locType == ENDPOINT_LOC_TYPE_DEVICE,
      HIXL_PARAM_INVALID, "[HixlCSClientCreate] UB_MEM remote endpoint must be DEVICE, locType:%d, expected:%d",
      static_cast<int32_t>(remote_endpoint.loc.locType), static_cast<int32_t>(ENDPOINT_LOC_TYPE_DEVICE));
  auto *client = new (std::nothrow) hixl::HixlCSClient();
  HIXL_CHECK_NOTNULL(client);
  HIXL_DISMISSABLE_GUARD(rollback, ([client]() { delete client; }));
  HIXL_CHK_STATUS_RET(client->Create(client_desc, config),
                      "Failed to create hixl cs client, "
                      "server_ip:%s, server_port:%u",
                      client_desc->server_ip, client_desc->server_port);
  *client_handle = static_cast<HixlClientHandle>(client);
  HIXL_DISMISS_GUARD(rollback);
  ClientRegistry::Register(client);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientRegMem(HixlClientHandle client_handle, const char *mem_tag, const CommMem *mem,
                              MemHandle *mem_handle) {
  HIXL_CHECK_NOTNULL(mem_handle);
  *mem_handle = nullptr;
  HIXL_CHECK_NOTNULL(client_handle);
  HIXL_CHECK_NOTNULL(mem);
  auto client = static_cast<hixl::HixlCSClient *>(client_handle);
  MemHandle registered_handle = nullptr;
  HIXL_CHK_STATUS_RET(client->RegMem(mem_tag, mem, &registered_handle),
                      "HixlCSClientRegMem failed, client_handle is %p, mem_tag: %s, mem_addr: %p, mem_size: %lu bytes.",
                      client_handle, (mem_tag != nullptr ? mem_tag : "(null)"), mem->addr, mem->size);
  *mem_handle = registered_handle;
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientUnregMem(HixlClientHandle client_handle, MemHandle mem_handle) {
  HIXL_CHECK_NOTNULL(client_handle);
  HIXL_CHECK_NOTNULL(mem_handle);
  auto client = static_cast<hixl::HixlCSClient *>(client_handle);
  HIXL_CHK_STATUS_RET(client->UnregMem(mem_handle), "HixlCSClientUnregMem failed, client_handle is %p, mem_handle:%p.",
                      client_handle, mem_handle);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientBatchPutAsync(HixlClientHandle client_handle, uint32_t list_num,
                                     const HixlOneSideOpDesc *desc_list, CompleteHandle *complete_handle) {
  HIXL_CHECK_NOTNULL(client_handle);
  if (list_num > 0) {
    HIXL_CHECK_NOTNULL(desc_list);
  } else {
    HIXL_LOGE(HIXL_PARAM_INVALID,
              "[HixlCSClientBatchPutAsync] invalid list_num:%u, must be greater than 0, client_handle is %p", list_num,
              client_handle);
    return HIXL_PARAM_INVALID;
  }
  HIXL_CHECK_NOTNULL(complete_handle);
  auto client = static_cast<hixl::HixlCSClient *>(client_handle);
  void *raw_handle = nullptr;
  const auto ret = client->BatchPutAsync(desc_list, list_num, &raw_handle);
  if (raw_handle != nullptr) {
    *complete_handle = raw_handle;
    HIXL_LOGD("HixlCSClientBatchPutAsync complete_handle create, complete_handle is %p.", raw_handle);
  }
  if (hixl::IsCallerTransferResult(ret)) {
    return ret;  // A full pool or an unsupported direction is returned to the caller.
  }
  HIXL_CHK_STATUS_RET(ret, "HixlCSClientBatchPutAsync failed, client_handle is %p, list_num:%u", client_handle,
                      list_num);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientBatchGetAsync(HixlClientHandle client_handle, uint32_t list_num,
                                     const HixlOneSideOpDesc *desc_list, CompleteHandle *complete_handle) {
  HIXL_CHECK_NOTNULL(client_handle);
  if (list_num > 0) {
    HIXL_CHECK_NOTNULL(desc_list);
  } else {
    HIXL_LOGE(HIXL_PARAM_INVALID,
              "[HixlCSClientBatchGetAsync] invalid list_num:%u, must be greater than 0, client_handle is %p", list_num,
              client_handle);
    return HIXL_PARAM_INVALID;
  }
  HIXL_CHECK_NOTNULL(complete_handle);
  auto client = static_cast<hixl::HixlCSClient *>(client_handle);
  void *raw_handle = nullptr;
  const auto ret = client->BatchGetAsync(desc_list, list_num, &raw_handle);
  if (raw_handle != nullptr) {
    *complete_handle = raw_handle;
    HIXL_LOGD("HixlCSClientBatchGetAsync complete_handle create, complete_handle is %p.", raw_handle);
  }
  if (hixl::IsCallerTransferResult(ret)) {
    return ret;  // A full pool or an unsupported direction is returned to the caller.
  }
  HIXL_CHK_STATUS_RET(ret, "HixlCSClientBatchGetAsync failed, client_handle is %p, list_num:%u", client_handle,
                      list_num);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientBatchPutSync(HixlClientHandle client_handle, uint32_t list_num,
                                    const HixlOneSideOpDesc *desc_list, uint32_t timeout_ms) {
  HIXL_CHECK_NOTNULL(client_handle);
  if (list_num > 0) {
    HIXL_CHECK_NOTNULL(desc_list);
  } else {
    HIXL_LOGE(HIXL_PARAM_INVALID,
              "[HixlCSClientBatchPutSync] invalid list_num:%u, must be greater than 0, client_handle is %p", list_num,
              client_handle);
    return HIXL_PARAM_INVALID;
  }
  auto client = static_cast<hixl::HixlCSClient *>(client_handle);
  const hixl::Status put_ret = client->BatchPutSync(desc_list, list_num, timeout_ms);
  if (hixl::IsCallerTransferResult(put_ret)) {
    return put_ret;  // A full pool or an unsupported direction is returned to the caller.
  }
  HIXL_CHK_STATUS_RET(put_ret, "HixlCSClientBatchPutSync failed, client_handle is %p, list_num:%u", client_handle,
                      list_num);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientBatchGetSync(HixlClientHandle client_handle, uint32_t list_num,
                                    const HixlOneSideOpDesc *desc_list, uint32_t timeout_ms) {
  HIXL_CHECK_NOTNULL(client_handle);
  if (list_num > 0) {
    HIXL_CHECK_NOTNULL(desc_list);
  } else {
    HIXL_LOGE(HIXL_PARAM_INVALID,
              "[HixlCSClientBatchGetSync] invalid list_num:%u, must be greater than 0, client_handle is %p", list_num,
              client_handle);
    return HIXL_PARAM_INVALID;
  }
  auto client = static_cast<hixl::HixlCSClient *>(client_handle);
  const hixl::Status get_ret = client->BatchGetSync(desc_list, list_num, timeout_ms);
  if (hixl::IsCallerTransferResult(get_ret)) {
    return get_ret;  // A full pool or an unsupported direction is returned to the caller.
  }
  HIXL_CHK_STATUS_RET(get_ret, "HixlCSClientBatchGetSync failed, client_handle is %p, list_num:%u", client_handle,
                      list_num);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientQueryCompleteStatus(HixlClientHandle client_handle, CompleteHandle complete_handle,
                                           HixlCompleteStatus *complete_status) {
  HIXL_CHECK_NOTNULL(client_handle);
  HIXL_CHECK_NOTNULL(complete_handle);
  HIXL_CHECK_NOTNULL(complete_status);
  auto client = static_cast<hixl::HixlCSClient *>(client_handle);
  HIXL_CHK_STATUS_RET(client->QueryCompleteStatus(complete_handle, complete_status),
                      "HixlCSClientQueryCompleteStatus failed, client_handle is %p.", client_handle);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientConnect(HixlClientHandle client_handle, uint32_t timeout_ms) {
  HIXL_CHECK_NOTNULL(client_handle);
  auto *client = static_cast<hixl::HixlCSClient *>(client_handle);
  HIXL_CHECK_NOTNULL(client);
  hixl::Status ret = client->Connect(timeout_ms);
  if (ret == hixl::ALREADY_CONNECTED) {
    HIXL_LOGW("[HixlCSClientConnect] Already connected, client_handle is %p", client_handle);
    return HIXL_SUCCESS;
  }
  HIXL_CHK_STATUS_RET(ret, "HixlCSClientConnect failed, client_handle is %p, timeout:%u ms", client_handle, timeout_ms);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientGetRemoteMem(HixlClientHandle client_handle, CommMem **remote_mem_list, char ***mem_tag_list,
                                    uint32_t *list_num, uint32_t timeout_ms) {
  HIXL_CHECK_NOTNULL(client_handle);
  auto *client = static_cast<hixl::HixlCSClient *>(client_handle);
  HIXL_CHECK_NOTNULL(client);
  HIXL_CHK_STATUS_RET(client->GetRemoteMem(remote_mem_list, mem_tag_list, list_num, timeout_ms),
                      "HixlCSClientGetRemoteMem failed, client_handle is %p, timeout:%u ms", client_handle, timeout_ms);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientDestroy(HixlClientHandle client_handle) {
  HIXL_CHECK_NOTNULL(client_handle);
  if (!ClientRegistry::TryUnregister(static_cast<hixl::HixlCSClient *>(client_handle))) {
    HIXL_LOGE(HIXL_PARAM_INVALID, "[HixlCSClient] invalid client_handle:%p, not found in registry or already destroyed",
              client_handle);
    return HIXL_PARAM_INVALID;
  }
  auto *client = static_cast<hixl::HixlCSClient *>(client_handle);
  HIXL_MAKE_GUARD(release, ([client]() { delete client; }));
  HIXL_CHK_STATUS_RET(client->Destroy(), "HixlCSClientDestroy failed, client_handle is %p.", client_handle);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSServerGetListenPort(HixlServerHandle server_handle, uint32_t *port) {
  auto server = static_cast<hixl::HixlCSServer *>(server_handle);
  HIXL_CHECK_NOTNULL(server, "Please use handle generated by HixlCSServerCreate");
  HIXL_CHECK_NOTNULL(port);
  HIXL_CHK_STATUS_RET(server->GetListenPort(*port), "Failed to get server listen port, server_handle:%p",
                      server_handle);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSClientDisconnect(HixlClientHandle client_handle) {
  auto client = static_cast<hixl::HixlCSClient *>(client_handle);
  HIXL_CHECK_NOTNULL(client, "Please use handle generated by HixlCSClientCreate");
  HIXL_CHK_STATUS_RET(client->Disconnect(), "HixlCSClientDisconnect failed, client_handle is %p.", client_handle);
  return HIXL_SUCCESS;
}
namespace hixl {
HixlStatus HixlCSClientImportRemoteMem(HixlClientHandle client_handle, const std::string &mem_json) {
  auto client = static_cast<HixlCSClient *>(client_handle);
  HIXL_CHECK_NOTNULL(client, "Please use handle generated by HixlCSClientCreate");
  HIXL_CHK_STATUS_RET(client->ImportRemoteMem(mem_json), "Failed to import remote mem, client_handle:%p",
                      client_handle);
  return HIXL_SUCCESS;
}

HixlStatus HixlCSServerExportMem(HixlServerHandle server_handle, const std::vector<MemHandle> &handles,
                                 std::string &mem_json) {
  auto server = static_cast<HixlCSServer *>(server_handle);
  HIXL_CHECK_NOTNULL(server, "Please use handle generated by HixlCSServerCreate");
  HIXL_CHK_STATUS_RET(server->ExportRemoteMem(handles, mem_json), "Failed to export remote mem, count:%zu",
                      handles.size());
  return HIXL_SUCCESS;
}

HixlStatus HixlCSServerRegProc(HixlServerHandle server_handle, CtrlMsgType msg_type, MsgProcessor proc) {
  auto server = static_cast<HixlCSServer *>(server_handle);
  HIXL_CHECK_NOTNULL(server, "Please use handle generated by HixlCSServerCreate");
  HIXL_CHK_STATUS_RET(server->RegProc(msg_type, proc), "Failed to reg proc, msg_type:%d",
                      static_cast<int32_t>(msg_type));
  return HIXL_SUCCESS;
}
}  // namespace hixl
