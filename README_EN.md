<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/banner-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/images/banner-light.svg">
  <img alt="InkPlus — E-Ink Reader Firmware &amp; MicroSD App Ecosystem" src="docs/images/banner-light.svg" width="100%">
</picture>

<p>
  <a href="README.md">简体中文</a> · <strong>English</strong>
</p>

<p>
  <a href="https://github.com/MF-Dust/InkPlus/actions/workflows/ci.yml"><img src="https://github.com/MF-Dust/InkPlus/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-205b49.svg" alt="MIT License"></a>
  <img src="https://img.shields.io/badge/Platforms-ESP8266%20%7C%20ESP32%20%7C%20C3%20%7C%20S3-233831.svg" alt="Platforms">
  <img src="https://img.shields.io/badge/Core-C%2B%2B17%20Zero--Heap-154835.svg" alt="C++17 Zero-Heap">
  <a href="https://github.com/MF-Dust/InkRelay"><img src="https://img.shields.io/badge/Companion-InkRelay%20(Rust%2FWasm)-2b5f86.svg" alt="InkRelay"></a>
  <a href="https://github.com/gytxtx/InkSlip"><img src="https://img.shields.io/badge/Upstream-InkSlip%20v2-55655b.svg" alt="Based on InkSlip v2"></a>
</p>

<p>
  An open-source E-Ink reader firmware and MicroSD mini-app ecosystem targeting the 2.9″ GDEM029A01 (ESP8266 + IL3820) reader and the ESP32 family.<br>
  <strong>InkPlus</strong> evolved from <a href="https://github.com/gytxtx/InkSlip">gytxtx/InkSlip</a> v2 on top of the same pure C++17 zero-heap core, adding a ROM-embedded full-GB2312 font, dual Sarasa/Fusion system fonts, the INKAPP 2.2 mini-app host, on-demand RSS via InkRelay, a redesigned offline dual-viewport Web Console, and LX106 simulator regression gates.
</p>

<p>
  <a href="#highlights">Highlights</a> ·
  <a href="#screenshots">Screenshots</a> ·
  <a href="#evolution-vs-upstream-inkslip-v2">vs Upstream</a> ·
  <a href="#architecture">Architecture</a> ·
  <a href="#quick-start">Quick Start</a> ·
  <a href="#targets--status">Targets &amp; Status</a> ·
  <a href="#documentation">Docs</a>
</p>

</div>

> **Compatibility Note**: Runtime identifiers such as the `InkSlip-AP` hotspot SSID and `/InkSlip/data/` save directory remain unchanged for backward compatibility. **Active development**: v2 configuration, storage layout, and HTTP APIs are incompatible with v0.1—always perform a dual-read full-flash backup before upgrading existing hardware. Regular firmware flashes do not replace the filesystem resource image.

---

## Highlights

- **Out-of-the-Box CJK Reading & Dual Fonts**
  - Embeds a **9,048-glyph 12px standard Chinese font** (GB2312 + extras + ASCII + UI strings) directly in ROM via column-deduplicated compression (**119,576 B PROGMEM / 0 B static RAM**)—full reading works without a MicroSD card or LittleFS resource image.
  - Offers a **Sarasa Gothic SC 16px + Fusion Pixel 12px** dual-font factory bundle and staged safe upgrade flow on `esp8266_net` (12px default for `≤ 14 px` & UI, 16px default for `≥ 16 px` body text).
  - Background full-book indexing with `PageIndex` window reuse, cross-group TOC auto-follow, `BookState v5` reset/power-loss resume safety, global 180° display flip with portrait standby support, BMP/JPEG preview, and BMP standby wallpaper fallback.
- **On-Demand RSS & [InkRelay](https://github.com/MF-Dust/InkRelay)**
  - Manage up to 8 feeds on the device with idle boot-time sequential refresh; supports the standalone Rust/Wasm Cloudflare Worker relay **[InkRelay](https://github.com/MF-Dust/InkRelay)** as well as legacy `A7RSS1` relays.
  - `A7RSS2` fetches up to 20 titles first and downloads article bodies on demand by ID, with two offline article slots per feed.
- **INKAPP 1 / 2 / 2.2 Mini-App Host**
  - Run `.inkapp` utilities directly from MicroSD (counter, scoreboard, Pomodoro timer, local/online weather, chunked notes).
  - Per-launch permission prompts for foreground timers (with optional 30-min sleep inhibition), read-only `.assets` bundles, centralized/chunked MicroSD saves, JSON field extraction (`json.get`), and single-origin HTTP/HTTPS GET on `esp8266_net` / `native_sim_net`.
  - Ships with offline validator (`tools/check_inkapp.py`), packager (`tools/pack_inkapp.py`), and TypeScript SDK (`sdk/inkapp/`).
- **Offline Dual-Viewport Web Console & Sync**
  - Self-contained single-file SPA (`vite-plugin-singlefile`, **< 60 KB gzip**), usable offline in AP mode with responsive desktop top-bar and mobile bottom-bar layouts.
  - Exposes **34 HTTP APIs**, shared device/web Wi-Fi selection, streaming Xiaomi Weather lookup & city search, MemoSlip, 1-bit wallpaper upload, and live framebuffer snapshots.
- **ESP8266 Resource Discipline & Simulation**
  - Pure C++17 zero-heap core in `firmware/lib/`, strict Flash/RAM budget gates, `SdFat` table relocation to `.irom0.text`, exception unwind frame reclamation, and pooled `ConfigFieldMeta`/weather code tables.
  - Auxiliary key repeat with `ActionBacklog` throttling, an on-board Hardware Diagnostics page (RTC status/registers, SHT30, ADC, SD, panel BUSY, dropped events, stack watermark), dual-viewport `native_sim`, and A7 LX106 simulator regression with isolated MicroSD images.

---

## Screenshots

### E-Ink Device UI (296×128, crisp 2× nearest-neighbor scale)

![InkPlus 296x128 9-screen UI showcase](docs/images/showcase-device.png)

<details>
<summary>Show all 12 raw 1-bit PNG captures (includes RSS article, INKAPP 2.1 JSON weather, portrait reader)</summary>

| Launcher | Reader | Reader Menu | Clock |
| :---: | :---: | :---: | :---: |
| ![Launcher](docs/images/launcher_296x128.png) | ![Reader](docs/images/reader_296x128.png) | ![Reader Menu](docs/images/reader_menu_296x128.png) | ![Clock](docs/images/clock_296x128.png) |

| Weather | Transfer Mode | RSS Article List | RSS Offline Body |
| :---: | :---: | :---: | :---: |
| ![Weather](docs/images/weather_296x128.png) | ![Transfer Mode](docs/images/transfer_296x128.png) | ![RSS List](docs/images/rss_list_296x128.png) | ![RSS Article](docs/images/rss_article_296x128.png) |

| INKAPP Pomodoro | INKAPP 2.1 JSON Weather | Hardware Diagnostics | Portrait Reader (128×296) |
| :---: | :---: | :---: | :---: |
| ![INKAPP Pomodoro](docs/images/inkapp_pomodoro_296x128.png) | ![INKAPP Weather](docs/images/inkapp_weather_296x128.png) | ![Diagnostics](docs/images/diagnostics_296x128.png) | ![Portrait Reader](docs/images/reader_portrait_296x128.png) |

</details>

### Offline Web & Mobile Console

![InkPlus offline dual-viewport Web Console](docs/images/showcase-console.png)

> All previews use simulator output and demo data. Runtime UI headers and hotspot names (`InkSlip-AP`) keep upstream identifiers for compatibility.

---

## Evolution vs Upstream InkSlip v2

InkPlus is **84 commits** (360 files changed) ahead of upstream [`gytxtx/InkSlip`](https://github.com/gytxtx/InkSlip) `v2`:

| Area | Upstream InkSlip v2 (baseline) | InkPlus (current) |
| --- | --- | --- |
| **Fonts & Reading** | ~14 KB UI-only emergency font; CJK requires external `.rfnt` | **9,048-glyph full GB2312 12px font in ROM** (119.6 KB PROGMEM / 0 B static RAM); optional **Sarasa 16px + Fusion 12px** dual-font bundle with staged safe upgrade |
| **Long-Book Indexing** | Basic pagination & progress save | Background full-book indexing, `PageIndex` window reuse, reduced re-reads, cross-group TOC auto-follow, `BookState v5` reset/power-loss protection |
| **Content Extensions** | Local TXT reading | **On-demand RSS** (`A7RSS2` index/body split, 2 offline slots/feed, boot refresh), **BMP / JPEG viewer**, Recent Image shortcut, BMP wallpaper fallback |
| **Mini-App Ecosystem** | None | **INKAPP 1 / 2 / 2.2** interpreter & host, per-launch permissions, foreground timer & 30-min no-sleep, `.assets` reads, centralized/chunked saves, JSON extraction, optional single-origin HTTP/HTTPS GET, TS SDK & packager |
| **UI & Web Console** | Baseline UI & 30 HTTP APIs | Minimalist dual-viewport console, Swiss-grid weather dashboard, larger clock digits, minimized partial-refresh rects, **34 HTTP APIs**, shared Wi-Fi picker & Xiaomi Weather search |
| **Hardware & Diagnostics** | Basic settings & info dialog | Global **180° flip** & portrait standby, key repeat with `ActionBacklog` throttling, RTC STOP+START retry fallback, **on-board Hardware Diagnostics page** |
| **Size & Simulation** | `native_sim` & unit tests | Exception unwind reclamation, `SdFat` tables moved to `.irom0.text`, column-deduped fonts, **dual A7 Flash ID support & reserved-area verification**, A7 LX106 sim with isolated SD images |

---

## Architecture

```mermaid
flowchart LR
  subgraph Device["InkPlus Firmware (C++17 Zero-Heap)"]
    Core["AppRuntime / Compositor\nReader · Clock · Weather · Settings"]
    Host["INKAPP 1 / 2 / 2.2 Host\nPermissions · Timer · Sandbox"]
    Net["Networking & Transfer\n34 HTTP APIs · Wi-Fi Picker"]
  end

  SD["MicroSD Storage\n/books · /fonts · Images · .inkapp"]
  Console["Offline Web / Mobile Console\nSingle-file SPA (< 60 KB gzip)"]
  Relay["InkRelay Companion\nRust / Wasm Worker (A7RSS2)"]
  Sim["Desktop Simulator & Tools\nnative_sim · A7 LX106 · SDK"]

  SD -->|"Read-only browse / run"| Core
  SD -->|"Read-only .assets / saves"| Host
  Console <-->|"AP / STA pairing & control"| Net
  Net <-->|"GET /rss (A7RSS2)"| Relay
  Relay -->|"Public RSS / Atom"| Web["Upstream Feeds"]
  Sim -.->|"Same core regression"| Core
```

---

## Quick Start

Run the exact same `AppRuntime` on your computer without hardware. Requires Python 3, a C++17 `g++` (PowerShell 7 + MinGW-w64 recommended on Windows), and network access for PlatformIO toolchains:

```sh
python -m pip install platformio pillow
cd firmware
python -m platformio run -e native_sim
```

From `firmware/`, run (use `.pio/build/native_sim/program.exe` on Windows):

```sh
# 1. Open the built-in sample book
./.pio/build/native_sim/program --viewport 296x128 --script "confirm,confirm,confirm,confirm,confirm" --out reader.pbm

# 2. Launch the INKAPP 2 Pomodoro mini-app (grants 30-min no-sleep and starts)
./.pio/build/native_sim/program --inkapp ../examples/inkapp-v2/pomodoro.inkapp \
  --script "confirm,next,next,confirm,confirm,confirm,next,confirm,next" --out pomodoro.pbm

# 3. Interactive live simulator (Arrows/WASD move, Enter/Space confirm, Esc/B back, H home)
./.pio/build/native_sim/program --live --viewport 296x128
```

See [Development & Verification](docs/development.md#模拟器) and [INKAPP 2 Spec](docs/inkapp-v2.md#联网模拟器) for `--rss`, `--inkapp-asset`, and `native_sim_net` options.

---

## Targets & Status

Latest local clean-build & budget gate results (ESP8266 thresholds: **825,000 B BIN / 53,248 B static RAM**):

| Target | Profile / Purpose | BIN Size | Static RAM | Software Status |
| --- | --- | ---: | ---: | --- |
| `esp8266` | Primary target (296×128, ROM-embedded 12px CJK font) | 815,664 B | 51,716 B | Clean build & budget **PASS** |
| `esp8266_net` | Networked profile (INKAPP 2.2 GET/TLS, Sarasa dual-font target) | 771,696 B | 52,148 B | Clean build & budget **PASS** |
| `a7_sim` | A7 LX106 simulator target (offline standard) | 816,128 B | 52,080 B | Clean build & budget **PASS** |
| `a7_sim_net` | A7 LX106 simulator target (networked) | 712,576 B | 52,172 B | Clean build & budget **PASS** |
| `esp32` / `esp32c3` / `esp32s3` (+ `_net`) | Generic multi-platform targets (board pinmaps TBD) | — | — | 6 targets build & budget **PASS** |
| `native_test` / `native_sim` / `native_sim_net` | Host unit tests & dual-viewport simulators | — | — | 13 suites 247/247 & dual-vp **PASS** |

- **Hardware validation**: Basic reading, paging, SD hot-remove, Sarasa dual-font staged upgrade, and boot metrics have been checked on 015-03-A7-OTA hardware. Dual right-key board variants, real SD non-ASCII/case filenames, 50-page continuous reading, AP/STA transfer heap/stack peaks, RTC/ADC calibration, deep-sleep current, and 24-hour stability remain `PENDING HARDWARE VALIDATION`—see [Hardware Validation](docs/hardware-validation.md).
- **Companion relay**: [InkRelay](https://github.com/MF-Dust/InkRelay) runs as a pure Rust/Wasm Cloudflare Worker with capability discovery, cursor pagination, and `A7RSS2` support.

---

## Documentation

> Most detailed technical documents are currently maintained in Simplified Chinese.

| Topic | Links |
| --- | --- |
| User Guide | [docs/user-guide.md](docs/user-guide.md) |
| Flashing & Recovery | [docs/deployment.md](docs/deployment.md) (dual-read backup, Flash layout, staged Sarasa upgrade) |
| HTTP API & Relay | [docs/api.md](docs/api.md) · [relay/README.md](relay/README.md) · [InkRelay Repo](https://github.com/MF-Dust/InkRelay) |
| Mini-Apps (INKAPP) | [INKAPP 1](docs/inkapp.md) · [INKAPP 2.0/2.1/2.2](docs/inkapp-v2.md) · [Connected Demo](examples/inkapp-v2/connected.md) · [TS SDK](sdk/inkapp/) |
| Fonts | [Fusion Pixel & RFNT](tools/fonts/fusion-pixel/README.md) · [Sarasa OFL](tools/fonts/sarasa/OFL.txt) |
| Engineering | [Development & Verification](docs/development.md) · [Architecture Blueprint](docs/architecture-v2.md) · [ADRs](docs/adr/README.md) · [Glossary](GLOSSARY.md) |
| Tracking | [Roadmap](docs/roadmap.md) · [Hardware Validation](docs/hardware-validation.md) |

---

## Credits, Contributing & License

- **Upstream**: Evolved from [gytxtx/InkSlip](https://github.com/gytxtx/InkSlip) (MIT License). Thanks to the original author and contributors for the core architecture and drivers.
- **Companion**: [MF-Dust/InkRelay](https://github.com/MF-Dust/InkRelay) (Rust/Wasm Cloudflare Worker relay).
- **Licenses**: Code is [MIT licensed](LICENSE). Fonts follow [Fusion Pixel OFL](tools/fonts/fusion-pixel/OFL.txt) and [Sarasa Gothic OFL](tools/fonts/sarasa/OFL.txt). Icons come from [Lucide](firmware/lib/gfx/LUCIDE-LICENSE.txt).
- **Contributing**: Please follow [AGENTS.md](AGENTS.md) and run the relevant checks from [docs/development.md](docs/development.md) before opening a pull request.
