/* Host unit test for T5 response weights in the real nest_effect translation
 * unit. ESP-IDF services are replaced by the narrow stubs in host_stubs.
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I scripts/host_stubs -I main \
 *      scripts/test_nest_effect_weight.c main/nest_effect.c -o /tmp/t_weight
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "nest_effect.h"
#include "nest_radio.h"
#include "nest_season.h"

static int s_failures;
static int s_checks;
static int s_effect_send_count;
static nest_butterfly_effect_t s_last_effect;
static butterfly_group_mode_t s_last_mode;

#define CHECK(condition, ...)                 \
    do {                                      \
        ++s_checks;                           \
        if (!(condition)) {                   \
            ++s_failures;                     \
            printf("  FAIL: ");               \
            printf(__VA_ARGS__);              \
            printf("\n");                     \
        }                                     \
    } while (0)

int64_t esp_timer_get_time(void)
{
    return 1000000000;
}

bool nest_radio_broadcast_ready(void)
{
    return true;
}

bool nest_radio_current_ready(void)
{
    return true;
}

esp_err_t nest_radio_request_current_status(void)
{
    return ESP_OK;
}

esp_err_t nest_radio_send_current_simple(nest_papillon_command_id_t id)
{
    (void)id;
    return ESP_OK;
}

esp_err_t nest_radio_send_current_brightness(uint8_t brightness)
{
    (void)brightness;
    return ESP_OK;
}

esp_err_t nest_radio_send_current_color(uint8_t r, uint8_t g, uint8_t b)
{
    (void)r;
    (void)g;
    (void)b;
    return ESP_OK;
}

esp_err_t nest_radio_broadcast_simple(nest_papillon_command_id_t id)
{
    (void)id;
    return ESP_OK;
}

esp_err_t nest_radio_broadcast_music_energy(uint8_t energy)
{
    (void)energy;
    return ESP_OK;
}

esp_err_t nest_radio_send_effect(const nest_butterfly_effect_t *effect,
                                 butterfly_group_mode_t mode)
{
    if (effect == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    s_last_effect = *effect;
    s_last_mode = mode;
    ++s_effect_send_count;
    return ESP_OK;
}

void nest_season_field_rgb(uint8_t warmth, uint8_t clarity, uint8_t moisture,
                           uint8_t *r, uint8_t *g, uint8_t *b)
{
    *r = warmth;
    *g = clarity;
    *b = moisture;
}

static uint32_t configured_weight_sum(void)
{
    uint32_t sum = 0;
    for (int source = BUTTERFLY_RESPONSE_SOURCE_TIME;
         source <= BUTTERFLY_RESPONSE_SOURCE_RHYTHM; ++source) {
        sum += nest_effect_get_response_weight(
            (butterfly_response_source_t)source);
    }
    return sum;
}

static void set_all_weights(uint16_t permille)
{
    for (int source = BUTTERFLY_RESPONSE_SOURCE_TIME;
         source <= BUTTERFLY_RESPONSE_SOURCE_RHYTHM; ++source) {
        nest_effect_set_response_weight((butterfly_response_source_t)source,
                                        permille);
    }
}

static void test_sum_never_exceeds_full_scale(void)
{
    printf("test_sum_never_exceeds_full_scale\n");
    CHECK(configured_weight_sum() == 0U, "initial configured sum is not zero");

    nest_effect_set_response_weight(BUTTERFLY_RESPONSE_SOURCE_TIME, 1000U);
    CHECK(nest_effect_get_response_weight(BUTTERFLY_RESPONSE_SOURCE_TIME) ==
              1000U,
          "TIME did not accept full scale");
    CHECK(configured_weight_sum() <= 1000U, "sum exceeded 1000 after TIME");

    nest_effect_set_response_weight(BUTTERFLY_RESPONSE_SOURCE_COSMOS, 500U);
    CHECK(nest_effect_get_response_weight(BUTTERFLY_RESPONSE_SOURCE_COSMOS) ==
              0U,
          "COSMOS was not clamped against a full TIME weight");
    CHECK(configured_weight_sum() <= 1000U, "sum exceeded 1000 after clamp");

    nest_effect_set_response_weight(BUTTERFLY_RESPONSE_SOURCE_TIME, 400U);
    nest_effect_set_response_weight(BUTTERFLY_RESPONSE_SOURCE_COSMOS, 500U);
    nest_effect_set_response_weight(BUTTERFLY_RESPONSE_SOURCE_NATURE, 600U);
    CHECK(nest_effect_get_response_weight(BUTTERFLY_RESPONSE_SOURCE_NATURE) ==
              100U,
          "NATURE clamp is %u, want 100",
          nest_effect_get_response_weight(BUTTERFLY_RESPONSE_SOURCE_NATURE));
    CHECK(configured_weight_sum() == 1000U, "configured sum is %u, want 1000",
          (unsigned)configured_weight_sum());

    const uint32_t before = configured_weight_sum();
    nest_effect_set_response_weight((butterfly_response_source_t)99, 1000U);
    CHECK(configured_weight_sum() == before,
          "invalid source changed the weight sum");
    CHECK(nest_effect_get_response_weight((butterfly_response_source_t)99) ==
              0U,
          "invalid source returned a nonzero weight");
}

static void test_weight_scales_only_supported_energy(void)
{
    printf("test_weight_scales_only_supported_energy\n");
    set_all_weights(0U);
    nest_effect_set_response_weight(BUTTERFLY_RESPONSE_SOURCE_RHYTHM, 500U);
    CHECK(configured_weight_sum() == 500U, "RHYTHM setup sum is %u",
          (unsigned)configured_weight_sum());

    butterfly_response_t response;
    butterfly_response_init(&response, BUTTERFLY_RESPONSE_SOURCE_RHYTHM);
    response.group_mode = BUTTERFLY_GROUP_MODE_DUET;
    response.duration_ms = 80U;
    response.activity = 201U;
    response.breath_period_ms = 4321U;
    response.group_sync = 255U;

    /* A cold RHYTHM response emits TWO effects, not one: MUSIC_MODE is
     * announced once per entry (nest_effect: "announced once per entry and
     * whenever group transport changes"), then the energy frame rides on the
     * transport that announcement selected. The assertions below are about
     * the energy frame, which is always the LAST effect sent.
     *
     * Updated 2026-10-14: the mode announcement was added to nest_effect.c
     * after this suite was written and the count was never revisited, so the
     * suite had been red since. */
    s_effect_send_count = 0;
    CHECK(nest_effect_apply_response(&response) == ESP_OK,
          "weighted RHYTHM response failed");
    CHECK(s_effect_send_count == 2,
          "cold RHYTHM emitted %d effects, want 2 (music mode + energy)",
          s_effect_send_count);
    CHECK(s_last_effect.command_id == NEST_PAPILLON_CMD_MUSIC_ENERGY,
          "RHYTHM emitted command 0x%02x", (unsigned)s_last_effect.command_id);
    CHECK(s_last_effect.payload_len == 1U,
          "RHYTHM payload length is %zu, want 1", s_last_effect.payload_len);
    CHECK(s_last_effect.payload[0] == 101U,
          "201 at 500 permille became %u, want 101", s_last_effect.payload[0]);
    CHECK(s_last_mode == BUTTERFLY_GROUP_MODE_DUET,
          "RHYTHM lost DUET routing");

    nest_effect_set_response_weight(BUTTERFLY_RESPONSE_SOURCE_RHYTHM, 0U);
    CHECK(nest_effect_apply_response(&response) == ESP_OK,
          "zero-weight RHYTHM response did not resolve cleanly");
    CHECK(s_effect_send_count == 2,
          "zero-weight RHYTHM emitted an extra effect");

    butterfly_response_init(&response, BUTTERFLY_RESPONSE_SOURCE_TIME);
    response.duration_ms = 1U;
    CHECK(nest_effect_apply_response(&response) == ESP_ERR_NOT_SUPPORTED,
          "TIME placeholder did not return ESP_ERR_NOT_SUPPORTED");
    butterfly_response_init(&response, BUTTERFLY_RESPONSE_SOURCE_COSMOS);
    response.duration_ms = 1U;
    CHECK(nest_effect_apply_response(&response) == ESP_ERR_NOT_SUPPORTED,
          "COSMOS placeholder did not return ESP_ERR_NOT_SUPPORTED");
}

int main(void)
{
    printf("nest_effect weight host test (manual T5)\n\n");
    test_sum_never_exceeds_full_scale();
    test_weight_scales_only_supported_energy();

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return EXIT_SUCCESS;
    }
    printf("FAIL\n");
    return EXIT_FAILURE;
}
