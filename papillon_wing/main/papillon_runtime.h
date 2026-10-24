/* Papillon runtime state domain.
 *
 * Owns mutable application state shared by the command, renderer, BLE status,
 * Wi-Fi/OTA and idle paths. Callers use snapshots or typed setters instead of
 * reaching across modules with extern state variables.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "butterfly_leds.h"
#include "papillon_ble.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    papillon_ble_mode_t mode;
    rgb_t color;
    uint8_t brightness;
    uint8_t wifi_status;
    bool ota_in_progress;
} papillon_runtime_snapshot_t;

void papillon_runtime_init(void);
papillon_runtime_snapshot_t papillon_runtime_snapshot(void);

papillon_ble_mode_t papillon_runtime_get_mode(void);
rgb_t papillon_runtime_get_color(void);
uint8_t papillon_runtime_get_brightness(void);
uint8_t papillon_runtime_get_wifi_status(void);
bool papillon_runtime_is_ota_in_progress(void);

void papillon_runtime_set_mode(papillon_ble_mode_t mode);
void papillon_runtime_set_color(rgb_t color);
void papillon_runtime_set_brightness(uint8_t brightness);
void papillon_runtime_set_wifi_status_bits(uint8_t bits);
void papillon_runtime_clear_wifi_status_bits(uint8_t bits);
bool papillon_runtime_try_begin_ota(void);
void papillon_runtime_end_ota(void);

/* 空闲回退：累计未收到任何命令（BLE/ESP-NOW）超过 timeout_ms 后，由调用方把
 * 设备切回待机态（星栖 + 暗亮度）。日出/日落是用户主动触发的定时效果，内部
 * 已豁免，不会被空闲回退打断。计时器归本模块所有，idle 策略不泄漏到 app_main。 */
bool papillon_runtime_idle_tick(uint32_t elapsed_ms, uint32_t timeout_ms);
void papillon_runtime_reset_idle(void);
/* 进入/退出空闲暗态。进入时保存当前亮度，退出（reset_idle 一律调用）时还原，
 * 保证空闲回退对用户是非破坏性的——用户一碰设备即瞬间回到上次亮度，不丢设置。 */
void papillon_runtime_set_idle_dim(bool on, uint8_t idle_brightness);
bool papillon_runtime_is_idle_dim(void);

#ifdef __cplusplus
}
#endif
