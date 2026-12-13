# stage7k 主页状态与真实聆听反馈 构建结果（用户已目视验收）

日期：2026-11-27
硬件：ESP32-S3-N16R8，240×320 ILI9341 类 SPI 屏 + XPT2046 触摸；INMP441（BCLK 48 / WS 0 / DIN 3）；MAX98357A 功放线（BCLK 19 / LRC 20 / DIN 45，2535 扬声器未接）；USB 供电，未改线。
固件：`firmware/stage7k_home_status`，Arduino-ESP32 4.0.0（ESP-IDF 6.1.1），40 MHz `spi_master` + DMA；`ESP_I2S` 双控制器（MIC 与功放各一）。
构建：编译 **1,088,760 B（34%）**，全局变量 **60,448 B（18%）**；启动空闲堆 **304,036–304,184 B**（不同复位），最大 DMA 块 **245,748 B**。
板子：COM4，ESP32-S3 rev v2，8 MB PSRAM。
日志：`logs/stage7k_boot.log`（启动）、`logs/stage7k_run.log`（两条聆听路径）。

## 1. 结论

- **主页始终显示当前状态**：`显示 → 主页信息` 关闭时（默认），底部常驻一条小状态卡，位置 `16,266–224,310`，显示状态点 + 标题 + 副标题；机器人仍是唯一的大插画。`主页信息` 打开时沿用旧状态卡 `16,206–224,260`。
- **轻点即可说话**：轻点机器人（`32–208 / 48–214`）、底部状态条（`16–224 / 260–319`）或旧状态卡（`16–224 / 200–264`）都会启动真实 INMP441 采集，不播放假动画。
- **5 秒唤醒窗**：启动后 5 秒内没有达到起始阈值的声音，直接回到“待机中”；不显示“没听清”，不保留任何音频。
- **有声则持续采集**：5 秒内一旦检测到声音，5 秒限制立即失效，继续采集；停止说话后连续静音 3 秒才结束（状态条显示“3/2/1 秒后结束”倒数）。倒数期间再说话会重新计时。
- **30 秒安全上限**：连续有声超过 30 秒时强制结束，避免环境噪声导致永久采集。这是 7K 的工程保护，不是用户要求；参数在 `HOME_MAX_MS`。
- **真实反馈**：嘴巴开合和状态条右侧五根竖条由 `micLive.dbfs` 的实测值驱动；没有声音时保持小点，说话时张开。结束时显示“听到声音 / 再点我一次”约 2.5 秒，然后回待机；麦克风启动失败显示“麦克风不可用 / 检查接线”3 秒。
- **用户验收**：2026-11-27 用户实测并确认“都看到了”——包括“我在听…”、3/2/1 秒倒数和“听到声音”。
- **7K 只改主页交互**：7J 的设置、键盘、Wi-Fi、系统动作、NVS 全部保留；7J 的“主页只保留机器人插画”绝对表述由本阶段的常驻状态条取代，其余以 7J 为准。

## 2. 交互与时序

### 2.1 触发与返回

- 主页右滑进设置的手势不变：`dx >= 64 && |dy| <= 56`，从主页任意位置起手均可；状态条不会吞掉右滑。
- 轻点判定在 `onTouchUp` 的 HOME 分支，先检查是否在脸/状态条/旧状态卡命中区，再调用 `homeListenStart("tap")`。
- 页面切换、返回主页、离开主页都会取消进行中的聆听并停止 I2S；不会在设置页后台继续采集。
- 轻点期间如果麦克风正被 MIC 页占用，日志 `HOME_LISTEN fail=busy`，不排队、不抢占。

### 2.2 状态机

```text
IDLE ──tap──▶ LISTENING(wait) ──5 s 无声──▶ IDLE
                    │
                    └──dbfs > -45──▶ LISTENING(speech)
                                          │
                          ┌───────────────┼───────────────┐
                          │               │               │
                    3 s 静音          30 s 上限       麦克风任务停止
                          │               │               │
                          ▼               ▼               ▼
                       HEARD           HEARD           MICFAIL
                          │               │               │
                     2.5 s 后          2.5 s 后        3 s 后
                          ▼               ▼               ▼
                        IDLE            IDLE            IDLE
```

| 状态 | 标题 / 副标题 | 动效 |
| --- | --- | --- |
| `HOME_IDLE` | 待机中 / 轻点我说话 | 状态点薄荷绿；眨眼正常 |
| `HOME_LISTENING`（等待首声） | 我在听… / 请说话 | 状态点紫；五条随环境电平轻微起伏；嘴巴微张 |
| `HOME_LISTENING`（已检测到声音） | 我在听… / 请继续说 | 状态点薄荷绿；五条和嘴巴跟随实测 dBFS |
| `HOME_LISTENING`（静音倒数） | 我在听… / `3 秒后结束` → `2 秒后结束` → `1 秒后结束` | 五条随电平回落；倒数每秒切换 |
| `HOME_HEARD` | 听到声音 / 再点我一次 | 2.5 s 后回待机 |
| `HOME_MICFAIL` | 麦克风不可用 / 检查接线 | 3 s 后回待机 |
| `HOME_THINKING` / `HOME_SPEAKING` | 思考中… / 请稍等；说话中… / 我在回答 | 直连集成后已可达，见 §7 |
| `HOME_MISSED` | 没听清 / 再点我一次 | 7K 不可达；5 秒无声按用户要求直接待机 |

### 2.3 阈值与计时

| 参数 | 值 | 说明 |
| --- | --- | --- |
| `HOME_WAKE_MS` | 5000 ms | 从轻点到首次有效声音的最大等待；超时直接待机 |
| `HOME_SILENCE_MS` | 3000 ms | 最后一次“有声窗口”之后的静音时长；到点结束 |
| `HOME_MAX_MS` | 30000 ms | 单次持续采集的硬上限（工程保护） |
| `HOME_ONSET_DBFS` | -45 dBFS | 起始阈值；使用 100 ms 窗口的平均 `dbfs`，不是单点 peak，避免轻点瞬态误触发 |
| `HOME_SILENCE_DBFS` | -50 dBFS | 窗口平均高于此值视为“有声”，会刷新静音计时 |

- `micLive` 每 100 ms 更新一次；`homeListenPoll` 以 10 Hz 读取互斥保护的快照并刷新状态卡/嘴巴。
- 静音计时以最后一个 `dbfs > -50` 的窗口为准；倒数显示在 0.25 s、1.3 s、2.3 s 处切换 3/2/1，3.0 s 结束。
- 起始阈值 -45 是当前桌面/麦克风位置下的实测选择；环境噪声约 -56…-60 dBFS。如果后续出现“说话但没触发”，优先调这个常量，而不是加假动画。
- 结束日志同时给出 `peak_dbfs`（本窗口最大值）和 `silence_ms`；`peak_dbfs` 只用于诊断，不参与起始判定。

### 2.4 UI 与字体

- 状态条：`fillRoundRect(16,266,224,310,16)` + `strokeRoundRect`，圆点 `(32,286)`，标题 `11m @ 44,291`，副标题 `9r @ 44,304`；五条 `x0=172, cy=288`。
- 旧状态卡（`homeinfo=1`）：`16,206–224,260`，圆点 `(35,226)`，标题 `48,231`，副标题 `48,247`，五条 `x0=176, cy=233`。
- 嘴巴只在 `LISTENING/SPEAKING` 时开合：`h = 2.5 + clamp(level,0,1) * 6`，中心 `(120,160)`；其余状态保持原微笑。
- 新增字符串：`请继续说`、`3 秒后结束`、`2 秒后结束`、`1 秒后结束`。`tools/gen_settings_font.py` 的 `STRINGS` 已加入；`lumi_font.h` 为 **249 字形**（9R/9M/11M 各 249），`tools/check_7j_glyphs.py` 扫描 7K 结果 `runtime CJK chars: 153`、`missing: none`。
- 所有状态文字都来自真实状态；没有“假播放”“假识别”“假进度”。

### 2.5 实现位置

- 状态变量与常量：`stage7k_home_status.ino` 的 `HOME_WAKE_MS / HOME_SILENCE_MS / HOME_MAX_MS / HOME_ONSET_DBFS / HOME_SILENCE_DBFS`、`homeSpeechStarted`、`homeLastSoundMs`。
- 启停：`homeListenStart()` 复用 7H 的 `micStart()`；`homeListenFinish()`、`homeListenTimeout()`、`homeListenMicFail()` 都调用 `micStop()`，日志统一为 `MIC_STOP`。
- 轮询：`homeListenPoll(now)` 在 `loop()` 中每圈调用；只读 `micLive`，不阻塞 I2S 任务。
- 页面离开：`pageShow()` 在 `prev == PAGE_HOME && page != PAGE_HOME` 时 `homeListenCancel("page")`；回到主页重置 `HOME_IDLE`。
- 7K **不保存 WAV**，只保留 100 ms 的 `MicState`（dbfs/peak/ac/dc）。音频缓冲、上行 ASR 属于 8B/8C。

## 3. 构建、启动与实测证据

### 3.1 编译与烧录

- `arduino-cli compile`：`Sketch uses 1,088,760 bytes (34%)`，`Global variables use 60,448 bytes (18%)`。这次比首版 7K 多 24 B，全部用于边缘命中区判断。
- `arduino-cli upload -p COM4`：esptool 5.3.1，bootloader / partitions / boot_app0 / app 全部 `Hash of data verified`，921600 波特率；`Hard resetting via RTS pin` 后正常启动。
- 字体：`FONTS 9r=249 9m=249 11m=249 mic15=15 mic54=15 glyphs`。

### 3.2 启动日志（`logs/stage7k_boot.log`）

| 行为 | 实测行 |
| --- | --- |
| 启动 | `STAGE7K_BOOT` |
| 芯片 | `CHIP ESP32-S3 rev=2 cores=2` |
| 堆 | `HEAP free=304184 largest_dma=245748` |
| 字体 | `FONTS 9r=249 9m=249 11m=249 mic15=15 mic54=15 glyphs` |
| 设置加载 | `SETTINGS_LOAD ok=1 info=0 blink=1 vol=70 mute=0 auto=1 sleep=0` |
| 首帧 | `HOME_RENDER bands=20 flush_ms=31.16` → `HOME_READY blink_ms=5727 blink=1 info=0 dock=0 status=idle listen=tap` |
| 页面清单 | `PAGE_READY pages=settings/network/wifi/pass/sound/display/system/diag/mic back=edge_back swap=cut frame_bands=20 mic=live listen=live settings=real wifi=sta sound=i2s19/20/45` |
| MIC | `MIC_READY task=mic core=0 prio=2 pins=48/0/3 rate=16000 window_ms=100` |
| Wi-Fi 自动连接 | `WIFI_AUTO saved=1 auto=1` → `WIFI_READY mode=sta sleep=0` → `WIFI_CONNECT ok=1 ip=… rssi=-50` |
| 触摸 | `TOUCH_STATS hz=124/125 drops=0 bus=0 pos=0 down=0` |
| 空闲 | 主页 `UI_STATS … page=home frames=0`（眨眼秒除外） |
| 眨眼 | `BLINK frames=6 bands=18 flush_ms=28.08` |
| 错误 | 无 `SPI_TX_FAIL` / `FLUSH_FAIL` / 重启 / 断言 |

### 3.3 聆听实测（`logs/stage7k_run.log`）

**测试 1：5 秒内无声 → 直接待机**

```text
GESTURE tap x=87 y=125 dur=191ms page=home
HOME_LISTEN start=1 why=tap wake_ms=5000 silence_ms=3000 cap_ms=30000
MIC_I2S_BEGIN ok=1 rate=16000 pins=48/0/3 window_ms=100
MIC_LEVEL seq=1  dbfs=-46.6 peak=-41.2
MIC_LEVEL seq=11 dbfs=-56.3 peak=-49.3
MIC_LEVEL seq=21 dbfs=-57.0 peak=-46.3
MIC_LEVEL seq=32 dbfs=-57.6 peak=-49.2
MIC_LEVEL seq=42 dbfs=-51.1 peak=-45.6
MIC_STOP
HOME_LISTEN timeout=1 ms=5083
MIC_I2S_STOP
```

- 首窗 `-46.6` 是轻点瞬态，平均未过 -45；之后环境稳定在 -56…-57 dBFS，5.083 s 时按规则待机。
- 没有 `speech=1`，没有保存音频。

**测试 2：说话 → 持续采集 → 3 秒静音结束**

```text
GESTURE tap x=103 y=127 dur=71ms page=home
HOME_LISTEN start=1 why=tap wake_ms=5000 silence_ms=3000 cap_ms=30000
MIC_I2S_BEGIN ok=1 rate=16000 pins=48/0/3 window_ms=100
MIC_LEVEL seq=49 dbfs=-48.0 peak=-42.3
MIC_LEVEL seq=59 dbfs=-56.5 peak=-47.8
MIC_LEVEL seq=69 dbfs=-37.2 peak=-30.5
HOME_LISTEN speech=1 dbfs=-39 at_ms=2418
MIC_LEVEL seq=80  dbfs=-40.0 peak=-34.4
MIC_LEVEL seq=90  dbfs=-59.1 peak=-51.0
MIC_LEVEL seq=101 dbfs=-60.0 peak=-51.7
MIC_LEVEL seq=111 dbfs=-60.0 peak=-51.5
MIC_STOP
HOME_LISTEN done=1 heard=1 peak_dbfs=-39 ms=7093 silence_ms=3075 end=silence
MIC_I2S_STOP
HOME_LISTEN idle=1
```

- `speech=1` 在第 2.418 秒，之后采集继续到 7.093 秒，**超过 5 秒没有被截断**。
- 最后有声窗口之后静音 3.075 秒，`end=silence`；`peak_dbfs=-39`，随后 2.5 秒显示“听到声音”，再 `idle=1`。
- `seq` 是 100 ms 窗口计数，不是秒；`ms=` 才是真实毫秒。
- 用户目视确认“我在听…”、3/2/1 秒倒数和“听到声音”都正常显示。

### 3.4 触摸与稳定性

- 两条测试期间 `TOUCH_STATS` 为 124–125 Hz，`drops=0`、`bus=0`；无重启、无 Guru/断言、无 `SPI_TX_FAIL`/`FLUSH_FAIL`。
- 聆听时 I2S 启动，板载 WS2812（GPIO48）会随机闪；`MIC_STOP` 后熄灭，这是 7H 已记录的硬件事实。

### 3.5 设置/键盘走查中的边缘命中修复（2026-11-27）

走查时用户多次点在卡片/键位的可见边缘外 2–16 px（例如密码页 `x=8`、设置页 `y=43`、Wi-Fi 页 `x=15 y=44`），旧命中区按可见卡片精确判断，导致“看到了但点不中”。固件已统一加入边缘容差，视觉布局不变：

- 密码键盘：最左/最右键（含 `取消`/`确定`、`Aa`、`删除`）的命中 x 范围扩到 `0–239`；中间键仍是精确键框，避免相邻键重叠。
- 设置首页、网络页、系统页、显示页：行命中 x 为 `0–239`，第一行从 `y=40` 起（卡片仍从 `x=16/y=48` 画）。
- Wi-Fi 页：`扫描` 从 `x=0` 起，`忘记` 到 `x=239`，网络列表整行可点。
- 声音页：音量轨道 `x=0–239`，减号/加号分别到左右屏幕边。

修复后的编译/烧录为 1,088,760 B；`logs/stage7k_settings_run4.log`、`run5.log` 是修复后会话。

已取得的 Wi-Fi 证据：

```text
WIFI_SELECT open=1 keyboard=0
WIFI_CONNECT begin=1
WIFI_CONNECT ok=1 ip=<IP> rssi=-52
WIFI_SAVE ok=1
```

```text
WIFI_PASS submit=1
WIFI_CONNECT ok=0 reason=6
```

- `reason=6` 是设备端真实认证拒绝；这次密码页只记录到两三次字母键，随后即提交，未使用正确密码，不能据此判定 Wi-Fi 密码通路失败。
- 重新烧录后自动连接验证了保存与断电保留：`WIFI_AUTO saved=1 auto=1` → `WIFI_CONNECT ok=1 ip=<IP> rssi=-43` → `WIFI_SAVE ok=1`。最后一次复位又得到 `WIFI_AUTO saved=1 auto=1` → `WIFI_CONNECT ok=1 ip=<IP> rssi=-48`（`logs/stage7k_reset_run5.log`）。
- 键盘只验证到 `Aa → KB_LAYOUT mode=1`；`123`、`#+=`、`ABC` 三页未按用户要求继续（用户选择先跳过）。密码页 `取消` 在 `x=8` 命中已验证，`确定` 未再提交。
- 走查期间 Wi-Fi 页 `扫描` 在 `x=8 y=123` 命中（`WIFI_SCAN found=20 kept=16`），开放网络连接成功并保存；加密网络可打开密码页。设置首页、网络页、声音页和返回链可达；声音页进入/退出时 `SOUND_TX_BEGIN` / `SOUND_TX_STOP` 正常。
- 仍未完成：键盘 `123/#+=/ABC`、`NET_AUTO` 开关、恢复出厂（破坏性）、非 Wi-Fi 设置断电保留。系统页恢复默认/重启、诊断页设备信息/MIC 返回已完成。设备走查结束后已换烧 `stage8b_direct_probe`；NVS 设置与 Wi-Fi 凭据保留。

## 4. 验收口径

- **已由用户目视验收**：主页状态条、轻点进入“我在听… / 请说话”、说话时嘴巴和五条反应、停止后 3/2/1 倒数、“听到声音”、超时回待机。
- **部分走查（2026-11-27）**：右滑进设置、设置/网络/声音页与返回链、Wi-Fi 扫描、开放网络连接/保存/断开、开机自动连接、密码页取消已实测；键盘只验证 `Aa`（`mode=1`），`123/#+=/ABC` 未测；系统页恢复默认/重启、诊断页设备信息与 MIC 返回已实测；`NET_AUTO`、非 Wi-Fi 设置断电保留、恢复出厂仍未测。7K 没有改动这些业务逻辑，但走查中补了边缘命中区。
- **仍未实现**：唤醒词、相机按需调用。WAV 缓冲、上行 ASR、LLM、TTS 播放已在 §7 的直连集成中实现。

## 5. 边界与已知限制

- **触发是轻点，不是唤醒词**：`HOME_READY … listen=tap`；未来 ESP-SR 的 WAKE 事件应调用同一个 `homeListenStart()`，UI 不需要重写。
- **只做电平/状态，不保存音频**：7K 没有 WAV 缓冲、没有上传；`micLive` 只有 dBFS/peak/ac/dc。8B/8C 接入后才会有真实音频缓冲与上行。
- **30 秒上限是工程保护**：用户要求“有声就一直获取”，但环境噪声可能长期高于 -50 dBFS；`HOME_MAX_MS=30000` 防止 UI 永久停在聆听态。若产品需要更长单轮，可调大或改为可配置。
- **阈值依赖房间/麦克风位置**：起始 -45、静音 -50 来自当前桌面实测；换房间、加扬声器或改增益后需重新测。不要用假数据掩盖未触发。
- **轻点瞬态不应当作说话**：首窗 peak 可能到 -41，但平均 -46.6；起始判定用平均 `dbfs`，所以轻点本身不会启动持续采集。
- **LED 闪烁**：INMP441 BCLK 在 GPIO48，与 WS2812 共用；只在聆听时闪，停采后灭。BOOT 键在聆听期间不可用（GPIO0 = WS），8W 常听会放大这个问题。
- **扬声器与播放**：扬声器已接；7K 直连后 TTS 走真实 I2S DMA（`TTSPLAY ok=1` 才记录播放），声音页测试音按需启动通道，音量/静音生效；见 §7。
- **NVS/密钥不变**：7K 不新增 NVS 键，不打印 SSID/密码，不接触 `voice_secrets.h`/`server/.env`；7K 本身不持 Key。产品直连的 Key 由 8B 探针从设备本地 `voice_secrets.h` 读取（git-ignored，不打印/不上屏）。
- **设置入口无视觉提示**：主页只有机器人和底部状态条；右滑进设置仍是隐藏手势，首次使用需要知道。

## 6. 与后续阶段的关系

- **8W 唤醒**：WAKE 事件已接到 `homeListenStart("wake")`（2026-12-11，§8）；`HOME_LISTENING` 的 5 秒窗、3 秒静音端点和 30 秒上限直接复用。`srmodels.bin` 已于 2026-12-10 安装；8W 探针已通过（`esp_sr_16` + Hi ESP，5/5，见 `STAGE8W_RESULT.md`）；只剩 GPIO48/LED 产品期方案与真人唤醒统计。
- **8B 音频缓冲**：在本状态机进入 `LISTENING(speech)` 后开始写 PSRAM WAV，在 `done` 时封口；注意 30 秒上限对应约 960 KB（16 kHz × 16-bit × 30 s），仍低于服务端 1 MB 请求体上限，但需要按实际端点截断。
- **8C 上行 ASR**：`done=1` 后上传 WAV；`HOME_THINKING` 显示“思考中…”，返回文本后再进入 `HOME_SPEAKING`。
- **8D/8E 对话与 TTS**：`HOME_SPEAKING` 的“说话中… / 我在回答”已预留；等 2535 扬声器接好并实测后再启用，不能提前显示“正在播放”。
- **设置页**：唤醒开关、聆听窗口/VAD 阈值/麦克风增益等参数，等 8B/8C 确定真实管线后再接入，避免空开关。

## 7. 直连语音集成与音频修复（2026-12-09 集成，2026-12-10 音频确认）

7K 已把 8B 的直连链路接回主页状态机：轻点 → 真实采集 → ASR → LLM → TTS → I2S 播放。构建 **1,313,516 B（41%）**，全局变量 **62,240 B（18%）**；带 Key 的构建产物是本地敏感文件，不提交、不外发。

### 7.1 集成内容

- 轻点/5 秒窗/3 秒静音/30 秒上限沿用 §2；`done=1` 后不再只显示“听到声音”，而是进入真实轮次：`VOICE_ASR → VOICE_LLM → VOICE_TTS → VOICE_PLAY → VOICE_DONE`，失败进入 `VOICE_ERR`。
- UI：`HOME_THINKING`（思考中… / 请稍等）覆盖 ASR/LLM/TTS；`HOME_SPEAKING`（说话中… / 我在回答）只在 `VOICE_PLAY` 出现后进入；`HOME_ERROR` 显示短 ASCII 错误码（`E_NET/E_ASR/E_LLM/E_TTS/E_PLAY/E_TIMEOUT`）4 秒；一轮结束回到 `HOME_HEARD` 2.5 秒。
- 声音页的音量/静音真实作用于播放增益；`settings.mute=1` 或音量为 0 时不写 PCM，不冒充“已播放”。
- 一次只跑一轮；TTS PCM 存 4 MB PSRAM，16 kHz mono→L/R 写 I2S；播放结束立即 `spkI2S.end()`。
- 网络：`NetworkClientSecure` + CA bundle，无 `setInsecure()`；SNTP 先对时；连接 8 s、ASR/LLM 15 s、TTS 首字节 8 s、整轮 35 s；首字节前 5xx/传输错误重试一次，TTS 开始后不重试。

### 7.2 一轮真实闭环（`logs/stage7k_voice_round1_raw.log`）

```text
HOME_LISTEN start=1 why=tap
HOME_LISTEN speech=1 dbfs=-41 at_ms=2016
VOICE wav=1 data=220288 trim_ms=1816 onset_ms=2016 rec_ms=6884
ASR code=200 ms=2521 text_len=21          → “好，现在几点？”
LLM code=200 ms=3231 reply_len=57         → “现在的时间是下午3点15分哦，阳光正好呢！”
TTS code=200 first_ms=769 total_ms=2318 bytes=154798 pcm_ms=4837 peak=17808
SOUND_TX_BEGIN ok=1
HOME_TALK start=1
TTSPLAY ok=1 bytes=154798 pcm_ms=4837 ms=4845 vol=70 mute=0
VOICE round done=1 ms=13702
HOME_TALK done=1
```

- 播放写入 4.845 s，与 PCM 4.837 s 一致，说明是实时 DMA 播放；`HOME_TALK start=1` 只在 `VOICE_PLAY` 出现后记录，`HOME_TALK done=1` 只在任务真正完成后记录。
- 串口原始日志中的中文按 GBK 解码后核对；固件不打印 Key、SSID/密码。

### 7.3 音频缺陷与修复

**测试音破音（已修复）**：声音页进入时调用 `spkBegin()` 留下空闲 I2S TX 通道，下一次写入被破坏；改为点“测试音”才 `spkBegin()`、写完立即 `spkI2S.end()`。用户确认测试音“干净了”。

**语音播放“杂音、模糊不清”（已修复并耳验）**：同一接线烧 8B 探针播放干净（`TTSPLAY ok=1 ms=3570`，用户“干净清楚”），排除硬件/接线；7K 在显示初始化前、后与全部初始化后播放测试音均干净，排除初始化顺序。定位到运行时播放路径后一并做了三处修改：

1. `voiceTask` 原在 core 0 优先级 1，易被同核任务抢占 → 提到 5。
2. 播放期间主页每 80 ms 重绘状态条/表情，显示 DMA 与 PSRAM 读取争用 → `HOME_SPEAKING` 期间冻结动画与眨眼，只保留状态切换那一帧；进行中的眨眼收尾一次后暂停到下一轮。
3. TTS 峰值 17,808 × 音量 0.7 = 12,466，高于 8B 耳验干净的 8,743 → 按 `9000/peak` 限制增益上限；音量 30 时实际仍按 0.3，上限不生效。

修复后构建 1,313,516 B。2026-12-10 两轮耳验：音量 **30** 下确认“清楚”；把音量调到 **71** 后再跑一轮（`logs/stage7k_voice_round4.log`），`TTS code=200 bytes=138158 pcm_ms=4317 peak=30112`，增益被 `9000/peak` 压到约 **0.30**，`TTSPLAY ok=1 bytes=138158 pcm_ms=4317 ms=4320 vol=71`，用户确认“清楚”。峰值封顶首次实际生效，大音量档也通过。启动日志 `logs/stage7k_boot_audiofix.log`：`VOICE mem … ok=1`、`WIFI_CONNECT ok=1`；音量随后由用户在声音页改为 71（`SETTINGS_SAVE key=vol value=71 ok=1`）。

### 7.4 对前文口径的更新

- §2.2 表中 `HOME_THINKING/SPEAKING` 不再是“不可达钩子”；本轮已真实进入并留下 `HOME_TALK start/done`。
- §4 中“未实现”的 WAV 缓冲、上行 ASR、LLM、TTS 播放已由本节完成。
- 声音页不再只是 I2S 计数：测试音与 TTS 共用 `spkI2S`，音量/静音生效。

## 8. 唤醒入口接入（2026-12-11）

7K 现已在 HOME 空闲时常开 ESP-SR AFE/WakeNet9 “Hi ESP”。检测到 `WAKENET_DETECTED` 后，AFE 任务释放 `micI2S` 并置 `wakePending`；`loop()` 调用原有 `homeListenStart("wake")`，因此唤醒与轻点共用同一个 5 秒窗、3 秒静音端点、PSRAM WAV 与 ASR/LLM/TTS 轮次。实现细节、I2S 交接、`reset_buffer()` 修复与实测日志见 `docs/STAGE8W_RESULT.md` §7。

- 编译 **1,942,804 B（61%）**、全局 95,624 B（29%）；`esp_sr_16`，model 分区校验通过。
- 启动 `WAKE_READY model=wn9_hiesp chunk=512 ch=1 heap=179912`；空闲 AFE 打开后约 114 KB heap，Wi-Fi/Key/VOICE 缓冲保留。
- 合成测试音实测 `WAKE n=1..3` → `HOME_LISTEN start=1 why=wake` → 一轮 `ASR/LLM/TTS 200` + `TTSPLAY ok=1` → `HOME_LISTEN idle=1` → `WAKE_I2S on=1`；日志 `logs/stage7k_wake_boot3.log`。
- 唤醒只在主页空闲生效；设置/MIC 页与语音轮次期间 AFE 暂停。轻点路径已于 2026-12-13 物理复测通过（`GESTURE tap x=151 y=153`，完整 ASR/LLM/TTS + `TTSPLAY ok=1`）。

## 9. 功能补齐（2026-12-13）

相机按需视觉、多 Wi-Fi 与自定义唤醒词槽位已在上板固件中实现，构建 2,032,528 B（64%）、全局 107,332 B（32%）。相机串口 `look` 已实测（原 `Qwen/Qwen2-VL-72B-Instruct` 对该 Key 返回 403，改用 `Qwen/Qwen3-VL-8B-Instruct` 后 `code=200 ms=3724`）；多 Wi-Fi 旧网络迁移与自动连接已通过，测试网络待隐藏输入；`wn9_lokumi` 槽位已就绪但模型需 Espressif 定制训练。详细证据、记忆容量与待办见 `docs/STAGE7K_FEATURES_RESULT.md`。

2026-12-13 后续（构建 2,044,708 B / 64%，全局 107,332 B）：主页顶栏加入 CST-8 时间（SNTP，15 px 字体缺冒号字形，手绘两点显示 `HH:MM`）与兰州实时天气（Open-Meteo，无 Key），启动 `TIME tz=CST-8 ntp=1`、`WEATHER ok=1 temp=1 code=3`。TTS 先改为边收边播，修复 `HTTPClient::writeToStream()` 分块头忙等导致的 IDLE0 看门狗重启；随后按用户要求改为**单请求流式**：整条回复一次 `stream:true` 请求（8 kHz，实测 1.34× 实时），voice 任务写入 1 MB PSRAM 环形缓冲，`ttsplay` 任务并行写 I2S，约 1 s 预缓冲后开始；结尾 25 ms 淡出并排空 DMA，播放期间冻结全部 SPI 刷屏以消除偶发“滋”声。串口 TTS-only `say2` 实测 `first_byte_ms=1143 first_audio_ms=2445 total_ms=30800 bytes=450522 pcm_ms=28157 played_ms=28157 underruns=0 starve_ms=0`，`TTSPLAY ok=1`、无看门狗，用户听感“完美”。麦克风入口整轮待真人复测；详见 `docs/STAGE7K_DESKTOP_INFO_RESULT.md`。
