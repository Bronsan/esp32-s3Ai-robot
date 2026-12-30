# esp32-s3Ai桌面机器人

一台用 **ESP32-S3-N16R8** 做的桌面 AI 机器人：2.8 英寸触摸屏、麦克风、功放和扬声器、OV5640 摄像头。它能在本地显示时间/天气/表情，也能把语音送到云端完成识别、对话和语音合成，再边收边播。

这个仓库把整条开发路径整理成了可复现的开源项目：**硬件接线、分阶段固件、桌面 UI、语音链路、常见问题、新手教程和教学视频**。

![项目封面](media/cover.png)

> 适合谁：想学 ESP32/Arduino 的 0 基础学生；想快速复现一台桌面语音机器人的开发者；想接手继续改固件的 AI Agent。
>
> 你需要会：复制文件、打开 Arduino IDE、点“上传”。其余从 [docs/00-新手教程.md](docs/00-新手教程.md) 开始。

## 能做什么

- **桌面主页**：240×320 触摸屏，机器人表情、眨眼、CST-8 时间、兰州天气。
- **触摸交互**：轻点说话；右滑进设置；左缘滑动返回。
- **真实聆听**：INMP441 采集，5 秒首声窗，连续静音 3 秒结束，30 秒安全上限。
- **语音对话**：设备直连 SiliconFlow，ASR → LLM → TTS，一轮完整闭环。
- **流式播放**：整条回复一次请求，1 MB PSRAM 环形缓冲，边收边播；8 kHz、约 1 秒预缓冲。
- **唤醒词**：ESP-SR WakeNet9，默认 “Hi ESP”；预留自定义 `wn9_lokumi` 槽位。
- **按需视觉**：语音关键词或串口 `look` 抓一帧 VGA JPEG，交给视觉模型描述。
- **多 Wi-Fi**：NVS 保存最多 5 个网络，开机按顺序自动连接。
- **设置页**：网络、声音、显示、系统、诊断；Wi-Fi 密码只在设备屏上显示，串口不打印。

## 硬件清单

| 部件 | 型号/规格 | 作用 |
|---|---|---|
| 主控板 | ESP32-S3-N16R8，16 MB Flash，8 MB OPI PSRAM，双 USB-C | 采集、显示、联网、播放 |
| 显示屏 | 2.8" SPI TFT，240×320，ILI9341 类，14 pin | 主页/设置/状态 |
| 触摸 | XPT2046，独立 4 线总线 | 轻点/滑动/返回 |
| 麦克风 | INMP441，I2S，3.3 V | 语音采集 |
| 功放 | MAX98357A，I2S，5 V | 驱动扬声器 |
| 扬声器 | 2535，4 Ω 3 W | 出声 |
| 摄像头 | OV5640，24-pin FPC | 按需视觉 |
| 电源 | USB-C 5 V | 整机供电；电机需另供 |

完整接线、供电和引脚限制见 [docs/01-硬件与环境.md](docs/01-硬件与环境.md)。**接线前必须先看 GPIO35/36/37 禁用和 TFT 的 J1 供电跳线说明。**

## 快速开始

### 1. 装工具链

- Arduino IDE 2.x，或 `arduino-cli` 1.6+
- Arduino-ESP32 core **4.0.0**
- 开发板选择：`ESP32S3 Dev Module`
- Flash Size `16MB`，PSRAM `OPI PSRAM`，Partition Scheme `esp_sr_16`，Upload Speed `921600`

### 2. 填本地密钥（只填一次）

语音功能需要 SiliconFlow Key。复制示例头文件，填入自己的 Key：

```text
firmware/stage7k_home_status/voice_secrets.example.h
  → firmware/stage7k_home_status/voice_secrets.h
```

`voice_secrets.h` 已被 `.gitignore` 忽略。**不要**把它提交、截图、发聊天或写日志。也可以用 `tools/set_voice_key.ps1` 的隐藏输入。

Wi-Fi 测试固件同理：

```text
firmware/stage2_wifi/wifi_secrets.example.h
  → firmware/stage2_wifi/wifi_secrets.h
```

产品固件 `stage7k` 不需要 `wifi_secrets.h`，Wi-Fi 在设备设置页或串口 `prov` 配网。

### 3. 编译并烧录主固件

```powershell
arduino-cli compile --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=esp_sr_16,CDCOnBoot=default,UploadMode=default,UploadSpeed=921600,FlashMode=qio,CPUFreq=240" firmware/stage7k_home_status
```

```powershell
arduino-cli upload -p COM4 --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=esp_sr_16,CDCOnBoot=default,UploadMode=default,UploadSpeed=921600,FlashMode=qio,CPUFreq=240" firmware/stage7k_home_status
```

把 `COM4` 换成你的串口。串口监视器 **115200**。看到 `HOME_READY` 即启动成功。

### 4. 配网

两种方式，任选其一：

- 设备上右滑 → 网络 → 选 Wi-Fi → 屏上键盘输入密码。
- 串口发送 `prov`，按提示输入 SSID 和密码（隐藏输入，不打印）。

连接成功后重启会自动连接。日志只出现 `WIFI_CONNECT ok=1 ip=… rssi=…`，不会出现 SSID/密码。

### 5. 试一轮语音

- 对设备说 **“Hi ESP”**，或轻点机器人/底部状态条。
- 看到“我在听…”后说一句话，停顿约 3 秒。
- 屏幕依次显示“思考中… / 说话中…”，听到回复即成功。
- 串口应出现 `ASR code=200`、`LLM code=200`、`TTS code=200`、`TTSPLAY ok=1`。

没有声音？先看 [docs/03-常见问题.md](docs/03-常见问题.md) 的“音频”一节。

## 文档地图

| 文档 | 读者 | 内容 |
|---|---|---|
| [docs/00-新手教程.md](docs/00-新手教程.md) | 0 基础 | 从装 IDE 到第一句语音，按阶段验收 |
| [docs/01-硬件与环境.md](docs/01-硬件与环境.md) | 所有人 | BOM、引脚、接线、供电、工具链、分区、烧录 |
| [docs/02-固件开发教程.md](docs/02-固件开发教程.md) | 有基础 | 显示/触摸/音频/联网/语音/唤醒的实现与调试 |
| [docs/03-常见问题.md](docs/03-常见问题.md) | 所有人 | 按症状排查：白屏、没声、破音、401、看门狗…… |
| [docs/AGENTS.md](docs/AGENTS.md) | AI Agent | 仓库地图、硬约束、构建命令、测试矩阵、改动流程 |
| [docs/教学视频脚本.md](docs/教学视频脚本.md) | 讲课/自学 | 视频分镜、旁白、字幕 |
| [docs/reference/](docs/reference/) | 深入 | 排针、桌面 UI、语音管线、阶段结果、ESP-SR 模型、服务端 |

视频：[media/esp32-s3-ai-desktop-robot-explainer.mp4](media/esp32-s3-ai-desktop-robot-explainer.mp4)（亮色背景，约 2 分 30 秒）。

## 仓库结构

```text
firmware/                分阶段固件，stage1 → stage8w
  stage1_chip_info/      芯片/Flash/PSRAM 自检
  stage2_wifi/           Wi-Fi 连接测试
  stage3_camera_probe/   OV5640 识别与首帧
  stage4_*               TFT / 触摸分步测试
  stage5_*               I2S 自环 / 麦克风 / 功放
  stage6_home/           开机动画 + 触摸主页
  stage7*                桌面 UI、设置、主页状态
  stage7k_home_status/   ★ 主固件（UI + 语音 + 唤醒 + 相机 + 多 Wi-Fi）
  stage8b_direct_probe/  设备直连云端探针
  stage8w_wake_probe/    ESP-SR 唤醒探针
server/                  可选本地测试服务（FastAPI）
tools/                   配网、串口、字库、模型脚本
hardware/diagrams/       接线与架构图
design/desktop/          UI 设计稿
docs/                    教程与参考
media/                   教学视频与封面
```

## 串口命令（主固件）

| 命令 | 作用 |
|---|---|
| `prov` | 隐藏输入 SSID/密码并保存（配网脚本：`tools/provision_wifi.ps1`、`tools/provision_stdin.ps1`） |
| `look` | 抓一帧 VGA JPEG 并请求视觉模型 |
| `models` | 用当前 Key 请求 `/v1/models`，确认 Key 与可用模型 |
| `say` / `say2` | 跳过 ASR/LLM，直接 TTS 播放固定短句 / 长文（`say2` 走单请求流式） |
| `ttsrate` | 同一句的 16 kHz / 8 kHz 采样率对比 |

`help` / `net` / `diag` / `reboot` 是 `stage8b_direct_probe` 探针的命令，不在主固件里。

完整列表和日志字段见 [docs/02-固件开发教程.md](docs/02-固件开发教程.md)。

## 已知限制

- **这是原型，不是量产产品**：NVS 明文保存 Wi-Fi 凭据；没有 flash 加密；USB 供电；电机/电池未接入。
- **云端依赖**：语音需要网络和 SiliconFlow Key；离线只能显示本地 UI。
- **唤醒词**：默认 “Hi ESP”；自定义 “LOKUMI” 需要 Espressif 定制训练模型，仓库只预留槽位。
- **记忆**：当前只有 3 轮 RAM 上下文，掉电即失；6 MB SPIFFS 全空，可扩展持久记忆。
- **摄像头**：按需抓拍，不常驻预览；近距会失焦。
- **屏幕/TFT**：克隆 ILI9341 读 ID 返回 0，不影响显示；不要用未知板的引脚图套用。

## 安全与隐私

- API Key 只放本地 `voice_secrets.h`；Wi-Fi 凭据只放设备 NVS 或本地 `wifi_secrets.h`。
- 固件不打印 Key、SSID、密码；TTS 只有真正写入 I2S 后才记录 `TTSPLAY ok=1`。
- HTTPS 使用 CA bundle，禁止 `setInsecure()`。
- 语音音频默认只在 PSRAM，轮次结束/掉电即失；服务端调试才显式落盘。
- 不要把带 Key 的 `build/` 产物外发；`.gitignore` 已覆盖。

## 参与与安全

- 想改固件/文档：先看 [CONTRIBUTING.md](CONTRIBUTING.md)。
- 发现凭据泄露、TLS 绕过等安全问题：按 [SECURITY.md](SECURITY.md) 走私密报告，不要在公开 Issue 里贴 Key 或日志。

## License

MIT。见 [LICENSE](LICENSE)。

字体：Noto Sans SC，SIL Open Font License 1.1；各固件目录的 `OFL_NOTICE.md` 保留了声明。

---

<sub>Colophon · 排版、插图与固件整理：Lokumi · 2026</sub>
