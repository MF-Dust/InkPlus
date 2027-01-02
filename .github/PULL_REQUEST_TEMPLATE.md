## 改动说明

<!-- 简述本次 PR 解决的问题、核心改动与非显而易见的权衡 -->

- 关联 Issue / ADR：

## 提交规范检查

- 提交标题遵循 `<type>(<scope>): <中文摘要>`（不超过 72 字符，无句末标点）
- 未手工编辑生成文件（如 `firmware/src/net/web_ui_html.h`、`*_generated.*`）

## 验证结果

请按实际改动勾选并注明结果（`PASS` / `FAIL` / `NOT RUN` / `PENDING HARDWARE VALIDATION`）：

- [ ] Schema / i18n：`python tools/gen_schema.py --check` / `python tools/gen_i18n.py --check`
- [ ] 原生单测：`cd firmware && python -m platformio test -e native_test`
- [ ] 双视口模拟器：`python tools/check_sim.py firmware/.pio/build/native_sim/program`
- [ ] 目标构建与预算：`python tools/check_budget.py esp8266 esp8266_net --check --top 10`
- [ ] Web 控制台：`cd web && npm run typecheck && npm test && npm run build:fw` 及 `node tools/check_web.mjs`
- [ ] INKAPP / 驱动 / 工具链相关测试

## 资源变化与实机状态

- BIN / 静态 RAM 变化（如有）：
- 实机验收状态与待验项（如有）：
