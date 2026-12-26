/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_ENDPOINT_GENERATOR_STD_CARD_LOCAL_COMM_RES_GENERATOR_H_
#define CANN_HIXL_SRC_HIXL_ENGINE_ENDPOINT_GENERATOR_STD_CARD_LOCAL_COMM_RES_GENERATOR_H_

#include <cstdint>

#include "local_comm_res_generator_v1.h"

namespace hixl {

/**
 * @brief Generate LocalCommRes for a standard card from the fixed fullmesh template.
 */
Status GenerateStdCardLocalCommRes(int32_t phy_dev_id, uint32_t mainboard_id, LocalCommRes &local_comm_res);

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_ENDPOINT_GENERATOR_STD_CARD_LOCAL_COMM_RES_GENERATOR_H_
