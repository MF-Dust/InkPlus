#!/usr/bin/env python3
"""Check chapter-group navigation on a stock A7 daily simulator with disposable state."""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time


# A7 maps GPIO0/3 down and up to stdin bytes. Confirm is a long right press.
KEYS = {"prev": (b"2", b"a", 0.23, "1"), "next": (b"3", b"b", 0.23, "2"),
        "confirm": (b"3", b"b", 1.56, "3")}


def body(state):
    header, size, pixels = (state / "screen.pbm").read_bytes().split(b"\n", 2)
    if (header, size, len(pixels)) != (b"P4", b"296 128", 4736):
        raise RuntimeError("Unexpected A7 frame")
    return pixels[:37 * 112]  # Exclude the 16 px status bar, including clock and progress.


def check(a7, root):
    books = root / "card/books"
    books.mkdir(parents=True)
    (books / "chapters.txt").write_text("".join(
        f"Chapter {n}\n" + ("MMMMMMMMMM\n" * 9 if n == 65 else "body\n")
        for n in range(1, 136)), encoding="ascii")
    state = root / "state"
    cmd = [sys.executable, "-B", Path(__file__).with_name("run_a7.py"), a7, "--headless",
           "--state-dir", state, "--sd-dir", books.parent]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL) as sim:
        expected = 0

        def press(key, settle=1.5):
            nonlocal expected
            down, up, duration, action = KEYS[key]
            sim.stdin.write(down)
            sim.stdin.flush()
            time.sleep(duration)
            sim.stdin.write(up)
            sim.stdin.flush()
            time.sleep(settle)
            expected += 1
            uart = (state / "uart.log").read_text(errors="replace")
            events = re.findall(r"action=(\d+) rightPin=(\d+)", uart)
            if len(events) != expected or events[-1] != (action, "3"):
                raise RuntimeError(f"A7 did not register {key} at step {expected}: {events[-1:]}")

        def change_group():
            press("confirm")  # Reader menu
            press("confirm")  # Table of contents
            press("prev")     # Wrap to Next Chapters, or go up one row to Previous Chapters.
            press("confirm", 2.5)
            press("confirm", 2.5)
            return body(state)

        try:
            deadline = time.monotonic() + 15
            while not (state / "screen.pbm").exists():
                if sim.poll() is not None or time.monotonic() >= deadline:
                    raise RuntimeError("A7 did not start; check tools/run_a7.py --headless and the a7_sim build")
                time.sleep(0.1)
            time.sleep(2.3)
            press("confirm")  # Files
            press("next")     # First SD partition
            for _ in range(3):  # Enter partition, books, then the file action sheet.
                press("confirm")
            press("confirm", 2.5)
            first = body(state)
            chapter65 = change_group()
            back = change_group()
            sim.stdin.write(b"q")
            sim.stdin.flush()
            if sim.wait(timeout=6) != 0:
                raise RuntimeError("A7 exited abnormally")
        finally:
            if sim.poll() is None:
                sim.kill()

    # Only Chapter 65 has four consecutive identical nonblank lines at the default 18 px pitch.
    marker = chapter65[37 * 18:37 * 36]
    if not any(marker) or marker * 4 not in chapter65 or marker in first:
        raise RuntimeError("Did not open the marked Chapter 65")
    if first != back:
        raise RuntimeError("Chapter 1 body changed after the return trip")
    uart = (state / "uart.log").read_text(errors="replace")
    if re.search(r"(?:overflow|failed|timeouts)=[1-9]", uart):
        raise RuntimeError("Queue overflow or panel failure during the A7 run")
    print(f"[A7] PASS: 1 -> 65 -> 1, {expected} keys, {len(first)} matching body bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("a7", type=Path, help="A7 daily directory containing sim/run.cjs and rom.bin")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="inkslip-toc-") as tmp:
        check(args.a7, Path(tmp))
