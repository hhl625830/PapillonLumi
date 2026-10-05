# T01 契约冻结（Batch 0）+ P4-a 音频不可用态 — 决策记录

- **日期**：2026-10-05
- **执行**：software-engineer
- **依据**：`docs/PLAN/ARCH_V3.0_架构与任务分解_2026-10-05.md` §3.2–§3.8、§5 任务卡 V-01~V-09、§5 末 P4-a、§7、附录 A
- **产品真源**：`docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md` §2.1 / §7.11 / §8.5.2 / §8.6 / §9.2 / §12.5 / §15 / §16
- **工程宪法**：`AGENTS.md` §1–§12（2026-10-05 架构师重写版）
- **状态**：已实现、已宿主单测、已构建出固件。**未 commit**，改动留在工作区

---

## 1. 决策与理由

| # | 决策 | 理由 |
|---|---|---|
| D1 | `transition_context_t` 由旧四字段（`from/to/interrupted/reversed`）改为架构 §3.2 的 **T1 七字段** | `interrupted` 无法表达 DRAGGING/SETTLING/COMMITTED/CANCELLED 五态；`reversed` 可由 `direction` 与 `progress_permille` 符号关系导出，冗余字段会让 T02 的动画逻辑出现两套真相 |
| D2 | `velocity_px_s` 用 **`int32_t`**（原实现 `int16_t`） | 慢速大位移手势在 int16 下溢出；`app_main.c` 的 `swipe_velocity_px_s()` 同步改为 `int32_t` 并去掉截断 |
| D3 | `nest_effect` 对 TIME / COSMOS **返回 `ESP_ERR_NOT_SUPPORTED`**，不猜测效果语义 | 手册未定义这两页的 Butterfly 表现；猜一个等于往协议里写未确认字段（违反 `AGENTS.md` §2 第 2.3 条） |
| D4 | RHYTHM **只下发 `MUSIC_ENERGY` 单字节 activity**，不含 BPM / phase / 段落 / 记忆字段 | 手册 §8.6 未冻结这些字段；架构明令「禁止虚构」 |
| D5 | `nest_radio_send_effect()` 按 `group_mode` 选路：SOLO→BLE unicast、DUET/SWARM→ESP-NOW；通道未就绪返回 `ESP_ERR_INVALID_STATE` 且**不吞状态迁移** | 解决 C12（单蝶 BLE 场景收不到 energy）；让上层能区分「没发」与「发了但失败」 |
| D6 | 连续 `MUSIC_ENERGY` 走**单帧直发**（`continuous=true`），离散命令仍走 18×110 ms burst | 若 energy 走 burst 会产生约 2 s 延迟，RHYTHM 视觉与音乐脱节 |
| D7 | 把 `nest_ble_central` 的 `static write_current_command()` 提升为公开 `nest_ble_central_send_current_command()`；`nest_espnow` 新增 `nest_espnow_send_command(cmd, len, continuous)` | 让 L2 `nest_radio` 能统一序列化 `nest_butterfly_effect_t`，同时世界层/效果层仍不触碰 `ble_gatt*` / `esp_now_send`（R1）。副作用：`esp_now_send` 从 1 个调用点变为 2 个（`nest_espnow.c:69` burst、`nest_espnow.c:150` 单帧），**均在 L0 传输所有者文件内** |
| D8 | 响应权重写入时钳位 `bounded = min(permille, 1000 - others)` | 保证任一时刻各 source 权重和 ≤1000（T5 交叉淡化不变量） |
| D9 | P4-a：`nest_player_init()` 与 `nest_audio_source_init()` **解耦**——音频 HAL 失败时仲裁器不 ready，但 SD 扫描照常 | 使 `nest_audio_source_is_available(SD)==false` 成为唯一事实源，MUSIC 同时能显示真实曲目数（手册 §7.11 要求「真实曲目数 + 禁用播放控制 + 不显示假进度」） |
| D10 | **不改动 `nest_ui.c`** | MUSIC 页控件与文案归属 `nest_music.c`；`nest_ui.c:1790-1797` 仅转发控制事件，降级拦截在 `nest_music.c` 内完成即可 |
| D11 | **不动任何 GPIO 配置** | 红线（IO8 / IO19-20 / IO26-32 / IO33-37），且 `nest_audio.c` / `nest_mic*` / `nest_imu*` 属 Batch 1/2 地盘 |

---

## 2. 修改 / 新增文件

### 新增
- `main/nest_pair.h` / `main/nest_pair.c` — L1 DOMAIN 槽位 01–09 与配对状态机
- `main/nest_rhythm_layout.h` / `main/nest_rhythm_layout.c` — L1 DOMAIN 九白蝶栖息位纯算法 + `nest_rhythm_layout_selfcheck()`
- `scripts/test_nest_pair.c` / `scripts/test_nest_rhythm_layout.c` / `scripts/test_nest_transition.c`（任务卡要求）
- `scripts/test_nest_effect_weight.c` / `scripts/test_nest_radio.c`（额外，为 V-02/V-03/V-07 提供可执行断言）
- `scripts/host_stubs/{esp_err,esp_log,esp_timer}.h` — host 编译 L2 单元的最小 ESP-IDF 桩（**不在 `main/` 下，不参与固件构建**）

### 修改
`main/nest_page_state.h`（M01 七字段）、`main/nest_page_manager.c/.h`、`main/nest_papillon_protocol.h`（M07 `nest_butterfly_effect_t`）、`main/nest_effect.h/.c`（M05 权重 + 选路）、`main/nest_radio.h/.c`（M06 `nest_radio_send_effect`）、`main/nest_ble_central.h/.c`、`main/nest_espnow.h/.c`、`main/nest_device_store.h`、`main/Kconfig.projbuild`（M16）、`main/CMakeLists.txt`（M17）、`main/nest_audio_source.h/.c`（§3.7）、`main/app_main.c`、`main/nest_music.c`、`sdkconfig`（`MAX_DEVICES` 3→9，见 §5）

### 未改动（明确声明）
`main/nest_ui.c`、`main/nest_response.h`、`main/nest_beat.h`、`main/nest_beat_synth.*`、所有 GPIO 配置、`main/nest_audio.c` / `main/nest_i2c.c` / `main/nest_mic_probe.c`（这三个在工作区显示为 `M`，但 mtime 为 2026-10-04 / 10-03，属本轮之前既有的改动）

---

## 3. 验证方式与结果

### 3.1 宿主单测（`cc -std=c11 -Wall -Wextra -Werror -O2`，零警告）

| 测试 | checks | failures |
|---|---|---|
| `scripts/test_nest_pair.c` | 72 | 0 |
| `scripts/test_nest_rhythm_layout.c` | 79 | 0 |
| `scripts/test_nest_transition.c` | 36 | 0 |
| `scripts/test_nest_effect_weight.c`（额外） | 20 | 0 |
| `scripts/test_nest_radio.c`（额外） | 20 | 0 |

回归：`test_nest_beat.c` 63/0、`test_nest_beat_synth.c` 68/0（需补链 `main/nest_beat.c`）、`test_nest_papillon_protocol.c` PASS(0)。

关键实测值：RHYTHM 九坐标最小两两间距 **77.175 px**（≥32）、最远角 **164.997 px**（≤168）、`selfcheck()==true`；`transition_context_t` `sizeof==28`，offset `0/4/8/12/16/20/24`；`velocity=-72000` 不被 int16 截断。

### 3.2 构建（`bash scripts/build_v6_0_2.sh`，按 `AGENTS.md` §8.2 三项必查）

```text
[1601/1601] Project build complete
build/papillon_nest.bin  = 0x34baf0 = 3,455,728 字节（esptool image-info 复核一致）
build/bootloader/bootloader.bin = 0x5260 = 21,088 字节
app 分区余量 0xbb4510（78% free）
xtensa-esp32s3-elf-size: text 1,346,052 / data 2,124,034 / bss 4,810,547
```

9 槽生效硬证据：`build/config/sdkconfig.h:408` = 9；`build/papillon_nest.map:55271` `.bss.s_devices` = `0x3a8`（936 B = 9 × 104 B/槽）。

### 3.3 分层自检（`AGENTS.md` §4 三条 grep）

三条命令**逐字执行，输出为空** → `LAYER CHECK OK (R1/R2 clean)`，退出码 0。

### 3.4 V-01 ~ V-09

全部达到。V-05 在修复 `sdkconfig` 漂移后才实质达成（见 §5-1）；V-08 按架构师 2026-10-05 的「V-08 修订（层约束）」口径达成（`nest_wifi_prov.c` 已被列为合法 L0 传输所有者）。

### 3.5 其余红线自查

- 主任务栈 `CONFIG_ESP_MAIN_TASK_STACK_SIZE = 3584`（`sdkconfig:2105/3745`）未改动，本轮未新增 KB 级局部数组。
- 未新增 `portMAX_DELAY`；`nest_audio_source.c:108` 的存量 `portMAX_DELAY` 按要求**未顺手修改**。
- 所有新增 `esp_err_t` 均已检查；新增日志均为 `ESP_LOGx(TAG,...)`，TAG = 模块名。
- 未在 LVGL 锁内新增硬件副作用。

---

## 4. 待办 / 遗留（需 team-lead 或架构师拍板）

1. **sdkconfig 防漂移**：`sdkconfig:916` 已由 3 改为 9；建议把 `CONFIG_PAPILLON_NEST_MAX_DEVICES=9` 写进 `sdkconfig.defaults`，否则持有旧 `sdkconfig` 的人会复现 `redefined` 告警并按 3 槽编译。
2. **`main/nest_papillon_protocol.c` 未改动**：`nest_butterfly_effect_t` 是纯数据类型，序列化落在 `nest_radio.c:88`，`.c` 无新函数可实现。若要在 T02 收口为构造器，请在任务卡写明。
3. **`MUSIC_ENERGY` 日志级别**：连续流走 `ESP_LOGD`（防 80 ms 刷屏），离散命令走 `ESP_LOGI`。是否统一为 INFO 请拍板。
4. **新测试文件的验收登记**：`scripts/test_nest_effect_weight.c` 与 `scripts/test_nest_radio.c` 尚未写进 `ARCH_V3.0` §5 的验收项表（V-02/V-03/V-07 目前只有文字描述、无对应测试文件条目）。按 `AGENTS.md` §8.3 需登记——建议由架构师补进文档。
5. **C19 / C20 / C21**（架构师登记）：本轮未新增 L3→L0 / L4→L0 直连；`app_main.c:667,740` 与 `nest_wifi_ui.c:1010,1027` 保持原样。
6. **T02 接手提示**：`nest_page_manager` 目前只「记录」七字段快照且保留世界环绕（V-14/N5 冲突未解，属 T02）；`nest_effect_set_response_weight()` 暂无生产调用方，T02 的交叉淡化是首个真实消费者。做 `nest_saver`（V-21）时**不得**轮询 `nest_wifi_prov`，只依赖 L2 的 `nest_prov_is_active()` 意图接口（T06 落地前允许返回 `false` 的桩并留 `TODO(T06)`）。
