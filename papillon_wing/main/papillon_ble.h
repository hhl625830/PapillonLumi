#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PAPILLON_BLE_DEVICE_NAME "PAPILLON"
/* Status protocol version. The mini program gates features on this byte, so
 * bumping it is a protocol change, not a cosmetic one:
 *   v3 - env_alert_flags (byte 14) added
 *   v4 - flags BIT7 = NIGHT_ASLEEP (day/night schedule), and 0x23 accepts
 *        00:00/00:00 as "sun times omitted, clock sync only". The phone must
 *        NOT send that frame to v3 or older: those firmwares read it as a real
 *        midnight/midnight schedule and fire a spurious SUNRISE at 00:00.
 */
#define PAPILLON_BLE_STATUS_VERSION 4
/* Status packet layout (20 bytes):
 *   [0]     status protocol version
 *   [1]     mode
 *   [2]     brightness
 *   [3]     current_led_a
 *   [4]     current_led_b
 *   [5..6]  temperature_c_x100    int16 LE
 *   [7..8]  humidity_percent_x100 uint16 LE
 *   [9]     flags
 *   [10..11] temperature_offset_x100 int16 LE
 *   [12..13] humidity_offset_x100    int16 LE
 *   [14]    env_alert_flags
 *   [15]    wifi_status  (bitfield, see PAPILLON_BLE_WIFI_STATUS_*)  <-- added
 *   [16]    fw_major     (firmware semver, for OTA display)          <-- added
 *   [17]    fw_minor
 *   [18]    fw_patch
 *   [19]    battery_percent (0xFF = unknown / not measured)          <-- added
 * Older firmware that only sends 15 bytes is still parsed correctly — the
 * mini program gates the new fields on packet length, so adding byte 19
 * needs no change on the phone side. 20 bytes still fits the default
 * 23-byte MTU (20-byte ATT payload). */
#define PAPILLON_BLE_STATUS_PACKET_LEN 20
#define PAPILLON_BLE_BATTERY_UNKNOWN 0xff

/* Wi-Fi configuration feedback bits reported in status packet [15].
 * The mini program shows these so the user knows whether the butterfly's
 * network was configured successfully without having to watch the serial log. */
#define PAPILLON_BLE_WIFI_STATUS_CRED_RECEIVED 0x01  /* BLE credential blob fully received */
#define PAPILLON_BLE_WIFI_STATUS_CONNECTED     0x02  /* device got IP from the AP (during OTA) */
#define PAPILLON_BLE_WIFI_STATUS_CRED_SAVED    0x04  /* credentials persisted to NVS */
#define PAPILLON_BLE_WIFI_STATUS_ERROR         0x08  /* last Wi-Fi attempt failed (bad creds / wrong password) */

/* Read-only firmware version for OTA decisions. Layout (12 bytes):
 *   [0..3]  version_code  uint32 LE  (RELEASE number, PAPILLON_FW_VERSION_CODE)
 *   [4]     major         uint8
 *   [5]     minor         uint8
 *   [6]     patch         uint8
 *   [7..8]  build         uint16 LE  (per-build counter, diagnostic only)
 *   [9..11] reserved
 *
 * version_code and build are deliberately different counters. version_code
 * advances only on `build_v6_0_2.sh --release` — it is the single input to the
 * mini program's "is there a newer firmware" test and must not be spent by
 * verification builds. build increments on every build and identifies one
 * exact artifact; the mini program shows it but never compares it.
 * The mini program compares version_code against the OTA-server manifest. */
#define PAPILLON_BLE_FW_VERSION_PACKET_LEN 12

typedef enum {
    PAPILLON_BLE_MODE_OFF = 0,
    PAPILLON_BLE_MODE_FULL = 1,
    PAPILLON_BLE_MODE_SCAN = 2,
    PAPILLON_BLE_MODE_RAINBOW = 3,
    PAPILLON_BLE_MODE_DEMO = 4,
    PAPILLON_BLE_MODE_DEFAULT = 5,
    PAPILLON_BLE_MODE_PLANET_MERCURY = 6,
    PAPILLON_BLE_MODE_PLANET_VENUS = 7,
    PAPILLON_BLE_MODE_PLANET_EARTH = 8,
    PAPILLON_BLE_MODE_PLANET_MARS = 9,
    PAPILLON_BLE_MODE_PLANET_JUPITER = 10,
    PAPILLON_BLE_MODE_PLANET_SATURN = 11,
    PAPILLON_BLE_MODE_PLANET_URANUS = 12,
    PAPILLON_BLE_MODE_PLANET_NEPTUNE = 13,
    PAPILLON_BLE_MODE_PLANET_PLUTO = 14,
    PAPILLON_BLE_MODE_COMPLEMENTARY = 15,
    PAPILLON_BLE_MODE_SUNRISE = 16,
    PAPILLON_BLE_MODE_SUNSET = 17,
    PAPILLON_BLE_MODE_MUSIC = 18,
    PAPILLON_BLE_MODE_WAVE = 19,
    PAPILLON_BLE_MODE_JELLYFISH = 20,
    PAPILLON_BLE_MODE_AURORA = 21,
    PAPILLON_BLE_MODE_METEOR = 22,
} papillon_ble_mode_t;

typedef enum {
    PAPILLON_BLE_CMD_OFF = 0x01,
    PAPILLON_BLE_CMD_FULL_WHITE = 0x02,
    PAPILLON_BLE_CMD_SCAN = 0x03,
    PAPILLON_BLE_CMD_RAINBOW = 0x04,
    PAPILLON_BLE_CMD_SET_COLOR = 0x05,
    PAPILLON_BLE_CMD_SET_BRIGHTNESS = 0x06,
    PAPILLON_BLE_CMD_REQUEST_STATUS = 0x07,
    PAPILLON_BLE_CMD_DEMO = 0x08,
    PAPILLON_BLE_CMD_DEFAULT = 0x09,
    PAPILLON_BLE_CMD_SET_TEMPERATURE_OFFSET = 0x0a,
    PAPILLON_BLE_CMD_SET_HUMIDITY_OFFSET = 0x0b,
    PAPILLON_BLE_CMD_SET_TEMPERATURE_COLOR_STOP = 0x0c,
    PAPILLON_BLE_CMD_SET_HUMIDITY_COLOR_STOP = 0x0d,
    PAPILLON_BLE_CMD_PLANET_MERCURY = 0x0e,
    PAPILLON_BLE_CMD_PLANET_VENUS = 0x0f,
    PAPILLON_BLE_CMD_PLANET_EARTH = 0x10,
    PAPILLON_BLE_CMD_PLANET_MARS = 0x11,
    PAPILLON_BLE_CMD_PLANET_JUPITER = 0x12,
    PAPILLON_BLE_CMD_PLANET_SATURN = 0x13,
    PAPILLON_BLE_CMD_PLANET_URANUS = 0x14,
    PAPILLON_BLE_CMD_PLANET_NEPTUNE = 0x15,
    PAPILLON_BLE_CMD_PLANET_PLUTO = 0x16,
    PAPILLON_BLE_CMD_SET_TEMP_WARN_C = 0x17,
    PAPILLON_BLE_CMD_SET_HUM_WARN_PERCENT = 0x18,
    PAPILLON_BLE_CMD_START_OTA = 0x19,
    PAPILLON_BLE_CMD_COMPLEMENTARY = 0x1a,
    PAPILLON_BLE_CMD_SUNRISE = 0x1b,
    PAPILLON_BLE_CMD_SUNSET = 0x1c,
    PAPILLON_BLE_CMD_MUSIC_MODE = 0x1d,
    PAPILLON_BLE_CMD_MUSIC_ENERGY = 0x1e,
    PAPILLON_BLE_CMD_WAVE = 0x1f,
    PAPILLON_BLE_CMD_JELLYFISH = 0x20,
    PAPILLON_BLE_CMD_AURORA = 0x21,
    PAPILLON_BLE_CMD_METEOR = 0x22,
    /* Pushed by the mini program on first connect: carries the day's sunrise/
     * sunset local times plus the current Unix epoch so the butterfly can keep
     * its own clock and trigger the effects autonomously. Frame (9 bytes):
     *   [0]=0x23 [1]=sr_h [2]=sr_m [3]=ss_h [4]=ss_m
     *   [5..6]=epoch low 16-bit LE  [7..8]=epoch high 16-bit LE */
    PAPILLON_BLE_CMD_SET_SUN_TIMES = 0x23,
} papillon_ble_command_id_t;

typedef struct {
    uint8_t id;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t brightness;
    uint8_t index;
    int16_t upper_bound_x100;
    int16_t value_x100;
    uint8_t energy; /* MUSIC_ENERGY payload: 0-255 audio energy */
} papillon_ble_command_t;

typedef struct {
    uint8_t mode;
    uint8_t brightness;
    uint8_t current_led_a;
    uint8_t current_led_b;
    int16_t temperature_c_x100;
    uint16_t humidity_percent_x100;
    uint8_t flags;
    int16_t temperature_offset_x100;
    int16_t humidity_offset_x100;
    uint8_t env_alert_flags;
    uint8_t wifi_status;     /* PAPILLON_BLE_WIFI_STATUS_* bitfield */
    uint8_t fw_major;        /* firmware semver, for OTA display */
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint8_t battery_percent; /* 0-100, or PAPILLON_BLE_BATTERY_UNKNOWN */
} papillon_ble_status_t;

/* Returns true when the command was accepted (enqueued), false when it had to
 * be dropped because the command queue is full. The BLE caller turns a false
 * into an immediate ACK_REJECTED so the phone is not left waiting on a reply
 * that would never arrive. ESP-NOW callers must ignore the result: group
 * control frames did not originate from the phone, so they must never
 * generate a BLE ACK. */
typedef bool (*papillon_ble_command_cb_t)(const papillon_ble_command_t *command, void *ctx);

/* Decode a raw command payload. Shared by the BLE write handler and the
 * ESP-NOW receiver so both transports accept the same bytes. */
bool papillon_ble_parse_command(const uint8_t *data, size_t data_len, papillon_ble_command_t *command);

typedef enum {
    PAPILLON_BLE_ACK_OK = 0x00,
    PAPILLON_BLE_ACK_LEN_ERR = 0x01,
    PAPILLON_BLE_ACK_RANGE_ERR = 0x02,
    PAPILLON_BLE_ACK_INVALID_CMD = 0x03,
    PAPILLON_BLE_ACK_REJECTED = 0x04,
    PAPILLON_BLE_ACK_NOT_READY = 0x05,
    PAPILLON_BLE_ACK_LOW_BATTERY = 0x06, /* battery too low to start an OTA */
} papillon_ble_ack_status_t;

/* ACK packet: [cmd_id][status][latency u16][optional status v1 prefix].
 * The appended 10-byte status snapshot keeps request-status usable on phone
 * stacks that subscribe successfully but do not dispatch STATUS notifications. */
#define PAPILLON_BLE_ACK_PACKET_LEN 14

esp_err_t papillon_ble_init(papillon_ble_command_cb_t command_cb, void *command_ctx);
esp_err_t papillon_ble_notify_status(const papillon_ble_status_t *status);
esp_err_t papillon_ble_notify_ack(uint8_t command_id, papillon_ble_ack_status_t status, uint16_t latency_ms);
bool papillon_ble_is_connected(void);
bool papillon_ble_is_notify_enabled(void);

/* Ask the phone for power friendly connection parameters. Called on connect:
 * a 30-50 ms interval with slave latency 4 means the radio only has to wake
 * every few hundred milliseconds while the device is idle, which is the
 * second biggest current saving after dimming the LEDs. Use
 * papillon_ble_request_fast_conn_params() for the short burst before an OTA,
 * where throughput matters more than current. Returns ESP_OK when the request
 * was handed to the controller; the phone may reject it, which is harmless. */
esp_err_t papillon_ble_request_low_power_conn_params(void);
esp_err_t papillon_ble_request_fast_conn_params(void);

/* Consume the Wi-Fi credentials assembled from WIFI_CRED writes since the
 * last call. Returns false if no complete credential blob is pending. */
bool papillon_ble_take_wifi_credentials(char *ssid, size_t ssid_cap, char *password, size_t pass_cap);

/* Called once when a complete, well-formed Wi-Fi credential blob has been
 * received over BLE, so the app can flag "credentials received" and push a
 * status notify immediately (the phone cannot otherwise tell whether the
 * chunked write succeeded). `received_ok` is false when the blob has no
 * SSID/PASSWORD separator. */
typedef void (*papillon_ble_wifi_cred_cb_t)(bool received_ok, void *ctx);
void papillon_ble_init_wifi_cred_cb(papillon_ble_wifi_cred_cb_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
