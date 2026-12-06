# OneS TV — AlphaPi One S 电视 / 收音机固件

给 **AlphaPi One S**（ESP32-S2R2，8 MB Flash / 2 MB PSRAM，160×128 ST7735 屏）用的固件，
配合局域网里的一台 NAS 上的转码服务，实现看电视直播、听广播、看时间天气。

---

## ⚠️ 先看这里：需要一个转码服务（NAS / 小主机 / 树莓派都行）

**这块板子（ESP32-S2）没有能力直接解码现在的电视直播源**（普遍是 H.265，S2 只能解 MJPEG）。
所以本项目的架构是：

```
       ┌────────────── 局域网 ──────────────┐
设备 ──┤ 8096 ──> 转码服务 ──> 直播源（m3u/HLS）
（只负责显示）      （NAS 上，docker）        （你自己的源）
```

**没有这个转码服务，设备只能显示"无信号"。**
服务端代码同样在本仓库里（`server/`），并提供了 docker compose 一键部署（`deploy/`），
装好后网页上就能开关、看状态、改频道。

---

## ✏️ 频道表可以自由编辑（电视 + 广播都行）

频道不写死在固件里，由服务器下发，两种改法：

1. **网页编辑（推荐）**：`http://<NAS地址>:8097/channels` —— 带格式校验、自动备份；
2. **直接改文件**：`data/channels.txt`，重启容器生效。

保存后，设备**换一次台或重新连接**即可生效，**不用刷固件、不用重启设备**。

格式（每行一条）：

```
id | 显示名 | 地址 | User-Agent（可选）
cctv1 | 频道一 | http://<你的源>/<频道ID> |
r_radio1 | 电台一 | audio:http://<你的源>/电台.mp3 |
```

- `id` 以 `r_` 开头 = 广播分类（设备端分开显示），其余为电视分类；
- 地址前加 `audio:` = 纯音频，服务器会合成一张纯色画面；
- 示例见 `server/channels.example.txt`。

> **本仓库不包含任何真实直播源地址**。示例里的 `192.168.1.10`、频道 ID、电台地址全是占位符，
> 请替换成你自己的源。

---

## 功能

- **电视直播**：CCTV1–17（含 5+、4 欧/4 美）、河南卫视等**共 20 路**，25 fps，四键操作
  （A/B 音量、长按换台、C 返回、D 诊断）
- **广播**：16 个电台 + 2 个电视伴音；播放时显示台名卡片，30 秒自动息屏
- **频道分类**：电视 / 广播分开列表，由服务器的频道表决定
- **中文显示**：内置 16×16 精简字库（约 3 KB），频道名、台名显示中文
- **时间天气**：SNTP 对时 + open-meteo 天气；**城市在服务器后台切换**，无需重刷固件
- **配网**：开机连不上 Wi-Fi 时自动开热点（`OneS-TV` / `12345678`），网页配置 + 扫描附近 Wi-Fi
- **自诊断**：复位原因写入 NVS 并显示在"关于"页，无串口也能定位问题

---

## 仓库结构

```
firmware/   ESP-IDF 固件工程（ESP-IDF v6.0.1）
server/     转码服务（Python，含网页管理后台）
deploy/     Docker Compose 一键部署
```

**服务端也完整开源**，不是只放固件：

| 文件 | 作用 |
|---|---|
| `server/server/` | 转码与推流（ffmpeg → 调色板帧 + ADPCM 音频） |
| `server/admin.py` | 网页后台：状态、ffmpeg 开关、频道表编辑、天气地区 |
| `server/proto_start.sh` | 容器启动脚本（ffmpeg 固化到卷、日志轮转） |
| `server/bootstrap_ffmpeg.py` | 首次启动准备静态 ffmpeg |
| `deploy/` | `docker compose up -d` 即可 |

---

## 编译与烧录

```bash
# ESP-IDF v6.0.1
cd firmware
idf.py set-target esp32s2
idf.py build
idf.py -p COM4 flash
```

`build.ps1` / `flash.ps1` 是 Windows 下的封装脚本（自动设置工具链、支持下载模式重试）。

**编译前先改 `firmware/sdkconfig.defaults`**：里面的 Wi-Fi 名、密码、服务器地址都是空的，
请填成你自己的（也可以留空，开机后用配网页面设置）。

### 硬件要点（实测得出，改动需谨慎）

| 项 | 值 |
|---|---|
| 屏幕 SPI | SCLK 37 / MOSI 38 / CS 34 / DC 36 / RST 35 / BL 33 |
| 屏幕注意事项 | COLMOD 必须 `0x05`，`swap_xy` + `mirror`，SPI DMA 缓冲放内部 RAM |
| 按键 | GPIO13/12/11/10，内部下拉，**高电平有效** |
| 音频协处理器 | UART1 460800（TX=3, RX=0），24 kHz / 8-bit / 单声道 |

---

## 服务器部署

```bash
cd deploy
docker compose up -d
```

- 设备端口 `8096`，网页后台 `8097`
- 后台可查看服务状态、ffmpeg 版本、活跃转码器数量、日志，并可**开关转码**、
  **编辑频道表**、**切换天气城市**
- 首次启动自动准备静态 ffmpeg 到 `data/bin`，之后完全离线可用

---

## 许可

固件代码采用 MIT 许可，见 [LICENSE](LICENSE)。第三方组件与许可说明见 [THIRD_PARTY.md](THIRD_PARTY.md)。

`server/` 目录中的服务代码基于上游项目，其许可保留在 `server/LICENSE`。
