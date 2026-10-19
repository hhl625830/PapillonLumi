/*
 * nest_player - decode task and playback state machine.
 *
 * M1: reads tracks from the SD card (via nest_sd), decodes MP3 with the
 * vendored libhelix decoder, passes WAV PCM through directly, and pushes
 * interleaved stereo 16-bit frames into nest_audio. The task is pinned to
 * core 1 while LVGL/touch run from the app_main loop on core 0.
 */

#include "nest_player.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "mp3dec.h"
#include "nest_audio_source.h"
#include "nest_music_profile.h"
#include "nest_sd.h"

static const char *TAG = "nest_player";

#define NEST_PLAYER_TASK_STACK (6 * 1024)
#define NEST_PLAYER_TASK_PRIO 4
#define NEST_PLAYER_TASK_CORE 1
#define NEST_PLAYER_MUSIC_SYNC_STACK (4 * 1024)
#define NEST_PLAYER_MUSIC_SYNC_PRIO 3
#define NEST_PLAYER_MUSIC_SYNC_CORE 0
#define NEST_PLAYER_MUSIC_SYNC_PERIOD_MS 80

#define NEST_PLAYER_INPUT_SIZE (16 * 1024)
#define NEST_PLAYER_PCM_SAMPLES (MAX_NGRAN * MAX_NSAMP * MAX_NCHAN) /* 2304 */
#define NEST_PLAYER_WAV_CHUNK 2048 /* bytes read per WAV step */
/* Max output samples for one WAV step. A mono block is expanded in place from
 * samples -> 2*samples (each 16-bit sample becomes a L/R pair), so the PCM
 * buffer must hold 2x the input sample count, i.e. 2*WAV_CHUNK/2 = WAV_CHUNK
 * samples. We keep the full 2x form so the defensive guard below has headroom. */
#define NEST_PLAYER_WAV_PCM_SAMPLES (NEST_PLAYER_WAV_CHUNK * 2)

/* A track that finishes faster than this produced no audio: no sync word, no
 * readable frames, a stub file. 500 ms is far below any real track and far
 * above the ~6 ms a dead entry takes to fall through the decoder. */
#define NEST_PLAYER_MIN_TRACK_MS 500
/* How many of those in a row before the player stops rolling the list. Eight,
 * and never more than the list itself: a card whose every entry is unplayable
 * must not spin this task at 100 % CPU - measured 2026-10-12, eight start
 * attempts inside 500 ms with no delay anywhere on that path. */
#define NEST_PLAYER_DEAD_TRACK_MAX 8

typedef struct {
    uint8_t cmd;
    size_t index;
} player_msg_t;

typedef struct {
    bool ready;
    TaskHandle_t task;
    QueueHandle_t queue;

    /* Guarded by the state spinlock-lite: a FreeRTOS critical section. */
    volatile nest_player_state_t state;
    volatile size_t current;
    volatile uint32_t pos_s;
    volatile uint32_t dur_s;

    /* Owned by the decode task only. */
    size_t want_index;
} player_state_t; /* NB: name differs from the public enum on purpose. */

static player_state_t s_player;

/* Serializes the small volatile block above between cores. */
static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;

/* Latest PCM energy (0-255) computed by the decode task. Written every decoded
 * frame, read by the music sync task; guarded by s_state_lock (single byte, so
 * plain volatile would also do, but we keep one lock for all shared scalars). */
static volatile uint8_t s_music_energy;

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static void set_state(nest_player_state_t state, size_t current, uint32_t pos_s, uint32_t dur_s)
{
    portENTER_CRITICAL(&s_state_lock);
    s_player.state = state;
    s_player.current = current;
    s_player.pos_s = pos_s;
    s_player.dur_s = dur_s;
    portEXIT_CRITICAL(&s_state_lock);
}

static void set_music_energy(uint8_t energy)
{
    portENTER_CRITICAL(&s_state_lock);
    s_music_energy = energy;
    portEXIT_CRITICAL(&s_state_lock);
}

/* Integer square root (Newton's method; converges in a few iterations for
 * 32-bit inputs, no FPU needed). */
static uint32_t isqrt_u32(uint32_t n)
{
    if (n == 0) {
        return 0;
    }
    uint32_t x = n;
    uint32_t y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + n / x) / 2;
    }
    return x;
}

/* RMS of an interleaved 16-bit stereo buffer, quantized to 0..255.
 * A full-scale sine (RMS ~= 32768/sqrt(2) = 23170) maps to 255, so typical
 * music sits mid-range while silence sits at ~0. */
static uint8_t pcm_rms_energy_u8(const int16_t *pcm, size_t total_samples)
{
    if (!pcm || total_samples == 0) {
        return 0;
    }
    uint64_t acc = 0;
    for (size_t i = 0; i < total_samples; ++i) {
        int32_t v = pcm[i];
        acc += (uint64_t)((int64_t)v * v);
    }
    uint32_t mean_sq = (uint32_t)(acc / total_samples);
    uint32_t rms = isqrt_u32(mean_sq);
    uint32_t e = (rms * 255u) / 23170u;
    return (uint8_t)(e > 255u ? 255u : e);
}

static bool pop_cmd(player_msg_t *msg, TickType_t wait)
{
    return xQueueReceive(s_player.queue, msg, wait) == pdTRUE;
}

static bool cmd_pending(void)
{
    return uxQueueMessagesWaiting(s_player.queue) > 0;
}

static size_t track_count(void)
{
    return nest_sd_track_count();
}

/* Duration estimate: file size * 8 / bitrate, refined once MP3 frames parse. */
static uint32_t estimate_duration_s(size_t index)
{
    uint32_t size = nest_sd_track_size(index);
    if (size == 0) {
        return 0;
    }
    const char *path = nest_sd_track_path(index);
    const char *dot = strrchr(path, '.');
    if (dot && strcasecmp(dot, ".wav") == 0) {
        /* 16-bit stereo PCM ~ size/176400, mono ~ size/88200; unknown -> 0 */
        return 0;
    }
    /* Assume a 192kbps average; replaced by the real frame bitrate later. */
    return size * 8 / 192000;
}

/* ------------------------------------------------------------------ */
/* MP3 playback                                                        */
/* ------------------------------------------------------------------ */

/* Decode one file; returns when the track ends or a command arrives.
 * Returns true when playback should advance to the next track. */
static bool play_mp3(FILE *f, size_t index)
{
    HMP3Decoder decoder = MP3InitDecoder();
    if (!decoder) {
        ESP_LOGE(TAG, "MP3InitDecoder failed (no memory)");
        return true;
    }

    uint8_t *input = heap_caps_malloc(NEST_PLAYER_INPUT_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t *pcm = heap_caps_malloc(NEST_PLAYER_PCM_SAMPLES * sizeof(int16_t), MALLOC_CAP_INTERNAL);
    bool advance = true;
    bool audio_on = false;
    uint32_t out_rate = 0;
    uint64_t frames_played = 0;
    uint32_t cur_rate = 0;

    if (!input || !pcm) {
        ESP_LOGE(TAG, "player buffers alloc failed");
        heap_caps_free(input);
        heap_caps_free(pcm);
        MP3FreeDecoder(decoder);
        return true;
    }

    /* Fill the input buffer for the first time. */
    size_t fill = fread(input, 1, NEST_PLAYER_INPUT_SIZE, f);
    uint8_t *read_ptr = input;
    size_t bytes_left = fill;

    while (true) {
        /* Serve pending commands between frames (~26ms cadence). */
        player_msg_t msg;
        if (pop_cmd(&msg, 0)) {
            switch (msg.cmd) {
            case NEST_PLAYER_CMD_STOP:
                set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
                advance = false;
                goto out;
            case NEST_PLAYER_CMD_PLAY_INDEX:
                s_player.want_index = msg.index;
                advance = false;
                goto out;
            case NEST_PLAYER_CMD_NEXT:
                s_player.want_index = (index + 1) % track_count();
                advance = false;
                goto out;
            case NEST_PLAYER_CMD_PREV:
                s_player.want_index = (index == 0) ? track_count() - 1 : index - 1;
                advance = false;
                goto out;
            case NEST_PLAYER_CMD_TOGGLE: {
                /* Pause: park the audio path and block for the next command. */
                uint32_t pos = out_rate ? (uint32_t)(frames_played / out_rate) : 0;
                set_state(NEST_PLAYER_STATE_PAUSED, index, pos, s_player.dur_s);
                (void)nest_audio_source_close(NEST_AUDIO_SOURCE_SD);
                audio_on = false;

                if (!pop_cmd(&msg, portMAX_DELAY)) {
                    goto out;
                }
                if (msg.cmd != NEST_PLAYER_CMD_TOGGLE) {
                    if (msg.cmd == NEST_PLAYER_CMD_PLAY_INDEX) {
                        s_player.want_index = msg.index;
                    }
                    advance = false;
                    goto out; /* stop / next / prev / other track */
                }
                /* Resume with the same track. */
                set_state(NEST_PLAYER_STATE_PLAYING, index, pos, s_player.dur_s);
                break;
            }
            default:
                break;
            }
        }

        /* Refill when the tail gets short. */
        if (bytes_left < MAINBUF_SIZE && !feof(f)) {
            memmove(input, read_ptr, bytes_left);
            read_ptr = input;
            size_t got = fread(input + bytes_left, 1, NEST_PLAYER_INPUT_SIZE - bytes_left, f);
            bytes_left += got;
        }

        if (bytes_left == 0 && feof(f)) {
            break; /* track finished */
        }

        int offset = MP3FindSyncWord(read_ptr, (int)bytes_left);
        if (offset < 0) {
            if (feof(f)) {
                break;
            }
            bytes_left = 0; /* force refill */
            continue;
        }
        read_ptr += offset;
        bytes_left -= (size_t)offset;

        int err = MP3Decode(decoder, (const unsigned char **)&read_ptr, &bytes_left, pcm, 0);
        if (err == ERR_MP3_INDATA_UNDERFLOW) {
            if (feof(f)) {
                break;
            }
            continue; /* refill on the next pass */
        }
        if (err) {
            ESP_LOGD(TAG, "MP3Decode err=%d, skipping", err);
            if (bytes_left > 0) {
                read_ptr++;
                bytes_left--;
            }
            continue;
        }

        MP3FrameInfo info;
        MP3GetLastFrameInfo(decoder, &info);
        if (info.outputSamps <= 0) {
            continue;
        }

        if (info.samprate != (int)out_rate || !audio_on) {
            out_rate = (uint32_t)info.samprate;
            if (nest_audio_source_open(NEST_AUDIO_SOURCE_SD, out_rate) != ESP_OK) {
                ESP_LOGE(TAG, "audio start @ %uHz failed", (unsigned)out_rate);
                advance = false;
                goto out;
            }
            audio_on = true;
        }
        if (info.bitrate > 0 && cur_rate != (uint32_t)info.bitrate) {
            cur_rate = (uint32_t)info.bitrate;
            uint32_t dur = nest_sd_track_size(index) * 8 / cur_rate;
            set_state(NEST_PLAYER_STATE_PLAYING, index, (uint32_t)(frames_played / out_rate), dur);
        }

        size_t samples = (size_t)info.outputSamps; /* mono: nChans*576*2 */
        if (info.nChans == 1) {
            /* Expand mono to interleaved stereo, back to front. */
            for (size_t i = samples; i > 0; i--) {
                pcm[2 * i - 1] = pcm[i - 1];
                pcm[2 * i - 2] = pcm[i - 1];
            }
            samples *= 2;
        }

        if (nest_audio_source_write(NEST_AUDIO_SOURCE_SD, pcm, samples / 2) != ESP_OK) {
            ESP_LOGW(TAG, "audio write failed, stopping track");
            advance = false;
            goto out;
        }
        set_music_energy(pcm_rms_energy_u8(pcm, samples));
        frames_played += samples / 2;
        set_state(NEST_PLAYER_STATE_PLAYING, index, (uint32_t)(frames_played / out_rate),
                  s_player.dur_s);
    }

out:
    if (audio_on) {
        (void)nest_audio_source_close(NEST_AUDIO_SOURCE_SD);
    }
    heap_caps_free(input);
    heap_caps_free(pcm);
    MP3FreeDecoder(decoder);
    return advance;
}

/* ------------------------------------------------------------------ */
/* WAV playback (16-bit PCM only)                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    uint32_t data_bytes;
} wav_info_t;

static bool wav_parse_header(FILE *f, wav_info_t *info)
{
    uint8_t hdr[64];
    size_t got = fread(hdr, 1, sizeof(hdr), f);
    if (got < 44) {
        return false;
    }
    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        return false;
    }

    /* Walk chunks to find fmt + data. */
    size_t pos = 12;
    bool have_fmt = false;
    uint16_t audio_fmt = 0, bits = 0;
    while (pos + 8 <= got) {
        uint32_t chunk = hdr[pos] | (hdr[pos + 1] << 8) | ((uint32_t)hdr[pos + 2] << 16) |
                         ((uint32_t)hdr[pos + 3] << 24);
        uint32_t size = hdr[pos + 4] | (hdr[pos + 5] << 8) | ((uint32_t)hdr[pos + 6] << 16) |
                        ((uint32_t)hdr[pos + 7] << 24);
        if (chunk == 0x20746D66) { /* "fmt " */
            if (pos + 8 + 16 > got) {
                return false;
            }
            const uint8_t *b = hdr + pos + 8;
            audio_fmt = b[0] | (b[1] << 8);
            info->channels = (uint16_t)(b[2] | (b[3] << 8));
            info->sample_rate = b[4] | (b[5] << 8) | ((uint32_t)b[6] << 16) | ((uint32_t)b[7] << 24);
            bits = b[14] | (b[15] << 8);
            have_fmt = true;
            if (chunk == 0x61746164) {
                break;
            }
        } else if (chunk == 0x61746164) { /* "data" */
            info->data_bytes = size;
            break;
        }
        pos += 8 + size + (size & 1);
    }
    if (!have_fmt || info->data_bytes == 0) {
        return false;
    }
    if (audio_fmt != 1 || bits != 16 || (info->channels != 1 && info->channels != 2)) {
        ESP_LOGW(TAG, "unsupported WAV: fmt=%u bits=%u ch=%u (need PCM16 mono/stereo)", audio_fmt,
                 bits, info->channels);
        return false;
    }
    if (info->sample_rate < 8000 || info->sample_rate > 96000) {
        return false;
    }
    /* Seek to the start of the data payload. */
    if (fseek(f, (long)(pos + 8), SEEK_SET) != 0) {
        return false;
    }
    return true;
}

static bool play_wav(FILE *f, size_t index)
{
    wav_info_t info = {0};
    if (!wav_parse_header(f, &info)) {
        return true; /* skip broken file, advance */
    }

    int16_t *pcm = heap_caps_malloc(NEST_PLAYER_WAV_PCM_SAMPLES * sizeof(int16_t), MALLOC_CAP_INTERNAL);
    if (!pcm) {
        return true;
    }

    if (nest_audio_source_open(NEST_AUDIO_SOURCE_SD, info.sample_rate) != ESP_OK) {
        heap_caps_free(pcm);
        return false;
    }

    uint64_t frames_played = 0;
    bool advance = true;
    while (info.data_bytes > 0) {
        player_msg_t msg;
        if (pop_cmd(&msg, 0)) {
            switch (msg.cmd) {
            case NEST_PLAYER_CMD_STOP:
                set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
                advance = false;
                goto out;
            case NEST_PLAYER_CMD_PLAY_INDEX:
                s_player.want_index = msg.index;
                advance = false;
                goto out;
            case NEST_PLAYER_CMD_NEXT:
                s_player.want_index = (index + 1) % track_count();
                advance = false;
                goto out;
            case NEST_PLAYER_CMD_PREV:
                s_player.want_index = (index == 0) ? track_count() - 1 : index - 1;
                advance = false;
                goto out;
            case NEST_PLAYER_CMD_TOGGLE: {
                set_state(NEST_PLAYER_STATE_PAUSED, index,
                          (uint32_t)(frames_played / info.sample_rate), s_player.dur_s);
                (void)nest_audio_source_close(NEST_AUDIO_SOURCE_SD);

                if (!pop_cmd(&msg, portMAX_DELAY) || msg.cmd != NEST_PLAYER_CMD_TOGGLE) {
                    if (msg.cmd == NEST_PLAYER_CMD_PLAY_INDEX) {
                        s_player.want_index = msg.index;
                    }
                    advance = false;
                    goto out;
                }
                /* Resume with the same track. */
                (void)nest_audio_source_open(NEST_AUDIO_SOURCE_SD, info.sample_rate);
                set_state(NEST_PLAYER_STATE_PLAYING, index,
                          (uint32_t)(frames_played / info.sample_rate), s_player.dur_s);
                break;
            }
            default:
                goto out;
            }
        }

        size_t want = info.data_bytes < NEST_PLAYER_WAV_CHUNK ? info.data_bytes : NEST_PLAYER_WAV_CHUNK;
        size_t got = fread(pcm, 1, want, f);
        if (got == 0) {
            break;
        }
        info.data_bytes -= got;

        size_t samples = got / sizeof(int16_t);
        if (info.channels == 1) {
            /* Defensive guard against a heap overflow: the in-place mono
             * expansion writes 2*samples 16-bit values, so it needs at least
             * 2*samples slots. If the read ever produced more than the buffer
             * can hold, drop this block rather than write past the end. */
            if (2 * samples > NEST_PLAYER_WAV_PCM_SAMPLES) {
                ESP_LOGE(TAG, "WAV mono block overflow guard: samples=%u > cap=%u, dropping block",
                         (unsigned)samples, (unsigned)NEST_PLAYER_WAV_PCM_SAMPLES);
                continue;
            }
            for (size_t i = samples; i > 0; i--) {
                pcm[2 * i - 1] = pcm[i - 1];
                pcm[2 * i - 2] = pcm[i - 1];
            }
            samples *= 2;
        } else {
            samples -= samples % 2;
        }

        if (nest_audio_source_write(NEST_AUDIO_SOURCE_SD, pcm, samples / 2) != ESP_OK) {
            advance = false;
            goto out;
        }
        set_music_energy(pcm_rms_energy_u8(pcm, samples));
        frames_played += samples / 2;
        set_state(NEST_PLAYER_STATE_PLAYING, index,
                  (uint32_t)(frames_played / info.sample_rate), s_player.dur_s);
    }

out:
    (void)nest_audio_source_close(NEST_AUDIO_SOURCE_SD);
    heap_caps_free(pcm);
    return advance;
}

/* ------------------------------------------------------------------ */
/* Task                                                                */
/* ------------------------------------------------------------------ */

static void player_task(void *arg)
{
    (void)arg;

    /* Consecutive entries that produced nothing - unreadable, or a file that
     * decodes to zero frames. Reset by any track that actually plays. */
    uint8_t dead_tracks = 0;

    while (true) {
        if (track_count() == 0) {
            set_state(NEST_PLAYER_STATE_IDLE, 0, 0, 0);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        /* Park while idle: nothing to decode until a command arrives. */
        if (s_player.state == NEST_PLAYER_STATE_IDLE && !cmd_pending()) {
            player_msg_t msg;
            if (!pop_cmd(&msg, portMAX_DELAY)) {
                continue;
            }
            switch (msg.cmd) {
            case NEST_PLAYER_CMD_PLAY_INDEX:
                s_player.want_index = msg.index;
                break;
            case NEST_PLAYER_CMD_NEXT:
                s_player.want_index = (s_player.want_index + 1) % track_count();
                break;
            case NEST_PLAYER_CMD_PREV:
                s_player.want_index =
                    (s_player.want_index == 0) ? track_count() - 1 : s_player.want_index - 1;
                break;
            case NEST_PLAYER_CMD_TOGGLE:
                /* Nothing playing yet: treat toggle as play current. */
                break;
            default:
                continue;
            }
        }

        size_t index = s_player.want_index;
        if (index >= track_count()) {
            index = 0;
        }
        s_player.want_index = index;

        const char *path = nest_sd_track_path(index);
        ESP_LOGI(TAG, "play [%u] %s", (unsigned)index, path);

        const uint8_t dead_limit = track_count() < (size_t)NEST_PLAYER_DEAD_TRACK_MAX
                                       ? (uint8_t)track_count()
                                       : (uint8_t)NEST_PLAYER_DEAD_TRACK_MAX;

        FILE *f = fopen(path, "rb");
        if (!f) {
            ESP_LOGW(TAG, "cannot open %s, skipping", path);
            s_player.want_index = (index + 1) % track_count();
            if (++dead_tracks >= dead_limit) {
                /* Park instead of rolling forever: IDLE is the state the loop
                 * blocks in, so the next play command is the way back in. */
                ESP_LOGE(TAG, "no readable track on the card (%u tried); parking",
                         (unsigned)dead_tracks);
                dead_tracks = 0;
                set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
            }
            continue;
        }

        const TickType_t started_at = xTaskGetTickCount();
        set_state(NEST_PLAYER_STATE_PLAYING, index, 0, estimate_duration_s(index));

        const char *dot = strrchr(path, '.');
        bool advance;
        if (dot && strcasecmp(dot, ".wav") == 0) {
            advance = play_wav(f, index);
        } else {
            advance = play_mp3(f, index);
        }
        fclose(f);

        if (advance) {
            /* Natural end of track. Only roll forward when there is a next track;
             * on the last one (or a single-track card) we park at IDLE instead of
             * looping, so playback stops rather than repeating forever. */
            if ((xTaskGetTickCount() - started_at) < pdMS_TO_TICKS(NEST_PLAYER_MIN_TRACK_MS)) {
                /* Ended before it could have made a sound - count it like an
                 * unreadable file, or a list of dead entries spins the task. */
                if (++dead_tracks >= dead_limit) {
                    ESP_LOGE(TAG, "no playable track on the card (%u tried); parking",
                             (unsigned)dead_tracks);
                    set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
                    dead_tracks = 0;
                    continue;
                }
            } else {
                dead_tracks = 0;
            }
            if (index + 1 < track_count()) {
                s_player.want_index = (index + 1) % track_count();
                set_state(NEST_PLAYER_STATE_PLAYING, s_player.want_index, 0,
                          estimate_duration_s(s_player.want_index));
            } else {
                ESP_LOGI(TAG, "track %u finished (last in list); stopping", (unsigned)index);
                set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
            }
        }
        /* Command-driven exits already updated state and want_index. */
    }
}

/* ------------------------------------------------------------------ */
/* Music sync (ESP-NOW 律动 broadcast)                                */
/* ------------------------------------------------------------------ */

uint8_t nest_player_get_music_energy(void)
{
    portENTER_CRITICAL(&s_state_lock);
    uint8_t e = s_music_energy;
    portEXIT_CRITICAL(&s_state_lock);
    return e;
}

/* Watches playback state and feeds the music energy stream to the butterflies.
 * The player only reports "playing or not" plus the current RMS energy:
 * nest_music_profile turns that into a butterfly_response_t and the effect
 * layer translates that into protocol commands. The player therefore never
 * speaks in command ids - or to the effect layer - any more.
 *
 * This stays a resident task rather than something the MUSIC world drives: the
 * manual requires playback - and the butterflies reacting to it - to continue
 * while the user is on TIME / COSMOS / NATURE. Pinned to core 0 so it never
 * contends with the decode task on core 1. */
static void music_sync_task(void *arg)
{
    (void)arg;
    nest_player_state_t last = NEST_PLAYER_STATE_IDLE;

    while (true) {
        nest_player_state_t st = nest_player_get_state();

        if (st != last) {
            if (st == NEST_PLAYER_STATE_PLAYING) {
                ESP_LOGI(TAG, "playback started");
            } else if (last == NEST_PLAYER_STATE_PLAYING) {
                ESP_LOGI(TAG, "playback ended");
            }
            last = st;
        }

        /* No readiness gate here: the music profile and the effect layer own
         * it.
         * A transition that cannot be sent is not consumed (see
         * nest_music_profile_feed), so it is retried once the group path is up. */
        (void)nest_music_profile_feed(nest_player_get_music_energy(), st == NEST_PLAYER_STATE_PLAYING);

        vTaskDelay(pdMS_TO_TICKS(NEST_PLAYER_MUSIC_SYNC_PERIOD_MS));
    }
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

esp_err_t nest_player_init(void)
{
    if (s_player.ready) {
        return ESP_OK;
    }
    if (!nest_sd_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }

    s_player.queue = xQueueCreate(8, sizeof(player_msg_t));
    if (!s_player.queue) {
        return ESP_ERR_NO_MEM;
    }
    s_player.want_index = 0;

    BaseType_t ok = xTaskCreatePinnedToCore(player_task, "nest_player", NEST_PLAYER_TASK_STACK, NULL,
                                            NEST_PLAYER_TASK_PRIO, &s_player.task,
                                            NEST_PLAYER_TASK_CORE);
    if (ok != pdPASS) {
        vQueueDelete(s_player.queue);
        s_player.queue = NULL;
        return ESP_ERR_NO_MEM;
    }

    /* Music sync task drives the group 律动 stream; safe even before ESP-NOW is
     * ready (it re-checks readiness every period). */
    ok = xTaskCreatePinnedToCore(music_sync_task, "nest_music_sync", NEST_PLAYER_MUSIC_SYNC_STACK, NULL,
                                 NEST_PLAYER_MUSIC_SYNC_PRIO, NULL, NEST_PLAYER_MUSIC_SYNC_CORE);
    if (ok != pdPASS) {
        ESP_LOGW(TAG, "create music sync task failed; 律动 broadcast disabled");
    }

    s_player.ready = true;
    return ESP_OK;
}

static void post_cmd(uint8_t cmd, size_t index)
{
    if (!s_player.ready) {
        /* A tap that cannot be delivered used to vanish silently, which is
         * indistinguishable from a tap the UI never received. */
        ESP_LOGW(TAG, "cmd %u dropped: player not initialised", (unsigned)cmd);
        return;
    }
    player_msg_t msg = {.cmd = cmd, .index = index};
    /* Short block instead of 0 ticks: the UI post comes from the LVGL task and
     * the decode task only ever holds the queue briefly, so a 20 ms wait turns
     * a spurious drop into a real delivery without stalling the reflow. */
    if (xQueueSend(s_player.queue, &msg, pdMS_TO_TICKS(20)) != pdTRUE) {
        ESP_LOGW(TAG, "cmd %u dropped: queue full", (unsigned)cmd);
    }
}

bool nest_player_is_ready(void)
{
    return s_player.ready && track_count() > 0;
}

void nest_player_play_index(size_t index)
{
    s_player.want_index = index;
    post_cmd(NEST_PLAYER_CMD_PLAY_INDEX, index);
}

void nest_player_toggle(void)
{
    post_cmd(NEST_PLAYER_CMD_TOGGLE, 0);
}

void nest_player_next(void)
{
    post_cmd(NEST_PLAYER_CMD_NEXT, 0);
}

void nest_player_prev(void)
{
    post_cmd(NEST_PLAYER_CMD_PREV, 0);
}

void nest_player_stop(void)
{
    post_cmd(NEST_PLAYER_CMD_STOP, 0);
}

nest_player_state_t nest_player_get_state(void)
{
    return s_player.state;
}

size_t nest_player_get_current_index(void)
{
    return s_player.current;
}

size_t nest_player_get_track_count(void)
{
    return track_count();
}

const char *nest_player_track_name(size_t index)
{
    return nest_sd_track_name(index);
}

uint32_t nest_player_get_position_s(void)
{
    return s_player.pos_s;
}

uint32_t nest_player_get_duration_s(void)
{
    return s_player.dur_s;
}
