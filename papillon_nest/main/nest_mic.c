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

/* DMA geometry: modest, matching the playback side's shape. */
#define NEST_MIC_DMA_DESC_NUM  4
#define NEST_MIC_DMA_FRAME_NUM 240

/* Bounded waits everywhere (AGENTS.md SS6). The read timeout is how long a
 * stalled microphone may hold the pump before it loops and re-checks the stop
 * flag; the stop timeout is how long stop() waits for the pump to notice. */
#define NEST_MIC_READ_TIMEOUT_MS 100
#define NEST_MIC_STOP_TIMEOUT_MS 1000

#define NEST_MIC_TASK_STACK  2560
#define NEST_MIC_TASK_PRIO   5

/* --------------------------------------------------------------------------
 * Private state. Nothing here is visible to a consumer; the header is thin on
 * purpose.
 * -------------------------------------------------------------------------- */
static i2s_chan_handle_t s_rx;
static uint32_t          s_rate;
static bool              s_running;
static TaskHandle_t      s_task;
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
        .id = I2S_NUM_AUTO,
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
     * two fields the macro cannot infer are set explicitly. */
    i2s_std_slot_config_t slot_cfg =
        I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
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
 * The wire word sits in the top 16 bits of the 32-bit container (the slot is
 * 32 bits wide but only 16 of them carry audio), so the sample is the container
 * shifted down. Slot 0 is the microphone; slot 1 is the tri-stated half of the
 * frame and is discarded rather than averaged, because averaging it in would
 * halve the level whenever the pull-down has not fully discharged the line.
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
        s_mono[i] = (int16_t)(s_wire[i * NEST_MIC_WIRE_SLOTS] >> 16);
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

    s_wire = heap_caps_malloc(NEST_MIC_BLOCK_FRAMES * NEST_MIC_WIRE_SLOTS * sizeof(int32_t),
                              MALLOC_CAP_INTERNAL);
    s_mono = heap_caps_malloc(NEST_MIC_BLOCK_FRAMES * sizeof(int16_t), MALLOC_CAP_INTERNAL);
    if (s_wire == NULL || s_mono == NULL) {
        ESP_LOGE(TAG, "cannot allocate capture buffers");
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
        BaseType_t ok = xTaskCreate(mic_task, "nest_mic", NEST_MIC_TASK_STACK, NULL,
                                    NEST_MIC_TASK_PRIO, &s_task);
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

    ESP_LOGI(TAG, "capture started @ %" PRIu32 " Hz (%s)", s_rate,
             sink != NULL ? "pumped" : "polled");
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
            /* The pump missed the deadline - most likely blocked in a read.
             * Deleting it is the only way to reclaim the stack; the I2S channel
             * is released right after, so it cannot touch a freed handle. */
            ESP_LOGW(TAG, "capture task did not exit within %u ms - deleting it",
                     (unsigned)NEST_MIC_STOP_TIMEOUT_MS);
            vTaskDelete(s_task);
            s_task = NULL;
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
