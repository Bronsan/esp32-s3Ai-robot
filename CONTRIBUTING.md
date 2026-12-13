# 参与贡献

欢迎修文档、补接线图、改固件。这个仓库是教学项目，**可复现**比“功能多”重要。

## 开始之前

1. 读 [README.md](README.md) 和 [docs/01-硬件与环境.md](docs/01-硬件与环境.md)。
2. 确认你用的是 3.3 V/5 V 兼容的外设，并看过 GPIO35/36/37 与 TFT `J1` 的限制。
3. 不要提交任何真实凭据。示例文件只填占位符：

```text
firmware/stage7k_home_status/voice_secrets.example.h
firmware/stage2_wifi/wifi_secrets.example.h
server/.env.example
```

## 改固件

- 一次只改一个阶段；先让该阶段的串口验收行通过，再动下一层。
- 保持现有的日志字段（`WIFI_CONNECT`、`ASR code=`、`TTSPLAY ok=` 等），否则文档和排障表会失效。
- 不要用 `setInsecure()`；不要把 Key、SSID、密码写进日志。
- 涉及显示/音频的改动，说明是否影响“播放期冻结刷屏”。
- 涉及内存的改动，给出 `diag` 前后的 free heap / PSRAM 数据。

## 改文档

- 中文为主，命令用 `powershell` 代码块。
- 引脚、型号、分区、FQBN 必须与 `docs/01-硬件与环境.md` 一致。
- 新增图片放在 `hardware/diagrams/`，不要放含个人桌面、第三方素材或真实网络信息的照片。

## 提交前自检

```powershell
python -I tools/check_7j_glyphs.py
```

```powershell
arduino-cli compile --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=esp_sr_16,CDCOnBoot=default,UploadMode=default,UploadSpeed=921600,FlashMode=qio,CPUFreq=240" firmware/stage7k_home_status
```

再确认：

- `git status` 里没有 `voice_secrets.h`、`wifi_secrets.h`、`.env`、`build/`、`logs/`；
- 没有真实 IP、SSID、密码、个人路径；
- 文档里的相对链接能打开。

## 许可

提交即表示你同意以 [MIT License](LICENSE) 发布你的贡献，并确认你有权提交相关内容。

---

<sub>Colophon · 贡献流程整理：Lokumi · 2026</sub>
