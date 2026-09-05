# 第一页表盘方案

## 参考

- 视频：`Smart Watch demo on NXP MIMXRT595-EVK | LVGL`
- 开源实现：`nxp-zephyr/apps_zephyr` 里的 `UI_SW/ui_Watch_Face.c`
- 公开截图显示的关键信息：analog watch face, battery, date/weekday, weather, step count, message alerts

## 定位

第一页是纯黑底的极简表盘页。
它先给出时间，再用圆盘刻度、时针、分针、秒针构成完整的 watch face。

## 页面结构

1. 中心主视觉：大号模拟表盘，保留三针动画。
2. 顶部信息：数字时间。
3. 外圈信息：圆形刻度盘。
4. 背景：纯黑，不加额外装饰。
5. 其余信息：先不放温湿度、设备名、告警点。

## 视频元素映射

| 视频里的元素 | Papillon Nest 映射 |
| --- | --- |
| Battery arc | 不使用 |
| Date / weekday | 暂不显示 |
| Weather icon | 不使用 |
| Step count | 不使用 |
| Message icon | 不使用 |

## 推荐布局

```text
        [ analog clock ]
        [   center     ]
```

## 视觉原则

- 纯黑底，低噪声，靠刻度和针表达层次。
- 中心区域留白，不塞多余文案。
- 数字时间只保留在表盘上方或后续再加。
- 只保留轻量动效，避免喧宾夺主。

## 数据来源

- 时间：`nest_time` + `nest_rtc`
- 页面渲染：`nest_ui`
- 网络校时：`main/wifi_config.h` / `main/wifi_config_local.h`

## 实施建议

- 继续复用现有 `lv_scale` 刻度和原生 LVGL 针。
- 首页只负责展示时间，不接管 BLE 业务逻辑。
- 如果要加新的状态字段，先确认是否仍然符合“纯表盘”目标。
