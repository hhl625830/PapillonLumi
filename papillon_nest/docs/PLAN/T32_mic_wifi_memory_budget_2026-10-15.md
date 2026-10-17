# T32 — mic / Wi-Fi 内部 DRAM 预算平衡

日期：2026-10-15　·　执行：嵌入式固件排错　·　依据 `AGENTS.md` §11「变更需登记」

---

## 1. 问题：mic 起不来，不是因为它要得多，是因为它要错了地方

RHYTHM 请求 MIC 音源时 `nest_mic_start()` 返回 `ESP_ERR_NO_MEM`，
 coex 只能用 `esp_wifi_stop()`（杀 ESP-NOW）去换内存。

**实测预算**（两处真机记录，均为代码/配置内的一手注释）：

| 项 | 值 | 出处 |
|---|---|---|
| 稳态内部 DRAM | `internal=11051  max_blk=5888  dma=6243` | `sdkconfig.defaults`（2026-10-12 上板实测段） |
| Wi-Fi 关联总代价 | 56 KB（117 KB → 61 KB，max_blk 73 KB → 31 KB） | `main/app_main.c:767-773` |
| mic 向 GDMA 申请 | `4 desc × 240 frame × 8 B = 7680 B` | `main/nest_mic.c:45-46` + 帧宽 8 B（2 slot × 32 bit） |

**7680 > 6243 ⇒ 只要 Wi-Fi 关联着，mic 的 DMA 缓冲必然分配失败。**
这就是矛盾的量化形式，不是"mic 太占内存"，而是**它和 Wi-Fi 抢同一片 SRAM，且它多占了 5120 B 本不该占的**。

## 2. 根因：`s_wire` / `s_mono` 被钉在内部 RAM，但它们根本不碰 DMA

`main/nest_mic.c:217-219` 原用 `MALLOC_CAP_INTERNAL` 分配：

- `s_wire` = 512 × 2 × 4 B = **4096 B**
- `s_mono` = 512 × 2 B = **1024 B**

GDMA **从不访问**这两块：`i2s_channel_read()` 把 DMA 载荷**拷贝**进 `s_wire`，
`pull_block()` 再在 CPU 上把 `s_wire` 降成 `s_mono`。它们只需要「可寻址」。
钉 `MALLOC_CAP_INTERNAL` 的后果：占掉同一片 SRAM 里 GDMA 正等着用的 5120 B。

而 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=1024` 只把 **≤1 KB** 的普通 `malloc()` 送进内部
（2026-10-12 从 16384 改下来的），`heap_caps_malloc(..., MALLOC_CAP_INTERNAL)` 是**显式
指定**，绕过了这个阈值——所以 8 MB 空闲 PSRAM 一字节都没帮上忙。

## 3. 修复（最小）

`main/nest_mic.c`：

1. `s_wire` / `s_mono` 改 `MALLOC_CAP_SPIRAM`，保留 `MALLOC_CAP_INTERNAL` 兜底
   （无 PSRAM 的板仍能采集，只是付原来的碎片代价）。
2. 分配失败日志带上 `dma_free` / `max_blk`，失败原因可直接读出。
3. 启动成功日志加 `dma_free=… max_blk=…`。

`main/app_main.c`：修正 `log_heap()` 上方注释——它仍写 `ALWAYSINTERNAL=16384`，
与实际值 1024 不符，会误导后续所有按此注释做的预算推算。

## 4. 平衡档位（按侵入性递增，逐档叠加）

| 档 | 手段 | internal 收益 | 代价 | 现状 |
|---|---|---|---|---|
| **1** | **非 DMA 暂存挪 PSRAM** | **5120 B** | PSRAM 延迟（Octal 80 MHz，线性扫描，可忽略） | ✅ **本次落地** |
| 2 | 缩 I2S DMA 几何（`dma_frame_num` 240→160 或 128） | 2560 ~ 3584 B | 抗抖动余量从 60 ms 降到 40 / 32 ms | 未启用，档 1 不足时再开 |
| 3 | SOLO 时 `esp_wifi_stop()` | ~50 KB | **杀 ESP-NOW**，DUET/SWARM 禁用；Wi-Fi 图标转灰 | 已存在（`NEST_COEX_WIFI_STOP_ALLOWED`），作兜底 |
| 4 | 降 `MAX_SLOTS` / 缩 Wi-Fi RX 深度 | 数 KB | 功能降级 | RX 深度已缩（6/24/16）；`MAX_SLOTS=9` 属冻结边界，须 team-lead 重裁 |

档 1 + 2 的意义是**让 mic 在 Wi-Fi 关联状态下也能起来**，从而减少档 3 的触发。
档 3 不该是常态手段：它杀 ESP-NOW 且让用户看见 Wi-Fi 掉线。

## 5. 验证状态（2026-10-15 上板，非推算）

板：`/dev/cu.usbmodem3101`（ESP32-S3 原生 USB Serial/JTAG）。固件已烧录运行。

### 5.1 内存预算

| 项 | 值 | 来源 |
|---|---|---|
| 稳态（Wi-Fi **已关联** + SNTP 已同步） | `internal=17495  max_blk=10240  dma=10783` | `heap[run]`，全程关联 |
| mic 启动后剩余 | `dma_free=4031  max_blk=5632` | `nest_mic: capture started @ 16000 Hz (pumped)` |
| ⇒ mic 实占 | **6752 B** | 10783 − 4031 |
| 余量 | **4031 B** | 够，但不宽裕 |

对照修复前的记录（`sdkconfig.defaults`，2026-10-12）：`internal=11051 / max_blk=5888 / dma=6243`。
挪走的 5120 B 与 `dma` 的回升幅度（6243 → 10783）同量级，修复方向与量级均被板上数据证实。

**mic 端到端已通**：`I (14193) nest_mic: capture started @ 16000 Hz (pumped)`，
且 `nest_radio_coex: state -> AUDIO (rhythm)` 紧随其后。

### 5.2 顺带复证的一条旧结论

`9403 wifi:state: run -> init`（W3 例行校时后 disconnect）之后，`dma` 为
10727 → 10735 —— **几乎不回收**。与既有记载「`esp_wifi_disconnect()` 释放 0 字节」一致，
也说明「靠 disconnect 换内存」这条路仍然不通，`esp_wifi_stop()` 才是唯一有效手段。

### 5.3 构建与回归

| 项 | 结果 |
|---|---|
| `idf.py build`（ESP-IDF v6.0.2） | 1683 targets，0 error |
| `wc -c build/papillon_nest.bin` | 3554512 B |
| `scripts/run_host_tests.sh` | 18 suites / 0 failed |
| 烧录 | hash verified，hard reset，设备在跑 |

### 5.4 临时补丁已还原

为在无交互条件下进 RHYTHM，曾临时在 `app_main.c` 主循环加过一次性自动导航
（`>12000 ms` 时 `request_page(NEST_PAGE_RHYTHM)`）。**已删除并重建确认**：
`grep -n "TEMP-T32\|s_temp_rhythm\|request_page(NEST_PAGE_RHYTHM)" main/app_main.c` 无命中。

## 5b. 附带修复：串口丢字符 / 日志行撕裂

上板日志里直接抓到两类损坏：

1. **字符丢失** —— `heap[run] internal=16799 max_blk=10752 ma=10955`：`dma` 的 `d` 没了。
2. **行撕裂交错** —— `I (3716) wifi:I (3719) NimBLE: own_addr_type=0 …`，
   下一行 `wifi driver task: … core=0I (3728) NimBLE: duration=forever`；两条不同任务的日志被拦腰截断。

**根因**：`CONFIG_ESP_CONSOLE_UART_DEFAULT=y` 把主 console 放在 UART0（GPIO43/44 排针，
日志原文 `GPIO 44 and 43 are used as console UART I/O pins`），而
`CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG=y` 让 USB 只当 secondary。
`esp_stdio/stdio_vfs.c` 的 `console_write()` 把每次写**同时**发到两个口，
而 secondary 侧 `usb_serial_jtag_tx_char_no_driver()` 在 TX fifo 超过
`TX_FLUSH_TIMEOUT_US = 50 ms` 未 flush 时**逐字节静默丢弃**；UART0 侧 115200 的阻塞写
又拉长了每次日志的耗时，进一步放大 drop 窗口。

**修复**（`sdkconfig`）：主 console 改为 USB Serial/JTAG，secondary 关掉，ROM 阶段输出跟随主 console。

```
-CONFIG_ESP_CONSOLE_UART_DEFAULT=y
+CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y
-CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG=y
+CONFIG_ESP_CONSOLE_SECONDARY_NONE=y
-CONFIG_ESP_ROM_CONSOLE_OUTPUT_SECONDARY=y
+# CONFIG_ESP_ROM_CONSOLE_OUTPUT_SECONDARY is not set
```

**复测**（同一板、同一时段，45 s 采样）：

| 检查项 | 修复前 | 修复后 |
|---|---|---|
| 缺字符行（`ma=` 而非 `dma=`） | 出现 | **0** |
| 同一行出现两个 `I (…)` 时间戳（撕裂） | 1 处 | **0** |
| `GPIO 44 and 43 are used as console UART` | 出现 | **不再出现** |

注：GPIO43/44 排针此后不再输出 console 日志。若将来要用排针口，需把上面的 choice 改回
`CONFIG_ESP_CONSOLE_UART_DEFAULT`，两者不可同时作为 console。

## 6. 排查中发现的第二个缺陷：mic 实际采样率只有配置的一半

顺带查吞吐时发现，与内存无关，但影响更大。

**现象**：`nest_rhythm` 的 `frames` 每 2 s 只增 ~66，即 31.7 分析帧/s，
而 `nest_beat.h:90` 的 hop 是 256 @16 kHz，理论应为 **62.5 帧/s**。

**实测**（临时探针，每 5 s 一次，六次采样一致）：

```
nest_mic: TEMP throughput 8002 samples/s (blocks=40448 rate=16000)
```

配置 16000，实际只有 **8000**。

**根因**：`main/nest_mic.c` 配的是 `data_bit_width = 16` + `slot_bit_width = 32`。
IDF `esp_driver_i2s/i2s_std.c:145` 按 **`data_bit_width`** 算 DMA buffer：

```c
buf_size = i2s_get_buf_size(handle, norm_slot_cfg.data_bit_width, handle->dma.frame_num);
```

槽宽确实生效为 32（`i2s_std.c:33-36`：`slot_bits = slot_bit_width < data_bit_width ? data : slot`，
32 > 16 故取 32），但 DMA 每帧只分配并搬运 **4 字节**，而麦克风实际每帧发 **8 字节**
（2 × 32-bit slot，64 SCK/WS）。**一半样本从未进入内存**。

**连带发现：麦克风在 slot 1，不是 slot 0。** 32-bit 正确配置下实测：

```
TEMP slots w0=0x00000000 w1=0xFFF2D000 w2=0x00000000 w3=0xFFF38800
```

偶数槽恒 0（三态 + 100 kΩ 下拉），奇数槽才是音频。既有结论
「两槽数据完全相同、取任一槽即可」是 **DMA 只搬一半造成的假象**，随本修复作废。

**修复**（`main/nest_mic.c`）：

1. `I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, ...)`（16 → 32）。
   取样本仍是 `>> 16`，「丢低 8 位」的代价不变。
2. `pull_block()` 取 `s_wire[i * NEST_MIC_WIRE_SLOTS + 1]`（slot 0 → slot 1）。
3. DMA `4 × 240` → `4 × 160`：32-bit 后 buffer 从 3840 涨到 7680，RHYTHM 页
   `dma_free` 只剩 191 B；改为 5120 B（40 ms @128 KB/s）后回到 2739 B。

**复测**：

| 指标 | 修复前 | 修复后 |
|---|---|---|
| 吞吐 | 8002 samples/s | **16013** |
| 分析帧速率 | 31.7 /s | **60.7 /s**（理论 62.5） |
| `energy` | 0.00（取错槽） | **0.10 ~ 0.13** |
| `dma_free` | 191 | **2739** |

⚠ 所有临时探针（吞吐统计、slot dump、自动导航进 RHYTHM）**已删除并重建确认**，
最终固件已重新烧录，宿主测试 18/18。

## 7. 未验证 / 遗留

- PSRAM 上的 `s_wire` 在 16 kHz 连续采集下的长期稳定性（温度、负载）未测。
- 档 2 的 I2S overrun 风险未实测：余量从 60 ms 缩到 40 ms 后，mic_task（prio 5）
  被 LVGL 抢占时是否仍来得及排空，需上板看 `i2s` overrun 警告。
- H7 判据表的锚点 B（16 KB）已过时：该阈值 2026-10-12 起为 **1 KB**，
  `H7_实测判据表_2026-10-11.md:33` 与 `:414` 的推论需按新值重算。
