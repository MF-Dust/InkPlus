# InkSlip v2 交接：ESP8266 资源瘦身专项已完成软件验收

## 当前总目标与验收标准

在不删除功能、不放宽 825,000 B BIN / 53,248 B ESP8266 静态 RAM 门槛、不增加存储 I/O 或栈风险的前提下，保留既有字库、RFNT、SD、A7 与 Web 优化；修复 SdFat 全新构建的 Flash 段放置、驱动测试生成环境和 LittleFS 打包环境，并完成全回归及 `esp8266`、`esp8266_net`、`a7_sim`、`a7_sim_net` 四个 LX106 目标的普通干净构建。

## 已完成改动清单

- `firmware/scripts/esp8266_lto.py`
  - 仅对 `ESP8266SdFat/src/common/upcase.cpp` 增加 `-mforce-l32`。
  - 删除不可靠的对象 `objcopy` 后置动作；不修改框架源文件、Unicode 表或 SD 策略。
- `firmware/scripts/link_flags.py`
  - 在构建目录的 ESP8266 链接脚本中显式加入
    `*(.rodata._ZL11lookupTable .rodata._ZL8mapTable)` 到 `.irom0.text`。
  - 保留原有 LTO 输入段规则和 IRAM/启动/CRC/SDK 布局。
- 既有资源优化仍保留：
  - `firmware/lib/gfx/emergency_font.{h,cpp}`
  - `firmware/lib/gfx/stream_rfnt_font.{h,cpp}`
  - `tools/gen_builtin_fonts.py`
  - `firmware/test/test_gfx/test_main.cpp`
  - `firmware/test/test_m0_foundation/test_main.cpp`
- 既有文档同步保留并更新：
  - `docs/adr/0031-esp32-flash-budget.md`
  - `docs/adr/0043-rom-font-and-static-ram.md`
  - `docs/architecture-v2.md`
  - `docs/development.md`
  - `docs/hardware-validation.md`
- `firmware/lib/gfx/emergency_font_data.inc` 是 Git 忽略的直接编译回退文件。本轮按生成流程以 `python tools/gen_builtin_fonts.py --force` 重生成，未手工编辑；PlatformIO 仍使用各目标自己的 `generated/emergency_font_data.inc`。

## 已运行验证与真实结果

所有构建均使用 tmpfs `/tmp/ink-slim.TIMRFD`、`PLATFORMIO_RUN_JOBS=1`、`SCONSFLAGS=-j1`、低 I/O 优先级；未提交、未推送、未刷机、未访问真实服务。后台原有串行回归已先结束，没有重复启动并行构建。

### 四个 LX106 最终普通干净构建

先删除四个目标构建目录，再按 `esp8266`、`esp8266_net`、`a7_sim`、`a7_sim_net` 顺序普通构建；四个 `check_budget.py --check --top 15` 均 PASS：

| 目标 | BIN | 静态 RAM | 结果 |
|---|---:|---:|---|
| `esp8266` | 815,664 B | 51,716 B | PASS |
| `esp8266_net` | 771,696 B | 52,148 B | PASS |
| `a7_sim` | 816,128 B | 52,080 B | PASS |
| `a7_sim_net` | 712,576 B | 52,172 B | PASS |

真实产物日志：`/tmp/ink-slim.TIMRFD/checks/final-lx106/*.log` 和 `*.budget.log`。

四个最终 ELF 中 `lookupTable` / `mapTable` 均位于 `0x402...` 的 `.irom0.text`，不在 DRAM `.rodata`；对象保留原始 `.rodata` 输入段。四个 `toUpcase` 反汇编均含对齐的 `l32i` / `l32i.n`。检查明细：

- `/tmp/ink-slim.TIMRFD/checks/final-lx106/symbols-and-repro.log`
- `/tmp/ink-slim.TIMRFD/checks/final-lx106/disassembly-check.log`
- `/tmp/ink-slim.TIMRFD/checks/final-lx106/a7_sim.log`、`a7_sim_net.log`

### 回归与专项

- `native_test`：13 套，247/247 PASS。
- `native_sim`、`native_sim_net`：296x128 与 400x300 双视口 PASS。
- `tools/test_drivers.py`：5/5 PASS。
- `tools/gen_schema.py --check`、`tools/gen_i18n.py --check`：PASS。
- `tools/pack_sarasa.py`：factory LittleFS 镜像生成 PASS。
- `tools/test_pack_sarasa.py`：6/6 PASS。
- `tools/test_run_a7.py`：2/2 PASS。
- `tools/check_a7_toc.py`：A7 LX106 长书目录 `1 -> 65 -> 1`、16 个按键、4,144 B 正文一致，PASS。必须从 tmpfs 工作区执行；从仓库根目录执行会因相对 `--state-dir state` 产生无效的空 UART 误报。
- `/tmp/ink-slim.TIMRFD/up.cjs final esp8266 esp8266_net`：两表 512 B 逐字节一致、65,536 个 `uint16_t` 输入结果一致、对齐 Flash 加载 PASS。
- `/tmp/ink-slim.TIMRFD/fontcheck.sh`：标准 9,048 字形和联网版 544 字形在 ASan/UBSan 下逐码点位图、尺寸、字宽、偏移一致，PASS。
- 后台已通过的六个 ESP32/ESP32-C3/ESP32-S3 普通目标及预算保持有效：`esp32`、`esp32c3`、`esp32s3`、`esp32_net`、`esp32c3_net`、`esp32s3_net` 全部 PASS。
- 后台已通过 Web typecheck、Web 单测、`build:fw`、`check_web.mjs`、sameheader、INKAPP、设备工具、SDK、schema、i18n 等回归；日志在 `/tmp/ink-slim.TIMRFD/verify.log` 与 `/tmp/ink-slim.TIMRFD/checks/`。
- `git diff --check`：PASS。

原始后台回归中曾失败的三项均已解决并重跑：

1. drivers 的直接 `g++` 使用了过期的 Git 忽略 `emergency_font_data.inc`；强制生成后 5/5 PASS。
2. factory / sarasa 缺少 `littlefs` Python 模块；在 tmpfs 解压 Python 3.14 兼容的 `littlefs-python 0.19.2` wheel 到 `/tmp/ink-slim.TIMRFD/python`，设置 `PYTHONPATH` 后均 PASS。仓库未新增依赖文件。
3. 最初的 SdFat 表迁移仅靠对象后置 `objcopy`，在全新普通构建中不生效；已改成链接脚本显式输入段，并用四个全新目标核验。

## 未完成事项与下一步第一条指令

软件专项验收已完成，没有待修复代码事项。仍未做且必须保持为 `PENDING HARDWARE VALIDATION` 的项目：真实 SD 中英文大小写和非 ASCII 文件名、外置字库切换/回退、连续 50 页翻页、传书、堆/最大连续块、4 KiB 栈水位，以及 HW-05/09/10/20。未经用户确认不得刷机、接入真实设备或真实服务。

若继续做软件审阅，第一条指令是：

```bash
git status --short --branch && git diff --check && git diff --stat
```

若获得硬件授权，先阅读 `docs/hardware-validation.md` 的专项清单和 `docs/development.md` 的 A7 步骤，先备份可丢弃测试卡，仍不得把主机模拟结果当成硬件 PASS。

## 关键约束与已排雷结论

- 保留所有现有优化和功能；不删除字库、SD、缓存、队列或 Web 能力，不放宽预算。
- 继续使用 tmpfs、低 I/O、单任务构建；不要并行启动 PlatformIO。完整 LX106 干净构建约每目标 2 分钟，慢点主要是重新编译 Arduino Core、SdFat 与 LTO 链接，不是测试死锁。
- `PlatformIO test` 子命令不接受 `-j 1`；通过环境变量和其内部默认串行执行，错误参数曾导致一次无构建失败，已纠正。
- 不要恢复旧 `HANDOFF.md`，不要丢弃工作区已有改动，不要把忽略的 `emergency_font_data.inc` 手工改成与生成器不同的内容。
- 不要只把 SdFat 表改链接地址而保留窄加载；`-mforce-l32` 与 `.irom0.text` 段放置必须成对存在。更新 Arduino Core、工具链或 SdFat 后，必须从空目录复核四个目标的 ELF、反汇编、表内容和 `toUpcase` 全输入结果。
- 不要提交、推送、刷机、改分区或连接真实服务，除非用户明确确认。
