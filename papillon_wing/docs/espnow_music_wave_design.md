# nest ↔ 蝴蝶 ESP-NOW 同步协议设计（音乐律动 / 波浪联动）

> 本文档是后续 **nest 控制终端（ESP32-S3R8）↔ 电子蝴蝶（ESP32-C3）** 联调阶段的
> 设计参考。音乐律动与波浪联动走 ESP-NOW 群控，**与小程序 BLE 无关**。

## 1. 背景与目标

- **音乐律动**：nest 播放音乐时，蝴蝶跟随节奏做「能量 → 亮度 + 色相」律动动画。
- **波浪联动**：多只蝴蝶按顺序依次亮起，形成错落的波浪。
- 两者均由 nest 通过 ESP-NOW 广播下发，蝴蝶群控执行。

## 2. 现有 ESP-NOW 链路回顾

| 项 | 蝴蝶侧（`papillon_espnow.c`） | nest 侧（`nest_espnow.c`） |
| --- | --- | --- |
| 帧格式 | `50 4E 01` + Papillon 命令 payload | 同左 |
| 发送 | —（只收） | 广播（全 `FF` MAC），burst 18 帧 × 110 ms |
| 信道 | 跳频 13 信道 × 150 ms，收到帧驻留 60 s | 跟随 AP 信道 |
| 去重 | 500 ms 内相同 payload 丢弃 | — |
| 解码 | `papillon_ble_parse_command` | `nest_papillon_encode_*` |

蝴蝶侧 `PAPILLON_ESPNOW_MAX_PAYLOAD = 8`，payload 与 BLE 命令字节一致，两路进同一命令队列。

## 3. 音乐律动设计

### 3.1 能量来源（nest 侧）

- nest 音频硬件：**ES8311 DAC**（I2C 0x18）播放 + **ES7210 ADC**（I2C 0x40）采集 +
  **I2S 全双工**（DOUT=GPIO47 播放 / DIN=GPIO39 采集）。板上虽有 ES7210 ADC，但当前软件
  录音路径未启用（`nest_audio.h` 注明「ES7210 record path not wired」；`page4_music_plan.md`
  注明「本方案不用，仅登记避免冲突」）。因此能量主选从**正在播放的 PCM 流**实时计算，
  无需麦克风；备选后续启用 ES7210 录音路径做环境拾音律动。
- 现有 `nest_music.c` 的「频谱环」是 **LVGL demo 的预录静态表**（`spectrum_1[444][4]` 等，
  来自 `demos/music/assets/spectrum_*.h`），**不是实时音频分析**——可做快速原型，但不反映
  真实音乐节奏。
- **正式方案**：`nest_player` 解码任务在调用 `nest_audio_write` 前，对每个 PCM buffer 做
  时域 RMS / 峰值计算（几十行），量化到 0–255，写入一个 `s_music_energy` 变量，供
  ESP-NOW 周期任务（每 50–100 ms）读取广播。

### 3.2 传输协议

命令 ID 建议分配（蝴蝶侧 `papillon_ble.h` 当前到 `0x1c`）：

| 命令 | ID | payload | 说明 |
| --- | --- | --- | --- |
| `MUSIC_MODE` | `0x1d` | 1 字节 | 进入音乐律动模式（走 burst，确保蝴蝶切换模式并驻留信道） |
| `MUSIC_ENERGY` | `0x1e` | 2 字节 `[0x1e, energy]` | 能量流（绕过 burst，见下） |
| `MUSIC_STOP` | 复用 `OFF` / `DEFAULT` | 1 字节 | 退出律动 |

模式 ID：`PAPILLON_BLE_MODE_MUSIC = 18`。

**关键设计：能量流必须绕过 burst。** 现有 burst（18 帧 × 110 ms ≈ 2 s）是为离散命令
设计的；对连续能量流（50–100 ms/次）会造成约 2 s 延迟，且高频更新被吞掉。做法：

- nest 新增 `nest_espnow_send_music_energy(uint8_t energy)`，直接 `esp_now_send` **单帧**
  （或 3 帧小 burst），不经过 `s_burst_queue`。
- 前置条件：蝴蝶已通过 `MUSIC_MODE`（走 burst）驻留在 nest 所在信道，此后单帧即可命中。
- 能量流是「尽力而为」：丢几帧无妨，蝴蝶侧靠时间衰减兜底。

蝴蝶侧 500 ms 去重按 payload 内容比较：离散命令靠它丢弃 burst 重复帧；但能量流是**单帧**下发，
若连续两次能量值恰好相同（持续稳态音 / 静音段）会被误去重，而蝴蝶时间衰减阈值（300 ms）
小于去重窗口（500 ms），会导致翅膀每 ~500 ms 闪回 floor。**已修复**：蝴蝶 `papillon_espnow.c`
对 `MUSIC_ENERGY` 跳过去重（能量帧幂等，重放同值只会刷新衰减计时，无害），并降为 DEBUG
日志避免 12+ 行/秒刷屏。

### 3.3 蝴蝶侧渲染

`render_music_frame()`（参考此前已回退的渲染思路，能量来源从 BLE 特征改为 ESP-NOW 帧）：

- 能量（0–255）→ 色相（如 0=红 → 280=紫）+ 亮度（含 floor，如 24）。
- **时间衰减**：`papillon_ble_get_music_energy_us()`（或帧到达时间戳）距当前 > 300 ms 视为
  stale，能量回落 floor，避免手机/nest 停止下发后卡在高亮。
- 峰值保持（快攻慢放）可选，让律动更平滑。

### 3.4 两侧同步改动清单

- 蝴蝶 `papillon_ble.h`：`+MODE_MUSIC=18`、`+CMD_MUSIC_MODE=0x1d`、`+CMD_MUSIC_ENERGY=0x1e`；
  `parse_command` 支持 2 字节 `[0x1e, energy]`。
- 蝴蝶 `papillon_espnow.c`：能量帧走现有命令回调路径（或专用能量回调）。
- nest `nest_papillon_protocol.h/c`：`+MUSIC_MODE`/`+MUSIC_ENERGY` 枚举 + `encode_music_energy()`。
- nest `nest_espnow.c`：`+send_music_energy()`（绕过 burst）。
- nest `nest_player.c`：PCM RMS 能量计算 hook。

## 4. 波浪联动设计

### 4.1 群内同步问题

nest 用广播（全 `FF`），所有蝴蝶收到同一命令，**蝴蝶不知道自己在群里的排序**。波浪需要
不同蝴蝶相位错开，必须引入「群内索引 / 相位」。

### 4.2 方案 A（推荐）：MAC-hash 相位

- nest 广播 `WAVE`（`0x20`，simple 1 字节）。
- 蝴蝶用自己 MAC 后 1–2 字节 hash 出相位偏移（0–255 → 映射到波浪周期的延迟），每只蝴蝶
  相位稳定（MAC 不变），自然形成错落波浪。
- 零配置：nest 无需知道蝴蝶 MAC；MAC 随机分配，实际相位分布自然。
- 缺点：相位不可控（但「随机错落」对波浪艺术效果是可接受的）。

### 4.3 方案 B（进阶）：定向相位分配

- nest 维护蝴蝶 MAC 列表（BLE central 发现/配对），定向单播 `WAVE_PHASE`
  （`0x21`，payload `[0x21, index, total]`），蝴蝶按 `index/total` 计算相位。
- 可控、可排序；但需设备发现流程，复杂度高。

### 4.4 建议

先上 **方案 A**（`0x20 WAVE` + MAC hash），后续按需升级方案 B。

## 5. 实施顺序建议

1. 协议同步：两侧枚举 + 编解码 + 双 README（skill 要求同一次改动同步两份 README）。✅ 已完成
2. nest PCM 能量计算 + `send_music_energy`。✅ 已完成
3. 蝴蝶 `render_music_frame` + `parse_command` 扩展。✅ 已完成（含 `render_wave_frame` 方案 A）
4. 联调验证（能量流延迟、丢帧表现）。⬜ 待上板
5. 波浪联动方案 A。✅ 已完成（MAC-hash 相位）

### 实施状态（2026-09-04）

- **nest 侧**（`nest_player.c`）：解码任务对每个 PCM buffer 算 RMS（整型 sqrt，全量程正弦
  映射到 255）写入 `s_music_energy`；新增 `music_sync_task`（绑核 0，每 80 ms），在播放状态
  切换时用 burst 发 `MUSIC_MODE`/`DEFAULT`，播放中每周期发单帧 `MUSIC_ENERGY`（绕过 burst）。
- **蝴蝶侧**（`app_main.c`）：`PAPILLON_BLE_CMD_MUSIC_ENERGY` 只刷新能量 + 时间戳；
  `render_music_frame()` 能量→色相（0=红..280=紫）+ 亮度 floor 24，>300 ms 无新帧回落到
  floor；`render_wave_frame()` 用 `esp_read_mac(WIFI_STA)` 后两字节 hash 出 0..11 的稳定相位，
  亮头 + 3 段拖尾扫过翅膀。
- 编译：nest `papillon_nest.bin 0x32fd00`、蝴蝶 `papillon_wing.bin 0x12ef30`（含能量帧跳过 500 ms 去重
  的自审修复，见 3.2 / 6），两侧 0 error / 0 代码 warning。

## 6. 注意事项

- **两侧协议必须同步**（枚举、帧格式、状态解码），改一处同步另一处 + 两份 README。
- **能量流延迟 vs burst 权衡**：能量流用单帧低延迟；模式切换仍走 burst 保证送达。
- **C3 RAM headroom**：蝴蝶 Wi-Fi（ESP-NOW）+ NimBLE 共存，新增能量路径注意内存。
- **去重/驻留约束**：蝴蝶 500 ms 去重、60 s 驻留超时。能量流已对 `MUSIC_ENERGY` 跳过 500 ms
  去重（见 3.2），否则稳态能量会被误丢；驻留靠能量帧每帧刷新 `s_last_rx_us` 维持。
