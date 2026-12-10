/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "llm_mem_pool_wait_wrap.h"

#include <time.h>

namespace {
std::atomic<llm_datadist_test::MemPoolWaitObservation *> g_mem_pool_wait_observation{nullptr};

// 只匹配被观察的条件变量与线程，且只触发一次；其余等待原样调用真实实现
void InvokeAboutToBlock(pthread_cond_t *condition) {
  auto *observation = g_mem_pool_wait_observation.load(std::memory_order_acquire);
  if (observation == nullptr || observation->condition != condition ||
      observation->waiter != std::this_thread::get_id() || observation->fired.exchange(true)) {
    return;
  }
  observation->on_about_to_block();
}
}  // namespace

namespace llm_datadist_test {
void ObserveMemPoolWaitForTest(MemPoolWaitObservation *observation) {
  g_mem_pool_wait_observation.store(observation, std::memory_order_release);
}
}  // namespace llm_datadist_test

// pthread_cond_clockwait 自 glibc 2.30 起提供；更早的 glibc 上等待走 pthread_cond_timedwait
#ifdef __GLIBC_PREREQ
#if __GLIBC_PREREQ(2, 30)
extern "C" int __real_pthread_cond_clockwait(pthread_cond_t *cond, pthread_mutex_t *mutex, clockid_t clock_id,
                                             const struct timespec *abstime);
extern "C" int __wrap_pthread_cond_clockwait(pthread_cond_t *cond, pthread_mutex_t *mutex, clockid_t clock_id,
                                             const struct timespec *abstime) {
  InvokeAboutToBlock(cond);
  return __real_pthread_cond_clockwait(cond, mutex, clock_id, abstime);
}
#endif
#endif

extern "C" int __real_pthread_cond_timedwait(pthread_cond_t *cond, pthread_mutex_t *mutex,
                                             const struct timespec *abstime);
extern "C" int __wrap_pthread_cond_timedwait(pthread_cond_t *cond, pthread_mutex_t *mutex,
                                             const struct timespec *abstime) {
  InvokeAboutToBlock(cond);
  return __real_pthread_cond_timedwait(cond, mutex, abstime);
}
