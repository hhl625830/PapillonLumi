# Changelog

本文件记录 PAPILLON 的版本演进历史。格式尽量保持轻量，但每次工程修改都要留下时间、范围和影响。

## Unreleased

- 当前原理图主线已切换为裸 ESP32-C3 方案，待确认硬件版本号和最终采购型号。
- 待补充 ERC、DRC、Gerber、贴片坐标、正式 BOM 和调试记录。
- 新增 `AI/Workflow/DevelopmentWorkflow.md`，明确 PAPILLON 后续采用“先调研、定方案、再实现、逐步验证、同步归档”的开发节奏。
- 新增固件 BLE 手机调试闭环第一版：`PAPILLON` BLE 外设、状态 notify、命令 write、温湿度状态包和基础灯效命令。
- 新增 `papillon/docs/ble_phone_debug.md`，记录 BLE UUID、HEX 命令、状态包格式和手机调试步骤。
- 第二阶段固件状态机加入默认状态和温湿度收敛滤波：上电默认柔和呼吸灯，`09` 恢复默认状态；温湿度采用多次采样中值、Kalman 滤波和最大变化速率限制；新增 `08` DEMO 灯效命令。
- 新增 `papillon/docs/phase3_phone_validation.md`，用于阶段三手机 BLE 调试逐项验证和现场结果回传。
- 温湿度上报加入校准偏移：新增 BLE 命令 `0A` 设置温度偏移、`0B` 设置湿度偏移，串口同时打印 raw、filtered、calibrated。
- 新增阶段四微信小程序 BLE 验证工具：支持扫描/连接 `PAPILLON`、订阅状态通知、解析 10 字节状态包、显示温湿度和灯效状态、发送灯效/颜色/亮度命令，并按实测值写入温湿度校准偏移。
- 新增 `wechat_miniprogram/README.md` 和 `papillon/docs/phase4_miniprogram_validation.md`，记录小程序导入、真机验证流程、命令映射和校准逻辑。
- 小程序温湿度校准发送失败排查增强：调试记录显示校准 HEX、错误码和写入方式；命令通道属性显示到页面，并在支持 `writeNoResponse` 时自动重试。
- 阶段四小程序真机验证通过：灯光控制 OK，温湿度校准 OK。
- 阶段五加入温湿度校准参数 NVS 持久化：`0A/0B` 写入后保存，开机自动恢复；BLE 状态包升级为 v2 14 字节，追加当前温度/湿度偏移。
- 小程序阶段五交互细化：解析 v2 状态包同步设备偏移，新增偏移状态、刷新状态和清零校准。
- 阶段五测试通过并闭环：校准参数持久化 OK。
- 小程序界面优化：加入实物蝴蝶板仿真背景、24 颗 WS2812 编号状态点和 HSV 调色盘；点位参考 `papillonv100.htm` 与贴片坐标文件。
- 修正小程序蝴蝶仿真坐标：按 Gerber 外框修正 PCB Y 方向映射，并将圆点替换为透明背景的实物 WS2812C-2020 灯珠图标。
- 小程序 UI 继续优化为 PAPILLON 光翼主题：参考 Material/WeUI/LED 控制器和移动应用设计案例，重排首屏为连接、光翼仿真、温湿度和灯光控制；新增左右光翼色系、主题化灯效命名、快捷色板和更轻量的校准/日志层级。
- 新增 `AI/Design/PapillonMiniProgramUIDesignSystem.md`，正式定义 PAPILLON 小程序首页的作品灵魂、参考边界、信息优先级、色系、字体层级、组件样式和交互状态。
- 默认状态更新为轻呼吸灯：任意 BLE 交互后重新计时，5 分钟无交互自动回到 DEFAULT；DEFAULT 按九组星系感配色低亮度交替呼吸，小程序仿真同步该效果。
- 小程序九星轻呼吸同步修复：当前行星、行星名称颜色和蝴蝶仿真灯色改为共用同一个呼吸帧和行星索引，避免星球显示与灯色错位。
- 蝶巢 V0 进入 LVGL 9 主状态页：当前设备只在首次发现或用户显式选择时确定，BLE 连接/状态上报不再自动切换当前设备；圆屏独立显示完整 MAC 后缀，并固定左侧温度、右侧湿度和底部多设备告警点。
- 蝶巢 V0.1 接入 CST816 触摸：左右滑切换当前蝴蝶，上下滑调整当前蝴蝶亮度，点击/双击/长按刷新当前状态；实机 UI 微调顶部 MAC 后缀字号和底部安全区。
- 蝶巢 V0.2 收敛为单蝴蝶双页交互：第一页保持温湿度，第二页迁移小程序核心灯控；沿用 `01/02/03/04/05/06/07/08/09` BLE 命令，支持场景点、快捷色点和小程序同款亮度环拖动。
- 蝶巢 V0.3 将圆屏交互拆成温湿度、灯效、颜色亮度三页循环，并新增纯 LVGL 对象实现的蝴蝶飞过开机动画。
- 蝶巢 V0.4 改为表盘式温湿页和九行星灯效页；BLE 协议新增 `0E-16` 行星命令，蝴蝶固件新增模式 `6-14` 并同步小程序状态识别和仿真。

## 2026-07-13 - Project 001 AI 档案初始化

范围：

- 建立 Project 001 的项目档案和 AI 工程师目录。
- 梳理当前 `Hardware/` 与 `papillon/` 目录结构。
- 阅读原理图导出网表、BOM、硬件资料、固件 README 和主要源码。
- 提取当前网表 BOM：1 个 `esp32c3-mini` 模块、24 个 WS2812-2020、2 个蓝色 LED、26 个电容、4 个电阻。
- 记录当前关键不一致点：固件/接口文档包含 HDC1080 和 ESP32-C3FH4 裸芯片目标，但当前网表 BOM 显示为 ESP32-C3 Mini 模块且未发现 HDC1080。

影响：

- 不修改原理图、PCB 或固件功能。
- 新增项目管理和知识库文档，用于后续长期维护。

## 2026-07-13 - 原理图/BOM 更新审查

范围：

- 检查更新后的原理图导出 BOM、Excel BOM、Allegro pst 网表。
- 确认项目已从 `esp32c3-mini` 模块方案推进到裸 ESP32-C3 方案。
- 更新 `Hardware/BOM/current_netlist_bom.md`，并新增审查报告 `AI/Review/SchematicBOMReview-2026-07-13.md`。

发现：

- BOM 与 Allegro 网表位号不一致。
- USB-C CC1/D+ 网络错误、`GND_A` 孤立、`NC` 网络误用、`VDD_SPI` 单点、Y1 pin mapping 高风险。

影响：

- 未修改原理图、PCB 或固件。
- 当前结论是打样前必须先修正原理图并重新导出 BOM/网表。

## 2026-07-13 12:00 - 原理图 PDF 和网表复查

范围：

- 检查新生成的原理图 PDF 和 12:00 网表。
- 复查上轮阻塞项状态。
- 新增复查报告 `AI/Review/SchematicBOMReview-2026-07-13-1200.md`。

结果：

- USB-C CC1/D+ 问题已修正。
- USB-C GND_A 孤立问题已修正。
- BOM/网表位号、共享 NC、VDD_SPI、Y1 pin mapping 仍需修正。
- 原理图 PDF 标题栏仍需补齐。

## 2026-07-13 12:30 - 命名一致性检查

范围：

- 检查目录命名、文档路径、BOM/网表位号、网络名、器件型号命名和 OrCAD 工程引用。
- 新增审查报告 `AI/Review/NamingConsistencyReview-2026-07-13.md`。
- 同步更新 `README.md`、`PROJECT.md`、`TODO.md` 和 `Hardware/BOM/current_netlist_bom.md` 中的过期路径和状态。

发现：

- 实际目录为 `Hardware/`，部分文档仍写作 `hardware/`。
- `Hardware/Mechaniacl/` 存在拼写错误，后续迁移时应更正为 `Mechanical/`。
- 原理图网络名 `EN_REST` 应统一为 `EN_RESET` 或 `CHIP_EN`。
- Excel BOM 位号、ESP32 型号、Y1 型号与 Allegro 网表仍不一致。
