# InkSlip v2 交接：长书读取优化已通过软件验证

## 当前总目标与验收标准

本轮已完成：在不扩大缓存、不改分页规则、存档格式或目录交互的前提下，用同一长书测开书、扫描、翻页、跨组跳页与取消，减少重复读取，保住位置、焦点、取消与双视口一致性。用户已授权本轮本地提交，**未授权推送、刷机或启动新的大改动**。

- `v2`，起点 `ce3e5dd`。本轮已本地提交 `0ea3e97`（A7 建卡）、`c670766`（目录焦点及 A7 回归）、`0678b2e`（长书读取优化），随后单独提交本交接。相对本地 `origin/v2` 领先 4 个提交，未 fetch 或推送。原交接全文附在末尾作为历史记录，其“下一步”已执行。
- 用户后台正在下载 Endfield，继续严格控制磁盘 I/O。全部构建在单独的 `/tmp` tmpfs 工作区串行运行，无在途子代理、构建或模拟器。已清理本轮临时产物。**仓库 `firmware/.pio/build/` 仍是上轮产物，不是下面的新固件。** 未连接设备或真实服务。

## 已完成改动清单

| 路径 | 本轮改动 |
| --- | --- |
| `firmware/lib/reader/book_state.cpp`、`book_state.h`、`document.h`、`text_encoding.cpp`、`text_encoding.h` | `TxtDocument::open` 通过 `computeBookIdentity` 的文档重载共用一个 256 B 缓冲，`detectTextEncoding` 直接检查头样本，头尾中窗口各读一次。仅查身份的入口仍用 64 B 分块。样本范围、短读失败与身份算法不变。 |
| `firmware/lib/reader/text_decoder.cpp`、`text_decoder.h`、`chapter_scanner.cpp` | `StreamWindow::view` 只在末尾不足一个字符或 CRLF 时提前补读。`ChapterScanner::scanStep` 限制预读到预算末尾后 3 B，起始另留最多 3 B 给 BOM。保留原扫描游标和每片 512 B 预算。 |
| `firmware/lib/apps/reader_render.cpp`、`reader_screen.cpp`、`reader_screen.h` | `drawPage` 和 `reflowCurrentPage` 在同一帧共用局部读取窗口，跨页或跨帧不借用。`reflowBeforeTurn` 隔离面板忙时连续翻页的栈帧；保留上轮 TocFocus 逻辑。 |
| `firmware/test/test_apps/test_main.cpp` | `test_reader_long_book_io_budget` 用内存只读卡驱动真实 AppRuntime，校验调用、字节、Tick 上限、每片最多四页、独立推导的目标位置、取消后无残留读取和退出清理。 |
| `firmware/test/test_reader/test_main.cpp` | `test_chapter_scan_window_and_slice_boundaries` 覆盖跨窗口及分片的 UTF-8、BOM、CRLF、两种 UTF-16 代理对；长流短读测试核对两条身份路径。 |
| `docs/development.md`、`docs/architecture-v2.md`、`docs/adr/0021-book-middle-sample.md`、`HANDOFF.md` | 复测方法、八阶段实测表、阅读窗口和采样实现说明、本次交接。未更改采样决策或预算。 |

上轮的 A7 目录建卡、目录换组首章选择和两个新增脚本 `tools/check_a7_toc.py`、`tools/test_run_a7.py` 均已纳入提交。未重做这两项工作。

## 已运行验证与真实结果

**PASS 原生基准**：`firmware/` 内 `PLATFORMIO_RUN_JOBS=1 python -m platformio test -e native_test -f test_apps -v`，原实现先加同一计数夹具测量，优化后加上限断言再测。详见[长书阅读 I/O 回归](docs/development.md#长书阅读-io-回归)。内存卡 1,179,648 B、512 章、24,576 页，296×128、24 px。以下仅为书籍 `readAt` 次数和返回字节，不是物理 SD 事务、设备毫秒或刷新耗时。

| 阶段 | 读次数，前 → 后 | 字节，前 → 后 | 前后 Tick |
| --- | ---: | ---: | ---: |
| 冷开首帧 | 15 → 4 | 1,536 → 1,024 | 0 |
| 扫描中翻页 | 3 → 2 | 513 → 257 | 0 |
| 首组 64 章 | 851 → 568 | 216,723 → 145,408 | 284 |
| 完整后台（包含首组） | 6,995 → 6,712 | 1,789,475 → 1,718,160 | 6,428 |
| 跳页后两片，尚未取消 | 2 → 2 | 512 → 512 | 2 |
| 返回取消 | 0 → 0 | 0 → 0 | 0 |
| 重试到第 6,529 页并绘制 | 100 → 99 | 25,345 → 25,089 | 97 |
| 跳后跟随至第 137 章 | 51 → 34 | 12,954 → 8,704 | 17 |

- **PASS 额外差分**：tmpfs 临时 C++ 夹具，比较优化前 `c670766` 的 `chapter_scanner.cpp`、`text_decoder.{h,cpp}` 与优化版。70 章不等长段落、混合 CR/LF/CRLF、BOM、中文和非 BMP，三种编码各 15 种预算，逐章校验首组标题和位置，7/255/512 B 三种预算共 63,372 行逐片游标和章节数 `cmp` 相同。512 B 分片时 UTF-8 从 1,095 次/278,857 B 降到 1,052 次/188,102 B（366 Tick），UTF-16LE/BE 均从 897 次/228,572 B 降到 660 次/153,781 B（300 Tick）。未对齐输入读次数收益不同；该一次性夹具未入库。
- **PASS 测试**：`test_apps` 64/64，`test_reader` 16/16，`python -m platformio test -e native_test` 13 套 246/246，`git diff --check` 通过。**PASS 模拟**：`python -m platformio run -j 1 -e native_sim` 和 `native_sim_net` 分别构建，`python ../tools/check_sim.py <program>` 均通过 296×128 和 400×300。检查脚本原样复制到 tmpfs，链接 `examples`，未覆盖旧预览。
- **PASS 目标构建与预算**：`python -m platformio run -j 1 -e <目标>` 逐个执行，`python tools/check_budget.py <目标> --check` 逐个通过（脚本原样复制到 tmpfs 对应目录）。与仓库原有产物比较如下。已知警告 `src/main.cpp:1241` 枚举与非枚举条件表达式；ESP8266 框架 LittleFS `lfs.c:450` 未用函数，本轮未改。

| 目标 | BIN 前 → 后（B） | 差值 | 静态 RAM（B，均不变） |
| --- | ---: | ---: | ---: |
| esp8266 | 821552 → 821712 | +160 | 52228 |
| esp8266_net | 773552 → 773648 | +96 | 52660 |
| esp32 | 1184224 → 1184336 | +112 | 75096 |
| esp32c3 | 1199520 → 1199744 | +224 | 58868 |
| esp32s3 | 1130368 → 1130736 | +368 | 74748 |

- **PENDING HARDWARE VALIDATION**：ESP8266 链接产物中 `onEvent` 自身栈帧 272 → 288 B（曾试把窗口直接放在该函数中，会变为 512 B，已避免）。`render` 为 224 B、`drawPage` 为 512 B，重排时现在嵌套调用 176 B 的 `reflowCurrentPage`；这三帧合计 912 B，旧版重排两帧合计 640 B，并非整个调用链峰值。按 HW-02、03、09 在获授权后测冷开、跨组、连续翻页 50 次及外部字库下的栈余量、堆、最大块、按键和读卡延迟，检查无栈警告、错页或残影。
- **NOT RUN**：为控制 I/O 未重建 `a7_sim`、`a7_sim_net` 与三款 ESP32 网络变体或重复 A7 目录回归；此前的 A7 结论只适用于旧产物。无 Web/schema 变更，未跑 Web、远端 CI 或真实网络。

## 未完成事项与下一步第一条指令

1. 先完整阅读本文件、`AGENTS.md` 与本轮相关文件。仓库根目录执行 `GIT_OPTIONAL_LOCKS=0 ionice -c 3 nice -n 19 git status --short --branch -uall`，核对 `git diff --stat`、`git diff --cached --stat` 和相关差异。不要还原任何未提交内容。
2. **建议下一阶段，待用户确认**：聚焦已完整建索引的长书窗口外跳页。先在 `test_reader_long_book_io_budget` 扩展同组定位点命中、定位点后 1/中段/末页、往返和取消后重试的分布。读 `PageIndex::checkpointForPage`、`FullIndexTask::step`、`advancePageJump`、ADR-0044/0045。第 6,529 页要从第 6,145 页重排 385 页，每片 4 页，故仍是 97 Tick，不能把节省一次读取宣称为明显的延迟改善。若改实现，至少一组减少 Tick 或实际排版页数，保持每片上限、取消、拔卡失败、总页数、正文偏移、目录焦点及双尺寸绘制不退化。不要假定按章节/百分比跳入的正文一定是规范页首。
3. 未获实机授权时优先原生测试；若要复测 A7，务必先构建新 `a7_sim`，在独立目录配套执行旧交接中的流程，不要拿旧镜像代替。

## 关键约束与已排雷结论

- `df -hT /tmp /dev/shm`、`free -h` 确认容量后再建独立 tmpfs 临时目录。示例（在 `firmware/`）：`D=$(mktemp -d /tmp/ink-long.XXXXXX); export TMPDIR="$D" PLATFORMIO_WORKSPACE_DIR="$D/firmware/.pio" PLATFORMIO_RUN_JOBS=1 SCONSFLAGS=-j1 PYTHONDONTWRITEBYTECODE=1`。先 `mkdir -p "$PLATFORMIO_WORKSPACE_DIR/libdeps"; cp -a .pio/libdeps/native_test "$PLATFORMIO_WORKSPACE_DIR/libdeps/"` 复用已安装 Unity。命令加 `ionice -c 3 nice -n 19`，`run` 传 `-j 1`。不要并行构建或额外下载。`check_budget.py` 相对自身定位 `.pio`，不要误查仓库旧 ELF。
- `firmware/lib/` 纯 C++17 零堆，单个局部缓冲 ≤256 B，ESP8266 标准 BIN 仅余 3,288 B，联网版静态 RAM 仅余 588 B。首次扫描可能额外读取 BOM 和跨界字符，不能把所有 512 B 分片硬限制成两次读取。保留 BookState、PageIndex 格式、章节 64 项和原有任务调度。
- 用户许可按需使用 `auto/kimi-k3.2-flash`、`composer2.5`，非必要不并行。后续未经授权不要提交、推送、刷机、访问真实服务或修改真实分区。

---

# 上轮交接存档（以下为历史状态，不作为本轮待办）

# InkSlip v2 交接：长书目录焦点与 A7 目录建卡已完成软件验证

## 当前总目标与验收标准

在不影响用户后台下载、保持 ESP8266 资源预算的前提下改善阅读体验：本轮以 A7 从目录打开测试书、手动换组确认能读到第 65 章且返回第 1 章正文一致为验收标准，已通过；下一轮建议先量化长书打开、扫描与跳页的成本，再决定优化点。

- 分支 `v2`，基线 `ce3e5dd`，交接时与本地 `origin/v2` 齐平（未联网 fetch）。**本轮全部改动尚未暂存、提交或推送。务必沿用当前工作区，不能只看 HEAD。** 交接前 8 个已跟踪文件有改动、2 个新脚本未跟踪；本文件是第 9 个已修改的跟踪文件。旧交接无未提交修改，完整历史可通过 `git show ce3e5dd:HANDOFF.md` 查阅，勿重做其中已完成的优化。
- 无在途子代理、构建或模拟器；本轮专用临时目录已清理。未刷机、未触碰设备数据、未访问真实服务。上次记录的 A7 真机仍是 775,376 B 版，不是本轮模拟固件。

## 已完成改动清单

| 文件 | 关键改动 |
| --- | --- |
| `tools/run_a7.py` | `main()` 增加与 `--sd` 互斥的 `--sd-dir`，解析绝对路径、校验目录和建卡工具，拒绝状态目录嵌入源目录、源树内符号链接或指向其他位置的镜像符号链接；图形和无头启动均复用日用包建卡功能。 |
| `tools/test_run_a7.py`（未跟踪） | `CardOptions` 用临时目录和启动器替身验证两种前端的参数透传、路径和互斥错误，不依赖真机或真实日用包。 |
| `firmware/lib/apps/reader_screen.h` | 用单字节 `TocFocus` 替代 `tocFollow_`，区分跟随当前章、等待新组首章、手动选择。 |
| `firmware/lib/apps/reader_render.cpp` | `enterSubView()`、`handleSubViewAction()` 在换组或从当前位置扫描后等待首个标题；过早再次确认不会误触顶部操作，用户移动焦点优先。 |
| `firmware/lib/apps/reader_screen.cpp` | `followChapters()`、`onEvent()` 在首个标题到达时只选择一次 `rows.headerRows()`；之后补入顶部操作行时保留选择，返回正文恢复跟随。 |
| `firmware/test/test_apps/test_main.cpp` | `verify_toc_window_navigation<W,H>()` 和 `test_toc_fast_paging_and_window_navigation()` 覆盖双尺寸、提前确认、手动选上一组、1 → 65 → 1、扫描后确认及增量/全绘字节一致性。 |
| `tools/check_a7_toc.py`（未跟踪） | `check()`、`body()` 在独立临时目录生成 135 章 TXT，真实 A7 LX106 无头模拟 16 次按键，核对第 65 章专属标记行、返回正文、串口动作和错误计数。 |
| `docs/development.md`、`docs/hardware-validation.md`、`docs/user-guide.md` | 分别补充目录建卡与内存盘测试方法、纠正启动日志误判并记录实测、说明目录换组操作。 |
| `HANDOFF.md` | 本次交接。未改 schema、生成绑定、分区、硬件驱动或资源上限。 |

## 已运行验证与真实结果

以下为本轮实际结果，不是新会话启动后要重复跑的清单。除标注外从仓库根执行。十目标构建在用户提出降低磁盘 I/O 前已完成，此后仅复用固件。

- **已复现并修复**：修复前 `cd firmware && python -m platformio test -e native_test -f test_apps` 的新断言为 `test_toc_fast_paging_and_window_navigation: Expected 1015 Was 0`。旧测试误以为第 0 行是上一组，其实按到了“从当前位置扫描”。修复后同套件 **PASS 63/63**，`python -m platformio test -e native_test` **PASS 244/244**。
- **PASS 工具**：`python -B tools/test_run_a7.py` 2/2；`python tools/gen_schema.py --check`、`python tools/gen_i18n.py --check`、`git diff --check` 通过，两个未跟踪脚本也已单独检查语法和行尾空白。
- **PASS 原生模拟**：`firmware/` 内 `python -m platformio run -e native_sim -e native_sim_net`，分别运行 `python ../tools/check_sim.py .pio/build/native_sim/program`、`python ../tools/check_sim.py .pio/build/native_sim_net/program`，296×128 和 400×300 均通过。
- **PASS 构建和预算**：`firmware/` 内用 `python -m platformio run` 为下表每个目标传入 `-e`，根目录 `python tools/check_budget.py` 加下表十个目标名及 `--check`，10/10 通过。`firmware/src/main.cpp:1241` 仍有枚举与非枚举条件表达式 `-Wextra` 警告，非本轮改动。下表为同机前后产物，单位 B；静态 RAM 不是运行堆。

| 目标 | 新 BIN | BIN 变化 | 静态 RAM（均无变化） |
| --- | ---: | ---: | ---: |
| `esp8266` | 821552 | +16 | 52228 |
| `esp8266_net` | 773552 | +16 | 52660 |
| `a7_sim` | 816128 | +48 | 52080 |
| `a7_sim_net` | 712576 | +48 | 52172 |
| `esp32` | 1184224 | -80 | 75096 |
| `esp32c3` | 1199520 | +64 | 58868 |
| `esp32s3` | 1130368 | +32 | 74748 |
| `esp32_net` | 1178464 | -64 | 75724 |
| `esp32c3_net` | 1195568 | +48 | 59508 |
| `esp32s3_net` | 1120832 | +16 | 75376 |

- **PASS A7 LX106，非实机**：先使用旧构建验证 `--sd-dir` 能打开 `books/reader.txt`。新 `a7_sim` 使用日用包 `v1.17.1-rc1`、独立模拟 Flash 和 36 MiB 目录卡，PBM 确认 `Chapter 65`；16 次动作均 `rightPin=3`，`full=3 partial=18 failed=0 timeouts=0 overflow=0`。新增脚本再独立复跑，输出 `[A7] PASS: 1 -> 65 -> 1, 16 keys, 4144 matching body bytes`。比较的是 296×112 正文，去掉动态底栏。临时目录已删除，原日用包压缩包位于 `../A7-daily-v1.17.1-rc1.tar.gz`。
- **PENDING HARDWARE VALIDATION**：真实卡、按键延迟、局刷残影、运行堆/最大块与栈余量未在新固件上测量；按 `docs/hardware-validation.md` 的 HW-02、03、09 执行。**NOT RUN**：远端 CI、真实网络服务、Web 套件（未改 Web）。不要据模拟器结果勾掉实机验收。

## 未完成事项与下一步第一条指令

1. **先读本文件和上表涉及的关键文件，确认工作区，保留两份未跟踪脚本。** 第一条命令在仓库根目录执行：

   ```bash
   GIT_OPTIONAL_LOCKS=0 ionice -c 3 nice -n 19 git status --short --branch -uall
   ```

   再看 `git diff --stat`、`git diff --cached --stat` 和有关差异；如 HEAD 已变化先核对新增提交，不回退。两项已交付功能不需重新实现。用户仅要求准备交接，**下一项为建议，并非已确认的新需求**。
2. 若用户同意继续软件优化，优先做**长书阅读性能基线**。先读 `docs/adr/0016-cooperative-bounded-tasks.md`、`docs/adr/0044-boot-rss-and-full-book-index.md`、`firmware/lib/apps/reader_screen.cpp` 的 `ChapterScanTask::step`、`FullIndexTask::step`、`followChapters`，以及 `firmware/test/test_apps/test_main.cpp` 现有长书用例和读计数。用相同输入测首次打开、扫描中翻页、跨组跳页和取消的读次数、字节数及 Tick 数；不要把 Tick 当作实机耗时。只针对可复现瓶颈改动，不预先扩大缓存。验收：给出可复测基线，若改代码则至少有一项量化收益，阅读位置、取消、手动焦点和双尺寸绘制不退化。
3. 如需复测 A7，先确认可用内存，将上述压缩包所需的 `sim/`、`rom.bin`、`bin/a7-mkfat32`、`tools/mkfat32.py` 解到独立 tmpfs 临时目录，使用已编译的 `firmware/.pio/build/a7_sim/firmware.bin`；按 `docs/development.md` 运行 `TMPDIR=/dev/shm ionice -c 3 nice -n 19 python -B tools/check_a7_toc.py "$A7_DIR"`（`A7_DIR` 为实际解包根目录）。脚本会清理测试卡和模拟状态，解包目录需自行清理。除非固件又变更，不必重跑十目标构建。

## 关键约束与已排雷结论

- **用户正在后台下载 Endfield，要求磁盘 I/O 不要占用太多。** 本机已确认 `/dev/shm` 和 `/tmp` 为 tmpfs，新会话先检查 `df -hT /dev/shm /tmp` 和可用内存。单任务、空闲 I/O 优先级、低 CPU 优先级，优先用内存盘、现有产物和小范围测试。避免并行构建、大范围扫描、额外下载和多个进程写 `firmware/.pio`；`ionice` 是调度优先级，不是硬性限速。
- `sd=0 parts=0` 只是启动时可能尚未探卡，进入 Files 后才按需加载。不要改成启动强制探测。`--sd-dir` 会重建状态目录下的 `sd_auto.img`，不回写源目录；需要持久卡数据时先复制再用 `--sd`。A7 仅运行模拟固件，**禁止将 A7 镜像刷入真机**。测试脚本依赖默认双键、18 px 行距及实时长短按，主机高负载时先核对动作是否匹配。
- 按 `AGENTS.md` 工作。`firmware/lib/` 纯 C++17 零堆，ESP8266 局部缓冲 ≤256 B；`esp8266` BIN 距 825000 B 仅余 3448 B，`esp8266_net` 静态 RAM 距 53248 B 仅余 588 B。目录组仍为 64 章，界面交互不应更改扫描时序、书籍进度或缓存格式。不要以破坏自动跟随换取手动焦点稳定。
- 用户允许按需使用 `auto/kimi-k3.2-flash`、`composer2.5` 子代理，不要求并行。本轮只读排查已结束，不重复派发。未经用户明确同意不提交、不推送、不刷机、不改真实网络或分区。交接后停止，等待新会话指令。
