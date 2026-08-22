idf_component_register(
    SRCS
        "app_main.c"
        "blue_leds.c"
        "butterfly_leds.c"
        "hdc1080.c"
        "led_strip_encoder.c"
        "papillon_ble.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        esp_driver_gpio
        esp_driver_i2c
        esp_driver_rmt
        esp_timer
        bt
        nvs_flash
)
