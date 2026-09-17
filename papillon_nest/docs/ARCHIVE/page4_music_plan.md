# Page 4 音乐播放器：SD / 在线双源方案

状态：方案设计（待评审）
前置阅读：`AGENTS.md`、`docs/development_plan.md`（第 4 页媒体阶段规划）

## 1. 现状与目标

当前 `main/nest_music.c`（660 行）是 LVGL music demo 的移植版：频谱、封面、控制按钮
全部是**视觉假数据**，音频输出未接线（README 已注明）。

目标：

1. 接通板载音频硬件，真实播放 SD 卡歌曲（MP3/WAV）。
2. 播放器页内可切换「SD 卡 / 在线」两种音源。
3. 两种音源都有**歌曲目录浏览**交互（列表、滚动、选播、当前曲目高亮）。
4. 不破坏现有页面流（滑动切页）、BLE/RTC/时间功能不受影响。

## 2. 硬件事实（V2 板）

来源：Waveshare Wiki（ESP32-S3-Touch-LCD-1.85C）内部硬件连接表 + 官方 Arduino 例程
（waveshareteam）+ 社区 ESPHome 配置（teason2021 gist，引脚出自官方例程）。

| 功能 | 器件 | 引脚 | 备注 |
|---|---|---|---|
| 音频解码 | ES8311 (DAC) | I2C 0x18，SDA=GPIO11 / SCL=GPIO10 | 与 RTC/QMI8658 共享现有 I2C 总线 |
| 音频采集 | ES7210 (ADC) | I2C 0x40 | 本方案不用，仅登记避免冲突 |
| 功放 | NS4150B | PA 使能 = GPIO15 | 播放前拉高，停止后拉低（防爆音） |
| I2S | — | MCK=GPIO2，BCK=GPIO48，WS=GPIO38，DOUT=GPIO47，DIN=GPIO39 | std 全双工 |
| TF 卡 | — | SD_D0=GPIO16，SD_CMD=GPIO17，SD_SCK=GPIO14，CS=EXIO3 | **建议走 1-bit SDMMC（无需 CS）**；SPI 模式 CS 在 TCA9554 上很别扭 |

引脚冲突核对：GPIO 2/48/38/47/39/15/14/16/17 目前工程均未占用（现有占用：QSPI 屏
46/45/42/41/40/21、背光 5、触摸 1/3/4、I2C 11/10、RTC INT 9）。无冲突。

SDMMC 1-bit vs SPI 的取舍：

- SDMMC 1-bit：只用 CLK/CMD/D0 三根线，默认 20MHz，吞吐远超 MP3 需求（~320kbps），
  且 `sdmmc_host` 不需要 CS 线 —— 绕开 CS 在 IO 扩展器上的麻烦。
- SPI：需要 CS，而 CS 在 TCA9554 上意味着每笔事务要 I2C 先行，不可接受。
- 结论：**SDMMC 1-bit 模式**，EXIO3 维持高电平即可（SPI 模式才需要拉低）。

## 3. GitHub 已验证项目调研

| 项目 | 是什么 | 验证度 | 对我们的价值 |
|---|---|---|---|
| waveshareteam 官方 Arduino demo | 本板官方例程：LVGL + ESP32-audioI2S-master，播放 TF 卡根目录 MP3 | ★★★ 官方，明确验证本板音频+SD+音乐 UI 可行 | 引脚与初始化顺序的权威参考 |
| schreibfaul1/ESP32-audioI2S | Arduino 音频库（~1.5k+ stars），MP3/AAC/FLAC/OGG/WAV，SD + HTTP 网络电台流 | ★★★ 海量用户 | HTTP 流式播放 + 解码在单芯片上跑通的事实依据；Arduino 库不能直接进 IDF 工程，只作参考 |
| chmorgan/esp-audio-player（组件库 v2.0.0） | ESP-IDF 原生组件：libhelix MP3 + WAV 解码、HTTP 流缓冲/自动重连、抽象流 I/O（文件/内存/HTTP）、状态机 | ★★★ esp-box 官方例程采用；组件库下载 60k+，周下载 ~900 | **架构蓝本**；但它是 C++ 组件，与 AGENTS「不引入 C++」约定冲突（见选型） |
| chmorgan/esp-libhelix-mp3 | 纯 C 的 MP3 解码组件（libhelix 移植） | ★★★ | 直接可用，规避 C++ |
| p4ku/ESP32-S3-Touch-LCD-1.85C-AI | 本板社区项目：SD 文件管理 + 网络电台（电台列表放 `/internet_stations.txt`） | ★★ 同款板 | 在线电台的交互与数据组织参考 |
| hochanh/ESP32BOX | 本板社区项目：SD + 音频 + LVGL 分页 | ★★ | 同上，二手验证 |
| teason2021 ESPHome gist | 本板 V2 的 ES8311 I2C 0x18 / I2S 引脚 / PA=GPIO15 确认 | ★★ | 引脚交叉验证 |

结论：**硬件路径和软件栈都已被反复验证**，没有探路风险；剩下的只是工程化集成。

## 4. 技术选型

| 方案 | 内容 | 优点 | 缺点 | 结论 |
|---|---|---|---|---|
| A（推荐） | 纯 C 自建：`esp-libhelix-mp3`（MP3）+ `esp_driver_i2s` + ES8311 初始化 + FATFS + `esp_http_client` 环形缓冲 | 完全符合 AGENTS 模块约定（nest_* 纯 C、薄头文件）；体积小可控；无第三方黑盒 | 解码循环、流缓冲、状态机要自己写（参考 esp-audio-player 的设计，量约 600–800 行） | ✅ |
| B | 直接引入 chmorgan/esp-audio-player | 现成状态机 + HTTP 重连 | C++ 组件，违反「不引入 C++」；依赖链较重 | 备选（若进度吃紧可破例） |
| C | Arduino-as-component | 可直接用 ESP32-audioI2S | 与 vendored LVGL9/自研 lcd_driver 冲突大，工程灾难 | ❌ |

ES8311 初始化两条路：

- 优先尝试 `esp_codec_dev` 组件（C 写的，支持 ES8311）；
- 若其 IDF v6.0.2 兼容性有问题，则按 esp_codec_dev 源码里的初始化序列手写
  （ES8311 上电配置约 20 个寄存器，社区已有多个裸机实现可抄，如 TuyaOpen 的
  `tdd_audio_8311_codec.c`）。

## 5. 架构设计

```
┌─ main/ (现有) ─────────────────────────────────────────────┐
│ nest_ui / nest_music(视觉)     nest_touch / nest_ble_*     │
└──────────────┬─────────────────────────────▲───────────────┘
               │ LVGL timer 轮询状态          │ 控制命令(播放/暂停/切歌/切源)
┌──────────────▼─────────────────────────────┴───────────────┐
│ nest_player  —— 播放器状态机 + 曲目库（纯 C，无 LVGL 依赖）    │
│   source: SD | ONLINE    playlist[]    current/pos/state    │
└──────┬──────────────────────────┬───────────────────────────┘
       │ 文件 I/O                  │ HTTP
┌──────▼────────┐        ┌────────▼─────────┐   ┌────────────┐
│ nest_sd       │        │ nest_netstream   │   │ nest_audio │
│ SDMMC 1-bit   │        │ esp_http_client  │──▶│ libhelix   │
│ FATFS + 扫描  │        │ 环形缓冲(PSRAM)   │   │ → I2S DMA  │
└───────────────┘        └──────────────────┘   │ → ES8311   │
                                                │ → PA GPIO15│
                                                └────────────┘
```

模块职责与约束（遵循 AGENTS 模块规则）：

- `nest_sd.c/.h`：挂载/卸载、扫描音频文件（`.mp3/.wav`，递归一层目录）、生成曲目列表。
  挂载结果（容量/失败原因）上报给 player。
- `nest_netstream.c/.h`：HTTP 拉流到 PSRAM 环形缓冲（参考 esp-audio-player：64KB 缓冲、
  低水位暂停解码、断流自动重连）。电台列表来源：`/sdcard/radio.json`（无则用内置默认）。
- `nest_audio.c/.h`：I2S std 通道 + ES8311 init + PA 开关 + 音量（ES8311 DAC 数字音量）。
  对上只暴露 `nest_audio_open/play_pcm/set_vol/close`。
- `nest_player.c/.h`：解码任务（独立 FreeRTOS task）、状态机
  `IDLE/LOADING/PLAYING/PAUSED/ERROR`、事件队列。**所有回调只 post 事件，不碰 LVGL**，
  UI 侧由 `nest_music` 的 lv_timer（现有 sec_timer 模式）拉取刷新——与 BLE→device_store
  的既有约定完全一致。

资源预算：

- RAM：文件/流缓冲、helix 帧缓冲全放 PSRAM（8MB Octal，目前基本闲置）；
  I2S DMA 描述符用内部 RAM。预计内部 RAM 增量 < 30KB。
- Flash：helix + FATFS + sdmmc + http 预计 +250~350KB，app 分区 15MB，当前 bin ~2.8MB，
  余量充足。
- CPU：helix MP3 44.1kHz 立体声实测约 20–40MHz（S3 240MHz 双核），
  解码任务固定到与 LVGL 不同的核（当前 LVGL 在哪个核需核对后指定 `xTaskCreatePinnedToCore`）。

## 6. UI / 交互设计（360x360 圆屏）

### 6.1 播放页（现有布局上的增量）

```
        「SD」 ● 「在线」      ← 源切换 chips，y≈78，左右分置
           歌名
           歌手
        ┌─────────┐
        │  封面   │ ← 点封面 = 打开目录浮层（与切歌手势不冲突：
        └─────────┘    判定 press 无拖动且命中封面圆区）
      ◀    ▶/⏸    ▶
        ──●──────
      1:23    3:45
```

- 源切换 chip：当前源高亮；点击切换时若正在播放 → 200ms 淡出 → 停止 → 载入新源
  曲目库 → 自动播第一首（SD）/显示缓冲状态（在线）。
- 在线源但 WiFi 未连：chip 短暂红闪 + 提示「无网络」，停在 SD 源。
- 播放中封面呼吸/脉冲动画保留；频谱 V1 先沿用 demo 数据，V1.x 可选接 helix 输出的
  简易能量值（每帧取 PCM 均值分到 60 条）。

### 6.2 目录浮层（新增）

- 触发：点封面；关闭：点浮层外圈或右上 ✕。
- 全屏半透明黑底（opa ~230）+ 圆内切列表区（约 300x260）。
- 顶部行：`‹ 返回` + 来源名（`SD 卡` / `在线电台`）+ 曲目数。
- 列表：`lv_list` 滚动，每行显示去扩展名的文件名 / 电台名；
  当前播放行用主题色（蓝紫 #7B8CF6）+ ▶ 标记高亮；点击行立即切播并浮层保持
  （再点外圈回播放页）。列表最多缓存 256 条。
- SD 曲目排序：字母序（V1 ASCII；中文文件名乱码风险见 §8）。
- 滚动手势在浮层内由列表消费，不触发左右切页（浮层打开时 nest_ui 的手势判定让位）。

## 7. 实施阶段

| 阶段 | 内容 | 验收 |
|---|---|---|
| M1 硬件打底 | nest_sd（挂载+扫描日志）+ nest_audio（I2S/ES8311/PA）+ 播放 SD 根目录单个 MP3/WAV | 串口日志看到挂载成功、喇叭出声、无爆音（PA 时序） |
| M2 播放器接管 | nest_player 状态机替换假数据；进度条/时间/切歌全部真实 | UI 与音频一致；暂停/恢复/上一首/下一首可用 |
| M3 目录交互 | 源切换 chips + 目录浮层 + SD 曲目列表选播 | 全交互闭环；切页手势不串扰 |
| M4 在线流 | nest_netstream + radio.json 电台列表 + 缓冲态 UI（LOADING 显示转圈/缓冲条） | 在线电台稳定播 10 分钟以上，断流自动重连 |
| M5 打磨 | 真实频谱（可选）、BLE 命令接入（小程序切歌/切源）、NVS 记忆音量与源 | 小程序可控 |

每阶段一次真机验证（AGENTS：BLE/显示/时序类改动须上机）。

## 8. 风险与开放问题

1. **IDF v6.0.2 组件兼容**：esp_codec_dev / esp-libhelix-mp3 声明的支持版本以 v5 为主，
   v6 下可能需要补丁。缓解：helix 是纯 C 算法库基本无感；ES8311 最坏手写初始化序列。
2. **中文字幕/文件名**：MP3 ID3 与 FATFS 长文件名的中文编码（GBK/UTF-8）问题。
   V1 明确只保证 ASCII 曲名显示，中文作为后续任务（需引入编码转换 + 中文字库已有
   nest_font_16_loader 可复用显示）。
3. **在线源合规**：电台 URL 由用户自备（radio.json），固件不内置任何受版权约束的内容源。
4. **任务核绑定**：需核对 LVGL/触摸任务当前所在核，解码任务绑另一核，避免卡顿。
5. **I2C 总线共享**：ES8311 与 RTC/IMU 同总线（GPIO10/11），音量调节与 RTC 读时可能
   并发，沿用现有总线上锁方式（若尚无锁，需补 I2C 互斥——列为 M1 必做）。
6. **CS 在 EXIO3 的遗留**：确认 SDMMC 1-bit 模式下 EXIO3 保持默认高电平即可，
   上机实测不同品牌 TF 卡兼容性（FAT32/exFAT；V1 仅支持 FAT32）。

## 9. 与文档的同步义务

按 AGENTS 协议规则：M1–M4 任一阶段落地时同步更新 README（Page 4 描述从「视觉演示」
改为真实播放）及本文件状态标记。
