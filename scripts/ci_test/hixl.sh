#!/bin/bash
# ----------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------

set -e

if [ -z "$ASCEND_HOME_PATH" ];then
    echo "Error:CANN environment variables are not set."
    exit 1
fi
ASCEND_INSTALL_PATH=$(dirname "$ASCEND_HOME_PATH")
BASEPATH=$(cd "$(dirname $0)"; pwd)
HIXLPATH=$(dirname $(dirname "$BASEPATH"))

# 显示使用帮助
usage() {
    echo "Usage:"
    echo "  bash hixl.sh [<device_id_1> <device_id_2>]          Build, test, install hixl and run samples with default or specified devices"
    echo "  bash hixl.sh hixl_build [--Build options]           Build code"
    echo "  bash hixl.sh hixl_test [--Test options]             Test"
    echo "  bash hixl.sh hixl_install                           Install hixl"
    echo "  bash hixl.sh hixl_samples [<device_id_1> <device_id_2>]"
    echo "                                                      Run samples"
    echo "  bash hixl.sh hixl_build [--Build options]  hixl_samples [<device_id_1> <device_id_2>]"
    echo "                                                      Run multiple stages together"
    echo "  bash hixl.sh [-h | --help]                          Print usage"
    echo ""
}

# Use the same getopt mode as build.sh and tests/run_test.sh. In particular,
# the installed getopt decides whether a short cluster contains a long option.
phase_help_requested() {
    local phase="$1" short_opts long_opts parsed
    shift
    if (( $# == 1 )) && [[ "$1" == -h || "$1" == --help ]]; then
        return 0
    fi
    if [[ "$phase" == build ]]; then
        short_opts='j:hv'
        long_opts='help,verbose,pkg,pkg-type:,examples,cann_3rd_lib_path:,cann-3rd-lib-path:,output_path:,output-path:,build_type:,build-type:,sign-script:,sign_script:,host,experimental,asan,cov,enable_sign,enable-sign'
    else
        short_opts='t::s:cj:hvf:'
        long_opts='test::,suite:,cov,help,verbose,cann_3rd_lib_path:,cann-3rd-lib-path:,asan,changed-files-file:'
    fi

    # GNU getopt quotes values for Bash. Never evaluate compatibility-mode output.
    if [[ -n "${GETOPT_COMPATIBLE+x}" ]]; then
        return 1
    fi
    parsed=$(getopt -a -o "$short_opts" -l "$long_opts" -- "$@" 2>/dev/null) || return 1
    eval set -- "$parsed"
    while (( $# )); do
        case "$1" in
            --) return 1 ;;
            -h|--help) return 0 ;;
            -j|-s|-f|-t|--test|--suite|--changed-files-file|--pkg-type|--build[-_]type|--output[-_]path|--sign[-_]script|--cann[-_]3rd[-_]lib[-_]path)
                # getopt supplies a value even for an omitted optional argument.
                shift 2
                ;;
            *) shift ;;
        esac
    done
    return 1
}

# 执行构建
build_hixl() {
    if phase_help_requested build "$@"; then
        bash "${HIXLPATH}/build.sh" "$@"
        return $?
    fi

    if [ -d "${HIXLPATH}/build" ] || [ -d "${HIXLPATH}/build_out" ]; then
        echo "Found existing build directories. Cleaning..."
        rm -rf "${HIXLPATH}/build" "${HIXLPATH}/build_out"
        echo "Cleaned: build and build_out"
    fi

    if ! bash "${HIXLPATH}/build.sh" "$@"; then
        exit 1
    fi
}

# 执行测试用例
test_hixl() {
    if phase_help_requested test "$@"; then
        bash "${HIXLPATH}/tests/run_test.sh" "$@"
        return $?
    fi
    if ! pip3 install -r "${HIXLPATH}/requirements.txt"; then
        echo "pip install failed."
        exit 1
    fi

    if [ -d "${HIXLPATH}/build_test" ]; then
        echo "Found existing build_test directories. Cleaning..."
        rm -rf "${HIXLPATH}/build_test"
        echo "Cleaned: build_test"
    fi

    if ! bash "${HIXLPATH}/tests/run_test.sh" "$@"; then
        exit 1
    fi
}

# 安装hixl
install_hixl() {
    local run_file="${HIXLPATH}/build_out/cann*.run"
    local files=($run_file)
    run_file="${files[0]}"

    "${run_file}" \
    --full \
    --quiet \
    --pylocal \
    --install-path="${ASCEND_INSTALL_PATH}"
    if [[ $? -eq 0 ]]; then
        echo "Install success."
    else
        echo "Install failed."
        exit 1
    fi
}

# 执行samples脚本
run_samples() {
    # 执行samples.sh脚本并传递参数
    if ! bash "${HIXLPATH}/examples/run_example.sh" -a "$@"; then
        exit 1
    fi
}

main() {
    local current_phase=""
    local build_args=()
    local test_args=()
    local install_args=()
    local samples_args=()
    local all_args=()
    local build_executed=false
    local test_executed=false
    local install_executed=false
    local samples_executed=false

    if [ $# -eq 0 ]; then
        build_hixl --examples
        test_hixl
        install_hixl
        echo "Running run_example.sh with default parameters"
        run_samples 0 2
        exit 0
    fi

    if [ $# -eq 1 ] && [[ "$1" == "-h" || "$1" == "--help" ]]; then
        usage
        echo "Build options:"
        bash "${HIXLPATH}/build.sh" -h | awk '/Options:/{flag=1; next} flag'
        echo "Test options:"
        bash "${HIXLPATH}/tests/run_test.sh" -h | awk '/Options:/{flag=1; next} flag'
        exit 0
    fi

    while [ $# -gt 0 ]; do
        case "$1" in
            hixl_build)
                # 标记hixl_build阶段将被执行
                build_executed=true
                current_phase="hixl_build"
                ;;
            hixl_test)
                # 标记hixl_test阶段将被执行
                test_executed=true
                current_phase="hixl_test"
                ;;
            hixl_install)
                # 标记hixl_install阶段将被执行
                install_executed=true
                current_phase="hixl_install"
                ;;
            hixl_samples)
                # 标记hixl_samples阶段将被执行
                samples_executed=true
                current_phase="hixl_samples"
                ;;
            *)
                # 根据当前阶段将参数添加到对应集合
                case "$current_phase" in
                    hixl_build)
                        # 为build.sh添加参数
                        build_args+=("$1")
                        ;;
                    hixl_test)
                        # 为run_test.sh添加参数
                        test_args+=("$1")
                        ;;
                    hixl_install)
                        # 为build.sh添加参数
                        install_args+=("$1")
                        ;;
                    hixl_samples)
                        # 为samples.sh添加参数
                        samples_args+=("$1")
                        ;;
                    *)
                        all_args+=("$1")
                        ;;
                esac
                ;;
        esac
        shift
    done

    # 按顺序执行各阶段命令
    if $build_executed; then
        build_hixl "${build_args[@]}"
    fi

    if $test_executed; then
        test_hixl "${test_args[@]}"
    fi

    if $install_executed; then
        install_hixl "${install_args[@]}"
    fi

    if $samples_executed; then
        if [ ${#samples_args[@]} -gt 0 ]; then
            echo "Running run_example.sh with parameters: ${samples_args[*]}"
            run_samples "${samples_args[@]}"
        else
            echo "Running run_example.sh with default parameters"
            run_samples 0 2
        fi
    fi

    if ! $build_executed && ! $test_executed && ! $install_executed && ! $samples_executed; then
        build_hixl --examples
        test_hixl
        install_hixl
        if [ ${#all_args[@]} -gt 0 ]; then
            echo "Running run_example.sh with parameters: ${all_args[*]}"
            run_samples "${all_args[@]}"
        fi
    fi
}

main "$@"
