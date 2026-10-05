# 音乐律动 / 波浪联动 · 第二阶段实现状态

> 2026-09-04 · nest 控制终端（ESP32-S3）↔ 电子蝴蝶（ESP32-C3）ESP-NOW 群控
> 对应设计文档：`docs/espnow_music_wave_design.md`（第 5 节实施顺序）

## 本次完成

设计文档第 5 节的第 2、3 步（第 1 步协议同步已于上一轮完成）：

| 步骤 | 内容 | 状态 |
| --- | --- | --- |
| 1 | 协议同步（两侧枚举 + 编解码 + 双 README） | ✅ 上一轮完成 |
| 2 | nest PCM 能量计算 + `send_music_energy` | ✅ 本次完成 |
| 3 | 蝴蝶 `render_music_frame` + `parse_command` 扩展 | ✅ 本次完成（含波浪方案 A） |
| 4 | 上板联调（延迟 / 丢帧表现） | ⬜ 待上板 |
| 5 | 波浪联动方案 A（MAC-hash 相位） | ✅ 本次完成 |

## nest 侧（`nest_player.c` / `nest_player.h`）

- 解码任务（`play_mp3` / `play_wav`）在每次 `nest_audio_write` 前对 PCM buffer 做
  **时域 RMS**（整型 `isqrt_u32`，全量程正弦 RMS 23170 → 255），量化写入 `s_music_energy`。
- 新增 `music_sync_task`（绑核 0，prio 3，每 80 ms）：
  - 播放状态切换到 PLAYING → burst 广播 `MUSIC_MODE`（0x1d），让蝴蝶切模式并驻留信道；
  - 播放中每周期单帧广播 `MUSIC_ENERGY`（0x1e，绕过 18 帧 burst，低延迟）；
  - 停止 / 暂停 → burst 广播 `DEFAULT`（0x09）退出律动。
- 新增 `nest_player_get_music_energy()` 供同步任务读取。

## 蝴蝶侧（`app_main.c`）

- `PAPILLON_BLE_CMD_MUSIC_ENERGY`：只刷新能量值 + 时间戳（`ESP_LOGD`，避免 80ms 刷屏）。
- `render_music_frame()`：能量 0–255 → 色相（0=红 → 280=紫）+ 亮度 floor 24；
  距离最后一帧 > 300 ms 自动回落到 floor（时间衰减兜底）。
- `render_wave_frame()`：亮头 + 3 段拖尾扫过翅膀，相位由 `esp_read_mac(ESP_MAC_WIFI_STA)`
  后两字节 hash 成 0..11 的稳定偏移（方案 A，零配置，群内自然错落）。
- `frame_interval_ms()` 增 `MUSIC=40ms` / `WAVE=90ms`；`reset_effect_phase()` 重置 `s_wave_frame`。

## 编译验证

| 固件 | binary | 增量 | 结果 |
| --- | --- | --- | --- |
| nest `papillon_nest.bin` | `0x32fd00`（3,341,568 B） | +896 B | 0 error / 0 代码 warning |
| 蝴蝶 `papillon_wing.bin` | `0x12ef30`（1,240,880 B） | +944 B | 0 error / 0 代码 warning |

## 去重修复（自审发现）

实现完成后自审发现一个真实 bug：蝴蝶侧 500 ms payload 去重（`papillon_espnow.c`
`is_duplicate()`）原本为 burst 重发的离散命令设计，但能量流每 80 ms 一帧，**当 RMS 在连续窗口
间恰好不变**（稳态音/静音段）时会被去重丢弃。蝴蝶侧 300 ms 衰减兜底 < 500 ms 去重窗口，会导致稳态
段翅膀每 ~500 ms 抖一次回 floor。

修复：`MUSIC_ENERGY` 帧作为 best-effort 路径，**跳过 500 ms 去重**（直接进 command_cb），
日志降到 `ESP_LOGD`。离散命令（MUSIC_MODE/WAVE 等）仍走去重。修复后蝴蝶 binary
`0x12ef10 → 0x12ef30`（+32 B），0 warning。

## 后续

- 上板联调：验证能量流延迟、丢帧时的时间衰减表现、多只蝴蝶波浪错落效果。
- 波浪方案 B（定向 `WAVE_PHASE` index/total）暂不上，留作后续需要可控排序时再实现。
