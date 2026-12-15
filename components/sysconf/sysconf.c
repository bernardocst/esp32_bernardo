#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include "board_extras.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "sfx.h"
#include "sysconf.h"

static const char *TAG = "sysconf";
#define NS "sys"

static const sysconf_tz_t TIMEZONES[] = {
    {"UTC", "UTC0"},
    {"London", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"},
    {"Paris / Berlin", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Athens", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Dubai", "<+04>-4"},
    {"India", "IST-5:30"},
    {"Singapore", "<+08>-8"},
    {"Tokyo", "JST-9"},
    {"Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"Auckland", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
    {"Honolulu", "HST10"},
    {"Los Angeles", "PST8PDT,M3.2.0,M11.1.0"},
    {"Denver", "MST7MDT,M3.2.0,M11.1.0"},
    {"Chicago", "CST6CDT,M3.2.0,M11.1.0"},
    {"New York", "EST5EDT,M3.2.0,M11.1.0"},
    {"Sao Paulo", "<-03>3"},
};
#define TZ_COUNT ((int)(sizeof(TIMEZONES) / sizeof(TIMEZONES[0])))

const int SYSCONF_TIMEOUTS[] = {0, 15, 30, 60, 120, 300};
const int SYSCONF_TIMEOUT_COUNT = sizeof(SYSCONF_TIMEOUTS) / sizeof(SYSCONF_TIMEOUTS[0]);

static const sysconf_t DEFAULTS = {
    .volume = 75,
    .brightness = 80,
    .screen_timeout = 30,
    .tz = 0,
    .ui_sounds = true,
    .boot_sound = true,
    .wifi_on = false,
    .ble_on = false,
};

static sysconf_t s_conf;
static esp_timer_handle_t s_save_timer;
static bool s_time_valid;

// ---------------------------------------------------------------- storage

static void save_now(void *arg)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, "vol", s_conf.volume);
    nvs_set_i32(h, "bright", s_conf.brightness);
    nvs_set_i32(h, "timeout", s_conf.screen_timeout);
    nvs_set_i32(h, "tz", s_conf.tz);
    nvs_set_u8(h, "uisnd", s_conf.ui_sounds);
    nvs_set_u8(h, "bootsnd", s_conf.boot_sound);
    nvs_set_u8(h, "wifi", s_conf.wifi_on);
    nvs_set_u8(h, "ble", s_conf.ble_on);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "Saved");
}

static void save_soon(void)
{
    esp_timer_stop(s_save_timer);
    esp_timer_start_once(s_save_timer, 800 * 1000);
}

static void load(void)
{
    s_conf = DEFAULTS;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t i;
    uint8_t b;
    if (nvs_get_i32(h, "vol", &i) == ESP_OK) s_conf.volume = i;
    if (nvs_get_i32(h, "bright", &i) == ESP_OK) s_conf.brightness = i;
    if (nvs_get_i32(h, "timeout", &i) == ESP_OK) s_conf.screen_timeout = i;
    if (nvs_get_i32(h, "tz", &i) == ESP_OK && i >= 0 && i < TZ_COUNT) s_conf.tz = i;
    if (nvs_get_u8(h, "uisnd", &b) == ESP_OK) s_conf.ui_sounds = b;
    if (nvs_get_u8(h, "bootsnd", &b) == ESP_OK) s_conf.boot_sound = b;
    if (nvs_get_u8(h, "wifi", &b) == ESP_OK) s_conf.wifi_on = b;
    if (nvs_get_u8(h, "ble", &b) == ESP_OK) s_conf.ble_on = b;
    nvs_close(h);
}

// ---------------------------------------------------------------- time

static void apply_tz(void)
{
    setenv("TZ", TIMEZONES[s_conf.tz].posix, 1);
    tzset();
}

// struct tm in UTC -> seconds since 1970 (newlib has no timegm)
static time_t utc_to_epoch(const struct tm *t)
{
    int y = t->tm_year + 1900;
    const int m = t->tm_mon + 1;
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + t->tm_mday - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const long days = (long)era * 146097 + doe - 719468;
    return (time_t)days * 86400 + t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec;
}

void sysconf_set_time(time_t utc)
{
    struct timeval tv = {.tv_sec = utc};
    settimeofday(&tv, NULL);
    struct tm tm;
    gmtime_r(&utc, &tm);
    board_rtc_set(&tm);
    s_time_valid = true;
    ESP_LOGI(TAG, "Time set to %lld (UTC)", (long long)utc);
}

bool sysconf_time_valid(void)
{
    return s_time_valid;
}

static void init_time(void)
{
    struct tm tm;
    if (board_rtc_get(&tm) == ESP_OK && tm.tm_year >= 125) {
        struct timeval tv = {.tv_sec = utc_to_epoch(&tm)};
        settimeofday(&tv, NULL);
        s_time_valid = true;
        return;
    }
    // No valid RTC time: start from when the firmware was built, read as local time
    const esp_app_desc_t *app = esp_app_get_description();
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4] = {0};
    int day = 1, year = 2026, h = 0, m = 0, s = 0;
    sscanf(app->date, "%3s %d %d", mon, &day, &year);
    sscanf(app->time, "%d:%d:%d", &h, &m, &s);
    const char *pos = strstr(months, mon);
    struct tm local = {
        .tm_year = year - 1900,
        .tm_mon = pos ? (int)((pos - months) / 3) : 0,
        .tm_mday = day, .tm_hour = h, .tm_min = m, .tm_sec = s,
        .tm_isdst = -1,
    };
    sysconf_set_time(mktime(&local));
    s_time_valid = false; // a guess until synced or set
    ESP_LOGW(TAG, "RTC not set; using the build time");
}

// ---------------------------------------------------------------- public

void sysconf_init(void)
{
    const esp_timer_create_args_t args = {.callback = save_now, .name = "sysconf_save"};
    esp_timer_create(&args, &s_save_timer);
    load();
    apply_tz();
    init_time();
}

const sysconf_t *sysconf_get(void)
{
    return &s_conf;
}

void sysconf_set_volume(int percent)
{
    s_conf.volume = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
    sfx_set_volume(s_conf.volume);
    save_soon();
}

void sysconf_set_brightness(int percent)
{
    s_conf.brightness = percent < 5 ? 5 : (percent > 100 ? 100 : percent);
    bsp_display_brightness_set(s_conf.brightness);
    save_soon();
}

void sysconf_set_screen_timeout(int seconds)
{
    s_conf.screen_timeout = seconds;
    save_soon();
}

void sysconf_set_tz(int index)
{
    if (index < 0 || index >= TZ_COUNT) {
        return;
    }
    s_conf.tz = index;
    apply_tz();
    save_soon();
}

void sysconf_set_ui_sounds(bool on)
{
    s_conf.ui_sounds = on;
    save_soon();
}

void sysconf_set_boot_sound(bool on)
{
    s_conf.boot_sound = on;
    save_soon();
}

void sysconf_set_wifi(bool on)
{
    s_conf.wifi_on = on;
    save_soon();
}

void sysconf_set_ble(bool on)
{
    s_conf.ble_on = on;
    save_soon();
}

void sysconf_reset(void)
{
    s_conf = DEFAULTS;
    apply_tz();
    sfx_set_volume(s_conf.volume);
    bsp_display_brightness_set(s_conf.brightness);
    save_now(NULL);
}

const sysconf_tz_t *sysconf_timezones(int *count)
{
    *count = TZ_COUNT;
    return TIMEZONES;
}
