// The contract between the launcher and the apps.
//
// An app is a `const app_t` with a name, an icon and two callbacks. start()
// builds the UI on the screen it is given; everything created on that screen
// is deleted for you when the app closes, and so are timers made with
// app_timer_create(). stop() is only needed for anything else, such as
// memory you allocated.
//
// The top (PWR) button closes the running app and returns to the launcher.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    const char *icon; // a short text or LV_SYMBOL_* string, drawn by the launcher
    uint32_t color;   // accent colour, 0xRRGGBB
    void (*start)(lv_obj_t *screen);
    void (*stop)(void); // optional; called after the app's screen has been deleted
    // Optional: a short live line the launcher shows under the app's name,
    // e.g. the time or a best score. Called about once a second.
    void (*glance)(char *buf, size_t size);
} app_t;

// Starts the hardware shared by every app: NVS, RTC/battery/IMU, the
// speaker and the display. Call once at boot, before anything else.
void app_core_init(void);

// Shows the launcher's screen and starts watching the home button.
// Call with the display lock held. on_home runs each time an app closes.
void app_core_start(lv_obj_t *home_screen, void (*on_home)(void));

// Opens or closes an app. Call from LVGL context (an event or timer callback).
// The switch is instant; the launcher draws its own transitions over it.
void app_open(const app_t *app);
void app_close(void);
const app_t *app_current(void);

// An lv_timer that is deleted automatically when the app closes.
lv_timer_t *app_timer_create(lv_timer_cb_t cb, uint32_t period_ms, void *user_data);

#ifdef __cplusplus
}
#endif
