# InkSlip 交接（纯软件收尾：右键重锁修复、Flash/RAM 瘦身与模拟器门禁已完成）

> **最新状态（2027-01-02）**：基于 `1c45ec8`，已完成 `rightPin=0` 重锁 Bug 修复、13 个死 `StrId` 清理、`ConfigFieldMeta`/`kXiaomiCodes` 池化压缩、天气/HTTP 字面量去重、`gSettings` 迁入 `.bss`、多处查表 `PROGMEM` 化及 `tools/check_sim.py` 第 15/19 项永久门禁。`esp8266` 降至 **`821,536 B / 52,228 B`**（-1,856 B Flash / -100 B RAM），`esp8266_net` 降至 **`773,536 B / 52,660 B`**（-1,840 B Flash / -100 B RAM），十目标构建与全量离线回归、重打包校验及 A7 LX106（22/22 动作零 `rightPin=0`）均已通过并推送 `origin/v2`。**本轮未刷写真机**，A7 板上仍运行 `775,376 B`（`ae8fadf9...`）版本，待后续安排实机验收时再更新。实测详情见 `docs/hardware-validation.md` 的 `2027-01-02 纯软件收尾` 小节；下方保留原交接供追溯。

---

# InkSlip 交接（RTC 复核、Flash 回收与 P2 第 15/16/19 项已完成并刷入 A7）

> **最新状态（2027-01-02）**：基于 `788695f`，已完成阶段 1 `rtc=0` 诊断复核（A7 连续 3 次启动均为 `rtc=1 rtcStatus=0 i2c=0 mk=0xD7 flg=0x28 ctl=0x40`，已补充 `STOP+START` 回退与 3× 有界重试）、`tools/device.py flash --env esp8266_net`、`__wrap___register_frame_info` 无损回收 ~4.2 KB Flash，以及 P2 第 15 项（全局 180° 翻转 + 竖屏待机适配）、第 16 项（按键连发节流与 `ActionBacklog`）、第 19 项（`SettingsScreen` 硬件诊断页 `infoPage_ == 3`）。全量离线回归、十目标预算（`esp8266` `823,392 / 825,000 B`、`esp8266_net` RAM `52,760 / 53,248 B`）、重打包 `test_pack_sarasa.py` 6/6 与 A7 仅应用升级启动核验均已通过，并分批提交到本地 `v2`（未推送）。实测详情见 `docs/hardware-validation.md` 的 `2027-01-02 RTC 诊断复核` 小节；下方保留原交接供追溯。

---

# InkSlip 交接（esp8266_net 更纱双字库实机升级与验收已完成）

> **最新状态（2027-01-02）**：基于 `f31d08a` 的 `esp8266_net` 更纱黑体 16 px + 缝合像素 12 px 双系统字库交付、1-bit 缩小保笔画修复、按字号择优及实时重载、`tools/pack_sarasa.py` 纯内存分阶段规划与 `tools/device.py upgrade-sarasa` 安全升级子命令已完成离线全量回归与 A7 真机升级验收，并分批提交到本地 `v2`（未推送）。`rtc=0` 为既有问题，不影响本地阅读。实测详情见 `docs/hardware-validation.md` 的 `2027-01-02` 小节；下方保留原 INKAPP 2.2 优化交接供追溯。

---

# InkSlip INKAPP 2.2 交接（集中优化已完成离线验证）

> **最新状态（覆盖下方旧交接中的“下一轮优化待执行”）**：基于 `f46bb0e` 的集中优化已实现并完成离线集成验证，本轮改动已按运行时存档、解析池/交互、设备 GET/TLS、字库生成和文档 **5 个提交分批提交到本地 `v2`（未推送）**。原 `HANDOFF.md` 的未提交内容完整保留在下方供追溯；不要再按下方旧步骤重做 M1-M4 或重复本轮优化。优化前后十目标 BIN/RAM、分片步骤与读次数、字库、TLS 对象尺寸与真机待验清单见 `docs/hardware-validation.md` 的“INKAPP 2.2 集中优化复测”一节。改动涉及 `firmware/lib/runtime/`、`firmware/src/net/`、字库打包脚本及对应测试；没有改格式、schema 或资源预算。子代理均已结束，无在途构建。若需继续：先做真机待验项，或在确认契约变更需求后讨论新能力。

---

# InkSlip INKAPP 2.2 交接：下一轮集中优化

## 当前总目标与验收标准

**M1 至 M4 已完成离线交付。下一轮从 `f46bb0e` 开始，先量化 ESP8266 的资源与响应瓶颈，再实施有实测收益的优化；不重做功能开发。** 同一目标、字库、工具链和输入比较前后数据，至少交付一项可复现的改善及防回归测试。若某项无法验证，说明缺少的设备或证据，继续其他独立工作，不用估计值冒充实测。

- 保留 INKAPP 1、2.0、2.1、2.2 的既有行为、存档格式、授权和失败恢复；双模拟器双视口、十目标预算及适用套件不得退化。报告 BIN、静态 RAM、栈、运行堆、最大连续块和操作耗时中实际测到的项目，区分主机、目标 ELF 和实机。
- **尚未决定**：扩大程序/存档/网络上限，增加列表、进度条、图标等 UI 能力，或引入下一版格式。这些是上一轮建议，不是已批准的规格。先给出可用空间、成本与取舍；需要改契约时先向用户确认，再写 ADR，不能悄悄扩展旧版本。

## 已完成改动清单

交接整理前 `v2` 工作区干净，相对本地 `origin/v2` 领先 8 个提交，未推送。本次交付为 `44a97b8..f46bb0e` 的 4 个提交，共 77 个文件。此次只更新交接，若 `git status` 仍显示 `HANDOFF.md` 修改，应保留。旧交接可用 `git show f46bb0e:HANDOFF.md` 查阅，旧文中的“下一轮开发 M3/M4”不再适用。

| 提交 | 已交付内容与入口 |
| --- | --- |
| `7e216c1` | `firmware/lib/core/resource_budget.h` 的 `kActiveProfileBudget`、`firmware/lib/runtime/app_runtime.h` 静态断言；`firmware/scripts/gen_assets_pre.py` 和 `tools/gen_builtin_fonts.py` 分环境生成 standard / minimal Emergency Font。 |
| `249e212` | `firmware/lib/runtime/inkapp_{json,program,calls,requests,host,data}.*`：2.1 `json.get`，2.2 `ForegroundHost::fsWritePart` 和双槽读回。`schema/inkapp.json`、`tools/gen_schema.py`、`sdk/inkapp/`、校验打包工具、示例及测试同步。 |
| `51d8619` | `firmware/src/net/` 的 `DeviceInkappGet`、`InkappStation`、`InkappHttp`、两套 `InkappWire`；`firmware/src/main.cpp` 主循环、运行时授权和可信 UTC；`firmware/platformio.ini`、预算与 CI 矩阵。断线先停连接再释放自有 STA，借用的 STA 不关闭。 |
| `f46bb0e` | [宿主规范](docs/inkapp-v2.md)、[架构](docs/architecture-v2.md)、[使用说明](docs/user-guide.md)、[十目标基线和实机清单](docs/hardware-validation.md)及 A7 启动记录。 |

先读 [AGENTS.md](AGENTS.md)、[集中存档](docs/adr/0051-inkapp-sd-data.md)、[来源授权](docs/adr/0052-inkapp-get.md)、[JSON](docs/adr/0053-inkapp-json-get.md)、[分片与设备 GET](docs/adr/0054-inkapp-parts-device-get.md) 和拟改模块的代码、测试。示例操作见 [connected.md](examples/inkapp-v2/connected.md)。

## 已运行验证与真实结果

以下为 **2.2 交付基线**，不是下一轮优化后的新结果。完整数值见 `docs/hardware-validation.md` 的“INKAPP 2.2”节。

| 目标 | BIN / 预算（B） | 静态 RAM / 预算（B） | 优先关注 |
| --- | ---: | ---: | --- |
| `esp8266` | 822,960 / 825,000 | 52,244 / 53,248 | 标准版 BIN 仅余 2,040 B，不能牺牲完整字库 |
| `esp8266_net` | 773,696 / 825,000 | 52,696 / 53,248 | 静态 RAM 仅余 552 B；这不是运行时可用堆 |
| `esp32c3` | 1,197,344 / 1,205,000 | 58,788 / 114,688 | 标准版 BIN 仅余 7,656 B |

- **PASS** 原生 13 套 236/236；`native_sim` 和 `native_sim_net` 各通过 296x128、400x300。分片 ASan / UBSan 12/12；120 B 笔记重开、192 B 配额、取消、超时、换卡、短写和发布歧义已覆盖。天气假回复覆盖拒绝、断线、TLS 失败、超时、503、恢复与重开。
- **PASS** 驱动 5/5，假无线电及 GET 调度在 ESP8266 / ESP32-C3 两种配置通过 GCC ASan / UBSan，HTTP 两条编译路径各 26,638 项检查。Schema、i18n、校验与打包 7/7、TypeScript SDK 编译执行、9 个 v2 程序及 2 份资源的 ZIP 内容与字节检查通过。
- **PASS** 十目标构建和原预算检查。四个设备联网版 ELF 确认链接 BearSSL 或 mbedTLS。**NOT RUN** 远程 CI、真实服务和实机 TLS。默认 clangd 曾缺 `sys/pgmspace.h` 及测试头路径，临时匹配编译数据库后通过；不要为此更改项目编译参数。
- **PASS（仅启动和显示）** A7 图形模拟器用 `a7_sim_net`、独立 Flash 与 65 MiB 虚拟卡启动，末次统计全刷 5、局刷 65、失败及超时 0。卡上是 `counter.inkapp` 加 8 个 v2 示例；`notice.inkapp` 仅供测试宿主。**未逐项验收 A7 卡上程序**，交接时未发现运行中的 A7 或构建进程。

## 未完成事项与下一步第一条指令

1. **先核对状态和同配置基线**。仓库根目录执行下面命令。若 HEAD 已变化，先读新增差异，不回退。现有 ELF/BIN 缺失或过期时先构建再测量。保留优化前的数字和构建参数，禁止多个代理并发写 `firmware/.pio`。

```bash
git status --short --branch -uall
git log -5 --oneline
git diff --stat && git diff --cached --stat
python tools/check_budget.py esp8266 esp8266_net esp32c3 --check --top 10
```

2. **并行量化，主代理同步推进核心改动**。先选一条有证据的热点，补测试、实现、同条件复测。不要把扩大上限当作优化。建议从以下互不重叠的方向分工：

| 负责人 | 范围与可验证交付 |
| --- | --- |
| 主代理 | 独占公共接口、`firmware/lib/runtime/` 生产代码、schema、生成绑定、构建配置、ADR 和本交接。核对 `Program::prepare`、`copyReply`、`ForegroundHost::step` 及 `inkapp_data.cpp` 的成本，负责资源对比、集成与共享构建。 |
| Kimi A / scout | 只读 `firmware/src/net/inkapp_wire_8266.cpp`、`device_inkapp_get.cpp` 及已有 ELF，列出握手阶段同时存活的分配、最大单块需求和释放点。目标尺寸、推算与真机未知值分列；不重复上轮 TLS 开发。 |
| Kimi B / worker | 仅在主代理确认测试口径后修改 `firmware/test/test_inkapp_parts/test_main.cpp`。用 `finishTicket`、`Card::readAt`、`savWrites`、`writeNewCalls` 记录固定输入下完成步数、读字节与发布次数。固定 96 B 步进预算，比较首次、双槽已有、原文不变及发布失败。暂存零发布，内容不变不重写，失败不自动重放。由主代理跑 PlatformIO。 |
| Kimi C / scout | 只读分析 `firmware/lib/runtime/inkapp_document.h`、`inkapp_requests.cpp` 及实例，量化程序原文、路径、已解析文本、存档工作区、回复与存活变量在 3,073 B 池中的占用。给出可复现边界和别名风险，不改格式或容量。 |

**继续允许并行子代理。** 主代理保持原模型，用 `subagent` 的 `tasks` 为每个独立任务显式指定 `model: "auto/kimi-k3.2-flash"`。只读用 `scout`，实现用 `worker`；一个文件同阶段只给一个写入者。每项说明文件、依赖、验收和禁止事项。模型不可用时记录原因，主代理继续，不偷偷切换或重复派发。子代理不提交、不推送、不刷机、不访问真实服务。

状态：前轮 7 项开发、ZIP/CI 只读验收 `550bab7f-e0f6-425c-befb-1bb5c25e8b96`、本轮 A7 入口和分片计数核查 `5b9ec8d7-0d25-409c-a768-24b7d9d4ff94` 均已结束。**无在途任务；上表下一轮 A/B/C 均未派发。**

3. **完成回归并报告优化前后差值**。下列命令从仓库根目录用 Bash 执行，依赖已安装的 PlatformIO、Pillow、libcurl 和 `web/node_modules`。打包不覆盖已有输出。改动涉及其他模块时追加 `AGENTS.md` 对应检查。

```bash
set -e
out=$(mktemp -d)
python tools/gen_schema.py --check
python tools/gen_i18n.py --check
python tools/test_inkapp.py
python tools/check_inkapp.py examples/inkapp-v2/*.inkapp
python tools/pack_inkapp.py examples/inkapp-v2/*.inkapp --out "$out/apps.zip"
web/node_modules/.bin/tsc --strict --target es2020 --module commonjs --outDir "$out/sdk" sdk/inkapp/test.ts
node "$out/sdk/test.js"
python tools/test_drivers.py
python tools/test_inkapp_station.py
python tools/test_inkapp_http.py
targets=(esp8266 esp8266_net a7_sim a7_sim_net esp32 esp32c3 esp32s3 esp32_net esp32c3_net esp32s3_net)
(
  cd firmware
  python -m platformio test -e native_test
  python -m platformio run -j 6 -e native_sim -e native_sim_net
  for sim in native_sim native_sim_net; do python ../tools/check_sim.py ".pio/build/$sim/program"; done
  envs=(); for target in "${targets[@]}"; do envs+=(-e "$target"); done
  python -m platformio run -j 6 "${envs[@]}"
)
python tools/check_budget.py "${targets[@]}" --check
git diff --check
```

## 关键约束与已排雷结论

- **容量和所有权**：程序源文件最多 3,072 B、352 节点，`Document` 偏移为 12 位。应用原文、安装路径、解析结果、存档暂存和回复共享池。2.0/2.1 存档 96 B、工作区 400 B；2.2 安装总配额 192 B、工作区 688 B，每片与每次读取至多 96 B。`notes.inkapp` 保存预设文字，不是输入编辑器。`firmware/lib/` 纯 C++17、零堆；ESP8266 局部缓冲不超过 256 B。不要借出仍被列表和 Overlay 使用的目录缓存或扩大 WorkArena。
- **存档**：按完整规范路径及原始程序字节核验身份，移动或改写视为新安装。未核实槽必须 `writeNew`；双槽发布后读回，清理失败可能已有新内容，返回 `uncertain`，不要盲重试。禁止跨 Tick 持有可写卡句柄。模拟步数不等于真实毫秒，逻辑写次数不等于物理写放大。
- **联网与模拟**：标准 `esp8266`、`a7_sim` 在 v2 中只接收 2.0。`tools/run_a7.py` 固定选择 `a7_sim`；复现 2.2 要让 A7 直接加载 `firmware/.pio/build/a7_sim_net/firmware.bin`，配独立模拟 Flash 和测试卡副本，勿覆盖标准固件。`a7_sim_net` 没有应用 GET。联网版单来源按次授权，核验公共 IPv4、可信 UTC、证书链和原主机名，失败不降级；正文上限 96 B。`example.org` 是占位来源。
- **PENDING HARDWARE VALIDATION**：获授权后再检查真实拔卡与掉电、RFNT 回退、Wi-Fi 互斥、TLS 握手与证书拒绝、小缓冲兼容性、堆和最大连续块、累计栈、看门狗、按键延迟及功耗。步骤和预期见硬件记录。**BLOCKED**：ESP32 通用板未分配 SD 插槽，须向用户确认板型和接线。未经确认不刷机、改分区、接真实服务、改网络配置、提交或推送。
