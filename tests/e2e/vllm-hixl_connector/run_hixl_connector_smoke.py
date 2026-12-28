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
"""Stage and run the HIXL connector smoke test in the existing A2 container."""

import argparse
import datetime
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path


DEFAULT_CONTAINER = "hixl_connector_test"
HERE = Path(__file__).resolve().parent
DEFAULT_SOURCE = HERE.parents[2] / "src/experimental/python/vllm_hixl_connector"


def ascii_ipv4_octet(part):
    """True for an ASCII decimal octet in 0-255 with no leading zero."""
    if not part.isascii() or not part.isdigit():
        return False
    number = int(part)
    return part == str(number) and 0 <= number <= 255


def invalid_host_ip_message(value):
    return (
        f"Invalid host IP: {value}, expected IPv4 with 4 dotted decimal "
        "octets in 0-255 and no leading zeros"
    )


def docker(*args, check=True, capture=False):
    return subprocess.run(
        ["docker", *map(str, args)],
        check=check,
        text=True,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.PIPE if capture else None,
    )


def stop_container_runner(container, workdir):
    # docker exec may be interrupted before its container-side process exits.
    # Check the command line before signalling a PID that may have been reused.
    code = (
        "import os,pathlib,signal,sys; "
        "w=pathlib.Path(sys.argv[1]); p=w/'runner.pid'; "
        "pid=int(p.read_text()) if p.is_file() else 0; "
        "cmd=pathlib.Path(f'/proc/{pid}/cmdline'); "
        "data=cmd.read_bytes().split(b'\\0') if cmd.is_file() else []; "
        "ours=os.fsencode(str(w/'run.py')) in data; "
        "os.kill(pid,signal.SIGTERM) if ours else None; "
        "print('signalled' if ours else 'not-running')"
    )
    outcome = docker(
        "exec", container, "python3", "-c", code, workdir, check=False, capture=True
    )
    if outcome.returncode == 0 and outcome.stdout.strip() == "signalled":
        for _ in range(40):
            done = docker(
                "exec",
                container,
                "test",
                "-f",
                f"{workdir}/.restored",
                check=False,
                capture=True,
            )
            if done.returncode == 0:
                break
            time.sleep(1)


def raise_keyboard_interrupt(_signum, _frame):
    raise KeyboardInterrupt


def inner_command(python, workdir, args):
    return [
        python,
        f"{workdir}/run.py",
        str(workdir),
        "--startup-timeout",
        str(args.startup_timeout),
        "--request-timeout",
        str(args.request_timeout),
        "--model-path",
        args.model_path,
        "--host-ip",
        args.host_ip,
    ]


def run_inside(args, source, workdir, artifacts):
    """Stage and run the smoke test in this process. Use this inside the container."""
    shutil.copytree(source, workdir / "connector")
    shutil.copy2(HERE / "vllm_hixl_smoke_container.py", workdir / "run.py")
    child = subprocess.Popen(inner_command(sys.executable, workdir, args))
    forwarded_term = False

    def forward_term(_signum, _frame):
        # One SIGTERM lets the runner restore the connector. A second SIGTERM
        # arrives during that finally and skips the restore.
        nonlocal forwarded_term
        if not forwarded_term and child.poll() is None:
            child.send_signal(signal.SIGTERM)
            forwarded_term = True
        raise KeyboardInterrupt

    previous = signal.signal(signal.SIGTERM, forward_term)
    result = 1
    try:
        result = child.wait()
    except KeyboardInterrupt:
        print("Smoke test interrupted", file=sys.stderr)
        if not forwarded_term and child.poll() is None:
            child.send_signal(signal.SIGTERM)
            forwarded_term = True
        # A later SIGTERM raises again. Keep waiting so that raise does not
        # abandon the runner before it finishes restoring the connector.
        deadline = time.monotonic() + 60
        while child.poll() is None:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                child.kill()
                try:
                    child.wait(timeout=10)
                except KeyboardInterrupt:
                    child.wait(timeout=10)
                break
            try:
                child.wait(timeout=remaining)
            except KeyboardInterrupt:
                continue
        result = 1
    finally:
        signal.signal(signal.SIGTERM, previous)
        shutil.copytree(workdir, artifacts, dirs_exist_ok=True)
        if (workdir / ".restored").is_file():
            shutil.rmtree(workdir)
        else:
            print(f"Container work directory retained: {workdir}", file=sys.stderr)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--connector-src", type=Path, default=DEFAULT_SOURCE)
    parser.add_argument(
        "--model-path",
        required=True,
        help="Absolute model-weight path visible inside the container",
    )
    parser.add_argument(
        "--host-ip",
        required=True,
        help="IPv4 address Prefill and Decode bind to",
    )
    parser.add_argument(
        "--container",
        default=DEFAULT_CONTAINER,
        help="Existing container name when launched from the host",
    )
    parser.add_argument(
        "--inside",
        action="store_true",
        help="Already inside the container; do not call docker",
    )
    parser.add_argument("--startup-timeout", type=int, default=1200)
    parser.add_argument("--request-timeout", type=int, default=300)
    parser.add_argument("--artifacts-dir", type=Path, default=HERE / "smoke_results")
    args = parser.parse_args()
    if args.startup_timeout <= 0 or args.request_timeout <= 0:
        parser.error(
            "Timeouts must be greater than 0 seconds: "
            f"--startup-timeout={args.startup_timeout}s, "
            f"--request-timeout={args.request_timeout}s"
        )
    if not args.model_path.startswith("/") or any(
        char in args.model_path for char in '"\n\\$`'
    ):
        parser.error(
            "Model path must be an absolute path without shell metacharacters "
            f"(no quotes, backslash, dollar, backtick, or newline): {args.model_path}"
        )
    octets = args.host_ip.split(".")
    if len(octets) != 4 or any(not ascii_ipv4_octet(part) for part in octets):
        parser.error(invalid_host_ip_message(args.host_ip))

    source = args.connector_src.resolve()
    required = [source / "__init__.py", source / "connector.py", source / "worker.py"]
    required += [HERE / "vllm_hixl_smoke_container.py"]
    missing = [str(path) for path in required if not path.is_file()]
    if missing:
        parser.error("Required files not found: " + ", ".join(missing))

    timestamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S_%f")
    artifacts = args.artifacts_dir.resolve() / timestamp
    artifacts.mkdir(parents=True, exist_ok=False)
    print(f"Local artifacts directory: {artifacts}", flush=True)
    # Default SIGTERM skips finally, so the container runner and replaced
    # connector would be left behind. Convert it into KeyboardInterrupt so the
    # host path still runs stop_container_runner.
    signal.signal(signal.SIGTERM, raise_keyboard_interrupt)
    if args.inside:
        workdir = Path(tempfile.mkdtemp(prefix="hixl-connector-smoke.", dir="/tmp"))
        print(f"Container work directory: {workdir}", flush=True)
        return run_inside(args, source, workdir, artifacts)

    state = docker("inspect", "-f", "{{.State.Running}}", args.container, capture=True)
    if state.stdout.strip() != "true":
        docker("start", args.container)

    workdir = docker(
        "exec",
        args.container,
        "mktemp",
        "-d",
        "/tmp/hixl-connector-smoke.XXXXXXXX",
        capture=True,
    ).stdout.strip()
    if not workdir.startswith("/tmp/hixl-connector-smoke.") or "/" in workdir[5:]:
        raise RuntimeError(
            f"Unexpected container work directory: {workdir!r}, expected "
            "/tmp/hixl-connector-smoke.XXXXXXXX with no extra path separator"
        )

    print(f"Container work directory: {workdir}", flush=True)
    result = 1
    try:
        for path, destination in [
            (source, "connector"),
            (HERE / "vllm_hixl_smoke_container.py", "run.py"),
        ]:
            docker("cp", path, f"{args.container}:{workdir}/{destination}")
        result = docker(
            "exec",
            args.container,
            *inner_command("python3", workdir, args),
            check=False,
        ).returncode
    finally:
        stop_container_runner(args.container, workdir)
        copy_result = docker(
            "cp", f"{args.container}:{workdir}/.", artifacts, check=False
        )
        if copy_result.returncode:
            result = result or copy_result.returncode
            print(
                "Could not copy artifacts; container work directory was retained.",
                file=sys.stderr,
            )
        restored = docker(
            "exec", args.container, "test", "-f", f"{workdir}/.restored", check=False
        )
        if restored.returncode == 0 and copy_result.returncode == 0:
            docker("exec", args.container, "rm", "-rf", "--", workdir, check=False)
        else:
            print(f"Container work directory retained: {workdir}", file=sys.stderr)
    return result


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"Smoke test setup failed: {exc}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print("Smoke test interrupted", file=sys.stderr)
        sys.exit(1)
