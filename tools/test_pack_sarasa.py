"""Offline checks for pack_sarasa.py. Run after generating sarasa16.rfnt and the factory BIN."""
import unittest

from littlefs.errors import LittleFSError

import device
import pack_sarasa as pack


class SarasaTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.font = (device.ROOT / 'tools/fonts/sarasa16.rfnt').read_bytes()
        cls.ui_font = pack.build_standard_fusion12()

    def test_factory_layout_and_readback(self):
        image = (pack.BUILD / 'sarasa-factory.bin').read_bytes()
        self.assertEqual(device.FS_END, len(image))
        app = (pack.BUILD / 'firmware.bin').read_bytes()
        self.assertEqual(app.ljust(device.FS_START, b'\xff'), image[:device.FS_START])
        fs = pack.filesystem(image[device.FS_START:])
        self.assertEqual({
            pack.FONT: device.digest(self.font),
            pack.LICENSE: device.digest(pack.OFL.read_bytes()),
            pack.UI_FONT: device.digest(self.ui_font),
            pack.UI_LICENSE: device.digest(pack.FUSION_OFL.read_bytes()),
        }, pack.inventory(fs))
        fs.unmount()

    def test_existing_files_and_repeat_install(self):
        fs = pack.filesystem(None)
        fs.makedirs('/var/state/books')
        with fs.open('/var/state/books/progress', 'wb') as stream:
            stream.write(b'keep me')
        fs.unmount()
        original = bytes(fs.context.buffer)
        updated = pack.with_sarasa(self.font, original, ui_font=self.ui_font)
        self.assertEqual(updated, pack.with_sarasa(self.font, updated, ui_font=self.ui_font))
        fs = pack.filesystem(updated)
        with fs.open('/var/state/books/progress', 'rb') as stream:
            self.assertEqual(b'keep me', stream.read())
        fs.unmount()

    def test_bad_input_never_triggers_format(self):
        with self.assertRaises(ValueError):
            pack.with_sarasa(self.font[:-1], ui_font=self.ui_font)
        with self.assertRaises(ValueError):
            pack.with_sarasa(self.font, ui_font=self.ui_font[:-1])
        with self.assertRaises(LittleFSError):
            pack.with_sarasa(self.font, bytes(pack.FS_SIZE), ui_font=self.ui_font)

    def test_never_replaces_a_conflicting_font(self):
        for path in (pack.FONT, pack.UI_FONT):
            fs = pack.filesystem(None)
            fs.makedirs('/usr/fonts')
            with fs.open(path, 'wb') as stream:
                stream.write(b'previous font')
            fs.unmount()
            with self.assertRaisesRegex(ValueError, 'not replacing'):
                pack.with_sarasa(self.font, bytes(fs.context.buffer), ui_font=self.ui_font)

    def test_stage_upgrade_protects_active_metadata_and_stages_unallocated_first(self):
        app_hdr = bytes.fromhex('e902024f')
        app = app_hdr + bytes(device.SECTOR)
        # Case 1: initial install (0 -> 4 font/OFL files, existing user data preserved).
        fs = pack.filesystem(None)
        fs.makedirs('/var/state/books')
        with fs.open('/var/state/books/progress', 'wb') as stream:
            stream.write(b'keep progress')
        fs.unmount()
        raw = app_hdr + bytes(device.FS_START - len(app_hdr)) + bytes(fs.context.buffer) + bytes(device.SIZE - device.FS_END)
        plan = pack.stage_sarasa_upgrade(raw, app, self.font, ui_font=self.ui_font)
        self._assert_plan_replays(raw, app, plan)

        # Case 2: incremental install (sarasa16 already installed, adds fusion12 + OFL).
        fs2 = pack.filesystem(bytes(fs.context.buffer))
        fs2.makedirs('/usr/fonts', exist_ok=True)
        for path, content in ((pack.FONT, self.font), (pack.LICENSE, pack.OFL.read_bytes())):
            with fs2.open(path, 'wb') as stream:
                stream.write(content)
        fs2.unmount()
        raw2 = app_hdr + bytes(device.FS_START - len(app_hdr)) + bytes(fs2.context.buffer) + bytes(device.SIZE - device.FS_END)
        plan2 = pack.stage_sarasa_upgrade(raw2, app, self.font, ui_font=self.ui_font)
        self.assertTrue(plan2['protected_addrs'])
        self._assert_plan_replays(raw2, app, plan2)

    def _assert_plan_replays(self, raw, app, plan):
        sim = bytearray(raw)
        for addr, chunk in plan['fresh_runs']:
            sim[addr:addr + len(chunk)] = chunk
        for addr, block_data in plan['meta_runs']:
            self.assertEqual(device.BLOCK, len(block_data))
            sim[addr:addr + device.BLOCK] = block_data
        self.assertEqual(bytes(sim), plan['mid_full'])
        for paddr in plan['protected_addrs']:
            self.assertEqual(plan['mid_full'][paddr:paddr + device.BLOCK], raw[paddr:paddr + device.BLOCK])
        sim[:len(app)] = app
        sim[len(app):plan['app_end']] = b'\xff' * (plan['app_end'] - len(app))
        self.assertEqual(bytes(sim), plan['desired'])
        self.assertEqual(raw[device.FS_END:], plan['desired'][device.FS_END:])
        check = pack.filesystem(plan['mid_full'][device.FS_START:device.FS_END])
        try:
            got = pack.inventory(check)
            self.assertEqual(device.digest(self.font), got[pack.FONT])
            self.assertEqual(device.digest(self.ui_font), got[pack.UI_FONT])
            self.assertEqual(device.digest(pack.OFL.read_bytes()), got[pack.LICENSE])
            self.assertEqual(device.digest(pack.FUSION_OFL.read_bytes()), got[pack.UI_LICENSE])
            with check.open('/var/state/books/progress', 'rb') as stream:
                self.assertEqual(b'keep progress', stream.read())
        finally:
            check.unmount()

    def test_full_volume_does_not_change_input(self):
        fs = pack.filesystem(None)
        with fs.open('/full', 'wb') as stream:
            stream.write(bytes(pack.FS_SIZE - 128 * 1024))
        fs.unmount()
        original = fs.context.buffer
        before = device.digest(original)
        with self.assertRaises((LittleFSError, OSError)):
            pack.with_sarasa(self.font, original, ui_font=self.ui_font)
        self.assertEqual(before, device.digest(original))


if __name__ == '__main__':
    unittest.main()
