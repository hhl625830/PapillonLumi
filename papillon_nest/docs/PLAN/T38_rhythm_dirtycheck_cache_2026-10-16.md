# T38 · RHYTHM 渲染脏检查缓存（2026-10-16）

## 背景 / 问题

RHYTHM 世界有一个私有 80 ms `lv_timer`（`nest_world_rhythm.c:tick_cb`），每帧调 `render()`。
`render()` 每帧对**每个对象无条件**调用 `lv_obj_set_style_*` / `lv_image_set_scale` /
`lv_obj_set_style_translate_*`，即便算出的值和上一帧**完全相同**，这些调用也会让 LVGL
对该对象 `invalidate` → 软件渲染器重绘。最刺眼的一处：`center_butterfly` 在静止时每帧被设成
`LV_OPA_COVER`（恒定值），等于每帧强制重绘一只本没动的对象。

这正是「脏检查缓存」要砍的：缓存上次下发的（量化 int）值，**仅当值真的变化才推送给 LVGL**。
呼吸/舞蹈仍在动——但只在跨过整数步进的那几帧才触发重绘，其余帧静默。

## 改动（`main/nest_world_rhythm.c`）

- 新增 `rhythm_rdc_t`（scale / opa / recolor_opa / tx / ty / hidden）+ 4 个缓存实例：
  `s_core_rdc` / `s_center_rdc` / `s_slot_rdc[NEST_RHYTHM_NUMBER_MAX]` / `s_mic_rdc`。
- 新增 5 个 helper：`rdc_scale` / `rdc_opa` / `rdc_recolor_opa` / `rdc_translate` / `rdc_hidden`
  —— 先比缓存，相同则 `return`，否则下发并写回缓存。
- 删除旧 `place_at()`（每帧 `lv_obj_set_style_translate_x/y`，无条件），由 `rdc_translate` 取代。
- `nest_world_rhythm_create()`：cache 全量 `memset(..., 0xFF)`（= -1 未初始化），保证首帧全推；
  `center_butterfly` 的 recolor 颜色（恒定白）改在创建时设一次，不再每帧重设。
- `render()` 四个下发块改写：
  - **core 白蝶**：`rdc_hidden` + `rdc_scale` + `rdc_opa`（`core_alpha*255`）。
  - **彩色蝶**：飞行用 `rdc_translate(tx,ty)` + `rdc_scale(zoom)` + `rdc_recolor_opa(height)`；
    归位 `rdc_translate(0,0)` + `rdc_scale(home)` + `rdc_recolor_opa(0)`；
    末尾 `rdc_opa(..., LV_OPA_COVER)`（恒定，仅首帧推）。
  - **九只白蝶**：present 翻转时（→not present）才设一次 recolor 灰色；其余 `rdc_translate`
    + `rdc_scale(breath)` + `rdc_opa` + `rdc_recolor_opa(arrival)`。稳态（已落位、全连接）下
    opa/recolor_opa 恒定 → 被缓存抑制；scale/位置仅在舍入值跨步时下发。
  - **mic 文案**：`rdc_hidden(mic_label, !mic_down)`（文本创建时只设一次，早先已优化）。

## 不变（刻意保留，保正确性）

- `render()` 仍每 80 ms 跑：三个引擎 `nest_rhythm_phase_step` / `_flight_step` / `_orbit_step`
  照常步进（便宜的数学，且状态必须持续推进，否则动作恢复时错位）。脏检查只压**下发层**，
  不跳过状态机。
- 缓存是 `render()` 对这 11 个对象的**唯一写者**（页面显隐走父级 panel，不改这些样式），
  故缓存不会与别处写样式失同步；`create()` 重新 memset 保证每次重建干净。

## 验收

- `idf.py build` 0 error；bin `0x2d3310` = 2,952,720 B（较 T37 后 2,952,144 **+576 B**，
  来自缓存结构 + helper，可忽略）。
- 宿主测试 **20 suites / 0 failed**（RHYTHM 的 L1/L2 逻辑测试 rhythm_layout/flight/phase/orbit
  全过；`render()` 本身 LVGL 耦合，宿主测不到）。
- **待用户上板目视**：① 静置/陪伴态九蝶仍缓慢呼吸、彩蝶在座仍随呼吸缩放（缓存只在值跨步时
  静默，动画不丢）；② 音乐起→彩蝶飞出、白蝶占位、随节拍舞动，与原行为一致；③ 掉一只蝴蝶
  （present 翻转）灰→白渐变正常；④ mic 掉线仍显示「麦克风不可用·轻触重试」。
- 收益可经现有 diag 日志（`note_rhythm_diag`，每 2s 一行）配合上板 fps 观测佐证：稳态下
  LVGL 重绘面积/次数应下降，BLE/beat 在 80ms tick 内余量增大。

## 关联

- 与 T28 AC-10（+15% 重绘预算）同源：本优化在「每帧全量重绘」上又砍一层，缓解飞行彩蝶
  +59%~70% 重绘对预算的击穿，是 T30 §2.1 缓解项（禁每帧改角度/缩到 64~80px/pin 尺寸/tick 拆分）
  之外的**第二道防线**。
- 与 T37 同属「固件视觉层去冗余」：MUSIC 砍资源死重，RHYTHM 砍重绘死重。
