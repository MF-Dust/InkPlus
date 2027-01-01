# InkSlip v2 硬件复位后恢复最新阅读进度交接

## 当前总目标与验收标准

**已验收**　从首页重开同书时恢复最近一次成功保存的位置。A7 左键接 CH_PD，复位会清空 RTC 内存。用户已分别确认左键复位和完全断电再上电后，页码与首行均一致。补充场景已在模拟环境验证。详见 `docs/hardware-validation.md` 的“复位后恢复阅读进度”。

前序目标为开机空闲时依次更新 RSS，Reader 分片建立完整 PageIndex，后台扫描不影响刚读过的页面回翻。跨组阅读、续读和上一章 / 下一章均能自动找到对应章节，手动浏览目录不被抢走。分页与目录版已完成软件验证和应用升级。

## 已完成改动清单

- **本轮补充验收**　`firmware/test/test_apps/test_main.cpp` 新增 `test_reader_cold_resume_across_chapter_groups_with_complete_index`，重建运行时后从首页核对 140 页长书的跨组跳章、目录选章、窗口外续读、完整索引复用和整帧。更新 `docs/hardware-validation.md` 与本文件。未修改或重刷设备固件，未重开串口。
- **复位进度已实现**　`firmware/lib/apps/reader_screen.{h,cpp}` 的 `positionChanged`、`autoSave`、`onEvent` 在位置变化并成功排版后的下一次 Tick 自动保存。面板忙时合并尚未排版的翻页，连续五次翻页和离开前保留保存保障。写失败保留脏状态，原有模式切换失败保护仍在。
- `firmware/lib/reader/book_state.{h,cpp}` 的 `consider`、`load`、`save` 兼容 v4，按序号加载更新的有效副本，写 v5。无书签时 36 B，最多 16 个书签时 100 B。`firmware/lib/vfs/record_store.{h,cpp}` 的 `writeSlot` 写未选中的副本并读回校验。`firmware/lib/reader/book_repository.{h,cpp}` 的 `loadBookState`、`resumeOffset` 及 `firmware/lib/apps/launcher_screen.cpp` 的 `refreshLastBook` 让首页从已核对身份的记录更新进度，保留 SD 按需挂载。`firmware/lib/reader/text_encoding.h` 更新注释。
- `firmware/test/test_apps/test_main.cpp` 和 `firmware/test/test_reader/test_main.cpp` 增加五项复位与故障测试。`docs/adr/0045-reader-reset-progress.md`、ADR 0021 / 0044、ADR 索引、架构蓝图、部署、使用和硬件验证文档记录决策、限制和结果。

- **目录跟随已完成**。`firmware/lib/reader/chapter_scanner.h`、`firmware/lib/reader/chapter_scanner.cpp` 的 `follow`、`scannedThrough`、`startNear` 保留跨组末两章，按原游标继续。远距离双向跳转回看 8 KiB，探测后只保留有效行首，六组历史耗尽后从书首继续。未读完的标题不提前判定。
- `firmware/lib/apps/reader_screen_internal.h`、`firmware/lib/apps/reader_menu.cpp`、`firmware/lib/apps/reader_screen.h`、`firmware/lib/apps/reader_screen.cpp`、`firmware/lib/apps/reader_render.cpp` 中的 `followChapters`、`chapterDirection_` 和 `tocFollow_` 支持跨组跳章、返回取消、提前打开目录自动选章和保留手动选择。任一读任务报错时撤销两个任务，重新导航或成功排版后可恢复。
- `locales/zh-CN.json`、`locales/en.json` 用跳章等待和取消提示替换原来的目录越界警告。用 `python tools/gen_i18n.py` 重新生成 `firmware/lib/services/i18n_generated.h`、`firmware/lib/services/i18n_generated.cpp`。Web 生成结果未变。
- 回归覆盖 137 章续读、提前进入目录、手动选择、跨组回退、分片标题、拔卡和传书。章节扫描另测无标题长段落、行中伪标题、1,200 章 UTF-16LE 和 UTF-16BE。更新 `docs/adr/0016-cooperative-bounded-tasks.md`、`docs/adr/0023-clock-and-resume.md` 的修订链接和 `docs/roadmap.md`。
- `firmware/src/main.cpp` 在天气、校时和 TransferMode 未占用无线电时，依次调用 `AppRuntime::tickBootRssUpdate()` 和现有的 `net::tickRssSync()`。Reader 有任务且面板、按键和无线电空闲时将循环延时降至 1 ms。
- `firmware/lib/runtime/app_runtime.h`、`firmware/lib/runtime/app_runtime.cpp` 管理开机轮次、抢占后重试、订阅变化和结束条件。`interruptBootRssUpdate()` 在保存、重置配置或准备休眠前释放后台写流，保留世代号供下次检测中断。`notifyModuleActivate()` 在进入 RSS 时结束后台轮次，即使期间没有无线电调度也生效。
- `firmware/lib/runtime/work_arena.h`、`firmware/lib/runtime/rss_workspace.h`、`firmware/lib/apps/rss_screen.cpp` 让前台 RSS 获得新世代，统一执行工作区清理，沿用 `RssUpdate` 的析构取消。
- `firmware/lib/apps/reader_screen.h`、`firmware/lib/apps/reader_screen.cpp`、`firmware/lib/apps/reader_render.cpp`、`firmware/lib/apps/reader_menu.cpp` 实现 `FullIndexTask`、槽位重试、定位、取消与重排。`firmware/lib/runtime/work_arena.h` 增加独立的 32 页 `ReaderHistory`。每五次翻页只自动保存 BookState，索引在 EOF 后的 Tick 发布，离开阅读前保存部分索引或重试失败的发布。
- `firmware/lib/reader/page_index.h`、`firmware/lib/reader/page_index.cpp` 实现 v4 / v5 校验、`checkpointForPage`、`checkpointForOffset`、`recordReplay` 和 `writeSnapshot`。短书使用 v4，长书用 512 B 保存最多 64 个跨书定位点和最近 128 页的长度。旧 v4 长书继续使用原有页数和窗口，分片补齐缺失定位点后升级。同目录临时文件提交后重命名，替换失败保留旧索引。
- `firmware/test/test_apps/test_main.cpp`、`firmware/test/test_reader/test_main.cpp`、`firmware/test/test_runtime/test_main.cpp` 覆盖抢占、单写流、跳页预算、任务槽位、布局与编码切换、读写故障、总页数重开和 BookState 保存。
- `tools/check_sim.py` 在相同索引状态下逐字节验证菜单关闭，单独检查索引完成时正文保持不变。`tools/driver_tests/rss.cpp` 用模拟 Wi-Fi 和 VFS 联合验证真实调度与 HTTP 传输代码。
- `docs/adr/0044-boot-rss-and-full-book-index.md`、`docs/adr/README.md`、`docs/architecture-v2.md` 记录决策、行为及取舍。
- `docs/user-guide.md` 说明开机联网、总页数与跳页取消。`docs/hardware-validation.md` 第 2 节增加开机 RSS 与全书索引的分步实机验收条件及观测指标。

## 已运行验证与真实结果

- **PASS 复位修复**　旧程序冷启动重开同书得到 `Expected 84 Was 0`。在 `firmware/` 运行 `python -m platformio test -e native_test`，10 套 185/185 通过。下列目录版中的 Schema、i18n、Web 单文件检查、设备与驱动测试、native_sim 双视口回归、四目标构建和预算均已重跑通过，另构建 `a7_sim`。两份 340 页样书前翻和回翻通过。LittleFS 内存块设备模型的 163 个 I/O 故障注入后均能读回前一份记录。
- **PASS 仅应用升级**　用户再次确认进度已保存。核对同机元数据，重新双读 4 MiB，比对原版 794,496 B 摘要，备份只读挂载成功，四份 v4 进度记录校验通过。`tools/device.py flash` 带本次备份写入 795,056 B 修复版，应用读回、从 0x0C3000 起的保留区核对通过。新 BIN SHA-256 为 `e779db30ffaa2a3254918cf74a51ff4464b575f06e44a0749e83e4d1b95af33a`，ESP8266 静态 RAM 51,728 B。原配置启动，首刷 1,743 ms。不要重复安装。

- **PASS A7 左键复位**　用户确认前翻一页、等正文刷新完成后直接按左键复位，从首页重开同书，页码和首行均一致。
- **PASS A7 完全断电**　用户另行确认切断全部供电再上电后重开同书，页码和首行均一致。两项均为目视反馈。
- **PASS 本轮软件回归**　`python -m platformio test -e native_test` 10 套 186/186。新增测试初次在第 134 页出现 `Memory Mismatch. Byte 4299 Expected 0xFF Was 0xE3`。跳转后下一次 Tick 才启动下一组章节扫描，现等扫描与保存完成后再比对，保留整帧断言。复跑 Schema、i18n、Web 单文件检查、设备工具 3 项、驱动 4 项、双视口模拟回归、`a7_sim` 和四目标构建及预算均通过。ESP8266 BIN 摘要与已安装版本一致。
- **PASS A7 LX106 模拟**　`tools/run_a7.py --headless` 使用独立模拟 Flash 和合成样书。140 页样书 11 次冷启动整帧一致，另测 50 次前翻后重开、UTF-16LE 长书查找中取消跳页、FAT32 虚拟卡续读及两个本机模拟 RSS 目录。按模拟串口动作和面板完成计数同步输入，避免固定间隔过短导致按键未被采样。只在模拟环境使用测试订阅。

- 固件提交为 4d5a7b4（开机 RSS）与 4c77af8（阅读、目录、索引和复位恢复）。文档与交接记录另行提交。

以下为目录版结果。最初的 `test_jump_rebuilds_old_window_and_preserves_position_on_read_failure: Expected FALSE Was TRUE` 已解决。原因为章节和分页任务共用读流，其中一个出错时另一个仍排队。原断言保留，并补查任务槽已释放、重新导航可恢复。

- **PASS** `git diff --check`、`git diff --cached --check`、`python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`node tools/check_web.mjs`。离线单文件 gzip 59,952 B。
- **PASS** 在 `firmware/` 运行 `python -m platformio test -e native_test`，10 个套件 180/180 通过。包含两种屏幕尺寸、横竖屏的目录、菜单、Toast 与全量重绘逐字节比对。
- **PASS** `python tools/test_drivers.py -v` 4/4 通过，含模拟首源失败、次源中断、恢复发布与关闭无线电。`python tools/test_device.py -v` 3/3 通过。
- **PASS** 在 `firmware/` 运行 `python -m platformio run -e native_sim`、`python ../tools/check_sim.py .pio/build/native_sim/program`，296x128、400x300 均通过。
- **PASS** 本机临时原生测试通过只读 VFS 打开 `firmware/sim_out/adr0044/index340-utf8.txt` 和 `index340-utf16le.txt`。296x128 横屏、标准版式、24 px、开启阅读底栏。两本均为 340 页，逐页向前再回翻到首页，页码、偏移与首页正文一致，各有 340 个不同的正文画面。单页与四页共享窗口的分页读取调用分别为 UTF-8 340 / 85、UTF-16LE 340 / 170。每本回翻 339 次，325 次立即定位，其余最多 4 个 Tick。每本索引仅写一次。以上为主机计数，样书未写入设备。
- **PASS** 在 `firmware/` 运行 `python -m platformio run -e esp8266 -e esp32 -e esp32c3 -e esp32s3`，在根目录运行 `python tools/check_budget.py esp8266 esp32 esp32c3 esp32s3 --check`。ESP8266 BIN 794,496 B，静态 RAM 51,728 B，分别比已安装过的分页版增加 688 B 和 8 B。目标工具链测得 WorkArena 8,584 B，未超 8,704 B。四平台与基线的对比、栈帧和历史单板数据见 `docs/hardware-validation.md` 第 3 节。
- **PASS** `device.firmware()` 校验镜像头、分区、长度和 eboot CRC。ESP8266 BIN SHA-256 为 `519440ee643b8d2968b86e2c1a8969e051b678a0b4369ac7adf2f00942254621`。
- **PASS 目录版 A7 升级** 已确认进度保存。同一 A7 在 `/dev/ttyUSB0` 完成设备核对、整片 4 MiB 双读备份与只读 LittleFS 检查，旧镜像与 793,808 B 分页版摘要相符。经 `tools/device.py flash` 带本次备份仅写应用，复位前核对 `0x0C2000` 及之后全部扇区，原配置启动，首刷 1,740 ms。阅读短测栈余量 1,120 B，任务峰值 7,525 µs，面板失败、超时和命令溢出均为 0。串口监测已结束，重新打开可能触发复位。勿重复安装。
- **PENDING HARDWARE VALIDATION** 目录跟随、跨组跳章、重开总页数、阅读保存延迟与堆栈余量尚无修复版实机数据。备份中没有 RSS 订阅、备用记录或目录缓存，未向设备写入订阅、联网配置或样书。

## 未完成事项与下一步第一条指令

1. 先运行 `git status --short --branch` 检查分支同步。复位续读两项已确认，当前同机已安装修复版。无需重复询问、升级或打开串口。
2. 用户希望先在模拟环境验证。若有新的阅读异常，按反馈在原生测试或独立 A7 模拟 Flash 上复现。实机补测项见 `docs/hardware-validation.md`，勿将模拟数据写成实测值。不要打印书名或正文。
3. 后续如有新固件升级，需要先确保进度已保存，核对同机与应用，再双读备份并仅写应用。旧版固件无法读取 v5 BookState，保留原有备份。

## 关键约束与已排雷结论

- 不得覆盖 EEPROM、上传文件系统、重写用户网络或订阅，不在日志、命令输出或交接中打印设备标识、备份绝对路径、书名、密钥或私有内容。硬件维护使用本机已有 esptool 5.x 虚拟环境和仓库 tools/device.py，先从已有备份中按应用摘要匹配同机元数据，输出只保留白名单状态和数字。按硬件复位前没有按键事件，不能靠在返回逻辑中补写来解决。

- WorkArena 同时只允许一个所有者。开机两秒后尝试更新，检测到抢占后等待五秒再检查空闲状态，从被中断的源重新请求。进入 RSS 页面即按前台选源逻辑处理。
- 跳页、v4 升级与全书扫描共用每片四页的上限和 256 B 读取窗口。窗口外查找优先用定位点，不能清空已有的完整页数。缓存写失败不阻止模式切换，BookState 保存失败仍需阻止切换。
- 首页出现总页数会改变状态栏。比较重绘时须保持索引状态一致。删除存储的测试先确保目标页在窗口之外，才能触发实际读取。
- `firmware/lib/` 保持纯 C++17、零动态堆分配。未调整资源预算。原固件、测试、生成文件与配套文档已在上游 `origin/v2`，原文档提交为 `20091dc`。
