#include "nest_audio_source.h"

#include <inttypes.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nest_audio.h"
#include "nest_beat.h"
#include "nest_mic.h"

static const char *TAG = "nest_audio_src";

/*
 * Stack: this task only runs I2C register writes and ESP_LOG* with a couple of
 * %s/%d arguments - 4 KB measured comfortably above the high-water mark. Watch
 * it with uxTaskGetStackHighWaterMark() if the logging here grows.
 *
 * Priority is one above the decode task (4) for a reason: taking the path away
 * from a source means waiting for that source to be between frames, and a lower
 * priority would let a busy decoder delay the switch indefinitely via the lock.
 * Core 0 keeps it off the decode task's core.
 */
#define NEST_AUDIO_SOURCE_TASK_STACK (4 * 1024)
#define NEST_AUDIO_SOURCE_TASK_PRIO  5
#define NEST_AUDIO_SOURCE_TASK_CORE  0
#define NEST_AUDIO_SOURCE_QUEUE_LEN  4

/*
 * Bound for every lock wait in this module.
 *
 * The owner side can hold the lock for the duration of an I2S write (200 ms
 * worst case, see nest_audio_write). Anything longer than this means a task is
 * stuck rather than slow, and returning an error beats wedging the arbiter.
 */
#define NEST_AUDIO_SOURCE_LOCK_TIMEOUT_MS 500

static SemaphoreHandle_t s_lock;
static QueueHandle_t s_requests;
/* volatile: nest_audio_source_peek() reads this without the lock, so the
 * compiler must not hoist the read out of a caller's poll loop. */
static volatile nest_audio_source_t s_owner = NEST_AUDIO_SOURCE_OFF;
static bool s_stream_running;
static bool s_ready;

static bool take_lock(void)
{
    if (s_lock == NULL) {
        return false;
    }
    return xSemaphoreTake(s_lock, pdMS_TO_TICKS(NEST_AUDIO_SOURCE_LOCK_TIMEOUT_MS)) == pdTRUE;
}

static void give_lock(void)
{
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }
}

/*
 * Where the microphone meets the beat detector.
 *
 * nest_mic is L0 and must not call up into a service, and nest_beat has no
 * business knowing where its samples came from, so the two are joined here:
 * the arbiter owns capture (R4) and this sink is the seam. Runs on the capture
 * task, never under the LVGL lock (AGENTS.md R6).
 */
static void mic_sink(const int16_t *mono, size_t frames, void *ctx)
{
    (void)ctx;
    (void)nest_beat_push_pcm(mono, frames);
}

/*
 * Runs on the arbiter task only.
 *
 * Two-phase switch: drop whatever holds the path, then grant the target. The
 * OFF step is never skipped, not even when the target is the same source we are
 * leaving - "SD -> SD" is a discontinuity too (new sample rate, new codec
 * format) and going through OFF is what guarantees no stale descriptor survives.
 */
static void apply_request(nest_audio_source_t target)
{
    if (!take_lock()) {
        ESP_LOGW(TAG, "arbiter lock timed out; request for %s dropped",
                 nest_audio_source_name(target));
        return;
    }

    if (s_owner == NEST_AUDIO_SOURCE_MIC) {
        /* Capture runs the opposite direction to playback, so it is stopped by
         * nest_mic_stop() - nest_audio_stop() only knows about the TX channel. */
        nest_mic_stop();
    } else if (s_stream_running) {
        /* The current owner may still be blocked inside an i2s write; the
         * channel is disabled under it, so its next write fails and its decode
         * loop unwinds on its own. */
        (void)nest_audio_stop();
        s_stream_running = false;
    }

    if (s_owner != NEST_AUDIO_SOURCE_OFF) {
        ESP_LOGI(TAG, "%s released (%s requested)", nest_audio_source_name(s_owner),
                 nest_audio_source_name(target));
    }
    s_owner = NEST_AUDIO_SOURCE_OFF;

    /* Granting stop here: the new owner opens the stream itself at its own
     * sample rate when it has a frame to write. The arbiter deliberately does
     * not know what rates exist. */
    s_owner = target;
    if (target == NEST_AUDIO_SOURCE_MIC) {
        /* The detector has to be told the stream shape before it will accept
         * anything: nest_beat_push_pcm() drops every block while unconfigured,
         * and nothing downstream would say why the room looks dead.
         * Mono at the capture rate - the part is a single mono microphone and
         * T26 measured both slots carrying the same sample.
         *
         * configure() refuses while frames are still queued, so drain first:
         * a beat left over from the previous visit would otherwise make every
         * re-entry fail. */
        if (nest_beat_configured()) {
            nest_beat_reset();
        }
        if (!nest_beat_configure(NEST_MIC_DEFAULT_SAMPLE_RATE_HZ, 1)) {
            ESP_LOGW(TAG, "MIC granted but the beat detector refused the stream shape");
            s_owner = NEST_AUDIO_SOURCE_OFF;
        } else {
            /* Capture is opened here rather than by an owner "when it has a
             * frame": the frames arrive on the microphone's own clock, so
             * there is nothing to wait for, and R4 puts I2S ownership in this
             * module either way. */
            const esp_err_t err =
                nest_mic_start(NEST_MIC_DEFAULT_SAMPLE_RATE_HZ, mic_sink, NULL);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "MIC granted but capture would not start: %s",
                         esp_err_to_name(err));
                s_owner = NEST_AUDIO_SOURCE_OFF;
            } else {
                ESP_LOGI(TAG, "MIC granted, capture @ %u Hz",
                         (unsigned)NEST_MIC_DEFAULT_SAMPLE_RATE_HZ);
            }
        }
    } else if (target != NEST_AUDIO_SOURCE_OFF) {
        ESP_LOGI(TAG, "%s granted", nest_audio_source_name(target));
    }

    give_lock();
}

static void arbiter_task(void *arg)
{
    (void)arg;
    nest_audio_source_t request = NEST_AUDIO_SOURCE_OFF;

    while (true) {
        /* Never returns an error with portMAX_DELAY; the task exists purely to
         * service this queue. */
        if (xQueueReceive(s_requests, &request, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        apply_request(request);
    }
}

esp_err_t nest_audio_source_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    s_lock = xSemaphoreCreateMutex();
    s_requests = xQueueCreate(NEST_AUDIO_SOURCE_QUEUE_LEN, sizeof(nest_audio_source_t));
    if (s_lock == NULL || s_requests == NULL) {
        ESP_LOGE(TAG, "arbiter primitives unavailable; no source can be granted");
        return ESP_ERR_NO_MEM;
    }

    BaseType_t ok = xTaskCreatePinnedToCore(arbiter_task, "nest_audio_src",
                                            NEST_AUDIO_SOURCE_TASK_STACK, NULL,
                                            NEST_AUDIO_SOURCE_TASK_PRIO, NULL,
                                            NEST_AUDIO_SOURCE_TASK_CORE);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "arbiter task create failed; no source can be granted");
        /* Nothing will ever drain s_requests or take s_lock again, so delete
         * both rather than leaking them: s_ready stays false and every entry
         * point in this module short-circuits on it. */
        vQueueDelete(s_requests);
        s_requests = NULL;
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
        return ESP_ERR_NO_MEM;
    }

    s_owner = NEST_AUDIO_SOURCE_OFF;
    s_stream_running = false;
    s_ready = true;
    ESP_LOGI(TAG, "audio arbiter ready (owner OFF)");
    return ESP_OK;
}

esp_err_t nest_audio_source_request(nest_audio_source_t source)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    /* MIC used to be refused outright here - the runtime half of T09's
     * criterion 4, catching a computed argument the macro could not see.
     * Removed with the macro: T26 closed H2 and this module now owns the
     * capture path, so refusing it would only be refusing a working feature.
     * A failure to actually open the mic is reported by apply_request() when
     * the grant is applied, which is where the answer is known. */

    if (xQueueSend(s_requests, &source, 0) != pdTRUE) {
        ESP_LOGW(TAG, "request queue full; %s request dropped", nest_audio_source_name(source));
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

nest_audio_source_t nest_audio_source_current(void)
{
    if (!take_lock()) {
        return s_owner; /* best effort: reporting stale state beats blocking for it */
    }
    nest_audio_source_t owner = s_owner;
    give_lock();
    return owner;
}

nest_audio_source_t nest_audio_source_peek(void)
{
    /* Lock-free counterpart to nest_audio_source_current(), for callers that
     * only want to know who owns the path and can tolerate a value that is one
     * switch stale.
     *
     * An LVGL timer must never call current(): s_lock is held by
     * nest_audio_source_write() across an I2S write (200 ms per chunk, and an
     * MP3 frame is several chunks), so a timer that takes the lock stalls
     * touch dispatch and every redraw for that long - and on the 500 ms
     * timeout it gets a stale answer anyway. s_owner is one aligned word, so a
     * read cannot tear; volatile is what stops the compiler from caching it. */
    return s_owner;
}

bool nest_audio_source_is_granted(nest_audio_source_t source)
{
    return nest_audio_source_current() == source;
}

bool nest_audio_source_is_available(nest_audio_source_t source)
{
    switch (source) {
    case NEST_AUDIO_SOURCE_OFF:
        return true;
    case NEST_AUDIO_SOURCE_SD:
    case NEST_AUDIO_SOURCE_MIC:
        return s_ready;
    default:
        return false;
    }
}

const char *nest_audio_source_name(nest_audio_source_t source)
{
    switch (source) {
    case NEST_AUDIO_SOURCE_OFF:
        return "OFF";
    case NEST_AUDIO_SOURCE_SD:
        return "SD";
    case NEST_AUDIO_SOURCE_MIC:
        return "MIC";
    default:
        return "?";
    }
}

esp_err_t nest_audio_source_open(nest_audio_source_t who, uint32_t sample_rate)
{
    if (!take_lock()) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = ESP_ERR_INVALID_STATE;
    if (s_owner != who) {
        ESP_LOGW(TAG, "%s open denied: owner is %s", nest_audio_source_name(who),
                 nest_audio_source_name(s_owner));
    } else {
        /* nest_audio_start() is idempotent at an unchanged rate, so decoding does
         * not pay the ~40 ms reconfiguration on every frame. */
        ret = nest_audio_start(sample_rate);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "%s open @ %" PRIu32 "Hz failed: %s", nest_audio_source_name(who),
                     sample_rate, esp_err_to_name(ret));
            s_stream_running = false;
        } else {
            s_stream_running = true;
        }
    }

    give_lock();
    return ret;
}

esp_err_t nest_audio_source_write(nest_audio_source_t who, const int16_t *pcm, size_t frames)
{
    if (!take_lock()) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = ESP_ERR_INVALID_STATE;
    if (s_owner == who && s_stream_running) {
        ret = nest_audio_write(pcm, frames);
        if (ret != ESP_OK) {
            /* Either an I/O fault or the arbiter pulled the channel out from
             * under us. Drop the claim so the caller's next error path does not
             * try to write into a stopped channel again. */
            ESP_LOGW(TAG, "%s write failed: %s", nest_audio_source_name(who),
                     esp_err_to_name(ret));
            s_stream_running = false;
        }
    }

    give_lock();
    return ret;
}

esp_err_t nest_audio_source_close(nest_audio_source_t who)
{
    if (!take_lock()) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = ESP_OK;
    if (s_owner == who) {
        if (s_stream_running) {
            ret = nest_audio_stop();
            s_stream_running = false;
        }
    } else if (s_stream_running) {
        /* Somebody else owns a running stream; refusing is the honest answer,
         * and nothing here is in a position to stop them. */
        ESP_LOGW(TAG, "%s close denied: %s owns the stream", nest_audio_source_name(who),
                 nest_audio_source_name(s_owner));
        ret = ESP_ERR_INVALID_STATE;
    }
    /* Last case: already revoked. The arbiter stopped the hardware when it took
     * the grant away, so there is nothing to do and nothing to report. */

    give_lock();
    return ret;
}
