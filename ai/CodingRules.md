# Coding Rules

本文件记录 PAPILLON 固件协作规则。

## 1. 基本原则

- 遵循现有 ESP-IDF C 代码风格。
- 硬件引脚和数量集中在 `main/board_config.h`。
- 用户可调参数优先放在 `main/Kconfig.projbuild`。
- 外设驱动保持小而清晰，不把业务灯效逻辑塞进底层驱动。
- 任何会影响硬件行为的修改，都要同步更新 `papillon_wing/docs/PROJECT.md` 和 `ai/DesignDecision.md`。

## 2. 模块边界

- `app_main.c`：系统调度和灯效策略。
- `butterfly_leds.c`：WS2812 输出，不关心具体产品模式。
- `blue_leds.c`：蓝色 LED 指示逻辑。
- `hdc1080.c`：HDC1080 I2C 细节，不决定告警颜色。
- `wifi_service.c`：配网和连接状态。
- `time_service.c`：SNTP 和本地时间。

## 3. 错误处理

- 初始化失败会影响核心功能时使用 `ESP_ERROR_CHECK`。
- 可选外设失败时记录 warning，并允许主功能继续运行。
- 传感器读数失败不能阻塞灯效刷新。
- Wi-Fi/SNTP 不可用时，普通灯效应继续运行。

## 4. 硬件相关规则

- 修改 GPIO 后必须同步更新：
  - `papillon_wing/main/board_config.h`
  - `papillon_wing/README.md`
  - `papillon_wing/docs/PROJECT.md`
  - `papillon_wing/docs/Architecture.md`
  - `ai/DesignDecision.md`
- 修改 WS2812 数量后必须检查数组大小、RMT 内存、刷新时间和电流预算。
- 修改 LED 有效电平后必须检查 `PAPILLON_BLUE_LED_ACTIVE_HIGH`。
- GPIO8 用作 I2C SCL 时要记住它是 ESP32-C3 strapping 引脚。

## 5. 测试建议

每次固件改动至少按影响范围选择验证：

- `idf.py build`
- 上电自检：Group A 红色、Group B 绿色。
- 蓝色 LED 1 Hz 闪烁和整分钟快闪。
- BLE 配网流程。
- Wi-Fi 断开重连。
- SNTP 时间同步。
- HDC1080 读数或缺失容错。
- 高温/高湿阈值灯效。
