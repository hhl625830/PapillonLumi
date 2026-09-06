# PAPILLON-WING 固件架构设计与加固方案

| 项 | 值 |
|---|---|
| 适用平台 | ESP32-C3(RISC-V 单核 160 MHz,4 MB Flash,无 PSRAM) |
| 当前固件 | version_code 11 / v1.2.1,app 体积 **1,296,976 B(1.24 MB)** |
| OTA 路线 | 小程序 BLE 下发 Wi-Fi 凭证 → 设备 HTTPS 下载(**已确认,不走 BLE 直传**) |
| 文档状态 | 设计评审稿,**尚未改代码** |

---

## 1. 结论摘要

现有架构的**任务分层是合理的**——优先级分档、命令队列解耦 BLE 回调与业务、NVS 异步持久化,这三点做对了,不要推倒重来。真正需要动的是四处:

| 级别 | 问题 | 影响 |
|---|---|---|
| **P0** | 分区表只有 `ota_0` 一个槽位 | 无法二次 OTA、无法回滚到上一版本 |
| **P1** | 低功耗零实现(`PM_ENABLE` / `tickless idle` 均未开) | 电池供电场景不达标 |
| **P1** | OTA `cert_pem = NULL`,TLS 不校验身份 | 中间人可下发任意固件 |
| **P2** | persist/OTA 抢 Flash、传感器无自恢复、栈未实测、队列溢出无反馈 | 稳定性与可观测性缺失 |

---

## 2. 硬件平台与资源预算

### 2.1 引脚映射(现状)

| 功能 | 引脚 | 备注 |
|---|---|---|
| WS2812 Group A | GPIO3 | RMT TX,12 颗 |
| WS2812 Group B | GPIO4 | RMT TX,12 颗 |
| 蓝色指示灯 ×2 | GPIO5 / GPIO6 | |
| HDC1080 SDA | **GPIO7** | I2C0 |
| HDC1080 SCL | **GPIO8** | I2C0,**strapping 引脚,见风险 H1** |

### 2.2 RAM 预算(估算,**须实测**)

ESP32-C3 可用 DRAM 约 300 KB。峰值出现在 OTA 期间(Wi-Fi + LwIP + mbedtls 同时活):

| 占用方 | 估算 |
|---|---|
| NimBLE(host 栈 4096 + controller) | ~60 KB |
| Wi-Fi STA + LwIP | ~70 KB |
| mbedtls TLS 会话(动态) | ~35 KB |
| 应用任务栈合计 | ~26 KB |
| 系统任务(main 3584 / IDLE / Tmr Svc 等) | ~15 KB |
| RMT 编码缓冲(2 组 × 12 颗 × 24 symbol) | ~3 KB |
| **峰值合计** | **~210 KB** |

余量约 90 KB。建议埋点 `esp_get_minimum_free_heap_size()` 并记录 OTA 全程最低水位,**低于 40 KB 视为危险**。

### 2.3 Flash 预算

- 总容量 4 MB,app 可用区 `0x10000 ~ 0x400000` = **3.84 MB**
- 当前 app **1.24 MB**,占单槽 1984 KB 的 63%,余量 734 KB

---

## 3. 任务架构评估

### 3.1 现状(保持不变)

| 任务 | 栈(B) | 优先级 | 职责 |
|---|---|---|---|
| `cmd` | 4096 | 5 | BLE/ESP-NOW 命令分发 |
| `render` | 4096 | 4 | WS2812 灯效渲染 |
| `ota` | 10240 | 3 | HTTPS 下载固件,按需创建 |
| `sensor` | 2048 | 2 | HDC1080 采集 |
| `notify` | 2048 | 2 | BLE 状态推送 |
| `persist` | 2048 | 2 | NVS 异步持久化(脏标记 + 2 s 去抖) |
| `idle` | 1024 | 1 | 空闲回退 |

`s_command_queue` 深度 8。

**做对的地方**:① 优先级分档让长耗时操作不会互相饿死;② BLE 回调仅入队、不干活,避免在协议栈上下文里做阻塞;③ NVS 写异步化 + 去抖,避免 BLE 命令等 Flash 提交。

### 3.2 需要调整的四点

1. **`ota` 优先级 3 低于 `cmd` 5**:OTA 期间 `cmd` 可抢占,HTTP 接收窗口有溢出风险 → 用**互斥 + 暂停 persist**解决(见 §6.1),而非调优先级(调高会饿死灯效)。
2. **栈深度全为估算**:无 `uxTaskGetStackHighWaterMark()` 埋点 → §6.3。
3. **看门狗只监控 idle**:关键任务未订阅 TWDT → §6.4。
4. **命令队列满时静默丢弃**:`xQueueSend(..., 0)` 失败仅打日志,小程序收不到 ACK → §6.5。

---

## 4. P0 — 分区表改造

### 4.1 现状问题

```csv
factory,  app,  factory, 0x10000,  2M,
ota_0,    app,  ota_0,   0x210000, 1984K,
```

只有 `ota_0` 一个 OTA 槽。后果:

- 设备 OTA 后运行于 `ota_0`,**再次 OTA 时 `esp_ota_get_next_update_partition()` 找不到下一个槽**,行为不确定(可能回写 `factory` 或直接失败)。
- 回滚只能退到 `factory` 出厂固件,**退不回上一个可用版本**。
- `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` 因此形同虚设。

### 4.2 推荐方案:双 OTA 槽,去掉 factory

app 分区必须 64 KB(`0x10000`)对齐。3.84 MB 平分后向下对齐,每槽 **1984 KB**:

```csv
# Name,   Type, SubType, Offset,   Size,   Flags
nvs,      data, nvs,     0x9000,   16K,
otadata,  data, ota,     0xd000,   8K,
phy_init, data, phy,     0xf000,   4K,
ota_0,    app,  ota_0,   0x10000,  1984K,
ota_1,    app,  ota_1,   0x200000, 1984K,
storage,  data, nvs,     0x3F0000, 64K,
```

地址校验:
- `0x10000 + 0x1F0000 = 0x200000`(ota_1 起点,64 KB 对齐 ✓)
- `0x200000 + 0x1F0000 = 0x3F0000`(storage 起点,对齐 ✓)
- `0x3F0000 + 0x10000 = 0x400000`(正好 4 MB ✓)

单槽 1984 KB,app 1.24 MB,**余量 734 KB**。

> **为什么不建议三槽**(factory + ota_0 + ota_1):三槽每槽仅 1344 KB,对 1.24 MB 的 app 只剩 77 KB 余量,一次功能迭代就会撑爆。双槽的 `ota_0 ↔ ota_1` 交替本身就提供"回退上一版本"能力,`factory` 的出厂基线价值不足以用掉一个槽位。

### 4.3 迁移注意事项

- **首次烧录**:无 `factory` 分区时,ESP-IDF 会把 app 烧到 `ota_0`。产线烧录脚本需显式确认目标分区(`idf.py -p PORT app-flash` 或直接 `esptool.py write_flash 0x10000 build/xxx.bin`)。
- **已出货设备**:分区表变更需要**整片重烧**(含 bootloader)。OTA 无法跨分区表升级,已在外的设备必须走一次串口/产线升级才能迁移。
- **回滚确认**:新固件启动后必须调用 `esp_ota_mark_app_valid_cancel_rollback()`,否则下次重启自动回滚。建议放在"启动后自检通过"处,而非 `app_main()` 开头。

---

## 5. P1 — 低功耗设计

### 5.1 模式选择

| 模式 | RAM | BLE | 功耗 | 适用性 |
|---|---|---|---|---|
| Modem-sleep | 保持 | 断 | 中 | 不适用(需常连) |
| **Light-sleep** | **保持** | **保持连接** | **低** | **本方案采用** |
| Deep-sleep | 仅 RTC | 断 | 极低 | 不适用(BLE 需重连) |

选 **Auto Light-sleep**:BLE 保持连接、RAM 不丢、唤醒延迟在百微秒级,是"常连 + 电池"唯一合理选择。

### 5.2 配置

```
CONFIG_PM_ENABLE=y
CONFIG_PM_DFS_INIT_AUTO=y
CONFIG_FREERTOS_USE_TICKLESS_IDLE=y
```

```c
esp_pm_config_t pm = {
    .max_freq_mhz = 160,
    .min_freq_mhz = 40,        /* DFS 降频 */
    .light_sleep_enable = true,
};
ESP_ERROR_CHECK(esp_pm_configure(&pm));
```

### 5.3 PM Lock 策略(**成败关键**)

Light-sleep 会门控 APB 时钟、关闭 Flash。**RMT、I2C、Flash 三类操作期间必须持锁**,否则灯闪、传感器读错、OTA 写坏分区。

| 场景 | 锁类型 | 持有窗口 |
|---|---|---|
| RMT 刷新 WS2812 | `ESP_PM_NO_LIGHTSLEEP` + `ESP_PM_APB_FREQ_MAX` | `rmt_transmit()` 前获取 → 传输完成回调释放 |
| HDC1080 I2C 读写 | `ESP_PM_APB_FREQ_MAX` | 单次 `hdc1080_read()` 全程(~21 ms) |
| NVS 提交(persist) | `ESP_PM_NO_LIGHTSLEEP` | NVS 写前后 |
| **OTA 全程** | `ESP_PM_NO_LIGHTSLEEP` | `esp_https_ota()` 全程,含 TLS 握手 |

```c
/* render_task 内 */
esp_pm_lock_handle_t rmt_lock;
esp_pm_lock_create(ESP_PM_NO_LIGHTSLEEP, 0, "rmt", &rmt_lock);
/* ... */
esp_pm_lock_acquire(rmt_lock);
rmt_transmit(led_chan, encoder, pixels, sizeof(pixels), &tx_cfg);
/* 在 rmt_tx_done_callback 中 */
esp_pm_lock_release(rmt_lock);
```

> **注意**:锁的获取/释放必须在**同一任务**内配对,或确保回调上下文安全。RMT 传输完成回调运行在 ISR 上下文,`esp_pm_lock_release()` 可从 ISR 调用,但需确认实现允许;更稳妥做法是在回调里给任务发通知,由任务释放。

### 5.4 BLE 连接参数

- **空闲态**:connection interval 30–50 ms + slave latency ≥ 4,设备大部分时间睡,仅在连接事件醒来。
- **OTA 态**:临时收紧到 7.5–15 ms 提吞吐(仅影响 Wi-Fi 凭证传输效率,不影响 HTTPS 下载本身)。

### 5.5 功耗预算(粗估,须实测)

| 状态 | 电流 |
|---|---|
| Active 160 MHz + BLE 连接 + 灯全亮(24 颗) | 80–480 mA(**灯是耗电大户**) |
| Active + 灯灭 | ~25–40 mA |
| Light-sleep + BLE 保持连接 | ~1–3 mA(平均) |

**核心矛盾**:24 颗 WS2812 满亮按 20 mA/颗计约 480 mA,"低功耗长跑"与"灯效常亮"不可兼得。现有 `BOARD_WS2812_MAX_BRIGHTNESS 48`(约 19%)已在压制,建议进一步:

- 电池供电时把亮度上限降到 25% 以下;
- 灯效刷新率从 60 fps 降到 30 fps(多数灯效肉眼无差);
- 无 BLE 连接且无操作时,`idle` 任务超时后自动关灯进入呼吸/休眠。

---

## 6. P1/P2 — 稳定性与安全加固

### 6.1 persist 与 OTA 互斥

`persist`(P2)提交 NVS 时会禁用 cache 与非 IRAM 中断,和 `ota`(P3)写 app 分区抢同一条 SPI Flash 总线。

```c
static EventGroupHandle_t s_sys_events;
#define SYS_EVT_OTA_BUSY   BIT0
#define SYS_EVT_FLASH_BUSY BIT1

/* ota_task 入口 */
xEventGroupSetBits(s_sys_events, SYS_EVT_OTA_BUSY);
/* ota_task 退出(成功/失败/超时都必须执行) */
xEventGroupClearBits(s_sys_events, SYS_EVT_OTA_BUSY);

/* persist_task 循环内 */
if (xEventGroupGetBits(s_sys_events) & SYS_EVT_OTA_BUSY) {
    vTaskDelay(pdMS_TO_TICKS(1000));   /* 保持 dirty 标记,延后提交 */
    continue;
}
```

### 6.2 OTA 安全加固(P1)

**① TLS 证书校验**(`papillon_ota.c` 当前 `cert_pem = NULL`)

```c
extern const uint8_t ca_pem_start[] asm("_binary_ca_cert_pem_start");
extern const uint8_t ca_pem_end[]   asm("_binary_ca_cert_pem_end");

esp_http_client_config_t http_config = {
    .url = url,
    .cert_pem = (const char *)ca_pem_start,   /* 内嵌 CA,不再 NULL */
    .timeout_ms = CONFIG_PAPILLON_OTA_HTTP_TIMEOUT_MS,
    .buffer_size = 4096,
    .keep_alive_enable = true,
};
```

配合 `CONFIG_ESP_TLS_VERIFY_SERVER_CERT=y`,并确保 `skip_cert_common_name_check = false`。

**② 固件签名校验**(纵深防御)

仅靠 TLS 不够——一旦 CDN 或密钥泄露,任意固件都能刷入。建议在固件尾部附 ECDSA-P256 签名,`esp_https_ota()` 完成后、切换 boot 分区前用内置公钥验签:

```c
/* 伪代码 */
if (!verify_image_signature(partition, pubkey)) {
    ESP_LOGE(TAG, "signature mismatch, abort OTA");
    esp_ota_abort(handle);
    return ESP_ERR_OTA_VALIDATE_FAILED;
}
esp_ota_set_boot_partition(update_partition);
```

> Secure Boot V2 是硬件级方案,但**烧写 eFuse 不可逆**,会永久占用密钥槽并禁用后续 JTAG 调试。研发阶段建议先上应用层验签,量产前再评估 Secure Boot。

**③ 低电量拦截**(电池设备必备)

OTA 中途断电 = 变砖。启动 OTA 前检查电量,低于阈值(建议 30%)直接返回 `ACK_REJECTED` 并上报原因。

**④ 进度上报(已核实:真实进度架构上不可行)**

小程序侧 OTA 进度是**本地阶段模拟**,并非设备上报:`12%`(写 Wi-Fi 凭据)→ `12~50%`(凭据分片)→ `55%`(触发下载)。设备触发 OTA 后**主动断开 BLE 去连 Wi-Fi**(小程序 `OTA_REBOOT_WAIT_MS = 4000` 就是在等这个断连),因此 1.24 MB 固件的真实下载进度**无法通过 BLE 回传**。

两个可选方向:

- **方案 A(推荐,零硬件代价)**:维持本地阶段模拟,补全尾部——设备重启后重连 BLE,通过 `STATUS` 包上报"升级成功/失败"最终结果,小程序据此跳到 100% 或报错。
- **方案 B(需评估,不推荐在当前硬件做)**:保持 BLE + Wi-Fi 共存,用 `esp_http_client` 自定义读回调把下载进度写进 `STATUS` 包上报。代价:ESP32-C3 单核下 BLE 与 Wi-Fi 是 **RF 时分复用**,Wi-Fi 吞吐下降、BLE 连接事件被延迟;RAM 需同时容纳 Wi-Fi(~70 KB)+ BLE(~60 KB)+ TLS(~35 KB),按 §2.2 预算余量不足。

### 6.3 栈水位实测(P2)

在 `idle` 任务里周期采样,保留最小余量:

```c
static void log_stack_watermarks(void) {
    UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t *st = pvPortMalloc(n * sizeof(TaskStatus_t));
    if (!st) return;
    uxTaskGetSystemState(st, n, NULL);
    for (UBaseType_t i = 0; i < n; i++) {
        ESP_LOGI("stack", "%-12s left=%5lu B", st[i].pcTaskName,
                 st[i].usStackHighWaterMark);
    }
    vPortFree(st);
}
```

> ESP-IDF 栈单位是**字节**(`usStackHighWaterMark` 单位依 `configSTACK_DEPTH_TYPE`,IDF v5+ 为字节)。验收标准:**72 h 压力测试后最小余量 ≥ 25%**;`ota` 任务尤其要看 TLS 握手期间的深度。

### 6.4 看门狗订阅(P2)

当前 `CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0=y` 只监控 idle。建议订阅关键任务:

```c
esp_task_wdt_add(cmd_task_handle);
esp_task_wdt_add(render_task_handle);
/* 各自主循环内调用 esp_task_wdt_reset() */
```

注意:`ota` 任务因 HTTPS 下载会长时间阻塞,**不要**简单订阅,否则误触发重启。改为在 `ota` 内做阶段性 `esp_task_wdt_reset()`,或设置更长超时。

### 6.5 命令队列兜底(P2)

现状:

```c
if (xQueueSend(s_command_queue, command, 0) != pdTRUE) {
    ESP_LOGW(TAG, "command queue full, drop command 0x%02x", command->id);
}
```

小程序收不到任何响应,只能等超时。建议改为短超时 + ACK 反馈:

```c
if (xQueueSend(s_command_queue, command, pdMS_TO_TICKS(20)) != pdTRUE) {
    ESP_LOGW(TAG, "command queue full, reject 0x%02x", command->id);
    papillon_ble_notify_ack(command->id, PAPILLON_BLE_ACK_REJECTED, 0);
}
```

> 注意 `command_cb` 运行在 BLE 协议栈上下文,`pdMS_TO_TICKS(20)` 的阻塞需控制在连接事件窗口内;若确认该回调不可阻塞,则用 `xQueueSendFromISR` 语义或改由专用任务转发。

### 6.6 传感器故障恢复(P2)

`hdc1080_read()` 单次失败即返回,无重试、无连续失败计数。建议:

```c
#define HDC1080_RETRY      3
#define HDC1080_MAX_FAIL   5     /* 连续失败达此值判定总线挂死 */

/* 连续失败处理:
 * 1) 重试 3 次,间隔 10 ms
 * 2) 仍失败则计数 +1
 * 3) 计数达 5:删除并重建 I2C bus(i2c_del_master_bus + hdc1080_init 重跑)
 * 4) 通过 env_alert_flags 上报小程序"传感器异常"
 */
```

---

## 7. 风险登记

| ID | 级别 | 描述 | 处置 |
|---|---|---|---|
| F1 | P0 | 单 OTA 槽,无法回退上一版本 | 改双槽分区表,需整片重烧 |
| F2 | P1 | OTA 无 TLS 证书校验 | 内嵌 CA + 应用层验签 |
| F3 | P1 | 低功耗未启用 | Auto Light-sleep + PM lock |
| F4 | P1 | OTA 期间 persist 抢 Flash | EventGroup 互斥 |
| F5 | P2 | 栈深度未实测 | 埋水位采样,72 h 压测验收 |
| F6 | P2 | 队列满静默丢弃 | 补 ACK_REJECTED |
| F7 | P2 | 传感器无自恢复 | 重试 + 总线重建 |
| **H1** | **待确认** | **HDC1080 SCL 接 GPIO8(strapping 引脚)** | 见下 |

### H1:GPIO8 strapping 风险

ESP32-C3 的 strapping 引脚为 **GPIO2 / GPIO8 / GPIO9**,上电瞬间其电平会影响启动配置。I2C 的 SCL/SDA **必须外接上拉电阻**,这意味着 GPIO8 在上电时被外部拉高。

**处置建议**:
1. 实测现场:确认上电时 GPIO8 的电平与预期启动配置是否冲突(尤其 VDD_SPI 电压选择)。
2. 若当前能稳定启动,说明模组内部已 override,短期可用;
3. **下次改板务必把 HDC1080 移到非 strapping 引脚**(如 GPIO0/GPIO1/GPIO10),消除隐患。

---

## 8. 跨端契约(小程序侧核实结果)

核实代码:`wechat_miniprogram/miniprogram/pages/index/index.js`

### 8.1 GATT 契约(两端已对齐)

| 特征 | UUID | 方向 | 载荷 |
|---|---|---|---|
| Service | `9f7d0001-...` | — | |
| STATUS | `9f7d0002` | Notify | 19 B 状态包 |
| COMMAND | `9f7d0003` | Write | `[cmd_id][...]` |
| ACK | `9f7d0004` | Notify | `[cmd_id][ack_status][latency u16 LE]` |
| DEVICE_INFO | `9f7d0005` | Read | 12 B |
| WIFI_CRED | `9f7d0006` | Write | 分片下发 |
| FW_VERSION | `9f7d0007` | Read | 12 B |

### 8.2 ACK 码两端已对齐(好消息)

小程序 `ACK_STATUS_TEXT` 与固件 `papillon_ble_ack_status_t` **完全对应**:

| 码 | 固件枚举 | 小程序文案 |
|---|---|---|
| 0x00 | `ACK_OK` | 执行成功 |
| 0x01 | `ACK_LEN_ERR` | 长度错误 |
| 0x02 | `ACK_RANGE_ERR` | 取值越界 |
| 0x03 | `ACK_INVALID_CMD` | 无效命令 |
| 0x04 | `ACK_REJECTED` | 被拒绝 |
| 0x05 | `ACK_NOT_READY` | 设备未就绪 |

→ **§6.5 队列兜底改动,固件侧发 `0x04` 即可,小程序零改动。**

### 8.3 MTU 从未协商(新发现,直接关系低功耗)

小程序未调用 `wx.setBLEMTU()`,全链路跑在**默认 MTU 23(ATT 载荷 20 B)**。`WIFI_CRED_CHUNK_PAYLOAD = 15`,128 B 的 Wi-Fi 凭证需切 **9 片**逐片下发。

建议:连接建立后、订阅 notify 之前调用

```js
wx.setBLEMTU({ deviceId, mtu: 247, success: () => { /* 再订阅 notify */ } })
```

收益:
- Wi-Fi 凭证 9 片 → **1 片**,配网耗时从数百毫秒压到一次连接事件;
- **射频开启时间显著缩短 → 直接降低平均电流**,对 §5 低功耗目标有实质贡献;
- 固件端需确认 NimBLE 的 `CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU` ≥ 247,否则协商会回落。

### 8.4 版本比对存在隐患(新发现)

```js
const OTA_LATEST_VERSION = '1.2.1'                       // 小程序硬编码
outdated = compareSemver(deviceVersion, OTA_LATEST_VERSION) < 0
```

而固件 manifest 同时维护 `version_code: 11`(构建脚本自增,单调)与 `version_name: "1.2.1"`。

**风险**:下次发版若忘记同步该常量,`compareSemver('1.2.2','1.2.1') < 0` 为假 → **永远不会提示升级**。

建议:
1. 确认"从后台 manifest 拉取 latestVersion"的逻辑是否真正生效(注释提到,但默认值取自常量);
2. 比对依据统一改用 **`version_code`**(单调整数,无 `1.2.10 < 1.2.9` 这类 semver 字符串陷阱);
3. 若保留 semver,必须在发版 checklist 中强制同步该常量。

### 8.5 状态包可安全扩展

固件状态包定长 19 B,小程序按**包长度**决定是否解析新字段(`papillon_ble.h` 已注明按长度兼容)。因此后续新增字段(如电池电量百分比,用于 §6.2③ 低电量拦截)**向后兼容,小程序可不改**。

### 8.6 低电量拦截的 ACK 选择

现有 ACK 码无"电量不足"语义:
- 复用 `0x05`(`ACK_NOT_READY` → "设备未就绪"):小程序零改动,但用户看不出是电量问题;
- 新增 `0x06`(电量不足):小程序 `ACK_STATUS_TEXT` 加一行即可,**推荐**。

---

## 9. 验证计划

| 项 | 方法 | 通过标准 |
|---|---|---|
| 72 h 连续压测 | 灯效 + 温湿度 + BLE 长连 + 定时 OTA | 零重启、零栈溢出 |
| 栈水位 | 周期采样最小余量 | ≥ 25% |
| 堆水位 | `esp_get_minimum_free_heap_size()` | OTA 全程 ≥ 40 KB |
| OTA 断电恢复 | 写 Flash 中途断电 ×10 | 每次均能回滚到上一可用版本 |
| 低电量拦截 | 电量 < 30% 触发 OTA | 拒绝并上报 |
| 传感器故障注入 | I2C 断开 / 短路 | 5 次失败后总线重建成功 |
| 证书校验 | 自签证书 / 错误域名 | OTA 必须失败 |
| 功耗实测 | 功率计测平均电流 | Light-sleep 占比 ≥ 80% |

---

## 10. 落地顺序建议

| # | 项 | 端 | 级别 | 说明 |
|---|---|---|---|---|
| 1 | 分区表改造 | 固件 | P0 | 阻断项,需整片重烧,优先做 |
| 2 | OTA 证书校验 | 固件 | P1 | 内嵌 CA,改动小 |
| 3 | MTU 协商到 247 | **小程序** | P1 | 一行 `wx.setBLEMTU`,兼降功耗 |
| 4 | 低功耗 + PM lock | 固件 | P1 | 改动大,逐场景验证 RMT/I2C/Flash 三把锁 |
| 5 | persist/OTA 互斥 | 固件 | P1 | 与 4 同属 Flash 并发域,一起做 |
| 6 | 版本比对改 version_code | **小程序** | P1 | 消除"永不提示升级"隐患 |
| 7 | 可观测性 | 固件 | P2 | 栈/堆水位采样 + 看门狗订阅 |
| 8 | 传感器自恢复 | 固件 | P2 | 重试 + I2C 总线重建 |
| 9 | 队列 ACK 兜底 | 固件 | P2 | 发 `0x04`,小程序已支持,零改动 |
| 10 | 低电量拦截 | 固件 + 小程序 | P2 | 新增 ACK `0x06` + 状态包电量字段 |
| 11 | 固件签名验签 | 固件 | 量产前 | 应用层 ECDSA,评估后再定 Secure Boot |

> 标 **小程序** 的项(#3/#6/#10)属跨端改动,需与小程序负责人对齐后再动。

---

*本文档为设计评审稿,代码以建议形式给出,未落地修改。确认后按 §10 顺序实施。*
