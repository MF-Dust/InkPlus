# ADR-0040：将 12px 标准 CJK 字库直接嵌入固件 ROM

- **状态**：accepted（修订 [ADR-0002](0002-external-full-cjk-font.md) 的内嵌字库容量上限）
- **日期**：2027-01-01

## 背景

[ADR-0002](0002-external-full-cjk-font.md) 原定只在固件 ROM 中内嵌 ~14 KB 应急 UI 字库，完整中文字库独立存放于 `/usr/fonts/fusion12.rfnt`。在实际使用与无外置资源刷机场景中：

1. 普通固件升级不携带 LittleFS 资源镜像，未刷入 `/usr/fonts/fusion12.rfnt` 时无法直接阅读中文 TXT。
2. `fusion-pixel 12px` 在 `GB2312` 与 `tools/full_font_extra.txt` 中缺失 214 个字符，导致部分常用字与符号显示为方框。
3. 现有 `EmergencyFont` 的 11×11 紧密位流格式压缩效率极高，且数据全部驻留 `INKSLIP_PROGMEM`，零静态 RAM 开销。

## 决策

- 将 `tools/gen_builtin_fonts.py` 默认生成的 `firmware/lib/gfx/emergency_font_data.inc` 扩展为完整 `standard` 12px 字集：**GB2312 + `tools/full_font_extra.txt` + ASCII + 固件 UI 文案，共 9,048 字形（0 缺字）**。
- 以 `fusion-pixel 12px` 点阵字形打底，缺失的 214 字由本机 `SarasaGothicSC-Regular.ttf`（`mono` 模式 + 12×12 盒裁剪）自动补齐；无需将 23 MB 原始 TTF 加入仓库。
- 保留 `--emergency-charset minimal` 选项供空间受限场景退回旧的仅 UI 精简模式（~10 KB）。
- 仅在 `tools/check_budget.py` 中上调四目标 `max_flash_bytes` 以容纳新增的 ~135 KB ROM 字库，**静态 RAM 阈值严格保持不变**：
  - `esp8266`: `678,900 -> 825,000 B`（≤ 79.0% of 1,044,464 B）
  - `esp32` / `esp32c3` / `esp32s3`: `1,055,130 -> 1,205,000 B`（≤ 79.9% of 1,507,328 B）

## 影响

- **体积实测**：ROM 字库共 `148,229 B`（`144.8 KB`），较原 `10.2 KB` 净增 `+134.8 KB Flash`，**`0 B` 静态 RAM 增长**。
- **兼容性**：无需改动 `EmergencyFont` 解码器或 LittleFS 分区表；外置字库（`/usr/fonts/fusion12.rfnt` 或任意 14–24 px `.rfnt`）仍保持更高优先级。
- **校验约束**：`test_emergency_font_budget_and_glyphs()` 校验 `glyphCount() >= 9000`、`storageBytes() < 163840`，以及 `墨/笺` 与更纱补字 `✓/✗/€/㑇` 可直接加载。
