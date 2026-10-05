# 微雪官方事实摘录 — ESP32-S3-Touch-LCD-1.85

> 来源（2026-10-05 抓取）：
> - 产品主页 <https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.85/>
> - 产品 FAQ <https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.85/FAQ>
>
> **地位说明**：本文件记录**厂商公开声明**，属「目录/datasheet 级」事实源，优先级 **低于真机实测与 Principles 确认**。
> 与实测冲突时**先登记冲突再裁定**，不得单方面判定某一方错。所有条目已与项目现有记录做过交叉核对，差异在文末列出。

---

## 1. 板载资源清单（官方「资源简介」）

| # | 官方标注 | 备注 |
|---|---|---|
| 01 | **ESP32-S3R8** 双核 LX7，240 MHz | 与项目记录一致 |
| 02 | **16MB Flash** | 另有 8MB PSRAM（见产品参数） |
| 03 | **QST 姿态传感器 QMI8658**（六轴陀螺加速度计） | ⚠ **官方写 QMI8658，未写 QMI8658C** —— 与项目记录不符，见 §5 差异表 |
| 04 | **TCA9554PWR** GPIO 扩展芯片 | ✅ 确认是 **TCA9554PWR**，项目记录一致（此前从对比图目视误判为 PCA9554，以官方为准） |
| 05 | **PCM5101** 音频解码芯片 | 项目记录 PCM5101A |
| 06 | 功放芯片 | 项目记录 APA2068A |
| 07 | 电池充电管理芯片 | — |
| 08 | **ME6217C33M5G** LDO，Max 800 mA | — |
| 09 | **PCF85063** RTC 时钟 | 一致 |
| 10 | 贴片陶瓷天线 | — |
| 11 | IPEX 1 代座子（可拆焊电阻切换外置天线） | — |
| 12 | Micro SD 卡座 | 一致 |
| 13 | 喇叭接口（配套 8Ω 2W 2030 喇叭） | — |
| 14 | **音量调节旋钮** | ⚠ 项目文档此前未记录此件，是否存在硬件 knob 待确认 |
| 15 | 麦克风 | 换型见 §4 |
| 21 | I2C 接口：内接其他芯片，**仅允许外接 I2C 设备，不可映射为其他功能** | 对外接 pin 是 GPIO10/11 |

屏幕：1.85" TFT，360×360，262K 色；**Display: ST77916 / Touch: CST816**（官方「产品参数」明确）。

---

## 2. 内部硬件连接表（官方，逐字摘录）

这是本项目**最有价值的一张表** —— 官方直接给出内部连接，不再需要反推 net label。

### LCD（QSPI）
| LCD 引脚 | ESP32S3 |
|---|---|
| LCD_SDA0~3 | GPIO46 / GPIO45 / GPIO42 / GPIO41 |
| LCD_SCK | GPIO40 |
| LCD_CS | GPIO21 |
| LCD_TE | GPIO18 |
| LCD_RST | **EXIO2** |
| LCD_BL | **GPIO5** |
| TP_SDA / TP_SCL | GPIO1 / GPIO3 |
| TP_INT | GPIO4 |
| TP_RST | **EXIO1** |

### SD Card
| SD Card | ESP32S3 |
|---|---|
| SD_D0 / MISO | GPIO16 |
| SD_CMD / MOSI | GPIO17 |
| SD_SCK / SCLK | GPIO14 |
| SD_D3 / CS | **EXIO3** |
| SD_D1 / SD_D2 | NC |

### QMI8658（IMU）
| QMI8658 | ESP32S3 |
|---|---|
| IMU_SCL / IMU_SDA | **GPIO10 / GPIO11**（与 RTC 同总线） |
| **IMU_INT1** | **EXIO5** |
| **IMU_INT2** | **EXIO4** |

### RTC（PCF85063A TL）
| RTC | ESP32S3 |
|---|---|
| RTC_SCL / RTC_SDA | GPIO10 / GPIO11 |
| RTC_INT | **GPIO9** |

### MIC
| 网络 | ESP32S3 |
|---|---|
| MIC_WS / MIC_SCK / MIC_SD | **GPIO2 / GPIO15 / GPIO39** |

### SPEAKER（PCM5101）
| PCM5101 | ESP32S3 |
|---|---|
| Speak_DIN / Speak_LRCK / Speak_BCK | **GPIO47 / GPIO38 / GPIO48** |

### 对外引脚
| 功能 | 引脚 |
|---|---|
| 外接 I2C SCL / SDA | GPIO10 / GPIO11（**不可用作普通 GPIO**） |
| UART TXD / RXD | GPIO43 / GPIO44 |
| USB DN / DP | GPIO19 / GPIO20（用作普通 IO 则每次烧录前须进下载模式） |

---

## 3. 官方 FAQ 摘录（对本项目有决策影响的条目）

| 条目 | 官方原文要点 | 对项目的影响 |
|---|---|---|
| **WiFi 与蓝牙分时复用** | 共用 2.4GHz 频段与同一射频前端；蓝牙占用过久 ⇒ WiFi 断连/高延迟 | 影响 BLE 蝴蝶 + WiFi 配网/校时的并发策略 |
| **WiFi 与蓝牙能否同时用** | 「可以同时使用，**不过由于音频占用内存较大，在使用音频功能时不能同时开启**」 | ⭐ 见 T18 第 69 条：本项目采纳「进入音频场景自断 Wi-Fi」 |
| **蓝牙栈与 PSRAM** | 不支持完全移入 PSRAM；可配置让蓝牙**动态**从 PSRAM 申请部分内存 | 内部 SRAM 优化手段 |
| **烧录后一直复位** | 建议「将 ESP-IDF 版本降至 **v5.3.2**」 | ⭐ 见 T18 第 68 条：本项目**不降版**，登记为已知风险 |
| **SD 卡报错** | 无卡/无法识别 ⇒ 报 ESP-IDF 错误；须格式化为 **FAT32** | 降级路径 E5 相关 |
| **无 SD 卡能否使用** | 可以，仅 SD 相关功能不可用 | 支持 A5 降级 |
| **USB CDC** | USB 直出板：`printf` 可用；`Serial` 需开启 **USB CDC On Boot** | 与本项目 native USB 打日志相关 |
| **串口连不上** | 长按 BOOT → 按 RESET → 松 RESET → 松 BOOT 进下载模式 | 刷机 SOP |
| **电池** | MX1.25 接口 **3.7V 锂电** | 与 BAT_ADC(IO8) 产品形态相关 |
| **板载 I2C 地址** | **0x15、0x20、0x51** | ⚠ **未列 0x6B**，与实测不符，见 §5 |
| **扩展摄像头** | 不能 | 排除某些产品方向 |
| **屏幕** | 与背板一体贴合设计，**避免自行拆卸或撬开胶层**，拆解受损不可维修 | 硬件操作禁令 |

---

## 4. 新旧版本差异（官方 FAQ + 对比图）

官方 FAQ「新旧版差异说明」原文：
> 旧版本的麦克风，**MSM261S4030H0R 停产，换成了 ICS-43434**，相关电路有调整，**拾音位置不变**。

对比图（`ESP32-S3-Touch-LCD-1.85-Version-Compare.webp`）目视判读：**新版板丝印为 `ESP32-S3-Touch-LCD-1.85 Rev2.0`**（旧版无 Rev 标记）。
⚠ 判读为照片目测，若需作为交付依据请复核实物丝印。

---

## 5. 官方声明 vs 项目现有记录 —— 差异与裁定

| # | 项 | 官方 | 项目原记录 | 裁定 |
|---|---|---|---|---|
| D-A | IMU 是否存在 | ✅ 明确列出 QMI8658 | 记录为 QMI8658C @0x6B | **IMU 存在，成立。** FAQ 的 I2C 地址清单漏列 0x6B 属 FAQ 不全，**不得据此推断 IMU 不存在** |
| D-B | IMU 型号 | QMI8658 | QMI8658C | 待实物复核本体丝印；两者寄存器基本兼容，但厂商有「不同型号兼容性不同」的提示 |
| D-C | IMU 中断映射 | **INT1=EXIO5、INT2=EXIO4** | 「经 EXIO4/EXIO5，待实测」 | **以官方为准**，已回填 AGENTS.md §5.3 |
| D-D | IO 扩展芯片 | **TCA9554PWR** | TCA9554 | 一致（此前对比图目视误判 PCA9554，作废） |
| D-E | 麦克风 | **ICS-43434**（新版） | MSM261S4030H0R（旧版） | 换型成立；旧型号停产。详见 T18 第 66 条 |
| D-F | 板载 I2C 地址 | 0x15/0x20/0x51 | 实测另有 0x6B | FAQ 不全，**以实测 0x6B 有效** |
| D-G | ESP-IDF 版本 | 建议 v5.3.2 | 钉 v6.0.2 | **不降版**，登记已知风险（T18 第 68 条） |

---

## 6. 相关文件

- 决策记录：`docs/PLAN/T18_product_v3_hardware_redefinition_2026-10-04.md`（第 66–70 条）
- 架构：`docs/PLAN/ARCH_V3.0_架构与任务分解_2026-10-05.md`
- 工程铁律：`AGENTS.md`
