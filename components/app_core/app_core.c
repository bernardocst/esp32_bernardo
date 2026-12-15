#include <stdlib.h>
#include "app_core.h"
#include "ble_link.h"
#include "board_extras.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "bsp/touch.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "net.h"
#include "nvs_flash.h"
#include "panel.h"
#include "sfx.h"
#include "storage.h"
#include "sysconf.h"

// The top (PWR) button is not on a GPIO: the board reads it through the
// TCA9554 IO expander, pin EXIO4. Its resting level is sampled at boot, so
// either polarity works. A long hold still powers the board off (that is the
// AXP2101 PMIC's own behaviour). The bottom (BOOT) button is GPIO0, active low.
// If the expander can't be read, BOOT becomes the home button.
#define HOME_EXIO IO_EXPANDER_PIN_NUM_4
#define BOOT_GPIO GPIO_NUM_0
#define MAX_TIMERS 8
#define POLL_MS 20

// Edge gestures: start within EDGE px of the rim, travel SWIPE px, mostly straight
#define EDGE 44
#define SWIPE 70

static const char *TAG = "app_core";

static lv_obj_t *s_home;
static void (*s_on_home)(const app_t *closed);
static const app_t *s_face; // the watch face: shown at boot and by home
static const app_t *s_app;
static const app_t *s_settings;
static lv_timer_t *s_timers[MAX_TIMERS];
static int s_timer_count;
static esp_io_expander_handle_t s_expander;
static uint32_t s_home_idle;
static lv_indev_t *s_touch;
static bool s_asleep;
static lv_obj_t *s_shield;

static const sfx_note_t SND_SWIPE[] = {{900, 1500, 40, 60, SFX_SQUARE}};

// ---------------------------------------------------------------- display

// Same steps as bsp_display_start(), but with the LVGL draw buffers in internal
// RAM. The BSP puts two 50-line buffers in PSRAM, which makes the SPI driver
// allocate a 46 KB internal DMA bounce buffer for every frame; once Wi-Fi has
// fragmented internal RAM that allocation fails and frames are dropped. Two
// 24-line internal buffers (22 KB each) are allocated once and sent directly.
#define DRAW_LINES 24

static void round_to_even(lv_event_t *e)
{
    // The CO5300 needs areas that start on even and end on odd coordinates
    lv_area_t *a = lv_event_get_param(e);
    a->x1 &= ~1;
    a->y1 &= ~1;
    a->x2 |= 1;
    a->y2 |= 1;
}

static void display_start(void)
{
    const esp_lv_adapter_config_t adapter = ESP_LV_ADAPTER_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(esp_lv_adapter_init(&adapter));

    const bsp_display_config_t panel_cfg = {
        .max_transfer_sz = BSP_LCD_H_RES * DRAW_LINES * BSP_LCD_BITS_PER_PIXEL / 8,
    };
    esp_lcd_panel_handle_t panel;
    esp_lcd_panel_io_handle_t io;
    ESP_ERROR_CHECK(bsp_display_new(&panel_cfg, &panel, &io));

    const esp_lv_adapter_display_config_t disp_cfg = {
        .panel = panel,
        .panel_io = io,
        .profile = {
            .interface = ESP_LV_ADAPTER_PANEL_IF_OTHER,
            .rotation = ESP_LV_ADAPTER_ROTATE_0,
            .hor_res = BSP_LCD_H_RES,
            .ver_res = BSP_LCD_V_RES,
            .buffer_height = DRAW_LINES,
            .use_psram = false,
            .require_double_buffer = true,
        },
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE,
    };
    lv_display_t *disp = esp_lv_adapter_register_display(&disp_cfg);
    assert(disp);
    lv_display_add_event_cb(disp, round_to_even, LV_EVENT_INVALIDATE_AREA, NULL);

    const bsp_display_cfg_t touch_cfg = {.touch_flags = {.swap_xy = 0, .mirror_x = 1, .mirror_y = 1}};
    esp_lcd_touch_handle_t tp;
    ESP_ERROR_CHECK(bsp_touch_new(&touch_cfg, &tp));
    const esp_lv_adapter_touch_config_t touch = ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(disp, tp);
    esp_lv_adapter_register_touch(&touch);

    ESP_ERROR_CHECK(esp_lv_adapter_start());
}

// ---------------------------------------------------------------- init

void app_core_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    board_extras_init(bsp_i2c_get_handle());
    sysconf_init();
    if (sfx_init(sysconf_get()->volume) != ESP_OK) {
        ESP_LOGW(TAG, "Speaker not available");
    }

    s_expander = bsp_io_expander_init();
    if (s_expander && esp_io_expander_set_dir(s_expander, HOME_EXIO, IO_EXPANDER_INPUT) == ESP_OK &&
        esp_io_expander_get_level(s_expander, HOME_EXIO, &s_home_idle) == ESP_OK) {
        ESP_LOGI(TAG, "Home button: PWR (EXIO4), idle level %d", s_home_idle ? 1 : 0);
    } else {
        s_expander = NULL;
        ESP_LOGW(TAG, "IO expander not available, using BOOT as the home button");
    }
    const gpio_config_t btn = {
        .pin_bit_mask = 1ULL << BOOT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn);

    display_start();
    bsp_display_brightness_set(sysconf_get()->brightness);

    storage_init();
    net_init();
    ble_link_init();
    ESP_LOGI(TAG, "Ready, %u KB internal RAM free", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
}

// ---------------------------------------------------------------- screen sleep

static void delete_shield(void)
{
    if (s_shield) {
        lv_obj_delete_async(s_shield);
        s_shield = NULL;
    }
}

static void wake(void)
{
    if (!s_asleep) {
        return;
    }
    s_asleep = false;
    bsp_display_brightness_set(sysconf_get()->brightness);
    lv_display_trigger_activity(NULL);
    ESP_LOGI(TAG, "Screen on");
}

// While asleep an invisible object covers everything, so the touch that wakes
// the screen is not also a tap on whatever is underneath.
static void shield_event(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        wake();
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        delete_shield();
    }
}

static void sleep_screen(void)
{
    if (s_asleep) {
        return;
    }
    panel_close();
    s_asleep = true;
    bsp_display_brightness_set(0);
    if (s_face && !s_app) {
        app_open(s_face); // wake up on the face, not the app ring
    }
    if (!s_shield) {
        s_shield = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(s_shield);
        lv_obj_set_size(s_shield, LV_PCT(100), LV_PCT(100));
        lv_obj_add_flag(s_shield, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_shield, shield_event, LV_EVENT_ALL, NULL);
    }
    ESP_LOGI(TAG, "Screen off");
}

static void check_sleep(void)
{
    const int timeout = sysconf_get()->screen_timeout;
    if (s_asleep || timeout <= 0 || (s_app && s_app->keep_awake)) {
        return;
    }
    if (lv_display_get_inactive_time(NULL) > (uint32_t)timeout * 1000) {
        sleep_screen();
    }
}

// ---------------------------------------------------------------- actions

static void ui_sound(const sfx_note_t *n, size_t count)
{
    if (sysconf_get()->ui_sounds) {
        sfx_play(n, count, 0);
    }
}

static void close_app(bool notify);

// Three levels: the face (home), the app ring, and an app.
static bool at_face(void)
{
    return s_face && s_app == s_face;
}

static void show_face(void)
{
    if (!s_face || at_face()) {
        return;
    }
    close_app(false);
    app_open(s_face);
}

static void show_ring(void)
{
    if (at_face()) {
        close_app(true); // the launcher animates in
    }
}

static bool has_somewhere_to_go(void)
{
    return panel_is_open() || !at_face();
}

static void go_back(void)
{
    if (panel_is_open()) {
        panel_close();
    } else if (at_face()) {
        // nothing behind the face
    } else if (s_app && !(s_app->back && s_app->back())) {
        app_close(); // to the ring, where the app was opened from
    } else if (!s_app) {
        show_face();
    }
}

// Home: from an app or the ring go to the face; from the face open the ring
static void go_home(void)
{
    if (panel_is_open()) {
        panel_close();
    } else if (!s_face) {
        if (s_app) {
            app_close();
        }
    } else if (at_face()) {
        show_ring();
    } else {
        show_face();
    }
}

// ---------------------------------------------------------------- buttons

static bool home_down(void)
{
    if (s_expander) {
        uint32_t level = 0;
        if (esp_io_expander_get_level(s_expander, HOME_EXIO, &level) != ESP_OK) {
            return false;
        }
        return level != s_home_idle;
    }
    return gpio_get_level(BOOT_GPIO) == 0;
}

static bool panel_button_down(void)
{
    return s_expander && gpio_get_level(BOOT_GPIO) == 0;
}

static void poll_buttons(void)
{
    static bool home_was, panel_was;
    const bool home = home_down();
    const bool panel = panel_button_down();

    if (home && !home_was) {
        lv_display_trigger_activity(NULL);
        if (s_asleep) {
            wake();
            delete_shield();
        } else if (!s_face && !panel_is_open() && !s_app) {
            sleep_screen(); // no face: at the launcher the button turns the screen off
        } else {
            go_home();
        }
    }
    if (panel && !panel_was) {
        lv_display_trigger_activity(NULL);
        if (s_asleep) {
            wake();
            delete_shield();
        } else {
            panel_toggle();
        }
    }
    home_was = home;
    panel_was = panel;
}

// ---------------------------------------------------------------- gestures

typedef enum { EDGE_NONE, EDGE_LEFT, EDGE_TOP, EDGE_BOTTOM } edge_t;

static void poll_gesture(void)
{
    static bool was_down;
    static edge_t edge;
    static lv_point_t start;

    if (!s_touch) {
        return;
    }
    const bool down = lv_indev_get_state(s_touch) == LV_INDEV_STATE_PRESSED;
    lv_point_t p;
    lv_indev_get_point(s_touch, &p);

    if (down && !was_down) {
        start = p;
        const int32_t h = lv_display_get_vertical_resolution(NULL);
        edge = EDGE_NONE;
        if (!s_asleep) {
            if (p.x < EDGE) {
                edge = EDGE_LEFT;
            } else if (p.y < EDGE) {
                edge = EDGE_TOP;
            } else if (p.y > h - EDGE) {
                edge = EDGE_BOTTOM;
            }
        }
    }
    was_down = down;
    if (!down || edge == EDGE_NONE) {
        return;
    }

    const int32_t dx = p.x - start.x, dy = p.y - start.y;
    edge_t fired = EDGE_NONE;
    if (edge == EDGE_LEFT && dx > SWIPE && dx > 2 * abs(dy)) {
        fired = EDGE_LEFT;
    } else if (edge == EDGE_TOP && dy > SWIPE && dy > 2 * abs(dx)) {
        fired = EDGE_TOP;
    } else if (edge == EDGE_BOTTOM && -dy > SWIPE && -dy > 2 * abs(dx)) {
        fired = EDGE_BOTTOM;
    }
    if (fired == EDGE_NONE) {
        return;
    }
    edge = EDGE_NONE;
    lv_indev_wait_release(s_touch); // whatever was under the finger gets PRESS_LOST

    if (fired == EDGE_LEFT) {
        if (has_somewhere_to_go()) {
            ui_sound(SND_SWIPE, 1);
        }
        go_back();
    } else if (fired == EDGE_TOP) {
        panel_open();
    } else {
        ui_sound(SND_SWIPE, 1);
        go_home();
    }
}

static void poll(lv_timer_t *t)
{
    poll_buttons();
    poll_gesture();
    check_sleep();
}

// ---------------------------------------------------------------- apps

void app_core_start(lv_obj_t *home_screen, void (*on_home)(const app_t *closed))
{
    s_home = home_screen;
    s_on_home = on_home;
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) {
        if (lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER) {
            s_touch = i;
            break;
        }
    }
    lv_screen_load(home_screen);
    lv_timer_create(poll, POLL_MS, NULL);
}

void app_core_home(void)
{
    go_home();
}

void app_core_set_face(const app_t *face)
{
    s_face = face;
    if (face && !s_app) {
        app_open(face);
    }
}

void app_core_set_settings_app(const app_t *app)
{
    s_settings = app;
}

const app_t *app_core_settings_app(void)
{
    return s_settings;
}

bool app_core_panel_open(void)
{
    return panel_is_open();
}

void app_core_panel_toggle(void)
{
    panel_toggle();
}

static void on_app_screen_deleted(lv_event_t *e)
{
    const app_t *app = lv_event_get_user_data(e);
    if (app->stop) {
        app->stop();
    }
    ESP_LOGI(TAG, "Closed %s", app->name);
}

void app_open(const app_t *app)
{
    if (!app || s_app == app) {
        return;
    }
    if (at_face()) {
        close_app(false); // apps open over the face's place, not on top of it
    }
    if (s_app) {
        return;
    }
    ESP_LOGI(TAG, "Opening %s", app->name);
    s_app = app;

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(scr, on_app_screen_deleted, LV_EVENT_DELETE, (void *)app);
    app->start(scr);
    lv_screen_load(scr);
}

static void close_app(bool notify)
{
    if (!s_app) {
        return;
    }
    for (int i = 0; i < s_timer_count; i++) {
        lv_timer_delete(s_timers[i]);
    }
    s_timer_count = 0;
    const app_t *closed = s_app;
    s_app = NULL;
    // Deleting the app's screen also calls its stop()
    lv_screen_load_anim(s_home, LV_SCREEN_LOAD_ANIM_NONE, 0, 0, true);
    if (notify && s_on_home) {
        s_on_home(closed);
    }
}

void app_close(void)
{
    close_app(true);
}

void app_switch(const app_t *app)
{
    if (!app || s_app == app) {
        return;
    }
    close_app(false);
    app_open(app);
}

const app_t *app_current(void)
{
    return s_app;
}

lv_timer_t *app_timer_create(lv_timer_cb_t cb, uint32_t period_ms, void *user_data)
{
    lv_timer_t *t = lv_timer_create(cb, period_ms, user_data);
    if (s_timer_count < MAX_TIMERS) {
        s_timers[s_timer_count++] = t;
    } else {
        ESP_LOGE(TAG, "Too many app timers; this one will not be cleaned up");
    }
    return t;
}
