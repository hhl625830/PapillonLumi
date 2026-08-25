# TODO

## 当前优先级

- [x] 确认当前原理图主线已从 `esp32c3-mini` 模块推进到裸 ESP32-C3 方案。
- [ ] 定义裸 ESP32-C3 方案的硬件版本号，例如 `HW-A0` / `V0.1` / `V0.2`。
- [x] 确认 HDC1080 已进入当前原理图网表；PCB 实际装配仍需结合 PCB/坐标文件确认。
- [ ] 导出正式 PDF 原理图，归档到硬件文档。
- [ ] 导出正式 BOM，建议 CSV/XLSX + Markdown 两份。
- [ ] 导出 ERC 结果并记录未解决告警。
- [ ] 导出 PCB DRC 结果并记录线宽、间距、过孔、FPC 工艺约束。
- [ ] 导出 Gerber、钻孔、贴片坐标、装配图，并归档为一次制造包。
- [ ] 实测 24 颗 WS2812 在不同亮度下的 5 V 电流和压降。
- [ ] 实测蓝色 LED 逻辑是否与 `CONFIG_PAPILLON_BLUE_LED_ACTIVE_HIGH` 一致。
- [ ] 在真实硬件上验证 BLE 配网、SNTP、灯效、温湿度采样和异常告警。
- [ ] 在 ESP32-S3-Touch-LCD-1.85 上实机验证蝶巢 V0.4 三页 UI：开机蝴蝶动画、表盘温湿页、九行星灯效页、颜色页快捷色点、亮度环拖动和释放下发。
- [ ] 蝴蝶端烧录 V0.4 后实机验证 `0E-16` 九行星灯效命令、模式 `6-14` 状态回显和小程序仿真一致性。
- [ ] 后续单独设计蝶巢完整小程序功能迁移：HSV 色盘、温湿度偏移校准、多蝴蝶批量/单独控制和当前设备锁定 UI。

## 文档维护

- [x] 建立 PAPILLON 后续开发工作流文档，明确调研、方案、实现、验证和归档节奏。
- [ ] 为每次硬件修改补充 `AI/DesignDecision.md`。
- [ ] 为每次调试补充 `AI/DebugHistory.md`。
- [ ] 将确认过的问题沉淀到 `LESSONS.md`。
- [ ] 每次功能变化同步更新 `CHANGELOG.md`。
- [ ] 建立 `Archive/`，按硬件/固件版本保存可复现快照。

## 后续模板化

- [ ] 把 `AI/` 目录抽象成 Project 002 可复制模板。
- [ ] 形成统一命名规则：`ProjectID_ProductName_HardwareVersion_FirmwareVersion`。
- [ ] 定义硬件版本从原型、打样、量产前到冻结版的状态流转。

## 原理图/BOM 审查后新增任务

- [x] 修正 USB-C CC1：CC1/CC2 各自通过 5.1 k Rd 到 GND，不能接到 USB_D+。
- [x] 将 USB-C `GND_A` 并入系统 GND，明确 shield 处理方式。
- [ ] 删除共享 `NC` 网络，改用 no-connect marker 或独立网络名。
- [ ] 按 Espressif 参考设计确认并修正 `VDD_SPI`。
- [ ] 确认 Y1 是无源晶体还是有源 oscillator，并修正符号和 pin mapping。
- [ ] 统一 Capture BOM、Excel BOM、Allegro packager 网表和 PCB 丝印位号。
- [ ] 统一 ESP32 型号命名：BOM 中 `ESP32-C3FH4X` 与网表中 `ESP32-C3FH4` 需要确认。
- [ ] 确认 `PESD5V0F1BL` 用途：3.3 V rail TVS 还是 USB ESD。
- [ ] 补齐原理图 PDF 标题栏：Title、Document Number、Revision。

## 命名一致性审查后新增任务

- [x] 统一当前项目入口文档中的路径大小写：以实际目录 `Hardware/`、`Documents/`、`AI/`、`papillon/` 为准。
- [ ] 后续目录迁移时将 `Hardware/Mechaniacl/` 更名为 `Hardware/Mechanical/`，并同步所有引用。
- [ ] 将原理图网络名 `EN_REST` 统一为 `EN_RESET` 或 `CHIP_EN`，避免把 reset 拼成 rest。
- [x] 统一当前项目入口文档和审查清单中的电源网络写法：当前网表使用 `5V0`、`VDD_3V3`、`VBUS`、`GND`。
- [ ] 清理 OrCAD 工程中旧绝对库路径，例如 `C:\MAC\HOME\DOCUMENTS\PAPILLON\SCH\...`，统一到当前项目路径或相对路径。
- [ ] 制造包归档前清理 `.DS_Store`、临时预览图和非必要日志，避免进入正式发布包。
