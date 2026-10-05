/* Papillon shared SPI-flash access guard.
 *
 * NVS and OTA both use the same SPI flash resource. ESP-IDF power-management
 * locks only constrain clock/sleep state; this mutex serializes application
 * level flash users so an OTA write cannot overlap an NVS commit.
 */
#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t papillon_flash_guard_init(void);
esp_err_t papillon_flash_guard_acquire(TickType_t ticks_to_wait);
void papillon_flash_guard_release(void);

#ifdef __cplusplus
}
#endif
