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
static bool s_idle_dim;
static uint8_t s_idle_saved_brightness;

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
    /* 任何命令到达都退出空闲暗态，并还原回退前保存的亮度，避免"待机压暗"
     * 把用户上次设置的亮度吃掉。未处于暗态时本调用为无操作。 */
    if (s_idle_dim) {
        s_state.brightness = s_idle_saved_brightness;
        s_idle_dim = false;
    }
    unlock();
}

bool papillon_runtime_idle_tick(uint32_t elapsed_ms, uint32_t timeout_ms)
{
    lock();

    /* 日出/日落是用户主动触发的定时效果，空闲回退不得打断它——否则闹钟
     * 式的日出会被"没人动它"的待机逻辑提前掐掉。星栖（DEFAULT）不再豁免：
     * 用户只是看着不动手、或设备开机后一直没人碰，都应在超时后进入暗待机。 */
    papillon_ble_mode_t mode = s_state.mode;
    if (mode == PAPILLON_BLE_MODE_SUNRISE || mode == PAPILLON_BLE_MODE_SUNSET) {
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

void papillon_runtime_set_idle_dim(bool on, uint8_t idle_brightness)
{
    lock();
    if (on) {
        /* 仅在首次进入时保存亮度；已在暗态时重复进入（每轮 idle 到期）不覆盖
         * 保存值，确保还原回的是用户进入待机前的真实亮度。 */
        if (!s_idle_dim) {
            s_idle_saved_brightness = s_state.brightness;
        }
        s_state.brightness = idle_brightness;
        s_idle_dim = true;
    }
    unlock();
}

bool papillon_runtime_is_idle_dim(void)
{
    lock();
    bool value = s_idle_dim;
    unlock();
    return value;
}
