# ESP32-S3-Touch-LCD-1.85C (V2) 硬件功能与接口分析

> 来源：`docs/ESP32-S3-Touch-LCD-1.85C_V2.pdf`（Altium Designer 原理图，单页 A4 横向，1.85" 触摸屏主控板）
> 用途：为 papillon_nest（ESP32-S3 控制终端）固件开发提供引脚/外设/总线依据

---

## 1. 核心硬件单元

| 模块 | 器件 | 说明 |
|------|------|------|
| 主控 MCU | **ESP32-S3R8** (U4) | 双核 Xtensa LX7 @240MHz，8MB PSRAM，2.4GHz Wi-Fi + BLE5，45 个可编程 GPIO |
| Flash | **W25Q128JVSI** (U3) | 128Mbit = 16MB QSPI NOR，与 ESP32 共用 `SPID/SPIQ/SPICLK/SPICS0/SPIWP/SPIHD/VDD_SPI` |
| 主晶振 | Y1 40MHz (2.0×1.6) | 系统时钟 |
| RTC 晶振 | Y2 32.768kHz (2.0×1.2) | RTC 专用 |
| 天线 | J4 U.FL / IPEX + LNA/D_P、D_N | 2.4GHz 外置/板载天线，`L4 2nH` 匹配 |

---

## 2. 电源系统

| 单元 | 器件 | 关键参数 |
|------|------|----------|
| Type-C 接口 | J2 | USB_5V + CC1/CC2 + SBU + DN/DP，板载 Type-C 供电/下载 |
| 锂电池充电 | **ETA6098** (U1) | 充电管理，`BAT / ISET / STAT / PMID / SW`，`C2 22uF` 等 |
| 主 3.3V 降压 | **MP1605GTF-Z** (U2) | VIN 2.3–5.5V，Iout Max 2A（电感 4.2A），VOUT = 0.6×(1+200/44.2) = **3.314V** → VCC |
| 模拟 3.3V 降压 | **MP1605GTF-Z** (U13) | 同参数，输出 **A3V3**（供音频/模拟电路） |
| 电池管理 | Q1/Q2 DMP2066LSN | P-MOSFET 电源开关，`BAT_OUT`，SW1（拨动）总开关 |
| 电池电压检测 | R2 200K / R11 100K | 分压 → `BAT_ADC`（量程适配 GPIO8 ADC 输入） |
| 模拟 MEMS 麦克风（表贴） | **U7 / U11** | ✅ **已确认（元件本体标注实证）**。4 脚 `1=VDD / 2=GND / 3=GND / 4=OUT`，由 U12(ES7210) pin24 `MICBIAS12`(2.87V) 偏置供电。U11 → MIC1，U7 → MIC2。证据与三条判据见 `docs/PLAN/STEP05_rhythm_chain_2026-10-03.md` §11.6 |
| ⚠️ 旧记载更正 | — | 本表原记「麦克风偏置 LDO U7/U11，产生 `ADC_MICBIAS12`」，**有误**：`ADC_MICBIAS12` net 的成员为 `U12.pin24`(MICBIAS12, 偏置源) + `U7.pin1` + `U11.pin1`，即 U7/U11 是**受偏置方**而非产生方。证据见 `docs/PLAN/STEP05_rhythm_chain_2026-10-03.md` §2.1 / §11.6 |
| ⚠️ 位号随硬件版本变 | — | **V1 板的 U7 是 `PCM5101APWR`（I2S DAC），且 V1 无 U11、无 `MICBIAS12`。** 上表结论只对 **V2** 成立（本项目 `nest_audio.c:4` 注明 V2）。跨版本引用位号必先确认版本 |
| ⚠️ 两项仍未确认 | — | ① 原理图**未标注 U7/U11 的型号**（U13/U9/U12 等带型号的都标了，这两个没标）② **实物是否贴装**——原理图有此位号 ≠ 板上焊了，仍需目视或万用表量 `U7/U11 pin4(OUT)` ↔ `U12 MIC1P/N(16/15)`、`MIC2P/N(19/20)` 导通 |
| 充电/状态 LED | LED1（绿）/ LED2（红） | 贴片 0602 侧发光 |

---

## 3. 显示接口 —— 1.85" 触摸 TFT

- 连接器：**J3，0.3-39pin 翻盖式下接 FPC**
- 信号：`LCD_SCK`、`LCD_CS`、`LCD_SDA0–SDA3`（4 数据线）、`LCD_RST`、`LCD_TE`、`BL_PWM`（背光）
- 触摸：`TP_SCL`、`TP_SDA`（I2C）、`TP_INT`（GPIO4）、`TP_RST`
- 背光驱动：`BL_PWM` → Q3 DMG1012T-7 → LEDA/LEDK（R15 10R、R16 100K、R17 1K、R18 10K）
- 连接器上其余控制脚（IM0–IM2 / IOVCC / VCC / VS / HS / TE / D0–D7），按屏规格选择 8bit 并行或 SPI 模式

**J3 引脚表（39P）**

| 脚 | 信号 | 脚 | 信号 | 脚 | 信号 |
|----|------|----|------|----|------|
| 1 | GND | 14 | IOVCC | 27 | D1(SDA1) |
| 2 | LEDK | 15 | VCC | 28 | D0(SDA0) |
| 3 | LEDA | 16 | VS | 29 | CS |
| 4 | GND | 17 | HS | 30 | RD(SCL) |
| 5 | CP | 18 | TE | 31 | WR |
| 6 | CN | 19 | RESET | 32 | DCX |
| 7 | GND | 20 | GND | 33 | GND |
| 8 | D0P | 21 | D7 | 34 | TP-SCL |
| 9 | D0N | 22 | D6 | 35 | TP-SDA |
| 10 | GND | 23 | D5 | 36 | TP-RESET |
| 11 | IM0 | 24 | D4 | 37 | TP-INT |
| 12 | IM1 | 25 | D3(SDA3) | 38 | TP-VCC |
| 13 | IM2 | 26 | D2(SDA2) | 39 | GND |

---

## 4. 存储接口 —— microSD

- 连接器：**TF1（TF-07）**，4 线 SDIO
- 信号：`SD_D0–D3`、`SD_SCK`、`SD_CMD`
- 上拉：R30/R31/R32/R34/R36/R37 10K 上拉到 3V3；D1/D2 经 0Ω（R29/R38）

---

## 5. 实时时钟 RTC

- 器件：**PCF85063ATL** (U5)，I2C 接口
- 信号：`RTC_SCL`、`RTC_SDA`、`RTC_INT`（中断）
- 晶振：Y2 32.768kHz
- 连接器：J9（2P，RTC 输出）

---

## 6. 音频子系统

| 单元 | 器件 | 说明 |
|------|------|------|
| 音频编解码 | **ES8311** (U9) | I2S 编解码，I2C 地址 **0x18**，输出 OUTP/OUTN |
| 扬声器功放 | **NS4150B** (U10) | D 类功放，`PA_CTRL` 使能，OUTP/OUTN → 扬声器 VOLP/VOLN |
| 麦克风阵列 | **ES7210** (U12) | 4 通道 ADC + **AEC 回声消除**，`MIC_SD` 使能，MIC1–MIC4 |
| 扬声器连接器 | J10 | 喇叭输出 |

**I2S 总线（ESP32 侧）**

| 信号 | GPIO | 方向 |
|------|------|------|
| I2S_MCLK | GPIO2 | 主时钟 |
| I2S_BCK | GPIO48 | 位时钟 |
| I2S_LRCK | GPIO38 | 帧时钟 |
| I2S_DIN | GPIO47 | 数据输入（codec/MIC→ESP32） |
| MIC_SD | GPIO39 | 麦克风关断 |
| PA_CTRL | GPIO15 | 功放使能（⚠ 非 GPIO17，见 §10 纠正说明） |

---

## 7. IO 扩展

- 器件：**TCA9554PWR** (U8)，I2C GPIO 扩展器
- 总线：`EXIO_SCL`、`EXIO_SDA`（复用 GPIO10/11）
- 输出：P0–P7 = **Extend IO1–IO8**
- Extend IO1 = TP_RST，Extend IO2 = LCD_RST，Extend IO3 = SD_D3（经扩展器驱动）
- 上拉 R45/R46 10K、去耦 C41 100nF

---

## 8. 按键 / LED / 其他

- 用户按键：**Key1、Key2**
- 电源开关：SW1（拨动开关，控制电池通断）
- 状态 LED：LED1 绿、LED2 红
- 调试串口：`UART_TXD`=GPIO43、`UART_RXD`=GPIO44

---

## 9. 连接器与展开引脚

| 连接器 | 说明 |
|--------|------|
| J2 | Type-C（供电 + USB 下载/调试） |
| J3 | 39P 触摸屏 FPC |
| J4 | U.FL / IPEX 天线座 |
| J6 / J8 | 4P 外扩（3V3/GND/IO45/IO47/IO48 等） |
| J7 | **2×14 黑色贴片排针（1.27mm）**，面向外部扩展 |
| J1 | GPIO 引出（GPIO0/GPIO12/GPIO13/GPIO1/GPIO3/GPIO7/BAT/BAT_ADC/GPIO9/EXIO8…） |
| J5、J9、J10 | 触摸/连接器/RTC/扬声器等 |

---

## 10. GPIO 功能映射总表（硬件内部实际分配）

> 列：单片机 GPIO → 各模块用途；`Extraction` 列为该 GPIO 的对外/备用定义。
> 空单元格表示该 GPIO 未分配给该模块，可自行规划。

| GPIO | LCD | SD Card | RTC | UART | I2C | Speak | MIC | Extraction |
|------|-----|---------|-----|------|-----|-------|-----|-----------|
| IO0 | – | – | – | – | – | – | – | GPIO0（Boot 下载脚） |
| IO1 | – | – | – | – | – | – | – | GPIO1 |
| IO2 | – | – | – | – | – | I2S_MCLK | I2S_MCLK | – |
| IO3 | – | – | – | – | – | – | – | GPIO3 |
| IO4 | TP_INT(GPIO4) | – | – | – | – | – | – | TP_INT ⚠ 需拆0R电阻 |
| IO5 | BL_PWM | – | – | – | – | – | – | – |
| IO6 | – | – | – | – | – | – | – | GPIO6 |
| IO7 | – | – | – | – | – | – | – | GPIO7 |
| IO8 | – | – | – | – | – | – | – | BAT_ADC(GPIO8) ⚠ 需拆0R电阻 |
| IO9 | – | – | – | – | – | – | – | GPIO9 |
| IO10 | TP_SCL | – | RTC_SCL | – | SCL | SCL | SCL | EXIO_SCL ⚠ 仅限I2C |
| IO11 | TP_SDA | – | RTC_SDA | – | SDA | SDA | SDA | EXIO_SDA ⚠ 仅限I2C |
| IO12 | – | – | – | – | – | – | – | GPIO12 |
| IO13 | – | – | – | – | – | – | – | GPIO13 |
| IO14 | – | SD_SCK | – | – | – | – | – | – |
| IO15 | – | – | – | – | – | PA_CTRL | – | – |
| IO16 | – | SD_D0 | – | – | – | – | – | – |
| IO17 | – | SD_CMD | – | – | – | – | – | SD0CMD ⚠ 原表误标为 PA_CTRL |
| IO18 | LCD_TE | – | – | – | – | – | – | – |
| IO19 | – | – | – | – | – | – | D_N | ⚠ 每次烧录需进下载模式 |
| IO20 | – | – | – | – | – | – | D_P | ⚠ 每次烧录需进下载模式 |
| IO21 | LCD_CS | – | – | – | – | – | – | – |
| IO33 | – | – | – | – | – | – | – | Internal occupancy |
| IO34 | – | – | – | – | – | – | – | Internal occupancy |
| IO35 | – | – | – | – | – | – | – | Internal occupancy |
| IO36 | – | – | – | – | – | – | – | Internal occupancy |
| IO37 | – | – | – | – | – | – | – | Internal occupancy |
| IO38 | – | – | – | – | – | I2S_LRCK | I2S_LRCK | – |
| IO39 | – | – | – | – | – | – | MIC_SD | – |
| IO40 | LCD_SCK | – | – | – | – | – | – | – |
| IO41 | LCD_SDA3 | – | – | – | – | – | – | – |
| IO42 | LCD_SDA2 | – | – | – | – | – | – | – |
| TXD | – | – | – | UART_TXD | – | – | – | GPIO43 |
| RXD | – | – | – | UART_RXD | – | – | – | GPIO44 |
| IO45 | LCD_SDA1 | – | – | – | – | – | – | – |
| IO46 | LCD_SDA0 | – | – | – | – | – | – | – |
| IO47 | – | – | – | – | – | I2S_DIN | – | – |
| IO48 | – | – | – | – | – | I2S_BCK | I2S_BCK | – |
| Extend IO1 | TP_RST | – | – | – | – | – | – | Ext IO1（TCA9554） |
| Extend IO2 | LCD_RST | – | – | – | – | – | – | Ext IO2（TCA9554） |
| Extend IO3 | – | SD_D3 | – | – | – | – | – | Ext IO3（TCA9554） |

### ⚠ 引脚使用注意事项（原理图注释原文）
1. **IO4 / IO8**：`要使用此 GPIO，需要拆掉 0R 电阻`（默认被 TP_INT / BAT_ADC 占用）
2. **IO10 / IO11**：`只能用于 I2C，不可用于其他功能`（SCL/SDA 与 TP、RTC 复用）
3. **IO19 / IO20**：`若使用这两个 IO，每次烧录都需要进入下载模式`（兼作 USB D_N/D_P）

### ✅ 已勘误（2026-09-11 逐网络标签复核）

早期版本的 GPIO 映射表把 **SD_D0 / SD_CMD / PA_CTRL 三者整体错位一格**，经原理图网络标签 `NL(IOxx) NL(信号名)` 逐条复核后修正：

| GPIO | 旧版（错）| **原理图实际** | 网络标签原文 |
|------|-----------|----------------|--------------|
| IO15 | ~~SD_D0~~ | **PA_CTRL**（功放使能）| `NLIO15 NLPA0CTRL` |
| IO16 | ~~SD_CMD~~ | **SD_D0** | `NLIO16 NLSD0D0` |
| IO17 | ~~PA_CTRL~~ | **SD_CMD** | `NLIO17 NLSD0CMD` |

> 固件 `nest_audio.h` 注释「ES8311 DAC -> PA (GPIO15)」与原理图一致，佐证本次勘误正确。
> 完整复核结果（IO4/10/11/14–18/21/39–42/45/46）已同步至 `AI/Design/PapillonNestV0_DesignSpec-2026-09-10.md` §0.4b。

---

## 11. 总线与地址速查

| 总线 | 器件 | 地址/说明 |
|------|------|-----------|
| I2C0（GPIO10/11） | TP 触摸、PCF85063A RTC、ES8311、ES7210、TCA9554 | ES8311 I2C 地址 = **0x18** |
| I2S | ES8311 + ES7210 + NS4150B | MCLK=IO2、BCK=IO48、LRCK=IO38、DIN=IO47、MIC_SD=IO39、PA_CTRL=**IO15** |
| SPI/QSPI | W25Q128 Flash | 与 ESP32 内置 Flash 控制器复用 |
| SDIO | TF-07 microSD | D0–D3 + SCK + CMD，10K 上拉 |
| ADC | BAT_ADC | 分压 200K/100K，接 GPIO8 |

---

## 12. 结论（面向固件开发）

- **ESP32-S3R8 + 16MB Flash** 是唯一主控，几乎所有外设（屏、触摸、SD、RTC、音频、IO 扩展）都挂在它上面。
- **屏幕走 4 数据线 + 时钟/片选**（`SDA0–SDA3/SCK/CS`），触摸为 I2C。
- **音频链路完整**：ES8311 编解码 + NS4150B 喇叭功放 + ES7210 四麦阵列(AEC)，均走 I2S + I2C(0x18)。
- **IO10/11 是共享 I2C 总线**，同时服务触摸、RTC、音频编解码、麦克风阵列、IO 扩展器——多设备挂在同一条 I2C 上。
- **IO19/20 保留给 USB 数据，勿占用**；IO33–IO37 为内部占用。
- 电源域分 **VCC（主 3.3V）** 与 **A3V3（模拟 3.3V）**，音频/模拟电路走 A3V3，数字走 VCC。

> 说明：本分析基于原理图文本与图形提取，器件具体引脚语义（如屏的 8bit/SPI 模式、音频采样率等）以 Waveshare 官方手册为准。
>
> # 2. 产品世界结构

## 2.1 固定页面

| 编号 | 页面 | 类型 | 核心功能 |
|---|---|---|---|
| 0 | BOOT | 开机流程 | 白蝶进入、节气元素、彩蝶飞出 |
| 1 | TIME | 世界 | **只负责时间** |
| 2 | COSMOS | 世界 | 星空 / 行星灯效选择，当前只控制 1 只 Butterfly |
| 3 | NATURE | 世界 | 24 节气 / 72 候 / 自然生命状态 |
| 4 | MUSIC | 世界 | Nest 播放音乐 |
| 5 | RHYTHM | 世界 | 外界声音监听 + Beat + Butterfly 连接/数量/编号/共同律动 |
