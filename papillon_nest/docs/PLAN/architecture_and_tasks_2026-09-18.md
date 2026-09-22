# papillon_nest 架构梳理与任务分解

> 落盘路径：`docs/PLAN/architecture_and_tasks_2026-09-18.md`
> 作者：高见远（架构师） | 日期：2026-09-18 | 状态：**现状梳理 + 任务分解（不含实现代码）**
> 仓库：`/Users/huhonglin/Documents/PapillonLumi/papillon_nest`

---

## 0. 本文档的方法与依据

### 0.1 依据文件（用户指定五份 + 仓库规则）

| 优先级 | 文件 | 在本文中的作用 |
|---|---|---|
| P0 | `docs/FINAL/PAPILLON_Nest_V2.0_产品开发手册_定版_v2.md` | **唯一产品依据（FROZEN）**。页面定义、世界顺序、手势语义、H1–H6 未冻结项、§9.7/§11.1/§11.2 工程边界 |
| P0 | `docs/FINAL/PAPILLON_Nest_V2.0_Software_Architecture_Draft.md` | 目标分层、Batch A–E、`butterfly_response_t` 契约草案、`nest_effect`/`nest_radio` 第一版 API |
| P0 | `docs/FINAL/PAPILLON_Nest_V2.0_Software_Architecture_Flow.md` | 十张流程图的文本版、模块清单表、迁移差距 G01–G15、并发模型 |
| P0 | `docs/FINAL/PAPILLON_Nest_V2.0_Architecture_Flow.html` / `_architecture_overview.svg` | 目标态图形基线（与 Flow.md 同源，本文图与之对齐） |
| P1 | `AGENTS.md` | 仓库硬规则（不得引 C++、不得改 `components/lvgl/`、BLE 回调不得直连 LVGL 等） |
| P1 | **`main/` 下全部 `.c` / `.h` 源码** | 现状真相。所有结论均以代码为准复核 |
| P2 | `README.md`、`CMakeLists.txt`、`sdkconfig.defaults`、`partitions.csv`、`main/Kconfig.projbuild` | 硬件/构建/分区/配置现状 |
| P3 | `docs/ARCHIVE/**` | 历史对照，**不作为依据**（多处已过时） |

### 0.2 复核方式声明

- 已通读 `main/` 下全部 22 个 `.c`（含 `app_main.c`、各 `nest_*.c`、`lcd_driver/`）与全部 `nest_*.h`；已通读 `CMakeLists.txt`、`main/CMakeLists.txt`、`sdkconfig.defaults`、`partitions.csv`、`main/Kconfig.projbuild`，并抽样核对 `sdkconfig` 实际生效值。
- **未执行任何构建**（按要求不跑 `idf.py build` / `scripts/build_v6_0_2.sh`）。凡涉及编译结果的结论，均标注「静态审查结论」或引用既有 `build/papillon_nest.map`（生成于 2026-09-09，早于 Batch A）。
- 凡文档之间或文档与代码冲突，**不做静默选边**，统一在第 G 节显式列出。

### 0.3 一个必须先说的结论

> **当前 `main/` 源码树处于不可编译状态。** `app_main.c` 调用了一个在仓库内**既无声明也无定义**的函数 `request_status_if_ready()`（4 处调用），这是 Batch A 重构遗留的编译阻塞点（G01）。任何任务分解必须把它排在第一位。

---

# A. 现状架构梳理

## A.1 模块清单表（`main/` 全部模块）

层级一列同时给出「目标层级」（按 V2.0 手册 §11.1）与「现状实际层级」，两者不一致处即为差距。

| # | 文件 | 目标层级 | 现状层级 | 职责 | 主要对外接口 | 依赖谁（`#include` 的 nest_* 模块） | 被谁依赖 | 行数 |
|---|---|---|---|---|---|---|---|---|
| 1 | `app_main.c` | L4 | L4 | 系统编排、触摸采样、主循环、周期状态轮询 | `app_main()` | ui, lcd, ble_central, device_store, effect, espnow, player, sd, audio, time, touch, wifi, wifi_prov, wifi_ui | —（入口） | 388 |
| 2 | `nest_ui.c/.h` | L3 | L3 | LVGL 页面容器（4 页）、命中测试、BOOT 动画、Toast、设备快照渲染 | `nest_ui_init/show_boot/show_device_snapshot/on_device_updated/control_at/next_page/...` | lcd, music, time | app_main, ble_central(违规), wifi_ui | 1415 |
| 3 | `nest_music.c/.h` | L3 | L3 | MUSIC 页面 UI（复用 LVGL music demo 素材）、频谱动画、播放控件 | `nest_music_create/control_at/handle_control/set_visible` | lcd, player | nest_ui | 732 |
| 4 | `nest_wifi_ui.c/.h` | L3 | L3 | 全屏 Wi-Fi 配网浮层（AP 列表 + 软键盘），自带扫描任务与 300ms `lv_timer` | `nest_wifi_ui_is_open/open/close/touch` | lcd, ui, wifi, wifi_prov | app_main, wifi_prov | 1028 |
| 5 | `nest_effect.c/.h` | L2 | L2 **（Batch A 新增，未编译验证）** | 灯效语义门面：simple / brightness / color / music_active / music_energy | `nest_effect_apply_*`、`nest_effect_group_ready()` | radio | app_main, player | 58 |
| 6 | `nest_radio.c/.h` | L2 | L2 **（Batch A 新增，未编译验证）** | 传输门面：BLE 单蝶 + ESP-NOW 群发 | `nest_radio_send_current_*`、`nest_radio_broadcast_*`、`nest_radio_request_current_status()`、`nest_radio_group_ready()` | ble_central, espnow | effect | 48 |
| 7 | `nest_player.c/.h` | L2 | L2 | SD 解码（libhelix MP3 / WAV）、播放状态机、RMS energy、律动同步任务 | `nest_player_init/play_index/toggle/next/prev/stop/get_state/get_music_energy` | audio, effect, sd | app_main, music | 729 |
| 8 | `nest_wifi_prov.c/.h` | L2 | L2/L0 混合 | BLE GATT 配网服务（9f7d0010/11/12/13）、凭据落 NVS、状态 notify、广播协调 | `nest_wifi_prov_ble_register()`、`nest_wifi_prov_set_mode()`、`nest_wifi_prov_poll()` | ble_central, wifi, wifi_ui | app_main, ble_central, wifi_ui | 770 |
| 9 | `nest_device_store.c/.h` | L1 | L1 | 设备 slot 与状态快照（3 slot）、当前焦点选择 | `nest_device_store_upsert/find_by_*/mark_connected/mark_ready/mark_disconnected/update_status/get_slot/select_next` | —（仅 `esp_timer` + `host/ble_gap.h`） | ble_central, ui, app_main | 267 |
| 10 | `nest_papillon_protocol.c/.h` | L1 | L1 | 状态包解码（15B / version 3）、命令编码（simple / brightness / color / music energy）、命令字枚举 | `nest_papillon_decode_status()`、`nest_papillon_encode_*()` | — | ble_central, device_store, ui, effect, radio, espnow | 103 |
| 11 | `nest_ble_central.c/.h` | L0 | L0 **（含对 L3 的反向依赖）** | NimBLE central：扫描、连接、GATT 服务/特征/描述符发现、订阅、写命令、Notify 接收；own addr type 供给配网广播 | `nest_ble_central_init/start_scan/request_current_status/send_current_simple/set_current_brightness/set_current_color/own_addr_type` | device_store, papillon_protocol, **ui（违规）**, wifi_prov | app_main, radio, wifi_prov | 537 |
| 12 | `nest_espnow.c/.h` | L0 | L0 | ESP-NOW 广播（`'P''N'+ver+payload`），burst task 18×110ms 抗跳频 | `nest_espnow_init/is_ready/send_simple/send_brightness/send_color/send_music_energy/send_wave` | — | app_main, radio | 202 |
| 13 | `nest_lcd.c/.h` | L0 | L0 | ST77916 QSPI 屏 + LVGL 初始化 + LVGL 递归锁 + 背光 + **共享 I2C 总线（TCA9554）** | `nest_lcd_init/ready/lock/unlock/display/set_backlight/i2c_read_reg/i2c_write_reg/set_touch_reset` | — | ui, music, touch, rtc, audio, wifi_ui, app_main | 644 |
| 14 | `nest_touch.c/.h` | L0 | L0 | CST816 I2C 采样 + 手势识别（DOWN/MOVE/UP/四向 SWIPE/单击/双击/长按） | `nest_touch_init/poll/event_name` | lcd | app_main | 417 |
| 15 | `nest_audio.c/.h` | L0 | L0 | I2S TX → ES8311 → PA；**无 RX** | `nest_audio_init/start/write/stop/set_volume/get_volume` | lcd（I2C） | player | 501 |
| 16 | `nest_sd.c/.h` | L0 | L0 | SDMMC 1-bit 挂载 + 根目录曲目扫描（mp3/wav，最多 128 首） | `nest_sd_init/is_ready/track_count/track_name/track_path/track_size` | — | player, app_main | 194 |
| 17 | `nest_rtc.c/.h` | L0 | L0 | PCF85063 读写 | `nest_rtc_init/available/get_time/set_time` | lcd（I2C） | time | 116 |
| 18 | `nest_time.c/.h` | L0 | L0 | RTC + SNTP 合成本地时间、TZ | `nest_time_init/is_synced/has_rtc/get_local` | rtc, `wifi_config.h` | ui, app_main | 132 |
| 19 | `nest_wifi.c/.h` | L0 | L0 | Wi-Fi STA：netif + event loop + NVS 凭据 + 扫描 + 连接/忘记 | `nest_wifi_init/get_state/is_connected/connect/forget/scan/has_saved_credentials/get_rssi` | `wifi_config.h` | app_main, wifi_prov, wifi_ui | 477 |
| 20 | `lcd_driver/esp_lcd_st77916/*` | L0 | L0 | ST77916 厂商驱动（vendored） | `esp_lcd_new_panel_st77916()` | — | nest_lcd | 1036 |
| 21 | `nest_font_16_loader.c` | — | L3 资产 | 为 `nest_font_16` 单独占一个 TU（lv_font_conv 生成符号是 file-local） | （无函数，仅 `#include "assets/nest_font_16.c"`） | assets | 全局 | 8 |
| 22 | `main/assets/**` | — | L3 资产 | 生成资源：调色板、白/彩蝶、9 行星、行星 20 号字库、16 号 4k 字库 | `lv_image_dsc_t` / `lv_font_t` 常量 | — | nest_ui（`#include` 直嵌） | 约 7.0 MB 源码 |
| 23 | `wifi_config.h` / `wifi_config_local.h` | — | 配置 | 编译期 Wi-Fi/NTP/TZ 常量（`wifi_config_local.h` 被 `.gitignore` 忽略） | 宏 | — | time, wifi | 29 / 11 |

> **配置侧的隐藏事实**：`main/Kconfig.projbuild` 里定义的 `CONFIG_PAPILLON_NEST_WIFI_SSID / WIFI_PASSWORD / NTP_SERVER / TIMEZONE / WIFI_MAX_RETRY / ENABLE_WIFI_TIME_SYNC` **在全部 `main/` 源码中一次都没有被引用**（已全仓库 grep 确认）。代码实际使用的是 `wifi_config.h` 里的 `PAPILLON_WIFI_*` 宏。也就是说这 6 个 Kconfig 项是**死配置**，详见 B 节 G-J。

## A.2 分层与依赖视图（现状）

```mermaid
flowchart TB
    subgraph L4["L4 APP"]
        APP["app_main.c<br/>系统编排 / 触摸采样 / 5ms 主循环"]
    end

    subgraph L3["L3 UI / WORLD"]
        UI["nest_ui.c<br/>4 页面 / BOOT / 命中测试"]
        MUS["nest_music.c<br/>MUSIC 页面"]
        WFU["nest_wifi_ui.c<br/>配网浮层"]
        AST["assets/*.c<br/>7MB 生成资源"]
    end

    subgraph L2["L2 SERVICE"]
        EFF["nest_effect.c<br/>Batch A 新增"]
        RAD["nest_radio.c<br/>Batch A 新增"]
        PLR["nest_player.c<br/>解码 / 状态 / RMS energy"]
        PRV["nest_wifi_prov.c<br/>BLE 配网 GATT 服务"]
    end

    subgraph L1["L1 DOMAIN"]
        DS["nest_device_store.c<br/>3 slot 设备快照"]
        PRT["nest_papillon_protocol.c<br/>15B 状态包 / 命令编码"]
    end

    subgraph L0["L0 HAL"]
        LCD["nest_lcd.c<br/>ST77916 + LVGL + 共享 I2C + 递归锁"]
        TCH["nest_touch.c<br/>CST816"]
        BLE["nest_ble_central.c<br/>NimBLE central"]
        ENW["nest_espnow.c<br/>ESP-NOW burst"]
        AUD["nest_audio.c<br/>I2S TX → ES8311（无 RX）"]
        SD["nest_sd.c"]
        RTC["nest_rtc.c"]
        TIM["nest_time.c"]
        WIF["nest_wifi.c"]
    end

    APP --> UI
    APP --> EFF
    APP --> PLR
    APP --> PRV
    APP --> TCH
    APP --> WIF
    APP -.->|"① 违规：L4 直达 L0 扫描"| BLE
    APP -.->|"② 违规：L4 直达 L0"| ENW
    UI --> MUS
    UI --> LCD
    UI --> TIM
    UI --> AST
    WFU --> UI
    WFU --> PRV
    MUS --> PLR
    MUS --> LCD
    EFF --> RAD
    RAD --> BLE
    RAD --> ENW
    PLR --> EFF
    PLR --> AUD
    PLR --> SD
    PRV --> BLE
    PRV --> WIF
    BLE --> DS
    BLE --> PRT
    BLE -.->|"③ 违规 G03：L0 反向依赖 L3<br/>并在回调内直调 LVGL"| UI
    UI --> DS
    AUD --> LCD
    RTC --> LCD
    TCH --> LCD
    TIM --> RTC
```

**三条违规边**（对应 B 节 G03 / G-A）：

1. `app_main` → `nest_ble_central`：L4 越过 L3/L2 直达 L0。
2. `app_main` → `nest_espnow`：同上（且 `nest_espnow.h` 目前在 `app_main.c` 中已无实际调用点，仅残留 include）。
3. `nest_ble_central.c` → `nest_ui.h`：**方向反了**，且回调里真的进了 LVGL。

## A.3 启动与运行时序（现状，`app_main()` 实测顺序）

```mermaid
sequenceDiagram
    autonumber
    participant M as app_main (core1, 5ms 循环)
    participant DS as nest_device_store
    participant LCD as nest_lcd / LVGL
    participant UI as nest_ui
    participant WF as nest_wifi
    participant EN as nest_espnow
    participant TM as nest_time / nest_rtc
    participant BL as nest_ble_central
    participant TC as nest_touch
    participant AU as nest_audio / nest_sd
    participant PL as nest_player

    M->>DS: nest_device_store_init() 清空 3 个 slot
    M->>LCD: ESP_ERROR_CHECK(nest_lcd_init())
    Note over LCD: 建 LVGL 递归锁 → lv_display_create<br/>esp_timer tick 2ms → xTaskCreate(lvgl_task, prio2, 6KB)
    M->>UI: nest_ui_init() 建 4 个页面容器 + BOOT 层
    Note over UI: lv_timer: boot 25ms / page 500ms / guard 500ms
    M->>WF: nest_wifi_init()（失败仅告警，配网浮层仍可用）
    M->>EN: nest_espnow_init()（依赖 Wi-Fi netif，顺序不可颠倒）
    M->>TM: nest_time_init() → nest_rtc_init() + SNTP
    M->>UI: nest_ui_show_boot()（18s BOOT 动画）
    M->>BL: ESP_ERROR_CHECK(nest_ble_central_init())
    Note over BL: NVS → nimble_port_init → ble_svc_gap/gatt_init<br/>→ nest_wifi_prov_ble_register()<br/>→ nimble_port_freertos_init(host task)
    M->>TC: nest_touch_init()（失败仅告警）
    M->>UI: xQueueCreate(8) + lv_timer_create(touch_dispatch, 10ms)
    M->>AU: nest_audio_init() → nest_sd_init()
    M->>PL: nest_player_init()；若有曲目立即 play_index(0)
    Note over PL: player_task(core1,prio4,6KB) + music_sync_task(core0,prio3,4KB,80ms)

    loop 主循环 5ms（pinned core1）
        M->>TC: nest_touch_poll(&event)
        M->>UI: post_touch_event() → queue(8)
        Note over UI: touch_dispatch_timer 在 LVGL task 内持锁派发<br/>→ handle_touch_event() → lv_refr_now()
        alt 距上次 ≥ 5000ms
            M->>UI: nest_ui_show_device_snapshot()（非 ENV 页）
            M->>BL: nest_ble_central_start_scan()（违规直调）
            M->>M: request_status_if_ready() ← **G01 未定义，编译阻塞**
        end
        M->>M: nest_wifi_prov_poll()（NVS 写入与 notify 都在 app task）
        M->>UI: Wi-Fi 状态变化时 nest_ui_update_wifi_state()
        M->>M: vTaskDelay(5ms)
    end
```

**关键时序事实（代码取证）**

| 事实 | 证据 |
|---|---|
| LCD 初始化失败即 `ESP_ERROR_CHECK` 终止，其余模块失败只告警 | `app_main.c:291`（CHECK）vs `295/300/305/311/312/334/338`（告警） |
| BOOT 动画固定 18 秒，且**已实现触摸跳过** | `nest_ui.c:36` `NEST_UI_BOOT_DURATION_MS 18000U`；`nest_ui.c:914-918` `skip_boot_event_cb()`；`nest_ui.c:888` 生效 |
| 开机即自动播放 SD 第一首 | `app_main.c:344-347` |
| 触摸「采样在 app task、派发在 LVGL timer」 | `app_main.c:249-269` 注释 + `nest_touch_poll()` 在 356-360 |
| Wi-Fi 配网的 NVS 写入**刻意**不在 NimBLE host task | `nest_wifi_prov.h:58-69` 注释；`app_main.c:384` 调用点 |

## A.4 事件流：BLE 事件 → UI 刷新（现状链路与违规点）

```mermaid
sequenceDiagram
    autonumber
    participant BF as 电子蝴蝶固件
    participant HS as NimBLE host task
    participant CB as nest_ble_gap_event / subscribe_complete_cb
    participant DS as nest_device_store
    participant UI as nest_ui（LVGL task）
    participant APP as app_main 主循环

    BF-->>HS: BLE Notify status（15 字节）
    HS->>CB: BLE_GAP_EVENT_NOTIFY_RX（在 host task 内）
    CB->>CB: ble_hs_mbuf_to_flat() → nest_papillon_decode_status()
    CB->>DS: nest_device_store_update_status(conn_handle, &status)
    CB->>UI: nest_ui_on_device_updated(device) ← **违规 G03**
    Note over CB,UI: nest_ble_central.c:389<br/>该调用发生在 NimBLE host task，<br/>内部 nest_lcd_lock(1000) 抢 LVGL 递归锁<br/>并 update_color_page() 改 LVGL 调色板
    UI->>UI: 若超 3s echo guard → 更新 s_light_brightness + update_color_page()

    Note over APP,UI: 下面是「合规」的另一条路径
    APP->>DS: 每 5s：nest_device_store_current()
    APP->>UI: nest_ui_show_device_snapshot()（app task 内持锁）
    UI->>UI: 写 clock_temp / clock_humi / clock_status
```

同理的违规调用还有两处：

- `nest_ble_central.c:130`（`subscribe_complete_cb`，GATT 写 CCC 完成回调）
- `nest_ble_central.c:326`（`BLE_GAP_EVENT_DISC`，扫描到广播时）

**结论**：架构要求的「HAL 回调只写 store、UI 自持定时器读」在当前代码里**被绕过了三次**。UI 侧的 500ms `page_timer_cb`（`nest_ui.c:493-499`）只刷新时钟/行星/调色板，**并不**读设备快照；设备快照刷新目前由 `app_main` 5 秒轮询和触摸事件驱动（`app_main.c:365/186/194/237`）。

## A.5 关键数据结构

### (1) 设备快照 `nest_device_t`（`nest_device_store.h:28-47`）

```c
typedef struct {
    bool in_use;
    uint8_t slot;                    /* 0..CONFIG_PAPILLON_NEST_MAX_DEVICES-1（当前 3） */
    ble_addr_t addr;                 /* ← L1 结构里嵌入了 NimBLE 的 HAL 类型 */
    char name[24]; char mac_suffix[7];
    int8_t rssi;
    nest_device_state_t state;       /* EMPTY/DISCOVERED/CONNECTING/CONNECTED/READY/DISCONNECTED */
    uint16_t conn_handle;
    uint16_t status_def_handle, status_val_handle;
    uint16_t command_def_handle, command_val_handle;
    uint16_t status_ccc_handle, service_end_handle;
    int64_t last_seen_ms, last_status_ms;
    nest_papillon_status_t status;
    bool has_status;
} nest_device_t;
```

- 存储是**静态数组** `static nest_device_t s_devices[CONFIG_PAPILLON_NEST_MAX_DEVICES];`（`nest_device_store.c:8`），无锁、无原子保护；跨 NimBLE host task / app task / LVGL task 三方裸读裸写。
- 焦点选择由 `s_current_slot` / `s_current_slot_valid` 维护，切换靠 `nest_device_store_select_next()`（`nest_device_store.c:168-194`）——**但当前代码里没有任何地方调用它**，焦点实际永远是第一个 upsert 的 slot（`nest_device_store.c:100-103`）。
- **层级污染**：`nest_device_store.h:6` `#include "host/ble_gap.h"`。按 V2.0 手册 §11.1，L1 DOMAIN 不得引入 HAL 头；而 `nest_ui.h` → `nest_device_store.h` → `ble_gap.h`，等于 UI 层被 NimBLE 头污染。

### (2) 页面状态机 `nest_ui_state_t`（`nest_ui.c:83-129`）

- 页面枚举 `nest_ui_page_t`：`ENV=0 / EFFECT / COLOR / MUSIC`（`nest_ui.h:12-17`），容器 `lv_obj_t *pages[4]`。
- 状态：单一 `page` 变量 + `set_page_visible_locked()` 切 `LV_OBJ_FLAG_HIDDEN`（`nest_ui.c:381-396`）。**没有 `transition_context_t`**，左右滑就是 `nest_ui_next_page(±1)`（`nest_ui.c:1159-1173`），不带 progress / velocity / interruption / reverse。
- 命中测试 `control_at_locked()` 返回 8 种控件：`BRIGHTNESS / EFFECT / HUE / COLOR_SYNC / MUSIC_PREV / MUSIC_PLAY / MUSIC_NEXT / WIFI_CONFIG`。
- 亮度存在**两处**状态：`static uint8_t s_light_brightness`（文件级）与 `s_ui.bright_angle`，并有 3 秒 echo guard `s_brightness_local_ms`（`nest_ui.c:1104-1108`）——这是为了压住「本地拖环 → 蝴蝶回传旧值 → UI 抖动」的竞态，属于必要的局部补丁，但本质是「缺少单一数据源」的症状。

### (3) 协议结构（`nest_papillon_protocol.h`）

- 状态包：定长 **15 字节，version=3**，`decode` 强制校验 `len >= 15 && data[0] == 3`（`nest_papillon_protocol.c:17`）。
  `version / mode / brightness / current_led_a / current_led_b / temperature_c_x100(i16) / humidity_percent_x100(u16) / flags / temperature_offset_x100 / humidity_offset_x100 / env_alert_flags`。
- 命令：单字节 simple command 命令表见 `nest_papillon_protocol.c:43-67`（含 9 个行星 `0x0e–0x16`、`MUSIC_MODE 0x1d`、`MUSIC_ENERGY 0x1e`、`WAVE 0x1f`）；带参命令 `SET_BRIGHTNESS(2B)` / `SET_COLOR(4B)` / `MUSIC_ENERGY(2B)`。
- **注意**：`NEST_PAPILLON_CMD_SET_TEMPERATURE_OFFSET(0x0a)` / `SET_HUMIDITY_OFFSET(0x0b)` / `SET_TEMPERATURE_COLOR_STOP(0x0c)` / `SET_HUMIDITY_COLOR_STOP(0x0d)` 四个命令字**枚举存在，但 `encode_simple_command()` 的 switch 未收录**，即当前 Nest 侧发不出去（协议不同步风险）。
- ESP-NOW 帧：`'P''N'` + version(1) + 与 BLE 完全相同的命令字节（`nest_espnow.h:13-22`）。
- 配网服务：独立于蝴蝶服务，UUID `9f7d0010/11/12/13-...`（`nest_wifi_prov.h:18-21`），凭据字节布局刻意与 papillon-wing 一致。

### (4) 触摸事件 `nest_touch_event_t`（`nest_touch.h:26-34`）

`type / x / y / start_x / start_y / duration_ms / points`，11 种事件类型；手势参数：`TAP_MAX_PX 22`、`LONG_PRESS_MS 700`（`app_main.c:33-34`），CST816 侧 `SWIPE_MIN_PX 36`、`DEBOUNCE 120ms`、按下时 8ms / 空闲 20ms 轮询（`nest_touch.c:33-39`）。

### (5) 播放状态 `player_state_t`（`nest_player.c:47-60`）

`ready / task / queue / state / current / pos_s / dur_s / want_index`，跨核共享标量用 `portMUX_TYPE s_state_lock` 临界区保护；`s_music_energy` 由解码任务写、`music_sync_task` 读。

## A.6 资源与约束现状

### 任务 / 定时器 / 队列清单

| 名称 | 类型 | 核心 | 优先级 | 栈 | 周期 | 来源 |
|---|---|---|---|---|---|---|
| `app_main` loop | task | **core1** | 默认(1) | 默认 | 5 ms | `CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1=y`；`app_main.c:31` |
| `lvgl` | task | 未绑定 | 2 | 6 KB | `lv_timer_handler()` 返回值，钳在 1–500 ms | `nest_lcd.c:68-69,480-493` |
| `lvgl_tick` | esp_timer | — | — | — | **2 ms** | `nest_lcd.c:65,516-523` |
| `nest_player` | task | **core1** | 4 | 6 KB | 事件驱动 | `nest_player.c:30-32` |
| `nest_music_sync` | task | **core0** | 3 | 4 KB | **80 ms** | `nest_player.c:33-36` |
| `nest_espnow` burst | task | 未绑定 | 4 | 4 KB | 110 ms × 18 次 | `nest_espnow.c:23-24,99` |
| NimBLE host | task | — | — | — | 事件驱动 | `nest_ble_central.c:429-435` |
| `wf_scan`（配网） | task | 未绑定 | 4 | 4 KB | 一次性 | `nest_wifi_ui.c:486` |
| touch queue | queue(8) | — | — | — | — | `app_main.c:40,317` |
| player cmd queue | queue(8) | — | — | — | — | `nest_player.c:632` |
| espnow burst queue | queue(1) | — | — | — | — | `nest_espnow.c:96` |
| touch dispatch | lv_timer | LVGL task | — | — | **10 ms** | `app_main.c:41,321` |
| page refresh | lv_timer | LVGL task | — | — | 500 ms | `nest_ui.c:996` |
| boot frame | lv_timer | LVGL task | — | — | 25 ms | `nest_ui.c:993` |
| boot guard | lv_timer | LVGL task | — | — | 500 ms | `nest_ui.c:999` |
| toast hide | lv_timer | LVGL task | — | — | 1400 ms | `nest_ui.c:675` |
| music sec tick | lv_timer | LVGL task | — | — | 1000 ms | `nest_music.c:626` |
| wifi_ui poll | lv_timer | LVGL task | — | — | 300 ms | `nest_wifi_ui.c:994` |

### Flash / PSRAM / 内存

| 项 | 现状 | 说明 |
|---|---|---|
| 分区表 | `nvs 0x6000` / `phy_init 0x1000` / `factory app @0x10000, 0xF00000`（15 MB） | `partitions.csv`；**只有单 app 分区，无 OTA** |
| 上次可编译产物体积 | `build/papillon_nest.bin` = 3,341,568 B ≈ **3.19 MiB**（占 factory 约 21%） | 生成于 2026-09-09，**早于 Batch A**，需重测 |
| 资产源码体积 | `main/assets/**` ≈ **7.0 MB 源码**（`color_palette.c` 2.76 MB、`nest_font_16.c` 2.90 MB 为最大两项） | 粗估 rodata 约 1.0–1.3 MB（每字节约 6 字符源码） |
| LVGL 绘制缓冲 | 2 × `360 × 40 × 2 B` = **57.6 KB**，SPI DMA 内存 | `nest_lcd.c:64,507-512` |
| PSRAM | `CONFIG_SPIRAM=y`，OCT 80MHz，`SPIRAM_USE_MALLOC=y`，`MALLOC_ALWAYSINTERNAL=16384`，`RESERVE_INTERNAL=32768` | sdkconfig 实测值 |
| LVGL 堆 | `CONFIG_LV_USE_CLIB_MALLOC=y`（走系统 heap，即含 PSRAM） | sdkconfig |
| `nest_player` 输入缓冲 | 16 KB | `nest_player.c:38` |
| CPU / 其它 | 240 MHz、`FREERTOS_HZ=1000`、DCache 64KB/64B、`-O2(PERF)`、LVGL 刷新周期 10 ms | `sdkconfig.defaults` |

### 编译单元约束（易被忽视）

- `nest_ui.c` 用 `#include "assets/*.c"` 直接内嵌了 9 个行星图 + 白/彩蝶 + 调色板 + 行星 20 号字库，**源码展开后是 7 MB 量级的单 TU**；`nest_font_16.c` 因符号冲突单独占 `nest_font_16_loader.c` 一个 TU（`nest_font_16_loader.c:1-8`）。这会显著推高该 TU 的编译内存与耗时，也意味着「改一个行星图」会导致 `nest_ui.c` 全量重编。

### BLE 连接约束

| 项 | 值 | 位置 |
|---|---|---|
| 角色 | central + observer + peripheral + broadcaster 四角色全开 | `sdkconfig.defaults:8-9,21-22` |
| `MAX_CONNECTIONS` | **4**，注释写明「= 蝴蝶数 + 1（手机配网）」 | `sdkconfig.defaults:10-14` |
| `MAX_BONDS` | 3 | `sdkconfig.defaults:15` |
| ATT MTU | 64 | `sdkconfig.defaults:16` |
| 最大追踪蝶数 | `CONFIG_PAPILLON_NEST_MAX_DEVICES = 3`（`range 1 6`） | `sdkconfig:916`；`Kconfig.projbuild:3-6` |
| 自动连第一只 | `CONFIG_PAPILLON_NEST_AUTO_CONNECT_FIRST=y` → `maybe_connect_first()` 生效 | `sdkconfig:918`；`nest_ble_central.c:291-302` |
| 并发连接流程 | `s_connecting` 单标志位，**同一时刻只允许一个连接流程** | `nest_ble_central.c:44,259-289` |

> **推论**：`MAX_CONNECTIONS=4` 是按「3 蝶 + 1 手机」配的。若按产品目标把设备数提到 9（G05），**必须同步把 `MAX_CONNECTIONS` 提到 10**，否则第 4 只蝴蝶就会把配网通道挤掉——这正是 `sdkconfig.defaults:10-13` 注释里已经预警过的坑。

---

# B. 现状问题清单

严重度定义：**高** = 阻塞编译/违反架构禁令/有线上死锁或丢事件风险；**中** = 影响可维护性或后续改造成本、存在行为歧义；**低** = 整洁度与文档一致性。

| ID | 严重度 | 问题 | 证据（文件 : 行 / 函数） | 影响 | 建议处置 |
|---|---|---|---|---|---|
| **G01** | **高（阻塞编译）** | `request_status_if_ready()` **无声明、无定义**，却被 4 处调用 | 定义缺失（全仓库 grep 仅命中调用点）；调用点 `app_main.c:185 / 194 / 237 / 368`；`git diff` 显示该函数原为 `app_main.c` 内 `static` helper，在 Batch A（2026-09-17 22:28）被删 | 当前源码树**必然编译失败**（链接期 undefined reference；GCC 14 下隐式声明亦直接报错）。Batch A 结构改造无法验证 | **T01 最高优先级**。恢复为基于 `nest_radio_request_current_status()` 的守卫 wrapper，禁止退回 `nest_ble_central_*` 直连 |
| **G03** | **高（违反 R7/R8）** | L0 HAL 反向 `#include` L3 UI，且在 NimBLE 回调内直接操作 LVGL | `nest_ble_central.c:18` `#include "nest_ui.h"`；回调内 `nest_ui_on_device_updated()` 位于 `nest_ble_central.c:130`（`subscribe_complete_cb`）、`326`（`nest_ble_gap_event` / `BLE_GAP_EVENT_DISC`）、`389`（`BLE_GAP_EVENT_NOTIFY_RX`）；`nest_ui.c:1092-1125` 该函数内部 `nest_lcd_lock(1000)` + `update_color_page()` | ① 违反手册 §9.7/§11.2 与 AGENTS.md；② NimBLE host task 被 LVGL 锁阻塞最长 1 s，BLE 时序被打断、可能丢 Notify / 断连；③ UI 与 BLE 生命周期互相纠缠，后续加 9 蝶时风险放大 | **T02**。删 include；回调只写 store；UI 在既有 500 ms `page_timer` 内自读快照 |
| **G05** | **中（产品差距）** | 最大蝶数 3，产品目标 9 | `nest_device_store.h:13-15` 默认 3；`Kconfig.projbuild:3-6` `default 3 / range 1 6`；`sdkconfig:916` 实测 3；`sdkconfig.defaults:14` `MAX_CONNECTIONS=4` 按「3+1」配 | COSMOS 的 1–9 空间语义、RHYTHM 的 2–9 群发均无法落地；`nest_device_store_select_next()` 已按 N 实现但从未被调用 | **T05（P1）**。先做 9 路连接压力测量（D3），再改 default/range 与 `MAX_CONNECTIONS` |
| **G-A** | **高（违反 R10）** | `app_main` 仍直接驱动 BLE 扫描（L4 直达 L0） | `app_main.c:367` `(void)nest_ble_central_start_scan();`（5 s 周期块内）；`app_main.c:11` 仍 `#include "nest_ble_central.h"`；`app_main.c:14` 仍 `#include "nest_espnow.h"`（已无调用点） | Batch A 只搬走了「发送」，没搬「扫描/连接编排」；`nest_pair` 迟迟无法成形；扫描节奏散落在 5 s 轮询里，与 UI 状态无关联 | 随 **T04/T12** 收敛：扫描与连接编排下沉到 `nest_pair`（L2），`app_main` 只调 `nest_pair_poll()` |
| **G-B** | **中** | L1 DOMAIN 头引入 NimBLE HAL 头 | `nest_device_store.h:6` `#include "host/ble_gap.h"`；`nest_device_t.addr` 为 `ble_addr_t`（`.h:31`） | 所有 include `nest_device_store.h` 的模块（含 `nest_ui.c`）都被 NimBLE 头污染；DOMAIN 无法脱离 BLE 复用/单测；9 蝶迁移时改动面被放大 | 在 **T05** 中引入与传输无关的自有地址类型（如 `uint8_t addr[6] + addr_type`），**已解**（2026-09-21，T05 第一部分）：引入 `nest_device_addr_t{bytes[6], type}`，`.h` 不再 include NimBLE；转换收在 `nest_ble_central.c`，并用 `_Static_assert` 押住 `NEST_DEVICE_CONN_HANDLE_NONE == BLE_HS_CONN_HANDLE_NONE`。`ble_addr_t` 现仅存于该转换边界 |
| **G-C** | **中（语义错误）** | `nest_radio_group_ready()` 实际只等于「ESP-NOW 就绪」，与函数名/职责不符 | `nest_radio.c:6-9` 直接 `return nest_espnow_is_ready();`；`nest_effect.c:18-21` 同名转发；唯一调用点 `nest_player.c:596` 用它 gate 整个律动同步流 | 若 Wi-Fi 未连（ESP-NOW 未 ready），即使 BLE 已连上 1 只蝴蝶，MUSIC_MODE / energy 也不会发；函数名会误导后续开发者以为它覆盖 BLE | **T07** 中重命名为 `nest_radio_broadcast_ready()`，并另加 `nest_radio_current_ready()`（基于 device store 是否有 READY 设备） |
| **G-D** | **中** | 状态请求职责散落：同一 `request_status_if_ready()` 在 4 个不同语义位置被调用 | `app_main.c:185`（EFFECT/COLOR 页 fallback）、`194`（ENV 页）、`237`（单击/双击/长按）、`368`（5 s 轮询） | 轮询策略与页面语义耦合在 app 层；按分层 L4 直接调 L2 已属跨层；后续 Page Manager 接入时这 4 处都要改 | **T01** 只做最小恢复（保可编译）；**T04** 引入 Page Manager 时整体上移到 L3/L2 |
| **G-E** | **中** | `nest_ui.c` 单 TU 内嵌约 7 MB 生成资产 | `nest_ui.c:18-30` 一串 `#include "assets/*.c"`；`main/CMakeLists.txt` 未把 assets 列入 SRCS | 编译内存峰值高、增量编译粒度粗（改 1 个行星图 → 全量重编 `nest_ui.c`）；后续 NATURE 继续加资产会更痛 | **T06（P2）**：随 `nest_world_*` 拆分时把资产按世界归属移入各自 TU（保持 `nest_font_16_loader.c` 的单 TU 约定） |
| **G-F** | **低–中** | L0 模块间为「借 I2C」而横向依赖 `nest_lcd` | `nest_rtc.c:9` / `nest_audio.c:26` / `nest_touch.c:12` 均 `#include "nest_lcd.h"`（只为 `nest_lcd_i2c_*_reg()`）；`nest_rtc.c` 与屏毫无关系 | 违反单一职责，ES7210 / 新设备接入时摩擦大（即 G11） | **T10（P2）** 抽 `nest_i2c`，`nest_lcd` 回归纯显示 |
| **G-H** | **中（与定版文档冲突）** | **已实现** BOOT 触摸跳过，但 Flow 图 4 明确写「不是定版需求，不要实现」 | 实现：`nest_ui.c:914-918` `skip_boot_event_cb()` 置 `boot_skip_requested`；`nest_ui.c:926` 注册 `LV_EVENT_CLICKED`；`nest_ui.c:888` 提前结束 | 行为与 FROZEN 依据冲突；产线验收口径不一致 | 见 G 节冲突表 C-3。建议：**保留能力但默认关闭**，等在 F 节 Q4 拍板 |
| **G-I** | **中** | UI 未「自持定时器读快照」——500 ms 页面定时器不读设备快照 | `nest_ui.c:493-499` `page_timer_cb()` 只调 `update_clock_page/update_effect_page/update_color_page`；快照刷新在 `app_main.c:365`（5 s）与触摸分支 `186/194/237` | G03 修好后若只是「把调用挪到 app task」，依然不是架构要求的形态；设备状态最长滞后 5 s | **T02** 一并把快照读取并入 `page_timer_cb`（可按 500 ms 或 1 s 抽稀） |
| **G-J** | **中** | 配置双轨：Kconfig 里 6 个 Wi-Fi/时间配置项**全死** | 定义：`main/Kconfig.projbuild:16-39`（`ENABLE_WIFI_TIME_SYNC / WIFI_SSID / WIFI_PASSWORD / WIFI_MAX_RETRY / NTP_SERVER / TIMEZONE`）；实际使用：`nest_time.c:62,80` 与 `nest_wifi.c:182-184` 用的是 `wifi_config.h` 的 `PAPILLON_WIFI_*` 宏 | 新人极易把 Wi-Fi 密码填进 `sdkconfig`（会被提交）而非被 gitignore 的 `wifi_config_local.h`；配置项语义漂移 | **T15 已删**：这 6 项确认在 `main/` 零引用，`wifi_config.h` 保持为唯一配置源。删除而非仅标注，是因为留着仍会诱导填写；`Kconfig.projbuild` 里补了禁止加回的说明，凭据写法见 AGENTS.md §10 |
| **G-K** | **低** | `sdkconfig` 未入库，但 `wifi_config_local.h` 在本机含真实凭据 | `git ls-files` 无 `sdkconfig`（只有 `sdkconfig.defaults` 入库）；`.gitignore` 仅忽略 `main/wifi_config_local.h`；本机 `main/wifi_config_local.h:7-8` 有真实 SSID/口令 | 当前**合规**（凭据未被跟踪）。但 Kconfig 有同义死配置项，存在误填风险（同 G-J） | 保持现状。**T15 已补**：AGENTS.md §10 写明「凭据只写 `wifi_config_local.h`，`sdkconfig` 里不该出现 SSID/密码」 |
| **G-L** | **低** | 无 OTA 分区，单 app 布局 | `partitions.csv:5` 仅 `factory` | 蝴蝶侧已有 OTA 能力，Nest 侧无法远程升级 | **T15 结论：保持单 app 布局**，理由与「若上 OTA 的分区方案 + 破坏性代价」见 `docs/PLAN/T15_cleanup_2026-09-20.md` §3 |
| **G-M** | **低** | 协议命令字与编码器不同步 | `nest_papillon_protocol.h:32-35` 定义 `SET_TEMPERATURE_OFFSET 0x0a`、`SET_HUMIDITY_OFFSET 0x0b`、`SET_TEMPERATURE_COLOR_STOP 0x0c`、`SET_HUMIDITY_COLOR_STOP 0x0d`；但 `nest_papillon_protocol.c:43-67` 的 `encode_simple_command()` switch **未收录这 4 个**（且它们本应带参数，不能走 1 字节 simple） | 枚举存在但发不出去；后续若有人按枚举调用会静默失败（`command_len == 0`） | **T15 已补带参编码器**，未移除枚举——核查确认蝴蝶侧早已实现（`papillon_ble.h:107-110`、`papillon_ble.c:370-388`、`app_main.c:368-423`），移除会丢howÐµ文档价值。新增 `nest_papillon_encode_temperature_offset` / `_humidity_offset` / `_temperature_color_stop` / `_humidity_color_stop`，帧长与 `papillon_ble_parse_command()` 要求一致 |
| **G-N** | **低** | `nest_effect_group_ready()` 无外部使用；`nest_effect.h:13` 暴露但只有 `nest_player.c` 用 | `nest_effect.h:13`；`nest_player.c:596` | 与 G-C 同源，API 面先宽后紧 | **已随 T07 收敛**：旧 `group_ready` 已不存在，拆为 `broadcast_ready`（ESP-NOW 就绪）+ `current_ready`（焦点蝶 BLE 已连且 READY），见 `nest_radio.h` / `nest_effect.h` |

---

# C. 与目标架构（V2.0）的差距分析

## C.1 能力差距总表

「现状」一列的判定全部基于 `main/` 代码实证。

| # | 目标能力（依据） | 现状 | 差距描述 | 补齐所需改动范围 |
|---|---|---|---|---|
| 1 | 5 世界 + BOOT：`TIME / COSMOS / NATURE / MUSIC / RHYTHM`（手册 §2.1） | **未实现**。现状 4 页 `ENV / EFFECT / COLOR / MUSIC` | 页面枚举与语义完全对不上；`ENV` 实际是 clock-first 首页（时间+温湿度+Wi-Fi 图标），只覆盖 TIME 的一半且混入了设备信息（违反「TIME 只负责时间」） | `nest_ui` 页面枚举迁移 + 新建 4 个 `nest_world_*`；大 |
| 2 | `nest_page_manager`（L4）统一世界切换与转场（Draft §4.1） | **不存在**。翻页是 `nest_ui_next_page(±1)`（`nest_ui.c:1159`） | 无 `transition_context_t`；SWIPE 无 progress / velocity / interruption / reverse / recovery（手册 §10.3） | 新建模块 + 改 `app_main` 触摸分支；中–大 |
| 3 | `butterfly_response_t` 语义响应契约（Draft §5.1） | **不存在**。`nest_effect` 仍收 `command_id / r / g / b / brightness` | World 目前输出的仍是「协议命令」而非「语义」，中间没有语义层 | 新建 L1 结构 + `nest_effect` 增加 `apply_response()`；中 |
| 4 | `nest_effect`：语义→命令 + 节流去抖 + 单蝶/多蝶降级（Draft §4.2） | **半实现（Batch A）**。只有命令转发，无节流、无去抖、无降级、无过渡 | `nest_effect.c` 全文 58 行，只做「发完再请求一次状态」 | 重写 `nest_effect.c` 内部，API 面保持；中 |
| 5 | `nest_radio`：唯一可碰 BLE / ESP-NOW 发送 API 的业务模块，并按 1 蝶 BLE / 2–9 蝶 ESP-NOW 选路（手册 §15） | **半实现（Batch A）**。门面已成型，但**不做选路**：`send_current_*` 无条件「ESP-NOW（若就绪）+ BLE」双发 | 无 transport selection、无连接状态判断、无 retry 策略（retry 隐式靠 ESP-NOW burst 18×110ms） | 改 `nest_radio.c` 选路逻辑 + 读 device store 蝶数；中 |
| 6 | `nest_audio_source`：`AUDIO_SD XOR AUDIO_MIC`，页面只请求不启停（手册 §12.1/§12.4） | **不存在**。无仲裁，无守卫 | 当前只有 SD 一条链路（`nest_audio` 仅 I2S TX），MIC 未接线，所以暂无实际冲突；但 RHYTHM 一旦开工就没有代码阻止双开 | 新建模块 + 改 `app_main`（去掉开机自动播放）+ 改页面入口；中 |
| 7 | `nest_beat` Beat Engine（手册 §14 十条边界） | **不存在** | 只有 `nest_player_get_music_energy()` 的 RMS energy（0–255），是**幅度**不是**节拍** | 新建；被 H1/H2 硬阻塞；大 |
| 8 | `nest_season`：24 节气 / 72 候查表插值（Draft §4.5） | **不存在** | BOOT 的「节气元素」目前是纯视觉（`boot_frame()`），无数据源；NATURE 页完全不存在 | 新建纯算法模块 + 节气表；中 |
| 9 | `nest_pair`：配对与连接编排、slot 分配（Draft/表 4） | **不存在**。逻辑内嵌在 `nest_ble_central.c`：`maybe_connect_first()`（`:291-302`）、`connect_device()`（`:259-289`）、`s_connecting` 单标志 | 无 1→9 加入流程；无 slot 分配策略；无加入/断开动画编排 | 新建模块，把 BLE 里的编排逻辑迁出；中 |
| 10 | `nest_saver`：NVS 持久化 identity / slot / pairing / 用户配置（手册 §17） | **半实现**。只有 Wi-Fi 凭据落 NVS（`nest_wifi.c`），其余全无 | 配对 slot 重启即丢；`MAX_BONDS=3` 但无 slot 记忆 | 新建模块（NVS 封装），Wi-Fi 部分可复用现有路径；小–中 |
| 11 | `nest_i2c`：共享 I2C 总线抽象（表 4 / G11） | **不存在**。由 `nest_lcd` 独占，以 `nest_lcd_i2c_*_reg()` 暴露 | `nest_rtc` / `nest_audio` 为借 I2C 而依赖 `nest_lcd` | 抽取模块 + 改 3 个调用方；小 |
| 12 | MAX_SLOTS = 9（手册 §16） | **3**（`sdkconfig:916`） | 同上 G05 | 小（改数）+ 中（验证） |
| 13 | COSMOS：Planet ↔ Butterfly 一一对应、Focus、Circular Drag（手册 §5） | **部分形似**。EFFECT 页有 9 颗行星 + 轨道，但行星是「灯效选择器」（`s_effects[]` 映射到 `CMD_PLANET_*`），不是设备映射；无 Focus、无 Circular Drag | 语义完全不同：现在是「选灯效」，目标是「看宇宙」 | 重写 COSMOS 世界；大 |
| 14 | NATURE 四层内容结构（Layer A–D，手册 §6.2） | **无**。完全不存在 | 全新建；Layer D 信息提示还依赖 72 候 20 个缺字（G14） | 大 |
| 15 | MUSIC：Song Profile / Sound Field / Butterfly Listening State（手册 §7.3–7.6） | **只有 RMS energy**。`nest_music.c` 是 LVGL music demo 的移植 + 播放控件 | 无歌曲指纹、无声场、无聆听态；`nest_player` 仍在自己驱动 effect（G07） | 中–大（先做最小可用版） |
| 16 | RHYTHM：MIC + Beat + 连接/数量/编号/共同律动（手册 §8） | **无** | 全新建；被 H1/H2/H3/H4 阻塞 | 大 |
| 17 | TIME 严格只负责时间（手册 §4.1「明确排除」） | **违反**。现状 ENV 页显示温湿度（`clock_temp/clock_humi`）、设备 MAC 后缀、连接状态（`nest_ui.c:1055-1071`） | 与 FROZEN 依据直接冲突 | 随页面迁移整改；小 |
| 18 | 手势：SWIPE 带 progress/velocity、TAP/HOLD 语义（手册 §10） | **部分**。有 SWIPE 四向 + 单击/双击/长按，但无 progress；HOLD 只在 RHYTHM 有定义（未实现） | 需要 `transition_context_t` 与手势状态机 | 中 |
| 19 | 音频分析 ≠ UI 帧率 ≠ Radio 更新率，三者解耦（手册 §18） | **部分成立**。三者确实是独立任务/定时器；但 UI↔Radio 之间不是「共享快照」而是**直接调用**（`app_main` → `nest_effect`），且 BLE 回调反向直连 UI | 缺快照层 | 中 |
| 20 | BOOT：白蝶进入 + 节气元素 + 彩蝶飞出（手册 §3） | **部分**。白/彩蝶、飞入、呼吸、飞出、渐隐动画齐全（`nest_ui.c:740-891`），但**无节气元素**（无 `nest_season`） | 缺数据源 | 依赖 T08 |

## C.2 已实现 vs 仍是愿景（一眼分清）

**已实现且可直接复用**

- 显示/触摸/LVGL 基础设施（`nest_lcd` 含递归锁与共享 I2C、`nest_touch` 手势）
- RTC + SNTP 时间链路（`nest_rtc` / `nest_time`）
- BLE central 全链路：扫描 → 连接 → 服务/特征/描述符发现 → 订阅 → 写命令 → Notify（但需去掉 UI 反向依赖）
- 协议编解码（`nest_papillon_protocol`）
- 设备快照（`nest_device_store`，需扩到 9 并去掉 NimBLE 头污染）
- ESP-NOW 群发（含抗跳频 burst，实际是个很扎实的工程解法）
- SD + MP3/WAV 解码 + I2S TX → ES8311 播放全链路
- BLE 配网 GATT 服务 + 配网浮层 UI（含软键盘）
- 批量传输门面 `nest_effect` / `nest_radio` 的**骨架**（Batch A）

**半实现（骨架在、语义没到位）**

- `nest_effect`（无节流/去抖/降级/过渡）
- `nest_radio`（无 transport selection）
- `nest_music`（UI 在，产品语义没在）
- BOOT 动画（视觉在，节气数据源缺）

**仍是愿景（代码里零存在）**

- `nest_page_manager`、`transition_context_t`
- `butterfly_response_t`
- `nest_world_time` / `nest_world_cosmos` / `nest_world_nature` / `nest_world_rhythm`
- `nest_audio_source` / `nest_beat` / `nest_season` / `nest_pair` / `nest_saver` / `nest_i2c`
- COSMOS 的 Planet↔Butterfly 空间语义、NATURE 四层、MUSIC 指纹、RHYTHM 全部
- 9 蝶支持

---

# D. 任务分解

## D.1 编排主线

```text
【P0 稳定化】T01 解 G01 编译阻塞 → T02 修 G03 反向依赖 → T03 真实 build/flash 验证基线
                                                              ↓
【P1 架构收敛】T04 Batch B：Page Manager + 页面枚举迁移 ──┬─→ T05 设备数 3→9（G05，先测量后改）
                                                          └─→ T07 Batch C：MUSIC Response
                                                              ↓
【P2 能力补齐】T08 Batch D：nest_season + nest_world_nature（可与 T07 并行）
               T09 nest_audio_source（H1/H2 门禁：只做 SD 侧仲裁可先行）
               T10 nest_beat（⛔ H1+H2 硬门禁）
               T11 Batch E：nest_world_rhythm（⛔ H1+H2+H3+H4 门禁）
               T12 nest_pair + nest_saver（依赖 T04，可与 T08 并行）
               T13 nest_i2c 抽取（独立，随时可做）
               T14 72 候缺字补字库（G14，NATURE Layer D 前置）
               T15 清理债（G-J/K/L/M/N，独立，随时可做）
               T16 NATURE Layer D 信息提示（依赖 T08 + T14）
```

**铁律（每个任务都必须走完）**：`修改 → Build → Flash → 串口检查 → 实际设备验证 → 记录结果 → Freeze`。
**每个 Batch 的第一个动作必须是 `scripts/build_v6_0_2.sh`**——G01 已经证明静态审查代替不了编译。

## D.2 任务列表

### 阶段 P0 — 稳定化（先把树救活）

| 任务 | T01 |
|---|---|
| **标题** | 解除 G01 编译阻塞：恢复状态请求守卫 |
| **目标** | 让 `main/` 恢复可编译；不新增任何产品功能 |
| **涉及文件** | `main/app_main.c`（补函数 / 调整 4 处调用点）、`main/app_main.c` 的 include（补 `nest_radio.h`） |
| **前置依赖** | 无 |
| **验收标准** | ① `request_status_if_ready()` 有且仅有一处定义；② 实现走 `nest_radio_request_current_status()`，**不得**回到 `nest_ble_central_*` 直连；③ 跳过 `ESP_OK` 与 `ESP_ERR_INVALID_STATE`，其余记 `ESP_LOGW`；④ 全仓库 grep `nest_ble_central_send_current_*` / `nest_espnow_send_*` 在 `app_main.c` 中零命中 |
| **复杂度** | **S** |
| **可并行** | 否（所有人都在等它） |
| **被 H 项阻塞** | 否 |

| 任务 | T02 |
|---|---|
| **标题** | 修复 G03：切断 L0 → L3 反向依赖，UI 自持定时器读快照 |
| **目标** | 落实「BLE 回调只写 store，UI 自读」 |
| **涉及文件** | `main/nest_ble_central.c`（删 `#include "nest_ui.h"` 与 3 处 `nest_ui_on_device_updated()`）、`main/nest_ui.c`（`page_timer_cb()` 增加快照读取；`nest_ui_on_device_updated()` 改为内部静态或保留为纯状态入口）、`main/nest_ui.h`（视情况收缩 API） |
| **前置依赖** | T01 |
| **验收标准** | ① `nest_ble_central.c` 不再 include 任何 `nest_*ui*`；② NimBLE 回调内无任何 `nest_lcd_lock` / `lv_*` 调用（grep 可验证）；③ 设备快照刷新由 `nest_ui` 自己的 `lv_timer` 驱动，`app_main` 5 s 轮询里的 `nest_ui_show_device_snapshot()` 删除；④ 亮度回同步（3 s echo guard）行为不回归 |
| **复杂度** | **M** |
| **可并行** | 否（与 T01 同属主线，但可与 T13 并行） |
| **被 H 项阻塞** | 否 |

| 任务 | T03 |
|---|---|
| **标题** | 真机基线验证：build + flash + 串口 + 实蝶联调 |
| **目标** | 证明 Batch A + T01 + T02 在真实硬件上成立，产出可回归的基线 |
| **涉及文件** | 不改代码；产出验证记录（可写进 `docs/PLAN/` 下的验证笔记） |
| **前置依赖** | T01、T02 |
| **验收标准** | ① `scripts/build_v6_0_2.sh` 通过，记录 bin 体积与剩余 heap；② 扫描→连接→订阅→写命令→Notify 全链路在真实蝴蝶上跑通；③ 切页/特效/颜色/亮度/配网浮层 5 项冒烟通过；④ 记录 Flash/DRAM 剩余量（供 G05 决策） |
| **复杂度** | **S**（工作量小，但必须在真机做） |
| **可并行** | 否（这是后续所有任务的验收基线） |
| **被 H 项阻塞** | 否 |

### 阶段 P1 — 架构收敛

| 任务 | T04 |
|---|---|
| **标题** | Batch B：`nest_page_manager` + 页面枚举迁移（G04 / G06） |
| **目标** | 建立世界切换的唯一入口，把 `ENV/EFFECT/COLOR/MUSIC` 迁到 `TIME/COSMOS/NATURE/MUSIC/RHYTHM`，COLOR 降级为 overlay |
| **涉及文件** | 新建 `main/nest_page_manager.c/.h`（L4）、新建 `main/nest_page_state.h`（L1：`nest_page_t` + `transition_context_t`）、改 `main/nest_ui.c/.h`（枚举与 `pages[]`）、改 `main/app_main.c`（SWIPE 分支改走 Page Manager）、改 `main/CMakeLists.txt` |
| **前置依赖** | T03 |
| **验收标准** | ① `nest_ui_page_t` 被 `nest_page_t`（含 `NEST_PAGE_COUNT`）取代；② SWIPE 路径携带 `progress_permille / velocity_px_s / interrupted / reversed`，**同时保留简单翻页兜底**（避免旧手势回归）；③ `app_main` 的触摸分支不再直接调 `nest_ui_next_page()`；④ 五个世界可切换（NATURE/RHYTHM 可以是占位页）；⑤ T03 的 5 项冒烟全通过 |
| **复杂度** | **L** |
| **可并行** | 是（与 T13 完全独立） |
| **被 H 项阻塞** | 否 |
| **状态** | ✅ 已完成（文件建于 2026-09-18，任务书此前漏标）。核実：`nest_page_state.h` 定义 `nest_page_t`（TIME/COSMOS/NATURE/MUSIC/RHYTHM/COUNT）与 `transition_context_t`；`nest_page_manager.c/.h` 在位；`nest_ui.h` 改用 `nest_page_t` 且 COLOR 降级为 overlay；`app_main.c:118-129` 的 `request_next_page()` 填四个手势字段后交 `nest_page_manager_request_next_ex()`，`nest_ui_next_page()` 已不存在 |

| 任务 | T05 |
|---|---|
| **标题** | G05：设备数 3 → 9（先测量、后改造） |
| **目标** | 把 `MAX_DEVICES` 提到 9，并验证 9 路连接的内存与时序代价 |
| **涉及文件** | `main/Kconfig.projbuild`（`default 9 / range 1 9`）、`main/nest_device_store.h/.c`（去 `ble_addr_t` 污染，改自有地址类型 → 同时解 G-B）、`sdkconfig.defaults`（`MAX_CONNECTIONS` 3+1 → 9+1 = **10**、`MAX_BONDS` 复核）、验证记录 |
| **前置依赖** | T03（需要 T03 产出的剩余 heap 数据） |
| **验收标准** | ① `MAX_DEVICES=9` 下完成 **D3 连接压力测量**：9 路同时连接时的 heap 峰值、`MAX_CONNECTIONS` 是否够用、扫描与连接是否互相饿死；② `nest_device_store.h` 不再 include `host/ble_gap.h`；③ 测量结论写入文档；④ 若测量不通过，输出降级方案（如「9 slot 记录但并发连接上限 N」）而不是硬上 |
| **复杂度** | **M**（改造 S + 测量 M） |
| **可并行** | 是（与 T04 共享 `Kconfig`/`sdkconfig.defaults`，需串行排队；与 T07/T08 文件不冲突） |
| **被 H 项阻塞** | 否（但结果影响 T11） |
| **状态** | 🟡 **部分完成**（2026-09-21）：验收②（去 NimBLE 污染 / G-B）已完成，见 `docs/PLAN/T05_device_store_decouple_2026-09-21.md`。**①③④ 仍待真机测量**（需 9 只蝴蝶），故 `MAX_DEVICES` 仍为 3、`MAX_CONNECTIONS` 仍为 4，容量数字一律未动 |

| 任务 | T07 |
|---|---|
| **标题** | Batch C：MUSIC Response（`butterfly_response_t` 首次落地 + G07 + G-C） |
| **目标** | 冻结 `butterfly_response_t`；把 `nest_player` 里的 effect 调用迁出，改由 MUSIC World 产出响应 |
| **涉及文件** | 新建 `main/nest_response.h`（L1：`butterfly_response_t` + source/group_mode 枚举）、改 `main/nest_effect.c/.h`（增 `nest_effect_apply_response()`；重命名 `group_ready` → `broadcast_ready`，增 `current_ready`）、改 `main/nest_player.c`（`music_sync_task` 只产 energy，不调 effect）、改 `main/nest_music.c`（产出 MUSIC response）、改 `main/nest_papillon_protocol.*`（同步 G-M 命令字清理） |
| **前置依赖** | T04 |
| **验收标准** | ① `butterfly_response_t` 字段冻结（含 D2 的 `warmth / moisture / growth` 是否增补的决策结论）；② `nest_player.c` 中零 `nest_effect_*` 调用；③ MUSIC 播放时蝴蝶律动行为不回归；④ 1 蝶走 BLE、2+ 蝶走 ESP-NOW 的选路由 `nest_radio` 自动完成 |
| **复杂度** | **L** |
| **可并行** | 是（与 T08 并行，但两者共享 `butterfly_response_t` 冻结结论 → 需先冻结结构再各自实现） |
| **被 H 项阻塞** | 否 |

### 阶段 P2 — 能力补齐

| 任务 | T08 |
|---|---|
| **标题** | Batch D：`nest_season` + `nest_world_nature` 骨架（G10） |
| **目标** | NATURE 的 Layer A Nature Field 与连续插值可视化；BOOT 的节气元素拿到数据源 |
| **涉及文件** | 新建 `main/nest_season.c/.h`（纯算法 + 节气表，带单元测钩子）、新建 `main/nest_world_nature.c/.h`、改 `main/nest_ui.c`（BOOT 接入节气元素 + 新页面挂载）、改 `main/CMakeLists.txt` |
| **前置依赖** | T04 |
| **验收标准** | ① `nest_season` 三个能力可用：查询节气 / 查询候 / 相邻插值；② 不依赖任何 UI/LVGL 头（grep 可验）；③ BOOT 动画出现真实节气元素；④ **不做** Layer C 微事件与 Layer D 信息提示（等 T14 字库）——Layer D 已由 **T16** 落地，Layer C 仍未做 |
| **复杂度** | **L** |
| **可并行** | 是（与 T07 / T12 并行） |
| **被 H 项阻塞** | 否（Layer D 原被 G14/T14 阻塞，已随 T14 + T16 解除） |

| 任务 | T09 |
|---|---|
| **标题** | `nest_audio_source`：音源互斥仲裁（G08） |
| **目标** | 建立 `AUDIO_SD XOR AUDIO_MIC` 的代码守卫；页面只请求不启停 |
| **涉及文件** | 新建 `main/nest_audio_source.c/.h`、改 `main/app_main.c`（去掉开机自动播放，改为进入 MUSIC 才请求 `AUDIO_SD`）、改 `main/nest_audio.c/.h`（启停收归仲裁器） |
| **前置依赖** | T03 |
| **验收标准** | ① 仲裁器提供 `request(OFF/SD/MIC)`，两段式切换（先全 OFF 再 ON 目标）；② `app_main` 中零 `nest_player_play_index()` 无条件调用；③ `MUSIC → TIME/COSMOS/NATURE` 时 SD 继续播放；④ MIC 侧因 H1/H2 未核验，**只留接口不做实现**，并用编译期守卫禁止 `AUDIO_MIC` 被请求 |
| **复杂度** | **M** |
| **可并行** | 是（与 T04/T07/T08 文件不冲突） |
| **被 H 项阻塞** | **SD 侧不被阻塞（已完成，见 `ec2da3e`）；MIC 侧被 H1 阻塞**（MIC 实现不得开工；H2 已降级，见 `H1_H2_硬件门禁结论_2026-09-19.md`） |

| 任务 | T10 |
|---|---|
| **标题** | `nest_beat` 骨架 + `nest_audio` I2S RX（G09） |
| **目标** | 打通 `ES7210 → I2S RX → PCM → nest_beat` |
| **涉及文件** | 新建 `main/nest_beat.c/.h`、改 `main/nest_audio.c/.h`（补 RX）、改 `main/CMakeLists.txt` |
| **前置依赖** | **⛔ H1 必须先由原理图 + 实测确认**（硬门禁）+ T09。**H2 已降级**：默认 Standard I2S 16 kHz/16 bit/mono，不再阻塞 |
| **验收标准** | ① H1/H2 有书面确认结论；② `nest_audio` 能稳定拿到 PCM；③ `nest_beat` 严格按手册 §14 十条边界留接口，**先不做算法调参**；④ 采样任务独立（`esp_timer` + 专用 task），**不得**挂到 `nest_player` 的 `music_sync_task` 上 |
| **复杂度** | **L** |
| **可并行** | 否（被门禁卡住） |
| **被 H 项阻塞** | **⛔ H1（硬门禁，未核验禁止 Coding）**；H2 已降级为选型决策，不阻塞 |

| 任务 | T11 |
|---|---|
| **标题** | Batch E：`nest_world_rhythm`（连接 / 数量 / 编号 / Beat 呈现） |
| **目标** | RHYTHM 世界可运行到技术状态 `IDLE / LISTENING / BEAT / RESONANCE / EXIT` 可观测 |
| **涉及文件** | 新建 `main/nest_world_rhythm.c/.h`、改 `main/nest_page_manager.c`（接入）、改 `main/nest_ui.c` |
| **前置依赖** | T10（Beat）+ T05（9 蝶）+ T12（编号/持久化） |
| **验收标准** | ① 五个技术状态可观测（串口或屏幕）；② 1 蝶走 BLE、2–9 蝶走 ESP-NOW；③ 编号 01–09；④ HOLD 3 秒回 MUSIC、MIC OFF、Beat OFF、SD 续播；⑤ **视觉参数属 H4，另行验收**，本任务不做视觉调参 |
| **复杂度** | **L** |
| **可并行** | 否 |
| **被 H 项阻塞** | **⛔ H1（继承 T10）+ H3（加入流程 UI 细节）+ H4（视觉参数）**；H2 已降级 |

| 任务 | T12 |
|---|---|
| **标题** | `nest_pair` + `nest_saver`（配对编排迁移 + 持久化，G12） |
| **目标** | 把连接编排从 `nest_ble_central` 迁出；slot / identity / pairing 落 NVS |
| **涉及文件** | 新建 `main/nest_pair.c/.h`、新建 `main/nest_saver.c/.h`、改 `main/nest_ble_central.c`（迁出 `maybe_connect_first` / `connect_device` 编排，只留传输能力）、改 `main/app_main.c`（`nest_pair_poll()` 取代直调 `nest_ble_central_start_scan()` → 同时解 G-A）、改 `main/CMakeLists.txt` |
| **前置依赖** | T04、T05 |
| **验收标准** | ① `app_main.c` 中零 `nest_ble_central_*` 直调；② 配对 slot 重启后保持；③ 手册 §17「未确认的数据不写 NVS」被遵守；④ `nest_device_store_select_next()` 被真正接入（焦点可切换） |
| **复杂度** | **M** |
| **可并行** | 是（与 T08 并行） |
| **被 H 项阻塞** | H3（1→9 加入流程 UI 细节）影响 UI 部分，**编排与持久化部分不被阻塞** |

| 任务 | T13 |
|---|---|
| **标题** | G11：抽取 `nest_i2c`（同时解 G-F） |
| **目标** | 共享 I2C 总线独立成模块，降低新设备接入摩擦 |
| **涉及文件** | 新建 `main/nest_i2c.c/.h`、改 `main/nest_lcd.c/.h`（移除 `nest_lcd_i2c_*_reg()` 或改为转发）、改 `main/nest_rtc.c`、`main/nest_audio.c`、`main/nest_touch.c`（改用 `nest_i2c`）、改 `main/CMakeLists.txt` |
| **前置依赖** | T03 |
| **验收标准** | ① `nest_rtc.c` 不再 include `nest_lcd.h`；② 屏、触摸、RTC、Codec 全部正常；③ `nest_i2c` 不依赖任何 LVGL / UI |
| **复杂度** | **M** |
| **可并行** | 是（与 T01/T02/T04 均可并行，唯一冲突点是 `nest_lcd.h`） |
| **被 H 项阻塞** | 否 |

| 任务 | T14 |
|---|---|
| **标题** | G14：72 候缺 20 字补字库 |
| **目标** | 让 NATURE Layer D 信息提示可完整显示 |
| **涉及文件** | `main/assets/nest_font_16.c`（生成物，需走生成脚本而非手改）、`scripts/`（补生成工具或在现有脚本加字表）、`main/nest_font_16_loader.c`（若拆字库需同步） |
| **前置依赖** | T08（至少 Layer A 完成，明确缺字清单） |
| **验收标准** | ① 72 候全部文字可渲染，无豆腐块；② 字库体积增量被记录（影响 Flash 预算）；③ **不手改字节数组**——必须走生成脚本（AGENTS.md 硬规则） |
| **复杂度** | **M** |
| **可并行** | 是 |
| **被 H 项阻塞** | 否 |

| 任务 | T15 |
|---|---|
| **标题** | `nest_i2c` 之外的清理债（G-J / G-K / G-L / G-M / G-N） |
| **目标** | 消掉死配置与协议不同步等小债，避免它们在后续改造中变成坑 |
| **涉及文件** | `main/Kconfig.projbuild`、`main/wifi_config.h`、`main/nest_papillon_protocol.h/.c`、`main/nest_effect.h`、`partitions.csv`（若决定上 OTA） |
| **前置依赖** | T03 |
| **验收标准** | ① 6 个死 Kconfig 项要么删除要么标注 deprecated；② 4 个发不出去的命令字要么补带参编码器要么从枚举移除，并与蝴蝶固件同步；③ OTA 分区决策有结论 |
| **复杂度** | **S** |
| **可并行** | 是（与所有人无文件冲突，除 `partitions.csv` / `sdkconfig.defaults`） |
| **被 H 项阻塞** | 否 |
| **状态** | ✅ 已完成（2026-09-20）。施工记录：`docs/PLAN/T15_cleanup_2026-09-20.md`。其中 G-N 经核実已于 T07 收尾；另记录三项遗留：编码器尚无调用方、status 包 v3/v4 不同步（P2，暂不修）、TIME 页违反 §4.1 的遗留显示 |

| 任务 | T16 |
|---|---|
| **标题** | NATURE Layer D 信息提示（T14 字库的后继） |
| **目标** | 落地手册 §6.2 的 Information Hint：`惊蛰三候 · 鹰化为鸠`，默认隐藏、短暂浮现 |
| **涉及文件** | 新建 `scripts/gen_microseason_table.py`、新建 `main/nest_season_microseason_table.h`（生成物）、改 `main/nest_season.h/.c`（候名与第几候查询）、改 `main/nest_world_nature.c/.h`（提示浮层）、改 `scripts/test_nest_season.c` |
| **前置依赖** | T08（Layer A 与 state 已在）、T14（字库） |
| **验收标准** | ① `nest_season_microseason_name()/ordinal()` 可用，且候索引与 `microseason_72.txt` 的起点差（6）被生成器核对过；② 提示默认隐藏，触发条件为 TAP（Attention）与每自然日首次进入，带冷却；③ 不新增定时器，淡入淡出挂在 NATURE 私有 50ms tick 上；④ 遵循 §6.10「tap 不打开详情页」与 §6.5「不做候列表」 |
| **复杂度** | **M** |
| **可并行** | 是 |
| **被 H 项阻塞** | 否 |

## D.3 任务依赖图

```mermaid
graph LR
    T01["T01 解 G01 编译阻塞<br/>S / 串行"]
    T02["T02 修 G03 反向依赖<br/>M / 串行"]
    T03["T03 真机基线验证<br/>S / 串行"]
    T04["T04 Batch B Page Manager<br/>L"]
    T05["T05 设备数 3→9<br/>M"]
    T07["T07 Batch C MUSIC Response<br/>L"]
    T08["T08 Batch D Season + Nature<br/>L"]
    T09["T09 nest_audio_source<br/>M"]
    T10["T10 nest_beat + I2S RX<br/>L"]
    T11["T11 Batch E world_rhythm<br/>L"]
    T12["T12 pair + saver<br/>M"]
    T13["T13 抽 nest_i2c<br/>M"]
    T14["T14 补 72 候字库<br/>M"]
    T15["T15 清理债<br/>S"]

    GATE{{"⛔ 硬门禁<br/>H1 ES7210 DOUT GPIO<br/>H2 ES7210 I2S 模式"}}

    T01 --> T02 --> T03
    T03 --> T04
    T03 --> T05
    T03 --> T09
    T03 --> T13
    T03 --> T15
    T04 --> T07
    T04 --> T08
    T04 --> T12
    T05 --> T12
    T05 --> T11
    T08 --> T14
    T09 --> T10
    GATE -.->|未核验禁止开工| T10
    T10 --> T11
    T12 --> T11
    T07 --> T11

    classDef gate fill:#ffe0e0,stroke:#c00,stroke-width:2px
    classDef p0 fill:#fff3cd,stroke:#856404
    classDef p1 fill:#d1ecf1,stroke:#0c5460
    classDef p2 fill:#d4edda,stroke:#155724
    class T01,T02,T03 p0
    class T04,T05,T07 p1
    class T08,T09,T10,T11,T12,T13,T14,T15 p2
    class GATE gate
```

## D.4 并行开发边界（按文件归属划分）

**可以同时开工、不会互相改冲突文件的组合**

| 并行组 | 任务 | 文件归属 | 说明 |
|---|---|---|---|
| **组 1** | T04 ‖ T13 | T04：`nest_page_manager.*`、`nest_page_state.h`、`nest_ui.*`、`app_main.c`；T13：`nest_i2c.*`、`nest_lcd.*`、`nest_rtc.*`、`nest_audio.*`、`nest_touch.*` | **唯一潜在冲突点是 `nest_lcd.h`**（T13 要删 `nest_lcd_i2c_*_reg()`，T04 不用它）。建议 T13 先做「新增 `nest_i2c` + 调用方切换」，把 `nest_lcd.h` 的删除留到 T04 合入后 |
| **组 2** | T07 ‖ T08 | T07：`nest_response.h`、`nest_effect.*`、`nest_player.*`、`nest_music.*`、`nest_papillon_protocol.*`；T08：`nest_season.*`、`nest_world_nature.*`、`nest_ui.c` | **冲突点：`nest_response.h`（共享冻结结论）与 `nest_ui.c`**。规则：先把 `nest_response.h` 冻结并合入主干，再各做各的；`nest_ui.c` 的改动按「谁先提谁先合，后者 rebase」处理 |
| **组 3** | T09 ‖ T12 | T09：`nest_audio_source.*`、`app_main.c`、`nest_audio.*`；T12：`nest_pair.*`、`nest_saver.*`、`nest_ble_central.c`、`app_main.c` | **冲突点：`app_main.c`**。规则：`app_main.c` 的改动按任务切块（T09 改音频初始化段，T12 改主循环扫描段），合并时逐块处理 |
| **组 4** | T14 ‖ 任意 | `main/assets/*`、`scripts/*` | 与所有人无冲突，随时可插队 |

**必须串行的**

- T01 → T02 → T03：没有可编译的树，其余一切无意义。
- GATE(H1/H2) → T10 → T11：硬件门禁是硬性的，不做「先写个假的 RX」的投机。
- T05 的测量结论 → T11：9 蝶能力是 RHYTHM 的输入假设，先测量再实现。
- T04 → 所有涉及 `nest_page_t` 的任务：页面枚举是全项目共享的，迁移只做一次。

---

# E. 分工建议

## E.1 角色划分与文件归属

| 角色 | 负责范围（文件） | 主要任务 | 对外契约（必须冻结后再动） |
|---|---|---|---|
| **R1 架构 / 构建与基线** | `main/app_main.c`、`main/CMakeLists.txt`、`main/Kconfig.projbuild`、`CMakeLists.txt`、`sdkconfig.defaults`、`partitions.csv`、`scripts/` | T01、T03、T15，并担任所有 Batch 的 build 把关 | ① 初始化顺序契约（LCD → Wi-Fi → ESP-NOW → Time → BOOT → BLE → Touch → Audio → Player）；② 「失败仅告警，除 LCD 外不 `ESP_ERROR_CHECK`」；③ 主循环 5 ms 与 `nest_wifi_prov_poll()` 的位置不得变 |
| **R2 BLE / 协议 / Radio** | `main/nest_ble_central.*`、`main/nest_espnow.*`、`main/nest_papillon_protocol.*`、`main/nest_radio.*`、`main/nest_effect.*` | T02（配合 R4）、T05（配合 R1）、T07、T12 的 `nest_pair` 部分 | ① 状态包 15B / version 3 的字节布局；② 命令字表（改一个字节必须同步蝴蝶固件 + 更新协议文档）；③ `nest_radio_*` 6 个发送/查询 API 的语义；④ **回调内禁止任何 LVGL 调用** |
| **R3 领域与设备状态** | `main/nest_device_store.*`、新建 `nest_response.h`、`nest_page_state.h`、`nest_saver.*` | T05（去 `ble_addr_t` 污染）、T07（`butterfly_response_t` 冻结）、T12（`nest_saver`） | ① `nest_device_t` 字段与状态机；② `butterfly_response_t` 字段表（冻结后任何新增都要走评审）；③ **L1 头文件禁止 include 任何 HAL / LVGL 头** |
| **R4 UI / 世界** | `main/nest_ui.*`、`main/nest_music.*`、`main/nest_wifi_ui.*`、新建 `nest_page_manager.*`、`nest_world_*.*`、`assets/**` | T02（UI 侧）、T04、T08（World 部分）、T11、T14 | ① `nest_page_t` 枚举与 `transition_context_t`；② LVGL 调用必须在 `nest_lcd_lock()` 内；③ 资产只能由生成脚本产出，禁止手改字节数组；④ UI 只「读」device store / 快照，不「写」 |
| **R5 外设驱动 / 音频** | `main/nest_lcd.*`、`nest_touch.*`、`nest_rtc.*`、`nest_time.*`、`nest_audio.*`、`nest_sd.*`、`nest_player.*`、新建 `nest_i2c.*`、`nest_audio_source.*` | T09、T10（RX 侧）、T13 | ① `nest_lcd_lock/unlock` 递归锁语义；② I2C 总线单一所有者（T13 后归 `nest_i2c`）；③ `nest_player` 只做解码与 energy，**不得**反向驱动 effect（T07 后） |
| **R6 算法** | 新建 `nest_season.*`、`nest_beat.*` | T08（season）、T10（beat 骨架） | ① `nest_season` 纯算法无 UI、带单测钩子；② `nest_beat` 输出结构统一用手册 §8.3 的 `nest_beat_frame_t`（**删除草稿里的 `nest_beat_state_t`**，解 D1）；③ 采样任务独立于 `nest_player` |

## E.2 跨角色接口契约（先冻结，再开工）

| 契约 | 提供方 | 消费方 | 冻结时点 |
|---|---|---|---|
| `butterfly_response_t` 字段表 | R3 | R4（各 World）、R2（`nest_effect`） | T07 开工前 |
| `nest_page_t` + `transition_context_t` | R3 | R1、R4 | T04 开工前 |
| `nest_radio_*` 6 个 API 语义 + 选路规则（1 蝶 BLE / 2–9 蝶 ESP-NOW） | R2 | R4、R5 | T07 开工前 |
| 状态包 15B 字节布局与 version | R2 | R3、R4、蝴蝶固件 | 已存在，变更需走评审 |
| `nest_beat_frame_t`（手册 §8.3 浮点版，取代草稿 `nest_beat_state_t`） | R6 | R4（RHYTHM） | T10 开工前（解 D1） |
| `nest_audio_source` 请求/状态 API | R5 | R4（MUSIC / RHYTHM） | T09 开工前 |
| `nest_i2c` 读写 API | R5 | R2、R5 各驱动 | T13 开工前 |

## E.3 联调顺序建议

```text
第 1 轮（基线）   R1+R2+R4：T01→T02→T03
                  目标：可编译 + 单蝶控制全链路通 + 4 页 UI 冒烟通
                  判据：串口无 LVGL/BLE 交叉异常，亮度回同步不抖

第 2 轮（骨架）   R1+R4：T04（Page Manager + 5 世界占位）
                  目标：五个世界可切，旧手势不回归
                  判据：连续左右滑 20 次无卡死、无页面错位

第 3 轮（语义）   R2+R3+R4：T07（MUSIC Response）
                  目标：MUSIC 走完整「World → response → effect → radio → 蝴蝶」
                  判据：1 蝶 BLE 与 2+ 蝶 ESP-NOW 两种路径都验到

第 4 轮（并行）   R4+R6：T08（NATURE）  ‖  R5：T09（audio_source）  ‖  R5：T13（nest_i2c）
                  判据：三者互不依赖，可各自独立验收

第 5 轮（门禁后） R5+R6：T10（Beat）→ R2+R4：T12（pair/saver）→ R4：T11（RHYTHM）
                  前提：H1/H2 书面确认；T05 的 9 蝶测量通过
                  判据：RHYTHM 五个技术状态可观测

第 6 轮（收尾）   R4：T14（字库）→ NATURE Layer D 补全
```

---

# F. 待明确事项（需要用户拍板）

每项给出推荐选项与影响。**在你拍板前，涉及的任务不进入 Coding。**

### Q1. 设备数量 3 → 9，是否现在就改？（对应 G05 / T05）

- **现状**：`CONFIG_PAPILLON_NEST_MAX_DEVICES=3`（`sdkconfig:916`），`range 1 6`；`MAX_CONNECTIONS=4` 是按「3+1」配的。
- **选项 A（推荐）**：**先测量、后决定**。T03 出剩余 heap 数据 → T05 做 9 路连接压力测量 → 用数据决定是否上 9。
- **选项 B**：直接改 `default 9 / range 1 9` 并同步 `MAX_CONNECTIONS=10`，风险自担。
- **影响**：上 9 的代价是 ① `MAX_CONNECTIONS` 提到 10，NimBLE 连接上下文与 heap 占用线性上升；② `nest_device_store` 静态数组变大；③ COSMOS 的 9 行星空间语义与降级策略（1/2/9 三种布局）必须同步做，否则 UI 会挤成一团；④ 扫描与连接会互相抢空口时间，可能需要限流。
- **注意**：`sdkconfig.defaults:10-13` 的注释已经预警过「连接数=设备数+1」的坑，这不是新问题。

### Q2. RHYTHM 是否等 H1/H2 核验后再开工？（对应 T10 / T11）

- **H1**：ES7210 DOUT → ESP32-S3 的实际 GPIO 未从原理图确认。
- **H2**：ES7210 的 I2S 模式（Standard / TDM）、采样率、slot 未定。
- **选项 A（强烈推荐）**：**等**。未确认前，T10（RX + beat）与 T11（RHYTHM）**不进入 Coding**；T09 的 `nest_audio_source` 可以先做 SD 侧，把 `AUDIO_MIC` 用编译期守卫封死。
- **进展（2026-09-19）**：已按选项 A 执行——T09 的 SD 侧已落地（`ec2da3e`），MIC 侧用 `sizeof(char[-1])` 编译期封死。H1/H2 已依 `README.md` §6/§10/§11 与 DesignSpec §0.4b 复核，结论见
  **`docs/PLAN/H1_H2_硬件门禁结论_2026-09-19.md`**：H1 文档级答案为 **IO47（I2S0 DIN）**，但固件把 IO47 当播放 DOUT 用，**方向冲突待实测裁定**；**H2 降级为选型决策**，默认 Standard I2S 16 kHz/16 bit/mono，不再阻塞 T10。
- **选项 B**：先做「假音源」跑通 UI 与状态机。
- **影响**：选项 B 会把节拍输入假设写死在代码里，H1/H2 一旦与假设不符（比如采样率不匹配），`nest_beat` 的十条边界要全部重来。手册 §8.9 已把这条列为「必须先验证」。

### Q3. MUSIC 第一版是否只用 RMS energy，暂不上 FFT / 频段分析？（对应 T07 / G13）

- **现状**：`nest_player_get_music_energy()` 已有 0–255 的 RMS energy（`nest_player.c:582-587`），`music_sync_task` 每 80 ms 广播一次。
- **选项 A（推荐）**：**是，只上 RMS energy**。先建立 `butterfly_response_t` 与 Song Profile 最小可用版（tempo / energy / brightness / density / dynamic / section），参数驱动响应与屏幕但**不显示给用户**。
- **选项 B**：直接引入 `esp-dsp` 做 FFT 与频段。
- **影响**：选项 B 会引入新依赖、抬高 heap 与 CPU 预算，且 Draft §9.4 明确「不建议为 MUSIC 第一版引入重型音频分析库」。建议等 `butterfly_response_t` 冻结、MUSIC 映射稳定后再评估。

### Q4. 开机自动播放是否改为按需？BOOT 触摸跳过是否保留？（对应 T09 / G-H）

- **现状**：`app_main.c:344-347` 开机即播 SD 第一首；`nest_ui.c:914-918,888` 已实现触摸跳过 18 s BOOT。
- **冲突**：Flow 图 4 明确写「『触摸跳过』不是定版需求，**不要实现**」。
- **选项 A（推荐）**：① 自动播放改为「进入 MUSIC 才请求 `AUDIO_SD`」（与目标态图 3 一致）；② 触摸跳过**保留能力但默认关闭**，等 BOOT 视觉冻结后再定。
- **选项 B**：自动播放保留（开机即响），触摸跳过保留。
- **影响**：开机即播会与 `nest_audio_source` 的两段式切换冲突，也会让「进 RHYTHM 才停 SD」的语义失效。

### Q5. 72 候缺 20 字，是否现在补字库？（对应 G14 / T14）

- **选项 A（推荐）**：**等 T08 产出确切缺字清单后再补**，避免补错字或补重。
- **选项 B**：现在就补。
- **影响**：字库是 Flash 大头（现有 `nest_font_16.c` 源码 2.90 MB，粗估 rodata 约 0.5 MB），补字会直接吃掉预算；必须走生成脚本，**不能手改字节数组**（AGENTS.md 硬规则）。NATURE 的 Layer D 信息提示在此之前不可完整实现。

### Q6. Nest 侧是否需要 OTA？（对应 G-L）

- **现状**：`partitions.csv` 只有单 `factory` app 分区（15 MB），无 OTA；蝴蝶侧已有 OTA 能力。
- **选项 A**：暂不做（固件靠串口烧录）。
- **选项 B**：新增 `ota_0/ota_1` 双分区（15 MB 空间充足，单 app 上限约 7 MB）。
- **影响**：选项 B 需要重排分区、验证 OTA 回滚，并会压缩单 app 可用空间。建议在 RHYTHM 落地后再评估，避免早期频繁改分区。

### Q7. `butterfly_response_t` 是否补 `warmth / moisture / growth`？（对应 D2 / T07）

- **背景**：手册 §6.3 的自然感知基础参数含 `warmth / moisture / growth / coherence`，但 Draft §5.1 的 `butterfly_response_t` 只有 `color_temperature / clarity / activity / density / stillness`。
- **选项 A（推荐）**：**一次性补齐**，避免后续打补丁。因为 T07 就要冻结结构，而 T08（NATURE）紧接着要用。
- **选项 B**：复用现有字段做映射。
- **影响**：补齐会让结构变大并需要蝴蝶侧同步理解，但补齐成本低、后补成本高。

### Q8. 页面数量口径以哪个为准？

- **三方冲突**：AGENTS.md 说「3 页」；`nest_ui.h:12-17` 与 `nest_wifi_ui.h:13` 说是「4 页」；手册 §2.1 说「5 世界 + BOOT」。
- **推荐**：**以手册为准（5 世界 + BOOT）**，并同步订正 AGENTS.md。详见 G 节 C-1。

---

# G. 冲突与矛盾显式清单（不静默选边）

| 编号 | 冲突内容 | 甲方证据 | 乙方证据 | 本文立场 |
|---|---|---|---|---|
| **C-1** | **页面数量**：3 / 4 / 5 三种口径 | `AGENTS.md:37`「The current UI is 3 pages, not 4」 | 代码：`nest_ui.h:12-17` 四个枚举 + `nest_ui.c:85` `pages[4]`；`nest_wifi_ui.h:13` 注释「Lives above the four pages」；手册 §2.1「5 世界 + BOOT」 | **代码是 4 页**（实证）；产品目标是 **5 世界 + BOOT**（FROZEN 依据）。AGENTS.md 的「3 页」已过时，建议订正为「4 页（旧枚举），目标 5 世界」 |
| **C-2** | **AGENTS.md 引用的两份文档不存在** | `AGENTS.md:34` 引用 `docs/v0_prototype.md`；`AGENTS.md:40` 引用 `docs/page1_dial_plan.md` | 实际路径：`docs/v0_prototype.md` **不存在**；`docs/page1_dial_plan.md` **不存在**（真实路径是 `docs/ARCHIVE/page1_dial_plan.md`） | 两处引用均已失效。建议改为 `docs/ARCHIVE/page1_dial_plan.md`，并把 `v0_prototype.md` 的引用替换为 `docs/FINAL/产品开发手册` |
| **C-3** | **BOOT 触摸跳过**：已实现 vs 不要实现 | 代码已实现：`nest_ui.c:914-918` `skip_boot_event_cb()` + `:926` 注册 `LV_EVENT_CLICKED` + `:888` 生效 | Flow 图 4 注：「『触摸跳过』不是定版需求，**不要实现**」 | **代码与目标态冲突**。建议保留能力但默认关闭，等 F 节 Q4 拍板。在拍板前不要新增依赖该行为的功能 |
| **C-4** | **README 的定位** | `AGENTS.md:32-35`「把 README.md 和当前代码当作本分支实际行为的权威描述」；`AGENTS.md:96`「改了命令字节要同步更新 README」 | `README.md` 实际内容是**硬件引脚与接口分析**（第 1–12 节），仅在文末附带了 §2「产品世界结构」；**全文无任何协议 / 命令字章节** | README **不是**行为文档，`AGENTS.md:96` 的要求在当前 README 下不可执行。协议真相实际在 `nest_papillon_protocol.h`。建议把协议章节补进 `docs/` 并把 AGENTS.md 指向它 |
| **C-5** | **Beat 输出结构两套** | Draft §7：`nest_beat_state_t`（`uint8_t energy`、`uint16_t bpm_x10` 等整型） | 手册 §8.3：`nest_beat_frame_t`（`float energy / bpm / confidence / phase`，含 `seq`、`timestamp_ms`） | 手册优先级更高。**以 `nest_beat_frame_t` 为唯一输出结构**，T10 开工前删除草稿版本（D1） |
| **C-6** | **`COLOR` 页面的去留** | 现状：`NEST_UI_PAGE_COLOR` 是独立页面（`nest_ui.h:15`），承载调色板 + 亮度环，交互最重 | Draft §4.1 / Batch B：「COLOR 降级为 overlay 或删除独立世界入口」；手册 §2.1 五个世界里没有 COLOR | 目标态明确**没有 COLOR 世界**。迁移时建议保留为 overlay（因为调色板交互已成熟且用户已习惯），但需产品确认 |
| **C-7** | **`ENV` 页的温湿度归属** | 现状：`clock_temp` / `clock_humi` 画在首页（`nest_ui.c:551-554,1055-1068`），AGENTS.md 也说首页 clock-first | 手册 §4.1「明确排除」：TIME **只负责时间**，Butterfly 的数量/连接/编号一律不在此页；Draft 亦称温湿度/告警浮层是「planned extension」 | **现状违反 FROZEN 依据**。温湿度应迁到 COSMOS（身份/状态）或 NATURE，不在 TIME。整改随 T04 做 |
| **C-8** | **`nest_espnow.h` 在 `app_main.c` 中的归属** | `app_main.c:14` 仍 `#include "nest_espnow.h"` | 该头文件里除 `#include` 外**已无任何调用点**（Batch A 删光了） | 属于残留 include，T01 一并清理 |
| **C-9** | **历史文档 `docs/ARCHIVE/**` 与现状严重脱节** | `docs/ARCHIVE/engineering/architecture_analysis.md`（1668 行）等 | 现状代码已走 Batch A，页面、模块、传输链路全变了 | **不作为依据**。仅作历史对照，不建议再去维护 |

---

# 附：一页速览（给主理人汇总用）

```text
现状            ESP-IDF 6.0.2 / C / LVGL 9.2.2；22 个模块；4 页面（ENV/EFFECT/COLOR/MUSIC）
                Batch A 已落地 nest_effect + nest_radio 骨架，但树不可编译
阻塞            G01 request_status_if_ready() 无定义（4 处调用）→ 必须先修
架构违规        G03  nest_ble_central.c → nest_ui.h，NimBLE 回调直调 LVGL（3 处）
                G-A  app_main 直调 nest_ble_central_start_scan()
                G-B  nest_device_store.h include host/ble_gap.h（L1 被 HAL 污染）
产品差距        5 世界全无；page_manager / response / season / beat / pair / saver /
                audio_source / i2c 八个模块全无；设备数 3 vs 产品 9
下一步          T01(解编译) → T02(断反向依赖) → T03(真机基线) → T04(Batch B)
                → T07(Batch C) ‖ T08(Batch D) ‖ T09/T12/T13
                → ⛔H1门禁 → T10 → T11(Batch E)
硬门禁          H1 ES7210 DOUT GPIO：文档级答案 IO47(I2S0 DIN)，但固件把 IO47 当播放 DOUT，
                方向冲突待实测裁定 → 裁定前 T10/T11 一律不 Coding（见 H1_H2_结论文档）
                H2 ES7210 I2S 模式：已降级为选型决策，默认 Standard I2S 16kHz/16bit/mono，
                不再阻塞（TDM/多麦/AEC 待定，不推翻 nest_beat 十条边界）
需要拍板        设备数 3→9 / RHYTHM 排期 / MUSIC 是否只上 RMS / 开机自动播放与跳过
                / 补字库 / Nest OTA / response 补字段 / 页面口径
```
