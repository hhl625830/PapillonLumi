# T09 / Batch C 施工记录 — nest_audio_source 音源仲裁（SD 侧）

> 日期：2026-09-19 ｜ 仓库：`papillon_nest` ｜ 承接：`docs/PLAN/architecture_and_tasks_2026-09-18.md` 任务 T09
> 依据：`docs/PLAN/architecture_and_tasks_2026-09-18.md` G08（音源互斥仲裁）

---

## 1. 做了什么

| 文件 | 类型 | 说明 |
|---|---|---|
| `main/nest_audio_source.h/.c` | 新增（L2） | 音源仲裁器。唯一持有「谁在占用输出通道」的地方 |
| `main/nest_player.c` | 改 | 音频访问全部改走仲裁器；**不再 include `nest_audio.h`** |
| `main/app_main.c` | 改 | 新增唯一的音源策略点：进入 MUSIC 的边缘上请求 SD |
| `main/CMakeLists.txt` | 改 | 纳入新 TU |

**没有做**（与任务书一致）：MIC 侧实现、`nest_effect` 的 `__attribute__((weak))` 移除、真机/主机双端数据回调验证。其中 MIC 实现被**编译期**挡住，见 §2.6。

---

## 2. 结构与调用关系

![音源仲裁调用关系](assets/T09_audio_source_flow.svg)

三个角色的分工：

- **`nest_player.c`（调用方，优先级 4）** — 不知道 ownership 存在。要出声就 `open` / `write`，暂停就 `close`。它对「自己是否被允许」的**唯一**感知渠道是这两个函数的返回值。
- **`nest_audio_source.c`（仲裁器，优先级 5，核 0）** — 唯一写 `s_owner` 的地方，也是唯一调 `nest_audio_*` 的地方。
- **`app_main.c`（策略）** — 唯一决定「什么时候该轮到谁」的地方。仲裁器本身不含策略。

---

## 3. 关键设计决策

### 3.1 由仲裁器授予所有权，而不是让音源自己协商

原来的写法是每个音源自己判断能不能出声。这在只有一个 SD 时没事，但 MIC 一来就崩：两个使用者对同一件事的判断不会自动保持一致，何况两者还都是异步驱动的。

所以 `s_owner` 只有仲裁任务能写，其他人只能通过 `request()` **请求**。代价是多一次任务切换，收益是「不可能出现两个主人」。

### 3.2 `request()` 只入队，不做事

切换一次音源的真实成本是 mute codec → 停 PA → 关 I2S，其中 `nest_audio_stop()` 一次要睡约 40 ms。如果 `request()` 同步做完这些，将来 IG15 那个音源开关从 LVGL 事件回调里调进来时，UI 就会明显卡一下。

现在 `request()` 只往一个长度为 4 的队列里投递枚举值就返回，真正的切换操作全部发生在仲裁任务自己的上下文里。队列满时返回 `ESP_ERR_NO_MEM` 而不是阻塞——请求是幂等的，丢一个比卡住调用方好。

### 3.3 切换永远是两段式：先落 OFF

哪怕目标是「当前已经是它」（SD → SD），也要先回 OFF 再 grant。SD → SD 是一次真实的不连续（新的采样率、新的 codec 格式），跳过 OFF 就等于假设「同一个主人的两次持有之间 DMA 描述符会被正确清掉」。走一遍 OFF 把这个假设变成保证。

### 3.4 所有等锁都带超时

`apply_request()` / `open()` / `write()` / `close()` 里的锁等待**一律 `pdMS_TO_TICKS(500)`，没有任何一处 `portMAX_DELAY`**。

理由是排查成本：一个卡死的仲裁器是「设备没声」，这是最难查的故障类型之一——既不是崩，也不是错，只是静。超时返回 `ESP_ERR_TIMEOUT` 至少会留下一行 `ESP_LOGW`。

500 ms 这个数是这么来的：SD 持有锁的最坏情况是卡在一次 I2S 写入（`nest_audio_write` 实测约 200 ms）。500 给了两倍半的余量，超过了就说明是卡死而不是慢。

唯一的例外是仲裁任务自己的 `xQueueReceive(..., portMAX_DELAY)`——它存在的意义就是喂这个队列，这是正确的。

### 3.5 解码任务怎么发现自己被切走

`write()` 的所有权判断有两层：`s_owner != who` 时直接拒；持有期 `nest_audio_write` 本身失败时，清 `s_stream_running` 并返回错误。

这对 `nest_player.c` 是零成本适配——它本来就有 `advance = false; goto out;` 的错误路径。SD 侧这次改动的全部内容就是把 `nest_audio_write(...)` 换成 `nest_audio_source_write(NEST_AUDIO_SOURCE_SD, ...)`，**控制流一行没动**。这不是巧合：`open/write/close` 的返回值语义是照着解码循环已有的错误处理形状设计的。

### 3.6 MIC 目前是编译期错误

`NEST_AUDIO_SOURCE_REQUEST` 是一个宏。字面量传 `NEST_AUDIO_SOURCE_MIC` 时，`sizeof(char[1 - 2*1])` 是负长度数组，编译直接不过：

```c
(__builtin_constant_p(source)
     ? ((void)sizeof(char[1 - 2 * ((source) == NEST_AUDIO_SOURCE_MIC)]),
        nest_audio_source_request(source))
     : nest_audio_source_request(source))
```

这么写是因为 H1/H2 的硬件问题还开着，此时加入 MIC 侧逻辑必然导致返工。而「编译通过、真机悄悄失败」是最坏的结果——它看起来像是做完了。编译期挡住，这条路径就只能是显式的：要么 H1/H2 闭环后删掉守卫，要么永远没人踩进来。

运行时拦截器保留（计算出来的 `source` 会掉到这里），这是最后一道网。

### 3.7 离开 MUSIC 时不释放 SD

策略里**没有** `request(OFF)`。手册要求播放能跨 TIME / COSMOS / NATURE 继续，所以在没有 IG15 那个显式音源开关之前，没有合适的时机把 SD 收回来——「离开某个页面」不等于「想停」。

这部分约束是临时的，IG15 落地时要回来改。

### 3.8 行为变更：去掉了开机自动播放

原代码在 `app_main()` 里无条件 `nest_player_play_index(0)`，等于开机就把输出通道交给 SD，且这个决策放在了一个看不见任何上下文的位置。

现在所有权从 OFF 开始，进入 MUSIC 时才授予 SD。注意**授予 ≠ 起播**：要有声仍需一次 `nest_player_toggle()` 或 `nest_player_play_index()`，也就是 MUSIC 页的播放控件。这是刻意的—— ownership 回答「谁能出声」，不回答「该不该现在响」。

如果产品要求「滑到 MUSIC 自动响」，正确的位置是 `app_main.c` 那个边缘判断里补一行 `nest_player_toggle()`，而不是把自动播放加回 `app_main()` 的初始化段。

---

## 4. 验证

**编译检查：通过。** 复用 T08 成功构建产生的 `build/compile_commands.json`（里面是工程的真实编译参数），对三个改动 TU 逐个跑 `-Wall -Wextra -Werror -fsyntax-only`，全部零告警：

```
../main/nest_audio_source.c   exit=0
../main/nest_player.c         exit=0
../main/app_main.c            exit=0
```

**完整固件 build：本轮未执行**（用户要求自行构建）。上次 build 快照仍是 T08 的 `papillon_nest.bin`（0x334dd0，app 分区余 79%）。

**说明**：本轮曾尝试跑完整 `idf.py build`，两次都在 ninja/CMake 重建阶段被环境的写入限制挡住（`.ninja_lock` 的 unlink、`CMakeCache.txt` 的写），与代码无关。宿主站的完整构建请在普通 shell 里执行：

```
cd /Users/huhonglin/Documents/PapillonLumi/papillon_nest && bash scripts/build_v6_0_2.sh
```

**没有做的验证**：全仓 `portMAX_DELAY` 自查（依赖完整构建）、SD 与 MIC 双任务争用 I2S 的实测、PA 开关时序的真机确认。

---

## 5. 遗留与下一步

| 项 | 说明 |
|---|---|
| **H1/H2 硬件问题未闭环** | MIC 侧无法开工。需要先拿到 ES7210 / I2S 第一层链路的根因分析，之后才能删掉 §3.6 的编译期守卫 |
| IG15 | 音源开关 UI。落地时要回头处理 §3.7 的「何时释放 SD」 |
| T07 遗留 | `nest_effect` 的 `__attribute__((weak))` 未移除（不在本次文件集） |
| 自动起播 | 见 §3.8。等产品明确「进 MUSIC 是否自动响」再定 |
| 真机 | 依赖 T03 基线；重点验「授予 SD 后第一次 open 的 codec 通电时序」和「跨页继续播放」 |
