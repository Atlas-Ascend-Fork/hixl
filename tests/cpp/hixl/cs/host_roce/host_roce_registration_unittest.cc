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
 * @file host_roce_registration_unittest.cc
 * @brief HostRoce 内存注册与地址查找用例
 */

#include <gtest/gtest.h>
#include <thread>
#include <cstdint>
#include <cstddef>
#include <vector>
#include <memory>
#include <chrono>
#include <mutex>
#include <cstring>
#include "ascendcl_stub.h"
#include "common/ctrl_msg.h"
#include "common/scope_guard.h"
#include "cs/host_roce/host_roce_test_helpers.h"

namespace hixl {

using namespace host_roce_test;

namespace {
TEST_F(HostRoceUt, ReadAndLogicalRangeValidation) {
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[16]{};
  char remote[] = "ABCDEFGHIJKLMNO";
  MemHandle mem = nullptr;
  Memory(local, remote, sizeof(local), mem);
  HixlOneSideOpDesc op{remote + 2, local + 1, 7};
  ASSERT_EQ(channel->BatchGetSync(&op, 1, 2000), SUCCESS);
  EXPECT_EQ(std::memcmp(local + 1, remote + 2, 7), 0);
  op.len = 16;
  EXPECT_EQ(channel->BatchGetSync(&op, 1, 2000), PARAM_INVALID);
}
TEST_F(HostRoceUt, DuplicateLogicalRegistrationsShareMrAndImportReferenceCounts) {
  char local[16]{};
  CommMem mem{};
  mem.type = COMM_MEM_TYPE_HOST;
  mem.addr = local;
  mem.size = sizeof(local);
  MemHandle first = nullptr, second = nullptr;
  ASSERT_EQ(ep->RegisterMem("one", mem, first), SUCCESS);
  ASSERT_EQ(ep->RegisterMem("two", mem, second), SUCCESS);
  EXPECT_EQ(verbs->registrations, 1);
  std::vector<ExportedMemDesc> exported;
  ASSERT_EQ(ep->ExportMem(exported), SUCCESS);
  ASSERT_EQ(exported.size(), 2);
  CommMem imported{};
  for (int i = 0; i < 2; ++i)
    ASSERT_EQ(ep->ImportMem(exported[0].export_bytes.data(), static_cast<uint32_t>(exported[0].export_bytes.size()),
                            imported),
              SUCCESS);
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  HostRoceMemDesc found;
  EXPECT_EQ(ep->UnimportMem(exported[0].export_bytes.data(), static_cast<uint32_t>(exported[0].export_bytes.size())),
            SUCCESS);
  EXPECT_EQ(native->FindRemote(reinterpret_cast<uint64_t>(local), sizeof(local), found), SUCCESS);
  EXPECT_EQ(ep->UnimportMem(exported[0].export_bytes.data(), static_cast<uint32_t>(exported[0].export_bytes.size())),
            SUCCESS);
  EXPECT_EQ(native->FindRemote(reinterpret_cast<uint64_t>(local), sizeof(local), found), PARAM_INVALID);
  EXPECT_EQ(ep->DeregisterMem(first), SUCCESS);
  std::shared_ptr<HostRoceLocalMemory> remaining;
  EXPECT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(local), sizeof(local), remaining), SUCCESS);
  remaining.reset();
  EXPECT_EQ(ep->DeregisterMem(second), SUCCESS);
  EXPECT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(local), sizeof(local), remaining), PARAM_INVALID);
}
TEST_F(HostRoceUt, LocalAddressLookupPreservesNestedRangesAndRemovesUnregisteredEntries) {
  char local[128]{};
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  CommMem memory{COMM_MEM_TYPE_HOST, local, 96};
  MemHandle outer = nullptr, inner = nullptr, same_start = nullptr, later = nullptr;
  ASSERT_EQ(ep->RegisterMem("outer", memory, outer), SUCCESS);
  memory = {COMM_MEM_TYPE_HOST, local + 16, 8};
  ASSERT_EQ(ep->RegisterMem("inner", memory, inner), SUCCESS);
  memory = {COMM_MEM_TYPE_HOST, local, 8};
  ASSERT_EQ(ep->RegisterMem("same-start", memory, same_start), SUCCESS);
  memory = {COMM_MEM_TYPE_HOST, local + 64, 8};
  ASSERT_EQ(ep->RegisterMem("later", memory, later), SUCCESS);
  std::shared_ptr<HostRoceLocalMemory> found;
  ASSERT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(local + 20), 60, found), SUCCESS);
  EXPECT_EQ(found->memory.addr, local);
  EXPECT_EQ(found->memory.size, 96);
  found.reset();
  ASSERT_EQ(ep->DeregisterMem(outer), SUCCESS);
  EXPECT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(local + 20), 60, found), PARAM_INVALID);
  ASSERT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(local + 20), 4, found), SUCCESS);
  EXPECT_EQ(found->memory.addr, local + 16);
  ASSERT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(local), 8, found), SUCCESS);
  EXPECT_EQ(found->memory.size, 8);
}
TEST_F(HostRoceUt, RemoteAddressLookupPreservesNestedRangesRefcountsAndAddressReuse) {
  char remote[128]{};
  const auto base = reinterpret_cast<uint64_t>(remote);
  const auto outer = EncodeHostRoceMem({base, 96, 900, 901, COMM_MEM_TYPE_HOST});
  const auto inner = EncodeHostRoceMem({base + 16, 8, 100, 101, COMM_MEM_TYPE_HOST});
  const auto same_start = EncodeHostRoceMem({base, 8, 800, 801, COMM_MEM_TYPE_HOST});
  const auto later = EncodeHostRoceMem({base + 64, 8, 50, 51, COMM_MEM_TYPE_HOST});
  CommMem imported{};
  for (const auto *wire : {&outer, &inner, &same_start, &later, &outer})
    ASSERT_EQ(ep->ImportMem(wire->data(), wire->size(), imported), SUCCESS);
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  HostRoceMemDesc found;
  ASSERT_EQ(native->FindRemote(base + 20, 60, found), SUCCESS);
  EXPECT_EQ(found.rkey, 901);
  ASSERT_EQ(ep->UnimportMem(outer.data(), outer.size()), SUCCESS);
  EXPECT_EQ(native->FindRemote(base + 20, 60, found), SUCCESS);
  ASSERT_EQ(ep->UnimportMem(outer.data(), outer.size()), SUCCESS);
  EXPECT_EQ(native->FindRemote(base + 20, 60, found), PARAM_INVALID);
  ASSERT_EQ(native->FindRemote(base + 20, 4, found), SUCCESS);
  EXPECT_EQ(found.rkey, 101);
  ASSERT_EQ(native->FindRemote(base, 8, found), SUCCESS);
  EXPECT_EQ(found.rkey, 801);
  const auto replacement = EncodeHostRoceMem({base, 96, 700, 701, COMM_MEM_TYPE_HOST});
  ASSERT_EQ(ep->ImportMem(replacement.data(), replacement.size(), imported), SUCCESS);
  ASSERT_EQ(native->FindRemote(base + 20, 60, found), SUCCESS);
  EXPECT_EQ(found.rkey, 701);
}
TEST_F(HostRoceUt, AddressLookupRejectsGapsAdjacentRangeCrossingsAndOverflow) {
  char memory[32]{};
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  const auto base = reinterpret_cast<uint64_t>(memory);
  for (uint64_t offset : {0U, 8U, 24U}) {
    CommMem local{COMM_MEM_TYPE_HOST, memory + offset, 8};
    MemHandle handle = nullptr;
    ASSERT_EQ(ep->RegisterMem("range", local, handle), SUCCESS);
    const auto wire = EncodeHostRoceMem({base + offset, 8, offset + 1, 20, COMM_MEM_TYPE_HOST});
    CommMem imported{};
    ASSERT_EQ(ep->ImportMem(wire.data(), wire.size(), imported), SUCCESS);
  }
  std::shared_ptr<HostRoceLocalMemory> local;
  HostRoceMemDesc remote;
  EXPECT_EQ(native->FindLocal(base + 8, 8, local), SUCCESS);
  EXPECT_EQ(native->FindRemote(base + 8, 8, remote), SUCCESS);
  for (const auto address : {base - 1, base + 4, base + 16, base + 32, UINT64_MAX - 1}) {
    EXPECT_EQ(native->FindLocal(address, 8, local), PARAM_INVALID);
    EXPECT_EQ(native->FindRemote(address, 8, remote), PARAM_INVALID);
  }
}
TEST_F(HostRoceUt, OutOfOrderQueriesKeepIndependentRequestsAndMemoryReferences) {
  verbs->qp_capacity = 128;
  verbs->hold_completions = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);
  char local[16] = "independent-ops";
  char remote[16]{};
  MemHandle mem = nullptr;
  Memory(local, remote, 16, mem);
  HixlOneSideOpDesc op{remote, local, sizeof(local)};
  void *first = nullptr, *second = nullptr;
  ASSERT_EQ(channel->BatchPutAsync(&op, 1, &first), SUCCESS);
  ASSERT_EQ(channel->BatchGetAsync(&op, 1, &second), SUCCESS);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (verbs->PostCount() < 4U) {
    ASSERT_LT(std::chrono::steady_clock::now(), deadline);
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }
  EXPECT_NE(ep->DeregisterMem(mem), SUCCESS);
  verbs->hold_completions = false;
  HixlCompleteStatus status{};
  ASSERT_EQ(WaitChannelAsync(channel, second, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  ASSERT_EQ(WaitChannelAsync(channel, first, status), SUCCESS);
  EXPECT_EQ(status, HIXL_COMPLETE_STATUS_COMPLETED);
  EXPECT_EQ(channel->QueryCompleteStatus(first, &status), PARAM_INVALID);
  EXPECT_EQ(ep->DeregisterMem(mem), SUCCESS);
}
class AllocationRangeStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtPointerGetAttributes(const void *, aclrtPtrAttributes *attributes) override {
    ++attr_calls;
    if (attr_result != ACL_SUCCESS) {
      return attr_result;
    }
    attributes->location.type = location_type;
    attributes->location.id = location_id;
    return ACL_SUCCESS;
  }
  aclError aclrtGetDevice(int32_t *device_id) override {
    ++device_calls;
    if (device_result != ACL_SUCCESS) {
      return device_result;
    }
    *device_id = current_device_id;
    return ACL_SUCCESS;
  }
  aclError aclrtMemGetAddressRange(void *, void **base, size_t *size) override {
    ++range_calls;
    if (range_result != ACL_SUCCESS) {
      return range_result;
    }
    *base = allocation;
    *size = bytes;
    return ACL_SUCCESS;
  }
  void *allocation{nullptr};
  size_t bytes{0};
  aclrtMemLocationType location_type{ACL_MEM_LOCATION_TYPE_DEVICE};
  uint32_t location_id{0U};
  int32_t current_device_id{0};
  aclError attr_result{ACL_SUCCESS};
  aclError device_result{ACL_SUCCESS};
  aclError range_result{ACL_SUCCESS};
  int attr_calls{0};
  int device_calls{0};
  int range_calls{0};
};
TEST_F(HostRoceUt, DeviceRegistrationUsesDeclaredSpanWithoutAddressRange) {
  char allocation[64]{};
  auto runtime = std::make_shared<AllocationRangeStub>();
  runtime->allocation = allocation;
  runtime->bytes = sizeof(allocation);
  runtime->location_id = 3U;
  runtime->range_result = ACL_ERROR_RT_INTERNAL_ERROR;
  llm::AclRuntimeStub::SetInstance(runtime);
  ScopeGuard reset([] { llm::AclRuntimeStub::Reset(); });
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  native->Device()->resolve_device_memory = true;
  CommMem memory{COMM_MEM_TYPE_DEVICE, allocation + 4, 8};
  MemHandle first = nullptr, duplicate = nullptr, second = nullptr;
  ASSERT_EQ(ep->RegisterMem("a", memory, first), SUCCESS);
  EXPECT_EQ(runtime->attr_calls, 1);
  EXPECT_EQ(runtime->range_calls, 0);
  EXPECT_TRUE(verbs->last_registered_device_memory.load());
  EXPECT_EQ(verbs->last_registered_memory_device.load(), 3U);
  ASSERT_EQ(ep->RegisterMem("a_dup", memory, duplicate), SUCCESS);
  EXPECT_EQ(verbs->registrations, 1);
  memory.addr = allocation + 16;
  ASSERT_EQ(ep->RegisterMem("b", memory, second), SUCCESS);
  EXPECT_EQ(runtime->range_calls, 0);
  EXPECT_EQ(verbs->registrations, 2);
  std::shared_ptr<HostRoceLocalMemory> found;
  ASSERT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(allocation + 4), 8, found), SUCCESS);
  EXPECT_EQ(found->mr->base, reinterpret_cast<uint64_t>(allocation + 4));
  EXPECT_EQ(found->mr->size, 8U);
  EXPECT_EQ(found->mr->memory_device, 3U);
  ASSERT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(allocation + 16), 8, found), SUCCESS);
  EXPECT_EQ(found->mr->base, reinterpret_cast<uint64_t>(allocation + 16));
  EXPECT_EQ(found->mr->size, 8U);
  EXPECT_EQ(found->mr->memory_device, 3U);
  EXPECT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(allocation + 12), 1, found), PARAM_INVALID);
  std::vector<ExportedMemDesc> exported;
  ASSERT_EQ(ep->ExportMem(exported), SUCCESS);
  for (const auto &wire : exported) {
    HostRoceMemDesc desc;
    ASSERT_EQ(DecodeHostRoceMem(wire.export_bytes.data(), static_cast<uint32_t>(wire.export_bytes.size()), desc),
              SUCCESS);
    EXPECT_EQ(desc.size, 8U);
  }
}
TEST_F(HostRoceUt, RegistrationRangeSkipsAddressRangeAndUbSegmentForNonDeviceAttributes) {
  char buf[64]{};
  auto runtime = std::make_shared<AllocationRangeStub>();
  runtime->location_type = ACL_MEM_LOCATION_TYPE_HOST;
  runtime->location_id = 2U;
  llm::AclRuntimeStub::SetInstance(runtime);
  ScopeGuard reset([] { llm::AclRuntimeStub::Reset(); });
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  native->Device()->resolve_device_memory = true;
  CommMem first_mem{COMM_MEM_TYPE_DEVICE, buf + 4, 8};
  MemHandle first = nullptr;
  ASSERT_EQ(ep->RegisterMem("host_reg", first_mem, first), SUCCESS);
  EXPECT_EQ(runtime->attr_calls, 1);
  EXPECT_EQ(runtime->range_calls, 0);
  EXPECT_FALSE(verbs->last_registered_device_memory.load());
  EXPECT_EQ(verbs->last_registered_memory_device.load(), UINT32_MAX);
  std::shared_ptr<HostRoceLocalMemory> found;
  ASSERT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(buf + 4), 8, found), SUCCESS);
  EXPECT_EQ(found->memory.type, COMM_MEM_TYPE_HOST);
  EXPECT_EQ(found->mr->base, reinterpret_cast<uint64_t>(buf + 4));
  EXPECT_EQ(found->mr->size, 8U);
  EXPECT_EQ(found->mr->memory_device, UINT32_MAX);

  runtime->location_type = ACL_MEM_LOCATION_TYPE_UNREGISTERED;
  CommMem second_mem{COMM_MEM_TYPE_DEVICE, buf + 20, 12};
  MemHandle second = nullptr;
  ASSERT_EQ(ep->RegisterMem("unreg", second_mem, second), SUCCESS);
  EXPECT_EQ(runtime->attr_calls, 2);
  EXPECT_EQ(runtime->range_calls, 0);
  EXPECT_FALSE(verbs->last_registered_device_memory.load());
  EXPECT_EQ(verbs->last_registered_memory_device.load(), UINT32_MAX);
  ASSERT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(buf + 20), 12, found), SUCCESS);
  EXPECT_EQ(found->memory.type, COMM_MEM_TYPE_HOST);
  EXPECT_EQ(found->mr->base, reinterpret_cast<uint64_t>(buf + 20));
  EXPECT_EQ(found->mr->size, 12U);
  EXPECT_EQ(found->mr->memory_device, UINT32_MAX);

  found.reset();
  ASSERT_EQ(ep->DeregisterMem(first), SUCCESS);
  ASSERT_EQ(ep->DeregisterMem(second), SUCCESS);
  {
    std::lock_guard<std::mutex> lock(native->Device()->memory_mutex);
    EXPECT_TRUE(native->Device()->registrations.empty());
  }
}
// 导出的本地内存描述应当是设备内存类型
void ExpectLocalExportedAsDeviceMemory(const EndpointPtr &ep) {
  std::vector<ExportedMemDesc> exported;
  ASSERT_EQ(ep->ExportMem(exported), SUCCESS);
  bool saw_local_export = false;
  for (const auto &item : exported) {
    if (item.desc.tag == "local") {
      HostRoceMemDesc wire{};
      ASSERT_EQ(DecodeHostRoceMem(item.export_bytes.data(), static_cast<uint32_t>(item.export_bytes.size()), wire),
                SUCCESS);
      EXPECT_EQ(wire.type, static_cast<uint32_t>(COMM_MEM_TYPE_DEVICE));
      saw_local_export = true;
    }
  }
  EXPECT_TRUE(saw_local_export);
}
TEST_F(HostRoceUt, RegistrationRangeFallsBackToDeclaredDeviceMemoryOnAttributesFailure) {
  auto runtime = std::make_shared<AllocationRangeStub>();
  runtime->attr_result = ACL_ERROR_RT_INTERNAL_ERROR;
  runtime->current_device_id = 4;
  llm::AclRuntimeStub::SetInstance(runtime);
  ScopeGuard reset([] { llm::AclRuntimeStub::Reset(); });
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  native->Device()->resolve_device_memory = true;
  auto channel = NewTransferChannel();
  ASSERT_NE(channel, nullptr);

  char allocation[64]{};
  runtime->allocation = allocation;
  runtime->bytes = sizeof(allocation);
  char remote_a[16] = "attr-fail-dev1";
  MemHandle handle_a = nullptr;
  Memory(allocation + 4, remote_a, sizeof(remote_a), handle_a, COMM_MEM_TYPE_DEVICE);
  EXPECT_EQ(runtime->attr_calls, 1);
  EXPECT_EQ(runtime->device_calls, 1);
  EXPECT_EQ(runtime->range_calls, 0);
  EXPECT_TRUE(verbs->last_registered_device_memory.load());
  EXPECT_EQ(verbs->last_registered_memory_device.load(), 4U);

  std::shared_ptr<HostRoceLocalMemory> found;
  ASSERT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(allocation + 4), sizeof(remote_a), found), SUCCESS);
  EXPECT_EQ(found->memory.type, COMM_MEM_TYPE_DEVICE);
  EXPECT_EQ(found->mr->base, reinterpret_cast<uint64_t>(allocation + 4));
  EXPECT_EQ(found->mr->size, sizeof(remote_a));
  EXPECT_EQ(found->mr->memory_device, 4U);

  ASSERT_NO_FATAL_FAILURE(ExpectLocalExportedAsDeviceMemory(ep));

  const HixlOneSideOpDesc op_a{remote_a, allocation + 4, sizeof(remote_a)};
  ASSERT_EQ(channel->BatchGetSync(&op_a, 1, 2000), SUCCESS);
  EXPECT_STREQ(allocation + 4, remote_a);
  EXPECT_EQ(verbs->flushed_devices, (std::vector<uint32_t>{4U}));

  // If aclrtGetDevice fails in the fallback path, registration fails without creating an MR.
  runtime->device_result = ACL_ERROR_RT_INTERNAL_ERROR;
  char local_c[16]{};
  CommMem bad_mem{COMM_MEM_TYPE_DEVICE, local_c, sizeof(local_c)};
  MemHandle bad_handle = nullptr;
  EXPECT_NE(ep->RegisterMem("dev_fail", bad_mem, bad_handle), SUCCESS);

  found.reset();
  ASSERT_EQ(ep->DeregisterMem(handle_a), SUCCESS);
  ASSERT_EQ(channel->Destroy(), SUCCESS);
  {
    std::lock_guard<std::mutex> lock(native->Device()->memory_mutex);
    EXPECT_TRUE(native->Device()->registrations.empty());
  }
}
TEST_F(HostRoceUt, FailedDeregistrationKeepsLogicalRegistrationForRetry) {
  char local[16]{};
  CommMem memory{COMM_MEM_TYPE_HOST, local, sizeof(local)};
  MemHandle handle = nullptr;
  ASSERT_EQ(ep->RegisterMem("data", memory, handle), SUCCESS);
  verbs->deregister_result = FAILED;
  EXPECT_NE(ep->DeregisterMem(handle), SUCCESS);
  HixlMemDesc desc;
  EXPECT_EQ(ep->GetMemDesc(handle, desc), SUCCESS);
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  std::shared_ptr<HostRoceLocalMemory> found;
  EXPECT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(local), sizeof(local), found), SUCCESS);
  found.reset();
  verbs->deregister_result = SUCCESS;
  EXPECT_EQ(ep->DeregisterMem(handle), SUCCESS);
  EXPECT_EQ(native->FindLocal(reinterpret_cast<uint64_t>(local), sizeof(local), found), PARAM_INVALID);
}
TEST_F(HostRoceUt, MultiPeerRemoteImportAllowsCollidingRegistrationIds) {
  char peer_a[8]{};
  char peer_b[8]{};
  const auto desc_a = EncodeHostRoceMem({reinterpret_cast<uint64_t>(peer_a), 8, 1, 101, COMM_MEM_TYPE_HOST});
  const auto desc_b = EncodeHostRoceMem({reinterpret_cast<uint64_t>(peer_b), 8, 1, 202, COMM_MEM_TYPE_HOST});
  CommMem imported{};
  ASSERT_EQ(ep->ImportMem(desc_a.data(), desc_a.size(), imported), SUCCESS);
  ASSERT_EQ(ep->ImportMem(desc_b.data(), desc_b.size(), imported), SUCCESS);
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  HostRoceMemDesc found{};
  ASSERT_EQ(native->FindRemote(reinterpret_cast<uint64_t>(peer_a), 8, found), SUCCESS);
  EXPECT_EQ(found.rkey, 101U);
  ASSERT_EQ(native->FindRemote(reinterpret_cast<uint64_t>(peer_b), 8, found), SUCCESS);
  EXPECT_EQ(found.rkey, 202U);
  EXPECT_EQ(ep->UnimportMem(desc_a.data(), desc_a.size()), SUCCESS);
  EXPECT_EQ(ep->UnimportMem(desc_b.data(), desc_b.size()), SUCCESS);
}
TEST_F(HostRoceUt, DeregisteredMrErasesWeakCacheEntry) {
  auto *native = dynamic_cast<HostRoceEndpoint *>(ep.get());
  ASSERT_NE(native, nullptr);
  char buf_a[16]{};
  char buf_b[16]{};
  CommMem mem_a{COMM_MEM_TYPE_HOST, buf_a, sizeof(buf_a)};
  CommMem mem_b{COMM_MEM_TYPE_HOST, buf_b, sizeof(buf_b)};
  MemHandle handle_a = nullptr;
  MemHandle handle_b = nullptr;
  ASSERT_EQ(ep->RegisterMem("a", mem_a, handle_a), SUCCESS);
  ASSERT_EQ(ep->RegisterMem("b", mem_b, handle_b), SUCCESS);
  {
    std::lock_guard<std::mutex> lock(native->Device()->memory_mutex);
    EXPECT_EQ(native->Device()->registrations.size(), 2U);
  }
  ASSERT_EQ(ep->DeregisterMem(handle_a), SUCCESS);
  {
    std::lock_guard<std::mutex> lock(native->Device()->memory_mutex);
    EXPECT_EQ(native->Device()->registrations.size(), 1U);
  }
  ASSERT_EQ(ep->DeregisterMem(handle_b), SUCCESS);
  {
    std::lock_guard<std::mutex> lock(native->Device()->memory_mutex);
    EXPECT_TRUE(native->Device()->registrations.empty());
  }
}
}  // namespace

}  // namespace hixl
