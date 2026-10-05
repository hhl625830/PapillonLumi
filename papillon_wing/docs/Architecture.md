# Architecture

本文件描述 PAPILLON 的硬件和固件架构，作为 AI 后续接手项目的首要技术入口。

## 1. 系统视图

```text
USB/5V power
    |
    +-- ESP32-C3FH4/FH4X controller
    |     |-- GPIO3 -> 330R -> WS2812 Group A
    |     |-- GPIO4 -> 330R -> WS2812 Group B
    |     |-- GPIO5 -> 1K -> Blue LED 1
    |     |-- GPIO6 -> 1K -> Blue LED 2
    |     |-- GPIO7/GPIO8 -> HDC1080 I2C
    |     |-- GPIO18/GPIO19 -> USB Serial/JTAG
    |     |-- GPIO20/GPIO21 -> UART header
    |     |-- LNA_IN -> RF matching -> antenna
    |     |-- XTAL_P/XTAL_N -> 40 MHz clock circuit
    |
    +-- 24 x WS2812-2020
    +-- ME6217 3.3 V LDO
    +-- local decoupling capacitors
```

注意：这是综合固件和当前网表得出的系统视图。当前原理图已切换到裸 ESP32-C3 方案，但 USB-C、NC 网络、VDD_SPI、Y1 pin mapping 和 BOM 位号仍需修正。

## 2. 硬件模块

| 模块 | 当前状态 | 说明 |
| --- | --- | --- |
| 主控 | 当前网表为 ESP32-C3FH4，BOM 标注 ESP32-C3FH4X | 需要统一最终型号 |
| RGB 灯 | 24 x WS2812-2020 | 两路各 12 颗，RMT 输出 |
| 蓝色 LED | 2 x APHHS1005LSECKJ3-PF | GPIO5/GPIO6 控制 |
| 温湿度 | HDC1080DMBT 已进入网表 | GPIO7/GPIO8，4.7 k 上拉 |
| 电源 | USB VBUS -> 5V0 -> ME6217 -> VDD_3V3 | VDD_SPI 待确认 |
| 外形 | DXF/SVG/WebP/PDF | 蝴蝶外形和机械资料 |

## 3. 固件模块

```text
app_main.c
├── blue_leds.c
├── butterfly_leds.c
│   └── led_strip_encoder.c
├── hdc1080.c
├── wifi_service.c
└── time_service.c
```

| 模块 | 输入 | 输出 | 职责 |
| --- | --- | --- | --- |
| `app_main.c` | 时间、传感器、系统状态 | 灯效帧 | 主状态机和调度 |
| `butterfly_leds.c` | 两组 RGB 数组 | RMT 波形 | WS2812 驱动和亮度缩放 |
| `blue_leds.c` | 时间有效性、本地时间 | GPIO 电平 | 蓝色 LED 状态提示 |
| `hdc1080.c` | I2C 总线 | 温湿度样本 | 传感器读写 |
| `wifi_service.c` | BLE 配网或 NVS 凭据 | Wi-Fi 连接状态 | 网络连接 |
| `time_service.c` | Wi-Fi 网络 | 本地时间 | SNTP 时间同步 |

## 4. 运行时流程

1. 初始化 NVS。
2. 初始化蓝色 LED 和 WS2812。
3. 初始化 HDC1080；失败不阻塞主功能。
4. 执行 WS2812 红/绿上电自检。
5. 启动 Wi-Fi；未配网则进入 BLE 配网。
6. Wi-Fi 成功后启动 SNTP。
7. 主循环每 50 ms tick：
   - 检查 Wi-Fi 和时间状态。
   - 每 2 秒读取温湿度。
   - 更新蓝色 LED。
   - 每 120 ms 渲染并刷新 WS2812。

## 5. 灯效优先级

从高到低：

1. 温度告警：温度达到 alert 阈值后红色闪烁。
2. 湿度告警：湿度达到 alert 阈值后蓝色闪烁。
3. 温度预警：粉色向红色渐变。
4. 湿度预警：浅蓝向深蓝渐变。
5. 整点效果：整点色彩或 12/3/6/9 点彩虹效果。
6. 普通随机灯效。

## 6. 配置入口

| 配置 | 默认值 | 说明 |
| --- | --- | --- |
| `PAPILLON_BLE_PROV_SERVICE_PREFIX` | `PAPILLON` | BLE 配网服务名前缀 |
| `PAPILLON_BLE_PROV_POP` | `papillon` | BLE 配网 PoP |
| `PAPILLON_NTP_SERVER` | `ntp.aliyun.com` | SNTP 服务器 |
| `PAPILLON_TIMEZONE` | `CST-8` | 中国时区 |
| `PAPILLON_BLUE_LED_ACTIVE_HIGH` | enabled | 蓝色 LED 高电平点亮 |
| `PAPILLON_HDC1080_I2C_FREQ_HZ` | 100000 | I2C 频率 |
| `PAPILLON_TEMPERATURE_WARN_C` | 30 | 温度预警 |
| `PAPILLON_TEMPERATURE_ALERT_C` | 35 | 温度告警 |
| `PAPILLON_HUMIDITY_WARN_PERCENT` | 60 | 湿度预警 |
| `PAPILLON_HUMIDITY_ALERT_PERCENT` | 85 | 湿度告警 |

## 7. Papillon Nest V0 交互中枢

`papillon_nest/` 是独立于蝴蝶固件的 ESP-IDF 6.0.2 工程，目标硬件为
Waveshare ESP32-S3-Touch-LCD-1.85。

当前中枢端模块边界：

| 模块 | 职责 |
| --- | --- |
| `nest_lcd.c` | ST77916 屏幕、背光、LVGL 9 tick/task 和 TCA9554 reset 控制 |
| `nest_touch.c` | CST816 I2C 原始触摸坐标、down/move/up 事件和滑动事件 |
| `nest_ble_central.c` | NimBLE Central 扫描、连接、GATT 发现、状态订阅和命令写入 |
| `nest_device_store.c` | 按 BLE MAC 区分蝴蝶，保存当前设备、连接句柄和最新状态 |
| `nest_papillon_protocol.c` | 复用小程序/蝴蝶固件 BLE 协议的状态解析和命令编码 |
| `nest_ui.c` | LVGL 三页 UI：温湿度页、灯效页、颜色亮度页和开机动画 |
| `app_main.c` | 主循环调度，触摸事件到 BLE 命令的映射 |

当前 V0.4 在小程序已验证的核心灯控基础上，扩展出九行星单字节灯效命令：

- 场景命令：`01` 收翼、`02` 展翼、`03` 巡游、`04` 流彩、`08` 飞舞、`09` 星栖。
- 行星命令：`0E` 水星、`0F` 金星、`10` 地球、`11` 火星、`12` 木星、`13` 土星、`14` 天王星、`15` 海王星、`16` 冥王星。
- 快捷颜色：沿用小程序 6 个快捷色，通过 `05 RR GG BB` 下发。
- 亮度：沿用小程序亮度环角度映射，触摸释放时通过 `06 XX` 下发。
- 状态刷新：通过 `07` 请求当前状态，状态包仍为 v3。

V0.4 UI 采用圆屏三页循环：

- 第 1 页：Apple Watch 风格圆形表盘，显示温度/湿度弧线、指针和数值。
- 第 2 页：九大行星布局，点击任一行星下发对应行星灯效，上下滑循环切换。
- 第 3 页：快捷色和亮度环，点击底部色点，拖动亮度环，释放时下发亮度。
- 开机阶段通过纯 LVGL 对象显示一次蝴蝶飞过动画，不引入额外图片资源。

多蝴蝶仍由 `nest_device_store` 以芯片 MAC 区分；当前交互策略先收敛为单蝴蝶控制，
多设备批量控制和当前设备锁定 UI 后续单独设计。
