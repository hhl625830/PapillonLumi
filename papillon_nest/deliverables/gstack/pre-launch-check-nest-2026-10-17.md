# PAPILLON Nest 固件上线前全检报告

**日期**：2026-10-17
**场景**：上线前检查（代码审查 + 安全审计 + QA测试与发布）
**参与成员**：产品评审员（代码审查） + 安全官（OWASP+STRIDE 审计） + QA与发布（测试+发布检查）
**审查对象**：`main` 分支上 38 项未提交变更 + 8 项未跟踪新文件
（RHYTHM V3.1 L3 接线 / SOLO 音频释放 Wi-Fi 内存 / SoftAP 配网通道整体删除）

---

## 📌 TL;DR

- **整体结论：🔴 No-Go（对外量产发售）/ 🟡 条件 Go（内测工程样机）**
- **阻塞项 4 条**，其中最致命的一条被 **两位成员独立命中**：`esp_wifi_stop()` 无对称 `esp_wifi_start()`，默认路径下设备只要进过一次 RHYTHM/MUSIC，Wi-Fi 就废到下次重启，24h 校时与 BLE 配网同时哑掉。
- 工程质量本身是好的：全清重建 **0 warning**、**20 suites / 0 failed**、分层自检 `LAYER CHECK OK`、SoftAP 删除 **零残留**、内存安全（无 `strcpy/sprintf/sscanf` 类裸用）判绿。
- **但绿灯照不到两个地方**：一是上面那条默认路径静默故障，二是**量产四门禁（安全启动/Flash加密/NVS加密/调试口）全部处于默认关闭态，且无 OTA ⇒ 出货后无法修复**。
- **下一步**：先修 P0-1（一行回退或补 `esp_wifi_start()`，二选一），再由负责人书面裁定「本次上线的定义是量产还是内测」——这决定 P0-2/P0-3/P0-4 是否阻塞。

---

## 🎯 核心结论卡片

| 项目 | 内容 |
|---|---|
| **Go / No-Go** | 🔴 **No-Go**（量产/对外发售）｜🟡 **条件 Go**（内测工程样机，需书面接受残留风险） |
| **严重度分布** | 🔴 5 / 🟠 12 / 🟡 9 / 🟢 5（含板上实测后新增的 #32 🔴、#33/#34 🟠） |
| **关键行动项** | 9 条 |
| **建议负责人** | P0-1 固件；P0-2/P0-3 量产工艺 + 固件；P0-4 产品（拍板） |
| **交叉验证** | P0-1 由 QA 与代码审查**两个独立成员分别命中**，证据链互补（QA 给出失败后果链，代码审查给出 group_mode 快照加重因素） |

---

## 1. 各成员核心结论

### 🔍 产品评审员（代码审查）
- **核心判断**：🔴 不通过，卡在 1 个 P0。他明确说了「**不因为质量差——这一批的工程质量实际相当高**（删文件干净、分层合规、宿主测试 20/0 全绿）**。修掉 B1 即转 🟢。
- **删文件干净度全过**：`nest_wifi_prov_softap` / `portal` 的 SRCS、include、`idf_component.yml` 依赖、`dependencies.lock`、sdkconfig 项、UI 文案**全部同步清理**，`grep` 零命中；SRCS ↔ 磁盘双向比对 0 缺失 0 孤儿。残留 4 处 `SoftAP` 字样全是带日期的说明性注释，建议保留。
- **分层 R1/R2/R5 合规**：AGENTS.md §4 三条 grep 全部输出为空；7 个 L1 头只 include C 标准库。
- **加分项（值得记一笔）**：`nest_wifi_prov.c` 从「L0 直连 L3 `nest_wifi_ui_adopt_pending_connect()`」改为「发布一次性边沿 `take_pending_connect()` + L4 转交」，**消掉一处 L0→L3 违规**；`nest_lcd.c:485-500` 把 `portMAX_DELAY` 改成 1000 ms 有界 + 超时降级不自旋。
- **关键建议**：B1 优先走**最小修法**——若 `nest_mic.c:245-262` 的 PSRAM staging 已让内存预算成立，直接把 `NEST_COEX_WIFI_STOP_ALLOWED` 回退为 0，改动一行、风险最低；已请 QA 上板实测这条。

### 🛡️ 安全官（OWASP + STRIDE 审计）
- **核心判断**：🔴 不通过（按量产门判定）。三条否决性理由：① 量产四门禁全关；② 唯一配网通道零鉴权；③ 无 OTA ⇒ 前两条出货后无法修复。
- **最狠的一条**：配网凭据写特征 `9f7d0011` 的 flags 只有 `WRITE|WRITE_NO_RSP`，**没有 `_ENC` / `_AUTHEN` / `_AUTHOR` 任一项**；链路层被运行时显式配成 `sm_io_cap=NO_INPUT_OUTPUT` + `sm_sc=0`（Just Works 无 MITM）。后果是**家庭 Wi-Fi 密码在空口明文可被近场被动嗅探**。
- **配置与代码打架（最容易误判为"已缓解"的坑）**：`sdkconfig:1171` 的 `CONFIG_BT_NIMBLE_SM_SC=y`，但 `nest_ble_central.c:575` 在运行时**反向覆盖** `ble_hs_cfg.sm_sc = 0`。必须先统一。
- **必须说明的正面事实**（避免误判）：配网广播**默认关闭**，需用户点图标→开面板→点通道才起，攻击面非常开；**180 s 窗口续命漏洞已修好**（`nest_radio_coex.c:65` 是唯一墙上时钟，断连/join 失败不再重置已用时间），正是 P3 §2.8 S1 要求修的那条；**内存安全判绿**（协议解析器、凭据重组、`nest_device_store` 边界检查完整，全仓零 `strcpy/strcat/sprintf/gets/sscanf/atoi`）；**日志不打印密码**（唯一相关行打的是长度不是值）。

### ✅ QA与发布（测试 + 发布检查）
- **核心判断**：🔴 No-Go（1 个默认路径静默破坏两大功能的缺陷未处置）。他的原话很到位：**「绿灯是真的绿灯，但绿灯照不到的地方有一个默认路径的静默故障」**。
- **实测数据（亲自跑，非转述）**：全清重建（非增量）`EXIT=0`、**compiler warning = 0**；`wc -c build/papillon_nest.bin` = **2,964,432 B**，factory 分区 0xF00000，**余量 12,465 KB / 81.15%**；`bash scripts/run_host_tests.sh` = **20 suites / 0 failed**，`nest_radio_coex` 126/0 与基线一致；AGENTS §4 分层自检 `LAYER CHECK OK`。
- **基线漂移警告**：AGENTS.md §9 记的「15 suites」**已过期，实际 20**（`run_host_tests.sh` 新增了 `beat_spectrum`/`rhythm_phase`/`rhythm_orbit`/`motion` 四行）；`nest_rhythm_flight` 记「128,499」实测 **128,501**。后人用旧阈值判回归会误判。
- **测试充分性的好消息**：已知的「相干性测试对小时级项盲」缺陷**已基本关闭** —— `test_nest_rhythm_layout.c:430` 新增 `test_long_term_is_not_group_motion`（0–24h / 2h 步长，逐槽长期径向 ≤4.5px + 每时刻正负号必须各 ≥2，防九只同向漂）。盲区从「完全盲」降为「部分盲」。`nest_rhythm_phase` 有 9 用例 / 1837 checks，含全链 walkable 与「高潮必须结束」断言。
- **回滚预案关键约束**：分区表**单 app、无 `ota_0/ota_1`**，`sdkconfig:699` `# CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE is not set` ⇒ **不存在 OTA 回滚，也不存在 bootloader 自动回滚。回滚 = USB-Serial-JTAG 重刷。**

---

## 2. 综合审查发现（去重合并，按严重度排序）

| # | 严重度 | 类别 | 位置 | 问题描述 | 建议 | 来源 |
|---|--------|------|------|---------|------|------|
| **1** | 🔴 | 功能/生命周期 | `nest_radio_coex.c:370-375` vs `nest_wifi.c:233` | **`esp_wifi_stop()` 无对称 `esp_wifi_start()`**。SOLO（默认 0/1 只蝶）进音频必触发 stop，退出只 `leave_to_idle()` 从不 start；`s_wifi_started` 在 stop 后不清零 ⇒ 连 `nest_wifi_init()` 兜底都不生效。后果：① 配网"成功"却永不关联（SoftAP 已删，无第二条通道）；② 24h NTP 校时永久失效；③ 新增的 `nest_ui_show_toast("正在连接 Wi-Fi…")` 永远停在 toast | 最小修法：回退 `NEST_COEX_WIFI_STOP_ALLOWED=0`（若 PSRAM staging 已让内存预算成立）；正解：在 `nest_wifi.c` 收口 `suspend()/resume()` 并同步维护 `s_wifi_started`，禁 L2 直接调 `esp_wifi_stop()` | **QA#1 + 代码审查 B1（双方独立命中）** |
| **2** | 🔴 | 安全/配置 | `nest_wifi_prov.c:172`、`nest_ble_central.c:574-575`、`sdkconfig:1177/1183` | 配网 GATT 凭据写特征零鉴权零加密；链路层 Just Works 无 MITM、SM_LVL=0 ⇒ **家庭 Wi-Fi 密码空口明文可被近场被动嗅探**，近场攻击者可在窗口内改写设备网络归属。且 `sdkconfig:1171 SM_SC=y` 与代码 `:575 sm_sc=0` 互相打架 | 三个特征加 `_WRITE_ENC`/`_READ_ENC`；`sm_sc=1` + 带显示能力的 `sm_io_cap` + bonding/mitm；`SM_LVL` 提到 ≥2；**先统一配置与代码** | 安全官 #1 |
| **3** | 🔴 | 安全/量产门禁 | `sdkconfig:805/807/3893/2017/2523/809` | **量产四门禁全关**：`CONFIG_SECURE_BOOT` 未启用、`SECURE_FLASH_ENC_ENABLED` 未启用、`NVS_ENCRYPTION` 未启用（注：`partitions.csv` **现已含 `nvs_key` 占位分区**，故"打开 NVS 加密必然失败"这一子阻塞已消除；但 NVS 加密仍须与 Flash Enc + 关调试口配套才有意义）、USB-Serial-JTAG 全开 + console INFO 常开、`SECURE_ROM_DL_MODE_ENABLED=y`（IDF 语义为 "not recommended"）、全仓零 `efuse` 调用 ⇒ 物理接触即完全控制 | 顺序不可颠倒：**先关调试口 → 再烧 Secure Boot + Flash Enc → 再开 `NVS_ENCRYPTION`（`nvs_key` 分区已就位）**。这三项是**单向 efuse 操作**，必须先线下验证恢复流程 | 安全官 #2/#3/#4 |
| **4** | 🔴 | 安全/能力缺口 | `partitions.csv`；全仓 | **无任何 OTA 传输通道**（`esp_ota\|esp_https_ota\|app_update` 零命中；分区表已预留 `ota_0/ota_1/otadata` 占位但无传输实现）。上面 #2/#3 一旦出货就**无法在不拆机的前提下修复** | 上线前必须拍板：补齐带验签 OTA，或正式接受「无现场升级」并写进产品说明与售后流程 | 安全官 #11 |
| **5** | 🟠 | 门禁违反 | `nest_radio_coex.c:91` | **`NEST_COEX_WIFI_STOP_ALLOWED` 在 H7-M2 未达判据的情况下解锁为 1**。H7 §2 要求 Δstop ≥ 40KB **且** 5 轮 stop/start 无 >4KB 累积泄漏；`a81e774` 只有功能证据（"mic 正常起、45s 无崩溃"），无数值、无 5 轮泄漏数据，代码注释自认 "the H7-M2 measurement remains pending" | 补测 M1+M2 出数，或由负责人书面裁定"以功能实测替代数值判据" | QA#2 |
| **6** | 🟠 | 功能/并发 | `app_main.c:1099`、`nest_radio_coex.c:565-568`、`nest_espnow.c:86` | **group_mode 只在切页瞬间快照**。SOLO 进 RHYTHM → Wi-Fi 停 → 连上第 2 只蝶变 DUET → 走 ESP-NOW → **ESP-NOW 静默死**（ESP-NOW 依赖 Wi-Fi started）。当前 dormant（`nest_pair` 未接线，count 恒 0），但一接线就是静默故障 | 与 #1 同批修：在 "same scope" 分支加 `if (group_mode != SOLO && wifi_stopped) start()` | 代码审查 B2 |
| **7** | 🟠 | 测试覆盖 | `nest_radio_coex.c:367-376` | **`esp_wifi_stop()` 的 SOLO/DUET/SWARM 分支自动化零覆盖**。整段包在 `#if ... && defined(ESP_PLATFORM)` 内，宿主构建 `ESP_PLATFORM` 未定义 ⇒ 编译排除；`host_stubs` 无 `esp_wifi.h`；测试文件内 `wifi_stop\|g_stop\|stop_call` grep **0 命中** | 加 `esp_wifi.h` 桩 + `g_wifi_stop_calls` 计数器，断言 SOLO=1 / DUET=0 / SWARM=0 | QA#3 |
| **8** | 🟠 | 测试覆盖 | `main/nest_world_rhythm.c` | **麦克风重试逻辑零断言**：`MIC_RETRY_MS 2000` / `MIC_REFUSE_LIMIT 5` / `s_mic_refusals` 在 `scripts/` 下无任何测试。这是修复"静默死房"的关键逻辑，改坏了没人知道 | 补断言：连续 5 次被拒 → UNAVAILABLE；第 4 次授权 → 计数清零；2s 节奏 | QA#4 |
| **9** | 🟠 | 安全 | `nest_time.c:66/42/31` | SNTP 无源认证（裸 `pool.ntp.org`，无 NTS）；结果**直接写进 PCF85063 RTC 持久化**；唯一校验是 `tm_year >= 2024` **无上界、无跳变检查**。配合 #2（可改写 Wi-Fi）⇒ 可长期把产品时间钉在任意值，影响节气/农历/日出日落全部派生视觉 | 加时间跳变门限（与 RTC 或上次同步值比对）；校验加下界之外的上界 | 安全官 #5 |
| **10** | 🟠 | 安全 | `nest_espnow.c:93/120-128` | ESP-NOW 广播 `peer.encrypt = false`；线格式只有 `'P''N'version` 三个魔数字节，**无设备身份、无 nonce、无 MAC/MIC** ⇒ 第三方可伪造控制帧。（缓解事实：Nest 侧只注册 send cb 未注册 recv cb，风险落在下游蝴蝶固件） | 若蝴蝶支持则启用 `esp_now_set_peer_key` + PMK 并加 nonce/序号；否则在上线文档明确"ESP-NOW 控制面明文可被近场伪造"为已知限制 | 安全官 #6 |
| **11** | 🟠 | 安全/可追溯 | `nest_wifi_ui.c:68-77`、`nest_wifi_prov.c:909-920` | **文档承诺已缓解、代码未实现**：P3 §2.8 的 S1 已落地，但 **S2**（一次窗口只允许 1 个客户端完成 1 次凭据写入，写完立刻停广播）与 **S3**（连接可见）**未落地** —— `wf_view_t` 七值枚举里没有"手机已连上"视图，无任何消费 `s_client_connected` 的 UI 路径；join 失败后 `s_adv_stop = false` 广播继续开到 180s。⇒ 验收用例 V24/V25 会红 | 要么补实现，要么**正式撤销 S2/S3 并在文档写明残留风险**——不能让文档声称已缓解而代码没有 | 安全官 #13 |
| **12** | 🟠 | 安全/规范 | 代码 5 处：`nest_espnow.c:53`、`nest_player.c:238/459/542`、`nest_audio_source.c:160`、`nest_mic.h:44`；注释 5 处；`sdkconfig:1030` | `portMAX_DELAY` **共 10 处 = 5 处代码 + 5 处注释**（口径经安全官订正，我初稿的「5 处」漏了注释与 `nest_mic.h:44`），违反 AGENTS.md §6.2；`CONFIG_COMPILER_STACK_CHECK_MODE_NONE=y`（无栈金丝雀）而 `CONFIG_ESP_MAIN_TASK_STACK_SIZE=3584` 很紧 ⇒ 栈溢出只能靠 Guru Meditation | 改有界等待 + 降级分支；开 `STACK_CHECK_MODE_NORM`；用 `uxTaskGetStackHighWaterMark` 复核；**属存量违规，非本批次引入** | 安全官 #12/#14 |
| **13** | 🟠 | 安全 | `nest_wifi_prov.c:190/669-696`；`nest_ble_central.c:66-89/350-365` | ① 特征 `9f7d0013`（当前 SSID）flags 仅 `READ`，**任何连上的客户端无需鉴权即可读出设备所在网络名**，为近场侦察/evil-twin 提供输入；② 蝴蝶发现只按名称前缀 `PAPILLON-` 或 UUID 匹配，**无白名单无身份校验**，`AUTO_CONNECT_FIRST` 打开时会自动连上第一个匹配者 ⇒ 伪蝴蝶可被接入 | SSID 特征加 `_READ_ENC`；评估"已配对白名单 + 用户确认"，至少在 `maybe_connect_first` 前要求显式配对确认 | 安全官 #7/#8 |
| **14** | 🟠 | 并发/R6 | `nest_wifi_ui.c:695-720`、`app_main.c:688`、`nest_lcd.c:485-500/516` | **本次的 R6 修复只是名义生效**。一次点击拆成 decide(锁内)/perform(解锁)/apply(锁内)，但 `nest_wifi_ui_touch()` 经 `touch_dispatch_timer_cb()`（`lv_timer`）**跑在 LVGL 任务上**，而 `lvgl_task()` 已递归持有 `s_lvgl_lock`；`nest_lcd_unlock()` 只减一次计数，外层仍持有 ⇒ `perform_action()` 期间渲染循环依然被 NVS 写 / Wi-Fi connect 阻塞，整屏仍卡 | 方向正确（`session_start_radio()` 不再直接调 `set_view()` 是实质改进），但注释声称的"解锁执行"名不副实：要么把点击派发搬回 app task 队列，要么把注释改为"缩小了临界区" | 代码审查 M1 |
| **15** | 🟡 | 文档/基线漂移 | `AGENTS.md` §9、`run_host_tests.sh` | 基线"**15 suites**"已过期，**实际 20**；`nest_rhythm_flight` 记"128,499"实测 **128,501** | 更新 AGENTS §9 与基线表述，否则后人会用错阈值判回归 | QA#5 |
| **16** | 🟡 | 可追溯性 | `sdkconfig:816` | `CONFIG_APP_COMPILE_TIME_DATE=y` ⇒ 全清重建产物与既有产物**长度一致但 71 字节不同**（差异散布全文件，`cmp -l` first=112 / last=2964431）。**发布件无法用哈希回溯到某次构建** | 发布前必须归档**二进制本体**并记 commit sha + 构建时间，不能靠重编复现 | QA#6 |
| **17** | 🟡 | 防回归 | 全仓 | **SoftAP 删除没有任何构建级/测试级断言防回归**。好消息：残留为 0（`softap\|network_provisioning\|wifi_prov_mgr\|protocomm` 在 main/ scripts/ CMakeLists.txt sdkconfig.defaults 中 **0 命中**）。坏消息：AGENTS §4 三条 grep 不覆盖 SoftAP，谁把它加回来都不会红 | 加一条 grep 断言（成本极低） | QA#7 |
| **18** | 🟡 | 产品风险 | `nest_wifi_prov.h` | **配网只剩微信小程序 BLE 一条，零兜底**。小程序不可用/手机不在/BLE 异常 ⇒ 设备永久无法入网且无恢复入口；叠加 #1 后，进过一次 MUSIC/RHYTHM 再配网还会静默失败 | 需负责人明确接受；建议至少加"配网失败可诊断"的串口/UI 反馈 | QA#8 |
| **19** | 🟡 | 存量残留 | `nest_wifi_ui.c`、`CMakeLists.txt:64`、`app_main.c:591/611` | 旧自建配网 UI（AP 列表 + 软键盘）**仍在编译并接线**，AGENTS §9 已标"与 §4.1/H5-a 冲突、L3→L0 直连"。它调 `nest_wifi_connect_saved()` ⇒ 同样受 #1 影响 | 上线前确认它不会成为用户可触达的死路 | QA#9 |
| **20** | 🟡 | 注释/几何 | `nest_world_nature.c:406` vs `:404` | `#define NATURE_TILT_MAX_PX 50`，注释却写 "24 px at full scale ... 132 + 24 = 156"。按 50 算 `132+50=182 > 180` ⇒ **外圈粒子被圆屏裁掉**。违反 AGENTS.md §10.4「注释里的数字必须真实」 | 确认设计值；改注释并加 `132 + MAX + 粒子半径 <= 180` 边界校验 | 代码审查 M2 |
| **21** | 🟡 | 产品变更登记 | `nest_world_nature.c:186/955-966/1388` | NATURE 候语从「每日首次进入 + 停留 3.2s」改为「**每次进页 + 停留 60s**」（`HINT_HOLD_MS 3200→60000`，`hint_day` 每日门控被 `hint_pending` 取代）。FROZEN §6.2 语义被改写，**未见 TD 登记**；`hint_day` 已成死字段 | 确认是否有用户授权，登记或回退；顺手删 `hint_day` | 代码审查 M3 |
| **22** | 🟡 | 门禁/未闭环常量 | `app_main.c:1176-1210`、`nest_motion.c:35-36/75` | ① 新增 IMU「拿起唤醒」玩法，**代码自述为"本版偏离，需 team-lead 回写手册 §4.1"** —— 上线前必须回写或回退；② `accel_one_g_lsb` 默认 **4096** vs 实测 **7986**（差 2 倍），探针 default y 时会覆盖，**一旦关探针则所有阈值整体偏 2 倍** | 回写 §4.1；出厂若关探针，把默认值改成实测值或加 TODO 守卫 | 代码审查 M4 |
| **23** | 🟡 | 出厂配置 | `Kconfig.projbuild:114-116` | `CONFIG_PAPILLON_NEST_IMU_PROBE` **default y**，而 help 自述"硬件查清并标定完成后建议关掉"。开机多约 1s | 出厂固件改 `default n`，或在 `sdkconfig.defaults` 显式关掉 | 代码审查 M5 |
| **24** | 🟡 | 注释自相矛盾 | `nest_beat.c:146-170` vs `:205-209` | 结构体注释论证「**为什么不用**两个低通相减」，而 `spectrum_design()` 上方仍写「The bands are formed by **subtracting** two low-pass outputs」。实际实现是三段独立 LP/BP/HP（`:260-290`），后者是陈旧注释 | 删掉/改写 `:205-209` | 代码审查 M6 |
| **25** | 🟢 | 测试充分性 | `scripts/test_nest_rhythm_phase.c` | phase（L2 仲裁器）**无任何小时级纵向断言**，最长 2000 tick = 160s（测试注释自写 "after 160 s of silence"）。AGC 基线漂移、emotion dwell、ever-awake 占空在小时尺度无覆盖 | 补一条 ≥1h 长跑断言 | QA#10 |
| **26** | 🟢 | 测试充分性 | `scripts/test_nest_rhythm_orbit.c:372`、`test_nest_rhythm_layout.c:448` | orbit 的 24h 长跑用 **5 min 步长**（真实 tick 是 80ms）⇒ 采样间隙内瞬态过冲不可见；layout 用 `0..24h 步长 2h` ⇒ **缺 T29 §22 要求的 5min 采样点**，且用"开关长期项差分"而非真时间差分 | 补 5min 点；加粗粒度之外的抽稀全速段 | QA#11/#12 |
| **27** | 🟢 | 溢出/渲染 | `nest_ui.c:1076-1077`；`nest_world_rhythm.c:870-876`；`nest_mic.c:253` | ① uint32 毫秒比较，49.7 天回绕时一个周期异常；② `white_scale` 可达 ≈267 超出注释声明的 256 上限，LVGL 不裁剪会放大到超过 136px box 被裁边；③ mic 注释仍写 "4 desc x 240 frames x 8B = 7680B"，实际已改 **160**（5120B） | 改 `(int32_t)(now - next) >= 0`；上板目视确认白蝶；注释改 160/5120 | 代码审查 M7/M8/M9 |
| **28** | 🟢 | 并发 | `nest_world_rhythm.c:599-600`、`nest_world_nature.c:399-400` | 跨任务共享 `s_tilt_in_x/y` 未加 `volatile`。16-bit 对齐写在 Xtensa 上原子，风险低 | 与既有 `nest_world_*_disturb` 写法保持一致 | 代码审查 M10 |

### 🔎 补遗：第二轮发现（上板准备阶段，2026-10-17）

| # | 严重度 | 类别 | 位置 | 问题描述 | 处置 |
|---|--------|------|------|---------|------|
| **29** | 🟠 | 文档/判据失效 | `docs/PLAN/H7_实测判据表_2026-10-11.md:33`（锚点 B） | **H7 判据表的锚点 B 记错，导致整表阈值失效**。文档写 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384`（16 KB），实测 `sdkconfig:2482` 与 `sdkconfig.defaults:112` 均为 **1024（1 KB）**——该值是 `sdkconfig.defaults:89` 起带实测依据**主动下调**的，属有意变更。⇒ M1 的「≥16 KB 证伪」、M2 的「40 KB = 56−16」、M3/M4 的灰区下界共 **15 处**阈值全部推导错误 | 已派调查员按明确规则重算（下界门槛取 `max(B, D) = 4 KB`；预期回收量取 `A − B = 55 KB`；锚点 C 的 32 KB 不动）。**AGENTS.md §6.1 的 16384 已由我改为 1024 并加连带影响警告** |
| **30** | 🟠 | 判据连锁后果 | 同上 `:283` | **M2 的「证实」门槛由 40 KB 抬到 55 KB** ⇒ 现有任何 H7 数据都**更不容易**达到「证实」档 ⇒ `NEST_COEX_WIFI_STOP_ALLOWED` **更不应被视为已达解锁判据**。这反过来**加强**了对 #1 走「回退宏」路线的支持 | 已作为决策依据记入 H7 文档 |
| **31** | 🟡 | 事实修正 | `AGENTS.md:256`、`:265` | 同上的旧值 16384 记载点。按 AGENTS §2 事实源优先级（配置第 6 级高于本文件第 5 级），属**本文件滞后，不是配置错误** | **已由我修正**（改为 1024 + 推导说明 + 「引用 16 KB 前先回本节核对」警告） |
| **32** | 🔴 | 内存/可用性 | 板上实测稳态 `max_blk = 10752`；锚点 C 要求 >31 KB | **稳态下 BLE 掉线即不可重建**。实测 `max_blk` 仅 **10.5 KB**，而 BLE controller 重建需要 **>31 KB 连续块**（`app_main.c:697` 实测：`BLE_INIT: hci inits failed`）。且这是**最轻场景**（未进音频页、未连任何蝴蝶）。叠加「配网只剩 BLE 一条、零兜底」(#18) ⇒ BLE 一旦掉线，设备**既无法重新配网也无法重连蝴蝶** | M3 是 `MAX_SLOTS=9` 唯一的内存保护闸，其判据必须坐实；上调 M3 优先级至 M1 之前；考虑下调 `MAX_SLOTS` 或为 BLE 预留常驻块 | QA 板上实测 + 安全官复核 |
| **33** | 🟠 | 文档 | `AGENTS.md` §6.1 | 该节「Wi-Fi 建链前内部约 117 KB / max_blk 73 KB，关联后约 61 KB / max_blk 31 KB」与 2026-10-17 实测（`internal ≈ 18 KB / max_blk ≈ 10.5 KB / dma ≈ 11.4 KB`）**对不上**，差异原因未定 | **已在 AGENTS.md 加「引用前必须重测」警告**（未擅自覆盖硬数字，避免二次错误）。差异原因待核 | QA 实测 |
| **35** | 🟠 | 安全/DoS | `sdkconfig:984`（`AUTO_CONNECT_FIRST` default y）；`nest_ble_central.c:77,83,358,412-433,435-441,599`；`nest_device_store.c:43-51`；`sdkconfig.defaults:12-14` | **唯一配网通道可被近场攻击者持久拒绝（DoS），重启不恢复**。六环全验：① 发现即自动连接无需确认；② 对端零身份校验（只比 `PAPILLON-` 前缀或 UUID）；③ **槽位门限错配**——固件按 `MAX_DEVICES=9` 判断，NimBLE 实际 `MAX_CONNECTIONS=4`，且**无任何逻辑为配网手机预留槽位**；④ 锁死是项目已知的（`sdkconfig.defaults:12-13` 原文："At 3, two butterflies already lock the mini program out of the GATT server."）；⑤ **攻击窗口不止 180 s**——扫描常驻，且 store 按**地址**索引 ⇒ 单台设备**轮换 BLE MAC 即可占满 9 个槽**；⑥ 拒绝持续到重启且复发（叠加 #32）。**净结果：一台会轮换 MAC 的 ESP32 就能让用户永远配不了网，换 Wi-Fi 即彻底失去入网能力** | ① 为配网预留 1 个槽位（门限改 `MAX_CONNECTIONS - 1`）；② 门限统一用 `MAX_CONNECTIONS` 而非 `MAX_DEVICES`；③ 蝴蝶侧白名单，不自动连未确认设备；④ 配网窗口开启期间暂停自动连接 | 安全官 F-18 |
| **33b** | 🟡 | 文档 | `H7_实测判据表:34`、`:411` | 锚点 C 的出处引用漂移：引 `app_main.c:697`，实际已移至 **`app_main.c:811-815`**（`app_main.c` 本批次改动导致行号整体后移）。**值 32 KB 仍有效**（controller 物理分配需求，不依赖 `ALWAYSINTERNAL`，不受锚点 B 失效牵连） | 已转调查员一并订正 | 安全官 | `nest_audio_source.c:196-214`；`nest_world_rhythm.c:1075-1085`；`nest_rhythm_phase.c`（`phase_reset()` 把 mic 健康初始化为 OK） | **mic 重试机制漏掉「授权后被撤销」**。`nest_audio_source_request()` 只入队就返回 `ESP_OK`；真正开麦在 `apply_request()`，失败时撤销授权并打 `MIC granted but capture would not start`（`:135-143`）。而 `poll_mic_health()` **只在 `err != ESP_OK` 时 `++s_mic_refusals`** ⇒ 计数恒为 0 ⇒ `MIC_REFUSE_LIMIT(5)` 永不触发 ⇒ `MIC_UNAVAILABLE` 永不置位。同时 `phase_reset()` 把 mic 健康初始为 OK ⇒ **页面既不显示「麦克风不可用」，`frames` 又是 0、蝴蝶全静止 —— 正是手册 §8.6 要防的静默死房** | 把「请求返回成功但下次 poll 时 `nest_audio_source_current()` 仍不是 MIC」也计为一次 refusal（约 3 行）。**独立于 A/B 之争，必须修** | 代码审查 B3 |

**P0-1 已在板上完成首轮验证准备**（2026-10-17）：

- ✅ 在板固件已备份：`release/papillon_nest_onboard_2026-10-17_a81e774.bin`（**3,145,728 B**）
- ✅ 已成功烧录当前固件并挂 monitor，抓到 **150 s / 503 行** 启动日志
- ✅ **「开机即 stop」不成立** —— 排除了我先前担心的更糟路径（若开机就 stop，定级会更高）
- ⬜ **#1 本体仍未复现**：需物理触屏进 RHYTHM 停 30 s 再退出，**自动化做不到，必须有人在板边**

### 板上实测原始数据（QA 实测，`heap[run]` 打点）

```text
I (7280) wifi: got ip                                          ← Wi-Fi 已关联
I (7848) heap[run] internal=17187 max_blk=10752 dma=11303      ← 关联态采样
I (8349) heap[run] internal=17523 max_blk=10752 dma=11359      ← 断开后采样
```

| 量 | 实测 | 含义 |
|---|---|---|
| 关联态 `dma` | **11,303 B** | mic 实占 **6,752 B** ⇒ **装得下**，余约 4.5 KB（样本 1 次，且采样时 mic 未在跑） |
| `Δdisconnect` | **≈ +56 B ≈ 0** | 第二次独立观测，坐实「`esp_wifi_disconnect()` 释放 0 字节」 |
| 稳态 `max_blk` | **10,752 B（10.5 KB）** | ⚠ **远低于** BLE controller 重建所需的 **>31 KB 连续块**（锚点 C） |

> 引用限定：`dma=923` 这个数**不予引用**（全仓 `docs/PLAN/*.md` 检索 0 命中，无可复跑出处）。上表三条均带「单点观测、非 M1 闭环」限定。

> **#32 的证据强度必须如实标注**（安全官主动标注，我采纳）：「BLE 重建需 >31 KB」是从**初始化期**的 `BLE_INIT: hci inits failed` **外推**到重建期的**推断**，**不是实测的重建失败**。外推方向正确（controller 对连续块的需求不因 init/re-init 而变），但**后续若有人拿它去裁 `MAX_SLOTS=9`，要清楚那是裁在一个推断上**。

### 为什么 #35（F-18）的实际危害高于 #1（F-16）

| | #1（F-16） | #35（F-18） |
|---|---|---|
| 触发者 | 用户自己进音频页（无意） | **攻击者在场即持续** |
| 后果 | Wi-Fi 失效 ⇒ 校时/配网哑掉 | **连写入凭据的机会都没有** |
| 重启能否恢复 | **能** | **不能**（且重启后 `maybe_connect_first` 立刻再次占满） |
| 打击对象 | Wi-Fi 通道 | **唯一的入网通道**（SoftAP 已删，零兜底） |

两者是同一条通道上的两个后果：#1 是「被写入恶意凭据」，#35 是「连被写入的机会都没有」。

### ✅ 本轮确认通过的项（附证据，可独立复核）

| 项 | 结论 | 证据 |
|---|---|---|
| **构建** | 全清重建 EXIT=0，1622 target，**compiler warning = 0** | `grep -c 'warning:' = 0`（唯一 WARNING 是 bash 补全过程噪声） |
| **产物体积** | `wc -c` = **2,964,432 B**，factory 余量 **12,465 KB / 81.15%** | 与 `check_sizes` 报的 0x2d3bd0 一致 |
| **宿主测试** | **20 suites / 0 failed**；coex 126/0、layout 130,920、flight 128,501、phase 1,837、orbit 6,398 全与基线一致 | `bash scripts/run_host_tests.sh` |
| **分层自检** | AGENTS §4 三条 grep：`A=[] B=[] C=[] LAYER CHECK OK` | 实跑 |
| **SoftAP 删除干净度** | 残留符号 **0**；SRCS ↔ 磁盘 **0 缺失 0 孤儿**；`managed_components` 只剩 `lvgl__lvgl` | 多轮 grep + 双向比对脚本 |
| **分层 R1/R2/R5** | 三条 grep 全部输出为空；7 个 L1 头只 include C 标准库 | 实跑 |
| **R3（HAL 不反向借用）** | `nest_imu_qmi8658.c` 全程走 `nest_i2c_*`，零 `i2c_master_*` 直调 | grep |
| **R6（新 RHYTHM 路径）** | `nest_world_rhythm/nature`、`nest_music` 均 **0 处** `nest_lcd_lock`/`nvs_`/`i2c_`/`i2s_`（锁内）；IMU I2C 采样在 app task 主循环 | grep 实测 |
| **纯 C11** | 无 `.cpp/.cc/.hpp`、无 `class/new/template`、无 VLA、无新增 `portMAX_DELAY` | 全仓扫描 |
| **内存安全** | `nest_papillon_protocol` / 凭据重组 / `nest_device_store` 边界检查完整；全仓 `strcpy/strcat/sprintf/gets/sscanf/atoi` **零命中** | 逐行核对 |
| **日志不泄密** | 全仓 `ESP_LOG` 与 password 值同现**零命中**；唯一相关行打长度不打值 | grep |
| **180s 窗口续命漏洞** | **已修好**（`nest_radio_coex.c:65` 唯一墙上时钟，断连/join 失败不再重置已用时间） | P3 §2.8 S1 要求项 |
| **配网广播默认关闭** | `s_mode` 静态初值 false，需用户点图标→开面板→点通道才起，**攻击面非常开** | `app_main.c:575-578` |
| **NVS 写入** | 仅 3 处、全事件驱动非常驻、失败有 `ESP_LOGW` 降级 | grep |
| **可降级外设** | IMU/SD/RTC/音频/触摸无 `ESP_ERROR_CHECK` | grep 实测 0 |

---

## ⛔ 阻塞项清单（上线前必须关闭）

| # | 阻塞项 | 卡在哪 | 关闭条件 |
|---|---|---|---|
| **P0-1** | `esp_wifi_stop()` 无对称 `esp_wifi_start()` | 默认路径必触发，静默打掉**校时 + 配网**两条功能 | 二选一：① 回退 `NEST_COEX_WIFI_STOP_ALLOWED=0`（需上板实测"Wi-Fi 关联状态下开麦成功"）；② 在 `nest_wifi.c` 收口 `suspend()/resume()` 并同步维护 `s_wifi_started`。**验收判据**：「开机 → RHYTHM 30s → 退出 → 配网」日志必须出现 `nest_wifi: reconnecting saved network` 之后跟 `GOT_IP` |
| **P0-2** | 配网 GATT 零鉴权 + 链路 Just Works 无 MITM | 家庭 Wi-Fi 密码空口明文裸奔 | 特征加 `_WRITE_ENC`/`_READ_ENC` + `sm_sc=1` + bonding/mitm + `SM_LVL≥2`；**先统一 `sdkconfig:1171` 与 `nest_ble_central.c:575` 的打架** |
| **P0-3** | 量产四门禁全关 | 物理接触 = 完全控制权 | 顺序不可颠倒：**关调试口 → Secure Boot + Flash Enc → 加 `nvs_key` 分区 + NVS 加密**。均为**单向 efuse，先线下验证恢复流程** |
| **P0-4** | 无 OTA 通道 | 前三条出货后无法修复 | **拍板**：补齐带验签 OTA，或正式接受"无现场升级"并写进产品说明与售后流程 |
| **P0-5** | 稳态 `max_blk` 仅 10.5 KB < BLE 重建所需的 31 KB（#32） | BLE 掉线即不可重建；配网只剩 BLE 一条零兜底 ⇒ 设备既无法重配网也无法重连蝴蝶 | 先坐实 M3 判据（它是 `MAX_SLOTS=9` 唯一的内存保护闸）；按结果决定下调 `MAX_SLOTS` 或为 BLE 预留常驻块 |

> **降级路径**：若本次「上线」= **内测 / 工程样机**（设备可经 USB 重刷、不在消费者手中），P0-2/P0-3/P0-4 可降为「书面接受 + 登记 `docs/PLAN/`」，仅 P0-1 保持阻塞。

**P0-1 修法裁定（我拍板，两轮后定稿）**：**走 B —— 补对称的 `esp_wifi_start()`，并把 stop/start 收口进 L0 `nest_wifi.c` 的 `suspend()/resume()`；L2 `nest_radio_coex.c` 改调它，不再直调 `esp_wifi_stop()`；`s_wifi_started` 与驱动真实状态挂钩。宏 `NEST_COEX_WIFI_STOP_ALLOWED` 保持 1 不回退。**

> **为什么不是 A（回退宏为 0）**：三条理由合流。
> ① **直接实测不支持 A** —— 2026-10-15 上板记录：不 stop 时 mic 任务直接 `ESP_ERR_NO_MEM` / `i2s_alloc_dma_desc failed`，该宏正是为绕开它才解锁的。产品评审员用「关联态 dma=11303 − mic 6752 ⇒ 余 4.5 KB」主张 A 可行，但那是**采样时 mic 未在跑、样本 1 次**的算术余量，不是实际开麦证明。
> ② **失败模式不对称的天平倒转** —— 「静默+不可修复必须让位于可见+可修复」这条原则我接受，但它成立的前提是 A 的失败态属小概率最坏情况；而按①，它是**预期情况**。RHYTHM 是旗舰功能，「可见地不可用」在量产机上等于功能缺失。
> ③ **B 不引入内存风险** —— `start` 发生在退出音频之后，与 mic 不争内存。
> ⇒ **A 降级为已登记的备用方案**：若后续板上跑出「Wi-Fi `got IP` 未断 + `capture started` 同时成立」，可回退宏做简化（回退还能让 #5 门禁违反一并消失）。**但这需要证据，不是当下动作。**
理由是三条实测线索合流：① `nest_mic.c` 已把 5120 B staging 迁到 PSRAM，RHYTHM 页 `dma_free` 达 **2739 KB**，与 T32 §5.1「关联态能开麦」的记载同源；② 补遗 #30 说明 H7 的解锁判据本来就**没达到**，回退宏反而让 #5（门禁违反）一并消失；③ A 的代码是**净减**，B 是净增且要在 coex 与 wifi 两侧维护 `s_wifi_started` 一致性。
⚠ 但 T32 §5.1（mic 起在 14193）与 §5.2（`run->init` 在 9403）**两段互斥**——一个数说关联态能开麦、一个数说 Wi-Fi 先停了。在重跑裁决之前**两个都不能单独当依据**，A 必须由板上实测确认（进 RHYTHM 开麦成功 + 45s 不崩）。

---

## 🔁 回滚预案

**关键约束**：分区表已改为 OTA 布局 `nvs / nvs_key(encrypted) / otadata / phy_init / ota_0 / ota_1`，但**本版不启用 OTA 功能** —— `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` 未开、`esp_ota_*` 传输未实现、不烧 efuse。⇒ **不存在 OTA 回滚，也不存在 bootloader 自动回滚。回滚 = USB-Serial-JTAG 重刷。**

1. **烧录前归档**：把当前在板的 known-good `papillon_nest.bin` 存到 `release/`，记 git sha + 构建时间。**因产物不可字节复现（#16），必须存二进制本体，不能靠重编。**
2. **回滚动作**：`ERASE=0 bash scripts/flash_v6_0_2.sh`（常规重刷不擦 NVS，凭据/配对不丢）；分区表变更时才 `ERASE=1` 全擦。
3. **烧录物理前提**：本板 USB-C 直连 ESP32-S3 原生 USB Serial/JTAG，**软件复位拉不进 ROM 下载模式**，必须手动：按住 BOOT(GPIO0) → 点 EN/RESET → 约 1s 后松 BOOT。
4. **回滚触发线**：H7 M1/M2 落"证伪"或"灰区"、P0-1 复现、RHYTHM 1h 长稳出现复位。
5. **人力约束**：无现场 OTA ⇒ 发布窗口内**必须有人在板边、有 USB 线**。
6. **长期方案（非阻塞）**：OTA 两段门禁 —— 本版「分区已就位（`ota_0/ota_1` + `otadata` + `nvs_key` 占位）」已完成；后续「`esp_ota_*` 带验签传输 + anti-rollback 版本号语义」仍待 P0-4 拍板，且必须排在 Secure Boot + 验签之后（避免版本号推进、验签没跟上 ⇒ 降级保护失效）。改分区表要全擦，本次已执行。

---

## ✅ 行动清单

| # | 行动 | 负责方 | 紧急度 | 期望完成 |
|---|------|--------|--------|---------|
| 1 | **修 P0-1**：先上板实测"Wi-Fi 关联状态下开麦成功"；成立则回退 `NEST_COEX_WIFI_STOP_ALLOWED=0`，否则在 `nest_wifi.c` 收口 `suspend()/resume()` 并同步 `s_wifi_started`。同批处理 #6（group_mode 快照） | 固件 | **P0** | 上线前 |
| 2 | **修 P0-2**：配网三特征加 ENC flags + `sm_sc=1` + bonding/mitm + `SM_LVL≥2`，并统一 `sdkconfig:1171` 与 `nest_ble_central.c:575` | 固件 + BLE | **P0** | 量产前（内测可书面接受） |
| 3 | **修 P0-3**：按序烧 efuse —— 关调试口 → Secure Boot V2 + Flash Enc → `partitions.csv` 加 `nvs_key` + NVS 加密。线下先验证恢复流程 | 量产工艺 | **P0** | 量产前（不可逆） |
| 4 | **裁定 P0-4**：OTA 做还是不做，拍板并写进产品说明 | 产品 | **P0** | 上线前 |
| 5 | **H7 M1/M2 出数**（#5），否则书面裁定"以功能实测替代数值判据"；同时补 #7 的 SOLO/DUET/SWARM 测试桩 | QA + 固件 | P1 | 上线前 |
| 6 | **修 #11**：P3 §2.8 的 S2/S3 要么补实现要么正式撤销 —— 不能让文档声称已缓解而代码没有（V24/V25 会红） | 产品 + 固件 | P1 | 上线前 |
| 7 | **补测试**：#8 麦克风重试断言、#25 phase 小时级长跑、#26 orbit/layout 的 5min 采样点；#17 SoftAP 防回归 grep 断言 | QA | P1 | 上线前 |
| 8 | **修 #14**：R6 修复名不副实 —— 点击派发搬回 app task 队列，或改注释为"缩小了临界区" | 固件 | P1 | 上线前 |
| 9 | **文档与产品登记收口**：#15 基线 15→20、#21 NATURE 候语变更登记、#22 IMU 拿起唤醒回写手册 §4.1 或回退、#23 出厂关 IMU 探针、#16 发布件归档二进制本体 | 固件 + 产品 | P2 | 上线前 |
| 10 | 顺手带上纯注释项：#20（50 vs 24 px）、#24（band 注释矛盾）、#27（mic 160/5120） | 固件 | P2 | 随批 |
| 11 | **修 #34（B3）**：`poll_mic_health()` 把「授权后被撤销」计入 refusal —— 当前该机制完全失效，撞上就是手册 §8.6 明令要防的静默死房 | 固件 | **P1** | 上线前 |
| 12 | **处置 #32（BLE 不可重建）**：把 M3 优先级提到 M1 之前并坐实判据；据此决定 `MAX_SLOTS` 是否下调 | 固件 + 产品 | **P1** | 上线前 |
| 13 | **#33 复核**：`AGENTS.md` §6.1 的 117/61 KB 与实测 18 KB 对不上，查清口径差异后回填 | 固件 | P2 | 上线前 |
| 14 | **✅ 分区表改造已完成**：`partitions.csv` 改为含 `nvs_key` + `otadata` + `ota_0`/`ota_1` 的 OTA 布局（本版只占位不启用），`gen_esp32part.py` 校验通过、无重叠。**剩余部署动作**：先跑完稳态 monitor，再 `ERASE=1` 全擦重刷上板（非代码改动） | 主理人（已落地） | 已完成 | — |

---

## 📋 上板实测必验清单

### H2（IMU 门禁）—— 未闭环
- [ ] `nest_imu_probe` 上板跑出 **`GO`**（WHO_AM_I=0x05 + 连续 3 次 ACK 稳定 + **带阴性对照**）
- [ ] **1g 量程标定值回填**（`nest_motion.c`/`nest_imu_qmi8658.c` 阈值全标 `TODO(H2)`，共 17 处）
- [ ] 静置 / 拿起·轻倾 / 放回三态区分度（**只看模长会漏掉纯旋转的"轻倾"**）
- [ ] 20Hz 轮询下 tilt→play 响应时延可接受
- [ ] 确认出 `GO` 之前**姿态未接到任何视觉行为**（AGENTS §2 硬性）

### H7（板级射频并发/内存）—— 判据表 `docs/PLAN/H7_实测判据表_2026-10-11.md`（779 行，路径已核实）
- [ ] 先跑 `h7_noise()` 测噪声 spread `N`，所有 4KB 阈值替换为 `max(4KB, N)`
- [ ] **M1**：Δdisconnect ≤ 4KB ⇒ 证实"释放 0 字节"
- [ ] **M2**：Δstop ≥ 40KB **且** 5 轮 `|free(final)-free(base)|` ≤ 4KB **且** stopped 序列不单调下降
- [ ] **M2-新增（P0-1 直接判据）**：SOLO stop 之后退出音频，Wi-Fi 能否恢复；恢复后 24h 校时窗口能否真正同步
- [ ] **M3**：满配蝶 + I2S0 TX 5min，max_blk ≥ 32KB、0 复位、0 NO_MEM（⚠ B1 阻塞：固件连不到 9 只，可退化为 N 只并注明）
- [ ] **M6**：AUDIO + PROVISIONING 同时 5min，0 复位 + 0 次 `i2s write` 警告（⚠ B2 阻塞：UI 走不到该场景，需临时改 2 处）
- [ ] **M5**：NimBLE 实际内部 DRAM 占用 vs Wi-Fi 的 56KB

### RHYTHM V3.1 收口
- [ ] 进 RHYTHM：mic 起、`frames` 递增、状态机 `CONNECTING→AWAKENING→FADE_OUT`
- [ ] 彩蝶 `WAKE/EXPLORE/RETURN` 响应节拍
- [ ] **人为让首次音频源申请被拒，验证 2s×5 次重试真的能恢复**
- [ ] **RHYTHM 常驻 ≥1h 长稳**（S1 世界不睡）：0 复位、内部 DRAM 无单调下降
- [ ] T29-06 真机标定：所有 `UNVERIFIED` 数值回填

### 配网（SoftAP 已删，只剩 BLE）
- [ ] 微信小程序 BLE 配网端到端 —— **冷启动**一种前置
- [ ] 微信小程序 BLE 配网端到端 —— **进过一次 MUSIC/RHYTHM 之后**再配网（P0-1 实测替补）
- [ ] 配网成功后 24h 校时窗口真正同步成功

---

## ✅ 发布检查清单

| 状态 | 项 |
|---|---|
| ✅ | 全清构建通过（EXIT=0，1622 target） |
| ✅ | compiler warning = 0 |
| ✅ | bin = 2,964,432 B，分区余量 12,465 KB / 81.15% |
| ✅ | 20 suites / 0 failed，无回归（coex 126/0 与基线一致） |
| ✅ | AGENTS §4 分层自检 `LAYER CHECK OK` |
| ✅ | SoftAP 残留符号 = 0 |
| ✅ | 内存安全（协议/凭据/设备存储边界检查完整，零危险函数） |
| ✅ | 日志不打印密码 |
| ⛔ | **P0-1 修复或书面接受（阻塞）** |
| ⬜ | P0-2 配网鉴权（量产前） |
| ⬜ | P0-3 量产四门禁（量产前，不可逆） |
| ⬜ | P0-4 OTA 决策（分区占位已完成；完整带验签 OTA vs 接受无现场升级 仍待拍板） |
| ⬜ | H7 M1/M2 出数 |
| ⬜ | H2 IMU 探针出 `GO` |
| ⬜ | H7 M3 / M6 |
| ⬜ | 配网端到端（含"进过音频页后"） |
| ⬜ | RHYTHM ≥1h 长稳 |
| ⬜ | 发布件归档二进制本体 + sha/时间 |
| ⬜ | README/CHANGELOG 与 V3.1 对齐（AGENTS §11 已标 README 滞后） |

---

## ⚠️ 待完善 / 已知局限

- **主体为静态审查 + 宿主测试 + 配置核对 + 一轮板上启动日志实测**。H2（IMU）、H7（板级射频并发/内存）两个硬件门禁仍**未闭环**，本报告不对真实硬件行为背书。
- **#1 本体未复现**：需物理触屏进 RHYTHM 停 30 s 再退出，自动化做不到。**P0-1 的修复目前只有静态证据支持，缺闭环验证。**
- **板上数据均为单点观测**：`dma=11303` / `Δdisconnect≈+56 B` / `max_blk=10752` 各只采到 1–2 次，且 `dma` 采样时 mic 未在跑。三条都**不构成 M1 闭环**，只作为方向性证据使用。
- **一处数据已被拒绝引用**：QA 提到的 `dma=923` 全仓 `docs/PLAN/*.md` 检索 0 命中、无可复跑出处，安全官拒绝替其背书，**本报告不引用**。这条本身是本轮纪律的正面示范。
- **本轮我（主理人）有一条被推翻的判定**，如实记录：初版「板不在位」是误传（zsh 下 `ls /dev/cu.usbmodem* /dev/cu.wchusbserial*` 第二个 pattern no-match 会整条命令中断并输出"未找到"），实际板一直在位且已完成备份/烧录/监控。另「M2 门槛 40→55 KB」也已被 QA 用「同轮取数」论证推翻并撤回。
- **微信小程序侧不在本仓库**，配网端到端的安全性（小程序如何保管/传输 Wi-Fi 凭据）**本次未审计**，需验收时单独确认（OWASP IoT #3）。
- **微信小程序侧不在本仓库**，配网端到端的安全性（尤其是小程序如何保管/传输 Wi-Fi 凭据）**本次未审计**，需在验收时单独确认（对应 OWASP IoT #3）。
- **未做 CVE 扫描**：ESP-IDF 6.0.2 / LVGL 9.2.2 版本较新且已锁定（`dependencies.lock`，LVGL 带 component_hash），但本仓库无组件漏洞扫描产物，建议上线前跑一次组件清单核对（OWASP IoT #5）。
- **未做模糊测试**：`nest_papillon_protocol` 的解析器虽经逐行核对判绿，但那是人工审计，非自动化 fuzz。Nest 侧未注册 ESP-NOW recv cb，实际接收面在下游蝴蝶固件上，风险边界不在此仓库。
- **产物不可字节复现**（`CONFIG_APP_COMPILE_TIME_DATE=y`），任何依赖"重编同一 commit 得到同一 bin"的验证方法都无效。
- **一处文档漂移待裁定**：`AGENTS.md §6.1` 写 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL = 16384`，`sdkconfig:2482` 实际是 `1024`。按 AGENTS.md §2 事实源优先级（配置第 6 级、本文件第 5 级）AGENTS 应更新，但该值是 `sdkconfig.defaults` 里带详细实测依据主动改的，**属 AGENTS 滞后，不是配置错误**。

---

## 🙋 分区表决策（已拍板 → 已落地）

**用户已于 2026-10-17 批准并指令 "分区表改成 OTA 布局"。代码改动已完成、`gen_esp32part.py` 校验通过；上板部署（ERASE=1 全擦重刷）待稳态 monitor 跑完后执行。**

| | 说明 |
|---|---|
| **落地区分表** | `nvs 24K / nvs_key 4K(encrypted) / otadata 8K / phy_init 4K / ota_0 4.5M / ota_1 4.5M`；16 MB Flash 末端仍余 ~6.9 MB 未分配（`partitions.csv` 已写入，无重叠/对齐错误） |
| **首启安全** | 无 `factory` 分区时，bootloader 在 otadata 为空（首启）直接 "trying OTA 0" 起 `ota_0`（`bootloader_utility.c:415`）；`idf.py flash` 无 factory 时烧到 `ota_0` ⇒ 不会变砖 |
| **本版只占位** | `nvs_key` 带 `encrypted` 标志但 sdkconfig 未开 NVS 加密；otadata 在但 OTA 传输未实现；不烧任何 efuse |
| **部署代价** | 需 `ERASE=1` **全擦重刷**（中断当前在板固件）；备份已就位 `release/papillon_nest_onboard_2026-10-17_a81e774.bin` |
| **后续决策仍待拍板** | 完整 OTA（带验签 `esp_ota_*` 传输 + 版本号语义 + anti-rollback）与"正式接受无现场升级"二选一，仍属 P0-4 未了；但**分区就位后该决策出货前可逆 → 不再构成召回风险** |

> 其余 P0（#1 补 `esp_wifi_start()`、#2 配网鉴权、#3 量产四门禁）已直接派修或给了明确裁定。

---

## 📚 成员产出索引

- **gstack-product-reviewer（产品评审员 / 代码审查）**：总体 🔴 不通过（1 个 P0）。7 个子视角全覆盖；确认删文件干净度、分层 R1/R2/R3/R5/R6、纯 C11、NVS、死代码**全部通过**；产出 B1/B2 阻塞项 + M1–M10 可延后项；给出 B1 的三种修法及成本排序。
- **gstack-security-officer（安全官 / OWASP+STRIDE）**：总体 🔴 不通过（量产门）。STRIDE 六面逐项结论 + OWASP IoT Top 10 对照表 + 15 条问题清单；明确区分「代码里有风险（A 类 7 项）」「配置未启用缓解（B 类 5 项）」「能力缺口（C 类 2 项）」；附量产门禁表（含 sdkconfig 实际值与行号、是否可逆）。
- **gstack-qa-lead（QA与发布）**：总体 🔴 No-Go（1 个阻塞缺陷）。亲自全清重建 + `wc -c` 核对 + 20 suites 实跑 + 分层自检实跑；产出 12 条问题清单、上板必验清单、发布检查清单与回滚预案；确认"相干性测试对小时级项盲"已基本关闭。

---

> 本报告由软件工坊 AI 协作生成，关键决策请由工程负责人复核。
