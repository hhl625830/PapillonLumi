# Schematic and BOM Review - 2026-07-13 12:00

检查对象：

- `papillon_hardware/SCH/PAPILLON_C3_WS2812_FPC.pdf`
- `papillon_hardware/SCH/PAPILLON_C3_WS2812_FPC.DSN`
- `papillon_hardware/SCH/allegro/pstchip.dat`
- `papillon_hardware/SCH/allegro/pstxprt.dat`
- `papillon_hardware/SCH/allegro/pstxnet.dat`
- `papillon_hardware/SCH/allegro/netlist.log`
- `papillon_hardware/BOM/PAPILLON_C3_WS2812_FPC_BOM.xlsx`

## 1. 总体结论

本轮已经修正了两个关键 USB-C 问题：

- `CC1` 不再接到 `USB_D+`，而是独立通过 R3 5.1 k 到 GND。
- Type-C 的 `GND_A#A1` / `GND_A#A12` 已并入系统 GND，`GND_A` 孤立网络已消失。

当前仍不建议直接投板。剩余阻塞项主要是：BOM/Excel 与 Allegro 网表位号不一致、共享 `NC` 网络、`VDD_SPI` 单点网络、Y1 时钟器件符号/封装 pin mapping 仍需确认。

## 2. 已闭环项目

### USB-C CC1/CC2 与 D+/D-

当前网表：

- `USB_D+`：U22 `GPIO19/USB_D+`、J1 `DP1/A6`、J1 `DP2/B6`。
- `USB_D-`：U22 `GPIO18/USB_D-`、J1 `DN1/A7`、J1 `DN2/B7`。
- `CC1`：J1 `CC1/A5` -> R3 -> GND。
- `CC2`：J1 `CC2/B5` -> R4 -> GND。

结论：上次“CC1 接到 D+、D+ 被 5.1 k 下拉”的问题已修正。

### USB-C GND_A

当前网表：

- J1 `GND_A#A1`、`GND_A#A12`、`GND_B#B1`、`GND_B#B12` 均在系统 `GND`。
- `GND_A` 网络节点数为 0。

结论：上次 “GND_A 孤立” 问题已修正。

## 3. 仍需修正的问题

### P0 - BOM 位号仍未与 Allegro 网表同步

Excel BOM 的数量与 Allegro 网表数量一致，都是 93 个器件，但位号仍然不一致。

| 器件           | Excel BOM 位号       | Allegro 网表位号             |
| ------------ | ------------------ | ------------------------ |
| WS2812       | U2-U25             | U1-U12, U14-U21, U23-U26 |
| ESP32-C3     | U26                | U22                      |
| ME6217       | U28                | U13                      |
| 蓝色 LED       | D1-D2              | D3-D4                    |
| PESD5V0F1BL  | D5                 | D2                       |
| 1N5819HW-7-F | D9                 | D1                       |
| 330R 数据电阻    | R3-R4              | R1-R2                    |
| 5.1K CC 电阻   | R54-R55            | R3-R4                    |
| 电容/电感        | C47/C49...、L4/L5 等 | C27/C31...、L1/L2/L3 等    |

影响：投板、SMT、BOM 采购、贴片坐标、调试定位会互相对不上。  
建议：在 Capture/Allegro 间重新做 annotation/back annotation，导出同一套位号的 BOM、网表、PCB 和坐标文件。

### P0 - 共享 `NC` 网络仍存在

当前 `NC` 网络仍有 20 个节点，包括：

- WS2812 末端 DO：U24.DO、U26.DO。
- ESP32-C3 未用 IO：GPIO0、GPIO1、GPIO2、GPIO10、GPIO12-GPIO17。
- U13 NC。
- J1 SBU1/SBU2、SHIELD/S1-S4。
- E1 MTG。

影响：这些节点在 PCB 网表中属于同一个网络，存在被错误连线、铺铜、DRC 误处理或制造误解的风险。  
建议：删除 `NC` net label，改用 OrCAD no-connect marker；如需要测试点或机械焊盘，给每个功能独立命名，例如 `WS_A_DO_END_NC`、`USB_SHIELD_NC`、`ANT_MTG_NC`。

### P0 - `VDD_SPI` 仍是单点网络

当前 `VDD_SPI` 网络只有 U22 `VDD_SPI` 一个节点。

影响：ESP32-C3FH4/FH4X 的 flash 供电相关管脚未形成明确电源/去耦设计，存在启动或稳定性风险。  
建议：按 Espressif 官方 ESP32-C3FH4X 硬件设计参考确认该脚的推荐连接，并在原理图中明确电源和去耦，不能保持单点悬空。

### P0 - Y1 标注为无源晶振，但符号仍像有源 oscillator

Excel BOM 备注：`XL3EL89CMI-111YLC-40M（无源晶振）`。  
当前网表 Y1 pin 名称和连接：

- `ENABLE/DISABLE` -> `XTAL_P`
- `OUTPUT` -> `XTAL_N`
- `GND` -> GND
- `VDC` -> GND

如果最终器件确实是无源四脚晶体，电气上可能是“1/3 为晶体端，2/4 为外壳地”，但当前 symbol pin name 是有源 oscillator 风格，必须确认 footprint pin mapping 与 datasheet 一致。  
建议：将 Y1 符号改成无源 crystal 符号，pin 名称改为 `XTAL1/XTAL2/GND/GND` 或按 datasheet 命名，避免后续封装方向和替代料误判。

## 4. 文档/PDF 质量问题

原理图 PDF 已生成，为 1 页 A4。文本抽取可读，但标题栏仍是占位内容：

- Title：`<Title>`
- Document Number：`<Doc>`
- Revision：`???`

建议：投板前补齐项目名、版本号、日期、页码和修订号。例如：

- Title: `PAPILLON_C3_WS2812_FPC`
- Revision: `HW-A0` 或 `V0.1`
- Document Number: `PAPILLON-001-SCH`

## 5. Packager warnings

`netlist.log` 仍有 12 条 ORCAP-36042 pin rename warning，主要来自 USB-C 和 ESP32-C3 多个同名电源脚。例如 `GND_A`、`VBUS_A`、`VDD3P3`、`VDDA` 被自动重命名。

当前这些 warning 不一定代表连接错误，但建议后续库符号中使用唯一 pin name，减少误判和网表追踪成本。

## 6. 本轮状态表

| 项目           | 上轮状态           | 本轮状态  |
| ------------ | -------------- | ----- |
| USB-C CC1/D+ | 错误             | 已修正   |
| USB-C GND_A  | 孤立             | 已修正   |
| 共享 NC 网络     | 错误             | 未修正   |
| VDD_SPI      | 单点网络           | 未修正   |
| Y1 时钟符号/连接   | 高风险            | 仍需确认  |
| BOM/网表位号     | 不一致            | 未修正   |
| HDC1080      | 已进入网表          | 保持正确  |
| EN/RESET     | 合理             | 保持正确  |
| BOOT         | 合理，R9 为 10K/NC | 保持待确认 |

## 7. 下一步建议

1. 先统一位号：保证 Excel BOM、Allegro pst 网表、PCB 丝印和后续坐标文件一致。
2. 删除共享 `NC` 网络，改 no-connect marker。
3. 明确 `VDD_SPI` 推荐连接和去耦。
4. 将 Y1 改为无源晶振符号并核对 footprint pin mapping。
5. 更新原理图标题栏和版本号。
6. 重新导出 PDF、pst 网表、BOM，再做下一轮复查。
