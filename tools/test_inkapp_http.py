#!/usr/bin/env python3
"""Offline unit tests for the header-only device INKAPP HTTP response parser.

Compiles only into a temporary directory. No network, PIO, device, or user files are used.
"""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
FW = ROOT / "firmware"
TEST_DIR = ROOT / "tools" / "inkapp_http_tests"
MAIN = TEST_DIR / "main.cpp"
OTHER_TU = TEST_DIR / "other_tu.cpp"


def compile_and_run(extra_flags, label):
    cxx = os.environ.get("CXX", "g++")
    if not shutil.which(cxx):
        raise unittest.SkipTest(f"C++ compiler not found: {cxx}")
    with tempfile.TemporaryDirectory(prefix=f"inkapp_http_{label}_") as tmp:
        exe = Path(tmp) / "inkapp_http_test"
        cmd = [
            cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
            f"-I{TEST_DIR}", f"-I{FW / 'src'}", f"-I{FW / 'lib' / 'core'}",
            f"-I{FW / 'lib' / 'runtime'}",
            str(MAIN), str(OTHER_TU), *extra_flags, "-o", str(exe),
        ]
        subprocess.run(cmd, cwd=ROOT, check=True, timeout=60)
        subprocess.run([str(exe)], cwd=ROOT, check=True, timeout=30)


class InkappHttpTests(unittest.TestCase):
    def test_native_cxx17(self):
        compile_and_run([], "native")

    def test_esp8266_progmem_branch_and_strict_aliasing(self):
        compile_and_run([
            "-DFIRMWARE_TARGET_ESP8266", "-O2", "-fno-common",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
        ], "esp8266_san")


if __name__ == "__main__":
    unittest.main(verbosity=2)
