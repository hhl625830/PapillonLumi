# T49 — esp_audio_effects 技术可行性评估（对比现有方式）

> 评估日期：2026-10-29 ｜ 目标：判断引入 `espressif/esp_audio_effects` 是否能让 Nest 的**交互**与**性能**更好。
> 范围：播放链（I2S0→PCM5101A）与采集链（ICS-43434→RHYTHM）两条音频路径。
> 结论先行：**能显著改善交互（新增 EQ/ALC/Fade/Reverb/HOWL 能力，当前完全没有），但对"性能"是"以少量 CPU/RAM 换质量"，不会降低开销**。须先过 P0 验证（见 §6）。

---

## 1. 现状（已核代码，非臆测）

### 1.1 播放链（实测）
- `main/nest_audio.c`
  - `write_scaled()`（L160-178）：**唯一**的播放 DSP。对 L/R 各声道做线性标量乘法 `buf[i] = pcm[i] * volume / 100`，128 立体声帧（512 B）栈缓冲。
  - 无 EQ、无 ALC、无 Fade、无 Reverb、无 DRC。全局 `volume` 百分比，**瞬时切换无斜坡** → 切歌/暂停硬开关会产生爆音（pop）。
- `main/nest_player.c`
  - 读 WAV/MP3 PCM → mono 就地扩 stereo → `nest_audio_source_write` → `nest_audio.write_scaled` → `i2s_channel_write`。
  - 除"mono→stereo 复制"和"WAV 块溢出保护"（L486）外，**无任何音频处理**。
- **结论**：当前播放音质处理 ≈ 一个线性音量电位器。

### 1.2 采集/分析链（RHYTHM，实测）
- `main/nest_beat.c`
  - 3 个独立 RBJ biquad（Butterworth 低通，Q=1/√2，L149-214），每 band 一阶 → 计算各带能量占比、频谱质心（log 轴）、spectral balance。
  - 这是**分析**特征，用于驱动蝴蝶，**不是播放音效**，也**不修改输出**。
- `main/nest_rhythm_phase.c`
  - 自研 AGC（L19-93）：peak tracker，attack/release alpha，gain 0.5–64，target peak 0.85，T28 H4-1 实测标定。
  - 同样用于 RHYTHM 触发，**非输出链路**。
- **结论**：采集链的处理是"为蝴蝶服务"的，与"让声音更好听"无关。

---

## 2. esp_audio_effects 能力与资源（官方文档，ESP32-S3R8 / 240MHz / PSRAM 80MHz）

| 模块 | 用途 | CPU 负载(48k) | Heap | 引入版本 |
|---|---|---|---|---|
| ALC | 自动电平/限幅 | <1% | KB 级 | v1.0.0 |
| EQ | 多段均衡(PEAK等) | <1% | KB 级 | v1.0.0 |
| FADE | 淡入淡出 | <1% | 极小 | v1.0.0 |
| DRC | 单段动态范围控制 | <1% | KB 级 | v1.2.0 |
| MBC | 多段压缩 | <5% | KB 级 | v1.2.0 |
| HOWL | 啸叫/反馈抑制(FFT) | 中(未公开精确值) | KB 级 | v1.3.0 |
| REVERB | 混响(Freeverb) | **48k mono <6.8% / stereo ≈13.6%** | **48k mono <59KB / stereo ≈118KB**（∝采样率×声道） | v1.4.0 |
| DELAY | 延迟/回声 | <1% | 小 | v1.4.0 |

- 官方 SoC 兼容表：ESP32-S3 自 v1.0.0 起全部支持（含 v1.4.x）。
- 最新发布：`v1.4.3`（组件注册表，约 1 个月前）。
- **无 codec 依赖**：确认不拉入 `esp_audio_codec`（它与 `esp_audio_effects` 是兄弟组件）。
- **传递依赖（2026-10-29 修正，原评估遗漏）**：`idf_component.yml` 声明 `espressif/gmf_fft: ~1.1`（`require: public`），且 S3 库**硬引用** `esp_gmf_fft_init/forward/deinit`。即引入本组件会连带拉入 gmf_fft。详见 §9.5 的风险。

---

## 3. 对比：交互（UX）能否更好 → 能，且是"从 0 到 1"

| 能力 | 当前 | 引入后 | 交互收益 |
|---|---|---|---|
| 音量平滑 | 瞬时标量，切歌爆音 | Fade 淡入淡出 | **消除 pop，体验质变** |
| 音色控制 | 无 | EQ 多段预设(温暖/明亮/低音增强) | 用户可干预听感 |
| 响度一致性 | 无 | ALC 自动稳幅、防削波 | 不同曲目音量平稳 |
| 空间感 | 无 | Reverb/Delay | MUSIC 模式"氛围感" |
| 小喇叭动态 | 无 | DRC/MBC 压缩动态 | 低音量更"有劲" |
| 麦克风反馈 | 无 | HOWL 啸叫抑制 | 音乐大声时 mic 不尖叫 |

**交互结论**：当前播放链只有"音量电位器"，esp_audio_effects 补齐的是**产品级听感控制**，属明显增强。

---

## 4. 对比：性能能否更好 → 否（是"用资源换质量"）

- 现有自研处理极轻（3 biquad + AGC + 线性增益，均 <1% CPU）。esp_audio_effects **不会降低**这些开销，而是**叠加**新的 CPU/RAM 成本。
- "性能更好"只可能体现在：
  1. **感知质量**（响度平稳、无爆音、有空间感）——这是真实收益。
  2. EQ/ALC 的官方 C 实现可能比手搓更高效——但当前代码已极简，收益微乎其微。
- 真正要守住的是**不击穿既有预算**：
  - 内部 DRAM：`max_blk ≈ 11,776`（≈11.8 KB）是硬约束，承载 DMA/I2S/WiFi/BLE/LVGL。
  - RHYTHM CPU 预算：T28 约定 +15%，且飞行蝴蝶已 +59–70% 重绘（T46），余量紧张。
  - 播放链 DSP（Fade+EQ+ALC）≈ <3% CPU，**落在 I2S TX 任务，不占 RHYTHM 预算**，安全。
  - **Reverb 是唯一的性能风险点**：48k stereo ≈ 6.8%×2 CPU + 118KB RAM。解决方案见 §5。

---

## 5. 推荐落地方案（最小改动 + 分层合规）

**原则（来自 AGENTS.md）**：R3 不许 HAL 反向借用；R4 音源所有权归 `nest_audio_source`；L0 HAL 保持"哑写"。

1. **不替换 RHYTHM 的 3-band biquad + AGC**。
   - 它们是 T28/T33 已验证、为蝴蝶调参的成果；用 esp_audio_effects 替换无 CPU 收益且会重冒风险。保持现状。
2. **只在播放链插入可选后处理**，新增一个 L2 服务（如 `nest_playback_fx`），而非写进 HAL：
   ```
   nest_player → nest_audio_source_write → [nest_playback_fx: Volume→ALC→EQ→(Reverb/Delay可选)→Fade] → nest_audio(I2S TX)
   ```
   - 用 `nest_playback_fx` 包 `esp_ae_alc / esp_ae_eq / esp_ae_fade`（必要时 `esp_ae_reverb`）。
   - 替换 `nest_audio.write_scaled` 的"裸乘法"为「Volume 标量 + ALC + Fade」组合，消除爆音。
3. **Reverb/Delay 默认关闭，按模式开启**：
   - 仅在 MUSIC 模式、**且非 DUET/SWARM 并发 mic**时启用；采样率降到 16k 可将 CPU 从 ~13.6% 降到 ~2.3%、RAM 从 118KB 降到 ~20KB（官方公式 `CPU ≈ sr/16k × ch × base`）。
   - DUET/SWARM（mic 与播放并发）下禁用 Reverb，保 RHYTHM 预算。
4. **HOWL（采集链）列为可选、低优先**：
   - 仅在实测出现音乐→mic 反馈尖叫时启用；插入点需在 **RHYTHM 分析之后**（让蝴蝶仍看原始信号），或经评估放在之前。当前 Nest mic 仅做聆听，非通话，反馈风险低，先不接。

---

## 6. 风险与门禁（P0/P1）

| 级别 | 风险 | 验证/对策 |
|---|---|---|
| ~~P0~~ ✅ | ~~**内存落在哪**~~ | **2026-10-29 反汇编闭环**：`lib/esp32s3/libesp_audio_effects.a` 内 `esp_ae_mem.c.obj` 的重定位表显示全部 `audio_effects_*`/`media_lib_*` 弱符号最终转发到标准 `malloc/calloc/realloc/posix_memalign`，**无任何 `heap_caps_malloc`/`MALLOC_CAP_*` 调用**。⇒ 分配策略完全交给 IDF，本项目 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=1024` ⇒ 单次 >1KB 的大缓冲（Reverb 延迟线）优先落 PSRAM。**P0 解除**，见 §9.4。 |
| ~~P0~~ ✅ | ~~**IDF v6.0.2 兼容性**~~ | **2026-10-29 确认**：`idf_component.yml` 无 `idf:` 版本约束、无 `targets` 限制；S3 预编译库 `lib/esp32s3/libesp_audio_effects.a` 存在（Xtensa esp-14.2.0 工具链编译）。⇒ 无版本冲突，见 §9.1–9.2。 |
| **P0（新增）** | **gmf_fft 强制内部 DRAM**：传递依赖 gmf_fft 的 `fft_heap.c` 用 `heap_caps_aligned_alloc(..., MALLOC_CAP_INTERNAL \| MALLOC_CAP_8BIT)`，FFT 工作缓冲吃内部 DRAM，可能冲击 `max_blk≈11.8KB`。 | **只影响 HOWL**（该模块引用 `esp_gmf_fft_*`）。§5 已定 HOWL 低优先/默认关闭——维持先不接；若将来启用，必须上板实测内部堆峰值。见 §9.5。 |
| **P1** | 叠加 CPU 在 DUET/SWARM 模式超 RHYTHM 预算 | Reverb 在并发 mic 时强制关闭；用 `esp_timer`/perfmon 实测播放+mic 并发峰值。 |
| **P1** | PSRAM 访问延迟（≈内部 3–10×）抬高处理延迟 | 效果处理在播放缓冲层做，非实时中断路径，延迟可接受；实测端到端音频延迟。 |
| **P1** | 引入新依赖改变 `dependencies.lock` / `managed_components` | 仅改 `main/idf_component.yml` + 重锁；不影响既有 vendored `libhelix_mp3`。 |

---

## 7. 验证判据（含阴性对照）

- **接入后可观察判据**：
  - 切歌/暂停**无爆音**（示波器或人耳；阴性对照：当前必现 pop）。
  - EQ 各段增益生效（扫频测试：某段 +6dB 后该频点幅度上升；阴性对照：增益 0 时频响平直）。
  - ALC 在输入 ±20dB 变化时输出峰值收敛到 target（阴性对照：关 ALC 时输出随输入线性伸缩、会削波）。
- **资源判据（必须实测，不采信文档）**：
  - `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)` 在启用完整链后仍 ≥ 启用前（确认未吞内部堆）。
  - `heap_caps_get_free_size(MALLOC_CAP_SPIRAM)` 下降量 ≈ 组件文档 RAM（确认大缓冲进 PSRAM）。
  - `idf.py build` 后 `build/*.map` / `size`：`.text` 增量（Flash 占用）。
  - perfmon：`esp_audio_effects` 处理函数在 48k stereo 峰值 CPU < 文档值（Reverb 关时 <3%、开时按 16k 降档 <3%）。

---

## 8. 下一步（待确认后执行）

> **进度（2026-10-30 07:40）**：第 1 步已完成（见 §10）；第 3 步接线已编码 + build 通过 + 宿主测试通过（见 §11.9），待上板验证 pop 消除 / 内部堆 / CPU。

1. ~~**先 P0 验证**：把 `espressif/esp_audio_effects: "~1.4.0"` 加进 `main/idf_component.yml` → `idf.py reconfigure`（不编译全量），确认 IDF 兼容 + 拉取源码。~~ ✅ 已做（锁 `==1.4.3`），见 §10。
2. grep 组件内 `heap_caps_malloc` 确认 PSRAM 放置（§6 P0）。
3. ~~建 `nest_playback_fx`（L2），先接 Volume+ALC+Fade~~ ✅ 已编码（范围按评审收窄为**默认只 Fade、EQ/ALC 旁路**）；build Exit 0、宿主测试 20/21 且 LAYER CHECK OK（见 §11.9）。待上板验证无爆音 + 资源判据。
4. 再评估 EQ（音色预设）→ 最后才碰 Reverb/HOWL（按需、按模式门控）。

---

## 9. ESP32-S3 确认记录（2026-10-29 实机取证）

针对用户「ESP32-S3 确认」，对 §6 两条 P0 逐条落地验证。取证对象：`espressif/esp_audio_effects v1.4.3` 官方发布包（组件注册表直连 + CDN 镜像）。**结论：两条 P0 均解除，另新发现 1 条 HOWL 相关 P0。**

### 9.1 目标芯片确认（硬证据）
| 项 | 证据 |
|---|---|
| 工程 target | `sdkconfig:650 CONFIG_IDF_TARGET="esp32s3"`、`sdkconfig:654 CONFIG_IDF_TARGET_ESP32S3=y`、`ARCH_XTENSA=y` |
| 预编译库 | 发布包含 `lib/esp32s3/libesp_audio_effects.a`（476,800 B） |
| 工具链 | `elf32-xtensa-le`，`xtensa-esp-elf esp-14.2.0_20251107`（本机 IDF v6.0.2 配套） |
| 官方 S3 例程 | `example/*/sdkconfig.defaults.esp32s3`：240 MHz、`CONFIG_SPIRAM=y` Octal 80M、`FLASH_8MB` |

⇒ **ESP32-S3 是本组件的一等支持目标，官方自带 S3 + Octal PSRAM 参考配置。**

### 9.2 IDF 版本兼容确认
- `idf_component.yml` **不含 `idf:` 版本约束**、不含 `targets` 限制（API `targets: []`）。
- ⇒ 组件管理器不会因 IDF 版本拒绝；v6.0.2 无 manifest 级冲突（最终仍以 `idf.py reconfigure` 实跑为准）。

### 9.3 Flash 占用（实测二进制，非估算）
`xtensa-esp-elf-size -t lib/esp32s3/libesp_audio_effects.a`：
- 全库 `.text` 汇总 **98,317 B ≈ 96 KB**（27 个 .o 全量）；`.data`/`.bss` = 0（全部运行时堆分配）。
- 链接器按符号按需拉 `.o` ⇒ 实际 flash 增量远小于 96 KB。
- 分模块 `.text`（节选）：ALC 4,493｜EQ 7,728｜Fade 3,505｜Mixer 5,067｜Rate_cvt 6,865｜DRC 11,036｜MBC 10,338｜HOWL 11,729｜Reverb 5,091｜Delay 3,893｜含 Xtensa 汇编加速（`iir_mono.S`/`fir_inc.S`/`mixer_stable_16.S` 等）。

### 9.4 内存落点（P0 解除，反汇编级证据）
核心模块源码闭源（发布包仅含 example/test 的 `.c`），但 `esp_ae_mem.c.obj`（293 B `.text`）是内存包装层，反汇编 + 重定位表给出决定性结论：

| `audio_effects_*` 封装 | → 弱符号 | → 最终 libc 调用 |
|---|---|---|
| `_malloc` | `media_lib_malloc`(W) | `malloc` |
| `_calloc` | `media_lib_calloc`(W) | `calloc` |
| `_calloc_inner` / `_calloc_align` | `media_lib_caps_malloc_align`(W) | `posix_memalign` + `memset` |
| `_free` / `_realloc` | `media_lib_free/realloc`(W) | `free` / `realloc` |

- 重定位表（`objdump -r`）逐项确认，**无任何 `heap_caps_malloc`、无 `MALLOC_CAP_SPIRAM`、无 `MALLOC_CAP_INTERNAL`**。
- ⇒ 分配策略完全交给 IDF 默认分配器。本项目 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=1024` ⇒ 单次分配 >1 KB 的大缓冲（如 Reverb 延迟线）**优先落 PSRAM**。
- ⇒ §6 原「内存落点」P0 **解除**。注意：弱符号 `media_lib_*` 允许外部覆盖（本项目未覆盖，走默认）。

### 9.5 新增 P0：传递依赖 gmf_fft 强制内部 DRAM
- `idf_component.yml`：`espressif/gmf_fft: ~1.1`（`require: public`）。
- S3 库硬引用 `esp_gmf_fft_init/forward/deinit`（HOWL 模块用）。
- gmf_fft 是**源码组件**，其 `src/common/fft_heap.c:25`：
  `heap_caps_aligned_alloc(align, nbytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)` —— **强制内部 DRAM**。
- ⇒ FFT 工作缓冲会吃内部 DRAM，叠加到本已紧张的 `max_blk≈11.8KB`。
- **对策**：HOWL 在 §5 已定为低优先、默认关闭；维持"先不接"。若启用，必须上板实测内部堆峰值并重新评估。其他模块（ALC/EQ/Fade/Reverb/Delay…）不引用 gmf_fft，不受此约束。

### 9.6 取证方法（可复现）
```bash
# 组件元数据（targets=[]、依赖、下载 URL）
curl -sS "https://components.espressif.com/api/components/espressif/esp_audio_effects" -o meta.json
# 发布包（直连 CDN 返回 0 字节，须 -L 跟随跳转到 .com.cn 镜像 + 带 UA）
curl -sSL -H "User-Agent: idf-component-manager/2.0" \
  "https://components-file.espressif.com/components/espressif/esp_audio_effects/1.4.3/espressif__esp_audio_effects-v1.4.3.zip" -o ae.zip
# S3 库体积 / 成员 / 分配符号 / 重定位
xtensa-esp-elf-size -t ae_pkg/lib/esp32s3/libesp_audio_effects.a
xtensa-esp-elf-ar t ae_pkg/lib/esp32s3/libesp_audio_effects.a
xtensa-esp-elf-nm  ae_pkg/lib/esp32s3/libesp_audio_effects.a | grep -i malloc
xtensa-esp-elf-objdump -r esp_ae_mem.c.obj   # 关键：确认最终调用目标
```

---

---

## 10. 第 1 步验收记录（依赖接入，2026-10-30 00:08）

### 10.1 git 基线隔离（工作纪律 2）
- 接入前 `git status` 已存在**非我所致**在途改动：`nest_dma_budget.h`/`nest_lcd.c`/`nest_ota*.h`/`nest_wifi_prov.*`/`nest_wifi_ui.c`/`nest_world_nature.c`/`sdkconfig.defaults` + 小程序侧若干，均为 OTA manifest/TLS/配网相关，**与音频链、依赖文件、构建文件零重叠**。
- 在途 OTA 新符号（`OTA_MANIFEST_URL`/`TLS_BUNDLE`）已在工作树 sdkconfig 同步，reconfigure 不会补入新值。
- 音频文件时间戳 `nest_audio.c 11:45` / `nest_player.c 20:27` 在 00:07 复核未变 ⇒ 写入停止。
- **我引起的改动仅 2 个文件**：`main/idf_component.yml`、`dependencies.lock`。

### 10.2 依赖锁定
- `main/idf_component.yml` 加 `espressif/esp_audio_effects: "==1.4.3"`（锁死到已完成二进制取证的 1.4.3，规避"测的分支≠上线分支"）。
- `dependencies.lock` 解析：`esp_audio_effects 1.4.3` + 传递 `gmf_fft 1.1.0`。
- `managed_components/` 落盘：`espressif__esp_audio_effects/lib/esp32s3/libesp_audio_effects.a`（476,800 B）、`espressif__gmf_fft`（源码组件）。

### 10.3 reconfigure + build（实跑，非自述）
- `idf.py reconfigure`：**Exit 0**（10.4s），组件列表含 `espressif__esp_audio_effects`、`espressif__gmf_fft`。`ESP_ROM_ELF_DIR` 是 gdbinit 符号警告（未跑完整 export.sh），不影响构建。
- `idf.py build`：**Exit 0**（31s），`papillon_nest.bin = 0x32d8f0`（3,332,336 B），app 分区余 29%。

### 10.4 阴性对照（关键，避免误判）
`nm build/papillon_nest.elf | grep esp_ae_*` = **0**，`esp_gmf_fft_*` = **0** ⇒ 当前代码零调用，链接器 `--gc-sections` 把整个 archive **GC 掉**，**flash 实测增量为 0**。
⇒ 这是"依赖已就位但未接线"的正常结果，**绝不可当成"上线后也不占 flash"**。真实增量须在 §11 接线后重测。判据已写入 §11。

---

---

## 11. 第 3 步编码（2026-10-30 已执行，待上板验证）

### 11.1 范围决策
- 新增 L2 服务 `nest_playback_fx`，封装 Fade / EQ / ALC。
- **默认只 Fade 生效**（消起播/切歌爆音，§3 明确痛点，零算法叠加风险）；EQ / ALC 预留接口但**默认旁路**（EQ 平直 / ALC 0dB），后续按需运行时启用。
- **音量维持现状**：`nest_audio.c:write_scaled` 线性百分比不动；fx 的 ALC 默认 0dB，避免双重增益。
- 采集链（mic / RHYTHM）不改；HOWL 不接（§9.5 P0）。

### 11.2 文件清单（4 文件）
| 文件 | 改动 |
|---|---|
| 新增 `main/nest_playback_fx.h` | L2 接口：`open/process/set_fade/close` + `fade_frames_needed()` |
| 新增 `main/nest_playback_fx.c` | 封装 `esp_ae_fade`(+eq+alc)，in-place；私有状态放 `.c` |
| 改 `main/nest_player.c` | `play_mp3`(L280-336)、`play_wav`(L477-512) 两写出点插入 fx；收尾淡出 |
| 改 `main/CMakeLists.txt` | `SRCS` +`nest_playback_fx.c`；`PRIV_REQUIRES` +`espressif__esp_audio_effects` |

### 11.3 数据流与分层合规
```
nest_player(L2) → nest_playback_fx(L2,in-place) → nest_audio_source_write(L2) → nest_audio(L0,write_scaled) → I2S
```
- L2→L2 同级调用允许；fx 只 include `esp_ae_*.h` + 标准库，**不含 LVGL、不含 `nest_audio.h`**（R2/R3）。
- R4：音源所有权仍归 `nest_audio_source`，fx 不碰 I2S。
- in-place 已核实（`out_samples` 可 == `in_samples`）⇒ 复用现有 `pcm` 缓冲，无额外 buffer。

### 11.4 淡出收尾（唯一改动循环控制处）
- 收到切歌/暂停/停止命令或 EOF：不立即 `goto out`，先 `set_fade(FADE_OUT)`，继续解码写入，每帧 `fx_process` 渐弱，写满 `fade_frames_needed(rate)` 帧后再 `goto out`。
- 起播 open 后 `set_fade(FADE_IN)` 渐入。transit_time 暂定 30ms（编码时定常量）。

### 11.5 编码时需核实的 API 细节（不臆测）
- MP3 变采样率：`esp_ae_fade_reset()` 是否支持改 rate，还是需 close+open —— 按头文件确认后定。
- `esp_ae_*_process()` 返回 err 时直通原始 PCM，不中断播放。

### 11.6 判据（含阴性对照）
- build Exit 0；`nm elf | grep esp_ae_fade` **>0**（确认链接器拉入，反转 §10.4 的 GC=0）。
- flash 增量接线后重测（必有）。
- 内部堆 `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)` 接线后 ≥ 接线前。
- 起播/切歌无 pop（人耳/示波器；阴性对照＝当前必现）。
- EQ/ALC 默认旁路 ⇒ 频响平直（阴性对照）。

### 11.7 测试计划
- 宿主：fx 是对闭源预编译库的封装，无纯逻辑可抽 ⇒ 不做 host 单测。
- 上板：烧录 → MUSIC 播放 → 切歌/暂停验 pop → perfmon 测 CPU 增量 → heap trace 测内存 → 内部 DRAM max_blk 前后对比。
- 回滚：撤 4 文件改动 + 还原 `idf_component.yml`/`lock`；未接线时 archive GC=0，零残留。

### 11.8 硬件风险
- 收尾多写 fade 帧延长切歌响应约 30ms（可接受）。
- PSRAM 访问延迟：非中断路径，可接受。
- 不改 mic/采集、不改 Wi-Fi/BLE 共存。

### 11.9 接线执行与验证结果（2026-10-30 07:40，实跑）

**改动文件（4 + 2 依赖）**
| 文件 | 改动 |
|---|---|
| 新增 `main/nest_playback_fx.h/.c` | L2 服务，封装 `esp_ae_fade`；in-place；fade-in 完成后转 `FX_RUN` 直通（不调 esp_ae，杜绝 weight 回绕）；EQ/ALC 未 open（旁路） |
| 改 `main/nest_player.c` | +76/-10。MP3/WAV 两写出点前 `fx_process`；open/resume 后 `fx_begin` 淡入；STOP/切歌命令由 `goto out` 改为「置 stopping，继续喂真实 PCM 渐弱，`fadeout_left` 耗尽再 out」；out 处 `fx_end`；`stopping` 短路防重复 arm；MP3 淡出加 8 帧迭代上限防病态流扫到 EOF |
| 改 `main/CMakeLists.txt` | SRCS +`nest_playback_fx.c`；PRIV_REQUIRES +`espressif__esp_audio_effects` |

**build**：`idf.py build` **Exit 0**；`bin 0x32e590`（3,335,568 B），相对未接线基线 `0x32d8f0` **+3232 B**（远小于全库 96KB 上界，链接器按需拉 .o）。

**符号实证（阴性对照，反转 §10.4）**
- `nm elf | grep esp_ae_fade` = **3**（open/process/close 已拉入）。
- `esp_gmf_fft` = **0**、`esp_ae_{howl,drc,mbc,eq,alc,reverb,delay}` = **0** ⇒ 默认只 Fade 时 gmf_fft **根本不进固件**，§9.5 的内部 DRAM P0 被自然规避（比文档推断更硬）。

**宿主测试**：`scripts/run_host_tests.sh` → LAYER CHECK **OK**（R1/R2 clean，新增 L2 文件未违规）；20/21 suites PASS。
- `transition` 3 failures **非本次引入**：其编译输入仅 `test_nest_transition.c + nest_page_manager.c + nest_transition.c`，三个文件 git 均 clean、与音频改动零交集，属 baseline 既有欠账（已实证归因，不臆断）。

**已知边界（如实标注）**：TOGGLE **暂停**保持原行为——阻塞式 `pop_cmd(portMAX_DELAY)` 语义下淡出需重构 pause/resume 循环，本版未纳入；但 resume 重新 open 已挂淡入。起播 / 停止 / 切歌 / 自然结束均带淡入淡出。

**待上板（本次未做，硬件判据）**：
1. 示波器/人耳验起播、切歌、停止无 pop（阴性对照＝当前固件必现）。
2. `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)` 接线前后对比，确认未击穿 `max_blk`。
3. perfmon 测 playback task CPU 增量（预期 fade-in 后 FX_RUN 零开销，稳态 <1%）。
4. flash 上板实测 OTA 余量（本版 bin 增 3232 B，app 分区余 29%）。

---

> 一句话：**依赖接入 + 播放链 Fade 接线已完成并实跑验证**：reconfigure+build Exit 0、`esp_ae_fade` 3 符号拉入、flash +3232B、gmf_fft 未进固件（§9.5 P0 自然规避）、宿主测试 20/21（transition 3 failures 为 baseline 欠账、已归因）。ESP32-S3 确认通过。**仅剩上板验证**：pop 消除 / 内部堆 max_blk / CPU。TOGGLE 暂停淡出本版未纳入（已如实标注）。**
