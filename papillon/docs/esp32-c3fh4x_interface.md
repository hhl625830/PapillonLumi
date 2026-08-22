# ESP32-C3FH4X Interface Document

项目：Papillon FPC 灯光蝴蝶  
芯片：ESP32-C3FH4X，QFN32，封装内 4 MB flash  
依据：`/Users/huhonglin/Downloads/esp32-c3_datasheet_cn.pdf`，ESP32-C3 datasheet v2.4

## 1. 关键结论

ESP32-C3FH4X 与 ESP32-C3 Super Mini 模块最大的差异是：现在是裸芯片设计，没有模块板载 LED、USB-C、稳压、晶振、天线匹配等外围。GPIO8 不再有开发板板载 LED 干扰，但它仍然是 strapping 引脚，作为 I2C SCL 可以用，但必须保证上电/复位采样阶段不会被外部拉低。

当前项目推荐接口如下：

| 功能 | ESP32-C3 GPIO | QFN32 管脚 | 说明 |
| --- | --- | ---: | --- |
| WS2812 Group A DATA | GPIO3 | 8 | RMT 输出，12 颗灯 |
| WS2812 Group B DATA | GPIO4 / MTMS | 9 | RMT 输出，12 颗灯；占用传统 JTAG MTMS |
| 蓝色 LED 1 | GPIO5 / MTDI | 10 | 普通 GPIO 输出；占用传统 JTAG MTDI |
| 蓝色 LED 2 | GPIO6 / MTCK | 12 | 普通 GPIO 输出；占用传统 JTAG MTCK |
| HDC1080 SDA | GPIO7 / MTDO | 13 | I2C SDA；占用传统 JTAG MTDO |
| HDC1080 SCL | GPIO8 | 14 | I2C SCL；strapping 引脚，必须上拉到 3.3 V |
| BOOT 按键 | GPIO9 | 15 | strapping；正常启动保持高，下载模式拉低 |
| USB D- | GPIO18 | 25 | USB Serial/JTAG |
| USB D+ | GPIO19 | 26 | USB Serial/JTAG |
| UART0 RXD | GPIO20 / U0RXD | 27 | 预留调试/下载串口输入 |
| UART0 TXD | GPIO21 / U0TXD | 28 | 预留调试/下载串口输出 |
| EN / Reset | CHIP_EN | 7 | 需上拉，不能悬空 |

## 2. 不建议分配给应用外设的引脚

| GPIO / 管脚 | 原因 | 建议 |
| --- | --- | --- |
| GPIO2 | strapping 引脚 | 不接强上拉/下拉；如必须使用，复位时保持安全状态 |
| GPIO8 | strapping 引脚 | 本项目用作 I2C SCL，只能上拉到 3.3 V，避免任何下拉或低电平保持 |
| GPIO9 | strapping 引脚 / BOOT | 保留给 BOOT 按键，不作普通外设 |
| GPIO18 / GPIO19 | USB Serial/JTAG | 保留给 USB 调试、下载、日志 |
| GPIO20 / GPIO21 | UART0 | 建议保留测试点，方便无 USB 时串口调试 |
| GPIO12 - GPIO17 | ESP32-C3FH4X 上对应封装管脚为 NC | 不可作为外部接口使用 |

## 3. 启动与下载接口

### 3.1 正常启动

- GPIO9 保持高电平。
- GPIO8 不能被外部拉低。
- GPIO2 避免被外部强制到不安全状态。
- CHIP_EN 上电后再拉高，不能悬空。

### 3.2 下载模式

推荐保留两个按键：

| 按键 | 连接 | 用途 |
| --- | --- | --- |
| RESET | CHIP_EN 拉低 | 复位芯片 |
| BOOT | GPIO9 拉低 | 配合 RESET 进入下载模式 |

进入下载模式：按住 BOOT，按一下 RESET，松开 RESET 后再松开 BOOT。

### 3.3 USB 下载/调试

推荐使用 ESP32-C3 原生 USB Serial/JTAG：

| USB 信号 | GPIO | QFN32 管脚 |
| --- | --- | ---: |
| D- | GPIO18 | 25 |
| D+ | GPIO19 | 26 |

硬件建议：

- USB D+/D- 按差分线走线，靠近等长，远离 WS2812 电源大电流回路。
- USB 口加 ESD 防护。
- 预留串联电阻位置，常见取值 0 - 22 ohm，按实测调整。
- 如果不接 USB，也建议至少保留 GPIO20/GPIO21 串口测试点。

## 4. 项目外设接口

### 4.1 WS2812-2020

| 项目 | 建议 |
| --- | --- |
| 供电 | 5 V |
| 数据电平 | ESP32-C3 为 3.3 V，建议预留 74AHCT1G125 / 74HCT1G125 电平转换 |
| 数据串阻 | 每路 DATA 串 220 - 470 ohm，推荐 330 ohm |
| 电源入口 | 470 uF - 1000 uF 储能电容 |
| 去耦 | 每颗或每几颗灯放 0.1 uF，FPC 空间不足时分布式放置 |
| 固件亮度限制 | 保持软件限流，避免 24 颗满白导致 USB 供电跌落 |

当前两路数据：

```c
#define BOARD_WS2812_GROUP_A_GPIO GPIO_NUM_3
#define BOARD_WS2812_GROUP_B_GPIO GPIO_NUM_4
```

### 4.2 HDC1080

| 项目 | 建议 |
| --- | --- |
| 供电 | 3.3 V |
| I2C 地址 | 0x40 |
| I2C 速率 | 100 kHz 默认；400 kHz 可实测后启用 |
| SDA | GPIO7 |
| SCL | GPIO8 |
| 上拉 | SDA/SCL 各 4.7 kΩ 到 3.3 V，空间/功耗需要时可用 10 kΩ |

GPIO8 注意：它是 strapping 引脚。I2C SCL 空闲为高电平，符合正常启动要求；但不要在 SCL 上加下拉，也不要让 HDC1080 或测试夹具在复位期间把 SCL 拉低。

当前固件定义：

```c
#define BOARD_HDC1080_I2C_SDA_GPIO GPIO_NUM_7
#define BOARD_HDC1080_I2C_SCL_GPIO GPIO_NUM_8
```

### 4.3 两颗蓝色 LED

| 项目 | 建议 |
| --- | --- |
| GPIO | GPIO5、GPIO6 |
| 串联电阻 | 按 LED 电流选择，常见 1 kΩ - 2.2 kΩ |
| 默认逻辑 | 固件默认高电平点亮，可通过 menuconfig 改为低电平点亮 |

GPIO5/GPIO6 是传统 JTAG 相关脚。如果后续要使用外置 JTAG 调试，需要重新分配蓝色 LED 到 GPIO10 或其它空闲 GPIO。

## 5. 电源与裸芯片外围

ESP32-C3FH4X 不是模块，硬件需要按 Espressif 参考设计补齐：

- 所有 3.3 V 电源脚就近去耦，优先 0.1 uF + 1 uF 组合。
- VDDA、VDD3P3、VDD3P3_RTC、VDD3P3_CPU、VDD_SPI 按参考设计供电和去耦。
- CHIP_EN 上拉并预留 RC 复位，不能悬空。
- 需要 40 MHz 主晶振及匹配电容，靠近 XTAL_P / XTAL_N。
- LNA_IN 需要 RF 匹配网络和天线设计，严格参考 Espressif 硬件设计指南。
- WS2812 的 5 V 大电流回路和 RF/晶振/USB 差分线保持距离。

## 6. 最终推荐引脚表

```text
GPIO3   WS2812 Group A DATA
GPIO4   WS2812 Group B DATA
GPIO5   Blue LED 1
GPIO6   Blue LED 2
GPIO7   HDC1080 SDA
GPIO8   HDC1080 SCL, strapping, pull up only
GPIO9   BOOT button, strapping
GPIO10  spare
GPIO18  USB D-
GPIO19  USB D+
GPIO20  UART0 RXD test pad
GPIO21  UART0 TXD test pad
```

## 7. 固件配置状态

当前 ESP-IDF 目标仍为：

```text
IDF_TARGET = esp32c3
Flash size = 4MB
Factory app partition = 2MB
```

这与 ESP32-C3FH4X 的 4 MB 封装内 flash 匹配。
