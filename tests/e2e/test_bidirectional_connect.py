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

r"""Two-process real-hardware E2E test for bidirectional connect and teardown.

Runs two barrier-synchronized phases across two Ascend NPUs:
1. Bidirectional concurrent connect (A->B and B->A simultaneously) + WRITE/READ verify.
2. Opposing concurrent connect vs disconnect churn + post-churn WRITE/READ verify.

Example CLI usage:
    ASCEND_RT_VISIBLE_DEVICES=0,1 python3 tests/e2e/test_bidirectional_connect.py \
        --protocol ub_ctp:device --a5-fullmesh --rounds 2 --churn-rounds 10
"""

import argparse
from dataclasses import dataclass
import json
import logging
import multiprocessing
import os
from pathlib import Path
import queue
import sys
import time
from typing import Optional

if __package__:
    from . import a5_ub_ctp_smoke as a5_smoke
    from . import utils as e2e_utils
else:
    _E2E_DIR = Path(__file__).resolve().parent
    if str(_E2E_DIR) not in sys.path:
        sys.path.insert(0, str(_E2E_DIR))
    import a5_ub_ctp_smoke as a5_smoke  # noqa: E402
    import utils as e2e_utils  # noqa: E402

import hixl  # noqa: E402

logger = logging.getLogger("test_bidirectional_connect")

SUPPORTED_PROTOCOLS = ("roce:device", "ub_ctp:device", "uboe:device", "ub_rtp:device")
DEFAULT_ROUNDS = 3
DEFAULT_CHURN_ROUNDS = 10
DEFAULT_BASE_PORT = 47000
DEFAULT_BLOCK_SIZE = 16 * 1024
CONNECT_TIMEOUT_MS = 60000
TRANSFER_TIMEOUT_MS = 60000
BARRIER_TIMEOUT_S = 120
WORKER_TIMEOUT_S = 300
SUCCESS_MARKER = "execute e2e success"


@dataclass(frozen=True)
class BidirConfig:
    """Configuration for the two-process bidirectional E2E test."""

    protocol: Optional[str] = None
    rounds: int = DEFAULT_ROUNDS
    churn_rounds: int = DEFAULT_CHURN_ROUNDS
    base_port: int = DEFAULT_BASE_PORT
    dev_a: int = 0
    dev_b: int = 1
    transfer_size: int = e2e_utils.TRANSFER_SIZE
    a5_fullmesh: bool = False
    local_comm_res_a: str = ""
    local_comm_res_b: str = ""


class PeerContext:
    """Owns one HIXL engine and one contiguous registered TX/RX device buffer."""

    def __init__(self, role, dev_id, local_ep, remote_ep, transfer_size):
        self.role, self.dev_id = role, dev_id
        self.local_ep, self.remote_ep = local_ep, remote_ep
        self.transfer_size = transfer_size
        self.engine = self.backing_mem = self.backing_buf = None
        self.tx_buf = self.rx_buf = None
        self.tx_addr = self.rx_addr = 0
        self.connected = False

    def initialize(self, options):
        e2e_utils.set_device(self.dev_id)
        self.engine = e2e_utils.create_engine(self.dev_id, self.local_ep, options)
        size = self.transfer_size
        addr, total_size, buf = e2e_utils.alloc_device_mem(2 * size)
        buf.fill_(0)
        e2e_utils.sync_npu(buf)
        self.backing_buf = buf
        self.tx_buf, self.rx_buf = buf[:size], buf[size:]
        self.tx_addr, self.rx_addr = addr, addr + size
        self.backing_mem = e2e_utils.RegisteredMem(
            self.engine, addr, total_size, hixl.MEM_DEVICE, buf
        )

    def connect(self):
        e2e_utils.set_device(self.dev_id)
        ret = self.engine.connect(self.remote_ep, timeout_in_millis=CONNECT_TIMEOUT_MS)
        if ret != hixl.SUCCESS:
            raise RuntimeError(
                f"[{self.role}] connect {self.local_ep}->{self.remote_ep} ret={ret}"
            )
        self.connected = True

    def disconnect(self):
        if not self.connected or self.engine is None:
            self.connected = False
            return
        e2e_utils.set_device(self.dev_id)
        ret = self.engine.disconnect(
            self.remote_ep, timeout_in_millis=CONNECT_TIMEOUT_MS
        )
        self.connected = False
        if ret != hixl.SUCCESS:
            raise RuntimeError(
                f"[{self.role}] disconnect {self.local_ep}->{self.remote_ep} ret={ret}"
            )

    def close(self):
        first_err = None
        if self.engine is not None or self.backing_mem is not None:
            e2e_utils.set_device(self.dev_id)
        if self.connected and self.engine is not None:
            try:
                self.disconnect()
            except Exception as exc:
                first_err = exc
        for name, fn in (
            ("deregister", getattr(self.backing_mem, "deregister", None)),
            ("finalize", getattr(self.engine, "finalize", None)),
        ):
            if fn is not None:
                try:
                    fn()
                except Exception as exc:
                    logger.warning("[%s] %s failed: %s", self.role, name, exc)
        self.backing_mem = self.engine = None
        if first_err is not None:
            raise first_err


def _validate_config(cfg):
    if cfg.protocol is not None and cfg.protocol not in SUPPORTED_PROTOCOLS:
        raise ValueError(
            f"Unsupported protocol={cfg.protocol!r}, expected {SUPPORTED_PROTOCOLS}"
        )
    if cfg.rounds < 1 or cfg.churn_rounds < 1:
        raise ValueError(
            f"rounds ({cfg.rounds}) and churn_rounds ({cfg.churn_rounds}) must be >= 1"
        )
    if not (1 <= cfg.base_port <= 65500):
        raise ValueError(f"base_port must be in [1, 65500], got {cfg.base_port}")
    if cfg.dev_a == cfg.dev_b or cfg.transfer_size <= 0:
        raise ValueError(
            f"Invalid devices ({cfg.dev_a}, {cfg.dev_b}) or size ({cfg.transfer_size})"
        )
    if cfg.a5_fullmesh and cfg.protocol not in (None, "ub_ctp:device"):
        raise ValueError(
            f"--a5-fullmesh requires protocol ub_ctp:device or unset, got {cfg.protocol!r}"
        )


def build_engine_options(cfg, dev_id, local_comm_res=""):
    """Build Hixl.initialize options; returns None to use platform/env defaults."""
    if cfg.protocol is None and not cfg.a5_fullmesh and not local_comm_res:
        return None
    options = {}
    proto = cfg.protocol or ("ub_ctp:device" if cfg.a5_fullmesh else None)
    if proto is not None:
        options[hixl.OPTION_GLOBAL_RESOURCE_CONFIG] = json.dumps(
            {"comm_resource_config.protocol_desc": [proto]}
        )
    elif os.environ.get("ASCEND_GLOBAL_RESOURCE_CONFIG"):
        options[hixl.OPTION_GLOBAL_RESOURCE_CONFIG] = os.environ[
            "ASCEND_GLOBAL_RESOURCE_CONFIG"
        ]
    if local_comm_res:
        p = Path(local_comm_res)
        options[hixl.OPTION_LOCAL_COMM_RES] = (
            p.read_text(encoding="utf-8") if p.is_file() else local_comm_res
        )
    elif cfg.a5_fullmesh:
        options[hixl.OPTION_LOCAL_COMM_RES] = a5_smoke.local_comm_res_for(dev_id)
    return options


def _sync_transfer(peer, op, local_addr, remote_addr, round_idx):
    descs = e2e_utils.build_op_descs(
        local_addr, remote_addr, peer.transfer_size, DEFAULT_BLOCK_SIZE
    )
    ret = peer.engine.transfer_sync(
        peer.remote_ep, op, descs, timeout_in_millis=TRANSFER_TIMEOUT_MS
    )
    if ret != hixl.SUCCESS:
        raise RuntimeError(
            f"[{peer.role}] {op.name} failed round={round_idx} ret={ret}"
        )


def _verify_bidirectional_rw(peer, remote_tx, remote_rx, barrier, round_idx):
    """Run concurrent bidirectional WRITE and READ with full data verification."""
    e2e_utils.set_device(peer.dev_id)
    is_a = peer.role == "peer_a"
    step = (round_idx % 0x3F) + 1
    local_pat = ((0xA0 if is_a else 0x50) + step) & 0xFF
    remote_pat = ((0x50 if is_a else 0xA0) + step) & 0xFF

    peer.tx_buf.fill_(local_pat)
    peer.rx_buf.fill_(0x00)
    e2e_utils.sync_npu(peer.rx_buf)
    barrier.wait(timeout=BARRIER_TIMEOUT_S)

    _sync_transfer(peer, hixl.TransferOp.WRITE, peer.tx_addr, remote_rx, round_idx)
    barrier.wait(timeout=BARRIER_TIMEOUT_S)
    e2e_utils.sync_npu(peer.rx_buf)
    if not e2e_utils.verify_data(peer.rx_buf, remote_pat):
        raise RuntimeError(
            f"[{peer.role}] WRITE mismatch round={round_idx}, expected=0x{remote_pat:02X}"
        )

    peer.rx_buf.fill_(0x00)
    e2e_utils.sync_npu(peer.rx_buf)
    barrier.wait(timeout=BARRIER_TIMEOUT_S)
    _sync_transfer(peer, hixl.TransferOp.READ, peer.rx_addr, remote_tx, round_idx)
    e2e_utils.sync_npu(peer.rx_buf)
    if not e2e_utils.verify_data(peer.rx_buf, remote_pat):
        raise RuntimeError(
            f"[{peer.role}] READ mismatch round={round_idx}, expected=0x{remote_pat:02X}"
        )
    barrier.wait(timeout=BARRIER_TIMEOUT_S)


def _run_phases(peer, remote_tx, remote_rx, barrier, cfg):
    is_a = peer.role == "peer_a"
    for r in range(cfg.rounds):
        barrier.wait(timeout=BARRIER_TIMEOUT_S)
        peer.connect()
        barrier.wait(timeout=BARRIER_TIMEOUT_S)
        _verify_bidirectional_rw(peer, remote_tx, remote_rx, barrier, r)
        barrier.wait(timeout=BARRIER_TIMEOUT_S)
        peer.disconnect()
        barrier.wait(timeout=BARRIER_TIMEOUT_S)
        logger.debug("[%s] bidir round=%d passed", peer.role, r)
    logger.info("[%s] completed %d bidirectional round(s)", peer.role, cfg.rounds)

    if is_a:
        peer.connect()
    barrier.wait(timeout=BARRIER_TIMEOUT_S)
    for r in range(cfg.churn_rounds):
        barrier.wait(timeout=BARRIER_TIMEOUT_S)
        if (r % 2 == 0) == is_a:
            peer.disconnect()
        else:
            peer.connect()
        logger.debug("[%s] churn round=%d passed", peer.role, r)
    logger.info("[%s] completed %d churn round(s)", peer.role, cfg.churn_rounds)

    barrier.wait(timeout=BARRIER_TIMEOUT_S)
    if not peer.connected:
        peer.connect()
    barrier.wait(timeout=BARRIER_TIMEOUT_S)
    _verify_bidirectional_rw(
        peer, remote_tx, remote_rx, barrier, cfg.rounds + cfg.churn_rounds
    )
    peer.disconnect()
    barrier.wait(timeout=BARRIER_TIMEOUT_S)


def _peer_worker(role, cfg, barrier, my_addr_q, peer_addr_q, result_q):
    logging.basicConfig(
        format=f"%(asctime)s [%(levelname)s] {role}: %(message)s", level=logging.INFO
    )
    e2e_utils.suppress_noisy_loggers()
    is_a = role == "peer_a"
    dev_id = cfg.dev_a if is_a else cfg.dev_b
    port_a, port_b = cfg.base_port, cfg.base_port + 1
    local_ep = f"127.0.0.1:{port_a if is_a else port_b}"
    remote_ep = f"127.0.0.1:{port_b if is_a else port_a}"
    comm_res = cfg.local_comm_res_a if is_a else cfg.local_comm_res_b
    peer = PeerContext(role, dev_id, local_ep, remote_ep, cfg.transfer_size)
    published, err = False, None
    try:
        peer.initialize(build_engine_options(cfg, dev_id, comm_res))
        my_addr_q.put((peer.tx_addr, peer.rx_addr))
        published = True
        addrs = peer_addr_q.get(timeout=BARRIER_TIMEOUT_S)
        if addrs is None:
            raise RuntimeError("Peer failed during startup")
        _run_phases(peer, addrs[0], addrs[1], barrier, cfg)
    except Exception as exc:
        logger.exception("[%s] bidirectional test failed", role)
        err = f"{type(exc).__name__}: {exc}"
        barrier.abort()
    finally:
        if not published:
            my_addr_q.put(None)
        try:
            peer.close()
        except Exception as exc:
            logger.exception("[%s] cleanup failed", role)
            err = err or f"cleanup {type(exc).__name__}: {exc}"
        result_q.put((role, err))
    if err is not None:
        raise SystemExit(1)


def _terminate_process(proc):
    if proc.is_alive():
        proc.terminate()
        proc.join(timeout=10)
    if proc.is_alive():
        proc.kill()
        proc.join(timeout=10)


def run_bidirectional_connect_and_churn(cfg):
    """Run two-process bidirectional connect and opposing connect/disconnect churn."""
    _validate_config(cfg)
    ctx = multiprocessing.get_context("spawn")
    barrier = ctx.Barrier(2)
    addr_a_q, addr_b_q, result_q = ctx.Queue(), ctx.Queue(), ctx.Queue()
    proc_a = ctx.Process(
        target=_peer_worker, args=("peer_a", cfg, barrier, addr_a_q, addr_b_q, result_q)
    )
    proc_b = ctx.Process(
        target=_peer_worker, args=("peer_b", cfg, barrier, addr_b_q, addr_a_q, result_q)
    )
    try:
        proc_a.start()
        proc_b.start()
        deadline = time.monotonic() + WORKER_TIMEOUT_S
        proc_a.join(timeout=max(0.0, deadline - time.monotonic()))
        proc_b.join(timeout=max(0.0, deadline - time.monotonic()))
        if proc_a.is_alive() or proc_b.is_alive():
            barrier.abort()
            raise RuntimeError(
                f"Timed out after {WORKER_TIMEOUT_S}s "
                f"(alive: a={proc_a.is_alive()}, b={proc_b.is_alive()})"
            )
    finally:
        _terminate_process(proc_a)
        _terminate_process(proc_b)

    results = {}
    for _ in range(2):
        try:
            role, err = result_q.get(timeout=10)
        except queue.Empty as exc:
            raise RuntimeError("Worker exited without returning a result") from exc
        results[role] = err
    if proc_a.exitcode != 0 or proc_b.exitcode != 0 or any(results.values()):
        raise RuntimeError(
            f"Bidirectional test failed: exit=({proc_a.exitcode}, {proc_b.exitcode}), "
            f"errors={results}"
        )
    logger.info(
        "Bidirectional connect and churn passed (protocol=%s, rounds=%d, churn=%d)",
        cfg.protocol or "default",
        cfg.rounds,
        cfg.churn_rounds,
    )


def _config_from_env(validate=True):
    cfg = BidirConfig(
        protocol=os.environ.get("HIXL_E2E_BIDIR_PROTOCOL", "").strip() or None,
        rounds=int(os.environ.get("HIXL_E2E_BIDIR_ROUNDS", str(DEFAULT_ROUNDS))),
        churn_rounds=int(
            os.environ.get("HIXL_E2E_BIDIR_CHURN_ROUNDS", str(DEFAULT_CHURN_ROUNDS))
        ),
        base_port=int(
            os.environ.get("HIXL_E2E_BIDIR_BASE_PORT", str(DEFAULT_BASE_PORT))
        ),
        a5_fullmesh=os.environ.get("HIXL_E2E_A5_FULLMESH", "0") == "1",
        local_comm_res_a=os.environ.get("HIXL_E2E_LOCAL_COMM_RES_A", ""),
        local_comm_res_b=os.environ.get("HIXL_E2E_LOCAL_COMM_RES_B", ""),
    )
    if validate:
        _validate_config(cfg)
    return cfg


class TestBidirectionalConnect:
    """Pytest suite for two-process bidirectional connect and churn."""

    def test_bidirectional_connect_and_churn(self):
        run_bidirectional_connect_and_churn(_config_from_env())


def _parse_args(argv=None):
    env = _config_from_env(validate=False)
    p = argparse.ArgumentParser(description="Two-process bidirectional connect E2E.")
    p.add_argument("--protocol", choices=SUPPORTED_PROTOCOLS, default=env.protocol)
    p.add_argument("--rounds", type=int, default=env.rounds)
    p.add_argument("--churn-rounds", type=int, default=env.churn_rounds)
    p.add_argument("--base-port", type=int, default=env.base_port)
    p.add_argument("--dev-a", type=int, default=env.dev_a)
    p.add_argument("--dev-b", type=int, default=env.dev_b)
    p.add_argument("--transfer-size", type=int, default=env.transfer_size)
    p.add_argument("--a5-fullmesh", action="store_true", default=env.a5_fullmesh)
    p.add_argument("--local-comm-res-a", default=env.local_comm_res_a)
    p.add_argument("--local-comm-res-b", default=env.local_comm_res_b)
    cfg = BidirConfig(**vars(p.parse_args(argv)))
    try:
        _validate_config(cfg)
    except ValueError as exc:
        p.error(str(exc))
    return cfg


def main(argv=None):
    logging.basicConfig(
        format="%(asctime)s [%(levelname)s] %(message)s", level=logging.INFO
    )
    try:
        run_bidirectional_connect_and_churn(_parse_args(argv))
    except Exception:
        logger.exception("Bidirectional connect E2E failed")
        return 1
    print(SUCCESS_MARKER, flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
