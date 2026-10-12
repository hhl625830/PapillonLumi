/*
 * Microphone listen probe for the ICS-43434 (Rev 2.0 board, 2026-10-12).
 *
 * CHIP IDENTITY - read this before touching anything. The board is a Rev 2.0
 * and its microphone is the ICS-43434 (TDK InvenSense). The MSM261S4030H0R
 * that appears in the older BOM and in the old schematic is a DIFFERENT,
 * discontinued part (vendor FAQ "new/old version differences": MSM261 went
 * out of production and was replaced by ICS-43434, with circuit changes but
 * the same acoustic port). The two are not pin-compatible: the ICS-43434 has
 * no CHIPEN pin at all, so there is no enable GPIO to hunt for.
 *
 * History, so the same dead ends are not re-walked:
 *   - the original probe chased the ES7210, a recording ADC that is NOT on
 *     this board (T24 / AGENTS.md). That ladder asked questions about a part
 *     that is not there and gated on it, so it never reached the real
 *     question: does the I2S1 RX path carry a live microphone signal?
 *   - this rewrite drops every ES7210/ES8311 I2C step and listens on the wire.
 *
 * THE ONE THING THAT MATTERS (TL;DR)
 * ----------------------------------
 * Reading this mic at 24-bit does not work. ESP-IDF forces mclk_multiple to a
 * multiple of 3 for 24-bit, so it has to be 384: 48000 * 384 = 18.432 MHz,
 * which the ESP32-S3 (no APLL) cannot divide cleanly out of 160 MHz - a 3.5 %
 * error. The RX sample point then walks off the data word and every read comes
 * back as a full-scale square wave that slides across the int32 container.
 *
 * 16-bit frees mclk from that rule: 256 -> 48000 * 256 = 12.288 MHz, a 0.16 %
 * error, and the sample point locks. That is the ONLY configuration measured
 * to produce audio (see FMT_16BIT_48K_MCLK256 and T26). Cost: the mic's low
 * 8 bits are dropped, which is fine for beat/level work.
 *
 * What this probe therefore does
 * ------------------------------
 * 1. FORMAT SWEEP - tries every plausible wire format and picks the one with
 *    the LOWEST level, because a mis-aligned read always saturates. (An
 *    earlier "biggest slot imbalance" rule could not separate any of them.)
 * 2. FLOATING CONTROL - repeats the sweep with DIN on an unconnected pin.
 *    "The data changes" proves nothing; only a mic can differ from an empty
 *    pin. A real microphone also has to react to a clap.
 * 3. RAW DUMP - prints the settled words in hex, which is what actually
 *    exposed the drifting sample point.
 *
 * Q6 privacy: raw PCM is never logged in bulk. Only aggregate statistics
 * (min/max/nonzero/zero-crossings/RMS) and a bounded window of words are
 * printed; NEST_MIC_PROBE_DUMP_RAW=1 opts into a wider sample dump.
 */

#include "sdkconfig.h"

#include "nest_mic_probe.h"

#if defined(CONFIG_PAPILLON_NEST_MIC_PROBE) && CONFIG_PAPILLON_NEST_MIC_PROBE

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "driver/i2s_std.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* nest_beat is L2 and this is L0: that upward reach is the one exception
 * already registered for this diagnostic in AGENTS.md §3.3, and it is what
 * lets the smoke test below run the real detector instead of a stand-in. */
#include "nest_beat.h"
#include "nest_mic.h"

static const char *TAG = "mic_probe";

/* --------------------------------------------------------------------------
 * Board wiring: MIC_WS=IO2 / MIC_SCK=IO15 / MIC_SD=IO39.
 *
 * The pin map is confirmed twice over: the vendor "internal hardware
 * connection" table for the current board lists exactly these three, and the
 * probe's FMT_SWAP_BCK_WS variant - same two pins, roles exchanged - reads
 * all zeros, which is what a microphone fed the wrong clocks outputs.
 *
 * The ICS-43434 is a clock-less I2S slave: no MCLK. IO2 is MIC_WS, NOT MCLK.
 * -------------------------------------------------------------------------- */
#define NEST_MIC_PROBE_I2S_MCK GPIO_NUM_NC
#define NEST_MIC_PROBE_I2S_BCK GPIO_NUM_15
#define NEST_MIC_PROBE_I2S_WS  GPIO_NUM_2
#define NEST_MIC_PROBE_I2S_DIN GPIO_NUM_39

/* Floating-input control pin. IO13 carries no net in the vendor GPIO table
 * (T24 §1: IO12/13/19/20 unlisted), so the I2S RX reading it is reading
 * nothing. That makes it the negative control for the one question the
 * statistics alone cannot answer: is what IO39 shows a microphone, or is it
 * just an undriven line picking up the BCLK next to it? Same clocks, same
 * slot geometry, one pin connected and one pin not. */
#define NEST_MIC_PROBE_I2S_DIN_CONTROL GPIO_NUM_13

/* --------------------------------------------------------------------------
 * Shape - 24-bit stereo, the datasheet's digital output word.
 *
 * Stereo (2 slots) is not a microphone feature, it is a probe decision: the
 * L/R SELECT pin puts the mic's data on one of the two slots, and reporting
 * both is how this run learns which one. The 24-bit word is carried in a
 * 32-bit container per slot, so bytes-per-frame is 2*4 and the PCM buffer is
 * int32_t.
 * -------------------------------------------------------------------------- */
#define NEST_MIC_PROBE_CHANNELS         2
#define NEST_MIC_PROBE_FRAMES_PER_READ  512
#define NEST_MIC_PROBE_BYTES_PER_FRAME  (NEST_MIC_PROBE_CHANNELS * 4)

/* DMA geometry matching nest_audio's TX shape. */
#define NEST_MIC_PROBE_DMA_DESC_NUM  6
#define NEST_MIC_PROBE_DMA_FRAME_NUM 240

/* Every wait is bounded; portMAX_DELAY appears nowhere (AGENTS.md SS6). */
#define NEST_MIC_PROBE_READ_TIMEOUT_MS 500

/* Rates to sweep (16 k -> 1.024 MHz BCLK, 48 k -> 3.072 MHz BCLK). The
 * ICS-43434 accepts 23-51.6 kHz in high-performance mode and 6.25-18.75 kHz
 * in low-power mode, so both land in a legal band. */
static const uint32_t k_probe_rates[] = {16000, 48000};

/* Rate used by the single-configuration diagnostics (format sweep, floating
 * control). Shared, so it lives with the other constants rather than next to
 * the one function that first needed it. */
#define NEST_MIC_PROBE_LISTEN_RATE 16000
#define NEST_MIC_PROBE_RATE_COUNT \
    (sizeof(k_probe_rates) / sizeof(k_probe_rates[0]))

/* Blocks per rate and frames per block. */
#define NEST_MIC_PROBE_BLOCKS_PER_RATE 5

/* Q6: raw PCM stays off by default. */
#define NEST_MIC_PROBE_DUMP_RAW 0

/* --------------------------------------------------------------------------
 * Workspace - one allocation, held for the whole run.
 *
 * 512 frames * 2 slots * 4 bytes = 4 KB, off the heap rather than the stack:
 * app_main's stack is 3584 bytes and a 4 KB frame on it would be fatal.
 * i2s_channel_read() copies out of the driver's DMA descriptors, so the
 * destination does not itself need to be DMA-capable.
 * -------------------------------------------------------------------------- */
typedef struct {
    int32_t pcm[NEST_MIC_PROBE_FRAMES_PER_READ * NEST_MIC_PROBE_CHANNELS];
} probe_work_t;

/* What one slot looked like across a whole rate sweep. */
typedef struct {
    int32_t  min;
    int32_t  max;
    uint32_t nonzero;
    uint32_t zero_cross;
    uint32_t count;
    double   sum_sq;
    int32_t  prev;
    bool     have_prev;
} slot_acc_t;

static void acc_reset(slot_acc_t *a)
{
    memset(a, 0, sizeof(*a));
    a->min = INT32_MAX;
    a->max = INT32_MIN;
}

static void acc_push(slot_acc_t *a, int32_t v)
{
    if (v < a->min) {
        a->min = v;
    }
    if (v > a->max) {
        a->max = v;
    }
    if (v != 0) {
        a->nonzero++;
    }
    a->sum_sq += (double)v * (double)v;
    if (a->have_prev && ((a->prev < 0) != (v < 0))) {
        a->zero_cross++;
    }
    a->prev = v;
    a->have_prev = true;
    a->count++;
}

/* Raw RMS over the int32 container. The 24-bit word's alignment inside the
 * container is itself an open question, so the RMS is reported raw rather
 * than normalised to a possibly-wrong full scale. */
static double acc_rms(const slot_acc_t *a)
{
    if (a->count == 0) {
        return 0.0;
    }
    return sqrt(a->sum_sq / (double)a->count);
}

/* --------------------------------------------------------------------------
 * Pull `frames` frames through the RX channel in 512-frame blocks, folding
 * each block into the two slot accumulators. A stall is logged once and ends
 * the sweep: retrying a silent channel just spends the budget on timeouts.
 * -------------------------------------------------------------------------- */
static size_t probe_collect(i2s_chan_handle_t rx, probe_work_t *work, size_t frames,
                            slot_acc_t acc[NEST_MIC_PROBE_CHANNELS])
{
    size_t delivered = 0;
    while (delivered < frames) {
        size_t bytes_read = 0;
        const esp_err_t err =
            i2s_channel_read(rx, work->pcm,
                             NEST_MIC_PROBE_FRAMES_PER_READ * NEST_MIC_PROBE_BYTES_PER_FRAME,
                             &bytes_read, NEST_MIC_PROBE_READ_TIMEOUT_MS);
        const size_t got = bytes_read / NEST_MIC_PROBE_BYTES_PER_FRAME;
        if (err != ESP_OK || got == 0) {
            ESP_LOGW(TAG, "rx stalled after %u/%u frames (err=%s bytes=%u) - sweep ends here",
                     (unsigned)delivered, (unsigned)frames, esp_err_to_name(err),
                     (unsigned)bytes_read);
            break;
        }
        for (size_t i = 0; i < got; ++i) {
            for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
                acc_push(&acc[s], work->pcm[i * NEST_MIC_PROBE_CHANNELS + s]);
            }
        }
        delivered += got;
    }
    return delivered;
}

/* --------------------------------------------------------------------------
 * Wire-format variants.
 *
 * The datasheet pins the frame down (24-bit in a 32-bit word, 64 SCK/WS, MSB
 * delayed one SCK) but a board can still disagree about it, and a format that
 * is off by one bit reads as full-scale thrash instead of audio - which is
 * exactly what was measured. Rather than guess, sweep the variants and let the
 * numbers say which one the board actually speaks.
 * -------------------------------------------------------------------------- */
typedef enum {
    FMT_PHILIPS_SHIFT = 0, /* standard I2S: MSB delayed one SCK  (datasheet) */
    FMT_PHILIPS_NOSHIFT,   /* Philips geometry, MSB on the first SCK         */
    FMT_MSB_LEFT,          /* left-justified (MSB) slot                      */
    FMT_PHILIPS_WS_INV,    /* standard I2S, WS polarity inverted             */
    FMT_SWAP_BCK_WS,       /* standard I2S, BCLK/WS pins exchanged           */
    /* Frame-width variants. The observed data walks across the int32
     * container one bit per frame, which is what a slot width that does not
     * match the on-wire frame looks like: the error accumulates frame by
     * frame instead of staying put. 64 SCK/WS is what the datasheet says;
     * these two are the plausible wrong answers. */
    FMT_SLOT24_WS24,       /* 48 SCK/WS frame (24-bit slot)                  */
    FMT_SLOT16_WS16,       /* 32 SCK/WS frame (16-bit slot)                  */
    /* 16-bit frees mclk from the "multiple of 3" rule, so it can use 256.
     * At 48 kHz: bclk is 3.072 MHz either way, but mclk lands on 12.288 MHz
     * (256) instead of 18.432 MHz (384). From the 160 MHz source 12.288 MHz
     * divides far more cleanly than 18.432 MHz (0.16 % vs 3.5 % error), and
     * mclk is what the RX block samples the data line with - so if the
     * sample point is drifting, this is the configuration most likely to
     * stop it. */
    FMT_16BIT_48K_MCLK256,
    FMT_COUNT
} probe_fmt_t;

static const char *fmt_name(probe_fmt_t fmt)
{
    switch (fmt) {
    case FMT_PHILIPS_SHIFT: return "philips+shift(datasheet)";
    case FMT_PHILIPS_NOSHIFT: return "philips-noshift";
    case FMT_MSB_LEFT: return "msb-left-justified";
    case FMT_PHILIPS_WS_INV: return "philips+shift+ws-inverted";
    case FMT_SWAP_BCK_WS: return "bck/ws-pins-swapped";
    case FMT_SLOT24_WS24: return "slot24/ws24 (48 SCK per frame)";
    case FMT_SLOT16_WS16: return "slot16/ws16 (32 SCK per frame)";
    case FMT_16BIT_48K_MCLK256: return "16bit@48k mclk256 (clean div)";
    default: return "?";
    }
}

/* Sample rate a variant should be measured at. Only the mclk-cleanliness
 * variant runs at 48 kHz; everything else stays at the listen rate so the
 * numbers stay comparable to earlier runs. */
static uint32_t fmt_rate(probe_fmt_t fmt)
{
    return (fmt == FMT_16BIT_48K_MCLK256) ? 48000u : (uint32_t)NEST_MIC_PROBE_LISTEN_RATE;
}

/* Bring the RX channel down. Deleting requires disabling first; disable alone
 * leaves the GPIO matrix routed and the DMA descriptors allocated, which is
 * what a later real capture channel would collide with. */
static void rx_teardown(i2s_chan_handle_t rx)
{
    esp_err_t err = i2s_channel_disable(rx);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "i2s_channel_disable failed: %s", esp_err_to_name(err));
    }
    err = i2s_del_channel(rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_del_channel failed: %s - the GPIO matrix may stay routed",
                 esp_err_to_name(err));
    }
}

/* Open + enable a 24-bit stereo RX channel on the mic pins at `rate`.
 * On any failure the half-built channel is torn down and NULL is never left
 * behind (the probe paths that used to leak a registered channel caused the
 * NEXT open to fail forever with ESP_ERR_INVALID_STATE). */
static esp_err_t rx_open(uint32_t rate, gpio_num_t din, probe_fmt_t fmt,
                         i2s_chan_handle_t *out_rx)
{
    *out_rx = NULL;

    const i2s_chan_config_t chan_cfg = {
        .id = I2S_NUM_AUTO,
        .role = I2S_ROLE_MASTER,
        .dma_desc_num = NEST_MIC_PROBE_DMA_DESC_NUM,
        .dma_frame_num = NEST_MIC_PROBE_DMA_FRAME_NUM,
        .auto_clear = true,
    };
    i2s_chan_handle_t rx = NULL;
    esp_err_t err = i2s_new_channel(&chan_cfg, NULL, &rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel(RX) failed: %s", esp_err_to_name(err));
        return err;
    }

    /* 24-bit forces mclk_multiple to a multiple of 3 (ESP-IDF v6 hard check),
     * hence 384. 16-bit has no such constraint and 256 divides far more
     * cleanly out of the 160 MHz source (see FMT_16BIT_48K_MCLK256). */
    const i2s_std_clk_config_t clk_cfg = {
        .sample_rate_hz = rate,
        .clk_src = I2S_CLK_SRC_DEFAULT,
        .mclk_multiple = (fmt == FMT_16BIT_48K_MCLK256) ? I2S_MCLK_MULTIPLE_256
                                                        : I2S_MCLK_MULTIPLE_384,
    };
    /* The DEFAULT_CONFIG macros expand to a brace initialiser, so they can
     * initialise a declaration but cannot be assigned to one - hence the
     * compound-literal cast. */
#define PHILIPS_CFG ((i2s_std_slot_config_t)I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG( \
        I2S_DATA_BIT_WIDTH_24BIT, I2S_SLOT_MODE_STEREO))
#define MSB_CFG ((i2s_std_slot_config_t)I2S_STD_MSB_SLOT_DEFAULT_CONFIG( \
        I2S_DATA_BIT_WIDTH_24BIT, I2S_SLOT_MODE_STEREO))
#define PHILIPS_CFG_16 ((i2s_std_slot_config_t)I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG( \
        I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO))

    i2s_std_slot_config_t slot_cfg;
    switch (fmt) {
    case FMT_16BIT_48K_MCLK256:
        slot_cfg = PHILIPS_CFG_16;
        break;
    case FMT_MSB_LEFT:
        slot_cfg = MSB_CFG;
        break;
    case FMT_PHILIPS_NOSHIFT:
        slot_cfg = PHILIPS_CFG;
        slot_cfg.bit_shift = false;
        break;
    case FMT_PHILIPS_WS_INV:
        slot_cfg = PHILIPS_CFG;
        slot_cfg.ws_pol = true;
        break;
    default:
        slot_cfg = PHILIPS_CFG;
        break;
    }
#undef PHILIPS_CFG
#undef PHILIPS_CFG_16
#undef MSB_CFG
    /* 64 SCK/WS per the datasheet: the slot is 32 bits wide regardless of the
     * 24-bit word inside it. ws_width must track slot_bit_width - Philips I2S
     * drives WS high for one full slot, not the 24 that DEFAULT_CONFIG copies
     * from data_bit_width. Left at 24 the WS line flips early and splits one
     * word across both slots. */
    if (fmt == FMT_SLOT24_WS24) {
        slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_24BIT;
        slot_cfg.ws_width = 24;
    } else if (fmt == FMT_SLOT16_WS16) {
        slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_16BIT;
        slot_cfg.ws_width = 16;
    } else {
        slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
        slot_cfg.ws_width = I2S_SLOT_BIT_WIDTH_32BIT;
    }

    const i2s_std_config_t std_cfg = {
        .clk_cfg = clk_cfg,
        .slot_cfg = slot_cfg,
        .gpio_cfg = {
            .mclk = NEST_MIC_PROBE_I2S_MCK,
            /* FMT_SWAP_BCK_WS tests the "vendor table labels the pins the
             * other way round" hypothesis: same two pins, opposite roles. */
            .bclk = (fmt == FMT_SWAP_BCK_WS) ? GPIO_NUM_2 : NEST_MIC_PROBE_I2S_BCK,
            .ws = (fmt == FMT_SWAP_BCK_WS) ? GPIO_NUM_15 : NEST_MIC_PROBE_I2S_WS,
            .dout = I2S_GPIO_UNUSED,
            .din = din,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    err = i2s_channel_init_std_mode(rx, &std_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_init_std_mode failed: %s", esp_err_to_name(err));
        rx_teardown(rx);
        return err;
    }
    err = i2s_channel_enable(rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_enable failed: %s", esp_err_to_name(err));
        rx_teardown(rx);
        return err;
    }

    *out_rx = rx;
    return ESP_OK;
}

#if NEST_MIC_PROBE_DUMP_RAW
static void dump_raw_window(const probe_work_t *work, size_t frames)
{
    ESP_LOGW(TAG, "raw dump of %u frames (NEST_MIC_PROBE_DUMP_RAW=1)", (unsigned)frames);
    for (size_t i = 0; i < frames && i < NEST_MIC_PROBE_FRAMES_PER_READ; ++i) {
        ESP_LOGW(TAG, "  [%u] %d %d", (unsigned)i, (int)work->pcm[i * NEST_MIC_PROBE_CHANNELS],
                 (int)work->pcm[i * NEST_MIC_PROBE_CHANNELS + 1]);
    }
}
#endif

/* --------------------------------------------------------------------------
 * One sample-rate sweep: open RX at `rate`, read blocks, print the first block
 * header (so the bit alignment is visible) and per-slot statistics, close.
 * Returns the slot (0 or 1) that carried the stronger signal, or -1 when
 * neither slot moved (all-zero / constant across every block).
 * -------------------------------------------------------------------------- */
static int probe_one_rate(uint32_t rate, gpio_num_t din, probe_fmt_t fmt, probe_work_t *work,
                          slot_acc_t acc_out[NEST_MIC_PROBE_CHANNELS])
{
    ESP_LOGI(TAG, "--- rate %" PRIu32 " Hz din=IO%d fmt=%s ---", rate, (int)din, fmt_name(fmt));

    slot_acc_t acc[NEST_MIC_PROBE_CHANNELS];
    for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
        acc_reset(&acc[s]);
    }

    i2s_chan_handle_t rx = NULL;
    esp_err_t err = rx_open(rate, din, fmt, &rx);
    if (err != ESP_OK) {
        return -1;
    }

    i2s_chan_info_t info;
    if (i2s_channel_get_info(rx, &info) == ESP_OK) {
        ESP_LOGI(TAG, "I2S clocks: mclk=%u Hz bclk=%u Hz", (unsigned)info.mclk_hz,
                 (unsigned)info.bclk_hz);
    }

    bool printed_header = false;
    for (int b = 0; b < NEST_MIC_PROBE_BLOCKS_PER_RATE; ++b) {
        size_t bytes_read = 0;
        const esp_err_t rd =
            i2s_channel_read(rx, work->pcm,
                             NEST_MIC_PROBE_FRAMES_PER_READ * NEST_MIC_PROBE_BYTES_PER_FRAME,
                             &bytes_read, NEST_MIC_PROBE_READ_TIMEOUT_MS);
        const size_t frames = bytes_read / NEST_MIC_PROBE_BYTES_PER_FRAME;
        if (rd != ESP_OK || frames == 0) {
            ESP_LOGW(TAG, "  block %d: no data (err=%s bytes=%u)", b, esp_err_to_name(rd),
                     (unsigned)bytes_read);
            continue;
        }
        if (!printed_header) {
            ESP_LOGI(TAG, "  first8 (int32 container, hex):");
            const size_t n = (frames * NEST_MIC_PROBE_CHANNELS) < 8u
                                 ? (frames * NEST_MIC_PROBE_CHANNELS)
                                 : 8u;
            for (size_t i = 0; i < n; ++i) {
                ESP_LOGI(TAG, "    [%u] 0x%08X", (unsigned)i, (unsigned)work->pcm[i]);
            }
            printed_header = true;
        }
        for (size_t i = 0; i < frames; ++i) {
            for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
                acc_push(&acc[s], work->pcm[i * NEST_MIC_PROBE_CHANNELS + s]);
            }
        }
        if (b == NEST_MIC_PROBE_BLOCKS_PER_RATE - 1) {
            /* The first block may still hold the mic's power-up transient; the
             * last block shows the settled line. Hex on both slots, enough
             * words to identify the bit pattern: an alternating 0x55../0xAA..
             * square wave means the line carries a clock, small wandering
             * values mean audio, chaos means an undriven line. */
            const size_t n = frames < 12u ? frames : 12u;
            for (size_t i = 0; i < n; ++i) {
                ESP_LOGI(TAG, "  raw[%2u] L=0x%08" PRIX32 " R=0x%08" PRIX32, (unsigned)i,
                         (uint32_t)work->pcm[i * NEST_MIC_PROBE_CHANNELS],
                         (uint32_t)work->pcm[i * NEST_MIC_PROBE_CHANNELS + 1]);
            }
        }
#if NEST_MIC_PROBE_DUMP_RAW
        if (b == 0) {
            dump_raw_window(work, frames);
        }
#endif
    }

    int live_slot = -1;
    double live_span = 0.0;
    for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
        /* span in double: the int32 container holds a 24-bit word shifted up
         * to nearly full scale, so max - min can exceed INT32_MAX and overflow
         * if done in integer arithmetic. */
        const double span = (double)acc[s].max - (double)acc[s].min;
        const bool constant = (acc[s].min == acc[s].max);
        const char *state = constant ? (acc[s].min == 0 ? "all-zero" : "stuck-constant")
                                     : "varying";
        ESP_LOGI(TAG, "  slot%d: min=%d max=%d span=%.0f nonzero=%u/%u zc=%u rms=%.0f -> %s",
                 s, (int)acc[s].min, (int)acc[s].max, span, (unsigned)acc[s].nonzero,
                 (unsigned)acc[s].count, (unsigned)acc[s].zero_cross, acc_rms(&acc[s]), state);
        if (!constant && span > live_span) {
            live_span = span;
            live_slot = s;
        }
    }

    if (live_slot < 0) {
        ESP_LOGW(TAG, "  rate %" PRIu32 " Hz: neither slot varied - no live signal at this rate",
                 rate);
    } else {
        ESP_LOGI(TAG, "  rate %" PRIu32 " Hz: signal observed on slot%d (span %.0f)", rate,
                 live_slot, live_span);
    }

    if (acc_out != NULL) {
        memcpy(acc_out, acc, sizeof(acc));
    }

    rx_teardown(rx);
    return live_slot;
}

/* --------------------------------------------------------------------------
 * Continuous listen (diagnostic follow-up).
 *
 * The one-shot sweep above proves the chain is wired, but it cannot say which
 * I2S slot the microphone actually drives: with the L/R SELECT strap open the
 * un-driven slot reads as floating full-scale noise, so both slots look
 * "varying" (measured 2026-10-12: slot0 and slot1 RMS within 0.05 % of each
 * other). The way to tell them apart is to put energy into the room and watch
 * which slot's level MOVES - which is what this does.
 *
 * Each 0.5 s window prints both slots' RMS and peak. A window whose RMS jumps
 * well above its own running baseline is marked <<< BURST on the slot that
 * moved; clap or speak and the driven slot shows the marks, the floating slot
 * does not. Baseline is only updated on quiet windows so a burst does not
 * teach the detector to expect loud.
 * -------------------------------------------------------------------------- */
#define NEST_MIC_PROBE_LISTEN_WINDOWS  40   /* 0.5 s each -> 20 s session */
#define NEST_MIC_PROBE_BURST_FACTOR    1.8  /* RMS x this = a slot moved     */

void nest_mic_probe_listen(void)
{
    ESP_LOGI(TAG, "=== MIC continuous listen: clap / speak, watch which slot moves ===");

    /* 48 kHz / 16-bit / mclk 256 is the one configuration that reads a stable
     * word instead of a drifting one (see FMT_16BIT_48K_MCLK256). 24-bit needs
     * mclk 384, which does not divide cleanly enough on this chip and makes
     * the sample point walk off the data. */
    const uint32_t rate = 48000;
    i2s_chan_handle_t rx = NULL;
    if (rx_open(rate, NEST_MIC_PROBE_I2S_DIN, FMT_16BIT_48K_MCLK256, &rx) != ESP_OK) {
        ESP_LOGE(TAG, "listen: cannot open the RX channel");
        return;
    }

    probe_work_t *work = heap_caps_malloc(sizeof(probe_work_t), MALLOC_CAP_INTERNAL);
    if (work == NULL) {
        ESP_LOGE(TAG, "listen: cannot allocate workspace");
        rx_teardown(rx);
        return;
    }

    /* A 0.5 s window read as ceil(rate/2 / 512) blocks. */
    const uint32_t window_frames = rate / 2;
    const uint32_t blocks = (window_frames + NEST_MIC_PROBE_FRAMES_PER_READ - 1) /
                            NEST_MIC_PROBE_FRAMES_PER_READ;

    double base_rms[NEST_MIC_PROBE_CHANNELS] = {0.0, 0.0};
    bool have_base = false;

    for (uint32_t w = 0; w < NEST_MIC_PROBE_LISTEN_WINDOWS; ++w) {
        uint64_t peak[NEST_MIC_PROBE_CHANNELS] = {0, 0};
        double sum_sq[NEST_MIC_PROBE_CHANNELS] = {0.0, 0.0};
        uint32_t cnt[NEST_MIC_PROBE_CHANNELS] = {0, 0};

        for (uint32_t b = 0; b < blocks; ++b) {
            size_t bytes_read = 0;
            const esp_err_t rd =
                i2s_channel_read(rx, work->pcm, sizeof(work->pcm), &bytes_read,
                                 NEST_MIC_PROBE_READ_TIMEOUT_MS);
            const size_t frames = bytes_read / NEST_MIC_PROBE_BYTES_PER_FRAME;
            if (rd != ESP_OK || frames == 0) {
                break;
            }
            for (size_t i = 0; i < frames; ++i) {
                for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
                    const int32_t v = work->pcm[i * NEST_MIC_PROBE_CHANNELS + s];
                    const uint64_t mag = (v < 0) ? (uint64_t)(-(int64_t)v) : (uint64_t)v;
                    if (mag > peak[s]) {
                        peak[s] = mag;
                    }
                    sum_sq[s] += (double)v * (double)v;
                    cnt[s]++;
                }
            }
        }

        double rms[NEST_MIC_PROBE_CHANNELS];
        bool burst[NEST_MIC_PROBE_CHANNELS] = {false, false};
        for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
            rms[s] = cnt[s] ? sqrt(sum_sq[s] / (double)cnt[s]) : 0.0;
            if (have_base && rms[s] > base_rms[s] * NEST_MIC_PROBE_BURST_FACTOR) {
                burst[s] = true;
            }
        }
        if (!have_base) {
            base_rms[0] = rms[0];
            base_rms[1] = rms[1];
            have_base = true;
        }

        ESP_LOGI(TAG, "[t=%4.1fs] L rms=%10.0f peak=%10llu | R rms=%10.0f peak=%10llu%s%s",
                 (double)(w + 1) * 0.5, rms[0], (unsigned long long)peak[0],
                 rms[1], (unsigned long long)peak[1],
                 burst[0] ? "  <<< L BURST" : "", burst[1] ? "  <<< R BURST" : "");

        /* A burst must not teach the baseline to expect loud: update only the
         * slots that stayed quiet this window. */
        for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
            if (!burst[s]) {
                base_rms[s] = base_rms[s] * 0.8 + rms[s] * 0.2;
            }
        }
    }

    heap_caps_free(work);
    rx_teardown(rx);
    ESP_LOGI(TAG, "=== listen session done ===");
}

/* --------------------------------------------------------------------------
 * Wire-format sweep.
 *
 * The mic is mono: it drives one slot and tri-states the other. So the format
 * that is right is the one where ONE slot carries a sane audio level and the
 * other goes quiet. Both slots thrashing at full scale - which is what every
 * measurement so far has shown - is the signature of a bit alignment that is
 * off, not of a loud room. Sweep the variants and read the numbers.
 * -------------------------------------------------------------------------- */
static probe_fmt_t sweep_formats(probe_work_t *work)
{
    ESP_LOGI(TAG, "=== FORMAT SWEEP: which wire format does this board speak? ===");
    probe_fmt_t best = FMT_PHILIPS_SHIFT;
    double best_score = -1.0;
    for (int f = 0; f < (int)FMT_COUNT; ++f) {
        slot_acc_t acc[NEST_MIC_PROBE_CHANNELS];
        const probe_fmt_t fmt = (probe_fmt_t)f;
        const int slot = probe_one_rate(fmt_rate(fmt), NEST_MIC_PROBE_I2S_DIN, fmt, work, acc);
        if (slot < 0) {
            ESP_LOGW(TAG, "  fmt=%-32s -> no data", fmt_name(fmt));
            continue;
        }
        const double r0 = acc_rms(&acc[0]);
        const double r1 = acc_rms(&acc[1]);
        ESP_LOGI(TAG, "  fmt=%-32s slot0 rms=%12.0f slot1 rms=%12.0f  ratio=%6.2f", fmt_name(fmt),
                 r0, r1, r1 > 0.0 ? r0 / r1 : 0.0);
        /* Score = how much one slot dominates the other. A correct mono read
         * drives one slot and leaves the other tri-stated (near zero with the
         * pull-down), so the imbalance is large. A wrong alignment copies the
         * same thrash into both slots and the imbalance collapses. */
        /* Lowest level wins. Every mis-aligned read saturates to full scale
         * because the sample point walks off the data word, so a correct read
         * is the one that comes back with the mic's actual (small) output
         * level rather than a full-scale thrash. That is a far sharper
         * discriminator than slot imbalance, which sat near 0 for every
         * variant including this one. */
        const double level = r0 + r1;
        if (best_score < 0.0 || level < best_score) {
            best_score = level;
            best = fmt;
        }
    }
    ESP_LOGI(TAG, "=== FORMAT SWEEP done: best=%s (combined rms %.0f) ===", fmt_name(best),
             best_score);
    return best;
}

/* --------------------------------------------------------------------------
 * Floating-input control.
 *
 * Every statistic above proves only "the pin is not constant", which a
 * microphone and an undriven line both satisfy - and an undriven line next to
 * a running BCLK picks up plenty. This is the test that separates them: run
 * the identical sweep twice, once with DIN on the mic's SD pin and once with
 * DIN on a pin that has nothing attached to it. Only a real microphone can
 * make those two come out different.
 *
 * Returns true when the mic pin carries a signal the empty pin does not.
 * -------------------------------------------------------------------------- */
static bool run_floating_control(probe_work_t *work, probe_fmt_t fmt)
{
    ESP_LOGI(TAG, "=== CONTROL: identical clocks, DIN=MIC_SD(IO%d) vs unconnected IO%d ===",
             (int)NEST_MIC_PROBE_I2S_DIN, (int)NEST_MIC_PROBE_I2S_DIN_CONTROL);

    slot_acc_t real[NEST_MIC_PROBE_CHANNELS];
    slot_acc_t ctrl[NEST_MIC_PROBE_CHANNELS];
    const int real_slot =
        probe_one_rate(NEST_MIC_PROBE_LISTEN_RATE, NEST_MIC_PROBE_I2S_DIN, fmt, work, real);
    /* A return of -1 from the control pin is the EXPECTED outcome: an
     * unconnected pin is dead. Only a dead MIC pin is inconclusive. */
    if (real_slot < 0) {
        ESP_LOGW(TAG, "CONTROL inconclusive: the mic pin produced no data");
        return false;
    }
    const int ctrl_slot = probe_one_rate(NEST_MIC_PROBE_LISTEN_RATE,
                                         NEST_MIC_PROBE_I2S_DIN_CONTROL, fmt, work, ctrl);

    /* RMS is the statistic that tracks how much energy is on the line. */
    double real_rms = 0.0;
    double ctrl_rms = 0.0;
    for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
        real_rms += acc_rms(&real[s]);
        ctrl_rms += acc_rms(&ctrl[s]);
    }
    real_rms /= (double)NEST_MIC_PROBE_CHANNELS;
    ctrl_rms /= (double)NEST_MIC_PROBE_CHANNELS;

    const double ratio = (ctrl_rms > 0.0) ? (real_rms / ctrl_rms) : 0.0;
    ESP_LOGI(TAG, "CONTROL mic-pin rms=%.0f  floating-pin rms=%.0f  ratio=%.2f", real_rms,
             ctrl_rms, ratio);

    /* Within +/-33 %: the same line as far as the statistics can tell. */
    const bool same = (ratio > 0.75 && ratio < 1.33);
    if (same) {
        ESP_LOGE(TAG, "CONTROL VERDICT: IO%d and an unconnected pin read the same (ratio %.2f). "
                      "what is on IO%d is NOT a microphone - it is an undriven line. Check "
                      "CHIPEN/MIC_EN level (low = powered down), VDD, and solder.",
                 (int)NEST_MIC_PROBE_I2S_DIN, ratio, (int)NEST_MIC_PROBE_I2S_DIN);
    } else {
        ESP_LOGI(TAG, "CONTROL VERDICT: IO%d differs from an unconnected pin (ratio %.2f) - "
                      "there is a driven signal there.",
                 (int)NEST_MIC_PROBE_I2S_DIN, ratio);
    }
    return !same;
}

/* --------------------------------------------------------------------------
 * Capture smoke test: nest_mic -> nest_beat, end to end.
 *
 * The two halves are each verified on their own - the probe shows the wire
 * carries something, and nest_beat's host test shows the detector works on
 * synthetic PCM. What neither shows is that they agree: that the capture rate
 * matches what the detector was configured for, and that a clap in the room
 * becomes rising energy with onsets on it rather than a flat line.
 * -------------------------------------------------------------------------- */
typedef struct {
    uint32_t blocks;
    uint32_t samples;
    uint32_t frames_out;
    uint32_t onsets;
    int      peak;
    double   sum_sq;
    float    energy_min;
    float    energy_max;
} smoke_t;

static void smoke_sink(const int16_t *mono, size_t frames, void *ctx)
{
    smoke_t *s = (smoke_t *)ctx;
    for (size_t i = 0; i < frames; ++i) {
        const int mag = (mono[i] < 0) ? -(int)mono[i] : (int)mono[i];
        if (mag > s->peak) {
            s->peak = mag;
        }
        s->sum_sq += (double)mono[i] * (double)mono[i];
    }
    s->samples += (uint32_t)frames;
    s->blocks++;

    s->frames_out += (uint32_t)nest_beat_push_pcm(mono, frames);

    nest_beat_frame_t f;
    while (nest_beat_pop(&f)) {
        if (f.onset) {
            s->onsets++;
        }
        if (f.energy > s->energy_max) {
            s->energy_max = f.energy;
        }
        if (f.energy < s->energy_min) {
            s->energy_min = f.energy;
        }
    }
}

void nest_mic_probe_capture_smoke(void)
{
    ESP_LOGI(TAG, "=== CAPTURE SMOKE: nest_mic -> nest_beat, end to end ===");

    smoke_t s = { .energy_min = 1.0e30f, .energy_max = 0.0f };

    if (!nest_beat_configure(NEST_MIC_DEFAULT_SAMPLE_RATE_HZ, 1)) {
        ESP_LOGE(TAG, "smoke: nest_beat_configure refused the stream shape");
        return;
    }
    nest_beat_reset();

    const esp_err_t err = nest_mic_start(NEST_MIC_DEFAULT_SAMPLE_RATE_HZ, smoke_sink, &s);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "smoke: capture would not start: %s", esp_err_to_name(err));
        return;
    }

    /* Five 3 s windows. Printed incrementally on purpose: the point of this
     * test is the SHAPE over time - a clap has to show up as a window whose
     * energy is above its neighbours, and a single summary at the end would
     * hide exactly the thing being looked for. */
    for (int w = 0; w < 5; ++w) {
        const uint32_t blocks0 = s.blocks;
        const uint32_t onsets0 = s.onsets;
        const double sq0 = s.sum_sq;
        const uint32_t n0 = s.samples;
        vTaskDelay(pdMS_TO_TICKS(3000));
        const uint32_t dn = s.samples - n0;
        const double rms = dn ? sqrt((s.sum_sq - sq0) / (double)dn) : 0.0;
        ESP_LOGI(TAG, "[win %d] blocks=%4u rms=%8.1f peak=%6d onsets=+%u frames=%u",
                 w, (unsigned)(s.blocks - blocks0), rms, s.peak,
                 (unsigned)(s.onsets - onsets0), (unsigned)s.frames_out);
    }

    nest_mic_stop();

    const double rms_all = s.samples ? sqrt(s.sum_sq / (double)s.samples) : 0.0;
    ESP_LOGI(TAG, "smoke done: samples=%u blocks=%u frames=%u onsets=%u",
             (unsigned)s.samples, (unsigned)s.blocks, (unsigned)s.frames_out,
             (unsigned)s.onsets);
    ESP_LOGI(TAG, "  level: rms=%.1f peak=%d (int16 full scale %d)", rms_all, s.peak, 32767);
    ESP_LOGI(TAG, "  beat energy range: %.4f .. %.4f", (double)s.energy_min,
             (double)s.energy_max);

    nest_beat_stats_t st;
    if (nest_beat_stats(&st)) {
        ESP_LOGI(TAG, "  detector: noise_floor=%.4f tempo_locked=%s bpm=%.1f conf=%.2f",
                 (double)st.noise_floor, st.tempo_locked ? "yes" : "no", (double)st.bpm,
                 (double)st.confidence);
    }

    /* The verdict a reader actually wants: did the detector see a signal that
     * moved? A working chain on a quiet desk still shows a non-zero RMS; a
     * chain that is mis-configured shows either nothing at all or a level
     * pinned near full scale. */
    if (s.samples == 0) {
        ESP_LOGE(TAG, "SMOKE VERDICT: FAIL - capture produced no samples");
    } else if (s.frames_out == 0) {
        ESP_LOGE(TAG, "SMOKE VERDICT: FAIL - PCM arrived but the detector emitted no frames");
    } else if (s.peak > 30000) {
        ESP_LOGE(TAG, "SMOKE VERDICT: SUSPECT - level pinned near full scale (peak %d); "
                      "that is the mis-configured signature, not audio",
                 s.peak);
    } else {
        ESP_LOGI(TAG, "SMOKE VERDICT: OK - capture fed the detector and frames came out; "
                      "clap during the window and onsets/energy should move with it");
    }
}

/* --------------------------------------------------------------------------
 * Driver
 * -------------------------------------------------------------------------- */
void nest_mic_probe_run(void)
{
    ESP_LOGI(TAG, "=== MIC listen probe (ICS-43434, I2S digital out; Rev2.0 board) ===");
    ESP_LOGI(TAG, "I2S RX pin map: mclk=%d bclk=%d ws=%d din=%d dout=UNUSED",
             NEST_MIC_PROBE_I2S_MCK, NEST_MIC_PROBE_I2S_BCK, NEST_MIC_PROBE_I2S_WS,
             NEST_MIC_PROBE_I2S_DIN);
    ESP_LOGI(TAG, "shape: 24-bit / %u slot(s), %u block(s) per rate, read timeout %u ms",
             (unsigned)NEST_MIC_PROBE_CHANNELS, (unsigned)NEST_MIC_PROBE_BLOCKS_PER_RATE,
             (unsigned)NEST_MIC_PROBE_READ_TIMEOUT_MS);
    ESP_LOGI(TAG, "note: no I2C control on this mic; L/R SELECT pin chooses the slot, and this "
                  "run reports both slots so the wiring can be read off the log");

    probe_work_t *work = heap_caps_malloc(sizeof(probe_work_t), MALLOC_CAP_INTERNAL);
    if (work == NULL) {
        ESP_LOGE(TAG, "VERDICT: MIC_ABSENT(INCONCLUSIVE) - cannot allocate %u bytes of probe "
                      "workspace",
                 (unsigned)sizeof(probe_work_t));
        return;
    }

    /* The wire format is the first unknown: a format that is off by one bit
     * reads as full-scale thrash, which is what every run has shown. Ask the
     * board which format it speaks before drawing any verdict. */
    const probe_fmt_t fmt = sweep_formats(work);

    int best_rate = -1;
    int best_slot = -1;
    for (size_t i = 0; i < NEST_MIC_PROBE_RATE_COUNT; ++i) {
        const int slot =
            probe_one_rate(k_probe_rates[i], NEST_MIC_PROBE_I2S_DIN, fmt, work, NULL);
        if (slot >= 0 && best_slot < 0) {
            best_rate = (int)k_probe_rates[i];
            best_slot = slot;
        }
    }

    if (best_slot < 0) {
        heap_caps_free(work);
        ESP_LOGE(TAG, "VERDICT: MIC_ABSENT - no sample rate produced a varying signal on either "
                      "slot. The I2S RX path ran, but the wire stayed flat. The ICS-43434 has "
                      "no CHIPEN pin and no I2C address, so there is nothing to query: check "
                      "VDD, the LR strap, and whether the part is actually soldered.");
        return;
    }

    /* "Not constant" is not the same as "a microphone", so the verdict waits
     * for the negative control before claiming MIC_PRESENT. */
    const bool driven = run_floating_control(work, fmt);

    heap_caps_free(work);

    if (!driven) {
        ESP_LOGE(TAG, "VERDICT: MIC_ABSENT(UNDRIVEN) - slot%d at %d Hz looks live by the "
                      "varying-signal test, but an unconnected pin looks the same. Treat the "
                      "listen chain as NOT working until CHIPEN/MIC_EN level, VDD and solder "
                      "are checked on the board.",
                 best_slot, best_rate);
        return;
    }
    ESP_LOGI(TAG, "VERDICT: MIC_PRESENT - live signal on slot%d at %d Hz. The I2S1 RX listen "
                  "chain is wired and the microphone is producing data.",
             best_slot, best_rate);
}

#else /* !CONFIG_PAPILLON_NEST_MIC_PROBE */

/* Kconfig off: the whole diagnostic compiles away (see nest_mic_probe.h). */

#endif /* CONFIG_PAPILLON_NEST_MIC_PROBE */
