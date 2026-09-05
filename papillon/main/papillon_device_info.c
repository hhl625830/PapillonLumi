/* Papillon device info implementation. */

#include "papillon_device_info.h"

#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

void papillon_device_info_snapshot(papillon_device_info_t *info)
{
    if (!info) {
        return;
    }

    info->version_major = CONFIG_PAPILLON_FIRMWARE_VERSION_MAJOR;
    info->version_minor = CONFIG_PAPILLON_FIRMWARE_VERSION_MINOR;
    info->version_patch = CONFIG_PAPILLON_FIRMWARE_VERSION_PATCH;
    info->hardware_model = CONFIG_PAPILLON_HARDWARE_MODEL;
    info->boot_reason = (uint8_t)esp_reset_reason();
    info->uptime_seconds = (uint32_t)(esp_timer_get_time() / 1000000LL);
}