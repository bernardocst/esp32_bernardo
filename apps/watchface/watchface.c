// Watch face, the home screen: analog clock, the date, Wi-Fi and the battery
// level from the AXP2101. Shown at boot and by the top button.
//
// The system clock is set at boot by sysconf (from the PCF85063 RTC, or the
// build time if it was never set) and kept exact over Wi-Fi; Settings > Time
// picks the time zone.
#include <stdio.h>
#include <string.h>
#include "app_core.h"
#include "board_extras.h"
#include "net.h"
#include "lvgl.h"

static lv_obj_t *s_scale, *s_hour, *s_min, *s_sec, *s_date, *s_batt;
static int s_ticks;

static void refresh(lv_timer_t *t)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);

    lv_scale_set_line_needle_value(s_scale, s_hour, 110, (tm.tm_hour % 12) * 5 + tm.tm_min / 12);
    lv_scale_set_line_needle_value(s_scale, s_min, 165, tm.tm_min);
    lv_scale_set_line_needle_value(s_scale, s_sec, 185, tm.tm_sec);

    char buf[32];
    strftime(buf, sizeof(buf), "%a %d %b", &tm);
    lv_label_set_text(s_date, buf);

    if (s_ticks++ % 5 == 0) { // status every 5 s
        const char *wifi = net_state() == NET_CONNECTED ? LV_SYMBOL_WIFI "  " : "";
        int pct = board_battery_percent();
        if (pct < 0) {
            lv_label_set_text_fmt(s_batt, "%sUSB", wifi);
        } else {
            lv_label_set_text_fmt(s_batt, "%s%s %d%%", wifi,
                                  board_battery_charging() ? LV_SYMBOL_CHARGE : LV_SYMBOL_BATTERY_FULL, pct);
        }
    }
}

static lv_obj_t *make_hand(lv_obj_t *parent, int width, lv_color_t color)
{
    lv_obj_t *line = lv_line_create(parent);
    lv_obj_set_style_line_width(line, width, 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    lv_obj_set_style_line_color(line, color, 0);
    return line;
}

static void start(lv_obj_t *scr)
{
    s_ticks = 0;

    s_date = lv_label_create(scr);
    lv_obj_set_style_text_font(s_date, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_date, lv_color_hex(0xB0BEC5), 0);
    lv_obj_align(s_date, LV_ALIGN_CENTER, 0, 70);

    s_batt = lv_label_create(scr);
    lv_obj_set_style_text_font(s_batt, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_batt, lv_palette_main(LV_PALETTE_GREEN), 0);
    lv_obj_align(s_batt, LV_ALIGN_CENTER, 0, -70);

    // Dial: 60 minute ticks, a number every 5
    s_scale = lv_scale_create(scr);
    lv_obj_set_size(s_scale, 440, 440);
    lv_obj_center(s_scale);
    lv_scale_set_mode(s_scale, LV_SCALE_MODE_ROUND_INNER);
    lv_scale_set_range(s_scale, 0, 60);
    lv_scale_set_angle_range(s_scale, 360);
    lv_scale_set_rotation(s_scale, 270);
    lv_scale_set_total_tick_count(s_scale, 61);
    lv_scale_set_major_tick_every(s_scale, 5);
    lv_scale_set_label_show(s_scale, true);
    static const char *hours[] = {"12", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", NULL};
    lv_scale_set_text_src(s_scale, hours);
    lv_obj_set_style_bg_opa(s_scale, LV_OPA_TRANSP, 0);
    lv_obj_set_style_arc_opa(s_scale, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_length(s_scale, 18, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(s_scale, 4, LV_PART_INDICATOR);
    lv_obj_set_style_line_color(s_scale, lv_color_white(), LV_PART_INDICATOR);
    lv_obj_set_style_length(s_scale, 8, LV_PART_ITEMS);
    lv_obj_set_style_line_width(s_scale, 2, LV_PART_ITEMS);
    lv_obj_set_style_line_color(s_scale, lv_color_hex(0x607D8B), LV_PART_ITEMS);
    lv_obj_set_style_text_font(s_scale, &lv_font_montserrat_28, LV_PART_INDICATOR);
    lv_obj_set_style_text_color(s_scale, lv_color_white(), LV_PART_INDICATOR);

    s_hour = make_hand(s_scale, 12, lv_color_white());
    s_min = make_hand(s_scale, 8, lv_color_white());
    s_sec = make_hand(s_scale, 3, lv_palette_main(LV_PALETTE_DEEP_ORANGE));

    lv_obj_t *cap = lv_obj_create(scr);
    lv_obj_set_size(cap, 22, 22);
    lv_obj_set_style_radius(cap, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(cap, lv_palette_main(LV_PALETTE_DEEP_ORANGE), 0);
    lv_obj_set_style_border_width(cap, 0, 0);
    lv_obj_center(cap);

    refresh(NULL);
    app_timer_create(refresh, 1000, NULL);
}

static void glance(char *buf, size_t size)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year < 125) {
        snprintf(buf, size, "Not set");
    } else {
        strftime(buf, size, "%H:%M", &tm);
    }
}

const app_t app_watchface = {
    .name = "Clock",
    .icon = LV_SYMBOL_BELL,
    .color = 0xFF7043,
    .start = start,
    .glance = glance,
};
