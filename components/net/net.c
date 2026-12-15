#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "net.h"
#include "sysconf.h"

static const char *TAG = "net";

#define MAX_RETRIES 5
#define MAX_APS 16

static volatile net_state_t s_state = NET_OFF;
static bool s_started, s_switching, s_sntp_ready;
static volatile bool s_scanning, s_time_synced;
// The driver can't scan and connect at once, so one waits for the other
static bool s_connect_after_scan, s_scan_after_connect;
static char s_ssid[33], s_ip[16], s_error[40];
static int s_retries;
static esp_timer_handle_t s_retry_timer;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static net_ap_t s_aps[MAX_APS];
static int s_ap_count;

// ---------------------------------------------------------------- helpers

static const char *reason_text(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        return "Wrong password?";
    case WIFI_REASON_NO_AP_FOUND:
        return "Network not found";
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_CONNECTION_FAIL:
        return "Could not connect";
    case WIFI_REASON_BEACON_TIMEOUT:
        return "Signal lost";
    default:
        return "Disconnected";
    }
}

static bool have_saved(void)
{
    wifi_config_t cfg;
    if (esp_wifi_get_config(WIFI_IF_STA, &cfg) != ESP_OK || cfg.sta.ssid[0] == 0) {
        return false;
    }
    strlcpy(s_ssid, (const char *)cfg.sta.ssid, sizeof(s_ssid));
    return true;
}

static void start_connect(void)
{
    if (s_scanning) {
        s_connect_after_scan = true;
    } else {
        esp_wifi_connect();
    }
}

static void start_scan(void)
{
    s_scanning = true;
    if (esp_wifi_scan_start(NULL, false) != ESP_OK) {
        s_scanning = false;
    }
}

// A connection attempt has ended, either way: run a scan that was waiting
static void connect_finished(void)
{
    if (s_scan_after_connect) {
        s_scan_after_connect = false;
        start_scan();
    }
}

static void connect_saved(void)
{
    if (have_saved()) {
        s_state = NET_CONNECTING;
        s_error[0] = '\0';
        start_connect();
    } else {
        s_state = NET_IDLE;
    }
}

static void retry(void *arg)
{
    if (s_started && s_state == NET_CONNECTING) {
        start_connect();
    }
}

static void on_time_sync(struct timeval *tv)
{
    sysconf_set_time(tv->tv_sec);
    s_time_synced = true;
    ESP_LOGI(TAG, "Time synced");
}

static void collect_scan(void)
{
    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    wifi_ap_record_t *recs = n ? calloc(n, sizeof(*recs)) : NULL;
    if (n && !recs) {
        esp_wifi_clear_ap_list();
        n = 0;
    }
    if (recs) {
        esp_wifi_scan_get_ap_records(&n, recs);
    }

    net_ap_t aps[MAX_APS];
    int count = 0;
    for (int i = 0; i < n; i++) {
        const char *ssid = (const char *)recs[i].ssid;
        if (!ssid[0]) {
            continue; // hidden network
        }
        int j = 0;
        while (j < count && strcmp(aps[j].ssid, ssid) != 0) {
            j++;
        }
        if (j < count) { // same name seen already: keep the strongest
            if (recs[i].rssi > aps[j].rssi) {
                aps[j].rssi = recs[i].rssi;
            }
            continue;
        }
        if (count == MAX_APS) {
            continue;
        }
        strlcpy(aps[count].ssid, ssid, sizeof(aps[count].ssid));
        aps[count].rssi = recs[i].rssi;
        aps[count].secure = recs[i].authmode != WIFI_AUTH_OPEN;
        count++;
    }
    free(recs);

    // Strongest first
    for (int a = 1; a < count; a++) {
        net_ap_t t = aps[a];
        int b = a - 1;
        while (b >= 0 && aps[b].rssi < t.rssi) {
            aps[b + 1] = aps[b];
            b--;
        }
        aps[b + 1] = t;
    }
    taskENTER_CRITICAL(&s_lock);
    memcpy(s_aps, aps, sizeof(aps[0]) * count);
    s_ap_count = count;
    taskEXIT_CRITICAL(&s_lock);
}

// ---------------------------------------------------------------- events

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START:
            connect_saved();
            break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            const wifi_event_sta_disconnected_t *e = data;
            s_ip[0] = '\0';
            if (!s_started) {
                s_state = NET_OFF;
            } else if (s_switching) {
                s_switching = false; // we dropped the old network on purpose
            } else if (s_state == NET_CONNECTING && s_retries < MAX_RETRIES) {
                s_retries++;
                esp_timer_start_once(s_retry_timer, 1000000ULL * s_retries);
            } else if (s_state == NET_CONNECTED) {
                // Lost an established connection: keep trying
                s_state = NET_CONNECTING;
                s_retries = 0;
                esp_timer_start_once(s_retry_timer, 2000000ULL);
            } else {
                s_state = NET_IDLE;
                strlcpy(s_error, reason_text(e->reason), sizeof(s_error));
                connect_finished();
            }
            ESP_LOGI(TAG, "Disconnected, reason %d", e->reason);
            break;
        }
        case WIFI_EVENT_SCAN_DONE:
            collect_scan();
            s_scanning = false;
            if (s_connect_after_scan) {
                s_connect_after_scan = false;
                if (s_started && s_state == NET_CONNECTING) {
                    esp_wifi_connect();
                }
            }
            break;
        default:
            break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_state = NET_CONNECTED;
        s_retries = 0;
        s_error[0] = '\0';
        ESP_LOGI(TAG, "Connected to %s, IP %s", s_ssid, s_ip);
        net_sync_time();
        connect_finished();
    }
}

// ---------------------------------------------------------------- public

// The Wi-Fi driver takes internal RAM, so it is loaded when Wi-Fi is turned
// on and unloaded when it is turned off.
static bool s_driver;
static esp_netif_t *s_netif;

static bool ensure_driver(void)
{
    if (s_driver) {
        return true;
    }
    s_netif = esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi init failed");
        esp_netif_destroy_default_wifi(s_netif);
        s_netif = NULL;
        return false;
    }
    esp_wifi_set_storage(WIFI_STORAGE_FLASH);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    s_driver = true;
    have_saved();
    return true;
}

static void unload_driver(void)
{
    if (!s_driver) {
        return;
    }
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event);
    esp_wifi_deinit();
    esp_netif_destroy_default_wifi(s_netif);
    s_netif = NULL;
    s_driver = false;
}

void net_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(err);
    }
    const esp_timer_create_args_t t = {.callback = retry, .name = "wifi_retry"};
    esp_timer_create(&t, &s_retry_timer);

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.start = false;
    sntp.sync_cb = on_time_sync;
    s_sntp_ready = esp_netif_sntp_init(&sntp) == ESP_OK;

    if (sysconf_get()->wifi_on) {
        net_set_enabled(true);
    }
}

void net_set_enabled(bool on)
{
    sysconf_set_wifi(on);
    if (on && !ensure_driver()) {
        return;
    }
    if (on && !s_started) {
        s_started = true;
        s_retries = 0;
        s_state = NET_IDLE;
        esp_wifi_start();
    } else if (!on && s_started) {
        s_started = false;
        esp_timer_stop(s_retry_timer);
        esp_wifi_stop();
        s_state = NET_OFF;
        s_ip[0] = '\0';
        s_scanning = false;
        s_connect_after_scan = s_scan_after_connect = false;
        unload_driver(); // it holds ~35 KB of internal RAM
    }
}

net_state_t net_state(void)
{
    return s_state;
}

const char *net_ssid(void)
{
    return s_ssid;
}

const char *net_ip(void)
{
    return s_ip;
}

const char *net_error(void)
{
    return s_error;
}

void net_scan(void)
{
    if (!s_started || s_scanning) {
        return;
    }
    if (s_state == NET_CONNECTING) {
        // Don't interrupt a connection (e.g. to the saved network): scan after it
        s_scan_after_connect = true;
        return;
    }
    start_scan();
}

bool net_scanning(void)
{
    return s_scanning || s_scan_after_connect;
}

int net_networks(net_ap_t *out, int max)
{
    taskENTER_CRITICAL(&s_lock);
    const int n = s_ap_count < max ? s_ap_count : max;
    memcpy(out, s_aps, sizeof(out[0]) * n);
    taskEXIT_CRITICAL(&s_lock);
    return n;
}

void net_connect(const char *ssid, const char *password)
{
    if (!s_started) {
        net_set_enabled(true);
    }
    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, password, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = password[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;

    esp_timer_stop(s_retry_timer);
    if (s_state == NET_CONNECTED || s_state == NET_CONNECTING) {
        s_switching = true;
        esp_wifi_disconnect();
    }
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    s_error[0] = '\0';
    s_retries = 0;
    s_state = NET_CONNECTING;
    start_connect();
}

void net_forget(void)
{
    const bool was_loaded = s_driver;
    if (!ensure_driver()) {
        return;
    }
    esp_timer_stop(s_retry_timer);
    if (s_state == NET_CONNECTED || s_state == NET_CONNECTING) {
        s_switching = true;
        esp_wifi_disconnect();
    }
    wifi_config_t empty = {0};
    esp_wifi_set_config(WIFI_IF_STA, &empty);
    s_ssid[0] = '\0';
    s_ip[0] = '\0';
    s_error[0] = '\0';
    if (s_started) {
        s_state = NET_IDLE;
    } else if (!was_loaded) {
        unload_driver(); // only loaded to clear the saved network
    }
}

void net_sync_time(void)
{
    if (s_sntp_ready && s_state == NET_CONNECTED) {
        esp_netif_sntp_start();
    }
}

bool net_time_synced(void)
{
    return s_time_synced;
}
