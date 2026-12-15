// The control panel (internal to app_core): brightness and volume arcs, the
// time and battery, and toggles for Wi-Fi, Bluetooth, mute and Settings.
#pragma once

#include <stdbool.h>
#include "app_core.h"

void panel_open(void);
void panel_close(void);
void panel_toggle(void);
bool panel_is_open(void);

const app_t *app_core_settings_app(void);
