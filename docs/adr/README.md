# 架构决策索引

[项目首页](../../README.md) | [架构蓝图](../architecture-v2.md) | [术语表](../../GLOSSARY.md)

ADR 保存决策背景、备选方案和影响。`status: accepted` 表示方案已采纳，交付情况见[阶段与验收](../architecture-v2.md#阶段与验收)，板上结果见[实机验证](../hardware-validation.md)。修订旧决策时保留原编号，在新旧记录中相互引用，并更新本表和蓝图。

| 编号 | 主题 | 决策 | 关键影响 |
| --- | --- | --- | --- |
| 0001 | 平台 | [双轨零堆核心与能力分层](0001-dual-track-zero-heap-core.md) | 限定纯 C++17 核心和基线能力 |
| 0002 | 字库 | [外置完整中文字库](0002-external-full-cjk-font.md) | 区分内嵌应急字库与独立资源，交付见 0018 |
| 0003 | 显示 | [自研 MIT 面板驱动](0003-in-house-mit-panel-drivers.md) | 将控制器时序和坐标映射收在驱动内 |
| 0004 | 运行时 | [静态 Screen 栈与事件、命令](0004-screen-stack-and-command-runtime.md) | 统一模拟器和设备的导航入口，生命周期见 0014 |
| 0005 | 平台 | [PlatformIO 与 Arduino Core](0005-unified-arduino-core-hal.md) | 复用跨芯片硬件抽象层 |
| 0006 | 显示 | [单帧 Canvas 与视口](0006-single-frame-viewport-canvas.md) | 按板型分配一份帧缓冲 |
| 0007 | 契约 | [Schema 与 REST API](0007-single-source-schema-codegen.md) | 由同一份定义生成 C++ 和 TypeScript 绑定 |
| 0008 | 显示 | [图层合成与 OverlaySlot](0008-zero-buffer-zorder-compositor.md) | 按脏区合成，异步完成见 0016 |
| 0009 | 存储 | [VFS 与目录规范](0009-linux-fhs-vfs-layout.md) | 隔离用户区和系统目录，约束 MicroSD 写入 |
| 0010 | 输入 | [语义输入和应用注册表](0010-evdev-input-and-app-registry.md) | 分离物理按键、Action 和应用能力 |
| 0011 | 阅读 | [Document 与内存约束](0011-document-seam-and-memory-invariants.md) | 隔离格式、限制栈和静态缓冲 |
| 0012 | 运行时 | [互斥 WorkArena](0012-mode-scoped-work-arena.md) | 阅读、文件与传书共享存储 |
| 0013 | 资源 | [资源预算与遥测](0013-resource-budget-and-telemetry.md) | 区分构建预算与运行时水位 |
| 0014 | 运行时 | [Screen 生命周期与世代校验](0014-screen-lifecycle-and-arena-ownership.md) | 细化 0004 和 0012，明确挂起、恢复与释放顺序 |
| 0015 | 恢复 | [零堆错误处理](0015-zero-heap-error-and-fault-recovery.md) | 约定命令溢出、刷屏和存储故障的处理 |
| 0016 | 调度 | [协作任务与刷新完成](0016-cooperative-bounded-tasks.md) | 分片执行并保护面板占用中的帧缓冲 |
| 0017 | 阅读 | [书籍身份和分页缓存](0017-book-identity-and-cache-invalidation.md) | 保留 v3 的设计依据，采样与格式由 0021 修订 |
| 0018 | 字库 | [资源交付与离线恢复](0018-resource-delivery-and-offline-recovery.md) | 验证资源后激活，保留应急路径 |
| 0019 | 电源 | [深睡与诊断](0019-power-state-machine-and-diagnostics.md) | 保存进度、处理收尾失败，唤醒从持久状态重建 |
| 0020 | 部署 | [ESP8266 4m2m 布局](0020-esp8266-flash-and-recovery.md) | 区分程序升级、资源安装与整片恢复 |
| 0021 | 阅读 | [书籍中段采样](0021-book-middle-sample.md) | 修订 0017，BookState 和 PageIndex 改用 v4 |
| 0022 | 交互 | [墨水屏视觉与双键操作](0022-eink-ui-design-system-and-interaction.md) | 统一阅读状态栏、菜单与双视口布局 |
| 0023 | 运行时 | [桌面时钟与上次功能恢复](0023-clock-and-resume.md) | 约束校时、恢复入口与跳页资源 |
| 0024 | 字库 | [分离 UI 字库与阅读字库](0024-ui-and-reading-font-split.md) | 常驻轻量界面字库缓存，双流上限与独立分页身份 |
| 0025 | 字库 | [UI 字库默认使用系统外置字库](0025-default-ui-external-font.md) | 修订 0024，空界面路径先尝试 `/usr/fonts/fusion12.rfnt`，失败回退 Emergency Font |
| 0026 | 传书 | [AP 模式强制门户认证](0026-ap-captive-portal.md) | 仅 AP 会话启用通配 DNS 和探测重定向，复用 Pairing PIN 认证页，API 路径保持不变 |
| 0027 | 配置 | [配置命名规范、Schema v5 迁移与设置信息架构](0027-config-naming-settings-ia.md) | 统一字段与枚举命名，规范设备和 Web 设置分组，旧配置自动映射迁移 |
| 0028 | 网络 | [Wi-Fi 网络历史与自动连接](0028-wifi-history.md) | 有界凭据历史、选择/忘记与旧配置迁移 |
| 0029 | 天气 | [硬件天气系统](0029-hardware-weather-system.md) | 纯 HTTP 多源同步、短时 STA 状态机、室内传感与 Web 闭环 |
| 0030 | 天气 | [天气界面 R1 精修与 WeatherSnapshot v3](0030-weather-screen-r1-and-snapshot-v3.md) | 保留左右骨架与小数温度，按能力收起室内底栏，扩展可选风力/降水字段（修订 0029 天气展示） |
| 0031 | 资源 | [ESP32 系列的链接选项与数值格式化](0031-esp32-flash-budget.md) | ESP32 系列使用精简运行库和整数格式化，ESP32-C3 启用 LTO |
| 0032 | 显示 | [A7 兼容的 BMP 待机回退](0032-bmp-standby-fallback.md) | 裸 1-bit 壁纸优先，缺失时流式居中解码内部 BMP |
| 0033 | 显示 | [文件管理器中的基线 JPEG 预览](0033-jpeg-file-preview.md) | 固定解码池、单 MCU 协作任务和 BMP/JPEG 互斥复用 WorkArena |
| 0034 | 时钟 | [桌面时钟的双布局](0034-clock-layouts.md) | 默认与极简布局复用数字字形和 SystemBar，时分排布见 ADR-0041 |
| 0035 | 天气 | [天气页的实况、状态横条与逐日预报](0035-weather-layout.md) | 实况居中，快照时间与同步状态共用横条，下方预报与室内读数并排（修订 0030 的布局） |
| 0036 | RSS | [RSS 订阅、离线阅读与缓存发布](0036-rss-reading.md) | 文件根入口、双键翻页、私有订阅与按源校验的离线缓存 |
| 0037 | 模拟 | [A7 LX106 的本机模拟网络](0037-a7-sim-network.md) | 仅在传书期间开放回环端口，复用固件配对、HTTP 路由和 LittleFS |
| 0038 | 文件 | [最近图片](0038-recent-image.md) | 文件根入口、私有路径记录与离线恢复 |
| 0039 | 网络 | [设备端选择 Wi-Fi 与按需同步](0039-selected-wifi-sync.md) | 时钟、天气与 RSS 使用当前选定的网络 |
| 0040 | 字库 | [将 12px 标准 CJK 字库直接嵌入固件 ROM](0040-rom-embedded-standard-cjk-font.md) | 修订 0002，11×11 位流内嵌 9,048 字（~145 KB PROGMEM、0 B 静态 RAM），补齐 214 缺字 |
| 0041 | 界面 | [墨水屏轻量焦点与分栏](0041-eink-focus.md) | 焦点与内容分离，保持局刷范围和内容对齐，修订 0022、0034、0035 |
| 0042 | RSS | [先取目录，按文章 ID 取正文](0042-rss-on-demand.md) | A7RSS2 目录、单篇请求、离线缓存与旧中继兼容 |
| 0043 | 资源 | [内置字形去重与 ESP8266 常驻内存](0043-rom-font-and-static-ram.md) | 保留字形覆盖与随机访问，减少重复图案和常驻初始化数据 |
| 0044 | 阅读 / RSS | [开机后台 RSS 更新与完整书籍索引](0044-boot-rss-and-full-book-index.md) | 空闲时更新订阅，分片补建全书索引，保存总页数，跨组跟随章节 |
| 0045 | 阅读 | [阅读页复位后的进度恢复](0045-reader-reset-progress.md) | 排版后保存，BookState v5 双副本轮写并兼容读取 v4 |
| 0046 | 文件 | [长路径与文件操作的一致性](0046-long-paths-and-file-mutations.md) | 有界目录切片、传书暂存与删除顺序 |
| 0047 | 运行时 | [有界的 MicroSD 程序](0047-sd-programs.md) | 只读加载、按键驱动与图片预览互斥 |
| 0048 | 运行时 | [INKAPP 2 运行核心与宿主接口](0048-inkapp-host-contract.md) | 有界解释、异步请求和会话隔离 |
| 0049 | 运行时 | [INKAPP 2 前台定时器](0049-inkapp-timer.md) | 单次授权、计时续订和用户限时免休眠 |
| 0050 | 运行时 | [INKAPP 2 只读包资源](0050-inkapp-package-reads.md) | 逐项授权、复用加载路径与换卡撤销 |
| 0051 | 运行时 | [INKAPP 2 集中存档](0051-inkapp-sd-data.md) | 首个 FAT 分区、安装身份核对与双副本发布 |
| 0052 | 运行时 | [INKAPP 2 单来源 GET](0052-inkapp-get.md) | 显式启用联网模拟器、按次授权与传输取消 |
| 0053 | 运行时 | [INKAPP 2.1 回复 JSON](0053-inkapp-json-get.md) | 格式隔离、字面路径及解析池内的标量文本 |
| 0054 | 运行时 | [INKAPP 2.2 分片存档与设备 GET](0054-inkapp-parts-device-get.md) | 按版本暂存、双槽发布、无线电及 TLS 边界 |
| 0055 | 字库 | [更纱黑体整合固件](0055-sarasa-firmware-image.md) | 在原 4m2m 系统资源区交付正文用字库，保留应用预算 |
