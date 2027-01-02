# 开发与验证

[项目首页](../README.md) | [架构蓝图](architecture-v2.md) | [ADR 索引](adr/README.md) | [实机验证](hardware-validation.md)

除非特别说明，命令均在仓库根目录执行（使用 PowerShell 7、Bash 或 zsh）。构建矩阵见 [platformio.ini](../firmware/platformio.ini)，CI 流程见 [ci.yml](../.github/workflows/ci.yml)。

## 环境准备

- **Python 3**（CI 使用 3.13）+ `platformio` + `pillow`；串口工具另需 `esptool>=5,<6` 和 `pyserial`（见[部署与恢复](deployment.md)）。
- **C++17 编译器**：主机测试与模拟器需 `g++` 在 PATH 中（Windows 推荐 MinGW-w64；驱动测试可通过 `CXX` 指定）。
- **Node.js & npm**：仅 Web 控制台检查与打包需要。
- 嵌入式平台锁定为 `espressif8266@4.2.1` 与 `espressif32@6.12.0`。

```sh
python -m pip install platformio pillow
```

## 代码与资源生成

修改以下输入文件后，须运行对应生成器并将受版本控制的产物一并提交：

| 输入文件 | 生成 / 校验命令 | 产物 |
| --- | --- | --- |
| `schema/config.json`、`schema/api.json` | `python tools/gen_schema.py`（`--check` 校验） | `firmware/lib/services/{config_generated.{h,cpp},api_contract_generated.h}`、`web/src/generated/schema.ts` |
| `locales/zh-CN.json`、`locales/en.json` | `python tools/gen_i18n.py`（`--check` 校验） | `firmware/lib/services/i18n_generated.{h,cpp}`、`web/src/generated/i18n.ts` |
| Lucide SVG / 数字字形定义 | `python tools/gen_ui_assets.py` | `firmware/lib/gfx/icons.{h,cpp}`、`display_numerals.{h,cpp}` |
| 字体源与界面文案 | `python tools/gen_builtin_fonts.py --force` | `firmware/lib/gfx/emergency_font_data.inc`（Git 忽略，编译前由 `gen_assets_pre.py` 按需生成） |

```sh
python tools/gen_schema.py --check
python tools/gen_i18n.py --check
python tools/gen_builtin_fonts.py --force --rfnt-out tools/fonts/fusion12.rfnt
```

> 上述 RFNT 命令生成 CI 所用的 `standard` 字符集；部署镜像使用 `full` 字符集，外置字库均不链接进固件。

## 主机测试

```sh
python tools/test_device.py
python tools/test_drivers.py
cd firmware
python -m platformio test -e native_test
python -m platformio run -e native_sim
```

- `test_device.py` 验证串口部署工具逻辑（不访问串口）；`test_drivers.py` 在模拟外设上测试 ESP8266 驱动。
- 局部回归可用 `python -m platformio test -e native_test -f <suite>` 定位后再跑全套：
  - `runtime` / `apps`：`test_runtime`、`test_apps`、`test_fault_recovery`
  - `gfx` / `compositor` / `uikit`：`test_gfx`、`test_compositor_uikit`（须核对局刷与全绘逐字节一致）
  - `reader` / `vfs`：`test_reader`、`test_vfs`
  - `core` / `input` / `services` / 网络契约：`test_m0_foundation`、`test_input_services`、`test_net_core`

### 长书阅读 I/O 回归

在 `firmware/` 运行 `PLATFORMIO_RUN_JOBS=1 python -m platformio test -e native_test -f test_apps -v`，查看 `long-book` 行。`test_reader_long_book_io_budget` 在只读模拟卡的内存中生成 512 章 UTF-8 TXT（1,179,648 B）。296×128、24 px、Emergency Font，每行 16 B，每页 3 行，每章 48 页，共 24,576 页。页首由固定行长独立校验。

下表为第一轮优化前 → 后（至 `0678b2e`），只统计书籍文件 `readAt` 调用与返回字节，不含内部 Flash 存档、字库、SD 扇区或物理刷新。Tick 是 `AppRuntime::tick()` 调用次数，不是毫秒。前台操作含绘制，后台只推进 Tick，不在每 Tick 强制绘制。

| 阶段 | 读次数 | 字节 | Tick（不变） |
| --- | ---: | ---: | ---: |
| 无缓存开书到首帧 | 15 → 4 | 1,536 → 1,024 | 0 |
| 后台执行两个 Tick 后翻一页 | 3 → 2 | 513 → 257 | 0 |
| 首组 64 章，仅计扫描分片 | 851 → 568 | 216,723 → 145,408 | 284 |
| 后台总计，含上行及完整 PageIndex，不含前台翻页 | 6,995 → 6,712 | 1,789,475 → 1,718,160 | 6,428 |
| 索引完成后请求跳页，取消前两片 | 2 → 2 | 512 → 512 | 2 |
| 返回取消，原页不动，下一 Tick 无残留读取 | 0 → 0 | 0 → 0 | 0 |
| 重新跳到第 6,529 页（第 137 章）并绘制 | 100 → 99 | 25,345 → 25,089 | 97 |
| 跳页后回看 8 KiB 至识别第 137 章 | 51 → 34 | 12,954 → 8,704 | 17 |

首组扫描游标到 145,168 B。原窗口剩不足 4 B 就补读，常在 512 B 分片结束前读入下一片的数据。现在只在字符或 CRLF 确实不完整时提前补读；不对齐文本仍可能需要第三次短读。开书保留全部身份样本，排版和绘制只在同一帧复用窗口。该轮跳页仍从第 6,145 页排版到目标页，耗时见下一轮对比。

#### 窗口外跳页

下表为同一夹具的第二轮实测（`3c6cb5c` → 区间中点）。先完成全书索引，从第 2 页跳到目标并绘制，再经第 2 页重复，首次与重复的成本相同。每次跳转前让章节任务结束，跳后跟随另计。原生测试在 `FullIndexTask::step` 成功排版后计数，含目标页，不含前台绘制；每 Tick 最多一片，每片最多 4 页。下表无其他任务抢占，分页分片数等于 Tick 数。偏移按（界面页码 - 1）× 48 独立断言。

| 目标页 | 偏移（B） | 回放页数 | 读次数 | 返回字节 | 分片 / Tick |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 2（返程） | 48 | 2 | 3 | 513 | 1 |
| 6,145 | 294,912 | 1 | 3 | 513 | 1 |
| 6,146 | 294,960 | 2 | 3 | 513 | 1 |
| 6,401 | 307,200 | 257 → 1 | 67 → 3 | 16,897 → 513 | 65 → 1 |
| 6,529 | 313,344 | 385 → 129 | 99 → 35 | 25,089 → 8,705 | 97 → 33 |
| 6,656 | 319,440 | 512 → 256 | 130 → 66 | 33,025 → 16,641 | 128 → 64 |
| 6,657 | 319,488 | 1 | 3 | 513 | 1 |
| 24,448 | 1,173,456 | 384 → 128 | 98 → 34 | 24,833 → 8,449 | 96 → 32 |
| 24,449 | 1,173,504 | 0 | 2 | 257 | 0 |
| 24,576 | 1,179,600 | 0 | 2 | 49 | 0 |

本书 v5 定位间距为 512 页。当次建索引在 RAM 里同时保留每个区间的中点，所以第 6,529 页可以从第 6,401 页开始。两片后取消仍只回放 8 页，返回和下一 Tick 不再读书；重试为 33 Tick，跟随到第 137 章仍另需 17 Tick。**挂起再打开 v5** 时中点不在文件里，第一次跳到第 6,529 页仍为 385 页、99 次、25,089 B、97 Tick；经第 2 页再次跳入为 129 页、35 次、8,705 B、33 Tick。不会为此重写索引。窗口内查找改为最多累减 128 个页长，不增加书籍读取。详见 [ADR-0044](adr/0044-boot-rss-and-full-book-index.md)。

## 模拟器

在 `firmware/` 目录执行双视口回归（296×128 与 400×300）：

```sh
# Windows
python ../tools/check_sim.py .pio/build/native_sim/program.exe
# Linux / macOS
python ../tools/check_sim.py .pio/build/native_sim/program
```

回归输出位于 `.pio/build/native_sim/sim_checks/`（并写入 `sim_preview.pbm`）。README 六张预览图（`docs/images/`）分别由同名前缀的 `launcher_296x128.pbm`、`reader_menu_296x128.pbm`、`clock_296x128.pbm`、`weather_296x128.pbm`、`reader_296x128.pbm` 和 `transfer_296x128.pbm` 无损转 PNG（1-bit 模式）得到。

时钟回归分别经设置菜单和时钟页短按左键切换“极简时钟”，检查顶栏、布局切换及往返天气后的帧一致性。两版均横排时分。每种尺寸的 `clock_*.pbm` 为默认布局，`clock_minimal_*.pbm` 为极简布局，`clock_return_*.pbm` 为极简时钟从天气返回后的画面。296×128 下两版数字字高分别为 70 和 77 px，400×300 下为 99 和 104 px。

天气回归使用带更新时间、风力和逐日降水概率的模拟快照。检查状态横条、三行预报和右侧室内分割线，并逐字节比较直接打开的 `weather_*.pbm` 和往返时钟后的 `weather_return_*.pbm`。原生测试另覆盖无快照、无预报、无传感器、失效读数、过期边界和同步状态。

手动运行单帧脚本（`--viewport`、`--script` 逗号分隔无空格、`--out`）：

```powershell
./.pio/build/native_sim/program.exe --viewport 296x128 --script "confirm,confirm,confirm,confirm,confirm" --out reader.pbm
./.pio/build/native_sim/program.exe --viewport 296x128 --script "app:settings,next,next,confirm,next,next,next,confirm,home,app:clock" --out clock_minimal.pbm
./.pio/build/native_sim/program.exe --viewport 296x128 --script "app:clock,confirm" --out weather.pbm
./.pio/build/native_sim/program.exe --viewport 296x128 --bmp sample.bmp --script "confirm,confirm,confirm,confirm,confirm,wait" --out preview.pbm
./.pio/build/native_sim/program.exe --viewport 400x300 --jpeg sample.jpg --script "confirm,confirm,confirm,confirm,confirm,wait" --out jpeg.pbm
```

Linux / macOS 使用 `program`。每次可用 `--bmp` 或 `--jpeg` 将一张本地图片以只读方式映射到 `/books/preview.bmp` 或 `/books/preview.jpg`，排序在样书之前。脚本中的 `wait` 等待协作任务结束。默认上限为 512 次 Tick，指定 `--jpeg` 后为 65,536 次，超时返回非零退出码。预览时 `activeApp` 为 2（文件）。双尺寸回归会逐像素检查 200×100 的 24 位 BMP 与 384×192 的灰度 JPEG，覆盖行序、缩放和居中位置。

运行 `check_sim.py` 后，可通过 `--rss .pio/build/native_sim/sim_checks/sample.rss` 加载一份只读离线缓存。文件以完整订阅地址和一个零字节开头，其后为 A7RSS1 原包。脚本 `confirm,prev,confirm,confirm,confirm,next,prev,back` 从首页经文件根进入 RSS，打开第一篇并翻页返回。不传缓存时可测试空状态。主机模拟器不发出网络请求。仓库根的 `python tools/test_drivers.py` 通过模拟 STA 和 TCP 分片验证两种 RSS 格式、单篇 ID、上限、失败、取消和重试。使用 `node --test relay/worker.test.mjs` 验证[旧版 JS 参考实现](../relay/README.md)。在独立的 [InkRelay 仓库](https://github.com/MF-Dust/InkRelay) 按其说明安装工具后，运行 `cargo test --locked` 和 `npm test`，分别验证原生服务和本地 Workers 运行时。

- **可用指令**：`prev`、`next`、`confirm`、`back`、`home`、`wait`；快捷跳转 `app:clock`、`app:weather`、`app:transfer`、`app:settings`、`settings:hw`、`settings:sw`。
- **JSON 字段**：`activeApp`（0–7 依次为首页、阅读、文件、时钟、天气、传书、设置、RSS）、`flushes`、`lastMode`、`lastDirty`、`inkPixels`、`frameHash`。模拟器使用内存文件系统，每次运行重置。

### A7 LX106 模拟网络与传书

在 Linux 上解出 A7 日用包 `A7-daily-v1.17.1-rc1` 到独立目录，保留包内的 `rom.bin`、`sim/` 和 `bin/a7-display`。从仓库根目录执行：

```sh
(cd firmware && python -m platformio run -e a7_sim)
python tools/run_a7.py /path/to/A7-daily-v1.17.1-rc1 --transfer
```

模拟器进入传书后，用浏览器打开 `http://127.0.0.1:8080/`，输入模拟屏幕上的六位配对 PIN。在 Web 控制台的文件页打开 `/books/`，上传一本 TXT，再下载核对。退出传书后在模拟器的文件页打开该书并翻页。再次启动可从同一模拟 Flash 打开已上传的书。

省略 `--transfer` 可从首页手动进入传书。左右方向键短按为上一项、下一项，按住约一秒松开为返回、确认。加 `--headless` 可通过 stdin 发送按键，stdout 输出 PBM。默认存档位于 `firmware/sim_out/a7-network/flash.json`，可用 `--state-dir` 选择独立实例。正常关窗或输入 `q` 保存模拟 Flash。若端口被占用，终端会显示错误，释放端口后重新进入传书。

使用 `--sd` 挂载测试用 MicroSD 镜像。用同一个独立存档先挂载镜像并打开图片，再省略 `--sd` 冷启动以检查缺卡提示。再次携带同一个镜像启动，检查“最近图片”能否打开原图。

```sh
python tools/run_a7.py /path/to/A7-daily-v1.17.1-rc1 --headless \
  --state-dir /tmp/inkslip-hw05-sim --sd /path/to/test-card.img
```

只有测试目录时，可改用 `--sd-dir /path/to/test-card`，例如在目录下准备 `books/demo.txt`，从“文件 -> SD 分区 1 -> books”打开。保留日用包的 `bin/a7-mkfat32` 或 `tools/mkfat32.py`。目录中不要放符号链接，`--state-dir` 必须位于测试目录之外。每次启动都会重建 `<state-dir>/sd_auto.img`，不回写源目录；需要保留卡上改动时请先复制镜像，后续改用 `--sd`。两个选项互斥。启动日志 `sd=0 parts=0` 可能只是尚未探卡，以进入“文件”后的分区和实际读取为准。

**可选的 A7 长书目录回归**：复用已编译的 `a7_sim`，在 Linux 上从仓库根目录运行下面的命令。确认 `/dev/shm` 有足够空间（测试卡约 36 MiB，另需少量模拟 Flash、日志和截图空间）。也可以省略 `TMPDIR` 使用系统临时目录。

```sh
TMPDIR=/dev/shm ionice -c 3 nice -n 19 python -B tools/check_a7_toc.py /path/to/A7-daily-v1.17.1-rc1
```

脚本在独立临时目录内生成 135 章 TXT 和空白模拟存档，通过 `--headless --sd-dir` 发送 16 次按键。进入第 1 章后，打开目录并按上一项，环绕至“加载后续章节”，连续两次确认应读到带多行 `MMMMMMMMMM` 的第 65 章。再次打开目录，上一项选中“加载前面章节”，两次确认应返回第 1 章。检查去掉底栏的正文逐字节一致、按键识别、队列溢出与面板错误。结束后自动清理。测试使用实时时长模拟长短按（约 1 分钟），主机负载过高时可能报告按键识别不匹配。

在 Web 控制台将 Wi-Fi 设置为开放网络 `InkSlip-Sim`。天气选择自定义 HTTP，地址填 `http://weather.sim/current`。RSS 中继填 `http://relay.sim/feed`，密钥填任意非空测试值，订阅源可填 `https://example.invalid/feed`。这两个主机使用本机样本。RSS 按 A7RSS2 先取目录，再按 ID 取单篇。其他出站 HTTP 请求会由模拟器转发，请勿使用真实密钥。模拟校时读取主机 Unix 秒。可另存多个模拟网络，从设备“系统与硬件”跨页切换，重启后检查网页选中项，再在时钟、天气和 RSS 中验证。模拟镜像仅供 A7 LX106 使用。

### 实时渲染

使用 `--live` 进入实时模式：

```powershell
.pio/build/native_sim/program.exe --live --viewport 296x128 --fps 30
```

实时模式每帧执行 `AppRuntime::tick()`、`AppRuntime::render()` 和模拟面板 `flush()`。Windows 使用 GDI 窗口显示单帧 framebuffer，Linux/macOS 使用交互式终端并将画面缩小为 ASCII 字符。方向键或 WASD 发送 `Prev/Next`，Enter/Space 发送 `Confirm`，Esc/B 发送 `Back`，H 发送 `Home`，Q 退出。`--scale N` 仅影响 Windows 窗口，`--fps N` 支持 1–120；`--script` 可用于启动时预先导航。

## 嵌入式构建与资源预算

```sh
cd firmware
python -m platformio run -e esp8266 -e esp8266_net
python -m platformio run -e esp32 -e esp32c3 -e esp32s3
cd ..
python tools/check_budget.py esp8266 esp8266_net --check --top 15
python tools/check_budget.py esp32 --check --top 10
python tools/check_budget.py esp32c3 --check --top 10
python tools/check_budget.py esp32s3 --check --top 10
```

预算脚本基于 `firmware.bin` 字节数与 ELF 段检查门禁，对比前后请保持环境与工具链一致，上限见[架构蓝图](architecture-v2.md#资源预算)。

[PlatformIO 链接脚本](../firmware/scripts/link_flags.py) 在 ESP8266 和 A7 模拟固件上移除强制链接浮点文本转换的参数，在 ESP32 系列上选择 Newlib Nano。主机测试的 libc 支持浮点格式化，无法据此确认设备也能显示 `%f`。新增小数显示时请复用定点格式化，例如 `WeatherStore::formatTenths`。

ESP8266 和 A7 通过 [esp8266_lto.py](../firmware/scripts/esp8266_lto.py) 对项目库及平台实现启用 LTO。`main.cpp` 单独编译以控制栈帧。更换工具链后从空构建目录重编，按 [ADR-0031](adr/0031-esp32-flash-budget.md) 核对 `firmware.map` 和 ELF，确认 LTO 代码与 API 字符串位于 Flash，`gRuntime`、`gFb` 位于零初始化段。还要用 `xtensa-lx106-elf-objdump -t -C` 核对 SdFat 的 `lookupTable` 和 `mapTable` 位于 `.irom0.text`，用 `-d -C` 确认 `toUpcase` 对表使用对齐的 `l32i` / `l32i.n` 而不是 8/16 位加载。

三个 ESP32 目标都启用 LTO，通用板型启用 SD 时须移除 `INKSLIP_UTF8_FILENAMES_ONLY`。C3 的寄存器保存与内联选项见 [ADR-0036](adr/0036-rss-reading.md)。

## Web 控制台

在仓库根目录执行（仓库不跟踪 `package-lock.json`）：

```sh
npm --prefix web install --no-package-lock
npm --prefix web run typecheck
npm --prefix web test
npm --prefix web run build:fw
node tools/check_web.mjs
```

`build:fw` 生成离线单文件并更新 `firmware/src/net/web_ui_html.h`（严禁手改）；`check_web.mjs` 校验单文件内联、gzip < 60 KB 预算及固件头同步。

## 提交前检查

1. 核对 `git status --short` 与 `git diff --check`，按[仓库约定](../AGENTS.md)运行受影响范围的全部检查（HAL / 跨平台改动须覆盖四个嵌入式目标）。
2. 边界、格式或架构取舍变更时同步[术语表](../GLOSSARY.md)、[ADR 索引](adr/README.md)与[架构蓝图](architecture-v2.md)，不覆盖历史实测数据。
3. 报告验证结果时区分 `PASS` / `FAIL` / `BLOCKED` / `NOT RUN` / `PENDING HARDWARE VALIDATION`；切勿提交 `.pio/`、设备备份或含凭据的截图。
4. 提交信息遵循 Conventional Commits：`<type>(<scope>): <中文动词开头的摘要>`（<= 72 字符，无句末标点）。
