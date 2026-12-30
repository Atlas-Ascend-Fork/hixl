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
 * @file hixl_options_test_helpers.h
 * @brief HixlOptions 各测试文件共用的头文件包含与夹具
 */

#ifndef CANN_HIXL_TESTS_ENGINE_HIXL_OPTIONS_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_ENGINE_HIXL_OPTIONS_TEST_HELPERS_H_

#include <cstdlib>
#include <gtest/gtest.h>
#include "engine/hixl_options.h"
#include "cs/global_config.h"
#include "hixl/hixl_types.h"
#include "adxl/adxl_types.h"
#include "common/transfer_config.h"
#include "slog_stub.h"
#include "nlohmann/json.hpp"

namespace hixl {

namespace hixl_options_test {

class HixlOptionsUTest : public ::testing::Test {
 protected:
  void SetUp() override {
    unsetenv("HCCL_RDMA_TC");
    unsetenv("HCCL_RDMA_SL");
  }

  void TearDown() override {
    unsetenv("HCCL_RDMA_TC");
    unsetenv("HCCL_RDMA_SL");
  }
};

}  // namespace hixl_options_test

}  // namespace hixl

#endif
