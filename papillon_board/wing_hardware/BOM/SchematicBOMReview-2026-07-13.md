# Schematic and BOM Review - 2026-07-13

检查对象：

- `papillon_hardware/SCH/PAPILLON_C3_WS2812_FPC.BOM`
- `papillon_hardware/BOM/PAPILLON_C3_WS2812_FPC_BOM.xlsx`
- `papillon_hardware/SCH/allegro/pstchip.dat`
- `papillon_hardware/SCH/allegro/pstxprt.dat`
- `papillon_hardware/SCH/allegro/pstxnet.dat`

## 1. 总体结论

本次原理图已经从早期 `esp32c3-mini` 模块方案推进到裸芯片方案，加入了 ESP32-C3FH4/FH4X、USB-C、ME6217 3.3 V LDO、HDC1080、40 MHz 时钟、RF 天线匹配、BOOT/RESET 按键和 UART 排针。

当前仍不建议直接进入 PCB 定稿或投板。网表中存在几个会影响启动、USB、装配或射频工作的高优先级问题，需要先修正并重新导出 BOM/网表。

## 2. 已确认的正确点

- HDC1080 已进入当前网表，SDA 接 GPIO7，SCL 接 GPIO8，SDA/SCL 各有 4.7 k 上拉到 `VDD_3V3`。
- HDC1080 DAP 当前是独立 `DAP` 单点网络，符合 datasheet 中 DAP should be left floating 的要求。
- EN/RESET 网络为 `EN_REST`，有 10 k 上拉到 `VDD_3V3`、1 uF 到 GND、按键到 GND，方向合理。
- BOOT 网络为 `IO9_BOOT`，GPIO9 接按键到 GND，并预留 10 k/NC 上拉到 `VDD_3V3`。
- WS2812 保持双路，每路 12 颗：
  - GPIO3 -> R1 -> U2 -> U3 -> U7 -> U8 -> U11 -> U12 -> U16 -> U17 -> U20 -> U21 -> U25 -> U26
  - GPIO4 -> R2 -> U1 -> U4 -> U5 -> U6 -> U9 -> U10 -> U14 -> U15 -> U18 -> U19 -> U23 -> U24
- ME6217C33M5G 从 `5V0` 生成 `VDD_3V3`，HDC1080 和 ESP32-C3 主电源域接在 3.3 V 上。

## 3. 必须修正的问题

### P0 - BOM 位号与 Allegro 网表位号不一致

`PAPILLON_C3_WS2812_FPC_BOM.xlsx` 和 `PAPILLON_C3_WS2812_FPC.BOM` 中的位号，与 `pstxprt.dat/pstxnet.dat` 中的位号不一致。

典型例子：

| 器件 | BOM/xlsx 位号 | Allegro 网表位号 |
| --- | --- | --- |
| WS2812 | U2-U25 | U1-U12, U14-U21, U23-U26 |
| ESP32-C3 | U26 | U22 |
| ME6217 | U28 | U13 |
| 蓝色 LED | D1-D2 | D3-D4 |
| PESD5V0F1BL | D5 | D2 |
| 1N5819HW-7-F | D9 | D1 |
| 330R 数据电阻 | R3-R4 | R1-R2 |
| 5.1K CC 电阻 | R54-R55 | R3-R4 |

影响：PCB 丝印、贴片坐标、BOM、采购、调试定位会全部对不上。  
建议：先统一 Capture annotation/back annotation，再重新生成 Allegro netlist 和 BOM。之后以同一套位号输出 PCB、BOM、坐标和装配图。

### P0 - USB-C CC1 被接到了 USB_D+

网表显示：

- J1 `CC1/A5`、`DP1/A6`、`DP2/B6` 和 ESP32-C3 `GPIO19/USB_D+` 都在 `USB_D+` 网络。
- R3 是 5.1 k 到 GND，但它现在也在 `USB_D+` 网络上，等于把 D+ 用 5.1 k 下拉。
- J1 `CC2/B5` 通过 R4 5.1 k 到 GND，这一路是合理的。

影响：USB D+ 被错误下拉，USB 枚举/下载/JTAG 可能失败；CC1 也没有正确作为 Type-C Rd。  
建议：把 CC1 单独接到 5.1 k 下拉到 GND；D+ 只连接 J1 DP1/DP2 与 ESP32-C3 GPIO19。检查 USB4145 符号 pin mapping 和网络标签。

### P0 - USB-C A 侧 GND 网络孤立

网表显示 J1 `GND_A#A1` 和 `GND_A#A12` 在 `GND_A` 网络，但没有并到系统 `GND`。J1 `GND_B#B1/B12` 在系统 `GND`。

影响：Type-C 连接器部分地脚悬空，机械屏蔽/回流/ESD 路径不完整。  
建议：所有 USB-C GND pin 和必要 shield 处理应明确接到系统 GND 或按设计接到 chassis/RC 网络，不能留下孤立 `GND_A`。

### P0 - 多个无关引脚被同一个 `NC` 网络短在一起

当前 `NC` 网络包含：ESP32-C3 多个未用 GPIO、U13 NC、J1 SBU/SHIELD、E1 MTG、两条 WS2812 链末端 DO 等。

影响：在 PCB 网表中这些节点属于同一个网络，存在被连线/铺铜/DRC 误处理风险。  
建议：不要用同一个 `NC` net label 表示未连接。使用 OrCAD no-connect marker，或给必须保留测试点的信号使用独立网络名。

### P0 - `VDD_SPI` 只有 ESP32-C3 一个节点

网表显示 `VDD_SPI` 网络只连接 U22 `VDD_SPI` pin，没有连接电源或去耦。

影响：ESP32-C3FH4/FH4X 的 flash 供电相关管脚可能未按参考设计处理，存在无法启动或不稳定风险。  
建议：按 Espressif ESP32-C3FH4X 参考设计确认 `VDD_SPI` 是接 3.3 V、接内部 LDO 输出并去耦，还是按 eFuse 配置处理；无论如何不能保持无说明的单点悬空网络。

### P0 - 40 MHz 时钟器件 pin mapping 高风险

网表显示 Y1：

- `VDC` -> GND
- `GND` -> GND
- `OUTPUT` -> XTAL_N
- `ENABLE/DISABLE` -> XTAL_P

同时 BOM 备注写了 `XL3EL89CMI-111YLC-40M` 替代 `TX22ED-12010S-40000-X-R`。

影响：如果 Y1 是有源 oscillator，VDC 接 GND 是错误的；如果是无源 crystal，当前符号 pin 命名和连接方式也不合理。  
建议：确认最终使用“无源 40 MHz 晶体”还是“有源 40 MHz oscillator”。ESP32-C3 常规设计应按 Espressif 参考电路接 XTAL_P/XTAL_N 和负载电容；若使用有源时钟，需确认 ESP32-C3 支持方式和输入管脚。

## 4. 需要确认的问题

- `PESD5V0F1BL` 当前接在 `VDD_3V3` 与 GND 之间。如果原意是 USB ESD，应移动到 USB D+/D- 或 VBUS 保护位置；如果原意是 3.3 V rail TVS，需要在文档中明确。
- `R9 = 10K/NC` 是 BOOT 上拉。若不贴装，GPIO9 依赖芯片内部上拉；建议确认量产和下载模式是否足够可靠。
- J2 UART 排针第 4 脚接 `5V0`。如果它是给外部串口工具使用，需明确标识，避免 3.3 V 串口工具误接 VCC。
- BOM 里 ESP32 写 `ESP32-C3FH4X`，Allegro 网表 symbol value 是 `ESP32-C3FH4`。建议统一器件型号，因为 FH4 与 FH4X 的 GPIO 引出能力和芯片版本不同。

## 5. 建议修正顺序

1. 修正 USB-C 符号/网络：CC1、CC2、D+、D-、GND、SHIELD。
2. 修正 `NC` 网络使用方式。
3. 确认并修正 `VDD_SPI`。
4. 确认 Y1 类型和 pin mapping。
5. 统一 Capture 与 Allegro 的位号，再重新生成 BOM、pstxprt、pstxnet。
6. 用重新导出的 BOM/网表更新 `papillon_hardware/BOM/current_netlist_bom.md`。
7. 再进入 PCB DRC、封装核对和打样前审查。
