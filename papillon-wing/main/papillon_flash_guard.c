#include "papillon_flash_guard.h"

#include "freertos/semphr.h"

static StaticSemaphore_t s_flash_mutex_storage;
static SemaphoreHandle_t s_flash_mutex;

esp_err_t papillon_flash_guard_init(void)
{
    if (s_flash_mutex != NULL) {
        return ESP_OK;
    }

    s_flash_mutex = xSemaphoreCreateMutexStatic(&s_flash_mutex_storage);
    return s_flash_mutex != NULL ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t papillon_flash_guard_acquire(TickType_t ticks_to_wait)
{
    if (s_flash_mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    return xSemaphoreTake(s_flash_mutex, ticks_to_wait) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

void papillon_flash_guard_release(void)
{
    if (s_flash_mutex != NULL) {
        (void)xSemaphoreGive(s_flash_mutex);
    }
}
