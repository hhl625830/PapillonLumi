# T42 · IMU 倾斜把玩：无 wing 连接时，终端的倾斜方向驱动彩蝶与节气粒子

日期：2026-10-17
状态：**已实现 + 已构建 + 已宿主测试 + 已烧录**；板上实测待用户
前置：T36（IMU 姿态语境）、T41（RHYTHM 中央彩蝶尺寸耦合）
门禁：**H2 仍开**（见 §5，符号方向未上板核对）

---

## 1. 触发

用户原话（2026-10-17）：

> 「比如 是不是可以加下 当没有蝴蝶连接时 我往哪边动 彩蝶也往哪边飞 不是很有意思吗」
> 「还有 节气里的粒子 运动 也可以和 imu 互动」

两条诉求合起来是同一件事：**没有蝴蝶外设连接时，板载 IMU 本身就是玩法**。
倾斜方向要变成可见的位移 —— RHYTHM 的中央彩蝶往同方向漂，NATURE 的节气粒子往同方向沉。

这不是「IMU 拿起唤醒」（FROZEN §4.1 那条偏离记在 T36/T40），是**连续的模拟量把玩**：
不是一次事件，是手指一直托着板子慢慢转，画面跟着走。

---

## 2. 现状：方向这一半从来没被导出

`nest_motion`（L2）已经把姿态算得很完整，但它只往外给**标量**：

| 已有输出 | 语义 |
|---|---|
| `nest_motion_posture()` | REST / ASTIR 两态 |
| `nest_motion_intensity()` | 0–255 动静强度 |
| `nest_motion_take_onset/settle()` | 两个 one-shot 边沿 |

内部 `tilt_permille()`（`main/nest_motion.c:110`）算的是
`1 - dot(当前重力单位向量, 基线单位向量)` —— **只有"偏了多远"，没有"偏去哪边"**。

对「拿起/轻倾」的事件语义来说这够了；对「往哪边动就往哪边飞」不够。
所以 T42 的第一件事是**把方向这一半补出来**，而不是另起一套 IMU 解析。

---

## 3. 设计决策

### 3.1 方向从 L2 出，不绕过 L2

`nest_motion` 新增 `nest_motion_tilt()`，输出 `x/y` 两个千分数分量
（`nest_motion_tilt_t`，`main/nest_motion.h:80-89`）。

刻意**不**在 `app_main` 里直接拿 `raw.acc_x` 自己算：
- 那样会绕过基线自适应，桌面的沉降漂移会被当成"一直倾斜着"；
- 而且 L2 是纯 C 无 SDK 依赖，能在宿主上跑断言 —— 直接算就只能在板上调。

分量定义 = 当前重力单位向量 − 基线单位向量，各自归一到 1000 再相减
（`update_tilt_direction()`，`main/nest_motion.c:151-192`），与标量版
**共用同一条基线、同一个采样**，所以两者永远不会互相矛盾。

调用点放在状态机之前（`main/nest_motion.c:217`）：REST 分支会更新基线，
晚一步算就吃到新基线了。

### 3.2 门控在 L4，不在世界里

「有没有蝴蝶外设连接」由 `nest_device_store_connection_count() == 0` 判定
（`main/app_main.c:1164`）。判定放在 app 而不是两个世界内部，因为：
- `nest_device_store` 是 L1，世界（L3）去查它是合法的，但**世界不该自己决定自己什么时候可被玩**；
- 更重要的是有物理蝶时必须**显式清零**（`app_main.c:1170-1171`）——
  那时主角是外面那只蝶，板子的姿态不该抢戏。忘了清零，连上蝶之后彩蝶会一直歪着。

### 3.3 偏移加在渲染层，不加进 L1 飞行模型

这是本轮最关键的一个取舍。

候选 A：把倾斜喂进 `nest_rhythm_flight`（L1）当偏置。
候选 B：在 `nest_world_rhythm`（L3）渲染时叠在 pose 之上。

选 **B**，理由有三：

1. **L1 只在"有音乐在飞"时才有位置**。彩蝶在家（无音乐）时 pose 恒等于座席，
   喂进 L1 根本不会被消费 —— 而"没播音乐、把板子转一转，蝴蝶跟着滑"恰恰是最像玩具、
   也最需要先验证的那一下。
2. **不碰 L1 就不需要动 `scripts/test_nest_rhythm_flight.c` 里任何一条轨迹断言**
   （T41 刚为尺寸耦合改过一轮）。飞行语言是被测试钉死的东西，为了一个把玩特性去动它不划算。
3. 两个世界（RHYTHM / NATURE）能共用同一个 `nest_motion_tilt_t`，一致性由 L2 保证。

代价：**安全圈必须由渲染层重新钳制**（见 3.4）。

### 3.4 叠加后必须重新钳制安全圈

L1 保证彩蝶的远角不出 168 px 安全圈。渲染层再叠一个倾斜偏移，
"PEAK 轨迹 + 满量程倾斜"就能把它推出去 —— L1 的保证会被绕过。

所以 `clamp_to_safe_circle()`（`main/nest_world_rhythm.c:616-629`）对**和**重做钳制。
被钳住的手感是对的：像水平仪里的气泡顶到管壁。

幅度取 `TILT_MAX_OFFSET_PX = 40`（`nest_world_rhythm.c:588`）：
再大就变成 clamp 在干活、幅度失去意义。

### 3.5 两个世界的映射方式故意不同

| 世界 | 映射 | 为什么 |
|---|---|---|
| RHYTHM 彩蝶 | 刚体平移（`s_tilt_px_x` 直接加） | 它**是一个**对象，"整只蝶位移"就是答案 |
| NATURE 粒子 | 位移 × `rr / FIELD_R_MAX_PX`（`nest_world_nature.c:480-484`） | 它是**一片场**。整体刚性平移会读成"画面错位"；中心不动、外圈飘得多才像重力让尘埃沉降 |

NATURE 幅度取 `NATURE_TILT_MAX_PX = 24`（`nest_world_nature.c:405`）：
场止于 `FIELD_R_MAX_PX = 132`，132 + 24 = 156，仍在 360 px 圆内。

### 3.6 平滑：`/N` 会把最后几像素丢在半路

IMU 20 Hz，两个世界的 tick 分别是 ~12.5 Hz（RHYTHM）和 10 Hz（NATURE），
直接赋值会台阶。两边都做了指数跟随，但**取整方式必须是"远离零"**：

```c
s_tilt_px_x += (dx + N - 1) / N;   /* dx > 0 */
```

朴素的 `dx / N` 向零截断，残留 3 px 时 `3/8 = 0`，永远回不到水平 ——
蝴蝶会停在离中心 3 px 的地方不动。RHYTHM 侧用整数远离零取整
（`nest_world_rhythm.c:644-663`），NATURE 侧是 float，用 `|d| < 0.5` 直接吸附
（`nest_world_nature.c:423-441`）。

---

## 4. 改动清单

| 文件 | 行 | 改动 |
|---|---|---|
| `main/nest_motion.h` | 80–89 | 新增 `nest_motion_tilt_t` + `nest_motion_tilt()` 声明 |
| `main/nest_motion.c` | 43–44, 89–90 | 新增 `s_tilt_x/y` 并在 `init` 清零 |
| `main/nest_motion.c` | 151–192 | `update_tilt_direction()`：重力单位向量 − 基线，取 x/y 分量 |
| `main/nest_motion.c` | 217 | 在 `feed` 中、状态机之前调用 |
| `main/nest_motion.c` | 284–291 | `nest_motion_tilt()` getter |
| `main/nest_world_rhythm.h` | 111–120 | `nest_world_rhythm_set_tilt()` 声明 |
| `main/nest_world_rhythm.c` | 575–666 | T42 段：常量、静态态、`tilt_isqrt`、`clamp_to_safe_circle`、`set_tilt`、`tilt_follow` |
| `main/nest_world_rhythm.c` | 668 | `render()` 开头调 `tilt_follow()` |
| `main/nest_world_rhythm.c` | 893–900 | 飞行分支：`pose + tilt`，再钳制 |
| `main/nest_world_rhythm.c` | 913–918 | 在家分支：tilt 即全部偏移 |
| `main/nest_world_nature.h` | 51–59 | `nest_world_nature_set_tilt()` 声明 |
| `main/nest_world_nature.c` | 392–441 | T42 段：常量、静态态、`set_tilt`、`nature_tilt_follow` |
| `main/nest_world_nature.c` | 479–485 | 绘制时按半径加权偏移 |
| `main/nest_world_nature.c` | 1165 | tick 中调 `nature_tilt_follow()` |
| `main/app_main.c` | 1154–1172 | 门控接线：`connection_count()==0` 下发，否则清零 |
| `scripts/test_nest_motion.c` | 152–195 | 6 条倾斜方向断言 |

---

## 5. 待实测 / 偏离清单

| 项 | 说明 |
|---|---|
| **符号方向 TODO(H2)** | 分量对屏幕（LVGL：+x 右、+y 下）的映射**取决于板子怎么装**，未上板核对。若实测左右/上下反了，翻 `NEST_MOTION_TILT_SIGN_X/_Y`（当前未定义，需时加在 `nest_motion.h`）或直接对调分量即可，**不要改结构** |
| **幅度** | 40 px（彩蝶）/ 24 px（粒子）是估的，需目视调。`TILT_MAX_OFFSET_PX` / `NATURE_TILT_MAX_PX` 各一个数 |
| FROZEN 手册 | §4.1「IMU 拿起唤醒本版不启用」在 T36 已被偏离；本轮是**连续倾斜把玩**，属新增产品行为，手册无对应条目，需 team-lead 补写 |

---

## 6. 验证

| 项 | 结果 |
|---|---|
| 构建 | 通过，bin `0x2d36a0` = **2,963,104 B** |
| 宿主测试 | **20 suites / 0 failed** |
| `motion` suite | **26 checks / 0 failures**（新增 6 条：静置归零、+x 给正且不串 y、+y 给正、−x 给负） |
| 烧录 | `Wrote 2963104 bytes ... Hash of data verified` |

新增断言覆盖的三件事：
1. 与基线同向时读 0（不会凭空漂移）；
2. 倾 30° 读 ≈ ±500 permille（sin30° = 0.5）；
3. 单轴倾斜不串到另一轴（否则两个世界会往斜角飘）。

---

## 7. 未做

- 上板目视：符号方向、幅度手感、RHYTHM 帧率（彩蝶偏移不增加重绘盒，预期无影响）。
- 若有 wing 连接时也想让物理蝶响应板子姿态 —— 那是另一条链路（L2 `nest_effect`），本轮不涉及。
