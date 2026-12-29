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
 * @file hccp_proxy_test_helpers.h
 * @brief HccpProxy 的 libra 模拟函数，以及让各夹具不依赖用例执行顺序的预加载辅助
 */

#ifndef CANN_HIXL_TESTS_PROXY_HCCP_PROXY_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_PROXY_HCCP_PROXY_TEST_HELPERS_H_

#include <cstdint>
#include <cstring>
#include <memory>
#include "gtest/gtest.h"
#include "ascendcl_stub.h"
#include "depends/sys_api/src/sys_api_wrap.h"
#include "hccp_proxy.h"

namespace hixl {

namespace hccp_proxy_test {

// Must match the base VA returned by UtMockRaGetNotifyBaseAddr below.
constexpr uint64_t kUtMockNotifyBaseVa = 0x1000ULL;

inline int UtMockRaRdevGetHandle(unsigned int phy_id, void **out_handle) {
  (void)phy_id;
  static int kDummyRdma = 0;
  if (out_handle != nullptr) {
    *out_handle = &kDummyRdma;
  }
  return 0;
}

inline int UtMockRaGetNotifyBaseAddr(void *handle, unsigned long long *va, unsigned long long *size) {
  (void)handle;
  if (va != nullptr) {
    *va = kUtMockNotifyBaseVa;
  }
  if (size != nullptr) {
    *size = 0x10000ULL;
  }
  return 0;
}

// Installs a stub for the current scope. UnInstall clears the thread-local instance instead of restoring the
// previous one, so use it only where nothing installed before has to survive.
class ScopedAclStubInstall {
 public:
  explicit ScopedAclStubInstall(llm::AclRuntimeStub *stub) : stub_(stub) {
    llm::AclRuntimeStub::Install(stub_);
  }
  ~ScopedAclStubInstall() {
    llm::AclRuntimeStub::UnInstall(stub_);
  }

  ScopedAclStubInstall(const ScopedAclStubInstall &) = delete;
  ScopedAclStubInstall &operator=(const ScopedAclStubInstall &) = delete;

 private:
  llm::AclRuntimeStub *stub_;
};

class OkPhyDevAclStub : public llm::AclRuntimeStub {
 public:
  aclError aclrtGetPhyDevIdByLogicDevId(const int32_t logicDevId, int32_t *const phyDevId) override {
    (void)logicDevId;
    *phyDevId = 0;
    return ACL_SUCCESS;
  }
};

class MockMmpaRaOk : public hixl_test::SysApiHooks {
 public:
  void *DlOpen(const char *file_name, int32_t mode) override {
    if (file_name != nullptr && std::strcmp(file_name, "libra.so") == 0) {
      // Return a real dlopen handle so ~LibRaLoader's dlclose remains valid after ResetSysApiHooks at test exit.
      return hixl_test::RealDlOpen("libdl.so.2", mode);
    }
    return nullptr;
  }

  void *DlSym(void *handle, const char *func_name) override {
    if (reinterpret_cast<uintptr_t>(handle) < 0x8000) {
      return nullptr;
    }
    if (func_name != nullptr && std::strcmp(func_name, "RaRdevGetHandle") == 0) {
      return reinterpret_cast<void *>(&UtMockRaRdevGetHandle);
    }
    if (func_name != nullptr && std::strcmp(func_name, "RaGetNotifyBaseAddr") == 0) {
      return reinterpret_cast<void *>(&UtMockRaGetNotifyBaseAddr);
    }
    return nullptr;
  }

  int32_t DlClose(void *handle) override {
    (void)handle;
    return 0;
  }
};

// Shared DlSym/DlClose for failure-path mocks (dlopen fail vs dlsym fail).
class MockMmpaRaDlSymAlwaysFailBase : public hixl_test::SysApiHooks {
 public:
  void *DlSym(void *handle, const char *func_name) override {
    (void)handle;
    (void)func_name;
    return nullptr;
  }

  int32_t DlClose(void *handle) override {
    (void)handle;
    return 0;
  }
};

class MockMmpaRaDlOpenFail : public MockMmpaRaDlSymAlwaysFailBase {
 public:
  void *DlOpen(const char *file_name, int32_t mode) override {
    (void)file_name;
    (void)mode;
    return nullptr;
  }
};

// Runs `step` with `stub` as the ACL runtime instance and puts back whatever instance was in effect before,
// including one installed through AclRuntimeStub::Install.
template <typename Step>
void WithAclRuntimeStub(llm::AclRuntimeStub &stub, Step step) {
  llm::AclRuntimeStub *const previous = llm::AclRuntimeStub::GetInstance();
  llm::AclRuntimeStub::Install(nullptr);
  // With no installed instance GetInstance returns the default one, so a different pointer means the previous
  // instance had been installed explicitly and has to be put back.
  llm::AclRuntimeStub *const fallback = llm::AclRuntimeStub::GetInstance();
  llm::AclRuntimeStub::Install(&stub);
  step();
  llm::AclRuntimeStub::Install(previous == fallback ? nullptr : previous);
}

// True once HccpProxy has loaded libra: the loader is a process-wide singleton and skips mmDlopen afterwards,
// so a failing mmDlopen hook no longer makes the lookup fail.
inline bool IsLibRaStubLoaded() {
  bool loaded = false;
  OkPhyDevAclStub acl_stub;
  WithAclRuntimeStub(acl_stub, [&loaded]() {
    hixl_test::ScopedSysApiMock mmpa_guard(std::make_shared<MockMmpaRaDlOpenFail>());
    uint64_t notify_addr = 0ULL;
    uint32_t notify_len = 0U;
    loaded =
        HccpProxy::RaGetNotifyAddrLen(0, reinterpret_cast<aclrtNotify>(0x1ULL), notify_addr, notify_len) == SUCCESS;
  });
  return loaded;
}

// HccpProxy caches dlopen("libra.so") and dlsym in a process-wide singleton and never calls mmDlopen or mmDlsym
// again once the load succeeded. The test environment has no libra.so, so with an empty cache the first case that
// resolves an RA notify address fails, and which case that is depends on what ran before. A fixture that reaches
// the RA path calls this in SetUp, before it installs its own SysApiHooks (the call restores the default hooks).
inline void EnsureLibRaStubLoaded() {
  if (IsLibRaStubLoaded()) {
    return;
  }
  OkPhyDevAclStub acl_stub;
  WithAclRuntimeStub(acl_stub, []() {
    hixl_test::ScopedSysApiMock mmpa_guard(std::make_shared<MockMmpaRaOk>());
    uint64_t notify_addr = 0ULL;
    uint32_t notify_len = 0U;
    EXPECT_EQ(HccpProxy::RaGetNotifyAddrLen(0, reinterpret_cast<aclrtNotify>(0x1ULL), notify_addr, notify_len),
              SUCCESS);
  });
}

}  // namespace hccp_proxy_test

}  // namespace hixl

#endif
