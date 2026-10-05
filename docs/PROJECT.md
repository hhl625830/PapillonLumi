# PapillonLumi Project Archive

项目编号：Project 001  
项目名称：PapillonLumi  
项目类型：FPC 蝴蝶灯光板 + ESP32-C3 固件 + AI 工程知识库  
建档日期：2026-07-13  
当前阶段：资料归档与工程模板初始化

## 1. 项目定位

PapillonLumi 是一个蝴蝶形态的灯光产品，同时也是第一个 AI 管理项目。它的管理目标不是只保存工程文件，而是长期保存产品目标、技术理由、调试经验和版本历史。

核心目标：

- 形成可点亮、可联网、可感知环境的 FPC 灯光产品。
- 建立个人硬件 + 固件项目的轻量企业级管理模板。
- 让 AI 能在半年或几年后重新接手项目时快速理解整体设计。

## 2. 当前目录结构

```text
PapillonLumi/
├── README.md
├── docs/PROJECT.md
├── docs/CHANGELOG.md
├── TODO.md
├── LESSONS.md
├── ai/
│   ├── AGENTS.md
│   ├── Architecture.md
│   ├── DesignDecision.md
│   ├── DebugHistory.md
│   ├── CodingRules.md
│   ├── Prompt/
│   └── Review/
├── Documents/
│   ├── Datasheet/
│   └── Images/
├── papillon_board/          # 硬件唯一入口（hw/board 支线）
│   ├── wing_hardware/       # 蝴蝶（ESP32-C3）板级资料
│   │   ├── SCH/
│   │   ├── PCB/             # 含 Git 外的 3d/ 与 stepFacetFiles4Map/
│   │   ├── Library/         # Git 外
│   │   ├── BOM/
│   │   ├── Datasheet/
│   │   └── Mechanical/      # 原文 Mechiacl/，2026-10-05 修正拼写
│   └── papillon_power/      # 装帧工艺规范、Papillon.dwg、原理图/BOM 评审
└── papillon_wing/
    ├── main/
    ├── docs/
    ├── CMakeLists.txt
    ├── partitions.csv
    └── sdkconfig.defaults
```

说明：用户建议的最终结构是 `PapillonLumi/papillon_board/wing_hardware/Firmware/Documents/ai/Archive`。当前先建立 AI 管理层和关键文档，不移动 EDA/ESP-IDF 工程目录，避免破坏 Cadence、ESP-IDF 或相对路径引用。

## 3. 已阅读资料

硬件资料——**仓库内已归档**（`git ls-files papillon_board/wing_hardware` 可查到）：

- `papillon_board/wing_hardware/SCH/PAPILLON_C3_WS2812_FPC.DSN` —— 原理图源
- `papillon_board/wing_hardware/PCB/papillonv100.brd` —— 当前布局
- `papillon_board/wing_hardware/BOM/PAPILLON_C3_WS2812_FPC_BOM.xlsx`、`Papillon_c3_fpc_v1gerbers260727.zip`
- `papillon_board/wing_hardware/BOM/SchematicBOMReview-2026-07-13.md`（及 `-1200` 版）—— 原理图/BOM 评审
- `papillon_board/wing_hardware/Datasheet/` —— WS2812B/C、ESP32-C3、HDC1080 四份规格书

硬件资料——**未入库**（只在本地或厂商渠道，clone 本仓库拿不到）：

- `SCH/PAPILLON_C3_WS2812_FPC.pdf`、`.png` —— 原理图导出图
- `SCH/allegro/pstchip.dat`、`pstxprt.dat`、`pstxnet.dat` —— Allegro 导出网表，**§5.1 的位号结论正是依据它们**
- `SCH/papillon_c3_ws2812_fpc.opj` —— OrCAD 工程
- `PCB/papillon.brd` —— 旧版布局
- `Mechanical/` —— 机械图（原拼写 `Mechaniacl/`，2026-10-05 修正）
- `Library/`、`PCB/lib/` —— 器件库与封装
- `Documents/Datasheet/`

> ⚠️ **§5.1 无法在本仓库内自证**：那张表的位号取自 `SCH/allegro/pst*.dat`，而该文件从未入库，
> 仓库和磁盘上都找不到。要让结论可复核，需把 Allegro 导出的网表归档进
> `papillon_board/wing_hardware/SCH/allegro/`。

固件资料：

- `papillon_wing/README.md`
- `papillon_wing/docs/esp32-c3fh4x_interface.md`
- `papillon_wing/main/board_config.h`
- `papillon_wing/main/app_main.c`
- `papillon_wing/main/butterfly_leds.c`
- `papillon_wing/main/blue_leds.c`
- `papillon_wing/main/hdc1080.c`
- `papillon_wing/main/wifi_service.c`
- `papillon_wing/main/time_service.c`
- `papillon_wing/main/Kconfig.projbuild`

## 4. 产品功能

当前固件行为：

- 上电后双路 WS2812 做红/绿点亮自检。
- 支持 BLE Wi-Fi 配网，服务名前缀默认为 `PAPILLON`，PoP 默认为 `papillon`。
- Wi-Fi 连接后通过 SNTP 同步中国时区时间。
- 平时显示随机彩色灯效。
- 整点显示整点颜色，12/3/6/9 点整显示彩虹派对效果。
- HDC1080 温湿度每 2 秒采样一次。
- 高温优先于高湿告警。
- 两颗蓝色 LED 默认 1 Hz 闪烁，整分钟开始快速闪三次。

## 5. 硬件关键设计信息

### 5.1 当前网表 BOM 摘要

依据：`SCH/allegro/pstxprt.dat` 和 `pstchip.dat`（⚠️ 二者未入库，见 §3，本表暂无法在仓库内复核）。

| 类别 | 位号 | 数量 | 规格 |
| --- | --- | ---: | --- |
| 主控裸芯片 | U22 | 1 | Allegro 网表为 `ESP32-C3FH4`，Excel BOM 标注 `ESP32-C3FH4X`，需统一 |
| RGB LED | U1-U12, U14-U21, U23-U26 | 24 | `WS2812-2020` |
| 蓝色/指示 LED | D3-D4 | 2 | `APHHS1005LSECKJ3-PF` |
| 温湿度传感器 | U27 | 1 | `HDC1080DMBT` |
| 3.3 V LDO | U13 | 1 | `ME6217C33M5G` |
| USB-C | J1 | 1 | `USB4145-03-0230-C_REVA2` |
| 天线 | E1 | 1 | `ANT-245-CHP-T` |
| 40 MHz 时钟 | Y1 | 1 | 网表为 `TX22ED-12010S-40000-X-R`，Excel BOM 备注替代料 `XL3EL89CMI-111YLC-40M` |
| BOOT/RESET 按键 | S1-S2 | 2 | `TS-1088-AR02016` |
| 电阻/电容/电感 | R/C/L | 58 | 位号明细见 `papillon_board/wing_hardware/BOM/SchematicBOMReview-2026-07-13.md` |

当前 BOM/位号检查已整理到 `papillon_board/wing_hardware/BOM/SchematicBOMReview-2026-07-13.md`（早期引用的 `BOM/current_netlist_bom.md` 从未入库，已由该评审取代）。

### 5.2 当前网表连接关系

| 信号 | 连接 | 说明 |
| --- | --- | --- |
| 5V0 | USB VBUS 经 D1 到 5V0，供 WS2812 和 LDO 输入 | LED/系统 5 V 主电源，需评估二极管压降 |
| VDD_3V3 | ME6217 输出，供 ESP32-C3、HDC1080 和上拉 | 3.3 V 主电源 |
| GPIO3 | U22 GPIO3 -> R1 -> U2 DI | WS2812 Group A 数据输入 |
| GPIO4 | U22 GPIO4/MTMS -> R2 -> U1 DI | WS2812 Group B 数据输入 |
| GPIO5 | U22 GPIO5/MTDI -> R5 -> D3 | 蓝色/指示 LED 1 |
| GPIO6 | U22 GPIO6/MTCK -> R8 -> D4 | 蓝色/指示 LED 2 |
| GPIO7/GPIO8 | U22 -> HDC1080 SDA/SCL，R6/R7 上拉 | I2C 温湿度传感器 |
| USB_D-/USB_D+ | U22 GPIO18/GPIO19 -> J1 | 12:00 网表已确认 D+/D- 与 CC1/CC2 分离 |
| VDD_SPI | U22 VDD_SPI 单点网络 | 高风险，需按 Espressif 参考设计修正 |
| NC | 多个无关器件共用 `NC` 网络 | 高风险，需改用 no-connect marker |

### 5.3 固件 GPIO 定义

依据：`papillon_wing/main/board_config.h`。

| 功能 | GPIO |
| --- | --- |
| WS2812 Group A | GPIO3 |
| WS2812 Group B | GPIO4 |
| Blue LED 1 | GPIO5 |
| Blue LED 2 | GPIO6 |
| HDC1080 SDA | GPIO7 |
| HDC1080 SCL | GPIO8 |

注意：HDC1080 已进入当前网表，GPIO7/GPIO8 与固件定义一致。

## 6. 关键器件信息

### WS2812B-2020-V6

来源：`papillon_board/wing_hardware/Datasheet/WS2812B-2020-V6_datasheet_CN.PDF`。

- 2020 封装，集成 RGB LED 和控制 IC。
- 单线归零码通讯，典型数据速率 800 kbps。
- 每颗像素接收 24 bit 数据后转发剩余数据。
- 供电范围资料中出现 3.3 V 到 5.3 V，项目当前按 5 V LED 电源设计。
- 当前项目每路 12 颗，两路共 24 颗。

### HDC1080

来源：`Documents/Datasheet/hdc1080.pdf`。

- 数字温湿度传感器，I2C 接口。
- 典型湿度精度 +/-2% RH，典型温度精度 +/-0.2 C。
- 供电范围 2.7 V 到 5.5 V。
- 固件使用地址 `0x40`，默认 I2C 频率 100 kHz。

### ESP32-C3

当前已经切换为裸 ESP32-C3 方案：

- Allegro 网表 symbol value：`ESP32-C3FH4`。
- Excel BOM 标注：`ESP32-C3FH4X`。
- 两者需要统一最终采购型号和封装/引脚能力。

裸芯片版本需要补齐并严格审查 USB、LDO、40 MHz 时钟、RF、EN、BOOT、电源去耦、VDD_SPI 和天线匹配。

## 7. 软件架构摘要

主循环位于 `papillon_wing/main/app_main.c`：

- 初始化 NVS、蓝色 LED、WS2812 和 HDC1080。
- 启动 BLE 配网或已保存 Wi-Fi 连接。
- 启动 SNTP 时间同步。
- 周期性采样温湿度、更新蓝色 LED、渲染灯效并刷新 WS2812。

主要模块：

| 模块 | 职责 |
| --- | --- |
| `app_main.c` | 系统编排、灯效状态机、传感器采样调度 |
| `butterfly_leds.c` | 双路 WS2812 RMT 驱动、HSV 转 RGB、亮度限制 |
| `blue_leds.c` | 两颗蓝色 LED 闪烁和整分钟快速闪烁 |
| `hdc1080.c` | I2C 初始化、HDC1080 配置和采样 |
| `wifi_service.c` | BLE Wi-Fi 配网、Wi-Fi 连接状态维护 |
| `time_service.c` | SNTP、时区、本地时间获取 |

## 8. 当前风险与待确认项

| 风险 | 影响 | 建议 |
| --- | --- | --- |
| BOM/xlsx 与 Allegro 网表位号不一致 | 贴片、采购、调试和 PCB 丝印会对不上 | 先统一 annotation/back annotation，再重新导出 BOM/网表 |
| 多个无关引脚共用 `NC` 网络 | 未用引脚可能在 PCB 中被错误短接 | 改用 no-connect marker 或独立网络名 |
| `VDD_SPI` 单点网络 | ESP32-C3 flash 供电/启动风险 | 按 Espressif 参考设计修正 |
| Y1 pin mapping 高风险 | 时钟不起振，芯片无法启动 | 确认无源晶体/有源 oscillator 后修正符号和封装 |
| 工程命名不一致 | 文档、EDA、BOM 和制造资料追踪困难 | 按 `ai/Review/NamingConsistencyReview-2026-07-13.md` 统一规则 |
| 24 颗 WS2812 全白电流较大 | USB/FPC 压降、发热、复位或颜色偏差 | 保持固件亮度限制，后续实测 5 V 压降 |
| GPIO8 作为 I2C SCL 时是 strapping 引脚 | 上电被拉低可能影响启动 | 仅上拉到 3.3 V，避免外部下拉或测试夹具拉低 |
| PCB DRC/ERC 结果未形成正式记录 | 无法判断当前设计可制造性 | 导出并归档 ERC、DRC、Gerber、贴片坐标和 PDF 原理图 |

## 9. 后续归档建议

短期先做：

- 保留现有目录不移动，先用文档建立索引。
- 每次硬件修改都导出 `pstxprt.dat`、`pstxnet.dat`、PDF 原理图、BOM、DRC 报告。
- 每次固件修改都更新功能说明、测试记录和版本记录。
- 把“当前事实”和“目标设想”分开写，避免混在同一张表里。

中期整理：

- 将 `Documents/Datasheet/`、`papillon_board/wing_hardware/Library/`、`papillon_board/wing_hardware/PCB/lib/` 的资料边界继续理清。
- 将制造文件集中到 `papillon_board/wing_hardware/Manufacturing/`。
- 生成 `papillon_board/wing_hardware/BOM/` 下的正式 BOM CSV/XLSX。
- 建立 `Archive/`，按版本保存可复现的硬件和固件快照。

长期模板化：

- 将 `ai/`、`docs/PROJECT.md`、`docs/CHANGELOG.md`、`TODO.md`、`LESSONS.md` 作为以后所有项目的标准骨架。
- 每个新项目都用 Project ID 管理，例如 Project 002、Project 003。
- 每个项目都持续维护产品、技术、经验、历史四类资料。

## 10. 2026-07-13 原理图/BOM 更新状态

本轮更新后，当前硬件已不再是早期 `esp32c3-mini` 模块网表，而是裸 ESP32-C3 方案。新增关键器件包括 ESP32-C3FH4/FH4X、ME6217 3.3 V LDO、USB-C、HDC1080、RF 天线与匹配、40 MHz 时钟、BOOT/RESET 按键和 UART 排针。

12:00 复查确认 USB-C CC1/D+ 网络错误和 `GND_A` 孤立已经修正。

当前阻塞项：BOM 与 Allegro 网表位号不一致；共享 `NC` 网络误用；`VDD_SPI` 单点；Y1 pin mapping 高风险；原理图标题栏仍有占位内容；工程命名仍需统一。详见 `papillon_board/docs/SchematicBOMReview-2026-07-13-1200.md` 和 `ai/Review/NamingConsistencyReview-2026-07-13.md`。
