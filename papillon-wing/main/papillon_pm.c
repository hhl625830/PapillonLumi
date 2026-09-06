#include "papillon_pm.h"

#include <stdio.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "sdkconfig.h"

static const char *TAG = "papillon_pm";

/* Each activity holds both an APB-frequency lock (timing) and a
 * no-light-sleep lock (continuity) for its duration. */
typedef struct {
    esp_pm_lock_handle_t apb;
    esp_pm_lock_handle_t nosleep;
} pm_lock_pair_t;

static pm_lock_pair_t s_rmt_lock;
static pm_lock_pair_t s_i2c_lock;
static pm_lock_pair_t s_flash_lock;
static pm_lock_pair_t s_ota_lock;
static bool s_pm_ready;

static void create_pair(pm_lock_pair_t *pair, const char *name)
{
    char apb_name[16];
    char sleep_name[16];

    snprintf(apb_name, sizeof(apb_name), "%.7s_apb", name);
    snprintf(sleep_name, sizeof(sleep_name), "%.7s_slp", name);

    if (esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, apb_name, &pair->apb) != ESP_OK) {
        pair->apb = NULL;
    }
    if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, sleep_name, &pair->nosleep) != ESP_OK) {
        pair->nosleep = NULL;
    }
}

static void acquire_pair(pm_lock_pair_t *pair)
{
    if (pair->apb) {
        esp_pm_lock_acquire(pair->apb);
    }
    if (pair->nosleep) {
        esp_pm_lock_acquire(pair->nosleep);
    }
}

static void release_pair(pm_lock_pair_t *pair)
{
    /* Release in reverse order so the frequency constraint is never the only
     * thing left holding the chip awake. */
    if (pair->nosleep) {
        esp_pm_lock_release(pair->nosleep);
    }
    if (pair->apb) {
        esp_pm_lock_release(pair->apb);
    }
}

esp_err_t papillon_pm_init(void)
{
#if defined(CONFIG_PM_ENABLE) && defined(CONFIG_PAPILLON_POWER_SAVE_ENABLE)
    esp_pm_config_t config = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .min_freq_mhz = CONFIG_PAPILLON_POWER_SAVE_MIN_FREQ_MHZ,
        .light_sleep_enable = false,
    };

#ifdef CONFIG_PAPILLON_POWER_SAVE_LIGHT_SLEEP
    config.light_sleep_enable = true;
#endif

    esp_err_t ret = esp_pm_configure(&config);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "esp_pm_configure failed (%s), running at fixed frequency", esp_err_to_name(ret));
        return ret;
    }

    create_pair(&s_rmt_lock, "rmt");
    create_pair(&s_i2c_lock, "i2c");
    create_pair(&s_flash_lock, "flash");
    create_pair(&s_ota_lock, "ota");
    s_pm_ready = true;

    ESP_LOGI(TAG, "power management enabled: CPU %d..%d MHz, light sleep %s", config.min_freq_mhz,
             config.max_freq_mhz, config.light_sleep_enable ? "on" : "off");
#else
    ESP_LOGI(TAG, "power management disabled by configuration");
#endif

    return ESP_OK;
}

void papillon_pm_rmt_acquire(void)
{
    if (s_pm_ready) {
        acquire_pair(&s_rmt_lock);
    }
}

void papillon_pm_rmt_release(void)
{
    if (s_pm_ready) {
        release_pair(&s_rmt_lock);
    }
}

void papillon_pm_i2c_acquire(void)
{
    if (s_pm_ready) {
        acquire_pair(&s_i2c_lock);
    }
}

void papillon_pm_i2c_release(void)
{
    if (s_pm_ready) {
        release_pair(&s_i2c_lock);
    }
}

void papillon_pm_flash_acquire(void)
{
    if (s_pm_ready) {
        acquire_pair(&s_flash_lock);
    }
}

void papillon_pm_flash_release(void)
{
    if (s_pm_ready) {
        release_pair(&s_flash_lock);
    }
}

void papillon_pm_ota_acquire(void)
{
    if (s_pm_ready) {
        acquire_pair(&s_ota_lock);
    }
}

void papillon_pm_ota_release(void)
{
    if (s_pm_ready) {
        release_pair(&s_ota_lock);
    }
}

void papillon_pm_dump_locks(void)
{
#if defined(CONFIG_PM_ENABLE)
    esp_pm_dump_locks(stdout);
#endif
}
