# InkSlip v2 标准字库与阅读保存优化验收（2026-12-31）

## 当前总目标与验收标准

在匹配的 ESP8266 A7 上双读备份并校验，只升级正式应用，复位前确认其余扇区未变，验证已有配置启动、翻页和重开续读。**已完成授权范围内的实机短测与离线收尾。用户已结束本次实测，串口已关闭。** 以下两轮优化记录保留作历史对照。

## 已完成改动清单

- `tools/device.py` 的 `FLASH_IDS` 识别实测的 `20 40 16` 和 `5E 40 16`。`main` 在 `flash --backup` 写前比对整片，写后先校验程序，再核对程序末扇区之后的区域，全部通过才复位。
- `tools/test_device.py` 的 `test_application_upgrade_checks_target_and_preserves_other_sectors` 覆盖两种型号、错误容量、未知型号、整片及保留区不一致、整扇区与跨扇区写入，按顺序检查每一步及失败时的停止位置。
- [部署指南](docs/deployment.md) 更新升级命令、串口复位提示、Flash 门槛和 `fontBytes` 含义。[硬件验证记录](docs/hardware-validation.md#2026-12-31-标准字库与阅读保存优化复测) 分列实机、模拟条件与结果。本次离线收尾未改固件。

## 已运行验证与真实结果

- **PASS 单板升级**。两份 4 MiB 备份逐字节、SHA-256 和写前设备摘要一致。正式 `esp8266` BIN 为 789,712 B，静态 RAM 51,252 B。应用校验通过，复位前 `0x0C1000` 至 `0x3FFFFF` 与备份一致，包含 LittleFS。三次启动均读到原配置。
- **PASS 实机短测**。用户确认文件界面复位为手动操作。前翻 6 次后返回首页，再次续读页码正确，未发现漏键。第 5 次翻页后栈余量 1,248 B，重开后 1,168 B。阅读最低空闲堆 25,432 B，最大连续块最低采样 25,752 B。重开后约 81 秒内 11 次采样稳定。无面板失败、超时、命令溢出或 WDT 复位。一次返回首页全刷为 2,665 ms，原因未测定。
- **PASS A7 LX106 模拟存档复核**。UTF-8 和 UTF-16LE 各前翻 50 次，首尾开关菜单、重启续读第 51 页及回翻再前翻均逐帧一致。每份存档各 10 条 v4 BookState 通过身份、校验和与编码边界检查。两张模拟卡摘要不变。UTF-8 初次开菜单曾报 `RuntimeError: ('action c', 5, 6, [])`，独立存档完整重跑通过。
- **PASS 测试与构建**。根目录 `python tools/test_device.py` 3/3、`python tools/test_drivers.py` 4/4。在 `firmware/` 运行 `python -m platformio test -e native_test` 167/167、`python -m platformio run -e native_sim`、`python ../tools/check_sim.py .pio/build/native_sim/program` 双尺寸通过。`python -m platformio run -e esp8266 -e a7_sim -e esp32 -e esp32c3 -e esp32s3 -j 9` 通过，五份 BIN 摘要与复核前相同。根目录 `python tools/check_budget.py esp8266 esp32 esp32c3 esp32s3 --check --top 2` 全部通过，数值见下方第二轮表格。
- **PASS 离线产物**。在临时构建目录执行 `tools/device.py` 的 `images` 流程。正式镜像头、eboot CRC、链接分区和资源镜像解包回读通过。独立生成的 9,048 字形 ROM 数据逐字节一致。根目录 `python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`python tools/gen_ui_assets.py --check`、`node tools/check_web.mjs`、`git diff --check` 通过。Web 重新构建和单测 **NOT RUN**，未改 Web 或嵌入头。

## 未完成事项与下一步第一条指令

1. 本次工作已收尾。接手先运行 `git status --short --branch && git diff --stat`，保留两轮优化与本次验收改动。无需重新连板、刷写或重复已完成的测试。
2. **PENDING HARDWARE VALIDATION**。若另行安排实测，按 HW-04、05、08、09、10 补测首页连续静置 60 秒、空白配置、实机 50 次翻页与菜单、写保护重试、卡内容比对、休眠唤醒、扫码和无线传书。ESP32 系列另需适配板验证 OTA 中断与恢复。

## 关键约束与已排雷结论

分支 `v2`，HEAD `089ba14`。未提交、未推送，保留未跟踪的 [ADR-0043](docs/adr/0043-rom-font-and-static-ram.md)。实机仅刷正式应用，未写资源镜像。`a7_sim` 仅供模拟。保留本机忽略目录中的私有备份，勿在交接或日志中披露设备标识、凭据和书名。重新开串口可能使板子复位。上次约定的实测已结束，本次离线复核未打开串口。

---

# InkSlip v2 RAM 与 ROM 优化第二轮

## 当前总目标与验收标准

以第一轮未提交版本为基线，降低 ESP8266 阅读保存路径的栈占用，四个目标的 BIN 与静态 RAM 均须下降，保留字形、分页、任务槽、队列和持久化格式，全部适用软件检查通过。

**第二轮软件验收 PASS，实机 PENDING HARDWARE VALIDATION。** 分支 `v2`，HEAD 为 `089ba14`。保留工作区两轮未提交改动和未跟踪的 [ADR-0043](docs/adr/0043-rom-font-and-static-ram.md)。本节以最终镜像复测为准，第一轮与更早记录保留在下方。

## 已完成改动清单

- `firmware/lib/reader/text_paginator.{h,cpp}` 的 `LineSpan` 缩至 4 B，`PageLayout::lineStart` 从 32 位页首还原行首。`firmware/lib/apps/{reader_render,rss_screen}.cpp` 使用排版时计算的对齐标志。保持每页 24 行、每行 80 个字符。
- `firmware/lib/core/{cooperative_task,command_queue}.h` 移除任务槽未读回的进度和状态，提供命令入队辅助函数。`firmware/lib/runtime/app_runtime.cpp`、`firmware/lib/apps/reader_screen.{cpp,h}` 和 `firmware/lib/apps/reader_render.cpp` 缩短临时命令的栈占用，独立生成 `showBookInfo` 的文本。
- `firmware/lib/vfs/{mount_table,record_store}.{h,cpp}` 让 `VfsReadStream` 和 `VfsRecordStore` 复用自持的规范化路径，`makePath` 追加固定后缀。每次访问重新检查挂载，改名验证两端和写保护。公开入口仍规整输入。
- `firmware/lib/services/config_store.cpp` 的 `loadSingleFile` 检查文件后才进入 `parseConfigFile`，避免文件状态查询与解析缓冲同时占栈。
- `firmware/test/test_{apps,input_services,reader,runtime,vfs}/test_main.cpp` 覆盖翻页保存与写保护重试的持久记录回读、配置主文件缺失和为空、64 KiB 后的 UTF-16 排版、任务进度与取消、命令复制与溢出，以及卸载、重挂、跨卷和最长路径。更新 `docs/architecture-v2.md`、`docs/adr/0043-rom-font-and-static-ram.md` 及本文件。

## 已运行验证与真实结果

**构建与预算 PASS**　在 `firmware/` 运行 `python -m platformio run -e esp8266 -e a7_sim -e esp32 -e esp32c3 -e esp32s3 -j 9`，根目录运行 `python tools/check_budget.py esp8266 esp32 esp32c3 esp32s3 --check --top 20`。表中单位为 B。标准字库为 9,048 字形。ESP8266 相对原始 `089ba14` 合计节省 29,616 B BIN 和 1,256 B 静态 RAM。

| 目标 | BIN 第一轮 → 第二轮 | Flash 余量 | 静态 RAM 第一轮 → 第二轮 | RAM 余量 |
| --- | ---: | ---: | ---: | ---: |
| ESP8266 | 789,904 → 789,712 | 35,288 | 51,368 → 51,252 | 1,996 |
| ESP32 | 1,151,056 → 1,150,304 | 54,696 | 74,296 → 74,176 | 40,512 |
| ESP32-C3 | 1,164,016 → 1,163,984 | 41,016 | 58,036 → 57,924 | 56,764 |
| ESP32-S3 | 1,096,352 → 1,095,536 | 109,464 | 73,948 → 73,828 | 40,860 |

- **测试 PASS**　在 `firmware/` 运行 `python -m platformio test -e native_test`，167/167。根目录 `python tools/test_drivers.py`，4/4。原生测试在退出前读回 BookState，确认第 5、10 次保存成功，第 15 次只读失败保留上一次记录，第 20 次重试成功。
- **模拟 PASS**　在 `firmware/` 运行 `python -m platformio run -e native_sim` 和 `python ../tools/check_sim.py .pio/build/native_sim/program`，296×128 与 400×300 通过。ASan、UBSan 下对照 80,817 页和 1,938,801 行一致。两种内置字库、外置 RFNT 和 318 组二维码对照均通过。
- **生成物 PASS**　根目录 `python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`python tools/gen_ui_assets.py --check`、`node tools/check_web.mjs`、`git diff --check`。Web 重新构建与单测 NOT RUN，未改 Web 或嵌入头。
- **A7 LX106 PASS**　最终模拟 BIN 为 784,208 B。阅读与重开 19 帧、前翻 10 页再回翻 10 页并重开 29 帧、菜单 25 帧逐字节一致。20 次翻页的 4 条 v4 记录校验通过且与基线相同，模拟 SD 校验值不变。传书 18 帧中 14 帧相同，另 4 帧只在会话字段和相应二维码区域变化。STA 控制台 HTTP 200，AP 切换和退出通过。
- **栈与堆**　ESP8266 第五次翻页改名分支的六个栈帧合计 1,472 → 1,008 B，未含后端与中断。A7 最低栈余量分别为短程阅读与重开 800 → 1,168 B，20 次翻页与重开 784 → 1,216 B，菜单 1,312 → 1,664 B，传书 1,312 → 1,424 B。阅读最低空闲堆 25,152 → 25,272 B，最大块最低采样 25,792 → 25,912 B。空白存档启动栈余量 1,312 → 1,664 B，**同一份已有配置重启 1,152 → 1,136 B**。详细对照见 ADR-0043。

## 未完成事项与下一步第一条指令

1. 软件验收已完成。下次先执行 `git status --short --branch && git diff --stat`，保留两轮改动。缺少已授权的匹配板卡时无需重复实施本轮优化。
2. 获得匹配板卡和明确授权后，按 [硬件验证记录](docs/hardware-validation.md) HW-04、05、08、09、10 对比空白与已有配置启动、SD 中文连续翻页、写保护与恢复、重开页码、真实扫码和无线传书。记录最低堆、最大块、栈余量、按键丢失、翻页延迟及 WDT，核对阅读期间 SD 只读和进度完整性。
3. ESP32 系列另测 OTA 中断、重试和重启后的配置及阅读进度。ESP8266 OTA 保持禁用。

## 关键约束与已排雷结论

- 未提交、推送、打开串口或刷机。`a7_sim` 只用于模拟。未调整预算、编译参数、字形覆盖和按键逻辑。禁止在日志和交接中记录会话凭据。
- 合并 AppRuntime 布尔值没有降低对象大小。单独禁止内联 BookState 保存没有降低嵌套峰值。配置解析与文件查询分开后，已有配置启动时仍比第一轮少 16 B 栈余量。尝试改用 VfsReadStream 后进一步降至 1,120 B，未采用。
- 基线与候选的按键脚本都曾超时。最终镜像阅读与菜单分别出现过 `RuntimeError: ('action b', ...)` 和 `RuntimeError: ('action p', ...)`，独立存档完整重跑通过。传书旧脚本的固定坐标曾报 `AssertionError: (2, 21067)`，复核时按实际布局及数字字形的着墨范围检查。未解码或记录配对码。
- 第一轮基线产物位于 `/tmp/inkplus-memory-round2-base-0nr808/`。最终临时验证目录 `/tmp/inkplus-round2.80FIB8pu/recheck-LJhb5V/final/` 含 `report.log`、`boot.log`、`native.log`、`a7/verify_frames.py`、`a7/check_records.py` 与独立模拟结果。原生排版和字库对照见其上一级目录。临时目录可被系统清理。

---

# InkSlip v2 RAM 与 ROM 优化第一轮（2026-12-31）

## 当前总目标与验收标准

优先降低 ESP8266 的静态 RAM 和固件 BIN 占用，同时让 ESP32、ESP32-C3、ESP32-S3 在相同配置下也有净收益。保留功能、9,048 个标准字形、缓存和队列容量，四目标均须通过既有资源预算与适用回归测试。

**第一轮软件验收已通过，实机验证待完成。** 分支 `v2`，基线和当前 HEAD 均为 `089ba14`。优化尚未提交。除本交接外有 22 个已跟踪文件改动和 1 个未跟踪的 ADR。接手时保留全部工作区成果。下方的时钟及更早记录仅供查阅。

## 已完成改动清单

- `tools/gen_builtin_fonts.py` 的 `encode_columns`、`generate_emergency_font` 和 `firmware/lib/gfx/emergency_font.cpp`、`firmware/lib/gfx/emergency_font.h` 的 `EmergencyFont` 按左 4 列、右 7 列分别去重。每 16 个字形一组，`columnIndex` 和 `rowBits` 定位并恢复单个字形，测宽不解码位图。
- `firmware/lib/gfx/qr_code.cpp`、`firmware/lib/gfx/qr_code.h` 的 `QrCode::encode` 和 `isFunction` 按坐标判断功能区、直接构造字节码字，只清零有效网格。版本表移入 Flash。`firmware/lib/apps/apps_registry.cpp` 的 `registerAllApps` 逐个构造描述符，避免重复的常驻初始化数据。
- `firmware/lib/runtime/app_runtime.cpp`、`firmware/lib/runtime/app_runtime.h`、`firmware/lib/runtime/screen.h` 和 `firmware/lib/apps/reader_screen.cpp` 移除 `AppState::pendingBookPath`。`pushScreen`、`replaceScreen` 仅在 `onEnter` 期间通过 `ScreenContext::requestedBookPath` 借用命令路径。Reader 自持路径供恢复使用。
- `firmware/lib/reader/text_paginator.h` 将 `LineSpan` 从 12 B 缩至 8 B，保留每页 24 行和每行 80 个字符的容量。`firmware/lib/reader/book_repository.cpp` 的 `bindBookStateStore` 在写入前结束临时路径缓冲的生命周期，保留旧路径记录回退和身份校验。
- `tools/gen_i18n.py` 的 `generate_fw_source` 和生成文件 `firmware/lib/services/i18n_generated.cpp` 将 8 个轮换槽按最长 UTF-8 文案加结束符定宽，当前每槽 52 B，校验上限仍为 64 B。
- `firmware/test/test_apps/test_main.cpp` 增加 `test_open_book_path_is_scoped_to_reader_entry`。`firmware/test/test_gfx/test_main.cpp` 增加 `test_qr_byte_mode_version_boundaries_and_reuse`。`firmware/test/test_m0_foundation/test_main.cpp` 增加 `test_rom_font_reconstructs_repeated_and_unique_columns`。`firmware/test/test_reader/test_main.cpp` 增加 `test_line_span_keeps_full_length_and_break_across_window` 和 `test_book_repository_rebinds_to_legacy_state_after_invalid_primary`。
- 新增 [docs/adr/0043-rom-font-and-static-ram.md](docs/adr/0043-rom-font-and-static-ram.md)，目前未跟踪。同步 `docs/adr/README.md`、`docs/architecture-v2.md`、`GLOSSARY.md` 和 `tools/fonts/fusion-pixel/README.md`。本次交接仅更新 `HANDOFF.md`。

## 已运行验证与真实结果

**构建与预算 PASS**　在 `firmware/` 运行 `python -m platformio run -e esp8266 -e esp32 -e esp32c3 -e esp32s3 -e a7_sim`。基线与优化版均在独立空目录构建，优化版与工作区的 BIN 大小、静态 RAM 和各段大小一致。根目录运行 `python tools/check_budget.py esp8266 esp32 esp32c3 esp32s3 --check`，写交接时再次通过。以下单位均为 B，余量按构建门槛计算。

| 目标 | BIN 基线 → 当前 | Flash 余量 | 静态 RAM 基线 → 当前 | RAM 余量 |
| --- | ---: | ---: | ---: | ---: |
| esp8266 | 819,328 → 789,904 | 35,096 | 52,508 → 51,368 | 1,880 |
| esp32 | 1,180,240 → 1,151,056 | 53,944 | 74,520 → 74,296 | 40,392 |
| esp32c3 | 1,192,992 → 1,164,016 | 40,984 | 58,260 → 58,036 | 56,652 |
| esp32s3 | 1,125,408 → 1,096,352 | 108,648 | 74,172 → 73,948 | 40,740 |

ESP8266 节省 29,424 B Flash 和 1,140 B 静态 RAM。`.rodata` 减少 820 B，`.bss` 减少 320 B，`.data` 和 IRAM 不变。ELF 显示 `drawQrCard` 栈帧 640 → 464 B，`persistProgress` 304 → 240 B，`dispatchEvent` 144 → 160 B。

- **原生测试 PASS**　在 `firmware/` 运行 `python -m platformio test -e native_test`，最终 163/163。根目录 `python tools/test_drivers.py` 通过 4/4。
- **原生模拟 PASS**　在 `firmware/` 运行 `python -m platformio run -e native_sim` 和 `python ../tools/check_sim.py .pio/build/native_sim/program`，296×128、400×300 均通过。
- **生成与检查 PASS**　根目录运行 `python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`python tools/gen_ui_assets.py --check`、`node tools/check_web.mjs` 和 `git diff --check`。Web 源码和嵌入头未修改，Web 重新构建与单测 NOT RUN。
- **逐项对照 PASS**　ASan、UBSan 下遍历 U+0000 至 U+10FFFF，标准字库 9,048 字形从 148,229 B 降至 119,576 B，精简字库 534 字形从 10,328 B 降至 10,190 B。两套字库各自的覆盖、字宽、尺寸、偏移、像素和标识不变。标准外置 RFNT 逐字节一致。三种输入模式各测 1 至 106 B，318 组二维码矩阵一致。
- **A7 LX106 模拟 PASS**　使用独立存档和模拟 SD。前翻 4 页、回翻 4 页、再翻一页退出，重开精确恢复第二页。阅读 19 帧和菜单 25 帧逐字节一致，SD 镜像校验值未变。传书 18 帧中 14 帧一致，其余 4 帧仅会话配对码、热点信息和对应二维码区域变化。STA 返回 HTTP 200，控制台内容与本地构建一致，AP 二维码双向切换和退出通过。

| A7 流程 | 最低空闲堆 | 最大连续块最低值 | 最低栈余量 |
| --- | ---: | ---: | ---: |
| 阅读与重开 | 24,000 → 25,152 | 24,640 → 25,792 | 944 → 992 |
| 传书 | 22,304 → 23,456 | 22,064 → 23,216 | 1,216 → 1,312 |

**实机 PENDING HARDWARE VALIDATION**　未打开串口或刷写设备。最低空闲堆包含刷新期间的采样，最大连续块仅在遥测上报时采样。尚无实机翻页耗时、Wi-Fi 堆栈或 OTA 峰值结论。

## 未完成事项与下一步第一条指令

1. 若继续第二轮优化，先在根目录执行 `git status --short --branch && git diff --stat && python tools/check_budget.py esp8266 esp32 esp32c3 esp32s3 --check --top 20`。阅读 ADR-0043，保存当前未提交版本的 ELF、MAP 和 BIN 作为新基线。缺少产物时先按上方命令构建。
2. 优先检查 ESP8266 的 `gRuntime`、`gReader` 与第 5 次翻页自动保存时的嵌套栈开销。分别测量静态 RAM、BIN、运行堆和栈。用相同字库及配置复跑上方回归，避免重复实施第一轮优化。
3. 有匹配板卡和明确授权后，按 [docs/hardware-validation.md](docs/hardware-validation.md) 复测 SD 中文翻页延迟、进度恢复、扫码、真实无线传书及 ESP32 系列 OTA。记录最低空闲堆、最大连续块、最低栈余量，检查错误恢复和进度完整性。

## 关键约束与已排雷结论

- 保留未提交和未跟踪文件。未经授权不提交、推送、开串口或刷机。`a7_sim` 仅供模拟。不要记录凭据或传书会话中的敏感内容。
- 构建门槛以 `tools/check_budget.py` 为准。`resource_budget.h` 中的原始 Flash 目标值与 ADR-0040 后的标准固件门槛不同。本轮没有修改任何预算或编译参数。使用相同的更纱黑体 SC 补齐 214 字，避免因缺字产生虚假体积收益。`emergency_font_data.inc` 由构建钩子生成，受 Git 忽略。
- 最初样书正文重复导致基线报 `AssertionError: (0, 83)`。改用每页内容不同的中文测试文本，保留原断言。两版模拟器都曾出现 `RuntimeError: ('action c', ...)` 等按键超时。改为每 40 ms 重申按下状态、只释放一次后，两版都完成 25 帧对照。未修改固件按键逻辑。
- 本机临时验证目录 `/tmp/inkplus-memory.joCI22dU/verify-dMFJw2/` 保留 `base.json`、`clean.json`、`final.json`、`exhaustive.sh` 与 `retest/` 下的模拟脚本和结果，可能被系统清理。长期依据见 ADR-0043 与仓库测试。

---

# InkSlip v2 桌面时钟优化（2026-12-31）

## 当前总目标与验收标准

优先突出默认和极简时钟的时间，保留顶栏、日期、温湿度、天气及按键行为，两种屏幕上的局刷须与全绘逐字节一致，四目标通过既有资源预算。[双尺寸前后对照图](firmware/sim_out/clock-comparison.png)、[当前布局](firmware/sim_out/clock-layouts.png)与[40 组界面对照页](firmware/sim_out/ui-review.html)在本机，均为 Git 忽略的模拟输出。

## 已完成改动清单

- `firmware/lib/apps/clock_screen.cpp` 的 `clockLayout`、`minuteBounds`、`ClockScreen::onEvent` 与 `render` 共用数字和文字区域。默认布局分列显示天气与室内温湿度，缺传感器时天气占满底栏。极简布局将日期放在放大的时间下方。296×128 两版字高由 66 px 改为 70 和 77 px，400×300 由 88 px 改为 99 和 104 px。
- `firmware/lib/apps/utility_screens.h` 移除时钟重复缓存的室内数值，复用 `AppRuntime::recordIndoorReading` 维护的采样世代。`firmware/lib/runtime/app_runtime.cpp` 的 `notifyWeatherUpdated` 保留世代更新与顶栏同步，内容由时钟或天气在下一次 Tick 按可见区域失效。
- `tools/gen_ui_assets.py` 与生成的 `firmware/lib/gfx/display_numerals.{h,cpp}` 复用原始字形，按实际着墨范围居中冒号和未校时横线。基于原有 Segoe UI Bold 重新生成，大小两套位图与改动前逐字节相同。
- `firmware/test/test_apps/test_main.cpp`、`firmware/test/test_gfx/test_main.cpp`、`tools/check_sim.py` 覆盖双尺寸字高、标点、长天气与湿度、传感器变化、天气更新、按键切换和局刷范围。更新 `docs/{architecture-v2,development,user-guide}.md`、`docs/adr/{0034-clock-layouts,README}.md` 和 `docs/images/clock_296x128.png`。

## 已运行验证与真实结果

- PASS 在 `firmware/` 运行 `python -m platformio test -e native_test`（158/158）、`python -m platformio run -e native_sim`、`python ../tools/check_sim.py .pio/build/native_sim/program`。修复前天气入口触发过大重绘，错误为 `Expected 111 Was 18`。切回默认后相同历史读数漏刷曾报 `Memory Mismatch. Byte 4238 Expected 0xF8 Was 0xFF`。修复后两项通过。
- PASS 主机按每分钟推进一次，其他状态固定，清屏间隔设为 120 分钟。两尺寸两模式共 5,760 次局刷或定时清屏均与全绘逐字节一致。各组合 24 小时有 1,428 次局刷、12 次定时清屏。下表以 10:00 至 11:00 整整 60 次提交为准，面积为对齐窗口累计像素数。

| 尺寸与模式 | 分钟个位局刷窗口 | 一小时面积改动前 → 最终 | 变化 |
| --- | --- | ---: | ---: |
| 296×128 默认 | 64×72 | 312,832 → 311,040 | -0.6% |
| 296×128 极简 | 64×80 | 315,200 → 350,080 | +11.1% |
| 400×300 默认 | 80×104 | 522,240 → 569,088 | +9.0% |
| 400×300 极简 | 88×104 | 494,592 → 625,664 | +26.5% |

- PASS 根目录 `python tools/test_drivers.py`（4/4）、`python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`python tools/gen_ui_assets.py --check`、独立生成数字文件比对、`node tools/check_web.mjs` 和 `git diff --check`。Web 构建与测试 NOT RUN，本次时钟任务未修改 Web 或嵌入头。
- PASS 在 `firmware/` 运行 `python -m platformio run -e a7_sim -e esp8266 -e esp32 -e esp32c3 -e esp32s3 -j 9`，根目录 `python tools/check_budget.py esp8266 esp32 esp32c3 esp32s3 --check --top 2`。基线为下方界面优化后的实际产物，单位 B。

| 目标 | BIN 基线 → 本次 | Flash 预算余量 | 静态 RAM 基线 → 本次 | RAM 预算余量 |
| --- | ---: | ---: | ---: | ---: |
| esp8266 | 819,648 → 819,328 | 5,672 | 52,496 → 52,508 | 740 |
| esp32 | 1,180,448 → 1,180,240 | 24,760 | 74,520 → 74,520 | 40,168 |
| esp32c3 | 1,193,168 → 1,192,992 | 12,008 | 58,268 → 58,260 | 56,428 |
| esp32s3 | 1,125,632 → 1,125,408 | 79,592 | 74,172 → 74,172 | 40,516 |

- PASS A7 LX106 以 813,792 B 模拟固件和独立存档完成 38 次按键、41 帧。两版均核对未校时、手动设置 23:59、切换天气往返、自然跨至 00:00 和日期更新。模拟器 rtc=0，使用软件时钟。模拟采样最低空闲堆 27,904 B，最大连续块最小值 27,904 B，最低栈余量 1,216 B。早期脚本出现按键超时、漏算续读入口和并行构建时长按被判为短按。修正路径并在构建完成后以更长按键间隔复测通过，未修改固件按键逻辑。

## 未完成事项与下一步第一条指令

PENDING HARDWARE VALIDATION。取得匹配板卡和授权后，按 `docs/hardware-validation.md` 的 HW-07、HW-08 复测两种布局的辨识度、真实 RTC 走时、SHT30、分钟进位和跨午夜，记录残影、显像延迟、功耗、最小空闲堆、最大块和栈余量。

## 关键约束与已排雷结论

保留工作区原有未提交改动，未提交、推送、开串口或刷机。模拟窗口面积无法直接推算电流或残影。A7 镜像仅供模拟。大屏极简按 238% 缩放，235% 试排会让分钟个位多跨一个 8 像素区间。临时验证目录 `/tmp/ink-clock.aozV77ph/` 可随系统清理。下方为先前交接。

---

# InkSlip v2 界面信息密度优化交接（2026-12-31）

本节记录相对 `772ef0e` 的未提交改动。软件验收已完成，下面的“双栏外壳阶段”与更早记录仅供追溯。离线[界面对照页](firmware/sim_out/ui-review.html)在本机模拟器输出目录，可切换双尺寸固件、桌面和手机截图。该文件由 Git 忽略，不随固件发布。

## 当前总目标与验收标准

让 Web 五个页面在手机和桌面上完整呈现主要内容，让 296x128 与 400x300 固件界面可读、可操作，保持按键行为、局刷与全绘逐字节一致、离线包和四目标原预算。

## 已完成改动清单

- `web/src/styles/{layout,components}.css` 和 `web/src/panels/{FilesPanel,FontsPanel,DevicePanel}.tsx` 调整侧栏与快捷按钮互斥显示、文件大小列对齐、筛选数量、长文件名与弹窗换行、当前字体摘要和设备预览。`web/src/api.ts` 的 `mockPbm` 改为写入真实换行，修复模拟预览无法解析。
- `web/src/panels/{StandbyPanel,SettingsPanel}.tsx` 调整壁纸与预览、城市搜索、三日预报以及八组设置的排布。壁纸子页重新挂载时重绘画布，保存区显示未保存数或错误数。`firmware/src/net/web_ui_html.h` 由 `npm run build:fw` 生成。
- `firmware/lib/apps/{launcher_screen,files_screen,settings_screen,rss_screen}.cpp` 和 `firmware/lib/uikit/widgets.{cpp,h}` 调整首页图标、续读文件扩展名、列表行高和主次文本宽度。设置六组同屏，RSS 在视口变化后重算列表位置。
- `firmware/lib/apps/{reader_screen,reader_render,reader_menu}.cpp` 与 `firmware/lib/apps/reader_screen_internal.h` 调整菜单摘要和阅读底栏，正文、目录标题、底栏绘制与失效坐标均相对视口。`firmware/lib/uikit/dialogs.cpp` 在无需滚动计数的 ActionSheet 和 OptionPicker 中只失效 3 px 焦点列。
- `firmware/lib/apps/{weather_screen,transfer_screen}.cpp`、`firmware/lib/apps/utility_screens.h`、`firmware/lib/compositor/system_bar.{cpp,h}` 与 `firmware/lib/runtime/screen.h` 调整天气范围、配对信息、顶栏位置及 UTF-8 截断。天气直接从空闲转为错误时也更新状态。
- `firmware/test/test_{apps,compositor_uikit}/test_main.cpp` 增加六组设置循环、天气失败恢复、偏移视口逐行比对、多字节标题、两类弹窗焦点与全绘一致性断言。

## 已运行验证与真实结果

- PASS 在 `web/` 运行 `npm run typecheck`、`npm test`（16/16）、`npm run build:fw`。根目录 `node tools/check_web.mjs` 通过，188,741 B 原文，59,952 / 61,440 B gzip。生成头解压后与 HTML 一致，五个 BIN 各包含一份相同的压缩数据。
- PASS WebKit 模拟数据覆盖中英文、320 至 1440 px 共 17 种宽度、578 个页面状态。另测 7 种宽度的长文件名、筛选、设备预览和壁纸反色后切换便签及天气再返回，预览逐像素恢复。1280 px 中文文件大小列右边缘统一为 777 px，天气面板高度从 1,636 降至 1,105 px。离线对照页 36 组图片均加载成功。
- PASS 在 `firmware/` 运行 `python -m platformio test -e native_test`（157/157）、`python -m platformio run -e native_sim`、`python ../tools/check_sim.py .pio/build/native_sim/program`。双尺寸回归通过。偏移视口测试修复前分别在 RSS、Reader 发生 `Memory Mismatch`，修复后通过。
- PASS 根目录 `python tools/test_drivers.py`（4/4）、`python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`python tools/gen_ui_assets.py --check` 和 `git diff --check`。
- PASS 在 `firmware/` 运行 `python -m platformio run -e a7_sim -e esp8266 -e esp32 -e esp32c3 -e esp32s3 -j 9`，根目录 `python tools/check_budget.py esp8266 esp32 esp32c3 esp32s3 --check --top 2`。四目标的 gRuntime 和 gFb 均在零初始化段。同配置基线与本次结果均以字节计。

| 目标 | BIN 基线 → 本次 | Flash 预算余量 | 静态 RAM 基线 → 本次 | RAM 预算余量 |
| --- | ---: | ---: | ---: | ---: |
| ESP8266 | 818,496 → 819,648 | 5,352 | 52,492 → 52,496 | 752 |
| ESP32 | 1,179,136 → 1,180,448 | 24,552 | 74,520 → 74,520 | 40,168 |
| ESP32-C3 | 1,191,968 → 1,193,168 | 11,832 | 58,268 → 58,268 | 56,420 |
| ESP32-S3 | 1,124,576 → 1,125,632 | 79,368 | 74,172 → 74,172 | 40,516 |

- PASS A7 LX106 用 814,192 B 模拟镜像和两份独立临时存档。文件、RSS 空状态、时钟天气、设置和详情往返共 24 次按键、25 帧。传书路径 17 次按键、18 帧，HTTP 200 且解压后网页逐字节一致。首次误以为默认 STA 可切换二维码，等待新帧超时。复测 STA 保持静态，在模拟设置中关闭自动连接后，热点二维码切换只改变左侧 3,588 个像素，回切整帧一致。两实例均已退出。

## 未完成事项与下一步第一条指令

1. PENDING HARDWARE VALIDATION。确认匹配板卡并取得授权后，按 `docs/hardware-validation.md` 复测设置焦点辨识、长文件名、弹窗关闭、传书扫码、真实 RTC 与天气同步、残影、按键到显像延迟及功耗。记录最小空闲堆、最大连续块与栈余量。
2. 若需复查软件结果，先看 `git status --short` 和本机对照页。临时验证脚本和日志在 `/tmp/ink-ui.gC4MUrlH/verify/`，可随系统清理失效。

## 关键约束与已排雷结论

保留当前工作区，未提交或推送。未开串口、未刷机。A7 仅用于模拟，默认连接模拟 STA，RTC 未就绪。模拟数据不能替代实机电流、残影和内存水位测量。保持单帧、零堆、现有交互与预算，勿手改生成头。

---

# 双栏外壳阶段（历史记录）

本节是当前任务的最新交接，优先于下方固件性能历史。用户要求继续优化其他界面部分，并将范围写入交接文件。目标覆盖 Web 控制台全部页面和固件端主要 Screen / Overlay 的信息布局，充分利用桌面 Web 宽度、296x128 基线屏幕与 400x300 大屏，同时保持离线包、单帧绘制、局刷一致性、内存预算和现有交互不变。

## 当前总目标与验收标准

完成 Web 控制台 Files、Fonts、Standby、Device、Settings 全页面的信息层级、间距、响应式布局和状态摘要优化，并继续检查固件 Launcher、Files、Reader、Settings、Weather、RSS、Transfer、SystemBar 及 Overlay 的可读性和空间利用率。通过 Web 类型检查、Web 测试、离线包预算、固件原生测试、双尺寸模拟器回归、适用目标构建和资源预算检查。没有硬件时把实机显示、残影、刷新耗时和功耗标记为 PENDING HARDWARE VALIDATION。

## 本轮已完成改动清单

- `web/src/app/Console.tsx` 将所有页面包进 `workspace-grid`。宽桌面右侧常驻 `DeviceAsideContent`，持续展示在线状态、Wi-Fi、电量、SD、空闲堆、时钟和常用操作。
- `web/src/components/Shell.tsx` 给快速操作按钮增加 `quick-actions-button` 类。宽桌面使用常驻侧栏时隐藏重复入口，平板和手机仍保留弹窗入口。
- `web/src/styles/layout.css` 将 Web 容器上限从 1080 提升到 1240。大于 1100px 的窗口使用左主内容加 276px 粘性状态栏，1100px 及以下回到单栏，900px 及以下继续使用底部导航。侧栏卡片增加间距和轻量阴影。
- `firmware/src/net/web_ui_html.h` 由 `web/npm run build:fw` 重新生成。禁止手工编辑此生成文件。

## 已运行验证与真实结果

- PASS `cd web && npm run typecheck`
- PASS `cd web && npm test`，16/16
- PASS `cd web && npm run build:fw`，186,507 B raw，59,478 B gzip，低于 61,440 B 限制
- PASS `node tools/check_web.mjs`，离线 singlefile 检查通过
- PASS `git diff --check`
- PASS `cd firmware && python -m platformio run -e esp8266`
- PASS `python tools/check_budget.py esp8266 --check --top 2`，Flash 818,496 / 1,044,464 B，RAM 52,492 / 81,920 B，均低于当前预算
- 未进行浏览器人工截图、真机屏幕观察或串口刷写。当前布局通过构建和自动化检查，实际视觉密度仍需在不同窗口宽度确认。

## 未完成事项与下一步第一条指令

1. 新会话首先执行 `git status --short && sed -n '1,220p' HANDOFF.md`，保留当前 Web 改动和本文件，不重复已完成的双栏壳层工作。
2. 继续检查并优化 `web/src/panels/DevicePanel.tsx`、`FilesPanel.tsx`、`FontsPanel.tsx`、`StandbyPanel.tsx`、`SettingsPanel.tsx`，重点处理卡片头、工具栏、统计块、表单分组、长文本和窄屏折行，让每页在宽屏使用剩余空间，在移动端保持可操作。
3. 检查固件端 `firmware/lib/apps/{launcher_screen,files_screen,reader_render,settings_screen,weather_screen,rss_screen,transfer_screen}.cpp`、`firmware/lib/compositor/system_bar.cpp` 和相关 Overlay，针对 296x128 与 400x300 分别调整信息层级、空白区域、标题/状态组合和列表行高。不得改变持久化格式、输入语义或面板刷新协议。
4. 每组改动后运行适用检查。Web 至少执行 `npm run typecheck`、`npm test`、`npm run build:fw`、`node tools/check_web.mjs`。固件至少执行 `python -m platformio test -e native_test`、`python -m platformio run -e native_sim`、`python ../tools/check_sim.py .pio/build/native_sim/program`，再按改动目标执行交叉构建和 `tools/check_budget.py`。

## 关键约束与已排雷结论

- Web 继续保持离线 SPA、自包含 singlefile、gzip 小于 60 KiB，不引入外部脚本、CDN、完整 CJK 字库或新的依赖。
- `firmware/lib/` 保持纯 C++17、零动态堆分配。遵守单帧缓冲、WorkArena 所有权、局刷与全绘逐像素一致、视口相对绘制和 296x128 / 400x300 双尺寸回归。
- 固件图标只能使用 `firmware/lib/gfx/` 的 Lucide SVG 资源。Web 图标继续使用 `lucide-preact`。UI 文本使用 ASCII 分隔符，保留原始书籍正文。
- 不把主机布局、模拟器刷新面积或栈余量外推为实机功耗、残影或安全余量。没有明确硬件授权时不刷机、不打开串口。
- `firmware/src/net/web_ui_html.h` 只能由 `npm run build:fw` 生成。不要手改生成文件、放宽资源预算或删除功能。
- 当前工作区有历史未跟踪文件 `HANDOFF.md`，本次在文件顶部追加当前交接，下面的历史记录全部保留。

---

# InkSlip v2 墨水屏优化与资源验收（2026-12-31）

本节更新下方交接。基线 `8bda2ce`。用户要求综合优化残影、闪屏、响应和功耗。当前软件验收以本节为准，下方的三项 Flash 超限记录属于历史数据。用户已授权在接近交接点且仍有工作时更新本文件，通知用户并用 Codex TUI 的 create_thread 在同一目录续开，首句「阅读 HANDOFF.md 继续执行」，继续传递这项授权。完成任务后正常结束。

## 当前总目标与验收标准

在保留离线控制台、默认网络栈、分区、字库和预算的前提下，优化 ESP8266 GDEM029A01 / IL3820 的刷新与功耗，核对局刷与全绘的一致性、超时恢复、A7 传书与翻页，四个硬件目标的 BIN 和静态 RAM 均通过原门槛。物理面板残影、响应延迟和电流由实机对照测量。

## 已完成改动清单

下方同日交接中列出的面板、Compositor、RefreshScheduler、SystemBar、ClockScreen、AppRuntime、主循环、遥测和相关测试全部保留。本轮已分为 `f512ac8`、`a61b2e9`、`0767528` 三个提交，连同原有三个本地提交推送到 `origin/v2`，远端分支已核对。交接文件仅保留在本地。

- `firmware/platformio.ini`、`firmware/scripts/{esp8266_lto,link_flags}.py`、`firmware/lib/core/progmem.h`、`tools/gen_schema.py` 与 `firmware/lib/services/{api_contract_generated.h,config_generated.cpp,config_generated.h}` 实现项目局部 LTO、构建目录内的 Flash 链接规则、内联常量段保护和只校验不写入的字段解析。
- `firmware/src/boards/board_select.h`、`firmware/src/platform/{platform_arduino_common,platform_esp32,ota_esp32}.cpp`、`firmware/src/net/time_sync.cpp` 按能力选择外设，ESP32 系列通过 SDK 顺序 OTA、校验后切换启动分区及 UTC 校时。`firmware/lib/{vfs/partition_table.h,reader/document.h,apps/files_screen.cpp}` 仅对无 SD 的通用 ESP32 板型省去旧 FAT 短文件名转换表。
- `firmware/lib/runtime/{work_arena.h,app_runtime.cpp}`、`firmware/lib/services/config_store.{h,cpp}`、`firmware/lib/vfs/mount_table.cpp` 和 `firmware/src/net/transfer_routes_config.cpp` 逐行校验临时文件与旧主记录，移除重复 Config，限制清目录的栈占用，Wi-Fi 扫描借用对齐的传书缓冲。
- `firmware/lib/services/{memo_slip.h,weather_cache.h,weather_cache.cpp}`、`firmware/lib/apps/apps_registry.cpp`、`firmware/src/net/{transfer_routes_media,weather_sync}.cpp` 用 MemoSlipStore::loadRecord/saveRecord 及 WeatherStore::saveValidated 复用传书工作区、校验主备记录和天气快照，维持原持久化格式。ESP8266 的 TransferWorkspace 为 7,232 B，WorkArena 容量仍为 8,140 B。
- `firmware/lib/runtime/app_runtime.{h,cpp}` 的 queueShortcut 将快捷键临时命令留在独立栈帧。`firmware/lib/apps/reader_screen.cpp` 的 turnTo 直接显示保存错误。ESP8266 的 dispatchEvent 栈帧 224 → 144 B，turnTo 176 → 32 B。第 15 次翻页只读失败、第 20 次重试恢复已覆盖。
- `firmware/test/test_{apps,input_services,m0_foundation}/test_main.cpp`、`tools/test_drivers.py`、`tools/driver_tests/{esp32.cpp,esp_ota_ops.h,esp_sntp.h}` 补充字段、主备记录、校时与 OTA 失败重试回归。文档见 `docs/adr/0031-esp32-flash-budget.md` 与 `docs/{architecture-v2,development,hardware-validation}.md`。

## 已运行验证与真实结果

- PASS 固件目录 `python -m platformio test -e native_test` 152/152，`python -m platformio run -e native_sim` 和 `python ../tools/check_sim.py .pio/build/native_sim/program` 双尺寸通过。根目录 `python tools/test_drivers.py` 4/4，ASan + UBSan 同样通过。
- PASS 根目录 `python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`python tools/gen_ui_assets.py --check`、`git diff --check`。`web/` 的 `npm run typecheck`、`npm test` 14/14、`npm run build:fw`、根目录 `node tools/check_web.mjs` 均通过。离线包 61,405 / 61,440 B，生成头不变，五个 BIN 各含一份相同压缩数据。
- PASS 固件目录 `python -m platformio run -e esp8266 -e a7_sim -e esp32 -e esp32c3 -e esp32s3 -j 9`，A7 672,160 B，仅供模拟。根目录 `python tools/check_budget.py esp8266 esp32 esp32c3 esp32s3 --check --top 2`。四目标 gRuntime、gFb 均在零初始化段。ESP8266 和 A7 各 144 个 API 字符串、LUT 和 GB2312 表位于 Flash。基线和最终数值均为字节。

| 目标 | BIN 基线 → 最终 | Flash 预算余量 | 静态 RAM 基线 → 最终 | RAM 预算余量 |
| --- | ---: | ---: | ---: | ---: |
| ESP8266 | 714,736 → 677,728 | 1,172 | 53,100 → 52,440 | 808 |
| ESP32 | 1,065,744 → 1,038,544 | 16,586 | 75,144 → 74,488 | 40,200 |
| ESP32-C3 | 1,089,104 → 1,051,984 | 3,146 | 59,036 → 58,252 | 56,436 |
| ESP32-S3 | 1,022,112 → 984,192 | 70,938 | 75,220 → 74,148 | 40,540 |

- PASS 重跑主机测量。开机和 8 次菜单切换的全刷从 9 次减到 1 次，另有 8 次局刷。时钟每分钟推进一次，清屏设为 120 分钟，固定其余状态，累计一小时的对齐窗口面积降低 78.1%–90.8%。同日下方记录保留原始面积数据。
- PASS 用全新 `PLATFORMIO_BUILD_DIR` 重建 ESP8266，BIN 大小和 ELF 的 .data、.bss、.rodata、.text、.text1、.irom0.text 各段大小与增量构建一致。工具链仍有既有的 LittleFS 未使用函数和 elf2bin.py 转义警告。
- PASS A7 LX106 最终镜像使用 6 份独立存档。两轮各保存 6 个网络、上传并逐字节下载 140,000 B 中文文件名 TXT，返回、确认进入阅读和 5 次往返翻页，各核对 16 个动作与 18 帧，逐次比对原页。最低栈余量分别为 816 和 784 B。另测下载完成立即按返回、进入阅读和回翻，最低 832 B。主页往返文件与时钟天气，最低 1,200 B。满长便签覆盖及天气读写两种顺序，最低 928 和 1,104 B。全部路径的最低空闲堆 17,632 B，最大连续块的最低采样 19,064 B，面板错误、超时和队列溢出均为 0。模拟器已退出，未改用户存档。
- 中间版本的诊断和复测。长链路栈余量曾降到 288 B，连续覆盖 MemoSlip 曾降到 384 B，延长至 10 次翻页时曾降到 528 B。已分别消除重复配置、便签与天气副本，以及快捷键和错误提示的临时命令。较早模拟中曾出现 `timeout key confirm` 或 `timeout key back`，最终独立复测未复现。仍须确认实机按键与资源水位。

## 未完成事项与下一步第一条指令

1. 软件验收已完成，保留当前工作区。无需自动开启重复任务。实机为 PENDING HARDWARE VALIDATION，当前串口无写权限，未使用串口或刷机。
2. 有匹配且已授权的板卡后，按 `docs/hardware-validation.md` 第 4.3 节在相同条件下对比残影、全刷闪烁、按键到显示的实际延迟、BUSY 和功耗。同步检查真实 AP、STA、SD、堆栈、读写失败恢复和低电休眠。ESP32 系列另测 OTA 中断重试及校时。

## 关键约束与已排雷结论

不可将模拟刷新面积、SPI 批数和模拟器栈余量外推为真实电流、时延或实机安全余量。SPI 保留 4 MHz 及既有波形、引脚时序与总线互斥，A7 保留逐字节通道，镜像禁止刷机。ESP8266 的局部 LTO 保留 main.cpp、SDK 和默认 lwIP 配置，禁止启用全局 LTO 导致主循环栈帧膨胀。不要放宽预算或手改生成文件。工作区内的未跟踪脚本、平台适配和驱动测试须与源文件一并保留。临时复测记录在 `/tmp/inkplus-final.8UQCR0fM/` 的 `release-*.log`，随系统清理可能失效。以下为此前的交接原文。

---

# InkSlip v2 墨水屏综合优化交接（2026-12-31）

本节优先于下方历史记录。用户原话「请根据墨水屏的实际情况对固件进行全面优化」，补充「综合优化，兼顾残影、闪屏、响应和功耗」。用户还明确要求「到handoff后请你自动续开新的会话 下一个agent也这样做 但是请告诉我」。后续会话也沿用该授权和要求。达到仓库规定的交接点且仍有任务时，先告知用户，更新本文件，再用 Codex TUI 的 create_thread 在同目录沿用原模型创建一个新会话，首句为「阅读 HANDOFF.md 继续执行」，把自动接续要求继续传下去。告知用户实际创建结果和任务名，旧会话停手，避免并发修改。完成任务后正常结束，无需空转或重复派发。

## 当前总目标与验收标准

以 ESP8266 + 2.9 英寸 GDEM029A01 / IL3820 为主，减少无效刷新与闪屏，兼顾残影、响应和功耗，保留所有功能和资源限额。主机应证明局刷与全绘一致、超时重试和低功耗可用，四目标构建并核对 Flash 和 RAM，残影与电流仅用真机结论。当前刷新、驱动和主机回归已做完，后续优先处理现存 Flash 预算缺口。

## 已完成改动清单

基线 v2 的 8bda2ce（领先 origin/v2 三次提交），开始时仅有未跟踪的 HANDOFF.md，保留下方原有记录。本轮 24 个已跟踪文件有工作区改动，未暂存、未提交。

- firmware/src/panels/panel_il3820.{cpp,h} 的 writeRegion、flush、startPowerOff、tickIdle、pollComplete、failPending、waitIdle 调整为按面板固定尺寸检查输入，在一次 RAM 写入内跨行合并 64 B 字对齐 SPI 批次，A7 保留单字节。BUSY 时释放总线，1 秒异步关升压、4 秒刷新、6 秒镜写抢总线超时统一恢复，处理旧时间戳与计时回绕。
- firmware/lib/core/interfaces.h 的 IPanel::tickIdle 和 firmware/src/main.cpp 的 loop、prepareStandby、setup 传低功耗状态，允许提前关升压。保留画面休眠等待完成后按上次实际提交模式决定清屏，修复四分之一页被截断成零。主循环直接读取 UTC 秒。
- firmware/lib/compositor/compositor.{cpp,h} 的 commit、lastSubmissionWasClean，firmware/lib/compositor/refresh_scheduler.h 的 planAligned，先按对齐脏区合成和像素摘要去重，后累计周期。真变化达到阈值时将整帧提交，无需重绘其余内容。明确要求的全刷保留。异步超时后按当前视口强制全刷。firmware/lib/compositor/system_bar.{cpp,h} 的 BatteryIndicator 和 SystemBar::setState 只在纯图标电量可见宽度变化时更新电池区域，顶栏完全遮挡时跳过 Screen。
- firmware/lib/runtime/app_runtime.cpp 的 needsCleanTransition、pushScreen、popScreen、goHome、replaceScreen、syncScreenChrome 让首页、文件、设置共享按面积计数的周期清屏。开机、阅读和传书等仍全刷。时钟仅按独立分钟设置清屏。
- firmware/lib/apps/clock_screen.cpp 的 clockSize、minuteBounds、refreshCalendar、onEvent、render 和 firmware/lib/apps/utility_screens.h 的 ClockScreen 按本地小时与分钟十位选择刷新一位或两位。firmware/lib/services/telemetry.{cpp,h} 的 Clock::utcSeconds 和 DateTime::fromSeconds 在验证范围后用 32 位算术，避免主循环往返日历转换。
- firmware/platformio.ini、firmware/scripts/link_flags.py 在 ESP8266/A7 仅取消强制保留未使用的 _printf_float 和 _scanf_float，保留启动与异常向量。ESP32 系列继续用 nano.specs 和原有 LTO。单独对照此项省 17,264 B Flash 和 100 B 静态 RAM。
- firmware/test/test_apps/test_main.cpp、firmware/test/test_compositor_uikit/test_main.cpp、tools/driver_tests/{main.cpp,SPI.h} 覆盖整小时变化、跨十位合并、菜单清屏阈值、纯图标电量、屏幕失败回滚、横竖屏反色双 RAM 逐字节核对、短尾包、阻塞和低功耗。docs/adr/0031-esp32-flash-budget.md、docs/architecture-v2.md、docs/development.md、docs/hardware-validation.md 记录取舍和实机复测清单。

## 已运行验证与真实结果

- PASS 在 firmware 执行 python -m platformio test -e native_test，151/151。python -m platformio run -e native_sim 和 python ../tools/check_sim.py .pio/build/native_sim/program，296x128 与 400x300 均通过。
- PASS 根目录 python tools/test_drivers.py 3/3，另用 ASan + UBSan 单独跑 DriverTests.test_esp8266_drivers 也通过。python tools/gen_schema.py --check、python tools/gen_i18n.py --check、git diff --check 均通过。
- PASS 在 firmware 执行 python -m platformio run -e esp8266 -e esp32 -e esp32c3 -e esp32s3 -e a7_sim -j 9，五个构建成功。A7 692688 B 仅编译。既有 SDK 警告 lfs_mlist_isopen 未使用及 elf2bin.py 的转义语法警告。
- FAIL 根目录逐目标 python tools/check_budget.py <目标> --check --top 0。改前已有三个目标超 Flash，未放宽上限。改前 -> 改后 BIN / 静态 RAM，单位 B。ESP8266 714736 -> 698128 / 53100 -> 53004。ESP32 1065744 -> 1066144 / 75144 -> 75128。ESP32-C3 1089104 -> 1089712 / 59036 -> 59020。ESP32-S3 1022112 -> 1022496 / 75220 -> 75204，S3 预算 PASS。真实输出摘要如下。

```
[BUDGET] esp8266  FAIL | Flash  698128 / 1044464 ( 66.8%, budget 678900) | RAM  53004 /  81920 ( 64.7%, budget 53248)
[BUDGET] esp32    FAIL | Flash 1066144 / 1507328 ( 70.7%, budget 1055130) | RAM  75128 / 327680 ( 22.9%, budget 114688)
[BUDGET] esp32c3  FAIL | Flash 1089712 / 1507328 ( 72.3%, budget 1055130) | RAM  59020 / 327680 ( 18.0%, budget 114688)
```

- PASS 主机同源对照。开机加 8 次菜单切换（首页往返文件、设置，重复两轮，默认 10 页间隔）由 9 次全刷变为 1 次全刷加 8 次局刷。固定其余状态且时钟全刷设为 120 分钟，模拟整小时 60 次推进，对齐窗口累计面积 296x128 默认 599040 -> 130944，极简 1704960 -> 349696，400x300 默认 2703360 -> 487424，极简 5898240 -> 540672。每次整帧 RAM 写入批数从 296 到 74，传输字节数不变。
- PENDING HARDWARE VALIDATION。当前账户没有串口读写权限，未开串口、未刷写。真实残影、按键延迟、功耗、运行堆与栈水位未知。见 docs/hardware-validation.md 第 4.3 节。

## 未完成事项与下一步第一条指令

1. 先执行 git status --short 与 git diff --stat，读完本文件和关键改动，保留工作区。下一阶段围绕固件 Flash 占用，先用当前四个目标的 ELF/BIN 和工具核实关键体积来源。避免重复实现本轮刷新优化。
2. 在保留现有功能、离线 Web、资源、分区及预算的前提下，找可量化、低风险的共用代码和数据去重机会，优先 ESP8266 还差 19228 B，同时 ESP32 差 11014 B、C3 差 34582 B。无法安全全部消除时明确报告余量及原因，勿无限续开同一事项。
3. 改动后重跑适用验证，保持下一次硬件复测清单，向用户汇报真实结果。不得未经授权刷写或提交。

## 关键约束与已排雷结论

遵守 AGENTS.md，纯 C++17 核心零堆，单帧缓冲，ESP8266 局部缓冲不超过 256 B，共享 GPIO 通过 BusGuard。波形、VCOM、SPI 频率和既有引脚时序保持原样。不把主机刷新面积等同真实节电或残影。不放宽资源门槛，不删除功能，不手改生成物。试验过 ESP8266 全局 LTO，遇到归档符号、IRAM 选择和链接器内部错误。临时单独对核心做 LTO 并在副本中调整链接区后静态 RAM 54304 B 超预算，已排除。ESP32 单独尝试关闭 RTTI、展开表没有收益。临时对照数据在 /tmp/inkplus-panel.BKUjDAy9/ 的 before.log、verify.log、windows.cpp、windows.log、finaldriver.log 和四个原始 ELF，可能被清理。size 子目录为临时试验副本，勿直接套用其配置。下方为未改动的历史记录。

---

# InkSlip v2 固件体验、性能与体积优化交接（2026-12-27）

## 当前总目标与验收标准

保留现有功能、双语、离线网页和资源预算，修复翻页与旋转问题，减少无效重绘，并使四个目标的 BIN 都小于体验优化后的基线。代码与主机验收已完成，实机验证待安排。

## 已完成改动清单

分支 `v2`，基线 `630703d`，本会话改动未提交。以下记录优先于后面的历史交接。

- `firmware/lib/apps/reader_screen.{h,cpp}` 的 `onEvent`、`turnTo` 在屏幕忙时按需排版一页，统一保存和计数。`firmware/lib/reader/page_index.{h,cpp}` 的 `appendPage`、`firstCachedPage`、`locatePageByOffset` 使用 128 项环形窗口和二分定位，保持 v4 磁盘格式。
- `firmware/lib/apps/reader_menu.cpp` 的 `itemRect`、`actionDamage`、`render` 和 `firmware/lib/compositor/{layer.h,compositor.cpp}` 的 `IOverlay`、`commit` 只刷新焦点变化范围，完整遮挡时跳过下层。`firmware/lib/runtime/app_runtime.cpp` 的 `dispatchEvent`、`render` 处理局刷并在新建 Canvas 时同步横竖屏视口。
- `firmware/lib/apps/files_screen.{h,cpp}` 的 `reloadSimpleRoot`、`render` 和 `firmware/lib/runtime/work_arena.h` 的 `FilesWorkspace::storageText` 在进入根列表时取容量，精简分区排序所需的栈空间。
- `firmware/test/test_{apps,reader,runtime}/test_main.cpp` 覆盖忙时连按、失败读、菜单逐像素对照、缓存回绕、容量查询与真实主循环的新画布场景。
- `tools/gen_i18n.py` 的 `generate_fw_source` 生成去重 UTF-8 文案池和 16 位偏移表，限制 `tr` 内联。`firmware/lib/services/i18n_generated.cpp` 已重新生成。头文件、网页绑定均无变化。`firmware/platformio.ini` 将 LTO 统一放到 esp32_common，新增 S3 支持。
- 文档见 `docs/adr/0031-esp32-flash-budget.md`、`docs/architecture-v2.md`、`docs/development.md`、`docs/hardware-validation.md`。

## 已运行验证与真实结果

- PASS 在 firmware 下执行 `python -m platformio test -e native_test` 136/136，`python -m platformio run -e native_sim` 和 `python ../tools/check_sim.py .pio/build/native_sim/program` 两种尺寸均通过。压缩前另有 70 项 ASan/UBSan 测试通过。
- PASS 根目录 `python tools/test_drivers.py` 3/3，`python tools/gen_i18n.py --check`、`python tools/gen_schema.py --check`、`node tools/check_web.mjs`、`git diff --check`。临时主机程序遍历双语和无效语言回退、322 条 StrId 及日期、天气和样书数据，前后输出 20,540 B 逐字节相同。
- PASS 在 firmware 下执行 `python -m platformio run -e esp32c3 -e esp32 -e esp32s3 -e esp8266 -e a7_sim`，根目录 `python tools/check_budget.py <目标> --check --top 0` 四目标均通过。A7 模拟镜像 664,784 B，仅构建。ESP8266 SDK 有既存警告 `'lfs_mlist_isopen' defined but not used`。
- 相对上一轮体验优化后的同工具链 BIN，单位 B。ESP8266 672288 -> 670640，静态 RAM 52688。ESP32 1032704 -> 1031040，静态 RAM 74944。ESP32-C3 1054480 -> 1051840，静态 RAM 58820。ESP32-S3 1013696 -> 985232，静态 RAM 75200 -> 75004。C3 的 Flash 预算余量为 3290 B。
- PENDING HARDWARE VALIDATION。未打开串口或刷写设备。菜单横竖屏前后各移动一圈的局刷总面积下降 66.4% 至 77.0%，属于主机测试数据。

## 未完成事项与下一步第一条指令

1. 先运行 `git status --short` 和 `git diff --stat`，阅读上述关键文件。当前主机验收已通过，勿重复实施。
2. 如需进一步缩减，先用目标 ELF 和 BIN 建立基线。现有本地工具链可用 `source /tmp/inkplus-a7.v5hvhVCc/venv/bin/activate`。本轮对照记录在 `/tmp/inkplus-ux.i0YHZGLR/shrink/`，临时文件可能被清理。
3. 确认实机与刷写授权后，按硬件验证文档测启动、双语菜单、连按、横竖屏返回、传书与堆栈水位，关注 S3 的 LTO 及 ESP8266 的 Flash 文案访问。

## 关键约束与已排雷结论

不要手改生成物、提高预算、删除功能或修改分区。短文案表总长 10651 B，保留 ESP8266 的原有临时槽。只替换偏移表而不约束内联时实测 `[BUDGET] esp32c3  FAIL | Flash 1057616 / 1507328 (70.2%, budget 1055130)`。生成器为 `tr` 加 noinline 后已解决。保留原有未跟踪交接历史如下。

---

# InkSlip v2 对照 A7 的功能补齐

## 当前总目标与验收标准

在设备设置中选择已保存的 Wi-Fi，保存数量由可用空间决定。设备和网页共享同一选择，重启后仍有效。进入页面或手动发起校时、天气和 RSS 请求时使用选中的网络，断网与保存失败时保留可用数据。A7 模拟网络、传书、最近图片与先前各项见下文。

## 已完成改动清单

仓库为 `/home/mf/InkPlus/InkPlus`，分支 `v2`，基线 `981c26a`。工作区成果未暂存、未提交。第十二项记录当前构建和验证。

### 第十二项 · 设备选择 Wi-Fi 与按需同步

- [ADR-0039](docs/adr/0039-selected-wifi-sync.md)、[使用指南](docs/user-guide.md#选择-wi-fi)、`docs/{architecture-v2,api,development,hardware-validation}.md`、`README.md` 更新设备与网页行为。每页 4 个槽，新增网络不淘汰旧记录，附近网络扫描的 12 项限制不影响保存数量。
- `firmware/lib/services/wifi_history.{h,cpp}` 的 `WifiHistory::load/locate/remember/erase` 沿用 v1 的 404 B 首页并按需追加记录页。以配置中的 SSID 和密码为当前选择，按完整名称更新和复用空位。每页使用 RecordStore，读取失败时拒绝覆盖已有记录。配置迁移和写入校验见 `config_store.{h,cpp}`、`api_codecs.h`。
- `firmware/lib/apps/{settings_screen.cpp,utility_screens.h}` 的 `openWifiPicker`、`firmware/lib/uikit/dialogs.{h,cpp}` 的 `OptionPicker`、`firmware/lib/core/command_queue.h`、`firmware/lib/runtime/{work_arena.h,app_runtime.h,app_runtime.cpp}` 负责选择、跨页、取消与挂起。配置暂存和回读校验均借用 WorkArena，`saveWifiChoice` 在持久化成功后更新运行时配置。
- `firmware/lib/apps/{clock_screen,weather_screen,rss_screen}.cpp`、`firmware/src/main.cpp` 和 `firmware/src/net/{network_transport.h,wifi_manager.cpp,time_sync.h,time_sync.cpp,weather_sync.h,weather_sync.cpp,rss_sync.cpp}` 负责自动和手动请求、短时 STA、超时与取消。自动校时和天气各自默认关闭。RSS 先在源列表后台请求首源，切换源会取消旧任务。退出传书先回收旧 HTTP 会话，保留恢复时钟页面发起的新请求。
- `firmware/src/net/{transfer_routes_config.cpp,transfer_routes_media.cpp,transfer_server.cpp,transfer_server.h,transfer_server_internal.h}` 流式列出已保存网络，用 `maxNetworks=0` 表示无固定保存条数。切换目标保留本次传书连接，不借用旧网络同步。ESP32 直接读取映射的 API 字符串，ESP8266 保留 PROGMEM 读法。
- `web/src/{api.ts,panels/SettingsPanel.tsx,panels/settings/NetworkTab.tsx,panels/settings/types.ts}` 修正模拟列表截断、网络切换与密码输入，配置分包保持名称和密码同一请求。更新 `schema/{api,config}.json`、`locales/{en,zh-CN}.json` 及对应生成物。嵌入头由 `npm run build:fw` 生成。
- 回归见 `firmware/test/test_{apps,input_services,net_core}/test_main.cpp`、`tools/test_drivers.py`、`tools/driver_tests/{sync.cpp,rss.cpp,ESP8266WiFi.h,WiFiClient.h,coredecls.h,lwip/apps/sntp.h}` 和 `web/tests/api.test.ts`。

### 第十一项 · MicroSD 模拟补测、待机壁纸与阅读场景

- `tools/run_a7.py` 新增 `--sd`，将校验过的镜像绝对路径交给 A7 桌面或 headless 入口。独立 `--state-dir` 用法见 [开发指南](docs/development.md#a7-lx106-模拟网络与传书)。
- `firmware/lib/gfx/bmp_wallpaper.cpp` 的 `renderBmpWallpaper` 在第一遍验证通过后将待机区域清为白色。小尺寸 BMP 居中，图像外清除之前 Screen 的像素。`firmware/test/test_gfx/test_main.cpp` 覆盖已有黑色画面和首遍短读，行为见 [ADR-0032](docs/adr/0032-bmp-standby-fallback.md)。
- `firmware/test/test_runtime/test_main.cpp` 扩展 `test_runtime_screen_stack_work_arena_and_idle_sleep`，检查传书长期空闲保持可用，以及首页临近超时时按键重计时。

### 第十项 · 最近图片

- `firmware/lib/apps/files_screen.{h,cpp}` 的 `openRecentImage`、`onPreviewEvent`、`closePreview` 和 `persistBeforeModeChange` 复用文件根列表和 BMP/JPEG 预览。最近图片位于 RSS 上方。解码成功后等待 2 秒合并写入，退出预览或切换模式前补存。自动保存失败时提示一次，模式切换前可重试，用户可返回列表放弃本次更新。
- `firmware/lib/runtime/work_arena.h` 的 FilesWorkspace 保存目录项序号与计时。`firmware/lib/vfs/fhs_paths.h` 定义私有路径 `/var/state/image.bin`，由 RecordStore 保存版本、完整 VFS 路径及校验和。重开时检查可见目录切片，SD 缺卡保留原路径，同路径替换时打开当前文件。
- `locales/{en,zh-CN}.json` 与 `firmware/lib/services/i18n_generated.{h,cpp}` 增加入口和空历史提示。现有 Emergency Font 覆盖所用字形，Web 生成物无差异。
- `firmware/test/test_apps/test_main.cpp` 与 `tools/check_sim.py` 覆盖持久化、取消、坏图、写保护、主备恢复、改名复原、缺卡隔离与双尺寸像素对照。规则和操作见 [ADR-0038](docs/adr/0038-recent-image.md)、[使用指南](docs/user-guide.md#浏览-bmp-与-jpeg-图片) 和 [HW-05](docs/hardware-validation.md)。

### 第九项 · A7 LX106 模拟网络与传书

- `firmware/platformio.ini` 新增 `a7_sim`，基于 ESP8266，关闭上传目标。`firmware/src/main.cpp` 的 `setup()` 在模拟 Flash 的 LittleFS 分区全空时初始化，并支持启动时进入 TransferMode。
- `firmware/src/net/a7_network.h` 的 `Client`、`Server`、`Radio` 和 `firmware/src/net/network_transport.h` 提供模拟 TCP、AP、STA 和 Wi-Fi 扫描。`firmware/src/net/{wifi_manager,weather_sync,rss_sync}.cpp` 接入适配器。`firmware/src/net/transfer_server_internal.h` 的 `HttpServer` 继续使用 SDK 的 HTTP 解析，`firmware/src/net/transfer_server.cpp` 发布模拟 URL，`firmware/src/net/transfer_routes_media.cpp` 的 `handleWeatherGet()` 向 JSON 回调传入正确的服务器实例。
- `tools/a7_network.cjs` 的 `Network` 和 `Channel` 接入 A7 外设映射。传书时监听 `127.0.0.1:8080`，按连接串行处理，最多排队 8 个连接，按剩余容量分片发送。出站 `weather.sim` 和 `relay.sim` 返回本机固定样本。`tools/run_a7.py` 提供桌面和 `--headless` 入口，用独立 Flash 存档和目录锁。
- [ADR-0037](docs/adr/0037-a7-sim-network.md)、`docs/adr/README.md`、`docs/architecture-v2.md` 和 [开发指南](docs/development.md#a7-lx106-模拟网络与传书) 记录边界、启动命令和样本配置。

### 第八项 · RSS 阅读、订阅管理与离线恢复

- [ADR-0036](docs/adr/0036-rss-reading.md)、`docs/adr/{0031-esp32-flash-budget,README}.md`、`GLOSSARY.md` 和 `docs/architecture-v2.md` 记录入口、缓存、互斥工作区、短时 STA 和链接取舍。对照用户日用版 A7RSS1，首页保留五格和续读条，文件根列表末尾为“RSS 阅读”。两种模式均可从首行按一次上一项选中。空状态确认进入传书。
- `firmware/lib/apps/{apps_registry.cpp,files_screen.cpp,launcher_screen.h,launcher_screen.cpp,rss_screen.h,rss_screen.cpp}`、`firmware/lib/core/types.h`、`firmware/lib/runtime/{work_arena.h,rss_workspace.h,app_runtime.cpp}` 增加 RssScreen、RssWorkspace、订阅源和文章列表、TextPaginator 正文与返回。每次只读 1,792 B 窗口，保留最近 256 页起点。确认或末页下一项切换到下一篇，最后一篇回列表。挂起取消更新，恢复重读源列表。沿用阅读字库与 Emergency Font，不写书籍进度。首页按需查询标题与图标。
- `firmware/lib/services/rss.{h,cpp}` 的 RssConfig、RssIndex、RssUpdate 和 `firmware/lib/vfs/fhs_paths.h` 定义私有订阅记录及缓存。RecordStore 保存最多 8 个源。每个槽的缓存以完整源地址和零字节开头，再存最多 20 篇、60,000 B 的 A7RSS1。校验长度、索引和 UTF-8 后在同一 LittleFS 重命名发布。更新失败保留原包。换源和调序后检查新位置与地址。
- `firmware/src/net/rss_sync.{h,cpp}` 的 tickRssSync 与 stopRssSync、`firmware/src/main.cpp` 的 loop 和 handleSleep 管理网络、超时、取消和工作区世代。AppRuntime::tick 在 RssUpdate::writing() 时延后保存“上次功能”。RssScreen::persistBeforeModeChange 在休眠保存配置前归还唯一写流，若保存失败可继续读旧缓存并重试。
- `schema/api.json`、`firmware/lib/services/{api_codecs.h,api_contract_generated.h}`、`firmware/src/net/{transfer_server.cpp,transfer_server_internal.h,transfer_routes_media.cpp}` 增加配对后的 GET / PUT /api/rss，密钥只写，变更中继时清除旧密钥。`locales/{en,zh-CN}.json`、`firmware/lib/services/i18n_generated.{h,cpp}` 和 `web/src/generated/{i18n,schema}.ts` 同步生成。
- `web/src/{api.ts,panels/SettingsPanel.tsx,utils/rss.ts}` 和 `web/tests/rss.test.ts` 接入“设置 -> 网络与校时 -> RSS 订阅”，含校验、放弃修改、保存和模拟接口。由 npm run build:fw 生成 `firmware/src/net/web_ui_html.h`。HTTP 中继仅支持默认端口，要求直接返回未压缩的包，拒绝分块传输和重定向。设备侧请求为明文，限可信网络和公开源。
- `firmware/platformio.ini` 开启 ESP32 LTO，C3 增加共享寄存器保存与限制内联选项。`firmware/test/test_apps/test_main.cpp`、原生模拟器 `--rss`、`tools/check_sim.py`、`tools/test_drivers.py` 和 `tools/driver_tests/{ESP8266WiFi.h,WiFiClient.h,rss.cpp}` 覆盖读写、失败恢复、双尺寸渲染和模拟网络。
- `README.md`、`docs/{api,development,hardware-validation,user-guide}.md` 与 `docs/images/{rss_list_296x128,rss_article_296x128}.png` 已更新。已修正 README 预览表格和实机按键说明。操作见 [RSS 阅读](docs/user-guide.md#rss-阅读)，原生模拟器 [双尺寸总览](firmware/sim_out/index.html) 共 40 幅，A7 模拟器 [列表](firmware/sim_out/a7/inkslip-rss-list.png) 与 [正文](firmware/sim_out/a7/inkslip-rss-article.png) 使用模拟数据。

## 已运行验证与真实结果

### 第十二项结果

| 检查 | 结果 |
| --- | --- |
| 原生测试 | PASS，`firmware/` 运行 `python -m platformio test -e native_test`，133/133。含旧记录迁移、跨页选择、取消、重启、删除全部网络、保存失败、局刷与全绘一致性。测试文件系统保存 24 个网络后填满，新增失败，原 24 个均能读回，释放空间后第 25 个保存成功 |
| 模拟与驱动 | PASS，`python -m platformio run -e native_sim` 和 `python ../tools/check_sim.py .pio/build/native_sim/program` 通过 296×128、400×300。根目录 `python tools/test_drivers.py` 三组通过，验证 STA 使用选定名称和密码、手动与自动请求、退出传书时的请求交接、超时、离开取消、RSS 中断和重试 |
| Web | PASS，`web/` 的 `npm run typecheck`、`npm test`（12/12）、`npm run build:fw` 及根目录 `node tools/check_web.mjs`。gzip 58,128 / 61,440 B。头文件解压等于离线 HTML，五个 BIN 各含一份相同的压缩包。另用本机 DOM 模拟保存 12 个网络，验证切换、删除和未提交密码隔离 |
| 生成物 | PASS，`python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`python tools/gen_ui_assets.py --check`、`git diff --check` |
| A7 LX106 独立实例 | PASS，新增 9 个网络、同名更新、清空选择保留历史、跨页选择、删除与补入、冷启动读回、密码不回显。时钟与天气的进入及手动操作、重启读回天气、RSS 首源刷新、重试和打开正文均通过。模拟射频接受测试名称，传给无线电的具体名称与密码由驱动测试断言 |
| 实机 | PENDING HARDWARE VALIDATION。没有确认匹配板卡，未打开串口或刷机。A7 的 RTC 未有效挂载，模拟网络使用本机样本。真实射频、SNTP 响应、RTC 持久化和设备堆栈水位待测 |

`firmware/` 运行 `python -m platformio run -e esp8266 -e esp32 -e esp32c3 -e esp32s3` 和 `python -m platformio run -e a7_sim` 均 PASS。根目录逐目标运行 `python tools/check_budget.py <目标> --check --top 0` 均 PASS。以下为相对第十一项的实测值，单位 B。模拟镜像 666,272 B。FilesScreen 仍有既存的格式化截断警告。

| 目标 | BIN | Flash 增量 | Flash 余量 | 静态 RAM | 静态 RAM 增量 |
| --- | ---: | ---: | ---: | ---: | ---: |
| esp8266 | 672,128 | +1,024 | 6,772 | 53,056 | -12 |
| esp32 | 1,032,080 | -672 | 23,050 | 74,960 | +24 |
| esp32c3 | 1,054,176 | -832 | 954 | 58,836 | +8 |
| esp32s3 | 1,013,040 | -1,312 | 42,090 | 75,216 | +16 |

四个硬件目标的 `gRuntime` 与 `gFb` 均在零初始化段。A7 软件验证阶段采样最低空闲堆 20,224 B，最大连续块最小值 19,576 B，最小栈余量 464 B。实机尤其要关注传书时配置写入、RSS 订阅保存和 Wi-Fi 扫描的栈余量与 WDT。

验证脚本和日志在 `/tmp/inkslip-wifi-review.dC2Zaz7u/`。A7 的 `/tmp/inkslip-loopback.68Vf7TcX/` 下，`verified-zu2ilq0z/` 记录 9 个网络、时钟和天气，`verified-zn3a6w3a/` 记录 RSS、天气读回和删除当前选择，`verified-fu7ee02r/` 记录最终跨页选择及冷启动。早期脚本曾等待确认键超时，另一次按固定位置选到了翻页项。最终 `pick2.py` 等待每次按键完成，根据删除再添加后的实际顺序选中第二页第 4 项并用接口核对。模拟器已退出，未改用户存档。截图见 [第一页](firmware/sim_out/a7/inkslip-wifi-page1.png) 和 [第二页](firmware/sim_out/a7/inkslip-wifi-page2.png)。

### 第十一项结果

| 检查 | 结果 |
| --- | --- |
| HW-05 软件补测 | PASS，A7 独立实例验证内部图片休眠收尾后冷启动恢复，MicroSD 两图切换后休眠收尾。无卡冷启动仍可操作文件根列表，插回同一 FAT32 镜像后从目录模式逐像素重开第二张图。镜像内容逐字节不变，LittleFS 记录保留 `/mnt/mmcblk0p1/B.BMP` |
| LittleFS 写满 | PASS，模拟 Flash 占满全部 253 块，打开 `A.BMP` 后检查 `/var/state/image.bin` 仍指向 `B.BMP`。经传书删除测试填充文件后重新打开 `A.BMP`，检查记录已更新 |
| 待机 BMP | PASS，新增像素断言在修复前失败、修复后通过。A7 的 200×100、24 位 BMP 在 296×128 待机帧居中，整帧逐像素等于独立参照。模拟休眠收尾采样栈余量 544 B，实机水位待测 |
| 原生及生成物 | PASS，原生测试 131/131、`native_sim` 双尺寸、驱动模拟、Schema、i18n、嵌入 Web 包和 `git diff --check`。Web 构建和测试 NOT RUN，Web 源码未改 |
| 实机 | PENDING HARDWARE VALIDATION。系统仅枚举到 USB 串口，当前账户无读写权限，适配板型及卡槽状态待确认 |

`a7_sim` 和四个硬件目标构建及门禁均 PASS。下表使用与第十项相同的构建配置，单位 B。

| 目标 | BIN | Flash 增量 | Flash 预算余量 | 静态 RAM |
| --- | ---: | ---: | ---: | ---: |
| esp8266 | 671,104 | +32 | 7,796 | 53,068 |
| esp32 | 1,032,752 | 0 | 22,378 | 74,936 |
| esp32c3 | 1,055,008 | 0 | 122 | 58,828 |
| esp32s3 | 1,014,352 | +112 | 40,778 | 75,200 |

`a7_sim` BIN 为 665,824 B。临时证据位于 `/tmp/inkslip-loopback.68Vf7TcX/`。最终镜像从空存档重跑内部和 SD 图片、两次休眠收尾、缺卡和重插，结果在 `verified-g3y630y1/`。写满与回收见 `verified-lb_z9mh5/` 和 `verified-kfx68jv7/`，TXT 和待机像素见 `verified-jmr_ep53/` 和 `verified-u7l3imbt/`。

#### ea1fd14 六个非 PASS 场景对照

| A7 场景 | InkSlip 结果 |
| --- | --- |
| `picture_random` | v2 提供手动循环切图和最近图片。随机轮播待设计，A7 报告记录随机种子导致画面差异 |
| `wallpaper_bmp` | PASS，A7 LX106 验证 InkSlip 的 200×100、24 位样本与白色边距 |
| `set_idle_presses` | PASS，原生验证首页在按键后重计时，新窗口到期发出空闲休眠请求 |
| `set_idle_wifi` | PASS，原生验证 TransferMode 超过配置的阅读空闲时限仍保持活动。真实 Wi-Fi 的行为按 HW-10 复测 |
| `txt_auto` | PASS，A7 上 10 秒后自动翻页，全刷后继续翻页。菜单暂停、书末和 30 分钟上限已有原生服务覆盖 |
| `txt_full_refresh` | PASS，A7 上手动触发全刷，刷新计数增加且正文逐像素一致，下一次自动翻页正常 |

时钟布局继续沿用农历和节日。节气、随机轮播和 JPEG 待机壁纸仍无对应入口。文件改名和删除已有 FileBrowser 与 Web 路径，最近图片记录的路径失效和恢复见第十项。

### 第十项结果

| 检查 | 结果 |
| --- | --- |
| 原生测试 | PASS，`python -m platformio test -e native_test`，131/131 |
| 原生模拟 | PASS，`python -m platformio run -e native_sim` 和 `python ../tools/check_sim.py .pio/build/native_sim/program`，296×128 和 400×300 的最近图片与原预览逐像素一致 |
| A7 LX106 独立实例 | PASS。上传两张已知像素的 BMP，按键打开、切到第二张、退出预览。重启独立模拟 Flash，选“最近图片”再打开，内容区逐像素等于第二张。启动及恢复使用 665,792 B 的 `a7_sim` 镜像 |
| 交叉构建及预算 | PASS，`a7_sim` 和四硬件目标构建通过。逐目标运行 `python tools/check_budget.py <目标> --check --top 0` |
| 外设、Schema、生成物 | PASS，`tools/test_drivers.py`、Schema、i18n、`node tools/check_web.mjs`、`git diff --check`。Web 构建和测试 NOT RUN，本轮只变更固件界面翻译，Web 生成物无差异 |
| 实机 | PENDING HARDWARE VALIDATION。按 HW-05 核对休眠恢复、拔卡重插、满存储后重试及保存和重开时的栈水位 |

| 目标 | BIN 变化（B） | Flash 余量（B） | 静态 RAM（B） |
| --- | ---: | ---: | ---: |
| esp8266 | 670,016 → 671,072 | 7,828 | 53,068（+32） |
| esp32 | 1,031,712 → 1,032,752 | 22,378 | 74,936（0） |
| esp32c3 | 1,054,032 → 1,055,008 | 122 | 58,828（0） |
| esp32s3 | 1,013,264 → 1,014,240 | 40,890 | 75,200（0） |

首轮 C3 BIN 为 1,055,136 B，超过预算 6 B。移除返回根列表时重复的目录扫描、布局和失效操作后通过。ESP8266 静态 RAM 余 180 B。反汇编测得 `openRecentImage` 栈帧 624 B，`saveRecentImage` 320 B，均为单函数栈帧。A7 重启后的路径采样最低栈余量 1,104 B，上传路径全程最低 608 B。实机水位仍待测。

A7 复现脚本在 `/tmp/inkslip-loopback.68Vf7TcX/recent_image.py`，依赖同目录的 `verify.py`。当次独立状态、PBM 和串口日志位于 `verified-i0kk8c44/`。原生与构建日志在 `/tmp/inkslip-recent-{native,sim,hardware,drivers,a7}.log`。

### 第九项结果

| 检查 | 结果 |
| --- | --- |
| A7 LX106 与 WebKit | PASS。真实控制台完成配对、上传、下载。独立测试用 136,052 B TXT 验证 multipart 上传、列表、逐字节下载、模拟设备打开与翻页、退出传书释放端口及重启后文件恢复。模拟按键复位也释放端口。桌面版曾验证 HTTP 200 |
| A7 模拟网络 | PASS。扫描到 `InkSlip-Sim`，通过模拟 STA 获取天气样本，从 RSS 中继下载、显示列表并打开文章 |
| 原生测试与双尺寸模拟 | PASS。`firmware/` 运行 `python -m platformio test -e native_test`，130/130。运行 `python -m platformio run -e native_sim` 和 `python ../tools/check_sim.py .pio/build/native_sim/program`，296×128 和 400×300 均通过 |
| Web 与生成物 | PASS。`web/` 运行 `npm run typecheck`、`npm test`、`npm run build:fw`，11/11。根目录运行 `node tools/check_web.mjs`，gzip 57,983 B / 61,440 B。Schema、i18n 校验及 `git diff --check` 通过 |
| 驱动与构建 | PASS。根目录运行 `python tools/test_drivers.py`。固件目录构建 `a7_sim` 与 `esp8266 esp32 esp32c3 esp32s3`，根目录逐目标运行 `python tools/check_budget.py <目标> --check --top 0` |
| 实机 | PENDING HARDWARE VALIDATION。按 [实机验证](docs/hardware-validation.md) 复测真实联网、堆栈、功耗和休眠恢复 |

最终 `a7_sim` 镜像 664,720 B。四硬件目标均通过预算。ESP8266 静态 RAM 为 53,036 B，余 212 B。ESP32-C3 Flash 为 1,054,032 B，余 1,098 B。ESP32-S3 的 BIN 较第八项增加 16 B，为 1,013,264 B。

最初请求 `GET /api/weather` 时，客端报 `http.client.IncompleteRead`，模拟串口记录 `Error: unknown ffffff at ffffffff`。修正 `TransferServer::handleWeatherGet()` 的写入回调上下文后，天气同步及 GET 状态重跑通过。大文件探测首次用了 12 秒客户端超时，调长后 544,052 B 的上传下载通过。正式端到端验收使用 136,052 B。配对测试从模拟屏幕读取 PIN。

本机证据目录为 `/tmp/inkslip-loopback.68Vf7TcX/`。其中 `verified-8gg9lxee/` 有阅读和 RSS 帧、独立测试存档及最终天气和重启日志，`verified-ee4dbb9_/` 有 WebKit 运行日志。`hardware-weather-fix.log` 记录修复后的四目标构建。临时证据目录可能随重启清理。

### 第八项结果

第八项使用 `/tmp/inkplus-a7.v5hvhVCc/venv/bin/python`，基准为第七项相同工具链的实际 BIN 和链接静态 RAM。单位 B。

| 目标 | BIN 第七项 -> 第八项 | Flash 预算余量 | 静态 RAM 第七项 -> 第八项 | 预算 |
| --- | ---: | ---: | ---: | --- |
| esp8266 | 659,648 -> 670,016 (+10,368) | 8,884 | 53,180 -> 53,036 (-144) | PASS |
| esp32 | 1,048,384 -> 1,031,712 (-16,672) | 23,418 | 75,376 -> 74,936 (-440) | PASS |
| esp32c3 | 1,047,696 -> 1,054,032 (+6,336) | 1,098 | 59,100 -> 58,828 (-272) | PASS |
| esp32s3 | 1,003,408 -> 1,013,248 (+9,840) | 41,882 | 75,456 -> 75,200 (-256) | PASS |

| 检查 | 结果 |
| --- | --- |
| 根目录 `python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`python tools/gen_ui_assets.py --check`、`git diff --check` | PASS，47 个配置字段，34 条接口，两种语言，62 个 Lucide 图标。额外核对应急字库覆盖全部 519 个所需字符 |
| `web/` 的 `npm run typecheck`、`npm test`、`npm run build:fw` 及根目录 `node tools/check_web.mjs` | PASS，11/11，离线单文件 194,779 B，gzip 57,983 / 61,440 B。DOM 模拟通过放弃修改、格式校验、保存两源和清空密钥框。嵌入头解压等于 dist/index.html，四个 BIN 各含一份完全相同的压缩数据 |
| `firmware/` 的 `python -m platformio test -e native_test` | PASS，10 套件 130/130。含两种文件模式、双尺寸局刷与全绘逐字节对照、Overlay、Toast、TransferMode、Home、保存失败、写满、截断、错源、损坏、取消和重试。新增共享写流回归修复前触发 `LittleFS already has a streaming writer`，修复后应用套件 25/25 |
| `firmware/` 的 `python -m platformio run -e native_sim` 和 `python ../tools/check_sim.py .pio/build/native_sim/program` | PASS，296×128 与 400×300。README 六幅图与使用指南两幅 RSS 图均与回归 PBM 逐像素相同 |
| 根目录 `python tools/test_drivers.py` | PASS，模拟外设和 RSS 网络。60,000 B 成功，拒绝超限、截断、非 200 和长度不符，覆盖超时、取消和重试。ASan / UBSan 通过。用用户日用版中继和本地样本生成 RSS、GBK、Atom 和 59,989 B 大包，四包均通过模拟网络接收、末字节错误保留旧包、重试及双尺寸阅读 |
| `firmware/` 的 `python -m platformio run -e esp8266 -e esp32 -e esp32c3 -e esp32s3` 及根目录 `python tools/check_budget.py <目标> --check --top 2` | PASS，分目标见上表。gRuntime 与 gFb 均在零初始化段。FilesScreen 仍有已有的路径与容量格式可能截断的编译警告 |
| A7 LX106 独立交互 | PASS，加载 670,016 B 的 InkSlip 固件。空状态、列表、前两页、回翻、逐层返回、缺 Wi-Fi 配置更新失败后重读。另用 20 篇大包打开第 1、20 篇并验证焦点。顶栏以下与原生模拟器逐像素一致。时钟和天气在有快照与无快照两种状态下往返，逐帧对照第七项通过。手动同步失败后提示消失并恢复原画面。模拟器 rtc=0，禁用 A7 专用网络桥接，网络成功路径由模拟 STA/TCP 验证 |
| 实机 | PENDING HARDWARE VALIDATION。按 HW-05、07、08、10 复测真实联网、离线重启、SD 字库、下载时休眠、按键延迟、堆栈、WDT 及刷屏残影 |

ESP8266 静态 RAM 预算余 212 B。交叉编译测得 RssWorkspace 7,408 B，TransferWorkspace 5,632 B，ReaderWorkspace 和共享区仍为 8,144 B。单函数栈帧 onEvent 176 B、readPage 448 B、layoutInto 160 B、tickRssSync 192 B、handleRss 208 B、parseRssJson 272 B。A7 五条独立交互路径日志的最小空闲堆与最大连续块的最小采样值均为 25,576 B，最小栈余量 1,408 B。设备联网期间实际水位待测。

本机临时证据目录为 `/tmp/inkplus-rss.2S2KcD3W/`，含 `{base,resumed}.budget`、`resumed.log`、`writer-{before,after}.log`、`checks-resumed.log`、`web-resumed.log`、`drivers.log`、`san-resumed.log`、`replay-relay-fixed.log`、`*.su`。RSS 原始帧在 `route-ln5xmj_e`、`route-f6pbzkhm`、`route-rwn1wk9r`，时钟天气在 `clock-weather/`。重跑 RSS 前先完成 native_sim 回归，在仓库根激活上文虚拟环境，设 `D=/tmp/inkplus-rss.2S2KcD3W`、`W=/tmp/inkplus-weather.WrVuunXt` 为环境变量，依次用 `bash "$D/a7.sh"` 与 `python "$D/verify-images.py"`。依赖上述临时目录和下方模拟器启动目录。

## 未完成事项与下一步第一条指令

1. 有匹配且已授权的板卡时，按 [HW-07、HW-10](docs/hardware-validation.md) 保存 9 个测试网络，跨页选择、重启，在两个不同局域网核对时钟、天气和 RSS 的自动及手动请求走向。复测连接超时、切回传书、退出传书、离线缓存、RTC 回读与休眠。只记录结果和资源水位，避免记录凭据。
2. 补测 HW-05 最近图片与其他实机项，按各节记录堆、最大块、栈余量、重试与 WDT。
3. 若继续做功能补齐，按第十一项的场景对照选择随机轮播、时钟节气或 JPEG 待机壁纸等独立任务。

## 关键约束与已排雷结论

- 保留工作区全部未提交与未跟踪成果。仅在原装 LX106 模拟器的独立实例验证 InkSlip，保护用户桌面实例和存档。禁止刷写 A7 候选镜像，禁止记录真实凭据。
- ESP32-C3 Flash 预算余 954 B，ESP8266 静态 RAM 余 192 B。维持零堆核心、单帧和原预算。ESP8266 大型静态缓冲放在零初始化段，模拟 LittleFS 必须匹配 SDK 的 LFS_NAME_MAX=32。
- VfsLittleFs 的流式写入器只有一个。下载中不能用 ConfigStore 提前占用它。额外中继回放脚本首次在校验阶段错误地重新打开模拟 Wi-Fi，已将模拟连接限定在连接阶段，四个样本全部通过。核对 A7 时钟底栏须使用相同天气快照状态。
- A7 日用版专用网络按固定固件地址调用，与 InkSlip 的网络入口不同。InkSlip 走虚拟 TCP 外设和原有配对、路由及 LittleFS。`a7_sim` 镜像仅供模拟，出站服务使用本机样本。
- 接近 78–80 轮或上下文约 180K–200K 时执行用户交接规则。当前资源以第十二项为准。

### 最新用户要求和本次交接

**开发和交互验收使用用户提供的可交互 A7 LX106 模拟器，加载当前 InkSlip ESP8266 固件。** 用户指定 `/home/mf/InkPlus/A7-全部导出-20261226.zip`。下次说“打开模拟器”时按下节操作。仓库内 `native_sim` 仍用于自动回归与双尺寸截图。A7 日用固件仅作单独对照。

用户看过 v2 模拟器界面后要求 **“时钟和天气使用逆向固件的界面 记得加回rss阅读”**。用户补充 **“界面符合InkSlip的样式规范”**。这三项优先于之前建议的“最近图片”。

**视觉与交互以 InkSlip 为准。** 时钟和天气采用 A7 的信息布局、内容层级与主要功能。两者及 RSS 阅读均按 [InkSlip 设计规范 ADR-0022](docs/adr/0022-eink-ui-design-system-and-interaction.md) 和 AGENTS.md 实现，使用已有字体与应急回退、1-bit 直角和分割线、Lucide 图标、统一状态栏与电量样式、双键语义和现有菜单组件。A7 截图用于核对信息组织，验收以 InkSlip 规范和双尺寸渲染一致性为准。**时钟、天气和 RSS 阅读均已完成软件验收，分别见第六、七、八项。**

- [RSS 双尺寸预览](firmware/sim_out/rss-layouts.png)、[天气双尺寸与离线预览](firmware/sim_out/weather-layouts.png)、[时钟双尺寸对照图](firmware/sim_out/clock-layouts.png)、[v2 模拟器总览](firmware/sim_out/index.html) 和两个分辨率的单屏 PNG 已更新。共 40 幅模拟器单屏，均使用模拟数据。
- A7 目标界面汇总在 `firmware/sim_out/a7/clock-weather.png`，旁边四张 PNG 是候选固件的原始尺寸末帧。以上均为忽略的模拟输出，未导入固件。A7 参考和 InkSlip 模拟画面分开保存。
- 本地原版对逆向版 PASS，四场景共 42 对 PBM 逐字节相同，串口、设置扇区与文件系统也一致。使用 `ea1fd14` 包中原版和候选，运行 `python scripts/navigate.py clock_plain_1 clock_fancy_1 weather_caption weather_quote`，使用模拟网络数据。两个时钟场景各 11 帧、两个天气场景各 10 帧。结果在下文临时目录的 `clock-weather.log`、`clock-weather-frames.log`、`a7-re/out/`，在仓库根可用原生验证的 Python 环境运行该目录的 `clock_weather_frames.py` 重新导出。该次原版对照仅核对 RSS 来源，InkSlip 的 RSS 验证见第八项。实机 PENDING HARDWARE VALIDATION。
- **时钟已完成**。默认纵排与极简横排对应 A7 的两种布局。选择方式和与 A7 的差异见 [ADR-0034](docs/adr/0034-clock-layouts.md)。
- **天气已完成**。上方大温度和图标，中间快照时间与同步状态，下方三日预报和室内读数。沿用 SystemBar，不编造缺失字段。详见 [ADR-0035](docs/adr/0035-weather-layout.md)。
- **RSS 阅读已恢复**。七模式 `ea1fd14` 中找不到独立阅读入口。日用版 `A7-全部导出-20261226.zip` 的 `主工作区/A7-daily-v1.17.1-rc1.tar.gz` 提供 `firmware/rss.c`、`relay/`、`tools/test_rss.py` 与 README。参考“更多 / RSS 订阅”、网页配置源和中继、下载进度、文章列表、翻页返回、离线缓存及更新失败保留旧文章。源码在 `/tmp/inkplus-history.MiRpKTMR/daily/A7-daily-v1.17.1-rc1/` 部分解包，缺少的文件可从原压缩包读取。依照 v2 的 VFS、Schema、传书、零堆和资源约束实现，不沿用原版固件地址或私有目录布局。
- 每次界面改动均检查相关未提交修改，尤其是 `firmware/lib/apps/weather_screen.cpp` 的整数格式化。相对视口布局，沿用 Lucide 图标、单帧和 Compositor，禁止把参考截图当界面资源。覆盖 296×128 和 400×300、无外置字库、全绘与局刷一致性，复测四目标预算。ESP8266 静态 RAM 余 212 B，ESP32-C3 Flash 余 1,098 B。

### 在用户提供的 A7 模拟器中运行 InkSlip

- 本机传书优先使用 [第九项的启动入口](docs/development.md#a7-lx106-模拟网络与传书)。截至本次交接，`inkslip-a7-network` 用户服务为 `inactive`，8080 无监听。已有桌面存档 `firmware/sim_out/a7-network/flash.json`。用户下次要求打开时，在仓库根运行 `python tools/run_a7.py /tmp/inkslip-a7.44rAEdYa --transfer`，或使用已解包的 A7 日用版根目录。屏幕显示当前配对 PIN，浏览器访问 `http://127.0.0.1:8080/`。
- 下列命令保留作不使用模拟网络的历史复现。
- 已直接使用 ZIP 内 `主工作区/A7-daily-v1.17.1-rc1.tar.gz` 的原装 `bin/a7-sim`、`bin/a7-display` 和 `sim/run.cjs`。日用包 SHA-256 与包内清单一致。模拟器源码未修改。该阶段的独立交互结果见第八项。
- 本机启动目录 `/tmp/inkslip-a7.44rAEdYa/`，其中 `InkSlip-v2.bin` 是指向本仓库 `firmware/.pio/build/esp8266/firmware.bin` 的软链接。重建固件后须重启模拟器才会加载新镜像。已有实例可用 `systemctl --user is-active inkslip-a7-44rAEdYa` 核对，勿打断正在操作的用户。关窗后可运行 `/tmp/inkslip-a7.44rAEdYa/launch.sh`。原始输出见该目录的 `out/console.log`、`out/live/frame-*.pbm`。临时目录可能在重启后消失。
- 重新准备时，从指定 ZIP 解出上述日用包到**独立目录**。进入日用版工程根目录，用下方命令替换默认应用镜像。单独使用 InkSlip 的模拟 Flash 状态文件，保留日用版原有状态。关闭 A7 自动按键与专用于 A7 的网络桥接。不要执行默认的 `make live-native`，其默认应用是 `out/A7-dev.bin`。

```bash
./bin/a7-sim /home/mf/InkPlus/InkPlus/firmware/.pio/build/esp8266/firmware.bin --no-auto-key3 --no-web --state out/inkslip-flash.json
```

- 操作按 InkSlip 固件语义。短按左右方向键为上一项和下一项，按住约 1 秒松开为返回与确认，左键持续 2 秒回首页，右键持续 2 秒默认休眠。数字 1 或 R 复位，F1 至 F4 缩放，Esc 退出。
- **初次模拟器交互 PASS**。加载第六项的 658,992 B 固件，串口确认 `InkSlip reset=power_on`、`fs=1`、`config=1`、`panelInit=1`、`indoor=1`。已观察到非空 296×128 屏幕、按键 action 1 至 4 和复位。原包在该组合下 `rtc=0`，未验证有效 RTC 时间、无线传书或硬件休眠。实机仍为 PENDING HARDWARE VALIDATION，禁止刷写 A7 候选镜像。

### 第七项 · A7 天气布局与 InkSlip 交互

- 本轮只做天气。对照 `ea1fd14/src/weather_flow.cpp` 的 `weatherPage()`、`middleRow()`、`forecastRows()` 和两张 A7 参考图。先记录 [ADR-0035](docs/adr/0035-weather-layout.md)，修订 ADR-0030 的展示布局。继续使用 WeatherSnapshot v3、现有天气源和同步状态。没有引入独立的紫外线、每日公历日期、语录、倒计时或粉丝数。
- `firmware/lib/apps/weather_screen.cpp` 的 `weatherLayout`、`drawCurrent`、`drawBand`、`drawForecast`、`drawIndoor` 和 `WeatherScreen::render` 实现上方居中的一位小数实况温度与 Lucide 天气图标，两侧显示天气状况、温度范围、湿度和风力。SystemBar 保留城市、系统时间和电量。中间横条显示快照更新时间，时间无效显示 `--:--`，满 6 小时标记过期，同步标签优先。下方按快照展示最多三行预报与逐日降水概率，右侧是室内读数。大屏保留当日室内温度极值。读数失效显示 `--`，无传感器时预报占满宽度，无预报时保留室内读数。`firmware/lib/apps/utility_screens.h` 记录时间有效性、同步及过期状态，`WeatherScreen::onEvent` 在读数或过期状态单独改变时复用布局计算局部失效范围。
- `firmware/lib/gfx/display_numerals.h`、`firmware/lib/gfx/display_numerals.cpp` 和 `tools/gen_ui_assets.py` 在 `DisplayNumeralSize` 和 `layoutNumerals` 中为含负号和小数点的中号字形加上 1.5 倍和 2 倍绘制，沿用原始点阵和裁剪采样路径。`firmware/src/main.cpp` 的原生模拟器示例补全风力、三日天气与降水、更新时间和室内极值。
- `firmware/test/test_apps/test_main.cpp` 的 `checkWeatherLayout`、`firmware/test/test_gfx/test_main.cpp` 的 `test_scaled_temperatures_keep_sign_and_decimal_under_clipping` 和 `tools/check_sim.py` 的 `verify_viewport` 增加双尺寸布局、局刷、逐像素和往返验证。
- `docs/adr/README.md`、`docs/adr/0030-weather-screen-r1-and-snapshot-v3.md`、`docs/adr/0035-weather-layout.md` 和 `docs/architecture-v2.md` 记录展示规则与边界。`docs/development.md`、`docs/hardware-validation.md`、`docs/user-guide.md`、`docs/images/weather_296x128.png` 和 `HANDOFF.md` 更新验证、操作与预览。
- [天气对照图](firmware/sim_out/weather-layouts.png) 和 [模拟器总览](firmware/sim_out/index.html) 已更新。A7 模拟器中运行 InkSlip 的 [缓存天气](firmware/sim_out/a7/inkslip-weather-cached.png)、[空状态](firmware/sim_out/a7/inkslip-weather-empty.png) 和 [手动同步失败提示](firmware/sim_out/a7/inkslip-weather-sync-error.png) 另存为忽略文件，改版前的 `inkslip-weather.png` 仍保留。均使用模拟数据。

#### 第七项验证记录

本轮第七项所有适用的软件检查已通过。仓库根运行 `python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`python tools/test_drivers.py` 和 `git diff --check`。在 `firmware/` 运行以下命令。

```bash
python -m platformio test -e native_test
python -m platformio run -e native_sim
python ../tools/check_sim.py .pio/build/native_sim/program
python -m platformio run -e esp8266 -e esp32 -e esp32c3 -e esp32s3
for target in esp8266 esp32 esp32c3 esp32s3; do python ../tools/check_budget.py "$target" --check --top 2; done
```

沿用 `source /tmp/inkplus-a7.v5hvhVCc/venv/bin/activate`。改动前读取第六项同工具链构建产物。下表以实际 BIN 和链接后的静态 RAM 计，单位 B，预算未改。

| 目标 | BIN 第六项 -> 第七项 | Flash 余量 | 静态 RAM 第六项 -> 第七项 | 预算 |
| --- | ---: | ---: | ---: | --- |
| esp8266 | 658,992 -> 659,648 (+656) | 19,252 | 53,196 -> 53,180 (-16) | PASS |
| esp32 | 1,047,744 -> 1,048,384 (+640) | 6,746 | 75,376 -> 75,376 (0) | PASS |
| esp32c3 | 1,047,072 -> 1,047,696 (+624) | 7,434 | 59,100 -> 59,100 (0) | PASS |
| esp32s3 | 1,002,768 -> 1,003,408 (+640) | 51,722 | 75,456 -> 75,456 (0) | PASS |

ESP8266 首版有 65 B 局部数组初值拷贝进入 `.rodata`，静态 RAM 一度只余 4 B。已去掉补零的常量副本，当前余 **68 B**。四目标的 `gRuntime` 和 `gFb` 均在零初始化段。ESP8266 的 `kMedBitmaps`、`kWind16`、`kDroplet16` 在 Flash。交叉编译器 `-fstack-usage` 单函数栈帧为 WeatherScreen::render 368 -> 320 B、onEvent 208 B、weatherLayout 96 B、layoutNumerals 144 B、drawBitmap1BppScaled 128 B。数字绘制的这三个栈帧合计 592 B，不含上层调用、其他路径、库和中断。A7 模拟串口日志中最小空闲堆 25,448 B，采样最大连续块的最小值 25,448 B，栈余量最小 1,408 B。实机水位仍未知。

| 检查 | 结果 |
| --- | --- |
| Schema、本地化、`git diff --check` | PASS |
| 资源 | PASS，复用上次临时安装的 Lucide，核对 62 个图标，核对数字模板和原有字形数据，未重新栅格化字体 |
| `python -m platformio test -e native_test` | PASS，10 套件 126/126。两尺寸、Emergency Font、中英文、12/24 小时、有效与无效时间、室内采样与失效恢复、无传感器、缺失字段、降水 0% / 100%、同步与过期优先级、负数缩放裁剪、弹窗关闭和 Toast 消失。局刷与全绘逐字节一致 |
| `native_sim` 构建和 `tools/check_sim.py` | PASS，296×128 与 400×300，检查横条、三行预报、分割线、时钟往返与旧有回归。额外检查两种时钟各往返天气 5 次，时钟帧保持一致。README 的天气预览与回归 PBM 像素一致 |
| 模拟外设 | PASS，`python tools/test_drivers.py` 覆盖 keys、RTC、panel、SD、Wi-Fi |
| 四目标构建和 `tools/check_budget.py <目标> --check --top 2` | PASS，详见上表。ESP8266 工具链的 `elf2bin.py` 有 Python 转义字符警告 |
| A7 LX106 交互 | PASS，独立 `--live` 实例加载 659,648 B InkSlip 固件，禁用自动按键、网络桥接及温湿度漂移。未改用户桌面实例或存档。无快照、有快照分别走首页、时钟、天气、时钟、首页，两次时钟及两次选中时钟的首页帧逐字节相同。有快照时按下一项模拟缺配置同步失败，Toast 消失后原天气帧逐字节恢复。与原生模拟器相同的实况区和三行预报逐像素相同。两次均 `fs=1 config=1 panelInit=1 indoor=1 rtc=0`，未验证有效 RTC 与联网成功路径 |
| Web | NOT RUN，未改 Web、Schema、翻译或嵌入头 |
| 实机 | PENDING HARDWARE VALIDATION。未刷机或操作串口。按 HW-07、10 核对有效 RTC、SHT30 读数变化、负温度、过期、断网保留、重连同步、刷屏残影及堆栈水位和 WDT |

本轮临时证据目录为 `/tmp/inkplus-weather.WrVuunXt/`，含 `base.budget`、`final.budget`、`final.log`、`checks.log`、`native-final.log`、`sim-final.log`、`check-sim-final.log`、`drivers.log`、`*.su`、`elf-syms.log`、`preview_weather.py`、`empty.log`、`snapshot.log` 和两次通过的原始 PBM 目录 `route-ew23pxzz/`、`route-iudmbqwi/`。临时模拟 LittleFS 使用同一 SDK 的 littlefs 与 `LFS_NAME_MAX=32`，写入 143 B 的 v3 样本。首次误用默认 255 导致挂载失败，`bad-fixture.log` 仅供排查。在仓库根设置 `export D=/tmp/inkplus-weather.WrVuunXt` 后可用 `bash "$D/make-fixture.sh"` 和 `bash -o pipefail "$D/a7.sh"` 复测，前提是上述临时环境与启动目录仍在。

#### 天气改版前的 InkSlip 交互基线

- **PASS**。在上述原装 A7 模拟器的独立 `--live` 实例中加载第六项 InkSlip 固件，禁用自动按键、A7 网络桥接和温湿度漂移。短按 3 选中时钟，依次长按 3 三次进入时钟、切换天气、回到时钟，最后长按 2 返回首页。串口依次收到 action 2、3、3、3、4。两次时钟帧逐字节一致，返回首页时也与原选中时钟的首页帧逐字节一致。未操作用户桌面上的实例。
- [当前时钟](firmware/sim_out/a7/inkslip-clock.png) 和 [改版前天气](firmware/sim_out/a7/inkslip-weather.png) 为设备固件经模拟器输出的 296×128 画面。该轮 `rtc=0`、无室外快照，覆盖离线空状态。不能替代有数据的天气回归。共 6 幅原始 PBM 和串口日志在 `/tmp/inkslip-a7.44rAEdYa/out/route-9rinvt7d/`，在上层工程目录执行 `python check-weather-route.py` 可复测。
- 上述为第六项固件的基线。第七项的天气空状态另有新截图，见下节。

### 第六项 · A7 时钟布局与 InkSlip 交互

- 本轮只做时钟。已核对 `ea1fd14/src/clock_page.cpp`、`clock.cpp` 和两张 A7 参考图。决策见 [ADR-0034](docs/adr/0034-clock-layouts.md)。沿用原有 `clockMinimalEnabled`，保持 Web 提示和 Schema 约定，开启极简后隐藏室内外读数。两版的电量均由 SystemBar 处理。未增加节气、自定义文案、倒计时或粉丝数。
- `firmware/lib/apps/clock_screen.cpp` 和 `utility_screens.h` 实现默认上时下分、左温度与星期、右湿度与日期，底栏居中显示农历或节日与天气摘要，缺少快照时提示切换天气。快照满 6 小时按秒显示过期。无传感器能力时隐藏读数，读取失败显示 `--`。极简时钟横排时分，日期、星期和农历移到底栏。顶栏显示本地时区与 12 小时制 AM/PM。分钟、室内读数和天气变化分区失效，跨本地日期时整屏重绘，保留定时全刷和确认互切天气。
- `firmware/lib/gfx/{canvas,display_numerals,icons}.{h,cpp}`、`tools/gen_ui_assets.py` 增加 1.5 倍和 2 倍数字绘制、裁剪下按原点采样的 Flash 位图读法，以及从官方 Lucide droplet 生成的 16 px 湿度图标。原有数字点阵逐字节不变，未增加字库和帧缓存。
- `firmware/test/test_{apps,gfx}/test_main.cpp`、`tools/check_sim.py` 增加原生像素测试和经设置菜单切换布局的回归。文档更新包括 `README.md`、`docs/images/clock_296x128.png`、`docs/adr/{README,0023-clock-and-resume,0034-clock-layouts}.md`、`docs/{architecture-v2,development,hardware-validation,user-guide}.md`。
- [模拟器双布局对照](firmware/sim_out/clock-layouts.png) 和 [总览](firmware/sim_out/index.html) 已更新，均为本机忽略文件。单屏见 `firmware/sim_out/{296x128,400x300}/{clock,clock_minimal}.png`，原始 1-bit 像素均与回归 PBM 一致。模拟时间、室内读数、天气与电量均为演示数据。

#### 第六项验证记录

沿用 `source /tmp/inkplus-a7.v5hvhVCc/venv/bin/activate`。本次改动前重新读取第五项的同工具链产物作为基准。以实际 BIN 和链接后静态 RAM 计，单位 B，预算未变。

| 目标 | BIN 第五项 -> 第六项 | Flash 余量 | 静态 RAM 第五项 -> 第六项 | 预算 |
| --- | ---: | ---: | ---: | --- |
| esp8266 | 657,680 -> 658,992 (+1,312) | 19,908 | 53,204 -> 53,196 (-8) | PASS |
| esp32 | 1,046,368 -> 1,047,744 (+1,376) | 7,386 | 75,392 -> 75,376 (-16) | PASS |
| esp32c3 | 1,045,760 -> 1,047,072 (+1,312) | 8,058 | 59,108 -> 59,100 (-8) | PASS |
| esp32s3 | 1,001,392 -> 1,002,768 (+1,376) | 52,362 | 75,456 -> 75,456 (0) | PASS |

四目标 `gRuntime`、`gFb` 在零初始化段。ESP8266 静态 RAM 预算仅余 **52 B**，`kDroplet16` 和 `kLargeBitmaps` 在 Flash。用 ESP8266 交叉编译器的 `-fstack-usage` 查到单函数栈帧为 ClockScreen::render 288 B（第二项记录 192 B）、onEvent 240 B、refreshCalendar 128 B、drawSide 144 B、layoutNumerals 144 B、drawBitmap1BppScaled 128 B。时钟局部文本缓冲最大 80 B。嵌套调用和中断叠加后的栈余量及运行时堆未在实机测量。

| 检查 | 结果 |
| --- | --- |
| Schema、本地化、`git diff --check` | PASS |
| 资源检查 | PASS，在临时目录按项目版本安装 `lucide-preact@1.94.0`，`tools/gen_ui_assets.py --check` 核对 62 个图标。另核对数字模板与实现，保留原点阵，未重新栅格化字体 |
| `python -m platformio test -e native_test` | PASS，10 套件 125/125。含双尺寸、Emergency Font、中英文、跨春节午夜、12/24 小时、无传感器、丢失读数、天气过期、弹窗关闭、Toast 消失和缩放裁剪。局刷与全绘逐字节一致 |
| `native_sim` 构建和 `python ../tools/check_sim.py .pio/build/native_sim/program` | PASS，296×128 和 400×300，含极简开关、分割线、天气往返和原有图片回归。另测两尺寸下两种设置各连续往返天气 5 次，时钟帧保持一致 |
| 模拟外设 | PASS，`python tools/test_drivers.py` 覆盖 keys、RTC、panel、SD、Wi-Fi |
| 四目标 PlatformIO 构建和 `tools/check_budget.py <目标> --check --top 2` | PASS，详见上表。已有的 FilesScreen 路径与容量文本可能截断警告仍存在 |
| Web | NOT RUN，未改 Web、Schema 或嵌入头文件 |
| 实机 | PENDING HARDWARE VALIDATION。未访问串口或刷机。按 HW-07 检查 RTC、SHT30 和电量、双布局跨午夜、局刷残影及定时全刷，记录堆栈水位和 WDT |

本次证据在 `/tmp/inkplus-clock.o60WvFKy/`，含 `base.budget`、`final.budget`、`native-final.log`、`sim-final.log`、`check-sim-final.log`、`final.log`、`drivers.log`、`stack.py`、`*.su`、`elf-syms.log`、`check_templates.py`、`extra.py`、`preview_ui.py` 和 `gallery.py`。预览脚本借用上次临时目录的 JPEG 样本。

### 逆向分析来源约定

后续优先使用用户提供的 **`/home/mf/下载/a7_re_workspace_ea1fd14_sim_only.tar.gz`**。压缩包 SHA-256 为 `fa73a4db75aef3e243e26ff432e20bf48f2ddb4e7fe8710175041428fe80ebce`。原 `/home/mf/InkPlus/A7-全部导出-20261226.zip` 用于追溯原版、独立分支和日用版差异。旧 `a7_re_*_d703160` 结果只作历史对照。所有 A7 候选镜像都仅供 LX106 模拟器验证，禁止刷机。

#### 统一逆向包 ea1fd14

- `platformio-re` 分支提交 `ea1fd142482eae398abad8eee0101ad27296ae25` 已合并天气、文件、时钟、配网、设置、图片历史和 TXT 阅读七个模式。固件基线为 `476ab4c`，`ea1fd14` 只修订场景与文档。包内 `HANDOFF.md` 仍停留在 `8018bf8`，当前结果看 `PACKAGING_SUMMARY.md`、`README.md` 及 `results_bfa47644_final.json`。
- 包校验 PASS。Git bundle 在仓库外核验完整历史，`git fsck` 通过，109 个受版本管理文件逐字节匹配。原版 A.bin、FS.bin、rom.bin 和候选 BIN、ELF 共 5 个文件通过包内 SHA-256 校验。原版三个镜像与第五项相同。新候选 BIN 的 SHA-256 为 `bfa47644067a2281a72ab906145778516fcf535e55a0d9b2210ebf83f3fd3034`，REA 静态证据为 `ev_d05ff6c4556655100b4030d260cecba47efe7591546574b007754555e7f9fc8b`。
- 包内报告的阶段检查为 14/14 PASS。已逐项核对 194 个场景名称和分组计数，188 PASS，2 FAIL（`picture_random`、`wallpaper_bmp`），3 TIMEOUT（`set_idle_presses`、`set_idle_wifi`、`txt_auto`），1 STOCK_BUG_UNCHANGED（`txt_full_refresh`）。自定义 TrueType 时钟字体仍是独立原型。新包已含节气逻辑，入口见 `src/clock.cpp`、`src/clock_page.cpp`。全量数字来自包内记录。
- 本地双侧模拟 PASS，原版与 `bfa47644` 重跑 `action_sd_picture`、`picture_list`、`action_picture_folder`、`picture_timeout`、`picture_missing`、`picture_sd`，另补测切图后空闲保存和休眠，共 7/7，39 对 PBM 逐字节相同。串口、设置扇区摘要、文件系统一致。新包核对只更新本文件与 `docs/a7-picture-history.md`，未改固件。临时目录 `/tmp/inkplus-history.MiRpKTMR/ea1fd14/` 含单独的 `verify.git`、解包的 `a7-re/`、`replay.log`、`check_changed.py`、`history-changed.log` 和 `candidate.json`。未向 v2 导入 Git 历史。

### 第五项 · 图片历史评估与离线分区回归

- [docs/a7-picture-history.md](docs/a7-picture-history.md) 新增行为表、证据版本、复现步骤、结果摘要和 v2 建议。完整导出 ZIP 的 `子代理/files-picture/源码-files-picture.tar.gz` 含原版 `reference/{A.bin,FS.bin,rom.bin}` 和 LX106 模拟器。下文提到缺少原版镜像仅指四个补充包。三个镜像均已核对 SHA-256，只在临时目录运行模拟器，未操作实机。
- A7 只有一条图片路径和一个目录，选图后保存并重启。普通切图后空闲超过 60 秒保存，之前断电恢复上一次记录。删除或改名后仍记着旧路径，恢复原文件后可重开。同路径等长替换显示新图。启动缺卡可误开内部同名图，浏览中模拟拔卡再切图则提示文件不存在并休眠。已验证重插后重启恢复。改名通过更换文件树模拟，未操作原版 Web。旧 `d703160` 包的 `action_sd_picture`、`picture_list` 对照曾为 FAIL，新包结论见上。
- `firmware/test/test_vfs/test_main.cpp` 增加 `test_sd_image_path_never_reads_internal_file_when_card_is_absent`。显式预置内部同路径文件，验证缺卡时不能打开、已打开的流在掉卡和卸载后读不到内部文件、只读重挂后可重新打开卡上文件。未改 v2 产品代码、持久格式或启动行为。本轮另更新本文件。

#### 第五项验证记录

| 检查 | 结果 |
| --- | --- |
| A7 原版模拟 | PASS，1 个原有场景和 20 个补测，检查设置扇区、帧内容、串口和休眠调用。此组仅跑原版，另见上方新包对照 |
| Schema、本地化、`git diff --check` | PASS |
| `python -m platformio test -e native_test` | PASS，10 套件 123/123。另在临时副本移除 `MountTable::resolve` 的 `/mnt` 隔离判断，8 个 VFS 用例中仅新增用例按预期失败，原代码 8/8 通过 |
| `native_sim` 构建、`tools/check_sim.py` | PASS，296×128 与 400×300，含 BMP 和 JPEG 逐像素回归 |
| 四目标构建和 `tools/check_budget.py ... --check --top 2` | PASS。与第四项同配置，四个 BIN 和静态 RAM 增量均为 0 B。ESP8266 为 657,680 / 53,204 B，FilesWorkspace 距 WorkArena 容量仅余 20 B |
| Web 和驱动模拟 | NOT RUN，本轮只修改原生 VFS 测试和文档，未改 Web、嵌入头或硬件适配器 |
| 实机 | PENDING HARDWARE VALIDATION。按 HW-05 复核缺卡及热拔后不读取内部同名图、重插后可重试、SD 只读和堆栈水位 |

临时证据位于 `/tmp/inkplus-history.MiRpKTMR/`，包括 `a.json`、`probe.py`、`extra.py`、逐场景的 `report.json` 和 PBM、`verified.log`、`allow-root.log` 以及 `*-final.log`。如目录仍在，进入后运行 `venv/bin/python verify.py` 可重新核对保留的输出。固件验证仍用 `/tmp/inkplus-a7.v5hvhVCc/venv`。

### 第四项改动 · 文件管理器 JPEG 预览

- 已复核导出 ZIP 的两个主工作区源码包，以及 `子代理/files-picture/源码-files-picture.tar.gz` 中的 `src/picture.cpp`、`lib/tjpgd/` 和 `tests/pictures/`。本项以 files-picture 的实现和样图作对照，未运行原始固件。保留 TJpgDec R0.03 的 ChaN 许可声明。对照实现的解码池为 3,100 B，另有分带缓冲。
- `firmware/lib/gfx/tjpgd/{tjpgd.cpp,tjpgd.h,tjpgdcnf.h}` 采用 C++17，引入单 MCU 增量接口。只读表用 `progmem.h` 放入 Flash。灰度输出与逆变换共用 256 B，解码池 2,800 B。文件最多 600,000 B，头部最多 64 段，整图最多 65,536 个 MCU。仅支持常见基线灰度和 YCbCr，渐进式、过大的编码表及缺失结束标记的文件会被拒绝。
- `firmware/lib/gfx/jpeg_preview.{h,cpp}`、`image_preview.h`、`thumbnail.{h,cpp}`、`bmp_preview.{h,cpp}`、`bmp_wallpaper.cpp` 复用有序抖动和缩略图绘制。JPEG 保留最多 1,280 B 的 1-bit 缩略图，BMP 保留原 2,500 B 上限。缩略图会损失部分细节。此前逐块画到屏幕、保存文件流并在重绘时重放的方案已移除，避免反复刷新面板和覆盖后无法立即恢复的问题。
- `firmware/lib/runtime/work_arena.h` 和 `firmware/lib/apps/files_screen.cpp` 用带类型标记的联合体互斥管理 BMP 与 JPEG。支持当前列表内混合切换 `.bmp`、`.jpg`、`.jpeg`，忽略大小写。解码完成、失败或取消后关闭流，切换和挂起前先注销任务。只在完成时统一显示图片，重绘不读文件，不改 BookState 或待机壁纸。
- `firmware/test/fixtures/jpeg_sample.h` 使用导出包的 `small.jpg`。`firmware/test/test_gfx/test_main.cpp`、`firmware/test/test_apps/test_main.cpp` 覆盖分片、边界、短读、损坏输入、混合切图、取消、拔卡重试、TransferMode、Home、Toast 和弹窗关闭。两种尺寸均逐字节比较全绘与局刷。
- `firmware/src/main.cpp` 和 `tools/check_sim.py` 新增 `--jpeg`、JPEG 的 `wait` 上限与独立灰度图逐像素回归。更新 `docs/adr/0033-jpeg-file-preview.md`、`docs/adr/README.md`、`docs/architecture-v2.md`、`docs/development.md`、`docs/user-guide.md`、`docs/hardware-validation.md`。

#### 第四项验证记录

沿用 `/tmp/inkplus-a7.v5hvhVCc/venv` 的工具链。左列基准取第三项已记录的同配置构建，右列为本次实测。单位均为 B，Flash 以 BIN 文件大小计。预算未调整。

| 目标 | BIN 第三项 -> 第四项 | Flash 余量 | 静态 RAM 第三项 -> 第四项 | 预算 |
| --- | ---: | ---: | ---: | --- |
| esp8266 | 651,296 -> 657,680 (+6,384) | 21,220 | 53,216 -> 53,204 (-12) | PASS |
| esp32 | 1,040,880 -> 1,046,368 (+5,488) | 8,762 | 75,392 -> 75,392 (0) | PASS |
| esp32c3 | 1,040,208 -> 1,045,760 (+5,552) | 9,370 | 59,108 -> 59,108 (0) | PASS |
| esp32s3 | 995,936 -> 1,001,392 (+5,456) | 53,738 | 75,456 -> 75,456 (0) | PASS |

中断时 JPEG 初版的 ESP8266 静态 RAM 实测 53,444 B，超过 53,248 B 门限。修正了只读表与容量格式串的放置，避开 `std::visit` 产生的常驻分发表。当前 ELF 中 `Zig`、`Ipsf`、`kThreshold` 位于 Flash，四目标 `gRuntime`、`gFb` 均在零初始化段。ESP8266 交叉编译测得 JpegPreview 4,244 B、BmpPreview 4,292 B、ImagePreview 4,296 B、FilesWorkspace 8,124 B，ReaderWorkspace 和共享容量仍为 8,144 B。单函数栈帧为 JpegPreview::begin 64 B、step 32 B、输入 32 B、输出 96 B、jd_prepare 80 B、jd_decomp_step 128 B。嵌套调用、文件系统和中断叠加后的栈余量及运行时堆仍待实测。

| 检查 | 结果 |
| --- | --- |
| `python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`git diff --check` | PASS |
| `python -m platformio test -e native_test` | PASS，10 套件 122/122 |
| `python tools/test_drivers.py` | PASS，keys、RTC、panel、SD、Wi-Fi |
| `python -m platformio run -e native_sim`、`python ../tools/check_sim.py .pio/build/native_sim/program` | PASS，296×128 和 400×300，含 BMP、JPEG 逐像素检查 |
| 附加图片检查 | PASS，A7 五张基线 JPEG 和九张附加样图各跑两个尺寸，和 Pillow 独立采样参照的像素差异均低于 0.2%。含 600,000 B、重启标记、奇数边长与 1/8 缩放。A7 渐进式和 600,001 B 均按预期失败。另跑 26 次 BMP 回归，16 次未缩放逐字节相同，10 次缩放有输出 |
| 原生模拟器 ASan 与 UBSan | PASS，17 个 JPEG 输入各跑两个尺寸，34 次均未报告异常 |
| `esp8266`、`esp32`、`esp32c3`、`esp32s3` 构建和 `tools/check_budget.py ... --check --top 10` | PASS，详见上表 |
| Web | NOT RUN，未改 Web、Schema 或嵌入头文件 |
| 实机 | PENDING HARDWARE VALIDATION。可见 USB 串口但未确认连接的板卡，未打开串口或刷机。按 HW-05 复测内部存储和 MicroSD，检查加载时按键可用、完成时统一显示、弹窗关闭后图像完整、拔卡后能重试。记录单片及整图耗时、最小空闲堆、最大块、栈余量和 WDT |

临时验证目录为 `/tmp/inkplus-jpeg-verify/`，包括 `final.budget`、`native-final.log`、`build-final.log`、`stack.py`、`*.su`、`verify_jpeg.py`、`manual-final.log` 和 `sanitizer.log`。已有的 FilesScreen 路径与容量文本可能截断警告仍在。

### 第三项改动 · BMP 待机回退

- `firmware/lib/gfx/bmp_wallpaper.h`、`bmp_wallpaper.cpp` 新增纯 C++17 流式 BMP 解码器。支持 1/4/8/16/24 位 Windows BMP、RGB555/RGB565 掩码、正负高度、500×500 上限和有序抖动。每个输入片段最多 240 B，先验证待绘行，再写入现有单帧 Canvas，不保存第二帧。
- `firmware/lib/apps/apps_registry.cpp` 在 `StandbyMode::kWallpaper` 下继续优先读取尺寸匹配的 `/var/state/wallpaper.bin`。裸帧不可用时尝试 `/休眠壁纸.bmp` 与 `/books/休眠壁纸.bmp`，损坏、短读或不支持时保留原裸帧并回退 ProgressCard。
- `firmware/lib/vfs/fhs_paths.h` 增加两个兼容路径常量。`docs/adr/0032-bmp-standby-fallback.md`、架构蓝图、用户指南和实机验证表记录了路径优先级、内存边界和 HW-05 补测。
- `firmware/test/test_gfx/test_main.cpp` 覆盖五种位深、上下行序、居中、短读和失败不改帧。`firmware/test/test_apps/test_main.cpp` 覆盖 `renderStandbyScreen` 的根目录 BMP 回退。

本项选择在深睡收尾内同步完成两遍有界读取。第一遍验证所需行，第二遍绘制。这样不增加常驻帧缓冲，也不替换已存在的裸帧。进入深睡后的同步解码不提供用户按键取消，损坏输入会快速回退进度卡，实机仍需观察 WDT 和耗时。

#### 第三项验证记录

| 检查 | 最新结果 |
| --- | --- |
| `python tools/gen_schema.py --check`、`git diff --check` | PASS |
| `python -m platformio test -e native_test` | PASS，10 个套件共 117/117 |
| `python ../tools/test_drivers.py` | PASS，keys、RTC、panel、SD、Wi-Fi |
| `python -m platformio run -e native_sim`、`python ../tools/check_sim.py .pio/build/native_sim/program` | PASS，296×128 和 400×300 |
| 四目标构建 | PASS，`esp8266`、`esp32`、`esp32c3`、`esp32s3` |
| `tools/check_budget.py ... --check --top 10` | PASS。ESP8266 BIN/RAM 为 651,296 / 53,216 B，ESP32 为 1,040,880 / 75,392 B，ESP32-C3 为 1,040,208 / 59,108 B，ESP32-S3 为 995,936 / 75,456 B |
| Web | NOT RUN，未改 Web、Schema 或嵌入头文件 |
| 实机 | PENDING HARDWARE VALIDATION。需按新增 HW-05（BMP 待机回退）记录耗时、最小空闲堆、最大块、栈余量和 WDT |

#### 初版 BMP 预览行为（JPEG 接入前）

从内部存储或已挂载 MicroSD 选择 BMP，确认“打开”。上一项 / 下一项在当前最多 48 项的列表中循环找 BMP，确认或返回退出。加载中可切图、回首页或进入传书。恢复时回到文件列表，保留选择。预览与 TXT 阅读、待机壁纸分开，未增加配置或持久记录。

支持宽高各 1–500 像素的 Windows BMP，含 1/4/8 位索引色、16 位 RGB555、16 位 RGB555/565 掩码和 24 位 BGR，支持正负高度。保留 SystemBar，在内容区居中等比显示。使用有序抖动和有界缩略图，大图会损失部分细节。第四项已加入 JPEG。图片历史、自动轮播和从文件菜单设壁纸仍未实现。

### 压缩包与证据

已在仓库外解包 `/home/mf/InkPlus/` 顶层全部四个 tar.gz，逐个读取普通文件并计算 SHA-256。共 384 份文件，按内容去重后 285 份。

| 压缩包 | 已核对内容 |
| --- | --- |
| `a7_re_artifacts_d703160.tar.gz` | 179 份。导出报告、结构化汇总、逐条日志及 171 份场景对比 JSON。报告中的 14/14 阶段通过，194 个导航场景中 143 通过、13 失败、2 超时、36 未运行，均为 A7 导出结果 |
| `a7_re_source_d703160.tar.gz` | 88 份。重点核对 `a7-re/src/picture.cpp`、`src/files.cpp` 与 `scripts/file_cases.py` 的格式、目录和切图场景。源码包中 88 份文件与工作区包同路径内容一致 |
| `a7_re_sim_only_firmware_7efa7ac5.tar.gz` | 4 份。BIN 和 ELF 均通过包内 SHA256SUMS 校验。REA CLI 按 ESP8266 镜像静态检查 BIN |
| `a7_re_workspace_d703160_sim_only.tar.gz` | 113 份。联合工作区的镜像和结果与独立包一致。内含增量 Git bundle，缺少前置提交 `f2864e0` 和 `82155f7`，没有导入当前仓库 |

候选 BIN 的 SHA-256 为 `7efa7ac5879a63d99624d10638ed05ca49d2bcd3bf20a3efe2982daf25b3728c`。REA Evidence ID 为 `ev_991ec38c4d7765ee2d15af1726439d5b1fd6d33387f55a324b3caa1164a826b5`。本次用本机 REA CLI，未更改 MCP 注册。**A7 候选镜像仅供 LX106 模拟器验证，禁止刷机。** 包中没有原始 `A.bin`、`FS.bin` 和 `rom.bin`，未重跑原版对照，也未移植二进制、资源或模拟器代码。此处以行为和场景为参照，用 v2 的单帧缓冲、VFS 与协作任务独立实现。

### 第一项改动 · BMP 预览

- `firmware/lib/gfx/bmp_preview.h`、`bmp_preview.cpp` 新增零堆有界解码器，每个工作片至多读取一行。解码完成前不绘制部分结果。
- `firmware/lib/runtime/work_arena.h`、`firmware/lib/apps/files_screen.h`、`files_screen.cpp` 将缩略图、流和分区标题放进 FilesWorkspace。复用现有 Lucide 图片图标、文件菜单、错误提示和 TaskRunner。切图、挂起及退出时释放借用。
- `firmware/test/test_gfx/test_main.cpp`、`firmware/test/test_apps/test_main.cpp` 增加 5 个测试，覆盖位深、调色板、行序、缩放裁剪、短读、重试、任务满载、拔卡、导航和两尺寸全绘与局刷一致性。
- `firmware/src/main.cpp` 原生模拟器增加 `--bmp` 与 `wait`。独立输入文件只读，脚本等待上限 512 次 Tick。`tools/check_sim.py` 对 200×100 的 24 位 BMP 做逐像素回归。
- `docs/user-guide.md`、`docs/development.md`、`docs/architecture-v2.md`、`docs/hardware-validation.md` 更新操作、模拟器、内存归属和 HW-05 实机步骤。

### 第一项验证记录（预算优化前）

使用临时虚拟环境 `/tmp/inkplus-a7.v5hvhVCc/venv`，版本为 PlatformIO 6.2.0，已安装 Pillow 和 ESP32 工具所需的 intelhex。若临时目录仍在，可执行 `source /tmp/inkplus-a7.v5hvhVCc/venv/bin/activate`。原始压缩包均保留，可重新生成临时文件。

| 检查 | 结果 |
| --- | --- |
| `python tools/gen_schema.py --check`、`git diff --check` | PASS |
| `python -m platformio test -e native_test` | PASS，10 个套件共 115/115 |
| `python -m platformio run -e native_sim`、`python ../tools/check_sim.py .pio/build/native_sim/program` | PASS，296×128 和 400×300 |
| 按 A7 样本规格独立生成的附加检查 | PASS，13 组 × 2 尺寸。16 次未缩放内容区逐字节吻合，10 次缩放检查黑白像素均有输出。临时脚本为 `/tmp/inkplus-a7.v5hvhVCc/verify_bmp.py`，依赖环境变量 `T` 指向其所在目录 |
| PlatformIO 构建 | PASS，esp8266、esp32、esp32c3、esp32s3 |
| Web | NOT RUN，未修改 Web、Schema 或嵌入头文件 |
| 实机 | PENDING HARDWARE VALIDATION，未刷写或操作串口设备。按 HW-05 补测延迟、热拔、闪屏、SD 只读、最小空闲堆、最大块与栈余量 |

同工具链在未改动的 `981c26a` 与本次工作区执行 `tools/check_budget.py <目标> --check --top 10`。下表均为字节，Flash 按 BIN 大小计。ESP32 三目标改动前后均超过 1,055,130 B 上限，未放宽预算。

| 目标 | BIN 基线 -> 当前 | 静态 RAM 基线 -> 当前 | 预算 |
| --- | ---: | ---: | --- |
| esp8266 | 648,672 -> 652,272 (+3,600) | 53,240 -> 53,204 (-36) | PASS |
| esp32 | 1,154,160 -> 1,157,840 (+3,680) | 75,644 -> 75,604 (-40) | FAIL，Flash |
| esp32c3 | 1,135,232 -> 1,138,720 (+3,488) | 59,316 -> 59,284 (-32) | FAIL，Flash |
| esp32s3 | 1,108,608 -> 1,112,320 (+3,712) | 75,500 -> 75,460 (-40) | FAIL，Flash |

ESP8266 交叉编译测得 FilesWorkspace 为 8,120 B，ReaderWorkspace 为 8,144 B，共享区容量不变。ELF 中 `gRuntime` 为 12,504 B、`gFb` 为 4,736 B，均在 .bss。抖动表在 Flash。解码器 begin 与 step 的栈帧分别为 80 B 和 64 B，整条调用链与中断叠加后的余量仍需实测。原生编译仍有原有的 SD 虚拟目录名称写入 32 B 路径缓冲的格式截断警告。

### 第二项改动与验证 · ESP32 Flash 预算

- `firmware/platformio.ini` 与 `firmware/scripts/link_flags.py` 统一 ESP32 系列的 `-fno-exceptions`，在 Arduino 的 `nosys.specs` 后追加 `--specs=nano.specs`。仅 C3 移除链接器默认的 `-fno-lto` 并启用 `-flto`。不改预算、分区、Web 包或 ESP8266 编译选项。依据见 [ADR-0031](docs/adr/0031-esp32-flash-budget.md)。
- `clock_screen.cpp`、`weather_screen.cpp`、`settings_screen.cpp` 与 `utility_screens_internal.h` 复用整数格式化，温度和容量保留一位小数，湿度按 0–100% 取整。恰好半单位时按绝对值进位，例如 -0.25°C 显示 -0.3°C，48.5% 显示 49%。`transfer_server.cpp` 用 Arduino 的 `IPAddress::fromString` 读取 WifiManager 格式化的 AP 地址。SDK 仍可能链接 `sscanf`。
- `firmware/test/test_apps/test_main.cpp` 补充格式化边界、两种尺寸室内栏像素和局刷与全绘一致性检查。`tools/driver_tests/` 修复在 `981c26a` 同样出现的编译失败，将 Flash 字符串宏放回模拟 `pgmspace.h`，并为普通模拟 FAT 文件补齐系统和隐藏属性查询。

用同一虚拟环境重建 `981c26a`、本轮工作区剔除预算改动的 BMP 版本、当前版本。下表以本轮实际复测为准，单位为 B。中间列的 BMP 版本与第一项记录略有差异。以 `tools/check_budget.py` 读取的实际 BIN 计量，勿混用 PlatformIO 的程序段汇总。

| 目标 | BIN 基线 -> BMP -> 当前 | 本项节省 | Flash 预算余量 | 静态 RAM 基线 -> BMP -> 当前 |
| --- | ---: | ---: | ---: | ---: |
| esp8266 | 648,672 -> 652,384 -> 649,184 | 3,200 | 29,716 | 53,240 -> 53,216 -> 53,156 |
| esp32 | 1,154,160 -> 1,157,952 -> 1,038,640 | 119,312 | 16,490 | 75,644 -> 75,604 -> 75,392 |
| esp32c3 | 1,135,232 -> 1,138,800 -> 1,038,096 | 100,704 | 17,034 | 59,316 -> 59,284 -> 59,100 |
| esp32s3 | 1,108,608 -> 1,112,416 -> 993,792 | 118,624 | 61,338 | 75,500 -> 75,460 -> 75,456 |

第二项完成时 ESP8266 静态 RAM 距门限为 **92 B**。四目标 `gRuntime` 与 `gFb` 均在零初始化段。ESP8266 用 `-fstack-usage` 对照 BMP 版本和当前版本，时钟绘制 192 -> 192 B，天气绘制 416 -> 368 B，设置信息项 96 -> 96 B（容量格式化辅助函数另占 32 B），`tickCaptiveDns` 96 -> 64 B。这些是单函数栈帧，设备运行时堆和累计栈余量未知。

| 检查 | 最新结果 |
| --- | --- |
| Schema、本地化、`git diff --check` | PASS |
| `python -m platformio test -e native_test`、`python tools/test_drivers.py` | PASS，10 个套件 116/116，模拟外设通过 |
| `native_sim`、`tools/check_sim.py`、附加 BMP 回归 | PASS，296×128 和 400×300。13 组样本各跑两种尺寸，16 次未缩放逐字节吻合，10 次缩放验证非空 |
| 四目标构建与 `tools/check_budget.py ... --check --top 10` | PASS，ESP32 系列另核对镜像校验和、哈希、Newlib Nano 链接图及 C3 LTO |
| Web | NOT RUN，未改 Web、Schema 或嵌入头文件 |
| 实机 | PENDING HARDWARE VALIDATION。未刷机或操作串口。适配板卡后检查冷启动、时钟和天气温湿度、LittleFS 容量、HW-05 图片与 SD、HW-10 AP 门户与 STA 传书，确认显示完整、退出后 DNS 停止，记录空闲堆、最大块和栈余量 |

原生与交叉构建仍有 FilesScreen 路径或容量文本可能截断的编译警告。临时对照目录为 `/tmp/inkplus-flash-1000`，含 `base.budget`、`bmp.budget`、`final.budget` 和 `stack.log`。临时副本中 PlatformIO 6.2.0 的 `run -v` 在生成 BIN 时出现 SCons `_Null` 异常，常规 `run` 可完成构建。
