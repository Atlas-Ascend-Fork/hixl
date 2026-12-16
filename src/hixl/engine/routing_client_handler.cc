/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "engine/routing_client_handler.h"

#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "engine/client_handler_factory.h"

namespace hixl {
Status RoutingClientHandler::Create(const HandlerCreateArgs &args, const std::vector<RoutePlan> &plans,
                                    std::unique_ptr<IClientHandler> &out, const ExecutorFactory &factory) {
  out.reset();
  auto handler = MakeUnique<RoutingClientHandler>();
  HIXL_CHECK_NOTNULL(handler, "[RoutingClientHandler] create failed, local_engine:%s, remote_engine:%s",
                     args.local_engine.c_str(), args.remote_engine.c_str());
  handler->local_engine_ = args.local_engine;
  handler->remote_engine_ = args.remote_engine;
  const RouteGroupConfig config = ResolveRouteConfig(args.global_config.comm_resource_config);
  HIXL_CHK_STATUS_RET(RouteGroup::Build(plans, args, config, factory, handler->group_),
                      "[RoutingClientHandler] build route group failed, local_engine:%s, remote_engine:%s",
                      args.local_engine.c_str(), args.remote_engine.c_str());
  handler->router_ =
      MakeUnique<TransferRouter>(*handler->group_, args.timeout_ms, args.local_engine, args.remote_engine);
  if (handler->router_ == nullptr) {
    // The leaf executors only release their CS handles in Finalize; nothing else owns them yet.
    (void)handler->group_->FinalizeAll();
    HIXL_CHECK_NOTNULL(handler->router_,
                       "[RoutingClientHandler] create transfer router failed, local_engine:%s, remote_engine:%s",
                       args.local_engine.c_str(), args.remote_engine.c_str());
  }
  out = std::move(handler);
  return SUCCESS;
}

Status RoutingClientHandler::Connect(uint32_t timeout_ms) {
  if (is_connected_) {
    HIXL_LOGW("[RoutingClientHandler] already connected, local_engine:%s, remote_engine:%s", local_engine_.c_str(),
              remote_engine_.c_str());
    return ALREADY_CONNECTED;
  }
  const Status ret = group_->ConnectAll(timeout_ms);
  if (ret != SUCCESS) {
    // Nothing is usable as a whole: release whatever ConnectAll left behind so a retry starts clean.
    (void)group_->DisconnectAll();
    return ret;
  }
  is_connected_ = true;
  return SUCCESS;
}

Status RoutingClientHandler::Disconnect() {
  // Always sweep: a partly connected group must be releasable without a prior successful Connect.
  router_->ClearReqs();
  const Status ret = group_->DisconnectAll();
  is_connected_ = false;
  return ret;
}

Status RoutingClientHandler::RegisterMem(const MemHandleInfo &mem_info) {
  return group_->RegisterMemAll(mem_info);
}

Status RoutingClientHandler::DeregisterMem(MemHandle mem_handle) {
  return group_->DeregisterMemAll(mem_handle);
}

Status RoutingClientHandler::ImportRemoteMem(const std::string &mem_json, uint32_t timeout_ms) {
  return group_->ImportMemAll(mem_json, timeout_ms);
}

Status RoutingClientHandler::TransferAsync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                           TransferReq &req) {
  return router_->TransferAsync(op_descs, operation, req);
}

Status RoutingClientHandler::TransferSync(const std::vector<TransferOpDesc> &op_descs, TransferOp operation,
                                          uint32_t timeout_ms) {
  return router_->TransferSync(op_descs, operation, timeout_ms);
}

Status RoutingClientHandler::GetTransferStatus(const TransferReq &req, TransferStatus &status) {
  return router_->GetTransferStatus(req, status);
}

Status RoutingClientHandler::RecoverRoutes() {
  if (!is_connected_ || !group_->Config().failover_enable) {
    return SUCCESS;
  }
  (void)group_->RecoverDueRoutes();
  return SUCCESS;
}

Status RoutingClientHandler::Finalize() {
  router_->ClearReqs();
  const Status ret = group_->FinalizeAll();
  is_connected_ = false;
  return ret;
}

void RoutingClientHandler::Dump(const char *reason, DumpLogLevel level) const {
  group_->DumpAll(reason, level);
}
}  // namespace hixl
