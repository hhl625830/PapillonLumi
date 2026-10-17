# T37 · MUSIC 页去死重 + 假频谱→真实驱动（2026-10-16）

## 背景 / 问题

MUSIC 页（`main/nest_music.c`）最初是 LVGL music demo 的移植，带来两个 P0 缺陷：

1. **假频谱**：60 根环条的高度来自预烘焙的 `spectrum_1/2/3[][4]` 表（444/780/1023 行），
   与真实播放完全无关——用户放自己的歌时，频谱是 demo 写死的动画在跑。
2. **174KB+ demo 死重**：`CONFIG_LV_USE_DEMO_MUSIC=y` 把 LVGL music demo 的封面图
   （`img_lv_demo_music_cover_1/2/3`）、按钮图（`btn_prev/next/play/pause`）、
   滑块旋钮图（`slider_knob`）以及 `spectrum_*.h` 表全部链入固件镜像。

## 决策

- **不依赖任何图片资源**，全部改程序化绘制（单张全屏 canvas 上的 `LV_EVENT_DRAW_MAIN_BEGIN`）。
- 频谱改为**真实驱动**：取 `nest_player_get_music_energy()`（0–255 实时 PCM RMS，
  解码任务每帧刷新，`main/nest_player.c:332` 与 `:508` 写入）→ 经每根包络 + 攻击/衰减平滑。
- 中央"黑胶碟"程序化绘制（碟体 + 中心标 + 轴孔），随能量脉动。
- 三个控件（上/播/下）矢量绘制（三角形 + 矩形），命中坐标沿用旧值不变。

## 改动清单（`文件:行号` 证据）

- `sdkconfig.defaults:65-67`：`CONFIG_LV_USE_DEMO_MUSIC=y` → `n`（关闭 demo 资源链入）。
- `sdkconfig:4833`：同步置 `n`（reconfigure 不会用 defaults 覆盖已有键，手动对齐）。
- `main/nest_music.c`（整体重写视觉层，公开 API 与 `nest_music_control_at/handle_control/set_visible` 不变）：
  - 删除：`LV_IMAGE_DECLARE(img_lv_demo_music_*)`、`extern spectrum_1/2/3`、`select_track_data`、
    `spectrum_anim_cb`/`spectrum_end_cb`/`start_spectrum_anim`/`stop_spectrum_anim`、专辑图 swap 动画。
  - 新增 `viz_timer_cb`（`main/nest_music.c:341`）：每 33ms 读真实能量 → 60 根 `bar_level[]`
    攻击(`*3>>2`)/衰减(`>>2`)平滑 → 慢速 `bar_rot` 旋转包络 → `album_pulse` → `lv_obj_invalidate`。
  - 新增 `draw_disc` / `draw_controls` / `draw_triangle` / `draw_rect` 矢量绘制 helper。
  - 环条几何沿用旧公式（`r[i]=REST+bar_level[i]`，`main/nest_music.c:223-260`），颜色梯度保留。
  - `ui_timer_cb`（`main/nest_music.c:362`，原 `sec_timer_cb`）：仅做 1s 状态/标题/slider 同步，
    不再启动假动画；播放/暂停只翻转 `s_music.playing` 标志，由 `viz_timer_cb` 据此门控能量来源。
  - 音频不可用态文案不变（`main/nest_music.c:128` "音频输出不可用" + 真实曲目数）。
- `AGENTS.md:321`：模块表 `nest_music.c` 描述从"基于 LVGL music demo 移植"改为"Nest 原生实时频谱，无 demo 资源"。

## 验收

- 构建：`idf.py build` 通过，0 错误。
- Flash 体积：`build/papillon_nest.bin` = `0x2d31d0` = **2,952,144 B**。
  对比上轮基线（SoftAP 移除后 3,431,472 B）**省 ≈479 KB**（gc-sections 已丢弃未引用 demo 符号；
  置 `n` 后 LVGL 不再编译 demo 源码，构建更快）。
  > 注：实测省 479KB 远大于最初预估的 174KB，说明 LVGL music demo 封面图资源体量可观。
- 宿主测试：`scripts/run_host_tests.sh` → **20 suites passed, 0 failed**（MUSIC 为纯固件，
  不进宿主测试，但全量回归无红灯）。
- 真机验证项（需用户上板）：① 播放时 60 环条随音乐起伏（非匀速假动）；② 碟随节拍脉动；
  ③ 不可用态显示"音频输出不可用"+ 曲目数、控件隐藏。

## 遗留 / 关联

- **A2DP 方向（T35）未决**：用户曾提出"Nest 作为手机蓝牙播放器更贴近生活"（绕开 SD 卡版权）。
  本重做保持 SD 卡为音源、视觉层与音源无关，未来若接 A2DP 外挂模块，同一套实时频谱直接复用。
- 频谱为单能量 + 每根包络（非全 FFT），符合 AGENTS §10.8 不引 esp-dsp 的约束；若要真频带分布，
  可在 `nest_player.c` 解码循环加 3 频带 IIR（复用 RHYTHM 的 `nest_beat` 思路）。
