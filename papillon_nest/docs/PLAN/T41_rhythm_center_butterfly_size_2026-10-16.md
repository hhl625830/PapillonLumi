# T41 · RHYTHM 座席尺寸统一：彩蝶与空位白蝶始终等大，尺寸由效果驱动

- 日期：2026-10-16
- 触发：用户上板目视并两轮澄清：
  1. 「中央彩蝶 原来大小是多大 飞走也多大 飞走后的白色空位和飞走前的彩蝶一样大」
  2. 「我的要求是 彩蝶 和彩蝶飞走的空位**始终保持大小一致**；**彩蝶大小根据效果定**」
- 涉及文件：`main/nest_world_rhythm.c`、`main/nest_rhythm_flight.c`、`scripts/test_nest_rhythm_flight.c`
- 性质：**重建 T29 §18 的实现方式**（能量→尺寸恢复，但加了座席下限），并首次把「空位白蝶」的尺寸与彩蝶**强耦合**。

## 1. 需求（最终）

中央是一个**座席**，轮流由两只蝶占用：

- `center_butterfly` = 彩蝶（主角，200 px 素材）
- `core_butterfly` = 空位白蝶（彩蝶飞走后占座，128 px 素材）

用户要求：

1. **彩蝶与空位白蝶的在屏尺寸始终一致**——交接时读作"同一只蝶换了颜色"，不是两只大小不同的生物。
2. **彩蝶尺寸由效果（音乐能量）驱动**——不是钉死在某个像素值。

## 2. 根因（改动前）

| 状态 | 宏 | 在屏尺寸 |
|---|---|---|
| 彩蝶在家 | `CENTER_ZOOM=154` / `CENTER_SIZE_PX=120` | 120 px |
| 彩蝶飞走 | `FLY_ZOOM=92` / `FLY_SIZE_PX=72` | **72 px**（T30 §2.1 为省帧刻意缩小） |
| 空位白蝶 | `CORE_ZOOM=240`（128 px 素材）/ `CORE_SIZE_PX=120` | 120 px（+ `CORE_SPREAD` 呼吸到 ~127 px） |

飞走缩到 72 px、白蝶却 120 px ⇒ 用户看到"彩蝶缩水 + 白蝶不等比例"。且两只是**两套独立缩放公式**，天然无法保证一致。

## 3. 方案

**核心**：座席只有一个"在屏尺寸"，由彩蝶设定、白蝶照抄。两者素材不同（200 vs 128 px），所以在屏尺寸相等 ⇒ zoom 不等：

```
white_zoom = colour_zoom × 200 / 128 = colour_zoom × 1.5625
```

### 3.1 彩蝶尺寸恢复"效果驱动"（`main/nest_rhythm_flight.c:51-64`）

- `ZOOM_BASE` 92.0f → **154.0f**
- `ZOOM_MIN` 82.0f → **154.0f**（= 座席在家尺寸，作为下限，**永不缩到比在家还小**）
- `ZOOM_MAX` 102.0f → **163.0f**（能量满时放大到 ~127 px）

飞行分支 `zoom = ZOOM_MIN + (ZOOM_MAX-ZOOM_MIN)*energy01` ⇒ 154…163（120…127 px），响度越大越大。翅膀拍动另加 ±3%。

### 3.2 渲染层把两者绑成一个尺寸（`main/nest_world_rhythm.c`）

新增（渲染函数内，核心蝶块之前）：

```c
const bool flying = !colour_at_home;
const float colour_scale =
    flying ? (float)pose.zoom * (1.0f + shimmer)
           : (float)CENTER_ZOOM * (1.0f - (s_breath_amplitude + shimmer) * swell);
const float white_scale =
    colour_scale * ((float)COLOUR_SRC_PX / (float)CORE_SRC_PX);
```

- 彩蝶：`rdc_scale(centre, colour_scale)`
- 白蝶：`rdc_scale(core, white_scale)` ← 由此**白蝶的在屏尺寸 = 彩蝶的在屏尺寸**，逐帧成立

删除白蝶原有的独立尺寸呼吸 `CORE_ZOOM*(1+spread)*(1-(breath+pulse)*swell)`（它会让白蝶尺寸脱离彩蝶）。`§23.2` 的"点按心跳"从**尺寸脉冲**改为**亮度脉冲**（尺寸已被占用）。**§7.3 白蝶"光扩散"尺寸呼吸随之停用**——这是为满足"始终等大"必须付出的偏离。

### 3.3 盒子尺寸（性能）

`main/nest_world_rhythm.c` 常量：

- 新增 `COLOUR_SRC_PX=200` / `CORE_SRC_PX=128`
- `FLY_SIZE_PX` 72→**136**（飞行盒，覆盖 134 px 峰值绘制）
- `CORE_SIZE_PX` 120→**136**（白蝶盒）
- `CENTER_SIZE_PX` 保持 120（在家盒）

盒子仍**钉死**（只在飞行↔在家切换时改），所以逐帧只有 `rdc_scale` 的缩放变化、没有 layout pass——尺寸随效果动而帧率不受 layout 冲击。代价：飞行盒 72→136，重绘面积约 **3.5×**，是 T30 §2.1 记录过的最大性能杠杆，**待上板目视帧率**。

## 4. 验证

- 构建：bin `0x2d3234` = **2,961,968 B**。
- 宿主测试：**20 suites / 0 failed**；`rhythm_flight` 128501 checks / 0：
  - `zoom quiet 155..155 → loud 163..163`（效果驱动成立）
  - 下限断言 `≥148` 守住（不缩到旧 82..102 区间）
  - 上限断言 `≤172` 守住
- 烧录：`Wrote 2961968 bytes ... Hash of data verified`。

## 5. 待办 / 偏离清单

- **上板目视**：进 RHYTHM 播乐 → 看彩蝶飞出后与空位白蝶是否**逐帧等大**；切页/帧率是否可接受。
- **偏离 1**：T29 §7.3 白蝶"光扩散"尺寸呼吸停用（尺寸改由彩蝶统一）。若需保留，需要另找不破坏等大的表达（如仅用透明度）。
- **偏离 2（已撤销）**：本轮先做过"飞走钉死 120 px + 能量改走高度"，被用户第 2 条澄清推翻，已回退。
- **未做（T41 §6 另轮）**：无 wing 连接时 **IMU 倾斜 → 彩蝶同向飞**。
