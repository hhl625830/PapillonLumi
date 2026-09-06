#include "butterfly_leds.h"

#include <stdbool.h>
#include <string.h>

#include "driver/rmt_tx.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "led_strip_encoder.h"
#include "papillon_pm.h"

static const char *TAG = "butterfly_leds";

typedef struct {
    gpio_num_t gpio;
    rmt_channel_handle_t channel;
    rmt_encoder_handle_t encoder;
    uint8_t pixels[BOARD_WS2812_LEDS_PER_GROUP * 3];
} ws2812_group_t;

static ws2812_group_t s_group_a = {
    .gpio = BOARD_WS2812_GROUP_A_GPIO,
};
static ws2812_group_t s_group_b = {
    .gpio = BOARD_WS2812_GROUP_B_GPIO,
};
static bool s_initialized;
static uint32_t s_fault_count;

/* Bounded wait for the RMT FIFO to drain. A single WS2812 group takes well
 * under 10 ms; 100 ms is a generous upper bound that still lets a stuck
 * peripheral be detected and reset instead of hanging the render task. */
#define WS2812_TX_TIMEOUT_MS 100

static uint8_t scale_channel(uint8_t value)
{
    return (uint16_t)value * BOARD_WS2812_MAX_BRIGHTNESS / 255;
}

static esp_err_t init_group(ws2812_group_t *group)
{
    rmt_tx_channel_config_t tx_chan_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .gpio_num = group->gpio,
        .mem_block_symbols = BOARD_WS2812_RMT_MEM_BLOCK_SYMBOLS,
        .resolution_hz = BOARD_WS2812_RMT_RESOLUTION_HZ,
        .trans_queue_depth = 4,
    };
    ESP_RETURN_ON_ERROR(rmt_new_tx_channel(&tx_chan_config, &group->channel), TAG, "create RMT TX channel failed");

    led_strip_encoder_config_t encoder_config = {
        .resolution = BOARD_WS2812_RMT_RESOLUTION_HZ,
    };
    ESP_RETURN_ON_ERROR(rmt_new_led_strip_encoder(&encoder_config, &group->encoder), TAG,
                        "create WS2812 encoder failed");

    ESP_RETURN_ON_ERROR(rmt_enable(group->channel), TAG, "enable RMT TX channel failed");
    return ESP_OK;
}

static void deinit_group(ws2812_group_t *group)
{
    if (group->encoder) {
        rmt_del_encoder(group->encoder);
        group->encoder = NULL;
    }
    if (group->channel) {
        rmt_disable(group->channel);
        rmt_del_channel(group->channel);
        group->channel = NULL;
    }
}

static void pack_pixels(uint8_t *out, const rgb_t *in)
{
    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        out[i * 3 + 0] = scale_channel(in[i].g);
        out[i * 3 + 1] = scale_channel(in[i].r);
        out[i * 3 + 2] = scale_channel(in[i].b);
    }
}

static esp_err_t transmit_group(ws2812_group_t *group)
{
    rmt_transmit_config_t tx_config = {
        .loop_count = 0,
    };
    ESP_RETURN_ON_ERROR(rmt_transmit(group->channel, group->encoder, group->pixels, sizeof(group->pixels), &tx_config),
                        TAG, "transmit WS2812 data failed");
    return ESP_OK;
}

esp_err_t butterfly_leds_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(init_group(&s_group_a), TAG, "init group A failed");
    ESP_RETURN_ON_ERROR(init_group(&s_group_b), TAG, "init group B failed");
    s_initialized = true;
    return butterfly_leds_clear();
}

esp_err_t butterfly_leds_show(const rgb_t group_a[BOARD_WS2812_LEDS_PER_GROUP],
                              const rgb_t group_b[BOARD_WS2812_LEDS_PER_GROUP])
{
    ESP_RETURN_ON_FALSE(s_initialized, ESP_ERR_INVALID_STATE, TAG, "LED driver not initialized");

    pack_pixels(s_group_a.pixels, group_a);
    pack_pixels(s_group_b.pixels, group_b);

    /* Hold the PM lock across both transmits and the drain wait: the RMT
     * clock is derived from APB, which dynamic frequency scaling changes
     * underneath us, and sleeping mid-frame would stretch the WS2812 reset
     * pulse into garbage. */
    papillon_pm_rmt_acquire();

    esp_err_t ret = transmit_group(&s_group_a);
    if (ret == ESP_OK) {
        ret = transmit_group(&s_group_b);
    }

    /* Bounded wait: a hang here would otherwise block the render task
     * forever. On timeout we count a fault and hand control back so the
     * caller can reset the RMT peripheral. */
    if (ret == ESP_OK) {
        ret = rmt_tx_wait_all_done(s_group_a.channel, pdMS_TO_TICKS(WS2812_TX_TIMEOUT_MS));
    }
    if (ret == ESP_OK) {
        ret = rmt_tx_wait_all_done(s_group_b.channel, pdMS_TO_TICKS(WS2812_TX_TIMEOUT_MS));
    }

    papillon_pm_rmt_release();

    if (ret != ESP_OK) {
        ++s_fault_count;
        ESP_LOGW(TAG, "WS2812 transmit fault #%lu: %s", (unsigned long)s_fault_count, esp_err_to_name(ret));
    }

    return ret;
}

esp_err_t butterfly_leds_reset(void)
{
    ESP_LOGI(TAG, "RMT reset requested (fault_count=%lu)", (unsigned long)s_fault_count);

    deinit_group(&s_group_a);
    deinit_group(&s_group_b);
    s_initialized = false;

    esp_err_t ret = butterfly_leds_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "RMT re-init after reset failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

uint32_t butterfly_leds_fault_count(void)
{
    return s_fault_count;
}

esp_err_t butterfly_leds_clear(void)
{
    rgb_t black[BOARD_WS2812_LEDS_PER_GROUP] = { 0 };
    return butterfly_leds_show(black, black);
}

rgb_t butterfly_leds_hsv(uint16_t hue, uint8_t saturation, uint8_t value)
{
    hue %= 360;
    uint32_t rgb_max = value;
    uint32_t rgb_min = rgb_max * (255 - saturation) / 255;
    uint32_t region = hue / 60;
    uint32_t remainder = hue % 60;
    uint32_t rgb_adj = (rgb_max - rgb_min) * remainder / 60;

    switch (region) {
    case 0:
        return (rgb_t) { rgb_max, rgb_min + rgb_adj, rgb_min };
    case 1:
        return (rgb_t) { rgb_max - rgb_adj, rgb_max, rgb_min };
    case 2:
        return (rgb_t) { rgb_min, rgb_max, rgb_min + rgb_adj };
    case 3:
        return (rgb_t) { rgb_min, rgb_max - rgb_adj, rgb_max };
    case 4:
        return (rgb_t) { rgb_min + rgb_adj, rgb_min, rgb_max };
    default:
        return (rgb_t) { rgb_max, rgb_min, rgb_max - rgb_adj };
    }
}
