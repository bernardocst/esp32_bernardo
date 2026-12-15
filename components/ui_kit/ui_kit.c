#include "ui_kit.h"

#define LIST_Y 84

lv_obj_t *ui_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

lv_obj_t *ui_page(lv_obj_t *parent, const char *title, lv_event_cb_t back_cb, lv_obj_t **list)
{
    lv_obj_t *page = lv_obj_create(parent);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    lv_obj_remove_flag(page, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = ui_label(page, "", &lv_font_montserrat_20, back_cb ? 0xB0BEC5 : 0xFFFFFF);
    lv_obj_set_style_pad_all(t, 10, 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(t, 280, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 28);
    if (back_cb) {
        lv_label_set_text_fmt(t, LV_SYMBOL_LEFT "  %s", title);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, back_cb, LV_EVENT_CLICKED, NULL);
    } else {
        lv_label_set_text(t, title);
    }

    if (list) {
        lv_obj_t *l = lv_obj_create(page);
        lv_obj_remove_style_all(l);
        lv_obj_set_size(l, LV_PCT(100), lv_display_get_vertical_resolution(NULL) - LIST_Y);
        lv_obj_set_y(l, LIST_Y);
        lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(l, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(l, 10, 0);
        lv_obj_set_style_pad_top(l, 6, 0);
        lv_obj_set_style_pad_bottom(l, 150, 0); // lets the last rows scroll clear of the round bottom
        lv_obj_set_scroll_dir(l, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_OFF);
        *list = l;
    }
    return page;
}

static lv_obj_t *pill(lv_obj_t *parent, int w, uint32_t color, bool clickable)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, UI_ROW_H);
    lv_obj_set_style_radius(o, UI_ROW_H / 2, 0);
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

lv_obj_t *ui_row(lv_obj_t *list, const char *text, const char *value, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *r = pill(list, UI_ROW_W, UI_COL_ROW, cb != NULL);
    lv_obj_t *v = ui_label(r, value ? value : "", &lv_font_montserrat_20, UI_COL_DIM);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(v, 130, 0);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_t *l = ui_label(r, text, &lv_font_montserrat_20, 0xFFFFFF);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    // The text gets what the value doesn't use
    lv_obj_update_layout(v);
    lv_obj_set_width(l, UI_ROW_W - 44 - lv_obj_get_width(v) - (value && value[0] ? 12 : 0));
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    if (cb) {
        lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, user_data);
    }
    return r;
}

lv_obj_t *ui_row_text(lv_obj_t *row)
{
    return lv_obj_get_child(row, 1);
}

lv_obj_t *ui_row_value(lv_obj_t *row)
{
    return lv_obj_get_child(row, 0);
}

lv_obj_t *ui_text(lv_obj_t *list, const char *text, uint32_t color)
{
    lv_obj_t *l = ui_label(list, text, &lv_font_montserrat_20, color);
    lv_obj_set_width(l, UI_ROW_W - 20);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

lv_obj_t *ui_button(lv_obj_t *list, const char *text, uint32_t color, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *r = pill(list, UI_ROW_W - 40, color, true);
    lv_obj_t *l = ui_label(r, text, &lv_font_montserrat_20, 0xFFFFFF);
    lv_obj_center(l);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, user_data);
    return l;
}
