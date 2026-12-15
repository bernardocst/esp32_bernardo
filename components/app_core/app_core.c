#include <sys/time.h>
#include "app_core.h"
#include "board_extras.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "sfx.h"

// Home is the top (PWR) button. It is not on a GPIO: the board reads it through
// the TCA9554 IO expander, pin EXIO4. Its resting level is sampled at boot, so
// either polarity works. A long hold still powers the board off (that is the
// AXP2101 PMIC's own behaviour). If the expander can't be read, the BOOT
// button (GPIO0, active low) is used instead.
#define HOME_EXIO IO_EXPANDER_PIN_NUM_4
#define FALLBACK_GPIO GPIO_NUM_0
#define MAX_TIMERS 8

static const char *TAG = "app_core";

static lv_obj_t *s_home;
static void (*s_on_home)(void);
static const app_t *s_app;
static lv_timer_t *s_timers[MAX_TIMERS];
static int s_timer_count;
static esp_io_expander_handle_t s_expander;
static uint32_t s_home_idle;

void app_core_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    board_extras_init(bsp_i2c_get_handle());
    struct tm tm;
    if (board_rtc_get(&tm) == ESP_OK && tm.tm_year >= 125) {
        struct timeval tv = {.tv_sec = mktime(&tm)};
        settimeofday(&tv, NULL);
    }
    if (sfx_init(70) != ESP_OK) {
        ESP_LOGW(TAG, "Speaker not available");
    }

    s_expander = bsp_io_expander_init();
    if (s_expander && esp_io_expander_set_dir(s_expander, HOME_EXIO, IO_EXPANDER_INPUT) == ESP_OK &&
        esp_io_expander_get_level(s_expander, HOME_EXIO, &s_home_idle) == ESP_OK) {
        ESP_LOGI(TAG, "Home button: PWR (EXIO4), idle level %d", s_home_idle ? 1 : 0);
    } else {
        s_expander = NULL;
        ESP_LOGW(TAG, "IO expander not available, using BOOT as the home button");
        const gpio_config_t btn = {
            .pin_bit_mask = 1ULL << FALLBACK_GPIO,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        gpio_config(&btn);
    }

    bsp_display_start();
}

static bool home_pressed(void)
{
    if (s_expander) {
        uint32_t level = 0;
        if (esp_io_expander_get_level(s_expander, HOME_EXIO, &level) != ESP_OK) {
            return false;
        }
        return level != s_home_idle;
    }
    return gpio_get_level(FALLBACK_GPIO) == 0;
}

static void poll_home(lv_timer_t *t)
{
    static bool was_down;
    const bool down = home_pressed();
    if (down && !was_down) {
        ESP_LOGI(TAG, "Home button pressed");
        if (s_app) {
            app_close();
        }
    }
    was_down = down;
}

void app_core_start(lv_obj_t *home_screen, void (*on_home)(void))
{
    s_home = home_screen;
    s_on_home = on_home;
    lv_screen_load(home_screen);
    lv_timer_create(poll_home, 30, NULL);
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
    if (s_app || !app) {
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

void app_close(void)
{
    if (!s_app) {
        return;
    }
    for (int i = 0; i < s_timer_count; i++) {
        lv_timer_delete(s_timers[i]);
    }
    s_timer_count = 0;
    s_app = NULL;
    // Deleting the app's screen also calls its stop()
    lv_screen_load_anim(s_home, LV_SCREEN_LOAD_ANIM_NONE, 0, 0, true);
    if (s_on_home) {
        s_on_home();
    }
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
