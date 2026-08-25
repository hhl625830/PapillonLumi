# Papillon Nest V0 Prototype Plan

日期：2026-08-25

## 目标

V0 先验证蝶巢可以作为 BLE Central 识别和控制电子蝴蝶：

1. 扫描 `PAPILLON-xxxxxx`。
2. 使用 BLE address / MAC 后缀区分多只蝴蝶。
3. 建立设备表，默认最多 3 只。
4. 最多连接 3 只蝴蝶，但一次只发起一个连接流程。
5. 发现 Papillon GATT service。
6. 订阅状态通知。
7. 解码温湿度、灯效、亮度和告警 flags。
8. 通过 LVGL 9 圆屏主状态页显示当前蝴蝶和温湿度状态。

## 当前原型边界

本阶段已经进入 LVGL 主状态页，但串口日志仍是 BLE 问题的第一验证入口：

- 是否能发现蝴蝶。
- 是否能连接。
- 是否能发现服务和特征。
- 是否能收到状态包。
- 是否能保持选中设备不跳变。
- 是否能在第一只连接后继续扫描和连接下一只。
- 圆屏是否固定显示当前设备，且 MAC 后缀完整可见。
- 温度是否固定在左侧、湿度是否固定在右侧。

触摸手势、RTC 时钟页和更复杂设置页暂不进入 V0，避免显示驱动、触摸驱动和 BLE 多连接问题混在一起调试。

## 协议

沿用蝴蝶固件当前 BLE 协议：

```text
Device name:  PAPILLON-xxxxxx
Service:      9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001
Status notify 9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001
Command write 9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001
Status v3 len 15 bytes
```

## 后续扩展

V0.5 加入：

- PCF85063 RTC。
- SNTP / 手机时间校准。
- 时钟待机页。
- 空闲返回时钟页。

V1 加入：

- ESP-NOW 群控同步。
- BLE 继续负责配置、绑定和状态读取。
- ESP-NOW 只负责低延迟多设备场景命令。
