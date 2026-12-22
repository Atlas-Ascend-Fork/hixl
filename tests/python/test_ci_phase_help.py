# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Check that phase help preserves existing artifacts without invoking pip."""

import os
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

WRAPPER = Path("scripts/ci_test/hixl.sh")
ROOT = next(p for p in Path(__file__).resolve().parents if (p / WRAPPER).is_file())


class TestPhaseHelp(unittest.TestCase):
    def check_phase(self, phase, args, help_requested):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            wrapper = root / WRAPPER
            wrapper.parent.mkdir(parents=True)
            shutil.copyfile(ROOT / WRAPPER, wrapper)
            driver = root / ("build.sh" if phase == "build" else "tests/run_test.sh")
            driver.parent.mkdir(exist_ok=True)
            driver.write_text('printf "%s\\n" "$@" > forwarded\n', encoding="utf-8")
            pip = root / "pip3"
            pip.write_text("#!/bin/sh\ntouch installed\n", encoding="utf-8")
            pip.chmod(0o755)
            directory = root / ("build_out" if phase == "build" else "build_test")
            directory.mkdir()
            artifact = directory / "keep"
            artifact.touch()
            env = dict(
                os.environ,
                PATH=str(root) + os.pathsep + os.environ["PATH"],
                ASCEND_HOME_PATH=str(root),
            )
            subprocess.run(
                ["bash", str(wrapper), "hixl_" + phase, *args],
                cwd=root,
                env=env,
                check=True,
                timeout=15,
            )
            self.assertEqual(
                (root / "forwarded").read_text(encoding="utf-8").splitlines(), args
            )
            self.assertEqual(artifact.exists(), help_requested)
            self.assertEqual(
                (root / "installed").exists(), phase == "test" and not help_requested
            )

    def test_help_used_as_an_option_value(self):
        for phase, options in (
            ("build", ["-vj", "--pkg-t"]),
            ("test", ["-cj", "-vs", "-vf", "--sui", "--changed"]),
        ):
            for option in options:
                with self.subTest(phase=phase, option=option):
                    self.check_phase(phase, [option, "-h"], False)

    def test_help_after_attached_value(self):
        self.check_phase("build", ["-vj8", "--help"], True)
        self.check_phase("test", ["--suite=hixl", "-vh"], True)
        self.check_phase("test", ["--", "-h"], False)

    def test_quoted_values_are_forwarded_intact(self):
        self.check_phase("build", ["--output-path", "one '-h' two"], False)
        self.check_phase("test", ["-t", "-h"], True)

    def test_short_cluster_uses_installed_getopt(self):
        # Some getopt versions split -vch, others recognize -ch as a long option.
        for option in ("-vch", "-cch"):
            args = [option, "files.txt"]
            parsed = subprocess.check_output(
                [
                    "getopt",
                    "-a",
                    "-o",
                    "t::s:cj:hvf:",
                    "-l",
                    "cov,help,verbose,changed-files-file:",
                    "--",
                    *args,
                ],
                text=True,
            )
            with self.subTest(option=option):
                self.check_phase("test", args, "-h" in shlex.split(parsed))


if __name__ == "__main__":
    unittest.main()
