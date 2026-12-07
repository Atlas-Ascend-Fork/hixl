/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_CS_HIXL_CS_INNER_H_
#define CANN_HIXL_SRC_HIXL_CS_HIXL_CS_INNER_H_

#include <cstdint>

#include "cs/hixl_cs.h"
#include "common/ctrl_msg.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 断开client的传输通道，保留client实例，之后可重新调用HixlCSClientConnect建链
 * @param [in] client_handle 客户端句柄
 * @return 成功:HIXL_SUCCESS, 失败:其它.
 */
HixlStatus HixlCSClientDisconnect(HixlClientHandle client_handle);

/**
 * @brief 获取server当前的侦听端口
 * @param [in] server_handle 创建server返回的handle
 * @param [out] port 侦听端口；未启动监听时为0
 * @return 成功:HIXL_SUCCESS, 失败:其它.
 */
HixlStatus HixlCSServerGetListenPort(HixlServerHandle server_handle, uint32_t *port);

#ifdef __cplusplus
}
#endif

namespace hixl {

/**
 * @brief 注册server的控制消息处理函数
 * @param [in] server_handle 创建server返回的handle
 * @param [in] msg_type 需要注册的消息类型
 * @param [in] proc 消息处理函数
 * @return 成功:HIXL_SUCCESS, 失败:其它.
 */
HixlStatus HixlCSServerRegProc(HixlServerHandle server_handle, CtrlMsgType msg_type, MsgProcessor proc);

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_CS_HIXL_CS_INNER_H_
