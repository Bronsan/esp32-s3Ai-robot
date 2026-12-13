# 硬件资料

这个目录只放**可安全开源的矢量图**，不放开发过程的实物照片：原始照片的桌面背景含第三方素材，不适合随包分发。

| 图 | 说明 |
|---|---|
| [system-overview.png](diagrams/system-overview.png) | 主控、屏幕、触摸、麦克风、功放、摄像头、USB 的整体连接 |
| [pin-map.png](diagrams/pin-map.png) | 2×20 排针、禁用/复用/已占用颜色标记 |
| [wiring-tft-touch.png](diagrams/wiring-tft-touch.png) | TFT 14 针 + 触摸 4 线总线 + J1 供电 |
| [wiring-audio.png](diagrams/wiring-audio.png) | INMP441 与 MAX98357A 的引脚、电源、地 |
| [voice-pipeline.png](diagrams/voice-pipeline.png) | 唤醒 → 采集 → ASR → LLM → TTS → 播放 |
| [firmware-stack.png](diagrams/firmware-stack.png) | 应用/服务/驱动/框架/硬件分层 |

## 三条必须先记住的限制

1. **GPIO35/36/37 不能用**：N16R8 的 octal PSRAM 内部占用。
2. **TFT 的 J1 决定 VCC**：J1 断开 → 5 V；J1 短接 → 只能 3.3 V。接错会烧屏。
3. **摄像头 FPC 插拔必须断电**；方向不要随意改变。

完整 BOM、引脚表、供电和工具链见 [../docs/01-硬件与环境.md](../docs/01-硬件与环境.md)。
