#!/bin/bash
# -----------------------------------------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# -----------------------------------------------------------------------------------------------------------

set -euo pipefail

: "${WORKSPACE:?WORKSPACE is not set}"

A5_CONDA_HOME=/opt/conda
A5_PY_ENV=python312
A5_SMOKE_SCRIPT="tests/e2e/a5_ub_ctp_smoke.py"
A5_BIDIR_SMOKE_SCRIPT="tests/e2e/test_bidirectional_connect.py"

echo "start run A5 smoke test, please wait ..."
cd "${WORKSPACE}"

log() {
  local dt
  dt=$(date '+%Y%m%d.%H%M%S')
  echo "===================================================================="
  echo "$dt : $*"
  echo "===================================================================="
}

copy_log_dir() {
  local src="$1"
  local dest="$2"
  if [ ! -d "${src}" ]; then
    return 0
  fi
  mkdir -p "${dest}"
  cp -a "${src}/." "${dest}/"
  echo "packed logs from ${src}"
}

# One object per run. The upload step keeps the archive file name, so a fixed
# slog.tar.gz is replaced by the next pipeline on the same PR.
slog_archive_name() {
  local target="${SMOKE_TARGET:-A5}"
  local run_id="${ATOMGIT_RUN_ID:-${GITHUB_RUN_ID:-${ATOMGIT_RUN_NUMBER:-${GITHUB_RUN_NUMBER:-noid}}}}"
  local attempt="${ATOMGIT_RUN_ATTEMPT:-${GITHUB_RUN_ATTEMPT:-}}"
  local stamp
  stamp="$(date -u +%Y%m%dT%H%M%S%NZ)-$$"
  if [ -n "${attempt}" ]; then
    run_id="${run_id}-${attempt}"
  fi
  target="$(printf '%s' "${target}" | tr -c 'A-Za-z0-9._-' '_')"
  run_id="$(printf '%s' "${run_id}" | tr -c 'A-Za-z0-9._-' '_')"
  printf 'slog-%s-%s-%s.tar.gz' "${target}" "${run_id}" "${stamp}"
}

package_logs() {
  local stage="${WORKSPACE}/.slog_pack"
  local archive
  rm -rf "${stage}"
  mkdir -p "${stage}"
  copy_log_dir "/root/ascend/log" "${stage}/root_ascend_log"
  if [ -n "${HOME:-}" ] && [ "${HOME}/ascend/log" != "/root/ascend/log" ]; then
    copy_log_dir "${HOME}/ascend/log" "${stage}/home_ascend_log"
  fi
  if [ -n "${ASCEND_PROCESS_LOG_PATH:-}" ] && [ "${ASCEND_PROCESS_LOG_PATH}" != "/root/ascend/log" ]; then
    copy_log_dir "${ASCEND_PROCESS_LOG_PATH}" "${stage}/process_log"
  fi
  if [ -f "${WORKSPACE}/run_test.log" ]; then
    cp -a "${WORKSPACE}/run_test.log" "${stage}/run_test.log"
    echo "packed ${WORKSPACE}/run_test.log"
  fi
  archive="$(slog_archive_name)"
  rm -f "${WORKSPACE}/slog.tar.gz" "${WORKSPACE}/slog-"*.tar.gz
  tar -zcf "${WORKSPACE}/${archive}" -C "${stage}" .
  rm -rf "${stage}"
  echo "packed slog archive: ${WORKSPACE}/${archive}"
}

on_exit() {
  local status=$?
  trap - EXIT
  set +e
  package_logs
  exit "${status}"
}
trap on_exit EXIT

export ASCEND_GLOBAL_LOG_LEVEL=1
export ASCEND_HOST_LOG_FILE_NUM=1000
export ASCEND_SLOG_PRINT_TO_STDOUT=0
source /usr/local/Ascend/cann/set_env.sh

log "init A5 smoke environment, please wait ..."

# ==============================
# 下载并安装 x86 编译产物
# ==============================
install_hixl_run() {
  local pkg="$1"
  wget -nv "https://ascend-ci.obs.cn-north-4.myhuaweicloud.com/${obs_path}/${pkg}"
  local compat_tar="/usr/local/Ascend/cann/opp/built-in/op_impl/aicpu/kernel/cann-hixl-compat.tar.gz"
  if [ -f "${compat_tar}" ]; then
    cp "${compat_tar}" /usr/local/
  fi
  chmod +x "./${pkg}"
  bash "./${pkg}" --install-path=/usr/local/Ascend --full --quiet --pylocal 2>&1 | tee -a ./run_test.log
  if [ -f /usr/local/cann-hixl-compat.tar.gz ]; then
    rm -rf "${compat_tar}"
    mv /usr/local/cann-hixl-compat.tar.gz "$(dirname "${compat_tar}")/"
  fi
  export PATH="${PATH}:/usr/local/Ascend/driver/tools"
  # shellcheck disable=SC1091
  source /usr/local/Ascend/cann/set_env.sh
}

python3 --version
install_hixl_run "cann-hixl_linux-x86_64_ubuntu24.run"

activate_a5_python() {
  local activate="${A5_CONDA_HOME}/bin/activate"
  local status
  if [ ! -f "${activate}" ]; then
    echo "A5 smoke conda activate script not found: ${activate}" | tee -a "${WORKSPACE}/run_test.log"
    exit 1
  fi
  # conda 的 activate 会读取未定义变量；本脚本开启了 set -u。
  # 失败输出写入 run_test.log，避免 set -e 直接退出后只留在控制台。
  set +u
  set +e
  # shellcheck disable=SC1091
  source "${activate}" "${A5_PY_ENV}" >"${WORKSPACE}/conda_activate.log" 2>&1
  status=$?
  set -e
  set -u
  tee -a "${WORKSPACE}/run_test.log" <"${WORKSPACE}/conda_activate.log"
  rm -f "${WORKSPACE}/conda_activate.log"
  if [ "${status}" -ne 0 ]; then
    echo "activate ${A5_PY_ENV} failed, exit=${status}" | tee -a "${WORKSPACE}/run_test.log"
    exit 1
  fi
  hash -r
  echo "A5 smoke python: $(command -v python3) ($(python3 --version 2>&1))" | tee -a "${WORKSPACE}/run_test.log"
}

select_a5_devices() {
  local ids=()
  local id
  local status
  local list_file="${WORKSPACE}/npu_smi_info_l.txt"
  set +e
  npu-smi info -l 2>&1 | tee -a "${WORKSPACE}/run_test.log" >"${list_file}"
  status=${PIPESTATUS[0]}
  set -e
  if [ "${status}" -ne 0 ]; then
    echo "Call api:npu-smi info -l failed, exit=${status}" | tee -a "${WORKSPACE}/run_test.log"
    rm -f "${list_file}"
    exit 1
  fi
  while read -r id; do
    ids+=("${id}")
  done < <(awk -F: '/NPU ID/ {gsub(/[[:space:]]/, "", $2); if ($2 ~ /^[0-9]+$/) print $2}' "${list_file}")
  rm -f "${list_file}"
  local npu_count="${#ids[@]}"
  if [ "${npu_count}" -lt 2 ]; then
    echo "A5 ub_ctp smoke needs >= 2 NPUs, found ${npu_count}" | tee -a "${WORKSPACE}/run_test.log"
    exit 1
  fi
  export ASCEND_RT_VISIBLE_DEVICES="${ids[0]},${ids[1]}"
  echo "A5 ub_ctp smoke uses ASCEND_RT_VISIBLE_DEVICES=${ASCEND_RT_VISIBLE_DEVICES}" | tee -a "${WORKSPACE}/run_test.log"
}

print_npu_smi() {
  local when="$1"
  local status
  echo "===== npu-smi info ${when} =====" | tee -a "${WORKSPACE}/run_test.log"
  set +e
  npu-smi info 2>&1 | tee -a "${WORKSPACE}/run_test.log"
  status=${PIPESTATUS[0]}
  set -e
  echo "npu-smi info ${when} exit=${status}" | tee -a "${WORKSPACE}/run_test.log"
  return 0
}

run_a5_smoke() {
  local script="${WORKSPACE}/${A5_SMOKE_SCRIPT}"
  local status
  if [ ! -f "${script}" ]; then
    echo "A5 smoke script not found: ${script}" | tee -a "${WORKSPACE}/run_test.log"
    return 1
  fi
  set +e
  python3 "${script}" 2>&1 | tee -a "${WORKSPACE}/run_test.log"
  status=${PIPESTATUS[0]}
  set -e
  return "${status}"
}

run_a5_bidir_smoke() {
  local script="${WORKSPACE}/${A5_BIDIR_SMOKE_SCRIPT}"
  local status
  if [ ! -f "${script}" ]; then
    echo "A5 bidirectional smoke script not found: ${script}" | tee -a "${WORKSPACE}/run_test.log"
    return 1
  fi
  set +e
  python3 "${script}" --protocol ub_ctp:device --a5-fullmesh --rounds 2 --churn-rounds 10 --base-port 47000 \
    2>&1 | tee -a "${WORKSPACE}/run_test.log"
  status=${PIPESTATUS[0]}
  set -e
  return "${status}"
}

# ==============================
# 运行测试。成功标记只由用例打印，shell 只检索 run_test.log。
# ==============================
log "run A5 ub_ctp smoke, D2rD then rD2D"
# 安装脚本会再次 source CANN set_env.sh 并改 PATH。用例开始前再激活，
# 保证 python3 是 python312，而不是镜像默认解释器。
activate_a5_python
python3 -c "import torch, torch_npu, hixl" 2>&1 | tee -a "${WORKSPACE}/run_test.log"
select_a5_devices
unset ASCEND_GLOBAL_RESOURCE_CONFIG
unset ASCEND_LOCAL_COMM_RES
print_npu_smi "before smoke"
smoke_status=0
if ! run_a5_smoke; then
  smoke_status=1
fi
if [ "${smoke_status}" -eq 0 ]; then
  log "run A5 ub_ctp bidirectional connect and teardown smoke"
  if ! run_a5_bidir_smoke; then
    smoke_status=1
  fi
fi
print_npu_smi "after smoke"

# ==============================
# 检查测试结果。日志在 EXIT 时打包，失败也会上传 slog-<target>-<run>-<time>.tar.gz。
# ==============================
log "checking test results ..."

date_time=`date +%Y%m%d`"."`date +%H%M%S`
if [ "${smoke_status}" -eq 0 ] && grep -w -e "execute e2e success" "./run_test.log"; then
  echo "$date_time : run test case success"
else
  echo "$date_time : run test case failed"
  exit 1
fi
