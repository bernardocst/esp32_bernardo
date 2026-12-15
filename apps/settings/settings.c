// Settings: Wi-Fi, Bluetooth, Sound, Display, Time, About and System.
//
// Pages are built on demand into one container; going to another page
// deletes the old one. Back: tap the page title, or swipe right from the
// left edge (app_core calls back()). A 500 ms timer refreshes live values.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "app_core.h"
#include "ble_link.h"
#include "board_extras.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_mac.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "net.h"
#include "sfx.h"
#include "sysconf.h"

#define ROW_W 320
#define ROW_H 58
#define LIST_Y 84
#define COL_ROW 0x1C1C1C
#define COL_ACCENT 0x607D8B
#define COL_DIM 0x9E9E9E
#define COL_GOOD 0x66BB6A
#define COL_WARN 0xFFA726
#define COL_BAD 0xEF5350
#define MAX_NETS 12

typedef enum {
    PAGE_MAIN,
    PAGE_WIFI,
    PAGE_PASSWORD,
    PAGE_BT,
    PAGE_SOUND,
    PAGE_DISPLAY,
    PAGE_TIME,
    PAGE_SET_TIME,
    PAGE_ABOUT,
    PAGE_SYSTEM,
} page_t;

static lv_obj_t *s_scr, *s_page, *s_list;
static page_t s_page_id;
static void (*s_refresh)(void);

static const sfx_note_t SND_TEST[] = {
    {1047, 1047, 120, 100, SFX_PLUCK}, {1319, 1319, 120, 100, SFX_PLUCK}, {1568, 1568, 220, 100, SFX_PLUCK}};

static void show_page(page_t page);

// ================================================================ building blocks

static void back_clicked(lv_event_t *e);

// A page: a title at the top (tappable to go back on sub-pages) and a
// vertically scrolling, centred list below it.
static void begin_page(page_t id, const char *title, bool with_list)
{
    if (s_page) {
        lv_obj_delete_async(s_page); // may be called from an event inside it
    }
    s_refresh = NULL;
    s_list = NULL;
    s_page_id = id;

    s_page = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_page);
    lv_obj_set_size(s_page, LV_PCT(100), LV_PCT(100));
    lv_obj_remove_flag(s_page, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = lv_label_create(s_page);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(id == PAGE_MAIN ? 0xFFFFFF : 0xB0BEC5), 0);
    lv_obj_set_style_pad_all(t, 10, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 28);
    if (id == PAGE_MAIN) {
        lv_label_set_text(t, title);
    } else {
        lv_label_set_text_fmt(t, LV_SYMBOL_LEFT "  %s", title);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, back_clicked, LV_EVENT_CLICKED, NULL);
    }

    if (with_list) {
        s_list = lv_obj_create(s_page);
        lv_obj_remove_style_all(s_list);
        lv_obj_set_size(s_list, LV_PCT(100), lv_display_get_vertical_resolution(NULL) - LIST_Y);
        lv_obj_set_y(s_list, LIST_Y);
        lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(s_list, 10, 0);
        lv_obj_set_style_pad_top(s_list, 6, 0);
        lv_obj_set_style_pad_bottom(s_list, 150, 0); // lets the last rows scroll clear of the round bottom
        lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);
    }
}

static lv_obj_t *pill(lv_obj_t *parent, int w, int h, uint32_t color, bool clickable)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, h / 2, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(o, 22, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    if (clickable) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(o, lv_color_lighten(lv_color_hex(color), 60), LV_STATE_PRESSED);
    }
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

// A row that opens something: "text ........ value"
static lv_obj_t *row_nav(const char *text, const char *value, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *r = pill(s_list, ROW_W, ROW_H, COL_ROW, true);
    lv_obj_t *l = label(r, text, 0xFFFFFF);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *v = label(r, value ? value : "", COL_DIM);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_width(v, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(v, 130, 0);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, ud);
    return v;
}

static lv_obj_t *row_switch(const char *text, bool on, lv_event_cb_t cb)
{
    lv_obj_t *r = pill(s_list, ROW_W, ROW_H, COL_ROW, false);
    lv_obj_t *l = label(r, text, 0xFFFFFF);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *sw = lv_switch_create(r);
    lv_obj_set_size(sw, 64, 34);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
    if (on) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return sw;
}

static lv_obj_t *row_text(const char *text, uint32_t color)
{
    lv_obj_t *l = label(s_list, text, color);
    lv_obj_set_width(l, ROW_W - 20);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

static lv_obj_t *row_button(const char *text, uint32_t color, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *r = pill(s_list, ROW_W - 40, ROW_H, color, true);
    lv_obj_t *l = label(r, text, 0xFFFFFF);
    lv_obj_center(l);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, ud);
    return l;
}

static lv_obj_t *row_slider(int value, int min, int max, uint32_t color, lv_event_cb_t cb)
{
    lv_obj_t *box = lv_obj_create(s_list);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, ROW_W, 50);
    lv_obj_t *s = lv_slider_create(box);
    lv_obj_set_size(s, ROW_W - 50, 16);
    lv_obj_center(s);
    lv_slider_set_range(s, min, max);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(color), LV_PART_KNOB);
    lv_obj_add_event_cb(s, cb, LV_EVENT_ALL, NULL);
    return s;
}

static lv_obj_t *roller(lv_obj_t *parent, const char *options, int selected, int width, int rows)
{
    lv_obj_t *r = lv_roller_create(parent);
    lv_roller_set_options(r, options, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(r, rows);
    lv_obj_set_width(r, width);
    lv_obj_set_style_text_font(r, &lv_font_montserrat_20, 0);
    lv_obj_set_style_bg_color(r, lv_color_hex(COL_ROW), 0);
    lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_set_style_bg_color(r, lv_color_hex(COL_ACCENT), LV_PART_SELECTED);
    lv_roller_set_selected(r, selected, LV_ANIM_OFF);
    return r;
}

static void back_clicked(lv_event_t *e)
{
    app_current()->back();
}

static void nav_clicked(lv_event_t *e)
{
    show_page((page_t)(intptr_t)lv_event_get_user_data(e));
}

static bool switch_on(lv_event_t *e)
{
    return lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
}

// ================================================================ main

static void build_main(void)
{
    char buf[40];
    const sysconf_t *c = sysconf_get();
    begin_page(PAGE_MAIN, "Settings", true);

    const net_state_t ns = net_state();
    row_nav(LV_SYMBOL_WIFI "  Wi-Fi",
            ns == NET_OFF ? "Off" : ns == NET_CONNECTED ? net_ssid() : ns == NET_CONNECTING ? "..." : "On",
            nav_clicked, (void *)PAGE_WIFI);
    row_nav(LV_SYMBOL_BLUETOOTH "  Bluetooth", ble_link_state() == BLE_LINK_OFF ? "Off" : "On", nav_clicked,
            (void *)PAGE_BT);
    snprintf(buf, sizeof(buf), c->volume ? "%d%%" : "Muted", c->volume);
    row_nav(LV_SYMBOL_VOLUME_MAX "  Sound", buf, nav_clicked, (void *)PAGE_SOUND);
    snprintf(buf, sizeof(buf), "%d%%", c->brightness);
    row_nav(LV_SYMBOL_EYE_OPEN "  Display", buf, nav_clicked, (void *)PAGE_DISPLAY);
    int n;
    row_nav(LV_SYMBOL_BELL "  Time", sysconf_timezones(&n)[c->tz].label, nav_clicked, (void *)PAGE_TIME);
    row_nav(LV_SYMBOL_LIST "  About", "", nav_clicked, (void *)PAGE_ABOUT);
    row_nav(LV_SYMBOL_POWER "  System", "", nav_clicked, (void *)PAGE_SYSTEM);
}

// ================================================================ Wi-Fi

static lv_obj_t *s_wifi_status, *s_scan_label, *s_net_box;
static net_ap_t s_nets[MAX_NETS];
static int s_net_count;
static bool s_was_scanning;
static char s_pending_ssid[33];

static void net_clicked(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_net_count) {
        return;
    }
    if (s_nets[i].secure) {
        strlcpy(s_pending_ssid, s_nets[i].ssid, sizeof(s_pending_ssid));
        show_page(PAGE_PASSWORD);
    } else {
        net_connect(s_nets[i].ssid, "");
    }
}

static void fill_networks(void)
{
    if (!s_net_box) {
        return;
    }
    lv_obj_clean(s_net_box);
    s_net_count = net_networks(s_nets, MAX_NETS);
    lv_obj_t *saved_list = s_list;
    s_list = s_net_box; // the row helpers add to s_list
    for (int i = 0; i < s_net_count; i++) {
        const int rssi = s_nets[i].rssi;
        char value[24];
        const bool current = net_state() == NET_CONNECTED && strcmp(s_nets[i].ssid, net_ssid()) == 0;
        snprintf(value, sizeof(value), "%s%s", current ? "Connected" : rssi > -60 ? "Strong" : rssi > -75 ? "Good" : "Weak",
                 s_nets[i].secure || current ? "" : " (open)");
        lv_obj_t *v = row_nav(s_nets[i].ssid, value, net_clicked, (void *)(intptr_t)i);
        lv_obj_set_style_text_color(v, lv_color_hex(current ? COL_GOOD : COL_DIM), 0);
        // Long names: let the name take what the value doesn't use
        lv_obj_t *name = lv_obj_get_child(lv_obj_get_parent(v), 0);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_set_width(name, 160);
    }
    if (s_net_count == 0 && !net_scanning()) {
        row_text("No networks found", COL_DIM);
    }
    s_list = saved_list;
}

static void refresh_wifi(void)
{
    char buf[80];
    switch (net_state()) {
    case NET_OFF:
        lv_label_set_text(s_wifi_status, "Wi-Fi is off");
        break;
    case NET_IDLE:
        snprintf(buf, sizeof(buf), "Not connected%s%s", net_error()[0] ? "\n" : "", net_error());
        lv_label_set_text(s_wifi_status, buf);
        lv_obj_set_style_text_color(s_wifi_status, lv_color_hex(net_error()[0] ? COL_WARN : COL_DIM), 0);
        break;
    case NET_CONNECTING:
        snprintf(buf, sizeof(buf), "Connecting to\n%s ...", net_ssid());
        lv_label_set_text(s_wifi_status, buf);
        lv_obj_set_style_text_color(s_wifi_status, lv_color_hex(COL_DIM), 0);
        break;
    case NET_CONNECTED:
        snprintf(buf, sizeof(buf), "Connected to %s\n%s", net_ssid(), net_ip());
        lv_label_set_text(s_wifi_status, buf);
        lv_obj_set_style_text_color(s_wifi_status, lv_color_hex(COL_GOOD), 0);
        break;
    }
    if (s_scan_label) {
        lv_label_set_text(s_scan_label, net_scanning() ? "Scanning..." : LV_SYMBOL_REFRESH "  Scan");
    }
    // Rebuild the list when a scan finishes, and when the connection changes
    static net_state_t last_state;
    const bool scanning = net_scanning();
    if ((s_was_scanning && !scanning) || last_state != net_state()) {
        fill_networks();
    }
    s_was_scanning = scanning;
    last_state = net_state();
}

static void wifi_switched(lv_event_t *e)
{
    const bool on = switch_on(e);
    net_set_enabled(on);
    show_page(PAGE_WIFI);
    if (on) {
        net_scan();
    }
}

static void scan_clicked(lv_event_t *e)
{
    net_scan();
    refresh_wifi();
}

static void forget_clicked(lv_event_t *e)
{
    net_forget();
    show_page(PAGE_WIFI);
}

static void build_wifi(void)
{
    begin_page(PAGE_WIFI, "Wi-Fi", true);
    const bool on = net_state() != NET_OFF;
    s_scan_label = NULL;
    s_net_box = NULL;
    row_switch("Wi-Fi", on, wifi_switched);
    s_wifi_status = row_text("", COL_DIM);
    if (on) {
        s_scan_label = row_button("", COL_ACCENT, scan_clicked, NULL);
        s_net_box = lv_obj_create(s_list);
        lv_obj_remove_style_all(s_net_box);
        lv_obj_set_size(s_net_box, ROW_W, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(s_net_box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_net_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(s_net_box, 10, 0);
        lv_obj_remove_flag(s_net_box, LV_OBJ_FLAG_SCROLLABLE);
        fill_networks();
        if (net_ssid()[0]) {
            char buf[48];
            snprintf(buf, sizeof(buf), "Forget %s", net_ssid());
            lv_obj_t *l = row_button(buf, 0x424242, forget_clicked, NULL);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_width(l, ROW_W - 80);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        }
        if (s_net_count == 0 && net_state() != NET_CONNECTING) {
            net_scan();
        }
    } else {
        row_text("Turn Wi-Fi on to set the clock from the internet.", COL_DIM);
    }
    s_was_scanning = net_scanning();
    s_refresh = refresh_wifi;
    refresh_wifi();
}

// ---------------------------------------------------------------- password

// A QWERTY layout whose rows get shorter toward the bottom, like the screen.
// Keys pop up enlarged while pressed.
#define K(w) (LV_BUTTONMATRIX_CTRL_POPOVER | (w))
#define F(w) (LV_KEYBOARD_CTRL_BUTTON_FLAGS | (w))

static const char *const KB_LOWER[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    "ABC", "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
    "1#", LV_SYMBOL_KEYBOARD, " ", LV_SYMBOL_OK, ""};
static const char *const KB_UPPER[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    "abc", "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
    "1#", LV_SYMBOL_KEYBOARD, " ", LV_SYMBOL_OK, ""};
static const lv_buttonmatrix_ctrl_t KB_LETTER_CTRL[] = {
    K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4),
    K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4),
    F(6), K(4), K(4), K(4), K(4), K(4), K(4), K(4), 6,
    F(3), F(3), 8, F(4)};
static const char *const KB_SYMBOLS[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "-", "/", ":", ";", "(", ")", "$", "&", "@", "\n",
    "abc", ".", ",", "?", "!", "'", "_", "*", LV_SYMBOL_BACKSPACE, "\n",
    LV_SYMBOL_KEYBOARD, "%", "+", "=", " ", "#", LV_SYMBOL_OK, ""};
static const lv_buttonmatrix_ctrl_t KB_SYMBOL_CTRL[] = {
    K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4),
    K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4), K(4),
    F(6), K(4), K(4), K(4), K(4), K(4), K(4), K(4), 6,
    F(3), K(2), K(2), K(2), 5, K(2), F(3)};

static lv_obj_t *s_pw_ta;

static void password_done(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_READY) {
        net_connect(s_pending_ssid, lv_textarea_get_text(s_pw_ta));
    }
    show_page(PAGE_WIFI);
}

static void build_password(void)
{
    begin_page(PAGE_PASSWORD, s_pending_ssid, false);

    s_pw_ta = lv_textarea_create(s_page);
    lv_textarea_set_one_line(s_pw_ta, true);
    lv_textarea_set_placeholder_text(s_pw_ta, "Password");
    lv_textarea_set_max_length(s_pw_ta, 63);
    lv_obj_set_width(s_pw_ta, 320);
    lv_obj_set_style_text_font(s_pw_ta, &lv_font_montserrat_20, 0);
    lv_obj_align(s_pw_ta, LV_ALIGN_TOP_MID, 0, 96);

    lv_obj_t *kb = lv_keyboard_create(s_page);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_LOWER, KB_LOWER, KB_LETTER_CTRL);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_UPPER, KB_UPPER, KB_LETTER_CTRL);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_SPECIAL, KB_SYMBOLS, KB_SYMBOL_CTRL);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_popovers(kb, true);
    lv_obj_set_size(kb, 420, 210);
    lv_obj_align(kb, LV_ALIGN_TOP_MID, 0, 166);
    lv_obj_set_style_bg_opa(kb, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(kb, 2, 0);
    lv_obj_set_style_pad_gap(kb, 5, 0);
    lv_obj_set_style_text_font(kb, &lv_font_montserrat_20, LV_PART_ITEMS);
    lv_keyboard_set_textarea(kb, s_pw_ta);
    lv_obj_add_event_cb(kb, password_done, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, password_done, LV_EVENT_CANCEL, NULL);
}

// ================================================================ Bluetooth

static lv_obj_t *s_bt_status;

static void refresh_bt(void)
{
    char buf[64];
    switch (ble_link_state()) {
    case BLE_LINK_OFF:
        lv_label_set_text(s_bt_status, "Bluetooth is off");
        lv_obj_set_style_text_color(s_bt_status, lv_color_hex(COL_DIM), 0);
        break;
    case BLE_LINK_STARTING:
        lv_label_set_text(s_bt_status, "Starting...");
        break;
    case BLE_LINK_ADVERTISING:
        snprintf(buf, sizeof(buf), "Visible as\n%s", ble_link_name());
        lv_label_set_text(s_bt_status, buf);
        lv_obj_set_style_text_color(s_bt_status, lv_color_hex(COL_GOOD), 0);
        break;
    case BLE_LINK_CONNECTED:
        lv_label_set_text(s_bt_status, "Connected to a phone");
        lv_obj_set_style_text_color(s_bt_status, lv_color_hex(COL_GOOD), 0);
        break;
    }
}

static void bt_switched(lv_event_t *e)
{
    ble_link_set_enabled(switch_on(e));
    refresh_bt();
}

static void build_bt(void)
{
    begin_page(PAGE_BT, "Bluetooth", true);
    row_switch("Bluetooth", ble_link_state() != BLE_LINK_OFF, bt_switched);
    s_bt_status = row_text("", COL_DIM);
    row_text("Phones can find this watch and read its battery (try the nRF Connect app). "
             "The chip has Bluetooth LE only: no headphones or speakers.",
             0x757575);
    s_refresh = refresh_bt;
    refresh_bt();
}

// ================================================================ Sound

static lv_obj_t *s_vol_label;

static void volume_event(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    const int v = lv_slider_get_value(lv_event_get_target(e));
    if (code == LV_EVENT_VALUE_CHANGED) {
        sysconf_set_volume(v);
        lv_label_set_text_fmt(s_vol_label, v ? "Volume  %d%%" : "Muted", v);
    } else if (code == LV_EVENT_RELEASED) {
        sfx_play(SND_TEST, 1, 1);
    }
}

static void ui_sounds_switched(lv_event_t *e)
{
    sysconf_set_ui_sounds(switch_on(e));
}

static void boot_sound_switched(lv_event_t *e)
{
    sysconf_set_boot_sound(switch_on(e));
}

static void test_clicked(lv_event_t *e)
{
    sfx_play(SND_TEST, 3, 1);
}

static void build_sound(void)
{
    const sysconf_t *c = sysconf_get();
    begin_page(PAGE_SOUND, "Sound", true);
    s_vol_label = row_text("", 0xFFFFFF);
    lv_label_set_text_fmt(s_vol_label, c->volume ? "Volume  %d%%" : "Muted", c->volume);
    row_slider(c->volume, 0, 100, 0x00BCD4, volume_event);
    row_switch("UI sounds", c->ui_sounds, ui_sounds_switched);
    row_text("Clicks and whooshes in the menu and control panel", 0x757575);
    row_switch("Startup sound", c->boot_sound, boot_sound_switched);
    row_button(LV_SYMBOL_PLAY "  Test sound", COL_ACCENT, test_clicked, NULL);
}

// ================================================================ Display

static lv_obj_t *s_bright_label;

static void brightness_event(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
        const int v = lv_slider_get_value(lv_event_get_target(e));
        sysconf_set_brightness(v);
        lv_label_set_text_fmt(s_bright_label, "Brightness  %d%%", v);
    }
}

static void timeout_changed(lv_event_t *e)
{
    const int i = lv_roller_get_selected(lv_event_get_target(e));
    if (i < SYSCONF_TIMEOUT_COUNT) {
        sysconf_set_screen_timeout(SYSCONF_TIMEOUTS[i]);
    }
}

static void build_display(void)
{
    const sysconf_t *c = sysconf_get();
    begin_page(PAGE_DISPLAY, "Display", true);
    s_bright_label = row_text("", 0xFFFFFF);
    lv_label_set_text_fmt(s_bright_label, "Brightness  %d%%", c->brightness);
    row_slider(c->brightness, 5, 100, 0xFFC107, brightness_event);

    row_text("Screen off after", 0xFFFFFF);
    int sel = 0;
    for (int i = 0; i < SYSCONF_TIMEOUT_COUNT; i++) {
        if (SYSCONF_TIMEOUTS[i] == c->screen_timeout) {
            sel = i;
        }
    }
    lv_obj_t *r = roller(s_list, "Never\n15 seconds\n30 seconds\n1 minute\n2 minutes\n5 minutes", sel, 220, 3);
    lv_obj_add_event_cb(r, timeout_changed, LV_EVENT_VALUE_CHANGED, NULL);
    row_text("Tilt Rush and Level keep the screen on. Touch or press a button to wake it.", 0x757575);
}

// ================================================================ Time

static lv_obj_t *s_clock, *s_date, *s_sync_status;
static bool s_sync_requested;

static void refresh_time(void)
{
    char buf[48];
    const time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
    lv_label_set_text(s_clock, buf);
    strftime(buf, sizeof(buf), "%a %d %b %Y", &tm);
    lv_label_set_text(s_date, buf);

    if (net_time_synced()) {
        lv_label_set_text(s_sync_status, LV_SYMBOL_OK " Set from the internet");
        lv_obj_set_style_text_color(s_sync_status, lv_color_hex(COL_GOOD), 0);
    } else if (s_sync_requested && net_state() == NET_CONNECTED) {
        lv_label_set_text(s_sync_status, "Syncing...");
    } else if (net_state() != NET_CONNECTED) {
        lv_label_set_text(s_sync_status, sysconf_time_valid() ? "Connect Wi-Fi to keep it exact" : "Time not set: connect Wi-Fi or set it below");
        lv_obj_set_style_text_color(s_sync_status, lv_color_hex(sysconf_time_valid() ? COL_DIM : COL_WARN), 0);
    } else {
        lv_label_set_text(s_sync_status, "Waiting for the time server...");
    }
}

static void tz_changed(lv_event_t *e)
{
    sysconf_set_tz(lv_roller_get_selected(lv_event_get_target(e)));
    refresh_time();
}

static void sync_clicked(lv_event_t *e)
{
    s_sync_requested = true;
    net_sync_time();
    refresh_time();
}

static void build_time(void)
{
    static char tz_options[512];
    int n;
    const sysconf_tz_t *tz = sysconf_timezones(&n);
    if (!tz_options[0]) {
        size_t off = 0;
        for (int i = 0; i < n; i++) {
            off += snprintf(tz_options + off, sizeof(tz_options) - off, "%s%s", i ? "\n" : "", tz[i].label);
        }
    }

    begin_page(PAGE_TIME, "Time", true);
    s_clock = row_text("", 0xFFFFFF);
    lv_obj_set_style_text_font(s_clock, &lv_font_montserrat_48, 0);
    s_date = row_text("", COL_DIM);
    s_sync_status = row_text("", COL_DIM);
    if (net_state() == NET_CONNECTED) {
        row_button(LV_SYMBOL_REFRESH "  Sync now", COL_ACCENT, sync_clicked, NULL);
    }
    row_text("Time zone", 0xFFFFFF);
    lv_obj_t *r = roller(s_list, tz_options, sysconf_get()->tz, 260, 3);
    lv_obj_add_event_cb(r, tz_changed, LV_EVENT_VALUE_CHANGED, NULL);
    row_button("Set time and date", 0x424242, nav_clicked, (void *)PAGE_SET_TIME);
    s_refresh = refresh_time;
    refresh_time();
}

// ---------------------------------------------------------------- set time

static lv_obj_t *s_r_day, *s_r_mon, *s_r_year, *s_r_hour, *s_r_min;
#define YEAR_MIN 2025
#define YEAR_COUNT 16

static void save_time_clicked(lv_event_t *e)
{
    struct tm tm = {
        .tm_year = YEAR_MIN + (int)lv_roller_get_selected(s_r_year) - 1900,
        .tm_mon = lv_roller_get_selected(s_r_mon),
        .tm_mday = lv_roller_get_selected(s_r_day) + 1,
        .tm_hour = lv_roller_get_selected(s_r_hour),
        .tm_min = lv_roller_get_selected(s_r_min),
        .tm_isdst = -1, // let the time zone rules decide
    };
    sysconf_set_time(mktime(&tm));
    show_page(PAGE_TIME);
}

static void numbers(char *buf, size_t size, int from, int count, const char *fmt)
{
    size_t off = 0;
    for (int i = 0; i < count && off < size; i++) {
        off += snprintf(buf + off, size - off, i ? "\n" : "");
        off += snprintf(buf + off, size - off, fmt, from + i);
    }
}

static void build_set_time(void)
{
    static char days[128], years[96], hours[96], mins[192];
    numbers(days, sizeof(days), 1, 31, "%d");
    numbers(years, sizeof(years), YEAR_MIN, YEAR_COUNT, "%d");
    numbers(hours, sizeof(hours), 0, 24, "%02d");
    numbers(mins, sizeof(mins), 0, 60, "%02d");

    const time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    int year = tm.tm_year + 1900 - YEAR_MIN;
    year = year < 0 ? 0 : (year >= YEAR_COUNT ? YEAR_COUNT - 1 : year);

    begin_page(PAGE_SET_TIME, "Set time", false);
    s_r_day = roller(s_page, days, tm.tm_mday - 1, 76, 3);
    lv_obj_align(s_r_day, LV_ALIGN_CENTER, -118, -62);
    s_r_mon = roller(s_page, "Jan\nFeb\nMar\nApr\nMay\nJun\nJul\nAug\nSep\nOct\nNov\nDec", tm.tm_mon, 96, 3);
    lv_obj_align(s_r_mon, LV_ALIGN_CENTER, -14, -62);
    s_r_year = roller(s_page, years, year, 104, 3);
    lv_obj_align(s_r_year, LV_ALIGN_CENTER, 98, -62);

    s_r_hour = roller(s_page, hours, tm.tm_hour, 84, 3);
    lv_obj_align(s_r_hour, LV_ALIGN_CENTER, -52, 66);
    s_r_min = roller(s_page, mins, tm.tm_min, 84, 3);
    lv_obj_align(s_r_min, LV_ALIGN_CENTER, 52, 66);
    lv_obj_t *colon = label(s_page, ":", 0xFFFFFF);
    lv_obj_align(colon, LV_ALIGN_CENTER, 0, 66);

    lv_obj_t *save = pill(s_page, 160, 52, COL_ACCENT, true);
    lv_obj_align(save, LV_ALIGN_CENTER, 0, 160);
    lv_obj_t *l = label(save, "Save", 0xFFFFFF);
    lv_obj_center(l);
    lv_obj_add_event_cb(save, save_time_clicked, LV_EVENT_CLICKED, NULL);
}

// ================================================================ About

enum { AB_RAM, AB_PSRAM, AB_BATTERY, AB_IP, AB_UPTIME, AB_COUNT };
static lv_obj_t *s_about[AB_COUNT];

static lv_obj_t *row_info(const char *key, const char *value)
{
    lv_obj_t *box = lv_obj_create(s_list);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, ROW_W, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *k = lv_label_create(box);
    lv_obj_set_style_text_font(k, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(k, lv_color_hex(0x757575), 0);
    lv_label_set_text(k, key);
    lv_obj_t *v = label(box, value, 0xFFFFFF);
    lv_obj_set_width(v, ROW_W);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(v, LV_LABEL_LONG_WRAP);
    return v;
}

static void refresh_about(void)
{
    char buf[48];
    snprintf(buf, sizeof(buf), "%u KB free (min %u KB)", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024));
    lv_label_set_text(s_about[AB_RAM], buf);
    snprintf(buf, sizeof(buf), "%.1f MB free", heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1048576.0);
    lv_label_set_text(s_about[AB_PSRAM], buf);
    const int pct = board_battery_percent();
    if (pct < 0) {
        lv_label_set_text(s_about[AB_BATTERY], "Not detected (USB power)");
    } else {
        snprintf(buf, sizeof(buf), "%d%%%s", pct, board_battery_charging() ? ", charging" : "");
        lv_label_set_text(s_about[AB_BATTERY], buf);
    }
    lv_label_set_text(s_about[AB_IP], net_ip()[0] ? net_ip() : "-");
    const int64_t s = esp_timer_get_time() / 1000000;
    snprintf(buf, sizeof(buf), "%dh %02dm %02ds", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
    lv_label_set_text(s_about[AB_UPTIME], buf);
}

static void build_about(void)
{
    char buf[64];
    begin_page(PAGE_ABOUT, "About", true);

    esp_chip_info_t chip;
    esp_chip_info(&chip);
    snprintf(buf, sizeof(buf), "ESP32-S3 rev v%d.%d, %d cores", chip.revision / 100, chip.revision % 100, chip.cores);
    row_info("Chip", buf);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    snprintf(buf, sizeof(buf), "%u MB flash, %u MB PSRAM", (unsigned)(flash >> 20), (unsigned)(esp_psram_get_size() >> 20));
    row_info("Memory", buf);
    s_about[AB_RAM] = row_info("Internal RAM", "");
    s_about[AB_PSRAM] = row_info("PSRAM", "");
    s_about[AB_BATTERY] = row_info("Battery", "");
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    row_info("Wi-Fi MAC", buf);
    s_about[AB_IP] = row_info("IP address", "");
    row_info("Bluetooth name", ble_link_name());
    s_about[AB_UPTIME] = row_info("Uptime", "");
    const esp_app_desc_t *app = esp_app_get_description();
    snprintf(buf, sizeof(buf), "%s %s", app->date, app->time);
    row_info("Firmware built", buf);
    row_info("ESP-IDF", esp_get_idf_version());
    row_info("Board", "Waveshare ESP32-S3 Touch AMOLED 1.75");
    s_refresh = refresh_about;
    refresh_about();
}

// ================================================================ System

enum { SYS_RESTART, SYS_POWER_OFF, SYS_RESET, SYS_COUNT };
static const char *const SYS_TEXT[SYS_COUNT] = {LV_SYMBOL_REFRESH "  Restart", LV_SYMBOL_POWER "  Power off",
                                                 LV_SYMBOL_TRASH "  Reset settings"};
static lv_obj_t *s_sys_label[SYS_COUNT], *s_sys_note;
static int s_armed = -1;
static uint32_t s_armed_at;

static void refresh_system(void)
{
    if (s_armed >= 0 && lv_tick_elaps(s_armed_at) > 3000) {
        lv_label_set_text(s_sys_label[s_armed], SYS_TEXT[s_armed]);
        s_armed = -1;
    }
}

static void system_clicked(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_armed != i) {
        // First tap arms it; a second tap within 3 s confirms
        refresh_system();
        if (s_armed >= 0) {
            lv_label_set_text(s_sys_label[s_armed], SYS_TEXT[s_armed]);
        }
        s_armed = i;
        s_armed_at = lv_tick_get();
        lv_label_set_text(s_sys_label[i], "Tap again to confirm");
        return;
    }
    s_armed = -1;
    switch (i) {
    case SYS_RESTART:
        esp_restart();
        break;
    case SYS_POWER_OFF:
        if (board_power_off() != ESP_OK) {
            lv_label_set_text(s_sys_note, "Could not reach the power chip");
        }
        break;
    case SYS_RESET:
        net_forget();
        sysconf_reset();
        net_set_enabled(false);
        ble_link_set_enabled(false);
        lv_label_set_text(s_sys_label[i], SYS_TEXT[i]);
        lv_label_set_text(s_sys_note, LV_SYMBOL_OK " Settings reset");
        break;
    }
}

static void build_system(void)
{
    static const uint32_t colors[SYS_COUNT] = {0xEF6C00, 0xC62828, 0x424242};
    begin_page(PAGE_SYSTEM, "System", true);
    s_armed = -1;
    for (int i = 0; i < SYS_COUNT; i++) {
        s_sys_label[i] = row_button(SYS_TEXT[i], colors[i], system_clicked, (void *)(intptr_t)i);
    }
    s_sys_note = row_text("Press the top button to turn the watch back on. "
                          "Reset restores defaults and forgets the Wi-Fi network.",
                          0x757575);
    s_refresh = refresh_system;
}

// ================================================================ app

static void show_page(page_t page)
{
    switch (page) {
    case PAGE_MAIN: build_main(); break;
    case PAGE_WIFI: build_wifi(); break;
    case PAGE_PASSWORD: build_password(); break;
    case PAGE_BT: build_bt(); break;
    case PAGE_SOUND: build_sound(); break;
    case PAGE_DISPLAY: build_display(); break;
    case PAGE_TIME: build_time(); break;
    case PAGE_SET_TIME: build_set_time(); break;
    case PAGE_ABOUT: build_about(); break;
    case PAGE_SYSTEM: build_system(); break;
    }
}

static bool back(void)
{
    switch (s_page_id) {
    case PAGE_MAIN:
        return false; // close the app
    case PAGE_PASSWORD:
        show_page(PAGE_WIFI);
        break;
    case PAGE_SET_TIME:
        show_page(PAGE_TIME);
        break;
    default:
        show_page(PAGE_MAIN);
        break;
    }
    return true;
}

static void tick(lv_timer_t *t)
{
    if (s_refresh) {
        s_refresh();
    }
}

static void start(lv_obj_t *screen)
{
    s_scr = screen;
    s_page = NULL;
    s_sync_requested = false;
    show_page(PAGE_MAIN);
    app_timer_create(tick, 500, NULL);
}

static void stop(void)
{
    s_page = NULL;
    s_list = NULL;
    s_refresh = NULL;
}

static void glance(char *buf, size_t size)
{
    if (net_state() == NET_CONNECTED) {
        snprintf(buf, size, LV_SYMBOL_WIFI " %s", net_ssid());
        return;
    }
    const int pct = board_battery_percent();
    if (pct >= 0) {
        snprintf(buf, size, "Battery %d%%", pct);
    } else {
        snprintf(buf, size, "Wi-Fi, sound, time");
    }
}

#ifdef APP_SELFTEST
void settings_selftest_page(int page)
{
    if (page >= PAGE_MAIN && page <= PAGE_SYSTEM) {
        show_page((page_t)page);
    }
}
#endif

const app_t app_settings = {
    .name = "Settings",
    .icon = LV_SYMBOL_SETTINGS,
    .color = 0x607D8B,
    .start = start,
    .stop = stop,
    .glance = glance,
    .back = back,
};
