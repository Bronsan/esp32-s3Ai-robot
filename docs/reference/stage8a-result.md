# 阶段 8A：本地语音服务器与 SiliconFlow 联调结果

- 日期：2026-11-26
- 状态：**真实 SiliconFlow 联调已执行并通过：ASR（WAV/MP3）、LLM、TTS（WAV/PCM）五项全 PASS，真实 HTTP 链路 200。8A 核心未知已消除；唤醒词与 8D 播放属后续阶段。** 2026-11-27 用户决定改为设备直连云端（Key 在设备本地 `voice_secrets.h`），服务器保留为测试/可选，契约见 `VOICE_PIPELINE.md` §15。
- 设计依据：[voice-pipeline.md](voice-pipeline.md) v0.2 §7 / §11
- 服务器说明：[../../server/README.md](../../server/README.md)

## 1. 结论

- `server/` 已实现本地 FastAPI 语音服务器：`/health`、`/v1/asr`、`/v1/voice`、`/v1/tts`，含 token 鉴权、限速、1 MB 请求体上限、严格 WAV 校验、TTS 首块预取与错误语义。
- mock 单元测试 **15/15 通过**；真实 uvicorn 启动与 `/health` 冒烟通过；ffmpeg 9.0.1 本地 WAV→MP3 转换通过。
- **真实 API 已实测**（2026-11-26，probe 两轮 + 真实 HTTP 一轮）：ASR 直接接受 16 kHz WAV；MP3 回退可用；LLM 正常回复并给出 usage；TTS WAV 头为 16 kHz / mono / 16-bit PCM；TTS PCM 流为无头裸 s16le，字节对齐与谱特征符合 16 kHz 单声道语音。
- TTS 实测格式与请求一致，`/v1/tts` 的 passthrough 结论成立；但同一句话的合成长度逐次波动（实测 4.88–6.76 s），8D 必须按字节流播放并容忍长短波动，不得假设固定时长。
- **2026-11-27 方向调整**：产品改为 ESP32 直连 SiliconFlow（独立机器人）。本文件实测的端点、模型、WAV 接受度、TTS 格式与首块延迟直接作为固件契约；服务器模式保留用于对拍。

## 2. 实测环境

| 项 | 值 |
| --- | --- |
| Python | 3.10.0 |
| fastapi | 0.137.1 |
| httpx | 0.28.1 |
| uvicorn | 0.49.0 |
| ffmpeg | 9.0.1（含 libmp3lame），`H:\ffmpeg_bin\ffmpeg-9.0.1-essentials_build\bin\ffmpeg.exe` |
| 测试运行器 | 标准库 `unittest`（`pytest` 不在 PATH，未安装） |
| 网络（实测） | DNS 经 TUN 返回 fake-IP `<IP>`；Windows 系统代理 `127.0.0.1:<代理端口>`（httpx 默认读取，会掐断 TLS），provider 用 `SILICONFLOW_TRUST_ENV=0` 直连 |

## 3. mock 实测

### 3.1 单元测试

命令：

```powershell
$env:PYTHONPATH = "<项目目录>\server"
python -m unittest discover -s <项目目录>\server\tests -v
```

输出：

```text
Ran 15 tests in 0.294s

OK
```

覆盖：

- `/health` 免鉴权；
- 缺 token / 错 token（`E_AUTH`）；
- 设备 WAV 接收；非 WAV（`E_WAV`）；错误 Content-Type（`E_CTYPE`）；
- `/v1/voice` 返回 transcript + reply，回复 ≤120 字；
- `/v1/tts` 流式 `audio/pcm`，`X-Sample-Rate: 16000`，字节数为偶数；
- 空文本（`E_TEXT`）、坏 JSON（`E_JSON`）、超长文本（`E_TEXT_TOO_LONG`）；
- 1 MB 请求体上限（`E_BODY`）；每 token 限速（`E_RATE`）；
- WAV/PCM 往返与峰值；ffmpeg 0.25 s WAV→MP3（本地，PASS）。

未覆盖：真实 API 调用、真实 TTS 中途断流。后者代码路径已实现（不发送终止块），但 mock 未强制制造上游断流。

### 3.2 uvicorn 启动冒烟

命令（工作目录 `server/`）：

```powershell
$env:MOCK = "1"
python -m app.main
```

日志：

```text
INFO:     Started server process [17120]
INFO:     Waiting for application startup.
INFO:     Application startup complete.
INFO:     Uvicorn running on http://127.0.0.1:8787 (Press CTRL+C to quit)
```

`/health` 实际返回（mock 模式，无 Key）：

```json
{"ok":true,"service":"lokumi-voice","version":"0.1.0","provider":"mock","mock":true,"ffmpeg":true,"asr_model":"FunAudioLLM/SenseVoiceSmall","llm_model":"deepseek-ai/DeepSeek-V3.2","tts_model":"FunAudioLLM/CosyVoice2-0.5B","tts":{"format":"pcm","sample_rate":16000,"pcm_mode":"passthrough"},"limits":{"max_body_bytes":1048576,"rate_limit_per_min":10}}
```

服务端访问日志：`"GET /health HTTP/1.1" 200 OK`。冒烟结束后已关闭终端标签。

## 4. 服务器契约（已实现）

- 鉴权：`X-Device-Token`，`hmac.compare_digest`；默认每 token 每分钟 10 次。
- 请求体：Content-Length 与流式累计双重 1 MB 上限；WAV 必须 PCM format 1 / mono / 16 kHz / 16-bit / 0.1–15.5 s。
- `/v1/voice`：ASR + LLM 总预算 30 s（设备侧 40 s）；空转写 `E_ASR_EMPTY`；回复裁剪到 120 字；按 `X-Session-Id` 保留最近 3 轮（可配 0 关闭）。
- ASR：先直接上传 WAV；仅当上游返回 400/415/422 时用 ffmpeg 转 MP3 再试一次；`ASR_TRANSCODE=never/always` 可覆盖。
- `/v1/tts`：先预取 ≥100 ms（3200 字节）再返回 200；首块超时 8 s；4xx 不重试；传输错误/5xx/首块超时最多重试一次；音频开始后不重试；中途失败直接断开、不发送终止块。
- TTS passthrough：上游字节原样转发；`X-Sample-Rate/Channels/Bits` 是请求值。2026-11-26 实测：WAV 头 = 16 kHz / mono / 16-bit；PCM = 无头裸 s16le，对齐与谱特征符合 16 kHz 单声道语音；未发现与请求不符。
- 错误体：`{"error":{"code":"E_XXX","message":"..."}}`；上游 401/403 → `E_AUTH`，网络 → `E_NET`。
- 隐私默认：不落盘音频、不记录 transcript/reply；`SAVE_AUDIO=1` / `LOG_TEXT=1` 才开启。`.env` 与 `debug_audio/` 已 git-ignore。

## 5. 真实 API 实测（8A 的核心）

### 5.1 运行记录

2026-11-26 本机执行。`server/.env`：`MOCK=0`、Key 已填（Key 未出现在任何命令输出中）。

```powershell
python <项目目录>\server\probe.py --wav <项目目录>\server\debug_audio\probe_smoke.wav
python <项目目录>\server\probe.py --wav <项目目录>\server\debug_audio\tts_probe.wav
```

- 第一轮输入：1 s 440 Hz 正弦（16 kHz / mono / 16-bit），用于证明 WAV 格式被接受；ASR 对非语音返回英文幻觉（“Okay.”），**不作为转写质量依据**。
- 第二轮输入：上一轮 TTS 生成的中文语音（5.28 s），用于验证中文转写与完整链路；属于“合成自举”，不是真人录音。
- 另做同一句 3 次 WAV + 1 次 PCM 的时长对照，以及真实 HTTP 链路（见 §5.4）。
- 2026-11-27 Key 轮换后复测（输入为 8.28 s 中文 TTS WAV）：五项全 PASS；ASR 6.45 s / MP3 1.53 s（转换 2.06 s）、LLM 7.86 s（usage 84/29/113）、TTS WAV 7.28 s、PCM 首块 0.277 s / 208,558 B。

### 5.2 首跑失败与修复（真实事故记录）

- 首跑全部 `ConnectError`，ASR/LLM 错误文本为空：异步 `httpx.ConnectError` 的 `str` 为空，掩盖了原因。
- 定位（本机）：Windows 系统代理为 `127.0.0.1:<代理端口>`；httpx 默认 `trust_env=True` 会读取它，到 `api.siliconflow.cn` 的 TLS CONNECT 被掐断（`EOF occurred in violation of protocol`）。同一时刻 `trust_env=False` 直连返回 HTTP 401（可达）。
- 修复：provider 增加 `SILICONFLOW_TRUST_ENV`（默认 `0` = 直连，不读系统代理）；probe 错误输出补充异常类型。
- 同时修复：provider 原用 `/audio/...` 等以 `/` 开头的路径，httpx 会丢弃 `base_url` 里的 `/v1`；改为相对路径 `audio/...`。
- 修复后 mock 测试仍 15/15 通过；两轮真实 probe 五项全 PASS。

### 5.3 实测结果

| # | 项目 | 设计期望 | 实测 | 状态 |
| --- | --- | --- | --- | --- |
| 1 | ASR 直接收 WAV | 200 + 中文转写 | 正弦 WAV 被接受，0.97 s（幻觉 “Okay.”）；中文 WAV 2.93 s，转写 `嘿，我是LKQMI你的桌面小机器人今天想聊点什么呢？😊`（LOKUMI→LKQMI） | **PASS** |
| 2 | ASR MP3 回退 | WAV 被 400/415/422 拒绝后，MP3 成功 | MP3 直接调用均成功：正弦 4.72 s（转换 0.05 s，4,544 B）→ “Yeah。”；中文 1.52 s → 与 WAV 相同转写。本次 WAV 未被拒，**自动回退分支未触发** | **PASS（直接调用）** |
| 3 | LLM | `deepseek-ai/DeepSeek-V3.2` 中文短回复 + usage | 正弦轮 2.79 s，回复 `嘿，我是LOKUMI，你的桌面小机器人！今天想聊点什么呢？`；中文轮 4.22 s，回复 27 字并说明不能控制硬件。usage：61/19/80 与 77/25/102（reasoning 0，cache hit 0） | **PASS** |
| 4 | TTS WAV 格式 | 16 kHz / mono / 16-bit PCM | 两次：0.71 s / 169,052 B / 5.28 s；0.88 s / 265,052 B / 8.28 s。头均为 format 1 / 1 ch / 16000 Hz / 16 bit；`data_offset=174`（含扩展块，不是 44 字节裸头） | **PASS** |
| 5 | TTS PCM 流 | 首块可播放；时长/位深/声道/端序确认 | 首块 0.262 s / 0.253 s，总 0.69 s / 0.83 s；216,238 B/178 块、280,238 B/252 块。**无头裸数据**（首字节 `c1ff71ff` / `35ff52ff`）；s16le 对齐证据：均值 −4，ZCR 0.141–0.143，高位字节 75.6–77.4% 落在 0x00/0xFF | **PASS** |
| 6 | TTS 首块延迟 | 满足 8D 播放启动预算 | 0.25–0.26 s（本机经 TUN，同一时段） | **PASS** |
| 7 | 成本 | 以 usage 与字符数实测 | LLM 两轮 80 / 102 tokens；TTS 每次约 27–35 个汉字。**货币成本未核对账单，不写单价** | 部分 |

补充事实：同一句话重复合成，时长逐次波动（WAV 4.88 / 5.28 / 5.56 / 5.56 s；PCM 5.28 / 6.76 s）。8D 必须按字节流播放并容忍长短波动，不能假设固定时长。

### 5.4 真实 HTTP 链路（uvicorn + curl）

`python -m app.main`（`MOCK=0`）后：

- `GET /health` → `provider: siliconflow`、`mock: false`、`ffmpeg: true`，模型名正确。
- `POST /v1/voice`（中文 WAV，`X-Device-Token: change-me`）→ 200，返回中文 transcript 与 reply；reply 明确“今天没法控制硬件”。
- `POST /v1/tts`（JSON 请求体用文件，避免 PowerShell 引号问题）→ 200：`content-type: audio/pcm`、`x-sample-rate: 16000`、`x-channels: 1`、`x-bits: 16`、chunked；落盘 99,758 B，按 16 kHz mono s16le 为 3.12 s，无头（首字节 `eeff0700`）。
- 服务端日志：`GET /health 200`、`POST /v1/voice 200`、`POST /v1/tts 200`。

### 5.5 8A 完成条件

1–6 项全部实测通过；第 7 项 token/字符已实测、账单未核对。§7 列出的未验证项仍需保留。

## 6. 8A 验收对照

| 项 | 期望 | 当前 |
| --- | --- | --- |
| 服务器可启动 | uvicorn 正常、`/health` 200 | **PASS（mock）** |
| mock 测试 | 鉴权/限流/上限/错误码/WAV/流 | **PASS 15/15** |
| ffmpeg | WAV→MP3 可用 | **PASS（本地）** |
| ASR WAV | 真实 API 接受 | **PASS** |
| ASR MP3 | 真实 API 接受回退 | **PASS（直接调用；自动回退未触发）** |
| LLM | 真实回复 | **PASS** |
| TTS WAV | 真实格式 | **PASS**（16 kHz / mono / 16-bit） |
| TTS PCM | 真实流可播放 / 首块 | **PASS**（无头 s16le；首块 0.25 s） |
| 真实 HTTP | `/health` + `/v1/voice` + `/v1/tts` | **PASS** |
| 成本 | 实测 | **token/字符已测；账单未核对** |

## 7. 未验证与风险

- **唤醒词与 8D 未完成**：设备入口已改为唤醒词（固件线负责可行性）；8D TTS 播放等 2535 扬声器到货。本文件的服务器结论对两种触发方式通用。
- **ASR 只验证了合成语音**：正弦与 TTS 合成中文均被正确接受；真人麦克风、口音、噪声、房间混响尚未测。
- **TTS 时长逐次波动**：同一句话 4.88–6.76 s；8D 不得假设固定时长，短流/断流按 `E_TTS` 处理。
- **TTS 中途断流**：代码已按“不发送终止块”实现，但未制造真实上游断流；设备端仍需把“流提前结束/字节过短”视为错误。
- **PCM 采样率无头部可证**：结论基于 `sample_rate=16000` 请求、同一 API 的 WAV 头实测 16 kHz、以及 PCM 的字节率/对齐/时长一致性；没有独立测量设备。
- **系统代理陷阱**：httpx 默认读 Windows 系统代理；本机 `127.0.0.1:<代理端口>` 会掐断 TLS。保持 `SILICONFLOW_TRUST_ENV=0`；若改为必须经代理的网络，再设为 `1` 并复测。
- **设备直连**：Key 在设备 flash（用户已接受）；TLS/SNTP、路由器直连可达性、ESP HTTPS 客户端尚未上板验证，详见 `VOICE_PIPELINE.md` §15。
- **成本**：只记录 token 与字符数；未对账不写金额。
- **局域网安全**：当前默认 `127.0.0.1`，`DEVICE_TOKEN` 仍是 `change-me`；设备接入前必须改强 token，使用 `0.0.0.0` + 防火墙；HTTP 明文，不可信网络必须 TLS/反向代理。

## 8. 下一步

1. 固件线按 `VOICE_PIPELINE.md` §15 实现设备直连：Wi-Fi → SNTP → TLS（证书校验）→ 三个 HTTPS 端点；可用临时按住入口，不依赖唤醒词。上板先验证 `GET /v1/models` 返回 401。
2. 用**板载 INMP441** 采集的真人语音（16 kHz mono 16-bit，可先串口导出）跑 `probe.py`，验证噪声/口音下的 ASR；结果补进 §5.3。
3. 设备直连跑通后，PC 服务器只保留对拍；`DEVICE_TOKEN` 仅服务器模式需要，直连模式使用设备本地 Key。
4. 8D 按实测格式（16 kHz / mono / s16le、无头裸流）设计播放，容忍逐次时长波动与断流；等 2535 扬声器到货实测。
5. 唤醒词可行性由固件线负责；采集与播放的音频契约不变。
