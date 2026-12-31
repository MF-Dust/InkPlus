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

## 影响

LTO 增加链接耗时，可能改变内联、栈使用和符号可见性。更新工具链或引入需要其他格式说明符的库时，须复核链接图、实际 BIN 和静态 RAM，并在适配的板卡上验证启动、室内读数、存储容量、AP 门户和传书期间的堆栈余量。
