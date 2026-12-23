/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <cstdint>
#include <limits>
#include <string>

#include <gtest/gtest.h>

#include "common/llm_string_util.h"

namespace llm {
namespace {
TEST(StringUtilsTest, TrimHandlesWhitespaceAndNonAsciiBytes) {
  std::string left(
      " \t\x80"
      "abc  ");
  EXPECT_EQ(StringUtils::Ltrim(left),
            "\x80"
            "abc  ");

  std::string right("  abc\x80 \t");
  EXPECT_EQ(StringUtils::Rtrim(right), "  abc\x80");

  std::string both("\t abc \x80 \r");
  EXPECT_EQ(StringUtils::Trim(both), "abc \x80");
}

TEST(StringUtilsTest, IsSignedInt32AcceptsValidValues) {
  EXPECT_TRUE(StringUtils::IsSignedInt32("0"));
  EXPECT_TRUE(StringUtils::IsSignedInt32("123"));
  EXPECT_TRUE(StringUtils::IsSignedInt32("+123"));
  EXPECT_TRUE(StringUtils::IsSignedInt32("-123"));
  EXPECT_TRUE(StringUtils::IsSignedInt32("-0"));
  EXPECT_TRUE(StringUtils::IsSignedInt32("+0"));
  EXPECT_TRUE(StringUtils::IsSignedInt32(std::to_string(std::numeric_limits<int32_t>::max())));
  EXPECT_TRUE(StringUtils::IsSignedInt32(std::to_string(std::numeric_limits<int32_t>::min())));
}

TEST(StringUtilsTest, IsSignedInt32RejectsLeadingWhitespace) {
  EXPECT_FALSE(StringUtils::IsSignedInt32(""));
  EXPECT_FALSE(StringUtils::IsSignedInt32(" 123"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("\t42"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("\n0"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("\r1"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("\v1"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("\f1"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("123 "));
  EXPECT_FALSE(StringUtils::IsSignedInt32(" -123"));
}

TEST(StringUtilsTest, IsSignedInt32RejectsMalformedOrOutOfRangeValues) {
  EXPECT_FALSE(StringUtils::IsSignedInt32("+"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("-"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("++1"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("--1"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("+-1"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("12a"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("1.0"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("0x10"));
  EXPECT_FALSE(StringUtils::IsSignedInt32("12 3"));
  const int64_t max_value = std::numeric_limits<int32_t>::max();
  const int64_t min_value = std::numeric_limits<int32_t>::min();
  EXPECT_FALSE(StringUtils::IsSignedInt32(std::to_string(max_value + 1)));
  EXPECT_FALSE(StringUtils::IsSignedInt32(std::to_string(min_value - 1)));
  EXPECT_FALSE(StringUtils::IsSignedInt32(std::string("1\x80", 2)));
  EXPECT_FALSE(
      StringUtils::IsSignedInt32("\x80"
                                 "123"));
}
}  // namespace
}  // namespace llm
