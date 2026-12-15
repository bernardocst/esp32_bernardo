#include <stdio.h>
#include <string.h>
#include "ble_link.h"
#include "board_extras.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "sysconf.h"

static const char *TAG = "ble_link";

static volatile ble_link_state_t s_state = BLE_LINK_OFF;
static bool s_stack_up, s_enabled;
static uint8_t s_addr_type;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static char s_name[16];

static int gap_event(struct ble_gap_event *event, void *arg);

// Battery Service (0x180F) with the Battery Level characteristic (0x2A19)
static int battery_read(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    const int pct = board_battery_percent();
    const uint8_t level = pct < 0 ? 100 : (uint8_t)pct; // on USB with no battery, report full
    return os_mbuf_append(ctxt->om, &level, 1) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def SERVICES[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180F),
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = BLE_UUID16_DECLARE(0x2A19),
                .access_cb = battery_read,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {0},
        },
    },
    {0},
};

static void advertise(void)
{
    if (!s_enabled) {
        return;
    }
    struct ble_hs_adv_fields fields = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (uint8_t *)s_name;
    fields.name_len = strlen(s_name);
    fields.name_is_complete = 1;
    ble_uuid16_t battery = BLE_UUID16_INIT(0x180F);
    fields.uuids16 = &battery;
    fields.num_uuids16 = 1;
    fields.uuids16_is_complete = 1;
    if (ble_gap_adv_set_fields(&fields) != 0) {
        ESP_LOGE(TAG, "Could not set advertising data");
        return;
    }
    struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };
    if (ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL) == 0) {
        s_state = BLE_LINK_ADVERTISING;
    }
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_conn = event->connect.conn_handle;
            s_state = BLE_LINK_CONNECTED;
            ESP_LOGI(TAG, "Phone connected");
        } else {
            advertise();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_state = s_enabled ? BLE_LINK_STARTING : BLE_LINK_OFF;
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    default:
        break;
    }
    return 0;
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_addr_type);
    advertise();
}

static void host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static bool start_stack(void)
{
    if (s_stack_up) {
        return true;
    }
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE init failed");
        return false;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_gatts_count_cfg(SERVICES);
    ble_gatts_add_svcs(SERVICES);
    ble_svc_gap_device_name_set(s_name);
    nimble_port_freertos_init(host_task);
    s_stack_up = true;
    return true;
}

void ble_link_init(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_BT);
    snprintf(s_name, sizeof(s_name), "AMOLED-%02X%02X", mac[4], mac[5]);
    if (sysconf_get()->ble_on) {
        ble_link_set_enabled(true);
    }
}

void ble_link_set_enabled(bool on)
{
    sysconf_set_ble(on);
    s_enabled = on;
    if (on) {
        if (!s_stack_up) {
            s_state = BLE_LINK_STARTING;
            if (!start_stack()) {
                s_state = BLE_LINK_OFF;
            }
            // advertising starts from on_sync once the host is ready
        } else if (s_state == BLE_LINK_OFF) {
            advertise();
        }
    } else if (s_stack_up) {
        ble_gap_adv_stop();
        if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
            ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        }
        s_state = BLE_LINK_OFF;
    }
}

ble_link_state_t ble_link_state(void)
{
    return s_state;
}

const char *ble_link_name(void)
{
    return s_name;
}
