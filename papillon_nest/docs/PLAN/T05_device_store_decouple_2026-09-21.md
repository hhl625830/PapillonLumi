# T05 第一部分：设备表脱离 NimBLE（G-B）

日期：2026-09-21
复杂度：S（纯重构）
性质：**只做 T05 里不依赖真机的那一半**

---

## 1. 为什么只做一半

T05 的完整定义是「设备数 3 → 9（先测量、后改造）」，验收有四条：

| # | 验收项 | 是否需要真机 |
|---|---|---|
| ① | `MAX_DEVICES=9` 下完成 D3 连接压力测量（heap 峰值、连接是否够用、扫描连接是否互饿） | **需要 9 只蝴蝶，做不了** |
| ② | `nest_device_store.h` 不再 include `host/ble_gap.h` | 否 —— **本轮做这个** |
| ③ | 测量结论写入文档 | 依赖① |
| ④ | 测量不通过时给降级方案 | 依赖① |

②的解耦与①的测量互不依赖：换掉地址类型不改变任何运行期行为，也不会影响后续
测量的读数。而且 G-B 原文就指出这个污染会「使 9 蝶迁移时改动面被放大」——
先解耦反而让①做完后的改造更省力。

所以本轮只动②，`MAX_DEVICES` 仍为 3，`MAX_CONNECTIONS` 仍为 4，**没有碰任何容量数字**。

---

## 2. 改动

### L1 头文件不再带 BLE 栈进来

```c
/* nest_device_store.h */
-#include "host/ble_gap.h"

+#define NEST_DEVICE_ADDR_LEN         6
+#define NEST_DEVICE_CONN_HANDLE_NONE 0xFFFF
+
+typedef struct {
+    uint8_t bytes[NEST_DEVICE_ADDR_LEN];
+    uint8_t type;   /* BLE_ADDR_* 值，原样透传 */
+} nest_device_addr_t;
```

`nest_device_t.addr` 与 4 个 API（`upsert` / `find_by_addr` / `mark_connecting` /
`mark_connected`）改用 `nest_device_addr_t`。

### 转换收口在唯一会碰 NimBLE 的模块

`nest_ble_central.c` 内新增 `from_ble_addr()`，并在 GAP 发现回调与连接回调里转换：

```c
const nest_device_addr_t disc_addr = from_ble_addr(&event->disc.addr);
nest_device_t *device = nest_device_store_upsert(&disc_addr, ...);

const nest_device_addr_t peer_addr = from_ble_addr(&desc.peer_ota_addr);
nest_device_store_mark_connected(event->connect.conn_handle, &peer_addr);
```

`connect_device()` 改收自有类型，需要回传给 `ble_gap_connect()` 时再还原成 `ble_addr_t`。

---

## 3. 三个不那么显然的决定

### 3.1 用 `_Static_assert` 押住哨兵值，而不是照抄常量

`BLE_HS_CONN_HANDLE_NONE` 原本被 `nest_device_store.c` 用了 3 次。换成自有常量后，
如果两边数值不一致，后果是静默的——store 会把真实句柄当成"无连接"，或反过来。

我没有去翻 NimBLE 源码抄一个字面值，而是在 BLE 侧写下：

```c
_Static_assert(NEST_DEVICE_CONN_HANDLE_NONE == BLE_HS_CONN_HANDLE_NONE,
               "NEST_DEVICE_CONN_HANDLE_NONE does not match BLE_HS_CONN_HANDLE_NONE");
```

猜错就编译失败，猜对则由编译器背书。**语法检查通过即证明 `0xFFFF` 是对的。**

### 3.2 `ble_gap_connect()` 是异步的，不能喂栈变量

还原出来的 `ble_addr_t` 若放在栈上，`connect_device()` 返回后指针即失效，而连接
流程还在进行。因此用了一个模块级 slot：

```c
static ble_addr_t s_connect_peer;
```

单个 slot 够用，是因为 `s_connecting` 保证同一时刻只有一个连接流程在跑——这一点
写进了注释，免得后人把它当成随手写的全局变量而复用。

### 3.3 `nest_wifi_prov.c` 仍 include `host/ble_gap.h`，这是对的

它自己就是配网 GATT server（要调 `ble_gap_adv_start`），用 BLE 头是本分。
G-B 针对的是 **L1 头文件把 BLE 栈带给所有消费者**，不是禁止任何模块用 BLE。

---

## 4. 验证

| 项 | 结果 |
|---|---|
| G-B 验收（可 grep 复验） | `ble_addr_t` 在 `main/` 中**只出现于 `nest_ble_central.c`**；`nest_device_store.h/.c` 均无 `host/ble_gap.h` |
| 受影响 TU 语法检查 | 27 个 TU 全部 OK（用 `build/compile_commands.json` 的真实参数 `-fsyntax-only`），含 `_Static_assert` |
| 完整构建 | **通过**，`Project build complete` |
| 固件体积 | `0x336ce0` bytes（较上一版 +176 B，即转换代码本身），应用分区余 **79%** |
| 行为等价性 | 纯类型替换 + 集中转换，地址字节与 type 原样透传；**无逻辑改动** |
| 真机验证 | **未做**。改动涉及连接建链路径，需烧录后确认扫描→连接→订阅→写命令全链路无回归 |

---

## 5. 遗留

1. **T05① D3 连接压力测量仍未做** —— 需要 9 只蝴蝶真机，测 heap 峰值、
   `MAX_CONNECTIONS` 是否够用、扫描与连接是否互相饿死。这是 `MAX_DEVICES` 提到 9
   的前置，本轮没有绕过它。
2. **`MAX_DEVICES` 仍是 3**，`range 1 6`，`sdkconfig.defaults` 的 `MAX_CONNECTIONS=4`
   未动 —— 等①的结论出来再改，届时才动容量。
3. G-B 剩余的 `ble_addr_t` 只剩 `nest_ble_central.c` 内的转换边界，属有意保留。
4. `nest_device_store` 现在已无 ESP-IDF / NimBLE 依赖，理论上可以像 `nest_season`
   那样搬上主机做单测（slot 分配、`select_next` 轮转），本次未做。
