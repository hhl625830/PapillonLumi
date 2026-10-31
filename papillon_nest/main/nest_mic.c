/*
 * L0 HAL: ICS-43434 capture on I2S1 RX.
 *
 * See nest_mic.h for the hardware facts and for why this reads 16-bit rather
 * than the 24-bit the datasheet describes. The short version is repeated once
 * here because it is the single most expensive thing to get wrong on this
 * board: 24-bit forces mclk to 384 (18.432 MHz), which this chip cannot divide
 * cleanly, and the resulting sample-point drift turns every read into a
 * sliding full-scale square wave that looks exactly like "working but noisy"
 * until someone tries to find a clap in it.
 */

#include "nest_mic.h"

#include <inttypes.h>
#include <string.h>

#include "driver/i2s_std.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "nest_mic";

/* --------------------------------------------------------------------------
 * Wiring (AGENTS.md §5.4 / T26).
 *   IO2  = MIC_WS   IO15 = MIC_SCK   IO39 = MIC_SD
 * The pin roles were confirmed by the probe's swap variant: exchanging BCLK
 * and WS reads all zeros, which is what a microphone fed the wrong clocks does.
 * -------------------------------------------------------------------------- */
#define NEST_MIC_I2S_MCK GPIO_NUM_NC
#define NEST_MIC_I2S_BCK GPIO_NUM_15
#define NEST_MIC_I2S_WS  GPIO_NUM_2
#define NEST_MIC_I2S_DIN GPIO_NUM_39

/* Two slots on the wire (the mic drives one, the other is tri-stated), each
 * delivered in a 32-bit container because the slot is 32 bits wide even though
 * the word we keep is 16. */
#define NEST_MIC_WIRE_SLOTS   2
#define NEST_MIC_BYTES_PER_FRAME (NEST_MIC_WIRE_SLOTS * 4)

/* DMA geometry. Sized so the channel fits beside an associated Wi-Fi: at
 * 32-bit slots the wire needs desc_num * frame_num * 8 bytes, and the RHYTHM
 * page leaves roughly 7.9 KB of DMA-capable heap. 4 x 160 x 8 = 5120 B is
 * 40 ms of audio at 128 KB/s (16 kHz x 8 B), which still covers one 512-frame
 * read block (32 ms) with headroom, while leaving ~2.7 KB of the DMA pool for
 * everything else. The previous 4 x 240 left 191 bytes free, which is not a
 * margin anyone should ship. */
#define NEST_MIC_DMA_DESC_NUM  4
#define NEST_MIC_DMA_FRAME_NUM 160

/* Bounded waits everywhere (AGENTS.md SS6). The read timeout is how long a
 * stalled microphone may hold the pump before it loops and re-checks the stop
 * flag; the stop timeout is how long stop() waits for the pump to notice. */
#define NEST_MIC_READ_TIMEOUT_MS 100
#define NEST_MIC_STOP_TIMEOUT_MS 1000
/* Extra wait granted after stop() disables the channel, before it gives up and
 * deletes the pump. Short on purpose: a read that was waiting on the driver
 * returns as soon as the channel stops, so this is tens of milliseconds of
 * slack, not a second one. */
#define NEST_MIC_STOP_GRACE_MS 200

#define NEST_MIC_TASK_STACK  2560
#define NEST_MIC_TASK_PRIO   5

/* --------------------------------------------------------------------------
 * Private state. Nothing here is visible to a consumer; the header is thin on
 * purpose.
 * -------------------------------------------------------------------------- */
static i2s_chan_handle_t s_rx;
static uint32_t          s_rate;
/* volatile: both are written by nest_mic_stop() on the arbiter task and read
 * by the pump task (s_running gates its read loop, s_task tells stop() whether
 * it has exited). Without it the compiler is free to hoist the load out of the
 * pump's loop - it can prove that neither i2s_channel_read() nor the sink
 * callback touches these - and then the stop signal is never observed and
 * stop() always falls through to its timeout. */
static volatile bool         s_running;
static volatile TaskHandle_t s_task;
static nest_mic_sink_fn  s_sink;
static void             *s_sink_ctx;

/* Interleaved wire buffer (stereo, 32-bit containers) and the mono block that
 * a sink or a polled read receives. Both are off the heap: this is 4 KB + 1 KB
 * and a task stack of 2560 bytes cannot hold either. */
static int32_t *s_wire;
static int16_t *s_mono;

/*
 * Open and enable the RX channel at `rate`.
 *
 * The three settings that are not defaults, and why:
 *   - data_bit_width 16, not 24  -> see the file header. Non-negotiable.
 *   - mclk_multiple 256          -> the value 16-bit makes available, and the
 *                                   one that divides cleanly. Never 384.
 *   - slot_bit_width 32 and
 *     ws_width       32          -> the frame is 64 SCK per WS period. The
 *                                   default macros set ws_width from
 *                                   data_bit_width, which would flip WS early
 *                                   and split one word across both slots.
 */
static esp_err_t rx_open(uint32_t rate)
{
    const i2s_chan_config_t chan_cfg = {
        /* Pinned to I2S1 (RX). The playback path is pinned to I2S0 (TX); keeping
         * the two on separate, explicit peripherals removes any chance of the
         * AUTO allocator handing both the same port or one whose GPIO matrix
         * cannot route the mic's IO2/IO15/IO39. */
        .id = I2S_NUM_1,
        .role = I2S_ROLE_MASTER,
        .dma_desc_num = NEST_MIC_DMA_DESC_NUM,
        .dma_frame_num = NEST_MIC_DMA_FRAME_NUM,
        .auto_clear = true,
    };
    esp_err_t err = i2s_new_channel(&chan_cfg, NULL, &s_rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel(RX) failed: %s", esp_err_to_name(err));
        s_rx = NULL;
        return err;
    }

    const i2s_std_clk_config_t clk_cfg = {
        .sample_rate_hz = rate,
        .clk_src = I2S_CLK_SRC_DEFAULT,
        .mclk_multiple = I2S_MCLK_MULTIPLE_256,
    };
    /* Built from the default macro rather than written out field by field:
     * the slot struct differs between chip revisions (some have msb_right,
     * this one has left_align), and the macro already carries the right
     * answer for Philips on whatever target this is compiled for. Only the
     * two fields the macro cannot infer are set explicitly.
     *
     * data_bit_width is 32, not 16, and that is a measured fix rather than a
     * style choice. i2s_std.c sizes the DMA buffer from data_bit_width, not
     * from slot_bit_width:
     *     buf_size = i2s_get_buf_size(handle, norm_slot_cfg.data_bit_width, ...)
     * so with data_bit_width 16 the driver allocated - and therefore captured -
     * 4 bytes per frame while the microphone actually delivers 8 (two 32-bit
     * slots, 64 SCK per WS). Measured on the board with 16: the pump saw a
     * steady 8000 samples/s against a configured rate of 16000, i.e. exactly
     * half the stream was never moved. Requesting 32 makes the buffer match
     * the wire; the sample is still reduced to 16 bits by the >>16 below, so
     * the "drop the mic's low 8 bits" trade documented in T26 is unchanged. */
    i2s_std_slot_config_t slot_cfg =
        I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
    slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
    slot_cfg.ws_width = 32;
    const i2s_std_config_t std_cfg = {
        .clk_cfg = clk_cfg,
        .slot_cfg = slot_cfg,
        .gpio_cfg = {
            .mclk = NEST_MIC_I2S_MCK,
            .bclk = NEST_MIC_I2S_BCK,
            .ws = NEST_MIC_I2S_WS,
            .dout = I2S_GPIO_UNUSED,
            .din = NEST_MIC_I2S_DIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    err = i2s_channel_init_std_mode(s_rx, &std_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_init_std_mode failed: %s", esp_err_to_name(err));
        i2s_del_channel(s_rx);
        s_rx = NULL;
        return err;
    }
    err = i2s_channel_enable(s_rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_enable failed: %s", esp_err_to_name(err));
        i2s_del_channel(s_rx);
        s_rx = NULL;
        return err;
    }
    return ESP_OK;
}

/* Release the channel. Disable first, then delete: disable alone leaves the
 * GPIO matrix routed and the descriptors allocated. */
static void rx_close(void)
{
    if (s_rx == NULL) {
        return;
    }
    esp_err_t err = i2s_channel_disable(s_rx);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "i2s_channel_disable failed: %s", esp_err_to_name(err));
    }
    err = i2s_del_channel(s_rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_del_channel failed: %s - GPIO matrix may stay routed",
                 esp_err_to_name(err));
    }
    s_rx = NULL;
}

/*
 * Pull one block off the wire and reduce it to mono int16.
 *
 * The microphone drives **slot 1**, not slot 0. Measured on the board with
 * 32-bit slots: w0=0x00000000 / w1=0xFFF2D000 / w2=0x00000000 / w3=0xFFF38800,
 * i.e. the even slots read a constant zero (the tri-stated half of the frame,
 * held down by the 100 kOhm pull-down) while the odd slots carry the audio.
 * An earlier note that "both slots read the same, take either" was an artefact
 * of the 16-bit DMA sizing above: with only half of each frame being moved,
 * the two halves looked alike. With the buffer correct the split is unambiguous.
 *
 * The word sits in the top 24 bits of the 32-bit container (ICS-43434 is a
 * 24-bit part, left-aligned), so >>16 keeps the high 16 bits and drops both the
 * part's low byte and its zero padding - the documented "lose the bottom 8
 * bits" trade, which beat detection cannot see.
 */
static size_t pull_block(uint32_t timeout_ms)
{
    size_t bytes_read = 0;
    const esp_err_t err = i2s_channel_read(s_rx, s_wire,
                                           NEST_MIC_BLOCK_FRAMES * NEST_MIC_BYTES_PER_FRAME,
                                           &bytes_read, timeout_ms);
    if (err != ESP_OK) {
        return 0;
    }
    const size_t frames = bytes_read / NEST_MIC_BYTES_PER_FRAME;
    for (size_t i = 0; i < frames; ++i) {
        s_mono[i] = (int16_t)(s_wire[i * NEST_MIC_WIRE_SLOTS + 1] >> 16);
    }
    return frames;
}

static void mic_task(void *arg)
{
    (void)arg;
    while (s_running) {
        const size_t got = pull_block(NEST_MIC_READ_TIMEOUT_MS);
        if (got > 0 && s_sink != NULL) {
            s_sink(s_mono, got, s_sink_ctx);
        }
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

/* --------------------------------------------------------------------------
 * Public interface
 * -------------------------------------------------------------------------- */

esp_err_t nest_mic_start(uint32_t sample_rate_hz, nest_mic_sink_fn sink, void *ctx)
{
    if (sample_rate_hz == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Restarting at a new rate is a normal request, not an error. */
    if (s_running) {
        nest_mic_stop();
    }

    /* PSRAM, not internal - this is what lets capture coexist with an
     * associated Wi-Fi.
     *
     * Neither buffer is ever touched by GDMA: i2s_channel_read() copies the
     * DMA payload into s_wire, and pull_block() reduces s_wire into s_mono on
     * the CPU. They only need to be addressable, so pinning them to
     * MALLOC_CAP_INTERNAL (as they were) spends 5120 B of the same SRAM the
     * channel's DMA buffers must come from.
     *
     * The budget, measured on this board (T32 §5.1 / §6, 2026-10-15 上板):
     *   steady state, Wi-Fi associated          dma=10783
     *   this channel's total footprint          6752 B  (dma_free 10783 -> 4031)
     *   ... of which the GDMA descriptors        4 desc x 160 frames x 8 B = 5120 B
     * 5120 < 10783, so the channel fits beside an associated Wi-Fi - and it did
     * on the board ("capture started @ 16000 Hz" with the link up).
     *
     * NOTE on causation, because this comment used to assert one: the buffer
     * size is NOT why the coexistence policy reaches for esp_wifi_stop(). That
     * claim was written when the geometry was 4 x 240 (= 7680 B against a
     * 6243 B pool) and it stopped being true when T32 moved the staging out of
     * internal SRAM. The SOLO stop() still exists, as the T03A §6.2 fallback
     * for the RHYTHM capture task's peak - see NEST_COEX_WIFI_STOP_ALLOWED in
     * main/nest_radio_coex.c, which owns that decision.
     *
     * Moving the 5120 B of non-DMA staging to the idle 8 MB of PSRAM is what
     * put the request back inside the budget. Internal is still used as a
     * fallback so a board without PSRAM can capture - it just pays the old
     * fragmentation cost. */
    const size_t wire_bytes = NEST_MIC_BLOCK_FRAMES * NEST_MIC_WIRE_SLOTS * sizeof(int32_t);
    const size_t mono_bytes = NEST_MIC_BLOCK_FRAMES * sizeof(int16_t);

    s_wire = heap_caps_malloc(wire_bytes, MALLOC_CAP_SPIRAM);
    if (s_wire == NULL) {
        s_wire = heap_caps_malloc(wire_bytes, MALLOC_CAP_INTERNAL);
    }
    s_mono = heap_caps_malloc(mono_bytes, MALLOC_CAP_SPIRAM);
    if (s_mono == NULL) {
        s_mono = heap_caps_malloc(mono_bytes, MALLOC_CAP_INTERNAL);
    }
    if (s_wire == NULL || s_mono == NULL) {
        ESP_LOGE(TAG, "cannot allocate capture buffers (dma_free=%u max_blk=%u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        heap_caps_free(s_wire);
        heap_caps_free(s_mono);
        s_wire = NULL;
        s_mono = NULL;
        return ESP_ERR_NO_MEM;
    }

    const esp_err_t err = rx_open(sample_rate_hz);
    if (err != ESP_OK) {
        heap_caps_free(s_wire);
        heap_caps_free(s_mono);
        s_wire = NULL;
        s_mono = NULL;
        return err;
    }

    s_rate = sample_rate_hz;
    s_sink = sink;
    s_sink_ctx = ctx;
    s_running = true;

    if (sink != NULL) {
        /* Through a plain local: s_task is volatile so the stop path cannot
         * have its read hoisted out of the wait loop, and xTaskCreate() wants
         * a non-volatile TaskHandle_t *. */
        TaskHandle_t created = NULL;
        BaseType_t ok = xTaskCreate(mic_task, "nest_mic", NEST_MIC_TASK_STACK, NULL,
                                    NEST_MIC_TASK_PRIO, &created);
        s_task = created;
        if (ok != pdPASS) {
            ESP_LOGE(TAG, "cannot create the capture task");
            s_running = false;
            s_task = NULL;
            rx_close();
            heap_caps_free(s_wire);
            heap_caps_free(s_mono);
            s_wire = NULL;
            s_mono = NULL;
            s_rate = 0;
            return ESP_ERR_NO_MEM;
        }
    }

    /* H7-M4 / M2: the one line that settles whether capture and an associated
     * Wi-Fi fit together. Read dma_free before and after - T32 §5.1 measured a
     * 6752 B drop (dma 10783 -> 4031) when the channel grabbed its buffers, so
     * a drop of that order while Wi-Fi is associated means the budget holds
     * without esp_wifi_stop() (which the SOLO scope still does as a fallback,
     * not because of this buffer). */
    ESP_LOGI(TAG, "capture started @ %" PRIu32 " Hz (%s) dma_free=%u max_blk=%u", s_rate,
             sink != NULL ? "pumped" : "polled",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    return ESP_OK;
}

void nest_mic_stop(void)
{
    if (!s_running && s_rx == NULL) {
        return;
    }

    /* Signal first so the pump leaves the read loop on its own. */
    s_running = false;

    if (s_task != NULL) {
        uint32_t waited = 0;
        while (s_task != NULL && waited < NEST_MIC_STOP_TIMEOUT_MS) {
            vTaskDelay(pdMS_TO_TICKS(10));
            waited += 10;
        }
        if (s_task != NULL) {
            /* The pump missed the deadline - most likely blocked in
             * i2s_channel_read(), which takes the driver's own semaphore for
             * the whole call. Deleting a task that holds it leaks that
             * semaphore: the driver never gives it back, so rx_close() and
             * every read after the next nest_mic_start() fail and capture
             * silently produces nothing. Disabling the channel makes the
             * pending read return, so try that before reaching for the
             * delete - the delete is still the last resort, not the plan. */
            if (s_rx != NULL) {
                ESP_LOGW(TAG, "capture task stuck for %u ms; disabling the channel "
                              "to unblock its read",
                         (unsigned)NEST_MIC_STOP_TIMEOUT_MS);
                (void)i2s_channel_disable(s_rx);
            }
            uint32_t grace = 0;
            while (s_task != NULL && grace < NEST_MIC_STOP_GRACE_MS) {
                vTaskDelay(pdMS_TO_TICKS(10));
                grace += 10;
            }
            if (s_task != NULL) {
                ESP_LOGW(TAG, "capture task still alive after disabling - deleting it");
                vTaskDelete(s_task);
                s_task = NULL;
            }
        }
    }

    rx_close();
    heap_caps_free(s_wire);
    heap_caps_free(s_mono);
    s_wire = NULL;
    s_mono = NULL;
    s_sink = NULL;
    s_sink_ctx = NULL;
    s_rate = 0;
    ESP_LOGI(TAG, "capture stopped");
}

bool nest_mic_running(void)
{
    return s_running;
}

uint32_t nest_mic_sample_rate(void)
{
    return s_rate;
}

size_t nest_mic_read(int16_t *dst, size_t frames, uint32_t timeout_ms)
{
    if (dst == NULL || frames == 0 || !s_running || s_rx == NULL) {
        return 0;
    }
    /* pull_block() writes into the shared mono buffer; copy out so a polled
     * caller never aliases the pump's block. */
    const size_t want = frames < NEST_MIC_BLOCK_FRAMES ? frames : NEST_MIC_BLOCK_FRAMES;
    const size_t got = pull_block(timeout_ms);
    const size_t n = got < want ? got : want;
    if (n > 0) {
        memcpy(dst, s_mono, n * sizeof(int16_t));
    }
    return n;
}
