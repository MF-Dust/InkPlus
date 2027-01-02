# InkSlip v2 交接：长书跳页优化已完成，下一步建议评估 ESP8266 资源

## 当前总目标与验收标准

**本轮软件验收通过。** 完整建索引后，第 6,529 页由 97 Tick 降到 33 Tick，满足 ≤67 Tick 的探索目标。未改变每片 4 页上限、磁盘格式、128 页窗口容量或静态 RAM。**重新载入 v5 后首次跳入未学习中点的区间仍是 97 Tick**，不要把 33 Tick 当作所有跳转的保证。

- 分支 `v2`，最新固件提交 `e948e9c`，其后一笔仅更新本文。交接时本地 `origin/v2` 为 `ce3e5dd`，未联网 fetch、推送或刷机。下一会话以实际 Git 状态为准。
- 本轮临时构建目录已清理，没有运行中的任务。仓库 `firmware/.pio/build/` 中的旧产物不能用于本轮结论。复测请用文末内存盘命令。
- 下一会话建议只做 ESP8266 资源评估，先给出同工具链实测基线、热点和可验证的候选改动。下列建议不是新的开发、提交或硬件操作授权。

## 已完成改动清单

| 本地提交 | 已完成的工作，不要重复实现 |
| --- | --- |
| `0ea3e97` | [A7 启动器](tools/run_a7.py) 支持 `--sd-dir` 和 `--sd` 二选一；[启动器测试](tools/test_run_a7.py) 覆盖路径、互斥和两种前端。 |
| `c670766` | [ReaderScreen](firmware/lib/apps/reader_screen.h) 的 `TocFocus` 区分自动跟随、等待新组首章、手动浏览。换组后提前确认不会误触顶部操作。新增双尺寸逐字节绘制测试和 [A7 目录往返脚本](tools/check_a7_toc.py)。两份脚本均已跟踪。 |
| `0678b2e` | [文档打开](firmware/lib/reader/document.h) 与 [身份采样](firmware/lib/reader/book_state.cpp) 复用头样本探测编码，保留头、中、尾校验；[解码器](firmware/lib/reader/text_decoder.cpp) 和 [章节扫描器](firmware/lib/reader/chapter_scanner.cpp) 减少片尾预读；[正文绘制](firmware/lib/apps/reader_render.cpp) 的 `drawPage` 与 `reflowCurrentPage` 同帧复用读取窗口，`reflowBeforeTurn` 隔离连续翻页栈帧。新增 [应用级长书基准](firmware/test/test_apps/test_main.cpp) 和 [编码边界测试](firmware/test/test_reader/test_main.cpp)。 |
| `3c6cb5c` | 首轮验证与交接。旧交接全文（含 A7 解包方法及历史十目标预算）可用 `git show 3c6cb5c:HANDOFF.md` 查阅；其中的旧待办、未跟踪文件和旧构建状态已过期。 |
| `e948e9c` | [PageIndex](firmware/lib/reader/page_index.h) 的页长窗口与中点、[索引读写及回放](firmware/lib/reader/page_index.cpp)、[ReaderScreen](firmware/lib/apps/reader_screen.cpp) 的 `FullIndexTask::step` 和[仅测试计数器](firmware/lib/apps/reader_screen.h)。扩展 [test_apps](firmware/test/test_apps/test_main.cpp) 的 `test_reader_long_book_io_budget` 及 [test_reader](firmware/test/test_reader/test_main.cpp) 的变长页、v4 补建和中点回归。同步 [ADR-0044](docs/adr/0044-boot-rss-and-full-book-index.md)、[架构蓝图](docs/architecture-v2.md) 和[开发指南](docs/development.md#窗口外跳页)。 |

## 已运行验证与真实结果

**第二轮实测（`3c6cb5c` → `e948e9c`）**：在相同只读内存卡夹具运行 AppRuntime，UTF-8、512 章、1,179,648 B、24,576 页，296×128、24 px、Emergency Font。第 137 章首为第 6,529 页，界面页码从 1 开始，偏移（页码 - 1）× 48 B。只统计书籍文件 `readAt` 的调用和返回字节，包含跳后绘制。实际回放页数在成功分页后计数，含目标页，不含绘制；不能用 `indexedPages()` 变化代替。下表没有其他任务抢占，分页分片数等于 Tick 数。Tick 不是毫秒或 SD 事务。

| 场景 | 回放页数 | 读次数 | 字节 | 分片 / Tick |
| --- | ---: | ---: | ---: | ---: |
| 6,145 / 6,146（各自距定位点 0 / 1 页） | 1 / 2 | 各 3 | 各 513 | 各 1 |
| 6,401 | 257 → 1 | 67 → 3 | 16,897 → 513 | 65 → 1 |
| 6,529（偏移 313,344 B） | 385 → 129 | 99 → 35 | 25,089 → 8,705 | 97 → 33 |
| 6,656 | 512 → 256 | 130 → 66 | 33,025 → 16,641 | 128 → 64 |
| 6,657 | 1 | 3 | 513 | 1 |
| 24,448 | 384 → 128 | 98 → 34 | 24,833 → 8,449 | 96 → 32 |
| 24,449 / 24,576（窗口内） | 0 | 各 2 | 257 / 49 | 0 |

- 当次全书建索引后，首次与经第 2 页重复跳入成本相同。两片后取消前为 8 页、2 次、512 B；取消保持第 2 页，下一 Tick 无残留读取。重试 33 Tick；跟随到第 137 章另计 34 次、8,704 B、17 Tick。挂起重开 v5 后首次 385 页、99 次、25,089 B、97 Tick，经第 2 页再次跳入为 129 页、35 次、8,705 B、33 Tick，索引仍只发布一次。
- [首轮其他指标](docs/development.md#长书阅读-io-回归)保持：冷开 4 次 / 1,024 B，扫描中翻页 2 次 / 257 B，首组 568 次 / 145,408 B / 284 Tick，完整后台 6,712 次 / 1,718,160 B / 6,428 Tick。
- **PASS 原生**：`test_apps` 64/64、`test_reader` 17/17，`native_test` 13 套 247/247，`git diff --check` 通过。覆盖变长页、定位间距翻倍、v4 补建、v5 重开、回翻历史、取消、拔卡与读失败、挂起、百分比落在页内、目录焦点和双视口重绘。
- **PASS 模拟**：`native_sim`、`native_sim_net` 均通过 `check_sim.py` 的 296×128、400×300 回归。仅旧版 A7 曾通过目录回归（135 章，1 → 65 → 1），不能代表当前固件或真机。
- **PASS 目标构建及预算**：五目标均重新构建并通过 `check_budget.py --check`。ESP8266 两版前后同轮测量；ESP32 系列前值引用首轮历史数据。已知警告为 `firmware/src/main.cpp:1241` 枚举条件表达式和 ESP8266 框架 `lfs.c:450` 未使用函数。

| 目标 | BIN 前 → 后（B） | 差值 | 静态 RAM（B，均不变） |
| --- | ---: | ---: | ---: |
| esp8266 | 821712 → 821744 | +32 | 52228 |
| esp8266_net | 773648 → 773728 | +80 | 52660 |
| esp32 | 1184336 → 1184384 | +48 | 75096 |
| esp32c3 | 1199744 → 1199936 | +192 | 58868 |
| esp32s3 | 1130736 → 1130736 | 0 | 74748 |

- **NOT RUN（优化后）**：`a7_sim`、`a7_sim_net`、三款 ESP32 网络变体、A7 目录复测、远端 CI、真实服务及 Web（未改 Web/schema）。
- **PENDING HARDWARE VALIDATION**：真实 SD、外部字库、连续翻页下的按键响应、残影、堆、最大连续块和栈余量。获授权后按[实机清单](docs/hardware-validation.md) HW-02、03、09 测冷开、跳页、菜单和 50 次连续翻页，确认无错页、复位、栈告警或异常残影。不要用模拟器结果勾选实机项。

## 未完成事项与下一步第一条指令

### 接手顺序

1. 完整阅读本文与 [AGENTS.md](AGENTS.md)，在仓库根执行以下只读检查；若 HEAD 已变，先看新增提交与相关差异，不能回退或覆盖用户改动。

```bash
GIT_OPTIONAL_LOCKS=0 ionice -c 3 nice -n 19 git status --short --branch -uall
git log -5 --oneline
git diff --stat
git diff --cached --stat
df -hT /tmp /dev/shm
free -h
```

2. 若用户选择资源评估，先读 [AGENTS.md](AGENTS.md) 的资源和验证要求、[预算检查器](tools/check_budget.py)、[链接选项](firmware/scripts/link_flags.py)、[WorkArena](firmware/lib/runtime/work_arena.h) 和 [实机记录](docs/hardware-validation.md)。在同一个 tmpfs 工作区按文末命令串行构建 `esp8266` 和 `esp8266_net`，保留 BIN、ELF、`firmware.map` 到比较结束。先核对上表，再用 `--check --top 15`、目标工具链 `nm -S -C --size-sort` 和 `objdump -d -C` 区分 Flash、静态 RAM 与栈帧。不要把不同目标、不同字体或历史产物相减当作优化收益。
3. 按可回收字节、风险和验证成本列候选项。仅评估时到此为止；获准改动后只选一项做同工具链对照，保留全部功能，不能扩大预算或把成本转移到栈、堆和额外 I/O。若没有安全收益，保留数据即可。任何进一步提交、推送、刷机或真实服务访问均需另行确认。

### 若继续长书优化

- 先读 [ADR-0016](docs/adr/0016-cooperative-bounded-tasks.md)、[ADR-0044](docs/adr/0044-boot-rss-and-full-book-index.md)、[ADR-0045](docs/adr/0045-reader-reset-progress.md)。从 `advancePageJump`、`FullIndexTask::step`、`previousPage` 跟到 `checkpointForPage`、`checkpointForOffset` 和 `recordReplay`。先复测上述 33 / 97 / 33 Tick 三种状态，不要重做已完成的中点方案。
- 本夹具 v5 间距为 512 页。128 页环形窗口从 32 位偏移变为 16 位页长，最多反向累减 128 次。省出的 256 B 存 64 个区间中点，间距翻倍时旧奇数定位点正好成为新中点。中点仅来自建索引或规范回放，不从章节、百分比或书签的显示偏移推断。按偏移续读仍从严格靠前的原定位点恢复回翻历史。
- 中点不落盘，v5 的 512 B 载荷不变。若要改善重开后的首次跳页，先评估收益与兼容成本，不主动重扫全书，不以跳过目标页读错误检查、增加写入或放宽每片 4 页上限换取指标。

### 后续优先顺序（建议，非已授权任务）

| 阶段 | 起点和交付标准 |
| --- | --- |
| 2. ESP8266 资源 | 对比同工具链的 BIN、链接图、静态 RAM 与栈帧。评估回收 5–10 KiB Flash、512 B 静态 RAM 的可行性，不删功能、不将栈或堆成本隐藏在静态节省里。 |
| 3. 长书与稳定性 | 按需生成 1/5/10/20 MiB 输入，覆盖三种编码、长段落、随机跳页、反复进出与中断恢复。优先用内存流，不批量落盘。 |
| 4. 日常体验 | 根据实测选择中文排版、大目录浏览、局刷或交互一致性中的一项；以双视口字节一致、读取或刷新计数验证。 |
| 5–7. 集成与发布 | 新 A7 模拟固件回归 → 获授权后实机验证 → 两代板型、传书、深睡与 24 h 稳定性验收。INKAPP、Web 和 ESP32 扩展另行排期。 |

功能是否已实现以代码及[项目路线图](docs/roadmap.md)为准。路线图第 8 项已交付，本次建议是性能追踪，不是重新实现目录和跳页。硬件待验收不等于缺少软件功能。

## 关键约束与已排雷结论

- 继续优先 tmpfs、空闲 I/O、低 CPU 优先级、单任务；不并行构建、不额外下载。**未经新授权，不提交、推送、刷机、连接真实服务或改分区。**
- `firmware/lib/` 纯 C++17、零堆。ESP8266 标准版 BIN 余 3,256 B，标准版/联网版静态 RAM 分别余 1,020/588 B。LX106 实测 PageIndex 896 B，ReaderWorkspace 8,588 B，WorkArena 8,600 B，均未增加。常驻与共享存储分开计，不重复相加。
- ESP8266 4 KiB 栈，单个局部缓冲 ≤256 B。标准版 ELF 反汇编前后均为 `AppRuntime::tick` 160 B、`FullIndexTask::step` 528 B、`TextPaginator::layoutInto` 176 B、`onEvent` 288 B、`writeSnapshot` 304 B、`tryLoadFromVfs` 384 B。单帧不是全链路峰值。不要直接把读取窗口搬回 `onEvent`（历史曾达 512 B）。
- 保持 BookState、PageIndex 格式、64 章目录组和任务调度。扫描每片 512 B，允许读完跨界字符或 CRLF，文件头还要处理 BOM；不能把所有分片限制成仅两次读取。

### 低 I/O 复测（Linux，从仓库根执行）

先确认 `/tmp` 是可执行且空间充足的 tmpfs，并已安装平台、工具链和 Unity。以下在同一个 Bash 子 Shell 内运行，默认只测应用基准；按需启用其余命令。目录退出时清理，需要保留结果先摘录数据。

```bash
(
  set -eu
  test "$(findmnt -n -o FSTYPE -T /tmp)" = tmpfs
  test -d firmware/.pio/libdeps/native_test/Unity
  D=$(mktemp -d /tmp/ink-long.XXXXXX)
  trap 'rm -rf -- "$D"' EXIT
  export TMPDIR="$D" PLATFORMIO_WORKSPACE_DIR="$D/firmware/.pio"
  export PLATFORMIO_RUN_JOBS=1 SCONSFLAGS=-j1 PYTHONDONTWRITEBYTECODE=1
  low() { ionice -c 3 nice -n 19 "$@"; }
  mkdir -p "$PLATFORMIO_WORKSPACE_DIR/libdeps" "$D/tools"
  low cp -a firmware/.pio/libdeps/native_test "$PLATFORMIO_WORKSPACE_DIR/libdeps/"
  low cp tools/check_{sim,budget}.py "$D/tools/"
  ln -s "$PWD/examples" "$D/examples"
  cd firmware
  low python -m platformio test -e native_test -f test_apps -v
  # low python -m platformio test -e native_test
  # low python -m platformio run -j 1 -e native_sim
  # low python "$D/tools/check_sim.py" "$PLATFORMIO_WORKSPACE_DIR/build/native_sim/program"
  # for e in esp8266 esp8266_net; do
  #   low python -m platformio run -j 1 -e "$e"
  #   low python "$D/tools/check_budget.py" "$e" --check --top 15
  # done
)
```

`check_budget.py` 按自身路径找 ELF，`check_sim.py` 会写预览，故上例在内存盘运行脚本副本。若复测 A7，在清理前构建 `a7_sim`，将 `tools/{check_a7_toc.py,run_a7.py,check_sim.py,a7_network.cjs}` 一起放到 `$D/tools/`，从副本启动以命中 `$D/firmware/.pio/build/a7_sim/firmware.bin`。按[开发指南](docs/development.md#a7-lx106-模拟网络与传书)使用独立状态和临时测试卡。`sd=0 parts=0` 可能只是启动时尚未探卡。A7 镜像禁止刷入真机。

**可复制的下一阶段开场白：** 请先完整阅读根目录 HANDOFF.md 和 AGENTS.md，保留已有改动，仅评估 InkSlip v2 的 ESP8266 资源。用内存盘、低 I/O、单任务复测 esp8266 和 esp8266_net 的 BIN、静态 RAM 与关键栈帧，列出可回收空间、风险和验证方案。先不改固件，不提交、推送或刷机。
