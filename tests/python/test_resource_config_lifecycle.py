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

import json
import multiprocessing
import os
from pathlib import Path
import stat
import sys
import tempfile
import types
import unittest
from unittest import mock

from llm_datadist import LLMDataDist, LLMRole
from llm_datadist.v2.config import EngineConfig


def _generate_resource_config(index):
    os.environ.pop("RESOURCE_CONFIG_PATH", None)
    options = {"ge.exec.deviceId": "0", "llm.deployResPath": f"/deployment/{index}"}
    path = EngineConfig.gen_cluster_info_if_not_exist(index, LLMRole.DECODER, options)
    return path, json.loads(Path(path).read_text()), stat.S_IMODE(os.stat(path).st_mode)


class ResourceConfigLifecycleTest(unittest.TestCase):
    def setUp(self):
        self.env = mock.patch.dict(os.environ)
        self.env.start()
        os.environ.pop("RESOURCE_CONFIG_PATH", None)
        LLMDataDist.llm_engine_instance = None
        self.backend = mock.Mock()
        self.backend.initialize.return_value = 0
        legacy = types.ModuleType("llm_datadist_v1")
        legacy.llm_wrapper = self.backend
        manager = types.ModuleType("llm_datadist_v1.kv_cache_manager")
        manager.KvCacheManager = mock.Mock()
        self.manager = manager.KvCacheManager
        self.modules = mock.patch.dict(
            sys.modules,
            {
                "llm_datadist_v1": legacy,
                "llm_datadist_v1.kv_cache_manager": manager,
            },
        )
        self.modules.start()
        self.options = {"ge.exec.deviceId": "0"}
        self.engine = LLMDataDist(LLMRole.DECODER, 42)
        self.addCleanup(self.env.stop)
        self.addCleanup(self.modules.stop)
        self.addCleanup(self.engine.finalize)

    def test_processes_generate_independent_complete_files(self):
        with multiprocessing.get_context("spawn").Pool(4) as pool:
            results = pool.map(_generate_resource_config, range(8))
        try:
            self.assertEqual(len({path for path, _, _ in results}), 8)
            for index, (path, content, mode) in enumerate(results):
                self.assertTrue(Path(path).is_file())
                self.assertEqual(
                    content["cluster"][0]["cluster_nodes"][0]["deploy_res_path"],
                    f"/deployment/{index}",
                )
                self.assertEqual(mode, 0o600)
        finally:
            for path, _, _ in results:
                Path(path).unlink(missing_ok=True)

    def test_generated_file_survives_init_and_is_removed_after_backend_finalize(self):
        self.engine.init(self.options)
        path = Path(self.engine._engine_options["ge.resourceConfigPath"])
        self.assertTrue(path.is_file())
        self.backend.finalize.side_effect = lambda: self.assertTrue(path.is_file())
        self.engine.finalize()
        self.assertFalse(path.exists())
        self.engine.finalize()
        self.backend.finalize.assert_called_once()

    def test_initialization_failure_cleans_file_and_allows_retry(self):
        seen = []

        def initialize(_, options):
            seen.append(Path(options["ge.resourceConfigPath"]))
            self.assertTrue(seen[-1].is_file())
            return 1 if len(seen) == 1 else 0

        self.backend.initialize.side_effect = initialize
        with self.assertRaises(Exception):
            self.engine.init(self.options)
        self.assertFalse(seen[0].exists())
        self.assertNotIn("ge.resourceConfigPath", self.engine._engine_options)
        self.assertNotIn("llm.ClusterInfo", self.engine._engine_options)
        self.engine.init(self.options)
        self.assertNotEqual(seen[0], seen[1])
        self.assertTrue(seen[1].is_file())
        self.engine.finalize()
        self.assertFalse(seen[1].exists())

    def test_cache_manager_construction_failure_finalizes_backend_before_unlink(self):
        paths = []

        def initialize(_, options):
            paths.append(Path(options["ge.resourceConfigPath"]))
            return 0

        self.backend.initialize.side_effect = initialize
        self.backend.finalize.side_effect = lambda: self.assertTrue(paths[0].is_file())
        self.manager.side_effect = RuntimeError("manager failure")
        with self.assertRaisesRegex(RuntimeError, "manager failure"):
            self.engine.init(self.options)
        self.backend.finalize.assert_called_once()
        self.assertFalse(paths[0].exists())

    def test_external_file_is_preserved_on_success_and_failure(self):
        with tempfile.TemporaryDirectory() as directory:
            external = Path(directory) / "external.json"
            external.write_text("external configuration")
            os.environ["RESOURCE_CONFIG_PATH"] = str(external)
            self.engine.init(self.options)
            self.engine.finalize()
            self.backend.initialize.return_value = 1
            with self.assertRaises(Exception):
                self.engine.init(self.options)
            self.assertEqual(external.read_text(), "external configuration")

    def test_existing_cluster_info_preserves_external_options(self):
        options = {"llm.ClusterInfo": "{}", "ge.resourceConfigPath": "/external/config"}
        self.assertIsNone(
            EngineConfig.gen_cluster_info_if_not_exist(1, LLMRole.DECODER, options)
        )
        self.assertEqual(options["ge.resourceConfigPath"], "/external/config")

    def test_write_failure_removes_file_and_leaves_options_unchanged(self):
        real_factory = tempfile.NamedTemporaryFile
        paths = []

        def failing_file(**kwargs):
            file = real_factory(**kwargs)
            paths.append(Path(file.name))
            file.write = mock.Mock(side_effect=OSError("write failure"))
            return file

        options = self.options.copy()
        with mock.patch(
            "llm_datadist.v2.config.tempfile.NamedTemporaryFile",
            side_effect=failing_file,
        ):
            with self.assertRaisesRegex(OSError, "write failure"):
                EngineConfig.gen_cluster_info_if_not_exist(1, LLMRole.DECODER, options)
        self.assertEqual(options, self.options)
        self.assertEqual(len(paths), 1)
        self.assertFalse(paths[0].exists())

    def test_initialization_interruptions_clean_file_and_restore_options(self):
        for failure in (KeyboardInterrupt(), SystemExit(7)):
            with self.subTest(failure=type(failure).__name__):
                paths = []

                def initialize(_, options):
                    paths.append(Path(options["ge.resourceConfigPath"]))
                    raise failure

                self.backend.initialize.side_effect = initialize
                with self.assertRaises(type(failure)) as caught:
                    self.engine.init(self.options)
                self.assertIs(caught.exception, failure)
                self.assertFalse(paths[0].exists())
                self.assertIsNone(self.engine._generated_resource_config_path)
                self.assertNotIn("ge.resourceConfigPath", self.engine._engine_options)
                self.assertNotIn("llm.ClusterInfo", self.engine._engine_options)
                self.assertFalse(self.engine._is_initialized)
                self.assertIsNone(LLMDataDist.llm_engine_instance)
        self.backend.finalize.assert_not_called()

    def test_rollback_interruption_is_logged_and_preserves_original_error(self):
        paths = []

        def initialize(_, options):
            paths.append(Path(options["ge.resourceConfigPath"]))
            return 0

        failure = RuntimeError("manager failure")
        cleanup_failure = SystemExit("backend finalize interrupted")
        self.backend.initialize.side_effect = initialize
        self.manager.side_effect = failure
        self.backend.finalize.side_effect = cleanup_failure
        with mock.patch("llm_datadist.v2.llm_datadist.log.warn") as warning:
            with self.assertRaises(RuntimeError) as caught:
                self.engine.init(self.options)
        self.assertIs(caught.exception, failure)
        self.backend.finalize.assert_called_once()
        self.assertFalse(paths[0].exists())
        self.assertIsNone(self.engine._generated_resource_config_path)
        self.assertNotIn("llm.ClusterInfo", self.engine._engine_options)
        warning.assert_called_once()
        self.assertIn("error=%s", warning.call_args.args[0])
        self.assertIs(warning.call_args.args[1], cleanup_failure)

    def test_unlink_failure_logs_path_and_error_and_retains_ownership(self):
        self.engine.init(self.options)
        path = self.engine._generated_resource_config_path
        failure = PermissionError(13, "permission denied")
        with mock.patch("llm_datadist.v2.llm_datadist.os.unlink", side_effect=failure):
            with mock.patch("llm_datadist.v2.llm_datadist.log.warn") as warning:
                self.engine._cleanup_generated_resource_config()
        self.assertTrue(Path(path).is_file())
        self.assertEqual(self.engine._generated_resource_config_path, path)
        warning.assert_called_once()
        self.assertIn("path=%s, error=%s", warning.call_args.args[0])
        self.assertEqual(warning.call_args.args[1], path)
        self.assertIs(warning.call_args.args[2], failure)
        self.engine.finalize()
        self.assertFalse(Path(path).exists())
