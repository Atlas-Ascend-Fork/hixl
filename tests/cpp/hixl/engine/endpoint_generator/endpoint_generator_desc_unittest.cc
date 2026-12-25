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
 * @file endpoint_generator_desc_unittest.cc
 * @brief EndpointGenerator EndpointDesc 转换与过滤用例
 */

#include <gtest/gtest.h>

#include <limits>
#include <map>
#include <string>
#include <vector>
#include <cstdint>

#define private public
#undef private
#include "engine/endpoint_generator/endpoint_generator_test_helpers.h"

namespace hixl {

using namespace endpoint_generator_test;

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceRoceUseDeviceInfoTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolRoce;
  ep.comm_id = "127.0.0.1";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 3;
  ep.device_info.super_device_id = 7;
  ep.device_info.super_pod_id = 9;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_ROCE);
  EXPECT_EQ(endpoint.loc.locType, ENDPOINT_LOC_TYPE_DEVICE);
  EXPECT_EQ(endpoint.loc.device.devPhyId, 3U);
  EXPECT_EQ(endpoint.loc.device.superDevId, 7U);
  EXPECT_EQ(endpoint.loc.device.superPodIdx, 9U);
  EXPECT_EQ(endpoint.loc.device.serverIdx, 0U);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceFillsServerIdxFromServerId) {
  EndpointConfig ep;
  ep.protocol = kProtocolRoce;
  ep.comm_id = "127.0.0.1";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 3;
  ep.device_info.super_device_id = 7;
  ep.device_info.super_pod_id = 9;
  ep.device_info.server_id = 5;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(endpoint.loc.device.serverIdx, 5U);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceRejectsServerIdOutOfRange) {
  EndpointConfig ep;
  ep.protocol = kProtocolRoce;
  ep.comm_id = "127.0.0.1";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 3;
  ep.device_info.server_id = static_cast<int64_t>(std::numeric_limits<uint32_t>::max()) + 1;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceRoceIpv6UseDeviceInfoTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolRoce;
  ep.comm_id = "121::101";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 3;
  ep.device_info.super_device_id = 7;
  ep.device_info.super_pod_id = 9;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_ROCE);
  EXPECT_EQ(endpoint.commAddr.type, COMM_ADDR_TYPE_IP_V6);
  EXPECT_EQ(endpoint.loc.locType, ENDPOINT_LOC_TYPE_DEVICE);
  EXPECT_EQ(endpoint.loc.device.devPhyId, 3U);
  EXPECT_EQ(endpoint.loc.device.superDevId, 7U);
  EXPECT_EQ(endpoint.loc.device.superPodIdx, 9U);
  EXPECT_EQ(endpoint.loc.device.serverIdx, 0U);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceRoceMissingPhyIdFailsTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolRoce;
  ep.comm_id = "127.0.0.1";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = -1;
  ep.device_info.super_device_id = -1;
  ep.device_info.super_pod_id = -1;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceRoceInvalidIpTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolRoce;
  ep.comm_id = "not_an_ip";
  ep.placement = kPlacementDevice;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceUboeUseDeviceInfoTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolUboe;
  ep.comm_id = "127.0.0.2";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 4;
  ep.device_info.super_device_id = 6;
  ep.device_info.super_pod_id = 8;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_UBOE);
  EXPECT_EQ(endpoint.loc.locType, ENDPOINT_LOC_TYPE_DEVICE);
  EXPECT_EQ(endpoint.loc.device.devPhyId, 4U);
  EXPECT_EQ(endpoint.loc.device.superDevId, 6U);
  EXPECT_EQ(endpoint.loc.device.superPodIdx, 8U);
  EXPECT_EQ(endpoint.loc.device.serverIdx, 0U);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceRoceSuperDeviceIdOutOfRangeTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolRoce;
  ep.comm_id = "127.0.0.1";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 3;
  ep.device_info.super_device_id = static_cast<int64_t>(std::numeric_limits<uint32_t>::max()) + 1;
  ep.device_info.super_pod_id = 9;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceHccsUseDeviceInfoTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolHccs;
  ep.comm_id = "5";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 2;
  ep.device_info.super_device_id = 4;
  ep.device_info.super_pod_id = 8;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_HCCS);
  EXPECT_EQ(endpoint.loc.locType, ENDPOINT_LOC_TYPE_DEVICE);
  EXPECT_EQ(endpoint.commAddr.type, COMM_ADDR_TYPE_ID);
  EXPECT_EQ(endpoint.commAddr.id, 5U);
  EXPECT_EQ(endpoint.loc.device.devPhyId, 2U);
  EXPECT_EQ(endpoint.loc.device.superDevId, 4U);
  EXPECT_EQ(endpoint.loc.device.superPodIdx, 8U);
  EXPECT_EQ(endpoint.loc.device.serverIdx, 0U);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescUbmemParsesNumericCommId) {
  EndpointConfig ep;
  ep.protocol = kProtocolUbmem;
  ep.comm_id = "3";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 9;

  EndpointDesc endpoint{};
  ASSERT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_UB_MEM);
  EXPECT_EQ(endpoint.loc.locType, ENDPOINT_LOC_TYPE_DEVICE);
  EXPECT_EQ(endpoint.commAddr.type, COMM_ADDR_TYPE_ID);
  EXPECT_EQ(endpoint.commAddr.id, 3U);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescUbmemUsesPhyIdWhenCommIdNotNumeric) {
  EndpointConfig ep;
  ep.protocol = kProtocolUbmem;
  ep.comm_id = "10.10.10.1";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 7;

  EndpointDesc endpoint{};
  ASSERT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_UB_MEM);
  EXPECT_EQ(endpoint.loc.locType, ENDPOINT_LOC_TYPE_DEVICE);
  EXPECT_EQ(endpoint.commAddr.type, COMM_ADDR_TYPE_ID);
  EXPECT_EQ(endpoint.commAddr.id, 7U);
}

TEST_F(EndpointGeneratorUTest, FilterEndpointListRejectsHostUbmem) {
  std::map<AscendString, AscendString> options;
  options[hixl::OPTION_LOCAL_COMM_RES] = R"(
    {"version":"1.3","net_instance_id":"ubmem-host",
     "endpoint_list":[{"protocol":"ubmem","comm_id":"3","placement":"host"}]})";
  HixlOptions parsed;
  ASSERT_EQ(HixlOptions::Parse(options, parsed), SUCCESS);

  std::string local_comm_res;
  std::vector<EndpointConfig> endpoint_list;
  EXPECT_EQ(EndpointGenerator::BuildEndpointList(parsed, "127.0.0.1:26000", local_comm_res, endpoint_list),
            PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceHccsInvalidCommIdTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolHccs;
  ep.comm_id = "abc";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 2;
  ep.device_info.super_device_id = 4;
  ep.device_info.super_pod_id = 8;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceHccsRejectsLongCommIdTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolHccs;
  ep.comm_id = std::string(10000U, '1');
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 2;
  ep.device_info.super_device_id = 4;
  ep.device_info.super_pod_id = 8;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceHccsRejectsOutOfRangeCommIdTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolHccs;
  ep.comm_id = "4294967296";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 2;
  ep.device_info.super_device_id = 4;
  ep.device_info.super_pod_id = 8;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceUbParsesEidTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolUbCtp;
  ep.comm_id = "00010002000300040005000600070008";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 123;
  ep.device_info.super_device_id = 456;
  ep.device_info.super_pod_id = 789;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_UBC_CTP);
  EXPECT_EQ(endpoint.loc.locType, ENDPOINT_LOC_TYPE_DEVICE);
  EXPECT_EQ(endpoint.commAddr.type, COMM_ADDR_TYPE_EID);
  EXPECT_EQ(endpoint.commAddr.eid[0], 0x00);
  EXPECT_EQ(endpoint.commAddr.eid[1], 0x01);
  EXPECT_EQ(endpoint.commAddr.eid[14], 0x00);
  EXPECT_EQ(endpoint.commAddr.eid[15], 0x08);
  EXPECT_EQ(endpoint.loc.device.devPhyId, 123U);
  EXPECT_EQ(endpoint.loc.device.superDevId, 456U);
  EXPECT_EQ(endpoint.loc.device.superPodIdx, 789U);
  EXPECT_EQ(endpoint.loc.device.serverIdx, 0U);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceUbgParsesEidTest) {
  EndpointConfig ep{};
  ep.protocol = kProtocolUbRtp;
  ep.comm_id = "0000000000ff0ac0000000000a140200";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 13;
  ep.device_info.super_device_id = 14;
  ep.device_info.super_pod_id = 15;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_UBG);
  EXPECT_EQ(endpoint.commAddr.type, COMM_ADDR_TYPE_EID);
  EXPECT_EQ(endpoint.loc.device.devPhyId, 13U);
  EXPECT_EQ(endpoint.loc.device.superDevId, 14U);
  EXPECT_EQ(endpoint.loc.device.superPodIdx, 15U);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceUbgRejectsInvalidEidTest) {
  EndpointConfig ep{};
  ep.protocol = kProtocolUbRtp;
  ep.comm_id = "not-an-eid";
  ep.placement = kPlacementDevice;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceUbCtpParsesMixedCaseEidTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolUbCtp;
  ep.comm_id = "aBcD1234567890EfAbCdEf1234567890";
  ep.placement = kPlacementDevice;
  ep.device_info.phy_device_id = 9;

  EndpointDesc endpoint{};
  Status st = EndpointGenerator::ConvertToEndpointDesc(ep, endpoint);
  EXPECT_EQ(st, SUCCESS);
  EXPECT_EQ(endpoint.protocol, COMM_PROTOCOL_UBC_CTP);
  EXPECT_EQ(endpoint.commAddr.type, COMM_ADDR_TYPE_EID);
  EXPECT_EQ(endpoint.commAddr.eid[0], 0xAB);
  EXPECT_EQ(endpoint.commAddr.eid[1], 0xCD);
  EXPECT_EQ(endpoint.commAddr.eid[7], 0xEF);
  EXPECT_EQ(endpoint.commAddr.eid[15], 0x90);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceUbRejectsShortEidTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolUbCtp;
  ep.comm_id = "0001000200030004000500060007";
  ep.placement = kPlacementDevice;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceUbRejectsLongEidTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolUbCtp;
  ep.comm_id = "000100020003000400050006000700080009";
  ep.placement = kPlacementDevice;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceUbRejectsNonHexEidTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolUbCtp;
  ep.comm_id = "0001000200030004000500060007000g";
  ep.placement = kPlacementDevice;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

TEST_F(EndpointGeneratorUTest, ConvertToEndpointDescDeviceUbRejectsEmptyEidTest) {
  EndpointConfig ep;
  ep.protocol = kProtocolUbCtp;
  ep.comm_id = "";
  ep.placement = kPlacementDevice;

  EndpointDesc endpoint{};
  EXPECT_EQ(EndpointGenerator::ConvertToEndpointDesc(ep, endpoint), PARAM_INVALID);
}

}  // namespace hixl
