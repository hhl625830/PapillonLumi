# T20 · 网络附着策略重定义（2026-10-12）

> 类型：**产品决策类**（team-lead 口述裁定，已确认后入代码）
> 依据：AGENTS.md §11（决策需登记，写明决策 / 理由 / 修改文件 / 验证方式 / 待办）
> 事实源：AGENTS.md §2 第 1 级「真机实测与用户确认」
> 被推翻的旧条款：§12.5 A7「进入 MUSIC/RHYTHM 主动断开关联，离开**不自动重连**」

---

## 1. 决策（team-lead 原话归纳为三条）

| # | 场景 | 期望行为 |
|---|---|---|
| **R1** | 配网完成且连接成功 | **一直保持连接**，无论什么原因都不再重新联网 |
| **R2** | 每次上电 / 重启 | 尝试连接已存凭据（联网 NTP 校时），**校完就断** |
| **R3** | 进 MUSIC 模式 | 断网；**退出 MUSIC 恢复网络** |

**R3 的落地口径**：恢复的是「进 MUSIC 之前的连接状态」，而不是无条件重连。
这样 R2 与 R3 不冲突——重启后本就是断的，进 MUSIC 再退出仍应是断的。

---

## 2. 改前的问题（每条都带实测证据）

### P1 · 切个屏就又得联网（用户反馈的原话）

`close_sync_window()` 无条件 `nest_wifi_disconnect()`，配网成功后校时一结束就把网络放了。
用户配完网、翻两页，网络就没了，只能重连。

### P2 · 主动断网被当成「关联失败」，三次即误解锁配网入口

- `nest_wifi_disconnect()` 把 `s_retry_count` 顶到 `PAPILLON_WIFI_MAX_RETRY` 以抑制驱动自重连（`nest_wifi.c`）。
- 驱动照样发 `WIFI_EVENT_STA_DISCONNECTED`，而 handler 里 `s_retry_count < MAX_RETRY` 已不成立 ⇒ 落到 `set_state(NEST_WIFI_STATE_FAILED)`。
- `track_association_edges()` 数 FAILED 边 ⇒ `s_assoc_fail_streak++` ⇒ 累计 3 次后 `on_icon_tap()` 改判 `START_PROVISIONING`。

实测（2026-10-11 `/tmp/nest_run.log`）：进 MUSIC 三次就吃到
`association failed (unlock streak 1/3 → 2/3 → 3/3)`，**凭据本身是好的**。

### P3 · 冷启动 SNTP 必超时，然后退避 30 分钟

`NEST_COEX_SNTP_TIMEOUT_MS` 原为 **10 s**。窗口从「关联已建立」起算，而冷启动时这也是 **DNS 缓存为空**的时刻；`PAPILLON_WIFI_NTP_SERVER = "pool.ntp.org"` 需先解析域名再发 NTP。

实测：got IP `t+5943 ms` → `SNTP timed out` `t+17120 ms` → `sync failed (streak 1), retry in 30 min`。
冷启动后大半小时里屏幕一直是 `--:--`。

### P4 · 第二、三次配网不走配网态

小程序保持 GATT 连接直接写凭据 ⇒ 凭据被应用、`got IP`，但**没有** `provisioning succeeded`，也就不转 SYNC。
（记录在案，本次未改：凭据到达即用是合理的，只是它不再顺带触发校时窗口。R1 生效后，校时由常驻 SNTP 客户端负责，此路径不再需要 SYNC 兜底。）

---

## 3. 修改文件与要点

### `main/nest_wifi.c`

新增私有标志 `s_user_disconnect`（已写注释说明「为什么」）：

- `nest_wifi_disconnect()`：在 `esp_wifi_disconnect()` 之前置 `true`——必须在驱动发出 DISCONNECTED **之前**武装，否则事件到达时无法区分。
- `WIFI_EVENT_STA_DISCONNECTED` handler：命中该标志则 `set_state(IDLE)` + 清标志 + `return`，**不走 FAILED 分支**。
- `nest_wifi_connect_saved()` / `start_connect()`：清标志（新的入网尝试必须允许失败）。

### `main/nest_radio_coex.c`

| 改动 | 位置 | 说明 |
|---|---|---|
| `NEST_COEX_SNTP_TIMEOUT_MS` 10 s → **30 s** | 常量区 | 覆盖 DNS + 首次 NTP 往返 |
| 新增 `s_stay_attached` | 私有状态 | R1 的载体：配网成功后置 true |
| 新增 `s_attached_before_audio` | 私有状态 | R3 的载体：进 MUSIC 前是否已连接 |
| `close_sync_window()` | 成功/失败收尾 | `if (!s_stay_attached)` 才断网 |
| `enter_sync()` | 进入窗口 | 已关联则直接跳到 `PHASE_SNTP`，不重拨 |
| `exit_provisioning(true)` | 配网成功 | 置 `s_stay_attached = true` 后再 `enter_sync()` |
| `enter_audio()` | 进 MUSIC | **断网之前**快照 `s_attached_before_audio` |
| `set_audio(OFF)` | 退出 MUSIC | 快照为 true 且当前未连接 ⇒ `nest_wifi_connect_saved()` 恢复；sync 窗口到期仍走 `enter_sync()` |
| `nest_radio_coex_init()` | 初始化 | 两者置 false（重启走 R2 的「校完就断」形态） |
| IDLE 分支 | 凭据消失 | 清 `s_stay_attached`（忘记网络后无物可附着） |

---

## 4. 验证方式

### 静态

- `bash scripts/build_v6_0_2.sh` → 通过；bin **3,565,632 B**（基线 3,564,144，+1,488 B），app 分区余 **77%**。
- `bash scripts/run_host_tests.sh` → **15 suites / 0 failed**，其中 coex **97 checks / 0 fail**。
- AGENTS.md §4 分层自检三条 grep → **`LAYER CHECK OK (R1/R2 clean)`**。

### 真机（判据行）

| 规则 | 串口应见 |
|---|---|
| R2 | 开机 `state -> SYNC` → `Wi-Fi got IP` → `system time synchronized by SNTP` → `RTC updated from network time` → **随后断网**（`state -> IDLE`，无 `stay`） |
| R1 | 配网成功 → `provisioning succeeded` → `state -> SYNC` → SNTP 成功 → **`nest_wifi: state -> 3` 保持**，不再出现断网 |
| R3 | 进 MUSIC → `state -> AUDIO` + 断网；退出 → `audio off, restore=1` → `restoring the association the audio scope suspended` → 重新 `got IP` |
| P2 已修 | 反复进出 MUSIC **不再出现** `association failed (unlock streak N/3)` |
| P3 已修 | 冷启动不再 `SNTP timed out`；若仍超时，退避窗口如实打印 |

---

## 5. 待办 / 未决

1. **R1 与「Wi-Fi 只为 NTP」的旧定位需要正式对齐**：旧 §12.5 说 Wi-Fi 是按需的时钟通道，R1 让它长期在线。功耗与射频占用（BLE 蝴蝶扫描）需 H7 实测复核。
2. **保持连接时的 24 h 窗口**：现在已关联则跳过重拨直接等 SNTP，`close_sync_window()` 因 `s_stay_attached` 不断网——即 24 h 后校时也不会断。这是 R1 的直接推论，如需「24 h 后仍断一次」需另行裁定。
3. **手势可发现性**（用户同日提出，本次未做）：RHYTHM 长按 3 s 退 MUSIC、长按 5 s 解散蝴蝶均为隐藏手势，客户无从得知。待独立设计。
4. **音频链路**：AGENTS.md §1.1 已确认 ES8311/ES7210/NS4150B **不在板上**，真实播放链为 PCM5101A + APA2068A（I2S0，无 I2C）。`nest_audio.c` 的 ES8311 序列属待迁移项。功放使能脚待 **H1** 裁定前不得硬编码。
5. **蓝牙音频不可行**：ESP32-S3 无 BR/EDR（乐鑫官方 esp-adf 芯片对比表），A2DP / LE Audio 均不支持。任何「手机蓝牙推音频到 Nest」的方案在本主控上不成立。
