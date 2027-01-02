"""Host-only checks. No serial access."""
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, call, patch

import device


class DeviceTests(unittest.TestCase):
    def test_application_upgrade_checks_target_and_preserves_other_sectors(self):
        original = bytes(device.SIZE)
        end = 2 * device.SECTOR
        aligned = bytes(end)
        partial = bytes(device.SECTOR + 1)
        before = hashlib.md5(original).hexdigest()
        after = hashlib.md5(original[end:]).hexdigest()
        cases = [
            (0x164020, partial, before, after, None),
            (0x16405E, partial, before, after, None),
            (0x16405E, aligned, before, after, None),
            (0x15405E, partial, before, after, "unexpected flash ID"),
            (0x17405E, partial, before, after, "unexpected flash ID"),
            (0x1640FF, partial, before, after, "unexpected flash ID"),
            (0x16405E, partial, "different", after, "device changed since backup"),
            (0x16405E, partial, before, "different", "outside application sectors changed"),
        ]
        for fid, app, current, remaining, failure in cases:
            with self.subTest(fid=hex(fid), size=len(app), failure=failure):
                tool = Mock()
                chip = tool.detect_chip.return_value
                chip.CHIP_NAME = "ESP8266"
                chip.get_crystal_freq.return_value = 26
                chip.read_mac.return_value = bytes(1)
                stub = chip.run_stub.return_value
                stub.flash_id.return_value = fid
                stub.flash_md5sum.side_effect = [current, remaining]
                # Preserve ordering across the stub and esptool, especially before reset.
                ops = Mock()
                ops.attach_mock(stub.flash_md5sum, "digest")
                ops.attach_mock(tool.write_flash, "write")
                ops.attach_mock(tool.verify_flash, "verify")
                ops.attach_mock(tool.reset_chip, "reset")
                args = ["device.py", "flash", "--port", "test", "--mac", "00", "--backup", "test"]
                with (
                    patch.dict(sys.modules, esptool=tool),
                    patch.object(sys, "argv", args),
                    patch.object(device, "firmware", return_value=app),
                    patch.object(device, "verified_backup", return_value=original) as backup,
                    patch.object(device, "monitor"),
                    patch("builtins.print"),
                ):
                    if failure:
                        with self.assertRaisesRegex(ValueError, failure):
                            device.main()
                    else:
                        device.main()
                tool.erase_flash.assert_not_called()
                if fid not in (0x164020, 0x16405E):
                    backup.assert_not_called()
                    self.assertEqual(ops.mock_calls, [])
                    continue
                backup.assert_called_once_with(Path("test"), "00", fid)
                expected = [call.digest(0, device.SIZE)]
                if current == before:
                    expected.extend([
                        call.write(stub, [(0, app)], no_progress=True),
                        call.verify(stub, [(0, app)]),
                        call.digest(end, device.SIZE - end),
                    ])
                if not failure:
                    expected.append(call.reset(stub))
                self.assertEqual(ops.mock_calls, expected)

    def test_upgrade_sarasa_stages_writes_and_checks_mid_and_final_digests(self):
        raw = bytes([0xAA]) * device.SIZE
        app = bytes.fromhex("e902024f") + bytes(device.SECTOR)
        fresh_addr = device.FS_START + 4 * device.BLOCK
        fresh_data = bytes([0x11]) * device.SECTOR
        meta_addr = device.FS_START + 2 * device.BLOCK
        meta_block = bytes([0x22]) * 16 + b"\xff" * (device.BLOCK - 16)
        active_addr = device.FS_START + 3 * device.BLOCK
        mid = bytearray(raw)
        mid[fresh_addr:fresh_addr + len(fresh_data)] = fresh_data
        mid[meta_addr:meta_addr + device.BLOCK] = meta_block
        mid_full = bytes(mid)
        desired = bytearray(mid_full)
        app_end = (len(app) + device.SECTOR - 1) // device.SECTOR * device.SECTOR
        desired[:len(app)] = app
        desired[len(app):app_end] = b"\xff" * (app_end - len(app))
        desired = bytes(desired)
        plan = dict(
            fresh_runs=[(fresh_addr, fresh_data)],
            meta_runs=[(meta_addr, meta_block)],
            protected_addrs=[active_addr],
            mid_full=mid_full,
            desired=desired,
            app_end=app_end,
        )
        old_md5 = hashlib.md5(raw).hexdigest()
        mid_md5 = hashlib.md5(mid_full).hexdigest()
        fin_md5 = hashlib.md5(desired).hexdigest()

        def run_case(md5s, fail_regex=None):
            tool = Mock()
            chip = tool.detect_chip.return_value
            chip.CHIP_NAME = "ESP8266"
            chip.get_crystal_freq.return_value = 26
            chip.read_mac.return_value = bytes(1)
            stub = chip.run_stub.return_value
            stub.flash_id.return_value = 0x16405E
            stub.flash_md5sum.side_effect = md5s
            stub.flash_begin.side_effect = lambda size, _addr: size // 1024
            def fake_read(_esp, addr, size, no_progress=True):
                if addr == meta_addr and size == device.BLOCK:
                    return meta_block
                if addr == active_addr and size == device.BLOCK:
                    return raw[active_addr:active_addr + device.BLOCK]
                if addr == device.FS_END and size == device.SIZE - device.FS_END:
                    return raw[device.FS_END:]
                raise AssertionError(f"unexpected read {hex(addr)} {size}")
            tool.read_flash.side_effect = fake_read
            ops = Mock()
            ops.attach_mock(stub.flash_md5sum, "digest")
            ops.attach_mock(stub.flash_begin, "begin")
            ops.attach_mock(stub.flash_finish, "finish")
            ops.attach_mock(tool.write_flash, "write")
            ops.attach_mock(tool.verify_flash, "verify")
            ops.attach_mock(tool.reset_chip, "reset")
            fake_pack = Mock(BUILD=Path("build"))
            fake_pack.build_standard_fusion12.return_value = b"ui"
            fake_pack.stage_sarasa_upgrade.return_value = plan
            args = ["device.py", "upgrade-sarasa", "--port", "test", "--mac", "00", "--backup", "test"]
            with (
                patch.dict(sys.modules, esptool=tool, pack_sarasa=fake_pack),
                patch.object(sys, "argv", args),
                patch.object(device, "firmware", return_value=app),
                patch.object(device, "verified_backup", return_value=raw),
                patch.object(Path, "read_bytes", return_value=b"sarasa"),
                patch.object(device, "monitor"),
                patch("builtins.print"),
            ):
                if fail_regex:
                    with self.assertRaisesRegex(ValueError, fail_regex):
                        device.main()
                else:
                    device.main()
            return ops, tool

        ops, tool = run_case([old_md5, mid_md5, fin_md5])
        tool.erase_flash.assert_not_called()
        self.assertEqual(ops.mock_calls, [
            call.digest(0, device.SIZE),
            call.begin(device.SECTOR, fresh_addr),
            call.finish(reboot=False),
            call.begin(1024, meta_addr),
            call.finish(reboot=False),
            call.begin(device.SECTOR, meta_addr + device.SECTOR),
            call.finish(reboot=False),
            call.digest(0, device.SIZE),
            call.write(tool.detect_chip.return_value.run_stub.return_value, [(0, app)],
                       flash_freq="keep", flash_mode="keep", flash_size="keep",
                       no_progress=True, no_compress=True),
            call.verify(tool.detect_chip.return_value.run_stub.return_value, [(0, app)]),
            call.digest(0, device.SIZE),
            call.reset(tool.detect_chip.return_value.run_stub.return_value),
        ])
        run_case(["bad"], "device changed since backup")
        run_case([old_md5, "bad"], "intermediate full-chip digest mismatch")
        run_case([old_md5, mid_md5, "bad"], "final full-chip digest mismatch")

    def test_ota_boundaries(self):
        self.assertEqual(device.ota_space(428720, device.APP_MAX), 1667072)
        self.assertGreaterEqual(device.ota_space(device.APP_MAX, device.APP_MAX), device.APP_MAX)
        for size in (-1, 0, device.APP_MAX + 1):
            with self.assertRaises(ValueError):
                device.ota_space(428720, size)
        with patch.object(device, "FS_START", 0x100000):
            self.assertEqual(device.ota_space(0x80000, 0x80000), 0x80000)
            with self.assertRaises(ValueError):
                device.ota_space(0x80001, 0x80000)
        self.assertEqual(device.FS_START % device.BLOCK, 0)
        self.assertEqual(device.FS_END % device.BLOCK, 0)
        self.assertEqual(device.FS_END + 6 * device.SECTOR, device.SIZE)

    def test_backup_identity_and_integrity(self):
        with tempfile.TemporaryDirectory() as path:
            p = Path(path)
            image = bytes(device.SIZE)
            meta = dict(mac="test", flash_id=1, size=device.SIZE, sha256=device.digest(image))
            (p / "device.json").write_text(json.dumps(meta))
            (p / "original.bin").write_bytes(image)
            (p / "repeat.bin").write_bytes(image)
            self.assertEqual(device.verified_backup(p, "test", 1), image)
            for mac, fid in (("other", 1), ("test", 2)):
                with self.assertRaises(ValueError):
                    device.verified_backup(p, mac, fid)
            (p / "repeat.bin").write_bytes(image[:-1])
            with self.assertRaises(ValueError):
                device.verified_backup(p, "test", 1)
            for name in ("repeat.bin", "original.bin"):
                (p / name).write_bytes(image[:-1] + b"x")
            with self.assertRaises(ValueError):
                device.verified_backup(p, "test", 1)

    def test_flash_env_selection_and_validation(self):
        original = bytes(device.SIZE)
        app = bytes(device.SECTOR + 1)
        end = 2 * device.SECTOR
        before = hashlib.md5(original).hexdigest()
        after = hashlib.md5(original[end:]).hexdigest()
        for extra_args, expected_env in (
            ([], "esp8266"),
            (["--env", "esp8266"], "esp8266"),
            (["--env", "esp8266_net"], "esp8266_net"),
        ):
            with self.subTest(env=expected_env, extra_args=extra_args):
                tool = Mock()
                chip = tool.detect_chip.return_value
                chip.CHIP_NAME = "ESP8266"
                chip.get_crystal_freq.return_value = 26
                chip.read_mac.return_value = bytes(1)
                stub = chip.run_stub.return_value
                stub.flash_id.return_value = 0x16405E
                stub.flash_md5sum.side_effect = [before, after]
                ops = Mock()
                ops.attach_mock(stub.flash_md5sum, "digest")
                ops.attach_mock(tool.write_flash, "write")
                ops.attach_mock(tool.verify_flash, "verify")
                ops.attach_mock(tool.reset_chip, "reset")
                argv = ["device.py", "flash", *extra_args, "--port", "test", "--mac", "00", "--backup", "test"]
                with (
                    patch.dict(sys.modules, esptool=tool),
                    patch.object(sys, "argv", argv),
                    patch.object(device, "firmware", return_value=app) as firmware,
                    patch.object(device, "verified_backup", return_value=original) as backup,
                    patch.object(device, "monitor") as monitor,
                    patch("builtins.print"),
                ):
                    device.main()
                firmware.assert_called_once_with(device.ROOT / "firmware/.pio/build" / expected_env)
                backup.assert_called_once_with(Path("test"), "00", 0x16405E)
                tool.erase_flash.assert_not_called()
                self.assertEqual(ops.mock_calls, [
                    call.digest(0, device.SIZE),
                    call.write(stub, [(0, app)], no_progress=True),
                    call.verify(stub, [(0, app)]),
                    call.digest(end, device.SIZE - end),
                    call.reset(stub),
                ])
                monitor.assert_called_once_with(stub._port, 15)
                self.assertEqual(stub._port.baudrate, 74880)

        for argv, msg in (
            (["device.py", "flash", "--env", "esp32", "--port", "test", "--mac", "00"], "invalid choice"),
            (["device.py", "images", "--env", "esp8266_net"], "--env is only supported for flash"),
            (["device.py", "deploy", "--env", "esp8266_net", "--port", "test", "--mac", "00", "--backup", "test"],
             "--env is only supported for flash"),
            (["device.py", "factory-reset", "--env", "esp8266_net", "--port", "test", "--mac", "00", "--backup", "test"],
             "--env is only supported for flash"),
            (["device.py", "upload-filesystem", "--env", "esp8266_net", "--port", "test", "--mac", "00", "--backup", "test"],
             "--env is only supported for flash"),
            (["device.py", "upgrade-sarasa", "--env", "esp8266_net", "--port", "test", "--mac", "00", "--backup", "test"],
             "--env is only supported for flash"),
            (["device.py", "monitor", "--env", "esp8266_net", "--port", "test"],
             "--env is only supported for flash"),
        ):
            with self.subTest(argv=argv):
                err = io.StringIO()
                with (
                    patch.object(sys, "argv", argv),
                    patch.object(sys, "stderr", err),
                    patch.object(device, "firmware") as firmware,
                ):
                    with self.assertRaises(SystemExit) as ctx:
                        device.main()
                self.assertEqual(ctx.exception.code, 2)
                self.assertIn(msg, err.getvalue())
                firmware.assert_not_called()


if __name__ == "__main__":
    unittest.main()
