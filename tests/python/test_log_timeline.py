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

"""Exercise log triage with plain and gzip-compressed plogs."""

import gzip
import importlib.util
import subprocess
import sys
import unittest
import zlib
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch


SCRIPTS = (
    Path(__file__).resolve().parents[2] / ".agents/skills/hixl-troubleshoot/scripts"
)
TIMELINE = SCRIPTS / "log_timeline.py"
TRIAGE = SCRIPTS / "log-triage.sh"


class LogTimelineTests(unittest.TestCase):
    def test_gzip_can_contain_earliest_error_and_its_context(self):
        with TemporaryDirectory() as name:
            log_dir = Path(name)
            with gzip.open(
                log_dir / "plog-earlier.log.gz", "wt", encoding="utf-8"
            ) as stream:
                stream.write(
                    "pre-failure context\n"
                    "[ERROR] HCCL:2026-12-01-10:07:01.100.200 earliest error\n"
                    "post-failure context\n"
                )
            (log_dir / "plog-later.log").write_text(
                "[ERROR] [HIXL]:2026-12-01-10:07:05.100.200 later error\n",
                encoding="utf-8",
            )
            (log_dir / "unreadable.log.gz").write_bytes(b"unreadable fixture")
            result = subprocess.run(
                [sys.executable, str(TIMELINE), "--context", "1", str(log_dir)],
                capture_output=True,
                text=True,
                check=False,
            )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        first_error = result.stdout.partition("--- Earliest HIXL-related ERROR ---")[2]
        first_error = first_error.partition("--- Chronological")[0]
        self.assertIn("plog-earlier.log.gz:2", first_error)
        self.assertIn("pre-failure context", first_error)
        self.assertIn("post-failure context", first_error)
        self.assertIn("later error", result.stdout)
        self.assertIn("1 file(s) could not be read", result.stdout)

    def test_deflate_read_failure_is_reported_as_unreadable(self):
        spec = importlib.util.spec_from_file_location("log_timeline", TIMELINE)
        timeline = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(timeline)
        line = "[ERROR] HCCL:2026-12-01-10:07:01.100.200 earliest error"
        with TemporaryDirectory() as name:
            directory = Path(name)
            archive = directory / "plog.log.gz"
            archive.touch()
            source = timeline.Source("rank0", directory)
            stats = timeline.ScanStats()
            event = timeline.Event(
                timeline.parse_timestamp(line),
                source,
                archive,
                1,
                "ERROR",
                "HCCL",
                line,
            )
            with patch.object(
                timeline.gzip, "open", side_effect=zlib.error("deflate read failed")
            ):
                self.assertEqual(timeline.scan_source(source, stats), [])
                self.assertEqual(stats.unreadable_files, 1)
                with self.assertLogs(timeline.logger, level="INFO") as logs:
                    timeline.print_context(event, 1)
                self.assertIn("Unable to read local context.", logs.output[0])

    def test_gzip_logs_supply_module_wiki_and_repo_suggestions(self):
        with TemporaryDirectory() as name:
            log_dir = Path(name) / "compressed plogs"
            log_dir.mkdir()
            with gzip.open(log_dir / "plog.log.GZ", "wt", encoding="utf-8") as stream:
                stream.write(
                    "[ERROR] HCCL:2026-12-01-10:07:01.100.200 LINK_ERROR_INFO\n"
                    "RUNTIME diagnostic marker\n"
                )
            plain_dir = Path(name) / "plain"
            plain_dir.mkdir()
            (plain_dir / "plog.log").write_text(
                "HCCP diagnostic marker\n", encoding="utf-8"
            )
            result = subprocess.run(
                [
                    "bash",
                    str(TRIAGE),
                    "--source",
                    f"P={log_dir}",
                    "--top",
                    "3",
                    str(plain_dir),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("plog.log.GZ:1", result.stdout)
        suggestions = result.stdout.partition("--- Module tags ---")[2]
        self.assertIn("  HCCL\n", suggestions)
        self.assertIn("  HCCP\n", suggestions)
        self.assertIn("  RUNTIME\n", suggestions)
        self.assertIn("HIXL常见问题定位手册.md", suggestions)
        self.assertIn("/hcomm", suggestions)
        self.assertIn("/runtime", suggestions)

    def test_gzip_suggestions_accept_symlinked_log_root(self):
        with TemporaryDirectory() as name:
            root = Path(name)
            log_dir = root / "plogs"
            log_dir.mkdir()
            with gzip.open(log_dir / "plog.log.gz", "wt", encoding="utf-8") as stream:
                stream.write(
                    "[ERROR] HCCL:2026-12-01-10:07:01.100.200 LINK_ERROR_INFO\n"
                )
            log_link = root / "linked logs"
            log_link.symlink_to(log_dir, target_is_directory=True)
            other_dir = root / "other"
            other_dir.mkdir()
            with gzip.open(other_dir / "plog.log.gz", "wt", encoding="utf-8") as stream:
                stream.write("RUNTIME diagnostic marker\n")
            (log_dir / "nested link").symlink_to(other_dir, target_is_directory=True)
            result = subprocess.run(
                ["bash", str(TRIAGE), "--context", "1", str(log_link)],
                capture_output=True,
                text=True,
                check=False,
            )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("plog.log.gz:1", result.stdout)
        suggestions = result.stdout.partition("--- Module tags ---")[2]
        self.assertIn("  HCCL\n", suggestions)
        self.assertIn("HIXL常见问题定位手册.md", suggestions)
        self.assertIn("/hcomm", suggestions)
        self.assertNotIn("  RUNTIME\n", suggestions)
