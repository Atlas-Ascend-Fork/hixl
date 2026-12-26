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

echo "start run test case, please wait ..."
cd ${WORKSPACE}

export ASCEND_GLOBAL_LOG_LEVEL=1
export ASCEND_HOST_LOG_FILE_NUM=1000
export ASCEND_SLOG_PRINT_TO_STDOUT=0
source /usr/local/Ascend/cann/set_env.sh

log() {
  local dt
  dt=$(date '+%Y%m%d.%H%M%S')
  echo "===================================================================="
  echo "$dt : $*"
  echo "===================================================================="
}

# acl.rt.set_device opens the device and runs TsdOpen. A cold NPU sinks AICPU
# packages there, which can take longer than the first sample's 5s wait.
# The driver bounds one package wait at 140s. 180s per card lets that finish
# and still stops a hang from using the whole 30-minute smoke job.
warmup_smoke_devices() {
  log "warmup devices before samples: $*"
  local device_id one rc=0
  for device_id in "$@"; do
    one=0
    # python -u flushes through the tee pipe, so a slow open is visible.
    timeout --kill-after=20s 180s python3 -u - "${device_id}" <<'PY' || one=$?
import sys
import acl

def check(api_name, ret, device_id):
    if ret not in (0, None):
        raise SystemExit(
            f"Call api:{api_name} failed, ret={ret}, device_id={device_id}")

ret = acl.init()
check("acl.init", ret, -1)
for raw_id in sys.argv[1:]:
    device_id = int(raw_id)
    print(f"warmup device {device_id}: acl.rt.set_device")
    check("acl.rt.set_device", acl.rt.set_device(device_id), device_id)
    check("acl.rt.reset_device", acl.rt.reset_device(device_id), device_id)
    print(f"warmup device {device_id} done")
check("acl.finalize", acl.finalize(), -1)
PY
    if [ "${one}" -eq 124 ] || [ "${one}" -eq 137 ]; then
      log "warmup device ${device_id} timed out (${one})"
      rc=${one}
    elif [ "${one}" -ne 0 ]; then
      log "warmup device ${device_id} failed (${one})"
      rc=${one}
    fi
  done
  return "${rc}"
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
  local target="${SMOKE_TARGET:-unknown}"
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
  # run_example.sh is executed after cd ./examples, so its tee log is not ${WORKSPACE}/run_test.log.
  if [ -f "${WORKSPACE}/examples/run_test.log" ]; then
    cp -a "${WORKSPACE}/examples/run_test.log" "${stage}/examples_run_test.log"
    echo "packed ${WORKSPACE}/examples/run_test.log"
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

log "init test case, please wait ..."

ln -sf /usr/bin/python3.10 /opt/conda/bin/python3
python3 --version

source /usr/local/Ascend/cann/set_env.sh
wget -nv https://ascend-ci.obs.cn-north-4.myhuaweicloud.com/${obs_path}/cann-hixl_linux-aarch64_ubuntu24.run
wget -nv https://ascend-ci.obs.cn-north-4.myhuaweicloud.com/${obs_path}/examples_arm_ubuntu24.tar.gz
mkdir -p build
tar -zxf examples_arm_ubuntu24.tar.gz -C build
cd build
ls -l
cd examples
ls -l
pwd
cd ${WORKSPACE}
cp /usr/local/Ascend/cann/opp/built-in/op_impl/aicpu/kernel/cann-hixl-compat.tar.gz  /usr/local/
chmod +x ./*.run
bash ./*.run --install-path=/usr/local/Ascend --full --quiet --pylocal 2>&1 | tee -a ./run_test.log
rm -rf /usr/local/Ascend/cann/opp/built-in/op_impl/aicpu/kernel/cann-hixl-compat.tar.gz
mv /usr/local/cann-hixl-compat.tar.gz /usr/local/Ascend/cann/opp/built-in/op_impl/aicpu/kernel/
export PATH=$PATH:/usr/local/Ascend/driver/tools
source /usr/local/Ascend/cann/set_env.sh
# Run after cann-hixl-compat.tar.gz is restored. Warming up earlier sinks a
# package the samples will not use. Warmup is best-effort: the samples do not
# depend on pyacl, so a warmup failure must not skip run_example.sh.
set +e
warmup_smoke_devices 0 1 2>&1 | tee -a ./run_test.log
status=${PIPESTATUS[0]}
set -e
[ "${status}" -eq 0 ] || log "warmup failed (${status}), continue to samples"
cd ./examples && bash run_example.sh 0 1  2>&1 | tee -a ./run_test.log


# ==============================
# 检查测试结果。日志在 EXIT 时打包，失败也会生成 slog-<target>-<run>-<time>.tar.gz。
# ==============================
log "checking test results ..."

date_time=`date +%Y%m%d`"."`date +%H%M%S`
if grep -w -e "execute samples success" "./run_test.log"; then
  echo "$date_time : run test case success"
else
  echo "$date_time : run test case failed"
  exit 1
fi
