#!/usr/bin/env python3
"""Offline tests for the device INKAPP STA lifecycle using a local fake radio."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
FW = ROOT / "firmware"
TEST_DIR = ROOT / "tools" / "inkapp_station_tests"
LIB_DIRS = sorted(p for p in (FW / "lib").iterdir() if p.is_dir())
PROFILES = [
    ("esp8266", ["-DFIRMWARE_TARGET_ESP8266", "-DINKSLIP_BOARD_ESP8266_GDEM029A01"]),
    ("esp32c3", ["-DFIRMWARE_TARGET_ESP32C3", "-DINKSLIP_BOARD_ESP32C3_GENERIC"]),
]


class InkappStationTests(unittest.TestCase):
    def test_fake_radio_lifecycle_and_target_guards(self):
        cxx = os.environ.get("CXX", "g++")
        if not shutil.which(cxx):
            self.fail(f"C++ compiler not found: {cxx}")

        with tempfile.TemporaryDirectory(prefix="inkapp-station-test-") as tmp:
            tmp_path = Path(tmp)
            for name, flags in PROFILES:
                with self.subTest(target=name):
                    # Unit behavior against a narrow AppRuntime double and fake Wi-Fi.
                    exe = tmp_path / name
                    subprocess.run([
                        cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-DINKSLIP_INKAPP_DEVICE", *flags,
                        f"-I{TEST_DIR / 'runtime'}", f"-I{TEST_DIR}",
                        f"-I{FW / 'src'}", f"-I{FW / 'lib' / 'core'}",
                        f"-I{FW / 'lib' / 'services'}", f"-I{FW / 'lib' / 'runtime'}",
                        f"-I{ROOT / 'tools' / 'driver_tests'}",
                        str(FW / "src" / "net" / "inkapp_station.cpp"),
                        f"-I{FW / 'lib' / 'vfs'}", "-DINKSLIP_INKAPP_GET",
                        str(FW / "src" / "net" / "device_inkapp_get.cpp"),
                        str(TEST_DIR / "main.cpp"), "-o", str(exe),
                    ], cwd=FW, check=True, timeout=60)
                    subprocess.run([str(exe)], cwd=FW, check=True, timeout=15)

                    # Compile against the real AppRuntime and network_transport.h headers.
                    subprocess.run([
                        cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-DINKSLIP_INKAPP_DEVICE", *flags,
                        f"-I{FW / 'src'}", *[f"-I{d}" for d in LIB_DIRS],
                        f"-I{TEST_DIR}", f"-I{ROOT / 'tools' / 'driver_tests'}", "-c",
                        str(FW / "src" / "net" / "inkapp_station.cpp"),
                        "-o", str(tmp_path / f"{name}_real_headers.o"),
                    ], cwd=FW, check=True, timeout=30)

            # Device flag on the A7 simulator must compile out the hardware STA body.
            subprocess.run([
                cxx, "-std=c++17", "-c", "-DINKSLIP_INKAPP_DEVICE", "-DINKSLIP_A7_SIM",
                f"-I{FW / 'src'}", *[f"-I{d}" for d in LIB_DIRS],
                str(FW / "src" / "net" / "inkapp_station.cpp"),
                "-o", str(tmp_path / "a7_guard.o"),
            ], cwd=FW, check=True, timeout=30)


if __name__ == "__main__":
    unittest.main(verbosity=2)
