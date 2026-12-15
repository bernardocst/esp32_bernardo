// Wi-Fi (station mode) and internet time.
//
// The Wi-Fi driver keeps the last network's credentials in NVS and this
// component reconnects to it at boot when Wi-Fi is on. Once connected, the
// clock is synced over SNTP and written to the RTC. All functions are safe to
// call from the UI; state is polled, nothing calls back into LVGL.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NET_OFF,        // radio off
    NET_IDLE,       // on, not connected
    NET_CONNECTING,
    NET_CONNECTED,
} net_state_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool secure;
} net_ap_t;

void net_init(void); // turns Wi-Fi on if the setting says so
void net_set_enabled(bool on);

net_state_t net_state(void);
const char *net_ssid(void);  // network in use or saved, "" if none
const char *net_ip(void);    // "" until connected
const char *net_error(void); // why the last attempt failed, "" if it didn't

void net_scan(void);
bool net_scanning(void);
int net_networks(net_ap_t *out, int max); // strongest first, from the last scan

void net_connect(const char *ssid, const char *password);
void net_forget(void);

void net_sync_time(void);
bool net_time_synced(void); // synced over the internet since boot

#ifdef __cplusplus
}
#endif
