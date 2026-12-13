# 参考文档（已脱敏）

这些文档来自开发过程的阶段记录，保留下来是为了让读者看到“当时怎么验证、遇到过什么”。

处理规则：

- 所有 IPv4 地址替换为 `<IP>`（保留 `127.0.0.1`、`0.0.0.0` 等通用值）。
- 个人目录替换为 `<用户目录>` / `<项目目录>` / `<Arduino IDE 目录>`。
- Wi-Fi 网络名中的产品名替换为“测试网络”；产品/品牌名只保留在许可证与 colophon。
- 删除了构建产物、日志、密钥头文件、服务器 `.env`、调试音频。

收录：

| 文档 | 内容 |
|---|---|
| [board-pinmap.md](board-pinmap.md) | 排针丝印与引脚限制 |
| [desktop-ui.md](desktop-ui.md) | 桌面 UI 的信息层级与交互 |
| [voice-pipeline.md](voice-pipeline.md) | 语音链路设计、契约与流式播放 |
| [stage7k-result.md](stage7k-result.md) | 7K 主固件验收 |
| [stage8a-result.md](stage8a-result.md) | 8A 本地服务器联调 |
| [stage8w-result.md](stage8w-result.md) | ESP-SR 唤醒验收 |
| [esp-sr-model.md](esp-sr-model.md) | WakeNet 模型与分区 |
| [hardware-log.md](hardware-log.md) | 硬件踩坑记录 |
| [server.md](server.md) | 可选本地服务说明 |

注意：

- 这些是**历史记录**，部分数字/结论可能已被后续阶段更新；以当前代码和 [../02-固件开发教程.md](../02-固件开发教程.md) 为准。
- 文档中的 IP、路径、网络名不是让你照抄的配置；请换成你自己的。
- 不要把 `voice_secrets.h`、`wifi_secrets.h`、`server/.env` 加回仓库。
