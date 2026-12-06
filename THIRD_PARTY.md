# 第三方组件与许可

本仓库的固件部分（`firmware/`）采用 MIT 许可。它依赖或包含以下第三方内容，各自遵循其原始许可。

| 组件 | 位置 | 许可 | 说明 |
|---|---|---|---|
| **ESP-IDF** | 构建依赖，不随仓库分发 | Apache-2.0 | Espressif 官方 SDK，需自行安装 v6.0.1 |
| **esp_audio_codec** | `firmware/components/esp_audio_codec` | Espressif Modified MIT（**仅限与 Espressif 产品配合使用**） | MP3 解码器（含预编译 `lib/esp32s2`），用于本地电台解码。该许可禁止在与非 Espressif 产品配合的场景下再分发；本项目目标硬件为 ESP32-S2，属于许可允许的用途。**若你要把它用于非 Espressif 平台，请自行替换该组件。** |
| **RooTV 转码服务** | `server/` | 见 `server/LICENSE` | 上游项目的服务端代码，其许可随代码保留 |

## 字库

`firmware/main/cn_font.h` 由脚本从系统字体（SimSun）生成，仅包含本项目 UI 所需的少量汉字位图（约 3 KB）。
字体本身的版权不属于本项目；如需再分发该字库，请确认你所在地区对字体位图的法律要求。
