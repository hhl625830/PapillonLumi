# Naming Consistency Review - 2026-07-13

检查对象：

- `papillon_hardware/SCH/PAPILLON_C3_WS2812_FPC.pdf`
- `papillon_hardware/SCH/PAPILLON_C3_WS2812_FPC.DSN`
- `papillon_hardware/SCH/papillon_c3_ws2812_fpc.opj`
- `papillon_hardware/SCH/allegro/pstchip.dat`
- `papillon_hardware/SCH/allegro/pstxprt.dat`
- `papillon_hardware/SCH/allegro/pstxnet.dat`
- `papillon_hardware/BOM/PAPILLON_C3_WS2812_FPC_BOM.xlsx`
- 项目根目录 Markdown 文档

## 1. 总体结论

本轮命名检查确认：当前工程已经具备 Project 001 的文档骨架，但目录、BOM、网表、器件型号和网络名仍存在一致性问题。它们暂时不一定都会造成电气错误，但会明显增加后续投板、SMT、调试和 AI 接手维护的风险。

建议优先级：

1. 投板前必须统一 BOM/网表/PCB 位号。
2. 投板前必须修正 `NC`、`VDD_SPI`、Y1 pin mapping 和标题栏。
3. 目录和文件命名先记录，不直接移动；后续在备份和工程验证后统一迁移。

## 2. 已确认同步的内容

- 原理图 PDF：`2026-07-13 11:59:53`。
- Allegro packager 网表：`2026-07-13 12:00:01`。
- DSN：`2026-07-13 12:00:07`。
- Excel BOM：`2026-07-13 11:57:28`。
- 网表器件总数：93 个。

结论：PDF、DSN、网表和 BOM 是同一轮附近导出的资料，可以作为本轮复查依据。

## 3. 命名和一致性问题

### P0 - BOM 位号仍未与 Allegro 网表一致

这是当前最严重的命名一致性问题。数量一致，但位号不同，会直接影响采购、SMT、贴片坐标、PCB 丝印和调试定位。

| 内容 | Excel BOM | Allegro 网表 |
| --- | --- | --- |
| ESP32-C3 | U26, `ESP32-C3FH4X` | U22, `ESP32-C3FH4` |
| WS2812 | U2-U25 | U1-U12, U14-U21, U23-U26 |
| ME6217 | U28 | U13 |
| 蓝色 LED | D1-D2 | D3-D4 |
| PESD5V0F1BL | D5 | D2 |
| 1N5819 | D9 | D1 |
| 330R | R3-R4 | R1-R2 |
| 5.1K | R54-R55 | R3-R4 |

建议：以 Capture/Allegro 最新 annotation 为准，重新导出 Excel BOM、PCB 网表和坐标文件，确保三者位号一致。

### P1 - 目录大小写与文档路径不一致

实际目录为：

- `papillon_hardware/`
- `Documents/`
- `ai/`
- `papillon/`

但部分文档仍写作 `hardware/`。macOS 默认文件系统通常不区分大小写，所以短期不一定报错；但在 Git、Linux、脚本、CI 或后续 AI 自动化中会造成混乱。

建议：文档中从现在起统一使用当前实际目录名 `papillon_hardware/`、`Documents/`、`ai/`、`papillon/`。

### P1 - `papillon_hardware/Mechaniacl/` 拼写错误

当前机械目录拼写为 `Mechaniacl`，应为 `Mechanical`。

建议：暂不立刻重命名，避免破坏已有链接；在下一次目录整理或 Archive 建包前统一改为 `papillon_hardware/Mechanical/`，并同步所有文档引用。

### P1 - EN/RESET 网络名拼写为 `EN_REST`

当前网表存在网络：`EN_REST`。

问题：`REST` 容易被理解为“休息”或误拼，长期维护时不如 `EN_RESET` 或 `CHIP_EN` 清晰。

建议：原理图中改为 `EN_RESET`。如果想贴近 ESP32 命名，也可以使用 `CHIP_EN`，但文档、原理图和 PCB 必须统一。

### P1 - `NC` 被当作共享网络名

当前 `NC` 网络仍有 20 个节点，包括 ESP32 未用 GPIO、USB-C SBU/Shield、WS2812 末端 DO、U13 NC 和天线机械脚。

命名问题：`NC` 不能作为多个无关节点的共享网络名。它应该是 no-connect 标记，而不是一个真实网络。

建议：删除 `NC` net label，改用 OrCAD no-connect marker；若确实需要命名，使用唯一功能名，例如 `USB_SBU1_NC`、`USB_SHIELD_NC`、`WS_A_DO_END_NC`、`ANT_MTG_NC`。

### P1 - ESP32 采购型号与网表型号不同

- Excel BOM：`ESP32-C3FH4X`
- Allegro 网表：`ESP32-C3FH4`

建议：确认最终采购型号。若使用 FH4X，应更新 symbol value、BOM、文档和封装说明；若使用 FH4，应修正 Excel BOM。

### P1 - Y1 型号和符号语义不一致

- Excel BOM：`XL3EL89CMI-111YLC-40M（无源晶振）`
- Allegro 网表：`TX22ED-12010S-40000-X-R`
- 网表 symbol/footprint：`OSC_TX22ED-12010S-40000-X-R`

问题：BOM 写无源晶振，但网表符号和封装命名像有源 oscillator。即使实际 pin mapping 恰好可用，也会误导后续替代料和封装方向判断。

建议：若最终使用无源晶体，符号名、pin name 和 footprint 命名应改为 crystal 语义；替代料写入 BOM 的替代料字段，不覆盖主型号语义。

### P2 - OrCAD 工程仍含旧绝对库路径

`papillon_c3_ws2812_fpc.opj` 和 DSN 字符串中可见部分旧路径：

- `C:\MAC\HOME\DOCUMENTS\PAPILLON\SCH\...`
- `C:\MAC\HOME\DOCUMENTS\PAPILLON_PROJECT\HARDWARE\SCH\...`

建议：后续在 OrCAD 中统一库路径，优先使用项目相对路径或当前 `PAPILLON_PROJECT\HARDWARE\SCH` 路径，避免换机器或归档后找不到库。

### P2 - 原理图标题栏仍需补齐

PDF 元数据 Title 已是 `PAPILLON_C3_WS2812_FPC`，但标题栏仍需要补齐项目名、文档号、版本号和日期。上一轮报告中已记录该问题。

建议命名：

- Title: `PAPILLON_C3_WS2812_FPC`
- Document Number: `PAPILLON-001-SCH`
- Revision: `HW-A0` 或 `V0.1`
- Date: `2026-07-13`

## 4. 推荐命名规范

### 目录

当前阶段使用：

```text
PAPILLON_PROJECT/
├── papillon_hardware/
├── Documents/
├── ai/
└── papillon/
```

后续模板迁移目标：

```text
PAPILLON/
├── papillon_hardware/
├── Firmware/
├── Documents/
├── ai/
└── Archive/
```

### 硬件文件

建议归档命名：

- `PAPILLON-001_HW-A0_SCH_20260713.pdf`
- `PAPILLON-001_HW-A0_BOM_20260713.xlsx`
- `PAPILLON-001_HW-A0_NETLIST_20260713/`
- `PAPILLON-001_HW-A0_GERBER_20260713.zip`

当前 EDA 工作文件可以暂时保持原名，避免破坏工程引用。

### 网络名

推荐规则：

- 电源：`5V0`、`VDD_3V3`、`VBUS`、`GND`。
- USB：保持 `USB_D+`、`USB_D-`、`CC1`、`CC2`。
- I2C：建议从 `GPIO7/GPIO8` 逐步改为 `HDC_SDA`、`HDC_SCL`，文档中保留 GPIO 映射。
- WS2812：建议从 `GPIO3/GPIO4` 逐步改为 `WS_A_DIN`、`WS_B_DIN` 或 `LED_A_DIN`、`LED_B_DIN`。
- 复位：`EN_RESET` 或 `CHIP_EN`，不要使用 `EN_REST`。
- 未连接：使用 no-connect marker，不使用共享 `NC` 网络。

## 5. 建议处理顺序

1. 先修正原理图内部命名：`NC`、`EN_REST`、`VDD_SPI`、Y1 符号语义。
2. 重新 annotation/back annotation，导出一致的 BOM、网表、PCB、坐标文件。
3. 补齐原理图标题栏和硬件版本号。
4. 文档统一使用 `papillon_hardware/`、`Documents/`、`ai/`、`papillon/`。
5. 在一次独立的“目录整理”任务中，将 `Mechaniacl/` 改为 `Mechanical/`，并建立 `Archive/` 与 `Manufacturing/`。
