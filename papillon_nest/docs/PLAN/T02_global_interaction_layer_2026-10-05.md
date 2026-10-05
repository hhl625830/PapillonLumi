# T02 · 全局交互层 Batch 0 — 决策与接线记录

- **日期**：2026-10-05
- **执行**：embedded-firmware-engineer（固件通）
- **依据**：`docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md` §10.6 / §10.7 / §10.9、`docs/PLAN/ARCH_V3.0_架构与任务分解_2026-10-05.md` §5 T02、`AGENTS.md` §3 / §4 / §11
- **状态**：子项 1–3 已实现、已构建、宿主单测全绿；**未做真机验证**（见第 5 节）

---

## 0. 起点：为什么这批代码此前「写了但没接上」

架构文档 §5 的 T02 已列出四个新模块。`nm` 取证（本次修复之前）显示它们只是**存在于磁盘**：

| 模块 | ELF 中存在的符号 | 缺失的符号 | 后果 |
|---|---|---|---|
| `nest_gesture` | `feed / last_event / committed` | — | 已接入触摸环路 |
| `nest_transition` | `input_locked` | `init / begin / tick / weight / zoom / opacity` | T2–T6 不运行（V-15…V-18） |
| `nest_saver` | `notify_input` | `init / tick / notify_page / active` | **屏保永不触发**（V-19…V-22） |
| `nest_selftest` | — | 全部 | **启动自检完全没跑**（V-23） |

三个模块既没进 `main/CMakeLists.txt`，主循环也没有喂 `tick()`。由于 `app_main.c` 已经引用 `nest_gesture_feed()`，当时这份树的链接必然失败——这就是「文件存在 ≠ 功能接通」在 T02 上的具体形态。

**取证方法**（后续每一项都可以复用）：用工具链 `nm`，而不是只看 `Project build complete`。新增代码路径若使 `bin` 体积增长 0 字节，说明它被链接器丢弃；符号真的出现在 ELF 的 `T` 段，才证明它在跑。

```sh
NM=~/.espressif/tools/xtensa-esp-elf/esp-13.2.0_20240530/xtensa-esp-elf/bin/xtensa-esp32s3-elf-nm
$NM build/papillon_nest.elf | grep " T nest_saver_tick$"
```

---

## 1. 子项 1 — T02 四模块接入构建（`main/CMakeLists.txt`）

四个模块追加进 `SRCS`，注释写明它们与 `nest_beat` 那种「故意先不调用的纯算法」不同：**它们有调用方**，漏掉会断链接，而不只是少一个功能。

依赖面已核实：`nest_saver` / `nest_gesture` / `nest_transition` 只依赖 C 标准库与 `nest_page_state.h`；`nest_selftest` 只多用到 `esp_log` 和既有的 `nest_audio_source / nest_i2c / nest_rtc / nest_sd`。因此 `PRIV_REQUIRES` **无需新增条目**。

构建结果：`Project build complete`，`papillon_nest.bin` 体积合理，分区余量 78%。

---

## 2. 子项 2 — `nest_radio` 路由模式越界守卫（测试暴露出的真实缺陷）

### 2.1 暴露过程

补齐依赖后发现宿主测试 `test_nest_radio` **链接失败**：T02-P0 把序列化下沉到 L1 之后，`nest_radio.c` 新增了两个依赖——`nest_butterfly_effect_encode()` 与 `nest_device_store_connection_count()`，而测试文件头部的编译命令仍只链 `nest_radio.c` 一个翻译单元。

### 2.2 修复内容

| # | 改动 | 理由 |
|---|---|---|
| D1 | 测试改为链接**真实的** `nest_papillon_protocol.c`（L1 编码器），而不是给它打桩 | 这样该测试同时证明 radio 发出的是**出厂线格式**，而不是又一份手抄副本。L0 侧保持打桩 |
| D2 | 测试新增 `nest_device_store_connection_count()` 桩，并新增 `test_group_mode_from_connection_count()` 用例 | 顺带把 §15 的「连接数 → 组模式」映射变成可执行断言：0/1→SOLO、2→DUET、3/9/255→SWARM |
| D3 | `nest_radio.c` 新增 `group_mode_is_valid()`，非法 mode 返回 `ESP_ERR_INVALID_ARG` | **真实缺陷**：路由是「SOLO 走 BLE，其余一律走 ESP-NOW」的二值分支，此前没有校验，越界值会静默把字节推到广播通道上，而调用方拿不到任何错误 |
| D4 | 校验写成 `switch` 而不是范围比较 | 与 T02-P0 的 D3 同源：gcc/clang 会按枚举取值范围折叠边界比较，`-Wtype-limits` 在 `-Werror` 下会把这个折叠升级成构建失败 |

### 2.3 一处文档失准（登记，不回改）

`T02-P0_effect_encode_l1_2026-10-05.md` §4.2 记载「其余回归全绿：… radio 20/0」。在当前树上该测试**根本无法链接**，此记载不可复现。本次修改已让它成立（现 26/0），原文保留不作回改，作为这条记录的证据。

---

## 3. 子项 3 — 屏保仲裁器接线（S1 / S2）

### 3.1 现状与问题

主循环原有一套「自上次触摸以来的时间」全局计时（`s_last_input_ms` + `NEST_SCREENSAVER_IDLE_MS`）。它表达不了 §10.7 的两条裁决：

- **S1**：RHYTHM 永不合眼——它在采音，黑屏会掩盖「正在聆听」这一事实。原实现下 RHYTHM 会屏保，与冻结条款相反；
- **S2**：每个世界各自计时，离开清零、进入归零。原实现只有一个全局计时器。

此外还有一个**用户可见的既有缺陷**：非 TIME 页静置 5 分钟同样会被置为 asleep，但 UI 的睡眠彩蝶只属于 TIME 表盘——其他世界里屏幕看上去毫无变化，状态却已经是「首次触摸仅唤醒」，于是表现为**每 5 分钟白吞一次点击**。

### 3.2 改动

1. 删除 `app_main.c` 的 `NEST_SCREENSAVER_IDLE_MS` 与 `s_last_input_ms`，阈值单一归宿为 `NEST_SAVER_IDLE_MS`——两份常量迟早会漂移；
2. `app_main()` 初始化期调用 `nest_saver_init()` 与 `nest_saver_notify_page(初始页)`，使首个世界也拿到完整的五分钟；
3. 主循环用**实测 dt** 而不是名义上的 `NEST_MAIN_LOOP_PERIOD_MS` 喂 `nest_saver_tick()`：这一趟循环还要跑 BLE 扫描和堆快照，真实间隔经常大于 5 ms，用常量会让每个五分钟系统性走慢；
4. 只在 `nest_saver_tick()` 返回**边沿**时才与 UI 同步，稳态期间不碰 LVGL；
5. `nest_saver_notify_input()` 的**复位**落到轮询任务：`handle_touch_event()` 跑在 LVGL 任务上，且只看得到本循环转发出去的事件，两处都复位等于两个线程为同一次按压写仲裁器；
6. 复位**必须**放在轮询处而不是 `handle_touch_event()`：被当作唤醒按压缩掉的那次按压到不了后者，若不复位，仲裁器会保持 asleep，下一个 tick 立刻把帷幕重新放下——表盘看起来永远叫不醒；
7. 页面切换处挂 `nest_saver_notify_page()`，复用既有的 `page != s_last_page` 边沿块。

### 3.3 一处临时闸门（明确登记，不是产品定义）

```c
if (!nest_saver_active()) {
    nest_ui_set_screensaver(false);
} else if (nest_page_manager_get_page() == NEST_PAGE_TIME) {
    nest_ui_set_screensaver(true);
}
```

即「只在 TIME 上真正拉帷幕」。这是为消除 3.1 第 3 条的吞点击缺陷而设的**过渡措施**，属 UI 能力缺口而不是产品规则——**S1 的 RHYTHM 豁免在仲裁器里完整生效**。待 S5 给四个世界配上同一只睡眠彩蝶后，这个闸门应当随之删除；届时 V-19 / V-20 才能在四个页面上肉眼可见地成立。

---

## 4. 验证

| 项 | 结果 |
|---|---|
| 构建 | `bash scripts/build_v6_0_2.sh` 通过，`bin` 0x34be40 → 0x34bf50（+272 B，证明新路径没有被链接器丢弃） |
| `nm` 取证 | `nest_saver_init / tick / notify_page / notify_input / active` 全部出现在 ELF 的 `T` 段 |
| 未接线项 | `nest_saver_suspend` 仍为 DROPPED——S4 / V-21 依赖 `nest_prov_is_active()` 意图接口，按 ARCH §8 D13 待 T06 落地，不在本子项范围 |
| 宿主单测 | 14 个套件全通过（含本次修复的 `radio` 26 与 `saver` 27） |
| 分层自检 | `LAYER CHECK OK (R1/R2 clean)` |
| 桩不外泄 | `grep -rn "host_stubs" main/ CMakeLists.txt` 无输出 |

新增 `scripts/run_host_tests.sh`：把 `AGENTS.md` §12 的「跑了再提交」变成一条命令，支持子集过滤。每个测试的编译配方在此集中维护，避免再次出现「测试头注释里的链接命令与模块真实依赖脱节」。注意它是 bash 脚本（用了单词切分），用 `bash scripts/run_host_tests.sh` 调用。

---

## 5. 待真机验证 / 待办

真机尚未跑，以下为**尚未验证**项，不自称通过：

1. **V-19**：TIME / COSMOS / NATURE / MUSIC 各静置 5 min 是否如期进入 asleep（串口应出现 `screensaver asleep=1 page=TIME`）；RHYTHM 静置 10 min 必须**不**出现该行；
2. **V-20**：切页后原页计时清零（连续 `world X -> Y` 日志可核）；
3. **唤醒链路**：睡着后首次触摸应稳定唤醒且**不被重复吞掉**——这是本次特意加固的路径，需要真机确认没有「叫不醒」或「点一下没反应」；
4. 主任务栈余量：主循环只新增一个 `uint32_t` 栈变量，量级可忽略，但仍需按 `AGENTS.md` §12 在串口核一次 `uxTaskGetStackHighWaterMark`。

---

## 6. 测试期的超时调节：`CONFIG_PAPILLON_NEST_SAVER_IDLE_MS`

上面 V-19 要「每页静置 5 min」，加上 V-20 的切页、第 3 条的唤醒链路，一轮手动验证的罚站时间不可接受。所以 §5 的 S2 超时值做成了可配置项，**默认仍是产品定义**：

| 项 | 值 | 位置 |
|---|---|---|
| 产品默认 | `300000`（5 min，§10.7 S2） | `main/Kconfig.projbuild` `PAPILLON_NEST_SAVER_IDLE_MS` 的 `default` |
| 宿主测试兜底 | `(5u * 60u * 1000u)` | `main/nest_saver.h` 的 `#ifndef` 分支 |

两者**必须一致**。宿主测试的编译不带 `sdkconfig.h`，走的是 `nest_saver.h` 的 fallback；而它的断言写死了产品值（200 s 未睡 / 301 s 已睡 / elapsed 200000 ms）。一旦 Kconfig default 改了而 fallback 没跟上，固件和它的测试就会对「idle 多久算 idle」产生静默分歧——测试全绿，产品行为已经变了。

### 为什么不直接把 `#define` 改成 1 分钟

5 min 是 FROZEN 手册定的产品数字，不是实现细节。硬改常量是最容易把测试值提交进出厂固件的做法：一个 `-28` 行的 diff 混在几批改动里，review 时看不出那是必须改回去的临时值。走 Kconfig 后，临时值只落在被 gitignore 的 `sdkconfig` 里，物理上进不了仓库。

### 怎么用

```
idf.py menuconfig     # Papillon Nest Configuration → Screensaver idle timeout
```

或直接改本地 `sdkconfig`（已被 `.gitignore` 忽略），然后照常 `bash scripts/build_v6_0_2.sh`。

两个注意点：

- **不要写进 `sdkconfig.defaults`**——那是被跟踪的文件，写进去等于把测试值提为出厂默认。
- 删掉 `sdkconfig` 重新构建会从 `sdkconfig.defaults` 重新生成，临时值丢失回到 300000。**这是有意为之**，不是 bug。

### 该项的验证方式

不是「编过了就算」，而是反向注入：

```
# A) 走 fallback 5 min —— 应 PASS
cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
   scripts/test_nest_saver.c main/nest_saver.c -o /tmp/saver_default
#   27 checks, 0 failures  PASS

# B) 强行注入 60 s —— 应 FAIL，且饱和值必须是 60000
cc ... -DCONFIG_PAPILLON_NEST_SAVER_IDLE_MS=60000 ...
#   FAIL: 200 s is not yet idle
#   FAIL: TIME counted 200 s (got 60000, want 200000)
```

B 的失败正是我们要的结果：它证明 Kconfig 值真的被 `nest_saver.h` 的宏转发采信并改变了行为，而不是只加了个写了没人看的选项。`got 60000` 同时说明 `nest_saver.c` 的饱和逻辑也换用了新阈值。以上 A / B 两条命令本次均实测跑过，不是推论。
**后续顺序**（每项单独 commit）：转场引擎 `nest_transition` 接线（V-15…V-18）→ 启动自检 `nest_selftest` 接线（V-23）→ UI 侧 S5 统一睡眠彩蝶（解除 3.3 闸门）。
