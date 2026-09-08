# 固件优化总览 — 2026-09-08

## 成果（version_code 38→42，4 次编译全通过，零 error/warning）

### 1. 架构重构：拆 app_main.c 上帝文件

| 文件 | 行数 | 说明 |
|---|---|---|
| `app_main.c` | 2305 → 1311（-43%） | 只留状态/命令分发/任务调度/入口/sensor |
| `papillon_effects.c`（新） | 1072 | 12 种渲染 + env_alert 状态机 + 相位 |
| `papillon_effects.h`（新） | 87 | 渲染 API |

跨模块用 extern 过渡（与 `papillon_state.c` 风格一致，行为字节级不变）。`set_env_color_stop` 改 enum 选择器；`print_status` 改用 `env_alert_flags()` 解码。

### 2. 稳健性修复（5 条）

| # | 修复 | 要点 |
|---|---|---|
| 1 | RMT 自愈加 1s cooldown | 防"失败→reset→失败"刷屏死循环 |
| 2 | 命令队列 8→16 | ESP-NOW burst + BLE 突发保险（144 B 成本） |
| 3 | 删死代码 wifi_service.c/h | 不在 SRCS、无引用，纯历史遗留 |
| 4 | persistence_dirty 竞态 | portMUX 临界区 + "save 期间无新写才 clear" |
| 5 | OTA 栈埋点 | ota_task 入口/出口 `uxTaskGetStackHighWaterMark` |

### 3. ESP-NOW 去除（等和 nest 终端一起做）

- CMakeLists 移除 `papillon_espnow.c` 编译；app_main 删 3 处 `#if` 块；sdkconfig.defaults 标 `=n`
- `papillon_espnow.c/h` 保留待恢复；`init_wave_phase` 保留（wave 效果仍可用）
- 验证 `papillon_wifi.c` 自给自足，OTA 不受影响；bin 省 6 KB

## 待办

- **架构**：抽 `papillon_sensor.c/h`（采样+滤波）、`papillon_calibration.c/h`（NVS）；effect 函数指针表消除 switch
- **功耗**：评估（espnow 去除后 wifi 平时不启动；LED 帧率/亮度自适应；闲置深度睡眠）
- **ESP-NOW 恢复**：和 nest 一起时改 3 处（CMakeLists + app_main + sdkconfig）加回

## 构建

ESP-IDF v6.0.2，需 PATH 前置 Python 3.14（`/Library/Frameworks/Python.framework/Versions/3.14/bin`），关沙箱。bin `0x14c890`，flash 33% 空闲。
