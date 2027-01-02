# TransferMode 与 HTTP API v2

[项目首页](../README.md) | [设备使用](user-guide.md) | [开发与验证](development.md) | [实机验证](hardware-validation.md)

接口与配置契约以 [api.json](../schema/api.json) 和 [config.json](../schema/config.json) 为单一真源。固件在 [transfer_server.cpp](../firmware/src/net/transfer_server.cpp)（及分模块路由 `transfer_routes_{config,fs,media}.cpp`）中注册了 **34 条 API 路由**与内嵌离线 Web 控制台（`GET /`）。AP / STA 传输峰值、断线恢复与 OTA 仍为 `PENDING HARDWARE VALIDATION`（见 [HW-10 至 HW-12](hardware-validation.md)）；`native_sim` 不监听端口。

## 连接、配对与请求约定

1. **进入传书**：首页打开“传书”。若 `wifiAutoConnectEnabled` 开启且已选定 `wifiSsid`，先尝试连接 STA（约 15 秒超时后回退 AP）；否则直接启动 AP。
2. **接入与门户**：AP 下短按可切换入网与地址二维码，并启用强制门户自动弹出 Pairing PIN 认证页（未弹出时手动访问屏幕显示的 `http://` 地址；`/api` 不重定向）。仅在可信局域网使用明文 HTTP。
3. **认证头与串行**：
   - 除 `POST /api/auth` 外，所有 `/api/*` 请求必须携带 `X-Reader-Token`。
   - 所有非 `GET` 请求（含 `/api/auth`）必须携带 `X-Reader: 1`。
   - 请求须串行发送；JSON 请求带 `Content-Type: application/json`，JSON 响应带 `Cache-Control: no-store`。
4. **凭据边界**：Pairing PIN（6 位数字，去掉显示空格、**保留前导零**）仅用于换取会话 AuthToken；退出传书后令牌失效，重新配对会顶替旧令牌。切勿在日志或截图中暴露 PIN、令牌或热点凭据。

### PowerShell 7 示例

```powershell
# 配对并列出内部书籍
$base = (Read-Host '设备地址，含 http://').TrimEnd('/')
$pin  = (Read-Host '六位配对码' -MaskInput) -replace ' ', ''
$auth = Invoke-RestMethod -Method Post -Uri "$base/api/auth" -Headers @{'X-Reader'='1'} `
  -ContentType 'application/json' -Body (@{pin=$pin} | ConvertTo-Json -Compress) -ErrorAction Stop
$headers = @{'X-Reader-Token'=$auth.token; 'X-Reader'='1'}
Invoke-RestMethod -Uri "$base/api/system" -Headers $headers
Invoke-RestMethod -Uri "$base/api/fs?path=%2Fbooks" -Headers $headers

# 上传并回读校验（内部 LittleFS 直接覆写目标，请先备份或使用新文件名）
$book = Get-Item -LiteralPath (Read-Host '本地 TXT 路径') -ErrorAction Stop
$path = [uri]::EscapeDataString('/books/demo.txt')
Invoke-RestMethod -Method Post -Uri "$base/api/fs/upload?path=$path" -Headers $headers -Form @{file=$book} -ErrorAction Stop
Invoke-RestMethod -Uri "$base/api/fs/file?path=$path" -Headers $headers -OutFile ./demo-readback.txt -ErrorAction Stop
(Get-FileHash -LiteralPath $book.FullName).Hash -eq (Get-FileHash -LiteralPath ./demo-readback.txt).Hash
```

## 路由速查

查询参数路径需按 UTF-8 URL 编码，JSON 内直接写绝对路径。写入成功一般返回 `{"ok":true}`；排队命令（保存配置、清缓存、重启、休眠）返回成功仅表示已入队。

### 配对、系统、配置与 Wi-Fi

| 方法与路径 | 说明与请求体上限 |
| --- | --- |
| `POST /api/auth` | `{"pin":"012345"}`（<= 64 B），返回 `{"token":"…"}` |
| `GET /api/system` | 设备能力、网络、时钟、电池、堆、运行时间及可选 `partitions` 数组（`mounted` 项含总/余容量；`sdMounted` 表示至少一分区可用） |
| `POST /api/system/time` | `{"utcSeconds":1767225600}`（<= 64 B），传 UTC Unix 秒（2020–2099），勿传毫秒或本地偏移 |
| `GET /api/system/screen` | 当前帧缓冲 PBM P4 快照（1=黑、0=白，可能含屏幕配对信息） |
| `POST /api/system/action` | `{"action":"exitTransfer"|"sleep"|"reboot"|"storageClear"}`（<= 96 B） |
| `POST /api/system/cache/clear` | 清理 `/var/cache/idx` 分页缓存，保留 BookState |
| `GET /api/config` | 返回全部 `public` 配置字段 |
| `PATCH /api/config` | 局部更新配置（<= 512 B），仅接受 Schema v5 字段名与小写枚举值 |
| `POST /api/config/reset` | 重置设置，保留语言、Wi-Fi 历史与当前选择、最近书籍记录 |
| `GET /api/wifi/scan` | 扫描周边网络，最多返回 12 项 |
| `GET /api/wifi/networks` | 按页读取并流式返回全部已保存 Wi-Fi，仅含 `ssid` 与 `active`。返回 `maxNetworks: 0` 表示容量取决于可用存储 |
| `PUT /api/wifi/active` | `{"ssid":"HomeNet"}`，切换当前 STA 目标网络 |
| `DELETE /api/wifi/networks?ssid=…` | 忘记已保存网络；若为当前网络则同步清空 `wifiSsid` 与密码 |

### 文件、书籍与字库

仅开放 `/books`、`/fonts` 与已挂载的 `/mnt/mmcblk0pN` 及其子路径；`/` 仅可列虚拟入口，`/mnt` 与 `/etc`、`/usr`、`/var` 禁止通用访问，旧路径 `/mnt/sd` 已失效。拒绝 `..`、反斜杠、控制字符和跨分区移动（409）。

完整路径含挂载点最多 239 个 UTF-8 字节。Web 上传内部文件时，ESP8266 文件名上限为 31 字节，ESP32 系列为 63 字节。激活字库时路径最多 95 字节。目录和字库列表各自最多返回 48 项，共用的名称缓冲为 3,840 B，含每项结尾零。达到任一上限即停止，无分页。

MicroSD 上传保留已有的同名 `.part` 和 `.old`，按需尝试 `.1.part` / `.1.old` 和 `.2.part` / `.2.old`。三组名称均有冲突时上传失败。确认原件和备份内容后再处理遗留文件。

| 方法与路径 | 说明与限制 |
| --- | --- |
| `GET /api/fs?path=…` | 列目录，最多返回 48 项 |
| `GET /api/fs/file?path=…` | 下载二进制文件 |
| `POST /api/fs/upload?path=…` | `multipart/form-data` 上传；MicroSD 覆写需同时容纳新旧副本 |
| `POST /api/fs/mkdir?path=…` | 创建目录 |
| `POST /api/fs/move` | `{"from":"…","to":"…"}`（<= 512 B），同挂载点内移动或改名，成功后同步更新书籍和字库路径引用 |
| `DELETE /api/fs?path=…` | 删除文件或空目录，成功后清理关联进度、书签、索引及配置引用。传入 `soft=1` 返回 400 |
| `GET /api/books/state?path=…` | 读取书籍字节偏移、编码偏好与书签 |
| `DELETE /api/books/state?path=…` | 删除书籍进度与关联索引（建议在原书可读时调用） |
| `GET /api/fonts` | 返回 `activePath`、`activeUiPath`（空值表示系统默认：界面使用 `/usr/fonts/fusion12.rfnt`，正文按字号在 `/usr/fonts/sarasa16.rfnt`（`>= 16 px`）与 `/usr/fonts/fusion12.rfnt`（`<= 14 px`）间择优并互相回退）及可用字库列表（最多 48 项） |
| `PUT /api/fonts/active` | `{"path":"…","target":"reading"|"ui"}`（<= 220 B，`target` 默认 `reading`），校验后激活 |
| `POST /api/fonts/system` | 离线安装系统字库（无请求体）：优先从已挂载分区的 `/fonts/fusion12.rfnt`，其次内部 `/fonts/fusion12.rfnt` 复制校验并原子发布到 `/usr/fonts/fusion12.rfnt` |

### RSS 订阅

| 路由 | 请求与返回 |
| --- | --- |
| `GET /api/rss` | 返回 `relay` 和 `feeds` 两个字符串。无记录时均为空。永不返回 `key` |
| `PUT /api/rss` | 传入 `relay`、`feeds` 与可选的只写 `key`，最多 2,304 B。通过校验后整体保存，成功返回 `OkResponse` |

`feeds` 为 `名称|URL|名称|URL`，最多八对，名称最多 30 个 UTF-8 字节，公开 HTTP(S) 地址最多 192 个 ASCII 字符。两个字段均不得含竖线。Web 文本模式也可只填网址，提交前自动补全名称。中继为最多 127 字节的 HTTP 地址，使用默认端口，不含查询串、片段或用户信息。密钥最多 64 个英文字母、数字、下划线或连字符。省略或留空只在中继地址相同时保留原密钥。清空所有字段取消订阅。未知字段、重复键、格式错误返回 400。接口遵循全局配对和写请求头要求，专用记录独立于通用配置重置。

设备进入 RSS 后通过已选 Wi-Fi 在后台更新第一个源。每个源在本次访问中自动尝试一次，支持手动更新。设备与中继之间的 GET 保留 `k` 和 `u` 查询参数，按需获取单篇时增加 `id`。InkRelay 的 `/rss` 和 `/` 返回 A7RSS2 目录或单篇。旧中继仍可返回 A7RSS1 整包。要求 HTTP 200、未压缩，支持 Content-Length 或连接关闭定界。拒绝分块传输、重定向、空目录和错误的文章 ID。限可信网络，勿记录请求 URL。详见[中继说明](../relay/README.md)与 [ADR-0042](adr/0042-rss-on-demand.md)。

[InkRelay 的 `/v1/capabilities` 和 `/v1/rss`](https://github.com/MF-Dust/InkRelay/blob/main/PROTOCOL.md) 是中继为其他客户端提供的 Bearer 接口，不是设备 Web 控制台的 `/api/rss`。固件不调用这些接口，也不向中继发送配对凭据。

### 天气、待机与 OTA

| 方法与路径 | 说明与限制 |
| --- | --- |
| `PUT /api/weather` | 推送天气（<= 900 B），温度为 0.1 °C 整数（`tempTenths`），`days` 最多 3 天，可省略 `updatedUtcSec`；可选 `windScale`（0–17）与 `days[].popPct`（0–100），未知时不传即可（快照 v3 见 ADR-0030） |
| `GET /api/standby/memo` | 读取 MemoSlip（`title`、`body`、`qrPayload`） |
| `PUT /api/standby/memo` | 整条写入（<= 420 B），三字段上限分别为 39 / 239 / 95 UTF-8 字节 |
| `PUT /api/standby/wallpaper` | multipart 上传裸 1-bit 帧数据（上限 32,768 B；296×128 需精确 4,736 B，400×300 需 15,000 B，无 PBM 头） |
| `DELETE /api/standby/wallpaper` | 删除壁纸 |
| `POST /api/ota` | 固件上传；ESP8266 返回不支持（请走串口升级），ESP32 有适配代码但尚未实机验收 |

## 配置 Schema v5 速查

未知键、旧键名、内部字段（`lastBookPath`/`lastBookOffset`/`lastApp`）或非法值均会导致 `PATCH /api/config` 失败；`wifiPassword` 只写不回显。切换 SSID 且省略密码时复用目标网络已保存的密码，新网络默认为开放网络。设备端和网页使用同一选择。当前传书会话会保持连接，切换网络后退出传书再发起联网请求。完整范围与默认值见 [schema/config.json](../schema/config.json) 与 [ADR-0027](adr/0027-config-naming-settings-ia.md)。

| 分组 | 字段与主要取值 |
| --- | --- |
| 阅读与排版 | `readingFontSizePx`（12/14/16/18/20/24）、`readingLayout`（`standard`/`compact`/`comfort`/`large`）、`readingOrientation`（`landscape`/`portrait`）、`readingFontPath`、`uiFontPath`、`kinsokuEnabled`、`asciiWordWrapEnabled`、`readerStatusBarEnabled`、`autoTurnIntervalSeconds`（0 或 10–120 步进 5） |
| 显示与状态栏 | `fullCleanIntervalPages`（1–100）、`invertDisplayEnabled`、`batteryDisplay`（`icon_percent`/`icon`/`percent`/`voltage`）、`systemBar{Clock,Sd,Network,Battery}Enabled` |
| 时间与时钟 | `timeRegion`（`fixed`/`shanghai`/`berlin`）、`utcOffsetMinutes`、`clock12HourEnabled`、`clockMinimalEnabled`、`clockFullCleanMinutes`（1–120）、`autoTimeSyncEnabled`、`ntpServer` |
| 电源与待机 | `standbyMode`（`progress_card`/`freeze_page`/`memo_slip`/`wallpaper`）、`autoSleepMinutes`（0–120）、`lowPowerIdleEnabled` |
| 系统、存储与网络 | `startupScreen`（`launcher`/`reader`/`last`）、`quickHoldAction`（`sleep`/`transfer`/`full_clean`）、`rtcChip`（`bl8025t`/`rx8025t`）、`rightKeyPin`（`auto`/`gpio3`/`gpio5`）、`batteryCalibrationMv`（-500..+500）、`sdEnabled`、`sdMaxFrequency`（`4mhz`/`1mhz`/`400khz`）、`fileManagerMode`（`simple`/`directory`）、`showSystemFilesEnabled`、`locale`（`zh-CN`/`en`）、`wifiSsid`、`wifiPassword`、`wifiAutoConnectEnabled` |

## 错误码处理

| HTTP 状态 | 常见原因与建议 |
| --- | --- |
| `400` | 字段名、类型、长度、路径格式或参数非法 |
| `401` / `429` | PIN 或 Token 无效；含 `retryAfterMs` 时等待退避，连续错输会延长退避并可能重置 PIN |
| `403` | 缺少 `X-Reader: 1` 或访问受限路径 |
| `404` / `409` | 路径不存在、SD 未挂载或跨挂载点移动 |
| `500` / `501` | 存储满/介质故障/平台不支持；MicroSD 覆写中断后请核对原文件、`.old` 与 `.part` |

核心策略与编解码见 [request_policy.h](../firmware/lib/services/request_policy.h)、[auth_service.h](../firmware/lib/services/auth_service.h)、[api_codecs.h](../firmware/lib/services/api_codecs.h) 及 [test_net_core](../firmware/test/test_net_core/test_main.cpp)。
