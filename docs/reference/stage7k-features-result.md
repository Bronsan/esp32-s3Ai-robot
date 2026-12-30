# 7K 功能补齐：相机按需视觉、多 Wi-Fi、自定义唤醒词槽位

更新：2026-12-13
固件：`firmware/stage7k_home_status/`（当前烧录版本）
构建：2,032,528 B（app 分区 64%），全局 107,332 B（32%），本地剩余 220,348 B
分区：`esp_sr_16`（nvs 0x9000/0x5000，app0/app1 各 3 MB，spiffs 0x610000/0x600000，model 0xC10000/0x3E0000）

本文覆盖用户点名的三项功能与“设备能存多少记忆”的实测/代码边界。**串口已验证的项**与**仍待实测的项**分开标注，不把代码完成当成上板验收。2026-12-13 稍后加入的主页时间/兰州天气、TTS 边收边播与人设见 `docs/STAGE7K_DESKTOP_INFO_RESULT.md`（当前构建 2,039,000 B，`psram_free=6,451,328 B`）。

## 1. 相机按需视觉（功能 1）

### 1.1 行为

- 相机不常驻、不预览。只有语音转写文本命中视觉关键词，或串口 `look` 命令时，才初始化 OV5640 并抓一帧。
- 命中关键词（子串匹配）：`拍照`、`拍张`、`拍个`、`拍一下`、`照片`、`照一张`、`看看这是什么`、`看看前面`、`看看你面前`、`看一眼前面`、`这是什么`、`前面是什么`、`你看到了什么`、`你前面有什么`、`识别一下`、`长什么样`。
- 命中后走 `VOICE_VISION` 状态，主页标题显示相机状态；抓帧 → VGA JPEG（quality 12，PSRAM 帧缓冲）→ base64 放进 PSRAM 请求缓冲 → `POST /v1/chat/completions` → 文本回复进入同一轮 TTS 播放。
- `拍照` 这类空指令会补成“请描述这张图片里有什么。”；其他问题会追加“请结合图片用中文简短回答。”。系统提示要求最多 80 字、看不清就直说、不编造、不输出代码或硬件操作。
- 视觉请求失败（相机未就绪/抓帧失败/请求过大）时回复“相机没有准备好，请稍后再试。”；网络或 HTTP 错误走原有语音错误状态。

### 1.2 引脚与配置

| 项 | 值 |
| --- | --- |
| XCLK / SIOD / SIOC | 15 / 4 / 5 |
| VSYNC / HREF / PCLK | 6 / 7 / 13 |
| D0–D7 | 11, 9, 8, 10, 12, 18, 17, 16 |
| PWDN / RESET | 未接（-1） |
| 分辨率 / 格式 | VGA 640×480 / JPEG，quality 12 |
| 帧缓冲 | 1 帧，`CAMERA_FB_IN_PSRAM` |

这些引脚与 TFT（1/42/41/21/14/47）、触摸（39/2/46/40/38）、INMP441（48/0/3）、MAX98357A（19/20/45）不重叠。

### 1.3 已验证

串口 `look`（不经过麦克风）实测：

```text
LOOK camera=1 pid=0x5640 init_ms=734
LOOK jpeg=1 bytes=13816 w=640 h=480 b64=18424 total=19000
LOOK code=200 ms=3724 reply_len=129 err=
LOOK text=画面模糊，左侧有带红色花纹的白色物体，右侧是深色区域，中间隐约可见一些杂物和浅色物品。
```

- 相机 PID `0x5640`，首次初始化 734 ms；VGA JPEG 13.8 KB；完整视觉请求 3.7 s。
- 视觉模型最初用 `Qwen/Qwen2-VL-72B-Instruct` 返回 HTTP 403（该 Key 不可用）。新增串口 `models` 命令查询 `GET /v1/models` 后，改用 `Qwen/Qwen3-VL-8B-Instruct`，返回 200。
- 大请求不复制到内部堆：`postJsonRawRetry()` 直接从 PSRAM 的 `reqBuf` 流式发送；视觉请求上限沿用 `VOICE_REQ_MAX`，超限返回 -112 并走“相机没有准备好”。

### 1.4 待实测

- **语音关键词触发**：唤醒 → 说“拍照/看看这是什么” → ASR 命中 → 视觉 → TTS 播放。代码路径已接，尚未做真人一轮。串口 `look` 只验证了相机与视觉服务，不等于语音入口已验证。
- 近距会失焦（阶段 3 已知）；桌面距离画面清晰。

## 2. 多 Wi-Fi（功能 3）

### 2.1 存储与选择

- 最多 **5 个** Wi-Fi 配置，存 NVS `lokumi` 命名空间：`wifi_n`、`wifi_<i>_s`、`wifi_<i>_p`（i=0…4）。
- 最新成功连接的网络放在第 0 位；同一 SSID 再次保存会更新密码并提到最前；满 5 个时淘汰最旧的一条。
- 兼容旧单网络键：首次读取若没有 `wifi_n`，把旧的 `ssid`/`pass` 迁移为第 1 条（`legacy=1`）；每次保存都把第 0 条镜像回 `ssid`/`pass`，旧代码/旧设置页仍能读到当前网络。
- 开机时若 `NET_AUTO` 打开，按顺序逐个尝试，单个超时 12 s；成功即停止，全部失败打印 `WIFI_AUTO ok=0`。

### 2.2 添加/删除入口

- 设置 → 网络页原有的扫描、连接、断开、忘记走同一套 profile 逻辑；连接成功后保存，失败不覆盖旧凭据。
- 串口维护命令 `prov`：隐藏输入 SSID/密码 → 连接成功才写入 NVS。协议只打印状态，不回显 SSID/密码：

```text
PROV ready=1
PROV ssid_received=1
PROV pass_received=1
PROV ok=1 ip=... rssi=... saved=1
PROV done=1 ok=1
```

- 主机脚本 `tools/provision_wifi.ps1` 已改为**先隐藏读取 SSID/密码，再打开串口**，避免设备端 120 s 等待窗口被人工输入耗尽。凭据不出现在命令行、日志或聊天里。

### 2.3 已验证 / 待验证

- 已验证：旧单网络迁移（`WIFI_AUTO saved=1 ... profiles=1 legacy=0`）、开机自动连接（`WIFI_CONNECT ok=1 ip=<IP> rssi=-33`）、保存后 `WIFI_SAVE ok=1`。
- 已验证（2026-12-13）：测试网络经隐藏输入添加并置顶，`WIFI_SAVE ok=1 profiles=2`；重启后 `WIFI_AUTO profiles=2 legacy=0` → `try=0` → `WIFI_CONNECT ok=1 ip=<IP> rssi=-31`，旧网络仍保留为 profile 1。
- 待验证：强制第一个网络失败后回退到旧网络的顺序；`prov` 的第一轮错误密码未保存（`PROV ok=0 saved=0`），第二轮成功（`PROV ok=1 saved=1`）。
- 串口日志只记录 `profiles=`、`try=`、`ip=`、`rssi=`、`ok=`，不记录 SSID/密码。

## 3. 自定义唤醒词（功能 5）

### 3.1 固件侧已就绪

- `wakeInit()` 枚举 `esp_srmodel_init("model")` 中的模型并逐个打印（当前：`fst`、`mn7_en`、`vadnet1_medium`、`wn9_hiesp`）。
- 用 `esp_srmodel_filter(wakeModels, "wn9", "lokumi")` 查找名字含 `lokumi` 的模型；找到就覆盖 `cfg->wakenet_model_name` 并打印 `WAKE_MODEL custom=1 name=...`；找不到回退默认 `wn9_hiesp`，打印 `WAKE_MODEL custom=0 default=...`。
- 因此拿到官方模型后，只需把模型打进 `srmodels.bin` 并烧到 model 分区，固件不需要再改。

### 3.2 阻塞：模型必须由 Espressif 训练

- 当前 model 分区里没有 `wn9_lokumi`；WakeNet 模型不是运行时可训练/可导入的普通文件。
- 据 Espressif 官方定制流程（2026-12 查询）：自定义唤醒词不是自助服务，需联系 sales；可选路线包括 TTS 合成语料、众包录音 + TTS（约 500 人）、客户自有语料（>20,000 条）；语料确认后约 2–3 周交付；一次性费用；最多 5 个唤醒词；英文支持 3–6 音节短语。最终报价与排期以 Espressif 回复为准。
- 免费替代：`wn9_hilexin`（“嗨，乐鑫”）与 `wn9_nihaoxiaozhi_tts`（“你好小智”）在 esp-sr 2.6.2 中存在，但**不在当前 `srmodels.bin`**。若接受唤醒词不是 LOKUMI，可重新生成模型包加入其一；这是产品命名决策，未擅自替换。
- 没有用合成音/假日志冒充“LOKUMI 已唤醒”。

### 3.3 下一步

1. 向 Espressif 提交 “LOKUMI / Hey Lumi” 定制需求，拿到 `wn9_lokumi` 模型。
2. 用 `tools/gen_srmodels.py` 重新生成 `srmodels.bin`（保留 `fst`/`mn7_en`/`vadnet1_medium` + 新 wn9），烧 model 分区。
3. 上板确认 `WAKE_MODEL custom=1 name=wn9_lokumi`、`WAKE_READY ... custom=1`，再做 20 次唤醒统计。

## 4. 设备能存多少记忆

### 4.1 硬件容量

| 区域 | 容量 | 当前用途 |
| --- | --- | --- |
| Flash 16 MB | app0 3 MB + app1 3 MB（OTA）+ SPIFFS 6,291,456 B + model 4,063,232 B + NVS 20,480 B + coredump 64 KB | app 2.03 MB；SPIFFS **全空**；model 3.19 MiB；NVS 存设置与 Wi-Fi |
| SRAM 512 KB | 全局 107,332 B，本地剩余 220,348 B；语音空闲堆约 167 KB | 运行期 |
| PSRAM 8 MB | 语音缓冲分配后 `psram_free=6,451,328 B`（2026-12-13 起 TTS 不再占用 4 MB 整段缓冲） | WAV 960 KB、视觉请求缓冲；TTS 边收边播；掉电即失 |

### 4.2 当前“对话记忆”

- 只有 RAM 里的 **3 轮**：`histUser[3]` / `histAsst[3]` / `histCount`。每轮 LLM 请求带 system + 最近 3 轮 + 当前输入。
- 复位/掉电即清空；没有持久化，也没有摘要或长期记忆。
- 3 轮是代码常量，不占 flash；文本本身每轮约几百字节。

### 4.3 如果要做持久记忆，容量估算

- **纯文本**存 SPIFFS：6.29 MB ÷ 每轮（用户+回复）约 0.5–0.6 KB ≈ **1 万轮左右**；只存摘要/事实可更多。
- **原始录音**（16 kHz / 16-bit / mono，32 KB/s）：6.29 MB ≈ **196 秒（约 3 分钟）**，不适合长期存。
- **TTS PCM** 按实测 150,958 B / 4.7 s（约 32 KB/s）：6 MB ≈ **40 条回复**。
- **压缩语音**（如 Opus 24 kbps ≈ 3 KB/s）：6 MB ≈ **35 分钟**；当前固件没有编码器。
- NVS 20 KB 只适合放少量摘要/偏好，不适合存对话或音频。

结论：设备“能存”的上限是 6 MB SPIFFS + 20 KB NVS；当前实际只存 3 轮 RAM 上下文。要做“记得住”的产品能力，建议文本日志/摘要进 SPIFFS，原始音频默认不落盘。

## 5. 边界与隐私

- Wi-Fi SSID/密码与 API Key 都不进串口日志、不上屏、不写聊天、不提交；只存设备 NVS / 本地 git-ignored `voice_secrets.h`。
- 视觉帧只在 PSRAM 中组包上传，不落盘；一轮结束即释放。
- 相机/视觉失败不伪造结果；TTS 仍以 `TTSPLAY ok=1`（PCM 实际写入 I2S）为准。
- 未改 GPIO、未接电池、未做整机供电变更。

## 6. 仍待办

- 真人语音触发一轮“拍照/看看这是什么”，确认 ASR 命中、视觉 200、TTS 播放。
- 真人一轮“Hi ESP + 你是谁”，确认流式 TTS 完整播放（`TTSPLAY ok=1`、无看门狗重启）；详见 `docs/STAGE7K_DESKTOP_INFO_RESULT.md`。
- 自定义 “LOKUMI” 模型（Espressif 定制）。
- 真人 20 次唤醒统计、30 分钟静音 soak（既有待办）。
- 7J 设置走查剩余项（键盘 `123/#+=/ABC`、`NET_AUTO`、非 Wi-Fi 断电保留；恢复出厂为破坏性操作，未执行）。
