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
 * @file local_comm_res_test_helpers.h
 * @brief LocalCommRes 各测试文件共用的桩、常量与夹具基类
 */

#ifndef CANN_HIXL_TESTS_ENGINE_LOCAL_COMM_RES_TEST_HELPERS_H_
#define CANN_HIXL_TESTS_ENGINE_LOCAL_COMM_RES_TEST_HELPERS_H_

#include <gtest/gtest.h>
#include <fstream>
#include <string>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <unistd.h>
#include <sys/stat.h>
#include "engine/endpoint_test_utils.h"
#include "engine/test_mmpa_utils.h"
#include "depends/dsmi/src/dsmi_stub.h"

// DCMI 桩函数控制接口（定义在 tests/depends/dcmi/src/dcmi_stub.cc）
extern "C" {
void DcmiStubSetInitRet(int ret);
void DcmiStubSetMainboardId(unsigned int id, int ret);
void DcmiStubSetLogicId(unsigned int id, int ret);
void DcmiStubForceLogicId(unsigned int id);
void DcmiStubSetUrmaDeviceCnt(unsigned int cnt, int ret);
void DcmiStubSetUrmaDeviceCntFailForNpu(int npu_id, int ret);
void DcmiStubSetSuperPodId(unsigned int id, int ret);
void DcmiStubSetSuperPodType(unsigned int type);
void DcmiStubSetServerIndex(unsigned int server_index);
int DcmiStubDeviceInfoCalls(void);
void DcmiStubSetEidCount(int count);
void DcmiStubSetMeshDieId(int die);
}

namespace hixl {
namespace test {

namespace local_comm_res_test {

// 获取测试数据目录（通过 CMake 传入）
inline std::string GetTestDataDir() {
#ifdef HIXL_TEST_SRC_DIR
  return std::string(HIXL_TEST_SRC_DIR) + "/engine/";
#else
  return "./";
#endif
}

// urma_admin 路径常量（与 local_comm_res_generator_v1.cc 保持一致）
constexpr const char *kUrmaAdminPath = "/usr/local/sbin/urma_admin";

// 自定义 MmpaStub：拦截 urma_admin 路径检查，使代码回退到 PATH 查找
class LocalCommResMmpaStub : public hixl::test::KernelJsonMmpaStub {
 public:
  INT32 Access(const CHAR *path_name) override {
    std::string path_str(path_name);
    // 让 /usr/local/sbin/urma_admin 看起来不存在，触发 PATH 回退逻辑
    if (path_str == kUrmaAdminPath) {
      return EN_ERROR;
    }
    return KernelJsonMmpaStub::Access(path_name);
  }
};

// urma_admin show mock 输出数据 (from real hardware)
// udmac0d1e6: 9 EIDs (8-port PG group, CPU0 die1), eid1 is PG (byte6=0x3f → high=0x3 → is_pg=true)
// udmac1d1e6: 9 EIDs (8-port PG group, CPU1 die1), eid1 is PG (byte6=0x7f → high=0x7 → is_pg=true)
// udmac0d1e2: 1 EID, byte6=0x3f → is_pg=true (dsmi returns this name for NPU connected to CPU0)
// udmac1d1e2: 1 EID, byte6=0x7f → is_pg=true (dsmi returns this name for NPU connected to CPU1)
constexpr const char *kUrmaAdminMockOutput =
    "num  ubep_dev            tp_type     eid                                             link\n"
    "---  ----------------    --------    --------------------------------------------    --------\n"
    "0    udmac0d1e2          UB          eid0 0000:0000:003f:0200:0010:0000:df08:0b00    ACTIVE  \n"
    "1    udmac0d1e3          UB          eid0 0000:0000:003f:0300:0010:0000:df08:0b00    ACTIVE  \n"
    "2    udmac0d1e4          UB          eid0 0000:0000:003f:0400:0010:0000:df08:0b00    ACTIVE  \n"
    "3    udmac0d1e5          UB          eid0 0000:0000:003f:0500:0010:0000:df08:0b00    ACTIVE  \n"
    "4    udmac0d1e6          UB          eid0 0000:0000:0000:0600:0010:0000:df08:0100    ACTIVE  \n"
    "5    udmac0d1e6          UB          eid1 0000:0000:003f:0600:0010:0000:df08:0b00    ACTIVE  \n"
    "6    udmac0d1e6          UB          eid2 0000:0000:0007:0600:0010:0000:df08:0800    ACTIVE  \n"
    "7    udmac0d1e6          UB          eid3 0000:0000:0006:0600:0010:0000:df08:0700    ACTIVE  \n"
    "8    udmac0d1e6          UB          eid4 0000:0000:0005:0600:0010:0000:df08:0600    ACTIVE  \n"
    "9    udmac0d1e6          UB          eid5 0000:0000:0004:0600:0010:0000:df08:0500    ACTIVE  \n"
    "10   udmac0d1e6          UB          eid6 0000:0000:0003:0600:0010:0000:df08:0400    ACTIVE  \n"
    "11   udmac0d1e6          UB          eid7 0000:0000:0002:0600:0010:0000:df08:0300    ACTIVE  \n"
    "12   udmac0d1e6          UB          eid8 0000:0000:0001:0600:0010:0000:df08:0200    ACTIVE  \n"
    "13   udmac1d1e2          UB          eid0 0000:0000:007f:0200:0010:0000:df0a:0b00    ACTIVE  \n"
    "14   udmac1d1e3          UB          eid0 0000:0000:007f:0300:0010:0000:df0a:0b00    ACTIVE  \n"
    "15   udmac1d1e4          UB          eid0 0000:0000:007f:0400:0010:0000:df0a:0b00    ACTIVE  \n"
    "16   udmac1d1e5          UB          eid0 0000:0000:007f:0500:0010:0000:df0a:0b00    ACTIVE  \n"
    "17   udmac1d1e6          UB          eid0 0000:0000:0040:0600:0010:0000:df0a:0100    ACTIVE  \n"
    "18   udmac1d1e6          UB          eid1 0000:0000:007f:0600:0010:0000:df0a:0b00    ACTIVE  \n"
    "19   udmac1d1e6          UB          eid2 0000:0000:0047:0600:0010:0000:df0a:0800    ACTIVE  \n"
    "20   udmac1d1e6          UB          eid3 0000:0000:0046:0600:0010:0000:df0a:0700    ACTIVE  \n"
    "21   udmac1d1e6          UB          eid4 0000:0000:0045:0600:0010:0000:df0a:0600    ACTIVE  \n"
    "22   udmac1d1e6          UB          eid5 0000:0000:0044:0600:0010:0000:df0a:0500    ACTIVE  \n"
    "23   udmac1d1e6          UB          eid6 0000:0000:0043:0600:0010:0000:df0a:0400    ACTIVE  \n"
    "24   udmac1d1e6          UB          eid7 0000:0000:0042:0600:0010:0000:df0a:0300    ACTIVE  \n"
    "25   udmac1d1e6          UB          eid8 0000:0000:0041:0600:0010:0000:df0a:0200    ACTIVE  \n";

// 创建 fake urma_admin 脚本到指定目录
inline void CreateFakeUrmaAdmin(const std::string &dir) {
  std::string script_path = dir + "/urma_admin";
  std::ofstream script(script_path.c_str());
  script << "#!/bin/bash\n";
  script << "echo '" << kUrmaAdminMockOutput << "'\n";
  script.close();
  chmod(script_path.c_str(), 0755);
}

// 创建临时目录用于 fake urma_admin
inline std::string CreateTempDirForUrmaAdmin() {
  std::string temp_dir = "/tmp/hixl_ut_urma_XXXXXX";
  char *result = mkdtemp(&temp_dir[0]);
  if (result == nullptr) {
    return "";
  }
  CreateFakeUrmaAdmin(temp_dir);
  return temp_dir;
}

// getenv 不可重入，多线程环境下不应调用：这里直接在进程的环境变量表 environ 中查找当前的 PATH，
// 并用这把锁把测试代码对 PATH 的读取和修改串行化
inline std::mutex &PathEnvMutex() {
  static std::mutex mutex;
  return mutex;
}

inline std::string CurrentPath() {
  for (char *const *entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
    if (std::strncmp(*entry, "PATH=", 5) == 0) {
      return *entry + 5;
    }
  }
  return "";
}

// 设置 PATH 使 fake urma_admin 优先被找到，返回原 PATH
inline std::string SetUrmaAdminPath(const std::string &temp_dir) {
  std::lock_guard<std::mutex> guard(PathEnvMutex());
  const std::string old_path = CurrentPath();
  setenv("PATH", (temp_dir + ":" + old_path).c_str(), 1);
  return old_path;
}

// 恢复 PATH
inline void RestorePath(const std::string &old_path) {
  std::lock_guard<std::mutex> guard(PathEnvMutex());
  if (old_path.empty()) {
    unsetenv("PATH");
  } else {
    setenv("PATH", old_path.c_str(), 1);
  }
}

// 清理临时目录
inline void CleanupTempDir(const std::string &temp_dir) {
  if (!temp_dir.empty()) {
    std::string script_path = temp_dir + "/urma_admin";
    unlink(script_path.c_str());
    rmdir(temp_dir.c_str());
  }
}

// 重置 DCMI 桩到默认成功状态
inline void ResetDcmiStub() {
  DcmiStubSetInitRet(0);
  DcmiStubSetMainboardId(0x3, 0);  // Pod1
  DcmiStubSetLogicId(0, 0);
  DcmiStubSetUrmaDeviceCnt(2, 0);  // 2 UDMA devices: mesh + route-specific
  DcmiStubSetSuperPodId(0, 0);
  DcmiStubSetEidCount(2);    // UDMA 0 returns 2 EIDs
  DcmiStubSetMeshDieId(-1);  // mesh die 按产品形态推断
  DsmiStubSetUbDevName("udmac1d1e2");
  DsmiStubSetDeviceInfoRet(0);
}

// 字符串常量（与 local_comm_res_tool.cc 匿名命名空间中的定义保持一致）
constexpr const char *kLinkTypePeer2Peer = "PEER2PEER";

constexpr const char *kTopoType1DMesh = "1DMESH";

// ============================================================================
// 边生成测试（纯数据结构操作，无需 DCMI）
// ============================================================================

// MmpaStub 测试基类（公共 SetUp/TearDown，用于需要 PATH 注入的测试）
class LocalCommResMmpaTestBase : public ::testing::Test {
 protected:
  void SetUp() override {
    // 设置 MmpaStub 使 urma_admin 绝对路径检查失败，回退到 PATH 查找
    hixl_test::InstallSysApiHooks(std::make_shared<LocalCommResMmpaStub>());
    temp_dir_ = CreateTempDirForUrmaAdmin();
    if (!temp_dir_.empty()) {
      old_path_ = SetUrmaAdminPath(temp_dir_);
    }
  }
  void TearDown() override {
    if (!temp_dir_.empty()) {
      RestorePath(old_path_);
      CleanupTempDir(temp_dir_);
    }
    // 恢复默认 MmpaStub（使用 Reset 而非 SetImpl(nullptr)，避免后续 mmAccess 调用崩溃）
    hixl_test::ResetSysApiHooks();
  }
  std::string temp_dir_;
  std::string old_path_;
};

// ============================================================================
// GenerateLocalCommRes 集成测试（需要 DCMI 桩）
// ============================================================================

// LocalCommRes 测试基类（公共 SetUp/TearDown）
class LocalCommResTestBase : public LocalCommResMmpaTestBase {
 protected:
  void SetUp() override {
    // 先调用基类 SetUp，完成 MmpaStub + temp_dir 初始化
    LocalCommResMmpaTestBase::SetUp();
    // 添加 TestBase 特有的初始化
    ResetDcmiStub();
    // server_8p_noroce.json mesh ports are die1 (e.g. "1/7"); keep stub EID layout aligned.
    DcmiStubSetMeshDieId(1);
    data_dir_ = GetTestDataDir();
    acl_stub_ = endpoint_test::CreateAclRuntimeStub("Ascend910B1", 0, 0, 9, 8);
    acl_stub_->device_count_ = 8;
    llm::AclRuntimeStub::SetInstance(acl_stub_);
  }

  void TearDown() override {
    llm::AclRuntimeStub::SetInstance(nullptr);
    acl_stub_.reset();
    // 先执行 TestBase 特有的清理
    ResetDcmiStub();
    // 调用基类 TearDown，完成 temp_dir 清理 + MmpaStub Reset
    LocalCommResMmpaTestBase::TearDown();
  }

  std::string data_dir_;
  std::shared_ptr<endpoint_test::MockAclRuntimeStub> acl_stub_;
};

}  // namespace local_comm_res_test

}  // namespace test
}  // namespace hixl

#endif  // CANN_HIXL_TESTS_ENGINE_LOCAL_COMM_RES_TEST_HELPERS_H_
