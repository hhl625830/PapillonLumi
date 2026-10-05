/*
 * nest_audio - I2S + ES8311 DAC + PA power path for PAPILLON nest.
 *
 * Hardware (ESP32-S3-Touch-LCD-1.85C V2):
 *   I2S: MCK=GPIO2, BCK=GPIO48, WS=GPIO38, DOUT=GPIO47, DIN=GPIO39 (unused)
 *   ES8311 DAC: I2C 0x18 on the shared bus (GPIO11/GPIO10, owned by nest_i2c)
 *   PA (NS4150B): enable GPIO15, active high
 *
 * The ES8311 register sequence is ported from espressif/esp_codec_dev v1.5.11
 * (device/es8311/es8311.c, Apache-2.0), flattened for slave-mode DAC playback
 * with MCLK = 256 * fs supplied by the I2S master. Only the 256*fs clock
 * coefficients are kept from the original table.
 */

#include "nest_audio.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nest_i2c.h"

static const char *TAG = "nest_audio";

#define NEST_AUDIO_I2S_MCK GPIO_NUM_2
#define NEST_AUDIO_I2S_BCK GPIO_NUM_48
#define NEST_AUDIO_I2S_WS GPIO_NUM_38
#define NEST_AUDIO_I2S_DOUT GPIO_NUM_47
/* ⚠ H1 未闭合，此值可疑。原理图（DesignSpec §0.4b）标 IO39 为 `MIC_SD`——麦克风
 * 阵列的使能脚，不是 I2S 数据脚；录音数据入 ESP32 的网络是 `NLI2S0DINNLIO47`。
 * 而 IO47 这里又被用作播放 DOUT，两者方向冲突，必须由实测裁定（见
 * docs/PLAN/H1_H2_硬件门禁结论_2026-09-19.md 第 2 节判定动作）。
 * 当前 RX 未启用，故该引脚暂不影响播放；T10 开工前必须先解决。 */
#define NEST_AUDIO_I2S_DIN GPIO_NUM_39

#define NEST_AUDIO_PA_PIN GPIO_NUM_15
#define NEST_AUDIO_PA_ON_DELAY_MS 40

#define NEST_AUDIO_ES8311_ADDR 0x18
#define NEST_AUDIO_DEFAULT_VOLUME 70

/* ES8311 registers (subset, from es8311_reg.h) */
#define ES8311_RESET_REG00 0x00
#define ES8311_CLK_MANAGER_REG01 0x01
#define ES8311_CLK_MANAGER_REG02 0x02
#define ES8311_CLK_MANAGER_REG03 0x03
#define ES8311_CLK_MANAGER_REG04 0x04
#define ES8311_CLK_MANAGER_REG05 0x05
#define ES8311_CLK_MANAGER_REG06 0x06
#define ES8311_CLK_MANAGER_REG07 0x07
#define ES8311_CLK_MANAGER_REG08 0x08
#define ES8311_SDPIN_REG09 0x09
#define ES8311_SDPOUT_REG0A 0x0A
#define ES8311_SYSTEM_REG0B 0x0B
#define ES8311_SYSTEM_REG0C 0x0C
#define ES8311_SYSTEM_REG0D 0x0D
#define ES8311_SYSTEM_REG0E 0x0E
#define ES8311_SYSTEM_REG10 0x10
#define ES8311_SYSTEM_REG11 0x11
#define ES8311_SYSTEM_REG12 0x12
#define ES8311_SYSTEM_REG13 0x13
#define ES8311_SYSTEM_REG14 0x14
#define ES8311_ADC_REG15 0x15
#define ES8311_ADC_REG16 0x16
#define ES8311_ADC_REG17 0x17
#define ES8311_ADC_REG1B 0x1B
#define ES8311_ADC_REG1C 0x1C
#define ES8311_DAC_REG31 0x31
#define ES8311_DAC_REG32 0x32
#define ES8311_DAC_REG37 0x37
#define ES8311_GPIO_REG44 0x44
#define ES8311_GP_REG45 0x45

/* Clock coefficients for MCLK = 256 * fs (from the esp_codec_dev table). */
typedef struct {
    uint32_t rate;
    uint8_t pre_div;   /* 1..8 */
    uint8_t pre_multi; /* 1, 2, 4, 8 */
    uint8_t adc_div;
    uint8_t dac_div;
    uint8_t fs_mode; /* 0 = single speed */
    uint8_t lrck_h;
    uint8_t lrck_l;
    uint8_t bclk_div;
    uint8_t adc_osr;
    uint8_t dac_osr;
} es8311_coeff_t;

static const es8311_coeff_t s_coeff[] = {
    /* rate   pre mult adc dac fs  lrckh lrckl bck  adc_osr dac_osr */
    {8000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x20},
    {11025, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x20},
    {12000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x20},
    {16000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x20},
    {22050, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
    {24000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
    {32000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
    {44100, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
    {48000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
    {64000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
    {96000, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0xff, 0x04, 0x10, 0x10},
};

typedef struct {
    i2s_chan_handle_t tx_chan;
    bool codec_open;
    bool running;
    uint32_t sample_rate;
    uint8_t volume;
} nest_audio_state_t;

static nest_audio_state_t s_audio;

/* ------------------------------------------------------------------ */
/* ES8311 register access on the shared I2C bus                        */
/* ------------------------------------------------------------------ */

static esp_err_t es_write(uint8_t reg, uint8_t value)
{
    esp_err_t ret = nest_i2c_write_reg(NEST_I2C_BUS_MAIN, NEST_AUDIO_ES8311_ADDR, reg, &value, 1);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ES8311 I2C write reg 0x%02x failed: %s", reg, esp_err_to_name(ret));
    }
    return ret;
}

static esp_err_t es_read(uint8_t reg, uint8_t *value)
{
    esp_err_t ret = nest_i2c_read_reg_split(NEST_I2C_BUS_MAIN, NEST_AUDIO_ES8311_ADDR,
                                            reg, value, 1);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ES8311 I2C read reg 0x%02x failed: %s", reg, esp_err_to_name(ret));
    }
    return ret;
}

static const es8311_coeff_t *find_coeff(uint32_t rate)
{
    for (size_t i = 0; i < sizeof(s_coeff) / sizeof(s_coeff[0]); i++) {
        if (s_coeff[i].rate == rate) {
            return &s_coeff[i];
        }
    }
    return NULL;
}

static void pa_set(bool enable)
{
    gpio_set_level(NEST_AUDIO_PA_PIN, enable ? 1 : 0);
}

/* Ported from es8311_config_sample(): program codec clocks for `rate`. */
static esp_err_t es8311_config_sample(uint32_t rate)
{
    const es8311_coeff_t *c = find_coeff(rate);
    if (!c) {
        ESP_LOGE(TAG, "unsupported sample rate %" PRIu32, rate);
        return ESP_ERR_NOT_SUPPORTED;
    }

    uint8_t regv = 0;
    esp_err_t ret = es_read(ES8311_CLK_MANAGER_REG02, &regv);
    regv &= 0x07;
    regv |= (uint8_t)((c->pre_div - 1) << 5);
    uint8_t datmp = 0;
    switch (c->pre_multi) {
    case 2:
        datmp = 1;
        break;
    case 4:
        datmp = 2;
        break;
    case 8:
        datmp = 3;
        break;
    default:
        datmp = 0;
        break;
    }
    regv |= (uint8_t)(datmp << 3);
    ret |= es_write(ES8311_CLK_MANAGER_REG02, regv);

    regv = 0;
    regv |= (uint8_t)((c->adc_div - 1) << 4);
    regv |= (uint8_t)((c->dac_div - 1) << 0);
    ret |= es_write(ES8311_CLK_MANAGER_REG05, regv);

    ret |= es_read(ES8311_CLK_MANAGER_REG03, &regv);
    regv &= 0x80;
    regv |= (uint8_t)(c->fs_mode << 6);
    regv |= c->adc_osr;
    ret |= es_write(ES8311_CLK_MANAGER_REG03, regv);

    ret |= es_read(ES8311_CLK_MANAGER_REG04, &regv);
    regv &= 0x80;
    regv |= c->dac_osr;
    ret |= es_write(ES8311_CLK_MANAGER_REG04, regv);

    ret |= es_read(ES8311_CLK_MANAGER_REG07, &regv);
    regv &= 0xC0;
    regv |= c->lrck_h;
    ret |= es_write(ES8311_CLK_MANAGER_REG07, regv);

    regv = c->lrck_l;
    ret |= es_write(ES8311_CLK_MANAGER_REG08, regv);

    ret |= es_read(ES8311_CLK_MANAGER_REG06, &regv);
    regv &= 0xE0;
    if (c->bclk_div < 19) {
        regv |= (uint8_t)(c->bclk_div - 1);
    } else {
        regv |= c->bclk_div;
    }
    ret |= es_write(ES8311_CLK_MANAGER_REG06, regv);
    return ret;
}

/* 16-bit Philips I2S format on both SDP interfaces. */
static esp_err_t es8311_config_fmt(void)
{
    uint8_t dac_iface = 0;
    uint8_t adc_iface = 0;
    esp_err_t ret = es_read(ES8311_SDPIN_REG09, &dac_iface);
    ret |= es_read(ES8311_SDPOUT_REG0A, &adc_iface);
    dac_iface &= 0xFC; /* I2S normal format */
    adc_iface &= 0xFC;
    dac_iface |= 0x0C; /* 16 bit word length */
    adc_iface |= 0x0C;
    ret |= es_write(ES8311_SDPIN_REG09, dac_iface);
    ret |= es_write(ES8311_SDPOUT_REG0A, adc_iface);
    return ret;
}

/* Ported from es8311_open(): slave mode, MCLK from I2S, DAC only. */
static esp_err_t es8311_open(void)
{
    uint8_t regv = 0;

    /* PA pin exists but the amp stays off until the codec is running. */
    pa_set(false);

    ESP_RETURN_ON_ERROR(es_read(ES8311_SYSTEM_REG0D, &regv), TAG, "ES8311 open failed");
    if (regv != 0xFA) {
        ESP_RETURN_ON_ERROR(es_write(ES8311_SYSTEM_REG0D, 0xFA), TAG, "ES8311 open failed");
    }

    /* Enhance ES8311 I2C noise immunity (written twice on purpose). */
    ESP_RETURN_ON_ERROR(es_write(ES8311_GPIO_REG44, 0x08), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_GPIO_REG44, 0x08), TAG, "ES8311 open failed");

    ESP_RETURN_ON_ERROR(es_write(ES8311_CLK_MANAGER_REG01, 0x30), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_CLK_MANAGER_REG02, 0x00), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_CLK_MANAGER_REG03, 0x10), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_ADC_REG16, 0x24), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_CLK_MANAGER_REG04, 0x10), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_CLK_MANAGER_REG05, 0x00), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_SYSTEM_REG0B, 0x00), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_SYSTEM_REG0C, 0x00), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_SYSTEM_REG10, 0x1F), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_SYSTEM_REG11, 0x7F), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_RESET_REG00, 0x80), TAG, "ES8311 open failed"); /* reset release, slave mode */

    /* Clock source for internal mclk: from MCLK pin (bit7=0), not inverted. */
    regv = 0x3F;
    ESP_RETURN_ON_ERROR(es_write(ES8311_CLK_MANAGER_REG01, regv), TAG, "ES8311 open failed");

    /* SCLK not inverted. */
    ESP_RETURN_ON_ERROR(es_read(ES8311_CLK_MANAGER_REG06, &regv), TAG, "ES8311 open failed");
    regv &= (uint8_t)~0x20;
    ESP_RETURN_ON_ERROR(es_write(ES8311_CLK_MANAGER_REG06, regv), TAG, "ES8311 open failed");

    ESP_RETURN_ON_ERROR(es_write(ES8311_SYSTEM_REG13, 0x10), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_ADC_REG1B, 0x0A), TAG, "ES8311 open failed");
    ESP_RETURN_ON_ERROR(es_write(ES8311_ADC_REG1C, 0x6A), TAG, "ES8311 open failed");
    /* Internal reference signal enabled for the DAC. */
    ESP_RETURN_ON_ERROR(es_write(ES8311_GPIO_REG44, 0x58), TAG, "ES8311 open failed");
    s_audio.codec_open = true;
    return ESP_OK;
}

/* Ported from es8311_start(): power up the DAC path. */
static esp_err_t es8311_start(void)
{
    esp_err_t ret = es_write(ES8311_RESET_REG00, 0x80); /* slave mode */
    ret |= es_write(ES8311_CLK_MANAGER_REG01, 0x3F);

    uint8_t dac_iface = 0;
    uint8_t adc_iface = 0;
    ret |= es_read(ES8311_SDPIN_REG09, &dac_iface);
    ret |= es_read(ES8311_SDPOUT_REG0A, &adc_iface);
    dac_iface &= 0xBF; /* DAC interface powered on */
    adc_iface &= 0xBF;
    ret |= es_write(ES8311_SDPIN_REG09, dac_iface);
    ret |= es_write(ES8311_SDPOUT_REG0A, adc_iface);

    ret |= es_write(ES8311_ADC_REG17, 0xBF);
    ret |= es_write(ES8311_SYSTEM_REG0E, 0x02);
    ret |= es_write(ES8311_SYSTEM_REG12, 0x00); /* DAC mode */
    ret |= es_write(ES8311_SYSTEM_REG14, 0x1A); /* analog mic, not digital */
    ret |= es_write(ES8311_SYSTEM_REG0D, 0x01);
    ret |= es_write(ES8311_ADC_REG15, 0x40);
    ret |= es_write(ES8311_DAC_REG37, 0x08);
    ret |= es_write(ES8311_GP_REG45, 0x00);
    return ret;
}

static esp_err_t es8311_set_mute(bool mute)
{
    uint8_t regv = 0;
    esp_err_t ret = es_read(ES8311_DAC_REG31, &regv);
    regv &= 0x9F;
    if (mute) {
        regv |= 0x60;
    }
    ret |= es_write(ES8311_DAC_REG31, regv);
    return ret;
}

/* Ported from es8311_suspend(): power the codec down. */
static esp_err_t es8311_suspend(void)
{
    esp_err_t ret = es_write(ES8311_DAC_REG32, 0x00);
    ret |= es_write(ES8311_ADC_REG17, 0x00);
    ret |= es_write(ES8311_SYSTEM_REG0E, 0xFF);
    ret |= es_write(ES8311_SYSTEM_REG12, 0x02);
    ret |= es_write(ES8311_SYSTEM_REG14, 0x00);
    ret |= es_write(ES8311_SYSTEM_REG0D, 0xFA);
    ret |= es_write(ES8311_ADC_REG15, 0x00);
    ret |= es_write(ES8311_CLK_MANAGER_REG02, 0x10);
    ret |= es_write(ES8311_RESET_REG00, 0x00);
    ret |= es_write(ES8311_RESET_REG00, 0x1F);
    ret |= es_write(ES8311_CLK_MANAGER_REG01, 0x30);
    ret |= es_write(ES8311_CLK_MANAGER_REG01, 0x00);
    ret |= es_write(ES8311_GP_REG45, 0x00);
    ret |= es_write(ES8311_SYSTEM_REG0D, 0xFC);
    ret |= es_write(ES8311_CLK_MANAGER_REG02, 0x00);
    return ret;
}

/* Volume percent -> DAC_REG32, mapped to -60dB..0dB within the
 * -95.5dB..+32dB register range (255 steps of 0.5dB). */
static esp_err_t es8311_set_volume(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    int32_t db_x10 = -600 + (int32_t)percent * 6; /* -60.0dB .. 0.0dB */
    int32_t reg = (db_x10 + 955) * 255 / 1275;
    if (reg < 0) {
        reg = 0;
    }
    if (reg > 255) {
        reg = 255;
    }
    return es_write(ES8311_DAC_REG32, (uint8_t)reg);
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

esp_err_t nest_audio_init(void)
{
    memset(&s_audio, 0, sizeof(s_audio));
    s_audio.volume = NEST_AUDIO_DEFAULT_VOLUME;

    gpio_config_t pa_cfg = {
        .pin_bit_mask = 1ULL << NEST_AUDIO_PA_PIN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&pa_cfg), TAG, "PA gpio config failed");
    pa_set(false);

    ESP_RETURN_ON_ERROR(es8311_open(), TAG, "ES8311 init failed");
    ESP_LOGI(TAG, "ES8311 ready (slave, MCLK=256fs), volume %u%%", s_audio.volume);
    return ESP_OK;
}

esp_err_t nest_audio_start(uint32_t sample_rate)
{
    if (!s_audio.codec_open) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_audio.running && s_audio.sample_rate == sample_rate) {
        return ESP_OK;
    }

    /* Codec must be muted with clocks stable before unmuting (pop control). */
    (void)es8311_set_mute(true);
    pa_set(false);

    if (!s_audio.tx_chan) {
        i2s_chan_config_t chan_cfg = {
            .id = I2S_NUM_AUTO,
            .role = I2S_ROLE_MASTER,
            .dma_desc_num = 6,
            .dma_frame_num = 240,
            .auto_clear = true,
        };
        ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_audio.tx_chan, NULL), TAG,
                            "create I2S TX channel failed");

        i2s_std_config_t std_cfg = {
            .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                            I2S_SLOT_MODE_STEREO),
            .gpio_cfg = {
                .mclk = NEST_AUDIO_I2S_MCK,
                .bclk = NEST_AUDIO_I2S_BCK,
                .ws = NEST_AUDIO_I2S_WS,
                .dout = NEST_AUDIO_I2S_DOUT,
                .din = NEST_AUDIO_I2S_DIN,
                .invert_flags = {
                    .mclk_inv = false,
                    .bclk_inv = false,
                    .ws_inv = false,
                },
            },
        };
        ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_audio.tx_chan, &std_cfg), TAG,
                            "init I2S std mode failed");
    } else if (s_audio.running) {
        /* Reconfigure the clock of a running channel for a new sample rate. */
        ESP_RETURN_ON_ERROR(i2s_channel_disable(s_audio.tx_chan), TAG, "disable I2S failed");
        i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
        ESP_RETURN_ON_ERROR(i2s_channel_reconfig_std_clock(s_audio.tx_chan, &clk_cfg), TAG,
                            "reconfig I2S clock failed");
    }
    s_audio.sample_rate = sample_rate;

    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_audio.tx_chan), TAG, "enable I2S failed");

    esp_err_t ret = es8311_config_fmt();
    ret |= es8311_config_sample(sample_rate);
    ret |= es8311_start();
    ret |= es8311_set_volume(s_audio.volume);
    ret |= es8311_set_mute(false);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ES8311 start @ %" PRIu32 "Hz failed", sample_rate);
        return ESP_FAIL;
    }

    /* Let the DAC settle before the amp comes up to avoid a pop. */
    vTaskDelay(pdMS_TO_TICKS(NEST_AUDIO_PA_ON_DELAY_MS));
    pa_set(true);
    s_audio.running = true;
    ESP_LOGI(TAG, "audio stream started @ %" PRIu32 "Hz", sample_rate);
    return ESP_OK;
}

esp_err_t nest_audio_write(const int16_t *pcm, size_t frames)
{
    if (!s_audio.running || !s_audio.tx_chan) {
        return ESP_ERR_INVALID_STATE;
    }
    size_t bytes_written = 0;
    size_t bytes = frames * 2 * sizeof(int16_t);
    esp_err_t ret = i2s_channel_write(s_audio.tx_chan, pcm, bytes, &bytes_written,
                                      pdMS_TO_TICKS(200));
    if (ret != ESP_OK || bytes_written != bytes) {
        ESP_LOGW(TAG, "i2s write: ret=%s wrote=%u/%u", esp_err_to_name(ret),
                 (unsigned)bytes_written, (unsigned)bytes);
        return ret == ESP_OK ? ESP_ERR_TIMEOUT : ret;
    }
    return ESP_OK;
}

esp_err_t nest_audio_stop(void)
{
    if (!s_audio.running) {
        return ESP_OK;
    }
    /* Mute first, then drop the amp, then let the codec suspend. */
    (void)es8311_set_mute(true);
    pa_set(false);
    vTaskDelay(pdMS_TO_TICKS(NEST_AUDIO_PA_ON_DELAY_MS));

    (void)es8311_suspend();
    if (s_audio.tx_chan) {
        (void)i2s_channel_disable(s_audio.tx_chan);
    }
    s_audio.running = false;
    ESP_LOGI(TAG, "audio stream stopped");
    return ESP_OK;
}

esp_err_t nest_audio_set_volume(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    s_audio.volume = percent;
    if (!s_audio.codec_open) {
        return ESP_ERR_INVALID_STATE;
    }
    return es8311_set_volume(percent);
}

uint8_t nest_audio_get_volume(void)
{
    return s_audio.volume;
}
