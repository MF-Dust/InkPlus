# InkSlip v2 架构蓝图

[项目首页](../README.md) | [术语表](../GLOSSARY.md) | [ADR 索引](adr/README.md) | [开发与验证](development.md) | [实机验证](hardware-validation.md)

本文定义 v2 的模块边界、运行时不变量、资源预算与交付状态。详细决策与取舍见 [ADR 索引](adr/README.md)，构建目标以 [platformio.ini](../firmware/platformio.ini) 为准。

## 平台与模块边界

ESP8266 为基线目标。`firmware/lib/` 全量采用纯 C++17，**零动态堆分配**（含间接分配），不包含 Arduino/芯片/网络头文件与板级引脚宏；ESP32 系列通过 Capability Profile 扩展视口与特性，不为基线引入额外开销。嵌入式基于 PlatformIO + Arduino Core，主机测试与模拟器复用同一 `AppRuntime`（[ADR-0001](adr/0001-dual-track-zero-heap-core.md)、[ADR-0005](adr/0005-unified-arduino-core-hal.md)）。

| 模块 | 职责与边界 |
| --- | --- |
| [src/main.cpp](../firmware/src/main.cpp) | 依赖装配、应用注册、外设初始化与主循环；原生分支提供模拟存储/面板与脚本入口 |
| [src/boards](../firmware/src/boards/)、[src/platform](../firmware/src/platform/) | 板型能力（BoardCaps）、引脚、视口、时钟、电源、遥测与 OTA 平台钩子 |
| [src/drivers](../firmware/src/drivers/)、[src/panels](../firmware/src/panels/) | `BusManager`/HSPI/Soft-I2C/ADC 仲裁、LittleFS、多分区 MicroSD、自研 IL3820 驱动 |
| [src/net](../firmware/src/net/) | `WifiManager`（AP/STA）、`TransferServer`（核心分发 + `transfer_routes_{config,fs,media}.cpp`）与 AP 强制门户 DNS；按传书会话分配的对象须单独测堆 |
| [lib/apps](../firmware/lib/apps/) | 各 Screen 实现（`launcher_screen`、`files_screen`、`reader_{screen,render,menu}`、`clock_screen`、`weather_screen`、`rss_screen`、`transfer_screen`、`settings_screen`）、`apps_registry` 与 StandbyScreen 绘制 |
| [lib/runtime](../firmware/lib/runtime/) | `AppRuntime`（导航栈、命令队列、协作任务、WorkArena、配置与运行时状态），通过钩子请求平台副作用 |
| [lib/compositor](../firmware/lib/compositor/)、[lib/uikit](../firmware/lib/uikit/)、[lib/gfx](../firmware/lib/gfx/) | 图层合成、RefreshScheduler、通用对话框/控件、Canvas、字体渲染、二维码与 Lucide 图标 |
| [lib/reader](../firmware/lib/reader/)、[lib/vfs](../firmware/lib/vfs/) | `Document`、排版分页、`BookIdentity`/`BookRepository`/`BookState`/`PageIndex`；路径规整、挂载表、分区表、RecordStore 与 FileBrowser |
| [lib/input](../firmware/lib/input/)、[lib/services](../firmware/lib/services/) | 消抖状态机与 Keymap；ConfigStore、i18n、Auth/RequestPolicy、API 编解码、遥测、天气、ReadingRun 与电源策略 |
| [lib/core](../firmware/lib/core/) | 基础类型、状态/错误码、`CommandQueue`、`TaskRunner`、资源预算及 `IPanel`/`IVfsBackend`/`IReadStream` 接口 |

### 构建期 Capability Profile

`resource_budget.h` 根据 PlatformIO 的目标宏选择 `kActiveProfileBudget`：ESP8266、A7 LX106 和 native 测试使用 `kBaseline8266`，ESP32-C3 使用 `kCompactEsp32`，ESP32 / ESP32-S3 使用 `kLargeEsp32`。运行时工作区和队列的静态断言引用活动档位，而不是把 ESP8266 预算硬编码到所有目标。

`esp8266_net`、`esp32_net`、`esp32c3_net`、`esp32s3_net`、`a7_sim_net` 和 `native_sim_net` 使用独立的 `.pio/build/<env>/generated/emergency_font_data.inc`。`esp8266` / `a7_sim` 保留 `standard` Emergency Font，联网配置默认生成 `minimal` UI Emergency Font，完整中文字库以 RFNT 交付。[更纱整合镜像](adr/0055-sarasa-firmware-image.md)在 LittleFS 中同时预置 `/usr/fonts/sarasa16.rfnt` 与标准字集 `/usr/fonts/fusion12.rfnt`：界面默认使用 `fusion12.rfnt`，Reader 与 RSS 正文在用户选择之后按字号择优（`>= 16 px` 优先 `sarasa16.rfnt`，`<= 14 px` 优先 `fusion12.rfnt`），不改写保存的字号。1-bit 位图缩小时采用盒覆盖采样以保留细笔画。实际设备的 `*_net` 链接 `DeviceInkappGet`。`a7_sim_net` 不模拟 TLS，不提供 GET。ESP32 通用板没有指定 SD 插槽，不能借联网配置绕开 MicroSD 启动限制。

依赖严格无环：应用通过 `ScreenContext` 接收依赖并用语义 `Action` 与命令交互，核心不反向依赖平台层。

## 事件流、容量与错误模型

1. `InputDriver` 采样物理按键 -> `KeyStateMachine` 消抖分时 -> `Keymap` 映射为语义 `Action`。
2. `AppRuntime::dispatchEvent()` 先过滤过期对话结果；模态 Overlay 优先消费输入，其次处理 Home、快捷键与栈顶 Screen。
3. `processCommands()` 消费 `CommandQueue<8>`，集中执行导航、开书、配置、传书、休眠与 StorageClear；`tick()` 推进协作任务并分发时钟/空闲策略。
4. `Compositor::commit()` 轮询面板完成并按合并脏区重绘提交。网络启停延迟到嵌入式 `loop()` 顶层，避免在 Screen 回调栈内启动 Wi-Fi。

| 有界对象 | 容量与溢出策略 |
| --- | --- |
| `AppRegistry` | 最多 10 个 `AppModuleDescriptor`；空 Screen 或满载时注册失败 |
| Screen 栈 | 深度 6；满栈拒绝压入，底层不可弹出；重入已存在单例时回退至该层 |
| `CommandQueue<8>` | 满队计溢出；关键命令可淘汰最旧的可丢弃项（如 Toast/全刷），仍满则返回 `false` |
| `TaskRunner` | 2 槽，各存任务指针和所属 Screen 世代。按世代取消，`stepOnce` 可返回当次进度。单次预算 4,096 单位（8 ms 提示值） |
| `OverlaySlot` | 单对象复用槽（<= 512 B），编译期校验尺寸与对齐 |

错误模型采用 4 B `core::Status` 与内联 `Result<T>`，将机器错误码与严重级别（可恢复 / 需用户干预 / 致命）和 UI 文案分离；诊断计数与最近错误驻留 RAM（[ADR-0015](adr/0015-zero-heap-error-and-fault-recovery.md)、[ADR-0016](adr/0016-cooperative-bounded-tasks.md)）。

## 生命周期与互斥 WorkArena

`AppRuntime` 在状态切换前校验目标并按需调用 `persistBeforeModeChange()`（保存失败时保留可重试状态），切换时取消旧任务、关闭浮层、递增世代并拒绝过期 `targetScreenGen` 回调（[ADR-0012](adr/0012-mode-scoped-work-arena.md)、[ADR-0014](adr/0014-screen-lifecycle-and-arena-ownership.md)）。

| 转换 | 原界面 | 目标界面 |
| --- | --- | --- |
| 压入 / 弹出 / 替换 | `onSuspend` / `onExit` / `onExit` | `onEnter` / `onResume`（重建缓存）/ `onEnter` |
| 回首页 | 栈顶逐层 `onExit`（传书先退 TransferMode） | 首页 `onResume` |
| 普通 Overlay | 保持下层 Screen 与工作区存活 | 关闭后结果交回原世代接收者 |
| TransferMode | 保存后挂起并释放工作区 | `TransferScreen` 独占工作区，退出后恢复原界面 |

`WorkArena` 由 `ReaderWorkspace`、`FilesWorkspace`（48 项）、`RssWorkspace`、`WifiWorkspace`（一页网络记录与待保存的选择）和 `TransferWorkspace`（独立的 2,048 B I/O 缓冲，另以同一块对齐内存轮流暂存目录、RSS 订阅、配置、天气或 MemoSlip）**互斥共享**。释放前须停止借用任务并析构旧对象，再经 placement new 构造新对象。`ArenaHandle<T>` 按模式与世代防悬垂。设置关闭选择器后在保存完成、取消或挂起时释放工作区。TransferMode 同步处理请求，跨回调的上传状态与请求暂存分开。

传书请求串行执行。Wi-Fi 扫描在对齐的 I/O 缓冲中临时构造结果，发完列表后析构。MemoSlip 直接读写一份带校验和的记录，待机显示复用同一套主备校验。已由解析器生成校验和的天气快照按引用复核并保存，成功后再发布到 `AppState`。配置回读用生成的字段解析器逐行校验，省去第二份 `Config`，保留版本、校验和与备份检查。

`RssScreen` 从两种文件根列表进入，独占一代 WorkArena。源列表和文章列表共用 ListView。每次只读取当前文章的一个 1,792 B 窗口，TextPaginator 排版与合成器重绘消费同一段文字。阅读字库使用 8 槽缓存并沿用 Emergency Font 回退。回翻环形表保留最近 256 页的起点。打开普通浮层保留窗口，挂起时取消更新并释放工作区，恢复时回源列表重读订阅。RSS 不修改 BookState、PageIndex、续读和阅读统计（[ADR-0036](adr/0036-rss-reading.md)）。

开机两秒后，`AppRuntime::tickBootRssUpdate()` 在无线电和 WorkArena 空闲时依次更新订阅。Reader、Files、TransferMode 和 Wi-Fi 选择器可抢占工作区。后台在工作区再次空闲后重试中断的源。进入 RSS 页面结束后台轮次，前台使用新世代（[ADR-0044](adr/0044-boot-rss-and-full-book-index.md)）。

进入源列表后台更新首个源，改选时取消原任务，按所选源重新请求。每次进入每源自动尝试一次。A7RSS2 首次只取目录，按 12 字节 ID 请求单篇。A7RSS1 仍读取整包。缓存列表在更新期间可操作。1,792 B 窗口在下载与验证阶段暂存候选索引，RssUpdate 独立保留候选偏移，已发布的索引保持可见。打开正文先取消目录任务，单篇请求锁定行，成功后自动阅读，失败或取消回到原焦点（[ADR-0042](adr/0042-rss-on-demand.md)）。

`src/net/rss_sync.cpp` 在主循环中按工作区世代推进短时 STA，和时钟校时、天气同步、TransferMode 互斥。连接上限 15 秒，等待响应头 20 秒，正文 60 秒。每次最多处理 256 B 头、512 B 正文或 512 B 正文验证输入。连接和请求写入使用 SDK 同步调用，耗时需在设备测量。HTTP 会话只在下载期间分配。临时写流由工作区的 RssUpdate 持有，取消、错误和销毁时清理。发布前验证目录或正文的身份、长度和 UTF-8，旧包还要逐项验证连续偏移。重命名成功前原缓存始终可读。

A7 LX106 的 `a7_sim` 构建通过虚拟 TCP 外设复用 TransferMode 的配对、HTTP 路由和 LittleFS。监听仅在传书期间开放于 `127.0.0.1:8080`，出站天气与 RSS 使用本机样本，模拟 Flash 独立保存（[ADR-0037](adr/0037-a7-sim-network.md)）。

内部 LittleFS 只提供一个流式写入器。RSS 写入临时文件期间，AppRuntime 延后保存“上次功能”，关闭写流后再补存。休眠前先取消未写完的下载并归还写流，再保存配置。若保存失败，用户仍可打开原缓存并重试休眠。

`FilesScreen` 从已挂载 MicroSD 分区显式运行 `.inkapp` 文件。`runtime::SdProgram` 只接收只读流和语义按键，加载时校验全部指令，按键时至多执行 64 条，绘制不执行指令。它与 `gfx::ImagePreview` 复用 `FilesWorkspace` 中同一块存储，挂起时销毁，恢复到文件列表（[ADR-0047](adr/0047-sd-programs.md)）。[INKAPP 2](inkapp-v2.md) 的 `runtime::inkapp::Program` 也使用该互斥槽位，先校验整个 JSON，再派发 `start`。Files 在同一槽中先构造 `ForegroundHost`，再构造解释器。校验和 `start` 之间由系统分别询问包资源读取、存档读、存档写、单来源 GET、前台计时，不重读程序；用户目录仍不授权。用户可另选 30 分钟前台免自动休眠，程序本身不能延长。解释器按会话和序列号匹配结果，每个前台 Tick 至多交付一次，普通 Overlay 下暂停投递，释放时先关闭宿主，再析构宿主对象（[ADR-0048](adr/0048-inkapp-host-contract.md)、[ADR-0049](adr/0049-inkapp-timer.md)）。

[回复 JSON 扫描器](../firmware/lib/runtime/inkapp_json.h)是独立的 C++17 模块，不是 INKAPP 2.0 指令，也不替代程序源码的 `Document` 校验。`extractJsonField` 借用一份完整回复（最多 512 B，不扩大前台宿主的 96 B 限额），按 1 至 10 个字面键或数组下标单遍查找。只用固定深度栈，不建对象树，不拼接文件分片。字符串解码为 UTF-8，数字、布尔和 `null` 保留原文和类型。只检查所选路径的重名键，但会校验全部分支的语法、UTF-8 和深度；整份回复有效才返回匹配结果。输出由调用方提供，容量含 NUL，失败时可写的输出为空。

按 [ADR-0053](adr/0053-inkapp-json-get.md)，启用 `INKSLIP_INKAPP_JSON` 的配置才接受 INKAPP 2.1。解释器在 `done:标签` 中同步执行 `json.get`，只读本事件已复制的 `$reply.data`。`Completion` 记录解析池的写入位置，标量统一作为文本追加；校验整份回复成功后才改变变量。下一次 `copyReply` 压实仍被引用的结果。没有新宿主接口、常驻缓冲区或额外权限。标准 `esp8266`、`a7_sim` 仅接受 v2 的 2.0 格式，不链接这条指令。

`pkg.read` 绑定所选程序的同名 `.assets` 目录及 MountTable 挂载世代。关闭加载流后借用其规范化路径缓冲区，宿主销毁后才能重新打开流。文件读写与定时共用两个请求槽，至多一笔文件操作。每个前台 Tick 在解释器取结果之前，按预算推进一次文件操作；读取按片推进，写入以一个有界快照为单位。掉卡、换卡或挂载表发生变化时终止运行，不把旧请求交给新卡（[ADR-0050](adr/0050-inkapp-package-reads.md)）。

[ADR-0052](adr/0052-inkapp-get.md) 的可选联网模拟器经 RuntimeHooks 借出一个限定来源的 `IHttpGet`。只有清单和平台指定的来源与方法完全一致，Files 才在计时授权之前单独询问。GET 与文件操作共用一个在途槽和 96 B 回复缓冲，取消或销毁会话时先停止平台传输。libcurl 仅由 `native_sim_net` 链接，不是默认模拟器或硬件依赖。

[ADR-0054](adr/0054-inkapp-parts-device-get.md) 规定 2.2 的 `fs.writePart` 只在授权后的解析池中暂存。两个磁盘记录区在收片时不用，借第一个区的前四字节保存首片时间，末片进入读槽阶段时清零。没有跨 Tick 的 FAT 写句柄。旧版继续使用 400 B，2.2 使用 688 B，不改变目录或解码槽容量。双槽发布返回失败可能已经可见，读回也不把失败的清理改报成功。

嵌入式主循环在 Screen 调用栈之外推进 `DeviceInkappGet`。先停止遗留 RSS；传书和正在运行的校时/天气优先，GET 不抢占。一次请求独占 STA、一个 `InkappWire` 及增量 HTTP 解析器；DNS 回调只持有自己的查询状态。TCP 仅连接经检查的数值 IPv4；BearSSL / mbedTLS 仍以原主机校验，限定 ISRG Root X1、TLS 1.2。只有本次启动经用户设时或已认证控制台提交的 UTC 能用于 TLS，SNTP 不继承这项信任。完成、取消、传书与休眠先终止传输，不留下指向 WorkArena 的回调。

程序运行时仍保留目录项和选中位置。目录标题、退出后的列表及普通 Overlay 恢复都可能读取目录；关闭程序不是一次新的目录扫描。`FilesWorkspace::entries` 不能当作空闲缓冲区借出。若要复用，必须先撤销所有目录引用，定义换卡、重新枚举失败和选中项恢复行为。

`FilesScreen` 在目录内预览 BMP 和基线 JPEG。`FilesWorkspace` 保存目录项、只读流和 `gfx::ImagePreview`。带类型标记的联合体同时只保留一个解码任务和它的 1-bit 缩略图。两种任务共用等比缩放、有序抖动和裁剪绘制逻辑（[ADR-0033](adr/0033-jpeg-file-preview.md)）。

最近图片从文件根列表显式打开。FilesWorkspace 通过目录项序号合并成功解码后的历史写入。重新打开时按完整 VFS 路径和当前可见目录切片定位目标（[ADR-0038](adr/0038-recent-image.md)）。

- BMP 打开时读取 54 B 文件头及最多 1,024 B 调色板或 12 B 掩码。`TaskRunner` 每次最多读取一行（1,500 B），缩略图最多 2,500 B。
- JPEG 使用 2,800 B 对齐的 TJpgDec 解码池，缩略图最多 1,280 B。文件上限 600,000 B，头部解析最多 64 段，整图最多 65,536 个 MCU。任务每次解码一个 MCU，末块后检查结束标记。
- 解码完成后关闭只读流并使内容区失效。合成器只绘制完整缩略图，局刷、全绘、弹窗关闭和 Toast 到期都无需重读文件。失败时关闭流、重绘文件列表并提示错误。切图、退出或挂起时先取消任务再关闭流。释放工作区后恢复到文件列表和原有焦点。预览不创建 BookState 或写入持久缓存。

`StandbyScreen` 在 `wallpaper` 模式下优先读取与当前帧缓冲大小一致的 `/var/state/wallpaper.bin`。缺失或尺寸不匹配时，`gfx::renderBmpWallpaper` 以最多 240 B 的输入片段流式验证并解码内部 `/休眠壁纸.bmp` 或 `/books/休眠壁纸.bmp`，按原图尺寸居中绘制。失败时保留原裸帧并回退 ProgressCard，BMP 解码不创建常驻帧缓冲。

## 显示合成与异步面板

`Canvas` 持有单一 1-bit 帧缓冲，所有绘制基于逻辑视口 `Rect` 且无导航/持久化副作用。图层按 **L0 Screen -> L1 SystemBar（Reader 隐藏）-> L2 Overlay -> L3 Toast** 顺序在脏区裁剪下合成；同一状态与时间下局刷须与全绘逐字节一致（[ADR-0006](adr/0006-single-frame-viewport-canvas.md)、[ADR-0008](adr/0008-zero-buffer-zorder-compositor.md)、[ADR-0022](adr/0022-eink-ui-design-system-and-interaction.md)）。

嵌入式主循环每次在同一帧缓冲上新建 `Canvas`。`AppRuntime::render` 每次按栈顶 Screen 的方向同步合成器视口，尺寸不变时不会额外刷新。Overlay 的 `actionDamage()` 默认返回整个浮层范围。首页应用间与横屏阅读菜单移动焦点只更新新旧下划线，竖屏菜单与未滚动的列表只更新焦点标记列。标签、图标与分隔线不能随焦点移动。列表滚动仍重绘列表区，设置详情左栏保持固定。热点二维码与说明共用一个刷新区（[ADR-0041](adr/0041-eink-focus.md)）。不透明浮层或 SystemBar 覆盖对齐后的整个脏区时，合成器可跳过被遮挡的下层。关闭浮层仍需修复其完整范围。纯图标电量按实际填充宽度判变，宽度变化仅重绘电池区域。文字或图标布局变化仍重绘整个顶栏。

`ClockScreen` 两种布局都横排时分。默认布局在数字上方显示日期，极简布局放大时间并将日期移至下方。两版共用 `SystemBar` 的电量与状态显示，时区只在显示层应用。大数字复用 Flash 字形并按原点采样，裁剪不改变缩放位置。绘制与失效共用字格坐标。同一本地小时内，分钟个位变化只重绘一格，十位变化重绘两格。跨小时重绘时分，跨本地日期或时间有效性改变时重绘整屏。定时全刷独立由 `clockFullCleanMinutes` 控制（[ADR-0034](adr/0034-clock-layouts.md)、[ADR-0041](adr/0041-eink-focus.md)）。

`AppRuntime::notifyWeatherUpdated` 更新天气世代并同步顶栏，当前 Screen 在下一次 Tick 确定内容区的失效范围。默认时钟底栏按 `kCapTempHumi` 分配室内读数列，天气快照变化或过期只更新室外列，室内采样变化只更新室内列。没有传感器时室外列占满底栏。极简时钟隐藏两列，环境数据变化不会触发时钟内容重绘。

`WeatherScreen` 从 `AppState` 读取室外快照、同步状态和室内读数。顶栏使用城市标题和系统时间。左栏实况与快照状态、右栏预报和室内区共用一套视口计算。快照世代变化时重绘内容区，单独跨过 6 小时过期边界时更新左栏状态，单独改变室内读数时只更新室内区。无 `kCapTempHumi` 时预报占满右栏。手动同步经 `kSyncWeather` 和运行时回调交给平台层（[ADR-0035](adr/0035-weather-layout.md)）。

首页、文件和设置之间切换时整屏重绘，共享 `fullCleanIntervalPages` 的清屏计数。`Compositor` 先比较脏区重绘前后的像素摘要，再由 `RefreshScheduler` 按对齐后的面积计数。达到视口 40% 计一页，较小区域计四分之一页。达到周期时把完整帧送往面板，无需重画未变化区域。开机、跨出上述菜单组、反色、手动清屏和故障恢复等强制全刷跳过摘要比较。提交失败保留原脏区和计数，异步超时后按当前视口全刷重建双 RAM。

自研 `PanelIl3820` 封装旋转、8 px 窗口对齐、边框波形和双 RAM 同步。ESP8266 实机将连续行合并成最多 64 B 的 SPI 批次，A7 模拟器保留单字节发送。激活后立即释放 SPI，BUSY 结束再用相同窗口和极性镜写。局刷后保留 2.5 秒快速更新窗口，进入低功耗空闲可提前关升压。关升压释放共享引脚后通过 `pollComplete()` 限时等待 1 秒，无需镜写。保留画面休眠先等待在途操作成功，只有最近一次提交为全刷才可免去休眠前的清屏（[ADR-0003](adr/0003-in-house-mit-panel-drivers.md)）。

## 存储、阅读与字库

### FHS VFS 与多分区边界

`MountTable` 统一内部 LittleFS（`/`）与外部 MicroSD 分区（`/mnt/mmcblk0pN`），路径规整拒绝 `..`、反斜杠、控制字符与跨分区移动，正常挂载失败不自动格式化（[ADR-0009](adr/0009-linux-fhs-vfs-layout.md)）。

[ADR-0051](adr/0051-inkapp-sd-data.md) 规定程序只在首个受支持 FAT 分区的 `/InkSlip/data/` 下保存小型快照。宿主从解析池借用本次加载的路径、原始程序和工作区，在授权后核对记录归属。目录散列不证明身份。未核验已有内容的槽只能独占新建。开启写入触发重新探卡时，先核对挂载世代再操作，不换分区或回退到内部存储。

VFS 与 `lastBookPath` 预留 240 B，含结尾零。Files 和 Web 各显示最多 48 项，文件名按字节连续存放，空间不足时停止收集，禁止用截断名称操作。打开长路径的命令独占一个路径槽，排队期间再次提交长路径会失败。Files 仅在用户确认删除、恢复或授予本次程序存档写权限后，在相应操作期间临时开启 MicroSD 写入。设备和 Web 通过 `BookRepository::removeFile` 在删除前取书籍身份，删除成功后再清理记录与引用（[ADR-0046](adr/0046-long-paths-and-file-mutations.md)）。

| 路径 | 用途与恢复语义 |
| --- | --- |
| `/etc/config.cfg` | `ConfigStore` 逐行流式读写 + 临时文件与 `.bak` 回退 |
| `/usr/fonts/fusion12.rfnt` | 默认系统 External Font，经资源镜像或 `/api/fonts/system` 校验后原子发布 |
| `/var/state/{books,weather,memo,wifi}` | 持久记录，`RecordStore` 主/备（`.old` + `.bak`）防断电损坏；壁纸为独立裸帧 `wallpaper.bin` |
| `/var/state/rss.bin` | RecordStore 保存校验和、版本、中继和最多 8 个源。仅配对后的专用接口读写 |
| `/var/state/image.bin` | RecordStore 保存最后一张成功解码图片的绝对 VFS 路径 |
| `/var/cache/rss0` 至 `rss7` | 逐槽保存完整源地址和 A7RSS2 目录或 A7RSS1 整包。同目录的 `rss.tmp` 通过校验后一次替换，清理分页索引不删除订阅文章 |
| `/var/cache/rssN.1` 与 `rssN.2` | 每源两个 A7RSS2 单篇缓存，精确匹配源地址与 ID，优先替换本次访问中较早读取的槽 |
| `/var/cache/idx/` | 可重建 `PageIndex`，损坏时独立丢弃 |
| `/books/`、`/fonts/`、`/mnt/mmcblk0pN/` | 仅此三类对 `FileBrowser` 与 `/api/fs` 开放；阅读期 MicroSD 严格只读 |

MicroSD 支持 MBR 主分区、扩展/EBR 逻辑分区与 superfloppy（仅 FAT12/16/32，拒绝 GPT/exFAT），按 Linux 分区号保留空缺，最多挂载 4 分区、2 卷 LRU 缓存（上传写流固定卷），旧路径 `/mnt/sd` 已移除。

启用 MicroSD 时，`MountTable` 借用 `ISdStorage`，在解析合法分区路径时按需加载。分区枚举和容量查询也可触发加载。状态栏、遥测及挂载状态查询只读缓存。空槽探测结果保留到显式刷新或新的传书会话，避免重复初始化。禁用或结束时驱动撤销绑定并释放卷和工作区。

FilesScreen 每次载入简易模式根列表时统计一次内部存储容量，移动焦点和重绘沿用该次结果。进入分区后，FilesWorkspace 复用这块文字缓冲保存分区标题。返回根列表或从挂起恢复时重新获取容量。

### 阅读管线与双字库链

- **文档与身份**　`BookRepository` 通过 `IDocument` 打开 `TxtDocument`（UTF-8 / UTF-16 LE/BE）。`BookIdentity` 结合文件长度与头/中/尾各最多 256 B 的采样。开书时编码探测复用头部样本，三个样本共用一个缓冲；仅查询身份时按 64 B 分块读取。支持移动后按内容键复用 `BookState`，字节偏移按编码边界对齐（[ADR-0017](adr/0017-book-identity-and-cache-invalidation.md)、[ADR-0021](adr/0021-book-middle-sample.md)）。
- **进度保存**　正文位置变化并成功排版后的下一次 Tick 写 BookState。连续五次未保存翻页、离开阅读或休眠前补存。v5 在原主文件和 .bak 之间轮写，写后读回，加载时选择序号最新且校验通过的副本。兼容读取 v4。首页在书籍可访问时按身份查询实际进度，避免逐页写配置，保留按需挂载。硬件复位和冷启动共用恢复路径（[ADR-0045](adr/0045-reader-reset-progress.md)）。
- **分页**　Reader 首次排版后登记 `FullIndexTask`。全书扫描、旧索引升级和窗口外查找共用任务槽，每片最多排版四页，共享 256 B 读取窗口。面板和无线电空闲且无按键按下时，Reader 在有待执行任务期间将循环延时缩短至 1 ms。
- **章节与目录**　`ChapterScanTask` 每片以 512 B 为限，允许读完当前字符或 CRLF。读取窗口在片尾最多额外预读 3 B，首次从文件头扫描时还预留最多 3 B 给 BOM。64 项章节表随阅读位置移动，自动跨组时保留末两章，回退时复用最近六组的有效行首，历史耗尽则从书首重扫。远距离跳转和续读优先回看 8 KiB。未读完的候选标题不参与定位。目录初次打开时跟随当前章，用户移动焦点、切换步进或手动换组后保留选择，回到正文再恢复跟随。跳章沿用章节任务，找到目标前可取消。两个任务共用书籍读流，读取失败时一起撤销，保留阅读位置与可用索引。
- **回翻与跳页**　ReaderWorkspace 独立保留最近 32 次前翻的页首。后台扫描更新 `PageIndex` 的 128 页环形窗口，不覆盖回翻记录。窗口以 16 位页长存储，省出的 256 B 保留最多 64 个区间中点。窗口外按页码查找可从已知中点分片回放；中点只来自建索引或规范页首回放，不落盘。取消跳页保留原位置和总页数。
- **索引保存**　到达 EOF 后在 Tick 中保存，退出、挂起或休眠前保存未完成的扫描并重试失败的写入。短书使用 v4 偏移表，超过 128 页使用 v5，在 512 B 载荷内保存最多 64 个跨书定位点与最近 128 页的字节长度。读取旧 v4 长书时复用原页数与窗口，补齐定位点后再发布 v5。临时文件提交和重命名成功后替换原索引（[ADR-0044](adr/0044-boot-rss-and-full-book-index.md)）。
- **页内排版**　Reader 和 RSS 的 `PageLayout` 保留 32 位页首与下一页偏移。最多 24 行，每行最多 80 个字符。`LineSpan` 用 4 B 记录页内字节偏移、可见字节数、硬换行和两端对齐标志。绘制通过 `lineStart()` 恢复行首在输入流中的绝对偏移。Reader 同一帧的排版与绘制复用 256 B 读取窗口，不跨帧保留。位图和行布局不写入 PageIndex。
- **连续翻页**　上次翻页还在等待绘制时，再次收到翻页动作会先用 `TextPaginator` 排版当前页。每次有效翻页都更新阅读进度和计数，面板忙时帧缓冲保持不变，空闲后由合成器提交最新画面。
- **打开与恢复**　`OpenBook` 命令持有路径。`ScreenContext::requestedBookPath` 仅在 `onEnter()` 期间借用，Reader 复制到自己的 `bookPath_` 供挂起后恢复。没有显式路径时使用配置中的上次阅读路径。保存进度时，`VfsRecordStore` 先复制规范化的记录路径，随后释放临时路径缓冲，再执行写入。
- **路径生命周期**　`VfsReadStream` 与 `VfsRecordStore` 各自持有规范化路径，副本路径只追加固定后缀。挂载表在单次调用中借用路径，每次访问重新选择挂载点并检查读写权限，改名时验证新旧两端属于同一挂载。通用 VFS 入口继续规范化原始输入。
- **双字库链**　界面（`uiFontPath`，`AppRuntime` 常驻 8 槽缓存）与阅读（`readingFontPath`，位于 `ReaderWorkspace`）最多同时打开 2 个字库流。空路径均默认尝试 `/usr/fonts/fusion12.rfnt`，缺失或损坏时回退内嵌 `Emergency Font`（[ADR-0018](adr/0018-resource-delivery-and-offline-recovery.md)、[ADR-0024](adr/0024-ui-and-reading-font-split.md)、[ADR-0025](adr/0025-default-ui-external-font.md)）。
- **内嵌字库**　默认标准字集 9,048 个字形，本次生成的数据占 113,867 B Flash；联网精简字集 544 个字形，占 9,793 B。等宽字形按左 4 列和右 7 列分别去重，重复图案引用按实际位宽打包。绘制时按索引恢复单个字形，测量字宽无需解码。外置 RFNT 和分页使用的字库标识保持不变（[ADR-0040](adr/0040-rom-embedded-standard-cjk-font.md)、[ADR-0043](adr/0043-rom-font-and-static-ram.md)）。

## 传书、配置与硬件电源

- **配置与时间**：Schema v5 由 `tools/gen_schema.py` 单源生成（[ADR-0007](adr/0007-single-source-schema-codegen.md)、[ADR-0027](adr/0027-config-naming-settings-ia.md)）。RTC、软件时钟、SNTP 与 API 全程使用 UTC，仅显示层应用时区规则；启用自动校时后，进入时钟和传书 STA 连通时分别尝试一次 SNTP。时钟可独立手动校时。TimeSync 等待新响应，20 秒超时。时钟与天气复用短时 STA，最后一个请求完成或取消后关闭。
- **传书会话**：`WifiHistory` 按需创建四槽记录页。设备选择器与传书共用同一持久选择，校时、天气、RSS 从 Config 读取凭据（[ADR-0039](adr/0039-selected-wifi-sync.md)）；AP 模式启用通配 DNS 强制门户重定向至内嵌离线 Preact Web 控制台（gzip < 60 KB，`enqueue()` 串行请求），`/api` 保持 JSON 与 PIN -> AuthToken 校验（[ADR-0026](adr/0026-ap-captive-portal.md)）。
- **总线与深睡**：ESP8266 的 HSPI、Soft-I2C 与 ADC 全经 RAII `BusGuard` 仲裁，错误退出也须归还 `kIdle`（保护共享 GPIO0/5/12/13/14）。电源状态机（`kActive` -> `kIdle` -> `kTransfer` -> `kPreparingSleep` -> `kDeepSleep`）在深睡前保存进度、停网、等刷屏完成、绘制 StandbyScreen 并使面板休眠；唤醒完全从 LittleFS 与 RTC 重建，不依赖 RAM 留存（[ADR-0019](adr/0019-power-state-machine-and-diagnostics.md)）。

## 资源预算

下表列出 [check_budget.py](../tools/check_budget.py) 对标准固件的构建门槛，单位为 B。[ADR-0040](adr/0040-rom-embedded-standard-cjk-font.md) 调整了含标准字库的 BIN 上限。[resource_budget.h](../firmware/lib/core/resource_budget.h) 中的 `flashTargetCeilingBytes` 沿用原始目标值。

| Capability Profile | 目标 | BIN 上限 / 槽位参考 | 静态 RAM 上限 / 总量 | 单帧缓冲 |
| --- | --- | ---: | ---: | ---: |
| `kBaseline8266` | `esp8266`（296×128） | 825,000 / 1,044,464 | 53,248 / 81,920 | 4,736 |
| `kCompactEsp32` | `esp32c3`（296×128） | 1,205,000 / 1,507,328 | 114,688 / 327,680 | 4,736 |
| `kLargeEsp32` | `esp32`、`esp32s3`（400×300） | 1,205,000 / 1,507,328 | 114,688 / 327,680 | 15,000 |

- **ESP32 系列**采用 `-fno-exceptions`、Newlib Nano 和 LTO。C3 另启用 `-msave-restore` 和 `-fno-inline-functions-called-once`（[ADR-0036](adr/0036-rss-reading.md)）。固件界面用整数和字符串格式化小数，避免依赖浮点 `printf`（[ADR-0031](adr/0031-esp32-flash-budget.md)）。
- **共享与固定结构**：`WorkArena` <= 8,704 B（按最大独占成员含对齐仅计一次）、`OverlaySlot` <= 512 B、`CommandQueue<8>` <= 1,280 B；常驻 UI 字库缓存计入 `AppRuntime`。
- **界面文案**　`tools/gen_i18n.py` 合并固件短文案，用 16 位偏移访问最多 65,536 B 的 Flash 文本池。ESP8266 保留 8 个轮换槽，生成器按最长 UTF-8 文案加结束符确定槽宽，当前为 52 B，上限为 64 B。样书正文单独分段读取。
- **ESP8266 栈与段布局**：4 KiB 栈下单个局部缓冲 <= 256 B；只读表进 `PROGMEM`，> 128 B 静态缓冲零初始化进 `.bss`（预算脚本同时检查 > 1,024 B 的 `.data` 对象）。运行期堆/最大块/栈余量须通过 `IResourceTelemetry` 实机实测（[ADR-0013](adr/0013-resource-budget-and-telemetry.md)）。

## 阶段与验收

| 阶段 | 已交付证据 | 待完成验收 |
| --- | --- | --- |
| M0 – M2.0 基础 | 目录分层、代码生成、核心运行时、生命周期、预算与故障注入全入主机测试/CI | 随改动持续回归 |
| M2.1 – M2.3 应用与硬件 | 8 个 Screen、双视口模拟器回归、ESP8266 单板基础实测 | HW-01 至 HW-09 未测项与驱动修复后复测 |
| M3 无线传书 | 34 条 API、强制门户、Wi-Fi 历史、离线字库恢复与内嵌 Web 控制台（ESP8266 OTA 禁用） | HW-10 至 HW-12 端到端实机联调与峰值测量 |
| M4 发布准备 | 四芯片目标构建与静态预算检查通过 | 两代 ESP8266 回归、24 h 稳定性（HW-13）、ESP32 具体板卡引脚适配 |
