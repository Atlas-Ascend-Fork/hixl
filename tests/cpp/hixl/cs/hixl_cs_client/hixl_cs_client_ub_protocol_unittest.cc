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
 * @file hixl_cs_client_ub_protocol_unittest.cc
 * @brief HixlCSClient UB 设备客户端在不同协议与设备形态下的行为用例
 */

#include <cstdint>
#include <cstdlib>
#include <tuple>
#include <memory>
#include "slog_stub.h"
#include "cs/hixl_cs_client/hixl_cs_client_ub_test_helpers.h"

namespace hixl {

using namespace hixl_cs_client_ub_test;

// Verify that the channel factory keeps completion policy with the selected transport.
class HixlCSClientProtocolDeviceFixture : public HixlCSClientRuntimeArgsFixture,
                                          public testing::WithParamInterface<CommProtocol> {
 protected:
  EndpointDesc MakeLocalEndpoint() const override {
    return MakeDeviceEp(GetParam(), kDeviceDevId);
  }

  EndpointDesc MakeRemoteEndpoint() const override {
    return MakeLocalEndpoint();
  }
};

TEST_P(HixlCSClientProtocolDeviceFixture, CompletionPolicyAndKernelParametersMatchProtocol) {
  auto &channel = DevChannel(cli_);
  const bool value_wait = GetParam() != COMM_PROTOCOL_HCCS;
  EXPECT_EQ(channel.use_value_wait_, value_wait);
  EXPECT_EQ(channel.flag_mem_handle_ != nullptr, value_wait);
  EXPECT_TRUE(channel.notify_mem_handles_.empty());

  std::shared_ptr<TransferPool::SlotHandle> slot;
  ASSERT_EQ(channel.AcquireSharedSlot(slot), SUCCESS);
  DeviceCompleteHandle handle{};
  handle.shared_slot = slot;
  HixlOneSideOpParam param{};
  // A chunk at the batch boundary writes the slot primitive on every protocol, whatever its pooled flag is.
  ASSERT_EQ(channel.BuildDeviceChunkParam(handle, 1U, false, true, param), SUCCESS);
  EXPECT_EQ(param.use_notify_record, value_wait ? 0U : 1U);
  EXPECT_EQ(param.local_flag_addr, value_wait ? slot->flag_dev_addr : slot->notify_addr);
  EXPECT_EQ(param.flag_size, value_wait ? sizeof(uint64_t) : slot->notify_len);
  EXPECT_EQ(param.notify_id, value_wait ? 0U : slot->notify_id);
  EXPECT_NE(param.remote_flag_addr, 0U);
  param.use_notify_record = 0U;
  ASSERT_EQ(channel.BuildDeviceChunkParam(handle, 1U, false, false, param), SUCCESS);
  EXPECT_EQ(param.use_notify_record, value_wait ? 0U : 1U);
  EXPECT_EQ(param.local_flag_addr, 0U);
  EXPECT_EQ(param.remote_flag_addr, 0U);
  EXPECT_EQ(param.flag_size, 0U);
  EXPECT_EQ(param.notify_id, 0U);
  handle.shared_slot.reset();
  channel.ReleaseSharedSlotRef(slot);
}

TEST_P(HixlCSClientProtocolDeviceFixture, CompletionWaitIsQueuedBeforeHostFlagCopy) {
  auto &channel = DevChannel(cli_);
  auto desc = SetupBatchTransfer(false);
  std::shared_ptr<TransferPool::SlotHandle> slot;
  ASSERT_EQ(channel.AcquireSharedSlot(slot), SUCCESS);
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  const bool value_wait = GetParam() != COMM_PROTOCOL_HCCS;
  EXPECT_CALL(mock_acl, aclrtWaitAndResetNotify(testing::_, testing::_, testing::_)).Times(0);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_)).Times(0);
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_)).Times(0);
  {
    testing::InSequence sequence;
    if (value_wait) {
      void *addr = reinterpret_cast<void *>(static_cast<uintptr_t>(slot->flag_dev_addr));
      EXPECT_CALL(mock_acl, aclrtValueWait(addr, 1U, 0U, slot->stream)).WillOnce(testing::Return(ACL_SUCCESS));
      EXPECT_CALL(mock_acl, aclrtValueWrite(addr, 0U, 0U, slot->stream)).WillOnce(testing::Return(ACL_SUCCESS));
    } else {
      EXPECT_CALL(mock_acl, aclrtWaitAndResetNotify(slot->notify, slot->stream, testing::_))
          .WillOnce(testing::Return(ACL_SUCCESS));
    }
    EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, sizeof(uint64_t), slot->dev_const_one, sizeof(uint64_t),
                                           ACL_MEMCPY_DEVICE_TO_HOST, slot->stream))
        .WillOnce(testing::Return(ACL_SUCCESS));
  }
  void *complete_handle = nullptr;
  const Status ret = cli_.BatchPutAsync(&desc, 1U, &complete_handle);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  channel.ReleaseSharedSlotRef(slot);
  ASSERT_EQ(ret, SUCCESS);
  auto *handle = static_cast<DeviceCompleteHandle *>(complete_handle);
  *static_cast<uint64_t *>(handle->host_flag) = kDeviceFlagDoneValueForTest;
  HixlCompleteStatus status{};
  EXPECT_EQ(cli_.QueryCompleteStatus(complete_handle, &status), SUCCESS);
  EXPECT_EQ(status, HixlCompleteStatus::HIXL_COMPLETE_STATUS_COMPLETED);
}

// Creating a context makes it current on the calling thread. Destroying the current context clears it.
// The default ACL stub only allocates and frees the handles, so it cannot expose a leaked slot context.
class SlotRebuildAclStub : public ContextRecordingAclRuntimeStub {
 public:
  MOCK_METHOD(aclError, aclrtSynchronizeStreamWithTimeout, (aclrtStream, int32_t), (override));

  aclError aclrtCreateContext(aclrtContext *context, int32_t device_id) override {
    const aclError ret = llm::AclRuntimeStub::aclrtCreateContext(context, device_id);
    if (ret != ACL_SUCCESS) {
      return ret;
    }
    ++created_;
    return aclrtSetCurrentContext(*context);
  }

  aclError aclrtDestroyContext(aclrtContext context) override {
    aclrtContext current = nullptr;
    (void)aclrtGetCurrentContext(&current);
    if (current == context) {
      (void)aclrtSetCurrentContext(nullptr);
    }
    return llm::AclRuntimeStub::aclrtDestroyContext(context);
  }

  uint32_t created_{0U};
};

TEST_P(HixlCSClientProtocolDeviceFixture, SyncTimeoutRestoresCallerContextAfterSlotRebuild) {
  auto desc = SetupBatchTransfer(false);
  const aclrtContext caller_ctx = reinterpret_cast<aclrtContext>(0x1234U);
  SlotRebuildAclStub acl;
  ScopedAclStub uninstall(&acl);
  InstallContextRecorder(acl, caller_ctx);
  EXPECT_CALL(acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillOnce(testing::Return(ACL_ERROR_RT_STREAM_SYNC_TIMEOUT))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));

  ASSERT_EQ(cli_.BatchPutSync(&desc, 1U, 1U), TIMEOUT);
  ASSERT_EQ(acl.created_, 1U);
  aclrtContext current = nullptr;
  ASSERT_EQ(aclrtGetCurrentContext(&current), ACL_SUCCESS);
  EXPECT_EQ(current, caller_ctx);
  ASSERT_EQ(cli_.Destroy(), SUCCESS);
  ASSERT_EQ(aclrtGetCurrentContext(&current), ACL_SUCCESS);
  EXPECT_EQ(current, caller_ctx);
}

INSTANTIATE_TEST_SUITE_P(DeviceProtocols, HixlCSClientProtocolDeviceFixture,
                         testing::Values(COMM_PROTOCOL_HCCS, COMM_PROTOCOL_ROCE, COMM_PROTOCOL_UBC_TP,
                                         COMM_PROTOCOL_UBC_CTP, COMM_PROTOCOL_UBOE, COMM_PROTOCOL_UBG));

class HixlCSClientDeviceToHostFixture : public HixlCSClientDeviceFixture {
 protected:
  EndpointDesc MakeLocalEndpoint() const override {
    return MakeDeviceEp(COMM_PROTOCOL_UBC_CTP, kDeviceDevId);
  }

  EndpointDesc MakeRemoteEndpoint() const override {
    EndpointDesc endpoint = MakeDeviceEp(COMM_PROTOCOL_UBC_CTP, kDeviceDevId);
    endpoint.loc.locType = ENDPOINT_LOC_TYPE_HOST;
    return endpoint;
  }

  HixlOneSideOpDesc SetupDeviceToHostTransfer() {
    (void)cli_.mem_store_.RecordMemory(true, remote_buf_.data(), remote_buf_.size(), true, nullptr);
    (void)cli_.mem_store_.RecordMemory(false, local_buf_.data(), local_buf_.size());
    HixlOneSideOpDesc desc{};
    desc.remote_buf = remote_buf_.data();
    desc.local_buf = local_buf_.data();
    desc.len = kLen8;
    return desc;
  }
};

TEST_F(HixlCSClientDeviceToHostFixture, BatchTransferSyncUsesRemoteHostVa) {
  ASSERT_FALSE(cli_.local_endpoint_->NeedHostVaMapping());
  HixlOneSideOpDesc desc = SetupDeviceToHostTransfer();

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtSynchronizeStreamWithTimeout(testing::_, testing::_))
      .WillOnce(testing::Return(ACL_SUCCESS));
  const Status ret = cli_.BatchPutSync(&desc, 1, 100U);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  EXPECT_EQ(ret, SUCCESS);
}

TEST_F(HixlCSClientDeviceToHostFixture, BatchTransferAsyncUsesRemoteHostVa) {
  ASSERT_FALSE(cli_.local_endpoint_->NeedHostVaMapping());
  setenv("HIXL_UT_DEVICE_FLAG_HACK", "1", 1);
  HixlOneSideOpDesc desc = SetupDeviceToHostTransfer();

  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtMemcpyAsync(testing::_, testing::_, testing::_, testing::_, testing::_, testing::_))
      .WillRepeatedly(testing::Return(ACL_SUCCESS));
  void *query_handle = nullptr;
  const Status ret = cli_.BatchPutAsync(&desc, 1, &query_handle);
  llm::AclRuntimeStub::UnInstall(&mock_acl);

  ASSERT_EQ(ret, SUCCESS);
  ASSERT_NE(query_handle, nullptr);
  HixlCompleteStatus status = HixlCompleteStatus::HIXL_COMPLETE_STATUS_WAITING;
  EXPECT_EQ(PollUntilCompleted(cli_, query_handle, &status), SUCCESS);
}

class LegacySocAclRuntimeStub : public llm::AclRuntimeStub {
 public:
  explicit LegacySocAclRuntimeStub(const char *soc_name) : soc_name_(soc_name) {}

  const char *aclrtGetSocName() override {
    return soc_name_;
  }

 private:
  const char *soc_name_;
};

// The legacy Hcomm completion of a non-HCCS transfer reads the remote flag into the slot notify memory and waits
// for it from the host, which the runtime arena flow selects.
class HixlCSClientLegacyDeviceFixture : public HixlCSClientRuntimeArgsFixture,
                                        public testing::WithParamInterface<std::tuple<int32_t, const char *>> {
 protected:
  void SetUp() override {
    SetHcommVersionNum(std::get<0>(GetParam()));
    llm::AclRuntimeStub::SetInstance(std::make_shared<LegacySocAclRuntimeStub>(std::get<1>(GetParam())));
    HixlCSClientDeviceFixture::SetUp();
  }

  void TearDown() override {
    HixlCSClientDeviceFixture::TearDown();
    ResetHcommVersionStub();
    llm::AclRuntimeStub::Reset();
  }
};

TEST_P(HixlCSClientLegacyDeviceFixture, NonHccsReadsIntoNotifyAndWaitsForNotify) {
  EXPECT_FALSE(TransferPool::GetInstance(cli_.device_id_)->host_exception_enabled_);
  EXPECT_FALSE(DevChannel(cli_).use_value_wait_);
  auto desc = SetupBatchTransfer(false);
  MockAclRuntimeStub mock_acl;
  llm::AclRuntimeStub::Install(&mock_acl);
  EXPECT_CALL(mock_acl, aclrtWaitAndResetNotify(testing::_, testing::_, testing::_))
      .WillOnce(testing::Return(ACL_SUCCESS));
  EXPECT_CALL(mock_acl, aclrtValueWait(testing::_, testing::_, testing::_, testing::_)).Times(0);
  EXPECT_CALL(mock_acl, aclrtValueWrite(testing::_, testing::_, testing::_, testing::_)).Times(0);

  void *qh = nullptr;
  const Status ret = cli_.BatchPutAsync(&desc, 1U, &qh);
  llm::AclRuntimeStub::UnInstall(&mock_acl);
  ASSERT_EQ(ret, SUCCESS);
  ASSERT_NE(qh, nullptr);

  auto &handle = *static_cast<DeviceCompleteHandle *>(qh);
  ASSERT_NE(handle.shared_slot->notify_addr, 0U);
  HixlOneSideOpParam param{};
  ASSERT_EQ(DevChannel(cli_).BuildDeviceChunkParam(handle, 1U, false, true, param), SUCCESS);
  EXPECT_EQ(param.use_notify_record, 0U);
  EXPECT_EQ(param.local_flag_addr, handle.shared_slot->notify_addr);
  EXPECT_EQ(param.flag_size, handle.shared_slot->notify_len);
}

INSTANTIATE_TEST_SUITE_P(HcommBelow930, HixlCSClientLegacyDeviceFixture,
                         testing::Combine(testing::Values(90100000, 90200000, 90299999),
                                          testing::Values("Ascend950A")));

INSTANTIATE_TEST_SUITE_P(A2AndA3, HixlCSClientLegacyDeviceFixture,
                         testing::Combine(testing::Values(90300000), testing::Values("Ascend910B1", "Ascend910_9391")));

}  // namespace hixl
