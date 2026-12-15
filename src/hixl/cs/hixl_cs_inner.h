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
#include <string>
#include <vector>

#include "cs/hixl_cs.h"
#include "hixl/hixl_types.h"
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
 * @brief 在client上导入远端内存
 * @param [in] client_handle 客户端句柄
 * @param [in] mem_json HixlCSServerExportMem输出的JSON数组文本
 * @return 成功:HIXL_SUCCESS, 文本非法或与已导入内存部分重叠:HIXL_PARAM_INVALID, 失败:其它.
 * @note 导入的内存累加到client已有的远端内存中；与已导入内存完全相同的条目自动跳过；
 *       不含本链路对端endpoint的条目被跳过且返回成功；须在Connect之后调用；
 *       任一条导入失败则回滚本次导入的全部内存。此前HixlCSClientGetRemoteMem返回的内存列表保持有效，
 *       但不包含本次导入的内存。
 */
HixlStatus HixlCSClientImportRemoteMem(HixlClientHandle client_handle, const std::string &mem_json);

/**
 * @brief 导出server已注册内存的描述信息
 * @param [in] server_handle 创建server返回的handle
 * @param [in] handles 待导出的内存句柄；为空表示导出全部已注册内存
 * @param [out] mem_json 导出结果的JSON数组文本，每个数组元素描述一块内存；没有可导出的内存时为"[]"。
 *                    条目按地址排序，同一块内存只出现一次（同一地址用多个句柄注册时只导出其中一条）
 * @return 成功:HIXL_SUCCESS, 内存句柄未注册:HIXL_PARAM_INVALID, 失败:其它.
 */
HixlStatus HixlCSServerExportMem(HixlServerHandle server_handle, const std::vector<MemHandle> &handles,
                                 std::string &mem_json);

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
