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

import ctypes
import logging
import os
from contextlib import contextmanager

import hixl

logger = logging.getLogger(__name__)


def get_device_lists():
    """把 ASCEND_RT_VISIBLE_DEVICES 对半拆成两组互不相交的逻辑卡。

    两个进程继承同一份可见列表，set_device 使用从 0 开始的逻辑 ID。
    只在同一份列表里轮转时，两边仍会占用同一批物理卡，HCCL 会在同一张卡的
    16666 端口上重复监听。因此 Client 只用前半，Server 只用后半。

    例如：环境变量 "0,1,2,3" -> client=[0,1], server=[2,3]
    """
    visible = os.environ.get("ASCEND_RT_VISIBLE_DEVICES", "0,1,2,3")
    devs = [int(x.strip()) for x in visible.split(",") if x.strip()]
    half = len(devs) // 2
    client_devs = list(range(half))
    server_devs = list(range(half, half * 2))
    return client_devs, server_devs


def suppress_noisy_loggers():
    """抑制 torch._inductor 等 noisy logger，在子进程 worker 中调用"""
    logging.getLogger("torch._inductor").setLevel(logging.WARNING)
    logging.getLogger("torch").setLevel(logging.WARNING)


@contextmanager
def enable_intra_roce():
    """同机 910B 单边默认走 IPC，IPC 不交换 MEM_HOST。

    Host 远端内存在 HCCL_INTRA_ROCE_ENABLE=1 时改为 RDMA，描述符才会带上 Host
    地址。只包住需要 Host 远端内存的用例，避免把 D2D 用例改到另一条链路。
    """
    key = "HCCL_INTRA_ROCE_ENABLE"
    prev = os.environ.get(key)
    os.environ[key] = "1"
    try:
        yield
    finally:
        if prev is None:
            os.environ.pop(key, None)
        else:
            os.environ[key] = prev


def sync_npu(tensor=None):
    """等当前 tensor 所在设备上已排队的 NPU 操作完成。

    HIXL 传输使用自己的 ACL stream，只同步那条流。torch 的 fill_ 排在
    torch 流上。两边没有依赖时，后面的 tensor.cpu() 可能把尚未执行的
    fill_ 补做完，覆盖 HIXL 刚读回来的数据。
    """
    import torch

    device = getattr(tensor, "device", None)
    if device is not None and device.type == "npu":
        torch.npu.set_device(device)
    torch.npu.synchronize()


TRANSFER_SIZE = 64 * 1024
CONNECT_TIMEOUT_MS = 10000
TRANSFER_TIMEOUT_MS = 30000

BASE_PORT = 39000


def get_port(scenario_idx, dev_id, role="server"):
    """生成端口号

    支持复合 role 名称，用于区分不同引擎类型：
    - "server" / "client": 基础端口
    - "server_fabric" / "client_fabric": UbMem 引擎端口 (+200)
    - "server_hccs" / "client_hccs": HCCS 引擎端口 (+200)

    端口分配示例（SCENARIO_IDX=3, dev_id=0）：
    - "server" → 39300
    - "client" → 39400
    - "server_fabric" → 39500
    - "client_fabric" → 39600
    """
    is_server = "server" in role or "remote" in role
    role_offset = 0 if is_server else 100
    engine_offset = 200 if any(x in role for x in ["fabric", "hccs", "alt"]) else 0
    return BASE_PORT + scenario_idx * 100 + role_offset + dev_id + engine_offset


def get_endpoint(scenario_idx, dev_id, role="server"):
    return f"127.0.0.1:{get_port(scenario_idx, dev_id, role)}"


def get_npu_count():
    try:
        import torch

        if hasattr(torch, "npu") and torch.npu.is_available():
            return torch.npu.device_count()
    except ImportError:
        pass
    import subprocess

    try:
        result = subprocess.run(
            ["npu-smi", "info", "-l"], capture_output=True, text=True, timeout=5
        )
        if result.returncode == 0:
            return sum(
                1
                for line in result.stdout.splitlines()
                if "NPU" in line and "Name" in line
            )
    except (FileNotFoundError, subprocess.TimeoutExpired):
        pass
    return 0


def set_device(device_id):
    try:
        import torch

        torch.npu.set_device(device_id)
        return
    except ImportError:
        pass
    for lib_name in ["libascendcl.so", "libascendcl_stub.so"]:
        try:
            lib = ctypes.CDLL(lib_name)
            ret = lib.aclrtSetDevice(ctypes.c_int32(device_id))
            if ret == 0:
                return
        except OSError:
            continue
    raise RuntimeError(
        f"Cannot set device {device_id}: install torch_npu or CANN toolkit"
    )


def alloc_device_mem(size):
    import torch

    tensor = torch.zeros(size, dtype=torch.uint8, device="npu")
    addr = tensor.data_ptr()
    return addr, size, tensor


def verify_data(tensor, expected_byte):
    """验证 tensor 中所有字节是否等于 expected_byte"""
    cpu_tensor = tensor.cpu()
    return (cpu_tensor == expected_byte).all().item()


def create_engine(device_id, endpoint, options=None):
    set_device(device_id)
    engine = hixl.Hixl()
    if options is None:
        options = {hixl.OPTION_AUTO_CONNECT: "1"}
        env_config = os.environ.get("ASCEND_GLOBAL_RESOURCE_CONFIG")
        if env_config:
            options[hixl.OPTION_GLOBAL_RESOURCE_CONFIG] = env_config
    ret = engine.initialize(endpoint, options)
    if ret != hixl.SUCCESS:
        raise RuntimeError(
            f"Initialize failed: device={device_id}, endpoint={endpoint}, ret={ret}"
        )
    return engine


class RegisteredMem:
    def __init__(self, engine, addr, size, mem_type, buf=None):
        self.engine = engine
        self.addr = addr
        self.size = size
        self.mem_type = mem_type
        self.buf = buf  # 保存 buffer 引用，便于后续操作
        self.handle = 0
        ret, handle = engine.register_mem(hixl.MemDesc(addr, size), mem_type)
        if ret != hixl.SUCCESS:
            raise RuntimeError(f"RegisterMem failed: ret={ret}")
        self.handle = handle

    def __del__(self):
        if getattr(self, "handle", 0) != 0:
            try:
                self.deregister()
            except Exception as e:
                logger.warning("Failed to deregister memory in __del__: %s", e)

    def deregister(self):
        if self.handle != 0 and self.engine is not None:
            try:
                self.engine.deregister_mem(self.handle)
            except Exception as e:
                logger.warning("deregister_mem failed in deregister: %s", e)
            finally:
                self.handle = 0


def alloc_host_mem_pinned(size):
    """分配 pinned host memory（页对齐，可被 ACL 注册）

    Args:
        size: 内存大小（字节）

    Returns:
        tuple: (addr, size, tensor) - 内存地址、大小、torch tensor 对象
    """
    import torch

    tensor = torch.empty(size, dtype=torch.uint8).pin_memory()
    return tensor.data_ptr(), size, tensor


def build_op_descs(local_addr, remote_addr, size, block_size=16 * 1024):
    descs = []
    offset = 0
    while offset < size:
        chunk = min(block_size, size - offset)
        descs.append(
            hixl.TransferOpDesc(
                local_addr=local_addr + offset,
                remote_addr=remote_addr + offset,
                len=chunk,
            )
        )
        offset += chunk
    return descs
