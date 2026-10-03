/*
 * STEP 05 / T01 - one-shot microphone hardware probe. See nest_mic_probe.h for
 * why this exists, why it is allowed to read nest_beat, and why its I2S
 * channel is throwaway.
 *
 * The five steps are the ones fixed by docs/PLAN/STEP05_rhythm_chain_2026-10-03.md
 * SS5.3; the GO / NO-GO thresholds they feed are SS5.1. Read that document for
 * the reasoning - this file is the implementation, not the argument.
 *
 * Two rules shape the code more than anything else:
 *
 *   1. T01 writes NO codec register. Every ES7210 access below is a read. The
 *      register sequence (reset / CLK_ON_OFF / POWER_DOWN / MICBIAS / GAIN)
 *      belongs to T02's nest_es7210.c. Consequence: a first run is *expected*
 *      to end in "ES7210 ACKs, registers read back, RX returns all zeros",
 *      and that is reported as NO-GO-B pointing at T02 - not worked around.
 *      Do not "fix" it by writing registers here.
 *
 *   2. Nothing here blocks forever. Every I2S read and every settle is bounded
 *      (500 ms / 300 ms), and the I2C scan uses a deliberately short per-
 *      address budget so a dead bus cannot turn a diagnostic into a hang.
 */

/* sdkconfig.h is included explicitly, and it must come before the #if below.
 * ESP-IDF does not pass CONFIG_* on the compiler command line; the macros
 * arrive only through sdkconfig.h, which most ESP-IDF headers include
 * transitively. A file whose first include is its own thin header therefore
 * sees an *undefined* CONFIG_PAPILLON_NEST_MIC_PROBE and silently compiles to
 * nothing, while app_main.c - which has already pulled sdkconfig.h in through
 * other headers - sees it defined and emits the call. That mismatch is a
 * link-time undefined reference, and it is exactly what happened the first
 * time this was built. Naming the header makes the guard mean what it says. */
#include "sdkconfig.h"

#include "nest_mic_probe.h"

#if defined(CONFIG_PAPILLON_NEST_MIC_PROBE) && CONFIG_PAPILLON_NEST_MIC_PROBE

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nest_beat.h"
#include "nest_i2c.h"

static const char *TAG = "mic_probe";

/* --------------------------------------------------------------------------
 * Board wiring
 *
 * MCK/BCK/WS match nest_audio.c so the codec sees the same clock tree it will
 * see later. DIN is IO47 - the net the schematic labels as the recording data
 * input - and is the whole point of the exercise: it is also what nest_audio
 * drives as playback DOUT. The probe runs before nest_audio_init() and gives
 * its channel no DOUT at all, so "am I reading the codec or my own speaker?"
 * has exactly one possible answer. See SS4.3 for the failure this avoids.
 * -------------------------------------------------------------------------- */
#define NEST_MIC_PROBE_I2S_MCK GPIO_NUM_2
#define NEST_MIC_PROBE_I2S_BCK GPIO_NUM_48
#define NEST_MIC_PROBE_I2S_WS  GPIO_NUM_38
#define NEST_MIC_PROBE_I2S_DIN GPIO_NUM_47

/* MIC_SD (IO39) - the microphone array enable. Which level enables it is NOT
 * established by any document this project holds, and SS5.3 Step 3 is explicit
 * that it must not be written down as fact. So it is a single overridable
 * macro, its current value is printed on every run, and Step 3 measures both
 * levels rather than assuming either. Change it if the measurement says so. */
#define NEST_MIC_SD_PIN GPIO_NUM_39
#define NEST_MIC_SD_ACTIVE_LEVEL 1

/* --------------------------------------------------------------------------
 * Shape
 *
 * 16 kHz / 16 bit / STEREO. Stereo because the ES7210's SDOUT1 carries two
 * slots in standard I2S (MIC1 / MIC2) and this probe needs to see whether both
 * are alive - SS5.3 Step 5 turns exactly that observation into the verdict on
 * nest_beat's slot-0 assumption. MCLK is I2S_STD_CLK_DEFAULT_CONFIG's 256*fs,
 * and the value the driver actually programmed is read back and logged rather
 * than asserted here.
 * -------------------------------------------------------------------------- */
#define NEST_MIC_PROBE_SAMPLE_RATE_HZ   16000
#define NEST_MIC_PROBE_CHANNELS         2
#define NEST_MIC_PROBE_FRAMES_PER_READ  512
#define NEST_MIC_PROBE_BYTES_PER_FRAME  (NEST_MIC_PROBE_CHANNELS * 2)

/* DMA geometry. Six descriptors of 240 frames is the same shape nest_audio
 * uses for TX; ~5.6 KB of internal DMA, allocated and released with the
 * channel. */
#define NEST_MIC_PROBE_DMA_DESC_NUM  6
#define NEST_MIC_PROBE_DMA_FRAME_NUM 240

/* Every wait in this module is bounded. 500 ms is the project-wide figure
 * (AGENTS.md SS6); portMAX_DELAY appears nowhere. */
#define NEST_MIC_PROBE_READ_TIMEOUT_MS 500
#define NEST_MIC_PROBE_SD_SETTLE_MS    300

/* I2C scan budget. The MAIN bus allows 1000 ms per transfer, which is right
 * for the RTC but catastrophic for 112 probe attempts. i2c_master_probe()
 * returns on the address ACK/NACK, so the timeout only matters on a wedged
 * bus - 20 ms bounds the worst case at ~2.2 s for the whole scan. */
#define NEST_MIC_PROBE_I2C_TIMEOUT_MS 20
#define NEST_MIC_PROBE_SCAN_FIRST     0x08
#define NEST_MIC_PROBE_SCAN_LAST      0x77
/* "  0xNN ACK  " per address, plus terminator, for the 112 addresses scanned. */
#define NEST_MIC_PROBE_SCAN_LINE_MAX 1408

/* Step 3/4/5 shape. */
#define NEST_MIC_PROBE_SD_MEASURE_MS   300
#define NEST_MIC_PROBE_STEP4_BLOCKS    5
#define NEST_MIC_PROBE_STEP5_WINDOWS   20
#define NEST_MIC_PROBE_STEP5_WINDOW_MS 500

/* --------------------------------------------------------------------------
 * Verdict thresholds
 *
 * PROBE_PRESENT_RATIO is PRD Q5's "the clap peak reached 4x the silent
 * baseline"; the baseline is the quietest 500 ms window observed over the 10 s,
 * which is the closest this probe can get to "the room was quiet" without a
 * button. It is used for the log line Step 5 prints; the final verdict keys off
 * the energy floor and the onset count, which are the two criteria PRD Q5
 * states directly.
 *
 * PROBE_SILENT_EPS is NOT a specification value - it is this probe's working
 * threshold for "energy is indistinguishable from zero", marked 待确认 for
 * exactly that reason: 1e-4 in nest_beat's normalised units is about 3 LSB of
 * RMS. Real hardware may want a different number, and the 10 s log above it is
 * the evidence for choosing one.
 * -------------------------------------------------------------------------- */
#define NEST_MIC_PROBE_PRESENT_RATIO 4.0f
#define NEST_MIC_PROBE_SILENT_EPS    1.0e-4f

/* Q6 privacy constraint. Raw PCM is never logged by default. Flip this to 1 to
 * let a varying-but-unexplainable window dump its samples - and then only. */
#define NEST_MIC_PROBE_DUMP_RAW 0

/* --------------------------------------------------------------------------
 * Workspace - one allocation, held for the whole run
 *
 * 2 KB of PCM plus a 1.4 KB scan line, off the heap rather than the stack
 * because app_main runs on the main task, whose stack is 3584 bytes
 * (CONFIG_ESP_MAIN_TASK_STACK_SIZE) - a 2 KB frame would be more than half of
 * it. Allocated once, released before returning, never recycled in a loop.
 *
 * i2s_channel_read() memcpy's out of the driver's own DMA descriptor into this
 * buffer, so the destination does not itself need to be DMA-capable.
 * -------------------------------------------------------------------------- */
typedef struct {
    int16_t pcm[NEST_MIC_PROBE_FRAMES_PER_READ * NEST_MIC_PROBE_CHANNELS];
    char    scan_line[NEST_MIC_PROBE_SCAN_LINE_MAX];
} probe_work_t;

/* What Step 4 saw. Drives both the Step 4 wording and the final verdict. */
typedef enum {
    RX_CLASS_NO_FRAME = 0, /* nothing came back at all - RX never started */
    RX_CLASS_ALL_ZERO,     /* frames arrive, silence on the wire */
    RX_CLASS_ALL_ONE,      /* frames arrive, the line is stuck high */
    RX_CLASS_CONSTANT,     /* frames arrive, one repeated value - not audio */
    RX_CLASS_VARIABLE,     /* values move: either noise floor or real signal */
} rx_class_t;

/* Per-slot accumulator. Statistics only - RMS, peak, zero-crossings and a
 * nonzero count. Never the samples themselves (Q6). */
typedef struct {
    double   sum_sq;
    int32_t  peak;
    uint32_t nonzero;
    uint32_t zero_cross;
    uint32_t count;
    int16_t  prev;
    bool     have_prev;
} slot_acc_t;

typedef struct {
    slot_acc_t slot[NEST_MIC_PROBE_CHANNELS];
    int16_t    all_min;
    int16_t    all_max;
    uint32_t   frames;
    uint32_t   stalls;
} window_acc_t;

static void acc_reset(slot_acc_t *a)
{
    memset(a, 0, sizeof(*a));
}

static void acc_push(slot_acc_t *a, int16_t v)
{
    const int32_t sv = v;
    a->sum_sq += (double)sv * (double)sv;
    const int32_t mag = sv < 0 ? -sv : sv;
    if (a->peak < mag) {
        a->peak = mag;
    }
    if (v != 0) {
        a->nonzero++;
    }
    if (a->have_prev && ((a->prev < 0) != (v < 0))) {
        a->zero_cross++;
    }
    a->prev = v;
    a->have_prev = true;
    a->count++;
}

/* RMS normalised to 0..1 over the int16 full scale - the same scaling
 * nest_beat's stage 1 uses, so the numbers on this log and the numbers the
 * beat engine prints are directly comparable. */
static float acc_rms(const slot_acc_t *a)
{
    if (a->count == 0) {
        return 0.0f;
    }
    return (float)(sqrt(a->sum_sq / (double)a->count) / 32768.0);
}

static float acc_peak_norm(const slot_acc_t *a)
{
    return (float)((double)a->peak / 32768.0);
}

static void window_reset(window_acc_t *w)
{
    for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
        acc_reset(&w->slot[s]);
    }
    w->all_min = INT16_MAX;
    w->all_max = INT16_MIN;
    w->frames = 0;
    w->stalls = 0;
}

static void window_absorb(window_acc_t *w, const int16_t *frames, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
            const int16_t v = frames[i * NEST_MIC_PROBE_CHANNELS + s];
            acc_push(&w->slot[s], v);
            if (v < w->all_min) {
                w->all_min = v;
            }
            if (v > w->all_max) {
                w->all_max = v;
            }
        }
    }
    w->frames += (uint32_t)n;
}

/* --------------------------------------------------------------------------
 * The one read primitive every measuring step is built on
 *
 * Pull `frames` frames through the RX channel in 512-frame blocks, folding
 * each block into `acc` and - when asked - handing it to nest_beat as well.
 * Returns the number of frames actually delivered, which is short of the
 * request whenever the channel stalls. A stall is logged once and ends the
 * window: retrying a silent channel would just spend the remaining budget on
 * timeouts.
 * -------------------------------------------------------------------------- */
static size_t probe_collect(i2s_chan_handle_t rx, probe_work_t *work, size_t frames,
                            window_acc_t *acc, bool feed_beat)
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
            acc->stalls++;
            ESP_LOGW(TAG, "rx stalled after %u/%u frames (err=%s bytes=%u) - window ends here",
                     (unsigned)delivered, (unsigned)frames, esp_err_to_name(err),
                     (unsigned)bytes_read);
            break;
        }
        window_absorb(acc, work->pcm, got);
        if (feed_beat) {
            (void)nest_beat_push_pcm(work->pcm, got);
        }
        delivered += got;
    }
    return delivered;
}

/* --------------------------------------------------------------------------
 * Step 0 - is the shared I2C bus alive?
 *
 * The cheapest question with the highest information value: everything after
 * this point, including the ES7210 register configuration T02 will do, runs
 * over I2C. No ACK here means none of the rest means anything, so this is a
 * hard stop rather than a warning.
 * -------------------------------------------------------------------------- */
static bool step0_i2c_alive(void)
{
    /* ES8311, the playback codec. Its address is the one number in this
     * project confirmed from two independent directions (README hardware
     * analysis and the vendor interface document), which is what makes it a
     * usable canary. 7-bit, as nest_i2c always is. */
    const uint8_t es8311_addr_7bit = 0x18;

    const esp_err_t err =
        nest_i2c_probe(NEST_I2C_BUS_MAIN, es8311_addr_7bit, NEST_MIC_PROBE_I2C_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NO-GO-0: ES8311 0x%02X NACK (%s) - I2C MAIN bus dead, stop here",
                 es8311_addr_7bit, esp_err_to_name(err));
        ESP_LOGE(TAG, "         SDA=GPIO11 SCL=GPIO10 with internal pullups; check wiring "
                      "before believing anything else this probe could say");
        return false;
    }
    ESP_LOGI(TAG, "Step0: ES8311 0x%02X ACK - I2C MAIN bus is alive", es8311_addr_7bit);
    return true;
}

/* --------------------------------------------------------------------------
 * Step 1 - full bus scan
 *
 * 7-bit 0x08..0x77 on MAIN. Deliberately a scan and not a single probe at the
 * address we hope for: the ES7210 address is the single most contested fact in
 * this plan (third-party sources say 0x40, the espressif/es7210 component
 * hard-codes 0x80, and 0x80 is the 8-bit form of 0x40 - see SS0.2 C3). A scan
 * settles it by observation instead of by argument, and it also turns up
 * anything else squatting near the codec.
 * -------------------------------------------------------------------------- */
static bool step1_scan(uint8_t *out_es7210_addr_7bit, char *line, size_t line_size)
{
    static const uint8_t k_es7210_candidates[] = {0x40, 0x41};

    size_t used = 0;
    int acks = 0;
    bool found = false;
    uint8_t found_addr = 0;

    if (line == NULL || line_size == 0) {
        return false;
    }
    line[0] = '\0';

    for (int addr = NEST_MIC_PROBE_SCAN_FIRST; addr <= NEST_MIC_PROBE_SCAN_LAST; ++addr) {
        const esp_err_t err =
            nest_i2c_probe(NEST_I2C_BUS_MAIN, (uint8_t)addr, NEST_MIC_PROBE_I2C_TIMEOUT_MS);
        if (err != ESP_OK) {
            continue;
        }
        acks++;
        const int written = snprintf(line + used, line_size - used, "0x%02X ACK  ", addr);
        if (written < 0 || (size_t)written >= line_size - used) {
            ESP_LOGW(TAG, "scan line truncated at 0x%02X; addresses above are not listed",
                     addr);
            break;
        }
        used += (size_t)written;
        for (size_t i = 0; i < sizeof(k_es7210_candidates) / sizeof(k_es7210_candidates[0]); ++i) {
            if (k_es7210_candidates[i] == (uint8_t)addr && !found) {
                found = true;
                found_addr = (uint8_t)addr;
            }
        }
    }

    ESP_LOGI(TAG, "I2C MAIN scan 0x%02X-0x%02X (7-bit): %s", NEST_MIC_PROBE_SCAN_FIRST,
             NEST_MIC_PROBE_SCAN_LAST, acks > 0 ? line : "(no ACK at any address)");
    ESP_LOGI(TAG, "scan: %d address(es) ACKed; 0x18=ES8311 0x20=TCA9554 0x51=PCF85063 "
                  "are the project's known residents",
             acks);

    if (!found) {
        ESP_LOGE(TAG, "NO-GO-A: ES7210 not found on I2C (tried 0x40/0x41 7-bit) - stop");
        ESP_LOGE(TAG, "         no write in this probe can change that; it is a hardware "
                      "answer (not fitted / CE pin pulled differently / different part)");
        return false;
    }
    ESP_LOGI(TAG, "ES7210 present at 0x%02X (7-bit)", found_addr);
    *out_es7210_addr_7bit = found_addr;
    return true;
}

/* --------------------------------------------------------------------------
 * Step 2 - ES7210 identity and register readability (READ ONLY)
 *
 * Register names and addresses come from the Everest Linux driver's es7210.h
 * and ESPHome's es7210_const.h, which agree. The values are NOT checked against
 * an expected chip ID: this project holds no first-party ES7210 datasheet, so
 * inventing an expected ID would be a fabricated pass criterion. The test used
 * instead is behavioural - three consecutive identical reads that are neither
 * all-0x00 (bus reads as "nothing there") nor all-0xFF (line held high) is what
 * a real, talking register bank looks like.
 * -------------------------------------------------------------------------- */
#define NEST_MIC_PROBE_ID_READS 3

static void step2_read_registers(uint8_t addr_7bit)
{
    static const struct {
        uint8_t     reg;
        const char *name;
    } k_registers[] = {
        {0x3D, "CHP_ID1"},     {0x3E, "CHP_ID0"},     {0x3F, "CHP_VER"},
        {0x00, "RESET_CTL"},   {0x01, "CLK_ON_OFF"},   {0x06, "POWER_DOWN"},
        {0x08, "MODE_CONFIG"}, {0x11, "SDP_CFG1"},     {0x12, "SDP_CFG2"},
        {0x41, "MICBIAS12"},   {0x42, "MICBIAS34"},
        {0x43, "MIC1_GAIN"},   {0x44, "MIC2_GAIN"},
        {0x45, "MIC3_GAIN"},   {0x46, "MIC4_GAIN"},
    };
    const size_t count = sizeof(k_registers) / sizeof(k_registers[0]);

    ESP_LOGI(TAG, "Step2: reading %u ES7210 registers at 0x%02X (read-only; the init sequence "
                  "is T02's job, not this probe's)",
             (unsigned)count, addr_7bit);

    for (size_t i = 0; i < count; ++i) {
        uint8_t v[NEST_MIC_PROBE_ID_READS];
        size_t got = 0;
        esp_err_t last = ESP_OK;
        for (int r = 0; r < NEST_MIC_PROBE_ID_READS; ++r) {
            uint8_t b = 0;
            last = nest_i2c_read_reg(NEST_I2C_BUS_MAIN, addr_7bit, k_registers[i].reg, &b, 1);
            if (last != ESP_OK) {
                break;
            }
            v[r] = b;
            got++;
        }
        if (got < NEST_MIC_PROBE_ID_READS) {
            ESP_LOGW(TAG, "  0x%02X %-12s read failed after %u/%d (%s)", k_registers[i].reg,
                     k_registers[i].name, (unsigned)got, NEST_MIC_PROBE_ID_READS,
                     esp_err_to_name(last));
            continue;
        }
        const bool stable = (v[0] == v[1]) && (v[1] == v[2]);
        ESP_LOGI(TAG, "  0x%02X %-12s = 0x%02X (%s%s)", k_registers[i].reg, k_registers[i].name,
                 v[0], stable ? "stable x3" : "UNSTABLE",
                 (v[0] == 0xFF) ? ", reads 0xFF - possibly a different device at this address"
                                : "");
    }
}

/* --------------------------------------------------------------------------
 * Step 3 - MIC_SD active level (IO39), measured rather than assumed
 *
 * One variable, two settings: level, settle, measure, repeat. If both sides
 * come back at zero there is nothing to compare - and at T01 that is the
 * *expected* answer, because the ES7210 has not been initialised and the
 * microphone bias comes up with it. So "both silent" is reported as
 * inconclusive-for-now, never as a missing microphone.
 * -------------------------------------------------------------------------- */
static float step3_mic_sd_sweep(i2s_chan_handle_t rx, probe_work_t *work)
{
    const gpio_config_t sd_cfg = {
        .pin_bit_mask = 1ULL << NEST_MIC_SD_PIN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&sd_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Step3: cannot drive MIC_SD(IO%d) as an output: %s - skipping the level "
                      "comparison",
                 NEST_MIC_SD_PIN, esp_err_to_name(err));
        return 0.0f;
    }

    ESP_LOGI(TAG, "Step3: MIC_SD(IO%d) assumed active level = %d - a default to be measured, "
                  "not a known fact (S5.3 Step 3)",
             NEST_MIC_SD_PIN, NEST_MIC_SD_ACTIVE_LEVEL);

    const size_t measure_frames =
        ((size_t)NEST_MIC_PROBE_SAMPLE_RATE_HZ * NEST_MIC_PROBE_SD_MEASURE_MS) / 1000u;
    float rms[2] = {0.0f, 0.0f};

    for (int level = 0; level <= 1; ++level) {
        err = gpio_set_level(NEST_MIC_SD_PIN, level);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Step3: gpio_set_level(IO%d, %d) failed: %s", NEST_MIC_SD_PIN, level,
                     esp_err_to_name(err));
            return 0.0f;
        }
        vTaskDelay(pdMS_TO_TICKS(NEST_MIC_PROBE_SD_SETTLE_MS));

        window_acc_t w;
        window_reset(&w);
        (void)probe_collect(rx, work, measure_frames, &w, false);

        rms[level] = acc_rms(&w.slot[0]);
        ESP_LOGI(TAG, "MIC_SD=%d -> rms=%.5f peak=%.5f (slot0, %u frames, %u stall(s))", level,
                 rms[level], acc_peak_norm(&w.slot[0]), (unsigned)w.frames, (unsigned)w.stalls);
    }

    /* Leave the array in the state the code believes enables it, so a
     * diagnostic run does not also silence the microphone. */
    err = gpio_set_level(NEST_MIC_SD_PIN, NEST_MIC_SD_ACTIVE_LEVEL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Step3: restoring MIC_SD to %d failed: %s", NEST_MIC_SD_ACTIVE_LEVEL,
                 esp_err_to_name(err));
    }

    const int louder = (rms[0] > rms[1]) ? 0 : 1;
    const float loud = rms[louder];
    const float quiet = rms[1 - louder];
    if (loud <= NEST_MIC_PROBE_SILENT_EPS) {
        ESP_LOGW(TAG, "=> MIC_SD: both levels are silent (rms<=%.5f). Either the microphone is "
                      "not fitted, or the codec is not initialised - and at T01 the latter is "
                      "expected, because this probe writes no ES7210 register.",
                 NEST_MIC_PROBE_SILENT_EPS);
        return loud;
    }

    ESP_LOGI(TAG, "=> MIC_SD active level appears to be %s (ratio %.1fx, code default %d)",
             louder ? "HIGH" : "LOW", loud / (quiet > 0.0f ? quiet : 1e-12f),
             NEST_MIC_SD_ACTIVE_LEVEL);
    if ((louder == 1) != (NEST_MIC_SD_ACTIVE_LEVEL == 1)) {
        ESP_LOGW(TAG, "=> measurement disagrees with NEST_MIC_SD_ACTIVE_LEVEL (%d); reconcile "
                      "before T02 relies on it",
                 NEST_MIC_SD_ACTIVE_LEVEL);
    }
    return loud;
}

/* --------------------------------------------------------------------------
 * Step 4 - what does I2S RX actually deliver
 *
 * Five blocks of 512 frames (~160 ms total). Statistics only: the first eight
 * samples of a block go out as hex because a glance at the sign pattern
 * separates "small analogue noise" from "a flat rail" faster than any
 * aggregate can, but the block itself is never dumped (Q6).
 * -------------------------------------------------------------------------- */
static rx_class_t step4_read_blocks(i2s_chan_handle_t rx, probe_work_t *work)
{
    window_acc_t total;
    window_reset(&total);

    for (int b = 0; b < NEST_MIC_PROBE_STEP4_BLOCKS; ++b) {
        size_t bytes_read = 0;
        const esp_err_t err =
            i2s_channel_read(rx, work->pcm,
                             NEST_MIC_PROBE_FRAMES_PER_READ * NEST_MIC_PROBE_BYTES_PER_FRAME,
                             &bytes_read, NEST_MIC_PROBE_READ_TIMEOUT_MS);
        const size_t frames = bytes_read / NEST_MIC_PROBE_BYTES_PER_FRAME;
        ESP_LOGI(TAG, "rx read=%u B frames=%u (%s)", (unsigned)bytes_read, (unsigned)frames,
                 esp_err_to_name(err));
        if (err != ESP_OK || frames == 0) {
            ESP_LOGW(TAG, "  block %d: no data (err=%s bytes=%u)", b, esp_err_to_name(err),
                     (unsigned)bytes_read);
            total.stalls++;
            continue;
        }

        ESP_LOGI(TAG, "  first8:");
        const size_t n_hex = (frames * NEST_MIC_PROBE_CHANNELS) < 8u
                                 ? (frames * NEST_MIC_PROBE_CHANNELS)
                                 : 8u;
        for (size_t i = 0; i < n_hex; ++i) {
            ESP_LOGI(TAG, "    [%u] 0x%04X", (unsigned)i, (unsigned)(uint16_t)work->pcm[i]);
        }
        for (int s = 0; s < NEST_MIC_PROBE_CHANNELS; ++s) {
            slot_acc_t one;
            acc_reset(&one);
            for (size_t i = 0; i < frames; ++i) {
                acc_push(&one, work->pcm[i * NEST_MIC_PROBE_CHANNELS + s]);
            }
            ESP_LOGI(TAG, "  slot%d: rms=%.5f peak=%.5f nonzero=%u/%u", s, acc_rms(&one),
                     acc_peak_norm(&one), (unsigned)one.nonzero, (unsigned)one.count);
        }
        window_absorb(&total, work->pcm, frames);
    }

    if (total.frames == 0) {
        ESP_LOGE(TAG, "Step4: RX delivered nothing at all - the channel is not running. Check "
                      "i2s_channel_init_std_mode/enable, the ES7210 clocking, and whether "
                      "anything else drives IO47.");
        return RX_CLASS_NO_FRAME;
    }

    if (total.all_min == 0 && total.all_max == 0) {
        ESP_LOGE(TAG, "NO-GO-B: frames arrive but every sample is 0x0000 - the wire is silent. "
                      "Expected at T01 (no ES7210 init is written yet, so no MICBIAS and no "
                      "clock). Next: T02's register sequence, then re-run this probe.");
        return RX_CLASS_ALL_ZERO;
    }
    /* All-0xFFFF arrives as int16 -1, so it shows up as a constant too. It is
     * called out before the general constant case because "the line is stuck
     * high" and "one repeated value" have different fixes. */
    if (total.all_min == -1 && total.all_max == -1) {
        ESP_LOGE(TAG, "NO-GO-B: every sample is 0xFFFF - the data line is stuck high. Same next "
                      "step as the all-zero case, plus a wiring check on IO47.");
        return RX_CLASS_ALL_ONE;
    }
    if (total.all_min == total.all_max) {
        ESP_LOGE(TAG, "NO-GO-C: every sample is the same non-zero value 0x%04X, which is not "
                      "audio. This probe gives its channel no DOUT and runs before "
                      "nest_audio_init(), so a same-pin loopback cannot happen here - suspect "
                      "slot/alignment or a floating line instead.",
                 (unsigned)(uint16_t)total.all_min);
        return RX_CLASS_CONSTANT;
    }

    ESP_LOGI(TAG, "Step4: values move (min=%d max=%d over %u frames) - the RX path is alive; "
                  "whether a microphone is behind it is what Step 5 decides",
             total.all_min, total.all_max, (unsigned)total.frames);
    return RX_CLASS_VARIABLE;
}

/* --------------------------------------------------------------------------
 * Step 5 - slot hypothesis + the beat engine, on the same samples
 *
 * channels=2 makes nest_beat read slot 0, which is the single hardware
 * assumption its header declares. Printing both slots side by side is how that
 * assumption gets checked: if slot 0 is the quiet one and slot 1 is not, the
 * assumption is wrong and the log says so in as many words.
 *
 * Reports back two things the verdict needs: the loudest peak relative to the
 * quietest window (PRD Q5's "did the clap reach 4x the silent baseline") and
 * whether a usable measurement happened at all. Step 5 cannot decide anything
 * on its own - it is 10 seconds of evidence, and the verdict is the caller's.
 * -------------------------------------------------------------------------- */
static void step5_feed_beat(i2s_chan_handle_t rx, probe_work_t *work, rx_class_t step4_class,
                            bool *out_measured, float *out_peak_ratio)
{
    *out_measured = false;
    *out_peak_ratio = 0.0f;

    if (!nest_beat_configure(NEST_MIC_PROBE_SAMPLE_RATE_HZ, NEST_MIC_PROBE_CHANNELS)) {
        ESP_LOGE(TAG, "Step5: nest_beat_configure(%u, %u) failed - skipping the beat window",
                 (unsigned)NEST_MIC_PROBE_SAMPLE_RATE_HZ, (unsigned)NEST_MIC_PROBE_CHANNELS);
        return;
    }
    nest_beat_reset();

    const size_t window_frames =
        ((size_t)NEST_MIC_PROBE_SAMPLE_RATE_HZ * NEST_MIC_PROBE_STEP5_WINDOW_MS) / 1000u;
    float quiet_rms = 0.0f;
    bool quiet_known = false;
    float loud_peak = 0.0f;

    for (int w_i = 0; w_i < NEST_MIC_PROBE_STEP5_WINDOWS; ++w_i) {
        window_acc_t w;
        window_reset(&w);
        (void)probe_collect(rx, work, window_frames, &w, true);

        nest_beat_stats_t st;
        if (!nest_beat_stats(&st)) {
            ESP_LOGE(TAG, "t=+%.1fs nest_beat_stats failed", (double)w_i + 0.5);
            continue;
        }
        const float rms0 = acc_rms(&w.slot[0]);
        const float rms1 = acc_rms(&w.slot[1]);
        const float peak0 = acc_peak_norm(&w.slot[0]);

        ESP_LOGI(TAG, "t=+%.1fs rms=%.5f peak=%.5f zc=%u | slot0=%.5f slot1=%.5f", (double)w_i + 0.5,
                 rms0, peak0, (unsigned)w.slot[0].zero_cross, rms0, rms1);
        ESP_LOGI(TAG, "    beat: energy=%.5f onset=%u bpm=%.1f conf=%.2f floor=%.6f thr=%.6f",
                 st.smoothed_energy, (unsigned)st.onset_count, st.bpm, st.confidence,
                 st.noise_floor, st.onset_threshold);

        if (!quiet_known || rms0 < quiet_rms) {
            quiet_rms = rms0;
            quiet_known = true;
        }
        if (peak0 > loud_peak) {
            loud_peak = peak0;
        }

        if (rms0 <= NEST_MIC_PROBE_SILENT_EPS && rms1 > NEST_MIC_PROBE_SILENT_EPS) {
            ESP_LOGE(TAG, "SLOT ASSUMPTION REFUTED at t=+%.1fs: slot0 is silent while slot1 "
                          "carries signal - nest_beat reads slot 0 and would see nothing",
                     (double)w_i + 0.5);
        }
        *out_measured = true;
    }

    const float ratio = (quiet_rms > 0.0f) ? (loud_peak / quiet_rms) : 0.0f;
    *out_peak_ratio = ratio;
    ESP_LOGI(TAG, "Step5: loudest peak=%.5f, quietest window rms=%.5f, ratio=%.1fx (GO wants "
                  ">= %.1fx)",
             loud_peak, quiet_rms, ratio, NEST_MIC_PROBE_PRESENT_RATIO);
    if (step4_class != RX_CLASS_VARIABLE) {
        ESP_LOGI(TAG, "Step5: the beat window ran, but Step 4 never saw varying samples "
                      "(class=%d), so it cannot support a positive conclusion",
                 (int)step4_class);
    }
}

#if NEST_MIC_PROBE_DUMP_RAW
/* Only compiled when the switch above is turned on. Bounded to the single
 * 512-frame window this module owns, so it cannot become an unbounded dump. */
static void dump_raw_window(const probe_work_t *work, size_t frames)
{
    ESP_LOGW(TAG, "raw dump of %u frames (NEST_MIC_PROBE_DUMP_RAW=1)", (unsigned)frames);
    for (size_t i = 0; i < frames && i < NEST_MIC_PROBE_FRAMES_PER_READ; ++i) {
        ESP_LOGW(TAG, "  [%u] %d %d", (unsigned)i, work->pcm[i * NEST_MIC_PROBE_CHANNELS],
                 work->pcm[i * NEST_MIC_PROBE_CHANNELS + 1]);
    }
}
#endif

/* Bring the RX channel down. Deleting requires the channel to be disabled
 * first, and disable alone is not enough: it leaves the GPIO matrix routed and
 * the DMA descriptors allocated, which is exactly what T02's real RX channel
 * would collide with (R-2). */
static void rx_teardown(i2s_chan_handle_t rx)
{
    esp_err_t err = i2s_channel_disable(rx);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "i2s_channel_disable failed: %s", esp_err_to_name(err));
    }
    err = i2s_del_channel(rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_del_channel failed: %s - the GPIO matrix may stay routed into T02",
                 esp_err_to_name(err));
    }
}

/* --------------------------------------------------------------------------
 * Driver
 * -------------------------------------------------------------------------- */
void nest_mic_probe_run(void)
{
    ESP_LOGI(TAG, "=== STEP 05 T01 microphone probe (one-shot) ===");
    ESP_LOGI(TAG, "I2S RX pin map: mclk=%d bclk=%d ws=%d din=%d dout=UNUSED - dout==din would "
                  "be a loopback and is structurally impossible here",
             NEST_MIC_PROBE_I2S_MCK, NEST_MIC_PROBE_I2S_BCK, NEST_MIC_PROBE_I2S_WS,
             NEST_MIC_PROBE_I2S_DIN);
    ESP_LOGI(TAG, "shape: %u Hz / 16 bit / %u slot(s), read timeout %u ms",
             (unsigned)NEST_MIC_PROBE_SAMPLE_RATE_HZ, (unsigned)NEST_MIC_PROBE_CHANNELS,
             (unsigned)NEST_MIC_PROBE_READ_TIMEOUT_MS);

    probe_work_t *work = heap_caps_malloc(sizeof(probe_work_t), MALLOC_CAP_INTERNAL);
    if (work == NULL) {
        ESP_LOGE(TAG, "VERDICT: MIC_ABSENT(INCONCLUSIVE) - cannot allocate %u bytes of probe "
                      "workspace, so nothing was measured",
                 (unsigned)sizeof(probe_work_t));
        return;
    }

    uint8_t es7210_addr_7bit = 0;
    if (!step0_i2c_alive()) {
        ESP_LOGE(TAG, "VERDICT: MIC_ABSENT - no I2C, so the microphone was never asked");
        heap_caps_free(work);
        return;
    }
    if (!step1_scan(&es7210_addr_7bit, work->scan_line, sizeof(work->scan_line))) {
        ESP_LOGE(TAG, "VERDICT: MIC_ABSENT - no ES7210 on the bus");
        heap_caps_free(work);
        return;
    }
    step2_read_registers(es7210_addr_7bit);

    /* RX-only channel on whichever port is free. No TX handle is requested at
     * all, so there is no data output that could loop back into the input. */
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
        ESP_LOGE(TAG, "VERDICT: MIC_ABSENT(INCONCLUSIVE) - no RX channel, nothing measured");
        heap_caps_free(work);
        return;
    }

    const i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(NEST_MIC_PROBE_SAMPLE_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = NEST_MIC_PROBE_I2S_MCK,
            .bclk = NEST_MIC_PROBE_I2S_BCK,
            .ws = NEST_MIC_PROBE_I2S_WS,
            .dout = I2S_GPIO_UNUSED,
            .din = NEST_MIC_PROBE_I2S_DIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    err = i2s_channel_init_std_mode(rx, &std_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_init_std_mode failed: %s", esp_err_to_name(err));
        rx_teardown(rx);
        ESP_LOGE(TAG, "VERDICT: MIC_ABSENT(INCONCLUSIVE) - I2S RX never initialised");
        heap_caps_free(work);
        return;
    }
    err = i2s_channel_enable(rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_enable failed: %s", esp_err_to_name(err));
        rx_teardown(rx);
        ESP_LOGE(TAG, "VERDICT: MIC_ABSENT(INCONCLUSIVE) - I2S RX never enabled");
        heap_caps_free(work);
        return;
    }

    /* Report the clock the driver actually programmed, not the one requested:
     * 256*fs is the assumption, the reported MCLK is the fact. */
    i2s_chan_info_t info;
    if (i2s_channel_get_info(rx, &info) == ESP_OK) {
        ESP_LOGI(TAG, "I2S clocks: mclk=%u Hz (want %u = 256*fs) bclk=%u Hz",
                 (unsigned)info.mclk_hz,
                 (unsigned)(256u * NEST_MIC_PROBE_SAMPLE_RATE_HZ), (unsigned)info.bclk_hz);
    } else {
        ESP_LOGW(TAG, "i2s_channel_get_info failed; cannot confirm the MCLK actually in use");
    }

    (void)step3_mic_sd_sweep(rx, work);
    const rx_class_t step4_class = step4_read_blocks(rx, work);
    bool beat_measured = false;
    float peak_ratio = 0.0f;
    step5_feed_beat(rx, work, step4_class, &beat_measured, &peak_ratio);

#if NEST_MIC_PROBE_DUMP_RAW
    if (step4_class == RX_CLASS_VARIABLE) {
        dump_raw_window(work, NEST_MIC_PROBE_FRAMES_PER_READ);
    }
#endif

    /* Verdict (S5.1 / PRD Q5). PRD Q5 states the rule as a disjunction and the
     * wording matters: "noise floor indistinguishable from silence AND (the
     * clap peak failed to reach 4x the silent baseline OR fewer than 3 onsets)"
     * means absent. So a silent floor is only half the test - a floor that
     * never moved because nothing was ever detected has to end up absent too,
     * and that is what the second half of the disjunction catches. Every input
     * is echoed next to the decision so the call can be checked against the 20
     * lines Step 5 printed. INCONCLUSIVE is reported as such and, per PRD Q5,
     * must be treated as absent until proven otherwise. */
    nest_beat_stats_t st;
    const bool have_stats = beat_measured && nest_beat_stats(&st);
    const bool silent_floor = have_stats && (st.noise_floor <= NEST_MIC_PROBE_SILENT_EPS);
    const bool peak_weak = peak_ratio < NEST_MIC_PROBE_PRESENT_RATIO;
    const bool few_onsets = !have_stats || (st.onset_count < 3u);

    const char *verdict;
    if (step4_class != RX_CLASS_VARIABLE) {
        ESP_LOGE(TAG, "verdict: ES7210 ACKed at 0x%02X but RX class=%d (values never varied) - "
                      "the microphone was not observed",
                 es7210_addr_7bit, (int)step4_class);
        verdict = "MIC_ABSENT";
    } else if (!have_stats) {
        ESP_LOGE(TAG, "verdict: RX produced varying samples but Step 5 never completed a "
                      "measurement, so neither the noise floor nor the onset count is known");
        verdict = "MIC_ABSENT(INCONCLUSIVE)";
    } else if (silent_floor && (peak_weak || few_onsets)) {
        ESP_LOGE(TAG, "verdict: energy floor %.6f is indistinguishable from silence, peak ratio "
                      "%.1fx (wants >= %.1fx), %u onsets (wants >= 3) - nothing in the room "
                      "moved it",
                 st.noise_floor, peak_ratio, NEST_MIC_PROBE_PRESENT_RATIO,
                 (unsigned)st.onset_count);
        verdict = "MIC_ABSENT";
    } else {
        ESP_LOGI(TAG, "verdict: energy floor %.6f, peak ratio %.1fx, %u onsets - the RX path "
                      "tracks the room's energy, which is the GO condition",
                 st.noise_floor, peak_ratio, (unsigned)st.onset_count);
        verdict = "MIC_PRESENT";
    }

    rx_teardown(rx);
    heap_caps_free(work);

    ESP_LOGI(TAG, "VERDICT: %s", verdict);
}

#else /* !CONFIG_PAPILLON_NEST_MIC_PROBE */

/* Kconfig off. This translation unit is intentionally empty: nest_mic_probe.h
 * above is the whole interface and app_main.c's call site sits behind the same
 * condition, so nothing references a missing symbol. Turning the option off
 * removes the diagnostic without deleting a line of it. */

#endif /* CONFIG_PAPILLON_NEST_MIC_PROBE */
