# A7 图片历史行为核对

**A7 记住最近一张图片的路径和目录，能跨重启恢复。** 图片列表来自当前目录。浏览时切图与写入记录分开，快速断电可能恢复到上一张。InkSlip 的入口和记录规则见 [ADR-0038](adr/0038-recent-image.md) 和[使用指南](user-guide.md#浏览-bmp-与-jpeg-图片)。

## 统一逆向版本 ea1fd14

后续对照优先使用 `a7_re_workspace_ea1fd14_sim_only.tar.gz`。包中 `platformio-re` 的 Git bundle 含完整历史，109 个受版本管理的文件与 `ea1fd142482eae398abad8eee0101ad27296ae25` 逐字节相同。七个主模式已合并。固件基线是 `476ab4c`，之后的提交只改了场景和文档。包内 `HANDOFF.md` 仍描述较早的 `8018bf8`，以提交、`PACKAGING_SUMMARY.md`、`README.md` 和 `results_bfa47644_final.json` 为准。

- 原版 A.bin、FS.bin 和 rom.bin 与下文实测版本相同。候选 BIN 的 SHA-256 为 `bfa47644067a2281a72ab906145778516fcf535e55a0d9b2210ebf83f3fd3034`。BIN、ELF 通过包内校验。候选仅用于 LX106 模拟器。
- 相对 `d703160`，`src/picture.cpp`、`src/files.cpp`、`src/main.cpp`、`src/storage.cpp`、`src/portal.cpp` 和 `include/structs.h` 均未变。新脚本在首次刷新时释放长按，列表场景等到黑白清屏和初始列表显示完成再输入。旧版两项按键相关的失败在新包中已通过。
- 包内导航明细的 194 个场景名称与脚本逐一相符。图片 34/35 通过，`picture_random` 第二帧仍差 8,710 像素。文件操作 14/14、文件浏览 10/10、菜单 13/13 通过。待机壁纸单独统计，`wallpaper_bmp` 仍有帧数差异。

### 本地双侧复测

在单独解包的 `a7-re/` 目录使用包内原版和候选运行以下场景。六项均 PASS，包括旧版未通过的 SD 选图和图片列表。没有改动包内的比较断言。

```bash
A7_JOBS=6 python scripts/navigate.py action_sd_picture picture_list action_picture_folder picture_timeout picture_missing picture_sd
```

另用相同的 `navigate.compare` 补测一次切图后空闲保存。按下文构造 a、c，初始模式 6，路径 `/pics/a.bmp`，目录 `/pics`，预期 3 帧。脚本为 `frame:2,steps:1000000,hold:3:100,frame:3,steps:1000000,skip:60001,asleep,end`。双方最新记录都为 `/pics/c.bmp` 和 `/pics`，且都请求深睡直到复位。此组直接预置模式 6，设置扇区摘要前缀为 `31489847`，下文通过文件菜单启动的实验使用不同的初始槽位。

七项共 39 对 PBM 逐字节一致，串口、设置扇区摘要和文件系统比较均通过。新增场景独立于包内的 194 项统计。

## 原版模拟结果

在 LX106 模拟器中运行 `reference/A.bin`，关闭 Web 和自动按键。下表的“重启”均指带上一次模拟 Flash 状态另起进程，不继承普通 RAM。结果来自 1 个原有场景和 20 个补测场景。所有补测都检查了帧、设置扇区、串口或休眠调用，没有耗尽指令预算。

| 操作 | 观测 | 场景 |
| --- | --- | --- |
| 在文件管理器打开子目录图片 | 6 帧、两次启动。模式从 2 变成 6，保存 `/pics/a.bmp` 和 `/pics`，重启后显示原图 | `action_picture_folder` |
| 关闭历史开关后从文件管理器打开根目录图片 | 开关仍为 0。保存模式 6 和 `a.bmp`，目录为空，重启后正常显示。关闭菜单入口仍可写入路径 | `open_history_off` |
| 从 a 切到 c，空闲保存前退出模拟器 | 已显示 c，设置扇区没有变化。重启显示 a | `before_idle`、`restart_prior` |
| 从 a 切到 c 或 JPEG b，末帧后快进 60,001 ms | 串口输出新路径与目录，设置扇区改变，调用无限期深睡。重启后 c 的整帧、b 的四帧显示序列与切图时逐字节相同 | `switched`、`restart`、`switched_jpg`、`restart_jpg` |
| 在设备文件菜单删除已记住的 `a.bmp` | 重建 LittleFS 内容确认 a 已删除、b 仍在，整个设置扇区未变，仍记着 a | `picker_delete` |
| 让已记住的 BMP 消失，或保留内容仅改名 | 两组输出逐帧相同，出现“文件不存在”后调用深睡，记录未清除。在原路径放回文件，下次重启显示 a | `deleted`、`renamed`、`restored` |
| 在原路径用等长的不同 BMP 替换 a | 显示与 c 完全相同的帧。没有按原文件内容找回 a | `replaced` |
| 让已记住的 JPEG 消失 | 串口出现 `Jpeg file not found`，屏幕出现路径和“文件不存在”。快进后仍输出原路径再休眠，扇区未变。BMP 缺失时更早进入休眠 | `missing_jpg` |
| 从卡中打开 a，或在卡中从 a 切到 c | 保存的根目录文件名为 `a.bmp`，目录为空，SD 开关为 1。正常切图显示卡上两张图 | `open_sd`、`sd_ok` |
| 开机缺卡 | 内部存在同名文件时显示内部图片 c。没有同名文件时提示文件不存在并休眠，插卡重启显示卡上的 a | `no_sd`、`sd_absent`、`sd_reboot` |
| 已显示卡上的 a，切图前断开虚拟卡 | 后续 SPI 确实访问了已断开的卡。即使内部有同名文件，也提示文件不存在并休眠。设置未变，插卡重启恢复 a | `sd_pull`、`sd_back` |

本次改名通过替换模拟文件系统完成，验证了改名后的恢复行为。没有通过原版 Web 界面执行改名。拔卡模拟覆盖两次显示之间的断开，未覆盖正在传输单个块时的电气时序。快进用于触发空闲分支，不用于测量墙钟耗时。

## 原版复现环境和早期对照

- 以 `A7-全部导出-20261226.zip` 中的 `子代理/files-picture/源码-files-picture.tar.gz` 为复现环境。包内汇报标注 `dc632e15b56c549430e9d44dd2d90029370b0579`。源码包 SHA-256 为 `64690532ff2ceb441022a37bc99f69ff99e26aa66dd0ac1eb30cc2a0002e5fea`。在 `reference/` 运行 `sha256sum -c SHA256SUMS`，原版 A.bin、FS.bin、rom.bin 均通过。
- 原版 A.bin 的 SHA-256 为 `d8a5f0087234990fec9d2b78b0e05dbf57b61707b5e9de113020a6d360e1dc37`。REA 静态检查 ID 为 `ev_252d61542cc1d6c18f30d4fbdf540b9f661f4f103abd31962317824ad63db221`，只用于核对镜像身份和 ESP8266 头。头部没有描述从偏移 `0xdb0` 开始的后续内容。上表依据模拟器输出。
- 主工作区 `A7-PlatformIO-8018bf8.tar.gz` 尚未合入 files-picture。`re-out.tar.gz` 中 `menu_picture_only`、`menu_no_history`、`menu_empty_history` 及其反向场景共六项通过，比较时的候选镜像前缀为 `cd90af6a`。`A7-daily-v1.17.1-rc1.tar.gz` 的 `build.py` 第 453–477 行修改默认图片历史，不能据此推断原版出厂值。
- `export-files-picture-results.tar.gz` 的 `picture_missing` 标为失败，双方都是 3 帧，像素差全为 0。该包没有 `picture_timeout` 和 `action_picture_folder` 的对照结果。补充包 `a7_re_artifacts_d703160.tar.gz` 中这三项均通过，另有 `picture_folder`、`picture_turn`、`picture_sd` 和 `action_picture` 通过。原有 `picture_timeout` 未切图，记录摘要没有变化，单靠这项无法验证新路径落盘。
- 早期补充包的候选镜像前缀为 `7efa7ac5`。`action_sd_picture` 仍为 FAIL，双方分别 5 / 7 帧且设置不同。`picture_list` 也为 FAIL。补测 `open_sd` 在原版延长长按后成功，仅说明这条原版路径可用。本次未重跑 `7efa7ac5`。所有 A7 镜像仅用于模拟器。

### 源码解释

以下为 files-picture 分支对行为的实现，可与上述观测交叉核对。`a7_re_source_d703160.tar.gz` 的 `src/picture.cpp` 与该分支逐字节一致。

| 位置 | 可核对的行为 |
| --- | --- |
| `include/structs.h`、`src/storage.cpp` 的 `latest` / `storeSettings` | 4 个轮换槽保存设置快照。每个快照只有一组图片字段。模式偏移 4，轮播 19，SD 开关 22，历史开关 29，书名 156，图片路径 220，目录 310。后两个字段各 90 B。内容未变时跳过写入 |
| `src/main.cpp` 的 `menu` / `normalizeMode` / `loop` | 菜单根据历史开关和非空名称决定历史入口，图片模式 6 与阅读模式 7 分开。直接启动模式 6 时进入 `pictureLoop` |
| `src/files.cpp` 的 `useChosen` / `deleteChosen` / `mountStorage` | 打开时先保存模式和路径再重启。删除时没有同步清空记录。启动默认使用 LittleFS，挂载成功才切到 SDFS。补充源码 `d703160` 的 `src/portal.cpp` 中 `createOrRename` 直接改名，未更新图片记录 |
| `src/picture.cpp` 的 `drawPicture` / `pictureKeys` / `leaveIdle` | 按目录枚举 BMP 和 JPG，用文件名找当前序号，实际打开保存的路径。切图改变内存中的路径。普通浏览空闲超过 60,000 ms 后调用保存并休眠。轮播有独立的 RTC 序号逻辑 |

## 复核方法

1. 在独立临时目录解包上述源码包，校验包和三个镜像。使用 Python 3、`littlefs-python==0.19.2` 和 Node.js。本轮运行环境为 Node.js 26.15.0。使用 `scripts/navigate.py` 的 `run("action_picture_folder", "original", ref / "A.bin")` 跑原版单侧，沿用 `--no-web --no-auto-key3 --no-drift`。保留 `out/action_picture_folder/original/flash.json` 和最后一帧。
2. 仅读取模拟器的 `flash.json`。将 `sectors["0x3fa000"]` 做 Base64 解码，按 `scripts/navigate.py::seed` 在偏移 4 取位图，选满足 `(bitmap & (2 << i)) == 0` 的最大槽号 `i`（0–3）。记录从 `8 + i * 0x340` 开始。比较整个 4,096 B 扇区和路径字段，避免将串口输出当作写入成功。不要访问实机 EEPROM。
3. 用 `scripts/file_cases.py::pack` 重建文件系统。更换文件树时只继承地址大于等于 `0x3fa000` 的模拟扇区。a、b 取自 `action_picture_folder`，c 为 a 最后 7,200 B 像素逐字节取反。分别在 `/pics` 放 a 和 c、a 和 b。第 2 帧后等待 1,000,000 条指令，按 GPIO3 100 ms。BMP 第 3 帧、JPEG 第 6 帧后各等 1,000,000 条指令，再用 `skip:60001`。保存前退出的对照组不快进。用各组输出启动新进程。
4. 删除和改名组都保留 b。改名组把 a 移到 `/pics/renamed.bmp`。同路径替换组将 c 写为 `/pics/a.bmp`。设备删除组用 `shots`、模式 2、已记住 `a.bmp`，按 `action_delete` 键序列，短按 100 ms、长按 430 ms。用 `file_cases.storage` 合并模拟 Flash 变更检查文件。关闭历史组用 `shots` 和 `action_picture`，将偏移 29 设为 0。
5. SD 组由 `view("a.bmp", 3, patch={22: bytes([1])})` 建立模式 6 状态。卡上放 a 和 c，内部把 c 放为 `a.bmp` 或仅放为 `c.bmp`。热拔时在第 3 帧后的切图按键前，让模拟器副本中选中 SD 的 SPI 读取返回 `0xff`，记录首次断开后的访问，保持面板传输不变。单独的 `open_sd` 使用 `action_sd_picture` 文件集，两次长按改为 1,500 ms 和 600 ms。
6. 补测使用 `reference/sim/run.cjs` 的临时副本。在非交互脚本模式也启用已有的 `SYSTEM_DEEP_SLEEP` 观察点，记录参数并保存模拟 Flash 后退出。核对 PBM 原始字节、串口和深睡调用。下表给出 SHA-256 前 8 位供定位，比较使用完整内容。

| 检查点 | 设置扇区 | 最后一帧 PBM |
| --- | --- | --- |
| 打开 a 并重启 | `d42a73e4` | `e0de840e` |
| 切到 c，保存前 | `d42a73e4` | `541e09f7` |
| 切到 c，空闲保存后重启 | `3d79cdcb` | `541e09f7` |
| 切到 b，空闲保存后重启 | `5bc0b052` | `36bf4d26` |
| a 删除或改名后启动 | `d42a73e4` | `2c90088e` |

## v2 的实现建议

以下为评估时的原始建议。最终取舍见 [ADR-0038](adr/0038-recent-image.md)。

- **入口和保存时机**。先提供一个显式的“最近图片”入口，保留 [上次功能](adr/0023-clock-and-resume.md) 对 Files 的现有语义。只记录最后一次成功解码的图片。取消、损坏、任务满载或拔卡时保留上次有效记录。合并快速切图产生的写入，离开预览和休眠前处理待保存状态，写入失败给出重试路径。避免照搬 A7 的重启和强制休眠。
- **身份与恢复**。用规范化的绝对 VFS 路径识别目标，从路径推导父目录。每次恢复都要核验用户可见根、实际挂载、隐藏策略和图片扩展名。建议将路径视为快捷入口，允许同路径替换，仅由用户显式打开。若未来加入自动恢复，应先决定如何防止换卡或替换后自动显示另一张图。删除、改名、离线、图片超出当前 48 项列表时均不猜测目标，不跨目录搜索或借用同名文件。回到可操作的列表并允许重试。
- **记录与内存**。建议使用内部 `/var/state/` 下独立的 [RecordStore](../firmware/lib/vfs/record_store.h)，校验版本、长度、完整性和路径，保持 BookState、最近书籍和壁纸独立。ESP8266 静态 RAM 为 53,204 / 53,248 B，FilesWorkspace 为 8,124 B，WorkArena 为 8,144 B。新增 160 B 常驻路径会超预算。可在预览完成且流关闭前读取 `VfsReadStream::path()`，或用目录与选中项重建路径，只在调用期间借用。不可把路径指针带过关闭或挂起。现有 `savedDir_` 仅 128 B，不足以覆盖 VFS 的 160 B 路径缓冲。实际栈开销仍需交叉编译和实机复核。
- **已有保护**。[MountTable::resolve](../firmware/lib/vfs/mount_table.cpp) 阻止未挂载的 `/mnt` 路径落到内部存储。[原生回归](../firmware/test/test_vfs/test_main.cpp) 在内部预置完全同路径的另一个文件，覆盖缺卡启动、旧流中途读失败、卸载、重新打开和只读重挂。后续功能还需验证记录损坏和写满、双尺寸绘制、TransferMode、Home 与休眠，实机按 [HW-05](hardware-validation.md) 补测。
