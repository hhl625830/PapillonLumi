# T26 — 麦克风监听链路打通（根因：mclk 分频精度）

日期：2026-10-12
状态：**已结案**。监听链路实测通，配置可直接用于 `nest_mic` 采集模块。

---

## 1. 硬件身份修正（前提）

板子为 **Rev 2.0**，麦克风是 **ICS-43434（TDK InvenSense）**，不是 MSM261S4030H0R。

依据：微雪 FAQ「新旧版差异说明」原文 ——

> 旧版本的麦克风，MSM261S4030H0R 停产，换成了 ICS-43434，相关电路有调整，拾音位置不变。

BOM 与旧原理图里的 `MSM261S4030H0R` 属**旧版条目**。两者引脚完全不同：

| ICS-43434（6 脚） | MSM261（8 脚） |
| --- | --- |
| 1=WS 2=LR 3=GND 4=SCK 5=VDD 6=SD | 1=GND 2=N/C 3=WS 4=**CHIPEN** 5=L/R 6=SCK 7=SD 8=VDD |

差异要点：**ICS-43434 无 CHIPEN 使能脚**（MSM261 才有，不必再找使能 GPIO）；
LR 脚内部 100 kΩ 下拉（悬空 = 左声道）；采样率分档：高性能 23–51.6 kHz / 低功耗 6.25–18.75 kHz。

引脚沿用旧映射，已由实验反证正确（见 §3.2）：

```
MIC_WS = IO2     MIC_SCK = IO15     MIC_SD = IO39
```

---

## 2. 根因：不是格式，是 mclk 分频精度

### 2.1 现象

按数据手册配置（24-bit / 64 SCK/WS / Philips / MSB 延迟 1 SCK）读到的是**逐样本滑动的满量程方波**：

```
raw[0] L=0x0000FFF1   raw[1] L=0x0A000000   raw[2] L=0xFFF40200
raw[3] L=0x0000FFEC   raw[4] L=0x92000000   raw[5] L=0xFFEA9800
```

有效位在 int32 容器内不停移位，相邻样本**完全不相关**（真实音频绝不会这样跳）。

### 2.2 根因

ESP-IDF v6 硬性要求：24-bit 时 `mclk_multiple` 必须是 **3 的倍数** → 只能取 384。

- 24-bit：`mclk = 48000 × 384 = 18.432 MHz`
- ESP32-S3 **无 APLL**，只能从 160 MHz 源分频：`160 / 18.432 = 8.68` → 取 9 → **17.78 MHz，误差 3.5%**

RX 模块用 mclk 采样数据线，这个误差使采样点相对数据位**持续漂移**，每个字错开一点，累积成上面看到的滑动。

- 16-bit 不受 3 的倍数约束，可用 256：`mclk = 48000 × 256 = 12.288 MHz`
- `160 / 12.288 = 13.02` → 取 13 → **12.3077 MHz，误差 0.16%**

采样点锁住，数据恢复稳定。

### 2.3 代价

16-bit 读 24-bit 麦克风会丢掉低 8 位精度。**对律动/节拍检测完全够用**；
若要保 24-bit 精度，需另找能精确分频的 mclk 取法（或换有 APLL 的芯片），本板暂无解。

---

## 3. 排查过程（记录在案，避免重走）

### 3.1 已证伪的方向

8 种变体全部无效，证明**不是**对齐、极性、槽宽或引脚问题：

| 变体 | 结果 |
| --- | --- |
| philips+shift（数据手册） | 饱和，rms 6.7e8 |
| philips-noshift | 饱和，rms 1.27e9 |
| msb-left-justified | 饱和，rms 1.26e9 |
| philips+shift+ws-inverted | 饱和，rms 5.2e8 |
| slot24/ws24（48 SCK/帧） | 饱和，rms 6.9e8 |
| slot16/ws16（32 SCK/帧） | 饱和，rms 5.3e8 |
| **bck/ws 引脚互换** | **全零** |
| **16bit@48k mclk256** | **正常，rms 9.2e6** |

关键反证：**slot16/24/32 三种槽宽读到的位流同构** —— 改采样窗口完全不影响读到的内容，
说明不是"采样窗口不对"，而是"采样点在漂"。

### 3.2 引脚映射的反证

BCLK/WS 互换后读到**全零** → 麦克风只认 IO2=WS / IO15=SCK 这套时钟组合，映射正确。

### 3.3 悬空脚阴性对照

同一套配置，DIN 分别接 IO39（麦克风）与 IO13（原理图中无网络的空闲脚）：

```
IO39: rms = 7.35e6,  varying
IO13: rms = 0,  nonzero=0/2560
```

⇒ IO39 上有驱动信号，麦克风**确实在工作**，排除虚焊/掉电/浮空。

---

## 4. 判据教训（最重要的一条）

**「数据有变化」不能证明链路通** —— 饱和噪声同样满足这个条件。
本项目早期的 `VERDICT: MIC_PRESENT` 就是这样误判的。

真实判据有两条，缺一不可：

1. **悬空脚阴性对照**：麦克风脚有信号、空闲脚全零。
2. **拍手有无反应**：正确配置下 RMS 动态跨度 **>100 倍**（本底 4.5e5 → 拍手 5.3e7）；
   错误配置下 RMS 恒定 ~7e8、波动不到 2%。

配套的第二个教训：格式扫描的自动判据一开始写成「两槽不平衡度最大者胜」，
结果所有变体都挤在 0.01 附近无法区分；改成 **「RMS 最低者胜」** 才分出来 ——
错位的读法必然饱和，这是远更锐利的判别量。

---

## 5. 结案配置（可直接复用）

```c
/* ICS-43434 (Rev2.0) — the ONLY configuration that reads a stable word. */
.mclk     = GPIO_NUM_NC,
.bclk     = GPIO_NUM_15,     /* MIC_SCK */
.ws       = GPIO_NUM_2,      /* MIC_WS  */
.din      = GPIO_NUM_39,     /* MIC_SD  */

clk_cfg = {
    .sample_rate_hz = 48000,
    .clk_src        = I2S_CLK_SRC_DEFAULT,
    .mclk_multiple  = I2S_MCLK_MULTIPLE_256,   /* NOT 384 — see §2.2 */
};
slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                               I2S_SLOT_MODE_STEREO);
slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;  /* 64 SCK/WS */
slot_cfg.ws_width       = I2S_SLOT_BIT_WIDTH_32BIT;  /* must track slot width */
```

注意：`I2S_STD_*_SLOT_DEFAULT_CONFIG` 是花括号初始化器，**只能用于声明处初始化**；
赋值需写成复合字面量 `((i2s_std_slot_config_t)MACRO(...))`，否则编译不过。

**声道**：实测 slot0 / slot1 数据完全相同（RMS 差 <1%），mono 信号被复制到两槽。
采集时**取任一槽即可**，不必纠结 LR strap 的实际接法。

---

## 6. 上板实证（/tmp/mic_final.log）

```
=== FORMAT SWEEP done: best=16bit@48k mclk256 (combined rms 26286435) ===
CONTROL mic-pin rms=7352139  floating-pin rms=0  ratio=0.00
CONTROL VERDICT: IO39 differs from an unconnected pin - there is a driven signal there.

[t=12.5s] L rms=  53180381 peak= 267255808   ← 拍手峰值
[t=18.0s] L rms=    451404 peak=   3801088   ← 停手后本底
[t=20.0s] L rms=   2382559 peak=  23527424
```

RMS 动态跨度 **118 倍**，peak 最大 2.68e8 ≈ 13% 满量程（**不削顶**）。

---

## 7. 对后续工作的影响

- **H2 中"采样格式/声道"一项至此收尾**，剩板级实测（H7）。
- `nest_mic` 采集模块可直接套用 §5 配置开建。
- `nest_mic_probe.c` 保留为诊断工具（格式扫描 + 悬空脚对照 + 原始位流 dump），
  Kconfig `PAPILLON_NEST_MIC_PROBE` 关闭时整个 TU 编译为空，不影响出厂固件。
