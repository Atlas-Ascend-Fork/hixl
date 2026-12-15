/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef HIXL_TESTS_CPP_HIXL_ENGINE_ENGINE_MD_TEST_HELPER_H
#define HIXL_TESTS_CPP_HIXL_ENGINE_ENGINE_MD_TEST_HELPER_H

#include <string>

#include "engine/engine_md.h"

namespace hixl {
namespace test_helpers {
// Build an md; `tail` carries mem or other trailing fields.
inline std::string BuildMd(const std::string &version, const std::string &name, const std::string &listen_info,
                           const std::string &tail) {
  return std::string(R"({"version":")") + version + R"(","engine_name":")" + name + R"(","listen_info":")" +
         listen_info + R"(")" + tail;
}

// Quotes `text` as a JSON string value.
inline std::string JsonQuote(const std::string &text) {
  static constexpr char kHexDigits[] = "0123456789abcdef";
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (static_cast<unsigned char>(c) < 0x20U) {
      const auto code = static_cast<unsigned char>(c);
      out += "\\u00";
      out += kHexDigits[code >> 4U];
      out += kHexDigits[code & 0xFU];
    } else {
      out += c;
    }
  }
  out += '"';
  return out;
}

// md tail carrying mem; `entries` is the mem text ("" for no memory). The engine treats it as opaque. Valid mds
// are always built through it so their closing delimiters cannot be mistyped.
inline std::string MemTail(const std::string &entries) {
  return R"(,"mem":)" + JsonQuote(entries) + "}";
}

// A valid md of the current version; `mem_text` is the mem text ("" for no memory).
inline std::string MakeMd(const std::string &name, const std::string &listen_info, const std::string &mem_text = "") {
  return BuildMd(kEngineMdVersion, name, listen_info, MemTail(mem_text));
}
}  // namespace test_helpers
}  // namespace hixl

#endif  // HIXL_TESTS_CPP_HIXL_ENGINE_ENGINE_MD_TEST_HELPER_H
