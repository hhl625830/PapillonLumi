# PAPILLON Phase 3 Phone Validation

日期：2026-08-21  
阶段：阶段三，手机 BLE 调试验证

## 1. 目标

阶段三目标是验证手机端 BLE 调试闭环，不做正式微信小程序 UI。

通过标准：

- 手机可以扫描到 `PAPILLON-xxxxxx`，其中 `xxxxxx` 来自芯片 MAC。
- 手机可以连接 `PAPILLON-xxxxxx`。
- 手机可以发现 PAPILLON 自定义 Service。
- 手机可以订阅 `STATUS_NOTIFY`。
- 手机可以收到 10 字节状态包。
- 手机可以向 `COMMAND_WRITE` 写入 HEX 命令。
- 蝴蝶灯效、串口日志、手机状态包三者一致。

## 2. 推荐工具

优先使用：

```text
nRF Connect
LightBlue
```

也可以使用微信小程序 BLE 临时调试页，但阶段三优先建议先用通用 BLE 工具，排除小程序代码因素。

## 3. BLE 信息

设备名：

```text
PAPILLON-xxxxxx
```

Service UUID：

```text
9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001
```

STATUS_NOTIFY UUID：

```text
9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001
```

COMMAND_WRITE UUID：

```text
9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001
```

## 4. 验证步骤

### Step 1：固件启动

操作：

1. 烧录当前固件。
2. 打开串口监视器。
3. 复位蝴蝶板。

期望串口：

```text
PAPILLON BLE phone debug firmware starting
PAPILLON BLE service ready
BLE host task started
advertising as PAPILLON-xxxxxx
```

期望硬件：

```text
默认进入 DEFAULT 九色轻呼吸灯。
蓝色 LED 保持 1 秒心跳。
```

通过记录：

```text
Step 1: PASS / FAIL
现象：
串口：
```

### Step 2：手机扫描

操作：

1. 打开 nRF Connect 或 LightBlue。
2. 扫描 BLE 设备。
3. 查找 `PAPILLON-xxxxxx`。

期望：

```text
手机列表出现 PAPILLON-xxxxxx。
```

通过记录：

```text
Step 2: PASS / FAIL
RSSI：
现象：
```

### Step 3：连接设备

操作：

1. 点击连接 `PAPILLON-xxxxxx`。
2. 等待服务发现完成。

期望串口：

```text
phone connected
```

期望手机：

```text
能看到 9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001 service。
```

通过记录：

```text
Step 3: PASS / FAIL
现象：
串口：
```

### Step 4：订阅状态通知

操作：

1. 找到 `STATUS_NOTIFY`。
2. 开启 notify。
3. 等待 2-4 秒。

期望串口：

```text
status notify enabled
status filtered_temp=... filtered_humidity=...
```

期望手机：

```text
每 2 秒左右收到一个 10 字节 HEX 状态包。
```

通过记录：

```text
Step 4: PASS / FAIL
收到的 HEX：
现象：
串口：
```

### Step 5：读取温湿度状态

状态包格式：

```text
Byte0    版本，固定 01
Byte1    模式
Byte2    亮度
Byte3    A 侧当前 LED 编号，FF 表示无单颗编号
Byte4    B 侧当前 LED 编号，FF 表示无单颗编号
Byte5-6  温度 x100，int16 little-endian
Byte7-8  湿度 x100，uint16 little-endian
Byte9    flags
```

模式：

```text
00 OFF
01 FULL
02 SCAN
03 RAINBOW
04 DEMO
05 DEFAULT
```

flags：

```text
bit0  HDC1080 已初始化
bit1  最近一次 HDC1080 读取成功
bit2  BLE 已连接
bit3  notify 已开启
bit4  温湿度滤波值已准备好
```

期望：

```text
默认状态下 Byte1 = 05。
温湿度数值与串口 filtered 基本一致。
flags 通常为 1F。
```

通过记录：

```text
Step 5: PASS / FAIL
状态包：
解析结果：
串口 filtered：
```

### Step 6：命令控制灯效

向 `COMMAND_WRITE` 写入以下 HEX。

```text
09           默认状态
01           全灭
02           全亮白色
03           逐颗扫描
04           彩虹
08           DEMO
09           默认状态
05 FF 00 00  红色全亮
05 00 FF 00  绿色全亮
05 00 00 FF  蓝色全亮
06 20        低亮度
06 FF        恢复最高应用亮度
07           请求状态
0A FA 00     温度偏移 +2.50 C
0B F4 01     湿度偏移 +5.00 %RH
```

每条命令验证：

```text
手机写入成功。
串口出现 command received。
灯效切换正确。
STATUS_NOTIFY 的 mode/brightness 跟着变化。
```

通过记录：

```text
Step 6: PASS / FAIL
失败命令：
现象：
串口：
收到的状态包：
```

### Step 7：断开重连

操作：

1. 手机断开 BLE。
2. 等待 3 秒。
3. 重新扫描并连接 `PAPILLON-xxxxxx`。
4. 再次开启 notify。

期望：

```text
断开后串口出现 phone disconnected。
设备重新 advertising as PAPILLON-xxxxxx。
重连成功。
notify 重新开启后继续收到状态包。
```

通过记录：

```text
Step 7: PASS / FAIL
现象：
串口：
```

## 5. 现场回传格式

建议把结果按下面格式发回：

```text
阶段三测试结果：
Step 1:
Step 2:
Step 3:
Step 4:
Step 5:
Step 6:
Step 7:

手机工具：
手机型号：
失败现象：
串口关键日志：
收到的状态包 HEX：
```

## 6. 常见问题判断

### 扫描不到 PAPILLON-xxxxxx

优先看串口是否有：

```text
advertising as PAPILLON-xxxxxx
```

如果没有，先排查 BLE 初始化。

### 能连接但没有 notify

优先确认：

```text
是否对 STATUS_NOTIFY 开启了 notify。
串口是否出现 status notify enabled。
```

### 写命令无反应

优先确认：

```text
是否写到了 COMMAND_WRITE。
写入格式是否为 HEX。
是否使用 write 或 write without response。
串口是否出现 command received。
```

### 温湿度仍跳变

优先回传：

```text
raw temperature/humidity
filtered temperature/humidity
状态包 HEX
```

再根据 raw 和 filtered 差异调整 Kalman 参数。
