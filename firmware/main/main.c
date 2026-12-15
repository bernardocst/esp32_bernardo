// Boot: start the shared hardware, then show the launcher with every app.
// To add an app, create apps/<name>/ (see apps/hello) and list it below.
#include "app_core.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "launcher.h"

extern const app_t app_tiltrush;
extern const app_t app_watchface;
extern const app_t app_paint;
extern const app_t app_level;
extern const app_t app_soundboard;
extern const app_t app_hello;

static const app_t *const APPS[] = {
    &app_tiltrush,
    &app_watchface,
    &app_paint,
    &app_level,
    &app_soundboard,
    &app_hello,
};

#define APP_COUNT (sizeof(APPS) / sizeof(APPS[0]))

#ifdef APP_SELFTEST
// Opens and closes every app twice and logs free memory, to catch crashes and
// leaks in app start/stop code. Build with:  ./run.sh -B build-selftest -DAPP_SELFTEST=1 build flash
#include "esp_heap_caps.h"
#include "esp_log.h"

static void selftest_step(lv_timer_t *t)
{
    static size_t step;
    if (step >= APP_COUNT * 4) {
        ESP_LOGI("selftest", "DONE  internal=%u psram=%u min_internal=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
        lv_timer_delete(t);
        return;
    }
    if (step % 2 == 0) {
        app_open(APPS[(step / 2) % APP_COUNT]);
    } else {
        app_close();
    }
    ESP_LOGI("selftest", "step %u  internal=%u psram=%u", (unsigned)step,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    step++;
}
#endif

void app_main(void)
{
    app_core_init();

    bsp_display_lock(-1);
    lv_obj_t *home = launcher_create(APPS, APP_COUNT);
    app_core_start(home, launcher_on_home);
#ifdef APP_SELFTEST
    lv_timer_create(selftest_step, 1500, NULL);
#endif
    bsp_display_unlock();
}
