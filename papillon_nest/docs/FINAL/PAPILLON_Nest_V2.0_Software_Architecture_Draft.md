# PAPILLON Nest V2.0 Software Architecture Draft

> 状态：ARCHITECTURE DRAFT  
> 来源：`PAPILLON_Nest_V2.0_产品开发手册_定版_v2.md`  
> 目标：进入 Coding 前冻结模块边界、数据流、Butterfly Response Contract 与可复用组件策略。

---

# 1. 架构核心

PAPILLON Nest 的软件架构必须保护产品核心：

```text
World
  ↓
Butterfly Response Parameters
  ↓
nest_effect
  ↓
nest_radio
  ↓
Butterfly Firmware
```

UI / World 层只表达产品语义，不直接发送 RGB、亮度、BLE 或 ESP-NOW 命令。

---

# 2. 当前代码现状

当前项目已有：

- `nest_ui`：页面、触摸命中、旧 COLOR / EFFECT / MUSIC 页面入口。
- `nest_music`：当前播放器 UI。
- `nest_player`：SD 音乐播放、MP3/WAV 解码、播放状态、RMS energy。
- `nest_audio`：I2S TX → ES8311 → Speaker。
- `nest_ble_central`：当前单蝶 BLE command / status。
- `nest_espnow`：ESP-NOW group broadcast。
- `nest_device_store`：BLE 设备状态。
- `nest_papillon_protocol`：当前 BLE / ESP-NOW 共用命令编码。

当前主要架构偏差：

- `app_main` 仍直接调用 `nest_ble_central` / `nest_espnow` 发送 effect、color、brightness。
- `nest_player` 内部直接广播 MUSIC_MODE 与 music energy。
- `nest_ui_page_t` 仍是旧页面：`ENV / EFFECT / COLOR / MUSIC`，未对齐 `TIME / COSMOS / NATURE / MUSIC / RHYTHM`。
- `CONFIG_PAPILLON_NEST_MAX_DEVICES` 默认仍为 3，产品目标为最多 9 只。

这些是迁移对象，不在架构阶段直接重写。

---

# 3. 目标分层

```text
L4 APP
  app_main
  nest_page_manager
  system orchestration

L3 UI / WORLD
  nest_world_time
  nest_world_cosmos
  nest_world_nature
  nest_music
  nest_world_rhythm
  nest_overlay_color

L2 SERVICE
  nest_effect
  nest_radio
  nest_audio_source
  nest_beat
  nest_season
  nest_pair
  nest_saver

L1 DOMAIN
  page state
  butterfly response state
  device state
  audio source state
  beat state
  season state
  transition state

L0 HAL
  nest_lcd
  nest_touch
  nest_audio
  nest_sd
  nest_rtc
  nest_i2c
  nest_wifi
  nest_ble_central
  nest_espnow
```

依赖方向只允许：

```text
UI / WORLD
  ↓
SERVICE
  ↓
DOMAIN
  ↓
HAL
```

禁止：

```text
BLE / ESP-NOW callback
  ↓
LVGL
```

---

# 4. 新增 / 调整模块

## 4.1 `nest_page_manager`

职责：

- 统一页面枚举。
- 统一世界切换。
- 管理页面进入 / 退出。
- 管理页面转场上下文。
- 协调 MUSIC / RHYTHM 音源切换。

目标页面：

```c
typedef enum {
    NEST_PAGE_TIME = 0,
    NEST_PAGE_COSMOS,
    NEST_PAGE_NATURE,
    NEST_PAGE_MUSIC,
    NEST_PAGE_RHYTHM,
} nest_page_t;
```

## 4.2 `nest_effect`

职责：

- 接收语义化 Butterfly Response。
- 将 World response 转成当前协议可表达的命令。
- 负责单蝶 / 多蝶降级策略。
- 负责连续响应节流、过渡与去抖。
- 不直接持有 UI 对象。

第一版 API 草案：

```c
esp_err_t nest_effect_init(void);
esp_err_t nest_effect_apply_response(const butterfly_response_t *response);
esp_err_t nest_effect_apply_music_energy(uint8_t energy);
esp_err_t nest_effect_stop_world(nest_page_t page);
```

## 4.3 `nest_radio`

职责：

- 统一 BLE 单蝶与 ESP-NOW 多蝶发送入口。
- 不理解 NATURE / MUSIC / RHYTHM 产品语义。
- 不做 LED 效果算法。

第一版 API 草案：

```c
esp_err_t nest_radio_init(void);
bool nest_radio_group_ready(void);
esp_err_t nest_radio_send_packet(const uint8_t *data, size_t len);
esp_err_t nest_radio_send_current_packet(const uint8_t *data, size_t len);
esp_err_t nest_radio_broadcast_packet(const uint8_t *data, size_t len);
```

短期可以先包一层现有：

```text
nest_ble_central_send_current_*
nest_espnow_send_*
```

不立即重写底层传输。

## 4.4 `nest_audio_source`

职责：

- 管理 `AUDIO_SD` 与 `AUDIO_MIC` 互斥。
- 给 MUSIC / RHYTHM 提供统一音源状态。
- 确保 SD 与 MIC 永不同时 active。

第一版状态：

```c
typedef enum {
    NEST_AUDIO_SOURCE_NONE = 0,
    NEST_AUDIO_SOURCE_SD,
    NEST_AUDIO_SOURCE_MIC,
} nest_audio_source_t;
```

## 4.5 `nest_world_nature`

职责：

- 读取 `nest_season` 的连续自然状态。
- 生成 Nature Field / Microseason Event。
- 输出 `butterfly_response_t`。

不负责：

- 直接下发 LED。
- 直接操作 BLE / ESP-NOW。
- 节气列表 UI。

## 4.6 `nest_music`

职责调整：

- 保留 SD 播放控制。
- 增加 Song Profile / Sound Field 状态。
- 输出 Butterfly Listening State。

不负责：

- 外界声音监听。
- 直接 ESP-NOW broadcast。
- 长期显示频谱 Dashboard。

## 4.7 `nest_world_rhythm`

职责：

- MIC 输入后的 Rhythm UI。
- Beat 状态呈现。
- Butterfly 数量 / 编号 / 加入流程。
- 生成共同律动 response。

前置硬件条件：

- ES7210 DOUT GPIO 确认。
- ES7210 I2S 模式确认。

---

# 5. Butterfly Response Contract

## 5.1 统一结构草案

```c
typedef enum {
    BUTTERFLY_RESPONSE_SOURCE_TIME = 0,
    BUTTERFLY_RESPONSE_SOURCE_COSMOS,
    BUTTERFLY_RESPONSE_SOURCE_NATURE,
    BUTTERFLY_RESPONSE_SOURCE_MUSIC,
    BUTTERFLY_RESPONSE_SOURCE_RHYTHM,
} butterfly_response_source_t;

typedef enum {
    BUTTERFLY_GROUP_MODE_SOLO = 0,
    BUTTERFLY_GROUP_MODE_DUET,
    BUTTERFLY_GROUP_MODE_SWARM,
} butterfly_group_mode_t;

typedef struct {
    butterfly_response_source_t source;
    butterfly_group_mode_t group_mode;
    uint16_t duration_ms;
    uint16_t transition_ms;
    uint16_t breath_period_ms;
    uint8_t breath_amplitude;
    uint8_t wing_spread;
    uint8_t body_core;
    uint8_t edge_light;
    uint8_t color_temperature;
    uint8_t clarity;
    uint8_t density;
    uint8_t activity;
    uint8_t stillness;
    int8_t flow_direction;
    uint8_t group_sync;
} butterfly_response_t;
```

字段范围默认 `0..255`，除：

- `duration_ms`
- `transition_ms`
- `breath_period_ms`
- `flow_direction`，范围 `-127..127`

## 5.2 页面到 Response 的来源

```text
TIME
  → slow life breath

COSMOS
  → identity / presence / relationship

NATURE
  → season / microseason / continuous nature state

MUSIC
  → song profile / sound field / listening state

RHYTHM
  → mic input / beat / group rhythm
```

---

# 6. MUSIC 架构流

当前可用基础：

- `nest_player_get_music_energy()` 已有 RMS energy。
- `nest_espnow_send_music_energy()` 已有连续 energy broadcast。
- `nest_player` 已有播放状态与曲目状态。

短期架构：

```text
nest_player
  ↓
music energy / player state
  ↓
nest_music_profile
  ↓
nest_music sound field
  ↓
butterfly_response_t
  ↓
nest_effect
```

第一版不引入大型音频库。

后续如果需要频段 / FFT / beat，可考虑官方 `esp-dsp`，但必须等 MUSIC / RHYTHM 映射冻结后再加入。

---

# 7. RHYTHM 架构流

RHYTHM 必须等 MIC 链路确认后进入 Coding。

目标流：

```text
ES7210
  ↓
I2S RX
  ↓
nest_audio
  ↓
nest_audio_source
  ↓
nest_beat
  ↓
nest_world_rhythm
  ↓
butterfly_response_t
  ↓
nest_effect
```

Beat Engine 输出草案：

```c
typedef struct {
    uint8_t energy;
    uint8_t onset;
    uint8_t bpm_confidence;
    uint16_t bpm_x10;
    uint16_t phase_ms;
} nest_beat_state_t;
```

---

# 8. NATURE 架构流

目标流：

```text
RTC / Time
  ↓
nest_season
  ↓
continuous nature state
  ↓
nest_world_nature
  ↓
butterfly_response_t
  ↓
nest_effect
```

`nest_season` 第一版应是纯数据 / 算法模块，不依赖 UI。

---

# 9. 可复用组件策略

## 9.1 直接保留

- ESP-IDF FreeRTOS task / queue / timer。
- ESP-IDF `esp_event` 已在 Wi-Fi / Time 使用，可继续用于系统事件，但不强制所有内部状态都上事件总线。
- 当前 `libhelix_mp3` 播放路径。
- 当前 ES8311 播放路径，短期不替换。

## 9.2 可参考，不直接引入

- Espressif `esp-adf`：适合复杂音频 pipeline，但当前项目已有轻量 SD 播放路径；整套引入会增加复杂度。
- WLED / LedFx：适合作为 effect engine 分层参考，但不是本项目 C / ESP-IDF 架构的直接依赖。

## 9.3 后续可选

- `esp-dsp`：当 MUSIC / RHYTHM 需要 FFT、频段能量、滤波或更稳定 beat 检测时再引入。
- Espressif `led_strip`：适合 Butterfly 固件侧直接驱动 24 LED；Nest 侧只下发 response / command，不直接驱动 LED。
- `esp_codec_dev`：如果后续重构 codec 初始化，可替代当前手写 ES8311 sequence；短期不改。

## 9.4 当前不建议安装

- 不建议现在引入 `esp-adf`。
- 不建议把 WLED / LedFx 移植进 Nest。
- 不建议为 MUSIC 第一版引入重型音频分析库。

---

# 10. Coding 批次建议

## Batch A — 架构门面

- 新建 `nest_radio`，包住现有 BLE / ESP-NOW 发送。
- 新建 `nest_effect`，先支持旧 simple/color/brightness/music energy。
- `app_main` 不再直接调用 BLE / ESP-NOW 发送灯效。

执行记录：

```text
状态：已完成代码落地，待非沙箱环境 build 复核
```

已新增：

- `main/nest_radio.h`
- `main/nest_radio.c`
- `main/nest_effect.h`
- `main/nest_effect.c`

已接入：

- `main/CMakeLists.txt`
- `main/app_main.c`
- `main/nest_player.c`

当前链路：

```text
app_main / nest_player
  ↓
nest_effect
  ↓
nest_radio
  ↓
BLE / ESP-NOW
```

当前行为保持：

- 旧 simple effect 仍通过当前 BLE 设备 + ESP-NOW 群发。
- brightness 仍通过当前 BLE 设备 + ESP-NOW 群发。
- color 仍通过当前 BLE 设备 + ESP-NOW 群发。
- MUSIC_MODE / DEFAULT 仍由播放状态触发。
- music energy 仍复用 `nest_player_get_music_energy()` 的 RMS energy。

本批次没有做：

- 没有引入 `butterfly_response_t`。
- 没有新增音乐分析算法。
- 没有改 BLE / ESP-NOW 底层协议。
- 没有改 UI 页面结构。
- 没有引入新依赖。

## Batch B — 页面枚举迁移

- 新建 `nest_page_manager`。
- 将旧 `ENV / EFFECT / COLOR / MUSIC` 页面枚举迁移到 `TIME / COSMOS / NATURE / MUSIC / RHYTHM`。
- COLOR 降级为 overlay 或删除独立世界入口。

## Batch C — MUSIC Response

- 保留 SD 播放。
- 将 `nest_player` 的 music sync 迁出到 `nest_effect` 或 `nest_music_profile`。
- 建立 MUSIC 的 `butterfly_response_t` 输出。

## Batch D — NATURE Skeleton

- 新建 `nest_season`。
- 新建 `nest_world_nature`。
- 接入连续自然状态与基础 response。

## Batch E — RHYTHM Hardware Gate

- 确认 ES7210 GPIO / I2S mode。
- 新建 `nest_audio_source`。
- 新建 `nest_beat` 骨架。

---

# 11. 当前不做

- 不重写 BLE central。
- 不重写 ESP-NOW 底层。
- 不引入 ESP-ADF。
- 不把 MUSIC 做成频谱页面。
- 不把 NATURE 做成节气列表。
- 不让 World 直接发送 RGB / brightness / command。

---

# 12. 进入 Coding 前必须冻结

1. `butterfly_response_t` 字段是否足够。
2. `nest_effect` 是否只做效果转换，不做传输。
3. `nest_radio` 是否只做传输，不理解产品语义。
4. MUSIC 第一版是否只使用 RMS energy，暂不引入 FFT。
5. RHYTHM 是否必须等 ES7210 硬件核验后再写。
6. 设备数量是否从 3 提升到 9，以及内存 / UI 降级策略。

---

# 13. 当前验证状态

## 13.1 已检查

- `app_main` 的 effect / color / brightness 发送已改走 `nest_effect`。
- `nest_player` 的 MUSIC_MODE / DEFAULT / music energy 发送已改走 `nest_effect`。
- `nest_radio` 是当前唯一直接包住 `nest_ble_central` 与 `nest_espnow` 发送 API 的新增门面。
- `nest_effect` 不持有 LVGL 对象，不直接依赖 UI。

## 13.2 Build 状态

已尝试运行：

```text
scripts/build_v6_0_2.sh
```

结果：

```text
未进入真实编译。
失败点在 ESP-IDF component manager 调用 psutil 读取系统进程列表时被沙箱拦截。
错误类型：PermissionError: Operation not permitted
```

因此当前状态为：

```text
代码已完成 Batch A 结构改造。
Build 需要在非沙箱本机终端复跑。
```

复跑命令：

```text
scripts/build_v6_0_2.sh
```
