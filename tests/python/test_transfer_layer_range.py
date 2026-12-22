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

import threading
import unittest
from types import SimpleNamespace

from llm_datadist.status import LLMException, LLMStatusCode
from llm_datadist.v2.cache_manager import CacheManager
from llm_datadist.v2.llm_types import (
    BlocksCacheKey,
    Cache,
    CacheDesc,
    CacheKeyByIdAndIndex,
    CacheTask,
    DataType,
    LayerSynchronizer,
    Placement,
    TransferConfig,
    TransferWithCacheKeyConfig,
)
from llm_datadist.v2.llm_utils import (
    TransferAsyncThread,
    TransferCacheJob,
    TransferCacheParameters,
)


class RecordingLayerSynchronizer(LayerSynchronizer):
    def __init__(self):
        self.calls = []

    def synchronize_layer(self, layer_index: int, timeout_in_millis):
        self.calls.append(layer_index)
        return True


class TransferLayerRangeUt(unittest.TestCase):
    @staticmethod
    def _create_job(src_layer_range, dst_layer_range, transfer_cache_func):
        transfer_config = TransferWithCacheKeyConfig(
            CacheKeyByIdAndIndex(cluster_id=1, cache_id=1),
            src_layer_range,
            dst_layer_range,
        )
        src_cache = SimpleNamespace(
            cache_id=1,
            cache_desc=CacheDesc(4, [1, 2], DataType.DT_INT8, Placement.DEVICE),
        )
        synchronizer = RecordingLayerSynchronizer()
        params = TransferCacheParameters(src_cache, [transfer_config])
        job = TransferCacheJob(params, synchronizer, transfer_cache_func)
        job.init()
        return job, synchronizer

    @staticmethod
    def _run_transfer(src_layer_range, dst_layer_range):
        transfer_calls = []

        def transfer_cache_func(_, transfer_config, __):
            transfer_calls.append((transfer_config[2], transfer_config[8]))
            return int(LLMStatusCode.LLM_SUCCESS)

        job, synchronizer = TransferLayerRangeUt._create_job(
            src_layer_range, dst_layer_range, transfer_cache_func
        )
        thread = TransferAsyncThread(job, LLMStatusCode.LLM_FAILED)
        thread.start()
        task = CacheTask(thread)
        return (
            synchronizer.calls,
            transfer_calls,
            task.synchronize(),
            task.get_results(),
        )

    def test_nonzero_source_range_uses_relative_destination_index(self):
        sync_calls, transfer_calls, status, results = self._run_transfer(
            range(1, 2), range(0, 1)
        )

        self.assertEqual(sync_calls, [1])
        self.assertEqual(transfer_calls, [(1, 0)])
        self.assertEqual(status, LLMStatusCode.LLM_SUCCESS)
        self.assertEqual(results, [LLMStatusCode.LLM_SUCCESS])

    def test_zero_based_range_remains_successful(self):
        sync_calls, transfer_calls, status, results = self._run_transfer(
            range(0, 1), range(0, 1)
        )

        self.assertEqual(sync_calls, [0])
        self.assertEqual(transfer_calls, [(0, 0)])
        self.assertEqual(status, LLMStatusCode.LLM_SUCCESS)
        self.assertEqual(results, [LLMStatusCode.LLM_SUCCESS])

    def test_transfer_thread_exception_is_reported(self):
        def transfer_cache_func(*_):
            raise RuntimeError("transfer failed")

        job, _ = self._create_job(range(0, 1), range(0, 1), transfer_cache_func)
        thread = TransferAsyncThread(job, LLMStatusCode.LLM_FAILED)
        thread.start()
        task = CacheTask(thread)

        self.assertEqual(task.synchronize(), LLMStatusCode.LLM_FAILED)
        self.assertEqual(task.get_results(), [LLMStatusCode.LLM_FAILED])

    def test_transfer_config_rejects_unequal_dst_layer_range(self):
        config = TransferConfig(1, [1, 2, 3, 4], range(0, 2))

        with self.assertRaises(LLMException) as ctx:
            config.dst_layer_range = range(0, 1)

        self.assertIn("range(0, 2)", str(ctx.exception))
        self.assertIn("range(0, 1)", str(ctx.exception))

    def test_transfer_config_address_lists_cannot_bypass_validation(self):
        initial_addrs = [10, 11]
        config = TransferConfig(1, initial_addrs, range(0, 1))
        initial_addrs[0] = -1
        returned_addrs = config.dst_addrs
        returned_addrs[1] = -2
        self.assertEqual(config.dst_addrs, [10, 11])

        replacement_addrs = [20, 21]
        config.dst_addrs = replacement_addrs
        replacement_addrs[0] = -3
        self.assertEqual(config.dst_addrs, [20, 21])
        with self.assertRaises((TypeError, ValueError)):
            config.dst_addrs = [30, -4]
        self.assertEqual(config.dst_addrs, [20, 21])

        src_cache = SimpleNamespace(
            cache_id=1,
            cache_desc=CacheDesc(2, [1, 2], DataType.DT_INT8, Placement.DEVICE),
        )
        recorded = []
        job = TransferCacheJob(
            TransferCacheParameters(src_cache, [config]),
            RecordingLayerSynchronizer(),
            lambda _task_id, transfer, _block_config: (
                recorded.append(transfer[3]) or int(LLMStatusCode.LLM_SUCCESS)
            ),
        )
        job.init()
        self.assertEqual(job.transfer_layer(0, 0, config), LLMStatusCode.LLM_SUCCESS)
        self.assertEqual(recorded, [[20, 21]])

    def test_transfer_config_src_setter_rejects_unequal_dst_layer_range(self):
        config = TransferConfig(1, [1, 2, 3, 4])
        config.dst_layer_range = range(0, 1)

        with self.assertRaises(LLMException) as ctx:
            config.src_layer_range = range(0, 2)

        self.assertIn("range(0, 2)", str(ctx.exception))
        self.assertIn("range(0, 1)", str(ctx.exception))

    def test_transfer_config_accepts_equal_ranges_in_either_order(self):
        dst_first = TransferConfig(1, [1, 2])
        dst_first.dst_layer_range = range(5, 6)
        dst_first.src_layer_range = range(1, 2)

        self.assertEqual(dst_first.src_layer_range, range(1, 2))
        self.assertEqual(dst_first.dst_layer_range, range(5, 6))

    def test_transfer_config_defers_length_check_until_src_range_is_known(self):
        config = TransferConfig(1, [1, 2, 3, 4])
        config.dst_layer_range = range(0, 1)
        src_cache = SimpleNamespace(
            cache_id=1,
            cache_desc=CacheDesc(4, [1, 2], DataType.DT_INT8, Placement.DEVICE),
        )
        job = TransferCacheJob(
            TransferCacheParameters(src_cache, [config]),
            RecordingLayerSynchronizer(),
            lambda *_: int(LLMStatusCode.LLM_SUCCESS),
        )

        with self.assertRaises(LLMException) as ctx:
            job.init()

        self.assertIn("range(0, 2)", str(ctx.exception))
        self.assertIn("range(0, 1)", str(ctx.exception))

    def test_default_source_range_does_not_leak_between_jobs(self):
        config = TransferConfig(1, [10, 11, 12, 13])
        synchronizer = RecordingLayerSynchronizer()
        first_cache = SimpleNamespace(
            cache_id=1,
            cache_desc=CacheDesc(4, [1, 2], DataType.DT_INT8, Placement.DEVICE),
        )
        first_job = TransferCacheJob(
            TransferCacheParameters(first_cache, [config]),
            synchronizer,
            lambda *_: int(LLMStatusCode.LLM_SUCCESS),
        )
        first_job.init()
        first_job.transfer_layers()

        self.assertIsNone(config.src_layer_range)

        second_cache = SimpleNamespace(
            cache_id=2,
            cache_desc=CacheDesc(6, [1, 2], DataType.DT_INT8, Placement.DEVICE),
        )
        second_job = TransferCacheJob(
            TransferCacheParameters(second_cache, [config]),
            synchronizer,
            lambda *_: int(LLMStatusCode.LLM_SUCCESS),
        )
        with self.assertRaises(LLMException):
            second_job.init()

        self.assertIsNone(config.src_layer_range)

    def test_transfer_config_equal_dst_range_keeps_src_offset_addressing(self):
        recorded = []

        def transfer_cache_func(_task_id, transfer_config, _block_config):
            recorded.append(transfer_config)
            return int(LLMStatusCode.LLM_SUCCESS)

        config = TransferConfig(7, [10, 11], range(1, 2))
        config.dst_layer_range = range(5, 6)
        src_cache = SimpleNamespace(
            cache_id=3,
            cache_desc=CacheDesc(4, [1, 2], DataType.DT_INT8, Placement.DEVICE),
        )
        job = TransferCacheJob(
            TransferCacheParameters(src_cache, [config]),
            RecordingLayerSynchronizer(),
            transfer_cache_func,
        )
        job.init()

        self.assertEqual(job.transfer_layer(1, 5, config), LLMStatusCode.LLM_SUCCESS)
        self.assertIn("dst_layer_range=range(5, 6)", repr(config))
        self.assertEqual(recorded[0][2], 1)
        self.assertEqual(recorded[0][3], [10, 11])
        self.assertEqual(recorded[0][8], 1)

    def test_cache_key_config_rejects_dst_range_resized_after_init(self):
        config = TransferWithCacheKeyConfig(
            CacheKeyByIdAndIndex(cluster_id=1, cache_id=1),
            range(0, 1),
            range(0, 1),
        )
        config.dst_layer_range = range(0, 2)
        src_cache = SimpleNamespace(
            cache_id=1,
            cache_desc=CacheDesc(4, [1, 2], DataType.DT_INT8, Placement.DEVICE),
        )
        job = TransferCacheJob(
            TransferCacheParameters(src_cache, [config]),
            RecordingLayerSynchronizer(),
            lambda *_: int(LLMStatusCode.LLM_SUCCESS),
        )

        with self.assertRaises(LLMException) as ctx:
            job.init()

        self.assertIn("range(0, 1)", str(ctx.exception))
        self.assertIn("range(0, 2)", str(ctx.exception))

    def test_cache_key_config_rejects_unequal_layer_span(self):
        with self.assertRaises(LLMException) as ctx:
            TransferWithCacheKeyConfig(
                CacheKeyByIdAndIndex(cluster_id=1, cache_id=1),
                range(0, 2),
                range(0, 1),
            )

        self.assertIn("range(0, 2)", str(ctx.exception))
        self.assertIn("range(0, 1)", str(ctx.exception))

    def test_concurrent_transfer_task_ids_are_unique(self):
        barrier = threading.Barrier(2)
        task_ids = []

        def transfer_cache_func(task_id, _transfer_config, _block_config):
            task_ids.append(task_id)
            barrier.wait(timeout=2)
            return int(LLMStatusCode.LLM_SUCCESS)

        def make_job():
            config = TransferConfig(1, [1, 2], range(0, 1))
            src_cache = SimpleNamespace(
                cache_id=1,
                cache_desc=CacheDesc(2, [1, 2], DataType.DT_INT8, Placement.DEVICE),
            )
            job = TransferCacheJob(
                TransferCacheParameters(src_cache, [config]),
                RecordingLayerSynchronizer(),
                transfer_cache_func,
            )
            job.init()
            return job, config

        job_a, config_a = make_job()
        job_b, config_b = make_job()
        thread_a = threading.Thread(target=job_a.transfer_layer, args=(0, 0, config_a))
        thread_b = threading.Thread(target=job_b.transfer_layer, args=(0, 0, config_b))
        thread_a.start()
        thread_b.start()
        thread_a.join(timeout=2)
        thread_b.join(timeout=2)

        self.assertFalse(thread_a.is_alive())
        self.assertFalse(thread_b.is_alive())
        self.assertEqual(len(task_ids), 2)
        self.assertEqual(len(set(task_ids)), 2)

    def test_push_and_transfer_task_ids_are_unique(self):
        task_ids = []

        class _Backend:
            def transfer_cache_v2(self, task_id, _transfer_config, _block_config):
                task_ids.append(task_id)
                return int(LLMStatusCode.LLM_SUCCESS)

        manager = CacheManager(_Backend(), {"llm.EnableRemoteCacheAccessible": "1"})
        blocks = Cache(
            1,
            CacheDesc(2, [1, 2], DataType.DT_INT8, Placement.DEVICE),
            [1, 2],
            None,
            False,
            True,
        )
        for _ in range(2):
            manager.push_blocks(
                BlocksCacheKey(1),
                blocks,
                src_blocks=[0],
                dst_blocks=[1],
                src_layer_range=range(0, 1),
                dst_layer_range=range(0, 1),
            )
        contiguous = Cache(
            2,
            CacheDesc(2, [1], DataType.DT_INT8, Placement.DEVICE),
            [1, 2],
            None,
            False,
            False,
        )
        manager.push_cache(
            CacheKeyByIdAndIndex(1, 2),
            contiguous,
            src_layer_range=range(0, 1),
            dst_layer_range=range(0, 1),
        )

        def transfer_cache_func(task_id, _transfer_config, _block_config):
            task_ids.append(task_id)
            return int(LLMStatusCode.LLM_SUCCESS)

        config = TransferConfig(1, [1, 2], range(0, 1))
        src_cache = SimpleNamespace(
            cache_id=3,
            cache_desc=CacheDesc(2, [1, 2], DataType.DT_INT8, Placement.DEVICE),
        )
        job = TransferCacheJob(
            TransferCacheParameters(src_cache, [config]),
            RecordingLayerSynchronizer(),
            transfer_cache_func,
        )
        job.init()

        self.assertEqual(job.transfer_layer(0, 0, config), LLMStatusCode.LLM_SUCCESS)
        self.assertEqual(len(task_ids), 4)
        self.assertEqual(len(set(task_ids)), 4)


if __name__ == "__main__":
    unittest.main()
