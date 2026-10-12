# P1 — nest-provision BLE 配网链路固件侧体检

- 审计日期：2026-10-11
- 仓库：`/Users/huhonglin/Documents/PapillonLumi`（git root）
- 范围：`papillon_nest/main/nest_wifi_prov.{c,h}` 及其调用链、sdkconfig、`nest_radio_coex`、小程序 `pages/nest-provision`
- 性质：**只读审计**，未修改任何文件，未执行 git 操作
- 证据格式：`文件:行号` + 逐字片段。凡未找到的一律写「未找到」，不推断

---

## 1. 结论卡片

> **协议层通，生命周期层不通。**
>
> GATT 服务本身是健康的：UUID 与 `.h` 声明逐字节一致、权限符合设计、`ble_gatts_add_svcs()` 在 `nimble_port_freertos_init()` 之前完成注册、**128 位服务 UUID `9f7d0010` 确实被写进了广播 PDU**，小程序按该 UUID 过滤的逻辑可以命中。分片重组、`total_len` 校验、5 秒陈旧回收、双任务锁序（app task 才落盘）都是正确实现，MTU 也够用。**所以「连上以后写一包凭据」这一段今天能跑通。**
>
> **卡点在「怎么进入配网态」和「配完/配失败之后再也回不去」：**
> 广播只在 `nest_wifi_prov_set_mode(true)` 之后才起，而唯一能把它置真的 `nest_wifi_ui_open()`（`nest_wifi_ui.c:1010`）被 `nest_radio_coex_on_icon_tap()` 的「NVS 无凭据」门禁挡住（`nest_radio_coex.c:423`）。而 `nest_wifi_connect()` 的第一件事就是**先写 NVS 再拨号**（`nest_wifi.c:251`）。两者叠加：**只要设备拿过一次凭据（哪怕密码是错的），BLE 配网入口就永久关闭，再也不广播，小程序永远扫不到。** 同时 `apply_pending_credentials()` 自己会调 `nest_wifi_ui_close()`（`nest_wifi_prov.c:438-439`）提前关掉配网态，把失败重试的路也堵死。
>
> 更糟的是 `nest_radio_coex_enter_provisioning()` **在整个 `main/` 里没有调用者**——这一轮刚落地的 `NEST_COEX_PROVISIONING` 态（含 180 s 超时回收）至今是死代码，配网态与 radio 仲裁完全脱节。
>
> **一句话：首次干净配网大概率成功；一旦失败或需要改 Wi-Fi，链路不可逆地失效。**

---

## 2. 总表

| # | 检查项 | 状态 | 证据 `文件:行号` | 影响 |
|---|--------|------|------------------|------|
| 1 | 服务与三特征值 UUID 与 `.h` 声明一致 | **OK** | `nest_wifi_prov.c:72-79`；`.h:18-21` | 无。逐字节反算后与 `9f7d0010/0011/0012/0013` 完全吻合 |
| 2 | 三个特征值的权限符合设计 | **OK** | `nest_wifi_prov.c:139 / 148 / 157` | 无。writes + write-no-rsp / read+notify / read |
| 3 | 注册顺序在 `nimble_port_freertos_init()` 之前 | **OK** | `nest_ble_central.c:521` vs `:531` | 无。相距 10 行，注释与 `.h:39-49` 的约束成立 |
| 4 | **广播里有 128 位服务 UUID `9f7d0010`** | **OK** | `nest_wifi_prov.c:484-486` | 无。小程序 `index.js:276-281` 的过滤条件可以满足 |
| 5 | 分片重组逻辑 | **OK** | `nest_wifi_prov.c:285-387` | 无。首片取 `data[0]` 为 total，续片直拼，收满即收 |
| 6 | MTU 协商与实际值 | **漂移** | `sdkconfig:1217`（=64）；`wifi-cred.js:13`（称 247）；`index.js:31` | 无功能影响（分片按 15/16 字节，20 与 61 的负载都装得下），但注释/常量失实 |
| 7 | `total_len` 校验、长度上限、非法 UTF-8、空密码 | **OK**（空密码=漂移） | `nest_wifi_prov.c:319-323 / 367-373 / 413-421` | 固件允许空密码；小程序 `wifi-cred.js:19-21` 强制 ≥8 位，开放网络配不了 |
| 8 | 失败路径与缓冲区回收 | **OK**（一处小缺口） | `nest_wifi_prov.c:47 / 310-316`；断连处 `:656-671` | 5 s 陈旧窗口防死锁；**断连不清 `s_cred_active`**，5 s 内重连续传会污染 |
| 9 | `9f7d0012` notify 4 字节载荷与 rssi 哨兵 | **OK** | `nest_wifi_prov.c:36 / 39-41 / 228-237` | 无。rssi 未关联时 = `0x7F` |
| 10 | `9f7d0013` 读 SSID 与 UTF-8 截断 | **缺陷（轻）** | `nest_wifi_prov.c:592-604` vs `nest_wifi.c:340 / 465` | 直接 `strlen`+裸拷，**未做 `trim_partial_utf8`**。当前小程序不读该特征（`index.js:409-410`），暂无用户可见影响 |
| 11 | `set_mode()` 副作用与 `poll()` 闭环 | **OK** | `nest_wifi_prov.c:744-758 / 760-791` | 无 |
| 12 | BLE role 配置是否双开 | **OK** | `sdkconfig:1148-1151`；`sdkconfig.defaults`（ROLE_PERIPHERAL/BROADCASTER 钉死） | 无。四角色全开、`MAX_CONNECTIONS=4` |
| 13 | 配网成功后是否继续广播 / 可否二次连接 | **缺陷** | `nest_wifi_prov.c:777 / 865-877`；`nest_wifi_ui.c:1027` | 成功后广播关闭；**叠加 #14/#7 的 NVS 门禁 = 永久不可再配** |
| 14 | `NEST_COEX_PROVISIONING` 是否接线 | **未接线** | `nest_radio_coex.c:361`（定义）；`main/` 内无调用者 | 180 s 超时、radio 仲裁、exit 钩子全部失效；与 `AUDIO` 的互斥形同虚设 |
| 15 | PROVISIONING 注释写 SoftAP | **漂移** | `nest_radio_coex.h:27` | 文档与实际实现不符（记录，不改） |
| 16 | `docs/phase4_ble_provisioning.md` 是否存在 | **未找到** | `nest_wifi_prov.h:16`、`nest_wifi_ui.c:1009` 引用；`find` 全仓无此文件 | 协议真相源缺失，两侧唯一可执行契约就是源码本身 |

**(附) 无线电并发风险** — 非清单项，但体检中发现，列入 §5：`nest_ble_central.c:560-569` 的蝴蝶扫描占空比 100 %（`itvl == window == 0x0010`，`BLE_HS_FOREVER`），与配网可连接广播争同一 radio。

---

## 3. 逐项详解

### A. GATT 服务本身是否真的能对外可见

#### A-1 UUID 一致性（OK）

```c
/* nest_wifi_prov.c:72-79 */
#define NEST_PROV_UUID_INIT(seq)                                                                   \
    BLE_UUID128_INIT(0x01, 0x00, 0x2c, 0x3a, 0x6f, 0x8b, 0x8d, 0x9f, 0x6b, 0x4f, 0x5a, 0x3d, seq,   \
                     0x00, 0x7d, 0x9f)

static const ble_uuid128_t s_service_uuid = NEST_PROV_UUID_INIT(0x10);
static const ble_uuid128_t s_cred_uuid = NEST_PROV_UUID_INIT(0x11);
static const ble_uuid128_t s_status_uuid = NEST_PROV_UUID_INIT(0x12);
static const ble_uuid128_t s_ssid_uuid = NEST_PROV_UUID_INIT(0x13);
```

BLE 128 位 UUID 空中字节序为其逆序，把上面的 16 字节反转得：

```
9f 7d 00 <seq> - 3d 5a - 4f 6b - 9f 8d - 8b 6f 3a 2c 00 01
= 9f7d00<seq>-3d5a-4f6b-9f8d-8b6f3a2c0001
```

与 `nest_wifi_prov.h:18-21` 逐字符一致：

```c
/* nest_wifi_prov.h:18-21 */
 * Wire format - service 9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001:
 *   9f7d0011  write / write-no-rsp   [total_len]SSID\0PASSWORD, chunked
 *   9f7d0012  notify + read          4 bytes: state, flags, rssi, reserved
 *   9f7d0013  read                   current SSID (UTF-8, may be empty)
```

也与小程序 `index.js:24-28` 一致。**结论：一致，无漂移。**

#### A-2 特征值权限（OK）

```c
/* nest_wifi_prov.c:139 */
.flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
/* nest_wifi_prov.c:148 */
.flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
/* nest_wifi_prov.c:157 */
.flags = BLE_GATT_CHR_F_READ,
```

| UUID | 实现 flags | `.h` 声明 | 判定 |
|------|-----------|-----------|------|
| `9f7d0011` | `WRITE \| WRITE_NO_RSP` | `write / write-no-rsp` | OK |
| `9f7d0012` | `READ \| NOTIFY` | `notify + read` | OK |
| `9f7d0013` | `READ` | `read` | OK |

附带确认小程序侧的写类型选择正确（`index.js:418-419`）：凭据同时具备 `write` 与 `writeNoResponse`，`props.writeNoResponse && !props.write` 求值为 false，走带响应的 `'write'`，逐片可确认。

#### A-3 注册顺序（OK）

```c
/* nest_ble_central.c:509-531 */
509  ble_svc_gap_init();
510  ble_svc_gatt_init();
...
521  esp_err_t prov_ret = nest_wifi_prov_ble_register();
522  if (prov_ret != ESP_OK) {
523      ESP_LOGE(TAG, "BLE provisioning unavailable: %s", esp_err_to_name(prov_ret));
524  }
...
531  nimble_port_freertos_init(nest_ble_host_task);
```

**`nest_wifi_prov_ble_register()` 在 521 行，`nimble_port_freertos_init()` 在 531 行 —— 顺序符合要求，不是硬 bug。**

第三方佐证（ESP-IDF v6.0.2，见 `papillon_nest/dependencies.lock` 的 `idf.version: 6.0.2`）：

```c
/* $IDF/components/bt/host/nimble/nimble/nimble/host/src/ble_gatts.c:551-568 */
static bool
ble_gatts_mutable(void)
{
    /* Ensure no active GAP procedures. */
    if (ble_gap_adv_active() ||
        ble_gap_disc_active() ||
        ble_gap_conn_active()) {

        return false;
    }
    ...
```

```c
/* $IDF/.../host/src/ble_gatts.c:3359-3363 */
    ble_hs_lock();
    if (!ble_gatts_mutable()) {
        rc = BLE_HS_EBUSY;
        goto done;
    }
```

`nest_wifi_prov.c:731-735` 甚至预先写了这条失败原因的自解释日志：

```c
        /* BLE_HS_EBUSY here means we were called too late: a GAP procedure
         * (the butterfly scan) is already running, so the service will never
         * appear. Fail loudly instead of shipping a dead provisioning path. */
```

注意注册失败**不是致命的**，`nest_ble_central.c:518-524` 明确注释「Failure is not fatal」，只会丢掉手机配网路径、保留蝴蝶控制路径。这是一个沉默降级点：**如果有一天 `add_svcs` 失败，设备照常启动、日志一句 `(called after a GAP procedure started?)`，没有任何 UI 提示。**

#### A-4 广播里有没有 128 位服务 UUID（OK —— 最关键一条成立）

```c
/* nest_wifi_prov.c:478-492 */
    /* ADV is 31 bytes: flags (3) + one 128-bit service UUID (18) leaves no room
     * for a namable product string, so the name goes in the scan response.
     * The mini program filters on the service UUID (not the name) - the name is
     * for humans, the UUID is for routing. */
    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = &s_service_uuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&fields);
```

使用的 API 是现代形式 `ble_gap_adv_set_fields()`（任务书提到的 `ble_gap_adv_set_data()` 的等价替代品），全仓只有这一处广播写入（grep 结果：`nest_wifi_prov.c:488 / 509 / 531`）。名字放 scan response（`rsp_fields.name`，`:494-497`）。

小程序侧的过滤与此严格对应：

```js
/* wechat_miniprogram/miniprogram/pages/nest-provision/index.js:276-281 */
      const uuids = (device.advertisServiceUUIDs || []).map(normalizeUuid)
      // **只看 UUID，不看名字**：名字给人看，UUID 给程序分流。
      if (!device.deviceId || uuids.indexOf(NEST_PROV_SERVICE_UUID) < 0) {
        return
      }
```

```html
<!-- wechat_miniprogram/miniprogram/pages/nest-provision/index.wxml:28 -->
  <!-- 终端设备：扫描 → 连接 → 断开。列表只收广播里带 9f7d0010 的设备。 -->
```

**明确结论：广播里确实带了 `9f7d0010` 的完整 128 位 UUID（`uuids128_is_complete = 1`），小程序按此过滤可以命中这台 Nest。这一项不是阻塞点。**

⚠️ 但「能广播」≠「广播真的在响」——广播只在 `reconcile_advertising()` 判定 `want = mode && !stop && !client` 时才起，见 §3-D 的生命周期分析。

---

### B. 凭据写入与解析

#### B-5 分片重组（OK）

写回调入口：

```c
/* nest_wifi_prov.c:606-631 */
static int nest_prov_access_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt,
                               void *arg)
{
    ...
    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        if (attr_handle == s_cred_handle) {
            return handle_cred_write(ctxt->om);
        }
        return BLE_ATT_ERR_UNLIKELY;
```

重组主体（`nest_wifi_prov.c:285-387`）。关键分支：

```c
/* nest_wifi_prov.c:306-345（摘录） */
    NEST_PROV_LOCK();

    /* A blob that has sat incomplete past the stale window is abandoned ... */
    if (s_cred_active && t - s_cred_last_ms > NEST_PROV_CHUNK_STALE_MS) {
        ESP_LOGW(TAG, "credential blob timed out after %u byte(s), restarting", (unsigned)s_cred_pos);
        cred_reset_locked();
        s_apply_pending = false;
    }

    if (!s_cred_active) {
        uint8_t total = data[0];
        if (total == 0 || total > NEST_PROV_CRED_MAX_LEN) {
            NEST_PROV_UNLOCK();
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        s_cred_len = total;
        s_cred_pos = 0;
        s_cred_active = true;
        ...
        memcpy(s_cred_buf, &data[1], len - 1);
        s_cred_pos = len - 1;
    } else {
        if (s_cred_pos + len > sizeof(s_cred_buf)) {
            cred_reset_locked();
            NEST_PROV_UNLOCK();
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        memcpy(&s_cred_buf[s_cred_pos], data, len);
        s_cred_pos += len;
    }
    s_cred_last_ms = t;

    bool complete = s_cred_pos >= s_cred_len;
```

与小程序侧（`utils/wifi-cred.js:9, 40-79`）的约定完全一致：**首片 `[1 字节 total][内容...]`，后续片纯内容续接，累计收满 total 字节即算完整。**

完成时的形状校验：

```c
/* nest_wifi_prov.c:364-386 */
    /* Validate the SSID\0PASSWORD shape before reporting success - a malformed
     * blob (dropped chunk) must not be announced as "received" and then leave
     * the phone waiting for a connection that never starts. */
    const char *sep = (const char *)memchr(s_cred_buf, '\0', s_cred_len);
    bool ok = false;
    if (sep) {
        size_t ssid_len = (size_t)(sep - (const char *)s_cred_buf);
        size_t pass_len = s_cred_len - ssid_len - 1;
        ok = ssid_len > 0 && ssid_len < NEST_WIFI_SSID_LEN && pass_len < NEST_WIFI_PASS_LEN;
    }
```

`ssid_len` 从 `memchr` 求出且搜索范围就是 `s_cred_len`，故 `pass_len` 不会 size_t 下溢。**OK。**

#### B-6 MTU（漂移 —— 注释错，代码不错）

全仓 firmware `main/` 无任何 MTU 相关调用（grep `ble_att_set_preferred_mtu|ble_att_mtu|ble_gattc_exchange_mtu|ble_gatts_peer_mtu` → 无命中），gap 事件里只有一条观望式日志：

```c
/* nest_wifi_prov.c:690-692 */
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "mtu updated: %u", event->mtu.value);
        return 0;
```

实际生效值来自 sdkconfig（`= MYNEWT_VAL(BLE_ATT_PREFERRED_MTU)`，`ble_att.c:814`）：

```
sdkconfig:1217   CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=64
sdkconfig.defaults（同值，显式钉）
```

而小程序侧三处写的是 247：

```js
/* index.js:31 */  const BLE_TARGET_MTU = 247
/* index.js:345 */ // MTU 协商：固件端 NimBLE 的 PREFERRED_MTU 已配 247，协商成功时凭据 1 片发完。
/* utils/wifi-cred.js:13 */ // 协商 MTU 247 后凭据可一次性塞进单包 ...（固件端 CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU 已配 247）
```

实际结果：协商落到 `min(247, 64) = 64` → ATT 负载 61 字节。

**是否致命？否。** 因为分片是保守写死的：

```js
/* utils/wifi-cred.js:14 */ const WIFI_CRED_CHUNK_PAYLOAD = 15
/* utils/wifi-cred.js:69-70 */
    // 首片多带 1 字节 total 头，仍控制在单包 ATT 负载内（默认 MTU 23）
    const budget = cursor === 0 ? WIFI_CRED_CHUNK_PAYLOAD + 1 : WIFI_CRED_CHUNK_PAYLOAD
```

15 / 16 字节在 20（默认 MTU 23）和 61（协商后）两种负载下都装得下。**判定为「漂移」而非「缺陷」：注释与事实不符，会在未来有人「按注释优化成整包单发」时炸掉。**

#### B-7 NVS 落盘与连接（OK）

落的确实是 `nest_wifi_connect()`：

```c
/* nest_wifi_prov.c:442-443 */
    ESP_LOGI(TAG, "applying credentials for \"%s\"", ssid);
    esp_err_t ret = nest_wifi_connect(ssid, password);
```

`total_len` 校验、上限、TOCTOU 二次校验：

```c
/* nest_wifi_prov.c:319-323 */  total == 0 || total > NEST_PROV_CRED_MAX_LEN (128)
/* nest_wifi_prov.c:372 */      ok = ssid_len > 0 && ssid_len < NEST_WIFI_SSID_LEN && pass_len < NEST_WIFI_PASS_LEN;
/* nest_wifi_prov.c:413-421 */  BLE host task 期间会被覆写的长度，在 app task 再校验一次，越界丢弃
```

常量对齐：`NEST_PROV_CRED_MAX_LEN 128`（`nest_wifi_prov.c:34`）== `WIFI_CRED_MAX_LEN 128`（`wifi-cred.js:15`）；`NEST_WIFI_SSID_LEN 33 / NEST_WIFI_PASS_LEN 65`（`nest_wifi.h:13-14`）。

**空密码（开放网络）：漂移。** 固件侧 `pass_len < 65` 允许 `pass_len == 0`，`nest_wifi_connect()` 也接受空串：

```c
/* nest_wifi.c:243 */  const char *pass = password ? password : "";
```

但小程序把入口卡死了：

```js
/* utils/wifi-cred.js:19-21 */
function canSubmitWifi(ssid, password) {
  return !!(ssid && password && password.length >= 8)
}
```

结果：**开放 Wi-Fi 今天没法配。**

**非法 UTF-8：未做处理。** `handle_cred_write()` / `apply_pending_credentials()` 全程 `memcpy` 二进制比较，既不校验也不拒绝非法 UTF-8，原样塞进 NVS、`strlcpy` 进 `wifi_config.sta.ssid`。SSID 规范上允许任意字节，此处不算缺陷，记录即可。

#### B-8 失败路径与回收（OK，一处小缺口）

```c
/* nest_wifi_prov.c:43-47 */
/* An unfinished blob older than this is treated as abandoned: the next write
 * starts a fresh blob instead of being appended to the stale one. Without this
 * a single dropped chunk would poison every later attempt until reboot (the
 * butterfly has no such guard because it never sees repeated attempts). */
#define NEST_PROV_CHUNK_STALE_MS 5000
```

- **写入超时**：`:310-316` 陈旧窗口 → `cred_reset_locked()` + 清 `s_apply_pending`。**不会「永远等剩下的字节」。**
- **长度不符**：首片 `:319-323` 拒；续片越界 `:338-342` 复位并拒；形状不符 `:383-385` 拒。
- **中途断开**：`:656-671` 断连处理 **没有动 `s_cred_active / s_cred_len / s_cred_pos`**——

```c
/* nest_wifi_prov.c:656-671 */
    case BLE_GAP_EVENT_DISCONNECT:
        NEST_PROV_LOCK();
        if (event->disconnect.conn.conn_handle != s_conn_handle) {
            NEST_PROV_UNLOCK();
            return 0; /* a butterfly link, not our provisioning client */
        }
        s_conn_handle = 0xFFFF;
        s_client_connected = false;
        s_notify_enabled = false;
        s_adv_on = false;
        /* Fresh window: a retry after a failure must not inherit the elapsed
         * time of the previous attempt. */
        s_mode_start_ms = now_ms();
        NEST_PROV_UNLOCK();
```

> **缺口（轻）**：若小程序断连后在 5 s 内重连并直接续传，新数会被追加到旧的半包上；只有超过 5 s 才会被陈旧机制救回。小程序侧一次会话内 `writeCredChunks` 间隔 50 ms（`index.js:35`），正常不会触发；但用户反复「点下发」可能踩到。

---

### C. 状态回报与 read

#### C-9 `9f7d0012` 四字节载荷（OK）

```c
/* nest_wifi_prov.c:36 */
#define NEST_PROV_RSSI_UNKNOWN 0x7F

/* nest_wifi_prov.c:38-41 */
/* flags byte of the status packet */
#define NEST_PROV_FLAG_CRED_SAVED 0x01    /* bit0: NVS holds a usable credential */
#define NEST_PROV_FLAG_BLOB_RECEIVED 0x02 /* bit1: this blob arrived complete   */
#define NEST_PROV_FLAG_STORE_FAILED 0x04  /* bit2: NVS write failed, no connect */

/* nest_wifi_prov.c:228-237 */
static void build_status_packet(uint8_t out[NEST_PROV_STATUS_LEN])
{
    int8_t rssi = 0;
    bool have_rssi = nest_wifi_get_rssi(&rssi);

    out[0] = effective_state();
    out[1] = flags_snapshot();
    out[2] = have_rssi ? (uint8_t)rssi : NEST_PROV_RSSI_UNKNOWN;
    out[3] = 0;
}
```

| 字节 | 含义 | 取值 |
|------|------|------|
| `out[0]` | Wi-Fi 状态机 | `nest_wifi.h:22-28`：`DISABLED=0 / IDLE=1 / CONNECTING=2 / CONNECTED=3 / FAILED=4`；`effective_state()`（`nest_wifi_prov.c:218-226`）在 `s_forced_failed` 时强制返回 `NEST_WIFI_STATE_FAILED` |
| `out[1]` | flags | `0x01 CRED_SAVED` \| `0x02 BLOB_RECEIVED` \| `0x04 STORE_FAILED`（`:197-216`） |
| `out[2]` | RSSI (dBm) | 有关联时为真值；**未关联哨兵 = `0x7F`（127）**。`nest_wifi_get_rssi()` 在 `s_state != NEST_WIFI_STATE_CONNECTED` 时直接 return false（`nest_wifi.c:223-232`） |
| `out[3]` | reserved | 恒 0 |

自 exempt 掉 MTU 依赖的设计意图写在注释里（`:142-144`）：「Kept at 4 bytes so it fits the default ATT MTU (23 -> 20 bytes) and never depends on MTU negotiation.」

#### C-10 `9f7d0013` 读 SSID（缺陷 · 轻）

```c
/* nest_wifi_prov.c:592-604 */
static int append_ssid(struct os_mbuf *om)
{
    /* While connected the AP SSID; otherwise the last attempted one, which is
     * also what the on-screen overlay shows. Empty is legal - a fresh device
     * has never connected to anything. */
    const char *ssid = nest_wifi_get_ssid();
    size_t len = ssid ? strlen(ssid) : 0;
    if (len == 0) {
        return 0;
    }
    int rc = os_mbuf_append(om, ssid, (uint16_t)len);
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}
```

- 返回来源：`nest_wifi_get_ssid()` → `s_active_ssid`（`nest_wifi.c:218-221`），静态数组初值全 0，**未配网时是空串**；`len == 0` 时返回空包（非错误码）。
- `s_active_ssid` 只在 `nest_wifi_forget()` 时被清空（`nest_wifi.c:319`），配网失败后仍保留上次尝试的 SSID — 与注释一致。
- **未做 UTF-8 截断处理。** 对照 `nest_wifi.c` 已实现的工具函数：

```c
/* nest_wifi.c:338-340 */
/* Drop an incomplete UTF-8 sequence left at the end by an SSID truncation,
 * otherwise LVGL renders a stray byte as a missing glyph (looks like mojibake). */
static void trim_partial_utf8(char *s)
```

`trim_partial_utf8` 是 `static`，只在扫描路径 `:465` 被调用，`append_ssid()` 用的是裸 `strlen` + `os_mbuf_append`。**判定为缺陷（轻）**：32 字节 SSID 被 UTF-8 多字节字符截断时，读到的尾部是残缺序列。缓解事实：小程序当前根本不发现 `9f7d0013`（`index.js:409-410` 只找 `0011`/`0012`），所以今天无用户可见症状。

---

### D. 生命周期与并发

#### D-11 `set_mode()` 副作用与 `poll()` 闭环（OK）

```c
/* nest_wifi_prov.c:744-758 */
void nest_wifi_prov_set_mode(bool enabled)
{
    NEST_PROV_LOCK();
    if (s_mode == enabled) {
        NEST_PROV_UNLOCK();
        return;
    }
    s_mode = enabled;
    /* Entering provisioning mode clears the previous window: a fresh open must
     * always be able to advertise, even right after a success or a timeout. */
    s_adv_stop = false;
    s_mode_start_ms = now_ms();
    NEST_PROV_UNLOCK();
    ESP_LOGI(TAG, "provisioning mode %s", enabled ? "on" : "off");
}
```

副作用只有三个：置 `s_mode`、清 `s_adv_stop`、重置 `s_mode_start_ms`。**注意：同值幂等且直接 return（`:747-750`）—— 意味着「再调一次 `set_mode(true)`」无法用来续命或复原。**

`poll()` 闭环（`nest_wifi_prov.c:760-791`）：`apply_pending_credentials()` → 状态变化置 dirty → `push_status()` → `reconcile_advertising()`。调用点唯一（`app_main.c:984`），每主循环一次。

调用方确认：

```c
/* nest_wifi_ui.c:1006-1010 */
    /* Opening the overlay IS entering provisioning mode: the BLE advertisement
     * that lets the mini program find the terminal follows this flag. ... */
    nest_wifi_prov_set_mode(true);
```
```c
/* nest_wifi_ui.c:1025-1027 */
    /* Both exit paths must leave provisioning mode, otherwise a failed lock
     * would leave the terminal advertising indefinitely. */
    nest_wifi_prov_set_mode(false);
```

**广告窗口 reconciliation（`nest_wifi_prov.c:548-579`）里藏着一个沉默停止点：**

```c
/* nest_wifi_prov.c:564-578 */
    if (mode && !stop && !client && now_ms() - started > NEST_PROV_ADV_TIMEOUT_MS) {
        ESP_LOGW(TAG, "provisioning window expired after %d s; reopen Wi-Fi setup to retry",
                 NEST_PROV_ADV_TIMEOUT_MS / 1000);
        NEST_PROV_LOCK();
        s_adv_stop = true;
        NEST_PROV_UNLOCK();
        stop = true;
    }

    bool want = mode && !stop && !client;
```

`NEST_PROV_ADV_TIMEOUT_MS = 180000`（`:52`）。**180 s 无客户端连接即永久停播，唯一的复原手段是「关掉 overlay 再打开」**（因为 `set_mode(true)` 幂等 return，必须经历 `false → true` 的跳变才会清 `s_adv_stop`）。

#### D-12 role 配置双开（OK）

```
sdkconfig:1148   CONFIG_BT_NIMBLE_ROLE_CENTRAL=y
sdkconfig:1149   CONFIG_BT_NIMBLE_ROLE_PERIPHERAL=y
sdkconfig:1150   CONFIG_BT_NIMBLE_ROLE_BROADCASTER=y
sdkconfig:1151   CONFIG_BT_NIMBLE_ROLE_OBSERVER=y
sdkconfig:1201   CONFIG_BT_NIMBLE_MAX_CONNECTIONS=4
```

GATT server / client 也都在（`sdkconfig:1153 / 1155`）。`sdkconfig.defaults` 显式把外设两角色钉住了，并给了理由：

```
# Peripheral + broadcaster are the provisioning half of the multi-role setup.
# They default to y, but the central/observer roles are pinned here, so pin
# these too - otherwise a future NimBLE default change silently removes the
# ability to be a GATT server.
CONFIG_BT_NIMBLE_ROLE_PERIPHERAL=y
CONFIG_BT_NIMBLE_ROLE_BROADCASTER=y
```

连接预算注释（`sdkconfig.defaults`）：「devices + 1，MAX_DEVICES=9 时配 4」。⚠️ 这里有个自相矛盾：`CONFIG_PAPILLON_NEST_MAX_DEVICES=9` 但 `MAX_CONNECTIONS=4`，注释声称要「9 + 1」，实际只有 4。**蝴蝶连满 4 台就会把小程序挡在 GATT server 之外**——属于配置与注释不符的漂移，非本次主线，记录备查。

补充核对（避免误判）：`CONFIG_BT_NIMBLE_HOST_ALLOW_CONNECT_WITH_SCAN` 未开（`sdkconfig:1198`），但该宏在 NimBLE 里只用于中心角色的连接创建路径：

```c
/* $IDF/.../host/src/ble_gap.c:8084  ble_gap_ext_connect */
/* $IDF/.../host/src/ble_gap.c:8267  ble_gap_connect */
#if !MYNEWT_VAL(BLE_HOST_ALLOW_CONNECT_WITH_SCAN)
    if (ble_gap_disc_active()) {
        rc = BLE_HS_EBUSY;
        goto done;
    }
#endif
```

而 `ble_gap_adv_start()`（`:4329`）内部没有这条检查。**所以扫描不会让 `ble_gap_adv_start()` 失败，也不阻止手机作为中心连进来。** 真正的问题是 radio 时间片争抢，见 §5。

#### D-13 配网成功后（缺陷）

成功时对得起自己的注释：

```c
/* nest_wifi_prov.c:774-780 */
        if (state == NEST_WIFI_STATE_CONNECTED) {
            /* Provisioned: keep the advertisement off until the overlay is
             * reopened. Failing states keep it on so the phone can retry. */
            s_adv_stop = true;
            s_forced_failed = false;
            s_store_failed = false;
        }
```

但 **「reopen the overlay」这条路本身是堵死的**：

1. 成功 → `apply_pending_credentials()` 已在写入前自我关闭 overlay：

```c
/* nest_wifi_prov.c:434-440 */
    /* One driver at a time: the phone now owns the flow, so retire the
     * on-screen overlay (which also drops provisioning mode and stops
     * advertising). ... */
    if (nest_wifi_ui_is_open()) {
        nest_wifi_ui_close();
    }
```
`nest_wifi_ui_close()` → `nest_wifi_prov_set_mode(false)`（`nest_wifi_ui.c:1027`）→ `want` 恒假 → 停播。
2. 想再开 overlay → 只有 `app_main.c:519` 这一条路，且要过 `nest_radio_coex_on_icon_tap()`：
```c
/* nest_radio_coex.c:423-439 */
    if (!nest_radio_coex_has_credentials()) {
        return NEST_COEX_TAP_START_PROVISIONING;
    }
    if (nest_wifi_is_connected()) {
        return NEST_COEX_TAP_SHOW_STATUS;
    }
    ...
    return NEST_COEX_TAP_TRY_RECONNECT;
```
3. `nest_radio_coex_has_credentials()` == `nest_wifi_has_saved_credentials()`（`nest_radio_coex.c:442-445`）== NVS 里有 SSID+PASS（`nest_wifi.c:298-303`）。
4. 而 `nest_wifi_connect()` **第一件事就是写 NVS**（`nest_wifi.c:246-258`），写成功后才拨号。

> **结论：二次连接改 Wi-Fi = 不可能。** 唯一的自救口是把 overlay 里那个「忘记网络」按出来（`nest_wifi_ui.c:705-713` 调 `nest_wifi_forget()`），而 overlay 同样打不开 —— 死循环。整机恢复只能靠擦 NVS。

---

### E. 与 T07 `nest_radio_coex` 的交互

#### E-14 PROVISIONING 态未接线（未接线 —— 成立）

```c
/* nest_radio_coex.c:282-288 */
    case NEST_COEX_PROVISIONING:
        s_provision_elapsed_ms += dt_ms;
        if (s_provision_elapsed_ms >= NEST_COEX_PROVISION_TIMEOUT_MS) {
            ESP_LOGW(TAG, "provisioning timed out (%u s)", (unsigned)(NEST_COEX_PROVISION_TIMEOUT_MS / 1000UL));
            nest_radio_coex_exit_provisioning(false);
        }
        break;
```

全仓 `main/` 调用点 grep 结果：

```
main/nest_radio_coex.h:59:   esp_err_t nest_radio_coex_enter_provisioning(void);
main/nest_radio_coex.c:361:  esp_err_t nest_radio_coex_enter_provisioning(void)
main/nest_radio_coex.c:286:  nest_radio_coex_exit_provisioning(false);   ← 唯一 exit，来自超时分支自身
main/nest_radio_coex.c:375:  void nest_radio_coex_exit_provisioning(bool success)
main/app_main.c:517:         switch (nest_radio_coex_on_icon_tap()) {
```

任务书的判断成立：`app_main.c:517` 的图标点击 → `NEST_COEX_TAP_START_PROVISIONING` → 直接 `nest_wifi_ui_open();`（`app_main.c:518-520`），**中间没有任何 `nest_radio_coex_enter_provisioning()` 调用**。`enter_provisioning()` 在整个工程里**零调用者**。

后果（都不改代码，只记录）：
- `NEST_COEX_PROVISIONING` 态、180 s 超时（`nest_radio_coex.c:32`）、成功后的那次 SNTP 跟随同步（`nest_radio_coex.c:381-383`）**全部不可达**。
- `nest_radio_coex_set_audio()` 的「配网优先于音频省电」分支（`nest_radio_coex.c:327-332`）永远不会生效——在 MUSIC/RHYTHM 页面点 Wi-Fi 图标，走的是 `NEST_COEX_TAP_SHOW_STATUS`（`nest_radio_coex.c:429-437`，受 `NEST_COEX_AUDIO_TAP_PROV_ALLOWED=0` 门控），连 overlay 都打不开。
- 配网期间 radio 仲裁缺失：没有任何模块知道「现在正在配网」。

#### E-15 注释漂移（漂移 —— 记录，不改）

```c
/* nest_radio_coex.h:27 */
    NEST_COEX_PROVISIONING,    /* one-shot SoftAP provisioning (T06)       */
```

以及：

```c
/* nest_radio_coex.c:327-328 */
    /* §4.2: provisioning outranks audio power saving. Dropping SoftAP mid-session
     * would throw away credentials the phone has already typed. */
```

实际实现是 BLE GATT peripheral（`nest_wifi_prov.c`），`main/` 内没有任何 SoftAP / `wifi_prov_mgr` 使用。**记为文档漂移，本次不修改。**

---

### F. 缺失物

#### F-16 `docs/phase4_ble_provisioning.md`（未找到 —— 确认）

两处引用：

```c
/* nest_wifi_prov.h:12-16 */
/* Phase 4 - BLE provisioning channel (papillon_nest <-> WeChat mini program).
 * ...
 * See docs/phase4_ble_provisioning.md.
```
```c
/* nest_wifi_ui.c:1006-1009 */
    /* Opening the overlay IS entering provisioning mode: ... (phase4 docs §5). */
```

验证：

```
$ ls docs/phase4_ble_provisioning.md              → No such file or directory
$ ls papillon_nest/docs/phase4_ble_provisioning.md → No such file or directory
$ find . -name "phase4_ble_provisioning*"         → 无输出
```

`sdkconfig.defaults` 里也引用了同一路径：`# BLE provisioning (docs/phase4_ble_provisioning.md): ...`。

**影响：**
1. 这份 Feature 的「协议真相源」只存在于源码注释里。`.h:18-21` 的线格式、`.h:39-49` 的注册顺序约束、`nest_wifi_ui.c:1009` 的 §5 互斥约定，**没有任何可执行或可校验的载体**。
2. 小程序侧已把兼容事实转移到一个可执行真相源（`utils/wifi-cred.js:1-9`：「humble 与终端共用 / 格式一旦分叉症状是设备把 SSID 首字节当总长」），固件侧没有对等物——**两侧不对称**。
3. 本次审计中出现的 2 处事实漂移（MTU 247 vs 64、`PROVISIONING = SoftAP`）都是「注释无外部校验」的直接产物。

---

## 4. 阻塞清单（按严重度排序）

| 级别 | # | 问题 | 不修会怎样 |
|------|---|------|-----------|
| **P0** | 13+7+11 | **NVS 门禁锁死配网入口**：`nest_wifi_connect()` 先写 NVS（`:251`），`on_icon_tap()` 以「有无凭据」为门禁（`:423`），而 `apply_pending_credentials()` 又自己关 overlay（`:438-439`）。三者叠加：一旦设备拿到过凭据，**配网 UI 永远打不开 → 永不广播 → 小程序永远扫不到** | 首次密码输错 = 设备变砖（只能擦 NVS）；成功配网后也无法改 Wi-Fi。这是本次审计唯一的「不可逆」缺陷 |
| **P0** | 14 | **`nest_radio_coex_enter_provisioning()` 零调用者** | 新落地的 PROVISIONING 态、180 s 超时回收、配网优先于音频的仲裁、成功后的 SNTP 跟随同步全部死代码；配网期间无 radio 仲裁；MUSIC/RHYTHM 页下点 Wi-Fi 图标只显示状态、无法配网 |
| **P1** | D-11 | **180 s 广告窗口静默过期且不可自恢复**：`s_adv_stop` 只能在 `set_mode()` 的 `false→true` 跳变时清（`nest_wifi_prov.c:747-756`），而 `want` 判定含 `!stop`（`:573`） | 用户开完 overlay 去拿手机、超过 3 分钟 → 广播没了、UI 无任何提示；必须「关掉再打开」。真机演示/评测场景下极易踩 |
| **P1** | §5 | **蝴蝶扫描 100 % 占空 vs 可连接广播**：`itvl == window == 0x0010` 且 `BLE_HS_FOREVER`（`nest_ble_central.c:560-569`） | 广播包只能在扫描间隙插空，微信侧发现延迟显著、10 s 连接超时（`index.js:32`）概率上升；连接后 Wi-Fi 扫描/关联期间更易掉线 |
| **P2** | 10 | `9f7d0013` 未做 `trim_partial_utf8`（对比 `nest_wifi.c:340/465`） | 中文 SSID 被 32 字节截断时，读出残缺 UTF-8。当前小程序不读该特征，暂不可见 |
| **P2** | 8 | 断连不清 `s_cred_active`（`nest_wifi_prov.c:656-671` 只动连接态） | 5 s 内重连续传会把新数追加到旧半包上，产生难以复现的脏凭据 |
| **P3** | 6 | MTU 注释 247 vs 实际 64（`wifi-cred.js:13` / `index.js:345` vs `sdkconfig:1217`） | 当前无害（分片保守）；但按注释「优化」成整包单发会立刻炸 |
| **P3** | 7 | 开放网络配不了（`wifi-cred.js:19-21` 强密码 ≥8） | 无密码热点无法配网 |
| **P3** | 15 | `nest_radio_coex.h:27` 注释仍是 "one-shot SoftAP provisioning" | 误导后续维护者；不改 |
| **P3** | 16 | `docs/phase4_ble_provisioning.md` 不存在 | 协议真相源缺失，注释漂移无外部校验（已产出 2 处） |
| **P3** | D-12 附 | `MAX_DEVICES=9` 但 `MAX_CONNECTIONS=4`，注释却称「devices + 1」 | 蝴蝶连满 4 台后小程序无法连接 GATT server |

---

## 5. 给「双通道并存」的输入：SoftAP 进来需要在哪些点做互斥

以下均为**建议位置**，不含任何代码改动。坐标系：BLE 通道为「协议层已通、生命周期层已锁死」，SoftAP 进来时必须先在生命周期层与 BLE 对齐，否则两条路会互相遮掩对方的失败。

### 5.1 配网态仲裁（最优先）

**唯一入口点建议：把 decret put on `nest_radio_coex` 作为总线，而不是让 UI 直接决策。**

| 位置 | 现状 | 建议 |
|------|------|------|
| `nest_radio_coex.c:361` `nest_radio_coex_enter_provisioning()` | 零调用者（见 E-14） | 升级为「进入配网态」的唯一收口，接受一个 channel 参数（BLE / SOFTAP）。任何旁路配网都必须从这里进，否则 `NEST_COEX_PROVISIONING` 继续是死的 |
| `nest_radio_coex.c:414` `nest_radio_coex_on_icon_tap()` | `:423` 用「NVS 有无凭据」判定能否配网 | **这是 P0 的根**。新增一条「强制配网」通道（例如 overlay 内的「更换网络」按钮、或长按/组合手势），产出 `NEST_COEX_TAP_START_PROVISIONING` 而不看 `has_credentials`。否则两种 SoftAP/BLE 通道都继承同一个锁死缺陷 |
| `nest_radio_coex.c:427` `nest_wifi_is_connected() → TAP_SHOW_STATUS` | 连着就只显示状态 | 应改为「显示状态 + 提供进入配网的出口」，否则「连着 A 想换成 B」无论哪条通道都做不到 |
| `nest_radio_coex.c:429-437` `s_state == NEST_COEX_AUDIO` 分支 | 受 `NEST_COEX_AUDIO_TAP_PROV_ALLOWED=0` 门控（`:53`），永远 return SHOW_STATUS | SoftAP 的 radio 占用远大于 BLE advertizing，进入音频 scope 时的判据必须重算（H7-M6 实测），不能沿用 BLE 那套门控 |
| `nest_radio_coex.c:282-288` PROVISIONING 超时 | 180 s，只对挤占 radio 的路径有意义 | SoftAP 的合理窗口通常更长（冻结手册 §4.2 的 `wifi_prov_mgr` 默认无 timeout）。建议超时值随 channel 走，而不是一个常量 |

**互斥语义建议（一句话）：同一时刻只允许一个 channel 处于 active provisioning；第二个请求必须显式抢占并先 `exit_provisioning(first, false)`。**

### 5.2 Wi-Fi radio 占用

| 位置 | 现状 | 建议 |
|------|------|------|
| `nest_wifi_prov.c:472-527` `start_advertising()` / `:529-542` `stop_advertising()` | BLE 通道唯一的 radio 申请点 | SoftAP 的 `wifi_prov_mgr_start_provisioning()` 必须与之排他。建议在 `nest_radio_coex` 里加一个「谁持有 STA/AP 配置权」的所有权标记，`nest_wifi_prov.c:443` 的 `nest_wifi_connect()` 前置检查它 |
| `nest_wifi.c:238-272` `nest_wifi_connect()` | 无 channel 概念，谁都能调 | 与上述所有权标记联动。当前 BLE 通道已经用「关 overlay」来避免 screen/phone 同抢（`nest_wifi_prov.c:434-440`），SoftAP 通道需要一个对等的、位于同一层的互斥，而不是各自为政 |
| `nest_radio_coex.c:133-144` `enter_sync()` | 成功后 SOFTAP 与 BLE 都想「立刻同步一次」 | 必须去抖：两条通道都在成功回调里调 `exit_provisioning(true)` → `enter_sync()`（`:381-383`）会产生重复 SYNC 窗口 |
| `sdkconfig.defaults` `CONFIG_BT_NIMBLE_MAX_CONNECTIONS=4` +  butterfly 扫描占空（`nest_ble_central.c:560-569`） | 100 % 占空扫描 | SoftAP 期间 Wi-Fi radio 满负荷，BLE 扫描应该降级（拉长 interval / 停 scan）。**建议在 `nest_radio_coex_enter_provisioning(SOFTAP)` 里顺势停掉 `nest_ble_central_start_scan()`（`nest_ble_central.c:535`）**，这是目前唯一能腾出干净 radio 的手段，也顺带修掉 P1 的争抢问题 |
| `nest_wifi_prov.c:509` `ble_gap_adv_start(..., BLE_HS_FOREVER, ...)` | 无限广播 | SoftAP 期间必须退让；反之亦然。建议把 adv 的启停完全交给 `nest_radio_coex`，`nest_wifi_prov.c:548-579` 的 `reconcile_advertising()` 只做执行、不做仲裁 |

### 5.3 UI 呈现

| 位置 | 现状 | 建议 |
|------|------|------|
| `nest_wifi_ui.c:1010 / 1027` `set_mode(true/false)` | 「overlay 打开」== 「配网模式」，BLE 通道的充要条件 | 这是「双通道」最大的语义债。`set_mode()` 的语义要从「overlay 开了」改成「配网态 active」，由 `nest_radio_coex` 驱动，而不是由 overlay 的显隐驱动 |
| `nest_wifi_ui.c:967` `nest_wifi_ui_open()` | 唯一发起者：`app_main.c:519` | SoftAP 需要一个**不同的视觉容器**（通常是二维码 + 状态），不应复用 Wi-Fi 列表 overlay。建议新增入口并让 `nest_wifi_ui.c:1010` 的 `set_mode(true)` 不再是 BLE 广播的唯一开关 |
| `nest_wifi_ui.c:694-714` `handle_hit_locked()` 的 `WF_HIT_FORGET` | 唯一的凭据擦除口，但只在 overlay 内可达 | **必须提到 overlay 之外**（或在 `app_main.c:517` 的 tap 分支里对「凭据存在」也给出进入配网的路径），否则 P0 无解——两条通道都一样 |
| `nest_wifi_prov.c:438-440` `apply_pending_credentials()` 自关 overlay | 「phone 抢过驾驶权」的写法 | SoftAP 通道的成功回调如果有对标写法，同样要改成「通知 `nest_radio_coex` 退配网态」，而不是关闭具体某个 UI |

---

## 6. 审计过程说明

- 全程只读；未修改任何仓库文件，未执行 `git add/commit/checkout`。产物仅本报告。
- 所有行号为本次读取时的实际行号（对应工作区 HEAD 状态；`nest_wifi_prov.{c,h}`、`nest_wifi_ui.c`、`app_main.c`、`nest_ble_central.c`、`nest_radio_coex.{c,h}`、`nest_wifi.{c,h}`、`sdkconfig`、`sdkconfig.defaults` 均为当前磁盘内容）。
- 第三方源码引用自本机 `~/.espressif/v6.0.2/esp-idf`（`papillon_nest/dependencies.lock` 声明 `idf.version: 6.0.2`）。
- 用户要求辐射到的冻结手册 `docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md` 未被读取也未被修改（Team-lead 专属）。
