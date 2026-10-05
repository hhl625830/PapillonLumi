# Phase 3.3 — OTA 空中升级

> ESP32-C3FH4X 电子蝴蝶固件，ESP-IDF v6.0.2。目标：让设备能通过微信小程序下发的
> Wi-Fi 凭据 + HTTPS 固件 URL 完成空中升级，无需拆机串口刷写。

## 1. 分区表

v1 使用 `factory + ota_0` 单 OTA 槽布局。`nvs` 从 24K 缩到 16K，
腾出的 8K 给 `otadata` 使用。后续量产版再升级为 `ota_0 + ota_1` 双槽：

| Name | Type | SubType | Offset | Size |
|------|------|---------|--------|------|
| nvs | data | nvs | 0x9000 | 16K |
| otadata | data | ota | 0xd000 | 8K |
| phy_init | data | phy | 0xf000 | 4K |
| factory | app | factory | 0x10000 | 2M |
| ota_0 | app | ota_0 | 0x210000 | 1984K |

## 2. 升级链路

```
小程序 ──BLE──> 写入 WIFI_CRED (SSID\0PASSWORD 分片重组)
小程序 ──BLE──> CMD_START_OTA (0x19)
                └─> handle_command: papillon_ota_configured()? 是 → spawn ota_task
                     ota_task (10KB 栈, prio 3):
                       1. 取凭据: papillon_ble_take_wifi_credentials() 优先, NVS 兜底
                       2. papillon_wifi_save_credentials() 持久化
                       3. papillon_espnow_suspend()   # 暂停信道跳频, 释放射频
                       4. papillon_wifi_connect()     # STA 关联 AP 并等 IP
                       5. papillon_ota_start(URL)     # esp_https_ota 下载刷写
                          └─> 成功 esp_restart(); 失败返回
                       6. papillon_wifi_disconnect() + papillon_espnow_resume()
```

小程序不通过 BLE 传固件包，也不传固件 URL。v1 的固件地址由
`CONFIG_PAPILLON_OTA_URL` 编译进设备，用户只需要在小程序里填写 Wi-Fi 并点击升级。
OTA 面板用小圆点展示设备联网状态：灰色未配置、黄色已收到凭据、绿色已连接 Wi-Fi、
红色失败。

## 3. 关键设计决策

- **Wi-Fi 按需连接**：设备平时只用 BLE + ESP-NOW，从不关联 AP。只有 OTA 时才拉起
  STA。`papillon_wifi_init()` 容忍 `esp_wifi_init()` 返回 `ESP_ERR_INVALID_STATE`
  （ESP-NOW 已初始化驱动则直接复用，两者共享 C3 同一射频）。
- **ESP-NOW 挂起**：OTA 连接 AP 期间暂停信道跳频定时器，避免射频被跳频抢走导致
  关联失败，结束后 `resume()`。
- **TLS 不校验证书**：开发期 `cert_pem = NULL`（mbedtls `VERIFY_NONE`），链路仍加密
  但不断言服务器身份。生产需嵌入 CA 并设置 `cert_pem`。
- **回滚安全网**：`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` + `app_main` 末尾
  `esp_ota_mark_app_valid_cancel_rollback()`。新固件启动后必须跑通初始化才算有效，
  否则 bootloader 回滚到 factory 槽。

## 4. 死代码消除坑（务必牢记）

初版在 `handle_command` 里写了编译期判断：

```c
} else if (CONFIG_PAPILLON_OTA_URL[0] == '\0') {   // 空字符串 → 恒真
```

`CONFIG_PAPILLON_OTA_URL` 默认 `""`，GCC `-O2` 常量传播把它折叠为恒真，spawn
`ota_task` 的 `else` 分支不可达，整个 OTA/WiFi/HTTPS 链路被 `--gc-sections` 剔除。
现象是 `nm` 里只有 `app_main`、没有 `papillon_ota_start`/`esp_https_ota`。

**修复**：把判空挪到跨编译单元的运行时函数 `papillon_ota_configured()`（定义在
`papillon_ota.c`，`app_main.c` 无法折叠其结果），`papillon_ota_start()` 内部也保留
运行时判空（空 URL 返回 `ESP_ERR_INVALID_ARG`）。这样无论 URL 是否配置，OTA 栈都会
被链接进去；URL 为空时小程序收到 `NOT_READY` ACK。

## 5. 验证结果

```
papillon_wing.bin: 1,239,088 bytes (app 分区剩余 39%)
nm 确认以下符号均为 T(已链接):
  papillon_ota_start / papillon_ota_configured / papillon_wifi_connect
  esp_https_ota / esp_netif_create_default_wifi_sta
  mbedtls_ssl_handshake / mbedtls_x509_crt_parse
```

对比死代码消除修复前 binary 为 1,064,048 bytes，修复后增加约 175KB，即 TLS/HTTP
栈真实编入的体积。

## 6. 使用方式

1. 小程序写入 WIFI_CRED：`[总长]SSID\0PASSWORD`（分片，首片首字节为总长）。
2. 发送 `CMD_START_OTA (0x19)`。
3. 设备连 Wi-Fi 后从 `CONFIG_PAPILLON_OTA_URL` 下载并重启。
4. 生产构建时在 `sdkconfig` 设置真实 URL（当前默认空，仅编译进能力不实际触发）。

## 7. 构建注意

```bash
unset PYTHONPATH PYTHONSTARTUP   # WorkBuddy 注入的 Python shim 会把 EEXIST 错报为 PermissionError
bash scripts/build_v6_0_2.sh
```
