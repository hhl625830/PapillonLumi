# T03A — 无线并发策略设计（Wi-Fi / BLE / 音频）

> 依据：**T18 第 69 条**（2026-10-05 用户裁定：进入音频场景时可以自断 Wi-Fi；Wi-Fi 主要用途是校时 NTP，不需常连）
> 触发事实：微雪官方 FAQ「音频占用内存较大，在使用音频功能时不能同时开启 WiFi 与蓝牙」+「WiFi 与蓝牙共用 2.4 GHz 频段与同一射频前端，蓝牙占用过久 ⇒ WiFi 断连或高延迟」
> 摘录落盘：`docs/PLAN/H0_vendor_facts_waveshare_2026-10-05.md` §3
>
> **本文是设计稿，不是已实现结论。** 所有 "实测" 标注均指已经发生过的测量；标注 **【待实测】** 的量必须在 T05 / 新增门禁 H7 中取证后才能写进固件常量。
>
> ⛔ 本轮**不改 FROZEN 手册正文**（§7 给出建议修订清单，交 team-lead 处理冻结边界）、**不改 `main/` 代码**（software-engineer 正在实现 T02）、**不改 `AGENTS.md`**（第 8 节给出拟改片段原文）。

---

## 0. 结论摘要（先给答案）

| # | 问题 | 结论 |
|---|---|---|
| 1 | 能不能用 `esp_wifi_stop()` 断 Wi-Fi？ | **默认不能。** ESP-NOW 依赖 Wi-Fi radio；`stop()` 会静默打断 DUET/SWARM 的组播链路（§15）。**只有 SOLO（单蝶 BLE）档位允许 stop** |
| 2 | "断 Wi-Fi" 释放多少内存？ | **`esp_wifi_disconnect()` 释放 0 字节。** 已实测的 ~56 KB 是 `esp_wifi_init/start` 阶段分配的缓冲，只有 stop/deinit 才回收。详见 §6 |
| 3 | 策略落在哪一层？ | **新模块 `nest_radio_coex`（L2 SERVICE）**，不扩 `nest_radio`。理由见 §2.1 |
| 4 | 退出音频后自动重连吗？ | **不自动重连**，等下一个校时窗口。见 §4.3 |
| 5 | 断 Wi-Fi 失败怎么办？ | **不阻塞进入 MUSIC/RHYTHM**，记 `ESP_LOGW` + 计数器，连续 3 次后停止尝试。见 §5.3 |
| 6 | 是否需要新任务？ | 是。新增 **T07 · 无线并发策略落地**，Batch 0 尾部（依赖 T02 的 `nest_saver` 与页面生命周期，不依赖 H1/H2）。见 §9 |

---

## 1. 现状事实（代码级取证）

| # | 事实 | 证据 |
|---|---|---|
| F1 | `nest_wifi_init()` 在启动时**无条件 `esp_wifi_start()`**，注释明示"Always starts the radio even without credentials so ESP-NOW and the on-screen Wi-Fi setup stay usable" | `main/nest_wifi.c:203`；函数头注释 `main/nest_wifi.h:29-33` |
| F2 | 现有启动顺序是 **BLE → Wi-Fi → ESP-NOW**，注释写明 Wi-Fi "powers ESP-NOW + SNTP" | `main/app_main.c:653`（注释）、`:645`（`nest_ble_central_init()`）、`:654`（`nest_wifi_init()`）、`:661`（`nest_espnow_init()`） |
| F3 | ESP-NOW 初始化依赖 Wi-Fi 已 start：`nest_espnow_init()` 直接调 `esp_now_init()`，且 `#include "esp_wifi.h"` | `main/nest_espnow.c:8, 86` |
| F4 | SNTP 只在 **真正拿到 IP** 后才启动：`ip_event_handler()` 订阅 `IP_EVENT_STA_GOT_IP` | `main/nest_time.c:69-76, 105` |
| F5 | **Wi-Fi 关联前后内部 DRAM 实测：~117 KB → ~61 KB，max_blk 73 KB → 31 KB**（Δ ≈ 56 KB） | `main/app_main.c:637-644` 注释（实测记录，非估算） |
| F6 | 软件共存已开：`CONFIG_ESP_COEX_ENABLED=y`、`CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y` | `sdkconfig:1473-1474` |
| F7 | BLE 内存**全部落在内部 SRAM**：`CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_INTERNAL=y`；且 `CONFIG_BT_LE_USED_MEM_STATISTICS_ENABLED` **未开**（取不到分项占用） | `sdkconfig:1026, 1016` |
| F8 | Wi-Fi 凭据**硬编码在源码**：`PAPILLON_WIFI_SSID "TP-LINK_5957"` / `PAPILLON_WIFI_PASSWORD "AZ15557103303"` | `main/wifi_config_local.h:7-8` —— 与 T18 第 26 条（官方 `wifi_prov_mgr`）冲突，属 C20 同源缺口，**本策略不解决，留给 T06** |
| F9 | `nest_wifi_disconnect()` 已存在，行为是 `esp_wifi_disconnect()` + 抑制自动重连（`s_retry_count = MAX_RETRY`），**不 stop** | `main/nest_wifi.c:309-317` |
| F10 | ESP32-S3 的 I2S 时钟源枚举**没有 APLL**（只有 PLL_F240M / PLL_F160M / XTAL / EXTERNAL） | `esp-idf/components/soc/esp32s3/include/soc/clk_tree_defs.h:323-331`（此条为任务 A 复用） |

---

## 2. 归属层与模块接口

### 2.1 为什么新开 `nest_radio_coex` 而不是扩 `nest_radio`

| 判据 | 说明 |
|---|---|
| 职责边界 | `nest_radio` 的职责是「一条 `butterfly_response_t` 走 BLE 还是 ESP-NOW」（ARCH M06）。射频资源仲裁是另一种职责：它要决定「Wi-Fi 该不该关联」，与单条响应的选路无关 |
| 会破坏既有单测隔离 | `scripts/test_nest_radio.c` 靠**自供 `nest_ble_central_*` / `nest_espnow_*` 桩**在 host 上跑（AGENTS §8.3.1）。若 `nest_radio` 再依赖 `nest_wifi`（L0）与页面状态，桩面会从 2 个涨到 4 个，选路断言被稀释 |
| 依赖方向（R5） | 并发策略需要"当前在不在 MUSIC/RHYTHM"。按 R5，**上层 push 给下层**：由 L4/L3 调 `nest_radio_coex_set_audio()`，`nest_radio_coex` **不得**反向 `#include "nest_page_manager.h"` |
| 已有先例 | `nest_saver`（L2）也是"策略仲裁、由主循环 `tick()` 驱动、不自立任务"的形态，可直接照抄 |

**归属：L2 SERVICE。** 它向下调 `nest_wifi`（L0）与 `nest_time`（L0），向上只暴露状态查询给 L3 UI 与 L4。

### 2.2 头文件接口草案 `main/nest_radio_coex.h`

```c
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "nest_response.h"   /* L1: butterfly_group_mode_t (downward only) */

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Radio coexistence policy (T18 第 69 条 / T03A).
 *
 * Wi-Fi on this product exists for one thing: NTP time sync. It is not a
 * always-on service. BLE (butterfly) + audio must survive; Wi-Fi must yield.
 *
 * Layer: L2 SERVICE. Calls down into nest_wifi (L0) and nest_time (L0).
 * It must NOT include any L3/L4 header: the audio-scope intent is PUSHED in
 * by the upper layer (rule R5), never pulled.
 */

typedef enum {
    NEST_COEX_IDLE = 0,        /* no Wi-Fi need, not associated            */
    NEST_COEX_SYNC,            /* time-sync window: associating -> SNTP    */
    NEST_COEX_PROVISIONING,    /* one-shot SoftAP provisioning (T06)       */
    NEST_COEX_AUDIO,           /* MUSIC/RHYTHM: association forbidden     */
    NEST_COEX_DISABLED,        /* no credentials, or nest_wifi_init failed */
} nest_coex_state_t;

typedef enum {
    NEST_COEX_AUDIO_OFF = 0,
    NEST_COEX_AUDIO_MUSIC,
    NEST_COEX_AUDIO_RHYTHM,
} nest_coex_audio_mode_t;

/* After nest_wifi_init() and nest_time_init(). Non-fatal on failure. */
esp_err_t nest_radio_coex_init(void);

/* Driven by the main loop, not its own task (see nest_saver precedent).
 * dt_ms is the loop delta; all internal timing is derived from it. */
void nest_radio_coex_tick(uint32_t dt_ms);

/* PUSHED by L4 on page commit. This is the only way the audio scope is
 * communicated - the module never reads page state itself.
 *
 * group_mode rides in on the same push (裁定 O2 选项 a): it decides whether
 * this scope may esp_wifi_stop() (SOLO) or must keep the radio up for ESP-NOW
 * (DUET/SWARM). Deliberately NOT queried from nest_radio - that would create
 * an L2 -> L2 lateral dependency the layering rules do not have. */
void nest_radio_coex_set_audio(nest_coex_audio_mode_t mode,
                               butterfly_group_mode_t group_mode);

/* Open a sync window immediately (provisioning success, user action). */
esp_err_t nest_radio_coex_request_sync_window(void);

/* Provisioning is one-shot and outranks audio power saving. */
esp_err_t nest_radio_coex_enter_provisioning(void);
void     nest_radio_coex_exit_provisioning(bool success);

/* Queries. */
nest_coex_state_t nest_radio_coex_state(void);
const char *nest_radio_coex_state_name(nest_coex_state_t state);

/* ---- TIME Wi-Fi icon: what to render, and what a tap does ----
 *
 * User ruling (T18 第 72 条): an icon that is provisioned but currently
 * unassociated renders as UNCONNECTED - honest about the association state.
 * That collides with the frozen §4.1 rule "tap while unconnected starts
 * provisioning", so the tap behaviour is forked here instead of being left
 * to whichever UI code happens to handle the touch.
 */

typedef enum {
    NEST_COEX_TAP_SHOW_STATUS = 0,      /* render state only, do nothing       */
    NEST_COEX_TAP_START_PROVISIONING,   /* no credentials in NVS               */
    NEST_COEX_TAP_TRY_RECONNECT,        /* has credentials, not in audio scope  */
} nest_coex_tap_action_t;

/* Single decision point for a Wi-Fi icon tap. L3 calls this and executes the
 * verdict; it must not re-derive the rule from Wi-Fi state itself. */
nest_coex_tap_action_t nest_radio_coex_on_icon_tap(void);

bool nest_radio_coex_has_credentials(void);   /* NVS only - never the
                                               * compile-time constants in
                                               * main/wifi_config_local.h */
bool nest_radio_coex_sync_overdue(void);
uint32_t nest_radio_coex_last_sync_age_ms(void);

#ifdef __cplusplus
}
#endif

### 2.3 配套：`nest_ui_wifi_state_t` 新增第五态（2026-10-05 主理人裁定）

**裁定：新增第 5 个枚举值，不复用 `NEST_UI_WIFI_UNPROVISIONED`。**

```c
/* main/nest_ui.h */
typedef enum {
    NEST_UI_WIFI_UNPROVISIONED = 0, /* grey - factory fresh or credentials lost */
    NEST_UI_WIFI_PROVISIONING,      /* amber 0xFF8C2B, steady (H5-a / §10.8 语义色表) */
    NEST_UI_WIFI_CONNECTED,         /* white */
    NEST_UI_WIFI_FAILED,            /* grey + red bang blinking for 30 s */
    NEST_UI_WIFI_PROVISIONED_OFFLINE, /* 2026-10-05 新增：NVS 有凭据、当前未关联。
                                      * 渲染为 grey —— 与 UNPROVISIONED 外观相同、语义不同。 */
} nest_ui_wifi_state_t;
```

**为什么必须新开一个值而不是复用**（主理人裁定理由，原文要点）：

1. 用户 O1 裁定的是**外观**（显示"未连接"、灰），**不是把两个状态在代码里合并**；
2. 若复用 `UNPROVISIONED`，"没配过网"与"配过但没连"在代码里不可区分 ⇒ 点击行为会被迫回到 UI 内部自行读 NVS 判断 —— 正是 `nest_radio_coex_on_icon_tap()` 这个单点裁决要消除的反模式；
3. 代价只有一个枚举值，且给未来 UI 区分留出空间。

**判据统一走 `nest_wifi_has_saved_credentials()`（NVS），严禁读 `main/wifi_config_local.h` 的编译期常量**（O5）。

**T07 的四个改动点（现状 → 目标，均为文件:行号）**

| 位置 | 现状 | 目标 |
|---|---|---|
| `main/nest_ui.h:20-25` | 4 值枚举；`PROVISIONING` 注释为 `grey + 0.5 Hz breathe`（**与手册 H5-a 冲突，登记为 C22，随 T06 修**） | 加第 5 值 `NEST_UI_WIFI_PROVISIONED_OFFLINE`；`PROVISIONING` 注释改为琥珀 `0xFF8C2B` |
| `main/nest_ui.c:305` | `switch (s_ui.wifi_state)` 渲染分支 | 补 `PROVISIONED_OFFLINE` 分支，渲染为灰（与 `UNPROVISIONED` 同色）；`nest_ui.c:558-560` 的 FAILED 专属动画**不适用于**该态 |
| `main/app_main.c:774-799` | 状态轮询里 `NEST_WIFI_STATE_IDLE` 一律映射为 `NEST_UI_WIFI_UNPROVISIONED`（`:795`） | 改为按 `nest_radio_coex_has_credentials()` 分叉：有凭据 ⇒ `PROVISIONED_OFFLINE`；无凭据 ⇒ `UNPROVISIONED` |
| `main/app_main.c:482-483` | 命中 Wi-Fi 图标**无条件** `nest_wifi_ui_open()` | 改为先取 `nest_radio_coex_on_icon_tap()` 的结论，再按 `SHOW_STATUS` / `START_PROVISIONING` / `TRY_RECONNECT` 分派 —— **这是本设计要消除的反模式本体** |
```

**配套常量（集中在 `.c` 顶部，禁止散落）**

```c
#define NEST_COEX_SYNC_PERIOD_MS        (24 * 60 * 60 * 1000UL) /* 24 h   */
#define NEST_COEX_SYNC_RETRY_MS         (30 * 60 * 1000UL)      /* 30 min */
#define NEST_COEX_SYNC_BACKOFF_MAX_MS   (6 * 60 * 60 * 1000UL)  /* 6 h    */
#define NEST_COEX_ASSOC_TIMEOUT_MS      (15 * 1000UL)           /* 15 s   */
#define NEST_COEX_SNTP_TIMEOUT_MS       (10 * 1000UL)           /* 10 s   */
#define NEST_COEX_SYNC_FAIL_STREAK_MAX  3     /* 之后进入退避，不再每周期拉起 */
#define NEST_COEX_DISCONNECT_FAIL_MAX   3     /* 之后置 s_skip_disconnect   */
```

---

## 3. 并发状态机

### 3.1 状态与迁移

```mermaid
stateDiagram-v2
    [*] --> DISABLED : nest_wifi_init 失败 / 无凭据
    [*] --> SYNC : 有凭据 且 距上次校时 ≥ 24 h

    DISABLED --> PROVISIONING : 用户点 Wi-Fi 图标（T18 第 26 条）
    DISABLED --> SYNC : 配网成功拿到 IP

    SYNC --> IDLE : SNTP 成功 / 关联超时 / SNTP 超时
    IDLE --> SYNC : 校时窗口到期 或 request_sync_window()
    IDLE --> AUDIO : set_audio(MUSIC|RHYTHM)
    IDLE --> PROVISIONING : 用户点 Wi-Fi 图标

    AUDIO --> IDLE : set_audio(OFF)（不自动重连）
    AUDIO --> PROVISIONING : 用户点 Wi-Fi 图标（配网优先级更高）
    AUDIO --> AUDIO : 校时窗口到期 ⇒ 挂起，置 s_sync_deferred

    PROVISIONING --> SYNC : exit_provisioning(true)
    PROVISIONING --> IDLE : exit_provisioning(false) / 180 s 超时
```

### 3.2 迁移条件表

| 从 | 到 | 条件 | 副作用 |
|---|---|---|---|
| BOOT | `SYNC` | `nest_wifi_has_saved_credentials()` 为真 **且** `nest_radio_coex_last_sync_age_ms() ≥ 24 h` | 调 `nest_wifi_connect()`（已存凭据）；起 15 s 关联超时 |
| BOOT | `DISABLED` | 无凭据 **或** `nest_wifi_init()` 失败 | 不触碰 Wi-Fi；图标按 §7-1 待裁定口径显示 |
| `SYNC` | `IDLE` | `nest_time_is_synced()` 转真 **或** 关联 15 s 超时 **或** SNTP 10 s 超时 | 成功：`esp_wifi_disconnect()`、写 `s_last_sync_ms`、周期复位 24 h；失败：`s_sync_fail_streak++`、退避 |
| `IDLE` | `AUDIO` | `set_audio(MUSIC)` / `set_audio(RHYTHM)` | `esp_wifi_disconnect()`（见 §5.3 失败处理）；若在 SOLO 档且 `stop` 已解锁，`esp_wifi_stop()`（见 §6.3） |
| `AUDIO` | `IDLE` | `set_audio(OFF)` | **不断言重连**；若 `s_sync_deferred` 且已过期 → 起一次 `SYNC` |
| 任意 | `PROVISIONING` | 用户点 Wi-Fi 图标且未配网 / `enter_provisioning()` | 停屏保（S4）；SWIPE 禁用（T18 第 36 条） |
| `PROVISIONING` | `IDLE`/`SYNC` | `exit_provisioning()` 或 180 s 超时（T18 第 37 条） | 成功 → 先 `SYNC` 顺带校时，再落 `IDLE` |

### 3.3 由谁驱动

- **无独立任务。** `nest_radio_coex_tick(dt_ms)` 由 `app_main.c` 主循环调用，与 `nest_saver.tick(dt_ms)`、`nest_wifi_prov_poll()`（`app_main.c:842`）同处一层。
  - 理由：AGENTS §6.1 主任务栈 3584 B；新增任务要重新做 `uxTaskGetStackHighWaterMark` 取证。本策略的最小时间粒度是 1 s（超时计数），主循环周期已足够。
- **状态迁移的发起方**：L4 `app_main.c`（页面提交后）push `set_audio()`；L4 也负责在配网入口调 `enter_provisioning()`。**L3 `nest_ui.c` 只查状态，不改状态。**

---

## 4. 触发点与时序

### 4.1 进入 MUSIC / RHYTHM 的调用点

| 场景 | 调用位置（现状 → 目标） | 说明 |
|---|---|---|
| 进入 MUSIC | `main/app_main.c:705-715`（现状：仅 `page==MUSIC` 时 `nest_audio_source_request(SD)`） | ARCH M04 已计划把此处改为"只向 `nest_audio_source` 发目标音源意图"。**同一处并列**新增 `nest_radio_coex_set_audio(NEST_COEX_AUDIO_MUSIC, group_mode)` |
| 进入 RHYTHM | 同上分支 | `nest_radio_coex_set_audio(NEST_COEX_AUDIO_RHYTHM, group_mode)` |
| 离开 MUSIC / RHYTHM | 同一处（离页提交后） | `nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, group_mode)` |

> `group_mode` 由同一 push 入口带入（裁定 O2-a）。当前实参来源与 `send_effect_document()` 一致（`main/app_main.c:199-201` 注释：device store），C21 接线后改为 `nest_pair_group_mode()`。

**入 RHYTHM 的严格顺序**（与 §12.5 A1/A3 衔接，不改动 A1/A3 本身）：

```text
1) nest_radio_coex_set_audio(RHYTHM)      ← 新增：断 Wi-Fi 关联（有界，≤ 15 s 关联超时保护下实际 ms 级）
2) A1：停 SD 播放                          ← 手册 §12.5 A1，不变
3) A3：静默 200 ms                         ← 手册 §12.5 A3，不变（剩余余量对 ICS-43434 唤醒 ≈32 ms 仍有 ~6 倍）
4) 启动 MIC 采集                           ← 不变；失败停 MIC_UNAVAILABLE，不回滚
```

> **为什么断 Wi-Fi 排在停 SD 之前**：`esp_wifi_disconnect()` 会触发 Wi-Fi 事件与可能的重连抑制流程，若与 A3 的 200 ms 静默窗口重叠，会把"MIC 唤醒 32 ms 是否已够"这个判据和"Wi-Fi 断开事件"混在一起，出问题无法归因。串行化是为了可诊断。

### 4.2 配网（T06）期间的冲突

- 配网期间 **SWIPE 已禁用**（T18 第 36 条）⇒ **"配网中切到 MUSIC" 在 UI 上不可能发生**。
- 防御性规则（仍然要写进代码）：`PROVISIONING` 状态收到 `set_audio(MUSIC|RHYTHM)` ⇒ **忽略迁移、保持 `PROVISIONING`**，打 `ESP_LOGW`。理由：配网要等手机侧提交凭据，中途断 SoftAP 会让用户丢失已输入内容。
- 反向 **`AUDIO` 中用户点 Wi-Fi 图标启动配网** —— **裁定 O4：允许**，配网优先级高于"省电"。此时是 **音频 + Wi-Fi 同时开**，正是厂商警告的场景，因此附带门禁：
  - ✅ **H7-M6 通过后**：`AUDIO` 态点击图标 ⇒ `NEST_COEX_TAP_START_PROVISIONING`（NVS 无凭据时）／`NEST_COEX_TAP_TRY_RECONNECT`（NVS 有凭据时）。
  - ⛔ **H7-M6 通过前**：`AUDIO` 态点击图标一律返回 `NEST_COEX_TAP_SHOW_STATUS`，**仅显示状态、不启动配网、不开校时窗口**。
  - 实现上由 `nest_radio_coex_on_icon_tap()`（§2.2）单点裁决，L3 不得自行判断。

> **注意与 O1 的叠加**：O1 裁定"已配网未关联 ⇒ 显示未连接"，意味着 AUDIO 态（本策略下必然未关联）图标就是"未连接"。若没有 O1 的点击行为分叉，用户在 MUSIC 里点一下就会误启动配网 —— 这正是 O1 与 O4 必须一起落地的原因。

### 4.3 退出音频后是否重连

**不自动重连。** 原因三条：

1. 用户需求只有校时，退出音频立刻重连会把刚刚让出的射频又抢回来，与裁定意图相反；
2. RTC（PCF85063）在断网期间正常走时 —— 手册 §4.3 已明确「RTC 是本地显示主源 / 断网情况下 TIME 仍然可运行」；
3. 重连会重新消耗那 ~56 KB 内部 DRAM（F5），而离页后用户很可能马上再进 MUSIC。

退出时若 `s_sync_deferred`（音频期间窗口到期被挂起）且已超期 ⇒ **补一次** `SYNC`，做完即断。

---

## 5. 校时窗口策略

### 5.1 周期与触发

| 触发 | 条件 | 行为 |
|---|---|---|
| 周期窗口 | 距上次成功校时 ≥ **24 h** | 拉起一次 Wi-Fi，SNTP，断开关联 |
| 开机 | 有凭据 **且** RTC 时间无效（`!nest_time_has_rtc()`）或 ≥ 24 h | 同上 |
| 事件 | 配网成功拿到 IP | **顺带**完成一次校时，不另开窗口 |
| 事件 | `nest_radio_coex_request_sync_window()` | 立即开一次（预留给用户手动校时入口，当前产品未定义，先留 API） |

### 5.2 断网期间 TIME 页时间怎么走

- **走 RTC**，与手册 §4.3 完全一致，**本策略不需要改 §4.3**。
- `nest_time.c:78-111` 的 `nest_time_init()` 已经做了"RTC 有效 → `settimeofday` → `s_has_rtc=true`"的恢复路径，无需改动。
- 仅需在 TIME 图标语义上区分"未配网"与"已配网但按需连接"（见 §7-1）。

### 5.3 失败与降级

| 失败点 | 处理 | 是否影响世界 |
|---|---|---|
| **断 Wi-Fi 失败**（`esp_wifi_disconnect()` ≠ `ESP_OK`） | 状态机**照常推进到 `AUDIO`**；`ESP_LOGW` + `s_disconnect_failures++`；达 3 次 ⇒ 置 `s_skip_disconnect`，后续不再尝试，仅记日志 | **否。绝不因断网失败阻止进入 MUSIC/RHYTHM**（§10.8 原则：降级只影响真正依赖该能力的那一层） |
| 关联超时（15 s） | `nest_wifi_disconnect()`；`s_sync_fail_streak++`；退避（首次 30 min，指数至 6 h 上限） | 否（E4） |
| SNTP 超时（10 s） | 同上；`esp_netif_sntp_deinit()` 避免残留 | 否（E4） |
| 无凭据 | 状态落 `DISABLED`，不尝试关联 | 否（E4） |
| `nest_wifi_init()` 失败（F1 路径） | 状态落 `DISABLED`，`ESP_LOGW` | 否 |

**对 E2 / E4 的影响**

- **E2（RTC 无应答 → 走 NVS 时间并标记未校时）**：不受影响。RTC 与 Wi-Fi 是两条独立时间源，`nest_time` 的分层未变。
- **E4（Wi-Fi / 天气）**：**语义需要扩展**。现文案是"Wi-Fi **未连接**不影响任何世界"；本策略下"未连接"是**常态**而不是故障 ⇒ 建议改写为"Wi-Fi 按需连接，未连接为常态"。见 §7-4。

---

## 6. 内存预算

### 6.1 已实测（可直接引用）

| 量 | 值 | 来源 |
|---|---|---|
| `nest_wifi_init()` 前内部 DRAM | ~117 KB，max_blk ~73 KB | `main/app_main.c:637-644` 注释（实测） |
| Wi-Fi 关联后内部 DRAM | ~61 KB，max_blk ~31 KB | 同上 |
| **Δ（Wi-Fi 关联代价）** | **≈ 56 KB，且最大连续块 −42 KB** | 计算自上述两行 |

> 这条实测同时解释了 `app_main.c:645` 为什么必须 **BLE 先于 Wi-Fi** 初始化：BLE controller 需要大块连续内部内存，Wi-Fi 把它从 73 KB 砍到 31 KB 后就分配失败（`BLE_INIT: hci inits failed`）。

### 6.2 "断 Wi-Fi 释放的内存是否足以支撑音频 + BLE" —— 直接回答

| 手段 | 释放内部 DRAM | 副作用 | 是否可用 |
|---|---|---|---|
| `esp_wifi_disconnect()`（F9 现有实现） | **0 字节**。缓冲在 `esp_wifi_init/start` 阶段分配，断关联不回收 | 无 | ✅ **默认手段**，收益是射频分时与关断关联/扫描开销，**不是内存** |
| `esp_wifi_stop()` | 预期回收 ~50 KB（**【待实测】**） | **杀掉 ESP-NOW**（F3）⇒ DUET/SWARM 组播失效 | ⚠ **仅 SOLO 档允许**，且需先过 H7 |
| `esp_wifi_deinit()` | 预期回收更多（**【待实测】**） | 同上 + 重新 init 会重演 F5 的碎片化，威胁已运行的 BLE controller | ❌ 首版不做 |

**结论：在保留 ESP-NOW（DUET/SWARM）的前提下，"断 Wi-Fi" 释放的内存为 0 字节。真正的内存收益只能通过 `esp_wifi_stop()` 获得，而它与 SWARM/DUET 组播直接冲突。**
⇒ 这解释了为什么本策略的收益主要来自**射频分时与干扰**（厂商 FAQ 第二条），而不是内存。厂商 FAQ 第一条（内存）只有在 **SOLO 档** 才成立。

### 6.3 分档决策（关键设计）

```
butterfly_group_mode == SOLO      → 允许 esp_wifi_stop()   （无 ESP-NOW 需求，可真正回收内存）
butterfly_group_mode == DUET/SWARM → 只允许 esp_wifi_disconnect()（保 ESP-NOW，不回收内存）
```

`butterfly_group_mode_t` 是 `nest_radio` 已有概念（`main/nest_response.h:35-38`）。**裁定 O2：由 L4 与 `set_audio()` 同一个 push 入口一并传入**（`nest_radio_coex_set_audio(mode, group_mode)`，见 §2.2），**不引入 L2→L2 平层依赖** —— `nest_radio_coex` 不 `#include "nest_radio.h"`、不查询 `nest_radio_group_mode()`。

> ⚠ 如果将来 group_mode 的来源变化（C21 后改为 `nest_pair_group_mode()`），**改的是 L4 的 push 实参，不是本模块**。这是选 (a) 而非 (b) 的主要收益。

### 6.4 必须实测的量（**【待实测】**，标注为新增门禁 **H7**）

> **执行安排（裁定 O6）**：**用户上板取证，team-lead 分析**。优先顺序 **M1 → M2 → M3 → M6**；**M4 / M5 后补**（M4 依赖 H2 闭合后 MIC 可用，M5 需要临时打开一个 sdkconfig 选项）。
> **定案判据表**（每个测量项对应什么阈值、落在哪个区间触发哪个分支）由架构师另出，数据回来后直接对照定案，不再往返。

| # | 量 | 方法 | 为什么必须测 |
|---|---|---|---|
| **M1**（优先 1） | `esp_wifi_disconnect()` 前后 `esp_get_free_internal_heap_size()` 与 `max_blk` 差值 | 串口打点，**证伪"释放 0 字节"这一预期** | 若实际有回收，则默认手段收益更大，可简化设计 |
| **M2**（优先 2） | `esp_wifi_stop()` 前后同上；**外加 stop→start 循环 5 次的堆恢复检查** | 同上 | 决定 SOLO 档 stop 是否值得；循环检查用于证伪碎片化泄漏 |
| **M3**（优先 3） | BLE 连接 9 只蝴蝶 **+ I2S0 TX 播放**（SD）同时的内部 DRAM 峰值与 max_blk | 满配 + 播放 | 手册 §16 `MAX_SLOTS=9`；厂商警告的核心场景 |
| **M6**（优先 4） | `AUDIO + PROVISIONING` 同时（用户在 MUSIC 中点图标配网）是否出现复位/音频卡顿 | 真机跑 5 分钟 | O4 的放行门禁（§4.2） |
| M4（后补） | BLE 连接 9 只 **+ I2S1 RX 采集 + `nest_beat`** 的内部 DRAM 峰值 | 满配 + RHYTHM | 同上，采集侧；**需 H2 闭合** |
| M5（后补） | NimBLE 实际占用 | 临时打开 `CONFIG_BT_LE_USED_MEM_STATISTICS_ENABLED`（当前 **未开**，F7）取数后关闭 | M3/M4 的分母；**若 BLE 占用才是大头，优化方向要从"断 Wi-Fi"改为"BLE 动态 PSRAM 分配"**（厂商 FAQ 已提示可配） |
| M5 | NimBLE 实际占用 | 临时打开 `CONFIG_BT_LE_USED_MEM_STATISTICS_ENABLED`（当前 **未开**，F7）取数后关闭 | M3/M4 的分母 |
| M6 | `AUDIO + PROVISIONING` 同时（用户在 MUSIC 中点图标配网）是否出现复位/音频卡顿 | 真机跑 5 分钟 | §4.2 的反向场景，厂商明确警告 |

**无法从现有信息估算、明确标注**：LVGL 峰值（取决于屏保/世界资源与字库）；`nest_beat` 的缓冲已在 ARCH §7 表登记（不在本策略范围）。

---

## 7. 对手册的影响 —— 建议修订清单（**不改正文，交 team-lead**）

| # | 条款 | 现状 | 必须修订的原因 | 拟改文案 |
|---|---|---|---|---|
| 1 | **§4.1** 状态信息「Wi-Fi 状态图标」**＋ 交互「点击行为」** | 只定义"未配网 / 配网中 / 已连接"三态（`nest_ui.h:21-24`）；点击行为只有一条 **「未连接时点击启动配网」**（T18 第 26 / 27 条） | 本策略新增第四种情形：**已配网但当前未关联（按需连接中）**，且用户裁定它**显示"未连接"** ⇒ 直接撞上 §4.1 的「未连接时点击启动配网」⇒ **用户一点击就误启动配网、把已存凭据流程重跑一遍**。这是 O1 裁定引出的连带冲突，**只改显示不改点击行为是改不完的** | **显示**：未配网（灰）/ 配网中（灰 + 0.5 Hz 呼吸）/ 已连接（白）/**未连接**（灰）。<br>**点击行为（新增分叉）**：<br>① **NVS 无凭据** ⇒ 点击**启动配网**（沿用 T18 第 26 条，不变）；<br>② **NVS 有凭据 + 当前未关联** ⇒ 点击**不启动配网**；非音频态下**尝试重连已存网络**（等价于开一次校时窗口），音频态下**仅显示状态**；<br>③ **已连接** ⇒ 点击**只显示状态**（沿用 T18 第 27 条，不变）。<br>**判据一律走 `nest_wifi_has_saved_credentials()`，严禁读 `main/wifi_config_local.h` 的编译期常量。**<br>**UX 缓解（用户已接受风险）**：校时窗口自动拉起并关联成功后图标回到已连接，用户不会长期停在"未连接" |
| 2 | **§4.3 时间技术链路** | 「RTC 是本地显示主源 / Wi-Fi、SNTP 用于校时 / **断网情况下 TIME 仍然可运行**」 | **不需要改**，本策略与它完全一致 | 建议仅补一句：「校时为周期性按需行为（默认 24 h 一次），不常连」 |
| 3 | **§7.11 跨页规则** | 只规定音源与 energy 下发，未提 Wi-Fi | 进入音频场景断 Wi-Fi 是新行为，需写进跨页规则 | 在「MUSIC → RHYTHM」段前新增：「进入 MUSIC 或 RHYTHM 时，主动断开 Wi-Fi 关联（配网场景除外）；离开后不自动重连，等待下一个校时窗口」 |
| 4 | **§10.8 E4** | 「Wi-Fi **未连接**不影响任何世界，只影响校时与 TIME 图标状态」 | 本策略下"未连接"是常态不是故障，原文案会被误读为降级 | 改为：「Wi-Fi **按需连接，未连接为常态**；Wi-Fi 不可用只影响校时与 TIME 图标状态，不影响任何世界」 |
| 5 | **§10.7 S4** 屏保例外 | 「配网期间暂停屏保」 | 需明确**校时窗口不暂停屏保**（它是静默后台行为，无 UI） | 改为：「配网期间暂停屏保；**校时窗口为静默后台行为，不暂停屏保、不产生任何 UI 变化**」 |
| 6 | **§12.5 音源仲裁** | A1–A6，未提 Wi-Fi | 断 Wi-Fi 与 A1/A3 有先后顺序，必须写死否则实现会各写各的 | 新增 **A7**：「进入音频场景（MUSIC/RHYTHM）时，先断开 Wi-Fi 关联，再按 A1 停 SD、按 A3 静默 200 ms 后启 MIC。断 Wi-Fi 失败不阻塞音频场景进入」。**A1/A3 本身一字不改** |
| 7 | **§15 / §16（group_mode 与组播）** | 未说明 ESP-NOW 依赖 Wi-Fi radio | 否则有人为了"省内存"直接 `esp_wifi_stop()`，会静默打断 SWARM | 新增一句：「ESP-NOW 组播依赖 Wi-Fi 射频处于 started 状态；DUET/SWARM 档位下只允许断开 AP 关联，不得 `esp_wifi_stop()`」 |
| 8 | **新增章节**（建议 §4.5 或 §11.x） | 无 | 无线并发是新的产品级行为，需要独立条款承载 | 「无线并发策略：BLE 蝴蝶链路优先；Wi-Fi 仅用于校时，按需连接；音频场景自断 Wi-Fi；配网为一次性行为，优先级高于省电」 |

---

## 8. 给 AGENTS.md 的拟改片段（**本轮不改，交 team-lead 落**）

**位置**：新增 §3.4（在 §3.3 已知存量例外之后），并在 §9 的 L2 模块表追加一行。

```markdown
### 3.4 无线并发策略（T18 第 69 条 / T03A）

- **Wi-Fi 不是常连服务**，只用于 NTP 校时，按需拉起、校完即断（`docs/PLAN/T03A_radio_coex_policy_2026-10-05.md`）。
- ⛔ **DUET / SWARM 档位禁止 `esp_wifi_stop()`**：ESP-NOW 依赖 Wi-Fi 射频处于 started 状态（`main/nest_espnow.c:86`）。
  只允许 `nest_wifi_disconnect()`。仅 SOLO 档、且 H7 实测通过后，才允许 stop。
- ⛔ **`esp_wifi_disconnect()` 不释放内存**（约 56 KB 的缓冲在 `esp_wifi_init/start` 阶段分配，`main/app_main.c:637` 实测）。
  不要为了"省内存"断 Wi-Fi —— 收益是射频分时，不是内存。
- ⛔ **断 Wi-Fi 失败不得阻塞进入 MUSIC / RHYTHM**。降级只影响真正依赖该能力的那一层。
- 并发策略状态机归 L2 `nest_radio_coex`，由主循环 `tick()` 驱动，**不另起任务**。
```

L2 模块表追加：

```markdown
| `nest_radio_coex`（**待建**） | 无线并发策略状态机（IDLE/SYNC/PROVISIONING/AUDIO/DISABLED）与校时窗口 | T07；不依赖 H1/H2 |
```

---

## 9. 任务归属

| 项 | 内容 |
|---|---|
| **新增任务** | **T07 · 无线并发策略落地** |
| **依赖** | T02（`nest_saver` 与页面生命周期收口）；T01（`nest_radio` 的 group_mode 查询接口） |
| **门禁** | **无 H1/H2 阻塞** ⇒ 排在 **Batch 0 尾部**，顺序 T01 → T02 → T03 → **T07** → T06 |
| **涉及文件（新增）** | `main/nest_radio_coex.h/.c`（N16）、`scripts/test_nest_radio_coex.c`（N17，宿主状态机单测） |
| **涉及文件（修改）** | `main/app_main.c`（push `set_audio()` / `tick()` / **`:482-483` 图标点击改走 `on_icon_tap()`** / **`:795` 状态映射按凭据分叉**）、`main/nest_ui.h`（新增第 5 态）、`main/nest_ui.c`（渲染分支）、`main/CMakeLists.txt`、AGENTS.md §3.4/§9（team-lead 落）。逐点位置见 §2.3 |
| **不改动** | `main/nest_wifi.c`（只调用其既有 `disconnect/connect/has_saved_credentials`）、`main/nest_time.c`、`main/nest_radio.c` |

**验收口径（建议）**

| 编号 | 映射 | 验收方法 |
|---|---|---|
| V-56 | T18-69 ① | 进入 MUSIC / RHYTHM 时串口出现 `coex: AUDIO (disconnect wifi)`；`nest_wifi_is_connected()` 为 false |
| V-57 | T18-69 ② | 离开音频页后**不自动重连**：日志无 `nest_wifi_connect`；下一个校时窗口才关联 |
| V-58 | T18-69 ④ | DUET/SWARM 档位下进入 MUSIC 后，ESP-NOW 组播仍然可达（抓包/日志证实 `esp_now_send` 成功返回） |
| V-59 | §12.5 A7 | 入 RHYTHM 的日志顺序严格为 `coex AUDIO` → `stop SD` → `200 ms` → `start MIC` |
| V-60 | §5.3 | 注入 `esp_wifi_disconnect()` 失败（桩）⇒ 仍能进入 MUSIC/RHYTHM，且有 `ESP_LOGW` |
| V-61 | — | 宿主单测 `scripts/test_nest_radio_coex.c`：状态机 5 态 × 迁移矩阵 + 退避计数，末行 `N checks / 0 fail` |
| V-62 | §6.4 | H7 的 M1–M6 实测数值回填本文档 §6.4 表格 |
| V-63 | §2.3 | `nest_ui_wifi_state_t` 含 `NEST_UI_WIFI_PROVISIONED_OFFLINE` 第 5 值且渲染为灰；`grep -n "NEST_UI_WIFI_UNPROVISIONED" main/app_main.c` 仅在"无凭据"分支出现 |
| V-64 | §2.3 | `app_main.c:482-483` 不再无条件调 `nest_wifi_ui_open()`：改为先取 `nest_radio_coex_on_icon_tap()` 再分派（三值断言） |
| V-65 | §2.3 | 有凭据 + 未关联时点击 ⇒ 日志出现 `coex: TAP_TRY_RECONNECT` 且**不**出现配网启动；AUDIO 态（H7-M6 未过前）⇒ `coex: TAP_SHOW_STATUS` |

---

## 10. 前提裁定状态（2026-10-05 全部闭环，T18 第 71 / 72 条）

### 10.1 已裁定

| # | 事项 | 裁定 | 落地位置 |
|---|---|---|---|
| **O1** | §4.1 Wi-Fi 图标第四态口径 | ⚠ **用户选「显示未连接」，与我的建议相反**。用户偏好诚实反映当前关联状态，不采纳"已配网（白）"。<br>**连带冲突（原 D14 未覆盖）**：手册 §4.1 冻结的是「**未连接时点击启动配网**」⇒ 设备已配网但未关联时图标显示"未连接" ⇒ 用户一点击就**误启动配网、把已存凭据流程重跑一遍**。<br>**据此追加裁定**：修订 §4.1 点击行为 —— **NVS 有凭据时点击不启动配网**（只显示状态，或尝试重连已存网络）；**仅当 NVS 无凭据时才启动配网**。判据一律走 `nest_wifi_has_saved_credentials()`。 | §7 第 1 条（拟改文案已含点击行为分叉）；§4.2；API `nest_radio_coex_on_icon_tap()`（§2.2）；ARCH §8 D14 已标已裁定 |
| **O2** | `nest_radio_coex` 如何取 `butterfly_group_mode_t` | 采纳 **(a)**：由 L4 与 `set_audio()` **同一个 push 入口**一并传入，**不引入 L2→L2 平层依赖** | §2.2 接口（`nest_radio_coex_set_audio()` 增加 group_mode 形参）；§6.3 |
| **O3** | 4 个时序数值（24 h / 30 min→6 h / 15 s / 10 s） | **维持默认值**，记为「产品级时序，真机可调」 | §2.2 常量块 |
| **O4** | AUDIO 态中点 Wi-Fi 图标启动配网是否允许 | **允许**，但**必须先过 H7-M6**；**未通过前降级为「仅显示状态、不启动配网」** | §4.2；§7 第 1 条；ARCH §8 D15 |
| **O5** | 硬编码凭据 `main/wifi_config_local.h:7-8`（F8） | **随 T06 一并删除**；钉死「**T07 的判断必须只读 NVS**」 | §1 F8 备注；§2.2 `nest_radio_coex_has_credentials()` 注释；§9 不改动清单 |
| **O6** | H7 实测由谁做 | **用户上板取证，team-lead 分析**；优先顺序 **M1 → M2 → M3 → M6**（M4/M5 后补） | §6.4；ARCH §8 D16 |

### 10.2 O1 裁定的 UX 风险与缓解（用户已接受风险）

- **风险**：已配网但未关联（= 本策略下的常态）时图标显示"未连接"，用户可能误以为配网丢失。
- **缓解**：校时窗口自动拉起并关联成功后，图标回到"已连接"；且已配网时点击不再重跑配网流程（O1 追加裁定），即使误点也不会破坏已存凭据。
- 该缓解文案已写进 §7 第 1 条的拟改文案。

### 10.3 剩余待办（非前提，属执行）

| # | 事项 | 谁 |
|---|---|---|
| R1 | 按 §7 清单修订 FROZEN 手册（含 §4.1 点击行为分叉） | team-lead（冻结边界） |
| R2 | H7 实测 M1 → M2 → M3 → M6，数据回填 §6.4 并按判据表定案 | 用户取证 / team-lead 分析 / 架构师定案 |
| R3 | AGENTS.md §3.4 + L2 模块表一行 | team-lead（并发编辑，拟改片段在 §8） |

---

## 11. 修改文件（本轮）

| 文件 | 动作 |
|---|---|
| `docs/PLAN/T03A_radio_coex_policy_2026-10-05.md` | **新建**（本文） |
| `docs/PLAN/ARCH_V3.0_架构与任务分解_2026-10-05.md` | 新增 §9（ICS-43434 接口事实表与 H2 收窄）、§10（无线并发策略，指向本文）；修订 §3.9（`nest_mic` 接口）、§2.1 N09 尾句、§5 的 T04/T05 与批次表 |

**未修改**：FROZEN 手册正文、`AGENTS.md`、`main/` 下任何代码。

---

*（完）*
