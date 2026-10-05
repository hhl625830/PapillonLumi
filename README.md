# PapillonLumi

Project 001：FPC 蝴蝶灯光板，也是第一个 AI 管理工程模板。

## 项目目标

PapillonLumi 不只作为一个产品保存，还作为以后硬件 + 固件 + AI 知识库协作方式的起点。项目长期维护四件事：

- 产品：现在做什么。
- 技术：为什么这么设计。
- 经验：踩了哪些坑。
- 历史：什么时候改的。

## 当前工程入口

| 内容 | 路径 | 说明 |
| --- | --- | --- |
| 项目档案 | `papillon_wing/docs/PROJECT.md` | 项目总览、关键设计、风险和维护建议 |
| 固件工程 | `papillon_wing/` | ESP-IDF 工程，目标 ESP32-C3 |
| 硬件工程 | `papillon_board/wing_hardware/` | 原理图、PCB、库、3D、规格书和外形资料 |
| AI 工程师目录 | `ai/` | 协作规则、架构、决策、调试历史、审查清单 |
| 蝶巢终端 V0 设计 | `papillon_nest/docs/design/PapillonNestV0_DesignSpec-2026-09-10.md` | 6 界面动作内容与灯效、已实现代码基线（V0.4）、关键决策与待定项 |
| 版本记录 | `docs/CHANGELOG.md` | 项目演进历史 |
| 当前任务 | `TODO.md` | 待确认、待实现、待验证事项 |
| 项目经验 | `LESSONS.md` | 可复用知识沉淀 |

## 当前目录状态

当前目录仍保留工程可用结构：`papillon_board/wing_hardware/` 和 `papillon_wing/`。暂不强行把固件目录迁移为 `Firmware/`，避免破坏现有 Cadence/ESP-IDF 路径引用。后续如要整理成统一企业化模板，应先备份，再分阶段迁移。

## 快速结论

- 当前原理图已更新为裸 ESP32-C3 方案，网表中包含 ESP32-C3FH4、USB-C、ME6217、HDC1080、RF 天线、40 MHz 时钟、BOOT/RESET 和 UART 排针。
- 固件代码已覆盖双路 WS2812、两颗蓝色 LED、HDC1080、BLE 配网和 SNTP 时间同步。
- 12:00 网表已确认 USB-C CC1/D+ 和 `GND_A` 问题修正。
- 当前打样前阻塞项是 BOM/网表位号不一致、共享 `NC` 网络误用、`VDD_SPI` 单点、Y1 pin mapping 高风险、原理图标题栏占位、以及若干命名一致性问题。

## 构建固件

```sh
source ~/.espressif/v5.5.3/esp-idf/export.sh
cd papillon_wing
idf.py set-target esp32c3
idf.py build
```

## 长期维护原则

每次硬件或固件修改后，同步更新 `papillon_wing/docs/PROJECT.md`、`ai/DesignDecision.md`、`ai/DebugHistory.md`、`docs/CHANGELOG.md`、`TODO.md` 和 `LESSONS.md` 中相关内容。
