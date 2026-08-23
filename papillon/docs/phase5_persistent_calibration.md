# PAPILLON Phase 5 Persistent Calibration

日期：2026-08-21  
阶段：阶段五，校准参数持久化 + 小程序交互细化

## 1. 目标

阶段四已经验证：

```text
灯光控制 OK。
温湿度校准 OK。
```

阶段五目标：

```text
1. 温度偏移和湿度偏移保存到 ESP32-C3 NVS。
2. 断电重启后自动恢复校准偏移。
3. 小程序连接后同步设备里已保存的偏移。
4. 小程序提供清零校准和刷新状态入口。
```

阶段五现场结论：

```text
PASS
校准参数持久化测试 OK。
断电保存、重启恢复、小程序同步偏移闭环完成。
```

## 2. 固件实现

NVS namespace：

```text
papillon
```

NVS key：

```text
temp_off
hum_off
```

数据格式：

```text
int16，单位 0.01
温度单位：0.01 C
湿度单位：0.01 %RH
```

启动流程：

```text
1. BLE 初始化时完成 nvs_flash_init。
2. app_main 读取 temp_off / hum_off。
3. 如果没有保存值，默认使用 0。
4. 读取 HDC1080 后，用偏移计算 calibrated 温湿度。
```

写入流程：

```text
0A LL HH 设置温度偏移。
0B LL HH 设置湿度偏移。
收到命令后更新内存值，重新计算 calibrated，并写入 NVS。
```

## 3. 状态包 v2

阶段五将 `STATUS_NOTIFY` 从 v1 的 10 字节升级为 v2 的 14 字节。当前固件继续升级为 v3 的 15 字节，用于追加环境提示灯效状态。

前 10 字节保持兼容：

```text
Byte0    协议版本，当前为 02
Byte1    mode
Byte2    brightness
Byte3    current LED A
Byte4    current LED B
Byte5-6  calibrated temperature x100, int16 LE
Byte7-8  calibrated humidity x100, uint16 LE
Byte9    flags
```

新增字段：

```text
Byte10-11 temperature offset x100, int16 LE
Byte12-13 humidity offset x100, int16 LE
Byte14    v3 env alert flags
```

小程序兼容：

```text
收到 10 字节状态包：按旧协议显示温湿度，但无法从设备同步偏移。
收到 14 字节状态包：显示温湿度，并同步设备已保存偏移。
收到 15 字节状态包：在 v2 基础上同步 2020 灯珠环境提示状态。
```

## 4. 小程序交互

新增/细化：

```text
偏移状态：显示是否已从设备同步。
刷新状态：发送 07 请求当前状态。
清零校准：依次发送 0A 00 00 和 0B 00 00。
```

校准计算：

```text
新偏移 = 设备当前偏移 + 实际值 - 当前页面显示值
```

原因：

```text
固件 0A/0B 写入的是总偏移值，不是追加偏移值。
小程序必须先同步设备当前偏移，再做二次校准。
```

## 5. 验证步骤

### Step 1：烧录阶段五固件

期望串口：

```text
calibration offsets loaded: temperature=...
```

### Step 2：连接小程序

期望：

```text
调试记录出现 14 字节状态包。
偏移状态显示“已从设备同步”。
当前偏移显示设备保存值。
```

### Step 3：写入校准

操作：

```text
输入实际温度，点击校准温度。
输入实际湿度，点击校准湿度。
```

期望串口：

```text
command SET TEMPERATURE OFFSET ...
calibration offsets saved ...
command SET HUMIDITY OFFSET ...
calibration offsets saved ...
```

### Step 4：断电重启验证

操作：

```text
断电。
重新上电。
重新连接小程序。
点击刷新状态。
```

期望：

```text
串口 loaded 的偏移值等于断电前保存值。
小程序当前偏移等于断电前保存值。
温湿度显示仍使用 calibrated 值。
```

### Step 5：清零校准

操作：

```text
点击清零校准。
断电重启。
重新连接并刷新状态。
```

期望：

```text
温度偏移为 +0.00 C。
湿度偏移为 +0.00 %RH。
断电后仍保持 0。
```

## 6. 通过标准

```text
小程序能收到 14 字节 v2 状态包。
小程序能显示设备当前偏移。
写入校准后，固件保存到 NVS。
断电重启后，固件自动恢复偏移。
清零校准后，NVS 中偏移恢复为 0。
```

验证结果：

```text
PASS
阶段五测试 OK，可以闭环。
```
