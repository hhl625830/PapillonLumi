# PAPILLON 电子蝴蝶固件发版日志

> **只有 `bash scripts/build_v6_0_2.sh --release` 才会在这里登记一行。**
> 普通构建（不带 `--release`）是验证构建：它照常出包，但不消耗发布号、也不写这个文件。
>
> 两个计数器刻意分开，别再当成一个：
>
> | 计数器 | 文件 | 何时 +1 | 用途 |
> |---|---|---|---|
> | `build` | `firmware_build_number`（本机，不进 git） | **每次构建** | 编译进固件，定位具体产物，纯诊断 |
> | `version_code` | `firmware_version_code`（**进 git**） | **只在 `--release`** | OTA 判新唯一依据，也编译进固件 |
>
> `version_code` 单调递增（发布序号），倒序排列，最新在上。
> 之所以不共用：设备上报的 `version_code` 若随每次验证构建增长，一台刷了验证版的机器
> 上报的号就会 ≥ 云端发布号，小程序判成「已是最新」，**这台设备从此收不到 OTA**。
>
> **同一 commit 反复发布会自动折叠**（出包后自动调用
> `scripts/merge_release_log.py --write`）：分组键是 `(version_name, git_sha)`，
> 保留 version_code 最大的元数据 + 组内最完整的正文，并记一行「重复构建」。
> 换 commit 后 git_sha 变化，自动另起一节，不会被误并。
> 手工整理用 `python3 scripts/merge_release_log.py`（默认干跑，`--write` 才落盘）。
> 该文件已被 git 追踪，所以折叠**不写 `.bak`**（`git diff` 即完整还原点）。
>
> ⚠️ **历史条目的 `version_code` 是旧语义**。判新/构建两个计数器是在 2026-09-16 才拆开的，
> 在那之前的条目里 `version_code` 就是当时的**构建号**（每构建一次 +1）。
>
> 迁移起点：`firmware_version_code` 初值 67，且已确认**没有设备烧过 build 68**，
> 所以在网设备上报的 `version_code` 都 ≤ 67，不需要跳号。
> 发布号 **68 已于 2026-09-16 落地**（就是下面 v1.4.0 那条，`build 71`）：
> 旧语义下那条也叫 68 的历史记录（其实是 build 号）已被这条真发布取代并合并，
> 所以日志里现在**只有一条 68，且它是发布号**。

---

## 发版历史
### v1.4.0  (version_code = 68)  ·  2026-09-16

- **git:**    `516e8955`
- **SHA256:** `705534bb1a19c22c479fd3ba2c310ca4cc912bcd36d61e89e203a947d684931b`
- **size:**   1383184 bytes
- **build:**  `2026-09-16T01:49:41Z` (UTC)  ·  build 75
- **重复构建:** 同一 commit 另建过 build 73（共 2 次，本条 build 75）

**变更**

昼夜作息（V45 / V45.1 / V45.2）。状态协议 **v3 → v4**，需与小程序同版本一起升。
（version_code 66 / 67 是同一次改动的中间构建，未对外发布，已由 68 取代。）

**新增**

- `papillon_daynight.c/.h` — 昼夜作息状态机：日出前 1 h 极暗苏醒、日落转 DEFAULT、
  夜间静置满 1 h 灭灯待机（BLE 保持可连），预留 deep sleep 钩子（默认关）
- `papillon_sun_schedule` 扩展 `phase()` / `local_minute()` / `minutes_until_sunrise()` /
  `set_clock()` / `clock_fresh()`，软时钟每 15 min 回写 NVS
- 状态包 flags **BIT7 = NIGHT_ASLEEP**
- `0x23` 支持「时刻省略」：四个时刻字节全 0 = 只校时钟、不排日程

**修复**

- 日出灯效几乎不可见：`SUN_EFFECT_MIN/MAX 64/190 → 150/235`、输出下限 `64/128 → 26/72`、
  新增 `SUN_COVERAGE_FLOOR 90` / `SUN_FRAME_MS 100`、日出前两个关键帧抬亮。
  最亮 LED 起步 2.7% → 12.9% PWM，亮暗对比 1.0× → 11~22×（空间梯度恢复）
- 手机在日出窗口内重连会把正在播的日出拖回第 0 秒重播：`0x23` 不再无条件清零
  "当天已播"守卫，改为「时刻真的变了 或 已换新的一天」，且两个守卫各自独立判断
- `papillon_sun_schedule_init()` 原来只按范围判 `s_valid`，全新 NVS 读出的
  `00:00/00:00` 全部合法 → 从没配过时刻的设备每天半夜放一次日出。现显式排除 `sr == ss`
- 休眠（mode=OFF）会被 idle 超时拉回 DEFAULT，表现为"暗 5 分钟、亮 55 分钟"整夜循环
- 静置计时改为从**进入 DEFAULT** 起算，不再把 20 min 日落特效算进静置时间
- 日出也纳入"用户不在滑杆前"的亮度下限（日落不纳入）
- `apply_app_brightness()` 逐颗 LED 取 3 次 runtime 互斥锁 → 帧内缓存，整帧 1 次
- idle 任务栈 1024 → 2048 B（每 15 min 要走一次 NVS commit）

**其他**

- 周期性健康检查新增一行昼夜快照：`daynight phase=… asleep=… local_min=…
  until_sunrise=… min clock=times|no-times/fresh|stale`。四个量一起看就能分清
  "还没到点"、"时钟没校准"、"时刻没配"三种情况
- 语义版本现在也写进了 `sdkconfig.defaults`（原来只在 `sdkconfig`，reconfigure 会回退到 1.2.1）

---

### v1.3.0  (version_code = 65)  ·  2026-09-15

- **git:**    `516e8955`
- **SHA256:** `6b051ffcdd69fdb12c22c6a105d6c9cee718d1e30cae0746d3efc220694bb5b2`
- **size:**   1376864 bytes
- **build:**  `2026-09-15T22:35:13Z` (UTC)

**变更**

- build: publish butterfly firmware v1.3.0 (516e895)

---

### v1.3.0  (version_code = 64)  ·  2026-09-10

- **git:**    `38cb2b77`
- **SHA256:** `75da9cac4ebe47681a3883ba7bab311c00cfe883ccdd121ad9b82b6850276798`
- **size:**   1365616 bytes
- **build:**  `2026-09-10T00:35:30Z` (UTC)

**变更**

- feat: update butterfly lighting effects (38cb2b7)

---

### v1.3.0  (version_code = 63)  ·  2026-09-09

- **git:**    `cc1340eb`
- **SHA256:** `36cf8c32fe8cfd362f80edcd0470454441372c5faa8f34b14c0d60fb8ac30e47`
- **size:**   1365600 bytes
- **build:**  `2026-09-09T23:37:03Z` (UTC)
- **重复构建:** 同一 commit 另建过 build 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62（共 19 次，仅 build 63 出包发布）

**变更**

- Runtime / State 解耦: 新增 `papillon_runtime.c/h`,设备状态经原子快照访问,移除跨模块 `extern` 全局 (cc1340e)
- 修复 `papillon_effects.c`: `s_current_led_a/b` 定义在使用点之后且无前向声明 (DEBUG 日志级别下才暴露),改为 `static` 并上移; `INVALID_LED_INDEX` 宏提至文件顶部
- 修复 `main/CMakeLists.txt`: SRCS 漏登 `hdc1080.c`、`papillon_device_info.c`,导致链接期 undefined reference
- `app_main.c` `print_status()` 改走 `papillon_effects_current_leds()` API,不再直连全局

---

### v1.2.1  (version_code = 44)  ·  2026-09-08

- **git:**    `5aa19ece`
- **SHA256:** `183f3248660c933c720d23305c4bdc1b49b1ad91a2cb188f9e1a68c7ce3988bb`
- **size:**   1365472 bytes
- **build:**  `2026-09-08T08:18:20Z` (UTC)

**变更**

- v43.1 (5aa19ec)

---

### v1.2.1  (version_code = 43)  ·  2026-09-08

- **git:**    `fd9f720d`
- **SHA256:** `5cd4cb2bad638492c1dfd775d85767e13c0cd0732b174b12ba1c6067d014dd66`
- **size:**   1363488 bytes
- **build:**  `2026-09-08T06:29:24Z` (UTC)

**变更**

- feat: update wing firmware v43.1 (fd9f720)
- feat: update wing firmware and project docs (f48f085)

---

### v1.2.1  (version_code = 42)  ·  2026-09-08

- **git:**    `b0e0deb3`
- **SHA256:** `d450824c48a70f485db3b59224215d966a9b61dcdc3fb1f34e0ffa5bb3221717`
- **size:**   1362064 bytes
- **build:**  `2026-09-08T00:15:44Z` (UTC)
- **重复构建:** 同一 commit 另建过 build 37, 38, 39, 40, 41（共 6 次，仅 build 42 出包发布）

**变更**

- 本次构建未检测到新的 Git 提交，详细变更请结合 git 提交查看。

---

### v1.2.1  (version_code = 36)  ·  2026-09-06

- **git:**    `3aa57c25`
- **SHA256:** `c0544ec7ccea81f8879bb1829175e13e44a5939fa49d01651d94056b2dc71fef`
- **size:**   1368240 bytes
- **build:**  `2026-09-06T09:00:18Z` (UTC)
- **重复构建:** 同一 commit 另建过 build 34, 35（共 3 次，仅 build 36 出包发布）

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.1  (version_code = 33)  ·  2026-09-06

- **git:**    `6ffc3f6b`
- **SHA256:** `1ac477c18366be5907974f49aed90c0608786ca640d1fd406137f3c2fcc0a670`
- **size:**   1366336 bytes
- **build:**  `2026-09-06T04:23:17Z` (UTC)
- **重复构建:** 同一 commit 另建过 build 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32（共 22 次，仅 build 33 出包发布）

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.1  (version_code = 11)  ·  2026-09-05

- **git:**    `ee6fd911`
- **SHA256:** `20be92cacade1037e86b6fa59d5b6980e3c4f34a03f0e9bdb9091c26a1de9269`
- **size:**   1296976 bytes
- **build:**  `2026-09-05T15:54:22Z` (UTC)
- **重复构建:** 同一 commit 另建过 build 10（共 2 次，仅 build 11 出包发布）

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.0  (version_code = 9)  ·  2026-09-05

- **git:**    `ee6fd911`
- **SHA256:** `09a07e15cb2b252980636b08411d98a5b7a25ab6d68a764e76a66004b4359207`
- **size:**   1296976 bytes
- **build:**  `2026-09-05T15:33:32Z` (UTC)
- **重复构建:** 同一 commit 另建过 build 5, 6, 7, 8（共 5 次，仅 build 9 出包发布）

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.0  (version_code = 4)  ·  2026-09-05

- **git:**    `393c82c9`
- **SHA256:** `27c3f7e9cb8cb7d084231a3b8a0e9a5184a10deae51cc65e2f0cf7fdc24bc3ee`
- **size:**   1296880 bytes
- **build:**  `2026-09-05T04:02:51Z` (UTC)
- **重复构建:** 同一 commit 另建过 build 2（共 2 次，仅 build 4 出包发布）

**变更**

- 温湿度告警阈值: ≥30°C 珊瑚红 / ≥60%RH 薄荷蓝
- OTA 基础链路: 单 `ota_0` 槽 + factory 回滚保护
- FW_VERSION characteristic: 12 字节布局
- ESP-NOW 与 BLE 共存于 ESP32-C3 同一射频
