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
    parser.add_argument("--sd", type=Path, help="Attach a MicroSD image to this instance")
    parser.add_argument("--state-dir", type=Path, default=ROOT / "firmware/sim_out/a7-network")
    args = parser.parse_args()
    a7 = args.a7.resolve()
    sd = args.sd.resolve() if args.sd is not None else None
    if sd is not None and not sd.is_file():
        parser.error(f"Missing MicroSD image: {sd}")
    app = ROOT / "firmware/.pio/build/a7_sim/firmware.bin"
    if not app.is_file():
        parser.error("Build the simulator firmware in firmware/ with python -m platformio run -e a7_sim")
    for name in ("sim/run.cjs", "sim/cpu.cjs", "rom.bin"):
        if not (a7 / name).is_file():
            parser.error(f"Missing A7 file: {name}")
    if not args.headless and not os.access(a7 / "bin/a7-display", os.X_OK):
        parser.error("Missing executable bin/a7-display. Use --headless to run with Node.js.")
    os.umask(0o077)
    state = args.state_dir.resolve()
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
    os.chdir(a7)
    os.execvpe(command[0], command, env)


if __name__ == "__main__":
    main()
