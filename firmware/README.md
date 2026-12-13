# 固件目录

按阶段保留，方便从“点灯”一步一步走到语音闭环。**不要一上来就烧 `stage7k`**；先确认每一层都通过。

| 目录 | 目标 | 需要本地秘密 | 分区 |
|---|---|---|---|
| `stage1_chip_info` | 芯片/Flash/PSRAM 自检 | 否 | default |
| `stage2_wifi` | Wi-Fi STA / DNS / 443 | `wifi_secrets.h` | default |
| `stage3_camera_probe` | OV5640 识别 / 首帧 | 否 | default |
| `stage4_tft_readid` | TFT 读 ID | 否 | default |
| `stage4_tft_fill` | 四色填充 | 否 | default |
| `stage4_tft_text` | 文字/表情 | 否 | default |
| `stage4_touch_probe` | 触摸探测 | 否 | default |
| `stage4_touch_scan` | 触摸片选扫描 | 否 | default |
| `stage4_touch_bus` | 独立触摸总线 + 校准 | 否 | default |
| `stage4b_board_io` | 板载 LED/按键 | 否 | default |
| `stage4c_camera_stream` | LAN HTTP 预览 | `wifi_secrets.h` | default |
| `stage5_audio_tone` | MAX98357A 提示音 | 否 | default |
| `stage5_audio_loopback` | I2S 自环 | 否 | default |
| `stage5_audio_mic` | INMP441 电平 | 否 | default |
| `stage6_home` | 开机动画 + 四宫格 | 否 | default |
| `stage7a_bus` | 40 MHz + DMA | 否 | default |
| `stage7b_bands` | 16 行脏区 | 否 | default |
| `stage7c_touch` | 120 Hz 触摸/手势 | 否 | default |
| `stage7e_desktop` | v2 主页 | 否 | default |
| `stage7f_press` | 底栏按压 | 否 | default |
| `stage7g_pages` | 页面跳转 | 否 | default |
| `stage7h_mic` | MIC 实时页 | 否 | default |
| `stage7i_settings` | 设置页（历史） | 否 | default |
| `stage7j_home_settings` | 设置/键盘基线 | 否 | default |
| **`stage7k_home_status`** | **主固件：UI + 语音 + 唤醒 + 相机 + 多 Wi-Fi** | `voice_secrets.h`（可选） | **`esp_sr_16`** |
| `stage8b_direct_probe` | 直连云端探针 | `voice_secrets.h` | `esp_sr_16` 或 default |
| `stage8w_wake_probe` | ESP-SR 唤醒探针 | 否 | `esp_sr_16` |

## 本地秘密文件

复制示例，填入自己的值；**不要提交**：

```text
stage2_wifi/wifi_secrets.example.h          → stage2_wifi/wifi_secrets.h
stage4c_camera_stream/wifi_secrets.example.h → stage4c_camera_stream/wifi_secrets.h
stage7k_home_status/voice_secrets.example.h  → stage7k_home_status/voice_secrets.h
stage8b_direct_probe/voice_secrets.example.h → stage8b_direct_probe/voice_secrets.h
```

`stage7k` 没有 `voice_secrets.h` 也能编译（Key 为空），但语音请求会失败；Wi-Fi 在设备设置页/串口 `prov` 配网，不需要 `wifi_secrets.h`。

## 构建主固件

```powershell
arduino-cli compile --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=esp_sr_16,CDCOnBoot=default,UploadMode=default,UploadSpeed=921600,FlashMode=qio,CPUFreq=240" firmware/stage7k_home_status
```

```powershell
arduino-cli upload -p COM4 --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=esp_sr_16,CDCOnBoot=default,UploadMode=default,UploadSpeed=921600,FlashMode=qio,CPUFreq=240" firmware/stage7k_home_status
```

- `esp_sr_16` 保留 model 分区；切回 `app3M_fat9M_16MB` 会丢唤醒。
- 构建产物在 `build/`，可能包含 Key，**不要外发**。
- 字体 `lumi_font.h` 来自 Noto Sans SC，OFL 1.1；各目录的 `OFL_NOTICE.md` 保留声明。

## 串口

115200 8N1。主固件命令：`help`、`net`、`say <文本>`、`look`、`prov`、`diag`、`reboot`。

## 读代码顺序

1. `stage7k_home_status.ino` 顶部注释（功能/引脚/边界）。
2. `setup()` → `loop()`。
3. `drawHome()` / `flushDirty()`。
4. `homeListenStart()` / `homeListenPoll()`。
5. `voiceTask()` / `ttsStreamReply()` / `PcmStreamPlayer`。
6. `wakeTask()` / `wifiWorkerTask()` / `visionRequest()`。

更详细的解释见 [../docs/02-固件开发教程.md](../docs/02-固件开发教程.md)。
