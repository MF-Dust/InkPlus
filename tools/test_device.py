"""Host-only checks. No serial access."""
import hashlib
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


if __name__ == "__main__":
    unittest.main()
