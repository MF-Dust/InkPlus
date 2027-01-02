"""Exercise the Linux A7 launcher's card options without firmware or a daily bundle."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


class CardOptions(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        for name in ("tools", "sim", "bin", "card", "firmware/.pio/build/a7_sim"):
            (self.root / name).mkdir(parents=True)
        for name in ("sim/run.cjs", "sim/cpu.cjs", "rom.bin", "tools/mkfat32.py",
                     "firmware/.pio/build/a7_sim/firmware.bin", "test.img"):
            (self.root / name).touch()
        for name in ("run_a7.py", "check_sim.py"):
            shutil.copy(Path(__file__).with_name(name), self.root / "tools")
        for name in ("node", "a7-display"):
            stub = self.root / "bin" / name
            stub.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
            stub.chmod(0o700)

    def launch(self, *args):
        return subprocess.run([sys.executable, "tools/run_a7.py", ".", "--state-dir", "state", *args],
                              cwd=self.root, env={**os.environ, "PATH": str(self.root / "bin")},
                              capture_output=True, text=True)

    def test_forwards_absolute_paths_to_both_launchers(self):
        for mode in ([], ["--headless"]):
            for option, name in (("--sd-dir", "card"), ("--sd", "test.img")):
                result = self.launch(*mode, option, name)
                self.assertEqual(0, result.returncode, result.stderr)
                self.assertEqual([option, str(self.root / name)], result.stdout.splitlines()[-2:])

    def test_invalid_sources_do_not_create_state(self):
        for args in (("--sd-dir", "missing"), ("--sd-dir", "test.img"), ("--sd-dir", "."),
                     ("--sd-dir", "card", "--sd", "test.img"), ("--sd", "card")):
            self.assertEqual(2, self.launch(*args).returncode, args)
        (self.root / "card/link").symlink_to(self.root)
        self.assertEqual(2, self.launch("--sd-dir", "card").returncode)
        self.assertFalse((self.root / "state").exists())


if __name__ == "__main__":
    unittest.main()
