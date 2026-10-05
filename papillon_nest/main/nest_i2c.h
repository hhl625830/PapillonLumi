#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Shared I2C bus ownership (T13 / G11, also closes G-F).
 *
 * Before this module the bus lived inside nest_lcd.c: it created the master bus
 * and exported nest_lcd_i2c_write_reg()/read_reg() for everyone else. That put
 * the LCD driver on the dependency path of the RTC (nest_rtc.c included
 * nest_lcd.h purely to reach the bus) and of the codec - a display driver was
 * effectively the platform's I2C layer. Any new I2C device would have had to
 * route through it too.
 *
 * The board has two buses and they are not interchangeable:
 *   NEST_I2C_BUS_MAIN  - I2C_NUM_0, SDA GPIO11 / SCL GPIO10
 *                        TCA9554 expander (0x20), PCF85063 RTC (0x51),
 *                        ES8311 codec (0x18), ES7210 ADC (0x40, STEP 05)
 *                        Rate is CONFIG_PAPILLON_NEST_I2C_MAIN_FREQ_KHZ
 *                        (100 kHz, matching the vendor reference example).
 *   NEST_I2C_BUS_TOUCH - I2C_NUM_1, SDA GPIO1 / SCL GPIO3, 400 kHz
 *                        CST816 touch controller (0x15) only
 *
 * "Shared" refers to MAIN: three devices, one bus, one owner. TOUCH is a
 * separate port on the schematic, so it is modelled as a second instance rather
 * than folded into MAIN - merging them would be a hardware change, not a
 * refactor.
 *
 * Layer: L0/HAL. Must not include any LVGL or UI header.
 */

typedef enum {
    NEST_I2C_BUS_MAIN = 0,
    NEST_I2C_BUS_TOUCH,
    NEST_I2C_BUS_COUNT,
} nest_i2c_bus_t;

/*
 * Create both master buses. Idempotent: calling it twice is a no-op, so a
 * consumer that wants to be sure the bus exists can call it without knowing
 * whether someone already did.
 *
 * Must run before any other nest_i2c_* call - or, equivalently, before the
 * first nest_lcd_init() / nest_rtc_init() / nest_audio_init() /
 * nest_touch_init(). app_main() calls it first thing for that reason.
 */
esp_err_t nest_i2c_init(void);

/*
 * The rate the given bus runs its device transactions at (MAIN follows
 * CONFIG_PAPILLON_NEST_I2C_MAIN_FREQ_KHZ, TOUCH is fixed at 400 kHz).
 *
 * Adding a device with an explicit speed is still allowed, but a caller that
 * does not have a reason to differ should pass this instead of hard-coding a
 * number: a second copy of "400000" is how a bus ends up running two devices
 * at two rates while everyone believes it runs one.
 */
uint32_t nest_i2c_bus_speed_hz(nest_i2c_bus_t bus);

/*
 * Register a device and keep the handle.
 *
 * For anything doing more than an occasional register access the handle should
 * be held rather than re-created per transfer: adding and removing a device
 * around every transaction is what the old nest_lcd_i2c_*_reg() helpers did,
 * and the touch controller at an 8 ms poll period pays that on every sample.
 *
 * `speed_hz` is per device - keep it at or below the bus rate
 * (nest_i2c_bus_speed_hz() unless you have a reason to differ).
 */
esp_err_t nest_i2c_add_device(nest_i2c_bus_t bus, uint8_t device_addr, uint32_t speed_hz,
                              i2c_master_dev_handle_t *out_handle);

/*
 * One-shot register access for devices that do not justify a held handle
 * (the RTC, the codec). These add and remove the device around the transfer, so
 * they cost more than a held handle - use them for configuration, not for a
 * polling loop.
 *
 * Transfers are bounded by the bus timeout: 1000 ms on MAIN, 20 ms on TOUCH
 * (the touch controller is polled, and a stuck transfer must not hold up the
 * poll task).
 */
esp_err_t nest_i2c_write_reg(nest_i2c_bus_t bus, uint8_t device_addr, uint8_t reg_addr,
                             const uint8_t *data, size_t data_len);
esp_err_t nest_i2c_read_reg(nest_i2c_bus_t bus, uint8_t device_addr, uint8_t reg_addr,
                            uint8_t *data, size_t data_len);
/* Register read with STOP after the register-address write, then a new read
 * transaction. Use only for devices whose I2C protocol requires this shape. */
esp_err_t nest_i2c_read_reg_split(nest_i2c_bus_t bus, uint8_t device_addr, uint8_t reg_addr,
                                  uint8_t *data, size_t data_len);

/*
 * Ask whether an address answers, without transferring data and without
 * creating a device handle.
 *
 * The `_7bit` suffix is load-bearing. Every device in this project is
 * registered with `I2C_ADDR_BIT_LEN_7` (see nest_i2c.c's dev_config), so
 * `addr_7bit` is the 7-bit form. Datasheets and vendor components often quote
 * the 8-bit form instead - `espressif/es7210` hard-codes
 * `ES7210_CODEC_DEFAULT_ADDR = 0x80` for a chip whose 7-bit address is 0x40.
 * If a manual hands you 0x80, pass `0x80 >> 1` = 0x40 here; passing 0x80
 * outright probes an address that cannot exist.
 *
 * This exists for the STEP 05 T01 bus scan, which needs to touch 112
 * addresses. Doing that with nest_i2c_read_reg() would add and remove a device
 * around every transfer at the bus timeout, turning a two-second scan into
 * minutes. This call adds nothing to the bus, so it stays cheap.
 *
 * `timeout_ms` bounds a wedged bus. A NACK returns long before it; the
 * timeout is what a stuck SDA costs. Pass the bus's own budget for a
 * one-off check, something short for a scan.
 */
esp_err_t nest_i2c_probe(nest_i2c_bus_t bus, uint8_t addr_7bit, int timeout_ms);

#ifdef __cplusplus
}
#endif
