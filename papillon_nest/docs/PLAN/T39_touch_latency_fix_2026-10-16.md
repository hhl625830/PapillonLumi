# T39 触摸迟缓 / 不响应 根因与修复

日期：2026-10-16
作者：固件通（Agent 模式）
状态：已修复，构建通过（bin 0x2d3300 = 2,962,176 B），宿主测试 20/0，待上板目视确认

## 1. 现象

用户报告：触摸「迟缓严重、不响应」。具体表现为手指拖动/按住时屏幕卡顿、后续点击无可见反馈。

## 2. 链路梳理（触摸如何到达屏幕）

1. **采样**：`app_main.c:940` 主循环（`NEST_MAIN_LOOP_PERIOD_MS=5`，`app_main.c:76`）每趟调 `nest_touch_poll()`（`app_main.c:942`）→ I2C 读 CST816（`nest_touch.c`，独立 I2C_NUM_1）→ 有事件则 `post_touch_event()` 入 `s_touch_queue`（`app_main.c:955`，队列长 `NEST_TOUCH_QUEUE_LEN=8`，`app_main.c:95`）。
2. **分发**：LVGL 任务（`nest_lcd.c:489 lvgl_task`）每趟跑 `lv_timer_handler()`；其中挂了一个 10 ms 触摸分发定时器 `touch_dispatch_timer_cb`（`app_main.c:880`，`NEST_TOUCH_DISPATCH_PERIOD_MS=10`，`app_main.c:96`）。它从队列排空事件并 `handle_touch_event()`。
3. **渲染**：LVGL 自带显示刷新定时器在 `lv_timer_handler()` 内按脏区刷新。

## 3. 根因（致命）

`touch_dispatch_timer_cb`（`app_main.c:682`）在每次「有事件」时调用 **`lv_refr_now(NULL)`** 强制**整屏同步重绘**：

- `lv_refr_now()` 在 LVGL 9.2.2（`core/lv_refr.c:83`）是**同步全屏 flush**，且调用它时处于 `lv_timer_handler()` **内部**——属于 LVGL 不支持的重入用法，会破坏内部渲染状态机。
- 手指按下/拖动时，CST816 的 MOVE 样本每 `~8 ms`（`NEST_TOUCH_ACTIVE_POLL_PERIOD_MS=8`，`nest_touch.c:33`）产生一个，分发定时器每 `10 ms` 排空一次 → 该重绘被触发**约 100 次/秒**。
- 本屏 PARTIAL 渲染 + 20 行缓冲（`NEST_LVGL_DRAW_BUF_LINES=20`，`nest_lcd.c:74`）→ 整屏 = 18 次全宽 SPI 传输/次。100 次/秒的整屏重绘直接打满 SPI 总线，并把 LVGL 任务**钉死在 flush 里**，无法继续处理后续触摸事件与定时器。

→ 直观表现即「拖动时卡顿 + 后续触摸无响应」，与用户报告完全一致。

## 4. 修复（`app_main.c:682` touch_dispatch_timer_cb）

删除 `if (handled) { lv_refr_now(NULL); }` 整段。理由：

- `handle_touch_event()` 通过 LVGL 正常 retain-mode API 设置对象属性，自动标记脏区。
- LVGL 自身的显示刷新定时器会在**下一个 `lv_timer_handler()` 周期**（≤ 一个 dispatch 周期，≤10 ms）渲染脏区——延迟不可感知，且多个脏标记被合并为单次重绘。
- 移除后杜绝了 100 次/秒的同步整屏重绘风暴，LVGL 任务不再被 flush 钉死，触摸得以连续处理。

## 5. 验证

- `idf.py build` 0 错误；bin `0x2d3300`（2,962,176 B，较上一版 +456 B，仅注释变动）。
- 宿主测试 **20 suites / 0 failed**（触摸分发为 LVGL 耦合，无法宿主测，需上板）。
- 全代码库排查：`lv_refr_now` 仅剩 `nest_ui.c:1703` 一处，属启动时**一次性**调用（紧跟 `vTaskDelay(60)` 让 boot 画面立即出现），不在循环/定时器中，安全保留。

## 6. 待上板目视确认（H 类判据）

- 拖动/滑动换页：60fps 级跟手，不再卡顿。
- 连续点击/长按：每次都有可见反馈，无「点了没反应」。
- 静置态：无触摸时 LVGL 任务空闲率应明显回升（之前被重绘风暴占满）。

## 7. 残留风险（已知，未改）

- `nest_touch_poll` 的 I2C 读超时为 `NEST_TOUCH_I2C_TIMEOUT_MS=20 ms`（`nest_touch.c:34`）。若 CST816 偶发不应答，单次 poll 最多阻塞 20 ms，会拉长主循环周期、降低采样率；但事件不丢、非 storm 成因。如需进一步压榨延迟，可将超时降至 5 ms 并加「连续失败快速跳过」分支，但属优化项，本次不动。

## 8. 追加：CST816 I2C 超时压缩 + 连续失败退避（T39 优化项已落地）

日期：2026-10-16（同版）
状态：已落地，`nest_touch.c` 构建通过（bin 0x2d3320 = 2,962,208 B），宿主测试 20/0，待上板目视确认。

### 8.1 改动

1. **I2C 读超时 20 ms → 5 ms**（`nest_touch.c:34` `NEST_TOUCH_I2C_TIMEOUT_MS`）。400 kHz 下 5 字节读 ≈ 135 µs，5 ms ≈ **37× 余量**，只在真卡死时触发；用于 `touch_read_reg` / `touch_write_reg` 的全部 I2C 事务（`nest_touch.c:80/86`）。
2. **连续失败退避**（`nest_touch.c:271` `nest_touch_poll`）：新增 `s_consec_fail` 计数器。
   - 读失败 → `s_consec_fail++`，下一个轮询间隙从 `ACTIVE_POLL_PERIOD_MS=8` 拉长到 `NEST_TOUCH_FAIL_BACKOFF_MS=50`，避免「哑/死设备」每个 8 ms 活跃轮询都阻塞 I2C。
   - 读成功 → `s_consec_fail=0`，恢复 8 ms 活跃轮询。
   - 日志增强：`consec=%u` 标注连续失败次数，便于上板诊断。

### 8.2 收益定位

- 最坏情况（CST816 持续不应答）：旧方案每 8 ms 轮询阻塞 20 ms（I2C 占用 ≈ 20/8 = 250%，即主循环被钉死）；新方案每 50 ms 轮询阻塞 5 ms（I2C 占用 ≈ 5/50 = 10%），主循环得以喘息。
- 正常情况（设备应答）：超时从 20 ms 降到 5 ms，偶发单次 NACK 的阻塞代价降低 4×，采样抖动更小。
- 与 §4 的 `lv_refr_now` 风暴修复是**两道独立防线**：前者压「渲染风暴」，本项压「I2C 阻塞」，共同保障主循环不被饿死。

### 8.3 风险

- 5 ms 超时对 400 kHz 专用触摸总线（I2C_NUM_1，与共享总线和 IMU 总线分离）极宽松；若将来把触摸挪到共享总线或降速到 100 kHz，需重新评估。
- 退避期间（设备哑掉时）释放/滑动事件最多延迟 50 ms 检出，属降级态可接受代价。
