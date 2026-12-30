# 7K 桌面时间/天气与流式 TTS

更新：2026-12-13
固件：`firmware/stage7k_home_status/`（当前烧录版本）
构建：2,044,708 B（app 分区 64%），全局 107,332 B（32%），本地剩余 220,348 B
分区：`esp_sr_16`
启动：`WIFI_CONNECT ok=1` → `TIME tz=CST-8 ntp=1` → `WEATHER ok=1 temp=1 code=3`；
`VOICE mem wav=960044 req=960556 tts=stream ok=1 psram_free=6451328`。

本文覆盖主页顶栏的时间/兰州天气、单请求流式 TTS（PSRAM 环形缓冲）、播放期刷屏冻结与结尾淡出，以及改造中复现并修复的看门狗重启和栈溢出。**已验证**与**待真人复测**分开标注。

## 1. 主页顶栏：时间 + 兰州天气

### 1.1 显示

- 顶栏左侧：CST-8（UTC+8，无夏令时）本地时间，`HH:MM`，15 px 字体，基线 y=25，x=16。
  `lumi_font_15r` 只有数字和少数符号，没有冒号字形；`drawClock15()` 在时与分之间手绘两个圆点，
  否则 `14:28` 会渲染成 `1428`（缺失字形被跳过）。
- 顶栏右侧：`兰州 <天气> <温度>°C`，9 px 字体，右对齐 x=224，基线 y=24。
- 未拿到数据时显示 `--:--` / `兰州 --`，不编造时间或天气。
- 天气代码按 WMO 映射为字体已有汉字：晴 / 多云 / 阴 / 雾 / 雨 / 雪 / 雷雨；未知代码显示 `--`。
- 顶栏占 y=0…31（第 0、1 两条带），在机器人光晕（圆心 120,122，半径 88，顶部 y=34）之上，不重叠。
  时间 x 范围约 16…54，天气约 150…224，两者不重叠。

### 1.2 数据来源

| 项 | 值 |
| --- | --- |
| 时间 | SNTP：`ntp.aliyun.com`、`cn.pool.ntp.org`、`pool.ntp.org`；`configTzTime("CST-8", ...)` |
| 天气 | Open-Meteo `https://api.open-meteo.com/v1/forecast`，无需 Key |
| 坐标 | 兰州 36.0611 N, 103.8343 E |
| 字段 | `current=temperature_2m,weather_code`，`timezone=Asia/Shanghai` |
| 刷新 | 成功 15 分钟；失败 60 秒后重试 |
| TLS | `useBuiltinCACertBundle()`，无 `setInsecure()` |
| 请求头 | `preparePublic()` 不添加 `Authorization`；Key 不会发给 Open-Meteo |

SNTP 在**首次 Wi-Fi 连接成功后**启动（`wifiTryConnect()` 内），不能在 `setup()` 里提前调用：
`configTzTime()` 会走到 `esp_netif_init()`，Wi-Fi netif 尚未初始化时触发 `ESP_ERROR_CHECK` 断言并重启。
首版固件因此在 `WAKE_READY` 后循环重启；`logs/stage7k_timeweather_boot1.log` 保留了 backtrace。

天气任务 `weatherTask`（core 0，优先级 1，栈 10,240 B）只在 Wi-Fi 已连接且时钟有效时抓取；
结果写入 `weatherTemp/weatherCode/weatherValid`，最后 `weatherRev++`，UI 只读这些标量。

### 1.3 重绘策略

- `loop()` 只在 `PAGE_HOME` 检查：分钟数变化或 `weatherRev` 变化时 `damageRect(0, 0, TFT_W-1, 31)`。
- 只重绘顶部两条带，不触发整页 20 带刷新。
- **PCM 播放期间延迟所有重绘**：`voicePhase == VOICE_PLAY` 时不处理分钟/天气/眨眼/诊断 damage，
  也不 `flushDirty()`；播放结束后一次性补刷。这块板子上 SPI 刷屏会串进喇叭，是“偶发滋一下”的来源。
- 实测：`WEATHER ok=1` 后紧跟 `UI_STATS ... frames=1 bands=2`；随后空闲仍为 `frames=0`。

### 1.4 已验证

```text
WIFI_CONNECT ok=1 ip=<IP> rssi=-31
TIME tz=CST-8 ntp=1
WEATHER ok=1 temp=1 code=3
```

- `profiles=2 legacy=0`，`try=0` 连接测试网络；旧网络保留为 profile 1。
- 天气抓取成功说明 SNTP 已给出有效时间（任务以 `time(nullptr) > 1700000000` 为前置条件）。
- 启动后持续运行，触摸 124–125 Hz、`drops=0`，无看门狗/backtrace。
- 字体重新生成：260 字形（新增 兰州 晴 多云 阴 雾 雨 雪 雷雨 °），`tools/gen_settings_font.py`；启动打印 `FONTS 9r=260 9m=260 11m=260`。

### 1.5 待目视

- 用户确认顶栏时间与天气位置、字号、遮挡情况。
- 跨分钟自动跳变（只刷顶部两条带）。
- 15 分钟后自动刷新天气（当前只验证了首次抓取）。

## 2. TTS 逐句流水线

### 2.1 问题与速率测量

最终实现是**单请求流式**：整条回复一次 `POST`（`stream:true`，8 kHz），voice 任务把
chunked PCM 追加到 1 MB PSRAM 环形缓冲，`ttsplay` 任务并行取出发往 I2S；缓冲到约 1 s
就开始播放，不等整句/整段合成。早期“边收边播”直接写 90 ms I2S DMA，实测 CosyVoice2 在
16 kHz chunked 响应里只送来 **0.62–0.8× 实时**，缓冲很快被放空，听感“断断续续”；8 kHz
把相对实时提高到 1.34×，环形缓冲再吸收突发抖动。

`ttsrate` 串口命令对同一句做了采样率对比（`logs/stage7k_ttsrate2.log`）：

| 采样率 | 首字节 | 下载耗时 | 字节数 | PCM 时长 | 相对实时 |
|---|---|---|---|---|---|
| 16 kHz | 2057 ms | 6354 ms | 125,356 B | 3917 ms | 0.62× |
| 8 kHz | 611 ms | 2860 ms | 61,398 B | 3837 ms | **1.34×** |

CosyVoice2 原生支持 8 kHz 输出；字节减半、合成也更快，这是逐句流水线能连续播放的前提。
TTS 请求改为 `response_format:"pcm"`、`sample_rate:8000`、`stream:false`。

### 2.2 单请求流式与 PSRAM 环形缓冲

- 整条回复一次请求：`response_format:"pcm"`、`sample_rate:8000`、`stream:true`；
  不再按句切分，也没有句间等待。
- voice 任务（core 0）解析 chunked 体，每块最多 512 B 写入 1 MB PSRAM 环形缓冲
  （`head/tail/len` + mutex）；环满时生产者等待，形成背压。
- `ttsplay` 任务（core 1，优先级 5）从环中每次取 ≤512 B 写 I2S；缓冲达到
  `TTS_PREBUFFER_BYTES = 16 KB`（约 1 s）即开始播放，短回复在流结束后立即播放。
- 流未结束时环空：写入 512 B 静音喂住 DMA 并累计 `starve_ms`，避免 DMA 重放旧块产生爆音。
- `PcmStreamPlayer` 把 mono 复制为 L/R、256 帧一块，按块峰值做包络限幅（快速攻击、约 0.7 s
  释放，峰值上限 9000）；第一块真正写入 I2S 后才置 `voicePhase = VOICE_PLAY`。
- 播放结束 `finish()` 先把最后采样在 25 ms 内淡到 0，再写约 64 ms 静音并等 180 ms 让 DMA 排空，
  最后才 `spkI2S.end()`——直接停通道会截断最后一个 DMA 块并产生“破音”。
- **播放期间冻结全部显示刷新**：`voicePhase == VOICE_PLAY` 时不处理眨眼、分钟时钟、天气、
  诊断等 damage，也不 `flushDirty()`；SPI 刷屏会串进喇叭，是偶发“滋”声的来源。
- 网络侧：`HTTPClient::setReuse(true)` 复用同一 TLS 连接；Wi-Fi 连接成功后 `WiFi.setSleep(false)`。
- 日志字段：`first_byte_ms`、`first_audio_ms`、`total_ms`、`bytes`、`pcm_ms`、`played_ms`、
  `underruns`、`starve_ms`、`peak`，以及 `TTS chunks=… gap_ms=… max_gap_ms=…`。

### 2.3 历史：旧流式路径的看门狗重启

**复现**

2026-12-13 两次真人/AI 测试轮均在 LLM 回复后、TTS 开始约 5 秒触发：

```text
SOUND_TX_BEGIN ok=1 rate=16000 pins=19/20/45
E task_wdt: Task watchdog got triggered. - IDLE0 (CPU 0)
E task_wdt: CPU 0: voice
Backtrace: ... HTTPClient::writeToStream ... Stream::readStringUntil
           ... NetworkClientSecure::read ... lwip_read ...
```

符号化结果落在 `HTTPClient::writeToStream()` 的 chunked 分支：每读一个 chunk 头都会调用
`Stream::timedRead()`，它在等下一块数据时**忙等且不让出 CPU**。CosyVoice 按实时速度合成，
块间间隔可超过 5 秒任务看门狗，于是 IDLE0 饿死并 abort。

**修复**

- 新增 `TlsBodyReader`：仅在有解密字节时 `read()`；没有数据时 `vTaskDelay(1)`，主动让出 IDLE0 和 Wi-Fi 任务。
- 新增 `ttsPumpChunked()`：自己解析 `Transfer-Encoding: chunked`（块大小、块数据、尾随 CRLF、0 块与 trailer），
  块数据直接喂给 `PcmStreamPlayer`。
- 新增 `ttsPumpIdentity()`：非 chunked 响应按 `Content-Length` 读取；`Content-Length` 缺失时读到连接关闭。
- `ttsStreamRequest()` 通过 `collectHeaders({"Transfer-Encoding"})` 判断 chunked；
  若响应头缺失但 `getSize() < 0`，仍按 chunked 处理。
- `sntpStart()` 从 `setup()` 移到 Wi-Fi 连接成功之后（见 §1.2）。

中途曾实现逐句流水线（两句切分、两个 512 KB 槽、首句 4 s 预卷）：`say8` 达到
`starve_ms=0`，但首声 6.7 s。按要求“全部内容都给 TTS、边传边继续”后改为单请求流式。
首版流式泵把 `take = left > sizeof block ? left : sizeof block` 写反，大于 512 B 的
chunk 被整块读进 512 B 栈缓冲，`say9`/`say10` 均触发 `LoadProhibited`（溢出覆盖了
`TlsBodyReader` 的 `client` 指针）；修正为单块最多 512 B 后 `say11`/`say12` 通过。

### 2.4 验证结果

串口 `say` / `say2` 为 TTS-only（不经麦克风）验证：

- **流式最终版（`logs/stage7k_say12.log`）**：`TTS stream chars=378`，
  92 个 chunk，`gap_ms=5329 max_gap_ms=827`；
  `first_byte_ms=1143 first_audio_ms=2445 total_ms=30800 bytes=450522 pcm_ms=28157
  played_ms=28157 underruns=0 starve_ms=0`；`TTSPLAY ok=1 ms=28355`，`SAY done ok=1`。
  播放窗口内无 `BLINK`/`UI_STATS` 帧（`SOUND_TX_BEGIN` 到 `SOUND_TX_STOP` 之间），
  无看门狗、无重启。
- 前一轮 `say11`：`bytes=431322 pcm_ms=26957 played_ms=26957 underruns=0 starve_ms=0`，
  `first_audio_ms=2469`；同样完整播放。TTS 每次输出时长会有约 1–2 s 波动。
- 8 kHz 采样率对比（`logs/stage7k_ttsrate2.log`）：16 kHz 0.62× 实时，8 kHz 1.34×。
- 旧流式路径（16 kHz，无环形缓冲）：短句 4.597 s、长文 27.037 s 均完整播放
  （`played_ms == pcm_ms`、0 underrun），但块间仍会出现低于实时的空档。
- 先前“只有首字”与旧路径在 `SOUND_TX_BEGIN` 后约 5 秒的 IDLE0 看门狗重启一致
  （听到第一个字后设备已重启，所以后续静音）。
- 结论：单请求流式 + 1 s 预缓冲 + 8 kHz 同时满足首声快（约 2.4 s）与连续播放；
  `starve_ms=0`、`played_ms == pcm_ms`、0 underrun。结尾淡出让 DMA 排空，消除收尾“破音”；
  播放期冻结刷屏消除偶发“滋”声。用户 2026-12-13 听感反馈“完美”。
- 待真人说一轮 “Hi ESP + 你是谁”，确认麦克风入口整轮（ASR/LLM/流式 TTS）与原音量设置。

## 3. 人设

- `SYSTEM_PROMPT`：`你是信工学院的桌面 AI 助手，可以为大家解决问题。用简短、自然的中文口语回答，最多120字。不要输出GPIO、命令、代码或任何硬件操作指令，不要假装已经操作了硬件。`
- `VISION_SYSTEM_PROMPT` 同样以“信工学院的桌面 AI 助手 Lokumi”开头。
- 真实验证：一轮 `LLM code=200 reply_len=142`，回复原文为
  “我是信工学院的桌面AI助手，可以帮你解答问题，比如学习、实验、课程安排等。有什么需要帮忙的吗？ 😊”。
- 人设编译进固件，复位/掉电后仍生效；不改 NVS。

## 4. 产物

- 构建：`logs/stage7k_timeweather_build1.log`（前向声明缺失，失败）、`build2.log`（成功）、
  `build3.log`（SNTP 延后修复后成功）。
- 烧录：`logs/stage7k_timeweather_upload1.log`、`upload2.log`。
- 启动：`logs/stage7k_timeweather_boot1.log`（SNTP 提前启动导致的重启循环，已修）、
  `boot2.log`（当前固件：时间/天气/无重启）。
- 流式重启复现：`logs/stage7k_stream_voice1.log`。
- 串口 TTS-only 验证：`logs/stage7k_say1.log`（短句）、`say2.log`（长文）、
  `say3.log`（流式空档统计）、`say4.log`（首版逐句流水线）、`say5.log`/`say6.log`
  （16 kHz + 复用/关省电）、`say7.log`（8 kHz 无预卷）、`say8.log`（8 kHz + 4 s 预卷）、
  `say9.log`/`say10.log`（流式首版，栈溢出崩溃）、`say11.log`/`say12.log`（修复后完整流式，
  `starve_ms=0`）；采样率对比 `logs/stage7k_ttsrate1.log`、`ttsrate2.log`。
  命令说明见 §2.4。
- 字体：`firmware/stage7k_home_status/lumi_font.h`（260 字形）、`design/desktop/08–11` 预览。
- 相关文档：`docs/STAGE7K_FEATURES_RESULT.md`（多 Wi-Fi/视觉/记忆容量）、
  `docs/STAGE7K_RESULT.md` §7（直连语音与音频基线）。

## 5. 边界

- Open-Meteo 请求只含经纬度与字段名，不含 Key、SSID、设备标识或用户内容。
- 时间/天气失败只显示占位符，不伪造数据。
- TTS 仍以实际 I2S 写入为准；本轮修复不改变 `TTSPLAY` 判定。
- 未改 GPIO、未接电池、未做整机供电变更。
