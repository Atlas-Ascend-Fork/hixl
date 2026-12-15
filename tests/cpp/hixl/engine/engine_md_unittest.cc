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
#include <string>
#include <utility>
#include <vector>
#include <gtest/gtest.h>
#include "engine/engine_md.h"
#include "engine/engine_md_test_helper.h"

namespace hixl {
using test_helpers::BuildMd;
using test_helpers::MemTail;
namespace {
const std::string KEmptyMem = MemTail("");
const char *KNoMem = "}";

// Tails describing a malformed mem field: the engine only requires mem to be a string.
const char *KBadMemTails[] = {
    R"(,"mem":[]})",
    R"(,"mem":1})",
    R"(,"mem":null})",
};
}  // namespace

// A round trip hands the "mem" text to the CS layer unchanged; the engine does not read its content.
TEST(EngineMdTest, SerializeDeserializeRoundTrip) {
  const std::string mem_text =
      R"([{"addr":"0xffffffffffffffff","size":4096,"type":"DEVICE"},{"addr":"0x1000","size":4096,"tag":"kv","type":"HOST"}])";
  EngineMd md{kEngineMdVersion, "node-0", "10.0.0.12:38521", mem_text};
  std::string out;
  ASSERT_EQ(md.Serialize(out), SUCCESS);
  EngineMd parsed;
  ASSERT_EQ(EngineMd::Deserialize(out, parsed), SUCCESS);
  EXPECT_EQ(parsed.version, md.version);
  EXPECT_EQ(parsed.engine_name, md.engine_name);
  EXPECT_EQ(parsed.listen_info, md.listen_info);
  EXPECT_EQ(parsed.mem, mem_text);
}

// Empty mem and mem with entries both parse; listen_info and mem pass through unchanged, and fields of an entry
// that the engine does not know stay in the mem text for the CS layer.
TEST(EngineMdTest, DeserializeAccepts) {
  const std::string entries = R"([{"addr":"0x1000","size":4096}])";
  const std::string cases[] = {"", entries};
  for (const auto &mem_text : cases) {
    const std::string md = BuildMd("1.0", "node-0", "10.0.0.12:38521", MemTail(mem_text));
    EngineMd parsed;
    ASSERT_EQ(EngineMd::Deserialize(md, parsed), SUCCESS) << md;
    EXPECT_EQ(parsed.engine_name, "node-0");
    EXPECT_EQ(parsed.listen_info, "10.0.0.12:38521");
    EXPECT_EQ(parsed.mem, mem_text);
  }
  // An ip:port engine exports its address as the name, which passes the same engine name rules.
  EngineMd address_named;
  ASSERT_EQ(EngineMd::Deserialize(BuildMd("1.0", "10.0.0.12:38521", "10.0.0.12:38521", KEmptyMem), address_named),
            SUCCESS);
  EXPECT_EQ(address_named.engine_name, "10.0.0.12:38521");

  // Unknown top-level fields are ignored so a newer peer can add fields without breaking older readers.
  EngineMd forward;
  const std::string forward_mem = R"([{"addr":"0x1000","size":10,"desc":"AQ==","extra":1}])";
  const std::string forward_md = BuildMd("1.0", "node-0", "10.0.0.12:38521", R"(,"future":1)" + MemTail(forward_mem));
  ASSERT_EQ(EngineMd::Deserialize(forward_md, forward), SUCCESS) << forward_md;
  EXPECT_EQ(forward.mem, forward_mem);
}

// Malformed JSON, bad top-level fields, bad listen_info, bad mem and inputs above the size or
// entry-count limits are all rejected; inputs exactly at the limits are accepted.
TEST(EngineMdTest, DeserializeRejects) {
  const std::vector<std::string> bad_mds = {
      "{not json",
      "",
      // missing fields
      R"({"version":"1.0","engine_name":"node-0"})",
      R"({"version":"1.0","listen_info":"10.0.0.12:38521"})",
      BuildMd("1.0", "n", "10.0.0.12:1", KNoMem),
      // wrong type, unsupported version, empty name
      R"({"version":1,"engine_name":"n","listen_info":"10.0.0.12:1","mem":[]})",
      BuildMd("2.0", "n", "10.0.0.12:1", KEmptyMem),
      BuildMd("1.0", "", "10.0.0.12:1", KEmptyMem),
      // name breaking the engine name rules: '/', space, tab, newline, address-looking, too long
      BuildMd("1.0", "n/0", "10.0.0.12:1", KEmptyMem),
      BuildMd("1.0", "n 0", "10.0.0.12:1", KEmptyMem),
      BuildMd("1.0", "n\\t0", "10.0.0.12:1", KEmptyMem),
      BuildMd("1.0", "n\\n0", "10.0.0.12:1", KEmptyMem),
      BuildMd("1.0", "node-0:9000", "10.0.0.12:1", KEmptyMem),
      BuildMd("1.0", std::string(256U, 'a'), "10.0.0.12:1", KEmptyMem),
      // listen_info without port, out-of-range port, invalid ip, port 0
      BuildMd("1.0", "n", "10.0.0.12", KEmptyMem),
      BuildMd("1.0", "n", "10.0.0.12:65536", KEmptyMem),
      BuildMd("1.0", "n", "not-ip:1", KEmptyMem),
      BuildMd("1.0", "n", "10.0.0.12:0", KEmptyMem),
  };
  EngineMd parsed;
  for (const auto &md : bad_mds) {
    EXPECT_EQ(EngineMd::Deserialize(md, parsed), PARAM_INVALID) << "md: " << md;
  }
  for (const char *tail : KBadMemTails) {
    const std::string md = BuildMd("1.0", "n", "10.0.0.12:1", tail);
    EXPECT_EQ(EngineMd::Deserialize(md, parsed), PARAM_INVALID) << "md: " << md;
  }

  // Leading whitespace is valid JSON, so the padded md stays well formed.
  const std::string base_md = BuildMd("1.0", "n", "10.0.0.12:1", KEmptyMem);
  ASSERT_EQ(EngineMd::Deserialize(std::string(kMaxEngineMdSize - base_md.size(), ' ') + base_md, parsed), SUCCESS);
  EXPECT_EQ(EngineMd::Deserialize(std::string(kMaxEngineMdSize + 1U - base_md.size(), ' ') + base_md, parsed),
            PARAM_INVALID);
}

TEST(EngineMdTest, ParseListenInfoRequirePort) {
  std::string ip;
  int32_t port = -1;
  // valid ip:port
  EXPECT_EQ(EngineMd::ParseListenInfoRequirePort("10.0.0.12:38521", ip, port), SUCCESS);
  EXPECT_EQ(ip, "10.0.0.12");
  EXPECT_EQ(port, 38521);
  // Port 0 not allowed
  EXPECT_EQ(EngineMd::ParseListenInfoRequirePort("10.0.0.12:0", ip, port), PARAM_INVALID);
  // boundary: port 1 (minimum valid)
  EXPECT_EQ(EngineMd::ParseListenInfoRequirePort("10.0.0.12:1", ip, port), SUCCESS);
  EXPECT_EQ(port, 1);
  // boundary: port 65535 (maximum valid)
  EXPECT_EQ(EngineMd::ParseListenInfoRequirePort("10.0.0.12:65535", ip, port), SUCCESS);
  EXPECT_EQ(port, 65535);
  // missing port rejected
  EXPECT_EQ(EngineMd::ParseListenInfoRequirePort("10.0.0.12", ip, port), PARAM_INVALID);
  // port out of range rejected
  EXPECT_EQ(EngineMd::ParseListenInfoRequirePort("10.0.0.12:65536", ip, port), PARAM_INVALID);
  // plain name (named engine id) rejected: not a listen address
  EXPECT_EQ(EngineMd::ParseListenInfoRequirePort("node-0", ip, port), PARAM_INVALID);
  // ipv6 with port
  EXPECT_EQ(EngineMd::ParseListenInfoRequirePort("[fe80::1]:38521", ip, port), SUCCESS);
  EXPECT_EQ(port, 38521);
}

// An engine is an ip:port address (bare IPv4, ipv4:port, [ipv6]:port) or a name. A string that is
// not an address is a name, including one that only looks like an address.
TEST(EngineMdTest, ParseEngineAddress) {
  struct Case {
    const char *engine;
    const char *ip;  // nullptr when the engine is a name
    int32_t port;
  };
  const std::vector<Case> cases = {
      {"127.0.0.1", "127.0.0.1", 0},    {"127.0.0.1:26300", "127.0.0.1", 26300},
      {"[::1]:26302", "::1", 26302},    {"node-0", nullptr, 0},
      {"reglate-622282-0", nullptr, 0}, {"999.1.1.1", nullptr, 0},
      {"1.2.3.4:99999", nullptr, 0},    {"", nullptr, 0},
  };
  for (const auto &c : cases) {
    std::string ip;
    int32_t port = 0;
    ASSERT_EQ(EngineMd::ParseEngineAddress(c.engine, ip, port), c.ip != nullptr) << c.engine;
    if (c.ip != nullptr) {
      EXPECT_EQ(ip, c.ip) << c.engine;
      EXPECT_EQ(port, c.port) << c.engine;
    }
  }
}

// ip:port addresses and ordinary names pass; an address typo, '/', whitespace, control characters,
// an empty name and a name longer than 255 bytes are rejected.
TEST(EngineMdTest, CheckEngineName) {
  std::string cjk;
  for (int32_t i = 0; i < 86; ++i) {
    cjk += "节";
  }
  const std::vector<std::pair<std::string, Status>> cases{
      {"node-0", SUCCESS},
      {"a", SUCCESS},
      {"engine_A", SUCCESS},
      {"prefill-01.decode-02", SUCCESS},
      {"10.0.0.1", SUCCESS},
      {"10.0.0.1:26300", SUCCESS},
      {"[::1]:26300", SUCCESS},
      {"node-0:9000", PARAM_INVALID},
      {"a/b", PARAM_INVALID},
      {"a b", PARAM_INVALID},
      {"a\tb", PARAM_INVALID},
      {"node\n0", PARAM_INVALID},
      {"node\x7f", PARAM_INVALID},
      {"节点-0", SUCCESS},
      {"", PARAM_INVALID},
      {std::string(256U, 'a'), PARAM_INVALID},
      {std::string(255U, 'a'), SUCCESS},
      {cjk.substr(0, 255U), SUCCESS},  // 85 CJK characters = 255 bytes
      {cjk, PARAM_INVALID},            // 86 CJK characters = 258 bytes
  };
  for (const auto &c : cases) {
    EXPECT_EQ(EngineMd::CheckEngineName(c.first), c.second) << "name: " << c.first;
  }
}

}  // namespace hixl
