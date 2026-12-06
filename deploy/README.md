# OneS TV server — 一键部署

给 AlphaPi One S 电视固件提供直播流的小型转码服务器。设备只负责显示，解码和转码都在 NAS 上完成。

## 一条命令启动

```bash
# 1. 把这个文件夹整个拷到 NAS 上（例如 /vol1/ones-tv-server）
#    频道表缺失时会自动用 channels.example.txt 生成 data/channels.txt
# 2. 进入目录
cd /vol1/ones-tv-server

# 3. 启动
docker compose up -d
```

首次启动会在 `/data/bin` 里准备一份静态 ffmpeg（需要能访问互联网；如果走代理，在 `.env` 里设置 `HTTP_PROXY`）。之后就完全离线可用。

## 检查是否正常

- 管理页面：`http://<NAS地址>:8097`
- 设备端：开机后自动连接，电视/广播应正常播放

管理页面能看到：服务状态、ffmpeg 版本、活跃转码器数量、最近会话、内存与磁盘、启动日志和服务器日志，并提供 **ffmpeg 转码开关** 与 **断开当前转码** 两个按钮。

## 目录说明

```
app/                服务代码（必须）
data/channels.txt   频道表（可随时修改，重启容器生效）
data/bin/           首次启动后出现的 ffmpeg 静态二进制
data/proto.log      服务器日志
data/start.log      启动日志
```

## 频道表格式

`data/channels.txt`，每行一条，字段用 `|` 分隔：

```
id | 显示名 | 地址 | User-Agent（可选）
cctv1 | 频道一 | http://192.168.1.10:1234/1000001 |
r_radio1 | 电台一 | audio:http://192.168.1.10:1234/radio1.mp3 |
```

- `id` 以 `r_` 开头 = 广播分类（设备端会分开显示）；
- 地址前加 `audio:` = 纯音频，服务器会合成一张纯色画面；
- 地址必须是 `http://` 或 `https://`。

修改后重启容器即可：`docker compose restart`。

## 迁移到另一台 NAS

把整个文件夹拷过去，`docker compose up -d` 即可。如果连 `/data/bin` 一起拷，新机器**完全不需要联网**。

## 端口

| 端口 | 用途 |
|---|---|
| 8096 | 设备协议，必须对设备所在网段开放 |
| 8097 | 管理页面，仅局域网使用 |

## 依赖

- Docker + Docker Compose
- 直播源（例如 `migu_video` 容器提供的 `:1234` 播放列表）

频道表里的地址需要与你的源一致；本包自带的 `data/channels.txt` 是示例，请按实际情况修改。
