#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# ----------------------------------------------------------------------------
# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------
"""Run inside the A2 container; do not invoke against a production deployment."""

import argparse
import json
import os
import re
import signal
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path


CONNECTOR_PARENT = Path(
    "/vllm-workspace/vllm-ascend/vllm_ascend/distributed/kv_transfer/kv_p2p"
)
TARGET = CONNECTOR_PARENT / "vllm_hixl_connector"
LOCK = Path("/tmp/hixl-connector-smoke.lock")
OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


# These scripts mirror the A2 deployment configuration.
P_STARTUP_SCRIPT = r"""#!/bin/bash
#export VLLM_LOGGING_LEVEL=DEBUG

TIMESTAMP=$(date +"%Y%m%d%H%M")

unset https_proxy
unset http_proxy

MASTER_IP_ADDRESS="<host-ip>"
IP_ADDRESS="<host-ip>"
SERVICE_PORT=8600

export NETWORK_CARD_NAME="enp67s0f5"
export HCCL_IF_IP=$IP_ADDRESS
export GLOO_SOCKET_IFNAME=$NETWORK_CARD_NAME
export TP_SOCKET_IFNAME=$NETWORK_CARD_NAME
export HCCL_SOCKET_IFNAME=$NETWORK_CARD_NAME
export VLLM_USE_V1=1

export ASCEND_RT_VISIBLE_DEVICES=0,1,2,3

PREFILL_DATA_PARALLEL_SIZE=1
PREFILL_TENSOR_PARALLEL_SIZE=4

DECODE_DATA_PARALLEL_SIZE=1
DECODE_TENSOR_PARALLEL_SIZE=4


MODEL_PATH="/path/to/model"
MODEL_NAME="Qwen3.8-27B"
TOOL_CALL_PARSER="qwen3_coder"
REASONING_PARSER="qwen3"

# LIBJEMALLOC_SO_PATH="/usr/lib/aarch64-linux-gnu/libjemalloc.so.2"
GPU_MEMORY_USE=0.9

MAX_BATCHED_TOKENS=32768
ADDITIONAL_CONFIG='{"recompute_scheduler_enable": true, "enable_cpu_binding":true}'

export HCCL_BUFFSIZE=1024
export HCCL_INTRA_ROCE_ENABLE=1

export OMP_NUM_THREADS=100
export OMP_PROC_BIND=false
export TASK_QUEUE_ENABLE=1
export LD_PRELOAD=$LIBJEMALLOC_SO_PATH:$LD_PRELOAD
export PYTORCH_NPU_ALLOC_CONF=expandable_segments:True
export HCCL_IF_IP="$IP_ADDRESS"

exec vllm serve "$MODEL_PATH" \
--host "$IP_ADDRESS" \
--port "$SERVICE_PORT" \
--data-parallel-size 1 \
--tensor-parallel-size 4 \
--served-model-name "$MODEL_NAME" \
--max_model_len 204800 \
--enable-chunked-prefill \
--max-num-batched-tokens "$MAX_BATCHED_TOKENS" \
--max-num-seqs 2 \
--trust-remote-code \
--gpu_memory_utilization "$GPU_MEMORY_USE" \
--no-disable-hybrid-kv-cache-manager \
--enable-auto-tool-choice \
--tool-call-parser "$TOOL_CALL_PARSER" \
--reasoning-parser "$REASONING_PARSER" \
--mm-processor-cache-gb 0 \
--mamba-cache-mode align \
--async-scheduling \
--enable-prefix-caching \
--speculative_config '{"method": "qwen3_5_mtp", "num_speculative_tokens": 3, "enforce_eager": true}' \
--enforce-eager \
--additional-config "$ADDITIONAL_CONFIG" \
--kv-transfer-config \
  '{"kv_connector": "HIXLConnector",
  "kv_connector_module_path": "vllm_ascend.distributed.kv_transfer.kv_p2p.vllm_hixl_connector.connector",
  "kv_role": "kv_producer",
  "engine_id": "qwen38-P",
  "kv_port": 23010,
  "kv_connector_extra_config": {
            "prefill": {
                    "dp_size": 1,
                    "tp_size": 4
             },
             "decode": {
                    "dp_size": 1,
                    "tp_size": 4
             }
      }
   }'"""

D_STARTUP_SCRIPT = r"""#!/bin/bash
#export VLLM_LOGGING_LEVEL=DEBUG

TIMESTAMP=$(date +"%Y%m%d%H%M")

unset https_proxy
unset http_proxy

MASTER_IP_ADDRESS="<host-ip>"
IP_ADDRESS="<host-ip>"
SERVICE_PORT=8700

export NETWORK_CARD_NAME="enp67s0f5"
export HCCL_IF_IP=$IP_ADDRESS
export GLOO_SOCKET_IFNAME=$NETWORK_CARD_NAME
export TP_SOCKET_IFNAME=$NETWORK_CARD_NAME
export HCCL_SOCKET_IFNAME=$NETWORK_CARD_NAME
export VLLM_USE_V1=1

export ASCEND_RT_VISIBLE_DEVICES=4,5,6,7

PREFILL_DATA_PARALLEL_SIZE=1
PREFILL_TENSOR_PARALLEL_SIZE=4

DECODE_DATA_PARALLEL_SIZE=1
DECODE_TENSOR_PARALLEL_SIZE=4


MODEL_PATH="/path/to/model"
MODEL_NAME="Qwen3.8-27B"
TOOL_CALL_PARSER="qwen3_coder"
REASONING_PARSER="qwen3"

# LIBJEMALLOC_SO_PATH="/usr/lib/aarch64-linux-gnu/libjemalloc.so.2"
GPU_MEMORY_USE=0.9

MAX_BATCHED_TOKENS=256
#ADDITIONAL_CONFIG='{"enable_cpu_binding":true}'
ADDITIONAL_CONFIG='{"recompute_scheduler_enable": true, "enable_cpu_binding":true}'

export HCCL_BUFFSIZE=1024
export HCCL_INTRA_ROCE_ENABLE=1

export OMP_NUM_THREADS=100
export OMP_PROC_BIND=false
export TASK_QUEUE_ENABLE=1
export LD_PRELOAD=$LIBJEMALLOC_SO_PATH:$LD_PRELOAD
export PYTORCH_NPU_ALLOC_CONF=expandable_segments:True
export HCCL_IF_IP="$IP_ADDRESS"

exec vllm serve "$MODEL_PATH" \
--host "$IP_ADDRESS" \
--port "$SERVICE_PORT" \
--data-parallel-size 1 \
--tensor-parallel-size 4 \
--served-model-name "$MODEL_NAME" \
--max_model_len 204800 \
--enable-chunked-prefill \
--max-num-batched-tokens "$MAX_BATCHED_TOKENS" \
--max-num-seqs 16 \
--trust-remote-code \
--gpu_memory_utilization "$GPU_MEMORY_USE" \
--no-disable-hybrid-kv-cache-manager \
--enable-auto-tool-choice \
--tool-call-parser "$TOOL_CALL_PARSER" \
--reasoning-parser "$REASONING_PARSER" \
--mm-processor-cache-gb 0 \
--async-scheduling \
--mamba-cache-mode align \
--enable-prefix-caching \
--speculative_config '{"method": "qwen3_5_mtp", "num_speculative_tokens": 3, "enforce_eager": true}' \
--compilation-config '{"cudagraph_mode": "FULL_DECODE_ONLY","cudagraph_capture_sizes":[1,2,4,8,16,32,64,128,256]}' \
--additional-config "$ADDITIONAL_CONFIG" \
--kv-transfer-config \
  '{"kv_connector": "HIXLConnector",
  "kv_connector_module_path": "vllm_ascend.distributed.kv_transfer.kv_p2p.vllm_hixl_connector.connector",
  "kv_role": "kv_consumer",
  "engine_id": "qwen38-D",
  "kv_port": 23020,
  "kv_connector_extra_config": {
            "prefill": {
                    "dp_size": 1,
                    "tp_size": 4
             },
             "decode": {
                    "dp_size": 1,
                    "tp_size": 4
             }
      }
   }'"""

STARTUP_SCRIPTS = {"P": P_STARTUP_SCRIPT, "D": D_STARTUP_SCRIPT}


def ascii_ipv4_octet(part):
    """True for an ASCII decimal octet in 0-255 with no leading zero."""
    if not part.isascii() or not part.isdigit():
        return False
    number = int(part)
    return part == str(number) and 0 <= number <= 255


def validate_host_ip(value):
    parts = value.split(".")
    if len(parts) != 4:
        raise ValueError(
            f"Invalid host IP: {value}, expected IPv4 with 4 dot-separated "
            "octets in 0-255"
        )
    for part in parts:
        if not ascii_ipv4_octet(part):
            raise ValueError(
                f"Invalid host IP: {value}, expected each octet to be a "
                "decimal number in 0-255 without leading zeros"
            )
    return value


def validate_model_path(value):
    if not value.startswith("/") or any(char in value for char in '"\n\\$`'):
        raise ValueError(
            f"Model path must be an absolute path without shell metacharacters: {value}"
        )
    return value


def apply_runtime_settings(text, model_path, host_ip):
    """Fill the startup script with the caller-supplied model path and host IP."""
    text, ip_count = re.subn(
        r'^(\s*(?:MASTER_)?IP_ADDRESS=)"[^"\n]*"',
        lambda match: f'{match.group(1)}"{host_ip}"',
        text,
        flags=re.MULTILINE,
    )
    if ip_count != 2:
        raise ValueError(f"startup script: expected 2 IP assignments, found {ip_count}")
    text, path_count = re.subn(
        r'^(\s*MODEL_PATH=)"[^"\n]*"',
        lambda match: f'{match.group(1)}"{model_path}"',
        text,
        flags=re.MULTILINE,
    )
    if path_count != 1:
        raise ValueError(
            f"startup script: expected 1 MODEL_PATH assignment, found {path_count}"
        )
    return text


def read_settings(text, name):
    text = text.replace("\r\n", "\n")
    settings = {}
    for field in ("IP_ADDRESS", "SERVICE_PORT", "MODEL_PATH", "MODEL_NAME"):
        match = re.search(
            rf'^\s*{field}=(?:"([^"\n]*)"|([^\s#]+))\s*$', text, re.MULTILINE
        )
        if not match:
            raise ValueError(f"{name} startup script: missing {field}")
        settings[field] = (
            match.group(1) if match.group(1) is not None else match.group(2)
        )
    settings["SERVICE_PORT"] = int(settings["SERVICE_PORT"])
    return text, settings


def endpoint(settings):
    return f"http://{settings['IP_ADDRESS']}:{settings['SERVICE_PORT']}"


def request(url, payload=None, timeout=5):
    data = None if payload is None else json.dumps(payload).encode("utf-8")
    headers = {} if data is None else {"Content-Type": "application/json"}
    req = urllib.request.Request(url, data=data, headers=headers)
    try:
        with OPENER.open(req, timeout=timeout) as response:
            body = response.read()
            return json.loads(body) if payload is not None else response.status
    except urllib.error.HTTPError as exc:
        detail = exc.read().decode("utf-8", errors="replace")[:2000]
        raise RuntimeError(f"HTTP {exc.code} from {url}: {detail}") from exc


def port_in_use(settings):
    with socket.socket() as sock:
        sock.settimeout(1)
        return sock.connect_ex((settings["IP_ADDRESS"], settings["SERVICE_PORT"])) == 0


def wait_ready(services, timeout):
    deadline = time.monotonic() + timeout
    pending = set(services)
    while pending and time.monotonic() < deadline:
        for name, (process, settings) in services.items():
            if process.poll() is not None:
                raise RuntimeError(
                    f"{name} service exited with code {process.returncode}; see its log"
                )
            if name not in pending:
                continue
            try:
                if request(endpoint(settings) + "/health", timeout=2) == 200:
                    print(f"{name} service ready at {endpoint(settings)}", flush=True)
                    pending.remove(name)
            except (OSError, RuntimeError, urllib.error.URLError):
                pass
        if pending:
            time.sleep(2)
    if pending:
        raise TimeoutError(
            f"Services not ready within {timeout}s: {', '.join(sorted(pending))}"
        )


def nonempty_blocks(value):
    if isinstance(value, (list, tuple)):
        return any(nonempty_blocks(item) for item in value)
    return value is not None


def test_request(prefill, decode, timeout):
    # A fresh prompt with several blocks forces a meaningful KV handoff.
    prompt = (
        "The quick brown fox jumps over the lazy dog. " * 96
    ) + "In one word, the animal is"
    common = {
        "model": prefill["MODEL_NAME"],
        "prompt": prompt,
        "max_tokens": 16,
        "temperature": 0,
        "stream": False,
    }
    p_request = dict(common, max_tokens=1, min_tokens=1)
    p_request["kv_transfer_params"] = {
        "do_remote_decode": True,
        "do_remote_prefill": False,
        "remote_engine_id": None,
        "remote_block_ids": None,
        "remote_host": None,
        "remote_port": None,
    }
    p_response = request(endpoint(prefill) + "/v1/completions", p_request, timeout)
    params = p_response.get("kv_transfer_params")
    if not isinstance(params, dict) or not nonempty_blocks(
        params.get("remote_block_ids")
    ):
        raise AssertionError(
            "Prefill response did not provide nonempty remote_block_ids"
        )
    for key in ("remote_engine_id", "remote_request_id", "remote_host", "remote_port"):
        if params.get(key) is None:
            raise AssertionError(f"Prefill response missing kv_transfer_params.{key}")
    if params.get("do_remote_prefill") is not True:
        raise AssertionError("Prefill did not request remote KV loading")

    d_request = dict(common, kv_transfer_params=params)
    d_response = request(endpoint(decode) + "/v1/completions", d_request, timeout)
    choices = d_response.get("choices") or []
    if (
        not choices
        or not isinstance(choices[0].get("text"), str)
        or not choices[0]["text"].strip()
    ):
        raise AssertionError("Decode response did not contain generated text")
    return str(params["remote_request_id"]), d_response


def wait_transfer(log_path, request_id, timeout=30):
    pattern = re.compile(
        r"KV cache transfer for request "
        + re.escape(request_id)
        + r" took .*?size=(\d+) bytes"
    )
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        log = log_path.read_text(encoding="utf-8", errors="replace")
        match = pattern.search(log)
        if match and int(match.group(1)) > 0:
            return int(match.group(1))
        time.sleep(1)
    raise AssertionError(
        f"No completed nonzero KV transfer for request {request_id}; see D.log"
    )


def stop_services(processes):
    for process in processes:
        try:
            os.killpg(process.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
    deadline = time.monotonic() + 15
    for process in processes:
        try:
            process.wait(timeout=max(0, deadline - time.monotonic()))
        except subprocess.TimeoutExpired:
            pass
    for process in processes:
        # wait() already reaped exited leaders. Their PIDs can be reused within
        # the 15s timeout, so do not signal a process group that is no longer ours.
        if process.poll() is not None:
            continue
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            raise RuntimeError(f"Could not stop service process {process.pid}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("workdir", type=Path)
    parser.add_argument("--startup-timeout", type=int, required=True)
    parser.add_argument("--request-timeout", type=int, required=True)
    parser.add_argument(
        "--model-path",
        required=True,
        help="Absolute path of the model weights inside the container",
    )
    parser.add_argument(
        "--host-ip", required=True, help="IPv4 address Prefill and Decode bind to"
    )
    args = parser.parse_args()
    try:
        model_path = validate_model_path(args.model_path)
        host_ip = validate_host_ip(args.host_ip)
    except ValueError as exc:
        parser.error(str(exc))
    workdir = args.workdir.resolve()
    if workdir.parent != Path("/tmp") or not workdir.name.startswith(
        "hixl-connector-smoke."
    ):
        raise ValueError(
            f"Unexpected work directory: {workdir}, expected "
            "/tmp/hixl-connector-smoke.<suffix>"
        )
    (workdir / "runner.pid").write_text(str(os.getpid()), encoding="ascii")
    if args.startup_timeout <= 0 or args.request_timeout <= 0:
        raise ValueError(
            "Timeouts must be greater than 0 seconds: "
            f"--startup-timeout={args.startup_timeout}s, "
            f"--request-timeout={args.request_timeout}s"
        )
    texts, settings = {}, {}
    for name in ("P", "D"):
        texts[name], settings[name] = read_settings(
            apply_runtime_settings(STARTUP_SCRIPTS[name], model_path, host_ip), name
        )
        mismatches = []
        if settings[name]["MODEL_PATH"] != model_path:
            mismatches.append(
                f"model path actual {settings[name]['MODEL_PATH']!r} "
                f"expected {model_path!r}"
            )
        if settings[name]["IP_ADDRESS"] != host_ip:
            mismatches.append(
                f"host IP actual {settings[name]['IP_ADDRESS']!r} expected {host_ip!r}"
            )
        if mismatches:
            raise ValueError(
                f"{name} startup script did not receive the requested settings: "
                + "; ".join(mismatches)
            )
        if not Path(settings[name]["MODEL_PATH"]).is_dir():
            raise FileNotFoundError(
                f"{name} model path does not exist or is not a directory: "
                f"{settings[name]['MODEL_PATH']}, expected an existing directory"
            )
        if port_in_use(settings[name]):
            raise RuntimeError(
                f"{name} HTTP port is already in use: {endpoint(settings[name])}"
            )
    if settings["P"]["MODEL_NAME"] != settings["D"]["MODEL_NAME"]:
        raise ValueError(
            "P and D served model names differ: "
            f"P={settings['P']['MODEL_NAME']!r}, D={settings['D']['MODEL_NAME']!r}"
        )
    for name in ("P", "D"):
        (workdir / f"{name}.sh").write_text(texts[name], encoding="utf-8")
    if not CONNECTOR_PARENT.is_dir():
        raise FileNotFoundError(
            f"vLLM Ascend connector parent not found: {CONNECTOR_PARENT}"
        )
    LOCK.mkdir()  # Atomic: do not interfere with another smoke test.
    staging = None
    backup = None
    moved_original = False
    installed = False
    processes = []
    logs = []
    restored = False
    try:
        # Stage next to the target: /tmp and /vllm-workspace can be on
        # different filesystems, where rename cannot move a directory.
        staging = Path(
            tempfile.mkdtemp(prefix=".hixl-connector-smoke-", dir=CONNECTOR_PARENT)
        )
        backup = staging / "previous_connector"
        shutil.copytree(workdir / "connector", staging / "new_connector")
        if TARGET.exists() or TARGET.is_symlink():
            TARGET.rename(backup)
            moved_original = True
        (staging / "new_connector").rename(TARGET)
        installed = True
        env = os.environ.copy()
        paths = ["/vllm-workspace/vllm-ascend", "/vllm-workspace/vllm"]
        if env.get("PYTHONPATH"):
            paths.append(env["PYTHONPATH"])
        env["PYTHONPATH"] = os.pathsep.join(paths)
        verify = (
            "import importlib,pathlib,vllm; "
            "m=importlib.import_module('vllm_ascend.distributed.kv_transfer.kv_p2p.vllm_hixl_connector.connector'); "
            f"expected=pathlib.Path({str(TARGET)!r}).resolve(); "
            "actual=pathlib.Path(m.__file__).resolve(); "
            "print('vLLM:', getattr(vllm,'__version__','unknown'), vllm.__file__); "
            "print('connector:', actual); "
            "assert expected in actual.parents, "
            "f'Unexpected connector path: {actual}, expected under {expected}'"
        )
        subprocess.run([sys.executable, "-c", verify], env=env, check=True)
        services = {}
        for name in ("P", "D"):
            log = (workdir / f"{name}.log").open("w", encoding="utf-8")
            logs.append(log)
            process = subprocess.Popen(
                ["bash", str(workdir / f"{name}.sh")],
                cwd=workdir,
                env=env,
                stdout=log,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )
            processes.append(process)
            services[name] = (process, settings[name])
        wait_ready(services, args.startup_timeout)
        request_id, response = test_request(
            settings["P"], settings["D"], args.request_timeout
        )
        transfer_bytes = wait_transfer(workdir / "D.log", request_id)
        summary = {
            "request_id": request_id,
            "transfer_bytes": transfer_bytes,
            "response": response,
        }
        (workdir / "result.json").write_text(
            json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8"
        )
        print(
            f"PASS: request {request_id} completed; KV transfer: {transfer_bytes} bytes",
            flush=True,
        )
    finally:
        try:
            stop_services(processes)
            for log in logs:
                log.close()
            if installed:
                TARGET.rename(staging / "tested_connector")
            if moved_original:
                backup.rename(TARGET)
            if staging is not None:
                shutil.rmtree(staging)
            (workdir / ".restored").touch()
            restored = True
        finally:
            if restored:
                LOCK.rmdir()
            else:
                print(
                    f"Connector restoration failed; retain {backup} and {LOCK}",
                    file=sys.stderr,
                )


def interrupt(_signum, _frame):
    raise KeyboardInterrupt


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, interrupt)
    try:
        main()
    except (Exception, KeyboardInterrupt) as exc:
        print(f"FAIL: {type(exc).__name__}: {exc}", file=sys.stderr, flush=True)
        sys.exit(1)
