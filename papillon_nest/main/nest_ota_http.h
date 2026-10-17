#pragma once

/* L0 Wi-Fi-URL OTA data plane (M3).
 *
 * Control plane stays on BLE: the phone reads 0x16 FIRMWARE_INFO to decide
 * whether to upgrade, then writes 0x15 FIRMWARE_CTRL with 0x04 START_WIFI_PULL
 * to ask for it. The image itself (2.98 MB, 12,530 BLE packets at 238 B each,
 * i.e. 16.2 KB/s to fit the 180 s provisioning window against 3-10 KB/s of
 * measured mini-program throughput) is fetched over HTTPS instead. See
 * docs/PLAN/OTA_固件空中升级_技术开发方案_2026-10-17.md, sections
 * "D1 决策记录" and "M3 技术方案".
 *
 * Layering (R2/R4/R6): pure C over ESP-IDF (esp_https_ota / esp_http_client /
 * mbedtls). No LVGL, no nest_ui_*, no nest_world_*. Together with nest_ota.c
 * this is the only place esp_ota_* is called. nest_ota_http_start() blocks for
 * the whole download, so it must NEVER run on the NimBLE host task or on the
 * LVGL task - the caller owns the worker task (nest_wifi_prov_poll() spawns it
 * from the app task). */

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* True when a manifest URL was compiled in, i.e.
 * CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL is non-empty. False means the Wi-Fi
 * data path is switched off in this build; the caller must report that instead
 * of attempting a download that cannot know where to go. */
bool nest_ota_http_configured(void);

/* Full M3-4 flow, synchronously:
 *
 *   fetch manifest -> semver check -> ECDSA verify (over the manifest digest)
 *   -> esp_https_ota() streaming with a rolling SHA-256 -> compare the digest
 *   against the one the signature vouched for -> restart
 *
 * Returns only on failure; every success path ends in esp_restart() and does
 * not return. On failure the boot partition is left (or put back) pointing at
 * the running image, so the device boots the old firmware - see the revert in
 * nest_ota_http.c for why esp_https_ota() returning OK is not enough. */
esp_err_t nest_ota_http_start(void);

#ifdef __cplusplus
}
#endif
