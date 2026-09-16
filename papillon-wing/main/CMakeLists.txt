idf_component_register(
    SRCS
        "app_main.c"
        "blue_leds.c"
        "butterfly_leds.c"
        "hdc1080.c"

        "led_strip_encoder.c"
        "papillon_battery.c"
        "papillon_ble.c"
        "papillon_daynight.c"
        "papillon_device_info.c"

        "papillon_effects.c"
        "papillon_flash_guard.c"
        "papillon_events.c"
        "papillon_ota.c"
        "papillon_pm.c"
        "papillon_persistence.c"
        "papillon_runtime.c"
        "papillon_sensor.c"
        "papillon_sun_schedule.c"
        "papillon_state.c"
        "papillon_wifi.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        app_update
        esp_adc
        esp_driver_gpio
        esp_driver_i2c
        esp_driver_rmt
        esp_http_client
        esp_https_ota
        esp_pm
        esp_timer
        esp_netif
        esp_wifi
        esp_event
        bt
        mbedtls
        nvs_flash
)

# Selected through menuconfig -> Papillon Configuration -> OTA transport
# security. The PEM has to exist at build time; it is referenced from
# papillon_ota.c as _binary_ca_cert_pem_start / _binary_ca_cert_pem_end.
if(CONFIG_PAPILLON_OTA_TLS_EMBEDDED_CA)
    target_add_binary_data(${COMPONENT_TARGET} "certs/ca_cert.pem" TEXT)
endif()
