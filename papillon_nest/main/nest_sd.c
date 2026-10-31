/*
 * nest_sd - TF card mount and audio track discovery (SDMMC 1-bit).
 */

#include "nest_sd.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "driver/sdmmc_host.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

static const char *TAG = "nest_sd";

#define NEST_SD_MOUNT_POINT "/sdcard"

/* ESP32-S3-Touch-LCD-1.85C V2 wiring; CS is on TCA9554 EXIO3 and unused. */
#define NEST_SD_PIN_CLK GPIO_NUM_14
#define NEST_SD_PIN_CMD GPIO_NUM_17
#define NEST_SD_PIN_D0 GPIO_NUM_16

typedef struct {
    char name[NEST_SD_NAME_LEN]; /* display name, no path, no extension */
    char path[NEST_SD_NAME_LEN + 16];
    uint32_t size;
} nest_sd_track_t;

typedef struct {
    bool ready;
    size_t count;
    nest_sd_track_t tracks[NEST_SD_MAX_TRACKS];
} nest_sd_state_t;

static nest_sd_state_t s_sd;

/* Sidecars and dotfiles, not tracks.
 *
 * A card that has ever been touched by macOS carries an AppleDouble sidecar
 * next to every copied file - "._Track.mp3" - plus the usual .DS_Store /
 * .Spotlight-V100 / .fseventsd. The sidecar passes the extension test, is a
 * regular file with a non-zero size, and contains no audio at all: the decoder
 * finds no sync word and returns immediately, so the player advances to the
 * next entry in milliseconds.
 *
 * Measured 2026-10-12 on the board: play [1] /sdcard/._ESP32-...mp3 followed
 * 6 ms later by play [0] of the real file, on every loop of the list.
 *
 * Filtered at the scan rather than at the decoder because the track list is
 * what the UI renders and the user scrolls: a phantom entry that "plays" for
 * zero seconds is a UI defect before it is a decode defect. */
static bool is_sidecar_or_dotfile(const char *name)
{
    return name[0] == '.';
}

static bool has_audio_extension(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot) {
        return false;
    }
    char ext[8];
    size_t len = strlen(dot + 1);
    if (len == 0 || len >= sizeof(ext)) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        ext[i] = (char)tolower((unsigned char)dot[1 + i]);
    }
    ext[len] = '\0';
    return strcmp(ext, "mp3") == 0 || strcmp(ext, "wav") == 0;
}

static bool is_appledouble_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        return false;
    }

    uint8_t magic[4] = {0};
    const size_t got = fread(magic, 1, sizeof(magic), file);
    fclose(file);
    return got == sizeof(magic) &&
           magic[0] == 0x00 && magic[1] == 0x05 &&
           magic[2] == 0x16 && magic[3] == 0x07;
}

/* FATFS without LFN yields 8.3 short names; with LFN enabled anything goes.
 * Keep names trimmed to NEST_SD_NAME_LEN-1 chars for the UI. */
static void copy_trimmed(char *dst, size_t dst_len, const char *src)
{
    size_t i = 0;
    for (; src[i] != '\0' && i < dst_len - 1; i++) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

static void scan_root(void)
{
    s_sd.count = 0;
    DIR *dir = opendir(NEST_SD_MOUNT_POINT);
    if (!dir) {
        ESP_LOGW(TAG, "cannot open %s for scanning", NEST_SD_MOUNT_POINT);
        return;
    }

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && s_sd.count < NEST_SD_MAX_TRACKS) {
        if (ent->d_type != DT_REG && ent->d_type != DT_UNKNOWN) {
            continue;
        }
        if (is_sidecar_or_dotfile(ent->d_name)) {
            continue;
        }
        if (!has_audio_extension(ent->d_name)) {
            continue;
        }

        nest_sd_track_t *track = &s_sd.tracks[s_sd.count];
        char full_path[300]; /* mount point + 255-byte FATFS name limit + slack */
        snprintf(full_path, sizeof(full_path), "%s/%s", NEST_SD_MOUNT_POINT, ent->d_name);
        if (strlen(full_path) >= sizeof(track->path)) {
            ESP_LOGD(TAG, "skipping long name: %s", ent->d_name);
            continue;
        }

        struct stat st;
        if (stat(full_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            track->size = (uint32_t)st.st_size;
        } else {
            continue; /* not a regular file */
        }
        if (is_appledouble_file(full_path)) {
            ESP_LOGW(TAG, "skipping AppleDouble sidecar: %s", full_path);
            continue;
        }

        /* Display name: strip extension, replace '_' with ' '. */
        size_t name_len = strlen(ent->d_name);
        const char *dot = strrchr(ent->d_name, '.');
        size_t base_len = dot ? (size_t)(dot - ent->d_name) : name_len;
        if (base_len >= NEST_SD_NAME_LEN) {
            base_len = NEST_SD_NAME_LEN - 1;
        }
        for (size_t i = 0; i < base_len; i++) {
            char c = ent->d_name[i];
            track->name[i] = (c == '_') ? ' ' : c;
        }
        track->name[base_len] = '\0';

        copy_trimmed(track->path, sizeof(track->path), full_path);

        /* T49 diag (temporary): expose each entry's size and leading bytes.
         * A macOS AppleDouble sidecar (magic 00 05 16 07, a few hundred bytes)
         * and a real RIFF/WAVE whose 'data' chunk sits past the 64-byte parse
         * window both make play_wav bail in milliseconds, but need different
         * fixes. Seeing the raw bytes settles which one it is. */
        {
            FILE *df = fopen(full_path, "rb");
            uint8_t head[8] = {0};
            size_t hn = 0;
            if (df) {
                hn = fread(head, 1, sizeof(head), df);
                fclose(df);
            }
            ESP_LOGI(TAG, "track[%u] size=%u head_len=%u bytes=%02x%02x%02x%02x%02x%02x%02x%02x %s",
                     (unsigned)s_sd.count, (unsigned)track->size, (unsigned)hn,
                     head[0], head[1], head[2], head[3],
                     head[4], head[5], head[6], head[7], full_path);
        }
        s_sd.count++;
    }
    closedir(dir);

    ESP_LOGI(TAG, "found %u playable track(s) on the card", (unsigned)s_sd.count);
}

esp_err_t nest_sd_init(void)
{
    memset(&s_sd, 0, sizeof(s_sd));

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    /* 1-bit bus is plenty for MP3 streaming and avoids the expander CS. */
    host.flags &= ~SDMMC_HOST_FLAG_8BIT;
    host.flags &= ~SDMMC_HOST_FLAG_4BIT;

    sdmmc_slot_config_t slot = {
        .clk = NEST_SD_PIN_CLK,
        .cmd = NEST_SD_PIN_CMD,
        .d0 = NEST_SD_PIN_D0,
        .d1 = GPIO_NUM_NC,
        .d2 = GPIO_NUM_NC,
        .d3 = GPIO_NUM_NC,
        .d4 = GPIO_NUM_NC,
        .d5 = GPIO_NUM_NC,
        .d6 = GPIO_NUM_NC,
        .d7 = GPIO_NUM_NC,
        .cd = SDMMC_SLOT_NO_CD,
        .wp = SDMMC_SLOT_NO_WP,
        .width = 1,
        .flags = 0,
    };

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
        .disk_status_check_enable = false,
        .use_one_fat = false,
    };

    sdmmc_card_t *card = NULL;
    esp_err_t ret = esp_vfs_fat_sdmmc_mount(NEST_SD_MOUNT_POINT, &host, &slot, &mount_cfg, &card);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "SD mount failed: %s (no card, or card not FAT32?)", esp_err_to_name(ret));
        return ret;
    }

    sdmmc_card_print_info(stdout, card);
    s_sd.ready = true;
    scan_root();
    return ESP_OK;
}

bool nest_sd_is_ready(void)
{
    return s_sd.ready;
}

size_t nest_sd_track_count(void)
{
    return s_sd.count;
}

const char *nest_sd_track_name(size_t index)
{
    return (index < s_sd.count) ? s_sd.tracks[index].name : "";
}

const char *nest_sd_track_path(size_t index)
{
    return (index < s_sd.count) ? s_sd.tracks[index].path : "";
}

uint32_t nest_sd_track_size(size_t index)
{
    return (index < s_sd.count) ? s_sd.tracks[index].size : 0;
}
