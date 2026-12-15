// Paint: finger painting on a full-screen LVGL canvas kept in PSRAM.
// Colour dots along the bottom edge, a clear button at the top.
#include <math.h>
#include "app_core.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "esp_heap_caps.h"
#include "lvgl.h"

#define W BSP_LCD_H_RES
#define H BSP_LCD_V_RES
#define BRUSH_WIDTH 10

static lv_obj_t *s_canvas;
static void *s_buf;
static lv_obj_t *s_selected;
static lv_color_t s_brush;
static lv_point_t s_last;
static bool s_drawing;

static void on_draw(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_drawing = false;
        return;
    }
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    if (!s_drawing) {
        s_last = p;
        s_drawing = true;
    }

    lv_layer_t layer;
    lv_canvas_init_layer(s_canvas, &layer);
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = s_brush;
    line.width = BRUSH_WIDTH;
    line.round_start = 1;
    line.round_end = 1;
    line.p1.x = s_last.x;
    line.p1.y = s_last.y;
    line.p2.x = p.x + (p.x == s_last.x && p.y == s_last.y); // a zero-length line draws nothing
    line.p2.y = p.y;
    lv_draw_line(&layer, &line);
    lv_canvas_finish_layer(s_canvas, &layer);

    s_last = p;
}

static void select_swatch(lv_obj_t *swatch)
{
    if (s_selected) {
        lv_obj_set_style_border_width(s_selected, 2, 0);
    }
    s_selected = swatch;
    lv_obj_set_style_border_width(swatch, 6, 0);
    s_brush = lv_obj_get_style_bg_color(swatch, 0);
}

static void on_swatch(lv_event_t *e)
{
    select_swatch(lv_event_get_target_obj(e));
}

static void on_clear(lv_event_t *e)
{
    lv_canvas_fill_bg(s_canvas, lv_color_black(), LV_OPA_COVER);
}

static void start(lv_obj_t *scr)
{
    // 466 x 466 x 2 bytes = 424 KB, far too big for internal RAM
    s_buf = heap_caps_aligned_alloc(64, W * H * 2, MALLOC_CAP_SPIRAM);
    if (!s_buf) {
        lv_obj_t *err = lv_label_create(scr);
        lv_label_set_text(err, "Not enough memory");
        lv_obj_center(err);
        return;
    }
    s_selected = NULL;
    s_drawing = false;

    s_canvas = lv_canvas_create(scr);
    lv_canvas_set_buffer(s_canvas, s_buf, W, H, LV_COLOR_FORMAT_RGB565);
    lv_canvas_fill_bg(s_canvas, lv_color_black(), LV_OPA_COVER);
    lv_obj_set_pos(s_canvas, 0, 0);
    lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_canvas, on_draw, LV_EVENT_ALL, NULL);

    // Colour dots on an arc near the bottom of the circle
    static const uint32_t colors[] = {0xFFFFFF, 0xF44336, 0xFF9800, 0xFFEB3B, 0x4CAF50, 0x2196F3, 0x9C27B0};
    const int n = sizeof(colors) / sizeof(colors[0]);
    for (int i = 0; i < n; i++) {
        float a = (40.0f + 100.0f * i / (n - 1)) * (float)M_PI / 180.0f; // 40..140 deg, 90 = straight down
        lv_obj_t *dot = lv_obj_create(scr);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 42, 42);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(colors[i]), 0);
        lv_obj_set_style_border_color(dot, lv_color_hex(0x9E9E9E), 0);
        lv_obj_set_style_border_width(dot, 2, 0);
        lv_obj_add_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(dot, LV_ALIGN_CENTER, (int)(190 * cosf(a)), (int)(190 * sinf(a)));
        lv_obj_add_event_cb(dot, on_swatch, LV_EVENT_CLICKED, NULL);
        if (i == 0) {
            select_swatch(dot);
        }
    }

    lv_obj_t *clear = lv_button_create(scr);
    lv_obj_set_size(clear, 110, 46);
    lv_obj_align(clear, LV_ALIGN_TOP_MID, 0, 26);
    lv_obj_add_event_cb(clear, on_clear, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(clear);
    lv_label_set_text(label, LV_SYMBOL_TRASH " Clear");
    lv_obj_center(label);
}

static void stop(void)
{
    heap_caps_free(s_buf);
    s_buf = NULL;
}

const app_t app_paint = {
    .name = "Paint",
    .icon = LV_SYMBOL_EDIT,
    .color = 0xE91E63,
    .start = start,
    .stop = stop,
};
