"""Pack the ESP8266 network app, Sarasa 16 px, and standard Fusion Pixel 12 px into one 4m2m factory image. No serial I/O."""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import tempfile

from littlefs import LittleFS, UserContext
from littlefs.errors import LittleFSError

import device
from device import BLOCK, FS_END, FS_START, SECTOR, require
from gen_builtin_fonts import collect_extra_chars, collect_gb2312_chars, generate_system_rfnt

BUILD = device.BUILD.parent / 'esp8266_net'
FONT = '/usr/fonts/sarasa16.rfnt'
LICENSE = '/usr/fonts/sarasa16-OFL.txt'
OFL = device.ROOT / 'tools/fonts/sarasa/OFL.txt'
UI_FONT = '/usr/fonts/fusion12.rfnt'
UI_LICENSE = '/usr/fonts/fusion12-OFL.txt'
FUSION_OFL = device.ROOT / 'tools/fonts/fusion-pixel/OFL.txt'
FS_SIZE = FS_END - FS_START


def validate_font(data, expected_px=16, expected_lh=18):
    require(len(data) >= 16, 'missing RFNT header')
    magic, version, px, height, _, count, _ = struct.unpack_from('<4sBBBBII', data)
    end = 16 + count * 12
    require((magic, version, px, height) == (b'RFNT', 1, expected_px, expected_lh) and end <= len(data),
            f'expected {expected_px} px RFNT v1')
    missing = set(range(32, 127)) | collect_gb2312_chars() | collect_extra_chars(device.ROOT / 'tools/full_font_extra.txt')
    previous = -1
    for cp, offset, w, h, advance, _ in struct.iter_unpack('<IIBBBb', data[16:end]):
        size = ((w + 7) // 8) * h
        require(previous < cp <= 0x10ffff and 0 < advance <= 24 and size <= 72 and
                end <= offset <= len(data) - size, 'invalid RFNT glyph')
        if 0x4e00 <= cp <= 0x9fff:
            require(any(data[offset:offset + size]), 'empty Han glyph')
        previous = cp
        missing.discard(cp)
    require(not missing, 'incomplete standard Chinese font')


def build_standard_fusion12():
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / 'fusion12.rfnt'
        try:
            import PIL  # noqa: F401
        except ImportError:
            subprocess.run(['python3', str(device.ROOT / 'tools/gen_builtin_fonts.py'),
                            '--rfnt-only', '--rfnt-charset', 'standard', '--rfnt-out', str(out)],
                           check=True)
        else:
            require(generate_system_rfnt(device.ROOT, out, charset='standard') == 0,
                    'failed to generate standard fusion12.rfnt')
        data = out.read_bytes()
    validate_font(data, 12, 14)
    return data


def filesystem(image):
    # Match ESP8266 Core littlefs 2.5. Never let the binding auto-format a failed mount.
    require(image is None or len(image) == FS_SIZE, 'wrong filesystem size')
    context = UserContext(buffsize=FS_SIZE) if image is None else UserContext(buffer=bytearray(image))
    fs = LittleFS(context=context, mount=False, block_size=BLOCK, block_count=FS_SIZE // BLOCK,
                  read_size=64, prog_size=64, cache_size=64, lookahead_size=64, block_cycles=16,
                  name_max=32, disk_version=0x00020000)
    if image is None:
        fs.format()
    fs.mount()
    return fs


def inventory(fs):
    files = {}
    for directory, _, names in fs.walk('/'):
        for name in names:
            path = directory.rstrip('/') + '/' + name
            with fs.open(path, 'rb') as stream:
                files[path] = device.digest(stream.read())
    return files


def with_sarasa(font, original=None, ui_font=None):
    if ui_font is None:
        ui_font = build_standard_fusion12()
    validate_font(font, 16, 18)
    validate_font(ui_font, 12, 14)
    fs = filesystem(original)
    try:
        expected = inventory(fs)
        fs.makedirs('/usr/fonts', exist_ok=True)
        resources = (
            (FONT, font),
            (LICENSE, OFL.read_bytes()),
            (UI_FONT, ui_font),
            (UI_LICENSE, FUSION_OFL.read_bytes()),
        )
        for path, content in resources:
            checksum = device.digest(content)
            if path in expected:
                require(expected[path] == checksum, f'different font resource {path}; not replacing it')
                continue
            with fs.open(path, 'wb') as stream:
                require(stream.write(content) == len(content), 'short resource write')
            expected[path] = checksum
    finally:
        fs.unmount()
    image = bytes(fs.context.buffer)
    check = filesystem(image)
    try:
        require(inventory(check) == expected, 'filesystem readback mismatch')
    finally:
        check.unmount()
    return image


def _coalesce_sectors(sectors, desired):
    runs = []
    for off in sorted(sectors):
        require(off % SECTOR == 0 and FS_START <= off <= FS_END - SECTOR, 'sector outside LittleFS')
        if runs and runs[-1][0] + len(runs[-1][1]) == off:
            start, buf = runs.pop()
            runs.append((start, buf + desired[off:off + SECTOR]))
        else:
            runs.append((off, desired[off:off + SECTOR]))
    return runs


def stage_sarasa_upgrade(raw, app, font, ui_font=None):
    """Plan an in-memory staged LittleFS + app upgrade without touching active metadata or live data.

    Returns dict(fresh_runs, meta_runs, protected_addrs, mid_full, desired, app_end).
    Pure memory operation: never performs serial I/O or writes backup files.
    """
    global UserContext
    require(len(raw) == device.SIZE and raw[:4] == bytes.fromhex('e902024f'), 'invalid backup image')
    require(0 < len(app) <= device.APP_MAX and app[:4] == raw[:4], 'invalid application image')
    app_end = (len(app) + SECTOR - 1) // SECTOR * SECTOR
    require(app_end <= device.APP_MAX < FS_START, 'application overlaps LittleFS')
    if ui_font is None:
        ui_font = build_standard_fusion12()
    validate_font(font, 16, 18)
    validate_font(ui_font, 12, 14)

    before = raw[FS_START:FS_END]
    base_uc = UserContext
    dir_blocks = set()
    file_blocks = set()

    class ReadTracker(base_uc):
        phase = dir_blocks

        def read(self, cfg, block, off, size):
            type(self).phase.add(block)
            return super().read(cfg, block, off, size)

    # 1. Identify directory metadata blocks and all live file blocks in the original volume.
    fs = LittleFS(context=ReadTracker(buffer=bytearray(before)), mount=False, block_size=BLOCK,
                  block_count=FS_SIZE // BLOCK, read_size=64, prog_size=64, cache_size=64,
                  lookahead_size=64, block_cycles=16, name_max=32, disk_version=0x00020000)
    fs.mount()
    try:
        ReadTracker.phase = dir_blocks
        paths = []
        for directory, _, names in fs.walk('/'):
            for name in names:
                paths.append(directory.rstrip('/') + '/' + name)
        ReadTracker.phase = file_blocks
        for path in paths:
            with fs.open(path, 'rb') as stream:
                stream.read()
    finally:
        fs.unmount()
    live_blocks = dir_blocks | file_blocks

    # 2. Trial synthesis to detect active metadata blocks that LittleFS would append in place.
    erased = set()
    protected_active = set()

    class WriteTracker(base_uc):
        def erase(self, cfg, block):
            erased.add(block)
            return super().erase(cfg, block)

        def prog(self, cfg, block, off, data):
            if block in dir_blocks and block not in erased:
                protected_active.add(block)
            return super().prog(cfg, block, off, data)

    UserContext = WriteTracker
    try:
        trial_fs = with_sarasa(font, before, ui_font=ui_font)
    finally:
        UserContext = base_uc

    # 3. If active metadata blocks would be mutated in place, refuse writes to them so LittleFS
    # compacts cleanly onto their inactive partner block instead.
    if protected_active:
        class CopyOnWrite(base_uc):
            refused = 0

            def prog(self, cfg, block, off, data):
                if block in protected_active:
                    type(self).refused += 1
                    return LittleFSError.Error.LFS_ERR_CORRUPT.value
                return super().prog(cfg, block, off, data)

            def erase(self, cfg, block):
                if block in protected_active:
                    type(self).refused += 1
                    return LittleFSError.Error.LFS_ERR_CORRUPT.value
                return super().erase(cfg, block)

        CopyOnWrite.refused = 0
        UserContext = CopyOnWrite
        try:
            newfs = with_sarasa(font, before, ui_font=ui_font)
        finally:
            UserContext = base_uc
        require(CopyOnWrite.refused > 0, 'expected CopyOnWrite to protect active metadata block')
        for b in protected_active:
            off = b * BLOCK
            require(newfs[off:off + BLOCK] == before[off:off + BLOCK],
                    f'active metadata block {hex(FS_START + off)} modified')
    else:
        newfs = trial_fs

    mid_full = raw[:FS_START] + newfs + raw[FS_END:]
    desired = app.ljust(app_end, b'\xff') + raw[app_end:FS_START] + newfs + raw[FS_END:]
    require(len(mid_full) == len(desired) == device.SIZE, 'staged image size mismatch')

    changed_fs = {o for o in range(FS_START, FS_END, SECTOR) if raw[o:o + SECTOR] != newfs[o - FS_START:o - FS_START + SECTOR]}
    fresh_sectors = {o for o in changed_fs if (o - FS_START) // BLOCK not in live_blocks}
    meta_sectors = changed_fs - fresh_sectors
    meta_blocks = sorted({(o - FS_START) // BLOCK for o in meta_sectors})
    for b in meta_blocks:
        require(b in dir_blocks and b not in protected_active,
                f'unexpected metadata/data modification at block {hex(FS_START + b * BLOCK)}')
    fresh_runs = _coalesce_sectors(fresh_sectors, desired)
    meta_runs = [(FS_START + b * BLOCK, newfs[b * BLOCK:(b + 1) * BLOCK]) for b in meta_blocks]
    protected_addrs = sorted(FS_START + b * BLOCK for b in protected_active)
    return dict(
        fresh_runs=fresh_runs,
        meta_runs=meta_runs,
        protected_addrs=protected_addrs,
        mid_full=mid_full,
        desired=desired,
        app_end=app_end,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check-backup', type=Path, help='rehearse in memory only; never export private data')
    args = parser.parse_args()
    app = device.firmware(BUILD)
    require(FONT.encode() in app and UI_FONT.encode() in app, 'rebuild esp8266_net with bundled font support')
    font = (device.ROOT / 'tools/fonts/sarasa16.rfnt').read_bytes()
    ui_font = build_standard_fusion12()
    if args.check_backup:
        folder = args.check_backup
        meta = json.loads((folder / 'device.json').read_bytes())
        require(meta['flash_id'] in device.FLASH_IDS and meta['chip'] == 'ESP8266EX' and meta['xtal'] == 26,
                'unexpected target')
        raw = device.verified_backup(folder, meta['mac'], meta['flash_id'])
        require(raw[:4] == bytes.fromhex('e902024f') and raw[4096] == 0xe9, 'unexpected boot image')
        with_sarasa(font, raw[FS_START:FS_END], ui_font=ui_font)
        print('PASS in-memory rehearsal: original files unchanged, no image exported')
        return
    image = app.ljust(FS_START, b'\xff') + with_sarasa(font, ui_font=ui_font)
    require(len(image) == FS_END, 'image crosses reserved area')
    out = BUILD / 'sarasa-factory.bin'
    out.write_bytes(image)
    require(out.read_bytes() == image, 'factory image readback failed')
    print('FACTORY ONLY - replaces LittleFS:', out, 'bytes:', len(image), 'SHA256:', device.digest(image))


if __name__ == '__main__':
    main()
