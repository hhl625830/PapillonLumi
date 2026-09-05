# PAPILLON BLE Phone Debug

日期：2026-08-21  
阶段：固件 BLE + 手机调试闭环

## 1. 目标

本阶段先验证固件 BLE 通道，不做完整微信小程序 UI。

验收目标：

- 手机能扫描到 `PAPILLON-xxxxxx`，其中 `xxxxxx` 来自芯片 MAC。
- 手机能连接设备。
- 手机能订阅状态通知。
- 手机能写入 HEX 命令控制蝴蝶灯效。
- 串口继续输出温湿度和灯效状态。

## 2. BLE 信息

设备名：

```text
PAPILLON-xxxxxx
```

每只蝴蝶烧录同一份固件，广播名尾号自动取芯片 MAC；调试时也可以直接按 Service UUID 查找。

Service UUID：

```text
9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001
```

STATUS_NOTIFY UUID：

```text
9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001
```

属性：

```text
read + notify
```

COMMAND_WRITE UUID：

```text
9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001
```

属性：

```text
write + write without response
```

## 3. 手机调试流程

可以先使用手机 BLE 调试工具验证，例如 LightBlue、nRF Connect 或微信小程序 BLE 临时调试页。

阶段三完整验证清单见：

```text
papillon/docs/phase3_phone_validation.md
```

步骤：

1. 烧录固件并打开串口日志。
2. 手机扫描 BLE 设备。
3. 找到并连接 `PAPILLON-xxxxxx`。
4. 找到 `9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001` service。
5. 对 `STATUS_NOTIFY` 开启 notify。
6. 向 `COMMAND_WRITE` 写入 HEX 命令。
7. 观察蝴蝶灯效、串口日志和 notify 数据。

## 4. 命令格式

所有命令第一版都使用短 HEX 包。

```text
01        全灭
02        全亮白色
03        左右两侧逐颗扫描
04        彩虹
05 RR GG BB  设置颜色，并进入全亮模式
06 XX     设置亮度，00-FF
07        请求状态
08        Adafruit 风格演示灯效
09        恢复默认状态
0A LL HH  设置温度偏移，int16 little-endian，单位 0.01 C
0B LL HH  设置湿度偏移，int16 little-endian，单位 0.01 %RH
0C II LL HH RR GG BB  设置温度提示色段
0D II LL HH RR GG BB  设置湿度提示色段
0E..16   行星灯效（水星..冥王星，按行星顺序）
17 XX    设置温度告警阈值（0-100 C）
18 XX    设置湿度告警阈值（0-100 %RH）
19       触发 OTA（需先写 WIFI_CRED 特征下发 SSID/密码）
1A       补色模式（A 翼显示当前颜色，B 翼显示其 RGB 补色）
1B       日出（45 分钟蝴蝶作息灯效）
1C       日落（45 分钟蝴蝶作息灯效）
1D       音乐律动模式（nest 终端 ESP-NOW 群控专用，小程序 BLE 不使用）
1E XX    音乐能量流 0-255（nest 终端 ESP-NOW 专用）
1F       波浪联动（nest 终端 ESP-NOW 专用）
```

示例：

```text
01           全灭
02           全亮白色
03           逐颗扫描
04           彩虹
05 FF 00 00  红色全亮
05 00 FF 00  绿色全亮
05 00 00 FF  蓝色全亮
06 20        低亮度
06 FF        最高应用亮度
07           请求状态
08           演示灯效
09           默认状态
0A FA 00    温度偏移 +2.50 C
0A 88 FF    温度偏移 -1.20 C
0B F4 01    湿度偏移 +5.00 %RH
0B 38 FF    湿度偏移 -2.00 %RH
0D 00 58 1B 78 DC FF  湿度 <= 70.00 %RH 使用浅蓝
0C 02 FF 7F FF 18 2C  温度最高档使用红色
17 28      温度告警阈值 40 C
18 50      湿度告警阈值 80 %RH
19         触发 OTA（先写 WIFI_CRED）
1A         补色模式（配合 05 先设颜色）
1B         日出（45 分钟蝴蝶作息灯效）
1C         日落（45 分钟蝴蝶作息灯效）
```

注意：固件底层仍保留 `BOARD_WS2812_MAX_BRIGHTNESS` 亮度限制，`06 FF` 不等于 WS2812 满功率白光。

## 5. 状态包格式

`STATUS_NOTIFY` 每 2 秒上报一次，或命令触发后立即上报一次。

阶段五后长度为 14 字节。当前固件升级为 v3 的 15 字节：前 14 字节与 v2 保持一致，Byte14 用于同步板载 2020 灯珠环境提示状态。

```text
Byte0    协议版本，当前为 03
Byte1    灯效模式
Byte2    亮度
Byte3    A 侧当前 LED 编号，FF 表示无单颗编号
Byte4    B 侧当前 LED 编号，FF 表示无单颗编号
Byte5-6  校准后温度 x100，int16 little-endian
Byte7-8  校准后湿度 x100，uint16 little-endian
Byte9    flags
Byte10-11 温度偏移 x100，int16 little-endian
Byte12-13 湿度偏移 x100，int16 little-endian
Byte14   env alert flags，v3 新增
```

灯效模式：

```text
00 OFF
01 FULL
02 SCAN
03 RAINBOW
04 DEMO
05 DEFAULT
06..0E  PLANET_MERCURY..PLUTO（九大行星）
0F COMPLEMENTARY（A 翼当前色 / B 翼 RGB 补色）
10 SUNRISE（日出，45 分钟蝴蝶作息灯效）
11 SUNSET（日落，45 分钟蝴蝶作息灯效）
12 MUSIC（音乐律动，nest 终端 ESP-NOW 群控专用）
13 WAVE（波浪联动，nest 终端 ESP-NOW 群控专用）
```

flags：

```text
bit0  HDC1080 已初始化
bit1  最近一次 HDC1080 读取成功
bit2  BLE 已连接
bit3  notify 已开启
bit4  温湿度滤波值已准备好
bit5  温度达到提示阈值，默认 >= 30 C
bit6  湿度达到提示阈值，默认 >= 60 %RH
```

env alert flags：

```text
bit0  板载 2020 灯珠正在显示温度提示
bit1  板载 2020 灯珠正在显示湿度提示
bit2  板载 2020 灯珠处于超标后的 1 分钟快闪阶段
```

示例解析：

```text
03 02 FF 03 03 7B 09 10 17 7F FA 00 F4 01 03
```

含义：

```text
协议版本 2
模式 SCAN
亮度 255
A 当前 LED index 3
B 当前 LED index 3
温度 0x097B / 100 = 24.27 C
湿度 0x1710 / 100 = 59.04 %RH
flags 0x1F：传感器可用、读取成功、BLE 已连接、notify 已开启、滤波值已准备好
温度偏移 0x00FA / 100 = +2.50 C
湿度偏移 0x01F4 / 100 = +5.00 %RH
```

## 6. 温湿度滤波

第二阶段开始，BLE 上报和 `status` 串口日志使用滤波后的温湿度，不再直接使用单次原始读数。

当前算法：

```text
1. 每轮读取 3 次 HDC1080。
2. 剔除超出物理范围的样本。
3. 3 次有效样本取中值；2 次有效样本取平均。
4. 温度和湿度分别进入一维 Kalman 滤波器。
5. 限制单轮最大变化幅度，抑制异常跳变。
```

默认状态：

```text
上电默认进入 DEFAULT 模式。
DEFAULT 是九组星系感颜色交替的低亮度轻呼吸灯，适合作为长期待机显示。
任意合法 BLE 写入命令都会重新开始空闲计时；5 分钟无交互后自动回到 DEFAULT。
手机写入 09 可以从任意灯效恢复默认状态。
```

串口会同时打印 raw 和 filtered，方便判断滤波效果：

```text
HDC1080 raw=xx.xx C xx.xx %RH,
filtered=xx.xx C xx.xx %RH,
calibrated=xx.xx C xx.xx %RH
```

## 7. 温湿度校准

如果温湿度与实际仪表相差较大，先不要继续调 Kalman。Kalman 只解决跳变和抖动，不能修正固定偏差。

校准公式：

```text
温度偏移 = 实际温度 - calibrated 温度
湿度偏移 = 实际湿度 - calibrated 湿度
```

然后把偏移乘以 100，转成 int16 little-endian，通过 BLE 写入：

```text
0A LL HH  设置温度偏移
0B LL HH  设置湿度偏移
```

例子：

```text
实际温度 26.50 C，calibrated 显示 24.00 C
偏移 = +2.50 C
发送：0A FA 00

实际温度 22.80 C，calibrated 显示 24.00 C
偏移 = -1.20 C
发送：0A 88 FF

实际湿度 65.00 %RH，calibrated 显示 60.00 %RH
偏移 = +5.00 %RH
发送：0B F4 01
```

阶段五后：

```text
偏移会保存到 ESP32-C3 NVS。
断电重启后自动读取并应用。
STATUS_NOTIFY v2/v3 会把当前偏移同步给小程序。
```

## 8. 串口关键日志

启动后应看到类似日志：

```text
PAPILLON BLE phone debug firmware starting
PAPILLON BLE service ready
BLE host task started
advertising as PAPILLON-xxxxxx
HDC1080 raw=xx.xx C xx.xx %RH,
filtered=xx.xx C xx.xx %RH,
calibrated=xx.xx C xx.xx %RH
```

连接手机后应看到：

```text
phone connected
status notify enabled
command received: 0x01
command OFF
```

## 9. 当前限制

- 第一版只做手机 BLE 调试闭环，尚未做微信小程序 UI。
- 第一版命令不加密、不配对，方便调试。
- 状态包保持 20 字节以内，方便后续微信小程序兼容。
- 断电后不保存灯效状态，重启默认进入 DEFAULT 九色轻呼吸灯模式。
- 阶段五后温湿度校准偏移保存到 NVS，断电重启后自动恢复。

## 10. 固件版本与 OTA 比对（FW_VERSION 特征）

小程序做「联网升级蝴蝶」前，先读该特征拿到当前 `version_code`，再与 OTA 服务器
manifest 的 `version_code` 比较，`server > device` 才触发 `START_OTA`。完整方案见
`docs/firmware_versioning.md`。

```text
FW_VERSION UUID: 9f7d0007-3d5a-4f6b-9f8d-8b6f3a2c0001
属性: read
包长: 12 字节
Byte0-3   version_code  uint32 little-endian（单调递增构建计数器 = OTA 判新依据）
Byte4     major
Byte5     minor
Byte6     patch
Byte7-8   build         uint16 little-endian（= version_code 低 16 位）
Byte9-11  保留（0）
```

注意：`DEVICE_INFO`（9f7d0005）仍只报 `major.minor.patch`（v4 12 字节，长度不变），
版本比对以 `FW_VERSION` 的 `version_code` 为准，二者不要混用。
