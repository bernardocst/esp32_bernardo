// Boot: start the shared hardware, then show the watch face. Home (top
// button) opens the launcher with every other app.
// To add an app, create apps/<name>/ (see apps/hello) and list it below.
#include "app_core.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "launcher.h"
#include "sfx.h"
#include "sysconf.h"

// assets/startup.wav, embedded by firmware/main/CMakeLists.txt
extern const uint8_t startup_wav_start[] asm("_binary_startup_wav_start");
extern const uint8_t startup_wav_end[] asm("_binary_startup_wav_end");

extern const app_t app_tiltrush;
extern const app_t app_watchface;
extern const app_t app_paint;
extern const app_t app_level;
extern const app_t app_soundboard;
extern const app_t app_hello;
extern const app_t app_settings;
extern const app_t app_files;
extern const app_t app_recorder;

extern const app_t app_visor;
static const app_t *const APPS[] = {
    &app_visor,
    &app_tiltrush,
    &app_paint,
    &app_level,
    &app_soundboard,
    &app_recorder,
    &app_files,
    &app_hello,
    &app_settings,
};

#define APP_COUNT (sizeof(APPS) / sizeof(APPS[0]))

#ifdef APP_SELFTEST
// Opens and closes every app twice, the control panel and every Settings page,
// and logs free memory, to catch crashes and
// leaks in app start/stop code. Build with:  ./run.sh -B build-selftest -DAPP_SELFTEST=1 build flash
#include "ble_link.h"
#include "esp_heap_caps.h"
#include "net.h"
#include "esp_log.h"

void settings_selftest_page(int page); // apps/settings, self-test builds only
void recorder_selftest(int ms);         // apps/recorder, self-test builds only

static bool s_wifi_was_on, s_ble_was_on;

// Phase 1: open and close every app twice. Phase 2: the control panel, then
// every Settings page.
static void selftest_step(lv_timer_t *t)
{
    static size_t step;
    const size_t apps_end = APP_COUNT * 4, home_end = apps_end + 4, panel_end = home_end + 2, pages = 10;
    if (step < apps_end) {
        if (step % 2 == 0) {
            app_open(APPS[(step / 2) % APP_COUNT]); // from the face or the ring
        } else {
            app_close();
        }
    } else if (step < home_end) {
        // The home button from the ring: face, ring, face, then an app and home again
        if (step == apps_end + 2) {
            app_open(&app_level);
        }
        app_core_home();
        ESP_LOGI("selftest", "home -> %s", app_current() ? app_current()->name : "ring");
    } else if (step < panel_end) {
        app_core_panel_toggle();
    } else if (step == panel_end) {
        app_open(&app_settings);
    } else if (step <= panel_end + pages) {
        settings_selftest_page(step - panel_end - 1);
    } else if (step == panel_end + pages + 1) {
        app_close();
    } else if (step == panel_end + pages + 2) {
        // Remember the user's radio settings; the test must leave them as it found them
        s_wifi_was_on = sysconf_get()->wifi_on;
        s_ble_was_on = sysconf_get()->ble_on;
        net_set_enabled(true);
        ble_link_set_enabled(true);
    } else if (step == panel_end + pages + 4) {
        net_set_enabled(false);
    } else if (step == panel_end + pages + 5) {
        // What Settings does when Wi-Fi is switched on: start, then scan at once.
        // The scan must not stop the reconnect to the saved network.
        net_set_enabled(true);
        net_scan();
    } else if (step == panel_end + pages + 12) {
        ESP_LOGI("selftest", "Wi-Fi after off/on + scan: %s %s (saved network: \"%s\")",
                 net_state() == NET_CONNECTED ? "connected" : net_state() == NET_CONNECTING ? "connecting" : "NOT connected",
                 net_ip(), net_ssid());
        net_set_enabled(s_wifi_was_on);
        ble_link_set_enabled(s_ble_was_on);
    } else if (step < panel_end + pages + 14) {
        // let the radios settle
    } else if (step == panel_end + pages + 14) {
        recorder_selftest(2000); // blocks the UI for 2 s; fine in a self-test
    } else if (step < panel_end + pages + 17) {
        // playback of the recording
    } else {
        ESP_LOGI("selftest", "DONE  internal=%u psram=%u min_internal=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
        app_open(&app_watchface);
        lv_timer_delete(t);
        return;
    }
    ESP_LOGI("selftest", "step %u  internal=%u psram=%u min_internal=%u", (unsigned)step,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    step++;
}
#endif

void app_main(void)
{
    app_core_init();

    bsp_display_lock(-1);
    lv_obj_t *home = launcher_create(APPS, APP_COUNT);
    app_core_start(home, launcher_on_home);
    app_core_set_settings_app(&app_settings);
    app_core_set_face(&app_watchface);
    if (sysconf_get()->boot_sound) {
        sfx_play_wav(startup_wav_start, startup_wav_end - startup_wav_start, 2);
    }
#ifdef APP_SELFTEST
    lv_timer_create(selftest_step, 1500, NULL);
#endif
    bsp_display_unlock();
}
