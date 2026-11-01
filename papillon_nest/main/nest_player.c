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
#include "nest_playback_fx.h"
#include "nest_sd.h"

static const char *TAG = "nest_player";

#define NEST_PLAYER_TASK_STACK (6 * 1024)
#define NEST_PLAYER_TASK_PRIO 4
#define NEST_PLAYER_TASK_CORE 1
#define NEST_PLAYER_MUSIC_SYNC_STACK (4 * 1024)
#define NEST_PLAYER_MUSIC_SYNC_PRIO 3
#define NEST_PLAYER_MUSIC_SYNC_CORE 0
#define NEST_PLAYER_MUSIC_SYNC_PERIOD_MS 80
#define NEST_PLAYER_SOURCE_WAIT_MS 500
#define NEST_PLAYER_SOURCE_POLL_MS 10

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

/* Peak-hold, not "latest sample".
 *
 * A decoded WAV block is only ~7 ms at 48 kHz, but the visualiser consumes the
 * energy at 20 Hz (50 ms). Publishing the newest block therefore aliases: a
 * kick drum that lands between two reads is simply never seen, which is most
 * of why the ring looked dead. Hold the running maximum and release it over
 * ~4 blocks (~30 ms) so a transient cannot slip between two UI frames.
 *
 * Instant attack, decaying release - the same envelope a real VU meter uses.
 * Both consumers (MUSIC ring and the butterfly sync) benefit: neither misses
 * a beat any more. */
static void set_music_energy(uint8_t energy)
{
    portENTER_CRITICAL(&s_state_lock);
    uint8_t hold = s_music_energy;
    if (energy >= hold) {
        hold = energy;
    } else {
        /* `hold - (hold >> 2)` stalls forever once hold drops below 4: 3 >> 2
         * is 0, so the value sticks at 3 and silence never reaches zero - it
         * just parks on a permanent 1 % residue. Take at least 1 per step. */
        const uint8_t step = (hold >= 4) ? (uint8_t)(hold >> 2) : 1u;
        const uint8_t decayed = hold - step;
        hold = (energy > decayed) ? energy : decayed;
    }
    s_music_energy = hold;
    portEXIT_CRITICAL(&s_state_lock);
}

/* Stop is the one transition that may not leave a residue.
 *
 * The envelope above only ever decays while the decode loop is feeding it, so a
 * track that stops mid-phrase parks the last peak forever: nothing calls
 * set_music_energy() again, and the held value is what both the MUSIC ring and
 * the butterfly sync would publish next time. A frozen bar on a stopped player
 * reads as a stuck UI, and a non-zero energy on a release frame contradicts the
 * stillness MUSIC asks for. Track-to-track changes deliberately do *not* clear
 * it - there the envelope carries across, which is what keeps the ring alive
 * between songs. */
static void clear_music_energy(void)
{
    portENTER_CRITICAL(&s_state_lock);
    s_music_energy = 0;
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

static bool ensure_sd_source(void)
{
    if (nest_audio_source_is_granted(NEST_AUDIO_SOURCE_SD)) {
        return true;
    }

    esp_err_t ret = nest_audio_source_request(NEST_AUDIO_SOURCE_SD);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "SD source request failed: %s", esp_err_to_name(ret));
        return false;
    }

    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(NEST_PLAYER_SOURCE_WAIT_MS);
    while (!nest_audio_source_is_granted(NEST_AUDIO_SOURCE_SD)) {
        if ((int32_t)(deadline - xTaskGetTickCount()) <= 0) {
            ESP_LOGW(TAG, "SD source grant timed out (owner=%s)",
                     nest_audio_source_name(nest_audio_source_peek()));
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(NEST_PLAYER_SOURCE_POLL_MS));
    }
    return true;
}

/* Exact length for a WAV, read from its own header. Defined next to the
 * parser because it needs wav_info_t; forward-declared here so the estimate
 * below can use it for the WAV case. */
static uint32_t wav_duration_s(const char *path);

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
        /* ROOT CAUSE FIX (2026-10-31): this used to `return 0` for every WAV.
         * The UI then clamped 0 to 1 (`if (dur_s == 0) dur_s = 1;`) and showed
         * a total of 0:01 with a progress bar pinned at full from the first
         * second - the "duration and progress are wrong" report. WAV PCM has no
         * bitrate field to guess from, but its header does carry everything
         * needed to divide the data payload by the byte rate exactly. */
        return wav_duration_s(path);
    }
    /* Assume a 192kbps average; replaced by the real frame bitrate later.
     * Widen before the multiply: size is 32-bit and `size * 8` wraps for any
     * file past 512 MB, which the 4 GB FAT32 cap makes reachable, and a
     * wrapped duration silently corrupts the whole progress bar. */
    return (uint32_t)(((uint64_t)size * 8u) / 192000u);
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
    /* PSRAM for the same reason the WAV path moved (see play_wav): the decoder
     * output is only read by the CPU - i2s_channel_write() copies it into the
     * driver's own DMA descriptors - and 4608 B of internal RAM is most of the
     * largest free block this board has left at playback start. */
    int16_t *pcm = heap_caps_malloc(NEST_PLAYER_PCM_SAMPLES * sizeof(int16_t),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool advance = true;
    bool audio_on = false;
    bool stopping = false;      /* T49: a stop/track switch is ramping out */
    size_t fadeout_left = 0;    /* stereo frames still to write in the ramp */
    int stopping_iters = 0;     /* bound the fade-out tail on a bad stream */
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
        /* T49: bound the fade-out tail so a corrupt/exhausted stream cannot be
         * scanned all the way to EOF before we close the channel. */
        if (stopping && ++stopping_iters > 8) {
            break;
        }
        /* Serve pending commands between frames (~26ms cadence). */
        player_msg_t msg;
        if (!stopping && pop_cmd(&msg, 0)) {
            switch (msg.cmd) {
            case NEST_PLAYER_CMD_STOP:
                set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
                clear_music_energy();
                advance = false;
                /* T49: ramp the tail out on real decoded PCM before closing,
                 * so the PA/DAC switch-off does not step on a live sample. */
                stopping = true;
                fadeout_left = nest_playback_fx_begin_fadeout();
                break;
            case NEST_PLAYER_CMD_PLAY_INDEX:
                s_player.want_index = msg.index;
                advance = false;
                stopping = true;
                fadeout_left = nest_playback_fx_begin_fadeout();
                break;
            case NEST_PLAYER_CMD_NEXT:
                s_player.want_index = (index + 1) % track_count();
                advance = false;
                stopping = true;
                fadeout_left = nest_playback_fx_begin_fadeout();
                break;
            case NEST_PLAYER_CMD_PREV:
                s_player.want_index = (index == 0) ? track_count() - 1 : index - 1;
                advance = false;
                stopping = true;
                fadeout_left = nest_playback_fx_begin_fadeout();
                break;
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
        if (bytes_left < MAINBUF_SIZE && !feof(f) && !ferror(f)) {
            memmove(input, read_ptr, bytes_left);
            read_ptr = input;
            size_t got = fread(input + bytes_left, 1, NEST_PLAYER_INPUT_SIZE - bytes_left, f);
            bytes_left += got;
        }

        /* A read that fails without reaching EOF - the card pulled mid-track
         * is the everyday case - sets the *error* flag, not EOF. Every gate in
         * this loop is feof(), so without this check the loop spins at 100%
         * CPU on a dead stream: no refill ever succeeds, no feof() ever fires,
         * and the idle task on this core starves into a task-WDT reset.
         * Park on IDLE so player_task blocks on its command queue instead of
         * retrying the same index with no delay. */
        if (ferror(f)) {
            ESP_LOGW(TAG, "read error on track %u; ending playback", (unsigned)index);
            set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
            advance = false;
            break;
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
            if (stopping) {
                break;
            }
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
                ESP_LOGE(TAG, "audio start @ %uHz failed (owner=%s)", (unsigned)out_rate,
                         nest_audio_source_name(nest_audio_source_peek()));
                /* Same parking rule as play_wav: player_task only blocks on its
                 * command queue while the state is IDLE, so leaving it PLAYING
                 * here turns a refused grant into a retry loop that re-asks the
                 * arbiter for the path on every pass. */
                set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
                advance = false;
                goto out;
            }
            audio_on = true;
            /* T49: fade in from silence on every (re)open, incl. resume. */
            nest_playback_fx_begin(out_rate);
        }
        if (info.bitrate > 0 && cur_rate != (uint32_t)info.bitrate) {
            cur_rate = (uint32_t)info.bitrate;
            /* Widen before the multiply - same 512 MB wrap as estimate_duration_s. */
            uint32_t dur = (uint32_t)(((uint64_t)nest_sd_track_size(index) * 8u) / cur_rate);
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

        /* T49: effects run in place before the ownership-checked write.
         * Normal playback: fade-in then pass-through. Stopping: fade-out. */
        nest_playback_fx_process(pcm, samples / 2);
        if (nest_audio_source_write(NEST_AUDIO_SOURCE_SD, pcm, samples / 2) != ESP_OK) {
            ESP_LOGW(TAG, "audio write failed, stopping track");
            advance = false;
            /* Same reasoning as the WAV path: without this the loop replays the
             * track it just failed to write. */
            set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
            clear_music_energy();
            goto out;
        }
        set_music_energy(pcm_rms_energy_u8(pcm, samples));
        frames_played += samples / 2;
        /* See the WAV path: a stop parks at IDLE and must stay there while the
         * ramp plays out, or the safety net in player_task claims the exit. */
        if (s_player.state == NEST_PLAYER_STATE_PLAYING) {
            set_state(NEST_PLAYER_STATE_PLAYING, index,
                      (uint32_t)(frames_played / out_rate), s_player.dur_s);
        }

        if (stopping) {
            /* Keep decoding/writing real PCM until the ramp budget is spent,
             * then drop to out and close. */
            size_t wrote = samples / 2;
            if (wrote >= fadeout_left) {
                goto out;
            }
            fadeout_left -= wrote;
        }
    }

out:
    nest_playback_fx_end();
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
    uint16_t bits_per_sample;
    uint16_t block_align;
    uint32_t data_offset;
    uint32_t data_bytes;
} wav_info_t;

static bool wav_parse_header(FILE *f, wav_info_t *info)
{
    uint8_t riff[12];
    uint8_t header[8];
    uint8_t fmt[16];
    bool have_fmt = false;
    bool have_data = false;

    memset(info, 0, sizeof(*info));
    if (fread(riff, 1, sizeof(riff), f) != sizeof(riff) ||
        memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) {
        ESP_LOGW(TAG, "wav reject: not RIFF/WAVE");
        return false;
    }

    while (fread(header, 1, sizeof(header), f) == sizeof(header)) {
        const uint32_t chunk =
            (uint32_t)header[0] | ((uint32_t)header[1] << 8) |
            ((uint32_t)header[2] << 16) | ((uint32_t)header[3] << 24);
        const uint32_t size =
            (uint32_t)header[4] | ((uint32_t)header[5] << 8) |
            ((uint32_t)header[6] << 16) | ((uint32_t)header[7] << 24);
        const long payload = ftell(f);
        if (payload < 0) {
            return false;
        }

        if (chunk == 0x20746D66 && size >= sizeof(fmt)) { /* "fmt " */
            if (fread(fmt, 1, sizeof(fmt), f) != sizeof(fmt)) {
                return false;
            }
            const uint16_t audio_fmt = (uint16_t)(fmt[0] | (fmt[1] << 8));
            info->channels = (uint16_t)(fmt[2] | (fmt[3] << 8));
            info->sample_rate = (uint32_t)fmt[4] | ((uint32_t)fmt[5] << 8) |
                                ((uint32_t)fmt[6] << 16) | ((uint32_t)fmt[7] << 24);
            info->block_align = (uint16_t)(fmt[12] | (fmt[13] << 8));
            info->bits_per_sample = (uint16_t)(fmt[14] | (fmt[15] << 8));
            if (audio_fmt != 1) {
                ESP_LOGW(TAG, "unsupported WAV encoding: fmt=%u", (unsigned)audio_fmt);
                return false;
            }
            have_fmt = true;
            if (size > sizeof(fmt) &&
                fseek(f, (long)(size - sizeof(fmt)), SEEK_CUR) != 0) {
                return false;
            }
        } else if (chunk == 0x61746164) { /* "data" */
            info->data_offset = (uint32_t)payload;
            info->data_bytes = size;
            have_data = true;
            break;
        } else if (fseek(f, (long)size, SEEK_CUR) != 0) {
            return false;
        }
        if (size & 1U) {
            if (fseek(f, 1, SEEK_CUR) != 0) {
                return false;
            }
        }
    }
    if (!have_fmt || !have_data || info->data_bytes == 0) {
        ESP_LOGW(TAG, "wav reject: fmt=%d data=%d bytes=%u", (int)have_fmt, (int)have_data,
                 (unsigned)info->data_bytes);
        return false;
    }
    if ((info->bits_per_sample != 16 && info->bits_per_sample != 24) ||
        (info->channels != 1 && info->channels != 2) ||
        info->block_align != (uint16_t)(info->channels * info->bits_per_sample / 8)) {
        ESP_LOGW(TAG, "unsupported WAV: bits=%u ch=%u align=%u",
                 (unsigned)info->bits_per_sample, (unsigned)info->channels,
                 (unsigned)info->block_align);
        return false;
    }
    if (info->sample_rate < 8000 || info->sample_rate > 96000) {
        ESP_LOGW(TAG, "wav reject: sample_rate=%u out of [8000,96000]", (unsigned)info->sample_rate);
        return false;
    }
    if (fseek(f, (long)info->data_offset, SEEK_SET) != 0) {
        return false;
    }
    return true;
}

/* Exact WAV length: data payload / (sample_rate * channels * bytes-per-sample).
 * Opens the file itself so it can be called from the estimate path, where the
 * playback handle does not exist yet; the cost is one extra fopen per track
 * change, which is noise next to a track that runs for minutes. */
static uint32_t wav_duration_s(const char *path)
{
    if (!path) {
        return 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    wav_info_t info;
    uint32_t seconds = 0;
    if (wav_parse_header(f, &info)) {
        const uint32_t bytes_per_second =
            (uint32_t)info.sample_rate * info.channels * (info.bits_per_sample / 8U);
        if (bytes_per_second != 0) {
            seconds = info.data_bytes / bytes_per_second;
        }
    }
    fclose(f);
    return seconds;
}

static bool play_wav(FILE *f, size_t index)
{
    wav_info_t info = {0};
    if (!wav_parse_header(f, &info)) {
        long end = 0;
        if (fseek(f, 0, SEEK_END) == 0) {
            end = ftell(f);
        }
        ESP_LOGW(TAG, "wav parse failed (file %ld bytes); skipping", end);
        return true; /* skip broken file, advance */
    }

    /* ROOT CAUSE FIX (2026-10-31): these two buffers used to come from
     * MALLOC_CAP_INTERNAL. Together they are 8192 + 2048 = 10240 B, and this
     * board only has ~10695 B of DMA-capable internal RAM free at playback
     * start - so after they were taken, i2s_alloc_dma_desc() could not find the
     * 4 x 240 x 4 = 3840 B it needs, i2s_std_set_slot() failed, and playback
     * never started: every track was skipped in milliseconds with no sound.
     *
     * Neither buffer is touched by DMA. i2s_channel_write() copies into the
     * driver's own DMA descriptors, so the staging buffers only have to be
     * readable by the CPU. PSRAM (8 MB here) is the correct home for them, and
     * it leaves the scarce internal DMA pool for the thing that actually needs
     * it. The MP3 path already does this for its input buffer. */
    int16_t *pcm = heap_caps_malloc(NEST_PLAYER_WAV_PCM_SAMPLES * sizeof(int16_t),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *raw = heap_caps_malloc(NEST_PLAYER_WAV_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pcm || !raw) {
        heap_caps_free(raw);
        heap_caps_free(pcm);
        return true;
    }

    if (nest_audio_source_open(NEST_AUDIO_SOURCE_SD, info.sample_rate) != ESP_OK) {
        ESP_LOGE(TAG, "source_open FAILED (owner=%s) - playback cannot start",
                 nest_audio_source_name(nest_audio_source_peek()));
        heap_caps_free(raw);
        heap_caps_free(pcm);
        /* Park instead of returning a bare false: player_task only blocks on
         * its command queue while the state is IDLE, so without this it
         * re-enters play_wav on the same index with no delay - a tight loop
         * that re-runs the arbiter request every pass and, when the other
         * world owns the path, ping-pongs the I2S channel forever. IDLE is
         * the parked state, so the next play command is the way back in. */
        set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
        return false;
    }
    /* Diagnostics only. Deliberately no is_granted() check: that takes the
     * arbiter lock, which the owner holds across an I2S write, and this runs
     * at the start of every track. */
    ESP_LOGI(TAG, "source_open OK @ %uHz", (unsigned)info.sample_rate);
    /* T49: fade in from silence on open. */
    nest_playback_fx_begin(info.sample_rate);

    uint64_t frames_played = 0;
    bool advance = true;
    bool stopping = false;      /* T49: a stop/track switch is ramping out */
    size_t fadeout_left = 0;    /* stereo frames still to write in the ramp */
    while (info.data_bytes > 0) {
        /* Initialised: the pause branch below reads msg.cmd after a
         * `!pop_cmd(...) || ...` short-circuit, so an uninitialised msg would
         * be read whenever the queue read itself fails. */
        player_msg_t msg = {0};
        if (!stopping && pop_cmd(&msg, 0)) {
            switch (msg.cmd) {
            case NEST_PLAYER_CMD_STOP:
                set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
                clear_music_energy();
                advance = false;
                /* T49: ramp the tail out on real decoded PCM before closing,
                 * so the PA/DAC switch-off does not step on a live sample. */
                stopping = true;
                fadeout_left = nest_playback_fx_begin_fadeout();
                break;
            case NEST_PLAYER_CMD_PLAY_INDEX:
                s_player.want_index = msg.index;
                advance = false;
                stopping = true;
                fadeout_left = nest_playback_fx_begin_fadeout();
                break;
            case NEST_PLAYER_CMD_NEXT:
                s_player.want_index = (index + 1) % track_count();
                advance = false;
                stopping = true;
                fadeout_left = nest_playback_fx_begin_fadeout();
                break;
            case NEST_PLAYER_CMD_PREV:
                s_player.want_index = (index == 0) ? track_count() - 1 : index - 1;
                advance = false;
                stopping = true;
                fadeout_left = nest_playback_fx_begin_fadeout();
                break;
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
                /* T49: re-arm fade-in after the pause/reopen. */
                nest_playback_fx_begin(info.sample_rate);
                set_state(NEST_PLAYER_STATE_PLAYING, index,
                          (uint32_t)(frames_played / info.sample_rate), s_player.dur_s);
                break;
            }
            default:
                goto out;
            }
        }

        size_t frame_bytes = info.block_align;
        size_t max_input = (NEST_PLAYER_WAV_CHUNK / frame_bytes) * frame_bytes;
        size_t want = info.data_bytes < max_input ? info.data_bytes : max_input;
        size_t got = fread(raw, 1, want, f);
        if (got == 0) {
            break;
        }
        got -= got % frame_bytes;
        info.data_bytes -= got;

        size_t frames = got / frame_bytes;
        size_t samples = frames * info.channels;
        if (info.bits_per_sample == 16) {
            for (size_t i = 0; i < samples; ++i) {
                pcm[i] = (int16_t)((uint16_t)raw[2 * i] | ((uint16_t)raw[2 * i + 1] << 8));
            }
        } else {
            for (size_t i = 0; i < samples; ++i) {
                const size_t p = i * 3;
                int32_t sample = (int32_t)raw[p] | ((int32_t)raw[p + 1] << 8) |
                                 ((int32_t)raw[p + 2] << 16);
                if (sample & 0x00800000) {
                    sample |= ~0x00FFFFFF;
                }
                pcm[i] = (int16_t)(sample >> 8);
            }
        }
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
        }

        /* T49: effects run in place before the ownership-checked write.
         * Normal playback: fade-in then pass-through. Stopping: fade-out. */
        nest_playback_fx_process(pcm, samples / 2);
        if (nest_audio_source_write(NEST_AUDIO_SOURCE_SD, pcm, samples / 2) != ESP_OK) {
            ESP_LOGE(TAG, "source_write failed - stopping track");
            advance = false;
            /* The state has to move too. Leaving it PLAYING made player_task
             * fall straight through to the play below and start the same track
             * again - with the path already gone, every attempt failed the same
             * way, so it replayed in a tight loop. That is what "leaving MUSIC
             * does not stop the music" looked like on the bench, and it is why
             * RHYTHM's handover window kept timing out: nothing ever reached
             * IDLE for it to wait on. */
            set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
            clear_music_energy();
            goto out;
        }
        set_music_energy(pcm_rms_energy_u8(pcm, samples));
        frames_played += samples / 2;
        /* Leave the state where the command put it while the tail ramps out:
         * a stop is already IDLE, a track switch is still PLAYING.
         *
         * Refreshing it unconditionally undid the stop - it flipped IDLE back to
         * PLAYING for the length of the ramp, which (a) made
         * nest_player_get_state() report PLAYING to RHYTHM's handover window,
         * the very thing that waits on IDLE before asking for the mic, and
         * (b) sent every normal stop through the safety net in player_task,
         * printing "ended without a request" for a stop that worked. */
        if (s_player.state == NEST_PLAYER_STATE_PLAYING) {
            set_state(NEST_PLAYER_STATE_PLAYING, index,
                      (uint32_t)(frames_played / info.sample_rate), s_player.dur_s);
        }

        if (stopping) {
            size_t wrote = samples / 2;
            if (wrote >= fadeout_left) {
                goto out;
            }
            fadeout_left -= wrote;
        }
    }

out:
    nest_playback_fx_end();
    (void)nest_audio_source_close(NEST_AUDIO_SOURCE_SD);
    heap_caps_free(raw);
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

        /* Park while idle: nothing to decode until a command arrives.
         *
         * Reaching the play below requires a command that actually asks for
         * playback. That was not always true - the old form only blocked when
         * no command was pending, so anything left in the queue fell straight
         * through and replayed the current track. A stop therefore restarted
         * the track about 1 ms later, and on hardware it looked exactly like
         * "leaving MUSIC does not stop the music": the arbiter had just
         * released the path, so the replay succeeded immediately. Swiping to
         * RHYTHM only looked correct by accident - there the path was already
         * gone, so ensure_sd_source() failed and the replay never started.
         *
         * Natural end-of-track is unaffected: it leaves the state PLAYING (see
         * the advance branch below), which is what keeps a list rolling. Only
         * STOP, the last track, and real failures park here. */
        if (s_player.state == NEST_PLAYER_STATE_IDLE) {
            if (!cmd_pending()) {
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
            } else {
                /* Something is queued but nothing is playing, which means the
                 * previous track ended rather than being asked for: drain it
                 * and park. Falling through here is the bug fixed above. */
                player_msg_t msg;
                (void)pop_cmd(&msg, 0);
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

        if (!ensure_sd_source()) {
            set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
            continue;
        }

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
        } else if (s_player.want_index == index &&
                   s_player.state == NEST_PLAYER_STATE_PLAYING) {
            /* Safety net for every exit that is neither "roll to the next
             * track" nor "a different track was asked for". STOP and the track
             * switches leave want_index pointing somewhere else or the state
             * already parked, so landing here means the track ended on its own:
             * a write failure, a truncated file, a source that went away.
             *
             * Those used to leave the state PLAYING, and this loop - which only
             * parks on IDLE - immediately started the same track again. Parking
             * here is what makes "leaving MUSIC stops the music" hold even when
             * the exit is one we have not enumerated yet. */
            ESP_LOGW(TAG, "track %u ended without a request; parking", (unsigned)index);
            set_state(NEST_PLAYER_STATE_IDLE, index, 0, 0);
            clear_music_energy();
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
 * This stays a resident task rather than something the MUSIC world drives,
 * even though playback now stops on leaving MUSIC (T53 superseded §7.11's
 * first rule). Being resident is still what makes the tail end correct: the
 * task is what notices the state left PLAYING and emits the release frame, so
 * the butterflies stop reacting on their own rather than needing the page to
 * clean up after itself. Pinned to core 0 so it never contends with the decode
 * task on core 1. */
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
