// Control panel: slides down over whatever is showing.
//
//        12:41
//      87%  charging          left arc  = brightness (drag along it)
//   (wifi)(bt)(mute)(gear)    right arc = volume
//      Home network
//
// The arcs are drawn by lv_arc but not clickable: the panel itself reads the
// touch angle, so the two arcs (which share one centre) never fight over it.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "ble_link.h"
#include "board_extras.h"
#include "net.h"
#include "panel.h"
#include "sfx.h"
#include "sysconf.h"

#define SIZE 466
#define ARC_D 446
#define ARC_W 30
#define ARC_HIT_R 170 // touches farther than this from the centre grab an arc
#define BTN_D 64
#define COL_ARC_BG 0x262626
#define COL_LIGHT 0xFFC107
#define COL_VOLUME 0x00BCD4
#define COL_OFF 0x2A2A2A
#define COL_ON 0x1E88E5

enum { DRAG_NONE, DRAG_LIGHT, DRAG_VOLUME, DRAG_SWIPE };
enum { BTN_WIFI, BTN_BT, BTN_MUTE, BTN_SETTINGS, BTN_COUNT };

static lv_obj_t *s_panel, *s_arc_light, *s_arc_vol, *s_vol_icon;
static lv_obj_t *s_time, *s_info, *s_status, *s_btn[BTN_COUNT];
static lv_timer_t *s_refresh;
static bool s_closing;
static int s_drag;
static lv_point_t s_press;
static uint32_t s_info_until; // show the slider value instead of the battery until then
static int s_unmute_volume = 60;

static const sfx_note_t SND_VOL[] = {{1320, 1320, 60, 80, SFX_PLUCK}};
static const sfx_note_t SND_TOGGLE[] = {{1800, 1800, 20, 70, SFX_PLUCK}};

static void ui_sound(const sfx_note_t *n)
{
    if (sysconf_get()->ui_sounds) {
        sfx_play(n, 1, 0);
    }
}

// ---------------------------------------------------------------- refresh

static void style_button(int i, bool on)
{
    lv_obj_set_style_bg_color(s_btn[i], lv_color_hex(on ? COL_ON : COL_OFF), 0);
}

static void refresh(lv_timer_t *t)
{
    if (!s_panel) {
        return;
    }
    char buf[48];
    const time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(buf, sizeof(buf), "%H:%M", &tm);
    lv_label_set_text(s_time, buf);

    if (lv_tick_get() > s_info_until) {
        const int pct = board_battery_percent();
        if (pct < 0) {
            lv_label_set_text(s_info, LV_SYMBOL_USB " USB power");
        } else {
            snprintf(buf, sizeof(buf), "%s %d%%%s", pct > 60 ? LV_SYMBOL_BATTERY_3 : pct > 25 ? LV_SYMBOL_BATTERY_2 : LV_SYMBOL_BATTERY_1,
                     pct, board_battery_charging() ? "  " LV_SYMBOL_CHARGE : "");
            lv_label_set_text(s_info, buf);
        }
    }

    const net_state_t ns = net_state();
    const ble_link_state_t bs = ble_link_state();
    const int vol = sysconf_get()->volume;
    style_button(BTN_WIFI, ns != NET_OFF);
    style_button(BTN_BT, bs != BLE_LINK_OFF);
    style_button(BTN_MUTE, vol == 0);
    lv_label_set_text(lv_obj_get_child(s_btn[BTN_MUTE], 0), vol == 0 ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);
    lv_label_set_text(s_vol_icon, vol == 0 ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);
    lv_arc_set_value(s_arc_vol, vol);

    switch (ns) {
    case NET_OFF:
        lv_label_set_text(s_status, "Wi-Fi off");
        break;
    case NET_IDLE:
        lv_label_set_text(s_status, net_ssid()[0] ? "Not connected" : "No network set");
        break;
    case NET_CONNECTING:
        lv_label_set_text(s_status, "Connecting...");
        break;
    case NET_CONNECTED:
        lv_label_set_text(s_status, net_ssid());
        break;
    }
}

// ---------------------------------------------------------------- input

static float touch_angle(const lv_point_t *p, float *radius)
{
    const float dx = p->x - SIZE / 2, dy = p->y - SIZE / 2;
    *radius = sqrtf(dx * dx + dy * dy);
    float a = atan2f(dy, dx) * 180.0f / (float)M_PI; // 0 = 3 o'clock, clockwise
    return a < 0 ? a + 360.0f : a;
}

static int clamp100(float v)
{
    return v < 0 ? 0 : (v > 100 ? 100 : (int)lroundf(v));
}

static void show_info(const char *fmt, int value)
{
    char buf[32];
    snprintf(buf, sizeof(buf), fmt, value);
    lv_label_set_text(s_info, buf);
    s_info_until = lv_tick_get() + 1500;
}

static void drag_to(float angle)
{
    if (s_drag == DRAG_LIGHT) {
        // Left arc runs from 120 deg (bottom) to 240 deg (top)
        int v = clamp100((angle - 120.0f) / 120.0f * 100.0f);
        if (v < 5) {
            v = 5;
        }
        if (v != sysconf_get()->brightness) {
            sysconf_set_brightness(v);
            lv_arc_set_value(s_arc_light, v);
        }
        show_info(LV_SYMBOL_EYE_OPEN " %d%%", v);
    } else {
        // Right arc runs from 60 deg (bottom) up to 300 deg (top), anticlockwise
        const float a = angle < 180.0f ? angle + 360.0f : angle;
        const int v = clamp100((420.0f - a) / 120.0f * 100.0f);
        if (v != sysconf_get()->volume) {
            sysconf_set_volume(v);
            lv_arc_set_value(s_arc_vol, v);
            lv_label_set_text(s_vol_icon, v == 0 ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);
        }
        show_info(LV_SYMBOL_VOLUME_MAX " %d%%", v);
    }
}

static void on_input(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    float r;
    const float a = touch_angle(&p, &r);

    if (code == LV_EVENT_PRESSED) {
        s_press = p;
        s_drag = DRAG_SWIPE;
        if (r > ARC_HIT_R) {
            if (a > 110.0f && a < 250.0f) {
                s_drag = DRAG_LIGHT;
            } else if (a > 290.0f || a < 70.0f) {
                s_drag = DRAG_VOLUME;
            }
        }
        if (s_drag != DRAG_SWIPE) {
            drag_to(a);
        }
    } else if (code == LV_EVENT_PRESSING) {
        if (s_drag == DRAG_SWIPE) {
            if (s_press.y - p.y > 60 && abs(p.x - s_press.x) < s_press.y - p.y) {
                s_drag = DRAG_NONE;
                lv_indev_wait_release(lv_indev_active());
                panel_close();
            }
        } else if (s_drag != DRAG_NONE) {
            drag_to(a);
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (s_drag == DRAG_VOLUME) {
            sfx_play(SND_VOL, 1, 0); // let the new volume be heard
        }
        s_drag = DRAG_NONE;
    }
}

static void on_button(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    ui_sound(SND_TOGGLE);
    switch (i) {
    case BTN_WIFI:
        net_set_enabled(net_state() == NET_OFF);
        break;
    case BTN_BT:
        ble_link_set_enabled(ble_link_state() == BLE_LINK_OFF);
        break;
    case BTN_MUTE: {
        const int vol = sysconf_get()->volume;
        if (vol > 0) {
            s_unmute_volume = vol;
            sysconf_set_volume(0);
        } else {
            sysconf_set_volume(s_unmute_volume > 0 ? s_unmute_volume : 60);
            sfx_play(SND_VOL, 1, 0);
        }
        break;
    }
    case BTN_SETTINGS: {
        const app_t *settings = app_core_settings_app();
        panel_close();
        if (settings) {
            app_switch(settings);
        }
        return;
    }
    }
    refresh(NULL);
}

// ---------------------------------------------------------------- build

static lv_obj_t *make_arc(int rotation, int value, uint32_t color, bool reverse)
{
    lv_obj_t *arc = lv_arc_create(s_panel);
    lv_obj_set_size(arc, ARC_D, ARC_D);
    lv_obj_center(arc);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_rotation(arc, rotation);
    lv_arc_set_bg_angles(arc, 0, 120);
    lv_arc_set_range(arc, 0, 100);
    if (reverse) {
        lv_arc_set_mode(arc, LV_ARC_MODE_REVERSE);
    }
    lv_arc_set_value(arc, value);
    lv_obj_set_style_arc_width(arc, ARC_W, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, ARC_W, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(COL_ARC_BG), LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
    return arc;
}

static lv_obj_t *make_label(const lv_font_t *font, uint32_t color, int y)
{
    lv_obj_t *l = lv_label_create(s_panel);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, y);
    lv_label_set_text(l, "");
    return l;
}

static void y_cb(void *obj, int32_t v)
{
    lv_obj_set_y(obj, v);
}

static void closed(lv_anim_t *a)
{
    lv_obj_delete(s_panel);
    s_panel = NULL;
    s_closing = false;
}

void panel_open(void)
{
    if (s_panel) {
        return;
    }
    const sysconf_t *c = sysconf_get();

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, SIZE, SIZE);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_90, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_panel, on_input, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_panel, on_input, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_panel, on_input, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_panel, on_input, LV_EVENT_PRESS_LOST, NULL);

    s_arc_light = make_arc(120, c->brightness, COL_LIGHT, false);
    s_arc_vol = make_arc(300, c->volume, COL_VOLUME, true);

    lv_obj_t *li = make_label(&lv_font_montserrat_20, COL_LIGHT, 0);
    lv_label_set_text(li, LV_SYMBOL_EYE_OPEN);
    lv_obj_align(li, LV_ALIGN_CENTER, -172, 0);
    s_vol_icon = make_label(&lv_font_montserrat_20, COL_VOLUME, 0);
    lv_obj_align(s_vol_icon, LV_ALIGN_CENTER, 172, 0);

    s_time = make_label(&lv_font_montserrat_48, 0xFFFFFF, -110);
    s_info = make_label(&lv_font_montserrat_20, 0xBBBBBB, -58);

    static const char *icons[BTN_COUNT] = {LV_SYMBOL_WIFI, LV_SYMBOL_BLUETOOTH, LV_SYMBOL_VOLUME_MAX, LV_SYMBOL_SETTINGS};
    for (int i = 0; i < BTN_COUNT; i++) {
        lv_obj_t *b = lv_button_create(s_panel);
        lv_obj_set_size(b, BTN_D, BTN_D);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(COL_OFF), 0);
        lv_obj_align(b, LV_ALIGN_CENTER, (i - 1.5f) * (BTN_D + 12), 18);
        lv_obj_add_event_cb(b, on_button, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
        lv_label_set_text(l, icons[i]);
        lv_obj_center(l);
        s_btn[i] = b;
    }

    s_status = make_label(&lv_font_montserrat_20, 0x9E9E9E, 82);
    lv_obj_t *hint = make_label(&lv_font_montserrat_14, 0x616161, 150);
    lv_label_set_text(hint, LV_SYMBOL_UP "  swipe up to close");

    s_info_until = 0;
    refresh(NULL);
    s_refresh = lv_timer_create(refresh, 500, NULL);

    // Slide down from the top
    lv_obj_set_y(s_panel, -SIZE);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_panel);
    lv_anim_set_exec_cb(&a, y_cb);
    lv_anim_set_values(&a, -SIZE, 0);
    lv_anim_set_duration(&a, 220);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

void panel_close(void)
{
    if (!s_panel || s_closing) {
        return;
    }
    s_closing = true;
    if (s_refresh) {
        lv_timer_delete(s_refresh);
        s_refresh = NULL;
    }
    lv_anim_delete(s_panel, y_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_panel);
    lv_anim_set_exec_cb(&a, y_cb);
    lv_anim_set_values(&a, lv_obj_get_y(s_panel), -SIZE);
    lv_anim_set_duration(&a, 180);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
    lv_anim_set_completed_cb(&a, closed);
    lv_anim_start(&a);
}

void panel_toggle(void)
{
    if (s_panel && !s_closing) {
        panel_close();
    } else if (!s_panel) {
        panel_open();
    }
}

bool panel_is_open(void)
{
    return s_panel && !s_closing;
}
