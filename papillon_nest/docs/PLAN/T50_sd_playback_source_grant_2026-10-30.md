# T50｜SD 播放音源所有权接线

> 日期：2026-10-30

## 结论

播放器初始化后，音频仲裁器的所有权默认为 `OFF`，但原有生产路径没有申请
`NEST_AUDIO_SOURCE_SD`。因此播放器扫描到歌曲后，首次
`nest_audio_source_open(SD, sample_rate)` 会因所有权仍为 `OFF` 被拒绝，表现为
“有曲目但无法播放”，与 SD 卡歌曲内容无关。

## 修改

- `main/nest_player.c`：开始打开曲目前申请 SD 音源；
- 使用 500 ms 有界等待确认仲裁器完成切换；
- 申请失败或超时写出明确日志，并停在 IDLE，不空转。

## 验证

待上板确认日志依次出现：

```text
nest_audio_src: SD granted
nest_audio: audio stream started @ <rate>Hz
```

若仍失败，再根据 `nest_sd` 的 `track[...] head=...` 与 `nest_player` 的解码日志判断
文件格式问题。

2026-10-30 上板复测发现 macOS 拷卡产生的 AppleDouble 资源叉会被 FAT 短文件名
改写成 `_1___~18.WAV` 等看似正常的音频扩展名，文件头实际为 `00 05 16 07`。
扫描阶段现按 AppleDouble magic 过滤；过滤后实测卡内保留 3 个真实 RIFF/WAVE 文件，
并报告 `audio output available=1`。

## 音乐播放界面

音乐页现提供真实可操作的播放入口：

- `LIST` 打开 SD 曲目弹层，点击曲目直接发送 `nest_player_play_index()`；
- 当前曲目按播放器索引高亮；
- 播放、暂停、上一首、下一首继续使用播放器异步命令；
- 右侧纵向滑杆调用现有软件音量接口，范围 0–100%，仅当前运行周期有效；
- 歌单/音量区域的触摸由 MUSIC 页消费，不会误触发世界切换手势。

验证：固件构建通过，刷入后 `music page ready`，SD 扫描报告 3 个可播放曲目且
`audio output available=1`。

2026-10-30 追加兼容性修复：合法的 PCM WAV 可能在 `fmt ` 前包含 `JUNK`、
`LIST` 等块，且无损文件常见为 24-bit。播放器现按 RIFF chunk 逐块查找
`fmt `/`data`，支持 PCM 16-bit/24-bit，并在输出前将 24-bit 转为 16-bit。

2026-10-30 追加触摸稳定性修复：音乐触摸分发已经运行在 LVGL 任务中，
不再重复获取 LVGL 锁；重复加锁会导致第一次点击后 LVGL 任务自锁，表现为整页卡死。
