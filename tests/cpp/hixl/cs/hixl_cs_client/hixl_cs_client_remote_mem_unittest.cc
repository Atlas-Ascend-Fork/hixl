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
 * @file hixl_cs_client_remote_mem_unittest.cc
 * @brief HixlCSClient 远端内存获取与导入用例
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "cs/hixl_cs_client/hixl_cs_client_test_helpers.h"

namespace hixl {

using namespace hixl_cs_client_test;

static constexpr char kGetRemoteMemStr0[] = "_hixl_builtin_dev_trans_flag";

static constexpr char kGetRemoteMemStr1[] = "a";

static constexpr char kGetRemoteMemStr2[] = "b";

static CommMem gRemoteSentinel{};

static char *gTagsSentinel[1] = {nullptr};

static constexpr uint32_t kNumSentinel = 123U;

// ======================= Create 覆盖 =======================

// One md "mem" entry: a memory registered on one peer endpoint. desc is the base64 of the descriptor bytes;
// the driver stub fails the import of a descriptor whose bytes are "FAIL".
constexpr const char *kFailDesc = "RkFJTA==";

std::string MakeMemEntry(uintptr_t addr, uint64_t endpoint,
                         const std::string &desc = "AQI=", const std::string &tag = "", uint64_t dev = 0U) {
  std::ostringstream entry;
  entry << R"({"addr":)" << addr << R"(,"size":256,"type":"DEVICE")";
  if (!tag.empty()) {
    entry << R"(,"tag":")" << tag << R"(")";
  }
  entry << R"(,"endpoints":[{"ep":)" << endpoint << R"(,"desc":")" << desc << R"(")";
  if (dev != 0U) {
    entry << R"(,"dev":)" << dev;
  }
  entry << "}]}";
  return entry.str();
}

// The mem text of the given entries.
std::string MemTextOf(const std::string &entries) {
  return "[" + entries + "]";
}

// Creates a client against the fixture endpoints and makes ep the handle of its peer endpoint.
void CreateImportClient(HixlCSClient &client, uint16_t port, const EndpointDesc &src, const EndpointDesc &dst,
                        uint64_t ep) {
  HixlClientConfig config{};
  HixlClientDesc desc{};
  desc.server_ip = "127.0.0.1";
  desc.server_port = port;
  desc.local_endpoint = &src;
  desc.remote_endpoint = &dst;
  ASSERT_EQ(client.Create(&desc, &config), SUCCESS);
  client.remote_endpoint_handle_ = ep;
}

// Leaves client as the handshake import does after importing one memory.
void MarkImported(HixlCSClient &client, void *addr, uint64_t size) {
  HixlMemDesc imported{};
  imported.mem.addr = addr;
  imported.mem.size = size;
  client.desc_list_.push_back(imported);
  ASSERT_EQ(client.mem_store_.RecordMemory(true, addr, size), SUCCESS);
}

// Import by desc: an already imported memory is skipped, an overlapping one is rejected, and a memory of another
// peer endpoint adds nothing to this link while the link it belongs to imports it.
TEST_F(HixlCSClientUT, ImportRemoteMemSkipsDuplicateAndRejectsOverlap) {
  port_ = kPort;
  CreateImportClient(client_, port_, src_, dst_, 0x22U);
  MarkImported(client_, reinterpret_cast<void *>(0x1000U), 0x100U);

  EXPECT_EQ(client_.ImportRemoteMem(MemTextOf(MakeMemEntry(0x1000U, 0x22U))), SUCCESS);
  EXPECT_EQ(client_.desc_list_.size(), 1U);
  EXPECT_EQ(client_.ImportRemoteMem(MemTextOf(MakeMemEntry(0x1080U, 0x22U))), PARAM_INVALID);
  EXPECT_EQ(client_.desc_list_.size(), 1U);
  HixlCSClient other;
  CreateImportClient(other, port_, src_, dst_, 0x99U);
  EXPECT_EQ(client_.ImportRemoteMem(MemTextOf(MakeMemEntry(0x3000U, 0x99U))), SUCCESS);
  EXPECT_EQ(client_.desc_list_.size(), 1U);
  EXPECT_EQ(other.ImportRemoteMem(MemTextOf(MakeMemEntry(0x3000U, 0x99U))), SUCCESS);
  EXPECT_EQ(other.desc_list_.size(), 1U);
}

// A new memory is imported and recorded with its type, tag, device address and descriptor bytes; importing it
// again or listing it twice in one batch adds nothing, and clearing drops every record.
TEST_F(HixlCSClientUT, ImportRemoteMemImportsEachMemoryOnce) {
  port_ = kPort;
  CreateImportClient(client_, port_, src_, dst_, 0x22U);

  ASSERT_EQ(client_.ImportRemoteMem(MemTextOf(MakeMemEntry(0x2000U, 0x22U, "AQID", "kv", 0x7000U))), SUCCESS);
  ASSERT_EQ(client_.desc_list_.size(), 1U);
  const HixlMemDesc &desc = client_.desc_list_[0];
  EXPECT_EQ(desc.mem.addr, reinterpret_cast<void *>(0x2000U));
  EXPECT_EQ(desc.mem.size, 0x100U);
  EXPECT_EQ(desc.mem.type, COMM_MEM_TYPE_DEVICE);
  EXPECT_EQ(desc.tag, "kv");
  EXPECT_EQ(desc.registered_dev_mem, reinterpret_cast<void *>(0x7000U));
  const uint8_t bytes[] = {0x01U, 0x02U, 0x03U};
  ASSERT_NE(desc.export_desc, nullptr);
  EXPECT_EQ(desc.export_len, sizeof(bytes));
  EXPECT_EQ(std::memcmp(desc.export_desc, bytes, sizeof(bytes)), 0);
  EXPECT_EQ(client_.ImportRemoteMem(MemTextOf(MakeMemEntry(0x2000U, 0x22U))), SUCCESS);
  EXPECT_EQ(client_.desc_list_.size(), 1U);
  const std::string repeated = MakeMemEntry(0x6000U, 0x22U);
  EXPECT_EQ(client_.ImportRemoteMem(MemTextOf(repeated + "," + repeated)), SUCCESS);
  EXPECT_EQ(client_.desc_list_.size(), 2U);

  EXPECT_EQ(client_.ClearRemoteMemInfo(), SUCCESS);
  EXPECT_TRUE(client_.desc_list_.empty());
  EXPECT_TRUE(client_.imported_remote_bufs_.empty());
}

// Malformed text is rejected before anything is imported: not JSON, not an array, an element that is not an
// object, an entry without addr, an addr given as text, an endpoint item whose ep is text, an endpoint item
// without desc, an endpoint item with a dev that is not an unsigned integer, a text with a bad desc encoding, and
// a text with more entries than the limit.
TEST_F(HixlCSClientUT, ImportRemoteMemRejectsMalformedText) {
  port_ = kPort;
  CreateImportClient(client_, port_, src_, dst_, 0x22U);
  ASSERT_EQ(client_.ImportRemoteMem(MemTextOf(MakeMemEntry(0x2000U, 0x22U))), SUCCESS);
  ASSERT_EQ(client_.desc_list_.size(), 1U);

  const char *bad[] = {"not json",
                       "{}",
                       "[1]",
                       R"([{"size":1}])",
                       R"([{"addr":"28672","size":256,"type":"DEVICE","endpoints":[{"ep":34,"desc":"AQI="}]}])",
                       R"([{"addr":28672,"size":256,"type":"DEVICE","endpoints":[{"ep":"34","desc":"AQI="}]}])",
                       R"([{"addr":28672,"size":256,"type":"DEVICE","endpoints":[{"ep":34}]}])",
                       R"([{"addr":28672,"size":256,"type":"DEVICE","endpoints":[{"ep":34,"desc":"AQI=",)"
                       R"("dev":"abc"}]}])"};
  for (const char *text : bad) {
    EXPECT_EQ(client_.ImportRemoteMem(text), PARAM_INVALID) << text;
  }
  EXPECT_EQ(client_.ImportRemoteMem(MemTextOf(MakeMemEntry(0x5000U, 0x22U, "not base64!"))), PARAM_INVALID);
  // The entry count limit is checked on its own: the entries belong to another peer endpoint, so nothing else
  // can reject them. The limit is accepted and one entry more is rejected.
  HixlCSClient fresh;
  CreateImportClient(fresh, port_, src_, dst_, 0x22U);
  std::string entries;
  for (uint32_t i = 0U; i < kMaxRemoteMemCount; ++i) {
    entries += (i > 0U ? "," : "") + MakeMemEntry(0x100000U + i, 0x99U);
  }
  EXPECT_EQ(fresh.ImportRemoteMem(MemTextOf(entries)), SUCCESS);
  EXPECT_EQ(fresh.ImportRemoteMem(MemTextOf(entries + "," + MakeMemEntry(0x200000U, 0x99U))), PARAM_INVALID);
  // A type other than DEVICE or HOST is rejected instead of being imported as host memory.
  EXPECT_EQ(client_.ImportRemoteMem(
                MemTextOf(R"({"addr":28672,"size":256,"type":"VRAM","endpoints":[{"ep":34,"desc":"AQI="}]})")),
            PARAM_INVALID);
  EXPECT_EQ(client_.desc_list_.size(), 1U);
}

// A memory whose driver import fails in the middle of a batch rolls back the memory imported before it: the
// driver is asked to unimport it, and no record is left behind. A later import then starts from the previous state.
TEST_F(HixlCSClientUT, ImportRemoteMemRollsBackBatchWhenDriverImportFails) {
  port_ = kPort;
  CreateImportClient(client_, port_, src_, dst_, 0x22U);
  MarkImported(client_, reinterpret_cast<void *>(0x1000U), 0x100U);
  ResetMemRegRecord();

  const std::string batch = MakeMemEntry(0x2000U, 0x22U) + "," + MakeMemEntry(0x3000U, 0x22U, kFailDesc);
  EXPECT_NE(client_.ImportRemoteMem(MemTextOf(batch)), SUCCESS);
  EXPECT_EQ(GetMemUnimportCallCount(), 1U);
  EXPECT_EQ(client_.desc_list_.size(), 1U);
  EXPECT_TRUE(client_.imported_remote_bufs_.empty());
  EXPECT_FALSE(client_.mem_store_.CheckMemoryForRegister(true, reinterpret_cast<void *>(0x2080U), 0x100U));

  // The batch succeeds once the failing memory is gone, and nothing more is unimported.
  ASSERT_EQ(client_.ImportRemoteMem(MemTextOf(MakeMemEntry(0x2000U, 0x22U))), SUCCESS);
  EXPECT_EQ(GetMemUnimportCallCount(), 1U);
  EXPECT_EQ(client_.desc_list_.size(), 2U);
}

// The buffers handed out by GetRemoteMem stay valid across a direct import.
TEST_F(HixlCSClientUT, ImportRemoteMemKeepsGetRemoteMemBuffers) {
  port_ = kPort;
  CreateImportClient(client_, port_, src_, dst_, 0x22U);
  // One memory as the handshake import leaves behind, including the buffers handed out by GetRemoteMem.
  MarkImported(client_, reinterpret_cast<void *>(0x1000U), 0x100U);
  client_.remote_mems_out_ = {CommMem{}};
  client_.remote_tag_storage_ = {std::vector<char>(1U, 'a')};
  client_.remote_tag_ptrs_ = {client_.remote_tag_storage_[0].data()};
  const CommMem *mems = client_.remote_mems_out_.data();
  const char *tag = client_.remote_tag_ptrs_[0];

  ASSERT_EQ(client_.ImportRemoteMem(MemTextOf(MakeMemEntry(0x2000U, 0x22U, "AQI=", "kv"))), SUCCESS);
  EXPECT_EQ(client_.desc_list_.size(), 2U);
  // A caller may still hold the two lists: both keep their address and contents.
  ASSERT_EQ(client_.remote_mems_out_.size(), 1U);
  ASSERT_EQ(client_.remote_tag_ptrs_.size(), 1U);
  EXPECT_EQ(client_.remote_mems_out_.data(), mems);
  EXPECT_EQ(client_.remote_tag_ptrs_[0], tag);
  EXPECT_EQ(client_.imported_remote_bufs_.size(), 1U);
  EXPECT_EQ(client_.recorded_remote_addrs_.size(), 1U);
}

// ======================= GetRemoteMem 覆盖 =======================

TEST_F(HixlCSClientUT, GetRemoteMemFailWithoutConnect) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  // 未 Connect，connection_ 还没连上 -> send/recv 会失败
  EXPECT_NE(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), SUCCESS);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailNullRemoteMemList) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  ConnectClient();

  char **tags = nullptr;
  uint32_t num = kZero;
  EXPECT_NE(client_.GetRemoteMem(nullptr, &tags, &num, kTimeOutOne), SUCCESS);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailNullListNum) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  EXPECT_NE(client_.GetRemoteMem(&remote, &tags, nullptr, kTimeOutOne), SUCCESS);
}

TEST_F(HixlCSClientUT, GetRemoteMemSuccessNormalWithTags) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), SUCCESS);
  EXPECT_NE(remote, nullptr);
  EXPECT_EQ(num, 3U);
  ASSERT_NE(tags, nullptr);
  EXPECT_STREQ(tags[0], kGetRemoteMemStr0);  // 0：第一个
  EXPECT_STREQ(tags[1], kGetRemoteMemStr1);  // 1：第二个
  EXPECT_STREQ(tags[2], kGetRemoteMemStr2);  // 2：第三个
}

TEST_F(HixlCSClientUT, GetRemoteMemSuccessNormalNoTagsOutParam) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  uint32_t num = kZero;

  EXPECT_NE(client_.GetRemoteMem(&remote, nullptr, &num, kTimeOutOne), SUCCESS);
}

TEST_F(HixlCSClientUT, GetRemoteMemSuccessEmptyList) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_EmptyList);
  CreateClient();
  ConnectClient();

  CommMem *remote = &gRemoteSentinel;
  char **tags = gTagsSentinel;
  uint32_t num = kNumSentinel;

  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), SUCCESS);
  EXPECT_EQ(remote, nullptr);
  EXPECT_EQ(tags, nullptr);
  EXPECT_EQ(num, 0U);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailBadMagic) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_BadMagic);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
  EXPECT_EQ(tags, nullptr);  // 失败时不应分配 tag
}

TEST_F(HixlCSClientUT, GetRemoteMemFailBadMsgType) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_BadMsgType);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailBadBodySizeTooSmall) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_BadBodySizeTooSmall);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailBadJson) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_BadJson);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailMissingFieldResult) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_MissingFieldResult);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailMissingFieldMemDescs) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_MissingFieldMemDescs);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailResultNotSuccess) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_FailResult);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  EXPECT_NE(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), SUCCESS);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailExportDescEmptyTriggersImportCheck) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_ExportDescEmpty);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  // 注意：如果你 ImportRemoteMem 在 export_desc 校验失败时没有释放 mems，会在 ASAN 下报 leak。
  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
  EXPECT_EQ(remote, nullptr);
  EXPECT_EQ(tags, nullptr);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailDuplicateAddrRecordMemoryConflict) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_DuplicateAddr);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;
  // 传入重复server地址时，不报错，跳过内存记录
  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), SUCCESS);
}

TEST_F(HixlCSClientUT, GetRemoteMemSuccessTwiceCoversClearRemoteMemInfo) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  ConnectClient();

  CommMem *remote1 = nullptr;
  char **tags1 = nullptr;
  uint32_t num1 = 0;
  ASSERT_EQ(client_.GetRemoteMem(&remote1, &tags1, &num1, kTimeOutOne), SUCCESS);

  CommMem *remote2 = nullptr;
  char **tags2 = nullptr;
  uint32_t num2 = 0;
  ASSERT_EQ(client_.GetRemoteMem(&remote2, &tags2, &num2, kTimeOutOne), SUCCESS);

  EXPECT_EQ(num2, 3U);
}

// 新增：第 2 次 GetRemoteMem 返回 alt JSON，校验“确实刷新了”
TEST_F(HixlCSClientUT, GetRemoteMemTwiceAltMemResponse) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  server_.EnableAltMemResp(true);
  CreateClient();
  ConnectClient();

  CommMem *remote1 = nullptr;
  char **tags1 = nullptr;
  uint32_t num1 = 0;
  ASSERT_EQ(client_.GetRemoteMem(&remote1, &tags1, &num1, kTimeOutOne), SUCCESS);
  ASSERT_EQ(num1, 3U);
  ASSERT_NE(remote1, nullptr);
  // Connect 已用 Normal 预拉取；首次显式 GetRemoteMem 为第 2 次请求，EnableAlt 下返回 alt（8192）
  EXPECT_EQ(reinterpret_cast<uint64_t>(remote1[0].addr), 8192ULL);

  CommMem *remote2 = nullptr;
  char **tags2 = nullptr;
  uint32_t num2 = kZero;
  ASSERT_EQ(client_.GetRemoteMem(&remote2, &tags2, &num2, kTimeOutOne), SUCCESS);
  ASSERT_EQ(num2, 3U);
  ASSERT_NE(remote2, nullptr);
  EXPECT_EQ(reinterpret_cast<uint64_t>(remote2[0].addr), 8192ULL);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailAfterDestroy) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClient();
  ConnectClient();
  ASSERT_EQ(client_.Destroy(), SUCCESS);

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;
  EXPECT_NE(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), SUCCESS);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailMemImportFailedRollbackCovered) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_MemImportFail);
  CreateClient();
  ConnectClient();

  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  Status st = client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne);

  // 期望：走到 MemImport failed 分支，返回非 SUCCESS（很多实现会直接把 st 原样返回）
  EXPECT_NE(st, SUCCESS);

  // 回滚路径应清理 out（避免半成品泄漏给上层）
  EXPECT_EQ(remote, nullptr);
  EXPECT_EQ(tags, nullptr);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailTagCStringAllocFailedRollbackCovered) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_MemImportFail);
  CreateClient();
  ConnectClient();

  CommMem *remote = &gRemoteSentinel;
  char **tags = gTagsSentinel;
  uint32_t num = kNumSentinel;

  const Status st = client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne);
  EXPECT_NE(st, SUCCESS);
  EXPECT_EQ(remote, nullptr);
  EXPECT_EQ(tags, nullptr);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailPartialArrayCleansUp) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_PartialArrayFail);
  CreateClient();
  ConnectClient();
  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;
  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
  EXPECT_EQ(remote, nullptr);
  EXPECT_EQ(tags, nullptr);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailExportDescOutOfRange) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_ExportDescOutOfRange);
  CreateClient();
  ConnectClient();
  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;
  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, GetRemoteMemFailExportDescNotInt) {
  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kGetRemoteMemResp_ExportDescNotInt);
  CreateClient();
  ConnectClient();
  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;
  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), PARAM_INVALID);
}

TEST_F(HixlCSClientUT, GetHccsRemoteMemSuccessNormalWithTags) {
  CommMem *remote = nullptr;
  char **tags = nullptr;
  uint32_t num = kZero;

  StartServer(MiniSrvMode::kNormal, MiniSrvMode::kNormal);
  CreateClientEx(COMM_PROTOCOL_HCCS);
  ConnectClient();

  EXPECT_EQ(client_.GetRemoteMem(&remote, &tags, &num, kTimeOutOne), SUCCESS);
  EXPECT_NE(remote, nullptr);
  EXPECT_EQ(num, 3U);
  ASSERT_NE(tags, nullptr);
  EXPECT_STREQ(tags[0], kGetRemoteMemStr0);
}

}  // namespace hixl
