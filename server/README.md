# LOKUMI 本地语音服务器（阶段 8A）

ESP32-S3 只负责录音、播放与安全约束；本目录的 FastAPI 服务负责：

- 接收设备上传的 16 kHz / 单声道 / 16-bit PCM WAV；
- 调用 SiliconFlow ASR（`FunAudioLLM/SenseVoiceSmall`）；
- 调用 SiliconFlow LLM（`deepseek-ai/DeepSeek-V3.2`）生成短回复；
- 调用 SiliconFlow TTS（`FunAudioLLM/CosyVoice2-0.5B`）并以 PCM 流返回给设备。

服务器模式下 API Key 只在 `.env`，设备只持有 `DEVICE_TOKEN`；**设备直连模式（2026-11-27 用户决定）下 Key 在设备本地 `voice_secrets.h`**，服务器降为测试/可选（契约见 `docs/reference/voice-pipeline.md` §15）。

设计依据：[../docs/reference/voice-pipeline.md](../docs/reference/voice-pipeline.md)（v0.2，§7 服务器契约、§11 8A 验收）。
8A 实测结果记录在 [../docs/reference/stage8a-result.md](../docs/reference/stage8a-result.md)。

## 当前状态（2026-11-26）

- 服务器骨架、三种端点、鉴权、限速、请求体上限、WAV 校验、mock provider 与 15 个 mock 测试**已实现**。
- 产品方向已改为**设备直连云端**（2026-11-27 用户决定）：ESP32 直接用 HTTPS 调 SiliconFlow，服务器保留为对拍/调试工具。
- 真实 SiliconFlow 联调**已跑通**：probe 两轮五项全 PASS，真实 HTTP 的 `/health`、`/v1/voice`、`/v1/tts` 均 200。详见 [../docs/reference/stage8a-result.md](../docs/reference/stage8a-result.md)。
- 实测格式：ASR 直接接受 16 kHz WAV，MP3 回退可用；LLM 正常；TTS WAV 为 16 kHz / mono / 16-bit，PCM 为无头裸 s16le，首块 ≈0.25 s。
- TTS 同一句的合成长度逐次波动（实测 4.88–6.76 s）：8D 按字节流播放，容忍短流/断流，不假设固定时长。
- 设备入口已改为唤醒词（固件线）；8D 的 TTS 播放等 2535 扬声器到货。

## 端点

| 方法 | 路径 | 鉴权 | 请求 | 响应 |
| --- | --- | --- | --- | --- |
| GET | `/health` | 无 | — | 服务/provider/mock/ffmpeg/模型/限制 |
| GET | `/v1/config` | token | — | 采样率、声道、位深、15 s、TTS 格式 |
| POST | `/v1/asr` | token | `audio/wav`（≤1 MB，0.1–15.5 s） | `{"text": "..."}` |
| POST | `/v1/voice` | token | 同上，可带 `X-Session-Id` | `{"transcript": "...", "reply": "..."}` |
| POST | `/v1/tts` | token | JSON `{"text": "...", "voice": "claire"?}` | `audio/pcm` 流 |

- 鉴权头：`X-Device-Token: <DEVICE_TOKEN>`；错误码 `E_AUTH`。
- 限速：默认每 token 每分钟 10 次，`429 E_RATE`。
- WAV 必须是 PCM format 1、单声道、16 kHz、16-bit；`415 E_WAV` / `E_CTYPE`。
- `/v1/voice` 服务器总预算 30 s（设备侧 40 s），超时 `504 E_TIMEOUT`；空转写 `422 E_ASR_EMPTY`。
- `/v1/tts`：先预取至少 100 ms（3200 字节）再返回 200；上游首块超时 8 s；4xx 不重试，传输错误/5xx/首块超时最多重试一次。TTS 音频开始后不再重试；中途断开时客户端只会看到不完整的流（没有终止标记）。
- `/v1/tts` 响应头 `X-Sample-Rate: 16000`、`X-Channels: 1`、`X-Bits: 16` 是**请求格式**。8A 使用 passthrough（上游字节原样转发），必须先用 `probe.py` 实测 SiliconFlow 真实返回格式，确认后才能作为设备播放依据；若不一致，在 8D 增加归一化。
- 错误体统一为 `{"error": {"code": "E_XXX", "message": "..."}}`。

## 环境

- Windows / Python 3.10+（当前实测 3.10.0）
- `fastapi`、`uvicorn`、`httpx`（见 `requirements.txt`）
- **ffmpeg 必需**：ASR 的 WAV→MP3 回退使用；服务启动时检查，缺失则拒绝启动。
  - 当前机器：`H:\ffmpeg_bin\ffmpeg-9.0.1-essentials_build\bin\ffmpeg.exe`（已含 libmp3lame）。
  - 不在 PATH 时在 `.env` 写 `FFMPEG_BIN=完整路径`。

安装：

```powershell
python -m pip install -r <项目目录>\server\requirements.txt
```

## 配置

```powershell
Copy-Item <项目目录>\server\.env.example <项目目录>\server\.env
```

编辑 `server/.env`：

- `SILICONFLOW_API_KEY=` 填入真实 Key；**不要**发到聊天或提交仓库。
- `SILICONFLOW_TRUST_ENV=0`（默认）直连 SiliconFlow，**不**使用 Windows 系统代理/`HTTP(S)_PROXY`；只有必须经代理访问时才设为 `1`。
- `DEVICE_TOKEN=` 改成随机长字符串；设备稍后写入本地 `voice_secrets.h`。
- `MOCK=1` 可完全离线自测；真实联调改回 `0`。
- 默认 `BIND_HOST=127.0.0.1`；设备接入局域网时才改 `0.0.0.0`，并加防火墙规则。
- `.env` 在服务启动时读取；修改后重启。

## 1. Mock 自测（不需要 Key / 不联网）

运行测试（在 server 目录执行）：

```powershell
python -m unittest discover -s <项目目录>\server\tests -v
```

覆盖：`/health`、缺 token/错 token、WAV 接收、非 WAV/错 Content-Type、`/v1/voice`、TTS 流、空文本/坏 JSON/超长文本、1 MB 上限、限速、WAV/PCM 工具往返、ffmpeg WAV→MP3 转换。

启动 mock 服务：

```powershell
$env:MOCK = "1"
python -m app.main
```

（也可直接在 `.env` 里设 `MOCK=1`。工作目录为 `server/`。）

```powershell
curl.exe -s http://127.0.0.1:8787/health
```

`provider` 应为 `mock`。mock 的 ASR 固定返回“你好，洛库米。”，TTS 返回 1 s 440 Hz 正弦 PCM（32,000 字节），只用于打通链路，不代表真实格式。

## 2. 真实 Key 联调（8A 的核心）

### 2.1 准备一段中文 WAV

目标格式：16 kHz / 单声道 / 16-bit PCM。设备接入后应使用**板载 INMP441** 的录音；在固件导出/上行未就绪前，可先用手机录音（.m4a/.wav 任意采样率）做服务器侧验证：

```powershell
ffmpeg -i input.m4a -ar 16000 -ac 1 -c:a pcm_s16le test16k.wav
```

建议 5–10 秒、正常语速中文，例如：“洛库米，今天天气怎么样？”

### 2.2 运行 probe（直接测 SiliconFlow，不经 HTTP）

```powershell
python <项目目录>\server\probe.py --wav H:\path\to\test16k.wav
```

probe 会依次测：

1. ASR 直接上传 WAV（判断 WAV 是否被接受）；
2. ASR 上传 MP3（ffmpeg 转换，判断回退是否可用）；
3. LLM 回复（打印 reply 与 usage）；
4. TTS `response_format=wav`（解析头：采样率/声道/位深/时长，判断真实格式）；
5. TTS `response_format=pcm`（首块延迟、总字节数、按 16 kHz 单声道 s16le 估算时长、peak/rms）。

产物写入 `server/debug_audio/`（已 git-ignore）：

- `tts_probe.wav` — 可直接用播放器打开；
- `tts_probe.pcm` — 用 `ffplay -f s16le -ar 16000 -ac 1 tts_probe.pcm` 试听；若声音变调/只有一边，说明真实采样率或声道与请求不符，以 WAV 与 probe 数字为准。

probe 不打印 API Key。把输出填写进 `docs/reference/stage8a-result.md`。

### 2.3 启动真实服务并走 HTTP

```powershell
# 确保 server/.env 中 MOCK=0、Key 与 DEVICE_TOKEN 已填
python -m app.main
```

```powershell
$env:DEVICE_TOKEN = "与 server/.env 中一致的 token"
curl.exe -s http://127.0.0.1:8787/health
curl.exe -s -H "X-Device-Token: $env:DEVICE_TOKEN" -H "Content-Type: audio/wav" --data-binary "@H:\path\to\test16k.wav" http://127.0.0.1:8787/v1/asr
curl.exe -s -H "X-Device-Token: $env:DEVICE_TOKEN" -H "Content-Type: audio/wav" --data-binary "@H:\path\to\test16k.wav" http://127.0.0.1:8787/v1/voice
# 先创建 tts_request.json（UTF-8 无 BOM）：{"text":"你好，洛库米。"}
curl.exe -s -H "X-Device-Token: $env:DEVICE_TOKEN" -H "Content-Type: application/json" --data-binary "@tts_request.json" http://127.0.0.1:8787/v1/tts -o reply.pcm
```

`reply.pcm` 用 `ffplay` 试听（同上）。注意：`/v1/tts` 的响应头是请求格式，8A 阶段以 probe 的 WAV 实测为准。

### 2.4 连接失败排查

- 症状：probe 全部 `ConnectError`，或 `E_TTS: TTS transport error (ConnectError: )`。
- 已知原因（2026-11-26 本机实测）：httpx 默认 `trust_env=True` 会读取 Windows 系统代理与 `HTTP(S)_PROXY`。系统代理指向 `127.0.0.1:<代理端口>` 时，到 `api.siliconflow.cn` 的 TLS CONNECT 被掐断（`EOF occurred in violation of protocol`）；绕过代理直连（TUN）正常。
- 处理：保持 `SILICONFLOW_TRUST_ENV=0`；确实需要经代理时才设为 `1`。
- 快速验证（不发送 Key，401 即代表可达）：

```powershell
curl.exe -s -o NUL -w "%{http_code}" https://api.siliconflow.cn/v1/models
```

## 3. 8A 验收清单

- [x] `python -m unittest ...` 全部通过（mock，15/15）。
- [x] `/health` 在 mock 与真实模式下都正确显示 provider、ffmpeg、模型。
- [x] 真实 probe：ASR 直接收 WAV 的结果已记录（接受）。
- [x] 真实 probe：MP3 回退结果已记录（直接调用通过；自动回退未触发）。
- [x] 真实 probe：LLM 返回中文短回复，usage 已记录。
- [x] 真实 probe：TTS WAV 的真实采样率/声道/位深/时长已记录。
- [x] 真实 probe：TTS PCM 首块延迟、总时长、字节对齐已记录（真耳试听由用户完成）。
- [x] `docs/reference/stage8a-result.md` 已填写，并注明未验证项。
- [x] Key 未出现在日志、截图、聊天或 git 中。

## 4. 安全与隐私

- 服务器模式：API Key 只在 `server/.env`（git-ignore），设备只持有 `DEVICE_TOKEN`。设备直连模式：Key 在设备本地 `voice_secrets.h`（git-ignore），不打印、不上屏、不提交；设备可被物理读取 Key，用户已接受，建议专用低配额 Key。
- 默认不记录 transcript/reply 原文；`LOG_TEXT=1` 才记录。
- 默认不落盘音频；`SAVE_AUDIO=1` 才写入 `SAVE_AUDIO_DIR`（默认 `server/debug_audio/`，git-ignore）。
- 默认只监听 `127.0.0.1`；对局域网开放时使用 `0.0.0.0` + 防火墙限制 + 强 token；HTTP 在局域网内为明文，不可信网络必须加 TLS/反向代理。
- 音频与文本会发送给 SiliconFlow；除 SiliconFlow 外不依赖其他云端服务。
- 单请求体上限 1 MB；15 s WAV 约 480 KB，足以容纳设备录音。

## 5. 目录

```text
server/
  app/
    config.py     # .env 读取与配置
    audio.py      # WAV 解析/校验、PCM/WAV、正弦、WAV→MP3
    provider.py   # SiliconFlow（ASR/LLM/TTS）与 Mock
    main.py       # FastAPI 端点、鉴权、限速、错误映射
  tests/
    test_app.py   # mock unittest（15 项）
  probe.py        # 8A 真实 API 探测
  requirements.txt
  .env.example
```

## 6. 已知未决

- SiliconFlow ASR 是否接受 WAV、TTS PCM 的真实位深/声道/采样率/端序：8A probe 实测。
- 若真实 TTS PCM 不是 16 kHz mono s16le：8D 在服务器或设备侧归一化，8A 不做假设。
- `TTS_VOICE` 必须是模型前缀格式（如 `FunAudioLLM/CosyVoice2-0.5B:claire`）；8 个音色：alex/benjamin/charles/david/anna/bella/claire/diana。
- 文档站：`docs.siliconflow.com` 与 `api-docs.siliconflow.cn` 可访问；旧的 `.cn` 音频文档 URL 已 404。DeepSeek-V3.2 在价格/博客页可确认，`.cn` 聊天文档当前展示 V4，联调时以实际模型可用性为准。
- 单次成本以 probe 的 usage 与字符数为准；不要把未实测的价格写进结论。
