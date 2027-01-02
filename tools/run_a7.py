#!/usr/bin/env python3
"""Launch the supplied A7 LX106 simulator with InkSlip's loopback transport."""

import argparse
import fcntl
import os
from pathlib import Path

from check_sim import rss_cache


ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("a7", type=Path, help="A7 daily directory containing sim/run.cjs and rom.bin")
    parser.add_argument("--transfer", action="store_true", help="Open TransferMode on startup")
    parser.add_argument("--headless", action="store_true", help="Use A7's stdin keys and stdout PBM frames")
    card = parser.add_mutually_exclusive_group()
    card.add_argument("--sd", type=Path, help="Attach a MicroSD image to this instance")
    card.add_argument("--sd-dir", type=Path,
                      help="Rebuild state-dir/sd_auto.img from a test directory on each launch; no write-back")
    parser.add_argument("--state-dir", type=Path, default=ROOT / "firmware/sim_out/a7-network")
    args = parser.parse_args()
    a7 = args.a7.resolve()
    state = args.state_dir.resolve()
    sd = args.sd.resolve() if args.sd is not None else None
    if sd is not None and not sd.is_file():
        parser.error(f"Missing MicroSD image: {sd}")
    sd_dir = args.sd_dir.resolve() if args.sd_dir is not None else None
    if sd_dir is not None:
        if not sd_dir.is_dir():
            parser.error(f"Missing MicroSD source directory: {sd_dir}")
        # A7 recursively packs the source and writes sd_auto.img in its --out directory.
        if state.is_relative_to(sd_dir):
            parser.error("Keep --state-dir outside --sd-dir")
        if (state / "sd_auto.img").is_symlink() or any(p.is_symlink() for p in sd_dir.rglob("*")):
            parser.error("MicroSD directory snapshots do not support symbolic links")
        if not (os.access(a7 / "bin/a7-mkfat32", os.X_OK) or (a7 / "tools/mkfat32.py").is_file()):
            parser.error("--sd-dir requires A7's bin/a7-mkfat32 or tools/mkfat32.py")
    app = ROOT / "firmware/.pio/build/a7_sim/firmware.bin"
    if not app.is_file():
        parser.error("Build the simulator firmware in firmware/ with python -m platformio run -e a7_sim")
    for name in ("sim/run.cjs", "sim/cpu.cjs", "rom.bin"):
        if not (a7 / name).is_file():
            parser.error(f"Missing A7 file: {name}")
    if not args.headless and not os.access(a7 / "bin/a7-display", os.X_OK):
        parser.error("Missing executable bin/a7-display. Use --headless to run with Node.js.")
    os.umask(0o077)
    state.mkdir(parents=True, exist_ok=True)
    lock = (state / "sim.lock").open("a")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        parser.error("This simulator state directory is already in use")
    os.set_inheritable(lock.fileno(), True)
    (state / "sample.rss").write_bytes(rss_cache().split(b"\0", 1)[1])
    flash = state / "flash.json"
    env = os.environ.copy()
    env["INKSLIP_SIM_DIR"] = str(state)
    env["INKSLIP_TRANSFER"] = "1" if args.transfer else "0"
    bridge = Path(__file__).with_name("a7_network.cjs").resolve()
    env["NODE_OPTIONS"] = f'--require="{bridge}"'
    if args.headless:
        command = ["node", str(a7 / "sim/run.cjs"), "--live", "--app", str(app)]
    else:
        command = [str(a7 / "bin/a7-display"), str(app)]
    command.extend(["--state", str(flash)])
    if sd is not None:
        command.extend(["--sd", str(sd)])
    elif sd_dir is not None:
        command.extend(["--sd-dir", str(sd_dir)])
    os.chdir(a7)
    os.execvpe(command[0], command, env)


if __name__ == "__main__":
    main()
