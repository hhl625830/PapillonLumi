idf_component_register(
    SRCS
        "app_main.c"
        "nest_audio.c"
        "nest_audio_source.c"
        "nest_i2c.c"
        "nest_ble_central.c"
        "nest_device_store.c"
        "nest_effect.c"
        "nest_radio.c"
        "nest_page_manager.c"
        "nest_music_profile.c"
        "nest_papillon_protocol.c"
        "nest_player.c"
        "nest_rtc.c"
        "nest_sd.c"
        "nest_time.c"
        "lcd_driver/esp_lcd_st77916/esp_lcd_st77916.c"
        "nest_lcd.c"
        "nest_music.c"
        "nest_touch.c"
        "nest_ui.c"
        "nest_wifi.c"
        "nest_wifi_prov.c"
        "nest_wifi_ui.c"
        "nest_season.c"
        "nest_lunar.c"
        "nest_world_nature.c"
        "nest_world_rhythm.c"
        "nest_espnow.c"
        "nest_font_16_loader.c"
        "nest_font_32_loader.c"
        # T10 batch 1. Pure algorithm (no ESP-IDF / LVGL / HAL headers), so it
        # builds here to prove it compiles under the target toolchain and not
        # only on the host. Nothing calls it yet and that is deliberate: H1 is
        # still open, so there is no PCM to feed it. Unreferenced functions are
        # dropped by the linker, so this costs no flash until batch 2 wires the
        # I2S RX callback in. Host test: scripts/test_nest_beat.c
        "nest_beat.c"
        # STEP 05 T03. Synthetic PCM injection source. Same deal as nest_beat:
        # pure C, no ESP-IDF, so it compiles here to prove the target toolchain
        # accepts it and not only the host. Nothing calls it yet - T03's
        # nest_beat_capture is what will - but unlike nest_beat this one is not
        # waiting on H1: PRD SS7.6 names it a first-class citizen, the channel
        # through which A3-2 / A3-3 are still verified when the microphone is
        # absent. Dropped by the linker until then, so it costs no flash.
        # Host test: scripts/test_nest_beat_synth.c
        "nest_beat_synth.c"
        # STEP 05 T01. One-shot hardware probe: I2C scan -> ES7210 registers
        # (read-only) -> MIC_SD level -> I2S RX -> nest_beat, ending in one
        # GO / NO-GO line on the serial log. Diagnostic only, no product
        # behaviour. The two Kconfig options matter here:
        #   CONFIG_PAPILLON_NEST_MIC_PROBE=n makes this file an empty
        # translation unit (the whole body is behind that #if, including the
        #   run() definition), and app_main.c's call site is behind the same
        #   condition - so disabling it needs no edit and no deletion.
        #   If you ever want it gone from the build entirely, deleting this
        #   line is equivalent and safe.
        "nest_mic_probe.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        bt
        driver
        esp_driver_gpio
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_ledc
        esp_driver_sdmmc
        esp_driver_spi
        esp_lcd
        esp_netif
        esp_timer
        esp_wifi
        fatfs
        heap
        libhelix_mp3
        lvgl
        lwip
        nvs_flash
        sdmmc
)
