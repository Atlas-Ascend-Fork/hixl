# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

import importlib.util
import io
import struct
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

SCRIPT = (
    Path(__file__).resolve().parents[2]
    / ".agents/skills/hixl-troubleshoot/scripts/numa_intersect.py"
)
SPEC = importlib.util.spec_from_file_location("numa_intersect", SCRIPT)
NUMA = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(NUMA)


class Kpageflags(io.BytesIO):
    def __init__(self, page_count, free_pfns, max_read_pfns=None):
        flags = 1 << 11 | 1 << 35
        buddy = 1 << 10
        data = b"".join(
            struct.pack("Q", flags | (buddy if pfn in free_pfns else 0))
            for pfn in range(page_count)
        )
        super().__init__(data)
        self.max_read_pfns = max_read_pfns
        self.read_ranges = []

    def read(self, size):
        if self.max_read_pfns is not None:
            size = min(size, self.max_read_pfns * 8)
        start = self.tell() // 8
        data = super().read(size)
        if data:
            self.read_ranges.append((start, start + len(data) // 8 - 1))
        return data


class TestNumaIntersect(unittest.TestCase):
    def scan(self, blocks, kpageflags, target_ranges=None):
        with (
            patch.object(NUMA, "get_node_blocks", return_value=blocks),
            patch.object(NUMA, "_KPAGEFLAGS_CHUNK_PFNS", 3),
            patch.object(NUMA, "open", return_value=kpageflags, create=True),
        ):
            return list(NUMA.scan_node_free_segments(0, target_ranges))

    def test_chunks_and_adjacent_blocks_preserve_runs_and_close_at_gaps(self):
        kpageflags = Kpageflags(18, {0, *range(2, 17)})
        self.assertEqual(
            self.scan([(0, 5), (6, 8), (12, 17)], kpageflags),
            [(0, 0), (2, 8), (12, 16)],
        )

    def test_only_intersections_are_read_even_with_overlapping_targets(self):
        kpageflags = Kpageflags(25, range(25))
        targets = [(4, 8), (6, 10), (11, 17), (20, 21), (30, 31)]
        self.assertEqual(
            self.scan([(0, 9), (10, 13), (16, 24)], kpageflags, targets),
            [(4, 13), (16, 17), (20, 21)],
        )
        self.assertEqual(
            kpageflags.read_ranges,
            [(4, 6), (7, 9), (10, 12), (13, 13), (16, 17), (20, 21)],
        )

    def test_no_intersection_skips_opening_kpageflags(self):
        with (
            patch.object(NUMA, "get_node_blocks", return_value=[(0, 3)]),
            patch.object(NUMA, "open", create=True) as kpageflags,
        ):
            self.assertEqual(list(NUMA.scan_node_free_segments(0, [(4, 7)])), [])
        kpageflags.assert_not_called()

    def test_short_reads_and_eof_preserve_only_pfns_actually_read(self):
        kpageflags = Kpageflags(10, {1, 2, 3, 6, 7, 8, 9}, max_read_pfns=2)
        self.assertEqual(self.scan([(1, 15)], kpageflags), [(1, 3), (6, 9)])

    def test_all_nodes_total_uses_default_two_mib_minimum(self):
        node_segments = [[(0, 255), (512, 1023)], [(1024, 2047)]]
        with (
            patch.object(sys, "argv", ["numa_intersect.py", "--soc", "A3"]),
            patch.object(NUMA.logging, "basicConfig"),
            patch.object(NUMA, "PAGE_SIZE", 4096),
            patch.object(NUMA, "get_all_nodes", return_value=[0, 1]),
            patch.object(NUMA, "scan_node_free_segments", side_effect=node_segments),
            self.assertLogs(NUMA.logger, "INFO") as logs,
        ):
            NUMA.main()
        messages = [record.getMessage().strip() for record in logs.records]
        self.assertIn("Total intersect FREE: 2.00 MB", messages)
        self.assertIn("Total intersect FREE: 4.00 MB", messages)
        self.assertEqual(messages[-1], "All NUMA nodes total intersect FREE: 6.00 MB")

    def test_single_node_uses_explicit_minimum(self):
        with (
            patch.object(
                sys, "argv", ["numa_intersect.py", "--soc", "A5", "-n", "0", "-m", "4"]
            ),
            patch.object(NUMA.logging, "basicConfig"),
            patch.object(NUMA, "PAGE_SIZE", 4096),
            patch.object(NUMA, "scan_node_free_segments", return_value=[(0, 511)]),
            self.assertLogs(NUMA.logger, "INFO") as logs,
        ):
            NUMA.main()
        self.assertEqual(logs.records[-1].getMessage(), "Total FREE: 0.00 MB")
