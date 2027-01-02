# ESP8266 部署与恢复

[项目首页](../README.md) | [开发与验证](development.md) | [设备使用](user-guide.md) | [实机验证](hardware-validation.md)

适用于甘草 015-03-A7-OTA（ESP8266EX、26 MHz、4 MiB SPI Flash）。[device.py](../tools/device.py) 识别实测 JEDEC `20 40 16` 和 `5E 40 16`。两个型号的备份仍按原机 MAC 和完整 Flash ID 分别校验。布局依据见 [ADR-0020](adr/0020-esp8266-flash-and-recovery.md)。ESP8266 当前禁用 OTA，升级走串口。切勿将本页命令与偏移用于 ESP32。

## 操作选择

**执行任何写入前先做双读备份。**

阅读进度从 [BookState v4 升级到 v5](adr/0045-reader-reset-progress.md)。升级应用时保留原记录，之后按书在保存时转换。旧固件读不到 v5 进度和书签。需要降级时请保留升级前的整片备份，恢复整片会覆盖备份之后的更改。

| 场景 | 动作 | 覆盖范围 |
| --- | --- | --- |
| 仅校验构建并打包本机资源镜像 | `images` | 仅本机构建目录，不连接设备 |
| 同布局 v2 固件升级 | `flash` | 应用 BIN 所在扇区，**保留 LittleFS** |
| 重刷资源镜像 / 恢复出厂资源 | `upload-filesystem` / `factory-reset` | 整个 LittleFS（含配置、进度、内部书与字库） |
| 首次安装或从旧布局迁入 | `deploy` | 整片擦除后写入程序与资源（旧数据不自动迁移） |
| 恢复原机完整备份 | `restore` | 全部 4 MiB（含 SDK 参数与预留区） |

## Flash 布局（`eagle.flash.4m2m.ld`）

| 区域 | 物理地址范围（含末字节） | 大小 | 用途 |
| --- | --- | ---: | --- |
| eboot + 应用镜像 | `0x000000` – `0x1FFFFF` | 2,048 KiB | eboot（4 KiB）+ 程序 BIN（按 4 KiB 对齐），高位为空闲/OTA 暂存区 |
| LittleFS | `0x200000` – `0x3F9FFF` | 2,024 KiB | 253 × 8 KiB（页 256 B，`_FS_end = 0x405FA000` 排他） |
| 保留与 SDK 区 | `0x3FA000` – `0x3FFFFF` | 24 KiB | 4 KiB 对齐 + 4 KiB EEPROM（应用禁用）+ 4 KiB RF 校准 + 12 KiB SDK 参数 |

- 单镜像保守上限为 `1,044,464 B`，含标准内嵌字库的 [BIN 构建门槛](adr/0040-rom-embedded-standard-cjk-font.md)为 `825,000 B`，不提供 A/B 回滚。
- 内部存储按 FHS 分区：`/etc/config.cfg`（配置）、`/usr/fonts/fusion12.rfnt`（默认完整字库）、`/var/state/`（进度/天气/纸条/Wi-Fi 历史）、`/var/cache/idx/`（可重建分页索引）、`/books/` 与 `/fonts/`（用户区）。大书与附加字库优先放 MicroSD。

## 构建与打包（本机）

在仓库根目录的 PowerShell 7 中运行（前置依赖见[开发与验证](development.md)）：

```powershell
python -m pip install "esptool>=5,<6" pyserial
python tools/test_device.py
Push-Location firmware
python -m platformio run -e esp8266
Pop-Location
python tools/check_budget.py esp8266 --check --top 10
python tools/device.py images
```

- 缺少 `mklittlefs` 时，在 `firmware/` 执行 `python -m platformio pkg install -e esp8266 --tool "platformio/tool-mklittlefs" --no-save` 后重试；自定义包路径可设 `PLATFORMIO_PACKAGES_DIR`。
- `images` 会校验 BIN 头与 eboot CRC、生成完整字库、打包 `littlefs.bin` 并解包逐文件比对，产物位于 `firmware/.pio/build/esp8266/`。
- 全新台架短测可临时设置 `$env:PLATFORMIO_BUILD_FLAGS='-DINKSLIP_BRINGUP=1'` 构建探针（[bringup_esp8266.h](../firmware/src/platform/bringup_esp8266.h)），测完用 `Remove-Item Env:PLATFORMIO_BUILD_FLAGS` 恢复并重刷普通固件。

## ESP8266 联网版整合更纱黑体

[ADR-0055](adr/0055-sarasa-firmware-image.md) 的单一出厂 BIN 包含联网应用和双系统字库。**出厂 BIN 会替换整个 LittleFS，不可用于已有书籍、配置或进度的设备。** 它不同于只写程序的 `firmware.bin`。制作过程无需连接设备。先在隔离 Python 环境安装 Pillow、PlatformIO 和 `littlefs-python==0.19.2`，准备更纱黑体 SC Regular。打包时同时写入[更纱许可](../tools/fonts/sarasa/OFL.txt)与标准字集 `/usr/fonts/fusion12.rfnt` 及[缝合像素许可](../tools/fonts/fusion-pixel/OFL.txt)。

```sh
python -m platformio run -d firmware -e esp8266_net
python tools/check_budget.py esp8266_net --check
python tools/gen_rfnt.py --font /path/to/SarasaGothicSC-Regular.ttf --mode mono --size 16 --out tools/fonts/sarasa16.rfnt
python tools/pack_sarasa.py
python tools/test_pack_sarasa.py
```

输出 `firmware/.pio/build/esp8266_net/sarasa-factory.bin`，长度 0x3FA000，起始偏移 0，不含 EEPROM、RF 校准和 SDK 区。字库位于 `/usr/fonts/sarasa16.rfnt` 和 `/usr/fonts/fusion12.rfnt`，无需另传、插卡或指定字库。保留配置的字号：`<= 14 px` 及界面默认使用原生 12 px `fusion12.rfnt`，`>= 16 px` 正文默认使用原生 16 px `sarasa16.rfnt`。

已有设备先用 `python tools/pack_sarasa.py --check-backup <原机双读备份目录>` 离线演练。该模式不格式化、不改备份、不保存含个人数据的镜像、不刷机；重新挂载后核对全部原文件及新字库。演练通过且已完成最新双读备份后，可用 `python tools/device.py upgrade-sarasa --port <串口> --mac <MAC> --backup <备份目录>` 执行安全分阶段升级：先写未分配数据块，再以正常非零擦除会话提交未活跃伙伴目录块（保持原活跃目录块不动），核对中间态 4 MiB MD5 后写入并校验 `esp8266_net` 应用与保留区。

## 识别与双读备份

先关闭所有串口监视器：

```powershell
python -m serial.tools.list_ports -v
$port = Read-Host '目标串口'
python tools/device.py device-info --port $port
$mac = Read-Host '核对后输入目标 MAC'
$target = @('--port', $port, '--mac', $mac)
python tools/device.py backup @target
$backup = Read-Host '刚才输出的备份目录'
```

`backup` 连续读取两次 4 MiB 并核对一致、MAC、Flash ID 与 SHA-256。备份含私密数据，请妥善保存目录内两份镜像、`device.json` 与 `RESTORE.txt`。校验失败时停止并排查供电与串口。

## 按需执行维护命令

以下沿用 `$target`、`$port`、`$backup`。若设备写入后与旧备份不一致并提示 `device changed since backup`，请保留原始备份并为当前状态另做一次双读备份。

- 普通升级运行 `python tools/device.py flash @target --backup $backup`。工具在写入前核对整片内容，只从地址 0 写入程序。校验程序后、复位前，再核对最后一个程序扇区之后的全部内容，包括 LittleFS 和保留区。省略 `--backup` 会跳过写入前的整片比对和写入后的保留区比对。若报 `flash outside application sectors changed`，保留备份并排查，工具不会自动复位。
- 串口监视运行 `python tools/device.py monitor --port $port --seconds 120`（74880 baud，设备只发送，保留 GPIO3 供右键）。重新打开串口可能使 A7 复位。连续采样可在 `flash` 时传入 `--seconds`，一次留足启动、空闲和操作时间。
- **更新资源镜像**：`python tools/device.py upload-filesystem @target --backup $backup`（替换整个 LittleFS）
- **恢复出厂资源**：`python tools/device.py factory-reset @target --backup $backup`（重建标准 LittleFS，保留程序与 SDK 区）
- **首次完整安装**：`python tools/device.py deploy @target --backup $backup --seconds 60`（校验备份 -> 全擦验空 -> 写入程序与资源 -> `verify-flash` -> 复位监视）
- **仅整片擦除**：`python tools/device.py erase @target --backup $backup`（验空后停在下载模式）
- **整片回滚**：`python tools/device.py restore @target --backup $backup`（从 0 写回全部 4 MiB 并校验；中途断电可重新进下载模式重试）

## 上电验收与故障恢复

1. 普通升级传入备份时，应看到 `PASS verify-flash` 和 `PASS unchanged flash after application sectors`。串口确认 `fs=1`、`config=1`。保留已有配置时应为 `new=0`。MicroSD 按需挂载，启动时的 `sd=0` 不能判定卡槽为空。用文件入口触发挂载后再核对分区。
2. 有样书时，进入“文件 -> 内部存储 -> `/books`”，打开 `welcome.txt`。也可选用 MicroSD 测试书。前翻至少 5 次，记下页码，返回首页后再次续读，核对正文与进度。
3. `fontBytes` 只报告 `/usr/fonts/fusion12.rfnt` 的文件大小。缺少该文件时可为 0，标准固件仍有内嵌字库。无需为此覆盖 LittleFS。
4. 遇到 LittleFS 挂载失败时先整片备份，切勿反复写入损坏介质；正常启动不会自动格式化。SDK 校准与系统参数可在正常启动时重新生成。
