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

import os
import unittest
from unittest import mock

from llm_datadist.configs import LLMRole, LlmConfig
from llm_datadist.status import LLMException, LLMStatusCode
from llm_datadist.v2.cache_manager import CacheManager
from llm_datadist.v2.config import EngineConfig
from llm_datadist.v2.llm_datadist import LLMDataDist, _shutdown_handler
from llm_datadist.v2.llm_types import (
    Cache,
    CacheDesc,
    CacheKeyByIdAndIndex,
    DataType,
    Placement,
)

_INVALID_ID = 2**64 - 1


class _PullBackend:
    def __init__(self):
        self.calls = 0

    def pull_cache_v2(self, cache_id, packed_cache_key, param):
        self.calls += 1
        return int(LLMStatusCode.LLM_SUCCESS)


class _CopyBackend:
    def __init__(self):
        self.params = []

    def copy_cache_v2(self, param):
        self.params.append(param)
        return int(LLMStatusCode.LLM_SUCCESS)


class _FinalizeStub:
    def __init__(self, error):
        self._error = error
        self.calls = 0

    def finalize(self):
        self.calls += 1
        raise self._error


def _host_cache(cache_id):
    desc = CacheDesc(1, [1], DataType.DT_INT8, Placement.HOST)
    return Cache(cache_id, desc, [1], None, False, False)


class PythonParamCheckUt(unittest.TestCase):
    def test_missing_device_id_raises_llm_exception(self):
        with self.assertRaises(LLMException) as ctx:
            EngineConfig.gen_cluster_info_if_not_exist(1, LLMRole.DECODER, {})

        self.assertIn("ge.exec.deviceId", str(ctx.exception))

    def test_none_device_id_raises_type_error(self):
        with self.assertRaises(TypeError):
            EngineConfig.gen_cluster_info_if_not_exist(
                1, LLMRole.DECODER, {"ge.exec.deviceId": None}
            )

    def test_missing_device_id_with_resource_path_still_raises(self):
        with mock.patch.dict(os.environ, {"RESOURCE_CONFIG_PATH": "/tmp/numa.json"}):
            with self.assertRaises(LLMException) as ctx:
                EngineConfig.gen_cluster_info_if_not_exist(1, LLMRole.DECODER, {})

        self.assertIn("ge.exec.deviceId", str(ctx.exception))

    def test_invalid_device_id_raises_before_numa_file(self):
        for device_id in ("abc", "²", "０", "١"):
            with self.subTest(device_id=device_id):
                with self.assertRaises(LLMException) as ctx:
                    EngineConfig.gen_cluster_info_if_not_exist(
                        1, LLMRole.DECODER, {"ge.exec.deviceId": device_id}
                    )

                self.assertIn("invalid", str(ctx.exception))

    def test_none_listen_ip_info_raises_type_error(self):
        with self.assertRaises(TypeError) as ctx:
            EngineConfig.gen_cluster_info_if_not_exist(
                1,
                LLMRole.PROMPT,
                {"ge.exec.deviceId": "0", "llm.listenIpInfo": None},
            )

        self.assertIn("llm.listenIpInfo", str(ctx.exception))

    def test_parse_listen_ip_info_rejects_none(self):
        with self.assertRaises(TypeError) as ctx:
            EngineConfig.parse_listen_ip_info(None)

        self.assertIn("llm.listenIpInfo", str(ctx.exception))

    def test_existing_cluster_info_skips_device_id(self):
        options = {"llm.ClusterInfo": "{}"}

        EngineConfig.gen_cluster_info_if_not_exist(1, LLMRole.DECODER, options)

        self.assertEqual(options, {"llm.ClusterInfo": "{}"})

    def test_resource_path_uses_checked_device_id(self):
        options = {"ge.exec.deviceId": "0;1"}
        with mock.patch.dict(os.environ, {"RESOURCE_CONFIG_PATH": "/tmp/numa.json"}):
            EngineConfig.gen_cluster_info_if_not_exist(3, LLMRole.DECODER, options)

        self.assertEqual(options["ge.resourceConfigPath"], "/tmp/numa.json")
        self.assertIn(
            '"logic_device_id": ["0:0:0:0", "0:0:1:0"]', options["llm.ClusterInfo"]
        )

    def test_copy_cache_logs_sent_req_id(self):
        backend = _CopyBackend()
        manager = CacheManager(backend, {})

        with mock.patch("llm_datadist.v2.cache_manager.log.info") as info:
            manager.copy_cache(_host_cache(2), _host_cache(1))
            self.assertEqual(backend.params[0][6], _INVALID_ID)
            self._assert_copy_start_logs_req_id(info, _INVALID_ID)

            info.reset_mock()
            manager.copy_cache(_host_cache(2), _host_cache(1), req_id=7)
            self.assertEqual(backend.params[1][6], 7)
            self._assert_copy_start_logs_req_id(info, 7)

    def test_copy_cache_rejects_req_id_before_copy(self):
        backend = _CopyBackend()
        manager = CacheManager(backend, {})

        with self.assertRaises(ValueError):
            manager.copy_cache(_host_cache(2), _host_cache(1), req_id=-1)

        self.assertEqual(backend.params, [])

    def test_rdma_ranges_and_omitted_defaults(self):
        config = LlmConfig()
        for traffic_class in (0, 132, 252):
            config.rdma_traffic_class = traffic_class
            self.assertEqual(
                config.generate_options()["llm.RdmaTrafficClass"], str(traffic_class)
            )
        for service_level in (0, 4, 7):
            config.rdma_service_level = service_level
            self.assertEqual(
                config.generate_options()["llm.RdmaServiceLevel"], str(service_level)
            )

        unset = LlmConfig().generate_options()
        self.assertNotIn("llm.RdmaTrafficClass", unset)
        self.assertNotIn("llm.RdmaServiceLevel", unset)

        for traffic_class in (133, 256, 300):
            with self.assertRaises(LLMException):
                LlmConfig().rdma_traffic_class = traffic_class
        for service_level in (8, 100):
            with self.assertRaises(LLMException):
                LlmConfig().rdma_service_level = service_level

    def test_pull_rejects_unknown_kwargs(self):
        manager = CacheManager(object(), {})

        with self.assertRaises(LLMException) as cache_error:
            manager.pull_cache(None, None, src_layer_rang=range(0, 1))
        with self.assertRaises(LLMException) as blocks_error:
            manager.pull_blocks(None, None, dst_layer_rang=range(0, 1))

        self.assertIn("src_layer_rang", str(cache_error.exception))
        self.assertIn("dst_layer_rang", str(blocks_error.exception))

    def test_pull_keeps_documented_kwargs(self):
        backend = _PullBackend()
        manager = CacheManager(backend, {})
        cache = Cache(
            1,
            CacheDesc(2, [1], DataType.DT_INT8, Placement.HOST),
            [1, 2],
            None,
            False,
            False,
        )

        manager.pull_cache(
            CacheKeyByIdAndIndex(1, 1),
            cache,
            src_layer_range=range(0, 1),
            dst_layer_range=range(0, 1),
            tensor_num_per_layer=2,
        )

        self.assertEqual(backend.calls, 1)

    def test_shutdown_handler_logs_non_llm_exception(self):
        stub = _FinalizeStub(RuntimeError("finalize failed"))
        previous = LLMDataDist.llm_engine_instance
        LLMDataDist.llm_engine_instance = stub
        try:
            with self.assertLogs("LLM_DATADIST", level="ERROR") as captured:
                _shutdown_handler()
        finally:
            LLMDataDist.llm_engine_instance = previous

        self.assertEqual(stub.calls, 1)
        self.assertTrue(
            any(
                "RuntimeError" in line and "finalize failed" in line
                for line in captured.output
            )
        )

    def test_shutdown_handler_swallows_llm_exception(self):
        stub = _FinalizeStub(LLMException("already finalized"))
        previous = LLMDataDist.llm_engine_instance
        LLMDataDist.llm_engine_instance = stub
        try:
            with mock.patch("llm_datadist.v2.llm_datadist.log.warn") as warn:
                with mock.patch("llm_datadist.v2.llm_datadist.log.error") as error:
                    _shutdown_handler()
        finally:
            LLMDataDist.llm_engine_instance = previous

        self.assertEqual(stub.calls, 1)
        error.assert_not_called()
        rendered = " ".join(str(part) for part in warn.call_args.args)
        self.assertIn("LLMException", rendered)
        self.assertIn("already finalized", rendered)

    def _assert_copy_start_logs_req_id(self, info, req_id):
        start_calls = [
            call
            for call in info.call_args_list
            if call.args and str(call.args[0]).startswith("[copy_cache] start")
        ]
        self.assertEqual(len(start_calls), 1)
        self.assertEqual(start_calls[0].args[1][6], req_id)

    def test_shutdown_handler_propagates_system_exit(self):
        stub = _FinalizeStub(SystemExit(3))
        previous = LLMDataDist.llm_engine_instance
        LLMDataDist.llm_engine_instance = stub
        try:
            with self.assertRaises(SystemExit):
                _shutdown_handler()
        finally:
            LLMDataDist.llm_engine_instance = previous


if __name__ == "__main__":
    unittest.main()
