# T19：NATURE / RHYTHM 渲染节奏与临时诊断清理（2026-10-06）

## 决策与理由

- NATURE 的每帧仅使能 264×264 透明 motes 容器无效化；36 个圆点的绘制本身约 1.6 ms，整帧约 70 ms 的主要成本来自 LVGL 软件渲染。把 NATURE 定时器从 50 ms 调整为 100 ms，减少无效帧请求，保留原有动画时长与对象更新逻辑。
- RHYTHM 的定时器从 40 ms 调整为 80 ms，减少高成本变换绘制的重复请求；其余视觉与动画参数不变。
- 已取得性能证据后，移除 LCD 上的临时 LVGL flush / handler / loop timing 诊断计数与周期日志；flush-ready 回调本身保留，以正常完成 LVGL 刷新。转场实现和对应宿主测试保留。
- 页面转场最初改成“旧页保持不透明 + 新页淡入”后，真机仍观察到内容叠影；问题与具体页面无关，MUSIC 也会复现。经用户确认修订手册 §10.9 T6：转场期间两页始终不透明，仅做缩放（离场 1.0→0.96、入场 1.04→1.0），避免两页画面 alpha 混合。反向时仍只倒放进度与缩放。
- LVGL task 栈由 6 KiB 增至 10 KiB，依据 MUSIC 绘制路径实测余量仅 540 B，避免较深的绘制调用链耗尽栈。
- `NEST_LCD_FLUSH_PROFILE` 及独立翻页 rig 未出现在当前工作树，无需额外删除。

## 修改文件

- `main/nest_world_nature.c`：NATURE tick 50 → 100 ms，并使模块时序注释一致。
- `main/nest_world_rhythm.c`：RHYTHM tick 40 → 80 ms，并使模块时序注释一致。
- `main/nest_lcd.c`：LVGL task 栈 6 → 10 KiB；移除临时 flush / timing 诊断计数与日志，保留正常 flush-ready 行为及显示初始化。
- `main/nest_transition.c/.h`、`main/nest_ui.c`、`scripts/test_nest_transition.c`：两参与页面全程保持不透明；保留缩放与 rewind 连续性，新增蒙影回归断言。
- `docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md`：按用户确认更新 §10.9 T3/T6 转场契约。
- `docs/PLAN/T19_nature_render_cadence_2026-10-06.md`：记录决策和验证。

## 验证与待办

- 验证：NATURE / RHYTHM 渲染节奏与 probe 清理版本的宿主测试全部 14 套通过、固件构建成功并烧录 hash verified；**该烧录早于本次蒙影修复**。
- 验证：转场修复后 `bash scripts/run_host_tests.sh` 全部 14 套通过（transition 120 checks）；`bash scripts/build_v6_0_2.sh` 构建成功，固件 `papillon_nest.bin` 为 0x346fb0 bytes。
- 验证：`PORT=/dev/cu.usbmodem3101 bash scripts/flash_v6_0_2.sh` 成功，应用镜像 hash verified，烧录器 RTS 硬复位完成。
- 验证：代码差异通过 `git diff --check`；临时 LVGL timing/flush 诊断标识已从 `main/nest_lcd.c` 清除。
- 待办：在真机确认 NATURE / RHYTHM 动画观感、BLE 调度改善及实际帧率；本变更不代替真机验收。
