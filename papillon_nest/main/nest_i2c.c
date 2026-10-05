#include "nest_i2c.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "nest_i2c";

/* Mirrors the two bus configurations that used to be buried in nest_lcd.c and
 * nest_touch.c respectively. Nothing here is new hardware knowledge - it is the
 * same port/pin/speed/glitch/pullup pair, moved to the module that owns it. */
#define NEST_I2C_MAIN_PORT    I2C_NUM_0
#define NEST_I2C_MAIN_SDA     GPIO_NUM_11
#define NEST_I2C_MAIN_SCL     GPIO_NUM_10
#define NEST_I2C_TOUCH_PORT   I2C_NUM_1
#define NEST_I2C_TOUCH_SDA    GPIO_NUM_1
#define NEST_I2C_TOUCH_SCL    GPIO_NUM_3
/* The two buses do not run at the same speed, and that is deliberate.
 *
 * MAIN carries only configuration traffic (expander, RTC, codecs) - a few
 * bytes now and then - so 100 kHz costs nothing and buys margin on a bus whose
 * only pull-ups are the ESP32's internal ~45 k ones. 100 kHz is also what the
 * vendor's own ESP32-S3-Touch-LCD-1.85C example uses
 * (Arduino/examples/08_esp_sr/08_esp_sr.ino:99, `Wire.begin(SDA, SCL)` with no
 * clock argument), and that example drives the ES7210 on this board.
 *
 * TOUCH is polled every 8 ms while a finger is down, so it keeps 400 kHz: at
 * 100 kHz one CST816 read would eat a meaningful slice of the poll period.
 *
 * ⚠ Neither value reaches the bus scan. i2c_master_probe() hard-codes 100 kHz
 * (IDF v6.0.2 components/esp_driver_i2c/i2c_master.c:1385), so a scan is
 * always 100 kHz whatever these are set to - see Kconfig help. */
#define NEST_I2C_MAIN_FREQ_HZ   (CONFIG_PAPILLON_NEST_I2C_MAIN_FREQ_KHZ * 1000)
#define NEST_I2C_TOUCH_FREQ_HZ  400000
#define NEST_I2C_GLITCH_CNT     7

/* Bounds for a single transfer, per bus.
 *
 * MAIN carries configuration traffic (RTC, codec) where a slow reply is
 * survivable; TOUCH is polled every 8 ms while a finger is down, so a stuck
 * transfer has to give up quickly rather than hold the poll task. */
#define NEST_I2C_MAIN_TIMEOUT_MS  1000
#define NEST_I2C_TOUCH_TIMEOUT_MS 20

/* Longest register payload accepted by the one-shot helpers. The old helpers
 * used a 16-byte stack buffer (register byte + up to 15 data bytes); kept as is
 * because every caller today writes 1-7 bytes. */
#define NEST_I2C_REG_PAYLOAD_MAX 16

static i2c_master_bus_handle_t s_bus[NEST_I2C_BUS_COUNT];
static bool s_ready;

static int bus_port(nest_i2c_bus_t bus)
{
    return bus == NEST_I2C_BUS_TOUCH ? NEST_I2C_TOUCH_PORT : NEST_I2C_MAIN_PORT;
}

static int bus_sda(nest_i2c_bus_t bus)
{
    return bus == NEST_I2C_BUS_TOUCH ? NEST_I2C_TOUCH_SDA : NEST_I2C_MAIN_SDA;
}

static int bus_scl(nest_i2c_bus_t bus)
{
    return bus == NEST_I2C_BUS_TOUCH ? NEST_I2C_TOUCH_SCL : NEST_I2C_MAIN_SCL;
}

static int bus_timeout_ms(nest_i2c_bus_t bus)
{
    return bus == NEST_I2C_BUS_TOUCH ? NEST_I2C_TOUCH_TIMEOUT_MS : NEST_I2C_MAIN_TIMEOUT_MS;
}

static uint32_t bus_speed_hz(nest_i2c_bus_t bus)
{
    return bus == NEST_I2C_BUS_TOUCH ? NEST_I2C_TOUCH_FREQ_HZ : NEST_I2C_MAIN_FREQ_HZ;
}

static const char *bus_name(nest_i2c_bus_t bus)
{
    return bus == NEST_I2C_BUS_TOUCH ? "TOUCH" : "MAIN";
}

esp_err_t nest_i2c_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    for (int i = 0; i < NEST_I2C_BUS_COUNT; i++) {
        nest_i2c_bus_t bus = (nest_i2c_bus_t)i;
        i2c_master_bus_config_t bus_config = {
            .i2c_port = bus_port(bus),
            .sda_io_num = bus_sda(bus),
            .scl_io_num = bus_scl(bus),
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = NEST_I2C_GLITCH_CNT,
            .flags = {
                .enable_internal_pullup = true,
            },
        };
        ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &s_bus[i]), TAG,
                            "create %s I2C bus failed", bus_name(bus));
    }

    s_ready = true;
    ESP_LOGI(TAG, "I2C ready: MAIN(SDA %d/SCL %d)@%u Hz TOUCH(SDA %d/SCL %d)@%u Hz",
             NEST_I2C_MAIN_SDA, NEST_I2C_MAIN_SCL, (unsigned)NEST_I2C_MAIN_FREQ_HZ,
             NEST_I2C_TOUCH_SDA, NEST_I2C_TOUCH_SCL, (unsigned)NEST_I2C_TOUCH_FREQ_HZ);
    return ESP_OK;
}

static i2c_master_bus_handle_t bus_handle(nest_i2c_bus_t bus)
{
    if (!s_ready || bus < 0 || bus >= NEST_I2C_BUS_COUNT) {
        return NULL;
    }
    return s_bus[bus];
}

uint32_t nest_i2c_bus_speed_hz(nest_i2c_bus_t bus)
{
    return bus_speed_hz(bus);
}

esp_err_t nest_i2c_add_device(nest_i2c_bus_t bus, uint8_t device_addr, uint32_t speed_hz,
                              i2c_master_dev_handle_t *out_handle)
{
    if (out_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    i2c_master_bus_handle_t handle = bus_handle(bus);
    if (handle == NULL) {
        ESP_LOGE(TAG, "add device 0x%02X on %s denied: bus not initialized", device_addr,
                 bus_name(bus));
        return ESP_ERR_INVALID_STATE;
    }

    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = device_addr,
        .scl_speed_hz = speed_hz,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(handle, &dev_config, out_handle), TAG,
                        "add device 0x%02X on %s failed", device_addr, bus_name(bus));
    return ESP_OK;
}

esp_err_t nest_i2c_write_reg(nest_i2c_bus_t bus, uint8_t device_addr, uint8_t reg_addr,
                             const uint8_t *data, size_t data_len)
{
    i2c_master_bus_handle_t handle = bus_handle(bus);
    if (handle == NULL || (!data && data_len > 0)) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_FALSE(data_len + 1 <= NEST_I2C_REG_PAYLOAD_MAX, ESP_ERR_INVALID_SIZE, TAG,
                        "I2C write payload too large");

    i2c_master_dev_handle_t device = NULL;
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = device_addr,
        .scl_speed_hz = bus_speed_hz(bus),
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(handle, &dev_config, &device), TAG,
                        "add I2C device failed");

    uint8_t payload[NEST_I2C_REG_PAYLOAD_MAX];
    payload[0] = reg_addr;
    if (data_len > 0) {
        memcpy(&payload[1], data, data_len);
    }

    esp_err_t ret = i2c_master_transmit(device, payload, data_len + 1, bus_timeout_ms(bus));

    /* Removing the device is not optional: each call adds one, and the handle
     * table is not unbounded. A failure to remove is reported rather than
     * swallowed, because it leaks a slot the caller cannot see. */
    esp_err_t rm_ret = i2c_master_bus_rm_device(device);
    if (ret == ESP_OK && rm_ret != ESP_OK) {
        ret = rm_ret;
    }
    return ret;
}

esp_err_t nest_i2c_read_reg(nest_i2c_bus_t bus, uint8_t device_addr, uint8_t reg_addr,
                            uint8_t *data, size_t data_len)
{
    i2c_master_bus_handle_t handle = bus_handle(bus);
    if (handle == NULL || data == NULL || data_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    i2c_master_dev_handle_t device = NULL;
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = device_addr,
        .scl_speed_hz = bus_speed_hz(bus),
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(handle, &dev_config, &device), TAG,
                        "add I2C device failed");

    esp_err_t ret = i2c_master_transmit_receive(device, &reg_addr, 1, data, data_len,
                                                bus_timeout_ms(bus));

    esp_err_t rm_ret = i2c_master_bus_rm_device(device);
    if (ret == ESP_OK && rm_ret != ESP_OK) {
        ret = rm_ret;
    }
    return ret;
}

esp_err_t nest_i2c_read_reg_split(nest_i2c_bus_t bus, uint8_t device_addr, uint8_t reg_addr,
                                  uint8_t *data, size_t data_len)
{
    i2c_master_bus_handle_t handle = bus_handle(bus);
    if (handle == NULL || data == NULL || data_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    i2c_master_dev_handle_t device = NULL;
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = device_addr,
        .scl_speed_hz = bus_speed_hz(bus),
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(handle, &dev_config, &device), TAG,
                        "add I2C device failed");

    /* Some device adapters insert a STOP after selecting a register rather
     * than issuing a combined write/repeated-START/read transaction. */
    esp_err_t ret = i2c_master_transmit(device, &reg_addr, 1, bus_timeout_ms(bus));
    if (ret == ESP_OK) {
        ret = i2c_master_receive(device, data, data_len, bus_timeout_ms(bus));
    }

    esp_err_t rm_ret = i2c_master_bus_rm_device(device);
    if (ret == ESP_OK && rm_ret != ESP_OK) {
        ret = rm_ret;
    }
    return ret;
}

esp_err_t nest_i2c_probe(nest_i2c_bus_t bus, uint8_t addr_7bit, int timeout_ms)
{
    i2c_master_bus_handle_t handle = bus_handle(bus);
    if (handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    /* No device is registered: i2c_master_probe() addresses the bus directly,
     * which is the whole point - a scan cannot afford add/rm per address. */
    return i2c_master_probe(handle, addr_7bit, timeout_ms);
}
