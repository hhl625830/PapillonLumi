# Phase 4 — BLE 配网通道（papillon_nest ↔ 小程序）

> 命名：电子蝴蝶 = **papillon-wing**（ESP32-C3）；终端 = **papillon_nest**（ESP32-S3）。本文只讲终端。
> 目标：**小程序与 papillon_nest 唯一的交集 = 通过蓝牙给它配网**。除此之外两者互不相干。
> 前提：papillon_nest 的 Wi-Fi 栈已完成（`nest_wifi.c` 五态状态机 + NVS 凭据 + SNTP），
> 屏上配网 `nest_wifi_ui.c` 已在跑（入口 `main/app_main.c:213`）。
> 本文只覆盖 **BLE 通道**，不含终端的联网业务。

---

## 1. 范围与边界

**做什么**：小程序把 SSID / 密码通过 BLE 写进终端，并读到「连上了 / 没连上」。

**不做什么**：
- 不做终端的 OTA（终端自己联网拉固件，与小程序无关）
- 不做灯效 / 音乐 / 温湿度（那些是蝴蝶的功能）
- 不复用蝴蝶的服务 `9f7d0001`

**为什么不复用蝴蝶的服务**：小程序连上终端后要走的逻辑与蝴蝶**完全不同** —— 不读 20 字节状态包
（那个包的字段是蝴蝶的 mode/brightness/LED/温湿度）、不显示温湿度仪表、不触发 OTA、不做固件版本比对。
硬套会在小程序侧炸出一堆「终端模式下这个字段无意义」的特判。**独立服务是干净的。**

**复用什么**：**凭据的字节格式与分片协议**。终端沿用蝴蝶的 `[总长]SSID\0PASSWORD` 分片写法，
于是小程序侧组装凭据的那段代码零改动（只换 serviceId / characteristicId），
终端侧的 blob 重组逻辑可直接照搬 `papillon-wing/main/papillon_ble.c` 的 `s_wifi_cred_buf` 那一段。

---

## 2. GATT 服务定义

沿用蝴蝶的 UUID 家族（前缀 `9f7d` + 同一 tail），另起序号段 `001x`，与蝴蝶的 `000x` 不重叠：

| 角色 | UUID | 属性 | 载荷 |
|---|---|---|---|
| Service | `9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001` | — | — |
| 凭据写入 | `9f7d0011-3d5a-4f6b-9f8d-8b6f3a2c0001` | write / write-no-response | `[总长]SSID\0PASSWORD` 分片 |
| 配网状态 | `9f7d0012-3d5a-4f6b-9f8d-8b6f3a2c0001` | notify + read | 4 字节（见下）|
| 当前 SSID | `9f7d0013-3d5a-4f6b-9f8d-8b6f3a2c0001` | read | UTF-8 变长（**v1 可缓做**）|

### 2.1 凭据写入 `9f7d0011`

- 最长 `1 + 32 + 1 + 64 = 98` 字节。
- 终端 `CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=64` → ATT 载荷 61 字节 → **2 片发完**。
- 首片首字节 = 总长；余下为 `SSID\0PASSWORD`。**与蝴蝶逐字节相同。**

### 2.2 配网状态 `9f7d0012`（4 字节）

| 偏移 | 字段 | 含义 |
|---|---|---|
| `[0]` | `state` | 直接透传 `nest_wifi_state_t`：0 DISABLED / 1 IDLE(未配置) / 2 CONNECTING / 3 CONNECTED / 4 FAILED |
| `[1]` | `flags` | bit0 = 有已保存凭据（`nest_wifi_has_saved_credentials()`）<br>bit1 = 本次 blob 已完整接收<br>bit2 = 凭据**未能**存入 NVS（`nest_wifi_error_is_storage()`）<br>bit3..7 保留 |
| `[2]` | `rssi` | int8，`0x7F` = 未知 |
| `[3]` | — | 保留 |

**为什么只放 4 字节**：默认 MTU 23（ATT 载荷 20）也能一次送达，不必依赖 MTU 协商。
SSID 这类长内容走 `9f7d0013` 单独读，不塞进 notify。

**推的时机**：连接建立后立刻推一次；之后 `state` 每变化即推（`nest_wifi_get_state()` 在
`main/app_main.c:394` 已经在轮询比对，可复用同一个变化点）。

---

## 3. 时序

```
小程序                                     终端 nest
  │                                            │
  │◀──── 广播 9f7d0010 ────────────────────────│  ← 仅在配网模式下广播
  │──── createBLEConnection ──────────────────▶│
  │──── 订阅 9f7d0012 notify ─────────────────▶│
  │◀──── 0012: state=1 未配置 ─────────────────│
  │──── 写 9f7d0011 [len]SSID\0PASSWORD ──────▶│  （分片）
  │                                            │  nest_wifi_connect()
  │                                            │   ├─ 存 NVS
  │                                            │   └─ 关联 AP
  │◀──── 0012: state=2 连接中 ─────────────────│
  │◀──── 0012: state=3 已联网 + RSSI ──────────│
  │──── disconnect ───────────────────────────▶│
```

**失败分支**：`state=4`。`flags.bit2` 区分两种失败 ——

- `bit2=0` → 密码错 / 信号差（连接失败，但凭据存住了）
- `bit2=1` → 凭据**没能存进 NVS**（`nest_wifi_connect()` 返回 `ESP_ERR_NVS_*`，**没有发起连接**）

这两者必须分开报，否则用户会以为「密码错了」而反复重输。

---

## 4. 固件侧改动清单（已落地）

| 文件 | 改动 |
|---|---|
| `main/nest_wifi_prov.c` / `.h` | **新增**。GATT 服务表 + GAP 设备名注册、凭据 blob 重组、状态 notify、按需广播。 |
| `main/nest_ble_central.c` | 在 `ble_svc_gatt_init()` 之后、`nimble_port_freertos_init()` **之前**调 `nest_wifi_prov_ble_register()`（原因见 §4.1）。另加 `nest_ble_central_own_addr_type()` 供广播使用。 |
| `main/nest_wifi_ui.c` | `open()` → `nest_wifi_prov_set_mode(true)`；`close()` → `set_mode(false)`。**配网模式 = 覆盖层打开**，两条路同一个入口。 |
| `main/nest_wifi.c` / `.h` | 新增 `nest_wifi_get_rssi(int8_t *)`（状态包第 2 字节用）。 |
| `main/app_main.c` | 主循环里调 `nest_wifi_prov_poll()`。 |
| `main/CMakeLists.txt` | SRCS 加 `nest_wifi_prov.c`。 |
| `sdkconfig` / `sdkconfig.defaults` | `BT_NIMBLE_MAX_CONNECTIONS` 3 → **4**；显式钉住 `ROLE_PERIPHERAL` / `ROLE_BROADCASTER`。 |

**不用新增**：`nest_wifi.c` 的连接/存储/状态机全部现成，BLE 配网只是它的又一个调用方
（与 `nest_wifi_ui.c` 平级）。

### 4.1 三条硬约束（都是踩过才知道的）

**① 服务必须在 host 启动前注册，没有第二次机会。**
`ble_gatts_add_svcs()` 在 `ble_gatts_mutable()` 为假时返回 `BLE_HS_EBUSY`，而那个判据是
「**没有活跃的 GAP 过程、也没有已建立的连接**」（`nimble/host/src/ble_gatts.c`）——
不是「有没 start 过」。`nest_ble_central` 的 on-sync 钩子会**立刻开始扫描**，所以
`nest_ble_central_init()` 里 `nimble_port_freertos_init()` 之前是唯一窗口。
放在 app_main 里在 `nest_ble_central_init()` 之后调 = 静默失败（服务永远不出现在 GATT 库里）。
`nest_wifi_prov_ble_register()` 遇到 `EBUSY` 会把这句话打进日志，不静默。

**② 凭据写入特征必须排在小程序能收到 notify 的第一个**。
微信小程序有个兼容问题：一个服务里**第一个**支持 notify/read 的特征，其数据可能进不了
`onBLECharacteristicValueChange`。所以 `9f7d0011`（只写）排第一、`9f7d0012`（notify+read）排第二
—— 与 `papillon_ble.c` 里 COMMAND/STATUS 的排法同一个道理。**别按序号直觉重排。**

**③ 锁的顺序：持模块锁时绝不调 NimBLE。**
否则和 host 任务反序死锁（host 任务：持 host 锁 → 要模块锁；app 任务：持模块锁 → 要 host 锁）。
`push_status()` / `start_advertising()` / `stop_advertising()` 都是 **先取快照、放锁、再调 NimBLE**。

### 4.2 与规格不同的两处实现决定

- **凭据只在 app 任务落地**（不是 BLE 回调里）。`nest_wifi_connect()` 要写 NVS，在 NimBLE host
  任务里做会 stall 蓝牙时序 —— 蝴蝶那边为此专门把落盘推到 OTA 任务（`papillon_ble.c` 头部注释）。
  这里用**标志 + 主循环 poll** 达到同样效果，不需要新任务。
- **多两道兜底**（蝴蝶没有，因为它不会反复重试）：
  - **残包超时**：一个 blob 5 s 没凑齐就作废，下一次写入当新 blob 的头 —— 否则掉一片就永久污染后续所有尝试。
  - **forced-failed**：`start_connect()` 会先把状态机推到 CONNECTING 再动驱动，若 `esp_wifi_set_config/
    connect` 当场失败，状态机会**停在 CONNECTING**，手机就会一直等。这种「连接调用本身失败」由 prov 层
    自己报 FAILED（不动 `nest_wifi.c` 的状态所有权）。


---

## 5. 广播策略：必须按需开，不要常开

三个理由：

1. **安全** —— 常开广播意味着谁扫到谁就能改你的 Wi-Fi。
2. **射频** —— 终端同时要 scan（找蝴蝶，`nest_ble_central_start_scan`）+ advertise。扫描占空比高会
   压缩广播被听到的概率，两边互相拖。
3. **功耗** —— 终端虽是市电，但常开广播没有收益。

**建议**：进入配网模式才广播，且**与屏上 `nest_wifi_ui` 共用同一个入口** —— 用户点「Wi-Fi 设置」时
同时打开屏上覆盖层 + 开始广播。配网成功或超时后停止广播。

**顺带收益**：这样「屏上配网」与「手机配网」的竞态从根上消失了（同一时刻只有一条路径在跑），
`nest_wifi_ui_close()` 那一步也就变成纯粹的兜底。

### 5.1 实际实现（三档停止条件）

广播的生命周期**完全由覆盖层驱动**，`nest_wifi_prov` 只做对账（`s_adv_on` ↔ 期望值），不在事件里
开关射频 —— 事件回调里直接启停会让「谁最后动手」变得不可推理：

| 停止条件 | 说明 |
|---|---|
| 覆盖层关闭 | 唯一的正常出口。用户在设备前，物理在场即是权限。 |
| 凭据到达 | 手机上写完凭据后，`apply_pending_credentials()` 会 `nest_wifi_ui_close()` —— 于是配网模式一并退出、广播随之停。比「配网成功后」更早一步，但它把「一次配网只有一个驱动方」这条规则落到了实处，否则屏上点击会覆盖手机刚下的参数。 |
| 超时 180 s | 只在「覆盖层开着且从没有手机连上来」时计时。手机每断开一次就重新计时，所以失败后重试不会被上一轮的时间惩罚。 |

**失败（`state=4`）不停广播** —— 此时手机通常还连着，可以直接重输密码；断开后也留着重连的窗口。
**成功（`state=3`）停广播**，直到用户重新打开 Wi-Fi 设置。

---

## 6. 必须调整的配置（已落地）

| 配置 | 改前 | 改成 | 为什么 |
|---|---|---|---|
| `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` | `3` | **`4`** | 终端要同时当 central（`MAX_DEVICES`=3 只蝴蝶）**和** peripheral（1 台手机）。3 的话两只蝴蝶就把小程序挡在门外了。控制器侧够用：`BT_CTRL_BLE_MAX_ACT=6`。 |
| `CONFIG_BT_NIMBLE_MAX_BONDS` | `3` | 不动 | 配网**不启用配对/绑定**（`ble_hs_cfg.sm_io_cap = NO_INPUT_OUTPUT`、不开 bonding），小程序也不会去 bond，所以不占 bond 槽。 |
| GAP 设备名 | NimBLE 默认 `nimble` | `PAPILLON-NEST-XXXXXX` | `ble_svc_gap_device_name_set()`，带 MAC 后缀以便同时扫到两台终端时分得清。 |
| `ROLE_PERIPHERAL` / `ROLE_BROADCASTER` | 靠 Kconfig 默认 `y` | 写进 `sdkconfig.defaults` | 中央/观察者角色被显式钉住了，这两个也钉住 —— 否则将来 NimBLE 改默认值会**静默**去掉当 GATT server 的能力。 |

**名字与路由**：ADV 包 31 字节放不下「flags(3) + 128 位服务 UUID(18) + 完整名字」，所以
**UUID 放 ADV、完整名字放 scan response**。小程序按 **UUID** 分流、按名字给人看。
⚠️ 因此 `index.js` 的蝴蝶扫描判据必须排除终端服务 UUID（见 §7），否则 `PAPILLON-` 前缀会让
终端被当成蝴蝶收进 session 列表。

---

## 7. 小程序侧

**新增独立页面** `pages/nest-provision/`。理由：`index.js` 已 5000+ 行，且终端与蝴蝶的 session
体系（状态包解析、OTA、温湿度、连接历史）**零交集**，塞进去只会互相污染。

- **扫描**：终端配网页自己做 `startBluetoothDevicesDiscovery`，按 `advertisServiceUUIDs` 命中
  `9f7d0010` 过滤 —— 连接前就能确定「这是终端」，不需要连上再问。
- ⚠️ **`index.js` 的蝴蝶扫描会误收终端**：`handleDeviceFound`（`index.js:3517`）的判据是
  `looksLikePapillonName(name) || serviceUuids.indexOf(SERVICE_UUID) >= 0`，而
  `looksLikePapillonName`（`index.js:653`）会命中**任何** `PAPILLON-*`。若终端也叫
  `PAPILLON-NEST`，它会以「蝴蝶」身份进 session 列表，然后所有蝴蝶逻辑在一个没有状态包的设备上乱跑。
  **修法（一行）**：过滤条件追加 `&& serviceUuids.indexOf(NEST_SERVICE_UUID) < 0`。
  原则：**名字给人看，UUID 给程序分流。**

---

## 8. 映射到已有的配网状态行

可复用 08 那颗配网指示灯 `.wifi-pilot`（灰 / 绿 / 朱砂三档），终端只多一档「连接中」：

| 设备状态 | 指示灯 | 文案 |
|---|---|---|
| `state=1` | 灰 | 未配置 |
| `flags.bit1` 且 `state≤2` | 灰 | 已收到凭据 |
| `state=2` | 灰 | 连接中 |
| `state=3` | 绿 | 已联网（+ RSSI）|
| `state=4`, `flags.bit2=0` | 朱砂 | Wi-Fi 连接失败，请检查密码或信号 |
| `state=4`, `flags.bit2=1` | 朱砂 | 凭据未能保存，网络不会被记住 |

---

## 9. v1 明确不做

- **「忘记网络」**（`nest_wifi_forget()`）—— 屏上可清，小程序侧暂无必要
- **配网加密 / 强制配对** —— 靠「按需广播」这道门槛足够（见 §5）
- **通过 BLE 给终端 OTA** —— 终端自己联网拉固件
- **`9f7d0013` 当前 SSID 只读特征** —— 小程序刚写过凭据，自己知道 SSID；等要做「重连后显示当前网络」再加

---

## 10. 与 papillon-wing 的对照（勿合并）

| | papillon-wing（电子蝴蝶）| papillon_nest（终端）|
|---|---|---|
| 配网语义 | **投递** —— 凭据交给固件存着，等 OTA 来自取 | **加网** —— 存 NVS + 立刻连 + 常驻 |
| 连接后小程序做什么 | 读状态包 / 温湿度 / OTA | **只读配网状态** |
| 有「已联网」常驻态吗 | **永远没有**（`connected` 只在 OTA 期间短暂为真）| 有，这是它的正常态 |
| 服务 | `9f7d0001` | `9f7d0010` |
| 触发方 | 小程序（0x19）| 设备自己（NVS 有凭据就自连）|
| 联网业务 | 无 | SNTP → RTC、日出日落 |

一句话：**蝴蝶的配网是「投递」，终端的配网是「加网」。**
