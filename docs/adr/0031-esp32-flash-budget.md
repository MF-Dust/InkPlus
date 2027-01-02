---
status: accepted
---

# ESP32 系列的链接选项与数值格式化

[ADR-0031](README.md) | [Arduino Core](0005-unified-arduino-core-hal.md) | [资源预算](0013-resource-budget-and-telemetry.md)

> [ADR-0036](0036-rss-reading.md) 将 LTO 扩至 ESP32 并补充 ESP32-C3 的代码体积选项。

## 背景

同一工具链构建 `981c26a` 时，ESP32、ESP32-C3 和 ESP32-S3 的 BIN 均已超过 1,055,130 B。预算覆盖整个镜像，PlatformIO 汇总的程序段大小可能低于 BIN 大小。保留现有 OTA 分区、预算和功能。

## 决策

- 三个 ESP32 目标统一以 `-fno-exceptions` 编译源文件。继续使用显式错误返回和 `std::nothrow`，预编译 SDK 保持原样。
- 在 Arduino 的 `nosys.specs` 之后通过链接选项加载工具链自带的 `nano.specs`。此配置下不能依赖 `printf` 系列输出浮点数。温度、湿度和容量按所需精度取整，再用整数和字符串格式化。原生测试使用主机 libc，需单独检查目标产物及设备显示。
- 仅 ESP32-C3 移除 Arduino 的 `-fno-lto` 并启用 `-flto`。该目标在前两项调整后仍超出预算，跨编译单元优化可消除重复代码。ESP8266 和原生环境保留各自的工具链设置。

## ESP32-S3 补充验证

后续同源构建中，ESP32-S3 启用 LTO 后的 BIN 从 1,013,696 B 降至 986,912 B。此对照只改变链接优化选项。三个 ESP32 目标统一在 `esp32_common` 中移除 `-fno-lto` 并启用 `-flto`。C3 保留专用的寄存器保存、内联和链接分区选项。ESP8266 与原生目标沿用各自的构建配置。

## ESP8266 的定点文本格式化

ESP8266 和 A7 模拟固件沿用同一套整数格式化代码。Arduino 构建脚本默认用 `-u` 强制链接 `_printf_float` 和 `_scanf_float`，去掉这两组参数后，同源 ESP8266 镜像从 714,736 B 降到 697,472 B，静态 RAM 从 53,100 B 降到 53,000 B。保留浮点运算、传感器换算、SDK 和原有链接布局。不得依赖浮点格式说明符输出或读取小数，新增依赖时也应检查这一点。固件使用整数拆分温湿度、电压和存储容量的小数位，主机测试仍使用完整 libc。

## ESP8266 的局部链接优化

在 ESP8266 和 A7 上只为项目的 C++ 库与平台实现启用 LTO。Arduino Core、SDK 和第三方库保留原编译方式。单独编译 `main.cpp`，避免把传书、绘制等多个阶段的局部变量并入主循环栈帧。全项目试编译时 `loop` 栈帧由 240 B 增至 704 B，`setup` 由 240 B 增至 848 B。保留默认的 lwIP 网络配置，包括 IP 分片和重组。

使用带机器码的 LTO 对象，便于工具链为静态库建立索引。链接时将 LTO 合并成一个分区，长调用松弛优先减小代码体积。Arduino Core 3.1.2 按对象后缀选择 Flash 代码，仅在构建目录的链接脚本中给 `*.ltrans*.o` 增加和 `*.cc.o` 相同的规则，并显式将 `ESP8266SdFat/src/common/upcase.cpp` 的两个 `.rodata` 输入段放进 `.irom0.text`。保留 IRAM、启动向量、CRC、分区及 SDK 文件原样。工具链布局变化时应停止构建并重新核对。

Xtensa GCC 10.3 在 LTO 内部化内联常量时会将约 1.5 KB 的 API 字符串放回 DRAM。由 Schema 生成器标注这些字符串，在 `progmem.h` 内保留外部可见性。校验 ELF 时检查路径、错误码和 JSON 键在 Flash，`gRuntime` 和 `gFb` 在 `.bss`。同时验证真实镜像启动、传书和阅读的栈余量。

## 按板型选择驱动与文件名转换

ESP8266 和 A7 的 ESP8266SdFat `upcase.cpp` 在 DRAM 中保留了 300 B 与 212 B 两张只读表。只对这个对象启用 Xtensa `-mforce-l32`，在同一构建步骤把两张表移入 Flash。不能单改链接地址：原来的 8/16 位加载不能直接读取映射 Flash。不修改框架源文件、Unicode 映射或 SD 访问策略。更新工具链或 SdFat 时，须复核 ELF 中两表的位置、内容及 `toUpcase` 的字加载，并验证非 ASCII 文件名。

通用 ESP32、C3、S3 仅有 Wi-Fi，未分配面板、SD、RTC 或 SHT30 引脚。按板型能力编译 SPI 与 Wire 的引用，避免全局构造器保留未使用的驱动。仅使用 LittleFS 的板型使用 UTF-8 文件名，不链接 FAT 短文件名回退表。增加 SD 能力时必须同时恢复该表，构建时检查两者一致。ESP8266、A7 和原生环境保留完整的 GB2312 卷标、短文件名和旧路径回退。

在 ESP32 的已有 HAL 内按 [ADR-0005](0005-unified-arduino-core-hal.md) 直接使用 SDK 的顺序 OTA 与 SNTP 接口。升级分片按顺序写入非运行分区，按需擦除，每次更新只持有一个句柄。失败或中断释放句柄，只有 SDK 校验成功才可选择新启动分区。这样无需引入 Arduino Update 的升级指示灯、C3 的 RMT 驱动及额外扇区缓冲。校时仅在 STA 已连接后启动，直接取 UTC，避免修改进程时区。ESP8266 的 OTA 仍关闭。

## 影响

LTO 增加链接耗时，可能改变内联、栈使用和符号可见性。更新工具链或引入需要其他格式说明符的库时，须复核链接图、实际 BIN 和静态 RAM，并在适配的板卡上验证启动、室内读数、存储容量、AP 门户和传书期间的堆栈余量。
