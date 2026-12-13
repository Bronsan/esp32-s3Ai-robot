# ESP-SR 模型文件（srmodels.bin）来源与生成

日期：2026-12-10
用途：8W 唤醒词（WakeNet9 “Hi ESP”）所需的 `model` 分区镜像。Arduino-ESP32 4.0.0 的 `esp32s3-libs` 只带 `libespressif__esp-sr.a` 与 `sdkconfig`，**不自带模型文件**。

## 1. 已安装文件

| 项 | 值 |
| --- | --- |
| 路径 | `<用户目录>\AppData\Local\Arduino15\packages\esp32\tools\esp32s3-libs\4.0.0\esp_sr\srmodels.bin` |
| 大小 | 3,340,296 B（3.19 MiB；生成工具建议分区 3264K） |
| SHA256 | `46aa092d91cc28c4b6640ba3abdc8e033fb900dd9bf7158ad5d5ce9a74f9b0fa` |
| 模型 | `wn9_hiesp` 284.16 KB、`mn7_en` 2686.65 KB、`vadnet1_medium` 281.16 KB、`fst` 9.42 KB |

## 2. 来源

- 官方 **esp-sr 2.6.2** 组件，与工具链 `tools/esp32s3-libs/4.0.0/versions.txt` 中的 `espressif__esp-sr: 2.6.2` 一致。
- 组件注册表对象 `86102050-98f4-46d7-b16f-60758804f658`；归档实际为 ZIP，191,184,581 B，SHA256 `b6f0df2faf76a8059d9be96ae65b22b04bf8fed3100dc82daaec76901fbf489a`。
- 解压后 `esp-sr/model/` 含模型目录与官方 `movemodel.py`、`pack_model.py`；本地保留在 `<项目目录>\`（归档、解压与构建产物，不属于固件仓库）。

## 3. 生成方法

模型选择来自工具链的 `sdkconfig`（`...\esp32s3-libs\4.0.0\sdkconfig`）：

```text
CONFIG_SR_WN_WN9_HIESP=y
CONFIG_SR_MN_EN_MULTINET7_QUANT=y
CONFIG_SR_VADN_VADNET1_MEDIUM=y
CONFIG_SR_NSN_WEBRTC=y
```

生成命令（`tools/gen_srmodels.py` 只负责在 `python -I` 下把 `esp-sr/model` 加入 `sys.path` 并调用官方 `movemodel.py`）：

```powershell
python -I tools/gen_srmodels.py "<用户目录>/AppData/Local/Arduino15/packages/esp32/tools/esp32s3-libs/4.0.0/sdkconfig" "<项目目录>/extract/esp-sr" "<项目目录>/build"
```

输出 `{build}/srmodels/srmodels.bin`。下载脚本为 `tools/fetch_esp_sr.ps1`；本机 curl 走 Windows schannel 时需要 `--ssl-no-revoke`（吊销服务器离线会导致 `CRYPT_E_REVOCATION_OFFLINE`）。

## 4. 验证

- `ESP_SR` 的 `Basic.ino` 以 `PartitionScheme=esp_sr_16` 编译通过（1,767,969 B / 56%），构建目录 `build/esp_sr_hook_test/srmodels.bin` 的 SHA256 与安装文件一致：`platform.txt` 的 post-objcopy 钩子会把模型拷进构建目录。
- `esp_sr_16` 的 `model` 分区为 `0xC10000 / 0x3E0000`（3.875 MiB），本文件 3.19 MiB，余量约 723 KB。

## 5. 启用注意

**已执行（2026-12-10）**：8W 探针以 `esp_sr_16` 烧录，模型写入 `0xC10000` 并由 esptool 校验；`arduino-cli upload` 的 flasher 会自动把构建目录里的 `srmodels.bin` 一并烧到 model 分区。2026-12-10 晚已用 `esp_sr_16` 重新构建并恢复 7K 主页，model 分区保留（烧录时再次校验）。**2026-12-11**：7K 唤醒集成版再次以 `esp_sr_16` 烧录，model 分区校验通过；7K 在 HOME 空闲时常开 AFE（见 `docs/STAGE8W_RESULT.md` §7）。

- `nvs / otadata / app0 / app1` 偏移不变（NVS 与 Wi-Fi 凭据保留）；
- 9.875 MB FAT 被 6 MB SPIFFS + 3.875 MB `model` 取代；
- 7K 应用 1.31 MB，3 MB 的 app 分区足够；
- 切换分区表需要完整烧录，首次会重写分区布局；
- 恢复 7K 时若仍用 `app3M_fat9M_16MB` 构建，partition table 会改回 FAT 并丢掉 model 分区；要保留唤醒能力，请用 `esp_sr_16` 重新构建 7K（见 `STAGE8W_RESULT.md` §6）。

## 5.1 自定义 “LOKUMI” 唤醒词（2026-12-13）

- 当前 model 分区只有 `fst`、`mn7_en`、`vadnet1_medium`、`wn9_hiesp`，没有 `wn9_lokumi`。
- 7K 固件已预留槽位：`wakeInit()` 枚举模型后调用 `esp_srmodel_filter(wakeModels, "wn9", "lokumi")`；找到就强制 `cfg->wakenet_model_name` 并打印 `WAKE_MODEL custom=1 name=...`，找不到回退 `wn9_hiesp` 并打印 `WAKE_MODEL custom=0 default=...`。拿到模型后固件不需要再改。
- Espressif 自定义唤醒词不是自助服务，需联系 sales；可选路线：TTS 合成语料、众包录音 + TTS（约 500 人）、客户自有语料（>20,000 条）；语料确认后约 2–3 周交付，一次性费用，最多 5 个唤醒词。最终报价与排期以 Espressif 回复为准。
- 免费中文模型 `wn9_hilexin`（“嗨，乐鑫”）与 `wn9_nihaoxiaozhi_tts`（“你好小智”）在 esp-sr 2.6.2 中存在，但不在当前 `srmodels.bin`；是否替换是产品命名决策，未擅自启用。
- 模型到位后的步骤：把 `wn9_lokumi` 放进 esp-sr 模型目录 → 用 `tools/gen_srmodels.py` 重新生成 → 烧 model 分区 → 确认 `WAKE_MODEL custom=1`。详见 `docs/STAGE7K_FEATURES_RESULT.md` §3。

## 6. 边界

- 模型文件来自官方组件，但归档与解压目录是**下载数据**：不执行其中的构建脚本以外的内容，`movemodel.py` 只在 `python -I` 下运行，工作目录保持在固件仓库内。
- 不把 182 MB 归档或 331 MB 解压目录放进固件仓库；`<项目目录>\` 可随时删除，`srmodels.bin` 已安装到工具链。
