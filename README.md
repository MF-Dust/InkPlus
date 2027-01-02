<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/banner-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/images/banner-light.svg">
  <img alt="InkPlus — E-Ink Reader Firmware &amp; MicroSD App Ecosystem" src="docs/images/banner-light.svg" width="100%">
</picture>

<p>
  <strong>简体中文</strong> · <a href="README_EN.md">English</a>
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
  面向甘草酸不酸 2.9 寸墨水屏阅读器（ESP8266 + GDEM029A01 / IL3820）与 ESP32 系列的开源固件与 MicroSD 小程序生态。<br>
  <strong>InkPlus</strong> 源于 <a href="https://github.com/gytxtx/InkSlip">gytxtx/InkSlip</a> v2，在保持纯 C++17 零堆分配核心的基础上，演进了 ROM 零缺字字库、更纱双字库、INKAPP 2.2 小程序宿主、按需 RSS 阅读、双端离线控制台与 LX106 仿真回归体系。
</p>

<p>
  <a href="#核心亮点">核心亮点</a> ·
  <a href="#界面预览">界面预览</a> ·
  <a href="#与上游-inkslip-v2-的演进对比">与上游对比</a> ·
  <a href="#生态架构">生态架构</a> ·
  <a href="#快速体验">快速体验</a> ·
  <a href="#构建目标与状态">构建与状态</a> ·
  <a href="#文档导航">文档导航</a>
</p>

</div>

> **兼容性提示**：为保持既有设备配对与存档兼容，固件运行时仍沿用 `InkSlip-AP` 热点名及 `/InkSlip/data/` 存档目录等底层标识。**当前分支处于开发期**：v2 的配置、存储布局与 HTTP 接口均不兼容 v0.1，旧机升级前请先执行双读整片备份；普通固件升级不会安装资源镜像。

---

## 核心亮点

- **开箱即读与双字库体系**
  - 默认将 **9,048 字形 12px 标准中文字库**（GB2312 + 补充字符 + ASCII + UI 文案）直接内嵌于 ROM，经分列去重仅占 **119,576 B PROGMEM / 0 B 静态 RAM**，无需 SD 卡或外部资源镜像即可完整阅读。
  - 提供 `esp8266_net` 整合版 **更纱黑体 SC 16px + 缝合像素 12px** 双系统字库打包与安全分阶段升级（`≤ 14 px` 及界面默认 12px，`≥ 16 px` 正文默认 16px），并修复 1-bit 缩小断笔。
  - 长书全书后台索引与 `PageIndex` 窗口复用、跨组章节目录自动跟随、`BookState v5` 复位/断电续读保护、全局 180° 翻转与竖屏待机适配、BMP / JPEG 图片预览与 BMP 待机壁纸回退。
- **RSS 按需阅读与 [InkRelay](https://github.com/MF-Dust/InkRelay)**
  - 设备端管理最多 8 个订阅源，开机空闲按序后台更新；兼容独立 Rust/Wasm Worker 中继 **[InkRelay](https://github.com/MF-Dust/InkRelay)** 与旧版 `A7RSS1`。
  - 基于 `A7RSS2` 协议先拉取标题目录（最多 20 条），点开文章时才按 ID 下载正文，每源提供双槽离线缓存并支持断网重读。
- **INKAPP 1 / 2 / 2.2 小程序宿主**
  - 直接从 MicroSD 执行 `.inkapp` 小工具（内置计数器、记分板、番茄钟、本地/在线天气与分片笔记示例）。
  - 支持按次授权的前台计时与 30 分钟免休眠、只读 `.assets` 包资源、MicroSD 集中/分片存档、JSON 字段提取（`json.get`），并在 `esp8266_net` / `native_sim_net` 提供单来源 HTTP / HTTPS GET。
  - 配套离线校验器 `tools/check_inkapp.py`、打包工具 `tools/pack_inkapp.py` 与 TypeScript SDK（`sdk/inkapp/`）。
- **瑞士留白双端 Web 控制台与联网同步**
  - 单文件自包含离线 SPA（`vite-plugin-singlefile`，**< 60 KB gzip**），AP 热点离线可用，宽屏顶栏与手机底栏自适应。
  - 提供 **34 条 HTTP API**，支持设备与网页共享 Wi-Fi 历史与选择、小米天气流式过滤与城市搜索、电子纸条、1-bit 壁纸与实时屏幕快照。
- **ESP8266 极致资源控制与仿真回归**
  - `firmware/lib/` 全程纯 C++17 零动态堆分配，配合 Flash / 静态 RAM 硬门槛与 `SdFat` 表迁入 `.irom0.text`、异常展开表回收、`ConfigFieldMeta`/天气码表池化等软件瘦身。
  - 实现辅助键连发与 `ActionBacklog` 积压节流、板载硬件诊断页（RTC 状态/寄存器、SHT30、ADC、SD、面板 BUSY、丢弃事件与堆栈水位）。
  - 内置 `native_sim` 双视口（296×128 / 400×300）回归、A7 LX106 仿真器与独立 MicroSD 镜像生成工具。

---

## 界面预览

### 墨水屏端（296×128，精确 2× 像素放大）

![InkPlus 296x128 9 屏核心界面一览](docs/images/showcase-device.png)

<details>
<summary>展开查看全部 12 张原始 1-bit 像素截图（含 RSS 正文、INKAPP 2.1 天气卡片、竖屏阅读）</summary>

| 首页与续读 | 阅读正文 | 阅读菜单 | 桌面时钟 |
| :---: | :---: | :---: | :---: |
| ![首页与续读](docs/images/launcher_296x128.png) | ![阅读正文](docs/images/reader_296x128.png) | ![阅读菜单](docs/images/reader_menu_296x128.png) | ![桌面时钟](docs/images/clock_296x128.png) |

| 天气仪表盘 | 无线传书 | RSS 文章列表 | RSS 离线正文 |
| :---: | :---: | :---: | :---: |
| ![天气仪表盘](docs/images/weather_296x128.png) | ![无线传书](docs/images/transfer_296x128.png) | ![RSS 文章列表](docs/images/rss_list_296x128.png) | ![RSS 离线正文](docs/images/rss_article_296x128.png) |

| INKAPP 番茄钟 | INKAPP 2.1 JSON 天气 | 板载硬件诊断 | 竖屏阅读（128×296） |
| :---: | :---: | :---: | :---: |
| ![INKAPP 番茄钟](docs/images/inkapp_pomodoro_296x128.png) | ![INKAPP 2.1 JSON 天气](docs/images/inkapp_weather_296x128.png) | ![板载硬件诊断](docs/images/diagnostics_296x128.png) | ![竖屏阅读](docs/images/reader_portrait_296x128.png) |

</details>

### 离线 Web / 手机双端控制台

![InkPlus 双端离线 Web 控制台](docs/images/showcase-console.png)

> 以上均为模拟器输出与演示数据。设备端与控制台运行态暂保留部分上游兼容标识（如 `InkSlip-AP`）。

---

## 与上游 InkSlip v2 的演进对比

相对上游 [`gytxtx/InkSlip`](https://github.com/gytxtx/InkSlip) `v2` 分支已累计推进 **84 个提交**（360 个文件变更），主要演进如下：

| 维度 | 上游 InkSlip v2（基线） | InkPlus（当前） |
| --- | --- | --- |
| **字库与开箱阅读** | ~14 KB 仅 UI 应急字库，中文依赖外置 `.rfnt` | 默认 ROM 直嵌 **9,048 字形零缺字 12px 字库**（119.6 KB PROGMEM / 0 B 静态 RAM）；可选**更纱 16px + 缝合像素 12px** 双系统字库与安全分阶段升级 |
| **长书索引与续读** | 基础分页与进度保存 | 全书后台索引、`PageIndex` 窗口复用、减少开书/翻页重复读取、跨组目录自动跟随与换组防误选、`BookState v5` 复位/断电续读保护 |
| **内容扩展** | 本地 TXT 阅读 | 新增 **RSS 按需阅读**（A7RSS2 目录/正文分离、双槽离线缓存、开机更新）、**BMP / JPEG 预览**、“最近图片”入口与 BMP 待机壁纸回退 |
| **小程序生态** | 无 | 完整实现 **INKAPP 1 / 2 / 2.2** 解释器与宿主、按次权限授权、前台计时与 30 分钟免休眠、`.assets` 只读资源、集中/分片存档、JSON 提取、可选单来源 HTTP/HTTPS GET、TS SDK 与打包工具 |
| **UI 与 Web 控制台** | 基础墨水屏界面与 30 条 HTTP API | 重绘留白风格双端控制台与瑞士网格天气仪表盘、放大极简时钟数字、局刷范围最小化、**34 条 HTTP API**、共享 Wi-Fi 选择与小米天气城市搜索 |
| **硬件控制与诊断** | 基础设置与设备信息弹窗 | 全局 **180° 翻转**与竖屏待机适配、辅助键连发与 `ActionBacklog` 节流、RTC STOP+START 回退重试、**板载硬件诊断页** |
| **资源优化与仿真** | `native_sim` 与基础单测 | 回收异常展开表与 `SdFat` DRAM 表、字库按列去重、**双种 A7 Flash 识别与保留区校验**、A7 LX106 仿真器与独立 MicroSD 镜像回归 |

---

## 生态架构

```mermaid
flowchart LR
  subgraph Device["InkPlus 固件（C++17 Zero-Heap）"]
    Core["AppRuntime / Compositor\nReader · Clock · Weather · Settings"]
    Host["INKAPP 1 / 2 / 2.2 宿主\n按次授权 · 计时 · 沙箱"]
    Net["网络与传书服务\n34 HTTP APIs · Wi-Fi 选择"]
  end

  SD["MicroSD 存储\n/books · /fonts · 图片 · .inkapp"]
  Console["离线 Web / 手机控制台\n单文件 SPA (< 60 KB gzip)"]
  Relay["InkRelay 伴随中继\nRust / Wasm Worker (A7RSS2)"]
  Sim["桌面模拟器与工具链\nnative_sim · A7 LX106 · SDK"]

  SD -->|"只读浏览 / 执行"| Core
  SD -->|"只读 .assets / 集中存档"| Host
  Console <-->|"AP / STA 配对与管理"| Net
  Net <-->|"GET /rss (A7RSS2)"| Relay
  Relay -->|"公开 RSS / Atom"| Web["上游订阅源"]
  Sim -.->|"同源构建与回归"| Core
```

---

## 快速体验

无需实体硬件即可在电脑上运行同一套 `AppRuntime`。需 Python 3、C++17 `g++`（Windows 推荐 PowerShell 7 + MinGW-w64）及联网拉取 PlatformIO 工具链：

```sh
python -m pip install platformio pillow
cd firmware
python -m platformio run -e native_sim
```

在 `firmware/` 目录执行以下命令导出 PBM 预览（Linux / macOS 用 `./.pio/build/native_sim/program`，Windows 用 `.pio/build/native_sim/program.exe`）：

```sh
# 1. 打开内置样书正文（5 次 confirm 依次进入：文件 -> 内部存储 -> /books -> 样书菜单 -> 打开）
./.pio/build/native_sim/program --viewport 296x128 --script "confirm,confirm,confirm,confirm,confirm" --out reader.pbm

# 2. 试运行 INKAPP 2 番茄钟小程序（授权 30 分钟免休眠并开始计时）
./.pio/build/native_sim/program --inkapp ../examples/inkapp-v2/pomodoro.inkapp \
  --script "confirm,next,next,confirm,confirm,confirm,next,confirm,next" --out pomodoro.pbm

# 3. 启动实时交互模拟器（方向键/WASD 移动，Enter/Space 确认，Esc/B 返回，H 回首页）
./.pio/build/native_sim/program --live --viewport 296x128
```

更多模拟器参数（`--rss`、`--inkapp-asset`、`--inkapp-get`）与 `native_sim_net` 联网模拟说明见[开发与验证](docs/development.md#模拟器)与 [INKAPP 2 规范](docs/inkapp-v2.md#联网模拟器)。

---

## 构建目标与状态

最近一轮本地全回归与预算门禁实测结果（阈值：`esp8266` 系列 **825,000 B BIN / 53,248 B 静态 RAM**）：

| 构建目标 | 规格 / 用途 | BIN 大小 | 静态 RAM | 软件验证状态 |
| --- | --- | ---: | ---: | --- |
| `esp8266` | 主力目标（296×128，内嵌零缺字 12px 字库） | 815,664 B | 51,716 B | 干净构建与预算 **PASS** |
| `esp8266_net` | 联网版（INKAPP 2.2 GET/TLS + 更纱双字库打包目标） | 771,696 B | 52,148 B | 干净构建与预算 **PASS** |
| `a7_sim` | A7 LX106 仿真目标（离线标准版） | 816,128 B | 52,080 B | 干净构建与预算 **PASS** |
| `a7_sim_net` | A7 LX106 仿真目标（联网版） | 712,576 B | 52,172 B | 干净构建与预算 **PASS** |
| `esp32` / `esp32c3` / `esp32s3`（及 `_net`） | 通用多平台编译目标（尚未适配具体板卡引脚） | — | — | 6 个目标构建与预算 **PASS** |
| `native_test` / `native_sim` / `native_sim_net` | 主机单测与双视口模拟器 | — | — | 13 套 247/247 单测 & 双视口 **PASS** |

- **实机验证状态**：基础阅读、翻页、热拔卡、更纱双字库安全升级与部分启动数据已在 015-03-A7-OTA 单板验证；两代右键板型、真实 SD 大小写/非 ASCII 文件名、连续 50 页翻页、AP/STA 传书堆/栈峰值、RTC/ADC 校准、深睡电流及 24 h 稳定性仍标注为 `PENDING HARDWARE VALIDATION`，完整记录与验收步骤见[实机验证](docs/hardware-validation.md)。
- **配套中继**：[InkRelay（Rust/Wasm Worker）](https://github.com/MF-Dust/InkRelay) 已迁移至纯 Cloudflare Workers Rust/Wasm 实现，提供能力发现、分页协商与 `A7RSS2` 双协议支持。

---

## 文档导航

| 主题 | 文档 |
| --- | --- |
| 设备使用 | [设备使用指南](docs/user-guide.md)（按键手势、导书、RSS 阅读、图片浏览、MicroSD 程序、Wi-Fi 选择） |
| 刷机与升级 | [ESP8266 部署与恢复](docs/deployment.md)（双读备份、Flash 布局、更纱双字库安全分阶段升级、回滚） |
| 接口与中继 | [HTTP API](docs/api.md)（34 条设备端接口） · [中继接入说明](relay/README.md) · [InkRelay 独立仓库](https://github.com/MF-Dust/InkRelay) |
| 小程序开发 | [INKAPP 1 规范](docs/inkapp.md) · [INKAPP 2.0/2.1/2.2 规范](docs/inkapp-v2.md) · [2.2 联网示例](examples/inkapp-v2/connected.md) · [TS SDK](sdk/inkapp/) |
| 字库与资源 | [Fusion Pixel 与 RFNT 字库说明](tools/fonts/fusion-pixel/README.md) · [更纱黑体许可](tools/fonts/sarasa/OFL.txt) |
| 开发与回归 | [开发与验证](docs/development.md)（环境、代码生成、单测、模拟器、A7 回归与预算检查） |
| 架构与决策 | [架构蓝图](docs/architecture-v2.md) · [ADR 索引](docs/adr/README.md) · [术语表](GLOSSARY.md) |
| 路线与验收 | [执行清单](docs/roadmap.md) · [实机验证记录](docs/hardware-validation.md) |

---

## 上游致谢、参与与许可

- **上游项目**：InkPlus 基于 [gytxtx/InkSlip](https://github.com/gytxtx/InkSlip)（MIT License）持续演进，感谢原作者及社区贡献者奠定的架构与硬件驱动基础。
- **伴随项目**：[MF-Dust/InkRelay](https://github.com/MF-Dust/InkRelay)（Cloudflare Workers Rust/Wasm 中继服务）。
- **开源许可**：代码采用 [MIT 许可](LICENSE)；字库分别遵循 [Fusion Pixel OFL](tools/fonts/fusion-pixel/OFL.txt) 与 [更纱黑体 OFL](tools/fonts/sarasa/OFL.txt)；图标源自 [Lucide](firmware/lib/gfx/LUCIDE-LICENSE.txt)。
- **参与贡献**：提交改动前请阅读[仓库约定](AGENTS.md)并完成对应的[验证检查](docs/development.md)。提交信息使用 Conventional Commits（`<type>(<scope>): <中文摘要>`）。
