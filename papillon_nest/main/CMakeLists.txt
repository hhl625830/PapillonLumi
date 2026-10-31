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
        "nest_pair.c"
        "nest_rhythm_layout.c"
        # T29-03. L1 pure algorithm: the colour butterfly's six flight states
        # and four trajectories (Flight Language V1.0). C standard library only,
        # so it compiles under the target toolchain and on the host with the
        # same translation unit. Host test: scripts/test_nest_rhythm_flight.c
        "nest_rhythm_flight.c"
        # T29-01. L2 phase arbiter: AUDIO_STATE 5 + RHYTHM_STATE 7 + emotion 5
        # + the audio_mapper and AGC merged in, plus the orthogonal MIC_HEALTH
        # bit. Pure C over nest_beat types, so the same TU is host-tested.
        # Host test: scripts/test_nest_rhythm_phase.c
        "nest_rhythm_phase.c"
        # T29-04. L1 pure algorithm: the white butterflies' five galaxy states,
        # Form A/B/C, the natural phase offset and the count thinning. Asks
        # nest_rhythm_layout for geometry and owns nothing geometric itself.
        # Host test: scripts/test_nest_rhythm_orbit.c
        "nest_rhythm_orbit.c"
        # STEP 07 T02 (Batch 0, no hardware gate): the global interaction layer.
        # Unlike nest_beat/nest_beat_synth these are NOT inert - app_main.c calls
        # nest_gesture_feed() for every touch event and reads
        # nest_transition_input_locked(), so leaving them out breaks the link,
        # not just the feature. They are the N1-N5 gesture arbitration (V-10..14),
        # the T2-T6 page transition clock (V-15..18), the S1-S6 saver (V-19..22)
        # and the E1-E6 silent boot self-test (V-23). All four are pure C or
        # depend only on modules already required below, so nothing new is added
        # to PRIV_REQUIRES. Host tests: scripts/test_nest_{gesture,transition,
        # saver,selftest}.c
        # T07 (Batch 0, no hardware gate): radio coexistence policy. NOT inert
        # either - app_main.c calls nest_radio_coex_init() at boot and
        # nest_radio_coex_tick() every loop iteration, and it is the single
        # place a Wi-Fi icon tap is decided, so leaving this out breaks the
        # link (unresolved symbols), not just the feature. Pure C over
        # nest_wifi / nest_time, both already required below, so nothing new
        # goes into PRIV_REQUIRES. Host test: scripts/test_nest_radio_coex.c
        "nest_radio_coex.c"
        "nest_gesture.c"
        "nest_transition.c"
        "nest_saver.c"
        "nest_selftest.c"
        "nest_page_manager.c"
        "nest_music_profile.c"
        "nest_papillon_protocol.c"
        "nest_player.c"
        # T49. L2 playback-chain audio effects wrapper over espressif/
        # esp_audio_effects. Fade-in/out only in this revision; EQ/ALC stay
        # bypassed. In-place over the existing PCM buffer, no extra buffer.
        "nest_playback_fx.c"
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
        # M2 OTA (L0): sole owner of esp_ota_*. Pure C over esp_ota / mbedtls /
        # NVS, no LVGL / nest_ui / nest_world (R2/R6). Host-tested framing is in
        # nest_ota_framing.h; the embedded ECDSA pubkey is nest_ota_pubkey.h.
        "nest_ota.c"
        # M3 OTA data plane (L0): Wi-Fi/HTTPS pull. Owns esp_https_ota /
        # esp_http_client. Blocks for the whole download, so it only ever runs on
        # its own task (spawned from nest_wifi_prov_poll on the app task).
        "nest_ota_http.c"
        # OTA screen panel (L3). The L0 modules above are forbidden from
        # touching LVGL, so the panel reads their published facts (phase /
        # error / target version) instead of being called by them. Driven from
        # the app loop: nest_ota_ui_tick() and nest_ota_tick() together, in that
        # order, right after nest_wifi_prov_poll().
        "nest_ota_ui.c"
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
        # T10 batch 2. ICS-43434 capture on I2S1 RX (L0 HAL). Reads 16-bit /
        # mclk 256 - see nest_mic.h for why 24-bit is unusable here. Nothing
        # calls it yet: the L2 owner (nest_audio_source, MIC branch) is what
        # will start it and register the sink that pumps PCM into nest_beat.
        # Unreferenced until then, so it costs no flash.
        "nest_mic.c"
        # IMU · L0 HAL (QMI8658 @0x6B on I2C MAIN) + L2 posture state machine.
        # 前者受 H2 门禁：寄存器值取自厂商参考（两份交叉核对一致），量程由
        # nest_imu_probe 上板标定，不写死。后者 nest_motion.c 是纯 C 无 SDK
        # 依赖，宿主测试 scripts/test_nest_motion.c 跑的是同一个 TU。
        "nest_imu_qmi8658.c"
        "nest_motion.c"
        # 一次性 IMU 硬件探针（诊断）。CONFIG_PAPILLON_NEST_IMU_PROBE=n 时
        # 整个 TU 编译为空，删这一行也是等效且安全的（同 nest_mic_probe）。
        "nest_imu_probe.c"
        # H7 板级内存测量探针（诊断，2026-10-17 QA 新增）。量化
        # esp_wifi_disconnect() / esp_wifi_stop() 的内部 DRAM 回收，这两个数
        # 目前只有推断值（T03A §6.2 标【待实测】）。
        # CONFIG_PAPILLON_NEST_RADIO_COEX_TEST=n（默认）时整个 TU 编译为空，
        # 删这一行也是等效且安全的（同 nest_mic_probe / nest_imu_probe）。
        # 注意：本探针没有开机调用点，见 nest_h7_probe.h 头注释。
        "nest_h7_probe.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        app_update
        bt
        driver
        esp_app_format
        esp_driver_gpio
        mbedtls
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_ledc
        esp_driver_sdmmc
        esp_driver_spi
        # M3: esp_https_ota pulls the image over TLS and esp_http_client fetches
        # the ~300 B manifest. Both are L0-internal (only nest_ota_http.c uses
        # them); the CA bundle comes from mbedtls, already required above.
        esp_http_client
        esp_https_ota
        esp_lcd
        esp_netif
        esp_timer
        esp_wifi
        fatfs
        heap
        libhelix_mp3
        # T49: playback effects (managed component, pulls gmf_fft transitively).
        espressif__esp_audio_effects
        lvgl
        lwip
        nvs_flash
        sdmmc
)
