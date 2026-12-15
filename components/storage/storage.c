#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "storage.h"

static const char *TAG = "storage";
static bool s_mounted;
static int64_t s_last_try_us = -10000000;

static bool try_mount(void)
{
    if (s_mounted) {
        return true;
    }
    // Don't hammer the bus when there is no card: at most one try per 2 s
    const int64_t now = esp_timer_get_time();
    if (now - s_last_try_us < 2000000) {
        return false;
    }
    s_last_try_us = now;
    const esp_err_t err = bsp_sdcard_mount();
    s_mounted = err == ESP_OK;
    if (s_mounted) {
        uint64_t total = 0, free = 0;
        storage_space(&total, &free);
        char t[16], f[16];
        storage_format_size(total, t, sizeof(t));
        storage_format_size(free, f, sizeof(f));
        ESP_LOGI(TAG, "SD card %s mounted: %s, %s free", storage_card_name(), t, f);
    } else {
        ESP_LOGW(TAG, "No SD card (%s)", esp_err_to_name(err));
    }
    return s_mounted;
}

void storage_init(void)
{
    try_mount();
}

bool storage_ready(void)
{
    if (s_mounted) {
        // Card pulled out? It stops answering; unmount so a new card can mount
        if (sdmmc_get_status(bsp_sdcard) != ESP_OK) {
            ESP_LOGW(TAG, "SD card gone");
            bsp_sdcard_unmount();
            s_mounted = false;
        }
    }
    return try_mount();
}

bool storage_mounted(void)
{
    return s_mounted;
}

bool storage_space(uint64_t *total_bytes, uint64_t *free_bytes)
{
    if (!s_mounted) {
        return false;
    }
    return esp_vfs_fat_info(STORAGE_ROOT, total_bytes, free_bytes) == ESP_OK;
}

const char *storage_card_name(void)
{
    return s_mounted && bsp_sdcard ? bsp_sdcard->cid.name : "";
}

bool storage_mkdirs(const char *path)
{
    char buf[256];
    strlcpy(buf, path, sizeof(buf));
    for (char *p = buf + strlen(STORAGE_ROOT) + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(buf, 0775);
            *p = '/';
        }
    }
    if (mkdir(buf, 0775) != 0 && errno != EEXIST) {
        return false;
    }
    struct stat st;
    return stat(buf, &st) == 0 && S_ISDIR(st.st_mode);
}

void storage_format_size(uint64_t bytes, char *buf, int size)
{
    if (bytes < 1024) {
        snprintf(buf, size, "%u B", (unsigned)bytes);
    } else if (bytes < 1024 * 1024) {
        snprintf(buf, size, "%.1f KB", bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024 * 1024) {
        snprintf(buf, size, "%.1f MB", bytes / 1048576.0);
    } else {
        snprintf(buf, size, "%.1f GB", bytes / 1073741824.0);
    }
}
