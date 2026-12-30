# AGENTS.md — 给接手这个仓库的 AI Agent

> 这是一份“操作手册”，不是项目介绍。目标：让一个没有历史对话的 Agent 在 10 分钟内知道**能改什么、不能改什么、怎么验证、哪里会炸**。
>
> 先读：`README.md` → 本文 → `docs/02-固件开发教程.md` 的相关章节。不要先读 245 KB 的 `.ino`。

---

## 1. 仓库地图

```text
firmware/
  stage1_chip_info/          芯片/Flash/PSRAM 自检
  stage2_wifi/               Wi-Fi STA 测试（需要 wifi_secrets.h）
  stage3_camera_probe/       OV5640 识别/首帧
  stage4_tft_*/              TFT 读 ID/填充/文字
  stage4_touch_*/            XPT2046 探测/扫描/总线
  stage4b_board_io/          板载 LED/按键
  stage4c_camera_stream/     LAN HTTP 预览（需要 wifi_secrets.h）
  stage5_audio_*/            I2S 自环/麦克风/功放
  stage6_home/               开机动画 + 四宫格
  stage7a_bus/               40 MHz + DMA
  stage7b_bands/             16 行脏区
  stage7c_touch/             120 Hz 触摸/手势
  stage7e_desktop/           v2 主页
  stage7f_press/             底栏按压
  stage7g_pages/             页面跳转
  stage7h_mic/               MIC 实时页
  stage7i_settings/          设置页（历史）
  stage7j_home_settings/     设置/键盘基线
  stage7k_home_status/       ★ 主固件：UI + 语音 + 唤醒 + 相机 + 多 Wi-Fi
  stage8b_direct_probe/      直连云端探针
  stage8w_wake_probe/        ESP-SR 唤醒探针
server/                      可选 FastAPI 测试服务
tools/                       配网/串口/字库/模型脚本
docs/                        教程 + reference（脱敏）
hardware/diagrams/           接线/架构图
design/desktop/              UI 设计稿
media/                       教学视频/封面
```

主固件只有一个 `.ino`，但按注释分区。搜索这些符号最快：

| 功能 | 搜索 |
|---|---|
| 显示/脏区 | `flushDirty`, `damageBand`, `drawHome` |
| 触摸 | `touchTask`, `onTouchUp`, `edge_back` |
| 麦克风 | `micTask`, `micStart`, `micLive` |
| 聆听状态机 | `homeListenStart`, `homeListenPoll`, `HOME_ONSET_DBFS` |
| 语音轮次 | `voiceTask`, `voicePhase`, `voicePlayReply` |
| 流式 TTS | `TtsRing`, `ttsStreamReply`, `ttsRingPumpChunked`, `TtsStreamStats` |
| 播放器 | `PcmStreamPlayer`, `finish`, `playBlock` |
| 唤醒 | `wakeTask`, `wakeAfe`, `WAKENET_DETECTED`, `wn9_` |
| Wi-Fi | `wifiWorkerTask`, `wifiProfileTouch`, `WIFI_CONNECT`, `wifiDiagOnEvent`, `WIFI_DISC`, `SCAN_AP` |
| 相机 | `visionIntent`, `visionRequest`, `look` |
| 设置 | `Settings`, `SETTINGS_LOAD`, `prefs` |
| 时钟/天气 | `drawClock15`, `WEATHER_URL`, `TIME tz=CST-8` |

---

## 2. 硬约束（违反就不要提交）

1. **不伪造状态**：没有真实 ASR/LLM/TTS/播放，不得显示“已识别/已播放/已完成”。`TTSPLAY ok=1` 只有在 PCM 真正写入 I2S DMA 后才能记录。
2. **不打印/提交秘密**：Key、Wi-Fi SSID、密码、MAC、个人路径。日志只允许 `present=1`、长度桶、`ip=`、`rssi=`。
3. **TLS 必须校验证书**：禁止 `setInsecure()`；使用 CA bundle；先 SNTP 对时。
4. **GPIO35/36/37 禁止使用**：N16R8 的 octal PSRAM 占用。
5. **GPIO4–18 是摄像头**；GPIO2/48 是板载 LED；GPIO19/20 是原生 USB。
6. **USB 5 V 供电；电池/电机未验证**。不要在没有电源规格时接电池或电机。
7. **插拔摄像头必须断电**。
8. **TFT J1 供电组合**：J1 断开 → VCC 5 V；J1 短接 → VCC 只能 3.3 V。接错会烧屏。
9. **播放期间冻结所有 SPI 刷屏/动画**：`voicePhase == VOICE_PLAY` 时跳过 damage 和 `flushDirty()`。
10. **一次只跑一轮语音**：`VOICE_ASR/LLM/TTS/PLAY` 期间不启动新轮次。
11. **不删业务代码来“修”编译错误**；不引入假数据/假动画。
12. **不修改 `voice_secrets.h`/`wifi_secrets.h`/`server/.env` 的内容**；只读是否存在，或让用户自己填。

---

## 3. 构建与烧录

### 3.1 主固件 FQBN

```text
esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=esp_sr_16,CDCOnBoot=default,UploadMode=default,UploadSpeed=921600,FlashMode=qio,CPUFreq=240
```

### 3.2 命令

```powershell
arduino-cli compile --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=esp_sr_16,CDCOnBoot=default,UploadMode=default,UploadSpeed=921600,FlashMode=qio,CPUFreq=240" firmware/stage7k_home_status
```

```powershell
arduino-cli upload -p COM4 --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=esp_sr_16,CDCOnBoot=default,UploadMode=default,UploadSpeed=921600,FlashMode=qio,CPUFreq=240" firmware/stage7k_home_status
```

- `COM4` 是示例；先枚举串口，不要假设。
- 烧录前关闭串口监视器/其他占用端口的程序。
- 需要 `esp_sr_16` 才能保留 model 分区；切回 `app3M_fat9M_16MB` 会丢唤醒。
- 带 Key 的 `build/` 产物是敏感文件，不要复制/上传/打包。

### 3.3 快速验证

```text
串口 115200：
  STAGE7K_BOOT
  HOME_READY ... status=idle listen=tap
  WIFI_CONNECT ok=1 ip=... rssi=...
```

```text
say 测试一二三
  TTS code=200 ... stream=1 ...
  SOUND_TX_BEGIN ok=1
  TTSPLAY ok=1 ...
```

---

## 4. 运行时架构

| 任务 | 核心/优先级 | 职责 |
|---|---|---|
| Arduino `loopTask` | core 1 | UI、状态机、flush |
| `touchTask` | core 0 / 2 | 120 Hz 采样 |
| `micTask` | core 0 / 2 | 100 ms dBFS |
| `wakeTask` | core 0 | ESP-SR AFE，HOME 空闲时 |
| `voiceTask` | core 0 / 5 | ASR/LLM/TTS/播放编排 |
| `ttsStreamPlayTask` | core 1 / 5 | 环形缓冲消费 → I2S |
| `wifiWorkerTask` | core 0 | 扫描/连接，不阻塞 loop |

共享状态：

- `voicePhase`：`VOICE_IDLE/ASR/LLM/VISION/TTS/PLAY/DONE/ERR`。
- `voiceLevel`、`voiceErrText`：UI 只读快照。
- `micLive`：互斥保护的 dBFS/peak/ac/dc。
- `wakePending`：AFE 只置位，`loop()` 消费。
- `WifiState`：互斥保护；UI 只读。

**不要**在 `loop()` 里做网络/音频/相机阻塞操作；**不要**跨任务直接画屏。

---

## 5. 关键状态机

### 5.1 聆听

```text
IDLE --tap/wake--> LISTENING(wait) --5 s no sound--> IDLE
                         |
                         +-- dbfs > -45 --> LISTENING(speech)
                                                  |
                                    3 s silence / 30 s cap / mic fail
                                                  v
                                             HEARD / MICFAIL
```

常量：`HOME_WAKE_MS=5000`、`HOME_SILENCE_MS=3000`、`HOME_MAX_MS=30000`、`HOME_ONSET_DBFS=-45`、`HOME_SILENCE_DBFS=-50`。

### 5.2 语音轮次

```text
VOICE_IDLE -> VOICE_ASR -> VOICE_LLM -> VOICE_TTS -> VOICE_PLAY -> VOICE_DONE
                    \-> VOICE_ERR (4 s) -> IDLE
```

`HOME_THINKING` 覆盖 ASR/LLM/TTS；`HOME_SPEAKING` 只在 `VOICE_PLAY` 后进入。

### 5.3 页面

`HOME / SETTINGS / NETWORK / WIFI / PASS / SOUND / DISPLAY / SYSTEM / DIAG / MIC`。`goTo()` 记父页，`goBack()` 弹一层；离开 HOME 取消聆听。

---

## 6. 流式 TTS 的硬细节

- 常量：`TTS_RING_BYTES=1 MB`、`TTS_RING_FALLBACK=512 KB`、`TTS_PREBUFFER_BYTES=16 KB`。
- 8 kHz、mono、s16le；约 1.34× 实时。
- 生产者：`ttsRingPumpChunked()` 解析 HTTP chunked；**拷贝长度必须 `min(left, sizeof block)`**。
- 消费者：`ttsStreamPlayTask` 读 ≤512 B，饥饿写静音，累计 `starve_ms`。
- 结束：`PcmStreamPlayer::finish()` 25 ms 淡出 + 静音 + 180 ms 排空。
- 播放期：`voicePhase == VOICE_PLAY` 时 UI 不刷屏。
- 指标：`first_byte_ms`、`first_audio_ms`、`pcm_ms`、`played_ms`、`underruns`、`starve_ms`。
- 失败模式：
  - 只有首字：检查 `stream=1`、chunked 解析、环形缓冲消费。
  - 断断续续：8 kHz？预缓冲？PSRAM 是否 1 MB？`underruns` 是否 >0？
  - “滋”声：播放期是否有 `BLINK`/UI 帧？
  - 尾部破音：`finish()` 是否被绕过？

---

## 7. 内存 / 性能预算

| 项 | 预算/实测 |
|---|---|
| Flash 使用 | 约 2.04 MB / 3 MB（64%） |
| 全局变量 | 约 107 KB（32%） |
| 空闲堆 | 启动约 300 KB；AFE 后约 114 KB |
| PSRAM | 8 MB；TTS 环 1 MB；WAV 最大约 960 KB（30 s） |
| 显示全帧 | 20 带 / 30.8 ms |
| 单带 | 1.56 ms |
| 触摸 | 120–125 Hz，drops=0 |
| 首声 | 约 2.4 s |
| 长文播放 | 28.2 s PCM，0 underrun |

新增大缓冲前先看 `largest_dma`；不要把 4 MB 整段 TTS 缓冲加回来。

---

## 8. 测试矩阵（改完至少跑这些）

| # | 测试 | 通过标准 |
|---|---|---|
| 1 | 编译 | 无 error；记录 Flash/全局占用 |
| 2 | 冷启动 | `HOME_READY`；无 WDT/断言 |
| 3 | 轻点一轮 | `ASR/LLM/TTS 200`、`TTSPLAY ok=1` |
| 4 | 唤醒一轮 | `WAKE` → `HOME_LISTEN why=wake` → 完整轮次 |
| 5 | 长文本 | `first_audio_ms < 3000`、`underruns=0`、`starve_ms=0` |
| 6 | 播放期 UI | 无 `BLINK`/UI 帧；无“滋”声 |
| 7 | 静音 30 min | 无误唤醒、无重启、heap 稳定 |
| 8 | 多 Wi-Fi | 重启按顺序连接；失败回退 |
| 9 | 相机 | `look` → `VISION code=200` |
| 10 | 设置持久化 | 断电后音量/开关保留 |

没有硬件时：至少编译 + 静态检查；在报告里明确“未上板验证”。**不要**把编译通过说成功能通过。

---

## 9. 常见失败签名

| 日志/现象 | 含义 | 先查 |
|---|---|---|
| `LoadProhibited` after `TTS stream chars=` | chunk 拷贝越界/指针损坏 | `take` 条件、`TlsBodyReader` 生命周期、voice 栈 |
| `IDLE0` WDT | 长循环/忙等 | `writeToStream` 替换、加 `vTaskDelay(1)` |
| `TTSPLAY ok=0` | 没写 I2S/静音/失败 | 音量、mute、DMA、`spkI2S` |
| `WIFI_CONNECT ok=0` | 先看上一行 `WIFI_DISC reason=`：`201` 是 SSID 找不到（核对大小写），`202`/`15`/`204` 多为密码错，`210`/`211` 是安全模式阈值 | `WIFI_DISC`、`SCAN_AP … h=`、`WIFI_CONNECT target_h=`、`prov`、RSSI |
| `ASR code=401` | Key 错/缺 | `voice_secrets.h` 是否存在；不要打印 Key |
| `LLM code=403` | 模型无权限/额度 | 控制台/模型名 |
| `CAMERA_INIT_FAIL` | FPC/方向/供电 | 断电重插、`SENSOR_PID` |
| 白屏 | J1/VCC/接线 | 14 针表、5 V、LED 3.3 V |
| 触摸跳 | 地/接触/首接触开路 | 双样本配对、直连 |
| 播放“滋” | 播放期刷屏/触摸 | `voicePhase == VOICE_PLAY` 门控 |

---

## 10. 改动流程

1. **先读**：相关章节 + 现有实现 + 日志；不要凭印象改。
2. **写验收**：一行日志/一个屏幕状态/一个听感。
3. **最小改动**：复用现有任务/状态机；不新开裸任务。
4. **编译**：记录 Flash/全局变量变化。
5. **上板**：冷启动 → 目标功能 → 回归（轻点/唤醒/长文）。
6. **看日志**：确认没有新的 WDT/崩溃/underrun。
7. **更新文档**：`docs/02` 或 `docs/03` 加一条；如果改了硬件/引脚，更新 `docs/01`。
8. **报告**：说清楚“已验证/未验证”，不要模糊。

### 10.1 改 UI

- 先跑 `tools/check_7j_glyphs.py`，确认字模有新增汉字。
- 新文案加到 `S_*` 常量；不要硬编码在绘制函数里。
- 新 damage 区域用 `damageBand()`；播放期自动跳过。
- 新增页面要接入 `pageShow()`、`goTo()/goBack()`、返回手势。

### 10.2 改音频

- 不要改 8 kHz 到 16 kHz 而不重新测吞吐；16 kHz 实测只有 0.62×。
- 不要绕过 `PcmStreamPlayer` 的限幅/淡出。
- 不要空闲常开 `spkI2S`。
- 任何“已播放”日志必须在 I2S 写入之后。

### 10.3 改网络

- 不要打印 SSID/密码。
- 不要 `setInsecure()`。
- 新端点先 `net` 自检；注意 SNTP 对时。
- 长请求放在 voice 任务，不要阻塞 `loop()`。

### 10.4 改唤醒

- 模型分区必须是 `esp_sr_16`。
- AFE 和 `micTask` 不能同时驱动 `micI2S`；用 `wakeI2SOpen` 交接。
- 唤醒只置 `wakePending`，不要在 AFE 任务里直接启动语音轮次。
- 自定义 `wn9_lokumi` 需要 Espressif 训练；没有模型时回退 `wn9_hiesp`。

---

## 11. 文档权威顺序

1. 代码 + 串口日志（最高）
2. `docs/02-固件开发教程.md`
3. `docs/01-硬件与环境.md`
4. `docs/03-常见问题.md`
5. `docs/reference/*`（历史阶段结果，可能有过时口径）
6. `README.md`（概览）

如果文档与代码冲突，以代码和实测日志为准，并更新文档。

---

## 12. 安全/隐私检查清单

- [ ] 没有把 `voice_secrets.h`、`wifi_secrets.h`、`server/.env` 加入包/提交。
- [ ] 没有把 Key/SSID/密码、个人路径写进日志或文档。
- [ ] 没有把带 Key 的 `build/` 产物外发。
- [ ] 没有使用 `setInsecure()`。
- [ ] 没有在未授权情况下接电机/电池。
- [ ] 没有伪造 ASR/LLM/TTS/播放状态。

---

## 13. 什么时候停

- 需要用户提供 Key/Wi-Fi/硬件动作（插线、断电、按键）时，停下来问。
- 需要改硬件/供电/电池时，先确认规格。
- 需要发布/上传/开源推送时，先确认目标仓库和可见性。
- 测试未通过时，不要用“应该可以”结束；给出失败日志和下一步。

---

<sub>Colophon · Agent 操作手册：Lokumi · 2026</sub>
