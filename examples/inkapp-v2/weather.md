# Weather（INKAPP 2.1 本地 JSON 示例）

纯离线演示：不声明任何 `net.*` 能力或 `origins`，不发起 GET。程序以必需权限 `pkg.read` 先 `fs.stat` 查询包内 `pkg:/weather.json` 的大小，不超过 96 B 时再 `fs.read` 读入，随后在 `done:load` 用 `json.get` 从当前回复的 `$reply.data` 提取 `city`、`days` 数组第 0 项的 `temp` 和 `cond` 三个字段，全程只显示 ASCII 英文。

随附资源 [weather.assets/weather.json](weather.assets/weather.json) 是 82 B 的合成 JSON（上限 96 B）。`temp` 是数字 `23`，`json.get` 输出文本 `"23"`；变量初值不是字节串，无需 `utf8`。

在 `firmware/` 下构建并运行（不需要 libcurl）：

```sh
python -m platformio run -e native_sim
.pio/build/native_sim/program --inkapp ../examples/inkapp-v2/weather.inkapp --inkapp-asset ../examples/inkapp-v2/weather.assets/weather.json --script confirm,next,next,confirm,next,confirm,confirm,next,confirm,wait,wait,wait --out weather.pbm
```

## 预期画面

在文件菜单运行并同意 `pkg.read` 授权后（模拟器需把 `weather.json` 作为 `weather.inkapp` 的包资源一并提供），页面三行依次为：

```text
Weather - Shanghai
Temp: 23 C
Sunny
```

若文件超过 96 B 显示 `Weather - Too long`；文件或读取失败时第一行显示对应的 `$reply.code`；提取路径缺失或 JSON 损坏按 INKAPP 2.1 规则终止会话并报程序错误。

## 支持配置

- 需要 `format` 为 `INKAPP 2.1` 且链接了 `json.get` 的宿主：native、ESP32 系列及 LX106 `*_net` 配置（见 [ADR-0053](../../docs/adr/0053-inkapp-json-get.md)）。标准 ESP8266 构建不含 `json.get`，会在授权前以 `unsupported` 拒绝，不降级。
- 前台宿主回复容量仍为 96 B，因此 `minimum.responseBytes` 设为 96，资源必须保持不超过 96 B（本例 82 B）。`json.get` 只支持在 `done:标签` 中使用，路径为 1 至 10 个字面字符串段，数组下标用无前导零十进制字符串（如 `"0"`）。
- 设备上需把 `weather.inkapp` 与同名资源目录 `weather.assets/` 一起复制到 MicroSD 应用位置；每次启动都需重新授权 `pkg.read`。
