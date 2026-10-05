# T02-P0 · effect 序列化下沉到 L1 — 决策记录

- **日期**：2026-10-05
- **执行**：software-engineer
- **依据**：`docs/PLAN/ARCH_V3.0_架构与任务分解_2026-10-05.md` §5 T02 的 **T02-P0（前置子项）**；架构师 2026-10-05 裁定「采纳工程师提出的替代方案：把 effect 的序列化下沉为 L1 纯函数」
- **依赖**：T01（`nest_butterfly_effect_t`、`nest_radio_send_effect()`）
- **状态**：已实现、已宿主单测、已构建。**未 commit**

---

## 1. 决策与理由

| # | 决策 | 理由 |
|---|---|---|
| D1 | 新增 L1 纯函数 `size_t nest_butterfly_effect_encode(const nest_butterfly_effect_t *, uint8_t *out, size_t cap)`，放 `main/nest_papillon_protocol.h/.c` | 线格式可在 host 上单测，不必挂硬件；L0 表面不再随语义增长；`nest_effect → nest_radio → L0` 三段边界可断言 |
| D2 | 编码失败（`effect==NULL` / `payload_len > 8` / `command_id` 越界 / `cap` 不足）**统一返回 0** | 与既有 `nest_papillon_encode_*` 系列一致；调用方只需一个失败分支。且**绝不部分写入**——`cap` 不足时输出缓冲区保持原样（已断言） |
| D3 | `command_id` 先转 `int` 再做 `0..0xff` 范围判断 | 直接比较枚举常量会被编译器按枚举取值范围折叠，`-Wtype-limits`（`-Wextra` 启用）在 `-Werror` 下会炸 |
| D4 | `nest_radio_send_effect()` 不再自己拼帧，改为调用 L1 编码 | L2 只负责选路与去抖，不知道任何命令语义 |
| D5 | `nest_effect` 的五个遗留 helper 全部改走 `nest_radio_send_effect()`，**保留原有双路径语义** | 旧 `nest_radio_send_current_*()` 的语义是「BLE 单播为准 + ESP-NOW 尽力镜像」，直接换成 SOLO 会丢掉镜像。故新增 `send_current_with_group_mirror()`：SOLO 决定返回值，SWARM 仅日志 |
| D6 | `nest_effect_apply_music_active/energy` 映射为 **SWARM** | 它们原走 `nest_radio_broadcast_*()`（纯 ESP-NOW 组播），SWARM 保持同一路由 |
| D7 | 注释里**不写** `nest_radio_send_current_*` 等命令级符号名 | 验收命令是裸 `grep`，命中注释会假红；改写为「command-level radio entries」并说明行为 |

## 2. 分工（钉死后的形态）

```text
L3 世界       : 只填 butterfly_response_t（语义）
L2 nest_effect: 语义 → nest_butterfly_effect_t + 权重缩放 + 节流
L1 encode     : nest_butterfly_effect_t → uint8_t[]（纯函数，host 可测）
L2 nest_radio : 按 group_mode 选路（BLE 单播 / ESP-NOW 广播）+ 去抖
L0 传输       : 只收 const uint8_t * / size_t，不知道任何命令语义
```

## 3. 修改文件

| 文件 | 改动 |
|---|---|
| `main/nest_papillon_protocol.h` | effect 结构体后新增 `nest_butterfly_effect_encode()` 声明 + 线格式契约（out[0]=命令 id，out[1..]=payload） |
| `main/nest_papillon_protocol.c` | 实现该纯函数（唯一写入点） |
| `main/nest_radio.c` | `nest_radio_send_effect()` 删除内联拼帧，改调 L1 编码；编码返回 0 → `ESP_ERR_INVALID_ARG` |
| `main/nest_effect.c` | 新增 `make_brightness_effect()`、`send_current_with_group_mirror()`；`apply_simple/brightness/color` 改走 effect 文档 + 镜像；`apply_music_active/energy` 改走 SWARM |
| `scripts/test_nest_effect_encode.c` | **新增**，32 checks |

**未动**：L0 两个字节级入口 `nest_ble_central_send_current_command()`、`nest_espnow_send_command()`（按裁定冻结，不再新增第三类）。待废弃的命令级 L0 入口（`nest_espnow_send_simple/brightness/color/music_energy`、`nest_ble_central_set_current_*` 等）**仍在** `nest_radio.c` 的旧 wrapper 里被调用——本次只让 `nest_effect` 不再直呼它们，wrapper 本身的删除留到 `nest_effect` 全面切走之后。

## 4. 验证

### 4.1 T02-P0 验收命令（原文照抄）

```bash
grep -n 'nest_radio_broadcast_music_energy\|nest_radio_send_current_' main/nest_effect.c
# → 无输出（已确认）
```

### 4.2 宿主单测

| 测试 | checks | failures |
|---|---|---|
| `scripts/test_nest_effect_encode.c`（新增） | 32 | 0 |
| `scripts/test_nest_radio.c` | 20 | 0 |
| `scripts/test_nest_effect_weight.c` | 20 | 0 |

其余回归全绿：pair 72/0、layout 79/0、transition 36/0、beat 63/0、beat_synth 68/0、protocol PASS(0)。

`test_nest_effect_encode` 覆盖：命令-only 文档长度 1；`SET_COLOR` 4 字节布局 `05 11 22 33`；`MUSIC_ENERGY` 2 字节且**第 3 字节不存在**（V-34 佐证）；8 字节满宽 payload；`cap == needed` 接受 / `cap == needed-1` 拒绝；`cap` 不足时输出缓冲区**逐字节未被改写**；NULL、`payload_len=9`、命令 id `0x1ff` / `-1` 全部返回 0；与既有 `nest_papillon_encode_color_command()` / `encode_music_energy()` 逐字节一致（证明下沉未改变线格式）。

### 4.3 分层自检（`AGENTS.md` §4）

`LAYER CHECK OK (R1/R2 clean)`。

### 4.4 桩不外泄（`AGENTS.md` §8.3.1）

`grep -rn "host_stubs" main/ main/CMakeLists.txt CMakeLists.txt` → 无输出。

## 5. 待办 / 需拍板

1. **旧 wrapper 的拆除时机**：`nest_radio_send_current_simple/brightness/color`、`nest_radio_broadcast_simple/music_energy` 目前只剩 `nest_effect` 的遗留 helper 会经过（已改为 effect 文档路径），即 wrapper 已**无调用方**。是否现在就删？删掉可让「L0 表面冻结」名副其实，但会让 `app_main.c:200/214/230` 的色盘/亮度入口少一层降级（它们目前依赖 `nest_effect_apply_*`）。建议与 T02 的 `nest_ui` 改造一起做。
2. **`nest_effect_apply_*` 这批遗留 helper 本身是否保留**：它们绕过了 T5 响应权重（不走 `nest_effect_apply_response()`）。按 V-17 的交叉淡化口径，长期应全部并入 response 路径。建议列入 T02 主体。
3. **`send_current_with_group_mirror()` 的 SWARM 命名**：SWARM 在语义上是「≥3 只」，这里只表示「走 ESP-NOW 组播」。若 `butterfly_group_mode_t` 后续要用于真语义判断，这里会有歧义——建议 T02 明确「radio 侧只用 SOLO/非 SOLO 二值选路」。
