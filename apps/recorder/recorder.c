// Recorder: record from the microphones to the SD card and play it back.
//
// Recordings are 22050 Hz mono 16-bit WAV files in /sdcard/Recordings, named
// after the time they started. The mic shares the I2S bus with the speaker,
// so it is opened in the same format the speaker uses. Writing happens on a
// background task; the UI only reads the level and the length.
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "app_core.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sfx.h"
#include "storage.h"
#include "ui_kit.h"

#define RATE 22050
#define FOLDER STORAGE_ROOT "/Recordings"
#define MIC_GAIN_DB 30.0f
#define READ_SAMPLES 1024
#define MAX_LISTED 60
#define COL_REC 0xE53935

static const char *TAG = "recorder";

static lv_obj_t *s_scr, *s_page, *s_list;
static lv_obj_t *s_time, *s_button, *s_level, *s_status, *s_list_label;
static bool s_on_list;

// Recording state, shared with the writer task
static esp_codec_dev_handle_t s_mic;
static volatile bool s_recording, s_writer_done = true;
static volatile uint32_t s_samples;
static volatile int s_level_pct, s_peak_db = -96;
static FILE *s_file;
static char *s_file_buf; // stdio buffer in PSRAM (a 16 KB malloc would land in internal RAM)
static char s_path[96];

// Recordings list
typedef struct {
    char name[40];
} rec_t;
static rec_t *s_recs;
static int s_rec_count;
static int s_playing = -1, s_armed = -1;
static uint32_t s_armed_at;
static lv_obj_t *s_rec_rows[MAX_LISTED];

static void show_main(void);
static void show_list(void);
static bool back(void);

static void title_clicked(lv_event_t *e)
{
    back();
}

// ---------------------------------------------------------------- WAV + writer

static void wav_header(FILE *f, uint32_t data_bytes)
{
    const uint32_t rate = RATE, byte_rate = RATE * 2, riff = 36 + data_bytes, fmt_len = 16;
    const uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f);
    fwrite(&riff, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmt_len, 4, 1, f);
    fwrite(&pcm, 2, 1, f);
    fwrite(&ch, 2, 1, f);
    fwrite(&rate, 4, 1, f);
    fwrite(&byte_rate, 4, 1, f);
    fwrite(&align, 2, 1, f);
    fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&data_bytes, 4, 1, f);
}

static void writer_task(void *arg)
{
    int16_t *buf = heap_caps_malloc(READ_SAMPLES * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    int peak_all = 0;
    while (buf && s_recording) {
        if (esp_codec_dev_read(s_mic, buf, READ_SAMPLES * sizeof(int16_t)) != ESP_CODEC_DEV_OK) {
            vTaskDelay(1);
            continue;
        }
        int peak = 0;
        for (int i = 0; i < READ_SAMPLES; i++) {
            const int v = abs(buf[i]);
            peak = v > peak ? v : peak;
        }
        peak_all = peak > peak_all ? peak : peak_all;
        // Level meter: -60..0 dBFS -> 0..100
        const float db = peak > 0 ? 20.0f * log10f(peak / 32768.0f) : -96.0f;
        s_level_pct = db < -60 ? 0 : (int)((db + 60) * 100 / 60);
        if (fwrite(buf, sizeof(int16_t), READ_SAMPLES, s_file) != READ_SAMPLES) {
            ESP_LOGE(TAG, "Write failed (card full?)");
            s_recording = false;
            break;
        }
        s_samples += READ_SAMPLES;
    }
    free(buf);
    wav_header(s_file, s_samples * 2);
    fclose(s_file);
    s_file = NULL;
    s_peak_db = peak_all > 0 ? (int)(20.0f * log10f(peak_all / 32768.0f)) : -96;
    s_level_pct = 0;
    ESP_LOGI(TAG, "Saved %s: %.1f s, peak %d dBFS", s_path, s_samples / (float)RATE, s_peak_db);
    s_writer_done = true;
    vTaskDelete(NULL);
}

static bool mic_open(void)
{
    if (s_mic) {
        return true;
    }
    s_mic = bsp_audio_codec_microphone_init();
    if (!s_mic) {
        return false;
    }
    esp_codec_dev_sample_info_t fs = {.sample_rate = RATE, .channel = 1, .bits_per_sample = 16};
    if (esp_codec_dev_open(s_mic, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Could not open the microphone");
        esp_codec_dev_delete(s_mic);
        s_mic = NULL;
        return false;
    }
    esp_codec_dev_set_in_gain(s_mic, MIC_GAIN_DB);
    return true;
}

// Returns NULL on success, or a reason to show.
static const char *record_start(void)
{
    if (!s_writer_done) {
        return "Still saving...";
    }
    if (!storage_ready()) {
        return "Insert an SD card to record";
    }
    if (!storage_mkdirs(FOLDER)) {
        return "Can't create /Recordings";
    }
    if (!mic_open()) {
        return "Microphone not available";
    }
    const time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(s_path, sizeof(s_path), FOLDER "/REC_%Y%m%d_%H%M%S.wav", &tm);
    s_file = fopen(s_path, "wb");
    if (!s_file) {
        return "Can't create the file";
    }
    if (!s_file_buf) {
        s_file_buf = heap_caps_malloc(16 * 1024, MALLOC_CAP_SPIRAM);
    }
    if (s_file_buf) {
        setvbuf(s_file, s_file_buf, _IOFBF, 16 * 1024);
    }
    wav_header(s_file, 0);
    sfx_stop();
    s_samples = 0;
    s_recording = true;
    s_writer_done = false;
    if (xTaskCreate(writer_task, "rec", 5120, NULL, 6, NULL) != pdPASS) {
        s_recording = false;
        s_writer_done = true;
        fclose(s_file);
        unlink(s_path);
        return "Out of memory";
    }
    ESP_LOGI(TAG, "Recording to %s", s_path);
    return NULL;
}

static void record_stop(bool wait)
{
    s_recording = false;
    for (int i = 0; wait && !s_writer_done && i < 100; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ---------------------------------------------------------------- list helpers

static int compare_desc(const void *a, const void *b)
{
    return strcmp(((const rec_t *)b)->name, ((const rec_t *)a)->name); // newest first
}

static void scan_recordings(void)
{
    s_rec_count = 0;
    DIR *d = s_recs && storage_ready() ? opendir(FOLDER) : NULL;
    if (!d) {
        return;
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL && s_rec_count < MAX_LISTED * 4) {
        const size_t n = strlen(de->d_name);
        if (de->d_name[0] != '.' && n > 4 && n < sizeof(s_recs[0].name) && strcasecmp(de->d_name + n - 4, ".wav") == 0) {
            strlcpy(s_recs[s_rec_count++].name, de->d_name, sizeof(s_recs[0].name));
        }
    }
    closedir(d);
    qsort(s_recs, s_rec_count, sizeof(rec_t), compare_desc);
}

// "REC_20261214_224105.wav" -> "14 Dec 22:41"
static void pretty_name(const char *file, char *buf, size_t size)
{
    struct tm tm = {0};
    if (sscanf(file, "REC_%4d%2d%2d_%2d%2d%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min,
               &tm.tm_sec) == 6) {
        tm.tm_year -= 1900;
        tm.tm_mon -= 1;
        strftime(buf, size, "%d %b  %H:%M", &tm);
    } else {
        strlcpy(buf, file, size);
    }
}

static void format_ms(uint32_t ms, char *buf, size_t size)
{
    const unsigned s = ms / 1000;
    snprintf(buf, size, "%u:%02u", s / 60, s % 60);
}

static void rec_path(int i, char *buf, size_t size)
{
    snprintf(buf, size, FOLDER "/%s", s_recs[i].name);
}

// ---------------------------------------------------------------- main page

static void style_button(void)
{
    // A red circle to record, a rounded square to stop
    const int d = s_recording ? 84 : 140;
    lv_obj_set_size(s_button, d, d);
    lv_obj_set_style_radius(s_button, s_recording ? 22 : LV_RADIUS_CIRCLE, 0);
    lv_obj_center(s_button);
}

static void record_clicked(lv_event_t *e)
{
    if (s_recording) {
        record_stop(false);
        lv_label_set_text(s_status, "Saving...");
    } else {
        const char *err = record_start();
        lv_label_set_text(s_status, err ? err : "Recording");
        lv_obj_set_style_text_color(s_status, lv_color_hex(err ? UI_COL_WARN : COL_REC), 0);
    }
    style_button();
}

static void list_clicked(lv_event_t *e)
{
    show_list();
}

static void begin(const char *title, bool sub)
{
    if (s_page) {
        lv_obj_delete_async(s_page);
    }
    s_time = s_button = s_level = s_status = s_list_label = NULL;
    memset(s_rec_rows, 0, sizeof(s_rec_rows));
    s_page = ui_page(s_scr, title, sub ? title_clicked : NULL, sub ? &s_list : NULL);
    s_on_list = sub;
}

static void show_main(void)
{
    begin("Recorder", false);

    s_time = ui_label(s_page, "0:00", &lv_font_montserrat_48, 0xFFFFFF);
    lv_obj_align(s_time, LV_ALIGN_CENTER, 0, -128);

    s_level = lv_arc_create(s_page);
    lv_obj_set_size(s_level, 210, 210);
    lv_obj_center(s_level);
    lv_obj_remove_flag(s_level, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_rotation(s_level, 270);
    lv_arc_set_bg_angles(s_level, 0, 360);
    lv_arc_set_range(s_level, 0, 100);
    lv_arc_set_value(s_level, 0);
    lv_obj_set_style_arc_width(s_level, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_level, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_level, lv_color_hex(0x2A2A2A), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_level, lv_color_hex(COL_REC), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_level, LV_OPA_TRANSP, LV_PART_KNOB);

    s_button = lv_obj_create(s_page);
    lv_obj_remove_style_all(s_button);
    lv_obj_set_style_bg_color(s_button, lv_color_hex(COL_REC), 0);
    lv_obj_set_style_bg_opa(s_button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_button, lv_color_hex(0xFF6F60), LV_STATE_PRESSED);
    lv_obj_add_flag(s_button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_button, record_clicked, LV_EVENT_CLICKED, NULL);
    style_button();

    s_status = ui_label(s_page, "Tap to record", &lv_font_montserrat_20, UI_COL_DIM);
    lv_obj_align(s_status, LV_ALIGN_CENTER, 0, 128);

    lv_obj_t *b = lv_obj_create(s_page);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 220, 50);
    lv_obj_set_style_radius(b, 25, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(UI_COL_ROW), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x333333), LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(b, LV_ALIGN_CENTER, 0, 176);
    lv_obj_add_event_cb(b, list_clicked, LV_EVENT_CLICKED, NULL);
    s_list_label = ui_label(b, LV_SYMBOL_LIST "  Recordings", &lv_font_montserrat_20, 0xFFFFFF);
    lv_obj_center(s_list_label);
}

// ---------------------------------------------------------------- list page

static void rec_clicked(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    char path[96];
    rec_path(i, path, sizeof(path));
    if (s_armed == i) {
        // Second tap after a long press: delete
        sfx_stop();
        unlink(path);
        s_armed = -1;
        s_playing = -1;
        scan_recordings();
        show_list();
        return;
    }
    if (s_playing == i && sfx_file_playing()) {
        sfx_stop();
        s_playing = -1;
    } else {
        sfx_play_file(path, 1);
        s_playing = i;
    }
}

static void rec_long_pressed(lv_event_t *e)
{
    s_armed = (int)(intptr_t)lv_event_get_user_data(e);
    s_armed_at = lv_tick_get();
    lv_indev_wait_release(lv_indev_active()); // so the release isn't also a tap
}

static void show_list(void)
{
    begin("Recordings", true);
    s_playing = -1;
    s_armed = -1;
    scan_recordings();
    if (!storage_ready()) {
        ui_text(s_list, "No SD card", UI_COL_WARN);
        return;
    }
    if (s_rec_count == 0) {
        ui_text(s_list, "No recordings yet", UI_COL_DIM);
        return;
    }
    ui_text(s_list, "Tap to play.  Hold, then tap, to delete.", UI_COL_FAINT);
    const int n = s_rec_count < MAX_LISTED ? s_rec_count : MAX_LISTED;
    for (int i = 0; i < n; i++) {
        char name[32], path[96], len[12] = "";
        pretty_name(s_recs[i].name, name, sizeof(name));
        rec_path(i, path, sizeof(path));
        uint32_t ms;
        if (sfx_wav_info(path, &ms, NULL, NULL)) {
            format_ms(ms, len, sizeof(len));
        }
        s_rec_rows[i] = ui_row(s_list, name, len, rec_clicked, (void *)(intptr_t)i);
        lv_obj_add_event_cb(s_rec_rows[i], rec_long_pressed, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
    }
    if (s_rec_count > n) {
        ui_text(s_list, "Older recordings are in Files", UI_COL_FAINT);
    }
}

static void refresh_list(void)
{
    if (s_armed >= 0 && lv_tick_elaps(s_armed_at) > 3000) {
        s_armed = -1;
    }
    for (int i = 0; i < MAX_LISTED && i < s_rec_count; i++) {
        if (!s_rec_rows[i]) {
            continue;
        }
        lv_obj_t *v = ui_row_value(s_rec_rows[i]);
        char path[96], buf[32];
        if (i == s_armed) {
            lv_label_set_text(v, "Delete?");
            lv_obj_set_style_text_color(v, lv_color_hex(UI_COL_BAD), 0);
        } else if (i == s_playing && sfx_file_playing()) {
            uint32_t pos, len;
            sfx_file_progress(&pos, &len);
            char a[12], b[12];
            format_ms(pos, a, sizeof(a));
            format_ms(len, b, sizeof(b));
            snprintf(buf, sizeof(buf), LV_SYMBOL_PLAY " %s", a);
            lv_label_set_text(v, buf);
            lv_obj_set_style_text_color(v, lv_color_hex(UI_COL_GOOD), 0);
        } else {
            rec_path(i, path, sizeof(path));
            uint32_t ms = 0;
            sfx_wav_info(path, &ms, NULL, NULL);
            format_ms(ms, buf, sizeof(buf));
            if (strcmp(lv_label_get_text(v), buf) != 0) {
                lv_label_set_text(v, buf);
                lv_obj_set_style_text_color(v, lv_color_hex(UI_COL_DIM), 0);
            }
        }
    }
}

// ---------------------------------------------------------------- app

static void tick(lv_timer_t *t)
{
    if (s_on_list) {
        refresh_list();
        return;
    }
    if (!s_time) {
        return;
    }
    char buf[16];
    format_ms(s_samples * 1000ULL / RATE, buf, sizeof(buf));
    lv_label_set_text(s_time, buf);
    lv_arc_set_value(s_level, s_recording ? s_level_pct : 0);
    static bool was_recording;
    if (was_recording && !s_recording) {
        style_button();
    }
    static bool was_saving;
    const bool saving = !s_recording && !s_writer_done;
    if (was_saving && !saving) {
        lv_label_set_text_fmt(s_status, LV_SYMBOL_OK " Saved %s", buf);
        lv_obj_set_style_text_color(s_status, lv_color_hex(UI_COL_GOOD), 0);
    }
    was_saving = saving;
    was_recording = s_recording;
}

static bool back(void)
{
    if (s_on_list) {
        sfx_stop();
        show_main();
        return true;
    }
    return false; // close the app
}

static void start(lv_obj_t *screen)
{
    s_scr = screen;
    s_page = NULL;
    s_recs = heap_caps_malloc(sizeof(rec_t) * MAX_LISTED * 4, MALLOC_CAP_SPIRAM);
    show_main();
    app_timer_create(tick, 100, NULL);
}

static void stop(void)
{
    record_stop(true); // finish the file before the app goes away
    sfx_stop();
    free(s_recs);
    s_recs = NULL;
    s_page = NULL;
    s_on_list = false;
}

static void glance(char *buf, size_t size)
{
    if (s_recording) {
        snprintf(buf, size, "Recording %u s", (unsigned)(s_samples / RATE));
    } else {
        snprintf(buf, size, storage_mounted() ? "Tap to record" : "Needs SD card");
    }
}

#ifdef APP_SELFTEST
// Records for ms milliseconds without the UI, then plays it back; logs the
// peak level so a dead microphone shows up as about -96 dBFS.
void recorder_selftest(int ms)
{
    const char *err = record_start();
    if (err) {
        ESP_LOGE(TAG, "Self-test: %s", err);
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(ms));
    record_stop(true);
    ESP_LOGI(TAG, "Self-test: peak %d dBFS, %u samples", s_peak_db, (unsigned)s_samples);
    sfx_play_file(s_path, 1);
}
#endif

const app_t app_recorder = {
    .name = "Recorder",
    .icon = LV_SYMBOL_VOLUME_MAX,
    .color = 0xE53935,
    .start = start,
    .stop = stop,
    .glance = glance,
    .back = back,
    .keep_awake = true,
};
