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
#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>
#include "ascendcl_stub.h"
#include "cs/host_register_proxy.h"
#include "hixl/hixl_types.h"

namespace hixl {

namespace {

constexpr uint64_t kTestMemSize = 1024U;

// 使用静态变量生成唯一的设备 ID，需小于 kMaxDevPhyId
int32_t GetUniqueDevPhyId() {
  static int32_t dev_id = 10;  // 从10开始，避免与其它用例使用的 0 冲突
  if (dev_id >= static_cast<int32_t>(kMaxDevPhyId)) {
    ADD_FAILURE() << "The device ids of the HostRegisterProxy tests are used up, max=" << kMaxDevPhyId;
  }
  return dev_id++;
}

}  // namespace

class HostRegisterProxyTest : public ::testing::Test {
 protected:
  void TearDown() override {}
};

// 测试注销未注册的地址（应该返回 SUCCESS）
TEST_F(HostRegisterProxyTest, UnregisterUnregisteredAddress) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;

  // 尝试注销未注册的地址
  // 根据代码实现，未注册的地址会直接返回 SUCCESS（不会调用 aclrtHostUnregister）
  Status ret = HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr);
  EXPECT_EQ(ret, SUCCESS);
}

// 测试获取已注册的设备地址成功
TEST_F(HostRegisterProxyTest, GetRegisteredDeviceAddrSuccess) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr = nullptr;

  // 先注册
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);
  ASSERT_NE(device_addr, nullptr);

  // 获取设备地址
  void *retrieved_dev_addr = nullptr;
  Status ret = HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, retrieved_dev_addr);

  EXPECT_EQ(ret, SUCCESS);
  EXPECT_EQ(retrieved_dev_addr, device_addr);
}

// 测试获取未注册地址的设备地址失败
TEST_F(HostRegisterProxyTest, GetRegisteredDeviceAddrFailOnUnregistered) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr = nullptr;

  // 直接获取未注册地址的设备地址
  Status ret = HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, device_addr);

  EXPECT_NE(ret, SUCCESS);
}

// 测试空指针参数
TEST_F(HostRegisterProxyTest, RegisterFailOnNullptr) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  void *device_addr = nullptr;

  Status ret = HostRegisterProxy::RegisterByDev(dev_phy_id, nullptr, kTestMemSize, device_addr);

  EXPECT_EQ(ret, PARAM_INVALID);
}

// 测试多个地址注册到同一设备
TEST_F(HostRegisterProxyTest, RegisterMultipleAddresses) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data1 = 42;
  int32_t test_data2 = 43;
  void *host_addr1 = &test_data1;
  void *host_addr2 = &test_data2;
  void *device_addr1 = nullptr;
  void *device_addr2 = nullptr;

  // 注册第一个地址
  Status ret1 = HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr1, kTestMemSize, device_addr1);
  EXPECT_EQ(ret1, SUCCESS);
  EXPECT_NE(device_addr1, nullptr);

  // 注册第二个地址
  Status ret2 = HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr2, kTestMemSize, device_addr2);
  EXPECT_EQ(ret2, SUCCESS);
  EXPECT_NE(device_addr2, nullptr);
}

// 测试重复注册同一地址（应该返回缓存的设备地址）
TEST_F(HostRegisterProxyTest, RegisterSameAddressTwice) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr1 = nullptr;
  void *device_addr2 = nullptr;

  // 第一次注册
  Status ret1 = HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr1);
  EXPECT_EQ(ret1, SUCCESS);
  ASSERT_NE(device_addr1, nullptr);

  // 第二次注册同一地址（应返回缓存的地址）
  Status ret2 = HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr2);
  EXPECT_EQ(ret2, SUCCESS);
  EXPECT_EQ(device_addr2, device_addr1);  // 应该返回相同的设备地址
}

// 测试不同设备 ID 的注册
TEST_F(HostRegisterProxyTest, RegisterOnDifferentDevices) {
  const int32_t dev_phy_id1 = GetUniqueDevPhyId();
  const int32_t dev_phy_id2 = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr1 = nullptr;
  void *device_addr2 = nullptr;

  // 在设备1上注册
  Status ret1 = HostRegisterProxy::RegisterByDev(dev_phy_id1, host_addr, kTestMemSize, device_addr1);
  EXPECT_EQ(ret1, SUCCESS);
  EXPECT_NE(device_addr1, nullptr);

  // 在设备2上注册同一地址
  Status ret2 = HostRegisterProxy::RegisterByDev(dev_phy_id2, host_addr, kTestMemSize, device_addr2);
  EXPECT_EQ(ret2, SUCCESS);
  EXPECT_NE(device_addr2, nullptr);
}

// ========== 引用计数相关测试 ==========

// 测试多次注册后单次注销，内存仍有效
TEST_F(HostRegisterProxyTest, RefCntPartialUnregister) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr = nullptr;

  // 注册 3 次
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);
  ASSERT_NE(device_addr, nullptr);

  // 注销 1 次，ref_cnt 应为 2
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);

  // 内存应仍有效，可以获取 device_addr
  void *retrieved_dev_addr = nullptr;
  EXPECT_EQ(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, retrieved_dev_addr), SUCCESS);
  EXPECT_EQ(retrieved_dev_addr, device_addr);

  // 清理剩余引用
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
}

// 测试多次注册后多次注销，只有全部注销后内存才释放
TEST_F(HostRegisterProxyTest, RefCntFullUnregister) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr = nullptr;
  constexpr int kRegisterCount = 3;

  // 注册 N 次
  for (int i = 0; i < kRegisterCount; ++i) {
    ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);
  }
  ASSERT_NE(device_addr, nullptr);

  // 注销 N-1 次，内存仍有效
  for (int i = 0; i < kRegisterCount - 1; ++i) {
    EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
  }
  void *retrieved_dev_addr = nullptr;
  EXPECT_EQ(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, retrieved_dev_addr), SUCCESS);

  // 第 N 次注销，内存释放
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);

  // 无法再获取 device_addr
  EXPECT_NE(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, retrieved_dev_addr), SUCCESS);
}

// 测试重复注册但 size 不同，返回错误
TEST_F(HostRegisterProxyTest, RefCntRegisterWithDifferentSize) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr1 = nullptr;
  void *device_addr2 = nullptr;

  // 首次注册
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr1), SUCCESS);
  ASSERT_NE(device_addr1, nullptr);

  // 用不同 size 再次注册，应返回错误
  constexpr uint64_t kDifferentSize = 2048U;
  Status ret = HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kDifferentSize, device_addr2);
  EXPECT_EQ(ret, PARAM_INVALID);

  // 原注册仍有效
  void *retrieved_dev_addr = nullptr;
  EXPECT_EQ(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, retrieved_dev_addr), SUCCESS);
  EXPECT_EQ(retrieved_dev_addr, device_addr1);

  // 清理
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
}

// 测试重复注销（超过注册次数）
TEST_F(HostRegisterProxyTest, RefCntOverUnregister) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr = nullptr;

  // 注册 1 次
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);

  // 注销 1 次，内存释放
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);

  // 再次注销未注册的地址，应返回 SUCCESS
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
}

// 测试设备 ID 达到上限时返回参数错误，上限以内最后一个设备 ID 仍可注册
TEST_F(HostRegisterProxyTest, RegisterFailOnDevPhyIdOutOfRange) {
  int32_t test_data = 42;
  void *device_addr = nullptr;

  Status ret = HostRegisterProxy::RegisterByDev(kMaxDevPhyId, &test_data, kTestMemSize, device_addr);
  EXPECT_EQ(ret, PARAM_INVALID);
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(kMaxDevPhyId, &test_data), PARAM_INVALID);
  EXPECT_EQ(HostRegisterProxy::GetRegisteredDeviceAddrByDev(kMaxDevPhyId, &test_data, device_addr), PARAM_INVALID);

  EXPECT_EQ(HostRegisterProxy::RegisterByDev(kMaxDevPhyId - 1, &test_data, kTestMemSize, device_addr), SUCCESS);
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(kMaxDevPhyId - 1, &test_data), SUCCESS);
}

// 测试同一设备上并发注册、注销与查询
TEST_F(HostRegisterProxyTest, ConcurrentRegisterUnregisterAndQuery) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  constexpr int32_t kThreadNum = 8;
  constexpr int32_t kLoopNum = 200;
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr = nullptr;
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);
  ASSERT_NE(device_addr, nullptr);

  std::atomic<int32_t> query_fail_cnt = 0;
  std::vector<std::thread> threads;
  for (int32_t i = 0; i < kThreadNum; ++i) {
    threads.emplace_back([i, dev_phy_id, host_addr, device_addr, &query_fail_cnt]() {
      for (int32_t j = 0; j < kLoopNum; ++j) {
        void *addr = nullptr;
        if (i % 2 == 0) {
          EXPECT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, addr), SUCCESS);
          EXPECT_EQ(addr, device_addr);
          EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
        } else if (HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, addr) != SUCCESS) {
          query_fail_cnt++;
        } else {
          EXPECT_EQ(addr, device_addr);
        }
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }

  // 主线程持有的引用始终存在，查询不应失败
  EXPECT_EQ(query_fail_cnt.load(), 0);
  EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
  void *retrieved_dev_addr = nullptr;
  EXPECT_NE(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, retrieved_dev_addr), SUCCESS);
}

// 测试表项在查询线程读取期间被注销删除：不保留常驻引用，引用计数减到 0 时表项被删除
TEST_F(HostRegisterProxyTest, ConcurrentQueryWhileEntryIsErased) {
  const int32_t dev_phy_id = GetUniqueDevPhyId();
  constexpr int32_t kThreadNum = 8;
  constexpr int32_t kQueryThreadNum = kThreadNum / 2;
  constexpr int32_t kLoopNum = 2000;
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr = nullptr;
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);
  ASSERT_NE(device_addr, nullptr);
  ASSERT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);

  // 两条读取路径在这里确定性地走一遍：表项存在时查询成功，引用计数减到 0 表项被删除后查询失败。
  // 并发阶段每条路径是否出现取决于线程调度，不作为断言。
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);
  void *queried_addr = nullptr;
  ASSERT_EQ(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, queried_addr), SUCCESS);
  EXPECT_EQ(queried_addr, device_addr);
  ASSERT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
  EXPECT_NE(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, queried_addr), SUCCESS);

  std::atomic<int32_t> query_success_cnt = 0;
  std::atomic<int32_t> query_fail_cnt = 0;
  std::vector<std::thread> threads;
  for (int32_t i = 0; i < kThreadNum; ++i) {
    threads.emplace_back([i, dev_phy_id, host_addr, device_addr, &query_success_cnt, &query_fail_cnt]() {
      for (int32_t j = 0; j < kLoopNum; ++j) {
        void *addr = nullptr;
        if (i % 2 == 0) {
          EXPECT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, addr), SUCCESS);
          EXPECT_EQ(addr, device_addr);
          EXPECT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
        } else if (HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, addr) != SUCCESS) {
          // 表项尚未注册或已被删除时查询失败，属于预期结果
          query_fail_cnt++;
        } else {
          EXPECT_EQ(addr, device_addr);
          query_success_cnt++;
        }
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }

  // 每次查询都要么成功要么失败，没有第三种结果；查询成功时地址必须正确（已在循环内断言）
  EXPECT_EQ(query_success_cnt.load() + query_fail_cnt.load(), kQueryThreadNum * kLoopNum);

  // 每次注册都由同一线程注销，用例结束后表项应已删除
  void *retrieved_dev_addr = nullptr;
  EXPECT_NE(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, retrieved_dev_addr), SUCCESS);
}

TEST_F(HostRegisterProxyTest, UnregisterFailurePreservesRefCount) {
  class FailingHostUnregisterStub : public llm::AclRuntimeStub {
   public:
    aclError aclrtHostUnregister(void *ptr) override {
      ++unregister_calls;
      if (fail_unregister) {
        return ACL_ERROR_RT_INTERNAL_ERROR;
      }
      return llm::AclRuntimeStub::aclrtHostUnregister(ptr);
    }

    bool fail_unregister{true};
    uint32_t unregister_calls{0U};
  };
  struct ResetStub {
    ~ResetStub() {
      llm::AclRuntimeStub::Reset();
    }
  };

  auto stub = std::make_shared<FailingHostUnregisterStub>();
  llm::AclRuntimeStub::SetInstance(stub);
  ResetStub reset_guard;

  const int32_t dev_phy_id = GetUniqueDevPhyId();
  int32_t test_data = 42;
  void *host_addr = &test_data;
  void *device_addr = nullptr;
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr), SUCCESS);
  ASSERT_NE(device_addr, nullptr);

  // Repeated failed unregisters must not underflow ref_cnt while the mapping stays registered.
  EXPECT_NE(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
  EXPECT_NE(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
  EXPECT_EQ(stub->unregister_calls, 2U);

  void *device_addr2 = nullptr;
  ASSERT_EQ(HostRegisterProxy::RegisterByDev(dev_phy_id, host_addr, kTestMemSize, device_addr2), SUCCESS);
  EXPECT_EQ(device_addr2, device_addr);

  stub->fail_unregister = false;
  // First unregister drops ref_cnt from 2 to 1 and keeps the mapping active.
  ASSERT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
  EXPECT_EQ(stub->unregister_calls, 2U);
  void *retrieved_dev_addr = nullptr;
  EXPECT_EQ(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, retrieved_dev_addr), SUCCESS);
  EXPECT_EQ(retrieved_dev_addr, device_addr);

  // Second unregister releases the final reference and removes the mapping.
  ASSERT_EQ(HostRegisterProxy::UnregisterByDev(dev_phy_id, host_addr), SUCCESS);
  EXPECT_EQ(stub->unregister_calls, 3U);
  EXPECT_NE(HostRegisterProxy::GetRegisteredDeviceAddrByDev(dev_phy_id, host_addr, retrieved_dev_addr), SUCCESS);
}

}  // namespace hixl
