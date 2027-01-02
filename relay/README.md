# InkSlip RSS 中继（Cloudflare Workers）

推荐使用独立仓库 [InkRelay](https://github.com/MF-Dust/InkRelay) 的 Rust/Wasm Worker。RSS 是第一个业务模块。设备端仍使用 A7RSS2，先取目录，点开某篇时才按 ID 取正文。订阅列表只保存在设备上。旧 A7RSS1 中继和旧整包缓存仍可在新固件上使用。请先升级设备再换中继，旧固件无法读取 A7RSS2。

## InkRelay 接入

1. 按 [InkRelay 构建和 Dashboard 配置说明](https://github.com/MF-Dust/InkRelay#readme) 准备同一版本的 `worker.js` 与 `inkrelay.wasm`。两者都是 Worker 代码模块，不能只粘贴 JS 或把 Wasm 当作静态资源。这里的 `wrangler.toml` 只属于下方旧实现。
2. 在 Cloudflare Dashboard 为目标 Worker 设置专用 Secret `RSS_KEY`，按需设置文本变量 `RSS_ARTICLE_HOSTS`。检查域名、路由和日志设置，不记录完整请求 URL。设备使用可信网络中的 HTTP 80 入口，不要为此关闭其他站点的 HTTPS。
3. 在设备的“设置 -> RSS”中填写 `http://relay.example.org/rss`（替换域名）及同一密钥。也支持 `/`。从旧 Worker 迁移时若原路径不同，请修改设备地址并重填密钥，或在网关内部重写路径，不要返回重定向。不要填面向 Bearer 客户端的 `/v1/rss`。
4. 核验 HTTP 200、准确的 Content-Length、无压缩和分块，再测试更新目录、按 ID 打开和离线重读。InkRelay 不沿用旧版 90 秒上游缓存提示。参见 [InkRelay 互操作规范](https://github.com/MF-Dust/InkRelay/blob/main/PROTOCOL.md)。

## 旧版单文件 Worker（协议参考）

[worker.mjs](worker.mjs) 是独立的 JS 参考实现，不是 InkRelay 的入口，也不需要与 Rust Worker 一起部署。以下部署步骤和上游缓存行为只适用于本目录的旧版。

### 旧版部署

1. 在 Cloudflare Workers 创建一个 Worker，在编辑器里用 [worker.mjs](worker.mjs) 替换示例模块。也可在本目录使用已有的 Wrangler 和 [wrangler.toml](wrangler.toml) 部署。
2. 在 Worker 设置中添加专用密钥 `RSS_KEY`，保存并部署。无需在 Worker 上登记订阅源。未配置密钥时请求会返回 403。请关闭会记录完整请求 URL 的日志，避免把密钥提交到仓库或复制到命令行。
3. 为中继绑定[专用域名](https://developers.cloudflare.com/workers/configuration/routing/custom-domains/)。设备只支持 HTTP 80，须直接得到 200。若域名启用了 [Always Use HTTPS](https://developers.cloudflare.com/ssl/edge-certificates/additional-options/always-use-https/) 或返回验证页，请换用能直接响应的独立入口或可信局域网中的反向代理，保留其他站点的 HTTPS 保护。
4. 在设备进入传书并配对。到“设置 -> 网络与校时”选择 Wi-Fi，再到“设置 -> RSS”填写中继地址、专用密钥和订阅源。示例中继地址为 `http://relay.example.invalid/rss`，请替换成实际地址。无需填写查询参数。保存后退出传书，从“文件 -> RSS 阅读”打开。

| 名称 | 类型 | 内容 |
| --- | --- | --- |
| `RSS_KEY` | 必填，Secret | 与网页填写的中继密钥相同，1 到 64 个英文字母、数字、下划线或连字符。使用独立的随机值 |
| `RSS_ARTICLE_HOSTS` | 可选，文本 | 允许跳转或提取正文的其他可信主机名，空白分隔，使用小写，不带协议、端口或路径。源自身的主机默认允许 |

持有中继密钥的客户端可以自行指定公开订阅地址。设备至中继的 HTTP 请求含明文密钥及订阅地址。只在可信网络上使用。不要填写私人源、登录凭据或带访问令牌的链接。公网部署时优先通过可信网关转为 HTTPS。中继不会把设备请求头或密钥转发给内容站点。

### 旧版行为

- 中继读取公开的 UTF-8 RSS 或 Atom。目录最多 20 项，只有标题、日期和 ID。上游 XML 自带的正文仍可能随源传给 Worker，目录请求不会额外打开文章网页。对公开内容请求设置 90 秒边缘缓存提示。缓存未命中时会重新读取源。
- 打开文章时按 ID 查找，优先采用 `content:encoded` 或 Atom `content`，否则只请求选中的原文链接。依次尝试提取静态 HTML 的 `article`、`main` 和 `body`。没有可用链接或正文时可显示源中提供的描述或摘要。仅有摘要、动态渲染或付费内容的站点无法保证取得全文。
- 每次请求总超时 15 秒。上游 XML 或单个网页限 1 MiB，最多跟随 3 次允许的跳转。只接受使用 HTTP(S) 默认端口的公开域名。拒绝直接使用 IP 地址、单段主机名和常见本地域名。超长文章会被拒绝，以免把截断内容当成完整文章。
- 400 请检查订阅地址格式和长度。403 请核对密钥、域名、端口和跨域跳转设置。404 表示该 ID 已离开当前目录，请在设备更新订阅。413 表示输入或文章过大。502 表示上游不可用、超时、格式不支持或没有可用内容。设备保留此前成功发布的缓存。

## A7RSS2 格式

设备以 GET 请求中继路径，查询参数 `k` 为专用密钥，`u` 为百分号编码后的订阅 URL。省略 `id` 时返回目录，加上 `id` 时只返回一篇。响应是固定长度的二进制数据，禁用转换，使用 [Uint8Array 响应](https://developers.cloudflare.com/workers/runtime-apis/response/) 让运行时确定长度。不得返回压缩、分块、重定向或 HTML 验证页。

- 首行 80 字节。前 16 字节为 `A7RSS2 NN LLLLLL`，NN 表示两位十进制条数，LLLLLL 表示六位十进制总字节数，含头部和全部换行。后续补空格，第 80 字节为 LF。
- 每条索引占 80 字节，依次为 12 字节 ID、空格、5 字节日期、空格、60 字节 UTF-8 标题及 LF。标题只在完整字符边界截短，用空格补齐。日期用 UTC 月日。ID 由源、文章元数据及源内内容生成，为 12 个英文字母、数字、下划线或连字符。同名或换序不影响查找。
- 目录有 1 到 20 行索引，末尾无正文，最大 1,680 字节。单篇包只有一行索引，ID 必须与请求一致。第 160 字节偏移处开始为非空 UTF-8 正文，整包上限 60,000 字节。
- 每个源在设备上最多保留两个单篇缓存，命中可离线阅读。设备的“更新订阅”只更新目录。已不在目录中的文章不能通过旧缓存入口打开。

## 验证

在 InkSlip 仓库根目录运行 `node --test relay/worker.test.mjs` 和 `python tools/test_drivers.py`。测试使用本地样本。实际部署后用一个公开的两篇文章源验证目录应为 240 字节。打开第一篇时仅取对应正文，返回再开同一篇应可离线阅读。测试断网后重新联网，确认失败不会覆盖已缓存文章。检查请求次数和响应大小时请隐藏查询参数。
