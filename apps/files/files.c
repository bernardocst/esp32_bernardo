// Files: browse the SD card.
//
// Folders open, files show their size and date; WAV files play through the
// speaker, text files can be read, and anything can be deleted (tap twice).
// Back (title tap or swipe from the left edge) goes up one level.
// Folders are listed 40 entries at a time: every LVGL object takes internal
// RAM, so a folder of thousands of files must not become thousands of rows.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "app_core.h"
#include "esp_heap_caps.h"
#include "sfx.h"
#include "storage.h"
#include "ui_kit.h"

#define PAGE_SIZE 40
#define MAX_ENTRIES 1000
#define VIEW_BYTES 3000

typedef struct {
    char name[96];
    bool dir;
    uint32_t size;
} entry_t;

typedef enum { VIEW_DIR, VIEW_FILE, VIEW_TEXT } view_t;

static lv_obj_t *s_scr, *s_page, *s_list;
static view_t s_view;
static char s_dir[256];     // folder being shown
static char s_file[256];    // file being shown (VIEW_FILE / VIEW_TEXT)
static entry_t *s_entries;  // PSRAM
static int s_count, s_first; // entries in the folder, first one shown
static bool s_truncated;
static lv_obj_t *s_play_label, *s_delete_label, *s_status;
static uint32_t s_delete_armed_at;

static void show_dir(void);
static void show_file(const char *name);
static bool back(void);

static void title_clicked(lv_event_t *e)
{
    back();
}

// ---------------------------------------------------------------- helpers

static void begin(const char *title, bool can_go_back)
{
    if (s_page) {
        lv_obj_delete_async(s_page); // may be called from an event inside it
    }
    s_play_label = s_delete_label = s_status = NULL;
    s_delete_armed_at = 0;
    s_page = ui_page(s_scr, title, can_go_back ? title_clicked : NULL, &s_list);
}

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static bool has_ext(const char *name, const char *const *exts)
{
    const char *dot = strrchr(name, '.');
    if (!dot) {
        return false;
    }
    for (; *exts; exts++) {
        if (strcasecmp(dot + 1, *exts) == 0) {
            return true;
        }
    }
    return false;
}

static const char *const TEXT_EXT[] = {"txt", "md", "csv", "json", "log", "ini", "cfg", "conf", "xml", "html",
                                       "htm", "c", "h", "py", "js", "yml", "yaml", NULL};
static const char *const AUDIO_EXT[] = {"wav", "mp3", "ogg", "flac", "m4a", "aac", NULL};
static const char *const IMAGE_EXT[] = {"png", "jpg", "jpeg", "bmp", "gif", NULL};

static const char *icon_for(const entry_t *e)
{
    if (e->dir) return LV_SYMBOL_DIRECTORY;
    if (has_ext(e->name, AUDIO_EXT)) return LV_SYMBOL_AUDIO;
    if (has_ext(e->name, IMAGE_EXT)) return LV_SYMBOL_IMAGE;
    if (has_ext(e->name, TEXT_EXT)) return LV_SYMBOL_FILE;
    return LV_SYMBOL_FILE;
}

static int compare(const void *a, const void *b)
{
    const entry_t *x = a, *y = b;
    if (x->dir != y->dir) {
        return x->dir ? -1 : 1; // folders first
    }
    return strcasecmp(x->name, y->name);
}

static void read_dir(void)
{
    s_count = 0;
    s_truncated = false;
    DIR *d = opendir(s_dir);
    if (!d) {
        return;
    }
    struct dirent *de;
    char path[384];
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') {
            continue; // hidden files, and macOS's ._ files
        }
        if (s_count == MAX_ENTRIES) {
            s_truncated = true;
            break;
        }
        entry_t *e = &s_entries[s_count++];
        strlcpy(e->name, de->d_name, sizeof(e->name));
        e->dir = de->d_type == DT_DIR;
        e->size = 0;
        if (!e->dir) {
            struct stat st;
            if (snprintf(path, sizeof(path), "%s/%s", s_dir, de->d_name) < (int)sizeof(path) && stat(path, &st) == 0) {
                e->size = st.st_size;
            }
        }
    }
    closedir(d);
    qsort(s_entries, s_count, sizeof(entry_t), compare);
}

static void format_ms(uint32_t ms, char *buf, size_t size)
{
    const unsigned s = ms / 1000;
    snprintf(buf, size, "%u:%02u", s / 60, s % 60);
}

// ---------------------------------------------------------------- folder view

static void entry_clicked(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_count) {
        return;
    }
    if (s_entries[i].dir) {
        const size_t len = strlen(s_dir);
        if (snprintf(s_dir + len, sizeof(s_dir) - len, "/%s", s_entries[i].name) >= (int)(sizeof(s_dir) - len)) {
            s_dir[len] = '\0'; // too deep to open
            return;
        }
        s_first = 0;
        read_dir();
        show_dir();
    } else {
        show_file(s_entries[i].name);
    }
}

static void more_clicked(lv_event_t *e)
{
    s_first += (int)(intptr_t)lv_event_get_user_data(e);
    show_dir();
}

static void retry_clicked(lv_event_t *e)
{
    read_dir();
    show_dir();
}

static void show_dir(void)
{
    const bool root = strcmp(s_dir, STORAGE_ROOT) == 0;
    begin(root ? "SD card" : base_name(s_dir), !root);
    s_view = VIEW_DIR;

    if (!storage_ready()) {
        ui_text(s_list, "No SD card found", UI_COL_WARN);
        ui_text(s_list, "Insert a FAT32 or exFAT microSD card", UI_COL_FAINT);
        ui_button(s_list, LV_SYMBOL_REFRESH "  Try again", 0x546E7A, retry_clicked, NULL);
        return;
    }
    if (root) {
        uint64_t total, free;
        if (storage_space(&total, &free)) {
            char t[16], f[16], line[48];
            storage_format_size(total, t, sizeof(t));
            storage_format_size(free, f, sizeof(f));
            snprintf(line, sizeof(line), "%s free of %s", f, t);
            ui_text(s_list, line, UI_COL_FAINT);
        }
    }
    if (s_count == 0) {
        ui_text(s_list, "Empty folder", UI_COL_DIM);
        return;
    }
    if (s_first > 0) {
        ui_button(s_list, LV_SYMBOL_UP "  Previous", 0x37474F, more_clicked, (void *)(intptr_t)-PAGE_SIZE);
    }
    const int end = s_first + PAGE_SIZE < s_count ? s_first + PAGE_SIZE : s_count;
    for (int i = s_first; i < end; i++) {
        const entry_t *e = &s_entries[i];
        char text[112], value[16] = "";
        snprintf(text, sizeof(text), "%s  %s", icon_for(e), e->name);
        if (e->dir) {
            strlcpy(value, LV_SYMBOL_RIGHT, sizeof(value));
        } else {
            storage_format_size(e->size, value, sizeof(value));
        }
        ui_row(s_list, text, value, entry_clicked, (void *)(intptr_t)i);
    }
    if (end < s_count) {
        char buf[40];
        snprintf(buf, sizeof(buf), LV_SYMBOL_DOWN "  Next (%d more)", s_count - end);
        ui_button(s_list, buf, 0x37474F, more_clicked, (void *)(intptr_t)PAGE_SIZE);
    } else if (s_truncated) {
        ui_text(s_list, "Only the first 1000 entries are listed", UI_COL_FAINT);
    }
}

// ---------------------------------------------------------------- file view

static void refresh_file(lv_timer_t *t)
{
    if (s_view != VIEW_FILE) {
        return;
    }
    if (s_play_label) {
        if (sfx_file_playing()) {
            uint32_t pos, len;
            sfx_file_progress(&pos, &len);
            char a[12], b[12];
            format_ms(pos, a, sizeof(a));
            format_ms(len, b, sizeof(b));
            lv_label_set_text_fmt(s_play_label, LV_SYMBOL_STOP "  %s / %s", a, b);
        } else {
            lv_label_set_text(s_play_label, LV_SYMBOL_PLAY "  Play");
        }
    }
    if (s_delete_label && s_delete_armed_at && lv_tick_elaps(s_delete_armed_at) > 3000) {
        s_delete_armed_at = 0;
        lv_label_set_text(s_delete_label, LV_SYMBOL_TRASH "  Delete");
    }
}

static void play_clicked(lv_event_t *e)
{
    if (sfx_file_playing()) {
        sfx_stop();
    } else {
        sfx_play_file(s_file, 1);
    }
    refresh_file(NULL);
}

static void view_text(lv_event_t *e);

static void delete_clicked(lv_event_t *e)
{
    if (!s_delete_armed_at) {
        s_delete_armed_at = lv_tick_get();
        lv_label_set_text(s_delete_label, "Tap again to delete");
        return;
    }
    sfx_stop();
    struct stat st;
    const bool is_dir = stat(s_file, &st) == 0 && S_ISDIR(st.st_mode);
    if ((is_dir ? rmdir(s_file) : unlink(s_file)) != 0) {
        s_delete_armed_at = 0;
        lv_label_set_text(s_delete_label, LV_SYMBOL_TRASH "  Delete");
        lv_label_set_text(s_status, is_dir ? "Only empty folders can be deleted" : "Could not delete");
        lv_obj_set_style_text_color(s_status, lv_color_hex(UI_COL_BAD), 0);
        return;
    }
    read_dir();
    if (s_first >= s_count) {
        s_first = s_count > PAGE_SIZE ? s_count - PAGE_SIZE : 0;
    }
    show_dir();
}

static void show_file(const char *name)
{
    if (snprintf(s_file, sizeof(s_file), "%s/%s", s_dir, name) >= (int)sizeof(s_file)) {
        return; // path too long to open
    }
    begin(name, true);
    s_view = VIEW_FILE;

    struct stat st;
    if (stat(s_file, &st) != 0) {
        ui_text(s_list, "File not found", UI_COL_BAD);
        return;
    }
    char size[16], date[32];
    storage_format_size(st.st_size, size, sizeof(size));
    struct tm tm;
    localtime_r(&st.st_mtime, &tm);
    strftime(date, sizeof(date), "%d %b %Y  %H:%M", &tm);
    lv_obj_t *n = ui_text(s_list, name, 0xFFFFFF);
    lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    ui_text(s_list, size, UI_COL_DIM);
    ui_text(s_list, date, UI_COL_FAINT);

    uint32_t len_ms;
    int rate, ch;
    if (has_ext(name, AUDIO_EXT)) {
        if (sfx_wav_info(s_file, &len_ms, &rate, &ch)) {
            char info[48], d[12];
            format_ms(len_ms, d, sizeof(d));
            snprintf(info, sizeof(info), "%s, %d Hz %s", d, rate, ch == 1 ? "mono" : "stereo");
            ui_text(s_list, info, UI_COL_FAINT);
            s_play_label = ui_button(s_list, "", 0x1E88E5, play_clicked, NULL);
        } else {
            ui_text(s_list, "Only 16-bit WAV files can be played", UI_COL_FAINT);
        }
    }
    if (has_ext(name, TEXT_EXT)) {
        ui_button(s_list, LV_SYMBOL_EYE_OPEN "  View", 0x546E7A, view_text, NULL);
    }
    s_delete_label = ui_button(s_list, LV_SYMBOL_TRASH "  Delete", 0x8E2B2B, delete_clicked, NULL);
    s_status = ui_text(s_list, "", UI_COL_DIM);
    refresh_file(NULL);
}

// ---------------------------------------------------------------- text view

static void view_text(lv_event_t *e)
{
    char *buf = heap_caps_malloc(VIEW_BYTES + 32, MALLOC_CAP_SPIRAM);
    if (!buf) {
        return;
    }
    FILE *f = fopen(s_file, "rb");
    size_t n = f ? fread(buf, 1, VIEW_BYTES, f) : 0;
    const bool more = f && fgetc(f) != EOF;
    if (f) {
        fclose(f);
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == '\0' || buf[i] == '\r') {
            buf[i] = ' ';
        }
    }
    strcpy(buf + n, more ? "\n\n..." : "");

    begin(base_name(s_file), true);
    s_view = VIEW_TEXT;
    lv_obj_t *l = ui_label(s_list, buf, &lv_font_montserrat_14, 0xE0E0E0);
    lv_obj_set_width(l, 300);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    free(buf);
}

// ---------------------------------------------------------------- app

static bool back(void)
{
    if (s_view == VIEW_TEXT) {
        show_file(base_name(s_file));
        return true;
    }
    if (s_view == VIEW_FILE) {
        sfx_stop();
        show_dir();
        return true;
    }
    if (strcmp(s_dir, STORAGE_ROOT) == 0) {
        return false; // close the app
    }
    char *slash = strrchr(s_dir, '/');
    *slash = '\0';
    s_first = 0;
    read_dir();
    show_dir();
    return true;
}

static void start(lv_obj_t *screen)
{
    s_scr = screen;
    s_page = NULL;
    s_entries = heap_caps_malloc(sizeof(entry_t) * MAX_ENTRIES, MALLOC_CAP_SPIRAM);
    strlcpy(s_dir, STORAGE_ROOT, sizeof(s_dir));
    s_first = 0;
    s_count = 0;
    if (s_entries && storage_ready()) {
        read_dir();
    }
    show_dir();
    app_timer_create(refresh_file, 250, NULL);
}

static void stop(void)
{
    sfx_stop();
    free(s_entries);
    s_entries = NULL;
    s_page = NULL;
}

static void glance(char *buf, size_t size)
{
    uint64_t total, free;
    if (storage_space(&total, &free)) {
        char f[16];
        storage_format_size(free, f, sizeof(f));
        snprintf(buf, size, "%s free", f);
    } else {
        snprintf(buf, size, "No SD card");
    }
}

const app_t app_files = {
    .name = "Files",
    .icon = LV_SYMBOL_SD_CARD,
    .color = 0x26A69A,
    .start = start,
    .stop = stop,
    .glance = glance,
    .back = back,
};
