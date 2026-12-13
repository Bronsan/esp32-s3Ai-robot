# 语音链路（Voice Pipeline）设计与阶段计划

日期：2026-11-26
版本：**v0.2（对抗复核后修订）+ 2026-11-26 方向调整注记**
状态：设计稿。8A 服务器已实现；mock 15/15，真实 SiliconFlow 联调（ASR/LLM/TTS）已实测通过（`stage8a-result.md`）。**2026-11-27 用户决定：产品路径改为设备直连云端（独立机器人），Key 写入设备本地 `voice_secrets.h`；本地服务器降为测试/可选，直连契约见 §15。** 设备入口为唤醒词，PTT 设备交互让位（见下注记）；8D 等 2535 扬声器。

> **方向调整（2026-11-26，用户）**：设备交互入口已改为「唤醒词 → 5 秒内检测到声音才采集 → ASR → LLM → TTS」；PTT 按住不再是设备入口，只保留服务器、音频格式与隐私部分。本文 §1–§6 与 §11 中关于 PTT 按住、MIC >1 s、以 7G 为基座的 8B 等**设备交互描述为历史设计**；§7 服务器契约、§8 音频格式、§10 隐私继续有效，唤醒词方案见 `VOICE_PIPELINE_PLAN.md`。服务器端点对唤醒词与 PTT 两种触发方式通用。

来源：用户提供的 2026-11-25 聊天记录（下称“聊天”）、硅基流动官方文档核验（2026-11-26）、本仓库实测文档（`STAGE5_AUDIO.md`、`STAGE6_MIC_REVIEW.md`、`BOARD_PINMAP.md`、`STAGE7C_RESULT.md`、`STAGE7F_RESULT.md`、`STAGE7G_RESULT.md`、`logs/stage7g_run_console.log`），以及 2026-11-26 的对抗复核（3 路评审 + 3 路独立反驳 + 汇总；18/18 CONFIRMED）。

## 0. v0.2 关键修订（相对 v0.1）

- **7G 已验收**（`docs/STAGE7G_RESULT.md`，用户 2026-11-26「按完了，都符合」「通过」），不再写“未验收”；8F 依赖更新。
- **取消 300 ms 特判**：沿用 7G 的 1000 ms tap 规则。MIC 格 ≤1000 ms 仍由 7G 打开 MIC 页；>1000 ms 才进入语音 PTT。录音从按下开始，短按缓冲丢弃；**不改 7G 已验收行为**。
- **I2S 改为双控制器**：麦克风 48/0/3 一个 `I2SClass` 实例、功放 19/20/45 另一个实例；麦克风开机常开，功放首次回放时初始化；不再假设单控制器分时。
- **状态机补守卫**：事件×状态矩阵、15 s 自动停止、20 s 看门狗、UPLOADING/THINKING/SPEAKING 禁用 MIC、滑出取消（含底边 y=311 钳位特判）。
- **`/v1/voice` 单一总预算**；**`/v1/tts` 首块后才 200、截断即错误**；重试只在一层。
- **服务器加固**：ffmpeg 必装、1 MB 请求体上限、RIFF/WAVE 校验、速率限制、默认 127.0.0.1、`.env`/`voice_secrets.h` 忽略。
- **回放音量**：MAX98357A 硬件增益固定 9 dB、无软件音量寄存器；用数字衰减（≤13% 满幅，对齐 stage5 `AMP_DAC=4200`）。
- **隐私说明**已补进 `README.md`；来源换成可访问的官方 URL。

## 1. 结论与范围

MVP 只做一条链路，不做唤醒词、不做实时流式 ASR、不做多供应商：

```text
INMP441 (16 kHz PCM, 常开)
  → PSRAM 环形/整段缓冲 → WAV → 局域网 HTTP
  → 本地服务器（持有 API Key）
  → SiliconFlow ASR (SenseVoiceSmall) → 文本
  → SiliconFlow LLM (DeepSeek-V3.2) → 回复文本
  → SiliconFlow TTS (PCM 16 kHz, stream)
  → 局域网 HTTP chunked PCM → MAX98357A (I2S) → 扬声器
```

> **2026-11-27 方向调整（用户）**：产品路径改为**设备直连云端**——ESP32 自己用 HTTPS 调 SiliconFlow，Key 写入设备本地 `voice_secrets.h`；下图与 §7 的本地服务器保留为测试/可选模式。直连契约见 §15。

四个核心决定：

1. **按住说话用屏幕 MIC 底栏按钮**，不是物理键。板上唯一的用户键 BOOT 就是麦克风 WS（GPIO0），运行中不能按；EN 是复位。**≤1000 ms 轻点保留 7G 的打开 MIC 页；>1000 ms 按住才录音**，这样不改变已验收的 7G。
2. **录音缓冲走 8 MB PSRAM**，不是内部 RAM，也不是必须写 Flash。聊天里的“RAM 只够 3 秒”说的是内部 RAM；本板内部堆约 333 KB（≈10.4 s 原始 PCM），PSRAM 约 8 MB（≈256 s）。
3. **TTS 只让服务器做格式归一化，ESP32 不做解码**。API 已确认支持 `response_format=pcm`、`sample_rate=16000`、`stream=true`；PCM 的位深/声道/端序官方没写，8A 实测后由服务器统一成 s16le / mono / 16 kHz。
4. **Key 的存放随模式而定**。服务器模式：Key 只在 `server/.env`，设备只持有 token；设备直连模式（2026-11-27 用户决定）：Key 在本地 `voice_secrets.h`，不打印、不上屏、不提交。LLM 不输出 GPIO，停止逻辑仍优先于云端。

## 2. 聊天记录的吸收与修正

| 聊天说法 | 本项目决定 | 依据 |
|---|---|---|
| 开发阶段直接用硅基流动一条龙 | 采用：ASR + LLM + TTS 都走 SiliconFlow；服务器一层代理 | §8 |
| ASR 免费（SenseVoiceSmall） | 采用；官方计价页当前标“免费”，限流未公开 | §8 |
| TTS 约 5 分/千字 | 采用为工作值 **¥0.05/千字**；单位有“千字符 vs 千 UTF-8 字节”歧义，以控制台账单为准 | §8 |
| ASR 不是实时流 | 确认：只有同步文件转写；MVP 松手后整段上传 | §8 |
| 麦克风数据 RAM 只能撑 3 秒，要边读边写 Flash | **修正**：本板 8 MB PSRAM，15 s 录音仅 480 KB；MVP 用 PSRAM。Flash（约 9.9 MB FFAT）只作为将来长录音的后备 | §6 |
| TTS 用 PCM 直出音频芯片，不用解码 | 采用；API 支持 pcm + 16 kHz + stream；ESP32 只做 I2S 写入 | §8 |
| 按住按钮说话，松开结束，HTTP 上传 | 采用；按钮 = 屏幕 MIC 底栏。**>1 s 按住录音；≤1 s 轻点仍是 7G 打开 MIC 页** | §4、§5 |
| 唤醒词以后再做 | 采用；MVP 纯 PTT；VAD/唤醒词留到 8G | §11 |
| LLM 走自己的服务器转一层 | 采用；本地 FastAPI 代理，Key 服务端 | §7 |
| 后期多供应商 | 采用；服务器内做 provider 适配层，硬件协议不变 | §7 |
| Muse 被墙域名、可直连 IP | **不采用**；使用境内 SiliconFlow，不做绕过 | — |

## 3. 架构与数据流

```text
┌────────────── ESP32-S3 (Lokumi) ──────────────┐        ┌──── 本地服务器 (PC) ────┐        ┌──── SiliconFlow ────┐
│ 触摸 7G DOCK_PRESS / DOCK_RELEASE               │  HTTP  │ FastAPI :8787            │ HTTPS  │ /v1/audio/transcriptions │
│   → 语音状态机（>1 s 才录音）                   │ ─────► │  · X-Device-Token 校验   │ ─────► │ /v1/chat/completions     │
│ INMP441 → I2S RX (控制器 A) → PSRAM → WAV       │        │  · provider 适配层       │ ◄───── │ /v1/audio/speech         │
│   → POST /v1/voice (WAV)                        │ ◄───── │  · Key 只在这里          │        └──────────────────────────┘
│   → POST /v1/tts (JSON) ← chunked PCM           │        │  · 默认不留存音频/文本   │
│ MAX98357A ← I2S TX (控制器 B) ← PCM s16le/16k   │        └──────────────────────────┘
└─────────────────────────────────────────────────┘
```

- **控制器 A**：麦克风 `SCK=48 / WS=0 / SD=3`，16 kHz / 16-bit / 立体声取左声道；`I2SClass micI2S` 开机初始化并保持运行。
- **控制器 B**：功放 `BCLK=19 / LRC=20 / DIN=45`；`I2SClass ampI2S` 在首次回放时初始化，播放结束可保持或 `end()`。
- 两路互不共享时钟；这是 `STAGE5_AUDIO.md` 与 `HARDWARE_LOG.md` 记录的“双 I2S 控制器”方案。**未实测**：两个实例同时活动时首次初始化功放是否稳定——列入 8D 前置。

职责边界：

- **ESP32**：采集、缓冲、组 WAV、发请求、展示状态、写 I2S。不做 ASR/LLM/TTS，不解码音频，不持有 Key。
- **服务器**：鉴权、调用 SiliconFlow、格式归一化、超时/重试、日志脱敏、provider 可替换。
- **SiliconFlow**：三个模型服务；除它之外不依赖任何云端服务。

## 4. 硬件事实与按键决策

### 4.1 已实测事实

| 项 | 事实 | 对语音链路的影响 |
|---|---|---|
| 麦克风 INMP441 | `SCK=48`、`WS=0`、`SD=3`；16 kHz / 16-bit / 立体声取左声道；空载 DC≈310，安静 AC 24–100，说话峰值 AC 3383 | 采样参数复用；冷启动约 800 ms 漂移（见 §6） |
| 功放 MAX98357A | `BCLK=19`、`LRC=20`、`DIN=45`、`VIN=5V`；`GAIN/SD` 悬空 = 固定 9 dB；扬声器 2535（4Ω 3W）**未到货** | 8D 才回放；音量只能数字衰减 |
| BOOT 键 | `GPIO0`，同时是麦克风 `WS`；上电被拉低会进下载模式 | 运行中不可作按键；不能做物理 PTT |
| EN 键 | 复位 | 不可用 |
| WS2812 | `GPIO48`，同时是麦克风 `SCK` | 麦克风常开时板载 RGB 会乱闪（已有文档记录，无害） |
| 触摸 | XPT2046，`2/38/39/40/46`；7C 已验收 120 Hz 采样与手势 | PTT 的事件源 |
| 底栏 MIC 格 | x 64–119、y 268–314；y 在 311 处被钳位 | 下滑取消需要语音层特判（§5.1） |
| PSRAM | 8 MB OPI（`35/36/37` 被占用，禁止他用） | 15 s 录音 480 KB |
| 内部堆 | 7G 启动日志 342,100 B 空闲 | 只放 2–4 KB 小缓冲 |
| 字体 | 134 字形；现有 `待机中/我在这里哦~/听着呢/当前电平/工作`，无 录/音/思/考/说/话、无 已/达/上/限 | MVP 只用现有字形 + ASCII |
| 分区 | `app3M_fat9M_16MB`，FFAT 约 9.9 MB | 目前没有固件挂载 FFAT；长录音后备 |

### 4.2 7C / 7F / 7G 的现状

- **7C**：已验收（2026-11-26）。手势在松手时统一结算（`tap`/`hold`/`drag_end`/`edge_back`），`hold` 不是按下事件。
- **7F**：已验收（2026-11-26）。`touchBeginAt` 打 `DOCK_PRESS`，抬起/滑出打 `DOCK_RELEASE`（`reason=up/leave`），按下填充 #E4E0F8（一帧 4 段 6.23 ms）。**这是语音 PTT 的事件源。**
- **7G**：已验收（`docs/STAGE7G_RESULT.md`，用户 2026-11-26「按完了，都符合」/「通过」）。规则：7C tap（move ≤32 px、dur ≤1000 ms）落点在按钮命中格且抬手时按压态仍在 → `PAGE_OPEN`；>1 s 长按不打开；页面隐藏底栏；左缘滑动返回。**语音层不改 7G 的 tap 规则。**

### 4.3 PTT 路线

**Option A（MVP，默认）：不改造硬件，双 I2S 控制器 + 7G 事件。**

- 麦克风 `micI2S` 开机初始化并常开；功放 `ampI2S` 按需初始化。
- MIC 格 ≤1000 ms：继续由 7G 处理（打开 MIC 页；滑出不跳页）。语音层只丢弃自己的短缓冲。
- MIC 格 >1000 ms：语音层接管，录音、上传；7G 的 tap 判定因 dur>1000 ms 不会开页。
- 取消：按住后向上滑出底栏（`reason=leave`）、横向滑入相邻格（`reason=leave`），或下滑：起始 y<311、释放 y=311 且向下位移 ≥24 px（阈值 8B 调参；7C 把 y 钳在 311，见 §5.1）。
- 代价：麦克风常开时 WS2812 乱闪；BOOT 键仍不可用；底栏页面隐藏，只能在 HOME 说话。
- 若不能接受 WS2812 乱闪：每次按下再 `begin()` 麦克风，跳过 ≥800 ms 样本（会丢首词，见 §6），或做 Option B。

**Option B（后续，音频整合时）：共享总线改造。**

- 把麦克风 `SCK/WS` 从 `48/0` 挪到功放的 `19/20`（`SD` 仍为 3），一块 I2S 控制器全双工；`GPIO48` 还给 WS2812、`GPIO0` 还给 BOOT 键。
- 收益：麦克风常开不再闪 RGB；BOOT 键可做真正物理 PTT；一块控制器即可全双工，为将来打断（barge-in）铺路。
- 成本：断电改线 + 19/20 需要“1 母转 2 母”分线；属于 `STAGE5_AUDIO.md` 已规划的第三步。
- **录音/回放可并发不是 Option B 独有收益**：双控制器本来就能并发；MVP 仍然规定“说话时不回放、回放时不录音”的交互规则，避免 TTS 回声。

## 5. MVP 交互与 UI

### 5.1 状态机与事件守卫

状态：`IDLE`、`RECORDING`、`UPLOADING`、`THINKING`、`SPEAKING`、`ERROR`；开机前 800 ms 为内部 `WARMUP`（PTT 忽略，沿用开机画面）。

```text
IDLE ──MIC press──► RECORDING ──release(up), dur>1 s──► UPLOADING
  ▲                     │                                   │
  │                     ├─release(up), dur≤1 s──► 丢缓冲，交 7G（开页）
  │                     ├─release(leave)────────► 丢缓冲，IDLE
  │                     ├─下滑：起始 y<311、释放 y=311、dy≥24px─► 丢缓冲，IDLE
  │                     └─15 s 计时─────────────► UPLOADING（锁存 autoStop）
  │                                                               │
  │                                                        请求体发送完成
  │                                                               ▼
  │                                                          THINKING
  │                                                               │ /v1/voice 返回
  │                                                               ▼
  │                                                          SPEAKING ◄─ TTS 首块
  │                                                               │
  └──────────────────────────── TTS 结束 ─────────────────────────┘
```

事件×状态矩阵（只列会改变状态或必须显式忽略的项）：

| 事件 | IDLE | RECORDING | UPLOADING | THINKING | SPEAKING | ERROR |
|---|---|---|---|---|---|---|
| `DOCK_PRESS(mic)` | 开始录音；启动 15 s 计时 | 忽略 | 忽略（MIC 置灰） | 忽略 | 忽略（防 TTS 回声） | 忽略 |
| `DOCK_RELEASE(up)` | 忽略 | ≤1000 ms：丢缓冲，交 7G；>1000 ms：封 WAV → UPLOADING | 忽略 | 忽略 | 忽略 | 忽略 |
| `DOCK_RELEASE(leave)` | 忽略 | 丢缓冲 → IDLE | 忽略 | 忽略 | 忽略 | 忽略 |
| 15 s 计时 | — | 封 WAV → UPLOADING；锁存 `autoStop` | — | — | — | — |
| 请求体发送完成 | — | — | → THINKING | — | — | — |
| `/v1/voice` 返回 | — | — | — | 请求 `/v1/tts` | — | — |
| TTS 首块 | — | — | — | → SPEAKING | — | — |
| TTS 干净结束 | — | — | — | — | → IDLE | — |
| 错误 / 超时 | → ERROR | → ERROR | → ERROR | → ERROR | → ERROR | 2 s 后 IDLE |
| 20 s 看门狗 | — | 强制 IDLE；后续 release 丢弃 | — | — | — | — |

硬性规则：

- **一次按住最多一次 `POST /v1/voice`**；15 s 自动停止后锁存，20 s 才抬起也不产生第二次请求/第二次状态变化。
- `UPLOADING/THINKING/SPEAKING` 期间 MIC 格置灰、不响应按下；防止录到 TTS 回声或并发请求。
- 丢失 release 由 20 s 看门狗复位；复位后到下一次 `DOCK_PRESS` 前的 release 一律丢弃。
- 短按（≤1000 ms）不录音、不上传；7G 的 `PAGE_OPEN`/滑出不跳页行为保持不变。
- 最短有效语音 >1 s；最长 15 s；两者都由语音层计时，不改 7C 的全局手势分类器。
- 状态机不直接调用 7G 的页面函数；短按的页面跳转仍由 7G 自己处理。

### 5.2 UI 文案（只用现有字形）

| 状态 | 主行（11M） | 副行（9R） | 强调色 |
|---|---|---|---|
| IDLE | `待机中` | `我在这里哦~` | 无 |
| RECORDING | `听着呢` | `当前电平` | 薄荷 |
| UPLOADING | `WAIT`（ASCII） | `我在这里哦~` | 薄荷/置灰 |
| THINKING | `工作` | `我在这里哦~` | 薄荷 |
| SPEAKING | `SPEAK`（ASCII） | `我在这里哦~` | 薄荷 |
| ERROR | `ERROR`（ASCII） | ASCII 错误码（如 `E_TTS`） | 提示色 |
| 15 s 达上限 | `听着呢` 不变 | `MAX 15s`（ASCII，1.5 s） | 薄荷 |

- 不新增字形；`录音/思考/说话/错误码` 等中文词留到 8F 再做字体生成（`tools/gen_lumi_assets.py`）。
- ERROR 副行是**错误码本身**，不是字面“错误码”；`E_ASR/E_LLM/E_TTS/E_NET/E_AUTH` 都是 ASCII。
- 不显示任何未实测数据（不编造 Wi-Fi、电量、时钟）。
- 状态变化只重绘状态卡与底栏 MIC 区域；沿用 7C/7F 的 damageRect 与一帧渲染路径。
- 录音中 MIC 格保持 7F 的按下填充；UPLOADING/THINKING/SPEAKING 置灰；回到 IDLE 恢复。

### 5.3 底栏与页面

- 7G 已验收；MIC 格 ≤1000 ms 仍打开 MIC 占位页，>1000 ms 录音；其他三格行为不变。
- PTT 只在 HOME 的底栏可用；进入 7G 页面后底栏隐藏，需左缘返回 HOME 再说话（MVP 接受）。
- MIC 页（8F）作为电平表/录音详情页，不承载录音本身。

## 6. 音频格式、缓冲与电源

| 项 | 决定 |
|---|---|
| 采集 | 16 kHz、16-bit、单声道（取 INMP441 左声道）；与 stage5 实测一致 |
| 麦克风初始化 | `micI2S` 开机 `setPins(48,0,-1,3)` + `begin(..., 16000, 16, STEREO)`，之后常开；开机前 800 ms 忽略 PTT |
| 冷启动漂移 | INMP441 冷上电约 800 ms（数据手册 2^18 SCK ≈512 ms + DC 建立）；stage6 复核要求每次成功 `begin()` 后按样本跳过 800 ms。**MVP 用常开麦克风避开每次按下的漂移**；若改为按下再 `begin()`，必须跳 800 ms 且接受首词丢失 |
| 首次录音验证 | 8B 记录开机后首次录音与后续录音前 1 s 的每 50 ms AC RMS 与 DC；通过：DC 在稳态 ±100、AC 800 ms 回到安静基线、无削波、已知短语 ASR 含首词 |
| 容器 | 标准 44 字节 WAV 头；ESP32 组头，服务器可直接用或转码 |
| 缓冲 | PSRAM `heap_caps_malloc(MALLOC_CAP_SPIRAM)`；15 s = 480,000 B + 44 B；上电一次性分配 |
| 上限 | 15 s（480 KB）；内部堆约 333 KB 只够约 10.4 s，不作为主缓冲 |
| Flash | 约 9.9 MB FFAT，约 5 分钟 16 kHz PCM；MVP 不用，避免擦除/cache 风险 |
| 回放 | 服务器返回 s16le / mono / 16 kHz；ESP32 复制到左右声道写 `ampI2S` |
| 音量 | MAX98357A 的 GAIN 悬空固定 9 dB，**没有软件音量寄存器**；服务器/设备把 s16 数字衰减到 ≤13% 满幅（约 -18 dBFS，对齐 stage5 `AMP_DAC=4200`），并加上电渐变 |
| 供电 | 全部 USB 5V；8D 观察是否重启/短写；电池规格确认前不接电池 |

关于“边读边写 Flash”：本板不需要。PSRAM 写入带宽足够 16 kHz（32 KB/s），15 s 缓冲一次性上传即可；如果将来要做常听/超长录音，再评估 FFAT 分块与双核流水线。

## 7. 服务器与 API 契约（服务器模式，测试/可选）

服务器：Python 3 + FastAPI + uvicorn + httpx；`.env` 放 `SILICONFLOW_API_KEY`、`DEVICE_TOKEN`；**ffmpeg 必装并锁定版本**（启动自检，缺失时拒绝启动；`MOCK=1` 除外）。仓库提供 `.env.example`，`.env`/`.env.*` 不提交。

| 方法/路径 | 请求 | 响应 | 总预算 | 说明 |
|---|---|---|---|---|
| `GET /health` | — | `{"ok":true,"provider":"siliconflow","mock":false,"ffmpeg":true}` | 2 s | 设备启动自检 |
| `POST /v1/asr` | 原始 WAV（`audio/wav`，≤1 MB） | `{"text":"..."}` | 20 s | 调试；服务器决定直传或转 MP3 |
| `POST /v1/voice` | 原始 WAV（`audio/wav`，≤1 MB） | `{"transcript":"...","reply":"..."}` | **服务端总 30 s**；设备超时 40 s | ASR + LLM 一次往返；重试在服务端预算内 |
| `POST /v1/tts` | `{"text":"...","voice":"claire"}` | `audio/pcm` chunked，s16le/mono/16 kHz | 首块 ≤8 s；设备总 30 s | 服务器等上游首块后才发 200 |
| `GET /v1/config` | — | 采样率/格式/最大字数/模型 | 2 s | 可选，便于设备对齐 |

- 鉴权：所有 `/v1/*` 要求 `X-Device-Token`；不匹配 401。token 放设备 `voice_secrets.h` 与服务端 `.env`。
- 请求体：≤1 MB；校验 `Content-Type: audio/wav` 与 RIFF/WAVE 头；非法 415/400，不进入 ASR。
- 速率限制：每 token/IP 10 次/分钟；超限 429。服务器另有 ASR/LLM/TTS 各自的连接与读取超时。
- 错误：`{"error":{"code":"...","message":"..."}}`；设备显示 ASCII code。
- 重试：**只在服务端**在上游首字节前重试一次（ASR/LLM/TTS 各自），且必须落在总预算内；设备只在请求体未发完前的连接失败时重试一次。`/v1/tts` 一旦开始收音频绝不重试。429 作为“有界延迟后重试一次”的独立错误码处理，不与 4xx 一揽子规则混淆。
- `/v1/tts` 流语义：
  - 服务器等到 SiliconFlow 首个音频块后才发 200；上游 4xx/5xx 仍映射为 JSON error。
  - 流中失败：**不发送终止 0 长块**（或发送定义的终止错误帧），设备把不完整 chunked 体判为 ERROR。
  - 成功判据：干净终止 + 非零字节；零长度/过短流（<100 ms）一律 ERROR。
  - 设备检查 `HTTPClient` 返回值；Arduino-ESP32 4.0.0 用 `HTTPC_ERROR_CONNECTION_LOST`/`READ_TIMEOUT` 报告截断。
- Mock：`MOCK=1` 时返回固定文本与 1 s 正弦 PCM，用于无 Key/无网联调。
- 日志：默认只记耗时、长度、错误码；**不记 transcript/reply 原文**（`LOG_TEXT=1` 才记）；音频默认不落盘（`SAVE_AUDIO=1` 才存）。
- 监听：默认 `127.0.0.1:8787`；设备联调时在**可信家庭 LAN** 显式设 `BIND=0.0.0.0`；不可信网络前加 TLS/反向代理。
- 归一化回退矩阵（ffmpeg 必装）：

| 场景 | 首选 | 回退 |
|---|---|---|
| ASR 收 WAV | 直接上传 WAV | 转 MP3 32 kbps 后上传 |
| TTS `pcm` 是 s16le/mono/16 kHz | 直接转发 | ffmpeg 转 s16le/mono/16 kHz |
| TTS `pcm` 位深/声道/端序不符 | — | ffmpeg 重采样/重排 |
| TTS `wav` | 解析头后转发 | ffmpeg 去头/转码 |

LLM 约定：

- `model=deepseek-ai/DeepSeek-V3.2`（可配置）。
- system prompt：桌面小机器人，中文口语，回复 ≤120 字；不输出 GPIO/接线/命令；不假装执行了硬件动作。
- 保留最近 3 轮对话；MVP 不做工具调用。
- 流式 SSE 可选；MVP 等完整回复再做 TTS，降低复杂度。

设备流程：按下录音 → 松手（>1 s）→ `POST /v1/voice`（WAV）→ 请求体发完进入 THINKING → 收到 `reply` → `POST /v1/tts` → 首块进入 SPEAKING → 干净结束回 IDLE。

## 8. 硅基流动核验（2026-11-26）

| 能力 | 核验结果 | 未确认 |
|---|---|---|
| ASR | `POST https://api.siliconflow.cn/v1/audio/transcriptions`；multipart `file` + `model=FunAudioLLM/SenseVoiceSmall`；≤50 MB、≤1 h；返回 `{"text":...}`；不支持流式；计价页标免费 | WAV/PCM 是否接受（示例仅 mp3）；限流；中文准确率（需实测） |
| TTS | `POST /v1/audio/speech`；模型 `FunAudioLLM/CosyVoice2-0.5B`；`response_format` 支持 mp3/opus/wav/pcm；wav/pcm 采样率 8000/16000/24000/32000/44100（默认 44100）；`stream:true` 分块；8 个音色 alex/benjamin/charles/david/anna/bella/claire/diana；voice 必须带模型前缀，如 `FunAudioLLM/CosyVoice2-0.5B:alex`；输入 1..128000 字符；¥0.05/千字 | PCM 位深/声道/端序；stream+pcm 实测；计价单位歧义 |
| LLM | `POST /v1/chat/completions`；`deepseek-ai/DeepSeek-V3.2`；OpenAI 兼容；SSE；上下文 **164K**（官方 V3.2 博客）；大陆价 ¥4/M 输入、¥6/M 输出、¥0.40/M 缓存命中 | 代金券是否覆盖该模型；V4 系列并存时的模型清单 |

- 官方 `.cn` 的 chat 文档示例当前是 DeepSeek-V4，不含 V3.2；V3.2 的模型 id/上下文/价格以计价页与 V3.2 博客为准（见 §13）。
- 价格与“免费”都可能调整，以控制台账单为准；本文件只记录核验当日的公开值。

## 9. 延迟与成本预算

目标（局域网，实测为准）：松手 → 第一段声音 ≤5 s。

| 环节 | 预算 |
|---|---|
| 上传 480 KB WAV（Wi-Fi 局域网） | 0.3–1 s |
| ASR（免费模型，5–15 s 语音） | 0.8–2 s |
| LLM（≤120 字回复） | 0.8–2 s |
| TTS 首块 PCM | 0.5–1.5 s |
| 设备写 I2S | 实时 |

单轮成本（估算）：ASR ¥0；LLM 约 500 输入 + 100 输出 tokens ≈ ¥0.002 + ¥0.0006；TTS 100 字 ≈ ¥0.005；合计约 **¥0.01/轮**。每日 100 轮约 ¥1；以账单为准。

## 10. 安全与隐私

- **Key 存放（2026-11-27 更新）**：服务器模式下只在 `server/.env`；设备直连模式下在本地 `voice_secrets.h`。两种都**不打印、不日志、不上屏、不提交**。设备直连意味着能接触板子的人可通过 flash 读出 Key（用户已接受）；建议给设备单独的低配额 Key，可随时轮换/吊销。
- `voice_secrets.h` 与 `wifi_secrets.h` 一样本地保管；`.gitignore` 已加入 `firmware/**/voice_secrets.h`、`server/.env`、`server/.env.*`（保留 `.env.example`）。
- 服务器默认只监听 `127.0.0.1`；设备联调需在可信 LAN 显式 `BIND=0.0.0.0`。**残余风险**：明文 HTTP、静态 token、音频可被同网嗅探/重放；不可信网络前必须加 TLS/反向代理，并考虑 token 轮换。
- 服务器限制 1 MB 请求体、校验 RIFF/WAVE、每 token/IP 10 次/分钟，避免大请求和付费额度滥用。
- 音频默认不落盘；`SAVE_AUDIO=1` 才保存。文本默认不记录；`LOG_TEXT=1` 才记录。
- **README 已补充隐私段（2026-11-26）**：麦克风原始音频会经局域网到本地服务器，再发送到 SiliconFlow 做 ASR；文本发送到 SiliconFlow LLM/TTS；设备只保留当前 15 s PSRAM 缓冲；默认不留存。
- LLM 不直接输出 GPIO/接线/命令；障碍物与停止逻辑始终优先于云端指令。
- 不编造 UI 数据；错误用真实 ASCII 错误码。
- 依然不接电池、不改摄像头/屏幕接线；任何改线断电操作。

## 11. 阶段计划 8A–8G

| 阶段 | 内容 | 验收 | 依赖 |
|---|---|---|---|
| **8A** | 服务器骨架 + PC 录音文件跑通 ASR/LLM/TTS；ffmpeg 自检；测 WAV vs MP3、PCM 位深/声道/端序、stream 终止；mock 模式 | 真实中文 WAV → 正确文字；文字 → 合理回复；文字 → 可听的 s16le/mono/16 kHz；记录三段耗时、首块延迟、费用；`/health` 显示 ffmpeg=true；WAV 拒收时 MP3 回退成功 | 服务器与 Key；无需开发板 |
| **8B** | 设备端：以 7G 为基座，MIC 格 >1 s 录音 + PSRAM + WAV + `POST /v1/voice`；串口显示 transcript；7G 页面回归 | 按住 1.2 s 说一句、松手后串口出现正确文字；600/800 ms 轻点仍打开 MIC 页；999/1000/1001 ms 边界正确；20 s 长按在 15 s 恰好一次 POST、20 s 抬起无第二次；丢失 release 看门狗复位；首/后续录音 50 ms AC/DC 达标、已知短语含首词；下滑/上滑/侧滑取消都不上传；原地抬起一次上传；PSRAM 分配日志 | 8A；7G；Wi-Fi |
| **8C** | 接入 LLM 回复；请求体发完即 THINKING；串口显示回复 | 回复相关、≤120 字；10 次连续成功；THINKING 从发完请求体开始，不是 ASR 完成后 | 8B |
| **8D** | TTS PCM 回放：双 I2S 控制器、功放 + 扬声器；`POST /v1/tts` 流式写 I2S | 回复可听；数字衰减 ≤13% 满幅、上电渐变；无削波、无欠压重启；首块延迟记录；功放在麦克风常开时首次初始化稳定；扬声器型号与测量距离记录 | 2535 扬声器到货；功放接线 |
| **8E** | 端到端 + UI 五态 + 事件矩阵 + 取消/超时/重试 + 错误码 | 一次完整对话；THINKING/SPEAKING 按 MIC 被忽略；录音/回放不同时；下滑/上滑/侧滑取消；自动停止后 release 忽略；401/429/超时/截断/零长度各表现符合 §7；README 隐私段仍在 | 8B–8D |
| **8F** | MIC 页电平表 + 录音详情 + 需要的中文字形生成 | 页面真实反映电平/时长；字体覆盖实际字符串；左缘返回；7G 页面回归 | 8E（7G 已于 2026-11-26 验收） |
| **8G** | 唤醒词 / VAD / 多供应商 / 打断 | 单独规格 | 8F |

**2026-11-27 起**产品路径改为设备直连云端（§15）：8B–8E 中“经本地服务器”的部分改由设备直连实现；服务器模式保留用于对拍与抓包。8A 已实测的契约仍然有效。

8A 可以立刻开始；8B 用已验收的 7G 作基座；8D 等扬声器。Option B（共享总线）在 8D/8G 评估，不阻塞 8A–8C。

## 12. 风险与未决

1. **ASR 是否接受 WAV**：官方只有 mp3 示例。8A 必须实测；不接受则由服务器转码。
2. **TTS PCM 的位深/声道/端序**：未文档化。8A 实测；服务器归一化。
3. **stream+pcm 组合**：文档标支持，需实测首块延迟与 chunk 边界；截断必须能判错。
4. **计价单位与代金券**：¥0.05/千字的口径、V3.2 是否可用券，以控制台为准。
5. **扬声器未到货**：8D 的硬件前提；功放本体与 2535 都未听测。
6. **双控制器首次并发**：麦克风常开、功放按需初始化；两个 `I2SClass` 实例同时活动未实测，列入 8D 前置。
7. **WS2812 乱闪**：麦克风常开时必然发生；Option B 可消除；8B 记录该现象。
8. **MIC 最短语音 >1 s**：为保留已验收的 7G 轻点开页，短于 1 s 的语音不会录音；若不可接受，再评估专用 MIC 页按钮或更长按。
9. **底边取消**：7C 把 y 钳到 311，下滑不会产生 `reason=leave`；语音层用“起始 y<311、释放 y=311、dy≥24 px”特判（阈值 8B 调参），需 8B 实测；起始就在 311 的按压只能靠上滑/侧滑取消。
10. **首字与冷启动**：常开麦克风避开每次按下漂移；开机 800 ms 内忽略 PTT；首次录音仍要测 DC/AC。
11. **服务器地址与防火墙**：设备需要固定局域网地址；PC 休眠会断链；默认只监听 127.0.0.1。
12. **明文 HTTP / 静态 token**：可信 LAN 的 MVP 接受；不可信网络前加 TLS/反代与 token 轮换。
13. **固定 9 dB 增益**：无软件音量；数字衰减与扬声器声压只能实测。
14. **模型可用性**：V3.2 / CosyVoice2 / SenseVoiceSmall 的上下线与改名。
15. **隐私**：语音会离开局域网到 SiliconFlow；README 已说明，8E 继续验收。
16. **设备直连的 Key 风险**：Key 在设备 flash，可被物理读取；缓解：专用低配额 Key、可轮换、不上屏/不日志。用户 2026-11-27 已接受。
17. **设备直连的 TLS/时钟**：证书校验需要正确的系统时间；SNTP 失败时必须报 `E_TLS`，不得降级 `setInsecure`。core 4.0.0 的 CA bundle API 需编译验证。
18. **设备网络路径未测**：PC 走 TUN 可直连；设备走路由器，需单独验证 `api.siliconflow.cn` 可达与延迟。

## 13. 来源

- SiliconFlow 语音转写：<https://docs.siliconflow.com/cn/api-reference/audio/create-audio-transcriptions>（备用：<https://api-docs.siliconflow.cn/docs/api/audio-transcriptions-post>）
- SiliconFlow 语音合成：<https://docs.siliconflow.com/cn/api-reference/audio/create-speech>（备用：<https://api-docs.siliconflow.cn/docs/api/audio-speech-post>）
- SiliconFlow 对话补全：<https://docs.siliconflow.cn/cn/api-reference/chat-completions/chat-completions>（注意：当前示例为 DeepSeek-V4，不含 V3.2）
- SiliconFlow 模型与计价：<https://siliconflow.cn/pricing>
- DeepSeek-V3.2 官方博客：<https://www.siliconflow.com/zh/blog/deepseek-v3-2-now-on-siliconflow-reasoning-first-model-built-for-agents>
- 用户提供的 2026-11-25 聊天记录（方案讨论，非官方文档）
- 本仓库：`docs/STAGE5_AUDIO.md`、`docs/STAGE6_MIC_REVIEW.md`、`docs/BOARD_PINMAP.md`、`docs/STAGE7C_RESULT.md`、`docs/STAGE7F_RESULT.md`、`docs/STAGE7G_RESULT.md`、`logs/stage7g_run_console.log`

## 14. 复核记录

- 2026-11-26：3 路评审（硬件/音频、API/协议、产品/安全）+ 3 路独立反驳 + 汇总；18/18 CONFIRMED、0 REFUTED。
- 已并入本 v0.2 的关键项：7G 验收事实、MIC 1000 ms 边界、双 I2S 控制器、事件×状态矩阵、15 s/20 s 守卫、`/v1/voice` 总预算、`/v1/tts` 首块/截断语义、重试归属、ffmpeg 必装、服务器请求体/速率限制、固定增益数字衰减、README 隐私段、可用来源 URL。
- 复核未覆盖：独立 UI 视觉评审、固件运行时/并发/PSRAM-DMA 时序、FastAPI 实现细节、真实端到端延迟与成本；这些由 8A 实测或后续专项覆盖。

## 15. 设备直连云端（独立模式，2026-11-27 用户决定）

用户决定：机器人必须独立工作，SiliconFlow API Key 做进设备本地 `voice_secrets.h`。服务器模式（§7）降为测试/可选；本节是固件实现的契约，数据来自 `stage8a-result.md` §5 的真机实测。

### 15.1 链路

```text
唤醒词（板端 ESP-SR）→ 5 s 聆听窗 + VAD
  → PSRAM WAV（16 kHz / mono / 16-bit）
  → HTTPS POST api.siliconflow.cn/v1/audio/transcriptions   (multipart, SenseVoiceSmall)
  → HTTPS POST api.siliconflow.cn/v1/chat/completions        (DeepSeek-V3.2, 3 轮历史)
  → HTTPS POST api.siliconflow.cn/v1/audio/speech            (CosyVoice2, pcm, 8 kHz, stream:true)
  → 1 MB PSRAM 环形缓冲 → I2S → MAX98357A → 扬声器
```

PC 不参与产品链路；服务器只用于开发期对拍。

### 15.2 实测确认的 HTTP 契约

| 调用 | 请求 | 实测 |
|---|---|---|
| ASR | `POST /v1/audio/transcriptions`，multipart `model=FunAudioLLM/SenseVoiceSmall` + `file=audio.wav (audio/wav)` | 直接收 WAV；中文 2.93 s；非语音会幻觉（正弦→“Okay.”） |
| LLM | `POST /v1/chat/completions`，`{"model":"deepseek-ai/DeepSeek-V3.2","messages":[...],"max_tokens":200,"temperature":0.7,"stream":false}` | 中文回复 2.79–4.22 s；usage 80–102 tokens |
| TTS | `POST /v1/audio/speech`，`{"model":"FunAudioLLM/CosyVoice2-0.5B","input":"...","voice":"FunAudioLLM/CosyVoice2-0.5B:claire","response_format":"pcm","sample_rate":8000,"stream":true}` | `audio/pcm` chunked；无头裸 s16le / mono；16 kHz 实测仅 0.62× 实时，8 kHz 1.34×（2026-12-13，`stage7k_ttsrate2.log`）；chunk 最大间隔约 0.8 s |

- 头：`Authorization: Bearer <KEY>`；ASR 用 `Content-Type: multipart/form-data; boundary=...`；LLM/TTS 用 `application/json`。
- system prompt 与服务端一致：中文口语、≤120 字、不输出 GPIO/命令、不假装操作硬件。保留最近 3 轮 user/assistant。
- 端点与模型 ID 必须与上表完全一致。

### 15.3 固件实现要求

- **TLS**：`WiFiClientSecure` + CA bundle 或固定根证书；先 SNTP 校时再握手；证书/时间失败报 `E_TLS`，**禁止** `setInsecure()` 进入产品固件。core 4.0.0 的 bundle API 与 SiliconFlow 证书链需编译+上板验证。
- **Key**：`firmware/**/voice_secrets.h`（已 git-ignore），`#define SILICONFLOW_API_KEY "..."`；不打印、不上屏、不写日志、不提交。建议专用低配额 Key，便于轮换。
- **内存**：5 s WAV ≈160 KB + multipart 头，PSRAM 一次分配；TTS 使用 1 MB PSRAM 环形缓冲（8 kHz 约 65 s），voice 任务边收边写、`ttsplay` 任务并行读出；历史 3 轮。内部 RAM 不放大缓冲。
- **超时/重试**：连接 8 s；ASR 15 s；LLM 15 s；TTS 单次请求 20 s；整轮播放等待上限 150 s。首次请求失败且尚未播出时最多重试一次；TTS 开始后绝不重试。
- **流式播放**：整条回复一次 `stream:true` 请求，环形缓冲达到 16 KB（约 1 s）即开始；流未结束时环空写静音并计入 `starve_ms`；结束后 25 ms 淡出 + 排空 DMA；播放期间冻结屏幕刷新（SPI 串扰）。
- **ASR 静音防护**：VAD 确认有声才上传；空/过短 transcript 按 `E_ASR`；SenseVoice 对非语音产生幻觉是实测事实。
- **TTS 播放**：`HTTPClient` 的 chunked 解码必须正确（用 `HTTPClient::read()`，不要直接读裸 socket）；s16le/mono/16 kHz 无头；短流（<100 ms 或明显截断）按 `E_TTS`；数字衰减 ≤13% 满幅。
- **错误码**：`E_NET/E_TLS/E_AUTH/E_ASR/E_LLM/E_TTS/E_TIMEOUT`，屏幕只显示 ASCII。
- **串行**：一次只跑一轮；不做并发请求。

### 15.4 未验证（设备直连特有）

- ESP32-S3 的 TLS 证书校验 + SNTP 组合未跑过；CA bundle API 需按实际 core 版本编译验证。
- 设备所在 Wi-Fi 到 `api.siliconflow.cn` 的直连未测（PC 走 TUN；设备走路由器）；上板先做 `GET /v1/models` 期望 401。
- 采集→ASR 的真机延迟未测；8A 的耗时是 PC 侧。
- 扬声器未到货；TTS 可听性未验。
