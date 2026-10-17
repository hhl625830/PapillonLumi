# T33 — T29-02 频谱分析落地

日期：2026-10-15　·　依据 `AGENTS.md` §11「变更需登记」　·　规格源 `T29_RHYTHM_开发规格_V3.1` §12

---

## 1. 背景

T29 §21 的六个任务里，T29-01（`nest_rhythm_phase`）、T29-03（`nest_rhythm_flight`）、
T29-04（`nest_rhythm_orbit`）、布局（`nest_rhythm_layout`）均已落地并有宿主测试。
**T29-02 是唯一缺口**：`main/` grep `nest_beat_spectrum` 零命中。

频谱是彩蝶飞行语言的前提——T29 §4.2「Frequency → Flight Character」、
§10「Bass → 轨迹重量、Mid → 主运动、High → 细节光效」都以它为输入。
没有它，`nest_rhythm_flight_input_t` 的三个 `band_*` 字段一直是 -1，
`nest_rhythm_flight.c` 只能退回用 energy 推高度。

## 2. 实现

契约（`main/nest_beat.h`）：**独立** `nest_beat_spectrum_t` + `nest_beat_spectrum()`，
按 T29 §12.1 **不动** 7 字段的 `nest_beat_frame_t` 与 9 字段的 `nest_beat_stats_t`。
实现落在 `nest_beat.c`，复用 `stage_energy()` 已有的逐样本遍历（不二次遍历 PCM）。

### 2.1 一个被实测推翻的设计选择

最初用「两个 low-pass 相减」省一个滤波器：

```
low = lp(250Hz)  mid = lp(2kHz) - lp(250Hz)  high = x - lp(2kHz)
```

幅度上互补，但**相减发生在时域，而两个 section 相频响应不同**。
250 Hz 处 lp1 相移 -90°、lp2 约 -14°，复数相减后 `|mid| = 1.076`，
而非幅度响应预测的 0.707 —— **+6 dB 误差**。

实测代价：250 Hz 交叉点 `low=0.279 / mid=0.705`，**不满足 T29 §12.1 的 0.5 ±0.10 门槛**。

改为三个独立 RBJ biquad（LP 250 / BP 707 Q=0.404 / HP 2000）后，
同一交叉点 `low=0.502 / mid=0.498`。代码注释里记了这个实测值，避免有人再"优化"回减法。

### 2.2 关键取值

| 项 | 值 | 状态 |
|---|---|---|
| 分频点 | 250 Hz / 2 kHz | **UNVERIFIED**，待 T29-06 真机标定 |
| 质心轴 | log2，40 Hz … 8 kHz | 与分频点同源 |
| 频带代表频率 | 各带**几何**中心（40/250→100 Hz 等） | 算术中心会把低音抬高半八度 |
| 质心为何取对数轴 | 线性轴下高频带占 3/4 跨度，少量空气感就能把整体读成"明亮" —— 正是 §12.1 警告的"balance 随 energy 翻转" | — |

`band_xxx01` 是**占比**（三者和为 1，与电平无关），`band_xxx_rms` 是绝对 RMS（区分耳语与呐喊）。
`valid=false` 时三个 share 返回 **-1**（契约里的"不可用"标记），不是 0，
这样漏查 `valid` 的调用方会看到明显错误而不是"看起来合理的三分之一"。

## 3. 验收

### 门槛 1（宿主扫频）— 已过

`scripts/test_nest_beat_spectrum.c`，**135 checks / 0 failures**，已接入 `run_host_tests.sh`。
编译的是固件同一个 TU。

```
 f/Hz      low     mid    high  centroid  balance
  100    0.903   0.097   0.000     0.209   -0.582
  250    0.502   0.498   0.000     0.357   -0.286   ← 交叉点 ±10% ✓
  700    0.015   0.973   0.012     0.540    0.081
 2000    0.000   0.485   0.515     0.711    0.421   ← 交叉点 ±10% ✓
 6000    0.000   0.020   0.980     0.863    0.725
```

另断言：份额和为 1、单调交接、centroid 单调、**同频不同电平下份额与 balance 不变**
（这条专防"滤波器组其实只是三个不同缩放的宽带电平"这一失效模式）、
静音与 4 kHz 采样率返回 invalid、NULL 不解引用。

### 门槛 2（真机两段素材）— **未闭环**

只做到"频谱在真机上产出有效值"。RHYTHM diag 已加 `bal=ok|n/a lo= mid= hi=`，
实测（Wi-Fi 关联 + mic 运行）：

```
diag ... e=0.23 ... bal=ok lo=0.21 mid=0.77 hi=0.02
diag ... e=0.15 ... bal=ok lo=0.83 mid=0.15 hi=0.02
```

`bal=ok` 且三频带随环境变化 ⇒ 链路通。
但 §12.1 门槛 2 要求**两段真实素材**下 `spectral_balance` 符号正确且不随 energy 翻转——
**需要播一段低频厚重与一段高频轻盈的音乐才能判**，本次无音源，未做。

## 4. 接线（分层）

`nest_world_rhythm.c` 调 `nest_beat_spectrum()`，把三个 float **向下**注入
`nest_rhythm_flight_input_t`。

方向是刻意的：flight 是 **L1**，beat 是 **L2**，L1 不得反向依赖 L2。
flight 永远只见三个 float、`-1` 仍表示"调用方没有"，因此它在宿主上照旧可测。
这与 T29 §14「季节必须由 L3 注入」是同一条约束。

`nest_rhythm_flight.c` 已有消费点（`:561`）：
`balance = high01 - low01` 驱动飞行高度，不可用则退回 energy。
低频厚重 → 飞得低沉，高频轻盈 → 飞得高，符合 §10。

## 5. 状态

| 项 | 结果 |
|---|---|
| `idf.py build` | 0 error / 0 warning |
| `wc -c build/papillon_nest.bin` | 3560736 B |
| `run_host_tests.sh` | **19 suites / 0 failed**（新增 `beat_spectrum`） |
| 烧录 | hash verified，板在跑 |
| 临时补丁 | 自动导航进 RHYTHM 已删除，grep 无残留 |

## 6. 未验证 / 遗留

- **T29 §12.1 门槛 2 未做**：需两段真实音乐素材。
- 分频点 250 Hz / 2 kHz **UNVERIFIED**（T29-06 标定项）。
- `AGENTS.md` §4 grep 扫描列表无需改动：本次未新增 `main/*.c`，只新增宿主测试文件。
- 真机本底 `e≈0.15~0.23`，较 T28 记录的 0.0002 高两个数量级；
  AGC 是相对门限故不影响功能，但如认定偏高需单独查 mic 供电/地噪声。
