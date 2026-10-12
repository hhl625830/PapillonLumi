# T24｜硬件事实核对：来自微雪官方资料

> **⚠ 部分内容已被 T26 更正（2026-10-12）**
>
> 本文依据的是**旧版**原理图与 BOM，其中麦克风记为 `MSM261S4030H0R`。
> 实际板子为 **Rev 2.0**，麦克风是 **ICS-43434**（微雪 FAQ「新旧版差异说明」：
> MSM261 停产，换 ICS-43434，电路有调整、拾音位置不变）。两者**引脚不兼容**
> （ICS-43434 为 6 脚、无 CHIPEN 使能脚）。
>
> 本文其余结论（ES8311/ES7210 不在板、功放无声控脚、引脚映射 IO2/IO15/IO39 等）
> 仍然成立——引脚映射已由 T26 的 BCLK/WS 互换实验反证正确。
> 麦克风采集的正确配置见 **T26**：16-bit / 48 kHz / `mclk_multiple=256`。

- 日期：2026-10-12
- 性质：**事实登记**，不是产品决策。记录的是厂商资料说了什么，以及它推翻/确认了本项目的哪些既有认知。
- 事实源（均属 AGENTS.md §2 中优先级最高的"厂商资料"，高于 README 与旧设计稿）：
  1. 原理图 `docs/ESP32-S3-Touch-LCD-1.85.pdf`（本地已有，286 KB）
     - 线上同款：https://www.waveshare.net/w/upload/f/f2/ESP32-S3-Touch-LCD-1.85.pdf
  2. 官方示例包 `ESP32-S3-Touch-LCD-1.85-Demo.zip`（201 MB）
     - https://files.waveshare.net/wiki/ESP32-S3-Touch-LCD-1.85/ESP32-S3-Touch-LCD-1.85-Demo.zip
     - ESP-IDF 侧：`ESP-IDF/ESP32-S3-Touch-LCD-1.85-Test/main/Audio_Driver/PCM5101.{c,h}`
     - Arduino 侧：`Arduino/examples/LVGL_Arduino/Audio_PCM5101.{cpp,h}`、`MIC_MSM.{cpp,h}`
  3. 资料索引页：https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.85/Resources-And-Documents

> 读法提示：原理图导出文本里下划线 `_` 被写成 `0`，所以 `NLIO39 NLMIC0SD` 读作 **IO39 = MIC_SD**。

---

## 1. 官方 GPIO 分配表（原理图网络标签）

| GPIO | 网络名 | 用途 |
| --- | --- | --- |
| IO1 | TP_SDA | 触摸 I2C |
| IO2 | **MIC_WS** | 麦克风字时钟 |
| IO3 | TP_SCL | 触摸 I2C |
| IO4 | TP_INT | 触摸中断 |
| IO5 | BL_PWM | 背光 |
| IO6 | Key_BAT | 电池键 |
| IO7 | BAT_Control | 电池控制 |
| IO8 | BAT_ADC | 电池采样 |
| IO9 | RTC_INT | PCF85063 中断 |
| IO10 | RTC_SCL / IMU_SCL | 扩展 I2C SCL |
| IO11 | RTC_SDA / IMU_SDA | 扩展 I2C SDA |
| IO14 | SD_SCLK | SD 卡 |
| IO15 | **MIC_SCK** | 麦克风位时钟 |
| IO16 | SD_MISO | SD 卡 |
| IO17 | SD_MOSI | SD 卡 |
| IO18 | LCD_TE | 屏 |
| IO21 | LCD_CS | 屏 |
| IO38 | **I2S_LRCK** | 播放左右时钟 |
| IO39 | **MIC_SD** | 麦克风串行数据 |
| IO40–IO46 | LCD_SCK / SDA0–3 | 屏 |
| IO47 | **I2S_DIN** | 播放数据（DAC 侧命名；ESP32 看是 DOUT） |
| IO48 | **I2S_BCK** | 播放位时钟 |

TCA9554 扩展脚（EXIO1–8，I2C 0x20）：EXIO1=TP_RST，EXIO2=LCD_RST，EXIO3=SD_CS，
EXIO4=IMU_INT2，EXIO5=IMU_INT1，EXIO6/7/8 未在索引中标注用途。

---

## 2. BOM 确认：AGENTS.md §1.1 成立

原理图器件清单（55 项 comment）含：
`ESP32-S3R8`、`PCM5101APWR`、`APA2068KAI-TRG`、`MSM261S4030H0R`、`PCF85063ATL`、
`QMI8658C`、`TCA9554PWR`、`W25Q128JVSI`、`ME6217C33M5G`、`ETA6098`。

**不含**：ES8311、ES7210、NS4150B（检索计数均为 0）。

→ 再次确认：ES8311 / ES7210 不答应 I2C 是**正确反馈**，不是故障；
`nest_audio.c` 里那套 ES8311 寄存器序列属待迁移项（已在 Batch C 删除）。

---

## 3. H1 闭环：功放没有软件使能脚

H1 的原问题是「APA2068A 的使能脚是哪个 GPIO」。三条独立证据一致回答：**没有**。

| 证据 | 内容 |
| --- | --- |
| 原理图网络清单 | 音频相关网络只有 `PCM_AUDIO_L/R`（DAC→功放）与 `VOLP/VOLN/VORP/VORN`（功放→喇叭）。**无** SPK / PA / MUTE / SHDN / AMP 任何控制网络 |
| 官方 ESP-IDF `PCM5101.c` | 全程只有 `i2s_new_channel` / `i2s_channel_init_std_mode` / `audio_player_new`，**零 GPIO 操作** |
| 官方 Arduino `Audio_PCM5101.cpp` | `audio.setPinout(I2S_BCLK, I2S_LRC, I2S_DOUT)` —— 只有三个脚，第四脚不存在 |

**裁定**：
- `CONFIG_PAPILLON_NEST_PA_GPIO = -1` 从此是**正确值**，不是待定占位。
- 功放由硬件常开，固件**无法**静音或关断。待机功耗是板级属性，改不了。
- 遗留不确定（低）：板上有一颗 8050 NPN 与 AO3401 PMOS，索引显示它们与 LED/按键/电源域同页，
  未见与功放关断脚相连。若日后要彻底关断功放，需实物查该网络。

---

## 4. 修正一个真 bug：麦克风探针接在了播放总线上

`nest_mic_probe.c` 原有定义（错误）：

```c
MCK = GPIO_NUM_2    /* 实为 MIC_WS */
BCK = GPIO_NUM_48   /* 实为播放 I2S_BCK */
WS  = GPIO_NUM_38   /* 实为播放 I2S_LRCK */
DIN = GPIO_NUM_47   /* 实为播放 I2S_DIN（DAC 的数据输入 = ESP32 的 DOUT） */
```

即：**探针一直在读播放总线**，而播放总线在无播放时本就静音 —— 这才是每次都判
`MIC_ABSENT` 的真正原因，与"麦克风有没有装"无关。

旧注释写的「DIN is IO47 - the net the schematic labels as the recording data input」
是对 `I2S_DIN` 的误读：那个网络名是从 **DAC 管脚**视角命名的（DAC 的 data-in），
从 ESP32 看它是 DOUT。麦克风的数据网是 `MIC_SD`。

已改为（与官方三处一致）：

```c
MCK = GPIO_NUM_NC   /* MSM261 是 I2S slave，无需主时钟 */
BCK = GPIO_NUM_15   /* MIC_SCK  */
WS  = GPIO_NUM_2    /* MIC_WS   */
DIN = GPIO_NUM_39   /* MIC_SD   */
```

**附带纠正**：`MIC_SD` 不是 shutdown/使能脚，是 **Serial Data**。
原理图确有 `MIC_EN` 网络，但官方网络表中**没有 ESP32 GPIO 挂在其上**，两版官方示例也都不操作它
⇒ 麦克风硬件常开。因此把 `NEST_MIC_SD_PIN=IO39` 当使能脚去推高低电平是**错的**（会与 I2S 数据线打架），
已改为 `NEST_MIC_ENABLE_GPIO = -1`，Step 3 的电平扫描用 `#if` 编译掉，保留代码待未来改版启用。

---

## 5. 播放链路复核：我们的迁移与官方一致

| 项 | 官方（ESP-IDF PCM5101.h） | 本项目 `nest_audio.c` |
| --- | --- | --- |
| BCLK | GPIO_NUM_48 | 48 ✅ |
| LCLK/WS | GPIO_NUM_38 | 38 ✅ |
| DOUT | GPIO_NUM_47 | 47 ✅ |
| MCLK | GPIO_NUM_NC | 未接 ✅ |
| DIN | GPIO_NUM_NC | 未接 ✅ |
| 音量 | **软件缩放** `samples[i] * (Volume/100.0f)` | 软件缩放 ✅ 同思路 |
| 采样/位宽 | 44100 / 16bit / STEREO | 由 `nest_audio_start(rate)` 决定 ✅ |

官方还额外建了 RX 通道（duplex），本项目只建 TX，更省内存 —— 这是有意的差异。

---

## 6. 由此产生的动作

| # | 动作 | 状态 |
| --- | --- | --- |
| A1 | `nest_mic_probe.c` I2S 引脚改 15/2/39，MCK=NC | ✅ 已改，构建通过 |
| A2 | `NEST_MIC_ENABLE_GPIO = -1`，Step3 编译掉 | ✅ 已改 |
| A3 | `nest_audio.c` 两处注释订正（IO47 冲突消解、H1 闭环） | ✅ 已改 |
| A4 | 烧录上板，看 mic_probe 是否由 `MIC_ABSENT` 变为有数据 | ⏳ 待做 |
| A5 | 订正 AGENTS.md §5.2 中"H1 未裁定 PA 使能脚"与 §9 过期条目 | ⏳ 待 team-lead 确认（AGENTS.md 属工程规则事实源） |

---

## 7. 附注：官网文档的一处错误

资料索引页第 3 节「数据手册」中，标为 **PCM5101 datasheet** 的链接实际指向
`PCF85063A.pdf`（RTC 芯片），是微雪站点自身的链接错误。PCM5101 的真实数据手册未在该页提供。
本项目不需要它（PCM5101A 无 I2C 配置环节），仅记录在案。
