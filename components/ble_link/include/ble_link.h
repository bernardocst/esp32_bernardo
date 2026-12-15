// Bluetooth Low Energy presence (NimBLE).
//
// When on, the board advertises as "AMOLED-XXXX" (last digits of its MAC) and
// offers the standard Battery Service, so a phone (e.g. nRF Connect) can see
// it and read the battery level. The ESP32-S3 has BLE only: no Bluetooth
// Classic, so no Bluetooth audio. This is the base for later features such
// as phone notifications or a remote control.
//
// The stack starts the first time Bluetooth is turned on and then stays
// loaded; turning it off stops advertising and drops any connection.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BLE_LINK_OFF,
    BLE_LINK_STARTING,
    BLE_LINK_ADVERTISING,
    BLE_LINK_CONNECTED,
} ble_link_state_t;

void ble_link_init(void); // turns Bluetooth on if the setting says so
void ble_link_set_enabled(bool on);
ble_link_state_t ble_link_state(void);
const char *ble_link_name(void);

#ifdef __cplusplus
}
#endif
