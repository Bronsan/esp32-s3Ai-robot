# 硬件识别记录

更新：2026-11-25。

证据分级：**实测** > **照片可读丝印** > **推测（明确标注，未确认）**。
本文件不给出未经验证的 GPIO 接线表。

## 1. ESP32-S3 主控开发板

| 项目 | 结论 | 证据 |
|---|---|---|
| 芯片 | ESP32-S3（QFN56），revision v0.2 | esptool 5.3.1 `flash-id` 实测 |
| Flash | 16 MB，quad，3.3 V，manufacturer 0x68，device 0x4018 | 同上 |
| PSRAM | 8 MB 内置（in-package，3.3 V，octal/OPI） | 同上（Embedded PSRAM 8MB AP_3v3）＋阶段 1 固件 `PSRAM=opi` 实测 |
| 模组 | `ESP32-S3-N16R8`；FCC ID `2AD6X-ESP32S3N16R8`；IC `29012-ESP32S3N16R8`；CMIT ID `2022DP2107` | 照片 `crop_back_module.png` |
| MAC | 已读取；不写入文档，以串口输出为准 | esptool 实测 |
| USB-UART 桥 | CH343（VID_1A86 / PID_55D3）→ COM4 | Windows PnP 实测 |
| 自动下载复位 | 可用，无需手动 BOOT | esptool 连接成功 |
| PCB 丝印 | `V1695`、`127294G_Y1127_231016` | 照片 `crop_board_mark.png` |
| 功能丝印 | `-: Camera`、`~: SD Card`、`*: PSRAM` | 照片 `crop_board.png` |
| 排针 | 2×20，2.54 mm；背面逐脚丝印（左列 `3V3…5V`，右列 `TX…GND`） | 照片 `2026-11-23_board_back_module.jpg`；完整转录见 `docs/BOARD_PINMAP.md` |
| 板型判断 | 与 **Freenove ESP32-S3-WROOM（FNK0085）/ 40-pin ESP32-S3-CAM** 同型（高置信，未实测） | 排针顺序、双 USB-C、CH343、24-pin 摄像头座、TF 卡比对 |
| 摄像头座 | 24-pin FPC 翻盖式；已按当前方向插入，OV5640 初始化成功 | 照片 `crop_back_camera_conn.png` + 阶段 3 实测 |
| 按键 / LED | `EN/RST`、`BOOT`；`ON`（绿）、`TX`、`RX`；`GPIO2` 普通 LED、`GPIO48` WS2812（阶段 4b 实测） | 照片 `crop_back_leds.png` + 阶段 4b 实测 |
| 接口 | 双 USB-C（`USB-UART` / `USB-OTG`）、TF 卡槽、摄像头 FPC 座 | 照片 |
| 板载元件 | 摄像头 FPC 座、TF 卡座、USB-C ×2、若干稳压/电平器件 | 照片，仅外观 |

**已确认的引脚限制：**

- `GPIO35/36/37` 被 N16R8 的 octal PSRAM 内部占用，**不能作普通 GPIO**（Espressif ESP32-S3-WROOM-1 数据手册）；排针上虽有丝印，也不要接外设。
- `GPIO2` 为板载普通 LED、`GPIO48` 为板载单像素 WS2812（阶段 4b 实测）；两者不作为外设空闲脚。
- `GPIO0/3/45/46` 为 strapping；`GPIO19/20` 为原生 USB；`GPIO4–18` 为摄像头信号（阶段 3 实测映射已确认）；`GPIO21` 已实测可用（TFT `DC`）；`GPIO38–40` 可能被 TF 卡座占用。详见 `docs/BOARD_PINMAP.md`。

**未确认：**

- 开发板厂商、商品型号、原理图、完整 GPIO 分配。
- 摄像头 24-pin 座 pin 1..24 的逐脚物理表（当前插入方向已工作，但未逐脚记录）。
- 板载 TF 卡座占用的 GPIO。
- `GPIO8` 是否另有板载 LED（`GPIO2/48` 已在阶段 4b 实测确认）。
- 板载 USB-OTG 口在固件中的枚举方式（后续单独测试，不影响阶段 1）。

**结论：** 阶段 1 只需要 USB-UART 口与 UART0，以上未知项不阻塞。
排针丝印已转录到 `docs/BOARD_PINMAP.md`，但它不是接线表；任何 GPIO 接线表必须等原理图/卖家资料或逐点实测确认后再生成。

## 2. 摄像头模组

- 状态：**已插入并实测通过**（2026-11-23）。板子完全断电后插入，重新上电正常启动，摄像头初始化成功。
- 传感器：**OV5640**（`esp_camera` 读取 `SENSOR_PID=0x5640`，VER=0，MIDH/MIDL=0x00）。
- 排线丝印（照片 `crop_camera.png`、`crop_camera_front.png`、`crop_camera_fpc_end.png`）：`DC-SM21`、`5640-B`、`03-V1`；端头印 `24/1`。
  - 早期记录把 `5640-B` 误读为 `SG40-B`，放大后已更正；现由 PID 实测确认 OV5640。
- FPC 规格：**24 pin 已确认**（端头 24 个金手指 + 座子 24 个触点）；按座宽估算 **0.5 mm pitch**（未用卡尺实测）。
- 板载座：24-pin FPC 翻盖式；按当前插入方向，`CAMERA_MODEL_ESP32S3_EYE` 映射初始化成功，说明 pin 1/触点面方向正确。
- 实测结果：`CAMERA_INIT_OK`；`FRAME_OK len=4718 width=320 height=240 format=4`；`FRAME_HEAD FF D8`；采集图 `hardware/photos/stage3_camera_capture.jpg`。
- 风险：后续插拔仍必须**断电**；不要带电插拔。近距图像模糊是镜头对焦/距离问题，不是接线失败。
- 阶段 4c（2026-11-23）：VGA 640×480 HTTP 预览通过；OV5640 + Wi-Fi 同时工作，LAN 页面/抓图/状态接口正常；120 秒串口监视无重启/抓帧失败。详见第 13 节。
- 下一步：触摸 XPT2046 与音频链路；TFT 已于 2026-11-24 点亮并通过文字/表情测试。图像质量/对焦已由阶段 4c LAN 预览确认（近距会失焦，桌面距离清晰）。
- 同型板资料（Freenove FNK0085）的信号级映射现已被本板实测验证：XCLK 15，SIOD 4，SIOC 5，VSYNC 6，HREF 7，PCLK 13，D0–D7 = 11/9/8/10/12/18/17/16；PWDN/RESET 未接。24-pin 座的 pin 1..24 逐脚物理针号表仍未记录，但当前方向已工作。

## 3. 2.8 英寸 TFT（SPI 240×320）

- 状态：**已点亮（2026-11-24）**：VCC 接 5 V（`J1` 断开）、`LED` 接 3.3 V、六路信号直连；四色块实测可见；文字/表情四幕循环（`stage4_tft_text`）也已实测通过（见 `docs/STAGE4_TFT_TEXT_RESULT.md`）。读 ID（`0x04`）返回全 0 属克隆芯片行为，不影响使用。完整接线与证据见 `docs/STAGE4_TFT_RESULT.md`。触摸 XPT2046 亦已实测通过（独立 4 线总线、五点校准、光标跟手，见 `docs/STAGE4_TOUCH_RESULT.md`）。
- 板背丝印：`2.8 TFT SPI 240X320 V1.2`；带 SD 卡槽与触摸引脚。
- 可见芯片：`U2`（16 pin，触摸电路）；`U1` = **XC6206P332MR（662K）3.3 V LDO**（同型板 MSP2807 原理图确认）、`Q1`（SOT-23）、`R5/R6`（背光驱动区）、`J1`（稳压旁路跳线）。
- 供电选择：**`J1` 断开 → VCC 接 5 V**（稳压器工作）；**`J1` 短接 → VCC 只能接 3.3 V**（接 5 V 会烧屏）。信号线始终 3.3 V。本板实测 `J1` 断开，VCC 5 V 工作正常。
- 背光电路（MSP2807 原理图）：`LED`(7) 经 R6 1 kΩ 接 Q1（S8050，NPN）基极，R4 10 kΩ 下拉；**高电平点亮**，基极只取约 2.5 mA，背光电流由 Q1 与 R5（10 Ω）控制，不经过 `LED` 脚。`LED` 接 3.3 V 常亮是厂家推荐做法。
- 触摸控制器：**XPT2046（高置信）**；芯片已实测存活——`T_IRQ`（PENIRQ，针 1）接 `GPIO38` 后按屏锁存 9 次（`docs/stage4_touch_irq_direct_serial.log`）。
- 显示驱动：**ILI9341 类**（原始 SPI 初始化 + 四色填充实测可用）；`0x04` 不回 ID。
- 14 针顺序（背面丝印，从左端 `T_IRQ`/方形焊盘数 1→14）：
  1 `T_IRQ`、2 `T_DO`、3 `T_DIN`、4 `T_CS`、5 `T_CLK`、6 `SDO(MISO)`、7 `LED`、8 `SCK`、9 `SDI(MOSI)`、10 `DC`、11 `RESET`、12 `CS`、13 `GND`、14 `VCC`。
  从屏幕正面看左右相反；标注图 `hardware/photos/tft_pinmap_annotated.png`。
- 顶部 SD 4 孔 `SD_SCK/SD_MISO/SD_MOSI/SD_CS` 未使用。
- 触摸接线（2026-11-24，最终方案）：**面包板三通已废弃**——实测不导通：按三通接好后屏幕白屏，换回直连后恢复；随后 PENIRQ 试验（`T_IRQ`→`GPIO38`）锁存 9 次按压，证明芯片存活、问题只在信号线。现改为**独立触摸总线**：针 5 `T_CLK`→`GPIO39`、针 3 `T_DIN`→`GPIO2`、针 2 `T_DO`→`GPIO46`（左列第 13 个）、针 4 `T_CS`→`GPIO40`、针 1 `T_IRQ`→`GPIO38`（PENIRQ，仅输入做按压判定）；均母-母线直连，显示九根线不动。首轮数据已收到合法 XPT2046 帧（`z1=0`、`z2=4095` 未触摸签名，见 `docs/stage4_touch_bus_serial.log`）。固件 `firmware/stage4_touch_bus/`（v6）。详见 `docs/STAGE4_TOUCH.md`。旧三通示意图 `hardware/photos/touch_breadboard.png` 仅作历史记录。颜色只作记号，一律以**针号**为准。
- 下一步：触摸已通过（v8 光标跟手，见 `docs/STAGE4_TOUCH_RESULT.md`）；文字/表情已完成（见 `docs/STAGE4_TFT_TEXT_RESULT.md`）；开机动画 + 触摸主页已完成（见 `docs/STAGE6_HOME.md`）。

## 4. TB6612FNG 电机驱动模块

- 状态：已收到，**未接线、未测试**。
- 模块丝印：`TB6612FNG`，芯片丝印可见 `TB6612FNG`。
- 引脚定义：需按模块正面丝印确认（照片角度未拍全）。
- 未确认：电机型号、额定电压、电池盒串并联、整机供电方案。

## 5. 其他已收到/已确认

| 物件 | 状态 |
|---|---|
| 400 孔面包板 | 已收到（照片） |
| 杜邦线 | 已到货（2026-11-24 用于 TFT 直连，母-母 9 根） |
| Type-C 数据线 | 至少一条可用（USB-UART 烧录/串口已实测）；是否支持 USB-OTG 未测 |
| 圆形小马达（疑似震动马达） | 照片中出现，不在原采购清单，型号/用途未确认 |

## 6. 到货与状态待确认

以下项目未出现在本次合影中，需用户确认是否已收到：

- INMP441 麦克风：**已到货并实测通过**（2026-11-24；接线与结果见第 15 节）
- MAX98357A 功放：**已到货**（`DIN` 已接 `GPIO45`；`BCLK/LRC`=`GPIO19/20`、`VIN/GND` 接线状态未逐一确认；功放本体未实测）
- 2535 4Ω 3W 扬声器：**未到货**（2026-11-24 用户告知）
- 2WD 亚克力双轮底盘（含左右电机）
- VL53L0X 激光测距
- 5 号电池盒与电池（数量、化学类型、串并联未确认）
- 螺丝、扎带
- 完整供电方案（主控 5V 与电机电源分开，共地）

## 7. 照片证据

- `hardware/photos/2026-11-23_overview.jpg` — 实物合影原图
- `hardware/photos/crop_board.png` — 主板正面
- `hardware/photos/crop_board_mark.png` — PCB 版本丝印
- `hardware/photos/crop_board_labels.png` — Camera/SD/PSRAM 标注
- `hardware/photos/crop_board_usb.png` — USB-UART / USB-OTG 口
- `hardware/photos/crop_tft.png` — TFT 背面
- `hardware/photos/crop_tft_chips.png` — TFT 触摸/外围芯片
- `hardware/photos/tft_pinmap_annotated.png` — TFT 14 针脚位标注（从 T_IRQ 端数）
- `hardware/photos/tft_j1_supply.png` — J1 供电跳线说明（5V / 3.3V 选择）
- `hardware/photos/stage4_tft_text_preview.png` — TFT 文字/表情四幕预览（与屏上内容一致）
- `hardware/photos/touch_breadboard.png` — 触摸接线面包板三通示意（SCK/MOSI/MISO 三组 + T_CS 直连）
- `hardware/photos/crop_camera.png` — 摄像头模组与排线（早期裁切，丝印 `SG40-B` 为误读）
- `hardware/photos/crop_tb6612.png` — TB6612FNG 模块
- `hardware/photos/crop_round.png` — 圆形小马达
- `hardware/photos/2026-11-23_board_front_powered.jpg` — 主板正面通电照片
- `hardware/photos/2026-11-23_board_back_module.jpg` — 主板背面：模组、2×20 排针、24-pin 摄像头座
- `hardware/photos/2026-11-23_camera_module_front.jpg` — 摄像头模组正面
- `hardware/photos/2026-11-23_camera_module_back_fpc.jpg` — 摄像头 FPC 端面
- `hardware/photos/crop_back_left_top.png` / `crop_back_left_bottom.png` — 左列排针放大
- `hardware/photos/crop_back_right_top.png` / `crop_back_right_bottom.png` — 右列排针放大
- `hardware/photos/crop_back_module.png` — 模组丝印
- `hardware/photos/crop_back_camera_conn.png` — 24-pin 摄像头座
- `hardware/photos/crop_back_leds.png` — 按键与 LED
- `hardware/photos/crop_camera_fpc_end.png` — FPC 端头 24 pin
- `hardware/photos/crop_camera_front.png` — 摄像头正面与丝印 `5640-B`
- `hardware/photos/stage4c_preview.jpg` — 阶段 4c 首帧（近距模糊）
- `hardware/photos/stage4c_preview2.jpg` — 阶段 4c 桌面场景（清晰）

## 8. 当前禁止事项

- 不根据网络图片或经验给这块板子编造 GPIO。
- 不把其他 ESP32-S3 开发板的引脚图套用到本板。
- 不使用 `GPIO35/36/37`（N16R8 octal PSRAM 内部占用）。
- 不把 `GPIO4–18` 当空闲脚（摄像头已占用）；`GPIO21` 已由 TFT `DC` 实测确认可用。
- `GPIO2`/`GPIO48` 是板载 LED，不外接其他负载。
- 不把 `docs/BOARD_PINMAP.md` 当作接线表。
- 电源规格确认前不接电池、不接电机。
- 后续插拔摄像头必须**断电**；不要带电插拔。

## 9. 阶段 1 验证结果（2026-11-23）

- 烧录：arduino-cli 1.6.0 + esptool 5.3.1，COM4；bootloader / partitions / boot_app0 / app 四个分区写入，全部 Hash 校验通过。
- 串口 115200：ROM 日志 `ESP-ROM:esp32s3-20210327`、`rst:0x1 (POWERON)`、`boot:0x8 (SPI_FAST_FLASH_BOOT)`。
- 固件自报：Arduino core 4.0.0；ESP-IDF v6.1.1-dirty；ESP32-S3；revision v0.2；2 cores @ 240 MHz；Flash 16777216 bytes（16 MB）；PSRAM YES / 8388608 bytes（8 MB）；`SELFCHECK_OK`。
- 判定：阶段 1（主控基础验证）完成。
- 原始日志：`docs/stage1_serial.log`；完整结果：`docs/STAGE1_RESULT.md`。

## 10. 阶段 2 Wi-Fi 验证结果（2026-11-23）

- 连接 2.4GHz 网络成功；IP `<IP>`，网关/DNS `<IP>`，RSSI `-23 dBm`，信道 1。
- DNS 解析 `www.baidu.com` 成功（<IP>）；TCP 443 连接成功；固件输出 `WIFI_OK`。
- 原始日志中 SSID 中文显示为 `?`，是串口抓取端编码问题，不影响实际连接；固件按 UTF-8 发送。
- 密码未出现在串口输出或日志中；Wi-Fi 凭据只存在于本地 `wifi_secrets.h`。
- 详细结果：`docs/STAGE2_RESULT.md`。

## 11. 同型板资料与摄像头映射（2026-11-23，已实测）

- 本板排针顺序（左列 `3V3 EN 4 5 6 7 15 16 17 18 8 3 46 9 10 11 12 13 14 5V`；右列 `TX RX 1 2 42 41 40 39 38 37 36 35 0 45 48 47 21 20 19 GND`）与 **Freenove ESP32-S3-WROOM（FNK0085）/ 40-pin ESP32-S3-CAM** 同型板高度吻合（左列逐脚一致；本板 `EN` = 资料 `RST`）；双 USB-C、CH343、24-pin 摄像头座、TF 卡、N16R8 也符合该同型板特征。
- 同型板资料的摄像头**信号级**映射（`CAMERA_MODEL_ESP32S3_EYE`）已由本板阶段 3 实测确认：XCLK 15，SIOD 4，SIOC 5，VSYNC 6，HREF 7，PCLK 13，D0–D7 = 11/9/8/10/12/18/17/16；PWDN/RESET 未接（`-1`）。实测 `SENSOR_PID=0x5640`（OV5640），320×240 JPEG 首帧成功。
- 同型板资料的 TF 卡：SDMMC **1-bit**，CLK 39 / CMD 38 / D0 40；D1–D3 未引出。
- 同型板资料的 LED：`GPIO2` 普通 LED（高电平亮），`GPIO48` WS2812（单像素，GRB）；**2026-11-23 阶段 4b 已实测确认**（见第 12 节）。
- 同型板资料称接摄像头 + SD 时仍空闲的 GPIO：`1、2、14、21、41、42、47`（其中 2 是板载普通 LED）。
- **实测确认：** 2026-11-23 按当前 FPC 方向插入后，`esp_camera_init` 成功，`SENSOR_PID=0x5640`，`FRAME_OK len=4718 width=320 height=240 format=4`；摄像头信号映射与当前插入方向已确认。24-pin 座的 pin 1..24 逐脚物理表仍未记录；后续插拔必须断电并保持同向。TF 卡/LED 仍是同型板资料，未实测。
- 参考：Freenove ESP32-S3 WROOM Pinout PDF；40-pin ESP32-S3-CAM 同型板资料；24-pin FPC 无统一 pin 1 方向的通用风险说明（链接见 `docs/BOARD_PINMAP.md` 第 9 节）。

## 12. 阶段 4b 板载 IO 验证结果（2026-11-23）

- 目的：杜邦线未到，先验证不需要接线的板载 LED，顺便确认 `GPIO2/48` 与 LED 的对应关系。
- 固件：`firmware/stage4b_board_io/`；FQBN 与阶段 3/4 相同（`app3M_fat9M_16MB`、`PSRAM=opi`）。
- 测试序列（5 s 一档，循环）：
  - `PHASE=0`：`GPIO2` 普通 LED 约 1 Hz 闪烁；
  - `PHASE=1..4`：`GPIO48` WS2812 依次红、绿、蓝、白。
- 串口日志：`docs/stage4b_board_io_serial.log`（`PHASE=0..4` 全部出现）。
- 用户观察：**都正常**（普通灯闪烁；RGB 红/绿/蓝/白均可见）。
- 结论：
  - `GPIO2` = 板载普通 LED；闪烁可见。极性按同型板资料为高电平亮，本次未单独测极性。
  - `GPIO48` = 板载单像素 WS2812（GRB）；`rgbLedWrite()` 正常，四色均可见。
  - 这两个脚被板载 LED 占用，不能当外设空闲脚。
  - `GPIO0` BOOT 按键读取逻辑已在固件中，但本次未做按下实测。
- 下一步：等杜邦线到后继续阶段 4 TFT（接线表见 `docs/STAGE4_TFT.md`）；板载 TF 卡槽因无 microSD 暂缓，摄像头图像质量/对焦已由阶段 4c LAN 预览确认。

## 13. 阶段 4c 摄像头 HTTP 预览结果（2026-11-23）

- 固件：`firmware/stage4c_camera_stream/`；FQBN 同阶段 3/4；1,052,572 字节（33% of 3 MB）。
- 摄像头：OV5640（PID `0x5640`），VGA 640×480，JPEG quality 10，`fb_count=2`，帧缓冲在 PSRAM。
- Wi-Fi：2.4 GHz，IP `<IP>`，RSSI −20 ~ −34 dBm；凭据仅本地 `wifi_secrets.h`（gitignored）。
- HTTP：`/` 页面（700 ms 刷新）、`/capture` 单张 JPEG、`/status` JSON。
- 实测：页面在 LAN 内可打开（用户确认）；电脑端抓图成功；首帧近距模糊，第二帧桌面场景清晰；120 秒串口监视帧计数 0→141，堆/PSRAM 稳定，除脚本主动复位外无重启、无 `CAMERA_FB_FAIL`。
- 结论：OV5640 + Wi-Fi + HTTP 可同时工作；模糊是距离/对焦问题，不是接线/驱动问题；预览仅限可信局域网，当前无鉴权。
- 证据：`docs/STAGE4C_CAMERA_STREAM_RESULT.md`、`docs/stage4c_camera_stream_serial.log`、`hardware/photos/stage4c_preview.jpg`、`hardware/photos/stage4c_preview2.jpg`。
- 下一步：杜邦线到货后做 TFT；线未到可补测 BOOT 按键或相机设置。

## 14. 阶段 5 音频自环验证结果（2026-11-24）

- 目的：扬声器未到，先证明 ESP32 侧 I2S 链路（发送 → 共享 `BCLK/WS` → 接收）完整可用。
- 接线：单根母-母跳线 `GPIO48`（右列第 15 个）→ `GPIO3`（左列第 12 个）；功放 `GPIO19/20/45` 接线不动；`GPIO48` 为 WS2812 数据线，测试期间板载 RGB 灯乱闪属正常。
- 固件：`firmware/stage5_audio_loopback/`（323,793 字节 / 10%）；16 kHz/16-bit/立体声全双工，440 Hz 正弦 1200 ms + 静音 300 ms。
- 实测（`docs/stage5_audio_loopback_48_3.log`）：`I2S_DUPLEX_BEGIN ok=1`；5/5 周期 `tone rms=4242 (exp 4243) freq=440.0Hz frames=17600 short=0 | quiet rms=0 | PASS`。
- 判定：ESP32 侧 I2S 发送/接收链路通过，幅度/频率无损；**未验证**的是功放（DAC）与扬声器——等 2535 到货后接 `OUT+/OUT−` 实测提示音。
- 结论：音频软件通路就绪；下一步可选 INMP441 录音（若已到货）或等扬声器。

## 15. 阶段 5 麦克风验证结果（2026-11-24）

- 接线：INMP441 走**独立 I2S 总线** `SCK`=`GPIO48`（右 #15）、`WS`=`GPIO0`（右 #13）、`SD`=`GPIO3`（左 #12）、`L/R`→GND 轨、`VDD`→3.3V 轨；功放 `19/20/45` 接线不动。一个排针一个插座，麦克风改用仅剩的三根空闲脚；`4–18` 为摄像头 FPC 硬连、`35–37` 为 N16R8 PSRAM 内部占用，虽无外接线但不可用。
- 固件：`firmware/stage5_audio_mic/`；RX-only（`setPins(48, 0, -1, 3)` → `i2s_new_channel(NULL, &rx)`，`ESP_I2S.cpp:508-510`），16-bit 立体声读左声道。
- 实测（`docs/stage5_audio_mic_quiet.log`、`docs/stage5_audio_mic_noise.log`）：静默 `ac`≈24–100（-63 ~ -50 dBFS）；说话时 `ac`=3383（-20 dBFS）、波形 ±16k 不削顶；停止后回落。DC 偏置 ~310 为模块特性（非声音）。
- 结论：麦克风拾音通过；`GPIO0`（BOOT 脚）驱动 `WS`、`GPIO48`（WS2812 线）驱动 `SCK` 均实测有效。
- 下一步：等 2535 扬声器到货验证 MAX98357A；之后整合两块音频模块（ESP32-S3 双 I2S 控制器，各占一组引脚，无需分享时钟）。

## 16. 阶段 6 开机主页验证结果（2026-11-25）

- 目的：不改接线，用已验证的显示/触摸驱动做产品化 UI 骨架（开机动画 + 2×2 图标主页 + 页面导航）。
- 固件：`firmware/stage6_home/`（330,233 字节 / 10%）；显示/触摸引脚与校准值与 `stage4_touch_bus` v8 完全一致；本固件中 `GPIO48` 空闲，启动时 `rgbLedWrite(48,0,0,0)` 关掉阶段 5 遗留的 WS2812 亮色。
- 实测（`docs/stage6_home_boot.log`、`docs/stage6_home_taps.log`）：`TFT_INIT_DONE` → `BOOT_ANIM_START` → `BOOT_ANIM_DONE` → `HOME_READY`；60 秒捕获内 CAMERA / MIC / SETTINGS / ABOUT 四个宫格依次点开并返回（`TAP tile=...` / `PAGE=...` / `TAP back` / `PAGE=HOME`），全部 `tap=1`，位移 ≤5/13 px。
- 宫格下方提示条（y>288）的按压按设计不触发动作——日志中 `TOUCH_DOWN x=218 y=297` 无 `TAP` 行即此情况，同一次按压 `TOUCH_UP ... tap=1` 正常打印。
- 结论：开机主页可用；CAMERA/MIC/SETTINGS 为占位页，ABOUT 显示实测板卡信息（N16R8 / 16 MB / 8 MB OPI / OV5640 / 240×320 SPI / XPT2046 / INMP441）。
- 下一步：把麦克风电平接进 MIC 页，或等 2535 扬声器验证功放。
