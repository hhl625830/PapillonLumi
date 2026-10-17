# T40 — MUSIC 重做（网易云风布局+能量呼吸）、Wi-Fi 点击反馈、节气圆背景

日期：2026-10-16　状态：已落地、已构建、宿主测试 20/20 通过、待上板目视

## 0. 背景 / 触发

上板后用户三条反馈（同一轮）：
1. 「点击 wifi 图标怎么啥都不提示」——Wi-Fi 图标点击无屏上反馈。
2. 「节气界面背景上下左右都被切了一块」——NATURE（节气）页背景是 360×360 方角，圆形屏
   （半径 180）四角露出黑边，视觉上像被切掉一块。
3. 「music 界面改的奇丑无比。可以直接把网易云音乐的播放音乐的ui界面搬过来」——T37 的 60 根
   频谱环被批丑，要求改成现代流媒体播放器布局。

第 3 条经澄清版权约束（不复制网易云素材/美术），并经 AskUserQuestion 选定
「混合·网易云布局 + 能量呼吸」方案：保留原创、只借鉴「大圆盘 + 居中歌名 + 细进度条 + 底部三键」
的布局语言，圆盘边缘接真实播放能量做呼吸光晕。

## 1. MUSIC 页重做（main/nest_music.c 完全重写）

### 1.1 布局（坐标以 360×360 圆形屏为中心 180,180）

| 元素 | 坐标 | 说明 |
|------|------|------|
| 大圆盘（光盘占位） | 圆心 (180,146)，半径 86 | 用户 SD 曲目无内嵌封面，用主题化光盘代替 |
| 歌名 | y=250 居中 | `nest_font_16` |
| 歌手 | y=272 居中 | 灰 |
| 细进度条 | y=298，宽 220 | `lv_slider` |
| 已播/总时长 | y=308，左 70 / 右 70 对齐 | |
| 底部三键 | y=334：prev=120 / play=180 / next=240 | 矢量绘制，无图片素材 |

### 1.2 能量呼吸光晕（接真实播放能量）

- 真实能量接口：`nest_player_get_music_energy()`（0–255 PCM RMS，每解码帧刷新）。
- `s_music.glow`（`nest_music.c:92`）由 `viz_timer_cb`（`nest_music.c:317`，~30fps）快攻慢衰：
  `energy > glow` 时 `+=(Δ)*3/4`（快攻），否则 `-= glow>>3`（慢衰）。
- `draw_glow()`（`nest_music.c:161`）画 4 圈同心半透明环，reach = `glow*20/255`，
  opa = `glow*150/255`，色 `0x8E7BF0`（柔紫）。画在光盘之前，光盘盖住内圈只留外发光。
- 暂停 / 无曲目时 glow 归零、光晕消失、光盘静止。

### 1.3 触摸命中（维持 nest_touch 驱动，非 LVGL input device）

- 圆盘命中：`NEST_MUSIC_DISC_CX=180 / CY=146 / ALBUM_HIT_R=86`（`nest_music.c:44-46,65`）。
- play 命中半径 42、两侧 38（`nest_music.c:63-64`）。

### 1.4 公开 API 签名不变（已 grep 确认）

- `nest_music_create(lv_obj_t*)` — `nest_music.c:428`
- `nest_music_control_at(uint16_t,uint16_t)` → `nest_music_control_t` — `nest_music.c:505`
- `nest_music_handle_control(nest_music_control_t)` — `nest_music.c:540`
- `nest_music_set_visible(bool)` — `nest_music.c:562`

### 1.5 已删除

- 整套 60 根 bar 频谱逻辑；`NEST_MUSIC_BAR_CNT` 等常量已移除（grep 零命中）。
- `CONFIG_LV_USE_DEMO_MUSIC` 不再启用，~170KB demo 封面/按钮/滑块图与预烘焙频谱表移出固件。

## 2. Wi-Fi 图标点击反馈（main/app_main.c）

- `case NEST_COEX_TAP_TRY_RECONNECT:`（`app_main.c:593`）原本设计上「无 UI」（代码注释明说），
  仅串口日志 `coex: TAP_TRY_RECONNECT`。
- 新增：`nest_ui_show_toast("正在连接 Wi-Fi…");`（`app_main.c:600`），复用已有居中 toast
  系统（自带 `nest_lcd_lock` + 定时隐藏，y=54）。
- 注意：状态表 #9/#11/#14 仍不给「有凭据但未关联」配面板，仅加一条点击即时提示；连接结果
  仍走既有图标四态渲染，未动状态映射。

## 3. 节气（NATURE）圆背景（main/nest_world_nature.c）

- 背景 `s_nature.field` 原为 360×360 方角（radius=0），圆形屏四角露出黑边 → 视觉「被切一块」。
- 改：`lv_obj_set_style_radius(s_nature.field, LV_RADIUS_CIRCLE, 0);`（`nest_world_nature.c:1162`），
  同心圆，标准圆形屏做法。

## 4. 验证

- 构建：`idf.py build` 通过；`build/papillon_nest.bin` = `0x2d31e0`（2,961,888 B）；
  较 MUSIC-only 构建（`0x2d31c0`=2,961,856 B）增 32 B（两处小修所致）。
- 宿主测试：`scripts/run_host_tests.sh` → 20 suites passed / 0 failed；
  其中 `coex` 126 checks/0 fail（覆盖 W3 网络语义，与本次 Wi-Fi 改动相关）。
- 待用户：重新烧录上板，目视确认① MUSIC 新布局+光晕 ② Wi-Fi 点击 toast ③ 节气圆背景。

## 5. 烧录注意（硬件事实，沿用 T39）

- 本板 USB-C 直连 ESP32-S3 原生 USB Serial/JTAG，RTS 耦合 GPIO0；软件复位（idf.py flash 的
  default-reset）拉不进 ROM 下载模式，必报 `No serial data received`。
- 烧录前须手动进下载模式：按住 BOOT(GPIO0)→点 EN/RESET→约 1s 后松 BOOT；
  烧完若停在 DOWNLOAD，手动按 EN（BOOT 不按）进 app。
