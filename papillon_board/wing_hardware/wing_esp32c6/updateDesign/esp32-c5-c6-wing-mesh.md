# ESP32-C5 Mini vs ESP32-C6 Mini 选型与 9-Wing 组网方案

> 适用场景：PAPILLON 项目 — Nest(ESP32-S3) 控制终端 + 多颗 butterfly "wing" 外设组网
> 整理日期：2026-10-26

---

## 1. 芯片对比（Mini 模组 / C5-WROOM-1 vs C6-MINI-1）

| 项目 | ESP32-C5 | ESP32-C6 |
|---|---|---|
| 架构 | 单核 32-bit RISC-V | 单核 32-bit RISC-V |
| 主频 | 240 MHz | 160 MHz |
| LP 核 | 48 MHz | 20 MHz |
| WiFi | **2.4 + 5 GHz 双频** Wi-Fi 6 (802.11ax, 5G 另含 802.11ac) | 2.4 GHz 单频 Wi-Fi 6 |
| BLE | 新一代 (BT Core 6.0 认证；部分资料记为 5.x) | 5.3 |
| 802.15.4 | Thread 1.4 / Zigbee 3.0 | Thread 1.3 / Zigbee 3.0 |
| HP SRAM | 384 KB | **512 KB** |
| LP SRAM | 16 KB | 16 KB |
| PSRAM | 支持 (≤8 MB) | 标准模组无 |
| Flash (模组) | ≤32 MB | ≤8 MB |
| GPIO | ≤22 | 23 |
| ADC 通道 | ≤6 | 7 |
| CAN | 2 × CAN-FD | TWAI / 经典 CAN |
| 深睡电流 | ~12 µA | **~7 µA** |
| 量产 / 生态 | 2025 中量产，ESP-IDF v5.5 起，较新 | 2023 量产，ESP-IDF/Arduino/ESPHome 成熟 |
| 价格 | 较高 | 较低 |

**共同具备**：Wi-Fi 6、BLE、IEEE 802.15.4(Thread/Zigbee)、USB-Serial-JTAG、现代安全、低功耗、ADC/I²C/SPI/UART/I²S/PWM。

---

## 2. 选型结论

| 需求 | 推荐 |
|---|---|
| 需要 **5 GHz** 双频 / 更高算力 / 更大 Flash | **C5** |
| Matter / Thread / Zigbee 智能家居、电池传感器、低成本量产 | **C6** |
| 网关 / Hub 级双频回传 + mesh 双重需求 | **C5** |

- C5 不是"加了 5G 的 C6"：CPU、内存架构、低功耗、蓝牙代际、Flash/PSRAM 选项均有差异。
- C6 反而片上 HP SRAM 更大(512KB)、深睡更低(7µA)、生态更成熟、更便宜。
- 5 GHz 的主要价值是**避开拥挤的 2.4 GHz**（WiFi/BT/Zigbee/Thread 全挤在这），对网关类设备意义大；远距穿墙场景 2.4 GHz 反而更好。

---

## 3. 9-Wing 组网选型

**结论：9 个 wing 端点组网 → 选 ESP32-C6。**

- 9 节点 mesh 最佳协议是 **Thread / Zigbee（802.15.4）**，不是单纯 BLE。
- 现有 wing (ESP32-C3) 只有 BLE、**无 802.15.4**，做不了标准 mesh → 升级到 C6/C5 才有 802.15.4。
- C6 vs C5 在组网场景：
  - **C6**：Thread 自 IDF v5.1(2023) 成熟、深睡 7µA、价格低、外设全 → 9 个电池端点最优。
  - **C5**：仅当 wing 本身需要双频 5GHz 回传或更大 Flash/算力时才值得，代价是生态新(Thread 1.4 仅 v5.5)、深睡 12µA、更贵。

---

## 4. 拓扑原理（为什么需要 bridge / Border Router）

### 4.1 核心矛盾：Nest 与 wing 说两套"无线语言"
| 角色 | 会说的无线语言 |
|---|---|
| Nest (S3) | WiFi、BLE |
| wing (C6) | BLE、**802.15.4（Thread/Zigbee）**、WiFi |
| 9-wing mesh | 只说 **Thread (802.15.4)** |

Thread mesh 内 9 个 wing 用 802.15.4 互聊。Nest **不会 802.15.4**，无法"进群"直接和 wing 通信。需要一个既懂 Nest 语言、又懂 Thread 的**双语节点**做翻译 → C6（同时含 BLE + 802.15.4 + WiFi）正好胜任。

### 4.2 两种摆法
**方案 A — Thread Border Router（接 WiFi，推荐）**
```
Nest(S3, WiFi) ──WiFi/IP──> [C6-BR: WiFi+Thread] ──Thread mesh──> 9 wings
```
C6-BR 把 Thread mesh 接到 WiFi，Nest 用 IP 直接控制 9 个 wing。
- Nest 本就有 WiFi，链路最干净；Thread 原生 IPv6，无需自定义协议。

**方案 B — BLE 桥（保现有架构）**
```
Nest(S3, BLE) ──BLE──> [C6-bridge: BLE+Thread] ──Thread mesh──> 9 wings
```
C6 把 Nest 的 BLE 指令翻译成 Thread 命令下发。
- 改动小，沿用现有 "Nest↔BLE↔wing" 控制习惯，但需自写 BLE↔Thread 映射层。

### 4.3 "1 个常供电 + 8 个深睡"
Thread mesh 需"骨架"常在，路由才稳：
- 9 个里选 **1 个 C6 常供电**（即上面的 BR / bridge），维护 mesh 路由、随时被 Nest 发现。
- 其余 **8 个 C6 电池 + 深睡（7µA）**，平时睡，定时唤醒或事件触发上报/动作（Thread 原生支持 sleepy end device）。

---

## 5. 落到 PAPILLON 项目的建议

- 现有链路：Nest / 微信 + BLE 控 wing（wing 为 ESP32-C3）。
- 扩到 9-wing mesh：
  - **最小改动** → 方案 B：1 颗常供电 C6 做 BLE↔Thread 桥。
  - **架构干净、可扩展** → 方案 A：1 颗 C6 当 Thread BR 接 WiFi，Nest 走 IP。
- 若保留 C3 wing 不想全换：C3 只能 BLE，无法进 Thread mesh；要么全量升 C6，要么 C3 经 BLE 直连 bridge C6 再入 mesh（混合拓扑，复杂度高，不推荐）。

---

## 6. 后续动作（待确认）
- [ ] 确定 Nest→wing 控制路径走 BLE(方案B) 还是 WiFi/IP(方案A)
- [ ] 确认 wing 供电方式（电池 vs 常供电比例）
- [ ] 出 C6 做 Thread BR / BLE-bridge 的 ESP-IDF 最小配置
- [ ] 画具体引脚 / 数据流框图
