# InkSlip INKAPP 2.2：M3 / M4 离线验收完成，真机待验

## 当前总目标与验收标准

交付 [ADR-0054](docs/adr/0054-inkapp-parts-device-get.md) 的分片存档、单来源设备 GET、SDK、示例和集成测试。**以下为最新状态，后面的 2.1 交接仅作历史记录，不要再按其中的“下一轮”重复派工。** 下一轮按用户计划集中优化，以 [硬件验证记录](docs/hardware-validation.md) 的 2.2 表为基线，保留兼容性、失败恢复和原资源上限。

## 已完成改动清单

- M3：`firmware/lib/runtime/inkapp_{program,calls,host,data,requests}.*`、`firmware/test/test_inkapp{,_parts}/test_main.cpp`。`ForegroundHost::fsWritePart` 暂存连续片，末片双快照发布读回。2.2 每片 1..96 B，安装总配额 192 B；2.0 / 2.1 保持 96 B。借用解析池 688 B，未扩大 WorkArena。
- M4：`firmware/src/net/{device_inkapp_get,inkapp_station,inkapp_wire*,inkapp_http}.*`、`firmware/src/main.cpp`、`firmware/src/net/transfer_routes_config.cpp`、运行时与 Files 授权、`firmware/platformio.ini` 及构建脚本。设备 GET 在主循环推进，按次授权单一固定来源，仅直连核验过的公共 IPv4，TLS 1.2 校验证书链、原主机和本次启动确认的 UTC。收尾修复 `InkappStation::poll` 断线时先关无线电的问题，由 `DeviceInkappGet` 先停连接后释放 STA，回归在 `tools/inkapp_station_tests/main.cpp`。
- 配套：`schema/inkapp.json`、`tools/gen_schema.py`、C++ / TS 生成绑定、`sdk/inkapp/{index,test}.ts`、`tools/{check_inkapp,pack_inkapp,test_inkapp,check_sim,check_budget}.py`、`tools/test_inkapp_{http,station}.py`、`firmware/test/test_apps/test_main.cpp`、CI 及文档。示例见 [分片笔记和联网天气](examples/inkapp-v2/connected.md)，公告复用 `brief.inkapp`，原离线示例保留。

## 已运行验证与真实结果

- **PASS** 上轮最终日志 `/tmp/ink22/{final,recheck,finaltools,san2}.log`：`firmware/` 下 `python -m platformio test -e native_test` 为 13 套 **236/236**（不是较早的 235）；两个原生模拟器的 `tools/check_sim.py` 均通过双视口；分片 ASan / UBSan 12/12。根目录 Schema 和 i18n 一致性、校验和打包 7/7、9 个示例、TypeScript 严格编译并执行、驱动 5/5、HTTP 两种配置各 26,638 项检查通过。
- **PASS** 本次先用新断言在 ESP8266 / ESP32-C3 复现断线时 `!trace.stoppedAfterRadio` 失败，修复后 `python tools/test_inkapp_station.py` 及两种假设备 GCC ASan / UBSan 均通过。默认 clangd 缺 `sys/pgmspace.h`、假设备包含路径；临时编译数据库下三个源文件均 0 errors。Clang 严格编译不识别 GCC 的 `externally_visible`，ASan / UBSan 改用 GCC，未更改工程参数。
- **PASS** 复用已确认的五个标准构建；在 `firmware/` 补跑 `python -m platformio run -j 6 -e esp8266_net -e a7_sim_net -e esp32_net -e esp32c3_net -e esp32s3_net`。十目标 `tools/check_budget.py --check` 通过，已核对最新宿主对象与各 ELF 的 GET / TLS 符号。日志 `/tmp/ink22-close.njnDYD/` 和上轮临时文件均非项目依赖。详见 `docs/hardware-validation.md`。
- 旧 7 个开发子任务已结束；本次 `auto/kimi-k3.2-flash` 只读验收流程 `550bab7f-e0f6-425c-befb-1bb5c25e8b96` 已结束，ZIP 的 11 项 CRC、字节及 CI 目标/命令核对通过。未运行远程 CI；无在途代理或构建。

## 未完成事项与下一步第一条指令

1. 先运行 `git status --short --branch -uall`、`git diff --stat`，核对未跟踪文件和硬件验证记录中的 2.2 基线。提交前核对过 `v2` 的 43 个已跟踪修改和 34 个未跟踪文件，均属此次交付。以 `git log` 和当前工作区为准。
2. 优化轮优先测量 `esp8266_net` 堆、最大连续块、累计栈、握手与分片的事件延迟；无硬件时只做可离线测量和同配置回归。不要把编译余量当可用堆。继续使用指定 Kimi 模型并行处理新的独立子任务，主代理独占共享构建与集成。
3. **PENDING HARDWARE VALIDATION**：见硬件记录中的 INKAPP 真机验收清单。真实拔卡、掉电、RFNT、Wi-Fi、证书、功耗等未测。**BLOCKED**：ESP32 通用板无 SD 映射，先向用户确认板型与接线，不猜测引脚。已启动 `a7_sim_net` 图形模拟器并挂载独立的 65 MiB 虚拟卡，未逐项验证卡上示例。

## 关键约束与已排雷结论

标准 LX106 仍只支持 v2 的 2.0；`a7_sim_net` 支持 2.2 但不提供 GET。设备联网配置默认的 `https://example.org` 只是占位来源。不要擅自刷机、推送、改真实网络配置、访问服务或修改分区。保留走 `writeNew` 的未核实槽、发布歧义返回 `uncertain`、取消和断线先停传输的约定。不得削弱 TLS、放宽预算或跨 Tick 持有可写卡句柄。

---

# 历史交接（已由上述 2.2 状态取代）

# InkSlip INKAPP 2.1：M1 离线复核、M2 json.get 已完成，M3 分片写入前置验证已完成

## 当前总目标与验收标准

**用户最新顺序：下一轮一次推进剩余功能到可验收，再下一轮集中优化。** 下一轮不是只做 M3、为 M4 做评估；要同时交付 M3 存储、M4 设备联网、配套工具和应用示例。以端到端行为、故障恢复、兼容性和各目标构建预算为准，不把编译开关、接口占位、模拟成功或计划当作设备功能完成。阻塞项写明原因与最小复现，不用降低验收条件换取完成状态。

已验证基线：保持标准 ESP8266 和全部 2.0 行为不变，在有空间的配置按次版本提供 `json.get`，离线运行天气样例并通过原生、模拟、设备构建和资源预算验收。M3 仅完成现有 VFS 流式写入契约验证，不等于程序可写大文件；M4 未接入设备网络或 TLS。

### 历史：前序两次交接（以下“仍待推进”是当时状态）

M2 独立数据切片已完成：`runtime::inkapp::extractJsonField` 在完整、有限长回复中单遍提取标量，零堆、无递归、不建立 JSON 树。验收包括边界测试、双模拟器回归、七目标构建与预算、ESP8266 试链接。**未增加 INKAPP 2.0 指令**，也未接入设备网络。

前序 M1 的构建配置切片已完成，WorkArena 复用评估和 INKAPP 2.1 规范仍待推进。已完成内容：建立可编译期选择的 Capability Profile、隔离 standard/minimal Emergency Font 生成目录，并保持标准固件功能与既有资源预算不退化。M1 本切片的验收标准是：标准版、联网配置和模拟配置可独立构建；standard 与 minimal 字库不会在连续构建时互相覆盖；所有适用原生测试、双分辨率模拟、Schema 检查、跨平台构建和资源预算检查通过。设备端 Wi-Fi/HTTP/HTTPS 适配器不属于本切片，不应把“联网配置可构建”表述成“设备已联网”。

## 已完成改动清单

### 本轮新增或扩展（均未提交）

- `docs/adr/0053-inkapp-json-get.md`、`docs/adr/README.md`、`docs/inkapp-v2.md`、`docs/architecture-v2.md`、`docs/hardware-validation.md`：版本、错误、目录缓存不可随意复用、资源实测及硬件待验项。
- `schema/inkapp.json` 的 `v21` 扩展，由 `tools/gen_schema.py` 生成 `firmware/lib/runtime/inkapp_host_generated.h` 与 `sdk/inkapp/host.generated.ts`；保留 2.0 常量和旧操作编号。`tools/check_inkapp.py`、`tools/test_inkapp.py` 按文件版本校验。
- `firmware/platformio.ini` 显式为 native、ESP32 系列和 LX106 的 `*_net` 启用 `INKSLIP_INKAPP_JSON`。标准 `esp8266` / `a7_sim` 不接受 2.1。该开关独立于 GET。
- `firmware/lib/runtime/inkapp_program.{h,cpp}`、`inkapp_requests.cpp`：`Program::validate/step/jsonGet` 与 `copyReply`。2.1 的 `done:标签` 从本次完整回复中按 1 至 10 个字面段提取标量文本，写入已有池的 `Completion::end` 之后。失败不发布变量并终止，保留事件和步骤；不扩大 96 B 回复或常驻对象。
- `firmware/test/test_inkapp/test_main.cpp`、`firmware/test/test_inkapp_json/test_main.cpp`、`tools/check_sim.py`：版本拒绝、错误定位、别名、多轮压实、容量及端到端天气回归。示例在 `examples/inkapp-v2/weather.inkapp`、`weather.assets/weather.json` 和 `weather.md`。
- `firmware/test/test_gfx/test_main.cpp`：RFNT 位图短读、越界、应急字形像素比较和重试。`tools/driver_tests/main.cpp`：独立验证 SD 分片、取消、满盘、提交失败、清理失败、重试、句柄和总线归还。

### 历史：前序改动（保留）

M2 接手时工作区已存在扫描器、5 组测试和 `json_extract.h` 的改动；本轮在此基础上完善并验证，没有替换前序 INKAPP 或 M1 工作。

- `firmware/lib/runtime/inkapp_json.h`、`firmware/lib/runtime/inkapp_json.cpp`：按 1 至 10 个路径段在最多 512 B 的完整回复中查找标量。键为字面 UTF-8，数组用无前导零的十进制下标。校验所有分支，拒绝路径重复键、畸形 UTF-8、NUL 和尾随内容。返回 `core::Result<services::JsonKind>`，调用方提供不重叠的输出；不修改 `Program`、`Document`、宿主或 schema。
- 利用 `2*n+1` 字节的数组最小长度，单字节倒计数替代两个 16 位下标。10 层帧数组由 80 B 降至 40 B，静态断言引用活动 Profile。`firmware/lib/services/json_extract.h` 保留 `<cstring>`，复用 `services::JsonKind`，不改变 Web 平面 JSON 解析。
- `firmware/test/test_inkapp_json/test_main.cpp`：补测 255 项数组、越界和无效下标、跨分支同名键、最高 Unicode 码点和跳过分支中的非法 UTF-8。
- `docs/architecture-v2.md`、`docs/hardware-validation.md`：追加模块边界、回归结果和标准 ESP8266 隔离试链接数据。

前序 M1 已完成并验证的改动：

- `firmware/lib/core/resource_budget.h`
  - 新增 `kActiveCapabilityProfile` 与 `kActiveProfileBudget`。
  - ESP8266、A7 LX106、native 选择 `kBaseline8266`；ESP32-C3 选择 `kCompactEsp32`；ESP32 / ESP32-S3 选择 `kLargeEsp32`。
  - 新增 `budgetFor()`，保持各 Profile 的现有预算数值不变。
- `firmware/lib/runtime/app_runtime.h`
  - WorkArena、OverlaySlot、CommandQueue 的静态断言改为引用活动 Profile，不再硬编码 baseline。
- `firmware/platformio.ini`
  - 新增 `esp8266_net` 和 `a7_sim_net`。
  - 网络配置仅启用现有可选 INKAPP GET 编译路径；没有接入设备传输适配器，也没有改变默认设备网络授权。
- `firmware/scripts/gen_assets_pre.py`
  - 按 `$PIOENV` 将 standard 或 minimal Emergency Font 生成到 `.pio/build/<env>/generated/emergency_font_data.inc`。
  - 生成前设置 build-local include 路径和 `INKSLIP_GENERATED_ASSETS`。
- `tools/gen_builtin_fonts.py`
  - `generate_emergency_font()` 新增可选 `out_path`。
  - CLI 新增 `--emergency-out`，保留 `--emergency-charset standard|minimal`。
- `firmware/lib/gfx/emergency_font.cpp`
  - PlatformIO 构建优先包含 build-local 生成字库，非 PlatformIO 直接编译保留源码 include 回退。
- `tools/check_budget.py`
  - 增加 `esp8266_net`、`a7_sim`、`a7_sim_net` 的 LX106 段解析和预算检查。
- `firmware/test/test_m0_foundation/test_main.cpp`
  - 新增 native 活动 Capability Profile 断言。
- `docs/architecture-v2.md`
  - 记录 Profile 选择、联网配置的精简字库策略和当前 M4 边界。
- `docs/hardware-validation.md`
  - 记录本轮 standard/minimal 字库、三类 ESP8266 配置的 BIN/RAM 结果及待做硬件验证。
- `tools/fonts/fusion-pixel/README.md`
  - 记录 build-local 生成目录和 `--emergency-out` 用法。

以下文件在本轮开始前已经存在未提交修改；本轮没有覆盖、回滚或重写其内容，下一会话必须继续保留并先审阅：

- `docs/hardware-validation.md`：已有 INKAPP 2 存储 / GET / ESP8266 TLS 试编译记录，本轮在其后追加 M1 记录。
- `firmware/lib/runtime/inkapp_calls.cpp`
- `firmware/lib/runtime/inkapp_document.cpp`
- `firmware/lib/runtime/inkapp_host.h`
- `firmware/lib/runtime/inkapp_program.cpp`
- `firmware/lib/runtime/inkapp_program.h`
- `firmware/lib/runtime/inkapp_requests.cpp`
- `firmware/test/test_inkapp/test_main.cpp`

这些既有修改涉及 INKAPP 字段放 Flash、GET 宿主槽位布局和相关测试，不能在下一会话中误当成本轮新增代码或丢弃。

## 已运行验证与真实结果

### 本轮 2.1 集成 - PASS

- 根目录 `python tools/gen_schema.py --check`、`python tools/test_inkapp.py`（5/5）、`python tools/check_inkapp.py examples/inkapp-v2/*.inkapp`（2.0 六个、2.1 一个）、`web/node_modules/.bin/tsc --noEmit --strict --target es2020 sdk/inkapp/host.generated.ts`、`python tools/test_drivers.py`（5/5）和 `git diff --check` 全通过。未改 Web Console，不需重打包网页。
- `firmware/` 下 `python -m platformio test -e native_test`：12 套 224/224。独立 Clang ASan / UBSan 解释器 14/14、扫描器 10/10；不定义 JSON 开关的临时原生探针验证 2.1 拒绝、2.0 正常。两种字库分别链接实际模拟器库，图形用例各 22/22，离线探针核对 UI 码点各 542/542。
- `firmware/` 下 `python -m platformio run -j 6 -e native_sim -e native_sim_net -e esp8266 -e esp8266_net -e a7_sim -e a7_sim_net -e esp32 -e esp32c3 -e esp32s3`：9/9。两个原生模拟器分别执行 `python ../tools/check_sim.py .pio/build/<env>/program`，均通过双视口回归，含天气资源变化、拒绝、退出。未运行 A7 虚拟硬件，仅构建。
- 根目录 `python tools/check_budget.py esp8266 esp8266_net a7_sim a7_sim_net esp32 esp32c3 esp32s3 --check`：7/7；标准 823,008 / 52,244 B 不变，联网配置 717,040 / 52,348 B（BIN +2,432 B），所有静态 RAM 不变。详见 `docs/hardware-validation.md`。本轮日志和临时探针在 `/tmp/ink21-verify/`，不作为项目依赖。
- 默认 clangd 使用 ESP8266 编译数据库，仍报 `'sys/pgmspace.h' file not found` 等环境问题。临时 native 数据库补齐 Unity 与开关，`clangd --check --tweaks=none` 六文件均为 0 errors（关闭重构动作自测，不关闭编译诊断）。

### 历史：独立扫描器 M2 - PASS

- `firmware/` 下 `python -m platformio test -e native_test`：12 套、216/216。`-f test_inkapp_json` 的 6 组用例也经独立 Clang ASan / UBSan 运行通过；另以固定种子生成 2,000 份 Python JSON，提取文本和类型全部吻合。
- `firmware/` 下 `python -m platformio run -e native_sim -e native_sim_net`，分别运行 `python ../tools/check_sim.py .pio/build/<env>/program`，两种模拟器的 296x128 和 400x300 回归均通过。
- `firmware/` 下分别执行 `python -m platformio run` 构建下列七目标，根目录 `python tools/check_budget.py esp8266 esp8266_net a7_sim a7_sim_net esp32 esp32c3 esp32s3 --check` 全部通过。六个与 M1 相同的目标 BIN/RAM 未变，另测 `a7_sim` 817,520 / 52,084 B。standard 与 minimal 各组生成文件分别逐字节一致。
- `python tools/gen_schema.py --check`、`git diff --check` 通过；补跑 `python tools/test_drivers.py` 5/5 通过，`python tools/check_inkapp.py` 逐个校验 `examples/inkapp-v2/*.inkapp` 6/6 通过。未改变 Web 或 schema。
- 正式 `esp8266` ELF 不含 `extractJsonField`。临时目录复用标准版链接和打包命令，基准 BIN 与正式产物一致，强制保留该函数后 BIN 824,880 B（+1,872 B），仅余 120 B，静态 RAM 仍为 52,244 B。实际函数栈帧 160 B，不等于整个调用链栈峰值。
- 默认 clangd 诊断：模块头和源文件无诊断，测试的 Unity 包含路径缺失。使用临时 native C++17 编译数据库补齐 Unity 路径后测试源文件解析通过，未改工程配置。

### 前序 M1 - PASS

- `cd firmware && python -m platformio test -e native_test`
  - 11 个测试套件，`210 test cases: 210 succeeded`。
- `cd firmware && python -m platformio run -e native_sim`
  - 构建通过。
- `cd firmware && python ../tools/check_sim.py .pio/build/native_sim/program`
  - 296x128 与 400x300 双分辨率回归通过。
- `cd firmware && python -m platformio run -e native_sim_net`
  - 构建通过；仅 native_sim_net 链接桌面 GET/libcurl 路径。
- `cd firmware && python -m platformio run -e esp8266`
  - 构建通过；BIN 823,008 B，静态 RAM 52,244 B。
- `cd firmware && python -m platformio run -e esp8266_net`
  - 构建通过；minimal 字库，BIN 714,608 B，静态 RAM 52,348 B。
- `cd firmware && python -m platformio run -e a7_sim_net`
  - 构建通过；minimal 字库，BIN 709,072 B，静态 RAM 52,188 B。
- `cd firmware && python -m platformio run -e esp32 -e esp32c3 -e esp32s3`
  - 三个目标均构建通过。
- `python tools/check_budget.py esp8266 esp8266_net a7_sim_net esp32 esp32c3 esp32s3 --check`
  - 全部 PASS：
    - `esp8266`: Flash 823,008 / 825,000；RAM 52,244 / 53,248。
    - `esp8266_net`: Flash 714,608 / 825,000；RAM 52,348 / 53,248。
    - `a7_sim_net`: Flash 709,072 / 825,000；RAM 52,188 / 53,248。
    - `esp32`: Flash 1,179,136 / 1,205,000；RAM 75,032 / 114,688。
    - `esp32c3`: Flash 1,193,920 / 1,205,000；RAM 58,788 / 114,688。
    - `esp32s3`: Flash 1,124,704 / 1,205,000；RAM 74,676 / 114,688。
- `python tools/gen_schema.py --check`
  - 生成绑定全部一致，config v5 47 fields，API v2 35 endpoints。
- `python tools/check_inkapp.py examples/inkapp-v2/brief.inkapp`
- `python tools/check_inkapp.py examples/inkapp-v2/save.inkapp`
  - 两个示例均 `INKAPP 2.0 OK`。
- `python -m py_compile tools/check_budget.py tools/gen_builtin_fonts.py firmware/scripts/gen_assets_pre.py`
  - PASS。
- `git diff --check`
  - PASS。

字库实际生成结果：

- standard：9,048 glyphs，119,576 B Flash。
- minimal：542 glyphs，10,343 B Flash。
- standard 与 minimal 均写入各自的 `.pio/build/<env>/generated/`，payload 已核对；standard 与 minimal 的生成目录不同，连续构建不会覆盖彼此。

### 前序 M1 - 非阻塞诊断

- `functions.lsp_diagnostics` 的 clangd 报告了 30 项诊断，主要是当前 LSP 配置未提供 ESP8266 `sys/pgmspace.h`、Unity `unity.h` 等 PlatformIO 编译环境头文件，并连带产生数组 / 宏解析错误。PlatformIO 实际构建与测试均通过；下一会话不要把这组环境缺失误判为源码构建失败，除非先补齐 clangd compile_commands/include 配置。
- 最初在仓库根目录直接执行 `python -m platformio ...` 被拒绝，因为 `platformio.ini` 位于 `firmware/`；随后所有 PlatformIO 命令均已从 `firmware/` 运行并通过。

## 未完成事项与下一步第一条指令

### 下一轮：功能交付

1. 先完整读 `HANDOFF.md`，执行 `git status --short --branch -uall` 与 `git diff`，复核未跟踪文件。不要重做 M1、M2、天气示例或现有 SD 流契约测试。按下面的新分工启动独立任务，主代理同时推进公共契约与集成。
2. 并行推进存储和联网。先对照 `docs/adr/0051-inkapp-sd-data.md`、`docs/adr/0052-inkapp-get.md`、`docs/inkapp-v2.md` 第 5 节、`firmware/lib/runtime/inkapp_data.cpp`、`inkapp_host.{h,cpp}`、`firmware/src/drivers/vfs_sd.cpp`、`firmware/src/net/sim_inkapp_get.cpp` 和 `tools/driver_tests/main.cpp`。先写必要 ADR，冻结范围、资源上限和失败语义。若增加程序操作须再升次版本，不给 2.0/2.1 静默扩展。
3. 按下列矩阵逐项实现、验证和记录结果；不要只交设计文档。主代理统一管理共享 `.pio`，跑 `AGENTS.md` 适用套件、全部示例、SDK 检查、双模拟器双视口、七目标预算。保留优化前同条件基线，未验证的设备行为单列。

| 交付项 | 功能验收条件 |
| --- | --- |
| M3 存储 | 从程序经授权宿主实际分片读写超过现有 96 B 单次容量的内容，重开可读回；旧程序、旧存档仍可用。验证身份隔离、配额、取消、超时、短写、满盘、换卡、关闭和发布失败，保留最后有效数据。 |
| M4 设备联网 | ESP8266 联网配置与 ESP32 系列接入真实平台适配器、Wi-Fi 与传书互斥、按次授权、非阻塞 HTTP/HTTPS GET、有限分片响应、超时、取消和断线恢复。校验证书、主机名和可信时钟；拒绝未授权来源，失败不降级。平台适配器用本地假传输做故障注入，不依赖公网。 |
| 配套工具与应用 | 同步 schema、C++/TypeScript 绑定、离线校验、错误定位和开发文档。落地笔记或缓存、联网天气、在线公告或每日一句等示例，覆盖拒绝联网、失败保留旧缓存和恢复更新；保留原有纯离线样例。 |
| 发布准备 | 完成可离线执行的兼容性、恢复、打包与预算检查；列出设备验证步骤和预期结果。未获授权不刷机、不发布。 |

**下一轮并行分工（新任务，非重跑下方历史工作流）**：主代理独占公共接口、版本、schema、生成绑定、解释器、宿主调度、系统装配和最终验收。A 负责设备 Wi-Fi 生命周期与互斥，B 负责分片读取和边界测试，C 负责分片写入与恢复，D 负责平台 HTTP/HTTPS 传输及 TLS 验证，E 负责应用样例和使用说明。先明确每个代理可写的独立文件与验收命令；共享接口未定前可先只读核查，冻结后再并行实现。A 与 D 不共写连接管理，B 与 C 不共写宿主调度。

**不能推迟到优化轮的约束**：不要直接把 `openWriteStream` 接到 `data:/`：它不能替代 `writeNew` 的发布时不覆盖检查，跨 Tick 还要解决 SD 只读策略、换卡和未完成 abort。现有 FAT 发布后若清理备份失败，`commit()` 返回 false 但新文件已可见；应视为 `uncertain` 并读回，不可当成取消或盲重试。LX106 目录项 3,720 B 仍有活动引用；不可直接借出，工作区尾部仅 28 B。`esp8266_net` 的 BIN 预算余量 107,960 B；此前独立试链接 BearSSL 增量 100,096 B，不代表完整适配器能放下。尽早做完整链接，预算内运行、数据保护、TLS 验证和基本响应性属于功能门槛。

### 再下一轮：优化

功能验收后再按实测瓶颈优化 Flash、静态 RAM、堆和最大连续块、累计栈、分片吞吐、事件延迟、刷新与功耗。使用同目标同配置比较前后数据并重跑功能回归，不改变格式或削减兼容性。若有尚未通过的功能项，先补齐并验证，不把它们改称优化项。

**PENDING HARDWARE VALIDATION**：真实 RFNT 安装与回退、最深 2.1 JSON 栈/堆和看门狗、真实 SD 拔卡和掉电恢复。M4 的 Wi-Fi 仲裁、HTTP/HTTPS/TLS、证书与时钟、最大连续块和功耗尚未接入或实测。不要刷机、推送、改分区、EEPROM、真实网络配置或访问真实服务。

### 后续会话默认并行使用 `auto/kimi-k3.2-flash`（用户明确要求，后续交接保留本节）

主代理保持当前模型。使用 `subagent` 的 `tasks` 并行派发，每个子任务显式指定 `model: "auto/kimi-k3.2-flash"`，只读分析用 `scout`，独立实现用 `worker`。下表为本轮已完成分工，不要重复派发；下一轮只派发新契约中互不重叠的子任务，主代理同步推进主线。若指定模型不可用，记录原因，由主代理继续可执行工作，不反复重试或静默换模型。

| 负责人 | 范围与交付物 |
| --- | --- |
| 主代理 | 独占 `schema/`、生成绑定、运行时公共接口、解释器、校验器、ADR 和 `HANDOFF.md`。确定 2.1 `json.get` 契约、2.0 兼容性及 Profile，负责集成和预算验收。 |
| Kimi A | 只读核查 `*_net` 外置 RFNT 加载、缺失和损坏回退，给出代码位置、缺口和离线验证步骤。 |
| Kimi B | 负责独立 JSON 扫描器的边界测试 `firmware/test/test_inkapp_json/test_main.cpp`；按已有接口补缺，不重写扫描器，不改公共契约。 |
| Kimi D | 只读分析 ESP8266 ELF、map 和 `FilesWorkspace`，量化目录缓存可复用空间，列出退出、换卡、Overlay 恢复风险；不改预算。 |
| Kimi C | `tools/driver_tests/main.cpp` 验证现有 VFS 单写者分片、取消和恢复，指出发布后清理失败的歧义。未接入程序存档。 |
| Kimi E | 2.1 语法确定后，仅在 `examples/` 和指定示例说明中制作本地 JSON 天气样例，使用合成包资源并离线校验。 |

本轮 `auto/kimi-k3.2-flash` 工作流均已结束：A/B/D `30363ad0-692c-4840-a543-38473f5ba647`，E `ec905165-c87d-4adc-b4a7-429a3963a7a0`，C `adbb206f-cf4c-4d6a-a110-e157f0d7637f`。在途：无。未派发：M3 宿主扩展、M4 设备网络和实机验收。

派发时写明唯一文件清单、验收命令和依赖；同一文件同一阶段只给一个写入者。子代理回报改动、测试结果和阻塞项，不自行提交、推送、刷机或访问真实服务。主代理协调共享 `.pio` 构建，审阅 diff 后统一跑回归。下次交接逐项记录已完成、在途（含运行 ID）和未派发任务，避免重复派工。

## 关键约束与已排雷结论

- 保留所有当前未提交改动，尤其是 INKAPP 相关 8 个文件；不要使用 reset、checkout、clean 或覆盖生成文件的方式清理工作区。
- `firmware/lib/` 必须保持纯 C++17、零动态堆分配；平台网络、Arduino、Wi-Fi、TLS 和文件系统适配只能放在 `firmware/src/` 或明确的平台层。
- ESP8266 是基线目标：局部缓冲 <= 256 B，不能放宽现有 Flash / static RAM 预算，不能用主机对象大小替代设备资源数据。
- standard Emergency Font 必须保留离线完整阅读能力；minimal 只用于联网配置的资源节省，菜单、错误提示和恢复路径必须仍可用。外置字库缺失时必须回退到 Emergency Font。
- 不要把 `esp8266_net` 的成功构建描述为设备端联网成功。当前配置只是编译期能力分层和桌面 GET 路径复用；设备网络适配器、无线电资源仲裁和 TLS 尚未接入。
- 不关闭 HTTPS 证书验证，不静默降级 HTTP，不读取真实凭据，不使用真实网络服务作为测试前提。
- Schema / 生成文件由单源管理；本轮仅修改 `schema/inkapp.json` 及相关生成器和绑定。若下一阶段修改接口，先更新 `schema/` 并运行 `python tools/gen_schema.py` / `--check`。
- 每个阶段一个文件只由一个代理修改；主代理统一管理公共契约和集成。不要自动推送、不要自动刷机。
- 当前分支：`v2...origin/v2 [ahead 4]`。接手时的 20 个已跟踪文件修改和 3 个未跟踪文件均保留；现有 31 个已跟踪文件修改和 7 个未跟踪文件，未暂存、未提交。`git diff` 不包含新增 ADR、天气样例三文件、`inkapp_json.{h,cpp}` 和 `test_inkapp_json/test_main.cpp`。
