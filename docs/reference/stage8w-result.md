# Stage 8W：唤醒词探针结果（2026-12-10）

目标：在 `esp_sr_16` 分区上用 INMP441 验证 ESP-SR WakeNet9 “Hi ESP”，只打印 `WAKE`，不改 7K UI。

## 1. 固件与烧录

| 项 | 值 |
| --- | --- |
| 固件 | `firmware/stage8w_wake_probe/` |
| 分区 | `esp_sr_16`（app0 `0x10000/3M`，model `0xC10000/0x3E0000`） |
| 编译 | **1,028,681 B（32%）**，全局 **56,828 B（17%）** |
| 模型 | `wn9_hiesp` + `mn7_en` + `vadnet1_medium` + `fst`，3,340,296 B，烧到 `0xC10000`，esptool 校验通过 |
| 日志 | `logs/stage8w_build2.log`、`logs/stage8w_upload2.log`、`logs/stage8w_boot2.log` |

切换分区保留了 `nvs / otadata / app0 / app1` 的偏移，NVS 与 Wi-Fi 凭据未动；原 9.875 MB FAT 被 6 MB SPIFFS + 3.875 MB model 取代。

## 2. 实现要点

- 直接调用 esp-sr AFE API：`esp_srmodel_init("model")` → `afe_config_init("M", models, AFE_TYPE_SR, AFE_MODE_LOW_COST)` → `feed/fetch`。
- INMP441 仍为 BCLK 48 / WS 0 / DIN 3；I2S 用 32-bit 单声道槽 + `I2S_RX_TRANSFORM_32_TO_16`，取 24-bit 样本的高 16 位（`sample >> 8`），与 AFE 的 16 kHz/16-bit 单声道输入一致。
- `chunk=512`、`ch=1`；每 10 秒打印 `SR_ALIVE`（wake/chunks/peak/hold/short/err/heap），每帧计算麦克风峰值。

**为什么不用 Arduino `ESP_SR` 封装**：`sr_start()` 在唤醒模式下也会初始化 MultiNet 并注册命令，第一版在 `esp_mn_commands_update()` → `build_fsts()`（`multinet7_quantized.c:581`）触发 `StoreProhibited`，反复重启（`logs/stage8w_boot.log`）。8W 只需要唤醒词，改用 AFE 后不再加载命令模型，问题消失。

## 3. 结果

启动证据（`logs/stage8w_boot2.log`）：

```text
STAGE8W_BOOT ms=430 chip=ESP32-S3 rev=2 cores=2 psram=8388608 heap=313768
MIC_I2S_BEGIN ok=1 err=0 pins=48/0/3 rate=16000
MIC_RX_CFG ok=1 err=0 transform=32to16
MODEL_LIST num=4
MODEL id=3 name=wn9_hiesp
AFE_CFG wakenet=wn9_hiesp
AFE_READY chunk=512 ch=1 heap=261396 psram_free=7694492
```

唤醒：

- 用户实际只说了约 5 次（本人确认“懒得说”，未按 20 次执行）。
- 5 次全部命中：`WAKE n=1..5`，`ms=108391 / 110116 / 112621 / 115681 / 118861`，`dbfs=-43.1 / -41.0 / -41.1 / -41.7 / -38.4`，`word=1 wn=1`。
- 间隔 1.7–3.2 秒，符合 WakeNet 触发后的约 1.5–2 秒不应期；用户若快速连说，计数会少于实际口述次数。

静音与稳定性：

- 首次唤醒前约 **108 秒**静音、末次唤醒后约 **262 秒**静音，`WAKE` 均为 0（合计约 6 分钟无误触发）。
- 连续运行 **381 秒**，`chunks=11897`，`short=0 err=0`，`heap=261396` 全程不变，无重启、无 panic。
- 麦克风语音峰值约 9,011（int16），环境峰值约 300–400。

## 4. 未做与限制

- 只验证了 5 次实际口述，未做 20 次统计，也未做 30 分钟静音误触发 soak。
- 没有接回 7K UI：唤醒事件尚未触发 `HOME_LISTENING`，未验证“唤醒 → 5 秒窗 → ASR → LLM → TTS”。
- 常开 I2S 带来两个已知硬件约束：GPIO48 与 WS2812 数据线共用（LED 会随机闪），GPIO0 是 I2S WS（运行期 BOOT 键不可用）。8W 台面验证接受这两点。
- 8W 测试期间设备运行探针；2026-12-10 晚已恢复 7K 主页（`esp_sr_16` 构建），见 §6。

## 5. 下一步

1. 把 7K 固件改用 `esp_sr_16` 构建（app 1.31 MB，3 MB 分区足够），保留 model 分区。
2. 在 7K 中常开 AFE，`WAKENET_DETECTED` 后调用 `homeListenStart("wake")`；注意现有 `micI2S` 是 16-bit 立体声按需启动，接入时统一为 16 kHz/16-bit 单声道流，避免两套 I2S 配置互相打断。
3. 集成后复测：20 次唤醒命中率、30 分钟静音误触发、唤醒后 5 秒窗/3 秒静音端点仍正常、屏幕刷新不与音频互扰。
4. 若召回仍偏低，再用 `set_wakenet_threshold(afe, 1, 0.52f)` 下调阈值（当前模型日志为 `0.63_0.635`）。

> §5 的 1/2 已在 §7 完成；3/4 仍待用户实测。

## 6. 恢复 7K UI

**已执行（2026-12-10）**：7K 以 `esp_sr_16` 重新编译（1,313,500 B / 41%，全局 62,240 B），烧录后 partition table 与 model 均校验通过；启动 `SETTINGS_LOAD vol=71`、`WIFI_CONNECT ok=1 ip=<IP>`、`VOICE mem ok=1`、`KEY present=1`、`HOME_READY`，NVS/Wi-Fi/Key 保留。日志 `logs/stage7k_espsr16_build.log`、`logs/stage7k_espsr16_upload.log`、`logs/stage7k_espsr16_boot.log`。

重新烧录 7K 即可回到主页，但要注意分区表：

- 用 `esp_sr_16` 重新编译 7K：model 分区与唤醒能力保留，后续可继续集成。
- 用原来的 `app3M_fat9M_16MB` 烧录：partition table 会改回 9.875 MB FAT，`model` 分区消失，需要再次切分区并烧 `srmodels.bin` 才能继续 8W。

## 7. 唤醒接回 7K（2026-12-11）

**已实现并烧录**：`firmware/stage7k_home_status/` 在 HOME 空闲时常开 AFE/WakeNet9，`WAKENET_DETECTED` 后由 `loop()` 调用现有的 `homeListenStart("wake")`。唤醒与轻点共用同一个 5 秒窗、3 秒静音端点、PSRAM WAV 和 ASR/LLM/TTS 轮次；`HOME_LISTEN start=1 why=wake` 是接回的串口证据。

### 7.1 实现

- AFE 任务（core 0，prio 3，8 KB 栈）只在 `gPage == PAGE_HOME && homeState == HOME_IDLE && !micActive && micStopped && voicePhase` 为空闲时运行。它只读取 core 1 发布的 `wakeUiPage/wakeUiState` 快照，不调用 UI。
- I2S 交接：AFE 用 32-bit 单声道槽 + `I2S_RX_TRANSFORM_32_TO_16`；7K 原有 mic 任务保持 16-bit 立体声。`micStart()` 先 `wakePauseAndWait()`（`wakeEnabled=false`，等待 `wakeI2SOpen` 释放，最多 600 ms）再 `begin()`，两套配置不会同时占用 `micI2S`。
- 唤醒事件只置 `wakePending` 并释放 I2S；`loop()` 在 core 1 启动聆听窗口。轮次进入 THINKING/SPEAKING/HEARD 时 AFE 不运行，播放结束回 IDLE 后自动重新武装。设置子页与 MIC 诊断页不跑唤醒，回到主页空闲后恢复。
- **关键修复 `reset_buffer()`**：AFE 在语音轮次期间停止喂数据，恢复后必须先清空 ring buffer。首版没有清空，轮次结束后再播同一段唤醒音不再触发；加入 `wakeAfe->reset_buffer()` 后，`n=2/n=3` 在轮次后连续命中。
- 新增 `WAKE_STAT`（每 60 秒）：`on/hits/chunks/short/err/open/peak/hold/heap`，用于静音 soak 与麦克风电平核查。

### 7.2 编译与烧录

| 项 | 值 |
| --- | --- |
| 分区 | `esp_sr_16`（model @ `0xC10000`） |
| 编译 | **1,942,804 B（61%）**，全局 **95,624 B（29%）** |
| 模型 | `wn9_hiesp` + `mn7_en` + `vadnet1_medium` + `fst`，烧录后 `srmodels.bin` 校验通过 |
| 日志 | `logs/stage7k_wake_build3.log`、`logs/stage7k_wake_upload3.log`、`logs/stage7k_wake_boot3.log` |

启动：`WAKE_READY model=wn9_hiesp chunk=512 ch=1 heap=179912`；空闲 AFE 打开后 `WAKE_STAT … heap=114112`，Wi-Fi `ip=<IP>`、`KEY present=1`、`VOICE mem ok=1` 均保留。

### 7.3 实测

- 唤醒→聆听：本机用 SAPI 生成 “Hi E S P / Hi ESP” 测试音（`build/wake_test/hiesp.wav`，本地、非用户口述），`WAKE n=1 ms=75609 dbfs=-40.9 word=1 wn=1` → `HOME_LISTEN start=1 why=wake` → `WAKE_LISTEN ok=1`。
- 轮次后重新武装：同一测试音在轮次结束后触发 `WAKE n=2 ms=140786`、`n=3 ms=182476`，均再次 `HOME_LISTEN why=wake`；证明 `reset_buffer()` 与自动重新武装有效。
- 一轮完整闭环（n=3）：`HOME_LISTEN done=1 heard=1 … wav_bytes=97676` → `ASR code=200 text=…IESP。` → `LLM code=200` → `TTS code=200 bytes=157358 pcm_ms=4917 peak=20038` → `TTSPLAY ok=1 ms=4921 vol=71` → `VOICE round done=1` → `HOME_LISTEN idle=1` → `WAKE_I2S on=1`。
- 一次 `ASR code=-11 … E_NET` 为上游读超时；错误正确显示为 `HOME_TALK err=E_NET`，随后回 IDLE 并重新武装，重试成功。
- 运行期间无重启（`STAGE7K_BOOT` 仅 1 次），`short=0 err=0`，AFE 打开时 heap 约 114 KB，轮次中约 81 KB。
- 静音 soak 目前只覆盖集成测试的约数分钟；20 次真人唤醒统计与 30 分钟静音 soak 仍需用户执行。

### 7.5 真人复测（2026-12-13）

- 打开串口时板子重启一次（仍为最终固件）；启动 `WAKE_READY model=wn9_hiesp`、Wi-Fi/Key 正常。
- 真人唤醒 **2/2 命中**：`WAKE n=1 ms=181871 dbfs=-38.9`、`WAKE n=2 ms=189505 dbfs=-35.7`，均进入 `HOME_LISTEN why=wake`；两次只说了唤醒词、没有后续命令，5 秒窗均正确 `timeout=1`。
- 轻点复测通过：`GESTURE tap x=151 y=153 page=home` → `HOME_LISTEN why=tap` → `WAKE_PAUSE was=1` → `speech=1 dbfs=-43 at_ms=1236` → `done=1 heard=1 wav_bytes=171692` → `ASR 200 text=123456加789是多少？` → `LLM 200 reply_len=97` → `TTS 200 bytes=409518 pcm_ms=12797 peak=29986` → `TTSPLAY ok=1 ms=12810 vol=71` → `VOICE round done=1 ms=25176` → `HOME_LISTEN idle=1` → `WAKE_I2S on=1`。
- 本次真人复测没有在语音轮次后再唤醒一次；轮次后重新武装由 §7.3 的合成测试音 `n=2/n=3` 覆盖。真人 20 次统计与 30 分钟静音 soak 仍未做。日志 `logs/stage7k_wake_retest.log`。

### 7.4 已知限制

- 唤醒只在 HOME 空闲时生效；设置/键盘/MIC 诊断页不响应唤醒，回主页后恢复。
- 常开 I2S 仍会让 GPIO48/WS2812 随机闪，且 GPIO0（BOOT）在监听期间不可用；8W 台面验证已接受。
- 轻点入口已于 2026-12-13 物理复测通过（`GESTURE tap x=151 y=153` → `HOME_LISTEN why=tap`，见 §7.5）。
- 测试音是合成语音，不能替代真人口述的召回率统计；真人唤醒目前 2/2，样本仍小。

### 7.6 自定义唤醒词槽位（2026-12-13）

7K 的 `wakeInit()` 现在会枚举模型并优先查找名字含 `lokumi` 的 `wn9` 模型；找到时打印 `WAKE_MODEL custom=1 name=...` 并用它初始化 AFE，找不到回退 `wn9_hiesp` 并打印 `WAKE_MODEL custom=0 default=...`。当前 model 分区没有 `wn9_lokumi`，因此仍叫 “Hi ESP”。Espressif 自定义唤醒词需走 sales 定制（语料确认后约 2–3 周），模型到位后只需重新生成并烧 `srmodels.bin`，固件无需再改。详见 `docs/STAGE7K_FEATURES_RESULT.md` §3。
