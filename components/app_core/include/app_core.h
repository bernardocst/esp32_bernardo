// The contract between the launcher and the apps.
//
// An app is a `const app_t` with a name, an icon and two callbacks. start()
// builds the UI on the screen it is given; everything created on that screen
// is deleted for you when the app closes, and so are timers made with
// app_timer_create(). stop() is only needed for anything else, such as
// memory you allocated.
//
// Three levels: the watch face (home), the app ring (launcher), an app.
// Buttons and gestures, handled here for every app:
//   top button (PWR)       home: from an app or the ring go to the face;
//                          from the face open the ring
//   swipe up from bottom   the same as the top button
//   swipe right from left  back: app->back() if it has one, else close the
//                          app to the ring; from the ring to the face
//   bottom button (BOOT)   control panel (brightness, volume, toggles)
//   swipe down from top    control panel; swipe up on it to close
// The screen turns off after the time set in Settings unless the app sets
// keep_awake; any touch or button wakes it and is not passed on. If it turns
// off at the ring, it wakes on the face.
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
    // Optional: the back gesture. Return true if the app went back a level,
    // false to let the app close.
    bool (*back)(void);
    bool keep_awake; // never turn the screen off while this app is open
} app_t;

// Starts everything shared by every app: NVS, settings, RTC/battery/IMU, the
// speaker, the display, Wi-Fi and Bluetooth. Call once at boot.
void app_core_init(void);

// Shows the launcher's screen and starts watching buttons and gestures.
// Call with the display lock held. on_home runs each time an app closes.
void app_core_start(lv_obj_t *home_screen, void (*on_home)(const app_t *closed));

// The app the control panel's settings button opens.
void app_core_set_settings_app(const app_t *app);

// Makes face the home screen and shows it. Without one, home is the launcher.
void app_core_set_face(const app_t *face);
// What the top button does: face -> ring, ring or app -> face.
void app_core_home(void);

// True while the control panel covers the screen (games should pause).
bool app_core_panel_open(void);
void app_core_panel_toggle(void);

// Opens or closes an app. Call from LVGL context (an event or timer callback).
// The switch is instant; the launcher draws its own transitions over it.
void app_open(const app_t *app);
void app_close(void);
const app_t *app_current(void);
// Opens app, closing the current one first without the launcher's animation.
void app_switch(const app_t *app);

// An lv_timer that is deleted automatically when the app closes.
lv_timer_t *app_timer_create(lv_timer_cb_t cb, uint32_t period_ms, void *user_data);

#ifdef __cplusplus
}
#endif
