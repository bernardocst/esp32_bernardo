// System settings, kept in NVS, and system time.
//
// Setters apply immediately and are written to flash shortly after (so
// dragging a slider doesn't hammer the flash). Time: the RTC and the system
// clock hold UTC; localtime() applies the time zone chosen here.
#pragma once

#include <stdbool.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int volume;         // 0-100, 0 = muted
    int brightness;     // 5-100
    int screen_timeout; // seconds until the screen turns off, 0 = never
    int tz;             // index into sysconf_timezones()
    bool ui_sounds;     // launcher ticks and whooshes
    bool boot_sound;    // play assets/startup.wav at power-on
    bool wifi_on;
    bool ble_on;
} sysconf_t;

typedef struct {
    const char *label;
    const char *posix; // POSIX TZ string, with daylight-saving rules
} sysconf_tz_t;

// Loads the settings, applies the time zone and sets the system clock from
// the RTC (or from the firmware build time if the RTC has never been set).
// Call after board_extras_init().
void sysconf_init(void);

const sysconf_t *sysconf_get(void);

void sysconf_set_volume(int percent);     // also sets the speaker volume
void sysconf_set_brightness(int percent); // also sets the panel
void sysconf_set_screen_timeout(int seconds);
void sysconf_set_tz(int index);
void sysconf_set_ui_sounds(bool on);
void sysconf_set_boot_sound(bool on);
void sysconf_set_wifi(bool on); // stored only; the net component acts on it
void sysconf_set_ble(bool on);  // stored only; the ble_link component acts on it

// Back to defaults (Wi-Fi credentials are kept by the Wi-Fi driver, not here).
void sysconf_reset(void);

const sysconf_tz_t *sysconf_timezones(int *count);

// Sets the system clock and the RTC.
void sysconf_set_time(time_t utc);
// True once the time came from the RTC, the internet or the user.
bool sysconf_time_valid(void);

// Screen-off choices for the settings UI, in seconds (0 = never).
extern const int SYSCONF_TIMEOUTS[];
extern const int SYSCONF_TIMEOUT_COUNT;

#ifdef __cplusplus
}
#endif
