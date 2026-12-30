# stage8b 设备直连 SiliconFlow bring-up 结果

日期：2026-11-27 首版；2026-12-09 更新为全链路通过
硬件：ESP32-S3-N16R8，8 MB PSRAM；INMP441（BCLK 48 / WS 0 / DIN 3）；MAX98357A + 2535（BCLK 19 / LRC 20 / DIN 45，已接）；USB 供电。
固件：`firmware/stage8b_direct_probe/`，Arduino-ESP32 4.0.0（ESP-IDF 6.1.1）。
构建：编译 **1,206,340 B（38%）**，全局变量 **51,116 B（15%）**。
板子：COM4，ESP32-S3 rev v2；Wi-Fi `ip=<IP>`。
日志：`logs/stage8b_net_key.log`、`logs/stage8b_asr_retry.log`、`logs/stage8b_llm_key.log`、`logs/stage8b_tts_key.log`、`logs/stage8b_tts_play.log`（首次 `-11`）、`logs/stage8b_tts_play2.log`、`logs/stage8b_round_key.log`；历史：`logs/stage8b_boot5.log`、`logs/stage8b_diag3.log`、`logs/stage8b_cap3.log`、`logs/stage8b_final_cap.log`。

## 1. 结论

- **直连全链路已打通（2026-12-09）**：设备换到允许 HTTPS 的 Wi-Fi 后，`net` 取得 `HTTP models code=200`；真人语音的 ASR、LLM、TTS 均返回 200；TTS PCM 已通过 I2S TX 真实写入 MAX98357A，`TTSPLAY ok=1`。
- **网络与时间**：`NET wifi=3 time=1 ip=<IP>`；`api.siliconflow.cn:443=1 ms=45`；`TIME ok=1`；TLS 用 CA bundle，无 `setInsecure()`。
- **认证**：Key 通过隐藏提示写入设备本地 git-ignored `firmware/stage8b_direct_probe/voice_secrets.h`；串口只打印 `KEY present=1 len_bucket=normal`，从未打印 Key 本身。`HTTP models code=200`、`NET tls_ok=1 auth_ok=1`。
- **ASR**：`round` 中真人语音 `CAPTURE speech=1 wav_bytes=220844 ms=6901 onset_ms=391 peak=-21.9` → `ASR code=200 ms=2420 text_len=12`，转写“咦你好。”；此前单独 `asr` 也取得 `ASR code=200 ms=2301 text_len=88`（同一路径，转写质量随发音/距离波动）。
- **LLM**：单独 `llm 你好，请用一句话介绍你自己` → `LLM code=200 ms=2780 reply_len=58`，回复“我是你的桌面机器人Lokumi，能陪你聊天解闷~”；`round` 中 → `LLM code=200 ms=2826 reply_len=78`，回复“你好呀！我是Lokumi，很高兴认识你！有什么需要帮忙的吗？”。
- **TTS 流**：单独 `tts` → `TTS code=200 first_ms=777 total_ms=1612 bytes=94638 pcm_ms=2957 peak=10561`；`round` → `TTS code=200 first_ms=658 total_ms=2085 bytes=150958 pcm_ms=4717 peak=15726`。
- **扬声器真实播放**：PCM 先写入 4 MB PSRAM 缓冲，再按 mono→L/R 复制到 I2S TX（16 kHz / 16-bit / stereo）。`TTSPLAY ok=1 bytes=94638 pcm_ms=2957 ms=2971`；`round` 中 `TTSPLAY ok=1 bytes=150958 pcm_ms=4717 ms=4725`，写入耗时与 PCM 时长一致，说明是实时 DMA 播放，而不是假装“已播放”。用户已耳验：“听到了，清楚”（2026-12-09）。
- **一次真实传输故障**：首次播放测试 `TTS code=-11 first_ms=0 bytes=0`（HTTP 读超时，未收到首字节）；按契约在“首字节前”重试一次后 `TTS code=200`。已在 `runTts` 加入 `(code < 0 || code >= 500) && firstMs == 0` 的单次重试，TTS 开始后不重试。
- **7K 集成已完成（2026-12-09/10）**：8B 的采集、ASR、LLM、TTS 与 I2S 播放已接回 `stage7k_home_status` 的主页状态机，见 `docs/STAGE7K_RESULT.md` §7。
- **仍未完成**：唤醒词已由 8W 探针验证（5/5），接回 7K 主页待做（见 `STAGE8W_RESULT.md`）。

## 2. 固件结构与命令

`firmware/stage8b_direct_probe/` 是一个无 UI 的串口探针，保留 7K 的音频时序，不破坏 `stage7k_home_status` 的验收基线。

| 文件 | 作用 |
| --- | --- |
| `stage8b_direct_probe.ino` | Wi-Fi/NVS、SNTP、`NetworkClientSecure` + CA bundle、WAV 采集、ASR/LLM/TTS、PSRAM TTS 缓冲、I2S TX 播放、串口命令 |
| `probe_types.h` | `CaptureResult`；放在头文件里，避免 Arduino 自动原型生成器在结构体定义前插入函数原型 |
| `voice_secrets.example.h` | 可提交模板，占位 `<paste-key-here>` |
| `voice_secrets.h` | 本地 git-ignored 密钥头；当前已有 Key，不读取/不打印/不提交 |

串口命令（`tools/serial_send.ps1` 发送，DTR/RTS 保持低电平，不复位）：

| 命令 | 行为 |
| --- | --- |
| `net` | `GET https://api.siliconflow.cn/v1/models`，只打印状态码/耗时/响应长度 |
| `diag` | Wi-Fi/IP/RSSI、DNS、443 到 api/baidu/<IP>、80 到 api 并读首行 |
| `prov` | 隐藏输入 SSID/密码，连接成功后写入 NVS `lokumi/ssid`、`lokumi/pass` |
| `cap` | 只采集，不联网：5 s 唤醒窗 / 3 s 静音端点 / 30 s 上限，打印 WAV 字节与峰值 |
| `asr` | 采集 → multipart ASR（SenseVoiceSmall）→ 打印 `ASR text=` |
| `llm <text>` | LLM（DeepSeek-V3.2，3 轮历史，`max_tokens=200`，`temperature=0.7`，非流式） |
| `tts` | TTS 固定中文句（CosyVoice2，`pcm/16000/stream`）→ 测流 → I2S 播放 |
| `round` | 采集 → ASR → LLM → TTS → I2S 播放；一次只跑一轮 |
| `heap` / `reboot` / `help` | 堆、重启、命令表 |

辅助脚本：

| 脚本 | 用途 |
| --- | --- |
| `tools/provision_wifi.ps1` | 隐藏提示 SSID/密码，经串口配网；不打印、不写日志 |
| `tools/set_voice_key.ps1` | 隐藏提示 Key，只写本地 `voice_secrets.h`；只打印长度桶 |
| `tools/asr_retry.ps1` | 串口重复触发 `asr` 或 `round`，直到成功标记；静音尝试不发起云端请求 |
| `tools/serial_holder.ps1` | COM4 占用诊断（打开测试 + 相关进程列表） |

## 3. 实测证据

### 3.1 网络与 TLS（`logs/stage8b_net_key.log`）

```text
CMD net
NET wifi=3 time=1 ip=<IP>
HTTP models code=200 ms=449 body=7036 err=
NET tls_ok=1 auth_ok=1
```

- 新 Wi-Fi 下 `diag`：`api.siliconflow.cn:443=1 ms=45`、`www.baidu.com:443=1 ms=78`、`<IP>:443=0 ms=3003`、`api:80=1`；SNTP `TIME ok=1`。
- 旧 Wi-Fi 的 443/123 全阻断历史见 §3.7；换网后不再阻塞。

### 3.2 真人 ASR（`logs/stage8b_asr_retry.log`）

```text
CAPTURE speech=1 onset_ms=1695 dbfs=-41.0
CAPTURE speech=1 wav_bytes=156844 ms=4891 onset_ms=1695 peak=-41.0
ASR code=200 ms=2301 text_len=88 err=
ASR text=校长试一趟，可前不久，他才刚跟s译文定是宣誓了帮个好孩子的。
```

- 5 秒窗内检测到声音后，持续采集到连续 3 秒静音封口；共 156,844 B WAV。
- 该次发音离麦克风较远/含混，转写语义不通，但 HTTP 200 与 `text` 解析正常；不伪造更“好听”的文本。
- 另一次 `round` 中更清晰的短句转写为“咦你好。”，见 §3.5。

### 3.3 LLM（`logs/stage8b_llm_key.log`）

```text
CMD llm 你好，请用一句话介绍你自己
NET wifi=3 time=1 ip=<IP>
LLM code=200 ms=2780 reply_len=58 err=
LLM text=我是你的桌面机器人Lokumi，能陪你聊天解闷~
```

- 3 轮历史 + 系统提示；非流式；回复长度受 `max_tokens=200` 限制。

### 3.4 TTS 流与真实播放（`logs/stage8b_tts_play2.log`）

```text
CMD tts
TTS code=200 first_ms=777 total_ms=1612 bytes=94638 pcm_ms=2957 peak=10561 err=
TTS note=stream_complete stored=94638 truncated=0
TTSPLAY start bytes=94638 pcm_ms=2957
TTSPLAY ok=1 bytes=94638 pcm_ms=2957 ms=2971
```

- 94,638 B = 2.957 s × 16 kHz × 2 B；首字节 777 ms，整段下载 1.612 s。
- 播放写入 2.971 s，与 PCM 时长一致；`TTSPLAY ok=1` 只在 DMA 写完后打印。
- 4 MB PSRAM 缓冲上限约 131 s；超出时 `truncated=1`，播放只写已存部分并如实报告。

### 3.5 完整 round（`logs/stage8b_round_key.log`）

```text
CMD round
NET wifi=3 time=1 ip=<IP>
CAPTURE speech=1 onset_ms=391 dbfs=-38.2
CAPTURE speech=1 wav_bytes=220844 ms=6901 onset_ms=391 peak=-21.9
ASR code=200 ms=2420 text_len=12 err=
ASR text=咦你好。
LLM code=200 ms=2826 reply_len=78 err=
LLM text=你好呀！我是Lokumi，很高兴认识你！有什么需要帮忙的吗？
TTS code=200 first_ms=658 total_ms=2085 bytes=150958 pcm_ms=4717 peak=15726 err=
TTS note=stream_complete stored=150958 truncated=0
TTSPLAY start bytes=150958 pcm_ms=4717
TTSPLAY ok=1 bytes=150958 pcm_ms=4717 ms=4725
```

- 一次串口 `round` 完成“采集 → ASR → LLM → TTS → 扬声器播放”闭环；入口仍是串口，不是唤醒词。
- 脚本在 `TTSPLAY ok=1` 后退出；退出码 0。

### 3.6 TTS `-11` 读超时与重试

首次带播放的 `tts`（`logs/stage8b_tts_play.log`，22:26:36）：

```text
TTS code=-11 first_ms=0 total_ms=0 bytes=0 pcm_ms=0 peak=0 err=UNKNOWN ERROR CODE (0030)
ERR code=E_TTS detail=tts_http_-11
```

- `-11` 是 `HTTPClient` 读超时；连接已建立但 8 s 内没有收到响应首字节，没有产生 PCM。
- 22:27:26 重试即成功（§3.4）。按 `docs/VOICE_PIPELINE.md` §15：首字节前 5xx/传输错误重试一次，TTS 开始后不重试。
- 已把重试收进 `runTts`，条件是 `(code < 0 || code >= 500) && firstMs == 0`；`round` 与 `tts` 共用。

### 3.7 旧 Wi-Fi 的 443/123 阻断（历史，`logs/stage8b_diag3.log`）

```text
DIAG wifi=3 ip=<IP> rssi=-47
DIAG dns_api=1 ip=<IP>
DIAG tcp api.siliconflow.cn:443=0 ms=3003
DIAG tcp www.baidu.com:443=0 ms=3008
DIAG tcp <IP>:443=0 ms=3003
DIAG tcp api.siliconflow.cn:80=1 ms=20
DIAG http80 first=HTTP/1.0 302 Moved Temporarily
TIME ok=0 sntp=0
```

- 三个独立目标的 443 全部超时，排除“SiliconFlow 单点故障”；80 可连，说明是网络策略/门户限制。
- 通过 `tools/provision_wifi.ps1` 隐藏输入新 Wi-Fi 凭据后解决：`PROV ok=1 ip=<IP> rssi=-27 ms=5505 saved=1`。

### 3.8 MIC 5 秒窗与 3 秒端点（历史，`logs/stage8b_cap3.log`、`logs/stage8b_final_cap.log`）

无声音：

```text
CAPTURE speech=0 wav_bytes=0 ms=5101 onset_ms=0 peak=-46.3
```

有声音：

```text
CAPTURE speech=1 onset_ms=91 dbfs=-41.3
CAPTURE speech=1 wav_bytes=192044 ms=6001 onset_ms=91 peak=-36.0
```

- 无声音时 5.101 s 结束，符合 `WAKE_MS=5000`；`wav_bytes=0`，不创建上传请求，不产生假 ASR。
- 有声音时 91 ms 触发，持续到连续静音 3 s，6.001 s 结束；`wav_bytes=192044` = 44 B WAV 头 + 192,000 B PCM（6 s × 16 kHz × 2 B）。
- 采集期间不写 GPIO48 WS2812；`micI2S.end()` 后补一帧灭灯。

### 3.9 采集实现中的一次真实缺陷（历史）

首次 `cap` 在打印 `CMD cap` 后无输出，第二次串口也无响应；原因是采集开始时调用了 `rgbLedWrite(GPIO48)`，而 GPIO48 同时是 INMP441 的 BCLK。RMT 抢占该脚后 I2S 无数据，`readBytes` 反复返回 0，跳过循环没有时间上限，导致探针卡死。

修复：

- 采集期间不写 WS2812，只在 `micI2S.end()` 之后补一帧灭灯（与 7K 相同）。
- 跳过 200 ms 稳定期和每个 100 ms 窗口都加时间上限；无数据时打印 `CAPTURE ok=0 reason=mic_no_data` 并退出，不再无限等待。

## 4. 未完成与阻塞

| 项 | 状态 | 阻塞 |
| --- | --- | --- |
| 8B 状态机接回 7K UI | ✅ 已完成 2026-12-09 | 采集/ASR/LLM/TTS/播放已接进 `HOME_THINKING/HOME_SPEAKING`，见 `STAGE7K_RESULT.md` §7 |
| 唤醒词（8W） | ✅ 探针通过 2026-12-10 | WakeNet9 “Hi ESP” 5/5 实际口述命中、约 6 分钟静音无误触发；接回 7K 待做，见 `STAGE8W_RESULT.md` |
| 扬声器耳验 | ✅ 通过 | 用户 2026-12-09 确认听到 `round` 回复：“听到了，清楚” |
| 7J 键盘剩余页 / `NET_AUTO` / 非 Wi-Fi 断电保留 / 恢复出厂 | 未走查 | 恢复出厂为破坏性操作，需用户明确同意 |
| 7K 声音页 | 测试音按需启动 I2S；TTS 播放状态已接 | 音量/静音真实生效，见 `STAGE7K_RESULT.md` §7 |

**解除顺序**：

1. ✅ 扬声器耳验已通过（用户：“听到了，清楚”）；后续若音量异常，再检查 MAX98357A SD 通道、供电与地线。
2. ✅ 8B 的采集、ASR、LLM、TTS、播放状态机已接回 7K 主页（思考/说话状态、错误提示），音频经耳验确认清楚。
3. ✅ 8W 探针已通过（“Hi ESP” 5/5）；唤醒已接回 7K（2026-12-11，见 `STAGE8W_RESULT.md` §7）。
4. 最后再做 7J 剩余触摸走查与恢复出厂（破坏性，需用户在场）。

## 5. 边界

- 不改 Wi-Fi 凭据、不打印 SSID/密码、不打印 Key；探针只输出 `KEY present=1` 和长度桶。
- 不做 `setInsecure()`；TLS 只用 CA bundle。证书/时间失败按 `E_TLS` 处理。
- TTS 只有在 PCM 真实写入 I2S DMA 后才打印 `TTSPLAY ok=1`；未接扬声器/未写入时不得声称“已播放”。
- 一次只跑一轮请求，不并发；ASR 前必须有 VAD 确认的声音，空/过短 transcript 按 `E_ASR`。
- 2026-12-10 起板子烧录的是 7K UI（含直连语音），探针仅用于 A/B 对比；切换固件时 NVS 设置与 Wi-Fi 凭据保留。
- **带 Key 的构建产物是本地敏感文件**：`build/stage8b/*.bin` 不得外发或提交；`.gitignore` 已加入 `build/`。
- 首次 TTS `-11` 是真实网络读超时，不是伪造成功；重试后成功有完整日志。
