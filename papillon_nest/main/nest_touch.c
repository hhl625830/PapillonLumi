#include "nest_touch.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nest_i2c.h"
#include "nest_lcd.h"

#define NEST_TOUCH_PIN_INT GPIO_NUM_4
#define NEST_TOUCH_I2C_FREQ_HZ 400000
#define NEST_TOUCH_ADDR 0x15

#define CST816_REG_GESTURE_ID 0x01
#define CST816_REG_TOUCH_DATA 0x02
#define CST816_REG_VERSION 0x15
#define CST816_REG_CHIP_ID 0xA7
#define CST816_REG_DIS_AUTO_SLEEP 0xFE

#define CST816_GESTURE_NONE 0x00
#define CST816_GESTURE_SWIPE_UP 0x01
#define CST816_GESTURE_SWIPE_DOWN 0x02
#define CST816_GESTURE_SWIPE_LEFT 0x03
#define CST816_GESTURE_SWIPE_RIGHT 0x04

#define NEST_TOUCH_POLL_PERIOD_MS 20
/* While a finger is down we sample faster, but not on every loop iteration:
 * two I2C transfers per iteration flooded the bus for no extra accuracy. */
#define NEST_TOUCH_ACTIVE_POLL_PERIOD_MS 8
/* A missed transaction must not block the main loop: 5 ms is ~37x the nominal
 * 400 kHz transfer time for a 5-byte read, so it only trips on a genuinely
 * stuck controller. Was 20 ms (T39 follow-up). */
#define NEST_TOUCH_I2C_TIMEOUT_MS 5
/* When the controller keeps failing to answer, back off so a dead/unresponsive
 * device cannot pin the main loop on every (8 ms active) poll. */
#define NEST_TOUCH_FAIL_BACKOFF_MS 50
/* Halved 2026-10-31: at 120 ms a deliberate second tap (next track twice, or
 * re-opening a list) was frequently swallowed, which reads as "the page does
 * not respond". 60 ms still absorbs a single bouncy contact without eating a
 * real second tap. Applies only to non-stream events - DOWN/MOVE/UP are never
 * debounced, so dragging stays smooth. */
#define NEST_TOUCH_DEBOUNCE_MS 60
#define NEST_TOUCH_SWIPE_MIN_PX 36
#define NEST_TOUCH_MOVE_MIN_PX 2

static const char *TAG = "nest_touch";

static i2c_master_dev_handle_t s_touch_dev;
static volatile bool s_touch_irq;
static bool s_ready;
static nest_touch_event_type_t s_last_type;
static int64_t s_last_event_ms;
static int64_t s_last_poll_ms;
static int64_t s_down_ms;
static int64_t s_release_ms;
static uint16_t s_down_x;
static uint16_t s_down_y;
static uint16_t s_last_x;
static uint16_t s_last_y;
static uint16_t s_min_x;
static uint16_t s_max_x;
static uint16_t s_min_y;
static uint16_t s_max_y;
static bool s_pressed;
static bool s_release_pending;
static bool s_swipe_emitted;
static bool s_read_error_logged;
static bool s_first_sample_logged;
static uint32_t s_consec_fail;
static uint16_t s_last_move_x;
static uint16_t s_last_move_y;

typedef struct {
    bool pressed;
    uint16_t x;
    uint16_t y;
    uint8_t points;
} touch_sample_t;

static void IRAM_ATTR touch_isr(void *arg)
{
    (void)arg;
    s_touch_irq = true;
}

static esp_err_t touch_read_reg(uint8_t reg, uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(s_touch_dev, &reg, 1, data, len, NEST_TOUCH_I2C_TIMEOUT_MS);
}

static esp_err_t touch_write_reg(uint8_t reg, uint8_t value)
{
    uint8_t payload[2] = { reg, value };
    return i2c_master_transmit(s_touch_dev, payload, sizeof(payload), NEST_TOUCH_I2C_TIMEOUT_MS);
}

static esp_err_t read_touch_gesture(uint8_t *gesture)
{
    return touch_read_reg(CST816_REG_GESTURE_ID, gesture, 1);
}

static uint16_t abs_diff_u16(uint16_t a, uint16_t b)
{
    return a > b ? a - b : b - a;
}

static void reset_trace(uint16_t x, uint16_t y)
{
    s_down_x = x;
    s_down_y = y;
    s_last_x = x;
    s_last_y = y;
    s_min_x = x;
    s_max_x = x;
    s_min_y = y;
    s_max_y = y;
    s_last_move_x = x;
    s_last_move_y = y;
}

static void update_trace(uint16_t x, uint16_t y)
{
    s_last_x = x;
    s_last_y = y;
    if (x < s_min_x) {
        s_min_x = x;
    }
    if (x > s_max_x) {
        s_max_x = x;
    }
    if (y < s_min_y) {
        s_min_y = y;
    }
    if (y > s_max_y) {
        s_max_y = y;
    }
}

static nest_touch_event_type_t map_gesture(uint8_t gesture)
{
    switch (gesture) {
    case CST816_GESTURE_SWIPE_UP:
        return NEST_TOUCH_EVENT_SWIPE_UP;
    case CST816_GESTURE_SWIPE_DOWN:
        return NEST_TOUCH_EVENT_SWIPE_DOWN;
    case CST816_GESTURE_SWIPE_LEFT:
        return NEST_TOUCH_EVENT_SWIPE_LEFT;
    case CST816_GESTURE_SWIPE_RIGHT:
        return NEST_TOUCH_EVENT_SWIPE_RIGHT;
    case CST816_GESTURE_NONE:
    default:
        return NEST_TOUCH_EVENT_NONE;
    }
}

static esp_err_t read_touch_sample(touch_sample_t *sample)
{
    uint8_t data[5] = { 0 };
    ESP_RETURN_ON_ERROR(touch_read_reg(CST816_REG_TOUCH_DATA, data, sizeof(data)), TAG, "read CST816 touch data failed");

    uint8_t points = data[0] & 0x0F;
    sample->pressed = points > 0;
    sample->points = points > 1 ? 1 : points;
    sample->x = (uint16_t)(((uint16_t)(data[1] & 0x0F) << 8) | data[2]);
    sample->y = (uint16_t)(((uint16_t)(data[3] & 0x0F) << 8) | data[4]);

    return ESP_OK;
}

static nest_touch_event_type_t classify_swipe(void)
{
    uint16_t range_x = s_max_x - s_min_x;
    uint16_t range_y = s_max_y - s_min_y;

    if (range_x < NEST_TOUCH_SWIPE_MIN_PX && range_y < NEST_TOUCH_SWIPE_MIN_PX) {
        return NEST_TOUCH_EVENT_NONE;
    }

    if (range_x >= range_y) {
        uint16_t right = abs_diff_u16(s_max_x, s_down_x);
        uint16_t left = abs_diff_u16(s_min_x, s_down_x);
        return right >= left ? NEST_TOUCH_EVENT_SWIPE_RIGHT : NEST_TOUCH_EVENT_SWIPE_LEFT;
    }

    uint16_t down = abs_diff_u16(s_max_y, s_down_y);
    uint16_t up = abs_diff_u16(s_min_y, s_down_y);
    return down >= up ? NEST_TOUCH_EVENT_SWIPE_DOWN : NEST_TOUCH_EVENT_SWIPE_UP;
}

static bool emit_touch_event(nest_touch_event_t *event, nest_touch_event_type_t type, uint16_t x, uint16_t y,
                             uint8_t points, int64_t now_ms)
{
    if (type == NEST_TOUCH_EVENT_NONE) {
        return false;
    }

    bool stream_event =
        type == NEST_TOUCH_EVENT_DOWN || type == NEST_TOUCH_EVENT_MOVE || type == NEST_TOUCH_EVENT_UP;
    if (!stream_event && type == s_last_type && now_ms - s_last_event_ms < NEST_TOUCH_DEBOUNCE_MS) {
        return false;
    }

    event->type = type;
    event->x = x;
    event->y = y;
    event->start_x = s_down_x;
    event->start_y = s_down_y;
    event->duration_ms = now_ms > s_down_ms ? (uint32_t)(now_ms - s_down_ms) : 0;
    event->points = points;
    if (!stream_event) {
        s_last_type = type;
        s_last_event_ms = now_ms;
    }

    if (type != NEST_TOUCH_EVENT_MOVE) {
        ESP_LOGI(TAG, "touch event=%s x=%u y=%u points=%u", nest_touch_event_name(type), event->x, event->y,
                 event->points);
    }
    return true;
}

esp_err_t nest_touch_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    /* The touch controller sits on its own port (I2C_NUM_1) - see nest_i2c for
     * why that bus is modelled separately from the shared one. */
    ESP_RETURN_ON_ERROR(nest_i2c_init(), TAG, "I2C bus unavailable");
    ESP_RETURN_ON_ERROR(nest_i2c_add_device(NEST_I2C_BUS_TOUCH, NEST_TOUCH_ADDR,
                                            NEST_TOUCH_I2C_FREQ_HZ, &s_touch_dev),
                        TAG, "add CST816 failed");

    ESP_RETURN_ON_ERROR(nest_lcd_set_touch_reset(false), TAG, "touch reset low failed");
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_RETURN_ON_ERROR(nest_lcd_set_touch_reset(true), TAG, "touch reset high failed");
    vTaskDelay(pdMS_TO_TICKS(50));

    uint8_t version = 0;
    esp_err_t ret = touch_read_reg(CST816_REG_VERSION, &version, 1);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "CST816 version read failed: %s", esp_err_to_name(ret));
    } else {
        uint8_t chip_info[3] = { 0 };
        (void)touch_read_reg(CST816_REG_CHIP_ID, chip_info, sizeof(chip_info));
        ESP_LOGI(TAG, "CST816 version=0x%02x chip=0x%02x proj=0x%02x fw=0x%02x", version, chip_info[0],
                 chip_info[1], chip_info[2]);
    }

    (void)touch_write_reg(CST816_REG_DIS_AUTO_SLEEP, 1);

    gpio_config_t int_config = {
        .pin_bit_mask = 1ULL << NEST_TOUCH_PIN_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&int_config), TAG, "configure touch INT failed");

    esp_err_t ret_isr = gpio_install_isr_service(0);
    if (ret_isr != ESP_OK && ret_isr != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "GPIO ISR service unavailable: %s; touch will use polling", esp_err_to_name(ret_isr));
    } else {
        ret_isr = gpio_isr_handler_add(NEST_TOUCH_PIN_INT, touch_isr, NULL);
        if (ret_isr != ESP_OK) {
            ESP_LOGW(TAG, "touch INT handler unavailable: %s; touch will use polling", esp_err_to_name(ret_isr));
        }
    }

    s_ready = true;
    /* SDA/SCL are no longer printed here: the port and pins belong to nest_i2c,
     * which logs them once at init. */
    ESP_LOGI(TAG, "CST816 touch ready on INT=%d with raw polling", NEST_TOUCH_PIN_INT);
    return ESP_OK;
}

bool nest_touch_poll(nest_touch_event_t *event)
{
    if (event) {
        memset(event, 0, sizeof(*event));
    }
    if (!s_ready || !event) {
        return false;
    }

    int64_t now_ms = esp_timer_get_time() / 1000;
    uint32_t min_gap_ms = s_pressed ? NEST_TOUCH_ACTIVE_POLL_PERIOD_MS : NEST_TOUCH_POLL_PERIOD_MS;
    /* A controller that is not answering must not be hammered every active
     * poll (8 ms) - that would pin the main loop at the I2C timeout. Back off
     * to a longer gap until reads recover. */
    if (s_consec_fail > 0) {
        min_gap_ms = NEST_TOUCH_FAIL_BACKOFF_MS;
    }
    if (!s_touch_irq && now_ms - s_last_poll_ms < min_gap_ms) {
        return false;
    }
    s_touch_irq = false;
    s_last_poll_ms = now_ms;

    touch_sample_t sample = { 0 };
    esp_err_t ret = read_touch_sample(&sample);
    if (ret != ESP_OK) {
        s_consec_fail++;
        if (!s_read_error_logged) {
            ESP_LOGW(TAG, "CST816 touch read failed: %s (consec=%u)", esp_err_to_name(ret), s_consec_fail);
            s_read_error_logged = true;
        }
        return false;
    }
    s_consec_fail = 0;
    s_read_error_logged = false;
    if (!s_first_sample_logged) {
        ESP_LOGI(TAG, "CST816 first raw sample points=%u x=%u y=%u int=%d", sample.points, sample.x, sample.y,
                 gpio_get_level(NEST_TOUCH_PIN_INT));
        s_first_sample_logged = true;
    }

    if (sample.pressed) {
        if (!s_pressed) {
            s_pressed = true;
            s_down_ms = now_ms;
            reset_trace(sample.x, sample.y);
            ESP_LOGD(TAG, "touch down x=%u y=%u points=%u", sample.x, sample.y, sample.points);
            return emit_touch_event(event, NEST_TOUCH_EVENT_DOWN, sample.x, sample.y, sample.points, now_ms);
        } else {
            update_trace(sample.x, sample.y);
        }
        s_release_pending = false;

        uint8_t gesture = CST816_GESTURE_NONE;
        if (!s_swipe_emitted && read_touch_gesture(&gesture) == ESP_OK) {
            nest_touch_event_type_t gesture_type = map_gesture(gesture);
            if (gesture_type != NEST_TOUCH_EVENT_NONE) {
                s_swipe_emitted = true;
                ESP_LOGI(TAG, "touch hw gesture=0x%02x", gesture);
                return emit_touch_event(event, gesture_type, sample.x, sample.y, sample.points, now_ms);
            }
        }

        if (!s_swipe_emitted) {
            nest_touch_event_type_t swipe = classify_swipe();
            if (swipe != NEST_TOUCH_EVENT_NONE) {
                s_swipe_emitted = true;
                ESP_LOGI(TAG, "touch swipe trace start=(%u,%u) end=(%u,%u) range=(%u,%u)", s_down_x, s_down_y,
                         s_last_x, s_last_y, s_max_x - s_min_x, s_max_y - s_min_y);
                return emit_touch_event(event, swipe, s_last_x, s_last_y, sample.points, now_ms);
            }
        }

        if (abs_diff_u16(sample.x, s_last_move_x) >= NEST_TOUCH_MOVE_MIN_PX ||
            abs_diff_u16(sample.y, s_last_move_y) >= NEST_TOUCH_MOVE_MIN_PX) {
            s_last_move_x = sample.x;
            s_last_move_y = sample.y;
            return emit_touch_event(event, NEST_TOUCH_EVENT_MOVE, sample.x, sample.y, sample.points, now_ms);
        }

        return false;
    }

    if (!s_pressed) {
        return false;
    }

    if (!s_release_pending) {
        s_release_pending = true;
        s_release_ms = now_ms;
        return false;
    }

    if (now_ms == s_release_ms) {
        return false;
    }

    nest_touch_event_type_t release_swipe = NEST_TOUCH_EVENT_NONE;
    if (!s_swipe_emitted) {
        release_swipe = classify_swipe();
    }

    s_pressed = false;
    s_release_pending = false;
    s_swipe_emitted = false;
    if (release_swipe != NEST_TOUCH_EVENT_NONE) {
        return emit_touch_event(event, release_swipe, s_last_x, s_last_y, 0, now_ms);
    }
    return emit_touch_event(event, NEST_TOUCH_EVENT_UP, s_last_x, s_last_y, 0, now_ms);
}

const char *nest_touch_event_name(nest_touch_event_type_t type)
{
    switch (type) {
    case NEST_TOUCH_EVENT_DOWN:
        return "down";
    case NEST_TOUCH_EVENT_MOVE:
        return "move";
    case NEST_TOUCH_EVENT_UP:
        return "up";
    case NEST_TOUCH_EVENT_SWIPE_UP:
        return "swipe_up";
    case NEST_TOUCH_EVENT_SWIPE_DOWN:
        return "swipe_down";
    case NEST_TOUCH_EVENT_SWIPE_LEFT:
        return "swipe_left";
    case NEST_TOUCH_EVENT_SWIPE_RIGHT:
        return "swipe_right";
    case NEST_TOUCH_EVENT_SINGLE_CLICK:
        return "single_click";
    case NEST_TOUCH_EVENT_DOUBLE_CLICK:
        return "double_click";
    case NEST_TOUCH_EVENT_LONG_PRESS:
        return "long_press";
    case NEST_TOUCH_EVENT_NONE:
    default:
        return "none";
    }
}
