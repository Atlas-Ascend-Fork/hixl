# ----------------------------------------------------------------------------
# Copyright (c) 2025 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------

set(LLM_DATADIST_TEST_FILES
        test_data_cache_engine.cc
        test_llm_datadist_v2_api.cc
        llm_comm_link_manager_unittest.cc
        llm_datadist_v2_api_unittest.cc
        llm_utils_v2_unittest.cc
        data_cache_engine_unittest.cc
        data_cache_engine/data_cache_engine_pull_unittest.cc
        data_cache_engine/data_cache_engine_d2d_unittest.cc
        data_cache_engine/data_cache_engine_ops_unittest.cc
        data_transfer_utils_unittest.cc
        comm_entity_resource_unittest.cc
        comm_mem_manager_unittest.cc
        comm_statistic_manager_unittest.cc
        rank_table_generator_unittest.cc
        transfer_message_limits_unittest.cc
        hixl_entity_unittest.cc
        scalable_allocator_unittest.cc
        transfer_request_validation_unittest.cc
        send_state_unittest.cc
        msg_handler_plugin_unittest.cc
        llm_string_util_unittest.cc
        cache_copy_log_bound_unittest.cc
        llm_datadist_v2_wrapper_unittest.cc
)
set(LLM_DATADIST_STUB_SRC_FILES
        "${HIXL_CODE_DIR}/tests/depends/llm_datadist/src/data_cache_engine_test_helper.cc"
        "${HIXL_CODE_DIR}/tests/depends/llm_datadist/src/ascend_string_stub.cc"
        "${HIXL_CODE_DIR}/tests/depends/llm_datadist/src/hccl_stub.cc"
        "${HIXL_CODE_DIR}/tests/depends/llm_datadist/src/llm_mem_pool_wait_wrap.cc"
)

file(GLOB LLM_V2_SRC_LIST
        "${HIXL_CODE_DIR}/src/hixl/engine/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/engine/session/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/engine/transport/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/engine/routing/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/engine/endpoint_generator/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/common/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/common/tls/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/cs/ubmem/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/cs/host_roce/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/cs/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/cs/channel/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/cs/endpoint/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/cs/message/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/cs/resource/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/profiling/*.cc"
        "${HIXL_CODE_DIR}/src/hixl/proxy/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/api/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/adxl/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/common/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/cache_mgr/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/link_mgr/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/transfer_engine/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/comm_adapter/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/fsm/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/utils/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/data_transfer/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/memory/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/memory/allocator/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/memory/config/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/memory/span/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/memory/type/*.cc"
        "${HIXL_CODE_DIR}/src/llm_datadist/memory/util/*.cc")

add_executable(llm_datadist_test
        ${LLM_DATADIST_TEST_FILES}
        ${LLM_DATADIST_STUB_SRC_FILES}
        ${LLM_V2_SRC_LIST}
        "${HIXL_CODE_DIR}/src/python/llm_wrapper/llm_datadist_v2_wrapper.cc"
        )

target_compile_definitions(llm_datadist_test PRIVATE
    HCCN_TEST_CONF_PATH="${HIXL_CODE_DIR}/tests/depends/llm_datadist/src/hccn_test.conf"
)

target_compile_options(llm_datadist_test PRIVATE
        ${DT_COMMON_COMPILE_OPTION}
        -Wno-deprecated-declarations
        -Wall -Wfloat-equal
        )

# Keep the mem-pool condition-wait observation entirely in the host UT binary; production sources carry no test hook.
target_link_options(llm_datadist_test PRIVATE
        -Wl,--wrap=pthread_cond_clockwait
        -Wl,--wrap=pthread_cond_timedwait
)

target_include_directories(llm_datadist_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${HIXL_CODE_DIR}/include
        ${HIXL_CODE_DIR}/src/llm_datadist
        ${HIXL_CODE_DIR}/src/python/llm_wrapper
        ${HIXL_CODE_DIR}/src/hixl
        ${HIXL_CODE_DIR}/src/hixl/common
        ${HIXL_CODE_DIR}/src/hixl/proxy
        ${HIXL_CODE_DIR}/tests
        ${HIXL_CODE_DIR}/tests/depends/llm_datadist/src
        )

set_target_properties(llm_datadist_test PROPERTIES CXX_STANDARD 17)

target_link_libraries(llm_datadist_test
        ${DT_COMMON_LINK_OPTION}
        c_sec
        mmpa_headers
        ascend_hal_headers
        hccl_headers
        acl_rt_headers
        runtime_headers
        acl_prof_headers
        msprof_headers
        metadef_headers
        $<$<PLATFORM_ID:Linux>:$<BUILD_INTERFACE:rdma_core_headers>>
        intf_pub
        json
        ssl_static
        crypto_static
        slog_stub
        mmpa_stub
        msprof_stub
        ascendcl_stub
        runtime_stub
        hccl_stub
        sys_api_wrap
        -ldl
        GTest::gtest GTest::gtest_main
        GTest::gmock
        -Wl,--no-as-need
        hccl_stub
        error_manager_stub
)

# Intercept dlopen/dlsym/dlclose/dlerror/access/realpath so HCCL adapter dynamic
# loading and file-access paths can be exercised/stubbed without production code.
set_target_properties(llm_datadist_test PROPERTIES
        LINK_FLAGS "-Wl,--wrap=dlopen -Wl,--wrap=dlsym -Wl,--wrap=dlclose -Wl,--wrap=dlerror -Wl,--wrap=access -Wl,--wrap=realpath -Wl,--wrap=accept -Wl,--wrap=poll -Wl,--wrap=eventfd"
)

include(CTest)
enable_testing()
