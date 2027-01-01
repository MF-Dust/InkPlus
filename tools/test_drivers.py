"""Run embedded driver implementations on the host with deterministic device fakes."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


class DriverTests(unittest.TestCase):
    @unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("pkg-config"),
                         "Optional simulator test requires Linux socketpair and pkg-config")
    def test_inkapp_get(self):
        if subprocess.run(["pkg-config", "--atleast-version=7.85.0", "libcurl"]).returncode:
            self.skipTest("Optional native_sim_net requires libcurl >= 7.85")
        root = Path(__file__).resolve().parents[1]
        fw = root / "firmware"
        with tempfile.TemporaryDirectory() as out:
            exe = Path(out) / "inkapp_get"
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++17", "-DFIRMWARE_TARGET_NATIVE", "-DNATIVE_SIM",
                "-DINKSLIP_INKAPP_GET", "-Isrc", *[f"-I{d}" for d in (fw / "lib").iterdir() if d.is_dir()],
                "src/net/sim_inkapp_get.cpp", root / "tools/driver_tests/inkapp_get.cpp",
                "-Wl,--wrap=curl_multi_add_handle", "-lcurl", "-o", exe,
            ], cwd=fw, check=True)
            subprocess.run([exe], check=True, timeout=10)

    def test_esp32_ota_and_time_sync(self):
        root = Path(__file__).resolve().parents[1]
        fw = root / "firmware"
        test = root / "tools" / "driver_tests"
        with tempfile.TemporaryDirectory() as out:
            exe = Path(out) / ("esp32.exe" if os.name == "nt" else "esp32")
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++17", "-DFIRMWARE_TARGET_ESP32C3",
                "-DINKSLIP_BOARD_ESP32C3_GENERIC", "-DINKSLIP_UTF8_FILENAMES_ONLY=1",
                f"-I{test}", "-Isrc", *[f"-I{d}" for d in (fw / "lib").iterdir() if d.is_dir()],
                "src/platform/ota_esp32.cpp", "src/net/time_sync.cpp", *sorted(Path(fw / "lib").rglob("*.cpp")),
                test / "esp32.cpp", "-o", exe,
            ], cwd=fw, check=True)
            subprocess.run([exe], check=True, timeout=10)

    def test_time_and_weather_sync(self):
        root = Path(__file__).resolve().parents[1]
        fw = root / "firmware"
        test = root / "tools" / "driver_tests"
        with tempfile.TemporaryDirectory() as out:
            exe = Path(out) / ("sync.exe" if os.name == "nt" else "sync")
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++17", "-DFIRMWARE_TARGET_ESP8266",
                f"-I{test}", "-Isrc", *[f"-I{d}" for d in (fw / "lib").iterdir() if d.is_dir()],
                "src/net/weather_sync.cpp", "src/net/time_sync.cpp", *sorted(Path(fw / "lib").rglob("*.cpp")),
                test / "sync.cpp", "-o", exe,
            ], cwd=fw, check=True)
            subprocess.run([exe], check=True, timeout=10)

    def test_rss_transport(self):
        root = Path(__file__).resolve().parents[1]
        fw = root / "firmware"
        test = root / "tools" / "driver_tests"
        with tempfile.TemporaryDirectory() as out:
            exe = Path(out) / ("rss.exe" if os.name == "nt" else "rss")
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++17", "-DFIRMWARE_TARGET_ESP8266",
                f"-I{test}", "-Isrc", *[f"-I{d}" for d in (fw / "lib").iterdir() if d.is_dir()],
                "src/net/rss_sync.cpp", *sorted(Path(fw / "lib").rglob("*.cpp")),
                test / "rss.cpp", "-o", exe,
            ], cwd=fw, check=True)
            subprocess.run([exe], check=True, timeout=10)

    def test_esp8266_drivers(self):
        root = Path(__file__).resolve().parents[1]
        fw = root / "firmware"
        test = root / "tools" / "driver_tests"
        sources = [
            "src/drivers/bus_manager.cpp", "src/drivers/input_driver.cpp",
            "src/drivers/sensor_driver.cpp", "src/drivers/vfs_sd.cpp",
            "src/net/wifi_manager.cpp", "src/panels/panel_il3820.cpp", "lib/services/telemetry.cpp",
            "lib/input/key_state_machine.cpp", "lib/input/keymap.cpp", "lib/gfx/canvas.cpp",
            "lib/gfx/utf8.cpp", "lib/vfs/mount_table.cpp", "lib/vfs/partition_table.cpp",
        ]
        with tempfile.TemporaryDirectory() as out:
            exe = Path(out) / ("drivers.exe" if os.name == "nt" else "drivers")
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++17", "-DFIRMWARE_TARGET_ESP8266",
                "-DINKSLIP_BOARD_ESP8266_GDEM029A01", "-DUSE_BLOCK_DEVICE_INTERFACE=1",
                f"-I{test}", "-Isrc",
                *[f"-Ilib/{d}" for d in ("core", "input", "services", "gfx", "vfs")],
                *sources, test / "main.cpp", "-o", exe,
            ], cwd=fw, check=True)
            subprocess.run([exe], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
