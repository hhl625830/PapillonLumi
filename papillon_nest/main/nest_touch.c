#include "nest_touch.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nest_lcd.h"

#define NEST_TOUCH_I2C_PORT I2C_NUM_1
#define NEST_TOUCH_PIN_SDA GPIO_NUM_1
#define NEST_TOUCH_PIN_SCL GPIO_NUM_3
#define NEST_TOUCH_PIN_INT GPIO_NUM_4
#define NEST_TOUCH_I2C_FREQ_HZ 400000
#define NEST_TOUCH_ADDR 0x15

#define CST816_REG_GESTURE_ID 0x01
#define CST816_REG_VERSION 0x15
#define CST816_REG_CHIP_ID 0xA7
#define CST816_REG_DIS_AUTO_SLEEP 0xFE

#define CST816_GESTURE_NONE 0x00
#define CST816_GESTURE_SWIPE_UP 0x01
#define CST816_GESTURE_SWIPE_DOWN 0x02
#define CST816_GESTURE_SWIPE_LEFT 0x03
#define CST816_GESTURE_SWIPE_RIGHT 0x04
#define CST816_GESTURE_SINGLE_CLICK 0x05
#define CST816_GESTURE_DOUBLE_CLICK 0x0B
#define CST816_GESTURE_LONG_PRESS 0x0C

#define NEST_TOUCH_DEBOUNCE_MS 120

static const char *TAG = "nest_touch";

static i2c_master_bus_handle_t s_touch_bus;
static i2c_master_dev_handle_t s_touch_dev;
static volatile bool s_touch_irq;
static bool s_ready;
static nest_touch_event_type_t s_last_type;
static int64_t s_last_event_ms;

static void IRAM_ATTR touch_isr(void *arg)
{
    (void)arg;
    s_touch_irq = true;
}

static esp_err_t touch_read_reg(uint8_t reg, uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(s_touch_dev, &reg, 1, data, len, 100);
}

static esp_err_t touch_write_reg(uint8_t reg, uint8_t value)
{
    uint8_t payload[2] = { reg, value };
    return i2c_master_transmit(s_touch_dev, payload, sizeof(payload), 100);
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
    case CST816_GESTURE_SINGLE_CLICK:
        return NEST_TOUCH_EVENT_SINGLE_CLICK;
    case CST816_GESTURE_DOUBLE_CLICK:
        return NEST_TOUCH_EVENT_DOUBLE_CLICK;
    case CST816_GESTURE_LONG_PRESS:
        return NEST_TOUCH_EVENT_LONG_PRESS;
    case CST816_GESTURE_NONE:
    default:
        return NEST_TOUCH_EVENT_NONE;
    }
}

esp_err_t nest_touch_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    i2c_master_bus_config_t bus_config = {
        .i2c_port = NEST_TOUCH_I2C_PORT,
        .sda_io_num = NEST_TOUCH_PIN_SDA,
        .scl_io_num = NEST_TOUCH_PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = {
            .enable_internal_pullup = true,
        },
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &s_touch_bus), TAG, "create touch I2C bus failed");

    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = NEST_TOUCH_ADDR,
        .scl_speed_hz = NEST_TOUCH_I2C_FREQ_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_touch_bus, &dev_config, &s_touch_dev), TAG,
                        "add CST816 failed");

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

    (void)touch_write_reg(CST816_REG_DIS_AUTO_SLEEP, 10);

    gpio_config_t int_config = {
        .pin_bit_mask = 1ULL << NEST_TOUCH_PIN_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&int_config), TAG, "configure touch INT failed");

    esp_err_t isr_ret = gpio_install_isr_service(0);
    if (isr_ret != ESP_OK && isr_ret != ESP_ERR_INVALID_STATE) {
        ESP_RETURN_ON_ERROR(isr_ret, TAG, "install GPIO ISR service failed");
    }
    ESP_RETURN_ON_ERROR(gpio_isr_handler_add(NEST_TOUCH_PIN_INT, touch_isr, NULL), TAG,
                        "add touch ISR handler failed");

    s_ready = true;
    ESP_LOGI(TAG, "CST816 touch ready on SDA=%d SCL=%d INT=%d", NEST_TOUCH_PIN_SDA, NEST_TOUCH_PIN_SCL,
             NEST_TOUCH_PIN_INT);
    return ESP_OK;
}

bool nest_touch_poll(nest_touch_event_t *event)
{
    if (event) {
        memset(event, 0, sizeof(*event));
    }
    if (!s_ready || !event || !s_touch_irq) {
        return false;
    }

    s_touch_irq = false;

    uint8_t buf[6] = { 0 };
    if (touch_read_reg(CST816_REG_GESTURE_ID, buf, sizeof(buf)) != ESP_OK) {
        return false;
    }

    nest_touch_event_type_t type = map_gesture(buf[0]);
    uint8_t points = buf[1];
    if (type == NEST_TOUCH_EVENT_NONE && points == 0) {
        return false;
    }

    int64_t now_ms = esp_timer_get_time() / 1000;
    if (type != NEST_TOUCH_EVENT_NONE && type == s_last_type && now_ms - s_last_event_ms < NEST_TOUCH_DEBOUNCE_MS) {
        return false;
    }

    event->type = type;
    event->points = points;
    event->x = (uint16_t)(((uint16_t)(buf[2] & 0x0F) << 8) | buf[3]);
    event->y = (uint16_t)(((uint16_t)(buf[4] & 0x0F) << 8) | buf[5]);

    if (type != NEST_TOUCH_EVENT_NONE) {
        s_last_type = type;
        s_last_event_ms = now_ms;
    }

    ESP_LOGI(TAG, "touch event=%s x=%u y=%u points=%u", nest_touch_event_name(type), event->x, event->y,
             event->points);
    return type != NEST_TOUCH_EVENT_NONE;
}

const char *nest_touch_event_name(nest_touch_event_type_t type)
{
    switch (type) {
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
