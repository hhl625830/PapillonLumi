# Debug History

本文件记录调试现象、分析过程、解决方案和经验。每次硬件或固件调试后都应追加。

## 2026-07-13 - 初始资料审查

类型：文档/工程资料审查  
状态：已记录，待硬件确认

观察：

- `Hardware/SCH/allegro/pstxprt.dat` 显示当时原理图导出 BOM 共有 57 个器件。
- 主控为 `esp32c3-mini` 模块，位号 U1。
- WS2812-2020 共 24 颗，位号 U2-U25。
- 蓝色 LED 共 2 颗，位号 D1-D2。
- 当前网表 BOM 未发现 HDC1080、ESP32-C3FH4 裸芯片、USB 连接器、ME6217 LDO、40 MHz 晶振。
- 固件已实现 HDC1080、BLE 配网、SNTP、双路 WS2812 和蓝色 LED。

初步判断：

- 当前硬件资料可能包含多个阶段：模块版当前原理图、裸芯片版目标资料或封装库准备。
- 固件功能比当前网表 BOM 更超前，存在硬件/固件版本不一致风险。

下一步：

- 用户确认当前打样板实际装配清单。
- 导出 PDF 原理图、ERC、DRC 和制造资料。
- 上板验证 GPIO、LED 顺序、蓝色 LED 极性、HDC1080 是否存在。

## 调试记录模板

```text
日期：
版本：
问题现象：
相关硬件：
相关固件：
复现步骤：
测量数据：
初步分析：
尝试方案：
最终解决：
根因：
经验沉淀：
后续动作：
```

## 2026-08-22 - 小程序 UI 设计参考学习和界面收敛

类型：微信小程序/UI/设计系统/版本归档  
状态：已沉淀，已做一轮轻量界面收敛

背景：

- 用户希望先大量学习 UI 设计逻辑和精髓，再继续优化 Papillon Lumi 小程序界面。
- 参考资料包含 Figma、Wikipedia、Coursera、Dribbble、Blush、Learn UI Design、WeUI、TDesign、Ant Design Mobile、Apple HIG 和 Material Design。
- 当前 UI 方向从“BLE 调试工具”继续收敛为“电子蝴蝶光翼控制产品”。

学习结论：

- UI 的第一目标是可用性和清晰反馈，不是堆装饰。
- 手机端应保持强层级：连接、蝴蝶仿真、灯光控制、温湿度、设备状态、校准、日志。
- 控件应靠近它影响的对象：色盘中心确认颜色，亮度数字贴合亮度环拖拽点。
- 主界面弱化工程字段，协议细节和错误留到日志。
- 每轮设计改动都应记录问题、约束、方案和真机结果，形成可复盘档案。

实现：

- 新增 `AI/Design/UIReferenceStudy-2026-08-22.md`，整理本轮 UI 学习资料和 Papillon Lumi 设计判断尺。
- 更新 `AI/Design/PapillonMiniProgramUIDesignSystem.md`，加入 Coursera、Learn UI Design、Dribbble 等参考原则。
- 温湿度显示从黑色仪表条调整为浅色环境数据条，温度使用浅珊瑚语义，湿度使用浅薄荷语义。
- 色盘中心确认色板增加按压反馈，强化“点击中心同步颜色”的可感知性。
- 保持 BLE 协议和固件命令不变。

后续动作：

- 下一轮可基于真机截图继续优化日志折叠、校准轻量化和连接/颜色同步反馈。
- 若真机端色盘确认后灯色仍不改变，优先用日志确认 `05 RR GG BB` 写入是否成功，再判断是小程序写入方式还是固件当前模式应用问题。

## 2026-08-22 - UI 优秀案例库 Batch 01

类型：微信小程序/UI/案例学习/设计知识库
状态：已沉淀，待下一轮界面落地

目标：

- 继续大量读取优秀 UI 案例。
- 按 Papillon Lumi 的硬件控制场景筛选，而不是只看视觉好不好看。
- 建立第一批可复用案例库，支撑后续小程序首页优化。

参考方向：

- 智能灯光：Philips Hue、LIFX、Nanoleaf、Govee Home。
- 环境感知：Nest / Google Home Thermostat、Airthings。
- 设计系统：Figma UI Design Principles、Material Design 3、Apple HIG、WeUI、TDesign。
- 视觉灵感：Dribbble 产品图标和 Dashboard 案例。

学习结论：

- 优秀智能硬件 UI 会把工程参数翻译成状态、场景和动作。
- 灯效应表达情绪和场景，不应暴露固件命令词。
- 色彩和亮度控制要即时预览，并靠近被控制对象。
- 温湿度适合轻量环境感知，不适合变成黑色监控仪表盘。
- AI、音乐同步、逐灯绘制、多设备管理都属于远期能力，不应挤进当前首页。

输出：

- 新增 `AI/Design/UICaseLibrary-2026-08-22-Batch01.md`。
- 更新设计系统入口，形成“参考学习 -> 案例读取方法 -> 案例库 -> 后续 UI 假设”的链路。

下一步：

- 基于案例库优先落地同步状态、灯效场景卡片和更轻的环境数据表达。
- 每次 UI 落地后继续用真机截图复盘，并做 Git 归档。

## 2026-08-22 - 基于案例库的首页 UI 优化第一版

类型：微信小程序/UI/固件默认灯效同步
状态：代码已实现，待微信开发者工具和真机验证

目标：

- 基于 UI 案例库 Batch 01 做一版可落地优化。
- 强化灯效场景感、同步反馈和环境数据表达。
- 将默认呼吸从“九色”明确升级为“九大行星 / 九星轻呼吸”。

实现：

- 灯效按钮增加小光点序列，从普通按钮更接近场景卡片。
- 默认灯效 UI 名称由“栖息”调整为“星栖”，说明为“九星轻呼吸”。
- 九星序列按水星、金星、地球、火星、木星、土星、天王星、海王星、冥王星固定。
- 小程序仿真默认呼吸和固件 `s_default_galaxy_colors` 同步为同一套九星颜色。
- 色盘、灯效、亮度下发增加轻量同步状态：同步中、已同步、同步失败。
- 温湿度标签增加环境状态词：等待、舒适、偏冷、偏暖、偏干、偏湿。

注意：

- BLE 命令和状态包未改变。
- 固件默认颜色已改，但真机生效需要重新编译、烧录。
- 若色盘确认后真机颜色仍不变，继续优先查 `05 RR GG BB` 写入日志和固件当前模式应用链路。

后续验证：

- 微信开发者工具检查按钮布局是否完整显示。
- 真机验证九星默认呼吸是否与小程序仿真一致。
- 真机验证颜色、亮度、灯效同步状态是否符合实际结果。

## 2026-08-22 - Papillon Lumi 品牌字标轻量化

类型：微信小程序/UI/品牌视觉
状态：代码已实现，待真机截图确认

目标：

- 将顶部 `Papillon Lumi` 从普通标题调整为更有作品感的品牌字标。
- 保持小程序端稳定渲染，不引入外部字体文件。

实现：

- 顶部标题拆为 `Papillon` 和 `Lumi` 两段。
- `Papillon` 使用更优雅的 serif 字形方向，强化品牌感。
- `Lumi` 使用更轻的斜体和薄荷光色，表达光感。
- 正文、按钮、数据和日志仍使用清晰系统字体，避免艺术字影响操作可读性。

后续验证：

- 真机截图确认标题是否足够优雅且不拥挤。
- 如果后续要进一步精修，可设计透明 PNG / SVG 字标资产替换文字字标。

## 2026-08-21 - 阶段四微信小程序 BLE 验证工具

类型：微信小程序/BLE/手机真机验证  
状态：真机验证 OK

目标：

- 从 nRF Connect / LightBlue 这类通用 BLE 工具，推进到 PAPILLON 专用微信小程序验证。
- 小程序完成扫描、连接、服务发现、开启 notify、解析状态包和写入命令。
- 页面直接显示温湿度、灯效模式、亮度、当前 LED 编号和 flags。
- 页面提供默认、全灭、白光、逐颗、彩虹、演示、颜色快捷、亮度滑条和温湿度校准。

实现：

- 新增微信小程序目录 `wechat_miniprogram/`。
- 新增单页调试界面 `miniprogram/pages/index/`。
- 固件协议沿用阶段三：
  - Service `9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001`。
  - STATUS_NOTIFY `9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001`。
  - COMMAND_WRITE `9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001`。
- 状态包按 10 字节解析，并将温湿度按 x100 转成人可读数值。
- 校准入口按“已有偏移 + 实际值 - 当前显示值”计算总偏移，再通过 `0A` / `0B` 写入固件。

验证情况：

- 已做小程序脚本语法检查。
- 用户反馈阶段四小程序灯光控制 OK。
- 用户反馈温湿度校准 OK。
- 小程序 BLE 控制和状态显示闭环已通过真机验证。

后续动作：

- 下一步进入阶段五：实现温湿度偏移 NVS 持久化，避免断电后校准值丢失。

## 2026-08-21 - 小程序温度校准发送失败排查增强

类型：微信小程序/BLE/问题排查  
状态：复测 OK

现象：

- 小程序灯光控制 OK。
- 点击温度校准时页面显示发送失败。

初步判断：

- 灯效控制 OK，说明 BLE 扫描、连接、服务发现和 `COMMAND_WRITE` 大方向正常。
- 温度校准单独失败，优先检查当前烧录固件是否支持 `0A LL HH` 命令。
- 若固件不支持 `0A/0B`，NimBLE 写特征会返回 ATT 错误，手机端表现为发送失败。

实现：

- 小程序调试记录增加校准命令实际 HEX、错误码和写入方式。
- 页面显示命令通道属性：`write` / `writeNoResponse`。
- 若命令通道支持 `writeNoResponse`，校准命令失败后自动切换写入方式重试。
- 校准偏移只在写入成功后更新页面显示，避免失败时误判为已生效。

后续动作：

- 温湿度校准已复测 OK。
- 保留增强日志，作为后续 BLE 写入异常的现场排查入口。

## 2026-08-21 - 阶段五校准参数持久化

类型：固件/NVS/微信小程序交互  
状态：验证 OK，已闭环

目标：

- 温度偏移和湿度偏移断电保存。
- 小程序连接后能同步设备里已保存的偏移。
- 小程序支持清零校准和刷新状态。

实现：

- 固件在 `app_main.c` 中新增 NVS 读写。
- NVS namespace 为 `papillon`。
- NVS key 为 `temp_off` 和 `hum_off`。
- 收到 `0A` 或 `0B` 命令后，更新偏移并提交到 NVS。
- 启动后读取 NVS，并应用到 calibrated 温湿度。
- BLE 状态包升级为 v2，长度从 10 字节扩展到 14 字节。
- 新增 Byte10-11 上报温度偏移，Byte12-13 上报湿度偏移。
- 小程序解析 v2 状态包，并显示“偏移状态”。
- 小程序新增“刷新状态”和“清零校准”按钮。

验证重点：

- 烧录后串口应看到 `calibration offsets loaded`。
- 校准后串口应看到 `calibration offsets saved`。
- 断电重启后，小程序应显示断电前保存的偏移。
- 清零校准后，断电重启仍应保持 0。

现场结果：

- 用户反馈阶段五测试 OK。
- 校准参数持久化闭环完成。
- 可以进入下一阶段。

## 2026-08-21 - 小程序蝴蝶仿真和调色盘

类型：微信小程序/UI/灯效仿真  
状态：代码已实现，待真机预览微调

目标：

- 阶段五闭环后优化小程序界面。
- 在手机上模拟显示蝴蝶板亮灯状态。
- 通过调色盘选择颜色，并一键下发到蝴蝶板。

实现：

- 新增实物蝴蝶板图片 `wechat_miniprogram/miniprogram/assets/papillon_board.png` 作为仿真背景。
- 首页新增“蝴蝶仿真”区域，在板图上叠加 24 个 WS2812 状态点。
- 追加透明背景的实物 WS2812C-2020 灯珠图标 `wechat_miniprogram/miniprogram/assets/ws2812c_2020_led.png`。
- 首页新增“调色盘”区域，用 HSV 三个滑条选择颜色，并通过 `05 RR GG BB` 命令发送。
- 仿真状态复用现有 BLE 状态包：模式、亮度、A/B 当前 LED 编号。
- 点位链路参考 `Hardware/PCB/papillonv100.htm` 和贴片坐标文件：
  - A 侧 GPIO3 链路从 U2 开始，共 12 颗。
  - B 侧 GPIO4 链路从 U1 开始，共 12 颗。
- 修正坐标偏差：上一版点位按 PCB 坐标推算时 Y 方向与背景图显示方向不一致，导致点落到翅膀图案上；本版按 `TOP.art` Gerber 外框重新换算 Y 方向。

注意：

- 当前固件状态包不包含每颗 LED 的真实 RGB，因此页面对彩虹、演示、默认灯效采用本地近似仿真。
- 板图点位已按 PCB 位号、Gerber 外框和实物图做第二版对齐，真机预览时可根据视觉效果继续微调百分比坐标。

## 2026-08-21 - 小程序 PAPILLON 光翼主题 UI

类型：微信小程序/UI/交互优化  
状态：代码已实现，待微信开发者工具和真机预览确认

目标：

- 在阶段五闭环后继续优化小程序界面。
- 参考 GitHub LED 控制器、Google Material 控件、WeUI 小程序组件、Awwwards/LaudableApps/Mockup 类移动端设计案例。
- 不套用通用模板，形成 PAPILLON 自己的蝴蝶光翼主题。

实现：

- 首页信息架构调整为连接入口、光翼仿真、温湿度、光翼控制、设备状态、校准和日志。
- 首屏突出实物蝴蝶板仿真和当前模式，减少调试信息对用户视线的干扰。
- 灯效按钮改为数据驱动，并使用栖息、收翼、展翼、巡游、流彩、飞舞命名。
- 快捷色板改为 PAPILLON 主题色：珊瑚、蜜桃、薄荷、湖蓝、紫藤、月白。
- 视觉风格调整为珍珠白底、细边框、浅阴影、左翼珊瑚、右翼薄荷和深色板载舞台。
- 保留 BLE 协议和已验证功能，不改固件。
- 新增设计系统文档 `AI/Design/PapillonMiniProgramUIDesignSystem.md`，把“电子蝴蝶、光翼、精致硬件、温柔科技”的作品灵魂固定为后续 UI 迭代依据。

验证：

- 已执行小程序首页 JS 语法检查。
- 当前环境无法直接运行微信开发者工具预览，需要真机预览继续检查视觉对齐、文字长度和触控体验。

## 2026-08-21 - 固件 BLE 手机调试闭环第一版

类型：固件/BLE/手机调试准备  
状态：代码已实现，构建待本机正常权限验证

目标：

- 蝴蝶板广播为 `PAPILLON` BLE 外设。
- 手机连接后订阅 `STATUS_NOTIFY`，接收温湿度和灯效状态。
- 手机向 `COMMAND_WRITE` 写入短 HEX 命令，控制全灭、全亮、逐颗扫描、彩虹、颜色和亮度。

实现：

- 新增 `papillon/main/papillon_ble.h` 和 `papillon/main/papillon_ble.c`。
- `papillon/main/app_main.c` 从自动 NeoPixel 测试改为 BLE 命令驱动主循环。
- 保留已验证基础：双路 WS2812、G-R-B 色序、RMT mem symbols 48、HDC1080、蓝色 LED 心跳和 WS2812 亮度限制。
- 新增调试说明 `papillon/docs/ble_phone_debug.md`。

验证情况：

- 已做源码级检查和 ESP-IDF NimBLE API 对照。
- 在当前 Codex 沙箱中执行 `idf.py build` 时，CMake 组件管理器调用 psutil 读取 macOS 进程列表失败：
  `PermissionError: [Errno 1] Operation not permitted (originated from sysctl() malloc 1/3)`。
- 尝试申请正常构建权限被外层自动审批阻止，因此本轮未能在 Codex 内完成真实编译。

后续动作：

- 在本机终端正常权限下执行 `source ~/.espressif/v5.5.3/esp-idf/export.sh` 和 `idf.py build`。
- 若构建通过，烧录后按 `papillon/docs/ble_phone_debug.md` 进行手机 BLE 调试。
- 若构建报 C 代码错误，优先修正 `papillon_ble.c` 中 NimBLE API 兼容问题。

## 2026-08-21 - 第二阶段温湿度收敛滤波

类型：固件/传感器数据处理/状态机完善  
状态：代码已实现，待真实硬件复测

现象：

- 第一阶段 BLE 闭环验证 OK。
- 温湿度数据在串口和手机端存在较大跳变，需要先对显示和上报数据做收敛。

实现：

- 保留 HDC1080 原始驱动不改。
- 在 `app_main.c` 上层读取路径中加入 3 次采样、物理范围检查、中值滤波、Kalman 滤波和单轮最大变化限制。
- BLE 状态包和 `status` 串口日志使用滤波后的温湿度。
- 串口 HDC1080 采样日志同时打印 raw 和 filtered，方便现场对比。
- 新增 BLE 命令 `0x08`，进入 DEMO 灯效模式。
- 新增默认状态 `DEFAULT`，上电默认进入柔和呼吸灯；新增 BLE 命令 `0x09`，从任意灯效恢复默认状态。

后续验证：

- 上板观察 1-2 分钟 raw 与 filtered 的差异。
- 若 filtered 仍抖动，可降低 Kalman 的 `Q` 或增大 `R`。
- 若 filtered 响应太慢，可增大 Kalman 的 `Q` 或减小 `R`。

## 2026-08-21 - 温湿度实际值偏差校准

类型：固件/传感器校准  
状态：代码已实现，待真实仪表对比

现象：

- 温湿度数据与实际温湿度相差太大。
- 该问题属于系统性偏差或现场校准问题，不能只靠 Kalman 滤波解决。

实现：

- 保留 raw 和 filtered。
- 新增 calibrated，用于 BLE 状态包和手机显示。
- 新增温度偏移 `s_temperature_offset_x100` 和湿度偏移 `s_humidity_offset_x100`。
- 新增 BLE 命令：
  - `0A LL HH` 设置温度偏移，int16 little-endian，单位 0.01 C。
  - `0B LL HH` 设置湿度偏移，int16 little-endian，单位 0.01 %RH。
- 串口同时打印 raw、filtered、calibrated 和 offsets。

后续动作：

- 用可靠温湿度计记录实际值。
- 按 `实际值 - calibrated` 计算偏移，通过 BLE 写入。
- 偏移稳定后，再实现 NVS 保存校准参数。

## 2026-07-13 - 原理图和 BOM 更新后审查

类型：原理图/BOM/网表审查  
状态：发现阻塞问题，待修正

观察：

- 原理图已切换到裸 ESP32-C3FH4/FH4X 方向，并加入 USB-C、LDO、HDC1080、RF 天线、40 MHz 时钟、BOOT/RESET 和 UART 排针。
- HDC1080 已在网表中，GPIO7/GPIO8 与固件定义一致。
- Excel BOM 与 Allegro packager 网表存在大面积位号不一致。
- USB-C CC1 被接到 `USB_D+`，且 D+ 被 5.1 k 下拉。
- Type-C `GND_A` 未并到系统 GND。
- 多个无关引脚共用 `NC` 网络。
- `VDD_SPI` 是单点网络。
- Y1 的 VDC/OUTPUT/ENABLE 与 XTAL_P/XTAL_N/GND 连接高风险。

结论：本轮不能直接进入 PCB 定稿或打样，应先按 `AI/Review/SchematicBOMReview-2026-07-13.md` 修正。

## 2026-07-13 12:00 - 原理图 PDF 和网表复查

类型：原理图/PDF/网表复查  
状态：部分问题已闭环，仍有打样前阻塞项

已确认修正：

- USB-C CC1 已从 USB_D+ 分离，并通过 R3 5.1 k 到 GND。
- CC2 通过 R4 5.1 k 到 GND。
- USB_D+ 只连接 ESP32-C3 GPIO19 和 J1 DP1/DP2。
- USB_D- 只连接 ESP32-C3 GPIO18 和 J1 DN1/DN2。
- J1 GND_A/GND_B 已并入系统 GND。

仍需修正：

- Excel BOM 与 Allegro 网表位号不一致。
- 共享 `NC` 网络仍有 20 个节点。
- `VDD_SPI` 仍是单点网络。
- Y1 标注为无源晶振，但 symbol pin name 仍像有源 oscillator，需确认 footprint pin mapping。
- 原理图 PDF 标题栏仍是占位内容。

详细报告：`AI/Review/SchematicBOMReview-2026-07-13-1200.md`。

## 2026-07-13 12:30 - 命名规范和一致性复查

类型：工程命名/文档一致性审查  
状态：已记录，待后续迁移或原理图修正

观察：

- 当前实际硬件目录为 `Hardware/`，部分文档仍写作 `hardware/`。
- `Hardware/Mechaniacl/` 拼写错误，应在后续目录整理时更正为 `Hardware/Mechanical/`。
- 网表中 EN/RESET 网络名为 `EN_REST`，容易被误解为 “rest”，建议改为 `EN_RESET` 或 `CHIP_EN`。
- OrCAD 工程中仍能看到部分旧绝对库路径 `C:\MAC\HOME\DOCUMENTS\PAPILLON\SCH\...`，与当前 `PAPILLON_PROJECT\HARDWARE\SCH` 路径不一致。
- Excel BOM 与 Allegro 网表位号、ESP32 型号、Y1 型号仍未统一。

结论：命名问题暂不直接移动文件修正，避免破坏 EDA/ESP-IDF 引用；先按 `AI/Review/NamingConsistencyReview-2026-07-13.md` 建立待办，后续在备份和版本冻结后统一迁移。
