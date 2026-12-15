#include "app_core.h"
#include "board_extras.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "sfx.h"

#define HOME_GPIO GPIO_NUM_0 // the BOOT button, active low
#define MAX_TIMERS 8
#define OPEN_MS 220
#define CLOSE_MS 220

static const char *TAG = "app_core";

static lv_obj_t *s_home;
static void (*s_on_home)(void);
static const app_t *s_app;
static lv_timer_t *s_timers[MAX_TIMERS];
static int s_timer_count;

void app_core_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    board_extras_init(bsp_i2c_get_handle());
    if (sfx_init(70) != ESP_OK) {
        ESP_LOGW(TAG, "Speaker not available");
    }

    const gpio_config_t btn = {
        .pin_bit_mask = 1ULL << HOME_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn);

    bsp_display_start();
}

static void poll_home(lv_timer_t *t)
{
    static bool was_down;
    const bool down = gpio_get_level(HOME_GPIO) == 0;
    if (down && !was_down && s_app) {
        app_close();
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
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_FADE_IN, OPEN_MS, 0, false);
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
    // The app's screen is deleted when the animation ends, which then calls stop()
    lv_screen_load_anim(s_home, LV_SCREEN_LOAD_ANIM_FADE_IN, CLOSE_MS, 0, true);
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
