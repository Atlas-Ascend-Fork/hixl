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

"""A5 standard-card smoke for ub_ctp device WRITE and READ.

The smoke machines cannot auto-generate LocalCommRes yet. Each process selects
one of the four fullmesh tables below. The index is the DCMI chip physical id
modulo 4, so cards 4-7 reuse the fullmesh of cards 0-3.

Run from the repository root:

    ASCEND_RT_VISIBLE_DEVICES=0,1 python3 tests/e2e/a5_ub_ctp_smoke.py

pytest does not collect this file. On success it prints ``execute e2e success``.
"""

import ctypes
import json
import logging
import multiprocessing
import os
import queue
import sys
from contextlib import ExitStack
from pathlib import Path

_E2E_DIR = Path(__file__).resolve().parent
if str(_E2E_DIR) not in sys.path:
    sys.path.insert(0, str(_E2E_DIR))

from utils import (  # noqa: E402
    RegisteredMem,
    alloc_device_mem,
    build_op_descs,
    create_engine,
    suppress_noisy_loggers,
    verify_data,
)

import hixl  # noqa: E402

logger = logging.getLogger("a5_ub_ctp_smoke")

TRANSFER_SIZE = 4 * 1024 * 1024
BLOCK_SIZE = 64 * 1024
CONNECT_TIMEOUT_MS = 120000
TRANSFER_TIMEOUT_MS = 60000
READY_TIMEOUT_S = 180
CLIENT_TIMEOUT_S = 180
SERVER_JOIN_TIMEOUT_S = 60
SERVER_BYTE = 0xCC
CLIENT_BYTE = 0xDD
SUCCESS_MARKER = "execute e2e success"
INITIATOR_LOGICAL_ID = 0
TARGET_LOGICAL_ID = 1
D2RD_PORT = 46000
RD2D_PORT = 46100
PROTOCOL_CONFIG = json.dumps({"comm_resource_config.protocol_desc": ["ub_ctp:device"]})
_DCMI_LIB = None
# Device ub_ctp fullmesh for smoke-machine cards 0-3. Index is phyid % 4.
_LOCAL_COMM_RES_BY_SLOT = (
    {
        "version": "1.3",
        "net_instance_id": "superpod1_1",
        "endpoint_list": [
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0020",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0023",
            },
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0028",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf002a",
            },
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0030",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0031",
            },
        ],
    },
    {
        "version": "1.3",
        "net_instance_id": "superpod1_1",
        "endpoint_list": [
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0021",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0022",
            },
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0029",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf002b",
            },
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0031",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0030",
            },
        ],
    },
    {
        "version": "1.3",
        "net_instance_id": "superpod1_1",
        "endpoint_list": [
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0022",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0021",
            },
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf002a",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0028",
            },
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0032",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0033",
            },
        ],
    },
    {
        "version": "1.3",
        "net_instance_id": "superpod1_1",
        "endpoint_list": [
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0023",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0020",
            },
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf002b",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0029",
            },
            {
                "protocol": "ub_ctp",
                "comm_id": "000000000000000000100000dfdf0033",
                "placement": "device",
                "dst_eid": "000000000000000000100000dfdf0032",
            },
        ],
    },
)


def visible_device_ids():
    """Return the distinct ASCII decimal NPU ids in ASCEND_RT_VISIBLE_DEVICES."""
    raw = os.environ.get("ASCEND_RT_VISIBLE_DEVICES", "")
    ids = []
    seen = set()
    for item in raw.split(","):
        text = item.strip()
        if not text:
            continue
        if not text.isascii() or not text.isdigit():
            raise RuntimeError(
                f"ASCEND_RT_VISIBLE_DEVICES entry {text!r} is not a decimal NPU id"
            )
        device_id = int(text)
        if device_id in seen:
            raise RuntimeError(
                "ASCEND_RT_VISIBLE_DEVICES has duplicate NPU id "
                f"{device_id}, raw={raw!r}"
            )
        seen.add(device_id)
        ids.append(device_id)
    if len(ids) < 2:
        raise RuntimeError(
            "A5 ub_ctp smoke needs at least 2 entries in "
            f"ASCEND_RT_VISIBLE_DEVICES, got {raw!r}"
        )
    return ids


def _dcmi_lib():
    """Load libdcmi.so once in this process."""
    global _DCMI_LIB
    if _DCMI_LIB is not None:
        return _DCMI_LIB
    try:
        lib = ctypes.CDLL("libdcmi.so")
    except OSError as exc:
        raise RuntimeError(f"Load api:libdcmi.so failed, ret:{exc}") from exc
    try:
        init = lib.dcmiv2_init
        query = lib.dcmiv2_get_chip_phy_id_by_dev_id
    except AttributeError as exc:
        raise RuntimeError(f"libdcmi.so missing DCMI symbol, ret:{exc}") from exc
    init.restype = ctypes.c_int
    query.argtypes = [ctypes.c_int, ctypes.POINTER(ctypes.c_uint)]
    query.restype = ctypes.c_int
    ret = init()
    if ret != 0:
        raise RuntimeError(f"Call api:dcmiv2_init failed, ret:{ret}")
    _DCMI_LIB = lib
    return lib


def physical_npu_id(user_id):
    """Map a DCMI user id to the chip physical id."""
    phy_id = ctypes.c_uint(0)
    query = _dcmi_lib().dcmiv2_get_chip_phy_id_by_dev_id
    ret = query(int(user_id), ctypes.byref(phy_id))
    if ret != 0:
        raise RuntimeError(
            "Call api:dcmiv2_get_chip_phy_id_by_dev_id failed, "
            f"user_id={user_id}, ret={ret}"
        )
    return int(phy_id.value)


def local_comm_res_for(logical_id):
    """Return the embedded fullmesh for this logical device."""
    user_id = visible_device_ids()[logical_id]
    phy_id = physical_npu_id(user_id)
    slot = phy_id % 4
    logger.info(
        "localcommres: logical=%s user=%s physical=%s slot=%s",
        logical_id,
        user_id,
        phy_id,
        slot,
    )
    return json.dumps(_LOCAL_COMM_RES_BY_SLOT[slot])


def engine_options(logical_id):
    """Build initialize options for one card. AutoConnect stays at its default."""
    return {
        hixl.OPTION_GLOBAL_RESOURCE_CONFIG: PROTOCOL_CONFIG,
        hixl.OPTION_LOCAL_COMM_RES: local_comm_res_for(logical_id),
    }


def sync_device():
    """Wait until the torch NPU stream can observe HIXL writes."""
    import torch

    torch.npu.synchronize()


def fill_and_sync(buf, value):
    buf.fill_(value)
    sync_device()


class EngineSession:
    """Owns one engine and its registered buffer."""

    def __init__(self):
        self.engine = None
        self.mem = None
        self.remote_ep = None
        self.connected = False

    def close(self):
        error = _disconnect(self)
        _release_memory(self)
        if error is not None:
            raise error


def _disconnect(session):
    if not session.connected or session.engine is None or not session.remote_ep:
        session.connected = False
        return None
    try:
        ret = session.engine.disconnect(
            session.remote_ep, timeout_in_millis=CONNECT_TIMEOUT_MS
        )
    except Exception as exc:
        session.connected = False
        return exc
    session.connected = False
    if ret != hixl.SUCCESS:
        return RuntimeError(
            "Call api:Hixl.disconnect failed, "
            f"ret:{ret}, endpoint:{session.remote_ep}, timeout:{CONNECT_TIMEOUT_MS}ms"
        )
    return None


def _release_memory(session):
    if session.mem is not None:
        try:
            session.mem.deregister()
        except Exception as exc:
            logger.warning("deregister_mem failed: %s", exc)
        session.mem = None
    if session.engine is not None:
        try:
            session.engine.finalize()
        except Exception as exc:
            logger.warning("Call api:Hixl.finalize failed, error:%s", exc)
        session.engine = None


def _publish_startup_failure(addr_q, ready):
    try:
        addr_q.put(None)
    except Exception as exc:
        logger.warning("failed to publish server startup failure: %s", exc)
    ready.set()


def _open_registered_buffer(session, logical_id, endpoint, pattern):
    session.engine = create_engine(logical_id, endpoint, engine_options(logical_id))
    addr, _size, buf = alloc_device_mem(TRANSFER_SIZE)
    fill_and_sync(buf, pattern)
    session.mem = RegisteredMem(session.engine, addr, TRANSFER_SIZE, hixl.MEM_DEVICE)
    return addr, buf


def run_server(op_name, server_port, ready, done, client_ok, addr_q):
    """Target process. WRITE is checked after the initiator has disconnected."""
    endpoint = f"127.0.0.1:{server_port}"
    session = EngineSession()
    published = False
    try:
        addr, buf = _open_registered_buffer(
            session, TARGET_LOGICAL_ID, endpoint, SERVER_BYTE
        )
        addr_q.put(addr)
        published = True
        ready.set()
        if not done.wait(timeout=CLIENT_TIMEOUT_S):
            raise TimeoutError(
                f"server wait for client timed out after {CLIENT_TIMEOUT_S}s, "
                f"endpoint={endpoint}"
            )
        if op_name == "write" and not client_ok.is_set():
            logger.error(
                "skip D2rD verify because client failed, endpoint=%s",
                endpoint,
            )
            return False
        if op_name == "write":
            _expect_pattern(buf, CLIENT_BYTE, "D2rD", endpoint)
        logger.info(
            "server passed, op=%s, logical=%s, endpoint=%s, bytes=%s",
            op_name,
            TARGET_LOGICAL_ID,
            endpoint,
            TRANSFER_SIZE,
        )
        return True
    finally:
        if not published:
            _publish_startup_failure(addr_q, ready)
        session.close()


def _expect_pattern(buf, expected, direction, endpoint):
    sync_device()
    if verify_data(buf, expected):
        return
    raise RuntimeError(
        f"{direction} verify failed, endpoint={endpoint}, expected=0x{expected:02X}, "
        f"bytes={TRANSFER_SIZE}"
    )


def run_client(op_name, server_port, remote_addr, client_ok):
    """Initiator process. Disconnect before the parent releases the target."""
    local_ep = f"127.0.0.1:{server_port + 1}"
    remote_ep = f"127.0.0.1:{server_port}"
    session = EngineSession()
    session.remote_ep = remote_ep
    passed = False
    try:
        addr, buf = _open_registered_buffer(
            session, INITIATOR_LOGICAL_ID, local_ep, CLIENT_BYTE
        )
        _connect(session, remote_ep)
        _transfer(session, op_name, addr, remote_addr, remote_ep)
        if op_name == "read":
            _expect_pattern(buf, SERVER_BYTE, "rD2D", remote_ep)
        logger.info(
            "client passed, op=%s, logical=%s, local=%s, remote=%s, bytes=%s, block=%s bytes",
            op_name,
            INITIATOR_LOGICAL_ID,
            local_ep,
            remote_ep,
            TRANSFER_SIZE,
            BLOCK_SIZE,
        )
        passed = True
    finally:
        session.close()
    if passed:
        client_ok.set()
    return passed


def _connect(session, remote_ep):
    ret = session.engine.connect(remote_ep, timeout_in_millis=CONNECT_TIMEOUT_MS)
    if ret != hixl.SUCCESS:
        raise RuntimeError(
            "Call api:Hixl.connect failed, "
            f"ret:{ret}, endpoint:{remote_ep}, timeout:{CONNECT_TIMEOUT_MS}ms"
        )
    session.connected = True


def _transfer(session, op_name, local_addr, remote_addr, remote_ep):
    op = hixl.TransferOp.READ if op_name == "read" else hixl.TransferOp.WRITE
    descs = build_op_descs(local_addr, remote_addr, TRANSFER_SIZE, BLOCK_SIZE)
    ret = session.engine.transfer_sync(
        remote_ep, op, descs, timeout_in_millis=TRANSFER_TIMEOUT_MS
    )
    if ret != hixl.SUCCESS:
        raise RuntimeError(
            "Call api:Hixl.transfer_sync failed, "
            f"ret:{ret}, op:{op_name}, endpoint:{remote_ep}, "
            f"bytes:{TRANSFER_SIZE}, block:{BLOCK_SIZE} bytes, timeout:{TRANSFER_TIMEOUT_MS}ms"
        )


def _worker_main(role, func):
    logging.basicConfig(
        format=f"%(asctime)s [%(levelname)s] {role}: %(message)s",
        level=logging.INFO,
    )
    suppress_noisy_loggers()
    ok = False
    try:
        ok = func()
    except Exception:
        logger.exception("%s failed", role)
    return ok


def server_main(op_name, server_port, ready, done, client_ok, addr_q, result_q):
    ok = _worker_main(
        "server",
        lambda: run_server(op_name, server_port, ready, done, client_ok, addr_q),
    )
    result_q.put(("server", ok))
    if not ok:
        raise SystemExit(1)


def client_main(op_name, server_port, remote_addr, client_ok, result_q):
    ok = _worker_main(
        "client",
        lambda: run_client(op_name, server_port, remote_addr, client_ok),
    )
    result_q.put(("client", ok))
    if not ok:
        raise SystemExit(1)


def _stop_process(proc, done):
    done.set()
    proc.join(timeout=SERVER_JOIN_TIMEOUT_S)
    if not proc.is_alive():
        return
    proc.terminate()
    proc.join(timeout=10)
    if proc.is_alive():
        proc.kill()
        proc.join(timeout=10)


def _require_worker_results(result_q, direction):
    found = {}
    for _ in range(2):
        try:
            role, ok = result_q.get(timeout=10)
        except queue.Empty as exc:
            raise RuntimeError(f"{direction} missing worker result") from exc
        found[role] = ok is True
    if found.get("server") is not True or found.get("client") is not True:
        raise RuntimeError(f"{direction} verify failed, results={found}")


def _join_workers(direction, client, server, done):
    client.join(timeout=CLIENT_TIMEOUT_S)
    if client.is_alive():
        raise RuntimeError(f"{direction} client timed out after {CLIENT_TIMEOUT_S}s")
    done.set()
    server.join(timeout=SERVER_JOIN_TIMEOUT_S)
    if server.is_alive():
        server.terminate()
        server.join(timeout=10)
        if server.is_alive():
            server.kill()
            server.join(timeout=10)
        raise RuntimeError(f"{direction} server did not exit")
    if client.exitcode != 0 or server.exitcode != 0:
        raise RuntimeError(
            f"{direction} worker exit, client={client.exitcode}, server={server.exitcode}"
        )


def run_one_direction(direction, op_name, server_port):
    """Run one direction to completion before the caller starts the next."""
    ctx = multiprocessing.get_context("spawn")
    ready = ctx.Event()
    done = ctx.Event()
    client_ok = ctx.Event()
    addr_q = ctx.Queue()
    result_q = ctx.Queue()
    server = ctx.Process(
        target=server_main,
        args=(op_name, server_port, ready, done, client_ok, addr_q, result_q),
    )
    with ExitStack() as workers:
        server.start()
        workers.callback(_stop_process, server, done)
        if not ready.wait(timeout=READY_TIMEOUT_S):
            raise RuntimeError(
                f"{direction} server startup timed out after {READY_TIMEOUT_S}s"
            )
        remote_addr = addr_q.get(timeout=10)
        if remote_addr is None:
            raise RuntimeError(f"{direction} server failed during startup")
        client = ctx.Process(
            target=client_main,
            args=(op_name, server_port, remote_addr, client_ok, result_q),
        )
        client.start()
        workers.callback(_stop_process, client, done)
        _join_workers(direction, client, server, done)
        workers.pop_all()  # Both workers have already been joined.
    _require_worker_results(result_q, direction)
    logger.info("%s passed", direction)


def main():
    logging.basicConfig(
        format="%(asctime)s [%(levelname)s] %(message)s",
        level=logging.INFO,
    )
    try:
        visible_device_ids()
        run_one_direction("D2rD", "write", D2RD_PORT)
        run_one_direction("rD2D", "read", RD2D_PORT)
    except Exception:
        logger.exception("A5 ub_ctp smoke failed")
        return 1
    print(SUCCESS_MARKER, flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
