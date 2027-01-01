# 分片存档和在线天气

这两个示例都要授权读取和写入**本程序**的 MicroSD 存档。启动时先核对路径，两个授权页各选一次“下一项、确认”。拒绝任何必需项都应回到列表。不要保存秘密，卡上的完整安装身份和存档都未加密。

## 120 B 笔记：`notes.inkapp`（2.2）

1. 首次运行前三行是 `-`，第四行是 `S:0`。按确认写入示例笔记。第一片为 64 B，第二片使用前一片的 `$reply.size` 作为偏移，写入余下 56 B。两片都写 `data:/a`。
2. 看见 `S:Saved` 才表示末片已经发布并读回。失败显示错误码；若为 `uncertain`，退出后重开核对，不盲目重复写。非末片没有改变卡上的有效存档。
3. 返回列表，再次执行并授权。示例从偏移 0、40、80 各读 40 B，第 2 行跨过上次的写入边界，`five` 应该完整。末行显示 `S:120`。窄屏会省略长行，省略不影响文件。

## 天气缓存：`online-weather.inkapp`（2.1）

程序先读取 `data:/w`。`net.https` 是可选授权。拒绝网络后仍能看到已有天气；确认更新时显示 `Offline`，不发请求。同目录的 `brief.inkapp` 是对应的 2.0 纯文本公告示例。`weather.inkapp` 则只解读同名包里的 JSON，无须联网。

联网示例中的 `https://example.org` 只是占位来源。单元测试在本机注入假回复，不联系这个站点。需要联调时将清单来源、URL 和平台固定来源一起替换成自己控制的短来源，修改程序后视为新安装。天气接口为 `/weather`，示例成功回复：

```json
{"city":"Old","days":[{"temp":18,"cond":"Sun"}]}
```

- 只有 HTTP 200 且三个 `json.get` 都成功后，才把原始回复写入存档；显示 `Saved` 才表示保存成功。仅使用短字段，整个 JSON 不超过 96 B。
- TLS 失败、断线、超时、非 200 都不写存档。格式损坏或字段缺失会按 2.1 的规则结束程序，已提交缓存仍可在下次打开时加载。写失败时本次画面可能显示刚解析的值，应看状态行并重开核对。
- 恢复后再按确认，返回 `{"city":"New","days":[{"temp":-3,"cond":"Snow"}]}`。保存成功后退出、重开并拒绝联网，仍应显示 `New`、`-3 C` 和 `Snow`。

## 离线重现

在 `firmware/` 下执行，不传 `--inkapp-get`，不需要真实凭据：

```sh
python -m platformio test -e native_test -f test_apps -f test_inkapp_parts
python -m platformio run -e native_sim
python ../tools/check_sim.py .pio/build/native_sim/program
```

手工检查两张最终画面（Bash）：

```sh
sim=.pio/build/native_sim/program
apps=../examples/inkapp-v2
open=confirm,next,next,confirm,confirm,confirm,next,confirm,next,confirm
save="$open,wait,wait,wait,wait,confirm$(printf ',wait%.0s' {1..40})"
reopen="$save,back,confirm,confirm,next,confirm,next,confirm$(printf ',wait%.0s' {1..90})"
"$sim" --inkapp "$apps/notes.inkapp" --script "$reopen" --out notes.pbm
"$sim" --inkapp "$apps/online-weather.inkapp" --script "$open,wait,wait,wait,wait,confirm" --out offline.pbm
```

两次打开笔记必须在同一模拟器进程内；关闭进程会丢弃模拟卡。工具检查见仓库根目录 `python tools/test_inkapp_station.py`、`python tools/test_inkapp_http.py`。真实服务的 DNS、证书及无线电资源测量不属于上述模拟结果。

## 部署

在仓库根目录运行 `python tools/pack_inkapp.py examples/inkapp-v2/*.inkapp --out apps.zip`，把所需程序和同名 `.assets` 目录解压到 MicroSD。设备不直接打开 ZIP。务必保留原始字节和路径，重排 JSON、改名或移动都会改变身份。建议用 `/apps/` 等短目录；原文、解析后的文本、规范路径、暂存和回复共享 3,073 B 解析池。

标准 `esp8266` / `a7_sim` 不接受 2.1 和 2.2。`esp8266_net` 运行 HTTPS 前须本机手动设时或通过已配对控制台确认 UTC；普通自动校时不能授予这项信任。设备仅支持一个固定来源，GET 可能把数据发送到这个来源。ESP32 通用板配置尚无实体卡槽映射。更多限制见[版本和宿主约定](../../docs/inkapp-v2.md)。
