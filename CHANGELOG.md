# Changelog

本文件记录 PAPILLON 的版本演进历史。格式尽量保持轻量，但每次工程修改都要留下时间、范围和影响。

## Unreleased

- fix(nest): 修复第 3 页（NATURE 节气世界）粒子场闪烁——LVGL 失效区域溢出导致每帧全屏重绘。
  36 个粒子各自是独立 `lv_obj`，一次 tick 会为「旧位置 + 新位置」各提交一个失效区域，共 72 个，
  而 `LV_INV_BUF_SIZE` 在 `lv_display_private.h` 硬编码为 32；`lv_refr.c` 在缓冲满时放弃粒度、
  直接失效整屏，于是每帧都要重绘并推送 360x360 全屏。实测 `lv_timer_handler()` 70 ms/帧、
  14 fps，一帧的 18 次分块 flush 摊在 70 ms 上，即表现为闪屏。
  改：36 个对象合并为单个自绘对象（`LV_EVENT_DRAW_MAIN` + `lv_draw_rect`），失效区域恒为 1，
  且对象尺寸收窄到粒子实际所在的 300x300 带；背景色改为只随季节（60 s）写入，且仅在颜色真变化时
  才写（无条件 `lv_obj_set_style_*` 即使值未变也会使对象失效，单此一项实测 7 ms/帧）；背景改不透明
  走 `lv_color_fill` 快路径；呼吸改由粒子承载（径向缩放 + 量化到 16 级的透明度）。
  实测：70 ms/帧 → 55 ms，14 fps → 17.4 fps，超时 tick 由 70/70 降到 4/87，flush 18 → 14 块/帧。
- 新增三种 BLE 灯效：海洋水母（深海青紫轻呼吸）、极光漫游（绿青流光）和流星回响（双翼相向彗尾），同步接入 papillon-wing 固件与微信小程序预览，命令为 `0x20`、`0x21`、`0x22`。
- 项目根目录 `papillon_project/` 更名为 `PapillonLumi/`（本地路径，与 GitHub 仓库名一致）。
- 项目总名称统一为 **PapillonLumi**（README / PROJECT 文档同步更新）。
- 电子蝴蝶固件目录 `papillon/` 更名为 `papillon-wing/`，工程名 `project(papillon-wing)`，OTA 构建产物更名为 `papillon-wing.bin`，manifest 产品代号为 `papillon-wing`；脚本、文档和 .gitignore 同步更新。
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
- 控制终端逐屏原型 V1（`AI/Design/PapillonNestScreensV1/prototype.html`）：360x360 圆屏，4 页 + 30s 开机动画 + 侧栏规格 + 环境模拟。开机动画改用贝塞尔弧线飞入 + 路径切线姿态跟随 + 振翅快慢变化（参考蓝蝴蝶 alpha 视频的动作节奏）。
- 九星灯效页重制为太阳系轨道布局：中心发光太阳 + 五条同心圆轨道 + 九大行星按距离分布（带中文标签），点选后底部显示 MODE/名称/描述。
- 新增 `AI/Design/PapillonNestScreensV1/prototype.html`：控制终端逐屏可交互原型 V1。含 30 秒开机动画（白蝶飞入 → 落表盘渐变彩蝶 → 飞出 → 首页滑入，可跳过）、黑底三针表盘首页（左温右湿 + 电量 + 日期）、九星灯效页（mode 6-14 与固件命令对齐）、HSL 色盘页（色环取色 + 亮度）、MP3 双源播放页（SD/在线）；支持左右滑/键盘翻页与侧栏环境模拟。
- 控制终端九星灯效页行星改用真实影像素材（Wikimedia Commons / NASA 公共领域）：水星/金星/地球/火星/木星/天王星/海王星/冥王星居中裁圆并羽化边缘，土星保留完整光环并抠黑底；行星显示尺寸整体放大，选中仍放大并发光。
- 修复控制终端九星页土星选中时的黑底白框：重新用 floodfill 连通区域 + 形态学闭运算处理土星 PNG，彻底去除黑色太空背景；去掉 `.planet-dot` 点击后的 focus outline 与选中白边，仅保留行星色外发光。
- 控制终端开机动画总时长由 30 秒缩短为 18 秒：各阶段按比例压缩（0–7s 飞入 / 7–12s 落定渐变 / 12–14.5s 呼吸刻度 / 14.5–17s 飞出 / 17–18s 黑场淡出），同步更新侧栏描述与 NOTES。
- 控制终端九星灯效页去掉顶部 "九星灯效" 标题，圆屏内太阳系轨道布局更完整呈现。
- 控制终端色盘页改为纯亮度调节：去掉 HSL 色相环，居中大色盘显示当前颜色与 HEX 值；外缘亮度环宽度从 37px 缩为约 25px（约 2/3），拖动外环只调节亮度（0–255），不再改颜色。
- 色盘页外缘亮度环恢复为上一状态 37px 宽（mask 143–180px，标记半径 161，命中区间 138–180），中心色盘缩回 284px、HEX 字号 18px。
- 控制终端色盘页按用户参考图重排为双层圆环：白色圆心显示当前颜色 HEX，内环为色相环（红→黄→绿→青→蓝→紫，命中 58–132px），外环为亮度环（白→灰→黑渐变，命中 140–180px），亮度环上带数值标记；拖动内环改色相、外环调亮度，松手分别发送颜色/亮度命令。
- 色盘页外环彻底只调亮度：`currentHex` 不再把亮度计入颜色值（V 固定为 1），拖动外环时圆心 HEX 不再变暗/变亮，仅亮度数值（0–255）变化。
- 色盘页圆心改为选中颜色实心圆：背景实时显示当前色相颜色，HEX 文字按亮度自动切换黑/白保证可读，下方加「点按同步」提示；点击圆心即把当前颜色发送同步到电子蝴蝶（未连接时 toast 提示）。
- 色盘圆心颜色随亮度联动：拖动外环调亮度时，圆心背景色同步变暗/变亮（HSV 的 V 随亮度走），文字黑/白随圆心明暗自动切换；HEX 文字仍保持纯色值不变。
- 归档控制终端逐屏设计文档 `AI/Design/PapillonNestScreensV1/DESIGN.md`：硬件约束、设计原则与令牌、信息架构、逐屏规格（含九星 mode/BLE 命令映射表与轨道半径）、色盘双层环定稿参数、素材清单与来源、原型使用说明、LVGL 移植注意事项。V1 原型冻结待移植。
- 开机动画蝴蝶替换为用户提供的真实 PNG 素材：`AI/Design/PapillonNestScreensV1/butterfly-white.png` + `butterfly-color.png`，SVG 手绘版移除；彩色图自动抠除白底并羽化边缘，保留 30 秒弧线飞入/落定/渐变/飞出流程。
- 归档通信协议设计文档 `AI/Design/PapillonNestCommV0/DESIGN.md`：确定终端↔蝴蝶控制链路走 ESP-NOW（广播/组播，一控多）、BLE 保留给小程序/配网/OTA；定义通用帧格式（magic/ver/seq/group/device/cmd/CRC8）、复用 BLE 命令 0x01–0x16 并新增 0x40+ 同步与编排命令、时钟同步（<10ms，最小 offset 法）、音乐节拍「未来时间戳 + BPM 自由跑」同步机制、5 种群体编排场景、配对流程、信道锁定与共存约束、P1–P4 实现路线。
- 控制终端首页新增 Wi-Fi 配置（方案 A 屏上软键盘为主，方案 C 小程序 BLE 代配网为辅）：顶栏电量右侧加 Wi-Fi 图标，未联网灰、已联网亮白辉光；点击弹起全屏配置层（SSID 扫描列表 + 信号格/锁标 + 屏上 QWERTY/数字软键盘输密码，0.9s 模拟握手后写入 state.wifi/ssid 并 toast 已连接）；弹层打开屏蔽左右滑与键盘翻页；在线音源未联网时不可用。DESIGN.md §01 与 Wi-Fi 配置小节已同步，原型内 `renderWifi()` 接入初始化。修复 `$` 定义在 WiFi 事件绑定之后导致的 TDZ 崩溃。
- 控制终端固件修复九星页中文不显示：开启 LVGL 压缩字体支持（`CONFIG_LV_USE_FONT_COMPRESSED=y`，行星字体为 RLE 压缩位图）；修复生成素材火星/海王星 C 数组内容互换（mars.c 实为海王星蓝色图、neptune.c 实为火星红色图，两文件对调并逐像素校验全部九星素材）。
- 控制终端固件重做行星点击命中：由"距屏幕中心固定环带 + 角度映射"改为"最近行星中心 + 图标尺寸感知命中半径"，并新增扇形兜底（点击方向在行星角度 ±12°、距离轨道 +100px 内即命中），解决图标边缘和朝行星方向点按 miss 的问题；行星选中反馈加强（放大 +50、未选中透明度 80%）。
- 控制终端固件九星页每颗行星加中文名称标签：标签置于图标旁按圆屏边缘手工调位，使用行星标志色，选中全亮、未选中 60%；字体复用 20px NotoSansSC 子集。
- 控制终端固件修复触摸路径 LVGL 跨线程竞争导致的看门狗重启：所有主任务调用的 `nest_ui_*` 公开 API 统一加 LVGL 锁（`nest_lcd_lock`/`nest_lcd_unlock`），lvgl 任务侧回调保持锁内运行不重复取锁。
- 控制终端固件色盘页按 DESIGN.md §03 双层圆环定稿重做：预生成 360x360 色盘环位图（内环色相 58–132px 锥形渐变、白间隔环 132–143px、外环亮度 143–180px 白→灰→黑渐变，脚本 `scripts/gen_color_palette.py` 生成 `main/assets/color_palette.c`）；圆心 116px 实心色圆实时显示 hsv(色相,0.82,亮度) 并显示纯色 HEX（V 固定 1），文字按亮度自动切换黑/白；色相/亮度游标随拖动实时更新；新增 16px NotoSansSC 子集字体（点按同步/颜色/亮度/已同步/未连接等 17 字 + 数字符号）与顶部 Toast（1.4s 自动消失）；拖动内环改色相、外环调亮度（顶=255 底=0 对称映射），松手分别发送 05/06 命令并 toast 反馈，点圆心同步当前颜色；去掉 5 个预设色与「点按同步」提示文字。

- 控制终端固件修复开机动画"完全不出画面"：真实原因是上电约 3 秒就 abort 重启，18 秒动画根本没机会播完。`nest_ble_central_init()` 是 NimBLE 唯一入口（`nimble_port_init()` + 内部调用 `nest_wifi_prov_ble_register()` 注册配网 GATT 表），却排在 `nest_wifi_init()` 之后。Wi-Fi 一开始握手，内部 DRAM 从 ~117 KB 掉到 ~61 KB、最大连续块只剩 31 KB，BLE 控制器拿不到连续内存 → `BLE_INIT: hci inits failed` → `nimble host init failed` → `nest_ble_central_init()` 返回 ESP_FAIL，而 app_main 用 `ESP_ERROR_CHECK` 包住它，于是整机重启。改动两处：BLE 初始化移到 `nest_wifi_init()` **之前**（堆还是空的时候拿内存，配网依赖 NimBLE 的顺序也顺了）；失败只记 `ESP_LOGE` 继续运行——配网挂掉不该让终端每 3 秒重启一次。
- 控制终端固件回收 28.8 KB 内部 DRAM：`NEST_LVGL_DRAW_BUF_LINES` 40 → 20。根因是 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384` 把 ≤16 KB 的分配强制压在内部 RAM，8 MB PSRAM 完全无法分担（此前 `esp_timer_create` 报 `ESP_ERR_NO_MEM`、BLE HCI 初始化失败都源于此）。实测运行期内部堆从 **819 B / max_blk 384 B** 提升到 **15339 B / max_blk 10752 B**，Wi-Fi 握手后仍剩 23 KB。代价是全屏刷新分块从 9 次变 18 次，实测 `flush_ready` 计数约 700~1109 次/5 秒，帧率无明显损失；动画结束后进入时钟页，只刷脏区域，计数回落到 180 属正常。
- 控制终端固件新增启动期可观测性：`app_main` 内 `log_heap()` 打印 internal / max_blk / dma / spiram / total，覆盖 boot、ui、ble、wifi、espnow、boot_shown、peripherals 各节点，并在主循环每 500 ms 采样一次（崩溃落在上电 3 秒，只有亚秒级采样能看到崩前水位）；`nest_lcd` 的 LVGL 任务新增 `lvgl diag: flush_ready=+N` 周期计数与 `lv_timer_handler blocked` 慢回调告警（`wait_for_flushing()` 卡死会让 LVGL 任务一直持有递归锁，导致后续 `nest_lcd_lock()` 全部失败，表现为"黑屏"）。

- 表盘（第 1 页）补上中心日期：原先 `clock_date` 建好即 `HIDDEN`，屏上完全没有日期；现在 r ≤ 60 居中显示 `10/02 FRI`，1 min 刷新（缓存月/日/星期三个源字段，避免 1 Hz 页面定时器每秒弄脏标签重绘整个表盘）；时间未同步时显示灰色 `--/--`，避免画出 1970-01-01。
- 表盘移除温湿度：`clock_temp` / `clock_humi` 及配色函数 `env_temp_color` / `env_humi_color` / `lerp_color` 一并删除——温湿度取自蝴蝶 BLE 状态包（K-06），Nest 自身没有传感器，属于把蝴蝶读数摆在时钟旁边；同时移除早已隐藏的 `clock_status`（MAC 后缀 / READY / NO BUTTERFLY）和整条 `nest_ui_show_device_snapshot()` 链路（含 `app_main` 3 处调用），表盘状态指示只保留 Wi-Fi 图标。

- 表盘页码指示器从底部文本 `*....` 换成 5 个独立圆点图形（D-22）：底部浅弧排列（r=176、直径 6、间隔 9°、跨度 36°），当前页白色高亮、其余暗灰；短按任一点跳对应页（新增 `NEST_UI_CONTROL_PAGE_DOT`，命中半径 13px 取相邻点间距的一半以避免歧义）。布局取 §2.2 的「底缘」而非 §0.2 的「全圆每 72°」——全圆分布会把点推到屏幕左右两侧与内容打架，且无法一眼读出页码。
- Wi-Fi 图标二态改四态（§2.3）：未配网灰 / 配网中 0.5Hz 呼吸 / 已连接白 / 失败红叹号 1Hz 闪烁、30 s 后自动回落灰。UI 侧用独立枚举 `nest_ui_wifi_state_t`，由 `app_main` 做驱动态→视觉态映射，UI 不依赖 Wi-Fi 驱动的状态机；呼吸与闪烁由一个 100 ms 定时器驱动，仅在需要动画的状态运行。
- 新增屏保态（§2.6/§2.7）：5 分钟无触摸 → 时分秒针 400 ms 淡出并移出渲染树，日期、Wi-Fi 图标、5 个白点保留；任意触摸 0.4 s 淡入唤醒，且唤醒的那一次触摸不往下派发，避免半醒状态下误开配网或跳页。淡出结束才隐藏指针，唤醒时先恢复再淡入。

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
