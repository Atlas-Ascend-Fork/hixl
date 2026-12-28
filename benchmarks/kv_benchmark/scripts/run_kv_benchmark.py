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

"""Launch the HIXL KV benchmark processes."""

from __future__ import annotations

import argparse
import csv
import logging
import os
import re
import shutil
import string
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

_BENCHMARKS_DIR = Path(__file__).resolve().parents[2]
if str(_BENCHMARKS_DIR) not in sys.path:
    sys.path.insert(0, str(_BENCHMARKS_DIR))
from benchmark_log import configure_logging  # noqa: E402
from kv_defaults import (  # noqa: E402
    KV_PROCESS_COUNT_BY_PLATFORM,
    default_kv_transport,
    resolve_kv_devices,
)

configure_logging()
log = logging.getLogger(__name__)
MAX_TCP_PORT = 65535
MAX_UINT32 = (1 << 32) - 1
MAX_UINT64 = (1 << 64) - 1
BYTE_SIZE_PATTERN = re.compile(r"([0-9]+)([KMG](?:I?B)?)?", re.ASCII | re.IGNORECASE)
BYTE_SIZE_FACTORS = {"": 1, "K": 1 << 10, "M": 1 << 20, "G": 1 << 30}


@dataclass
class KvProcessSpec:
    args: argparse.Namespace
    bench_bin: str
    rank: int
    device: str
    model_config: str
    run_id: str
    key_counts: str


def is_executable_file(path: Path) -> bool:
    return path.is_file() and os.access(path, os.X_OK)


def find_bench_bin() -> str:
    """Auto-detect hixl_kv_bench binary from build directory."""
    candidates = [
        Path(__file__).resolve().parents[3]
        / "build"
        / "benchmarks"
        / "kv_benchmark"
        / "hixl_kv_bench",
        Path("build/benchmarks/kv_benchmark/hixl_kv_bench"),
        Path("./hixl_kv_bench"),
    ]
    for p in candidates:
        if is_executable_file(p):
            return str(p)
    return "./hixl_kv_bench"


def find_model_config() -> str:
    """Auto-detect model config JSON relative to repo root."""
    candidates = [
        Path(__file__).resolve().parents[1] / "config" / "models.json",
        Path("kv_benchmark/config/models.json"),
        Path("benchmarks/kv_benchmark/config/models.json"),
    ]
    for p in candidates:
        if p.is_file():
            return str(p)
    return "kv_benchmark/config/models.json"


def validate_base_port(base_port: int, process_count: int) -> None:
    last_port = base_port + process_count - 1
    if not 1 <= base_port <= MAX_TCP_PORT or last_port > MAX_TCP_PORT:
        raise ValueError(
            f"ports for {process_count} processes must stay in 1..{MAX_TCP_PORT}, "
            f"got {base_port}..{last_port}"
        )


def is_positive_u64_size(value: str) -> bool:
    # Match the native ParseByteSizeText spelling and uint64 limit.
    normalized = value.translate(str.maketrans("", "", string.whitespace))
    match = BYTE_SIZE_PATTERN.fullmatch(normalized)
    if not match:
        return False
    digits, suffix = match.groups()
    digits = digits.lstrip("0")
    factor = BYTE_SIZE_FACTORS[suffix[0].upper() if suffix else ""]
    return bool(digits) and len(digits) <= len(str(MAX_UINT64)) and int(digits) <= MAX_UINT64 // factor


def parse_local_buffer_min(value: str) -> str:
    if not is_positive_u64_size(value):
        raise argparse.ArgumentTypeError("expected a positive byte size fitting uint64, e.g. 1G")
    return value


def parse_key_counts(value: str) -> str:
    # SplitComma skips fields containing only ASCII spaces.
    counts = [count for count in value.split(",") if count.strip(" ")]
    if value and (not counts or any(not is_positive_u64_size(count) for count in counts)):
        raise argparse.ArgumentTypeError("expected comma-separated positive key counts fitting uint64")
    return value


def parse_args():
    parser = argparse.ArgumentParser(description="Run HIXL KV benchmark")
    parser.add_argument(
        "--platform",
        choices=["a2", "a3", "a5"],
        default=None,
        help="Ascend platform (default KV ranks: 8 on A2/A3/A5)",
    )
    parser.add_argument(
        "--trace",
        action="store_true",
        help="Enable [TRACE] logs on rank 0 (default: off)",
    )
    parser.add_argument("--num_processes", type=int, default=None)
    parser.add_argument("--devices", default=None)
    parser.add_argument(
        "--bench_bin", default=None, help="Path to hixl_kv_bench (auto-detected)"
    )
    parser.add_argument("--output_dir", default="kv_benchmark/output")
    parser.add_argument(
        "--local_buffer_min",
        type=parse_local_buffer_min,
        default="1G",
        help="Minimum device local buffer size (e.g. 1G); allocation is max(this, workload key span)",
    )
    parser.add_argument("--pool_memory", choices=["host"], default="host")
    parser.add_argument("--model", default="deepseek-r1")
    parser.add_argument(
        "--model_config", default=None, help="Path to model config JSON (auto-detected)"
    )
    parser.add_argument(
        "--key_counts",
        type=parse_key_counts,
        default=None,
        help="KV block/key counts, comma-separated (default: 16,32,48,64)",
    )
    parser.add_argument(
        "--transfer_threads",
        type=int,
        default=8,
        help="Worker threads for concurrent key transfers (default: 8)",
    )
    parser.add_argument(
        "--transport",
        choices=["roce", "fabric_mem", "uboe", "ub_rtp", "ub"],
        default=None,
        help="Transport path (default: roce on A2, fabric_mem on A3, ub on A5; uboe, ub_rtp, ub only available on A5)",
    )
    parser.add_argument("--base_port", type=int, default=19000)
    parser.add_argument("--listen_host", default="127.0.0.1")
    parser.add_argument("--connect_host", default="127.0.0.1")
    parser.add_argument("--warmup", type=int, default=1)
    parser.add_argument("--repeat", type=int, default=10)
    parser.add_argument("--sync_timeout_sec", type=int, default=300)
    parser.add_argument(
        "--skip_plot", action="store_true", help="Skip automatic plot generation"
    )
    args = parser.parse_args()
    if not 1 <= args.repeat <= MAX_UINT32:
        parser.error(f"--repeat must be in 1..{MAX_UINT32}, got {args.repeat}")
    if not 0 <= args.warmup <= MAX_UINT32:
        parser.error(f"--warmup must be in 0..{MAX_UINT32}, got {args.warmup}")
    if args.warmup + args.repeat > MAX_UINT32:
        parser.error(
            f"--warmup + --repeat must be at most {MAX_UINT32}, got {args.warmup + args.repeat}"
        )
    if not 1 <= args.transfer_threads <= MAX_UINT32:
        parser.error(f"--transfer_threads must be in 1..{MAX_UINT32}, got {args.transfer_threads}")
    if not 0 <= args.sync_timeout_sec <= MAX_UINT32:
        parser.error(f"--sync_timeout_sec must be in 0..{MAX_UINT32}, got {args.sync_timeout_sec}")
    return args


def parse_device_ids(value: str) -> list[int]:
    parts = [part.strip() for part in value.split(",")]
    if any(not part.isascii() or not part.isdecimal() for part in parts):
        raise ValueError(
            "device IDs must be a comma-separated list of nonnegative integers"
        )
    return [int(part) for part in parts]


def _benchmark_outputs(out_dir: Path):
    for pattern in ("kv_result_rank*.csv", "kv_result_rank*.json", "kv_result_all.csv"):
        for path in out_dir.glob(pattern):
            if not path.is_dir() or path.is_symlink():
                yield path
    sync = out_dir / ".kv_sync"
    if sync.is_dir() and not sync.is_symlink():
        yield sync


def _restore_previous_outputs(out_dir: Path, backup: Path) -> None:
    for item in backup.iterdir():
        item.replace(out_dir / item.name)
    backup.rmdir()


@contextmanager
def prepare_output_dir(output_dir: str):
    """Keep the preceding results available if the launcher cannot start."""
    out_dir = Path(output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    backup = Path(tempfile.mkdtemp(prefix=".kv-previous-", dir=out_dir))
    try:
        for path in _benchmark_outputs(out_dir):
            path.replace(backup / path.name)
    except OSError:
        _restore_previous_outputs(out_dir, backup)
        raise

    try:
        yield
    except (OSError, KeyboardInterrupt):
        for path in _benchmark_outputs(out_dir):
            if path.is_dir() and not path.is_symlink():
                shutil.rmtree(path)
            else:
                path.unlink()
        _restore_previous_outputs(out_dir, backup)
        raise
    else:
        shutil.rmtree(backup)


def combine_results(output_dir: str, num_processes: int) -> Path | None:
    out_dir = Path(output_dir)
    rank_csvs = [out_dir / f"kv_result_rank{rank}.csv" for rank in range(num_processes)]
    missing_csvs = [csv_path.name for csv_path in rank_csvs if not csv_path.is_file()]
    if missing_csvs:
        log.error(
            "[ERROR] missing KV benchmark result CSV for rank(s): %s",
            ", ".join(missing_csvs),
        )
        return None

    rows = []
    fieldnames = None
    for csv_path in rank_csvs:
        try:
            with csv_path.open(newline="", encoding="utf-8") as csv_file:
                reader = csv.DictReader(csv_file, strict=True)
                columns = reader.fieldnames or []
                if not columns or len(set(columns)) != len(columns):
                    raise csv.Error(f"expected a nonempty, unique header, got {columns}")
                if fieldnames is None:
                    fieldnames = columns
                elif set(columns) != set(fieldnames):
                    raise csv.Error(f"expected columns {fieldnames}, got {columns}")
                rank_rows = []
                for row in reader:
                    if None in row or None in row.values():
                        actual = sum(row[name] is not None for name in columns)
                        actual += len(row.get(None, []))
                        raise csv.Error(
                            f"line {reader.line_num}: got {actual} fields, "
                            f"expected {len(columns)} columns"
                        )
                    rank_rows.append(row)
        except (OSError, UnicodeError, csv.Error) as exc:
            log.error(
                "[ERROR] failed to read KV benchmark result CSV %s: %s", csv_path, exc
            )
            return None
        if not rank_rows:
            log.error(
                "[ERROR] KV benchmark result CSV contains no data rows: %s", csv_path
            )
            return None
        rows.extend(rank_rows)
    if not rows or fieldnames is None:
        return None
    combined = out_dir / "kv_result_all.csv"
    with combined.open("w", newline="", encoding="utf-8") as csv_file:
        writer = csv.DictWriter(csv_file, fieldnames=fieldnames)
        writer.writeheader()
        writer.writerows(rows)
    return combined


def generate_plots(args):
    if args.skip_plot:
        return
    csv_path = Path(args.output_dir) / "kv_result_all.csv"
    if not csv_path.exists():
        csv_path = Path(args.output_dir) / "kv_result_rank0.csv"
    if not csv_path.exists():
        log.warning(f"[WARN] {csv_path} does not exist; skip plot generation")
        return
    plot_script = Path(__file__).resolve().parent / "plot_kv_benchmark.py"
    cmd = [
        sys.executable,
        str(plot_script),
        str(csv_path),
        f"--output_dir={args.output_dir}",
    ]
    log.info("[INFO] %s", " ".join(cmd))
    ret = subprocess.run(cmd, check=False)
    if ret.returncode != 0:
        log.warning(
            f"[WARN] plot generation failed for {csv_path}; keep benchmark result"
        )


def detect_platform_for_kv(platform_override: str | None) -> str:
    from platform_detect import detect_platform

    return detect_platform(platform_override)


def _kv_process_cmd(spec: KvProcessSpec) -> list[str]:
    args = spec.args
    cmd = [
        spec.bench_bin,
        f"--rank={spec.rank}",
        f"--device_id={spec.device}",
        f"--num_processes={args.num_processes}",
        f"--local_buffer_min={args.local_buffer_min}",
        f"--pool_memory={args.pool_memory}",
        f"--model={args.model}",
        f"--model_config={spec.model_config}",
        f"--transfer_threads={args.transfer_threads}",
        f"--transport={args.transport}",
        f"--output_dir={args.output_dir}",
        f"--run_id={spec.run_id}",
        f"--base_port={args.base_port}",
        f"--listen_host={args.listen_host}",
        f"--connect_host={args.connect_host}",
        f"--warmup={args.warmup}",
        f"--repeat={args.repeat}",
        f"--sync_timeout_sec={args.sync_timeout_sec}",
        f"--key_counts={spec.key_counts}",
    ]
    if args.trace:
        cmd.append("--trace=1")
    return cmd


def _log_run_config(
    args, platform_id: str, devices: list[str], model_config: str, key_counts: str
) -> None:
    log.info(
        "[INFO] platform=%s num_processes=%s devices=%s model=%s model_config=%s "
        "key_counts=%s transport=%s output_dir=%s",
        platform_id,
        args.num_processes,
        ",".join(devices),
        args.model,
        model_config,
        key_counts,
        args.transport,
        args.output_dir,
    )


def _run_kv_processes(args, bench_bin, devices, model_config, run_id, key_counts):
    procs = []
    try:
        for rank in range(args.num_processes):
            cmd = _kv_process_cmd(
                KvProcessSpec(
                    args,
                    bench_bin,
                    rank,
                    devices[rank],
                    model_config,
                    run_id,
                    key_counts,
                )
            )
            log.info("[INFO] %s", " ".join(cmd))
            try:
                procs.append(subprocess.Popen(cmd))
            except OSError as exc:
                raise OSError(
                    exc.errno,
                    f"subprocess.Popen failed for rank {rank}: {exc.strerror or exc}",
                    bench_bin,
                ) from exc
        return max((proc.wait() for proc in procs), key=abs)
    finally:
        for proc in procs:
            if proc.poll() is not None:
                continue
            try:
                proc.kill()
            except OSError:
                # ProcessLookupError and permission races must not mask the
                # exception (or KeyboardInterrupt) already in flight.
                pass
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass


def main():
    args = parse_args()
    if args.num_processes is not None and args.num_processes <= 0:
        log.error(
            "[ERROR] --num_processes must be positive, got %s", args.num_processes
        )
        return 1
    user_devs = None
    if args.devices is not None:
        try:
            user_devs = parse_device_ids(args.devices)
        except ValueError as exc:
            log.error("[ERROR] Invalid --devices: %s", exc)
            return 1
    key_counts = args.key_counts or "16,32,48,64"
    run_id = f"kv_{int(time.time())}_{os.getpid()}"
    try:
        platform_id = detect_platform_for_kv(args.platform)
    except (RuntimeError, ValueError) as exc:
        log.error("[ERROR] %s", exc)
        return 1
    if args.transport is None:
        args.transport = default_kv_transport(platform_id)
    default_num = KV_PROCESS_COUNT_BY_PLATFORM.get(platform_id, 8)
    target_processes = (
        args.num_processes if args.num_processes is not None else default_num
    )
    if args.devices is None:
        args.devices = ",".join((str(i) for i in range(target_processes)))
        user_devs = parse_device_ids(args.devices)
    bench_bin = args.bench_bin if args.bench_bin is not None else find_bench_bin()
    if not is_executable_file(Path(bench_bin)):
        source = (
            "--bench_bin"
            if args.bench_bin is not None
            else "Auto-detected benchmark binary"
        )
        log.error("[ERROR] %s must refer to an executable file: %s", source, bench_bin)
        log.error("[ERROR] Build with: bash build.sh --examples")
        return 1
    bench_bin = str(Path(bench_bin).absolute())
    model_config = (
        args.model_config if args.model_config is not None else find_model_config()
    )
    if not Path(model_config).is_file():
        source = (
            "--model_config"
            if args.model_config is not None
            else "Auto-detected model config"
        )
        log.error("[ERROR] %s must refer to a file: %s", source, model_config)
        return 1
    resolved = resolve_kv_devices(platform_id, user_devs, target_processes)
    devices = [str(d) for d in resolved]
    if len(devices) < target_processes:
        log.error(
            "[ERROR] resolved device count (%d) is less than required processes (%d)",
            len(devices),
            target_processes,
        )
        return 1
    args.num_processes = len(devices)
    try:
        validate_base_port(args.base_port, args.num_processes)
    except ValueError as exc:
        log.error("[ERROR] Invalid --base_port: %s", exc)
        return 1
    _log_run_config(args, platform_id, devices, model_config, key_counts)
    try:
        with prepare_output_dir(args.output_dir):
            ret = _run_kv_processes(
                args, bench_bin, devices, model_config, run_id, key_counts
            )
    except OSError as exc:
        log.error("[ERROR] %s", exc)
        return 1
    combined = combine_results(args.output_dir, args.num_processes)
    if combined is not None:
        log.info(f"[INFO] wrote {combined}")
    elif ret == 0:
        log.error(
            "[ERROR] KV benchmark processes succeeded but no complete rank results were produced"
        )
        ret = 1
    if ret == 0:
        generate_plots(args)
    return ret


if __name__ == "__main__":
    sys.exit(main())
