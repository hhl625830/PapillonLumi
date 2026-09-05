# 音乐律动 / 波浪联动 · 上板联调 Checklist

> 2026-09-04 · nest 控制终端（ESP32-S3）↔ 电子蝴蝶（ESP32-C3）ESP-NOW
> 设计文档：`docs/espnow_music_wave_design.md` · 实现状态：`docs/music_wave_phase2_status.md`
> 验证固件：nest `papillon_nest.bin 0x32fd00`、蝴蝶 `papillon-wing.bin 0x12ef30`

---

## 0. 前置准备

### 硬件与固件

| 项 | 要求 |
| --- | --- |
| nest | 刷 `papillon_nest.bin`（3,341,568 B），TF 卡内有 MP3/WAV |
| 蝴蝶 | 刷 `papillon-wing.bin`（1,240,880 B，含能量帧跳过去重修复） |
| 串口 | 两侧 monitor **同时**打开，分别记录 |

### 网络前提（最容易忽略的一条）

**nest 必须已关联 AP。** ESP-NOW 的发送信道 = nest 所关联 AP 的信道，蝴蝶靠
13 信道跳频去找这个信道。若 nest 未关联 AP，或 AP 信道中途变了，蝴蝶会停在
旧信道上，要等 60 s 静默超时才恢复跳频。

- [ ] nest 日志确认已 `got ip` / 已连接
- [ ] 记录 AP 当前信道（后面要与蝴蝶 park 的信道比对）

### 日志级别（关键，否则什么都看不到）

蝴蝶默认日志级别是 **WARN**（Phase 1.4 降过），而能量帧走 `ESP_LOGD`——
**默认情况下能量帧日志完全不可见**。

联调前把蝴蝶日志开到 Debug：

```sh
cd /Users/huhonglin/Documents/PapillonLumi/papillon-wing
export IDF_PATH="/Users/huhonglin/.espressif/v6.0.2/esp-idf"
export IDF_PYTHON_ENV_PATH="/Users/huhonglin/.espressif/tools/python/v6.0.2/venv"
source "${IDF_PATH}/export.sh"
idf.py -B build_v6_0_2 menuconfig
# Component config → Log output → Default log verbosity → Debug
```

> ⚠️ 12.5 fps 的 Debug 输出会占用 C3 的 UART 与 CPU 时间，**联调结束后务必调回
> WARN**，否则会影响渲染时序与性能。

---

## 1. 分层验证（自底向上，不要一上来就看灯效）

按 L1 → L6 顺序，每层 PASS 再进下一层。跳层排查会浪费大量时间。

### L1 信道对齐

- **观测**：蝴蝶 monitor 出现跳频，收到帧后 park 在信道 N 并停跳；nest monitor 确认 AP 信道 = N
- **PASS**：开始播放后 ~2 s 内蝴蝶停跳并锁定信道
- **FAIL**：一直在跳 / 停在错误信道

### L2 MUSIC_MODE 进入

- **nest 日志**：`playback started: broadcasting MUSIC_MODE`
- **蝴蝶日志**：`command 0x1d over ESP-NOW` + `command MUSIC MODE`
- **PASS**：播放开始后 ~2.5 s 内蝴蝶切到 MUSIC 模式（18）
- **FAIL**：无上述日志 → burst 未覆盖到跳频，或解码不一致

### L3 能量流

- **蝴蝶日志（Debug）**：`music energy N`，约 12.5 次/秒
- **PASS**：N 随音乐起伏（响段大、静段小）；**静音段也持续有帧**
- **FAIL**：恒为 0 / 卡在某个值不动 / 静音段断流

> 静音段持续有帧是验证「去重绕过修复」的关键判据。稳态音时能量值不变，
> 若去重未绕过就会在这里断流。

### L4 视觉响应

- **PASS**：响段变亮 + 色相偏移（0=红 → 280=紫），静段回落到 floor(24)
- **FAIL**：
  - 完全无反应 → 渲染路径 / 模式不对
  - **每 ~500 ms 抖回 floor** → 去重未绕过的典型症状（确认刷的是 `0x12ef30`）

### L5 停止与衰减

- **触发**：停止播放 → nest burst 发 `DEFAULT`(0x09)
- **PASS**：最后一帧后 ~300 ms 翅膀落到 floor，**不僵在最后一个值**
- **FAIL**：僵住不衰减 / 立刻跳变（过冲）

### L6 波浪多机

- **条件**：多只蝴蝶同时上电，nest 发 `WAVE`(0x1f)
- **PASS**：相位自然错落（MAC hash 0..11），亮头 + 3 段拖尾平滑扫过
- **FAIL**：全部同相位 / 都不动

---

## 2. Pass / Fail 判据汇总

| 指标 | 目标 | 可接受 | 判 FAIL |
| --- | --- | --- | --- |
| 能量帧率 | 12.5 fps（80 ms） | 10–14 fps | < 8 或 > 16 |
| 模式切换延迟 | < 2.5 s | < 4 s | > 6 s |
| 视觉延迟（声→光） | ~80 ms | < 150 ms | > 250 ms（明显拖拍） |
| 静音衰减 | 300 ms | 250–400 ms | 不衰减（僵住）或 < 100 ms（抖） |
| 稳态段稳定性 | 无抖动 | — | 每 ~500 ms 抖回 floor |
| 多机相位错落 | 明显错开 | 部分重合 | 完全同相位 |

---

## 3. 日志锚点（两侧分别 grep）

**nest 侧**

| 锚点 | 含义 |
| --- | --- |
| `playback started: broadcasting MUSIC_MODE` | 模式进入，burst 已发 |
| `music energy send failed` | ESP-NOW 发送失败 |
| `got ip` | 信道对齐的前提 |

**蝴蝶侧**

| 锚点 | 含义 |
| --- | --- |
| `command 0x1d over ESP-NOW` | MUSIC_MODE 收到 |
| `music energy N`（**Debug**） | 能量帧，统计 fps 与取值范围 |
| `command 0x1f over ESP-NOW` + `command WAVE (phase N)` | 波浪模式 + 本机相位 |
| `command 0x09` | DEFAULT 退出律动 |

---

## 4. 故障排查路径

### Q1 蝴蝶什么都收不到

1. nest 没关联 AP → 信道不对。查 nest 日志 `got ip`
2. 蝴蝶停在旧信道（需等 60 s 静默才恢复跳频）→ **断电重启蝴蝶最快**
3. 距离 / 干扰 → 拉近到 1–2 m 再试

### Q2 能量帧恒为 0

1. 播放没走到 `nest_audio_write`（解码失败？文件格式不支持？）
2. **先确认喇叭有声音**——有声音即 PCM 路径通，可排除音频链路
3. MP3 与 WAV 两条解码路径都埋了 RMS，理论上都覆盖；若只有一种格式有效，
   说明另一条路径的埋点未被走到

### Q3 能量卡住不动 / 静音段断流

1. **先确认刷的是修复后的固件**（蝴蝶 binary `0x12ef30`）
2. 区分「真的稳态音」与「被去重丢帧」：稳态音的值也不应完全断流，
   断流即去重仍在生效

### Q4 收到 MUSIC_MODE 但没有能量帧

1. `music_sync_task` 没跑起来（init 时创建，绑核 0）→ 查 nest 是否有该 task
2. **核 0 被 LVGL 占满导致 task 饿死** → 提高 prio 或改绑核 1

### Q5 有能量但翅膀不反应

1. 确认蝴蝶当前 mode 真的是 MUSIC(18)
2. 确认 `render_current_mode` 走到了 MUSIC 分支
3. ⚠️ 见 5.3——`MUSIC_ENERGY` 本身不改变模式

### Q6 多只蝴蝶全部同相位

MAC hash 撞了（概率低）→ 扩大参与 hash 的 MAC 字节数（当前用后 2 字节）

### Q7 单只正常，多只就卡

ESP-NOW 广播**无 ACK、不重传**，N 只 × 12.5 fps 会撞帧。这属于设计内的
「尽力而为」，接受一定丢帧率，靠 300 ms 衰减平滑——**不要当 bug 修**。

---

## 5. 已知现象（不是 bug，别误判）

### 5.1 丢帧导致轻微跳变

能量流尽力而为、无重传，偶发丢帧靠 300 ms 衰减平滑。属预期行为。

### 5.2 模式切换有 ~2 s 量级延迟

由 burst（~2 s）+ 跳频扫描（~2 s）决定的物理下限，不是软件缺陷。
真正的实时性只体现在已进入模式后的能量流（80 ms 单帧）。

### 5.3 ⚠️ `MUSIC_ENERGY` 不改变模式（设计缺口，待你决策）

`app_main.c` 第 905–912 行：

```c
case PAPILLON_BLE_CMD_MUSIC_ENERGY:
    s_music_energy = command->energy;
    s_music_energy_rx_us = esp_timer_get_time();
    ESP_LOGD(TAG, "music energy %u", (unsigned)s_music_energy);
    break;
```

只刷新能量值，**不调用 `set_mode()`**。后果：

> 若 `MUSIC_MODE` 的 burst 整体丢失，蝴蝶不会进入 MUSIC 模式，后续源源不断的
> 能量帧会被**静默忽略**，直到下一次播放/停止循环才可能恢复。

**可选修复**：让 `MUSIC_ENERGY` 在检测到当前非 MUSIC 模式时自动切入。
但这会改变「用户主动切走模式」时的行为（听着歌手动切到别的模式会被强行拉回），
有得有失，**需要你确认取舍**后再动代码。

折中方案：`MUSIC_ENERGY` 只在当前模式为 **DEFAULT（呼吸灯）** 时自动切入
MUSIC，用户主动选的其它模式（彩虹/补色/日出日落等）不被劫持。

---

## 6. 联调后收尾

- [ ] 蝴蝶日志级别从 Debug **调回 WARN**（12.5 fps Debug 输出影响 C3 时序）
- [ ] 实测的帧率 / 延迟 / 丢帧率回填到本文档第 2 节判据表
- [ ] 若验证了 5.3 的自愈方案，更新 `docs/espnow_music_wave_design.md`
