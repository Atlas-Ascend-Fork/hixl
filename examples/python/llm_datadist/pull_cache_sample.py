#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# ----------------------------------------------------------------------------
# Copyright (c) 2025 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.
# ----------------------------------------------------------------------------

import argparse
import datetime
import logging
import os

import torch
import torch.distributed as dist

from llm_datadist import (
    CacheDesc,
    CacheKey,
    DataType,
    LLMClusterInfo,
    LLMConfig,
    LLMDataDist,
    LLMRole,
    LLMStatusCode,
    Placement,
)

logging.basicConfig(format="%(asctime)s %(message)s", level=logging.INFO)


PROMPT_CLUSTER_ID = 1
DECODER_CLUSTER_ID = 2
PROMPT_LISTEN_PORT = 26000
DECODER_LISTEN_PORT = 26001
LINK_TIMEOUT_MS = 5000
CACHE_NUM_TENSORS = 4
CACHE_SHAPE = [2, 16 * 1024]
MEM_POOL_SIZE = 64 * 1024 * 1024


def init_process_group(cluster_id, host_ip: str, remote_host_ip: str, backend="gloo"):
    # 两个进程需要约定同一个 master 地址，取两端 host_ip 中较小的一个，不再依赖固定的 Prompt 主机
    if not host_ip or not remote_host_ip:
        raise RuntimeError("host_ip and remote_host_ip must be set")
    master_ip = min(host_ip, remote_host_ip)
    os.environ["MASTER_ADDR"] = master_ip
    os.environ["MASTER_PORT"] = "29500"
    rank = cluster_id - 1
    logging.info(f"init group begin, rank={rank}, master_ip={master_ip}")
    dist.init_process_group(
        backend=backend,
        rank=rank,
        world_size=2,
        timeout=datetime.timedelta(seconds=30),
    )
    logging.info("init group success")


def _cluster_id(role) -> int:
    return PROMPT_CLUSTER_ID if role == LLMRole.PROMPT else DECODER_CLUSTER_ID


def _listen_port(role) -> int:
    return PROMPT_LISTEN_PORT if role == LLMRole.PROMPT else DECODER_LISTEN_PORT


def _peer_role(role):
    return LLMRole.DECODER if role == LLMRole.PROMPT else LLMRole.PROMPT


def init_llm_datadist(
    role, cluster_id, device_id: int, host_ip: str, enable_mem_pool: bool = True
) -> LLMDataDist:
    datadist = LLMDataDist(role, cluster_id)
    llm_config = LLMConfig()
    llm_config.device_id = device_id
    llm_config.enable_cache_manager = True
    # 单边建链时对端通过 listen_ip_info 访问本端，通信直接落在 --device_id 指定的 Device 上
    llm_config.listen_ip_info = f"{host_ip}:{_listen_port(role)}"
    if enable_mem_pool:
        llm_config.mem_pool_cfg = f'{{"memory_size": {MEM_POOL_SIZE}}}'
    llm_options = llm_config.generate_options()
    datadist.init(llm_options)
    return datadist


def _build_cluster_info(role, host_ip: str, remote_host_ip: str) -> LLMClusterInfo:
    cluster = LLMClusterInfo()
    cluster.remote_cluster_id = _cluster_id(_peer_role(role))
    cluster.append_local_ip_info(host_ip, _listen_port(role))
    cluster.append_remote_ip_info(remote_host_ip, _listen_port(_peer_role(role)))
    return cluster


def link(datadist, role, host_ip: str, remote_host_ip: str):
    # 向对端发起单边建链，需在内存注册完成后调用，否则之后注册的内存不支持远端访问
    cluster = _build_cluster_info(role, host_ip, remote_host_ip)
    ret, _ = datadist.link_clusters([cluster], LINK_TIMEOUT_MS)
    if ret != LLMStatusCode.LLM_SUCCESS:
        raise RuntimeError(f"link failed, error code is {ret}")


def unlink(datadist, role):
    # 与 push 样例一致，两端均强制断链：默认通信域后端下非强制断链要求 ClusterInfo 携带对端 ip:port，
    # 否则返回 LLM_PARAM_INVALID
    cluster = LLMClusterInfo()
    cluster.remote_cluster_id = _cluster_id(_peer_role(role))
    ret, _ = datadist.unlink_clusters([cluster], LINK_TIMEOUT_MS, force=True)
    if ret != LLMStatusCode.LLM_SUCCESS:
        raise RuntimeError(f"unlink failed, error code is {ret}")


def run_decoder_sample(datadist, role, host_ip: str, remote_host_ip: str):
    # 通过cache_manager分配kv cache
    cache_manager = datadist.cache_manager
    # 描述一个cache，管理4个tensor, dtype为FP16
    cache_desc = CacheDesc(
        num_tensors=CACHE_NUM_TENSORS,
        shape=CACHE_SHAPE,
        data_type=DataType.DT_FLOAT16,
        placement=Placement.DEVICE,
    )
    cache = cache_manager.allocate_cache(cache_desc)
    logging.info("[allocate_cache] success")

    dist.barrier()  # cache ready
    link(datadist, role, host_ip, remote_host_ip)
    cache_key_0 = CacheKey(prompt_cluster_id=PROMPT_CLUSTER_ID, req_id=0, model_id=0)
    cache_key_1 = CacheKey(prompt_cluster_id=PROMPT_CLUSTER_ID, req_id=1, model_id=0)
    cache_manager.pull_cache(cache_key_0, cache, batch_index=0)
    cache_manager.pull_cache(cache_key_1, cache, batch_index=1)
    logging.info("[pull_cache] success")

    dist.barrier()  # pull_cache end
    unlink(datadist, role)
    dist.barrier()  # wait peer unlink end

    cache_manager.deallocate_cache(cache)
    datadist.finalize()


def run_prompt_sample(datadist, role, host_ip: str, remote_host_ip: str):
    # 通过cache_manager分配kv cache
    cache_manager = datadist.cache_manager
    cache_desc = CacheDesc(
        num_tensors=CACHE_NUM_TENSORS,
        shape=CACHE_SHAPE,
        data_type=DataType.DT_FLOAT16,
        placement=Placement.DEVICE,
    )
    cache_key_0 = CacheKey(prompt_cluster_id=PROMPT_CLUSTER_ID, req_id=0, model_id=0)
    cache_key_1 = CacheKey(prompt_cluster_id=PROMPT_CLUSTER_ID, req_id=1, model_id=0)
    cache = cache_manager.allocate_cache(cache_desc, [cache_key_0, cache_key_1])
    logging.info("[allocate_cache] success")

    dist.barrier()  # cache ready
    link(datadist, role, host_ip, remote_host_ip)
    dist.barrier()  # decoder pull_cache end
    unlink(datadist, role)
    dist.barrier()  # wait peer unlink end

    # 如果pull_cache失败，或者decoder没有调用pull_cache，此处需要调用remove_cache_key，确保cache能够得到释放
    # 如果pull_cache成功，这里只是个空操作
    cache_manager.remove_cache_key(cache_key_0)
    cache_manager.remove_cache_key(cache_key_1)
    logging.info("[remove_cache_key] success")
    cache_manager.deallocate_cache(cache)
    logging.info("[deallocate_cache] success")
    datadist.finalize()
    logging.info("[finalize] success")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--device_id", type=int, default=0, help="device id")
    parser.add_argument("--cluster_id", type=int, default=1, help="cluster id")
    parser.add_argument("--is_single", type=str, help="whether run on a single machine")
    parser.add_argument("--host_ip", type=str, help="host ip of the local machine")
    parser.add_argument(
        "--remote_host_ip",
        type=str,
        help="host ip of the peer machine, defaults to host_ip when --is_single is true",
    )
    args = parser.parse_args()
    if args.cluster_id not in [1, 2]:
        raise RuntimeError("Not supported cluster id")
    if args.device_id not in [0, 1, 2, 3, 4, 5, 6, 7]:
        raise RuntimeError("Not supported device id")
    if args.host_ip is None:
        raise RuntimeError("host_ip is not set")
    is_single = str(args.is_single).lower() == "true"
    remote_host_ip = args.remote_host_ip
    if remote_host_ip is None:
        if not is_single:
            raise RuntimeError("remote_host_ip is not set")
        remote_host_ip = args.host_ip
    logging.info(
        f"Sample start, device_id = {args.device_id}, cluster_id = {args.cluster_id}"
    )
    torch.npu.set_device(args.device_id)
    role = LLMRole.PROMPT if args.cluster_id == 1 else LLMRole.DECODER
    init_process_group(args.cluster_id, args.host_ip, remote_host_ip)
    datadist = init_llm_datadist(role, args.cluster_id, args.device_id, args.host_ip)
    if role == LLMRole.PROMPT:
        run_prompt_sample(datadist, role, args.host_ip, remote_host_ip)
    else:
        run_decoder_sample(datadist, role, args.host_ip, remote_host_ip)
    logging.info("Sample end")
