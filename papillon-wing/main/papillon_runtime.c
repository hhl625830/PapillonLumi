#include "papillon_runtime.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static StaticSemaphore_t s_mutex_storage;
static SemaphoreHandle_t s_mutex;

static papillon_runtime_snapshot_t s_state = {
    .mode = PAPILLON_BLE_MODE_DEFAULT,
    .color = { .r = 255, .g = 255, .b = 255 },
    .brightness = 255,
    .wifi_status = 0,
    .ota_in_progress = false,
};
static uint32_t s_idle_elapsed_ms;

static void lock(void)
{
    (void)xSemaphoreTake(s_mutex, portMAX_DELAY);
}

static void unlock(void)
{
    (void)xSemaphoreGive(s_mutex);
}

void papillon_runtime_init(void)
{
    if (s_mutex != NULL) {
        return;
    }
    s_mutex = xSemaphoreCreateMutexStatic(&s_mutex_storage);
    configASSERT(s_mutex != NULL);
}

papillon_runtime_snapshot_t papillon_runtime_snapshot(void)
{
    papillon_runtime_snapshot_t snapshot;
    lock();
    snapshot = s_state;
    unlock();
    return snapshot;
}

papillon_ble_mode_t papillon_runtime_get_mode(void)
{
    lock();
    papillon_ble_mode_t value = s_state.mode;
    unlock();
    return value;
}

rgb_t papillon_runtime_get_color(void)
{
    lock();
    rgb_t value = s_state.color;
    unlock();
    return value;
}

uint8_t papillon_runtime_get_brightness(void)
{
    lock();
    uint8_t value = s_state.brightness;
    unlock();
    return value;
}

uint8_t papillon_runtime_get_wifi_status(void)
{
    lock();
    uint8_t value = s_state.wifi_status;
    unlock();
    return value;
}

bool papillon_runtime_is_ota_in_progress(void)
{
    lock();
    bool value = s_state.ota_in_progress;
    unlock();
    return value;
}

void papillon_runtime_set_mode(papillon_ble_mode_t mode)
{
    lock();
    s_state.mode = mode;
    unlock();
}

void papillon_runtime_set_color(rgb_t color)
{
    lock();
    s_state.color = color;
    unlock();
}

void papillon_runtime_set_brightness(uint8_t brightness)
{
    lock();
    s_state.brightness = brightness;
    unlock();
}

void papillon_runtime_set_wifi_status_bits(uint8_t bits)
{
    lock();
    s_state.wifi_status |= bits;
    unlock();
}

void papillon_runtime_clear_wifi_status_bits(uint8_t bits)
{
    lock();
    s_state.wifi_status &= (uint8_t)~bits;
    unlock();
}

bool papillon_runtime_try_begin_ota(void)
{
    lock();
    if (s_state.ota_in_progress) {
        unlock();
        return false;
    }
    s_state.ota_in_progress = true;
    unlock();
    return true;
}

void papillon_runtime_end_ota(void)
{
    lock();
    s_state.ota_in_progress = false;
    unlock();
}

void papillon_runtime_reset_idle(void)
{
    lock();
    s_idle_elapsed_ms = 0;
    unlock();
}

bool papillon_runtime_idle_tick(uint32_t elapsed_ms, uint32_t timeout_ms, bool ble_connected)
{
    lock();

    if (ble_connected || s_state.mode == PAPILLON_BLE_MODE_DEFAULT ||
        s_state.mode == PAPILLON_BLE_MODE_SUNRISE || s_state.mode == PAPILLON_BLE_MODE_SUNSET) {
        s_idle_elapsed_ms = 0;
        unlock();
        return false;
    }

    if (s_idle_elapsed_ms < timeout_ms) {
        uint32_t remaining = timeout_ms - s_idle_elapsed_ms;
        s_idle_elapsed_ms += elapsed_ms < remaining ? elapsed_ms : remaining;
    }
    bool expired = s_idle_elapsed_ms >= timeout_ms;
    if (expired) {
        s_idle_elapsed_ms = 0;
    }
    unlock();
    return expired;
}
