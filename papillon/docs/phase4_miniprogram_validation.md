# PAPILLON Phase 4 Mini Program Validation

日期：2026-08-21  
阶段：阶段四，微信小程序真机验证

## 1. 阶段目标

阶段四从通用 BLE 工具验证，进入微信小程序验证。

本阶段先做调试工具，不做正式产品 UI。

验收目标：

- 小程序完成 BLE 扫描、连接、服务发现、notify 订阅和命令写入。
- 页面显示温度、湿度、灯效模式、亮度和当前 LED 编号。
- 手机一键切换灯效。
- 手机调整亮度。
- 手机按实测值写入温湿度校准偏移。

## 2. 小程序目录

```text
/Users/huhonglin/Documents/papillon_project/wechat_miniprogram
```

主要页面：

```text
miniprogram/pages/index/index.wxml
miniprogram/pages/index/index.wxss
miniprogram/pages/index/index.js
```

## 3. 固件协议

本阶段沿用阶段三固件 BLE 协议。

```text
设备名：PAPILLON
Service：9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001
STATUS_NOTIFY：9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001
COMMAND_WRITE：9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001
```

阶段四验证时状态包为 10 字节。阶段五开始升级为 14 字节，前 10 字节保持兼容，后 4 字节追加当前校准偏移。

```text
Byte0    version
Byte1    mode
Byte2    brightness
Byte3    current LED A
Byte4    current LED B
Byte5-6  calibrated temperature x100, int16 LE
Byte7-8  calibrated humidity x100, uint16 LE
Byte9    flags
Byte10-11 temperature offset x100, int16 LE
Byte12-13 humidity offset x100, int16 LE
```

## 4. 命令映射

小程序按钮对应固件命令：

```text
默认      09
全灭      01
白光      02
逐颗      03
彩虹      04
演示      08
颜色      05 RR GG BB
亮度      06 XX
请求状态  07
温度校准  0A LL HH
湿度校准  0B LL HH
```

## 5. 校准逻辑

页面显示的是固件 calibrated 温湿度。

第一次校准：

```text
新偏移 = 实际值 - 当前页面显示值
```

重复校准：

```text
新偏移 = 已有偏移 + 实际值 - 当前页面显示值
```

原因：

```text
固件 0A/0B 命令写入的是总偏移值，不是追加偏移值。
```

## 6. 现场验证记录

阶段四现场结论：

```text
PASS
灯光控制 OK。
温湿度校准 OK。
小程序 BLE 控制和状态显示闭环已验证。
```

### Step 1：导入小程序

结果：

```text
PASS
```

现象：

```text

```

### Step 2：真机扫描

结果：

```text
PASS
```

现象：

```text

```

### Step 3：连接和 notify

结果：

```text
PASS
```

页面状态：

```text

```

串口日志：

```text

```

### Step 4：状态包解析

结果：

```text
PASS
```

页面温度：

```text

```

页面湿度：

```text

```

状态 HEX：

```text

```

### Step 5：灯效命令

结果：

```text
PASS
```

失败按钮：

```text
无
```

现象：

```text
灯光控制 OK。
```

### Step 6：亮度命令

结果：

```text
PASS
```

现象：

```text

```

### Step 7：温湿度校准

结果：

```text
PASS
```

实测温度：

```text

```

校准前页面温度：

```text

```

校准后页面温度：

```text

```

实测湿度：

```text

```

校准前页面湿度：

```text

```

校准后页面湿度：

```text

```

现象：

```text
温湿度校准 OK。
小程序可成功写入 0A/0B 校准命令。
```

若发送失败，记录小程序调试记录中的失败行：

```text
温度偏移失败：
湿度偏移失败：
错误码：
发送 HEX：
命令通道：
```

同时查看串口：

```text
是否出现 command received: 0x0a
是否出现 command SET TEMPERATURE OFFSET
是否出现 command received: 0x0b
是否出现 command SET HUMIDITY OFFSET
```

## 7. 下一阶段建议

阶段四验证通过后，进入：

```text
阶段五：校准参数持久化 + 小程序交互细化
```

优先事项：

```text
1. 固件把温湿度偏移保存到 NVS。
2. 小程序增加读取当前偏移值的能力。
3. 小程序增加连接失败重试和更清晰的异常提示。
4. 小程序加入正式产品风格界面。
```
