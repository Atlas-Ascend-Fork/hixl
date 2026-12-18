/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
#include "cs/endpoint/endpoint.h"
#include "cs/endpoint/endpoint_store.h"
#include "common/hixl_log.h"
#include "depends/hccl/src/hccl_stub.h"
#include "depends/slog/src/slog_stub.h"
#include "hccl/hccl_types.h"

namespace hixl {
namespace {

constexpr uintptr_t kTestHandleSeed = 7U;
constexpr uint32_t kInvalidAddrType = 0xFFU;
constexpr uint32_t kCaptureLogTimeoutMs = 1000U;

// Endpoint is an abstract integration layer, so the host VA mapping decisions it makes at construction
// are checked through the protocol-selected concrete type.
bool NeedHostVaMappingOf(const EndpointDesc &endpoint) {
  auto ep = Endpoint::Create(endpoint);
  return ep != nullptr && ep->NeedHostVaMapping();
}

bool NeedHostVaMappingOf(const EndpointDesc &endpoint, bool need_host_va_mapping) {
  auto ep = Endpoint::Create(endpoint, need_host_va_mapping);
  return ep != nullptr && ep->NeedHostVaMapping();
}

bool NeedHostVaMappingOf(const EndpointDesc &local_endpoint, const EndpointDesc &remote_endpoint) {
  auto ep = Endpoint::Create(local_endpoint, remote_endpoint);
  return ep != nullptr && ep->NeedHostVaMapping();
}

EndpointDesc MakeUbEndpoint(CommProtocol protocol, const std::array<uint8_t, COMM_ADDR_EID_LEN> &eid) {
  EndpointDesc ep{};
  ep.loc.locType = ENDPOINT_LOC_TYPE_DEVICE;
  ep.protocol = protocol;
  ep.commAddr.type = COMM_ADDR_TYPE_EID;
  auto ret = memcpy_s(ep.commAddr.eid, COMM_ADDR_EID_LEN, eid.data(), COMM_ADDR_EID_LEN);
  if (ret != EOK) {
    HIXL_LOGE(FAILED, "memcpy_s failed, ret=%d", ret);
  }
  return ep;
}

EndpointDesc MakeRoceIpv4Endpoint(const char *ip) {
  EndpointDesc ep{};
  ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  ep.protocol = COMM_PROTOCOL_ROCE;
  ep.commAddr.type = COMM_ADDR_TYPE_IP_V4;
  (void)inet_pton(AF_INET, ip, &ep.commAddr.addr);
  return ep;
}

EndpointDesc MakeRoceIpv6Endpoint(const char *ip) {
  EndpointDesc ep{};
  ep.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  ep.protocol = COMM_PROTOCOL_ROCE;
  ep.commAddr.type = COMM_ADDR_TYPE_IP_V6;
  (void)inet_pton(AF_INET6, ip, &ep.commAddr.addr6);
  return ep;
}

}  // namespace

TEST(EndpointStoreUt, MatchEndpointSucceedsForUbTpByEid) {
  EndpointStore store;
  const std::array<uint8_t, COMM_ADDR_EID_LEN> eid = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                                      0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
  const EndpointDesc endpoint = MakeUbEndpoint(COMM_PROTOCOL_UBC_TP, eid);

  EndpointHandle created_handle = nullptr;
  ASSERT_EQ(store.CreateEndpoint(endpoint, created_handle), SUCCESS);
  ASSERT_NE(created_handle, nullptr);

  EndpointHandle matched_handle = nullptr;
  auto matched = store.MatchEndpoint(MakeUbEndpoint(COMM_PROTOCOL_UBC_TP, eid), matched_handle);
  ASSERT_NE(matched, nullptr);
  EXPECT_EQ(matched_handle, created_handle);

  EXPECT_EQ(store.Finalize(), SUCCESS);
}

TEST(EndpointStoreUt, EndpointInitializeFailureLogsEndpointDetailsAndAddressHint) {
  auto log_capture = std::make_shared<llm::LogCaptureStub>();
  const std::vector<std::string> patterns = {"EndpointCreate failed", "devPhyId=3",
                                             "EID[0011223344556677:8899aabbccddeeff]",
                                             "Please check whether the endpoint address is valid and available"};
  for (const auto &pattern : patterns) {
    log_capture->AddCapturePattern(pattern);
  }
  log_capture->SetLevelInfo();
  llm::SlogStub::SetInstance(log_capture);

  const std::array<uint8_t, COMM_ADDR_EID_LEN> eid = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                                      0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
  EndpointDesc endpoint_desc = MakeUbEndpoint(COMM_PROTOCOL_UBG, eid);
  endpoint_desc.loc.device.devPhyId = 3;
  auto endpoint = Endpoint::Create(endpoint_desc);
  ASSERT_NE(endpoint, nullptr);
  SetEndpointCreateResult(1);

  Status st = endpoint->Initialize();

  EXPECT_NE(st, SUCCESS);
  EXPECT_TRUE(log_capture->WaitForAllPatternsCaptured(kCaptureLogTimeoutMs));
  for (const auto &pattern : patterns) {
    EXPECT_TRUE(log_capture->IsPatternCaptured(pattern)) << "Log pattern capture failed: " << pattern;
  }
  llm::SlogStub::SetInstance(nullptr);
}

TEST(EndpointStoreUt, MatchEndpointFailsForUbCtpWhenEidDiffers) {
  EndpointStore store;
  const std::array<uint8_t, COMM_ADDR_EID_LEN> eid = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
                                                      0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F};
  std::array<uint8_t, COMM_ADDR_EID_LEN> different_eid = eid;
  different_eid[COMM_ADDR_EID_LEN - 1] ^= 0x01U;

  EndpointHandle created_handle = nullptr;
  ASSERT_EQ(store.CreateEndpoint(MakeUbEndpoint(COMM_PROTOCOL_UBC_CTP, eid), created_handle), SUCCESS);
  ASSERT_NE(created_handle, nullptr);

  EndpointHandle matched_handle = reinterpret_cast<EndpointHandle>(kTestHandleSeed);
  auto matched = store.MatchEndpoint(MakeUbEndpoint(COMM_PROTOCOL_UBC_CTP, different_eid), matched_handle);
  EXPECT_EQ(matched, nullptr);
  EXPECT_EQ(matched_handle, reinterpret_cast<EndpointHandle>(kTestHandleSeed));

  EXPECT_EQ(store.Finalize(), SUCCESS);
}

TEST(EndpointStoreUt, MatchEndpointFailsForUbgWhenEidDiffers) {
  EndpointStore store;
  const std::array<uint8_t, COMM_ADDR_EID_LEN> eid = {0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x0a, 0xc0,
                                                      0x00, 0x00, 0x00, 0x00, 0x0a, 0x14, 0x02, 0x00};
  std::array<uint8_t, COMM_ADDR_EID_LEN> different_eid = eid;
  different_eid[COMM_ADDR_EID_LEN - 1] ^= 0x01U;

  EndpointHandle created_handle = nullptr;
  ASSERT_EQ(store.CreateEndpoint(MakeUbEndpoint(COMM_PROTOCOL_UBG, eid), created_handle), SUCCESS);
  ASSERT_NE(created_handle, nullptr);

  EndpointHandle matched_handle = reinterpret_cast<EndpointHandle>(kTestHandleSeed);
  auto matched = store.MatchEndpoint(MakeUbEndpoint(COMM_PROTOCOL_UBG, different_eid), matched_handle);
  EXPECT_EQ(matched, nullptr);
  EXPECT_EQ(matched_handle, reinterpret_cast<EndpointHandle>(kTestHandleSeed));

  EXPECT_EQ(store.Finalize(), SUCCESS);
}

TEST(EndpointStoreUt, MatchEndpointSucceedsForUbgWhenEidSame) {
  EndpointStore store;
  const std::array<uint8_t, COMM_ADDR_EID_LEN> eid = {0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x0a, 0x80,
                                                      0x00, 0x00, 0x00, 0x00, 0x0a, 0x14, 0x02, 0x00};

  EndpointHandle created_handle = nullptr;
  ASSERT_EQ(store.CreateEndpoint(MakeUbEndpoint(COMM_PROTOCOL_UBG, eid), created_handle), SUCCESS);
  ASSERT_NE(created_handle, nullptr);

  EndpointHandle matched_handle = reinterpret_cast<EndpointHandle>(kTestHandleSeed);
  auto matched = store.MatchEndpoint(MakeUbEndpoint(COMM_PROTOCOL_UBG, eid), matched_handle);
  EXPECT_NE(matched, nullptr);
  EXPECT_EQ(matched_handle, created_handle);

  EXPECT_EQ(store.Finalize(), SUCCESS);
}

TEST(EndpointStoreUt, MatchEndpointSucceedsForRoceIpv4) {
  EndpointStore store;
  const EndpointDesc endpoint = MakeRoceIpv4Endpoint("127.0.0.1");

  EndpointHandle created_handle = nullptr;
  ASSERT_EQ(store.CreateEndpoint(endpoint, created_handle), SUCCESS);
  ASSERT_NE(created_handle, nullptr);

  EndpointHandle matched_handle = nullptr;
  auto matched = store.MatchEndpoint(MakeRoceIpv4Endpoint("127.0.0.1"), matched_handle);
  ASSERT_NE(matched, nullptr);
  EXPECT_EQ(matched_handle, created_handle);

  EXPECT_EQ(store.Finalize(), SUCCESS);
}

TEST(EndpointStoreUt, MatchEndpointSucceedsForRoceIpv6) {
  EndpointStore store;
  const EndpointDesc endpoint = MakeRoceIpv6Endpoint("2001:db8::1");

  EndpointHandle created_handle = nullptr;
  ASSERT_EQ(store.CreateEndpoint(endpoint, created_handle), SUCCESS);
  ASSERT_NE(created_handle, nullptr);

  EndpointHandle matched_handle = nullptr;
  auto matched = store.MatchEndpoint(MakeRoceIpv6Endpoint("2001:db8::1"), matched_handle);
  ASSERT_NE(matched, nullptr);
  EXPECT_EQ(matched_handle, created_handle);

  EXPECT_EQ(store.Finalize(), SUCCESS);
}

TEST(EndpointStoreUt, MatchEndpointFailsForRoceWhenAddrTypeDiffers) {
  EndpointStore store;

  EndpointHandle created_handle = nullptr;
  ASSERT_EQ(store.CreateEndpoint(MakeRoceIpv4Endpoint("127.0.0.1"), created_handle), SUCCESS);
  ASSERT_NE(created_handle, nullptr);

  EndpointHandle matched_handle = nullptr;
  auto matched = store.MatchEndpoint(MakeRoceIpv6Endpoint("::1"), matched_handle);
  EXPECT_EQ(matched, nullptr);
  EXPECT_EQ(matched_handle, nullptr);

  EXPECT_EQ(store.Finalize(), SUCCESS);
}

TEST(EndpointStoreUt, MatchEndpointFailsForRoceWhenAddrTypeInvalid) {
  EndpointStore store;
  EndpointDesc endpoint{};
  endpoint.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  endpoint.protocol = COMM_PROTOCOL_ROCE;
  endpoint.commAddr.type = static_cast<CommAddrType>(kInvalidAddrType);

  EndpointHandle created_handle = nullptr;
  ASSERT_EQ(store.CreateEndpoint(endpoint, created_handle), SUCCESS);
  ASSERT_NE(created_handle, nullptr);

  EndpointHandle matched_handle = nullptr;
  auto matched = store.MatchEndpoint(endpoint, matched_handle);
  EXPECT_EQ(matched, nullptr);
  EXPECT_EQ(matched_handle, nullptr);

  EXPECT_EQ(store.Finalize(), SUCCESS);
}

TEST(EndpointStoreUt, EndpointDefaultHostVaMappingEnabledForDeviceUboeUbgAndUbCtp) {
  EndpointDesc uboe = MakeUbEndpoint(COMM_PROTOCOL_UBOE, {});
  EndpointDesc ubg = MakeUbEndpoint(COMM_PROTOCOL_UBG, {});
  EndpointDesc ub_ctp = MakeUbEndpoint(COMM_PROTOCOL_UBC_CTP, {});
  EndpointDesc ub_tp = MakeUbEndpoint(COMM_PROTOCOL_UBC_TP, {});
  EndpointDesc host_ub_ctp = MakeUbEndpoint(COMM_PROTOCOL_UBC_CTP, {});
  EndpointDesc host_ubg = MakeUbEndpoint(COMM_PROTOCOL_UBG, {});
  host_ub_ctp.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ubg.loc.locType = ENDPOINT_LOC_TYPE_HOST;

  EXPECT_TRUE(NeedHostVaMappingOf(uboe));
  EXPECT_TRUE(NeedHostVaMappingOf(ubg));
  EXPECT_TRUE(NeedHostVaMappingOf(ub_ctp));
  EXPECT_FALSE(NeedHostVaMappingOf(ub_tp));
  EXPECT_FALSE(NeedHostVaMappingOf(host_ub_ctp));
  EXPECT_FALSE(NeedHostVaMappingOf(host_ubg));
}

TEST(EndpointStoreUt, EndpointConfiguredHostVaMappingOverridesDefault) {
  EndpointDesc ub_ctp = MakeUbEndpoint(COMM_PROTOCOL_UBC_CTP, {});
  EndpointDesc host_ub_ctp = MakeUbEndpoint(COMM_PROTOCOL_UBC_CTP, {});
  host_ub_ctp.loc.locType = ENDPOINT_LOC_TYPE_HOST;

  EXPECT_FALSE(NeedHostVaMappingOf(ub_ctp, false));
  EXPECT_TRUE(NeedHostVaMappingOf(host_ub_ctp, true));
}

TEST(EndpointStoreUt, EndpointPairDisablesHostVaMappingForDeviceToHostUbCtp) {
  EndpointDesc device_ub_ctp = MakeUbEndpoint(COMM_PROTOCOL_UBC_CTP, {});
  EndpointDesc host_ub_ctp = MakeUbEndpoint(COMM_PROTOCOL_UBC_CTP, {});
  host_ub_ctp.loc.locType = ENDPOINT_LOC_TYPE_HOST;

  EXPECT_TRUE(NeedHostVaMappingOf(device_ub_ctp, device_ub_ctp));
  EXPECT_FALSE(NeedHostVaMappingOf(device_ub_ctp, host_ub_ctp));
  EXPECT_FALSE(NeedHostVaMappingOf(host_ub_ctp, device_ub_ctp));
  EXPECT_FALSE(NeedHostVaMappingOf(host_ub_ctp, host_ub_ctp));
}

TEST(EndpointStoreUt, EndpointPairKeepsHostVaMappingForDeviceUboe) {
  EndpointDesc device_uboe = MakeUbEndpoint(COMM_PROTOCOL_UBOE, {});
  EndpointDesc host_uboe = MakeUbEndpoint(COMM_PROTOCOL_UBOE, {});
  EndpointDesc device_ubg = MakeUbEndpoint(COMM_PROTOCOL_UBG, {});
  EndpointDesc host_ubg = MakeUbEndpoint(COMM_PROTOCOL_UBG, {});
  host_uboe.loc.locType = ENDPOINT_LOC_TYPE_HOST;
  host_ubg.loc.locType = ENDPOINT_LOC_TYPE_HOST;

  EXPECT_TRUE(NeedHostVaMappingOf(device_uboe, host_uboe));
  EXPECT_TRUE(NeedHostVaMappingOf(device_ubg, host_ubg));
}

// ExportMemDesc returns the descriptor bytes; once DeregisterMem freed the cached descriptor, the export is rejected.
TEST(EndpointStoreUt, ExportMemDescRejectedAfterDeregister) {
  auto endpoint = Endpoint::Create(MakeRoceIpv4Endpoint("127.0.0.1"));
  ASSERT_NE(endpoint, nullptr);
  ASSERT_EQ(endpoint->Initialize(), SUCCESS);

  int32_t buf = 0;
  CommMem mem{};
  mem.type = COMM_MEM_TYPE_DEVICE;
  mem.addr = &buf;
  mem.size = sizeof(buf);
  MemHandle handle = nullptr;
  ASSERT_EQ(endpoint->RegisterMem(nullptr, mem, handle), SUCCESS);

  HixlMemDesc desc{};
  std::vector<uint8_t> bytes;
  ASSERT_EQ(endpoint->ExportMemDesc(handle, desc, bytes), SUCCESS);
  EXPECT_FALSE(bytes.empty());
  EXPECT_EQ(desc.export_desc, nullptr);
  EXPECT_EQ(desc.export_len, 0U);

  ASSERT_EQ(endpoint->DeregisterMem(handle), SUCCESS);

  HixlMemDesc again{};
  std::vector<uint8_t> empty;
  EXPECT_EQ(endpoint->ExportMemDesc(handle, again, empty), PARAM_INVALID);
  EXPECT_TRUE(empty.empty());

  endpoint->Finalize();
}

TEST(EndpointStoreUt, FinalizePropagatesEndpointDestroyFailure) {
  EndpointStore store;
  EndpointHandle created_handle = nullptr;
  ASSERT_EQ(store.CreateEndpoint(MakeRoceIpv4Endpoint("127.0.0.1"), created_handle), SUCCESS);
  ASSERT_NE(created_handle, nullptr);

  SetNextEndpointDestroyFailure(static_cast<int32_t>(HcclResult::HCCL_E_INTERNAL));
  EXPECT_NE(store.Finalize(), SUCCESS);
}

}  // namespace hixl
