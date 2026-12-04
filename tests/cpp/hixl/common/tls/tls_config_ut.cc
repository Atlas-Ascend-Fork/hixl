/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <gtest/gtest.h>

#include <string>
#include <type_traits>
#include <utility>

#include "common/tls/tls_config.h"
#include "nlohmann/json.hpp"

namespace hixl {
namespace {
std::string MakeKeyPem() {
  return std::string("-----BEGIN PRIVATE") +
         " KEY-----\nMC4CAQAwBQYDK2VwBCIEIMgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\n" + "-----END PRIVATE" +
         " KEY-----\n";
}

nlohmann::json MakeTlsJson() {
  return nlohmann::json{{"tls_config.cert_file", "/tmp/cert.pem"},
                        {"tls_config.key_pem", MakeKeyPem()},
                        {"tls_config.ca_file", "/tmp/ca.pem"}};
}

TlsConfig MakeConfig() {
  TlsConfig config;
  config.configured = true;
  config.cert_file = "/tmp/cert.pem";
  config.ca_file = "/tmp/ca.pem";
  config.key_pem = MakeKeyPem();
  config.UpdateKeyFingerprint();
  return config;
}
}  // namespace

static_assert(std::is_nothrow_move_constructible<TlsConfig>::value, "TlsConfig must be nothrow move constructible");
static_assert(std::is_nothrow_move_assignable<TlsConfig>::value, "TlsConfig must be nothrow move assignable");

class TlsConfigUt : public ::testing::Test {};

TEST_F(TlsConfigUt, ParseTlsConfigKeepsKeyPemIntact) {
  TlsConfig config;
  ASSERT_EQ(ParseTlsConfig(MakeTlsJson(), config), SUCCESS);
  EXPECT_TRUE(config.Enabled());
  EXPECT_EQ(config.key_pem, MakeKeyPem());
}

TEST_F(TlsConfigUt, CopiesDoNotShareKeyBuffer) {
  // 只有 COW std::string（_GLIBCXX_USE_CXX11_ABI=0，CANN 默认）下拷贝才可能共享缓冲，SSO 字符串恒为深拷贝。
#if defined(_GLIBCXX_USE_CXX11_ABI) && _GLIBCXX_USE_CXX11_ABI != 0
  GTEST_SKIP() << "Only meaningful with COW std::string (_GLIBCXX_USE_CXX11_ABI=0)";
#endif
  TlsConfig original = MakeConfig();
  TlsConfig copied(original);
  TlsConfig assigned;
  assigned = original;
  const auto *original_data = static_cast<const TlsConfig &>(original).key_pem.data();
  EXPECT_NE(static_cast<const TlsConfig &>(copied).key_pem.data(), original_data);
  EXPECT_NE(static_cast<const TlsConfig &>(assigned).key_pem.data(), original_data);
}

TEST_F(TlsConfigUt, WipingCopiesKeepsOriginalKey) {
  TlsConfig original = MakeConfig();
  TlsConfig copied(original);
  TlsConfig assigned;
  assigned = original;

  copied.WipeKey();
  assigned.WipeKey();
  EXPECT_TRUE(copied.key_pem.empty());
  EXPECT_TRUE(assigned.key_pem.empty());
  EXPECT_EQ(original.key_pem, MakeKeyPem());
  EXPECT_EQ(original.key_fingerprint, MakeConfig().key_fingerprint);
}

TEST_F(TlsConfigUt, CopySurvivesSourceDestruction) {
  TlsConfig config;
  {
    TlsConfig source = MakeConfig();
    config = source;
  }
  EXPECT_EQ(config.key_pem, MakeKeyPem());
}

TEST_F(TlsConfigUt, MoveTakesKeyOwnership) {
  TlsConfig source = MakeConfig();
  TlsConfig target;
  target = std::move(source);
  EXPECT_EQ(target.key_pem, MakeKeyPem());
  EXPECT_TRUE(source.key_pem.empty());
  EXPECT_EQ(target.key_fingerprint, MakeConfig().key_fingerprint);

  TlsConfig moved(std::move(target));
  EXPECT_EQ(moved.key_pem, MakeKeyPem());
  EXPECT_TRUE(target.key_pem.empty());
}

TEST_F(TlsConfigUt, MoveAssignmentWipesReplacedKey) {
  TlsConfig target = MakeConfig();
  TlsConfig replacement;
  replacement.configured = false;
  target = std::move(replacement);
  EXPECT_FALSE(target.Enabled());
  EXPECT_TRUE(target.key_pem.empty());
  // The replaced key must be wiped instead of being handed over to the source object.
  EXPECT_TRUE(replacement.key_pem.empty());
}
}  // namespace hixl
