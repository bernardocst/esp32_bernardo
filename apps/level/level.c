// Level: a bubble level using the QMI8658 accelerometer. Lay the board
// flat and the bubble sits in the middle and turns green.
//
// Axis directions come from board_imu_read_tilt() in common/components/board_extras.
#include <math.h>
#include <stdio.h>
#include "app_core.h"
#include "board_extras.h"
#include "lvgl.h"

#define MAX_OFFSET 170   // px from the centre at full tilt
#define DEG_FOR_MAX 30.0f // tilt that pushes the bubble to the edge
#define LEVEL_DEG 1.0f

static lv_obj_t *s_bubble, *s_readout;
static float s_fx, s_fy;

static void ring(lv_obj_t *parent, int diameter)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, diameter, diameter);
    lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(r, 2, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(0x455A64), 0);
    lv_obj_center(r);
}

static void update(lv_timer_t *t)
{
    float x, y;
    if (board_imu_read_tilt(&x, &y) != ESP_OK) {
        return;
    }
    // Low-pass filter so the bubble glides instead of jittering
    s_fx += 0.2f * (x - s_fx);
    s_fy += 0.2f * (y - s_fy);

    // Tilt angles; positive means the right / bottom edge is lower
    float roll = asinf(fmaxf(-1.0f, fminf(1.0f, s_fx))) * 180.0f / (float)M_PI;
    float pitch = asinf(fmaxf(-1.0f, fminf(1.0f, s_fy))) * 180.0f / (float)M_PI;

    // The bubble floats to the high side
    float dx = -roll / DEG_FOR_MAX * MAX_OFFSET;
    float dy = -pitch / DEG_FOR_MAX * MAX_OFFSET;
    float d = sqrtf(dx * dx + dy * dy);
    if (d > MAX_OFFSET) {
        dx *= MAX_OFFSET / d;
        dy *= MAX_OFFSET / d;
    }
    lv_obj_align(s_bubble, LV_ALIGN_CENTER, (int)dx, (int)dy);

    bool level = fabsf(roll) < LEVEL_DEG && fabsf(pitch) < LEVEL_DEG;
    lv_obj_set_style_bg_color(s_bubble, lv_palette_main(level ? LV_PALETTE_GREEN : LV_PALETTE_AMBER), 0);
    lv_label_set_text_fmt(s_readout, "X %+.1f°   Y %+.1f°", (double)roll, (double)pitch);
}

static void start(lv_obj_t *scr)
{
    s_fx = s_fy = 0;

    ring(scr, 400);
    ring(scr, 260);
    ring(scr, 80);

    s_bubble = lv_obj_create(scr);
    lv_obj_remove_style_all(s_bubble);
    lv_obj_set_size(s_bubble, 64, 64);
    lv_obj_set_style_radius(s_bubble, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_bubble, LV_OPA_80, 0);
    lv_obj_set_style_bg_color(s_bubble, lv_palette_main(LV_PALETTE_AMBER), 0);
    lv_obj_center(s_bubble);

    s_readout = lv_label_create(scr);
    lv_obj_set_style_text_font(s_readout, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_readout, lv_color_white(), 0);
    lv_obj_align(s_readout, LV_ALIGN_BOTTOM_MID, 0, -40);

    float x, y;
    if (board_imu_read_tilt(&x, &y) == ESP_OK) {
        lv_label_set_text(s_readout, "");
        app_timer_create(update, 30, NULL);
    } else {
        lv_label_set_text(s_readout, "IMU not found");
    }
}

static void glance(char *buf, size_t size)
{
    float x, y;
    if (board_imu_read_tilt(&x, &y) == ESP_OK) {
        const float g = fminf(1.0f, sqrtf(x * x + y * y));
        snprintf(buf, size, "Tilt %.0f°", (double)(asinf(g) * 180.0f / (float)M_PI));
    }
}

const app_t app_level = {
    .name = "Level",
    .icon = LV_SYMBOL_GPS,
    .color = 0x8BC34A,
    .start = start,
    .glance = glance,
    .keep_awake = true,
};
