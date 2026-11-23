# 相册绑定页 BLE 一站式移植 · 系统设计

> 产出人：架构师 高见远（Gao） · Task #1
> 目标仓库：`/Users/huhonglin/Documents/PapillonLumi`（**只读本次设计；实现阶段严禁碰硬件 / nest 文件**）
> 参考仓库：`/Users/huhonglin/Documents/album_firmware`（本次只读，未发现需要改固件的契约缺口）

## 0. 先纠正一处路径口径

任务书里写的 `miniprogram/...` 在 PapillonLumi 根下**不存在**。真源在：

```
/Users/huhonglin/Documents/PapillonLumi/wechat_miniprogram/miniprogram/
├── utils/wifi-cred.js          ← 凭据编码唯一真相源（只 import，不改）
├── utils/ble-protocol.js       ← 蝴蝶 000x / Nest 001x 常量（本次只追加 002x 段）
├── utils/privacy.js            ← privacyErrorText（只 import，不改）
├── mixins/page-ble.js          ← 蝴蝶常驻连接（借鉴失败经验，不复用）
├── album/utils/privacy.js      ← ensureAuthorized（只 import，不改）
├── album/utils/constants.js    ← API 常量（只 import，T02 追加 BLE 时序常量）
├── album/pages/bind/{bind.js,bind.wxml,bind.wxss,bind.json}
└── album/utils/ble.js          ← 【新增】本次的 BLE session
```

下文所有路径均相对 `PapillonLumi/` 仓库根。**`docs/` 目录已存在**，本文档写入其下。

---

## Part A · 系统设计

### 1. 架构决策

#### 1.1 BLE session 放 `album/utils/ble.js`，不复用 `page-ble.js`

| 方案 | 结论 | 理由 |
|---|---|---|
| 新增 `album/utils/ble.js`（页面级 session 工厂） | ✅ **采用** | `bab3229` 已有一份 439 行验证过的连接层，搬过来再用；相册是独立产品线，session 生命周期 = 绑定页生命周期，边界天然 |
| 复用 `mixins/page-ble.js` | ❌ 否 | 它是 Page mixin、方法体 `this` 绑 Page，且内置 6 条与相框**冲突**的行为：① 蝴蝶 `SERVICE_UUID=0001` 硬编码；② `sessions` 多设备 map + 常驻重连（OTA 模型）；③ `BLE_TARGET_MTU=247`（相框是 64）；④ 20 字节状态包解析（相框是 2 字节 `[stage,code]`）；⑤ `wx.offBLECharacteristicValueChange()` **无参清全部回调**，会打断 Nest/相册监听；⑥ 断线自动重连——相框配对后 2s 重启、BLE 永久消失，重连是纯浪费 |
| 塞进 `utils/ble-protocol.js` | ❌ 否 | 该文件是纯常量/解析工具，没有状态机；混进 session 会让蝴蝶首页也 require 到 BLE 连接代码 |
| 全部写进 `bind.js` | ❌ 否 | 回调嵌套 5 层、bind.js 已经是 219 行；连接层和流程编排必须分离才能独立自检 |

**session 的三个硬设计点**（继承 `bab3229`，逐条核对过 `app_ble.c`）：

1. **页面级实例，不做模块单例**：单例会在二次进入绑定页时残留监听，设备列表出现重复项。
2. **写特征逐片串行 + `writeType:'write'`**：固件在 CRED/PAIR 回调里做拼接/校验，无响应写在 MTU 边缘丢片，症状是「写成功了但设备没反应」，比报错难查。
3. **先订阅 STATUS 再写凭据**：相框处理很快，先写后订阅会漏掉第一帧 `CRED_OK`。

#### 1.2 凭据编码只有 `wifi-cred.js` 一份

`bab3229:miniprogram/utils/ble.js` 自带 `encodeUtf8()`（约 40 行）和 `writeCredentials()` 里手工拼 `[body.length] + SSID + \0 + PASS`。**这部分一行都不搬**。改为：

```js
// album/utils/ble.js 顶部（路径经过核对：album/utils → ../../utils → miniprogram/utils）
const {
  encodeWifiCredentials, canSubmitWifi, clampToUtf8Bytes,
  WIFI_SSID_MAX_BYTES, WIFI_PASSWORD_MAX_BYTES
} = require('../../utils/wifi-cred')

async function writeCredentials(ssid, psk) {
  const payload = encodeWifiCredentials(ssid, psk)   // 唯一编码入口，返回 Uint8Array 或 null
  if (!payload) throw new Error('Wi‑Fi 名称或密码过长')
  await writeChunks(CH_CRED, payload)                 // 传输层分片，见下
}
```

**「分片」不是「编码」，不违反唯一真相源**：`wifi-cred.js` 的 `chunkWifiCredentials()` 固定 15 B，那是为蝴蝶/Nest 的默认 MTU 23 调的；相框协商 MTU=64 → 单片 61 B。`album/utils/ble.js` 的 `writeChunks()` 只做**按当前 `chunkSize` 切 ArrayBuffer**，不重新解释字节格式。**禁止修改 `wifi-cred.js`**（改 15 → 61 会改变蝴蝶/Nest 的默认路径）。

- 「按钮是否可点」也用 `canSubmitWifi()`，不在相册页另写密码长度规则。
- 输入超限用 `clampToUtf8Bytes()` 在手机侧按字节边界裁，不让设备拒最后一片。
- 已拍板：沿用 `canSubmitWifi()` 的口径（密码非空且 ≥8 字符、SSID≤32 B、密码≤64 B），**无密码开放网络不在本次支持范围**，与蝴蝶/Nest 保持一致。

#### 1.3 UUID 常量并入 `ble-protocol.js`：新增 `ALBUM_*` 段，旧段零改动

在 `utils/ble-protocol.js` 的 Nest 段（`NEST_PROV_*` 之后、工具函数之前）插入一段带醒目分隔注释的相框常量：

```js
// ---------------------------------------------------------------------------
// 相框（album_firmware）· 002x 段。BLE 是绑定期一次性通道，配对成功后固件延迟 2s
// 重启回收 NimBLE 内存，之后不再广播——不要把它当蝴蝶/Nest 的常驻控制通道用。
// ---------------------------------------------------------------------------
const ALBUM_SVC_UUID    = '9f7d0020-3d5a-4f6b-9f8d-8b6f3a2c0001'
const ALBUM_INFO_UUID   = '9f7d0021-3d5a-4f6b-9f8d-8b6f3a2c0001'
const ALBUM_CRED_UUID   = '9f7d0022-3d5a-4f6b-9f8d-8b6f3a2c0001'
const ALBUM_STATUS_UUID = '9f7d0023-3d5a-4f6b-9f8d-8b6f3a2c0001'
const ALBUM_PAIR_UUID   = '9f7d0024-3d5a-4f6b-9f8d-8b6f3a2c0001'
const ALBUM_MTU = 64                 // 固件 ATT_PREFERRED_MTU，不是 247
const ALBUM_NAME_PREFIX = '相册-'
const ALBUM_STAGE = { IDLE: 0, CRED_OK: 1, NET_UP: 2, BOUND: 3 }
const ALBUM_CODE  = { OK: 0, BAD_CRED: 1, CLAIM_FAILED: 2, PENDING: 3 }
```

- 全部 `ALBUM_` 前缀，`module.exports` 按现有字母序插入；**蝴蝶 000x / Nest 001x 的常量、注释、导出一个字都不动**。
- `BLE_TARGET_MTU = 247` 保持原值（蝴蝶/Nest 用），相框走独立的 `ALBUM_MTU = 64`。
- `normalizeUuid()` / `parseAdvertisedUuids()` 直接复用：iOS 把 128 位 UUID 塞满广播包、名字放扫描响应，两条路都要认。
- 已核对 `app_ble.h`：SVC/INFO/CRED/STATUS/PAIR 五个 UUID 与上表逐字一致。

#### 1.4 隐私闸门：必须手势内触发，入口场景因此多一屏

`album/utils/privacy.js` 的 `ensureAuthorized()` 内部同步调用 `wx.requirePrivacyAuthorize`，**必须在用户 tap 的调用栈里**。所以不能照搬 `bab3229` 的 `onLoad() → startScan()`（onLoad 不是手势，会拿 `gesture` 错误）。

- 绑定页新增 `entry` 场景：主按钮「蓝牙一键连接」+ 底部常驻「改用配对码」。用户点主按钮 → 同步 `ensureAuthorized()` → 授权通过再 `openBluetoothAdapter`。
- `entry` 是 BLE 优先的入口而不是「多一次无用点击」：它同时承载了权限失败后的降级落点和蓝牙不可用时的说明。
- 定位：`getConnectedWifi()` 预填 SSID 也需要定位权限，**尽力而为、失败静默**，手动输入同样可用；不弹系统设置引导。

#### 1.5 BLE 用完即断，云端才是归属真相

- 收到 `BOUND` 或云端确认绑定后：**立刻取消 STATUS 订阅 + `closeBLEConnection`**，不再读任何特征值，不开任何重连定时器；固件 2s 后自行重启回收 BLE。
- `close()` **不调 `wx.closeBluetoothAdapter()`**（蝴蝶页 2026-10-21 踩过：关掉再开在 iOS 会进「open/discovery 都 success 但零设备」的假活态）。适配器交系统回收。
- 小程序**不调** `/v1/devices/claim`。只调 `POST /v1/devices/claim-code` 拿码、通过 BLE 写给设备，再用 `GET /v1/households/me` 确认。`STATUS.BOUND` 只当「设备说它提交了」，最终成功以云端为准。

---

### 2. 文件清单（最小改动面）

| # | 文件（相对 `PapillonLumi/`） | 动作 | 改哪一段 / 职责 |
|---|---|---|---|
| 1 | `wechat_miniprogram/miniprogram/utils/ble-protocol.js` | 修改 | 在 Nest 段后追加 `ALBUM_*` 常量块（5 UUID + MTU + NAME_PREFIX + STAGE + CODE）；`module.exports` 增 9 项。**旧段零改动** |
| 2 | `wechat_miniprogram/miniprogram/album/utils/ble.js` | **新增** | BLE session 工厂。移植 `bab3229` 的连接层：`call/normalize/openAdapter/startScan/stopScan/connect/discover/readInfo/waitValue/subscribeStatus/writeChunks/writePairCode/onDisconnect/close`；`parseDevice` 改用 `ble-protocol.parseAdvertisedUuids`；**删掉 `encodeUtf8` 与其中的凭据拼装**，改为 import `wifi-cred.encodeWifiCredentials` |
| 3 | `wechat_miniprogram/miniprogram/album/utils/constants.js` | 修改（追加） | 新增 `ALBUM_BLE` 时序常量：`SCAN_HINT_MS=8000`、`STATUS_WAIT_MS=3000`、`CONNECT_TIMEOUT_MS=12000`、`REBOOT_GRACE_MS=2000`。纯追加，不动现有 `API` 表 |
| 4 | `wechat_miniprogram/miniprogram/album/pages/bind/bind.js` | **重写** | `entry/scan/connecting/wifi/pairing/code/bound/error` 八场景编排；BLE 主路径 + 配对码降级；STATUS 状态机；云端轮询衔接；生命周期清理 |
| 5 | `wechat_miniprogram/miniprogram/album/pages/bind/bind.wxml` | 修改 | 保留现有 `bound`/`code` 块（含语音告知与 stall 排查），新增 `entry`/`scan`/`connecting`/`wifi`/`pairing`/`error` 块；**所有场景底部保留「改用配对码」** |
| 6 | `wechat_miniprogram/miniprogram/album/pages/bind/bind.wxss` | 修改（追加） | 新增设备列表、Wi‑Fi 表单、步骤条、错误/扫描提示样式；Token 沿用 `album/styles/page-base.wxss`，不引新设计变量 |
| 7 | `wechat_miniprogram/scripts/verify-album-ble.js` | **新增** | 纯 Node 静态自检：UUID 三段不重叠、002x 与 `app_ble.h` 逐字一致、相册侧无第二份 `encodeUtf8`/凭据拼装、stage/code 映射全覆盖 |
| 8 | `wechat_miniprogram/scripts/verify-protocol-parity.js` | 修改（追加） | 现有蝴蝶对账末尾加一段：断言 `ALBUM_SVC_UUID` 与 `SERVICE_UUID`/`NEST_PROV_SERVICE_UUID` 无重叠，防止后人「顺手统一」改串段 |

**明确不动**：`utils/wifi-cred.js`、`mixins/page-ble.js`、`pages/index/*`、`pages/nest-provision/*`、`album/pages/*`（除 bind）、`app.js`、`album/utils/privacy.js`、任何 `papillon_*` / `papillon_board/**` 硬件文件、`.workbuddy/**`。

**明确不改固件**：已核对 `app_ble.h` 与 `app_ble.c:220-232`，INFO JSON 实际为
`{"sn":"...","fw":"...","model":"album_frame","paired":0,"wifi":1}` —— `wifi` 字段确实存在，`bab3229` 的跳过选网屏逻辑成立，无契约缺口。

---

### 3. 接口契约

#### 3.1 BLE session 对外 API（`album/utils/ble.js`）

| 方法 | 签名 | 行为 / 失败语义 |
|---|---|---|
| `createSession()` | `() => Session` | 页面级实例；内部闭包持有 `adapterReady / connectedId / chunkSize / foundCb / statusCb / lostCb` |
| `startScan(onFound, onError?)` | `async` | 先 `ensureAuthorized` 由页面完成；开适配器 → 挂具名 `onBluetoothDeviceFound` → `services:[ALBUM_SVC_UUID]` 扫描；回调是 `parseDevice()` 后的 `{deviceId,name,shortName,rssi}` |
| `stopScan()` | `async` | 解绑 `foundCb` + 停发现 |
| `connect(deviceId)` | `async → chunkSize` | `createBLEConnection(timeout:12000)`；`setBLEMTU(64)` 尽力而为，失败回退 20；返回最终单片字节数（61 或 20） |
| `discover()` | `async` | 校验 SVC 与 INFO/CRED/STATUS/PAIR 四特征齐全，缺一抛 `10004/10005` |
| `readInfo()` | `async → ArrayBuffer` | **先挂 `waitValue(CH_INFO,3000)` 再发 read**；超时抛错，绝不 resolve `undefined`。页面 `JSON.parse` 出 `{sn,fw,model,paired,wifi}` |
| `subscribeStatus(cb)` | `async → unsubscribe()` | 开 STATUS notify；`cb({stage,code})`；返回具名取消函数 |
| `writeCredentials(ssid,psk)` | `async` | `encodeWifiCredentials()` → `writeChunks(CH_CRED, payload)`；逐片 `writeType:'write'` |
| `writePairCode(code)` | `async` | 校验 `^\d{6}$`，转 6 个 ASCII 字节写 `CH_PAIR` |
| `onDisconnect(cb)` | `(cb) => void` | 断链回调；内部同步清 `connectedId` |
| `close()` | `async` | 停扫描 → 具名 off 所有回调 → `closeBLEConnection` → **不关适配器** |
| `isConnected()` / `currentChunk()` | `() => boolean/number` | 诊断用 |

错误经 `normalize(err)` 映射为可读中文：`10000` 蓝牙未开、`10001` 未授权、`10003` 连接失败请靠近、`10004` 服务不匹配、`10005` 特征不匹配、`10006` 已断链、`10012` 连接超时。页面侧再用 `utils/privacy.js` 的 `privacyErrorText(err,'bluetooth'/'location')` 覆盖隐私类文案。

#### 3.2 STATUS `[stage, code]` → UI 映射表（唯一映射，写在 `bind.js` 的 `onStatus`）

| stage | code | 固件含义 | UI 文案 | 页面动作 |
|---|---|---|---|---|
| `IDLE(0)` | `OK(0)` | 还没收到任何东西 | 不推进（保持当前文案） | 仅记录 |
| `IDLE(0)` / 任意 | `BAD_CRED(1)` | 凭据长度/格式不合法（丢片 / SSID 空） | 「Wi‑Fi 信息没收到，请检查名称和密码后重试」 | `scene='wifi'`、`wifiBusy=false`、回到表单 |
| `CRED_OK(1)` | `OK` | 凭据已落 NVS，正在连 Wi‑Fi | 「Wi‑Fi 信息已收到，正在连接…」 | `stepIndex=1` |
| `NET_UP(2)` | `OK` | 已联网，可提交配对码 | 「相框已联网，正在完成配对…」 | `stepIndex=2` → 触发 `doPair()`（幂等守卫 `_pairing`） |
| `NET_UP(2)` / `CRED_OK(1)` | `PENDING(3)` | 正在提交配对码（进度码，**不是失败**） | 「正在确认绑定结果…」 | `stepIndex=3` → 幂等启动 `awaitBound()` |
| 任意 | `CLAIM_FAILED(2)` | 码不存在 / 已用 / 过期 | 「配对码无效或已过期，请重新连接再试」 | 失败态，`canRetry=true`（重试会重新出码） |
| `BOUND(3)` | `OK` | 设备侧配对成功 | 「相框已连接，正在确认…」 | **立即断 BLE** → `awaitBound()` 轮询云端 |
| `BOUND(3)` | 非 `OK` | 契约未定义 | 按失败处理并记日志 | 失败态，不宣布成功 |
| 未知值 | 未知值 | 固件升级后的新码 | 不改场景 | 写日志、忽略，**绝不崩溃 / 绝不推进** |

> `code` 头注释说「只在最后一个 stage 有意义」，但 `PENDING(3)` 是明确的进度码，故按上表显式处理。

#### 3.3 与现有轮询如何衔接

- **保留**现有 `generate()` / `formatRemain()` / `startTimers()` / `stopTimers()` / `checkBound()` / `copyCode()` / `finish()`，不改其契约（`POLL_INTERVAL=3s`、`POLL_MAX=10min`、`STALL_MS=40s`、`expires_at` 优先）。
- 新增 `awaitBound()`：清旧 `_poll` → 置 `_pollStartedAt` → 立即 `checkBound()` 一次 → 起 3s 轮询。BLE 路径与降级路径**共用**这一个 `checkBound()`，云端是唯一判定者。
- `checkBound()` 成功时：停计时器 → 具名取消 STATUS → `session.close()` → `scene='bound'`。之后 BLE 已断，页面只剩 `finish()` → `wx.redirectTo('/album/pages/upload/upload')`（**保留现有 redirectTo**，不改 switchTab）。
- `awaitBound()` 超时：失败态并给「重新连接」入口，不静默停掉。
- `onHide`/`onUnload`：停计时器 + 停扫描 + 取消 STATUS + `session.close()`；`_leaving` 守卫屏蔽所有在途回调。

---

### 4. 流程时序

#### 4.1 类图（模块关系）

```mermaid
classDiagram
    class BindPage {
        +data: Object
        -_session: BleSession
        -_unsubStatus: Function
        -_poll: Interval
        -_bound: boolean
        -_leaving: boolean
        +onLoad()
        +onShow()
        +onHide()
        +onUnload()
        +startBle() Promise
        +pick(e) Promise
        +submitWifi() Promise
        +onStatus(s) void
        +doPair() Promise
        +awaitBound() void
        +checkBound() Promise
        +useCodeInstead() void
        +useBleInstead() void
        +generate() Promise
    }
    class BleSession {
        -adapterReady: boolean
        -connectedId: string
        -chunkSize: number
        -foundCb: Function
        -statusCb: Function
        -lostCb: Function
        +startScan(onFound, onError) Promise
        +stopScan() Promise
        +connect(deviceId) Promise~number~
        +discover() Promise
        +readInfo() Promise~ArrayBuffer~
        +subscribeStatus(cb) Promise~Function~
        +writeCredentials(ssid, psk) Promise
        +writePairCode(code) Promise
        +onDisconnect(cb) void
        +close() Promise
    }
    class WifiCred {
        <<module: 唯一真相源·只读>>
        +encodeWifiCredentials(ssid, psk) Uint8Array
        +canSubmitWifi(ssid, psk) boolean
        +clampToUtf8Bytes(text, max) Object
    }
    class BleProtocol {
        <<module: 常量·追加 ALBUM_*>>
        +ALBUM_SVC_UUID: string
        +ALBUM_MTU: number
        +ALBUM_STAGE: Object
        +ALBUM_CODE: Object
        +normalizeUuid(uuid) string
        +parseAdvertisedUuids(data) string[]
    }
    class AlbumPrivacy {
        <<module: 只读>>
        +ensureAuthorized() Promise
    }
    class Backend {
        <<HTTP>>
        +POST_claimCode() Promise~code~
        +GET_householdMe() Promise~devices~
    }
    class FrameFirmware {
        <<ESP32·一次性 BLE>>
        +INFO_read() JSON
        +CRED_write(payload) void
        +STATUS_notify() bytes
        +PAIR_write(code) void
        +claim() void
        +reboot_after_2s() void
    }

    BindPage --> BleSession : 持有页面级实例
    BindPage --> AlbumPrivacy : 手势内 ensureAuthorized
    BindPage --> Backend : 出码 / 轮询确认
    BleSession --> WifiCred : 仅编码(禁止第二份)
    BleSession --> BleProtocol : UUID/MTU/解析
    BleSession ..> FrameFirmware : BLE GATT 002x
    FrameFirmware ..> Backend : 设备侧 claim(小程序不插手)
```

#### 4.2 主路径：BLE 一站式 + STATUS 推进 + 失败分支

```mermaid
sequenceDiagram
    autonumber
    actor U as 用户
    participant P as bind.js
    participant Q as album/utils/privacy
    participant S as BleSession
    participant F as 相框固件
    participant B as 后端

    U->>P: tap「蓝牙一键连接」(entry)
    P->>Q: ensureAuthorized() 【同步调用，保手势】
    alt 拒绝 / 未声明隐私
        Q-->>P: reject
        P->>P: useCodeInstead() → scene='code'
        Note over P: 降级旁路见 4.3
    else 授权通过
        Q-->>P: resolve
        P->>S: createSession()
        P->>S: startScan(onFound)
        S->>F: openAdapter + discovery(services=[0020])
        F-->>S: 广播 相册-xxxx / 0020
        S-->>P: onFound({deviceId,name,rssi}) 去重排序
        P-->>U: 设备列表(信号强弱)
        U->>P: 点选相框
        P->>S: stopScan() → connect(id)
        Note over P: scene='connecting'
        S->>F: createBLEConnection(12000)
        S->>F: setBLEMTU(64) 【尽力而为,失败回20】
        S->>F: getServices + getCharacteristics
        F-->>S: INFO/CRED/STATUS/PAIR 齐全
        S->>S: discover() 校验四特征
        S->>F: waitValue(CH_INFO) 先挂监听 → read
        F-->>S: {"sn","fw","model","paired","wifi"}
        S-->>P: ArrayBuffer → JSON.parse
        alt paired=true
            P->>B: GET /v1/households/me
            B-->>P: devices[]
            alt SN 在本账号
                P->>P: scene='bound'（BLE 用完即断）
            else 绑在别人账号
                P-->>U: 错误「请先在相框上解除绑定」
            end
        else paired=false
            alt wifi=true
                P->>P: scene='pairing' 跳过选网
            else wifi=false
                P->>P: scene='wifi'
                P->>S: fillCurrentWifi() 尽力而为(定位失败静默)
                U->>P: 输入 SSID / 密码
                P->>P: canSubmitWifi() 手机侧拦长度
            end
            P->>S: subscribeStatus(onStatus) 【必须先订阅】
            S->>F: notifyBLECharacteristicValueChange(STATUS,true)
            P->>S: writeCredentials(ssid,psk)
            S->>S: encodeWifiCredentials() 唯一编码
            S->>F: 逐片写 CRED (write, 61B/片)
            F-->>S: STATUS [CRED_OK, OK]
            S-->>P: onStatus → 「Wi‑Fi 信息已收到，正在连接…」
            F-->>S: STATUS [NET_UP, OK]
            S-->>P: onStatus → 「相框已联网，正在完成配对…」
            P->>P: doPair() 幂等守卫
            P->>B: POST /v1/devices/claim-code
            B-->>P: {code: 6位数字, expires_at}
            P->>S: writePairCode(code)
            S->>F: 写 PAIR (6×ASCII)
            F->>B: POST /v1/devices/claim 【设备侧，小程序不插手】
            F-->>S: STATUS [NET_UP, PENDING]
            S-->>P: onStatus → 「正在确认绑定结果…」
            F-->>S: STATUS [BOUND, OK]
            S-->>P: onStatus → 立即 off(STATUS) + closeBLEConnection
            P->>P: awaitBound() 立即查一次 + 3s 轮询
            loop 直到成功 / 10min
                P->>B: GET /v1/households/me
                B-->>P: devices[]
            end
            B-->>P: 本账号出现设备
            P->>P: scene='bound' 停所有计时器
            P-->>U: 「相框已连接」+ 语音告知 + 「开始传照片」
            U->>P: finish() → redirectTo(upload)
        end
    end

    Note over P,F: 失败分支
    F-->>S: [IDLE, BAD_CRED]
    S-->>P: onStatus → scene='wifi' 「Wi‑Fi 信息没收到，请重试」
    F-->>S: [任意, CLAIM_FAILED]
    S-->>P: onStatus → error「配对码无效或已过期」可重试(重新出码)
    S-->>P: onDisconnect() 未 bound 时
    P-->>U: error「和相框的连接断开了，请靠近一点再试」
    Note over P: 以上任一失败都保留底部「改用配对码」
```

#### 4.3 降级旁路：配对码流程（旧版原样保留）

```mermaid
sequenceDiagram
    autonumber
    actor U as 用户
    participant P as bind.js
    participant S as BleSession
    participant B as 后端
    participant F as 相框(触屏键盘)

    U->>P: tap 底部「改用配对码」(任意场景)
    P->>S: close() 断 BLE、撤监听
    P->>P: stopTimers() → scene='code'
    P->>B: POST /v1/devices/claim-code
    B-->>P: {code, expires_at, expires_in}
    P-->>U: 6 位码 + 倒计时 10:00 + 复制入口
    loop 每秒
        P-->>U: 更新 countdownText；40s 未绑展开 stall 排查块
    end
    loop 每 3s，上限 10min
        P->>B: GET /v1/households/me
        B-->>P: devices[]
    end
    U->>F: 在相框屏幕戳 6 位数字
    F->>B: POST /v1/devices/claim 【设备侧】
    B-->>P: devices[] 出现相框
    P->>P: scene='bound' 停轮询
    P-->>U: 「相框已连接」+ finish()
    Note over U,P: 相框未配网时屏幕无键盘 → 提供反向入口「用蓝牙连接」
    U->>P: tap「用蓝牙连接」→ useBleInstead() 重建 session 回 4.2
```

---

### 5. 任务列表（按依赖排序，4 个任务）

> 全部任务的工作目录：`/Users/huhonglin/Documents/PapillonLumi`

#### T01 · 基础设施：UUID 常量 + BLE session 模块（P0，无依赖）

**源文件**
- `wechat_miniprogram/miniprogram/utils/ble-protocol.js`（修改：追加 `ALBUM_*` 段 + 导出）
- `wechat_miniprogram/miniprogram/album/utils/ble.js`（新增：session 工厂）

**验收**
1. `git diff` 中 `ble-protocol.js` 只有「追加」hunk，`SERVICE_UUID`/`NEST_PROV_*`/`BLE_TARGET_MTU=247` 一字未改。
2. `album/utils/ble.js` 不含 `encodeUtf8`、不含手工 `body.push(0)` 之类的凭据拼装；`encodeWifiCredentials` 从 `../../utils/wifi-cred` 引入。
3. `connect()` 用 `ALBUM_MTU=64` 协商，失败回退 20；`writeChunks()` 逐片 `await` 且 `writeType:'write'`。
4. `readInfo()` 先 `wx.onBLECharacteristicValueChange(waiter)` 再发 `readBLECharacteristicValue`。
5. `close()` 不调用 `wx.closeBluetoothAdapter()`；所有 `wx.onXxx` 都有对应具名 `wx.offXxx(handler)`。

#### T02 · 绑定页逻辑编排：BLE 优先 + 配对码降级（P0，依赖 T01）

**源文件**
- `wechat_miniprogram/miniprogram/album/pages/bind/bind.js`（重写）
- `wechat_miniprogram/miniprogram/album/utils/constants.js`（追加 `ALBUM_BLE` 时序常量）

**验收**
1. `onLoad` **不**自动扫描；`entry` 场景的 tap 里同步调用 `ensureAuthorized()`。
2. `onStatus` 按 §3.2 映射表实现，未知 stage/code 只记日志不推进；`doPair()` 有幂等守卫，不会因重复 `NET_UP` 出两次码。
3. 只用 `POST /v1/devices/claim-code` 与 `GET /v1/households/me`；**全文无 `/v1/devices/claim`**。
4. `awaitBound()` 与降级 `generate()` 共用 `checkBound()`；`BOUND` / 云端确认后都断 BLE。
5. `onHide`/`onUnload` 清理 `_tick`/`_poll`/`_hintTimer`/STATUS 订阅/session，并有 `_leaving` 守卫。

#### T03 · 绑定页 UI：八场景 + 常驻降级入口（P0，依赖 T02）

**源文件**
- `wechat_miniprogram/miniprogram/album/pages/bind/bind.wxml`（改）
- `wechat_miniprogram/miniprogram/album/pages/bind/bind.wxss`（追加）

**验收**
1. 场景齐全：`entry / scan / connecting / wifi / pairing / code / bound / error`。
2. **每个非 `bound` 场景底部都有「改用配对码」入口**，且 `code` 场景有反向「用蓝牙连接」入口。
3. 原 `bound` 块的语音上云告知、原 `code` 块的 `stall` 排查块与 `copyCode` 原样保留。
4. Wi‑Fi 表单 `input` 用 `clampToUtf8Bytes` 裁剪后的值；按钮禁用态由 `canSubmitWifi` 驱动。
5. 不引入新的设计 Token，只使用 `page-base.wxss` 现有变量。

#### T04 · 契约自检与回归（P1，依赖 T01、T02）

**源文件**
- `wechat_miniprogram/scripts/verify-album-ble.js`（新增，纯 Node）
- `wechat_miniprogram/scripts/verify-protocol-parity.js`（追加一段断言）

**验收**
1. `node scripts/verify-album-ble.js` 通过：002x 与 000x/001x 无重叠、五个 UUID 与 `app_ble.h` 逐字一致、相册侧无第二份编码、stage/code 映射全覆盖。
2. `node scripts/verify-protocol-parity.js` 仍通过（蝴蝶既有断言零回归）。
3. `git diff --name-only` 不含任何 `papillon_board/**`、`papillon_nest/**`、`papillon_wing/**` 文件。

#### 任务依赖图

```mermaid
graph LR
    T01[T01 基础设施<br/>ALBUM_* + ble.js] --> T02[T02 绑定页编排<br/>bind.js + constants.js]
    T02 --> T03[T03 绑定页 UI<br/>wxml + wxss]
    T01 --> T04[T04 契约自检<br/>verify-album-ble.js + parity]
    T02 --> T04
```

---

### 6. 共享约定 / 不变量（10 条硬约束）

1. **编码唯一真相**：凭据 `[总长 u8]SSID\0PASSWORD` 只由 `utils/wifi-cred.js:encodeWifiCredentials` 生成；相册侧只 import，不得出现第二份 UTF-8 编码或手工拼装。
2. **UUID 不改旧段**：`000x`（蝴蝶）与 `001x`（Nest）常量、导出、注释零改动；相框一律 `ALBUM_*` / `002x`。
3. **BLE 一次性**：配对后 2s 设备重启并永久撤 BLE；用完即断，不复刻 `page-ble.js` 的常驻/重连/多会话模型。
4. **claim 方向不可反**：小程序只出码、只轮询；`/v1/devices/claim` 只能由设备调用，小程序不得插手归属判定。
5. **降级常驻**：任何场景底部都有「改用配对码」；蓝牙/隐私/定位任一环失败都走降级，不把用户卡在第一屏。
6. **MTU=64，单片 61 B**：`setBLEMTU` 尽力而为，失败回退 20 B；分片按当前 `chunkSize` 串行写，`writeType:'write'`。
7. **不碰硬件 / nest**：实现阶段任何 `papillon_board/**`、`papillon_nest/**`、`papillon_wing/**` 与 `.workbuddy/**` 都不在 diff 里；仓库现存的 240 项未提交改动保持原样。
8. **不改相册其它页**：只动 `album/pages/bind/*` 与 `album/utils/ble.js`、`album/utils/constants.js`（后者仅追加）。
9. **issue 命名**：所有提交/记录用 `album-ble-<短名>` 前缀（例 `album-ble-wifi-cred-reuse`、`album-ble-privacy-gesture`），与蝴蝶/Nest 的 issue 区分。
10. **stage/code 枚举对齐**：`ALBUM_STAGE`/`ALBUM_CODE` 与 `app_ble.h:app_ble_stage_t/app_ble_code_t` 逐值一致，未知值忽略不推进；云端是绑定结果唯一真相，`BOUND` 只是提示。

---

### 7. 风险与边界

| 风险 | 影响 | 处置 |
|---|---|---|
| **隐私授权时序** | `requirePrivacyAuthorize` 不在手势里会 fail（errno `gesture`），BLE 直接不可用 | `entry` 场景 tap 内**同步**调用 `ensureAuthorized()`；不得先 `await getPrivacySetting` 再调；基础库 <2.32.3 直接放行 |
| **定位权限（Android ROM）** | 关定位就扫不到 BLE；`getConnectedWifi` 也失败 | 底部降级入口常驻；SSID 预填失败静默，手动输入可用；不引导用户去系统设置 |
| **iOS 广播包限制** | 128 位 UUID 占满 31 B，名字只在扫描响应 | `parseDevice` 同时看 `advertisServiceUUIDs` 与 `parseAdvertisedUuids(advertisData)`，名字为空也收进列表 |
| **iOS 回调不派发** | 适配器开启前全局回调注册后 notify 静默 | `notifyBLECharacteristicValueChange` success 后再具名挂 `onBLECharacteristicValueChange`；`subscribeStatus` 后 `read` 一次 CCCD 确认（借鉴 `page-ble.js:853`）；**但不要照搬其无参 `off`** |
| **与 Nest / 蝴蝶全局回调冲突** | `mixins/page-ble.js:833` 与 `pages/index/index.js:353` 用 `wx.offBLECharacteristicValueChange()` **无参清全部**；若蝴蝶页与相册页同时存活，相册 STATUS 会被清掉 | 相册 session 用具名 handler + 具名 off；`onHide`/`onUnload` 都撤；BLE 流程中不做无参 off；发现 STATUS 不再推进时按超时降级，不无限等 |
| **MTU 协商失败** | 单片 20 B，40 B 凭据拆 3 片 | 属预期；`writeChunks` 按 `currentChunk()` 自适应；不因 MTU 失败判连接失败 |
| **配对后 BLE 消失** | 收到 `BOUND` 后再读/写会拿 `10006` | `BOUND` 即断链并取消订阅，之后只走云端轮询；无重连定时器 |
| **二次点击重复出码** | 多次 `NET_UP` 或 tap 导致多张码、设备拒后一张 | `doPair()` 加 `_pairing` 幂等守卫；`generate()` 保留 `_requesting` 守卫 |
| **真机不可测（诚实说明）** | 本次环境无未绑定相框 + 无真机 BLE 通道，`bab3229` 也是历史代码而非本仓库运行结果 | 只能交付静态自检（T04）+ 代码审查；**BLE 链路、隐私弹窗、iOS/Android 差异均未经真机验证**，上线前必须由测试在一台未绑定相框上走通主路径与降级旁路；不得把静态通过写成「已验证可用」 |

---

### 8. 待明确事项

真正阻塞的只有两项，均**不阻塞写代码**：

1. **小程序后台隐私声明是否齐备**（需产品/发布负责人确认）：管理后台「设置 → 服务内容声明 → 用户隐私保护指引」是否已勾选「访问你的蓝牙」与「收集你的位置信息」。未勾选时真机 BLE 必返 errno 112，BLE 主路径不可用——代码照写，降级路径保证用户仍能绑定。
2. **真机验证资源**（需测试负责人排期）：一台**未绑定**相框 + 含 `app_ble` 的固件 + 一台 Android（含国产 ROM）与一台 iOS。无此资源时只能做 T04 静态自检，BLE 主路径无法验收。

**已拍板、不再讨论**：入口多一次点击（手势约束）、编码复用 `wifi-cred.js`、不支持无密码开放网络、BLE 用完即断、云端为归属唯一真相、底部降级入口不可移除、INFO 的 `wifi` 字段存在（已在 `app_ble.c:220-232` 核实）、`finish()` 保留 `redirectTo`、不改固件。
