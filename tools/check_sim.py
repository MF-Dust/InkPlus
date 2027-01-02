#!/usr/bin/env python3
"""Dual-resolution (296x128 & 400x300) isomorphic native_sim regression gate for InkSlip v2."""

from __future__ import annotations

import base64
import json
import pathlib
import struct
import subprocess
import sys


def run_sim(exe: pathlib.Path, viewport: str, script: str, out_pbm: pathlib.Path,
            image: pathlib.Path | None = None, rss: pathlib.Path | None = None,
            inkapp: pathlib.Path | None = None, asset: pathlib.Path | None = None) -> dict:
    cmd = [str(exe), "--viewport", viewport, "--out", str(out_pbm)]
    if script:
        cmd.extend(["--script", script])
    if inkapp:
        cmd.extend(["--inkapp", str(inkapp)])
    if asset:
        cmd.extend(["--inkapp-asset", str(asset)])
    if rss:
        cmd.extend(["--rss", str(rss)])
    if image:
        cmd.extend(["--bmp" if image.suffix == ".bmp" else "--jpeg", str(image)])
    res = subprocess.run(cmd, capture_output=True, text=True, check=True)
    line = res.stdout.strip().splitlines()[-1]
    data = json.loads(line)

    # Validate PBM P4 header & exact payload length
    raw = out_pbm.read_bytes()
    header_end = raw.find(b"\n", raw.find(b"\n") + 1) + 1
    header = raw[:header_end].decode("ascii")
    w_s, h_s = viewport.split("x")
    w, h = int(w_s), int(h_s)
    expected_hdr = f"P4\n{w} {h}\n"
    assert header == expected_hdr, f"Bad PBM header {header!r}, expected {expected_hdr!r}"
    expected_bytes = ((w + 7) // 8) * h
    actual_bytes = len(raw) - header_end
    assert actual_bytes == expected_bytes, f"Bad PBM payload {actual_bytes} != {expected_bytes}"
    return data


def rss_cache() -> bytes:
    """URL-prefixed A7RSS1 sample with a real page boundary and a short second article."""
    bodies = [
        ("A slower morning", "".join(
            f"{i:02d}  A small reading desk by the window. The first light reaches the books.\n"
            for i in range(1, 36))),
        ("After the rain", "A clear road and a quiet sky.\n"),
        ("Weekend reading", "Notes from the library.\n"),
    ]
    rows = b""
    text = b""
    for title, body in bodies:
        offset = 80 * (len(bodies) + 1) + len(text)
        article = f"{title}\n12-25\n\n{body}".encode()
        rows += f"{offset:06} {len(article):05} 12-25 {title:60}\n".encode()
        text += article
    size = 80 + len(rows) + len(text)
    return (b"https://example.invalid/feed\0" +
            f"A7RSS1 {len(bodies):02} {size:06} {'InkSlip Daily':62}\n".encode() + rows + text)


def verify_viewport(exe: pathlib.Path, viewport: str, out_dir: pathlib.Path) -> None:
    w, h = (int(x) for x in viewport.split("x"))

    # 1. Cold boot on Launcher -> kFullClean (3) with crisp rendered tiles
    boot = run_sim(exe, viewport, "", out_dir / f"launcher_{viewport}.pbm")
    assert boot["viewport"] == viewport
    assert boot["activeApp"] == 0, f"Expected Launcher (0), got {boot}"
    assert boot["lastMode"] == 3, f"Expected kFullClean (3) on boot, got {boot}"
    assert boot["inkPixels"] > 200, f"Launcher appears blank: {boot}"
    assert boot["flipped"] is False, f"Expected flipped=False on boot, got {boot}"

    # 2. Single focus step on Launcher -> kPartialRect (1) with 8px-aligned local damage < full area
    focus = run_sim(exe, viewport, "next", out_dir / f"launcher_next_{viewport}.pbm")
    assert focus["activeApp"] == 0
    assert focus["lastMode"] == 1, f"Expected local kPartialRect (1) on focus move, got {focus}"
    dx, dy, dw, dh = focus["lastDirty"]
    assert dx % 8 == 0 and dy % 8 == 0, f"Dirty rect not 8px aligned: {focus['lastDirty']}"
    assert dw * dh < w * h, f"Focus move damaged full screen instead of local tiles: {focus}"
    assert focus["frameHash"] != boot["frameHash"], "Focus move produced identical frame!"

    # Both focus and wrap moves should only alter two thin marks, with no label shifts.
    def verify_focus(before: pathlib.Path, route: str, horizontal: bool, name: str) -> None:
        output = out_dir / f"{name}_focus_{viewport}.pbm"
        moved = run_sim(exe, viewport, route, output)
        assert moved["lastMode"] == 1, moved
        _, _, width, height = moved["lastDirty"]
        assert (height if horizontal else width) <= 16, moved
        f0 = before.read_bytes().split(b"\n", 2)[2]
        f1 = output.read_bytes().split(b"\n", 2)[2]
        changed = sum(bin(a ^ b).count("1") for a, b in zip(f0, f1))
        assert 0 < changed <= (136 if horizontal else 96), (name, changed)

    verify_focus(out_dir / f"launcher_{viewport}.pbm", "next", True, "launcher_mark")
    files = out_dir / f"files_{viewport}.pbm"
    run_sim(exe, viewport, "confirm", files)
    verify_focus(files, "confirm,next", False, "files")
    detail = out_dir / f"settings_reading_{viewport}.pbm"
    run_sim(exe, viewport, "app:settings,confirm", detail)
    verify_focus(detail, "app:settings,confirm,next", False, "reading_options")

    # 3. Files (Simple root) -> Internal Storage -> /books -> ActionSheet on welcome.txt -> Open -> Reader
    open_reader = "confirm,confirm,confirm,confirm,confirm"
    reader_p1 = run_sim(exe, viewport, open_reader, out_dir / f"reader_{viewport}.pbm")
    assert reader_p1["activeApp"] == 1, f"Expected Reader (1), got {reader_p1}"
    assert reader_p1["inkPixels"] > 150, f"Reader page appears blank: {reader_p1}"

    # The final row of Files opens RSS without changing the original file order.
    cache = out_dir / "sample.rss"
    cache.write_bytes(rss_cache())
    route = "confirm,prev,confirm"
    def rss_frame(name: str, actions: str, cached: bool = True) -> bytes:
        output = out_dir / f"rss_{name}_{viewport}.pbm"
        result = run_sim(exe, viewport, route + actions, output, rss=cache if cached else None)
        assert result["activeApp"] == 7 and result["inkPixels"] > 150, result
        return output.read_bytes()

    empty = rss_frame("empty", "", False)
    feeds = rss_frame("feeds", "")
    listing = rss_frame("list", ",confirm")
    first = rss_frame("article", ",confirm,confirm")
    second = rss_frame("second", ",confirm,confirm,next")
    assert len({empty, feeds, listing, first, second}) == 5
    assert first == rss_frame("previous", ",confirm,confirm,next,prev")
    assert listing == rss_frame("return", ",confirm,confirm,next,back")
    assert feeds == rss_frame("return_feeds", ",confirm,confirm,next,back,back")

    # 3b. Reader menu overlay (summary and six text actions) renders distinct pixels on top of Reader
    # Compare the dismissal with the same completed index. The first frame
    # may still show P.1 before the total becomes available.
    indexed = run_sim(exe, viewport, open_reader + ",wait", out_dir / f"indexed_{viewport}.pbm")
    assert indexed["activeApp"] == 1 and indexed["inkPixels"] > 150
    if viewport == "296x128":
        assert indexed["frameHash"] != reader_p1["frameHash"], "Page total never appeared"
        body = (128 - 16) * 37
        first_pixels = (out_dir / f"reader_{viewport}.pbm").read_bytes().split(b"\n", 2)[2]
        indexed_pixels = (out_dir / f"indexed_{viewport}.pbm").read_bytes().split(b"\n", 2)[2]
        assert first_pixels[:body] == indexed_pixels[:body], "Indexing changed the visible text"
    reader_menu = run_sim(exe, viewport, open_reader + ",confirm", out_dir / f"reader_menu_{viewport}.pbm")
    assert reader_menu["activeApp"] == 1, f"Expected Reader (1) under menu overlay, got {reader_menu}"
    assert reader_menu["frameHash"] != reader_p1["frameHash"], "Reader menu overlay did not change frame!"

    verify_focus(out_dir / f"reader_menu_{viewport}.pbm",
                 "confirm,confirm,confirm,confirm,confirm,confirm,prev", True, "reader_menu")
    closed = run_sim(exe, viewport, "confirm,confirm,confirm,confirm,confirm,confirm,back",
                     out_dir / f"reader_closed_{viewport}.pbm")
    assert closed["frameHash"] == indexed["frameHash"], "Menu dismissal left stale pixels"
    assert (out_dir / f"reader_closed_{viewport}.pbm").read_bytes() == (out_dir / f"indexed_{viewport}.pbm").read_bytes()

    # Run the shipped file through the read-only simulated SD mount and the real action sheet.
    examples = pathlib.Path(__file__).resolve().parents[1] / "examples"
    program = examples / "counter.inkapp"
    card = "confirm,next,next,confirm"
    launch = card + ",confirm,confirm"

    def program_frame(script: str, name: str, asset: pathlib.Path | None = None) -> bytes:
        path = out_dir / f"{program.stem}_{name}_{viewport}.pbm"
        state = run_sim(exe, viewport, script, path, inkapp=program, asset=asset)
        assert state["activeApp"] == 2, state
        return path.read_bytes()

    listing = program_frame(card, "files")
    zero = program_frame(launch, "zero")
    one = program_frame(launch + ",next", "one")
    assert len({listing, zero, one}) == 3, "Counter did not respond to Next"
    assert program_frame(launch + ",next,confirm", "reset") == zero
    assert program_frame(launch + ",back", "back") == listing
    assert program_frame(launch + ",next" * 11, "exit") == listing

    program = examples / "inkapp-v2" / "score.inkapp"
    score = program_frame(launch, "score")
    point = program_frame(launch + ",next", "point")
    won = program_frame(launch + ",next" * 3, "won")
    assert len({listing, score, point, won}) == 4, "INKAPP 2 did not start, score and switch page"
    assert program_frame(launch + ",next" * 3 + ",prev", "locked") == won
    assert program_frame(launch + ",next" * 3 + ",confirm", "restart") == score
    assert program_frame(launch + ",back", "return") == listing

    program = examples / "inkapp-v2" / "pomodoro.inkapp"
    prompt = program_frame(launch, "prompt")
    assert program_frame(launch + ",confirm", "declined") == listing
    assert program_frame(launch + ",back", "cancel") == listing
    allow = launch + ",next,confirm"
    ready = program_frame(allow, "ready")
    running = program_frame(allow + ",next", "running")
    paused = program_frame(allow + ",next,prev", "paused")
    assert len({listing, prompt, ready, running, paused}) == 5, "Pomodoro state did not change"
    assert program_frame(allow + ",next,prev,next", "resume") == running
    assert program_frame(allow + ",next,confirm", "reset") == ready
    assert program_frame(allow + ",next,back", "exit") == listing
    assert program_frame(allow + ",next,back,confirm,confirm", "reopen") == prompt

    program = examples / "inkapp-v2" / "greeting.inkapp"
    asset = program.with_suffix(".assets") / "note.txt"
    # Directories sort first, so move past demo.assets before launching.
    selected = card + ",next"
    prompt = selected + ",confirm,confirm"
    assert program_frame(prompt + ",confirm", "deny", asset) == program_frame(selected, "list", asset)
    read = prompt + ",next,confirm,wait,wait,wait"
    greeting = program_frame(read, "read", asset)
    alternate = out_dir / "note.txt"
    alternate.write_bytes(b"Z" * asset.stat().st_size)
    assert greeting != program_frame(read, "changed", alternate), "Same-size file content did not reach the page"
    assert program_frame(read + ",back", "back", asset) == program_frame(selected, "returned", asset)

    program = examples / "inkapp-v2" / "weather.inkapp"
    asset = program.with_suffix(".assets") / "weather.json"
    assert program_frame(prompt + ",confirm", "deny", asset) == program_frame(selected, "list", asset)
    weather = program_frame(read, "read", asset)
    alternate = out_dir / asset.name
    for index in (0, 1):
        data = json.loads(asset.read_bytes())
        data['days'][index]['temp'] += 1
        alternate.write_text(json.dumps(data, separators=(',', ':')), encoding='utf-8')
        changed = program_frame(read, f"day{index}", alternate) != weather
        assert changed == (index == 0), "json.get must display only days[0].temp"
    assert program_frame(read + ",back", "back", asset) == program_frame(selected, "returned", asset)

    program = examples / "inkapp-v2" / "save.inkapp"
    grant = ",next,confirm"
    assert program_frame(launch + ",confirm", "deny-read") == listing
    assert program_frame(launch + grant + ",confirm", "deny-write") == listing
    loaded = launch + grant * 2 + ",wait" * 4
    empty = program_frame(loaded, "empty")
    saved = loaded + ",confirm" + ",wait" * 40
    result = program_frame(saved, "saved")
    reopen = saved + ",back,confirm,confirm"
    assert program_frame(reopen, "reauthorize") == program_frame(launch, "prompt")
    restored = program_frame(reopen + grant * 2 + ",wait" * 40, "restored")
    assert result != empty and restored == result, "Private save did not survive closing the app"

    program = examples / "inkapp-v2" / "notes.inkapp"
    assert program_frame(launch + grant + ",confirm", "deny-write") == listing
    blank = program_frame(loaded, "blank")
    written = program_frame(saved, "written")
    assert program_frame(reopen, "reauthorize") == program_frame(launch, "prompt")
    reread = reopen + grant * 2 + ",wait" * 90
    restored = program_frame(reread, "reread")
    assert len({blank, written, restored, listing}) == 4, "2.2 save/reopen did not progress"
    assert program_frame(reread + ",wait", "stable") == restored

    program = examples / "inkapp-v2" / "online-weather.inkapp"
    offline = program_frame(loaded, "offline")
    assert program_frame(loaded + ",confirm", "no-network") != offline
    assert program_frame(loaded + ",back", "exit") == listing

    # 3c. Load a 200x100 bottom-up 24-bit BMP through Files. Check the
    # actual centered pixels so a blank frame or a loading screen cannot pass.
    bmp = out_dir / "preview.bmp"
    pixels = (b"\xff" * 300 + b"\x00" * 300) * 50 + (b"\x00" * 300 + b"\xff" * 300) * 50
    header = struct.pack("<2sIII", b"BM", 54 + len(pixels), 0, 54)
    dib = struct.pack("<IiiHHIIiiII", 40, 200, 100, 1, 24, 0, len(pixels), 0, 0, 0, 0)
    bmp.write_bytes(header + dib + pixels)
    preview = out_dir / f"preview_{viewport}.pbm"
    result = run_sim(exe, viewport, "confirm,confirm,confirm,confirm,confirm,wait", preview, bmp)
    assert result["activeApp"] == 2, f"BMP did not stay in Files: {result}"
    raster = preview.read_bytes().split(b"\n", 2)[2]
    top = 22 if h >= 200 else 18
    for y in range(top, h):
        for x in range(w):
            dx, dy = x - w // 2, y - (top + h) // 2
            expected = -100 <= dx < 100 and -50 <= dy < 50 and (dx < 0) == (dy < 0)
            ink = raster[y * ((w + 7) // 8) + x // 8] & (128 >> (x % 8))
            assert bool(ink) == expected, f"Unexpected BMP pixel at {x},{y} in {viewport}"
    recent = out_dir / f"recent_image_{viewport}.pbm"
    run_sim(exe, viewport,
            "confirm,confirm,confirm,confirm,confirm,wait,home,confirm,prev,prev,confirm,wait",
            recent, bmp)
    assert recent.read_bytes() == preview.read_bytes(), f"Recent Image redraw mismatch in {viewport}"

    # 3d. Grayscale baseline JPEG with black upper-left and lower-right
    # quadrants. Encoded once with Pillow (quality=95, optimize=True), so
    # the regression gate itself needs only Python's standard library.
    jpeg = out_dir / "preview.jpg"
    jpeg.write_bytes(base64.b64decode(
        "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAIBAQEBAQIBAQECAgICAgQDAgICAgUEBAMEBgUGBgYFBgYGBwkIBgcJ"
        "BwYGCAsICQoKCgoKBggLDAsKDAkKCgr/wAALCADAAYABAREA/8QAFQABAQAAAAAAAAAAAAAAAAAAAAr/xAAUEAEA"
        "AAAAAAAAAAAAAAAAAAAA/9oACAEBAAA/AJ/wAAAAAAAX+AAAAAAAAgDAAAAAAABf4AAAAAAACAMAAAAAAAF/gAAA"
        "AAAAIAwAAAAAAAX+AAAAAAAAgDAAAAAAABf4AAAAAAACAMAAAAAAAF/gAAAAAAAIAwAAAAAAAX+AAAAAAAAgDAAA"
        "AAAABf4AAAAAAACAMAAAAAAAF/gAAAAAAAIAwAAAAAAAX+AAAAAAAAgDAAAAAAABf4AAAAAAACAMAAAAAAAF/gAA"
        "AAAAAAAAAAAAAIAwAAAAAAAX+AAAAAAAAgDAAAAAAABf4AAAAAAACAMAAAAAAAF/gAAAAAAAIAwAAAAAAAX+AAAA"
        "AAAAgDAAAAAAABf4AAAAAAACAMAAAAAAAF/gAAAAAAAIAwAAAAAAAX+AAAAAAAAgDAAAAAAABf4AAAAAAACAMAAA"
        "AAAAF/gAAAAAAAIAwAAAAAAAX+AAAAAAAAgDAAAAAAABf4AAAAAAACAMAAAAAAAH/9k="
    ))
    preview = out_dir / f"jpeg_{viewport}.pbm"
    result = run_sim(exe, viewport, "confirm,confirm,confirm,confirm,confirm,wait", preview, jpeg)
    assert result["activeApp"] == 2, f"JPEG did not stay in Files: {result}"
    raster = preview.read_bytes().split(b"\n", 2)[2]
    half_height = min(96, (h - top) // 2)
    half_width = half_height * 2
    for y in range(top, h):
        for x in range(w):
            dx, dy = x - w // 2, y - (top + h) // 2
            expected = (-half_width <= dx < half_width and -half_height <= dy < half_height
                        and (dx < 0) == (dy < 0))
            ink = raster[y * ((w + 7) // 8) + x // 8] & (128 >> (x % 8))
            assert bool(ink) == expected, f"Unexpected JPEG pixel at {x},{y} in {viewport}"

    # 4. Utility apps (Clock, Weather, Transfer, Settings) render distinct valid frames
    seen_hashes = {boot["frameHash"], reader_p1["frameHash"]}
    for app_cmd, expected_id in (
        ("app:clock", 3),
        ("app:weather", 4),
        ("app:transfer", 5),
        ("app:settings", 6),
    ):
        st = run_sim(exe, viewport, app_cmd, out_dir / f"{app_cmd.split(':')[1]}_{viewport}.pbm")
        assert st["activeApp"] == expected_id, f"{app_cmd}: {st}"
        assert st["inkPixels"] > 150, f"{app_cmd} appears blank: {st}"
        assert st["frameHash"] not in seen_hashes, f"{app_cmd} duplicate frame hash!"
        seen_hashes.add(st["frameHash"])

    # Exercise the real time settings group, then both directions of the in-place switch.
    minimal_script = "app:settings,next,next,confirm,next,next,next,confirm,home,app:clock"
    plain_path = out_dir / f"clock_minimal_{viewport}.pbm"
    plain = run_sim(exe, viewport, minimal_script, plain_path)
    assert plain["activeApp"] == 3 and plain["frameHash"] not in seen_hashes, plain
    returned = run_sim(exe, viewport, minimal_script + ",confirm,confirm",
                       out_dir / f"clock_return_{viewport}.pbm")
    assert returned["activeApp"] == 3 and returned["frameHash"] == plain["frameHash"], returned
    standard = (out_dir / f"clock_{viewport}.pbm").read_bytes().split(b"\n", 2)[2]
    plain_pixels = plain_path.read_bytes().split(b"\n", 2)[2]
    stride = (w + 7) // 8
    assert standard[:top * stride] == plain_pixels[:top * stride], "Clock SystemBar changed with layout"
    # The left key must produce the same frames as switching through Settings.
    for script, expected in (("app:clock,prev", plain_pixels), ("app:clock,prev,prev", standard)):
        toggled = out_dir / f"clock_toggle_{viewport}.pbm"
        state = run_sim(exe, viewport, script, toggled)
        assert state["activeApp"] == 3 and toggled.read_bytes().split(b"\n", 2)[2] == expected, state

    # Neither clock layout has vertical dividers.
    bottom = h - (32 if h >= 200 else 18)
    inset = 16 if h >= 200 else 4
    for pixels in (standard, plain_pixels):
        columns = sum(all(pixels[y * stride + x // 8] & (128 >> (x % 8))
                          for y in range(top + inset, bottom - inset)) for x in range(w))
        assert columns == 0, f"Unexpected clock dividers in {viewport}: {columns} != 0"

    weather = (out_dir / f"weather_{viewport}.pbm").read_bytes()
    back_to_weather = out_dir / f"weather_return_{viewport}.pbm"
    switch = run_sim(exe, viewport, "app:clock,confirm,confirm,confirm", back_to_weather)
    assert switch["activeApp"] == 4 and back_to_weather.read_bytes() == weather, switch
    raster = weather.split(b"\n", 2)[2]

    def ink(x: int, y: int) -> bool:
        return bool(raster[y * stride + x // 8] & (128 >> (x % 8)))

    # Swiss Grid weather (Scheme B): vertical split between current card & right forecast panel,
    # 3 non-blank forecast rows, and horizontal divider above the indoor strip.
    large = h >= 200
    margin = 10 if large else 6
    left_w = 140 if large else 100
    div_gap = 5 if large else 3
    div_x = margin + left_w + div_gap
    div_inset = 8 if large else 3
    assert all(ink(div_x, y) for y in range(top + div_inset, h - div_inset)), f"Missing weather vertical divider in {viewport}"
    right_x = div_x + 1 + div_gap
    indoor_h = 56 if large else 20
    indoor_y = h - indoor_h
    assert all(ink(x, indoor_y) for x in range(right_x, w - margin)), f"Missing weather indoor divider in {viewport}"
    forecast_h = indoor_y - top
    for i in range(3):
        y0 = top + i * forecast_h // 3
        y1 = top + (i + 1) * forecast_h // 3
        assert any(ink(x, y) for y in range(y0 + 1, y1 - 1) for x in range(right_x, w - margin)), f"Blank forecast row {i}"

    # 5. Settings subpages: Hardware Info and Software Info replace old Device Info dialog
    settings_root = run_sim(exe, viewport, "app:settings", out_dir / f"settings_root_{viewport}.pbm")
    for page_cmd, name in (("settings:hw", "hw_info"), ("settings:sw", "sw_info")):
        st = run_sim(exe, viewport, page_cmd, out_dir / f"{name}_{viewport}.pbm")
        assert st["activeApp"] == 6, f"{page_cmd}: expected Settings (6), got {st}"
        assert st["inkPixels"] > 150, f"{page_cmd} appears blank: {st}"
        assert st["frameHash"] not in seen_hashes, f"{page_cmd} duplicate frame hash!"
        assert st["frameHash"] != settings_root["frameHash"], f"{page_cmd} did not render a subpage"
        seen_hashes.add(st["frameHash"])

    # 5b. Global 180° flip toggle (Settings -> Display -> Flip 180°) triggers full clean
    flip_route = "app:settings,next,confirm,next,next,confirm"
    flipped_on = run_sim(exe, viewport, flip_route, out_dir / f"flip_on_{viewport}.pbm")
    assert flipped_on["activeApp"] == 6, f"Flip on: expected Settings (6), got {flipped_on}"
    assert flipped_on["flipped"] is True, f"Expected flipped=True after toggle, got {flipped_on}"
    assert flipped_on["lastMode"] == 3, f"Expected kFullClean (3) on flip on, got {flipped_on}"
    assert flipped_on["inkPixels"] > 200, f"Flipped frame appears blank: {flipped_on}"

    flipped_off = run_sim(exe, viewport, flip_route + ",confirm", out_dir / f"flip_off_{viewport}.pbm")
    assert flipped_off["activeApp"] == 6, f"Flip off: expected Settings (6), got {flipped_off}"
    assert flipped_off["flipped"] is False, f"Expected flipped=False after second toggle, got {flipped_off}"
    assert flipped_off["lastMode"] == 3, f"Expected kFullClean (3) on flip off, got {flipped_off}"

    # 5c. On-board Diagnostics page (Settings -> System -> Diagnostics)
    diag_route = "app:settings,next,next,next,next,confirm" + ",next" * 13 + ",confirm"
    diag = run_sim(exe, viewport, diag_route, out_dir / f"diagnostics_{viewport}.pbm")
    assert diag["activeApp"] == 6, f"Diagnostics: expected Settings (6), got {diag}"
    assert diag["inkPixels"] > 200, f"Diagnostics appears blank: {diag}"

    diag_next = run_sim(exe, viewport, diag_route + ",next", out_dir / f"diagnostics_next_{viewport}.pbm")
    assert diag_next["activeApp"] == 6, f"Diagnostics next: expected Settings (6), got {diag_next}"
    assert diag_next["lastMode"] == 1, f"Expected kPartialRect (1) on Diagnostics scroll, got {diag_next}"
    assert diag_next["lastDirty"][2] <= 16, f"Expected local focus damage (dw <= 16), got {diag_next}"
    assert diag_next["frameHash"] != diag["frameHash"], "Diagnostics scroll did not change frame!"

    diag_reprobe = run_sim(exe, viewport, diag_route + ",next,confirm", out_dir / f"diagnostics_reprobe_{viewport}.pbm")
    assert diag_reprobe["activeApp"] == 6, f"Diagnostics re-probe: expected Settings (6), got {diag_reprobe}"
    assert diag_reprobe["inkPixels"] > 200, f"Diagnostics re-probe appears blank: {diag_reprobe}"

    diag_back = run_sim(exe, viewport, diag_route + ",next,confirm,back", out_dir / f"diagnostics_back_{viewport}.pbm")
    assert diag_back["activeApp"] == 6, f"Diagnostics back: expected Settings (6), got {diag_back}"
    assert diag_back["frameHash"] != diag_reprobe["frameHash"], "Diagnostics back did not return to System group!"
    assert diag_back["frameHash"] != diag["frameHash"], "Diagnostics back produced identical frame to Diagnostics!"

    print(f"[SIM] {viewport}: OK (8 screens + SD counter, scoreboard, Pomodoro, package reads, JSON weather, offline GET fallback and multipart saves + offline RSS + both clocks + weather layout and return + hw/sw info, flip 180, and diagnostics pages + BMP/JPEG pixels + local partial dirty rect verified)")


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: python tools/check_sim.py <path/to/native_sim/program>", file=sys.stderr)
        return 2
    exe = pathlib.Path(sys.argv[1]).resolve()
    if not exe.is_file():
        print(f"[SIM] Simulator binary not found: {exe}", file=sys.stderr)
        return 1

    out_dir = exe.parent / "sim_checks"
    out_dir.mkdir(parents=True, exist_ok=True)

    verify_viewport(exe, "296x128", out_dir)
    verify_viewport(exe, "400x300", out_dir)

    # Also write default preview artifact at firmware/sim_preview.pbm for CI upload
    preview = pathlib.Path(__file__).resolve().parent.parent / "firmware" / "sim_preview.pbm"
    run_sim(exe, "296x128", "", preview)
    print(f"[SIM] All dual-resolution checks passed! Preview saved to {preview.name}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
