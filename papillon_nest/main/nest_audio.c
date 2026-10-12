/*
 * nest_audio - I2S playback path for PAPILLON nest.
 *
 * Hardware (AGENTS.md §1.1 / §5.2, authoritative - README is stale):
 *   Playback: ESP32-S3 I2S0 -> PCM5101A DAC -> APA2068A amplifier -> speaker
 *   I2S0: BCK=IO48, WS(LCK)=IO38, DOUT=IO47
 *
 * There is NO I2C codec on this board. ES8311 / ES7210 / NS4150B are all
 * absent (AGENTS.md §1.1). The ES8311 register sequence that used to live here
 * was a ported artifact listed there as a "待迁移项", and has been removed.
 * An I2C NAK from 0x18 / 0x40 / 0x41 is correct hardware feedback - do not
 * "fix" it by changing I2C timing, pull-ups or bus speed.
 *
 * The PCM5101A recovers its clock from BCK, so no MCLK is routed and no
 * register programming is needed. Two consequences the old code got wrong:
 *   - MCLK must stay GPIO_NUM_NC. IO2 is MIC_WS; claiming it for playback
 *     would fight the microphone path.
 *   - Volume has no hardware register, so it is scaled in software.
 *
 * Record is a separate path (I2S1 + ICS-43434 - the MSM261S4030H0R in older
 * BOMs is a discontinued part, not what is fitted on the Rev 2.0 board) and is
 * not wired here. DIN is therefore left unclaimed: IO39 is MIC_SD, not I2S
 * data. Capture config, once built: 16-bit / 48 kHz / mclk_multiple 256 - see
 * T26, and do not use 24-bit (its forced mclk 384 does not divide cleanly on
 * this chip and makes the RX sample point drift).
 */

#include "nest_audio.h"

#include <inttypes.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "nest_audio";

/* Playback bus. TX only: MCLK and DIN are deliberately not claimed.
 *
 * There is no direction conflict on IO47 any more. The schematic net is named
 * I2S_DIN because it lands on the DAC's data-in pin; from the ESP32 it is
 * DOUT. IO47 is playback only. The microphone's data net is MIC_SD = IO39,
 * which is what nest_mic_probe.c now uses - it previously sat on the playback
 * bus, which is why every probe run reported MIC_ABSENT.
 *
 * Confirmed against Waveshare's schematic and both official demos (see
 * docs/PLAN/T24_... ). */
#define NEST_AUDIO_I2S_BCK  GPIO_NUM_48
#define NEST_AUDIO_I2S_WS   GPIO_NUM_38
#define NEST_AUDIO_I2S_DOUT GPIO_NUM_47
#define NEST_AUDIO_I2S_MCK  I2S_GPIO_UNUSED
#define NEST_AUDIO_I2S_DIN  I2S_GPIO_UNUSED

/* Amplifier enable.
 *
 * H1 asked which GPIO enables the APA2068A. The manufacturer's answer, from
 * three sources that agree, is: none.
 *   - the schematic's net list has no SPK / PA / MUTE / SHDN net at all -
 *     the amp's only nets are PCM_AUDIO_L/R in and VOLP/N/VORP/N out;
 *   - the official ESP-IDF driver (Audio_Driver/PCM5101.c) touches no GPIO;
 *   - the official Arduino example calls setPinout(BCLK, LRC, DOUT) and
 *     nothing else.
 * So the amp is enabled by hardware and is always on. -1 here is now the
 * correct value, not a placeholder, and no firmware change can mute it -
 * idle power is a board property. The old GPIO_NUM_15 belonged to the NS4150B
 * that is not on this board, and IO15 is MIC_SCK now; hardcoding it would
 * drive the wrong net. See docs/PLAN/T24_... . */
#define NEST_AUDIO_PA_PIN         CONFIG_PAPILLON_NEST_PA_GPIO
#define NEST_AUDIO_PA_ON_DELAY_MS 40

#define NEST_AUDIO_DEFAULT_VOLUME 70

/* Software volume chunk: 128 stereo frames = 512 B on the stack. Kept small so
 * the write path never becomes a KB-scale static buffer. */
#define NEST_AUDIO_GAIN_CHUNK_FRAMES 128

/* I2S DMA depth. Same figures as nest_mic_probe.c:101-102, which is the only
 * I2S configuration on this board that has actually been run and measured -
 * keep them in step rather than inventing a second convention. */
/* Measured 2026-10-12: with the decoder in PSRAM the internal heap at playback
 * start settles around 10 KB with max_blk ~5888. 6 x 240 x 4 B = 5760 B would
 * fit in that with almost nothing to spare, and any future allocation pushes it
 * over. 4 descriptors is 3840 B - still 20 ms of buffer at 48 kHz stereo, with
 * ~2 KB of headroom. The official Waveshare driver uses 6; this board runs
 * Wi-Fi + BLE + ESP-NOW + LVGL alongside, which it does not. */
#define NEST_AUDIO_DMA_DESC_NUM  4
#define NEST_AUDIO_DMA_FRAME_NUM 240

typedef struct {
    i2s_chan_handle_t tx_chan;
    bool running;
    bool pa_claimed;
    bool pa_warned;
    uint32_t sample_rate;
    uint8_t volume;
} nest_audio_state_t;

static nest_audio_state_t s_audio;

/* ------------------------------------------------------------------ */
/* Diagnostics                                                         */
/* ------------------------------------------------------------------ */

/* I2S needs DMA-capable internal RAM, and internal RAM is this board's binding
 * constraint (RK-02). When a call fails the numbers matter more than the
 * error name, so print them alongside. */
static void log_heap(const char *where)
{
    ESP_LOGE(TAG, "%s: internal=%u dma=%u max_blk=%u", where,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

/* ------------------------------------------------------------------ */
/* Amplifier                                                           */
/* ------------------------------------------------------------------ */

/* The two halves are selected at compile time, not run time: with the pin
 * unset, `1ULL << NEST_AUDIO_PA_PIN` would be a negative shift and the
 * compiler (correctly) treats it as an error. */
static void pa_set(bool enable)
{
#if NEST_AUDIO_PA_PIN >= 0
    gpio_set_level((gpio_num_t)NEST_AUDIO_PA_PIN, enable ? 1 : 0);
#else
    (void)enable;
    if (!s_audio.pa_warned) {
        s_audio.pa_warned = true;
        ESP_LOGW(TAG, "no amplifier enable GPIO exists on this board (H1 closed "
                      "2026-10-12); the APA2068A is enabled by hardware. I2S output "
                      "is unaffected - but the amp cannot be muted or powered down.");
    }
#endif
}

/* ------------------------------------------------------------------ */
/* I2S write helpers                                                   */
/* ------------------------------------------------------------------ */

static esp_err_t write_chunk(const int16_t *pcm, size_t frames)
{
    size_t bytes = frames * 2 * sizeof(int16_t);
    size_t bytes_written = 0;
    esp_err_t ret = i2s_channel_write(s_audio.tx_chan, pcm, bytes, &bytes_written,
                                      pdMS_TO_TICKS(200));
    if (ret != ESP_OK || bytes_written != bytes) {
        ESP_LOGW(TAG, "i2s write: ret=%s wrote=%u/%u", esp_err_to_name(ret),
                 (unsigned)bytes_written, (unsigned)bytes);
        return ret == ESP_OK ? ESP_ERR_TIMEOUT : ret;
    }
    return ESP_OK;
}

/* Copy through a small stack buffer applying `volume` as a percentage. The
 * source buffer is const, so scaling can never happen in place. */
static esp_err_t write_scaled(const int16_t *pcm, size_t frames, uint8_t volume)
{
    int16_t buf[NEST_AUDIO_GAIN_CHUNK_FRAMES * 2];
    size_t done = 0;

    while (done < frames) {
        size_t n = frames - done;
        if (n > NEST_AUDIO_GAIN_CHUNK_FRAMES) {
            n = NEST_AUDIO_GAIN_CHUNK_FRAMES;
        }
        for (size_t i = 0; i < n * 2; ++i) {
            buf[i] = (int16_t)(((int32_t)pcm[done * 2 + i] * volume) / 100);
        }
        esp_err_t ret = write_chunk(buf, n);
        if (ret != ESP_OK) {
            return ret;
        }
        done += n;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

esp_err_t nest_audio_init(void)
{
    memset(&s_audio, 0, sizeof(s_audio));
    s_audio.volume = NEST_AUDIO_DEFAULT_VOLUME;

#if NEST_AUDIO_PA_PIN >= 0
    gpio_config_t pa_cfg = {
        .pin_bit_mask = 1ULL << NEST_AUDIO_PA_PIN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&pa_cfg), TAG, "PA gpio config failed");
    s_audio.pa_claimed = true;
    pa_set(false);
#else
    ESP_LOGI(TAG, "no amplifier enable GPIO on this board - APA2068A is "
                  "hardware-enabled, so playback needs no GPIO to make sound");
#endif

    /* Nothing to probe: the DAC has no register file and no I2C address. */
    ESP_LOGI(TAG, "playback path ready (PCM5101A, I2S0 %d/%d/%d), volume %u%%",
             (int)NEST_AUDIO_I2S_BCK, (int)NEST_AUDIO_I2S_WS, (int)NEST_AUDIO_I2S_DOUT,
             (unsigned)s_audio.volume);
    return ESP_OK;
}

esp_err_t nest_audio_start(uint32_t sample_rate)
{
    if (s_audio.running && s_audio.sample_rate == sample_rate) {
        return ESP_OK;
    }

    /* Amp off before the clocks move, so no pop reaches the speaker. */
    pa_set(false);

    if (!s_audio.tx_chan) {
        i2s_chan_config_t chan_cfg = {
            .id = I2S_NUM_AUTO,
            .role = I2S_ROLE_MASTER,
            .dma_desc_num = NEST_AUDIO_DMA_DESC_NUM,
            .dma_frame_num = NEST_AUDIO_DMA_FRAME_NUM,
            .auto_clear = true,
        };
        esp_err_t ret = i2s_new_channel(&chan_cfg, &s_audio.tx_chan, NULL);
        if (ret != ESP_OK) {
            s_audio.tx_chan = NULL;
            log_heap("new_channel failed");
            return ret;
        }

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
        ret = i2s_channel_init_std_mode(s_audio.tx_chan, &std_cfg);
        if (ret != ESP_OK) {
            /* Release the half-built channel. Leaving tx_chan non-NULL would
             * make every later call skip this branch and go straight to
             * i2s_channel_enable() on an uninitialised channel, which fails
             * forever with ESP_ERR_INVALID_STATE. */
            log_heap("init_std_mode failed");
            (void)i2s_del_channel(s_audio.tx_chan);
            s_audio.tx_chan = NULL;
            return ret;
        }
    } else if (s_audio.running) {
        /* Reconfigure the clock of a running channel for a new sample rate. */
        ESP_RETURN_ON_ERROR(i2s_channel_disable(s_audio.tx_chan), TAG, "disable I2S failed");
        i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
        ESP_RETURN_ON_ERROR(i2s_channel_reconfig_std_clock(s_audio.tx_chan, &clk_cfg), TAG,
                            "reconfig I2S clock failed");
    }
    s_audio.sample_rate = sample_rate;

    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_audio.tx_chan), TAG, "enable I2S failed");

    /* No codec to wake or unmute - the DAC follows BCK as soon as it runs.
     * The delay still matters: it lets BCK settle before the amp comes up. */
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
    if (pcm == NULL || frames == 0) {
        return ESP_OK;
    }
    if (s_audio.volume >= 100) {
        return write_chunk(pcm, frames);
    }
    /* volume == 0 still clocks out silence instead of muting the DAC, so the
     * amp never sees a discontinuity. */
    return write_scaled(pcm, frames, s_audio.volume);
}

esp_err_t nest_audio_stop(void)
{
    if (!s_audio.running) {
        return ESP_OK;
    }
    /* Drop the amp before the clocks stop; there is no codec to suspend. */
    pa_set(false);
    vTaskDelay(pdMS_TO_TICKS(NEST_AUDIO_PA_ON_DELAY_MS));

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
    /* Applied on the next write - the DAC has no volume register. */
    return ESP_OK;
}

uint8_t nest_audio_get_volume(void)
{
    return s_audio.volume;
}
