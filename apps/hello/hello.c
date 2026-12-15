// Hello: the smallest useful app. A tap counter, plus a ring around the edge
// of the round screen that sets the AMOLED brightness.
#include <stdio.h>
#include "app_core.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"

static lv_obj_t *s_count_label;
static int s_count;

static void on_tap(lv_event_t *e)
{
    lv_label_set_text_fmt(s_count_label, "%d", ++s_count);
}

static void on_brightness(lv_event_t *e)
{
    lv_obj_t *arc = lv_event_get_target_obj(e);
    bsp_display_brightness_set(lv_arc_get_value(arc));
}

static void start(lv_obj_t *scr)
{
    s_count = 0;

    // Brightness ring hugging the edge of the 466 px circle
    lv_obj_t *arc = lv_arc_create(scr);
    lv_obj_set_size(arc, 446, 446);
    lv_obj_center(arc);
    lv_arc_set_range(arc, 5, 100);
    lv_arc_set_value(arc, bsp_display_brightness_get());
    lv_obj_set_style_arc_width(arc, 16, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 16, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_palette_main(LV_PALETTE_AMBER), LV_PART_INDICATOR);
    lv_obj_add_event_cb(arc, on_brightness, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Hello, AMOLED");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -120);

    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_set_size(btn, 180, 180);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(btn);
    lv_obj_add_event_cb(btn, on_tap, LV_EVENT_CLICKED, NULL);

    s_count_label = lv_label_create(btn);
    lv_label_set_text(s_count_label, "0");
    lv_obj_set_style_text_font(s_count_label, &lv_font_montserrat_48, 0);
    lv_obj_center(s_count_label);

    lv_obj_t *hint = lv_label_create(scr);
    lv_label_set_text(hint, "Tap the button\nDrag the ring for brightness");
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x9E9E9E), 0);
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 135);
}

static void glance(char *buf, size_t size)
{
    snprintf(buf, size, "Light %d%%", bsp_display_brightness_get());
}

const app_t app_hello = {
    .name = "Hello",
    .icon = LV_SYMBOL_HOME,
    .color = 0x2196F3,
    .start = start,
    .glance = glance,
};
