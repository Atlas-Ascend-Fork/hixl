/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_GRAPH_ENGINE_TESTS_DEPENDS_LLM_DATADIST_SRC_LLM_MEM_POOL_WAIT_WRAP_H_
#define CANN_GRAPH_ENGINE_TESTS_DEPENDS_LLM_DATADIST_SRC_LLM_MEM_POOL_WAIT_WRAP_H_

#include <atomic>
#include <functional>
#include <pthread.h>
#include <thread>

namespace llm_datadist_test {
// 观察内存池的等待线程：在该线程即将阻塞于指定条件变量时执行一次回调。
// 由测试目标的链接选项 --wrap=pthread_cond_clockwait / --wrap=pthread_cond_timedwait 截获，生产源码不含测试钩子。
// 回调执行时等待线程仍持有条件变量对应的互斥锁，回调内不得调用 LlmMemPool 的 Alloc/Free。
struct MemPoolWaitObservation {
  pthread_cond_t *condition = nullptr;
  std::thread::id waiter;
  std::function<void()> on_about_to_block;
  std::atomic<bool> fired{false};
};

// 设置当前观察对象，传 nullptr 表示清除；对象的生命周期由调用方保证
void ObserveMemPoolWaitForTest(MemPoolWaitObservation *observation);
}  // namespace llm_datadist_test

#endif  // CANN_GRAPH_ENGINE_TESTS_DEPENDS_LLM_DATADIST_SRC_LLM_MEM_POOL_WAIT_WRAP_H_
