/* Papillon OTA — HTTPS firmware download + apply.
 *
 * The download is blocking and needs a large stack (TLS + HTTP buffering),
 * so callers must run papillon_ota_start() on a dedicated task (app_main.c
 * spawns a 10 KB "ota" task). On success the boot partition is switched to
 * ota_0 and the device reboots; on failure an error is returned and the
 * caller can tear the Wi-Fi connection down. */

#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* True when CONFIG_PAPILLON_OTA_URL is set to a non-empty endpoint. Kept in
 * a separate translation unit so the caller cannot fold the answer at compile
 * time (which would let the linker garbage-collect the whole OTA stack). */
bool papillon_ota_configured(void);

esp_err_t papillon_ota_start(const char *url);

#ifdef __cplusplus
}
#endif
