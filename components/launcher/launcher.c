// Temporary launcher: a plain scrolling list. Replaced by the real design.
#include "launcher.h"

static void on_click(lv_event_t *e)
{
    app_open(lv_event_get_user_data(e));
}

lv_obj_t *launcher_create(const app_t *const *apps, size_t count)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(scr, 120, 0);
    lv_obj_set_style_pad_row(scr, 16, 0);
    for (size_t i = 0; i < count; i++) {
        lv_obj_t *btn = lv_button_create(scr);
        lv_obj_set_size(btn, 240, 64);
        lv_obj_set_style_bg_color(btn, lv_color_hex(apps[i]->color), 0);
        lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, (void *)apps[i]);
        lv_obj_t *l = lv_label_create(btn);
        lv_label_set_text_fmt(l, "%s  %s", apps[i]->icon, apps[i]->name);
        lv_obj_center(l);
    }
    return scr;
}

void launcher_on_home(void)
{
}
