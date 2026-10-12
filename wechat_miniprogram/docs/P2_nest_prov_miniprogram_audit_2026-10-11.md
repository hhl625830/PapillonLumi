# P2 — nest-provision BLE 配网链路小程序侧体检

- 审计日期：2026-10-11
- 小程序仓库：`/Users/huhonglin/Documents/PapillonLumi/wechat_miniprogram`
- 固件仓库（对账用，只读）：`/Users/huhonglin/Documents/PapillonLumi/papillon_nest`（+ `papillon_wing` 用于 D 节核证）
- 前置阅读：`papillon_nest/docs/PLAN/P1_nest_prov_firmware_audit_2026-10-11.md`（已读完，本节只做小程序侧 ↔ 固件侧对账，不重复固件内部分析）
- 性质：**只读审计**。未修改任何文件，未执行 git 操作，未执行任何脚本。唯一产物是本报告。
- 证据格式：`文件:行号` + 逐字片段。凡未找到的一律写「未找到」，不推断。
- 未读取、未修改冻结手册 `papillon_nest/docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md`。

---

## 1. 结论卡片

> **协议层能写进去，链路层很可能走不到那一步。**
>
> 小程序侧与固件侧的**字节契约今天完全一致**：三个 UUID 逐字对得上（含大小写、连字符）、凭据载荷同为 `[1 字节 total]SSID\0PASSWORD` 单字节长度头（无字节序问题）、分片 15/16 字节远低于协商后的 61 字节 ATT 负载、notify 4 字节的字段顺序与 RSSI 哨兵 `0x7F` 两侧同值。**只要 Nest 处于可连接广播态，「连上 → 发现服务 → 订阅 → 写 3 片凭据 → 设备落 NVS 并联网」这条链路今天能跑通。**
>
> **但小程序侧有三个自己造成的失败注入点，且都不是协议问题：**
> ① `index.js:243-245` 用 `wx.offBluetoothDeviceFound()` **不带参数**摘监听 —— 与该文件 `:153-156` 自己写下的警告直接冲突，会顺带摘掉首页蝴蝶的发现回调；
> ② `:333-338` 停止扫描后**不等回调**立刻 `createBLEConnection()` —— 而项目在 `mixins/page-ble.js:320-321` 已用 800 ms 超时 + once 守卫专门修过这个 iOS 失败模式，Nest 页没继承；
> ③ SSID/密码输入框的 `maxlength` 是**字符**数（32/64），固件校验的是**字节**数（32/64），中文 SSID/密码会在**最后一片**被设备判形状非法而拒 —— 失败发生在写完前两片之后。
>
> **更根本的是：小程序侧没有任何让设备进入广播态的手段。** 固件侧 P0（`P1` §4）已证明「设备拿过一次凭据后配网入口永久关闭、永不广播」，小程序无论重试多少次都扫不到。而 `index.wxml:89` 仍写着「换网络只需再走一遍这一页」—— 这句话今天不成立。
>
> **一句话：协议不用改；要改的是链路时序、常量口径，以及与固件 P0 配套的用户提示（扫不到时要说清「请在终端上重新打开 Wi-Fi 设置」，而不是让用户干等）。**

---

## 2. 协议对账总表

| # | 检查项 | 小程序侧 `文件:行号` | 固件侧 `文件:行号` | 一致 | 风险 |
|---|--------|---------------------|-------------------|------|------|
| 1 | 服务 UUID `9f7d0010-…0001` | `pages/nest-provision/index.js:24`；`utils/ble-protocol.js:29` | `nest_wifi_prov.c:76`（`NEST_PROV_UUID_INIT(0x10)`，`:72-74` 字节序） | ✅ | 无 |
| 2 | 写特征 `9f7d0011` | `index.js:26`；`ble-protocol.js:32` | `nest_wifi_prov.c:77`（`0x11`） | ✅ | 无 |
| 3 | 通知特征 `9f7d0012` | `index.js:28`；`ble-protocol.js:35` | `nest_wifi_prov.c:78`（`0x12`） | ✅ | 无 |
| 4 | 读特征 `9f7d0013` | `ble-protocol.js:38` 定义；**页面内未使用** | `nest_wifi_prov.c:79 / :157 / :592-604` | ⚠️ 死常量 | 小程序根本不读，固件未做 UTF-8 截断的缺陷今天不可见 |
| 5 | 服务类型 primary（决定 `services` 过滤能否命中） | 依赖之，`index.js:253` | `nest_wifi_prov.c:131` `.type = BLE_GATT_SVC_TYPE_PRIMARY` | ✅ | 无 |
| 6 | 凭据载荷 `[total_len]SSID\0PASSWORD` | `utils/wifi-cred.js:47-59`（`:48 buffer[0]=total`、`:54 buffer[offset]=0`） | `nest_wifi_prov.c:318-336`（`:319 total=data[0]`、`:335 memcpy(s_cred_buf,&data[1],len-1)`） | ✅ | 无 |
| 7 | `total_len` 字节数与字节序 | 1 字节，`:48 buffer[0] = total` | 1 字节，`:319 uint8_t total = data[0]` | ✅ | 单字节，无字节序问题 |
| 8 | 分片重组（首片带头 / 续片纯内容 / 收满即收） | `wifi-cred.js:63-78`（`:70 budget`） | `nest_wifi_prov.c:335-336 / :343-344 / :348` | ✅ | 无 |
| 9 | 凭据总长上限 128 | `wifi-cred.js:15 WIFI_CRED_MAX_LEN = 128` | `nest_wifi_prov.c:34 NEST_PROV_CRED_MAX_LEN 128`；`s_cred_buf[128]`（`:92`） | ✅ | 无 |
| 10 | 分片大小 vs MTU | `wifi-cred.js:14 = 15`（首片 16，`:70`） | 协商结果 `min(247,64)=64` → 负载 61（`sdkconfig:1217`） | ✅ 安全 | **注释漂移**：小程序 3 处写 247（`index.js:31/345`、`wifi-cred.js:13`），实际 64 |
| 11 | 写类型（带响应写） | `index.js:419` `props.writeNoResponse && !props.write ? 'writeNoResponse' : 'write'` | `:139` `WRITE \| WRITE_NO_RSP` → 求值 false → `'write'` | ✅ | 无 |
| 12 | notify 载荷 4 字节字段顺序 `state/flags/rssi/reserved` | `index.js:55-70`（`:65-68`） | `nest_wifi_prov.c:228-237`（`out[0..3]`） | ✅ | 无 |
| 13 | RSSI 哨兵 0x7F | `index.js:53 RSSI_UNKNOWN = 0x7f` | `nest_wifi_prov.c:36 NEST_PROV_RSSI_UNKNOWN 0x7F` | ✅ | 无 |
| 14 | 状态机枚举 0..4 | `index.js:41-45` | `nest_wifi.h:22-28` | ✅ | 无 |
| 15 | flags 位 `0x01/0x02/0x04` | `index.js:48-50` | `nest_wifi_prov.c:39-41` | ✅ | 无 |
| 16 | **SSID/密码长度口径（字符 vs 字节）** | `index.wxml:71 maxlength="32"`、`:77 maxlength="64"` | `nest_wifi.h:13-14` `SSID_LEN 33 / PASS_LEN 65`；`nest_wifi_prov.c:372 ssid_len < 33 && pass_len < 65` | ❌ **不一致** | 中文凭据在**最后一片**被拒 |
| 17 | 空密码（开放网络） | `wifi-cred.js:19-21` 强制 `password.length >= 8` | `nest_wifi_prov.c:372` 允许 `pass_len == 0`；`nest_wifi.c:243` 接受空串 | ❌ **不一致** | 无密码热点配不了 |
| 18 | 广播里确有 128 位服务 UUID | 按此过滤：`index.js:253 / :279` | `nest_wifi_prov.c:484-486`（`uuids128_is_complete = 1`） | ✅ | 过滤器本身成立；**不等于广播真的在响**（P1 §3-D） |
| 19 | 连接超时 | `index.js:32 CONNECT_TIMEOUT_MS = 10000` → `:340 timeout` | 无对等概念 | — | 与固件蝴蝶扫描 100 % 占空（P1 §5）叠加时偏紧 |
| 20 | 陈旧半包窗口 5 s | 单片间隔 `index.js:35 = 50 ms`，无跨会话保护 | `nest_wifi_prov.c:47 / :310-316` | ⚠️ 半对齐 | 断连不清 `s_cred_active`（P1 #8），5 s 内续传会污染 |

**不一致项汇总：#16（字符 vs 字节）、#17（空密码）。** 其余全部逐字一致。

---

## 3. 逐项详解

### A. 入口与发现

#### A-1 页面入口（**存在，且是首页显式入口**）

页面已在 `app.json` 注册：

```json
/* wechat_miniprogram/miniprogram/app.json:2-6 */
  "pages": [
    "pages/index/index",
    "pages/purchase/index",
    "pages/nest-provision/index"
  ],
```

首页有真实跳转代码：

```js
/* miniprogram/pages/index/index.js:301-311 */
  // 08 配网块底部的「为终端设备配网」入口 → papillon_nest 独立配网页。
  // 不在这里做任何前置判断（比如「没连蝴蝶不给进」）：终端配网与蝴蝶完全独立，
  // 用户完全可以一台蝴蝶都没连就先把终端配好，而且那页自带自己的扫描与连接。
  gotoNestProvision() {
    wx.navigateTo({
      url: '/pages/nest-provision/index',
      fail: () => {
        wx.showToast({ title: '配网页打不开', icon: 'none' })
      }
    })
  },
```

入口 UI 在首页 08 章配网块底部：

```html
<!-- miniprogram/pages/index/index.wxml:438-441 -->
      <view class="wifi-nest-entry" aria-role="button" bindtap="gotoNestProvision" hover-class="wifi-nest-entry-hover">
        <text class="wifi-nest-entry-text">为终端设备（PAPILLON NEST）配网</text>
        <text class="wifi-nest-entry-arrow">→</text>
      </view>
```

**结论：页面不是死的，入口存在且无条件开放（不依赖是否已连蝴蝶）。** 但它是 `wx.navigateTo` 的二级页，用户必须先滚到首页 08 章并展开 Wi-Fi 块才能看到 —— 入口深度偏深，不在一级导航。

#### A-2 扫描过滤条件（按 UUID 过滤，且**双层**；但**无 iOS/Android 分叉**）

第一层，`startBluetoothDevicesDiscovery` 的 `services` 参数：

```js
/* miniprogram/pages/nest-provision/index.js:249-253 */
    wx.startBluetoothDevicesDiscovery({
      allowDuplicatesKey: false,
      // 终端的 ADV 包里就是这一条完整的 128 位服务 UUID（名字在 scan response 里），
      // 所以连接前就能确定「这是终端」，不必先连上再问。
      services: [NEST_PROV_SERVICE_UUID],
```

第二层，发现回调里再判一次 UUID（不看名字）：

```js
/* index.js:275-281 */
    found.forEach(device => {
      const uuids = (device.advertisServiceUUIDs || []).map(normalizeUuid)
      // **只看 UUID，不看名字**：名字给人看，UUID 给程序分流。
      // （反向的坑在 index 页修过 —— 那边按 `PAPILLON-` 前缀会把终端误收成蝴蝶。）
      if (!device.deviceId || uuids.indexOf(NEST_PROV_SERVICE_UUID) < 0) {
        return
      }
```

固件侧确认广播里确有该 UUID（`nest_wifi_prov.c:484-486`，`uuids128_is_complete = 1`），且服务是 primary（`:131`），所以 `services` 过滤在原理上可命中。

**关于 iOS/Android 行为差异：未找到任何处理。** 对 `iOS|安卓|Android` 的检索在该页内只命中 1 条与扫描无关的注释：

```js
/* index.js:451-452 */
        // 订阅后先 read 一次：既强制 CCCD 写入确认（iOS 上连续订阅时第一个
        // notify 通道可能静默失效），也顺手拿到第一份状态。
```

对照蝴蝶链路（同一项目、同一批机型）已经为扫描/建链积累了大量平台特化处理，Nest 页一条都没有：

```js
/* miniprogram/mixins/page-ble.js:320-321 */
      // BLE 建链与设备发现不能并发；等待系统确认停止扫描，避免 iOS 微信下连接直接失败。
      // 2026-10-07：这条链路上任何一环不回调，连接就会永久停在 busy —— …
/* miniprogram/mixins/page-ble.js:399 */
      // 部分 iOS 微信版本不支持 setBLEMTU，需 fail 兜底。
```

> **判定（P1 · 高风险）**：双层过滤只能兜住「多收」，**兜不住「收不到」**。若某平台/机型因 `services` 参数过滤过度而一台都不回，页面会永远停在「正在寻找附近的终端设备…」且无超时、无兜底重扫（见 A-3）。这是真机首次配网最容易踩的一条，且**只能靠真机验证**——代码层面无懈可击也无破绽。

#### A-3 连接超时 / 重扫 / 失败提示

| 机制 | 实现 | 行号 | 评价 |
|------|------|------|------|
| 连接超时 | `CONNECT_TIMEOUT_MS = 10000`，传给 `wx.createBLEConnection({ timeout })` | `index.js:32 / :338-340` | 10 s。叠加固件蝴蝶扫描 100 % 占空（P1 §5）偏紧 |
| 扫描超时 | **未找到**。`startBluetoothDevicesDiscovery` 无 `stop`/超时，页面也没有 scan 定时器 | — | 扫不到会无限转圈，只有 `emptyHint` 文案 |
| 自动重扫 | **未找到**。只有用户手动点按钮 | `index.wxml:42` | 见下 |
| 重扫入口 | 扫描面板按钮，文案随状态在「扫描终端设备」/「继续扫描」间切换 | `index.wxml:42`；`index.js:216-228` | 可用，但 `startScan()` 开头有 `if (this.data.connected)` 门禁 |
| 蓝牙初始化失败 | `errorText = 蓝牙初始化失败：${errMsg}` | `index.js:230-239` | ✅ |
| 扫描失败 | `errorText = 扫描失败：${errMsg}` | `index.js:257-263` | ✅ |
| 连接失败 | `errorText = 连接失败：${errMsg}` | `index.js:358-372` | ✅ |
| 服务/特征发现失败 | `failConnection()` 统一文案 + 断开连接 | `index.js:388 / :395 / :412 / :423 / :457` | ✅ |
| 被动断连 | `errorText = 与终端的蓝牙连接已断开`，不弹窗 | `index.js:462-483` | ✅ |
| 空列表引导 | `emptyHint = 正在寻找附近的终端设备…` | `index.js:226 / :255 / :307` | 只有这一句，**没有「没找到时该做什么」的指引** |

```js
/* index.js:216-220 */
  startScan() {
    if (this.data.connected) {
      wx.showToast({ title: '请先断开当前终端', icon: 'none' })
      return
    }
```

---

### B. 协议对账（核心节）

#### B-4 UUID 逐字一致性（✅ 全部一致）

小程序侧三处定义（页面内一份、`ble-protocol.js` 一份）：

```js
/* miniprogram/pages/nest-provision/index.js:24-28 */
const NEST_PROV_SERVICE_UUID = '9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 凭据写入：[总长]SSID\0PASSWORD（分片）—— 字节格式与蝴蝶逐字节相同
const NEST_PROV_CRED_UUID = '9f7d0011-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 配网状态（notify + read）：[state][flags][rssi][reserved]
const NEST_PROV_STATUS_UUID = '9f7d0012-3d5a-4f6b-9f8d-8b6f3a2c0001'
```

```js
/* miniprogram/utils/ble-protocol.js:29-38 */
const NEST_PROV_SERVICE_UUID = '9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001'
const NEST_PROV_CRED_UUID = '9f7d0011-3d5a-4f6b-9f8d-8b6f3a2c0001'
const NEST_PROV_STATUS_UUID = '9f7d0012-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 当前 SSID（read，UTF-8 变长）
const NEST_PROV_SSID_UUID = '9f7d0013-3d5a-4f6b-9f8d-8b6f3a2c0001'
```

固件侧 128 位初始化（空中字节序为逆序）：

```c
/* papillon_nest/main/nest_wifi_prov.c:72-79 */
#define NEST_PROV_UUID_INIT(seq)                                                                   \
    BLE_UUID128_INIT(0x01, 0x00, 0x2c, 0x3a, 0x6f, 0x8b, 0x8d, 0x9f, 0x6b, 0x4f, 0x5a, 0x3d, seq,   \
                     0x00, 0x7d, 0x9f)

static const ble_uuid128_t s_service_uuid = NEST_PROV_UUID_INIT(0x10);
static const ble_uuid128_t s_cred_uuid = NEST_PROV_UUID_INIT(0x11);
static const ble_uuid128_t s_status_uuid = NEST_PROV_UUID_INIT(0x12);
static const ble_uuid128_t s_ssid_uuid = NEST_PROV_UUID_INIT(0x13);
```

反转 16 字节得 `9f7d00<seq>-3d5a-4f6b-9f8d-8b6f3a2c0001`，与小程序侧**逐字符一致**（含大小写、连字符）。比较处统一走 `normalizeUuid()` 转小写（`index.js:117-119 / :279 / :384 / :409-410`），不受大小写影响。

> ⚠️ **复制事实**：三个 UUID 在小程序里**有两份独立定义**（`index.js:24-28` 与 `ble-protocol.js:29-38`），而 `index.js` 根本没有 `require('../../utils/ble-protocol')`。`ble-protocol.js` 那份只被首页链路使用。**改一处不会同步另一处。** 同理 `BLE_TARGET_MTU = 247` 也在两处各写一遍（`index.js:31`、`ble-protocol.js:59`）。

#### B-5 凭据载荷（✅ 一致）

小程序组包：

```js
/* miniprogram/utils/wifi-cred.js:40-61 */
function encodeWifiCredentials(ssid, password) {
  const ssidBytes = stringToUtf8Bytes(ssid || '')
  const passBytes = stringToUtf8Bytes(password || '')
  const total = ssidBytes.length + 1 + passBytes.length
  if (total <= 0 || total > WIFI_CRED_MAX_LEN) {
    return null
  }
  const buffer = new Uint8Array(total + 1)
  buffer[0] = total
  let offset = 1
  ssidBytes.forEach(item => {
    buffer[offset] = item
    offset += 1
  })
  buffer[offset] = 0
  offset += 1
  passBytes.forEach(item => {
    buffer[offset] = item
    offset += 1
  })
  return buffer
}
```

固件解析：

```c
/* papillon_nest/main/nest_wifi_prov.c:318-336 */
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
        ...
        memcpy(&s_cred_buf[s_cred_pos], data, len);
        s_cred_pos += len;
    }
```

**`total_len` = 1 字节、无字节序概念（单字节），两侧同为「首片 1 字节头 + 内容，续片纯内容」。一致。** 小程序侧 UTF-8 编码用 `encodeURIComponent` 手工解码（`wifi-cred.js:23-38`），不依赖 `TextEncoder`（基础库兼容性更好）。

#### B-6 分片大小与 MTU（✅ 功能安全 / ❌ 注释漂移）

```js
/* utils/wifi-cred.js:11-15 */
// 单包内容字节数。默认 MTU 23 → ATT 负载 20 字节，首片额外多带 1 字节 total 头。
// 协商 MTU 247 后凭据可一次性塞进单包，省去多次分片与多次连接事件（固件端
// CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU 已配 247）。
const WIFI_CRED_CHUNK_PAYLOAD = 15
const WIFI_CRED_MAX_LEN = 128
```

```js
/* utils/wifi-cred.js:68-71 */
  while (cursor < total) {
    // 首片多带 1 字节 total 头，仍控制在单包 ATT 负载内（默认 MTU 23）
    const budget = cursor === 0 ? WIFI_CRED_CHUNK_PAYLOAD + 1 : WIFI_CRED_CHUNK_PAYLOAD
```

实测固件侧：

```
papillon_nest/sdkconfig:1217        CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=64
papillon_nest/sdkconfig.defaults:16 CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=64
```

协商结果 `min(247, 64) = 64` → ATT 负载 **61** 字节。分片 15/16 字节**远低于 61 与默认 20 两种负载**，安全。

小程序请求 MTU 但完全不依赖其结果（`fail` 空实现）：

```js
/* index.js:345-353 */
        // MTU 协商：固件端 NimBLE 的 PREFERRED_MTU 已配 247，协商成功时凭据 1 片发完。
        // 必须在订阅 notify 之前发起；失败安静回退到默认 23（多几片而已，不影响功能）。
        if (typeof wx.setBLEMTU === 'function') {
          wx.setBLEMTU({
            deviceId,
            mtu: BLE_TARGET_MTU,
            fail: () => {}
          })
        }
```

> **分片超过 (MTU-3) 会怎样？** 微信侧 `writeBLECharacteristicValue` 超长会被基础库直接拒（`fail` 回调，`index.js:712-721` 会显示「凭据下发失败」），或由蓝牙栈分片；固件侧 `handle_cred_write()` 首行就拒 `om_len > sizeof(data)`（`:291-296`，`data[129]`）。**当前 15/16 字节不会触发。** 但注释写 247 而实际 64，未来若有人「按注释优化成整包单发」，会在 61 字节处静默截断/报错 —— 与 P1 #6 同一条漂移，本次不改。

#### B-7 通知订阅与 4 字节解析（✅ 一致）

```js
/* index.js:55-70 */
function parseStatusPacket(value) {
  if (!value) {
    return null
  }
  const view = new Uint8Array(value)
  if (view.byteLength < STATUS_LEN) {
    return null
  }
  const rssiRaw = view[2]
  return {
    state: view[0],
    flags: view[1],
    // int8：负数在 0x80~0xFF 区间，0x7F 是「未联网、没有 RSSI」
    rssi: rssiRaw === RSSI_UNKNOWN ? null : (rssiRaw > 127 ? rssiRaw - 256 : rssiRaw)
  }
}
```

```c
/* papillon_nest/main/nest_wifi_prov.c:228-237 */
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

字段顺序 `state / flags / rssi / reserved` 两侧一致；哨兵两侧同为 `0x7F`（`index.js:53` vs `nest_wifi_prov.c:36`）。第 4 字节 reserved 小程序忽略，固件恒 0。

订阅与兜底：

```js
/* index.js:428-439 / :451-454 */
  enableStatusNotify(deviceId, serviceId, characteristicId) {
    wx.notifyBLECharacteristicValueChange({
      deviceId, serviceId, characteristicId, state: true,
      success: () => {
        ...
        // 用**具名监听**注册（不带参数的 off 会摘掉 index 页的回调，见 onLoad 注释）
        wx.onBLECharacteristicValueChange(this._statusListener)
        wx.onBLEConnectionStateChange(this._connListener)
        ...
        // 订阅后先 read 一次：既强制 CCCD 写入确认（iOS 上连续订阅时第一个
        // notify 通道可能静默失效），也顺手拿到第一份状态。
        this.readStatus()
        this.startStatusPoll(deviceId, serviceId, characteristicId)
```

再加一条 2 s 轮询作为 notify 的备份通道（`index.js:36-38 / :542-562`），且回调按 `deviceId + characteristicId` 双重过滤（`index.js:581-590`）。**这一段写得比蝴蝶链路还稳，是本次体检最健康的模块。**

#### B-8 读当前 SSID `9f7d0013`（⚠️ 小程序侧**根本不读**）

`NEST_PROV_SSID_UUID` 在 `ble-protocol.js:38` 定义、`:335` 导出，但**全仓无任何使用点**（`grep` 结果仅此两行）。`nest-provision/index.js` 只发现 `0011` 与 `0012`：

```js
/* index.js:408-414 */
        const list = res.characteristics || []
        const credChar = list.find(item => normalizeUuid(item.uuid) === NEST_PROV_CRED_UUID)
        const statusChar = list.find(item => normalizeUuid(item.uuid) === NEST_PROV_STATUS_UUID)
        if (!credChar || !statusChar) {
          this.failConnection('终端固件未提供配网特征，请升级终端固件')
          return
        }
```

固件侧 `append_ssid()` 未做 UTF-8 截断（P1 #10）：

```c
/* papillon_nest/main/nest_wifi_prov.c:592-604 */
static int append_ssid(struct os_mbuf *om)
{
    const char *ssid = nest_wifi_get_ssid();
    size_t len = ssid ? strlen(ssid) : 0;
    if (len == 0) {
        return 0;
    }
    int rc = os_mbuf_append(om, ssid, (uint16_t)len);
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}
```

**回答「小程序侧有没有做保护」：没有，也不需要 —— 它不读这个特征。** 因此固件侧该缺陷今天**不可见**；但反过来说，小程序也失去了「重启后回显当前网络」的能力，而这个特征的存在价值正是固件注释里写的那件事：

```c
/* nest_wifi_prov.c:153-155 */
            /* 9f7d0013 - current SSID, read-only. v1 optional: the mini
             * program just wrote the SSID, but this lets a later version
             * show "which network am I on" after a reboot. */
```

---

### C. 状态机与用户体验

#### C-9 完整流程与每一步的 UI 反馈

| 步骤 | 代码位置 | UI 反馈 |
|------|---------|---------|
| 打开页面 | `index.js:151-160 onLoad` → `checkPrivacyThenScan()` | 隐私未授权时换成按钮「同意隐私协议后扫描」（`index.wxml:41`） |
| 扫描 | `startScan()` `:216-240` → `openBluetoothAdapter` → `scanDevices()` `:242-265` | 按钮 `loading="{{scanning}}"`；标题「正在寻找 N 台」；空列表 `emptyHint` |
| 选设备 | 列表项 `bindtap="connectDevice"`（`index.wxml:49`） | 该项显示「连接中」（`index.wxml:54`） |
| 连接 | `:317-374`；点击瞬间停扫描 `:333-336` | `statusText = 正在连接终端…`；失败 `errorText = 连接失败：…` |
| MTU 协商 | `:345-353`，结果不用 | 无反馈（静默） |
| 发现服务 | `:376-398`；**固定 500 ms 延迟** `:354-356` | 无正面反馈；失败 `failConnection('这台设备没有终端配网服务…')` |
| 发现特征 | `:400-426` | 无正面反馈；失败 `failConnection('终端固件未提供配网特征…')` |
| 订阅 notify | `:428-460` | `statusText = 读取终端状态…` → `connected: true`，显示设备名 + 「蓝牙已连接」（`index.wxml:35-38`） |
| 写凭据 | `writeCredentials()` `:660-687` → `writeCredChunks()` `:689-723`，片间 50 ms | `deliverText = 正在下发 Wi-Fi 凭据` + 主按钮 `loading`（`index.wxml:85`） |
| 写完成 | `:693-701` | `deliverText = 凭据已下发` + Toast「凭据已下发」；**注意：这是「手机侧下发完」，不是「配网成功」** |
| 等通知 | `:542-562` 2 s 轮询 + notify | `statusText` 由 `describeStatus()` 驱动：`连接中…` / `已收到凭据` / `已联网` / `连接失败，请检查密码或信号` / `凭据未能保存，网络不会被记住` |

状态文案的唯一档位源，优先级「失败 > 已联网 > 连接中 > 其余」：

```js
/* index.js:80-108（摘录） */
function describeStatus(state, flags) {
  ...
  if (state === STATE_FAILED) {
    return storeFailed
      ? { text: '凭据未能保存，网络不会被记住', tone: 'err' }
      : { text: '连接失败，请检查密码或信号', tone: 'err' }
  }
  if (state === STATE_CONNECTED) {
    return { text: '已联网', tone: 'ok' }
  }
  if (state === STATE_CONNECTING) {
    return { text: '连接中…', tone: 'idle' }
  }
```

**「配网中」的持续指示（小程序侧）**：有 —— 两条并排的 chip：`deliverText`（手机侧下发进度）与 `statusText`（设备侧事实），加一颗 Wi-Fi 指示灯 `wifi-pilot-{{statusTone}}`（`index.wxml:10-24`）。指示灯语义刻意与首页蝴蝶那套**不同**，且写死在样式注释里：

```css
/* pages/nest-provision/index.wxss:85-89 */
/* ⚠️ 终端这一页的「亮起」判据 = **已联网（state=3）**，与 08 章蝴蝶那套**不同**：
   蝴蝶的配网是「投递」，永远没有联网稳态，所以它收到凭据就算成功（credReady ∪ connected）；
   终端的配网是「加网」，已联网才是它唯一的事实 —— 停在「已收到凭据」说明还在路上，不算成。 */
```

> 说明：冻结手册里「琥珀色『配网中』指示」是 **Nest 屏幕侧**的要求，小程序侧没有琥珀档；本页 `tone` 只有 `idle / ok / err` 三档（`index.js:87-107`），中间态一律 `idle`。这是已知且刻意的，不列为缺陷。

#### C-10 失败与重试

| 场景 | 提示 | 能否不重启页面重试 |
|------|------|-------------------|
| 密码写错 | 设备回报 `state=4` → `连接失败，请检查密码或信号`（`:88`）；或手机侧写失败 → `凭据写入失败：…`（`:719`） | **能**：改密码后再点「下发 Wi-Fi 凭据」即可（`writeCredentials()` 无一次性门禁，`:660-669`）。但**前提是设备还在广播/还连着** —— 固件侧 P0 会在首次写入后永久关闭入口 |
| NVS 写失败 | `凭据未能保存，网络不会被记住`（`:87`） | 同上 |
| 设备断连 | `与终端的蓝牙连接已断开`（`:481`），`connected/ready` 全部复位 | **能**：`startScan()` 的 `if (this.data.connected)` 门禁此时已解除（`:217-220`），可重扫重连 |
| 连接超时 10 s | `连接失败：{errMsg}`（`:370`） | **能**：重扫重连 |
| 凭据超长 | `Wi-Fi 信息超长：N 字节，设备上限 128 字节…`（`:675`） | 能 |
| 扫不到 | 只有 `正在寻找附近的终端设备…` | 只能手动点「继续扫描」；**无超时、无自动重扫、无「请检查终端是否处于配网态」的指引** |

> **重试的最大盲区**：所有失败提示都没有告诉用户「终端侧可能已经退出配网态 / 已停止广播」。固件侧 P0 的症状（扫不到）与「设备没上电」在小程序上表现完全一致。

#### C-11 配网成功后能否再次进入并改 Wi-Fi

**小程序侧：没有任何阻断，也没有任何提示 —— 它以为随时可以再来一遍。**

```html
<!-- pages/nest-provision/index.wxml:89 -->
    <view class="wifi-note">凭据写进终端的 NVS：立即生效，断电重启后也会自动重连。换网络只需再走一遍这一页。</view>
```

这句话在今天**不成立**（固件侧 `nest_wifi_prov.c:774-780` 成功后 `s_adv_stop = true`，加上 NVS 门禁 `nest_radio_coex.c:423`，overlay 再也打不开 → 永不广播）。小程序侧没有任何与之对应的处理：没有「已配网设备不再广播」的检测、没有「请在终端屏幕上重新打开 Wi-Fi 设置」的引导、断开后重扫也只会在 `emptyHint` 里空转。

**小程序侧唯一能做的补救（不改固件也成立）**：在扫不到设备时给出明确指引文案。这正是 C-10 盲区的同一处修正点。

#### C-12 断开后是否释放资源 / 是否停止扫描

```js
/* index.js:162-173 */
  onUnload() {
    this._unloaded = true
    this.teardownConnection()
    // ⚠️ 不调 wx.closeBluetoothAdapter()：适配器是应用级的，index 页可能正连着
    //    一只蝴蝶，关掉会把它的连接一起拆了。这里只收拾自己的那一份。
    if (wx.offBLECharacteristicValueChange) {
      wx.offBLECharacteristicValueChange(this._statusListener)
    }
    if (wx.offBLEConnectionStateChange) {
      wx.offBLEConnectionStateChange(this._connListener)
    }
  },
```

```js
/* index.js:527-538 */
  teardownConnection() {
    if (this._statusPollTimer) {
      clearInterval(this._statusPollTimer)
      this._statusPollTimer = null
    }
    if (this._statusListener && wx.offBLECharacteristicValueChange) {
      wx.offBLECharacteristicValueChange(this._statusListener)
    }
    if (this._connListener && wx.offBLEConnectionStateChange) {
      wx.offBLEConnectionStateChange(this._connListener)
    }
  },
```

**释放了**：轮询定时器、两个具名监听（都带 listener 参数，正确）。

**没释放的（P1 · 缺陷）**：
1. **`onUnload` 不调 `wx.closeBLEConnection()`** —— 用户在连着 Nest 时直接返回首页，BLE 连接保持打开，白占固件 `CONFIG_BT_NIMBLE_MAX_CONNECTIONS=4` 中的一个名额，且 Nest 侧 `s_client_connected` 仍为真 → `reconcile_advertising()` 的 `want = mode && !stop && !client` 恒假，这台设备对其它手机也不再广播。
2. **`onUnload` / `teardownConnection` 都不调 `wx.stopBluetoothDevicesDiscovery()`** —— 若在扫描中返回，扫描继续在后台跑。
3. `startScan()` 里 `wx.offBluetoothDeviceFound()` **不带参数**（`:243-245`），按微信 `off*` 系列语义会移除**全部**发现回调，包括首页 `mixins/page-ble.js:166` 注册的那一个 —— 而这正是同一文件 `:153-156` 明确警告过的反模式：

```js
/* index.js:153-156 */
    // ⚠️ 全局 BLE 回调是**应用级**的，index 页也在用（它可能正连着蝴蝶）。
    //    所以这里只注册**自己的**具名监听、注销时也必须带上同一个引用
    //    （wx.off...（listener)），**绝不**调用不带参数的 off —— 那会把
    //    index 页的状态包回调一起摘掉，蝴蝶会「突然不再更新」。
```

（`pages/index/index.js:352` 在首页 `onUnload` 里也有同样的无参 `offBluetoothDeviceFound()`，但那是首页自己销毁自己，语义上无碍；Nest 页是**二级页**，会摘掉仍存活的首页回调。）

---

### D. 与蝴蝶（papillon_wing）链路的关系

#### D-13 能否同时连蝴蝶和 Nest

`utils/ble-protocol.js` 里两个服务段确实是同家族、不重叠：

```js
/* utils/ble-protocol.js:5-17 */
const SERVICE_UUID = '9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001'
const STATUS_UUID = '9f7d0002-...'
const COMMAND_UUID = '9f7d0003-...'
const ACK_UUID = '9f7d0004-...'
const DEVICE_INFO_UUID = '9f7d0005-...'
const WIFI_CRED_UUID = '9f7d0006-3d5a-4f6b-9f8d-8b6f3a2c0001'
```

**关于微信 BLE 的连接数限制：代码里未找到任何处理。** 全仓 `miniprogram/` 检索 `连接数 / MAX_CONN / maxConn / 同时连接 / 连接上限` → **零命中**。

代码里唯一的「并发保护」是 Nest 页自己的单连接门禁，以及首页按 UUID 把 Nest 排除在蝴蝶 session 之外：

```js
/* index.js:217-220 */
    if (this.data.connected) {
      wx.showToast({ title: '请先断开当前终端', icon: 'none' })
      return
    }
```

```js
/* miniprogram/mixins/page-ble.js:204-212 */
      // 终端也广播 PAPILLON-NEST-xxxxxx，会被名字判据 `PAPILLON-` 前缀误认成蝴蝶，
      // 然后以「蝴蝶」身份进 session 列表 —— 所有蝴蝶逻辑（状态包解析 / OTA /
      // 温湿度）会跑在一个根本没有状态包的设备上。名字给人看，UUID 给程序分流。
      const isNest = serviceUuids.indexOf(NEST_PROV_SERVICE_UUID) >= 0
      const looksLikePapillon = !isNest && (looksLikePapillonName(name) || serviceUuids.indexOf(SERVICE_UUID) >= 0)

      if (!looksLikePapillon || !device.deviceId) {
        return
      }
```

> **判定**：技术上**能同时连**（两条链路各自 `createBLEConnection`，回调按 `deviceId` 分流，注释也明确考虑了「index 页可能正连着一只蝴蝶」，`index.js:153-156 / :581-590`）。但**没有任何连接数上限保护** —— 首页可连多只蝴蝶（sessions 是 map），加上这一台的 Nest，逼近固件 `MAX_CONNECTIONS=4` 时会出现「建链成功但 GATT 服务不可用」这类难诊断的失败。P1 §D-12 已记录 `MAX_DEVICES=9` 与 `MAX_CONNECTIONS=4` 的配置矛盾，两侧叠加风险。

#### D-14 复用同一套分片代码（**核实结论：今天仍然成立**）

固件侧的声称见 `nest_wifi_prov.c:31-33`：

```c
/* papillon_nest/main/nest_wifi_prov.c:31-33 */
/* Same ceiling as papillon_wing so one mini-program implementation covers both.
 * The protocol's own maximum is 1 + 32 + 1 + 64 = 98 bytes (1-byte length
 * header + SSID + NUL + password); the chunk loop tolerates any split. */
```

小程序侧的同一份实现确实被两条链路共用：

```js
/* miniprogram/mixins/page-wifi.js:6-7, 116, 124 */   ← 蝴蝶
  chunkWifiCredentials,
  encodeWifiCredentials,
...
    const buffer = encodeWifiCredentials(ssid, password)
...
    const chunks = chunkWifiCredentials(buffer)
```
```js
/* miniprogram/pages/nest-provision/index.js:15-21, 671, 680 */  ← Nest
const {
  WIFI_CRED_MAX_LEN,
  canSubmitWifi,
  stringToUtf8Bytes,
  encodeWifiCredentials,
  chunkWifiCredentials
} = require('../../utils/wifi-cred')
...
    const buffer = encodeWifiCredentials(ssid, password)
...
    const chunks = chunkWifiCredentials(buffer)
```

固件两侧解析逐行对照：

| 环节 | 蝴蝶 `papillon_wing/main/papillon_ble.c` | 终端 `papillon_nest/main/nest_wifi_prov.c` |
|------|------------------------------------------|-------------------------------------------|
| 上限 | `:43 WIFI_CRED_MAX_LEN 128` | `:34 NEST_PROV_CRED_MAX_LEN 128` |
| 首片取 total | `:442 uint8_t total = data[0];` | `:319 uint8_t total = data[0];` |
| 首片校验 | `:443 total == 0 \|\| total > WIFI_CRED_MAX_LEN` | `:320 total == 0 \|\| total > NEST_PROV_CRED_MAX_LEN` |
| 首片取内容 | `:450-451 memcpy(s_wifi_cred_buf, &data[1], len - 1); s_wifi_cred_pos += len - 1;` | `:335-336 memcpy(s_cred_buf, &data[1], len - 1); s_cred_pos = len - 1;` |
| 续片 | `:457-458 memcpy(&s_wifi_cred_buf[s_wifi_cred_pos], data, len); s_wifi_cred_pos += len;` | `:343-344 memcpy(&s_cred_buf[s_cred_pos], data, len); s_cred_pos += len;` |
| 收满判定 | `:461 if (s_wifi_cred_pos >= s_wifi_cred_len)` | `:348 bool complete = s_cred_pos >= s_cred_len;` |
| 形状校验 | `:467-472 memchr('\0')` → `ok = ssid_len > 0 && pass_len > 0` | `:367-372 memchr('\0')` → `ok = ssid_len > 0 && ssid_len < 33 && pass_len < 65` |

> **核实结论：字节布局完全一致，「小程序现有分片代码可直接复用」这句话今天仍然成立 —— 没有任何静默漂移。**
>
> **但有三处语义分叉需要注意**（分片代码可复用 ≠ 校验规则可复用）：
> 1. **空密码**：蝴蝶 `:472` 要求 `pass_len > 0`（拒绝空密码）；终端 `:372` 只要求 `pass_len < 65`（**允许空密码**）。小程序 `wifi-cred.js:19-21` 强制 ≥8 位，把两边的差异都盖住了，开放网络在两条链路上都配不了。
> 2. **陈旧半包**：终端有 5 s 陈旧窗口（`:47 / :310-316`），蝴蝶没有（注释里写明「蝴蝶从不见重复尝试」）。同一份小程序代码在 Nest 侧连点两次下发会踩这条，在蝴蝶侧不会。
> 3. **续片越界阈值**：蝴蝶 `:453` 比 `WIFI_CRED_MAX_LEN(128)`，终端 `:338` 比 `sizeof(s_cred_buf)`；`s_cred_buf` 声明为 `[NEST_PROV_CRED_MAX_LEN]`（`:92`）= 128 —— **数值相同，但表达不同**，未来若改动其中一个数组大小就会分叉。

---

### E. 已有校验脚本

#### E-15 各脚本覆盖范围（逐个读开头注释）

| 脚本 | 字节数 | 覆盖范围（据开头注释） |
|------|--------|----------------------|
| `verify-protocol-parity.js` | 12606 | **小程序 ↔ 电子蝴蝶固件（papillon_wing）** BLE 协议对账：命令码、载荷长度、状态包偏移、标志位 |
| `verify-module-symbols.js` | 5062 | 模块符号完整性扫描：找出「用了但既没在本文件定义、也没 require 进来」的标识符（2026-10-09 `MODE_TEXT_BY_COMMAND` ReferenceError 事故的回归网） |
| `verify-ble-connection.js` | 5237 | 蝴蝶 BLE 建链行为断言（`mixins/page-ble`），含 `testStopFailureAbortsConnection`（停止扫描 fail 时不建链） |
| `verify-scene-grid.js` | 7477 | 九宫格/行星轨道灯效命令的行为断言，重点是 `allowFallback` 不能丢 |
| `verify-split.js` | 5308 | index.js 拆分后的校验：`node --check` 语法 + 真实 require 一次（mock wx/Page）+ 符号引用扫描 |

`verify-protocol-parity.js` 开头注释逐字：

```js
/* scripts/verify-protocol-parity.js:1-13 */
/**
 * 小程序 ↔ 电子蝴蝶固件（papillon_wing）BLE 协议对账。
 *
 * 为什么要有这个脚本：协议常量在仓库两侧各存一份（小程序 utils/ble-protocol.js，
 * 固件 papillon_ble.h/.c）。任何一侧改了命令码、载荷长度、状态包偏移或标志位，
 * 另一侧不会报错，只会表现成"点了没反应/读数不对"。这类漂移靠读代码很难发现，
 * 靠真机试要一轮烧录。这里把两侧常量**从源码里抽出来**逐项比对，秒级出结果。
 *
 * 纪律：只抽取，不复刻。...
 * 运行：node scripts/verify-protocol-parity.js
 */
```

**确认任务书的判断：是的，它对账的是 `papillon_wing`，不是 Nest。** 证据（固件根目录写死为 `papillon_wing`）：

```js
/* scripts/verify-protocol-parity.js:17-31 */
const MP = path.join(__dirname, '..', 'miniprogram')
const FW = path.join(__dirname, '..', '..', 'papillon_wing', 'main')

if (!fs.existsSync(FW)) {
  console.log(`跳过：未找到固件目录 ${FW}`)
  process.exit(0)
}

const proto = require(path.join(MP, 'utils/ble-protocol.js'))
const read = p => fs.readFileSync(p, 'utf8')
const fwH = read(path.join(FW, 'papillon_ble.h'))
const fwC = read(path.join(FW, 'papillon_ble.c'))
const fwEffectsH = read(path.join(FW, 'papillon_effects.h'))
const fwApp = read(path.join(FW, 'app_main.c'))
const mpBle = read(path.join(MP, 'mixins/page-ble.js'))
```

**全脚本检索 `NEST|nest` → 零命中。** 即：**Nest 配网服务今天完全没有任何自动化对账覆盖。**

**扩展到 Nest 的工作量评估（中等，约 1 个脚本增量 + 1 处常量收敛）**：

| 步骤 | 内容 | 难度 |
|------|------|------|
| 1 | **前置重构**：把 `pages/nest-provision/index.js:24-28` 的三个 UUID 常量收敛进 `utils/ble-protocol.js`（那里已有 `:29-38`，且 `0013` 只在那里）。否则脚本 `require` 的是 `ble-protocol.js`，对账的是一份**页面根本没在用**的常量，对账通过也不代表页面正确 | 小（改 1 处 require + 删 5 行），但**必须先做**，否则扩展出来的断言是假的 |
| 2 | 新增 `FW_NEST = .../papillon_nest/main`，`read(nest_wifi_prov.c/.h, nest_wifi.h)`，同样加「目录不存在则跳过」守卫（对齐 `:20-23`） | 小 |
| 3 | **新增一个 128 位 UUID 还原函数**：现有 `fwEnum()`（`:46-54`）只抽 `PREFIX_NAME = 0xNN` 形式的 enum，抽不了 `BLE_UUID128_INIT(...)` 的 16 个字节。需要解析 `NEST_PROV_UUID_INIT(0x10)` 的实参、**逆序**拼成 `9f7d0010-3d5a-...` 再与小程序字符串比 | **中**（本脚本唯一需要新写算法的地方） |
| 4 | 纯文本/正则断言（复用现有 `chk()`，`:36-41`）：状态机 enum（`nest_wifi.h:22-28` ↔ `index.js:41-45`）、flags 位（`nest_wifi_prov.c:39-41` ↔ `index.js:48-50`）、RSSI 哨兵（`:36` ↔ `index.js:53`）、`CRED_MAX_LEN`（`:34` ↔ `wifi-cred.js:15`）、`STATUS_LEN`（`:35` ↔ `index.js:30`） | 小 |
| 5 | 可选：载荷布局断言 —— 从固件 `handle_cred_write()` 抽 `data[0]` / `&data[1]` / `memchr('\0')` 三个特征，断言「首片带头、续片纯内容、NUL 分隔」 | 小～中（脆弱的正则，建议只断言常量） |

> 纪律提醒（对齐脚本 `:9-10`「只抽取，不复刻」）：UUID 必须从 `BLE_UUID128_INIT` 的实参**反算**，不能把 `9f7d0010` 手抄进期望值表 —— 否则就退化成「两份手抄常量互相比」，正是这个脚本存在的意义所反对的。

#### E-16 这些脚本现在能不能跑（**只看代码判断，未执行**）

| 脚本 | 能否跑 | 依据 / 依赖 |
|------|--------|------------|
| `verify-protocol-parity.js` | ✅ 能 | 纯 `fs/path` + `require('utils/ble-protocol.js')`（该文件只有常量与纯函数，无 `wx`）；`papillon_wing/main` 存在于 `/Users/huhonglin/Documents/PapillonLumi/papillon_wing/main`（对得上 `:18` 的 `../../papillon_wing/main`） |
| `verify-module-symbols.js` | ✅ 能 | 纯 `fs/path` 静态扫描，无外部依赖 |
| `verify-ble-connection.js` | ✅ 能 | `require('../miniprogram/mixins/page-ble')` —— 该模块顶层只有 `require('../utils/ble-protocol')`（`page-ble.js:1-30`）与 `module.exports`，方法体内才用 `wx`，模块加载期不触碰 `wx`；脚本自带 harness（`:7-30`） |
| `verify-scene-grid.js` | ✅ 能 | 依赖 `~/.workbuddy/skills/wx-page-behavior-test/scripts/harness.js`，本机**存在**（已确认）；即便不存在也是 `process.exit(0)` 跳过（`:21-24`） |
| `verify-split.js` | ✅ 能 | 用 `execFileSync(NODE, ['--check', f])`（`process.execPath`，不依赖 PATH 里的 node）+ mock `wx`/`Page` 后真实 require |

**Node 版本要求**：仓库**没有 `package.json`**（已确认），无 `engines` 声明。按代码特征推断 —— 用到 `String.prototype.padEnd/padStart`（`verify-protocol-parity.js:39`）、`Object.values`、`Object.assign`、模板串、默认参数、`execFileSync`；**未使用**可选链 `?.` 与空值合并 `??`（已 grep 确认零命中）。**保守最低 Node 8.x，推荐 Node 14+ / 16+**（与微信开发者工具常用基础环境一致）。除 `verify-scene-grid.js` 依赖本机技能 harness 外，**无第三方 npm 依赖，不需要 `npm install`**。

---

## 4. 缺陷与漂移清单（按严重度排序）

| 级别 | # | 问题 | 证据 | 不修会怎样 |
|------|---|------|------|-----------|
| **P0** | 1 | **扫不到设备时无任何诊断与指引**：无扫描超时、无自动重扫、无「终端可能已退出配网态」的提示；而固件侧 P0（NVS 门禁）使「扫不到」成为**最常见**结果 | `index.js:249-264`（无 timeout）；`index.js:226/255/307` 只有一句 `emptyHint`；固件 `nest_radio_coex.c:423`、`nest_wifi_prov.c:774-780` | 用户面对无限转圈，只能自己猜；**这是真机首次配网最可能的表现** |
| **P0** | 2 | **`wx.offBluetoothDeviceFound()` 不带参数**：会摘掉首页蝴蝶的发现回调 —— 正是同文件 `:153-156` 自己警告的反模式 | `index.js:243-245` vs `index.js:153-156`；首页回调在 `mixins/page-ble.js:166` | 从配网页返回后，首页蝴蝶「不再发现新设备」，且无法自恢复（首页回调不会自动重挂） |
| **P0** | 3 | **SSID/密码长度口径不一致（字符 vs 字节）**：输入框 `maxlength` 是字符数 32/64，固件校验的是字节数（`< 33` / `< 65`） | `index.wxml:71 / :77`；`nest_wifi.h:13-14`；`nest_wifi_prov.c:372` | 中文 SSID ≥ 11 字或中文密码 ≥ 22 字时，**前几片都写成功、最后一片被设备拒**，表现为「下发失败」或「设备收到但报形状非法」，用户无从判断是长度问题 |
| **P1** | 4 | **停止扫描后不等回调直接建链**：项目已在蝴蝶链路用 800 ms 超时 + once 守卫修过同一问题，Nest 页没继承 | `index.js:333-338` vs `mixins/page-ble.js:320-347`（注释明确「扫描还在跑就建链，两者并发在 iOS 微信下会直接失败」） | iOS 真机连接失败率上升；且失败后只能手动重扫 |
| **P1** | 5 | **`onUnload` 不断开 BLE 连接、不停止扫描** | `index.js:162-173`、`teardownConnection() :527-538`（两者都无 `closeBLEConnection` / `stopBluetoothDevicesDiscovery`） | 返回首页后 Nest 仍占一个连接名额（`MAX_CONNECTIONS=4`）；固件侧 `s_client_connected` 仍真 → 该设备对任何手机都不再广播 |
| **P1** | 6 | **`services` 过滤无平台兜底 / 无降级路径**：依赖微信 `startBluetoothDevicesDiscovery` 的 `services` 参数，无 iOS/Android 分叉，失败时无「改成不过滤 + 二次判 UUID」的降级 | `index.js:249-253`；页内平台相关注释仅 `index.js:451-452` 一条（且无关扫描） | 若某平台因 `services` 过滤过度，页面**一台都扫不到**，且无任何错误 |
| **P2** | 7 | **Nest 配网服务零自动化对账覆盖**：`verify-protocol-parity.js` 只覆盖 `papillon_wing`，全脚本 `NEST` 零命中 | `verify-protocol-parity.js:2 / :18`；grep `NEST` 无结果 | 本次手工对账的 20 项结论没有回归网，下次任一侧改 UUID/常量无人报警 |
| **P2** | 8 | **Nest UUID 常量在小程序里有两份**（`index.js:24-28` 与 `ble-protocol.js:29-38`），且 `index.js` 不 require 后者 | `index.js:15-28`（只 require `wifi-cred`）；`ble-protocol.js:29-38 / :333-336` | 改一处不同步另一处；也是第 7 项的前置障碍 |
| **P2** | 9 | **「换网络只需再走一遍这一页」文案失实** | `index.wxml:89` vs 固件 `nest_wifi_prov.c:774-780` + `nest_radio_coex.c:423` | 用户按提示操作必然失败，且得不到解释 |
| **P3** | 10 | **MTU 注释 247 vs 实际 64**（小程序 3 处） | `index.js:31 / :345`；`wifi-cred.js:13`；`sdkconfig:1217 = 64` | 当前无害（分片 15/16）；按注释「优化成整包单发」会立刻炸（同 P1 #6） |
| **P3** | 11 | **开放网络配不了**：小程序强密码 ≥8 位，固件允许空密码 | `wifi-cred.js:19-21` vs `nest_wifi_prov.c:372`、`nest_wifi.c:243` | 无密码热点无法配网（蝴蝶侧 `:472` 也拒绝，两条链路一致） |
| **P3** | 12 | `NEST_PROV_SSID_UUID` 是死常量：定义并导出，但无任何使用点 | `ble-protocol.js:38 / :335`；`index.js:408-410` 只发现 `0011/0012` | 无功能影响；掩盖了固件 `append_ssid()` 未做 UTF-8 截断的缺陷（P1 #10），也丢掉了「重启后回显当前网络」的能力 |
| **P3** | 13 | 发现服务前固定 `setTimeout(500)` | `index.js:354-356` | 慢设备上偶发「没有终端配网服务」，重试即可；不如蝴蝶链路的事件驱动稳 |
| **P3** | 14 | 蝴蝶与终端的续片越界阈值表达不同（常量 vs `sizeof`） | `papillon_ble.c:453` vs `nest_wifi_prov.c:338 / :92` | 当前数值相同（128）；改数组大小时静默分叉 |

---

## 5. 给「双通道并存」的输入：从小程序侧看 SoftAP 兜底需要什么

坐标系：小程序侧 BLE 主通道**协议层已通、链路层有 3 个自伤点**；SoftAP 接进来时不能继承这些，也不能继承固件侧「配网入口被 NVS 锁死」的语义债。

### 5.1 入口与通道选择（UX）

| 议题 | 现状 | 建议（小程序侧） |
|------|------|-----------------|
| 入口位置 | 首页 08 章配网块底部一行（`index.wxml:438-441`），`wx.navigateTo` 二级页 | SoftAP 与 BLE 走**同一个入口**进入同一页，在页内做通道切换/回退，不要再加第二个入口 —— 用户不知道「配网」有两种 |
| 通道选择 | 不存在（只有 BLE） | 默认先进 BLE；**扫不到设备**（当前会无限转圈）时自动给出第二条路，而不是让用户干等。触发条件建议复用 P0-1 那条缺失的超时（例如扫描 15 s 无结果） |
| 两步互斥 | 不存在 | 同一时刻只有一条通道 active。BLE 已连上或正在写凭据时，SoftAP 入口禁用；反之进入 SoftAP 流程前先 `disconnect()`（`index.js:485-505`）并停扫描 |
| 失败回退 | BLE 失败只能手动重扫 | 「BLE 试过了、扫不到」→ 一键切 SoftAP；SoftAP 失败 → 回 BLE 并提示「请在终端屏幕上重新打开 Wi-Fi 设置」（这是固件侧 P0 在小程序侧唯一能做的补偿） |

### 5.2 提示文案（必须新增/修正的三处）

| 位置 | 现状 | 建议 |
|------|------|------|
| `index.wxml:57` 空列表 `emptyHint` | 只有「正在寻找附近的终端设备…」 | 超时后改为可操作文案：「没找到终端。请确认终端屏幕上的 Wi-Fi 设置已打开（终端仅在配网模式下广播），或改用 SoftAP 配网」 |
| `index.wxml:89` `wifi-note` | 「换网络只需再走一遍这一页」—— 今天失实 | 改为条件文案，或在固件 P0 修复前直接删掉这句 |
| 无 | 无任何「配网中 / 请勿离开」的过程锁定 | SoftAP 通道尤其需要：手机要切到设备热点，页面必须明确告知用户「正在连接终端热点，系统 Wi-Fi 设置会自动打开」 |

### 5.3 与既有模块的关系

| 模块 | 复用还是新写 | 说明 |
|------|------------|------|
| `utils/wifi-cred.js`（组包 + 分片） | **不适用** | SoftAP（ESP-IDF `wifi_prov_mgr`）走的是 protocomm + protobuf，不是 `[total]SSID\0PASSWORD`。**别把 BLE 那套分片代码套到 SoftAP 上** —— 这是最容易发生的误用 |
| `pages/nest-provision/index.js` 的状态机与 `describeStatus()` | **部分可复用** | 「已联网 / 连接中 / 失败」这套文案与 `tone` 档位（`:80-108`）是通道无关的，SoftAP 应复用同一张表，避免同一产品两套口径 |
| `wifi-cred.js:19-21 canSubmitWifi`（≥8 位密码） | **可复用，但需放宽** | SoftAP 同样面临开放网络问题；建议统一改成「SSID 非空 + 密码 ≤ 64 字节 + 允许空密码（显式二次确认）」，并同时修掉 P3-11 |
| 长度校验（字符 vs 字节） | **必须统一修** | 两条通道都要按**字节**校验（P0-3），建议在 `wifi-cred.js` 里新增一个按字节的 `validateWifiBytes()`，BLE 与 SoftAP 共用 |
| `mixins/page-ble.js` 的 iOS 经验（800 ms 停扫守卫、setBLEMTU fail 兜底、订阅后先 read） | **BLE 通道应补上** | 修 P1-4 时直接照抄这套写法，不要另起炉灶 |

---

## 6. 审计过程说明

- 全程只读。未修改任何仓库文件，未执行 `git add/commit/checkout`，未执行 `scripts/` 下任何脚本（按任务书要求仅从代码判断可运行性）。唯一产物是本报告。
- 小程序侧行号对应 `wechat_miniprogram` 当前磁盘内容；固件侧行号对应 `papillon_nest` / `papillon_wing` 当前磁盘内容，与 `P1` 报告一致。
- 凡未找到的一律写明「未找到」（涉及：扫描超时、自动重扫、微信 BLE 连接数限制处理、`services` 过滤的平台分叉、`verify-protocol-parity.js` 中的 Nest 覆盖、`package.json`/`engines`）。
- 冻结手册 `docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md` 未被读取、未被修改。
