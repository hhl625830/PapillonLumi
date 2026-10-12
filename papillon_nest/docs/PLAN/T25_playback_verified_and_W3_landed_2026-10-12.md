# T25｜播放链路实测通过 + W3 网络语义落地

> 日期：2026-10-12
> 性质：执行记录。含上板实测证据、代码变更、以及一条"顺手发现的基础缺陷"。
> 关联：T23（裁定）、T24（硬件事实）、AGENTS.md（已同步订正）

---

## 1. Batch C 收口：播放链路实测通过

**结论：播放链路通。**

证据（`/tmp/nest_play_v4.log`，2026-10-12 上板）：

```
I (115254) nest_player: play [0] /sdcard/ESP32-S3-Touch-LCD-1.85 Test audio 1.mp3
I (115312) nest_audio: audio stream started @ 48000Hz
```

- 全程**无** `init_std_mode failed` —— 上一轮的 `ESP_ERR_NO_MEM` 已由 PSRAM 阈值
  （`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` 16384 → 1024）与 DMA 4×240 解决。
- I2S0 `BCK=48 / WS=38 / DOUT=47`、PCM5101A 无 I2C 环节，与微雪官方 `PCM5101.c` 一致（T24 §5）。
- 剩下一步是波形确认（逻辑分析仪抓 IO48/38/47），属 H7 范围，不阻塞后续开发。

### 1.1 顺带修掉的两个播放侧缺陷

| # | 缺陷 | 处置 |
|---|---|---|
| C-1 | macOS 拷卡产生的 `._xxx.mp3`（AppleDouble 资源叉）通过扩展名检查进了曲目表，解码 0 帧后立刻跳下一首。实测：每一轮循环都有 `play [1] /sdcard/._ESP32-...mp3` 后 6 ms 接 `play [0]` | `nest_sd.c` 扫描处过滤点开头文件（`is_sidecar_or_dotfile`）。**在扫描处而非解码处过滤**，因为曲目表是 UI 直接渲染的东西 |
| C-2 | 起播失败路径无延迟：`fopen` 失败 → index+1 → `continue`，卡片全不可读时任务 100 % 空转。实测 500 ms 内 8 次起播尝试 | `nest_player.c`：`dead_tracks` 计数 + `NEST_PLAYER_DEAD_TRACK_MAX=8`；"播放时长 < 500 ms" 也计入（解码不出声的文件与读不了的文件等价）。到顶则置 IDLE 回到阻塞等命令 |

实测确认：过滤后日志为 `nest_sd: found 1 playable track(s) on the card`（此前 2）。

---

## 2. Batch A 落地：W3 网络恢复语义

### 2.1 精确定义

**只有「配网产生的连接」会被跨窗口保留、并在退出 MUSIC/RHYTHM 时恢复；
例行 24 h 校时窗口自己拨上去的连接，校完即断、退出不恢复。**

实现为一个**来源属性** `s_link_from_provisioning`（原 `s_stay_attached`，语义被写成了粘性开关）：

| 事件 | 动作 |
|---|---|
| 配网会话成功 `exit_provisioning(true)` | 置位 |
| **P4**：小程序二次配网走 GATT 直写、不开会话 | 新增 `nest_radio_coex_note_credentials_written()` 置位并开一个同步窗口 |
| 同步窗口关闭 | 置位则不 `disconnect()`（窗口只是借去读钟），否则断 |
| 进入音频作用域 | `s_attached_before_audio = is_connected() && s_link_from_provisioning` |
| 退出音频作用域 | 恢复；**标志保持置位**，所以第二次、第三次切屏同样恢复 |
| 重启 / 忘记网络 / 连续 3 次关联失败（凭据被判不可用） | 清除 |

**为什么不在"进音频"时清除**：那是最顺手的一行，但它会让"第一次切屏恢复、第二次不恢复"，
即 W3 名存实亡。标志描述的是**这条连接**，不是**这次进出**。

### 2.2 连带修掉的基础缺陷（比 W3 更靠前）

上板日志先打出的是这一行：

```
I (4545) nest_radio_coex: state -> SYNC
E (4613) wifi:sta is connecting, return error
W (4642) papillon_nest: radio coex init failed: ESP_ERR_WIFI_CONN; Wi-Fi stays unmanaged
```

根因：`nest_wifi_init()` 自己已经开始拨保存的网络，coex 的开机同步窗口在约 30 ms 后到达，
`nest_wifi_connect_saved()` → `esp_wifi_connect()` 对"正在连接中"返回 `ESP_ERR_WIFI_CONN`，
被当成失败一路传到 `app_main`。

两处修复：

1. `nest_wifi_connect_saved()`：**"正在连 / 已连上" 视为请求已满足**，重挂 retry 计数并返回
   `ESP_OK`（幂等语义：要的是连接，连接正在进行）。
2. `nest_radio_coex_init()`：拨号结果不作为 init 结果 —— 拨不上是**同步失败**，由超时/退避阶梯
   处理，模块本身是 ready 的。返回错误只会让上层打出"Wi-Fi stays unmanaged"这句与事实相反的日志。

修复后实测：

```
I (4545) nest_radio_coex: state -> SYNC
I (4575) nest_wifi: join to "TP-LINK_5957" already under way     ← 不再报错
...
I (11970) nest_wifi: Wi-Fi got IP: 192.168.1.30
I (15163) nest_time: system time synchronized by SNTP (generation 1)
I (15367) nest_radio_coex: sync ok, next window in 24 h
I (15367) nest_radio_coex: state -> IDLE                          ← 例行窗口：校完即断 ✅
```

### 2.3 测试网

`scripts/test_nest_radio_coex.c` 新增 4 组（原对 stay_attached/restore **零断言**）：

- `test_routine_link_is_not_restored_after_audio` —— 开机窗口 + 手动 tap 窗口都不恢复
- `test_provisioned_link_survives_windows_and_audio` —— 配网连接跨 24 h 窗口保持、连续两次进出音频都恢复
- `test_credentials_written_outside_a_session_mark_the_link` —— P4 缺口
- `test_link_cleared_by_forget_and_by_the_unlock_streak` —— 生命周期两端

**126 checks / 0 fail**；全量宿主测试 15 suites / 0 failed。

---

## 3. AGENTS.md 订正（T24 动作 A5，已关闭）

| 位置 | 原 | 现 |
|---|---|---|
| §2 门禁清单 | H1、H2 未闭环 | **H1 已于 2026-10-12 闭环**（T24）；剩 H2、H7 |
| §5.2 播放链 | PA 使能脚待 H1 裁定，不许硬编码 | **功放无软件使能脚**，`PA_GPIO=-1` 是正确值；附实测结论 |
| §5.3 待确认资源 | 含 H1 项 | 仅剩 H2 项；APA2068A 一项标注已闭环 |
| §9 L4 | `nest_gesture`（待建） | 已建（gesture 46/0） |
| §9 L2 | `nest_saver` / `nest_selftest`（待建） | 已建（27/0、28/0）；新增 `nest_radio_coex` 行 |
| §9 L3 | `nest_world_rhythm` 占位待建 | 视觉已落地；**HOLD 5 s 仪式未接**，5 s 与 3 s 等价 |
| §9 L0 | `nest_audio` 待迁移 / `nest_mic_probe` 待重写 | 均已完成 |

---

## 4. 已烧录等待验证

当前板载固件 = Batch C + Batch A + 三处修复（`build/papillon_nest.bin`，3,561,744 B）。

**需要人做的验证（约 2 分钟）**：

1. 用小程序给 Nest 重新配一次网（触发 P4 直写路径），等图标变白；
2. 进 MUSIC，随手切回 TIME；
3. 看 Wi-Fi 图标**是否仍为白色 / 已连**。

- 仍白 → W3 生效（配网连接被音频作用域借用后归还）。
- 变灰 → 抓串口，看是否有 `restoring the association the audio scope suspended`；
  没有则说明 `note_credentials_written()` 未到达，P4 路径另有断点。

**不需要人做的部分**已在 §1、§2.2 用日志自证。

---

## 5. 下一步

| Batch | 内容 | 状态 |
|---|---|---|
| **B** | RHYTHM 结束仪式：HOLD 5 s 补仪式 + 进度环 + 双阈值文案预告（T23 §3） | 待开工 |
| **D** | 手机侧律动通道：小程序录音 → 算 energy/onset/bpm → BLE 下发 ≤20 字节 | 探针先行，RK-07 未闭环前不动协议 |
| — | 手册回写 M-1 / M-2 / M-3（T23 §5） | 待 team-lead |
| — | 波形确认（逻辑分析仪 IO48/38/47） | 可随 H7 一起做 |
