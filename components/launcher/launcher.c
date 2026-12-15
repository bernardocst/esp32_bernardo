// Orbit launcher.
//
// The apps sit on a ring around the edge of the round screen. Drag around the
// screen to spin the ring like a watch bezel: it carries on with momentum,
// then snaps to the nearest app with a tick from the speaker. The app at the
// top is in focus; the centre disc shows it large with its name and a live
// glance line. Tap the centre (or the focused icon) to open it: a circle in
// the app's colour grows to fill the screen, then fades into the app. Closing
// an app (top PWR button) plays it backwards.
//
// Performance notes for this GPU-less chip: icons are only moved, resized
// and recoloured, never transform-scaled, so LVGL never needs a layer. The
// transition circle animates bg_opa, not opa, for the same reason. Nothing is
// redrawn while the ring is still.
#include <math.h>
#include <string.h>
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "esp_timer.h"
#include "launcher.h"
#include "sfx.h"
#include "sysconf.h"

// Launcher sounds follow the "UI sounds" setting
#define UI_SOUND(notes, prio) do { if (sysconf_get()->ui_sounds) SFX_PLAY(notes, prio); } while (0)

#define CX (BSP_LCD_H_RES / 2)
#define CY (BSP_LCD_V_RES / 2)
#define RING_R 166       // radius of the orbit the icons sit on
#define ICON_D 70        // icon diameter on the ring
#define ICON_FOCUS_D 96  // diameter of the icon at the top
#define CENTER_D 180     // centre disc
#define MARKER_R 220     // focus marker, just inside the screen edge
#define CURTAIN_D 680    // big enough to cover the 466 px circle from the centre
#define TAP_SLOP 12      // px of movement before a press becomes a drag
#define MAX_APPS 12
#define COAST_FRICTION 2.6f // momentum decay per second
#define SNAP_RATE 12.0f     // how fast the ring settles on a slot
#define MIN_COAST_SPEED 40.0f

// Square waves and plucks: a small speaker reproduces them far better than sines
static const sfx_note_t SND_TICK[] = {{2000, 2000, 25, 90, SFX_PLUCK}};
static const sfx_note_t SND_OPEN[] = {{400, 1400, 150, 55, SFX_SQUARE}};
static const sfx_note_t SND_CLOSE[] = {{1400, 400, 150, 55, SFX_SQUARE}};

static const app_t *const *s_apps;
static int s_count;
static float s_step; // degrees between apps

static lv_obj_t *s_scr;
static lv_obj_t *s_icons[MAX_APPS];
static int32_t s_icon_d[MAX_APPS];
static lv_obj_t *s_center, *s_center_glyph, *s_name, *s_glance, *s_marker, *s_curtain;

// Ring motion. App i sits at angle -90 + s_rot + i * s_step (0 = 3 o'clock, clockwise).
static float s_rot, s_drawn_rot = NAN, s_target, s_vel;
static bool s_dragging, s_moved, s_snapping, s_busy;
static float s_last_angle;
static lv_point_t s_press;
static int64_t s_last_us, s_last_move_us;
static int s_focus = -1;
static uint32_t s_last_glance;
static char s_glance_text[32];

// ---------------------------------------------------------------- helpers

static float wrap180(float a)
{
    a = fmodf(a + 180.0f, 360.0f);
    if (a < 0) {
        a += 360.0f;
    }
    return a - 180.0f;
}

static float touch_angle(const lv_point_t *p)
{
    return atan2f((float)(p->y - CY), (float)(p->x - CX)) * 180.0f / (float)M_PI;
}

static int focus_index(void)
{
    const int i = (int)lroundf(-s_rot / s_step) % s_count;
    return i < 0 ? i + s_count : i;
}

static void icon_center(int i, float *x, float *y)
{
    const float a = (-90.0f + s_rot + i * s_step) * (float)M_PI / 180.0f;
    *x = CX + RING_R * cosf(a);
    *y = CY + RING_R * sinf(a);
}

static lv_obj_t *disc(lv_obj_t *parent, int32_t d)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(o, d, d);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static void glance_refresh(void)
{
    const app_t *app = s_apps[s_focus];
    char buf[sizeof(s_glance_text)] = "";
    if (app->glance) {
        app->glance(buf, sizeof(buf));
    }
    if (strcmp(buf, s_glance_text) != 0) {
        strcpy(s_glance_text, buf);
        lv_label_set_text(s_glance, buf);
    }
}

static void size_cb(void *obj, int32_t v)
{
    lv_obj_set_size(obj, v, v);
}

static void bg_opa_cb(void *obj, int32_t v)
{
    lv_obj_set_style_bg_opa(obj, (lv_opa_t)v, 0);
}

// ---------------------------------------------------------------- centre and ring

static void set_focus(int i, bool tick)
{
    s_focus = i;
    const app_t *app = s_apps[i];
    const lv_color_t c = lv_color_hex(app->color);

    lv_obj_set_style_bg_color(s_center, lv_color_mix(c, lv_color_black(), 70), 0);
    lv_obj_set_style_border_color(s_center, c, 0);
    lv_obj_set_style_bg_color(s_marker, c, 0);
    lv_label_set_text(s_center_glyph, app->icon);
    lv_label_set_text(s_name, app->name);
    lv_obj_set_style_text_color(s_glance, lv_color_mix(c, lv_color_white(), 140), 0);
    s_glance_text[0] = '\0';
    lv_label_set_text(s_glance, "");
    glance_refresh();
    s_last_glance = lv_tick_get();

    // A small "pop" of the centre disc on every change
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_center);
    lv_anim_set_values(&a, CENTER_D - 16, CENTER_D);
    lv_anim_set_duration(&a, 220);
    lv_anim_set_path_cb(&a, lv_anim_path_overshoot);
    lv_anim_set_exec_cb(&a, size_cb);
    lv_anim_start(&a);

    if (tick) {
        UI_SOUND(SND_TICK, 0);
    }
}

static void layout(void)
{
    for (int i = 0; i < s_count; i++) {
        const float dist = fabsf(wrap180(s_rot + i * s_step)); // degrees from the top
        float s = 1.0f - dist / s_step;
        s = s < 0 ? 0 : s;
        const int32_t d = (int32_t)(ICON_D + (ICON_FOCUS_D - ICON_D) * s) & ~1; // even sizes only

        float x, y;
        icon_center(i, &x, &y);
        if (d != s_icon_d[i]) {
            s_icon_d[i] = d;
            lv_obj_set_size(s_icons[i], d, d);
            // Icons away from the top are dimmed
            const lv_color_t c = lv_color_hex(s_apps[i]->color);
            lv_obj_set_style_bg_color(s_icons[i], lv_color_mix(c, lv_color_black(), (uint8_t)(120 + 135 * s)), 0);
        }
        lv_obj_set_pos(s_icons[i], (int32_t)lroundf(x) - d / 2, (int32_t)lroundf(y) - d / 2);
    }
    s_drawn_rot = s_rot;

    const int f = focus_index();
    if (f != s_focus) {
        set_focus(f, s_focus >= 0);
    }
}

// ---------------------------------------------------------------- transitions

static void curtain_gone(lv_anim_t *a)
{
    if (s_curtain) {
        lv_obj_delete(s_curtain);
        s_curtain = NULL;
    }
    s_busy = false;
}

static lv_obj_t *make_curtain(lv_color_t c, int32_t d)
{
    if (s_curtain) {
        lv_obj_delete(s_curtain); // also stops its animations
    }
    lv_obj_t *o = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, d, d);
    lv_obj_center(o);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE); // swallows taps during the transition
    s_curtain = o;
    return o;
}

static void animate(lv_obj_t *obj, lv_anim_exec_xcb_t cb, int32_t from, int32_t to, uint32_t ms,
                    lv_anim_path_cb_t path, lv_anim_completed_cb_t done)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_exec_cb(&a, cb);
    lv_anim_set_path_cb(&a, path);
    if (done) {
        lv_anim_set_completed_cb(&a, done);
    }
    lv_anim_start(&a);
}

static void open_reveal(lv_anim_t *a)
{
    app_open(s_apps[s_focus]);
    // The curtain is on the top layer, above the app; fade it to reveal the app
    animate(s_curtain, bg_opa_cb, LV_OPA_COVER, LV_OPA_TRANSP, 220, lv_anim_path_ease_out, curtain_gone);
}

static void open_focused(void)
{
    if (s_busy || s_focus < 0) {
        return;
    }
    s_busy = true;
    s_vel = 0;
    UI_SOUND(SND_OPEN, 1);
    make_curtain(lv_color_hex(s_apps[s_focus]->color), CENTER_D);
    animate(s_curtain, size_cb, CENTER_D, CURTAIN_D, 260, lv_anim_path_ease_in, open_reveal);
}

void launcher_on_home(const app_t *closed)
{
    // The launcher screen is already showing; shrink a curtain back into the centre
    s_busy = true;
    s_dragging = false;
    UI_SOUND(SND_CLOSE, 1);
    make_curtain(lv_color_hex(closed ? closed->color : s_apps[s_focus]->color), CURTAIN_D);
    animate(s_curtain, size_cb, CURTAIN_D, CENTER_D - 16, 280, lv_anim_path_ease_out, curtain_gone);
    animate(s_curtain, bg_opa_cb, LV_OPA_COVER, LV_OPA_TRANSP, 280, lv_anim_path_ease_in, NULL);
    glance_refresh();
}

// ---------------------------------------------------------------- input

static void rotate_to(int i)
{
    // Shortest way round to put app i at the top
    s_target = s_rot + wrap180(-(s_rot + i * s_step));
    s_vel = 0;
    s_snapping = true;
}

static void on_tap(lv_point_t p)
{
    if (hypotf((float)(p.x - CX), (float)(p.y - CY)) < CENTER_D / 2) {
        open_focused();
        return;
    }
    for (int i = 0; i < s_count; i++) {
        float x, y;
        icon_center(i, &x, &y);
        if (hypotf(p.x - x, p.y - y) < s_icon_d[i] / 2 + 10) {
            if (i == s_focus) {
                open_focused();
            } else {
                rotate_to(i);
            }
            return;
        }
    }
}

static void on_input(lv_event_t *e)
{
    if (s_busy) {
        return;
    }
    const lv_event_code_t code = lv_event_get_code(e);
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    const int64_t now = esp_timer_get_time();

    if (code == LV_EVENT_PRESSED) {
        s_press = p;
        s_dragging = true;
        s_moved = false;
        s_snapping = false;
        s_vel = 0;
        s_last_angle = touch_angle(&p);
        s_last_move_us = now;
    } else if (code == LV_EVENT_PRESSING) {
        if (!s_moved && LV_ABS(p.x - s_press.x) + LV_ABS(p.y - s_press.y) > TAP_SLOP) {
            s_moved = true;
        }
        if (!s_moved) {
            return;
        }
        const float a = touch_angle(&p);
        if (hypotf((float)(p.x - CX), (float)(p.y - CY)) < 30) {
            s_last_angle = a; // the angle is meaningless near the centre
            return;
        }
        const float d = wrap180(a - s_last_angle);
        s_last_angle = a;
        s_rot += d;
        const float dt = (now - s_last_move_us) / 1e6f;
        if (dt > 0.001f) {
            s_vel = 0.6f * s_vel + 0.4f * (d / dt);
        }
        s_last_move_us = now;
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_dragging = false;
        if (!s_moved) {
            on_tap(p);
        } else if (now - s_last_move_us > 80000) {
            s_vel = 0; // finger stopped before lifting: no fling
        }
    }
}

// ---------------------------------------------------------------- frame loop

static void tick(lv_timer_t *t)
{
    const int64_t now = esp_timer_get_time();
    float dt = (now - s_last_us) / 1e6f;
    s_last_us = now;
    if (dt > 0.05f) {
        dt = 0.05f;
    }
    if (app_current()) {
        return;
    }

    if (!s_dragging) {
        if (fabsf(s_vel) > MIN_COAST_SPEED) {
            s_snapping = false;
            s_rot += s_vel * dt;
            s_vel *= expf(-COAST_FRICTION * dt);
        } else {
            s_vel = 0;
            if (!s_snapping) {
                s_target = roundf(s_rot / s_step) * s_step;
                s_snapping = true;
            }
            const float diff = s_target - s_rot;
            if (fabsf(diff) < 0.05f) {
                s_rot = s_target;
            } else {
                s_rot += diff * fminf(1.0f, SNAP_RATE * dt);
            }
        }
    }

    if (!(fabsf(s_rot - s_drawn_rot) < 0.01f)) { // also true when s_drawn_rot is NAN
        layout();
    }

    if (lv_tick_elaps(s_last_glance) > 1000) {
        s_last_glance = lv_tick_get();
        glance_refresh();
    }
}

// ---------------------------------------------------------------- setup

lv_obj_t *launcher_create(const app_t *const *apps, size_t count)
{
    s_apps = apps;
    s_count = count > MAX_APPS ? MAX_APPS : (int)count;
    s_step = 360.0f / s_count;

    s_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_scr, lv_color_black(), 0);
    lv_obj_remove_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_scr, on_input, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_scr, on_input, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_scr, on_input, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_scr, on_input, LV_EVENT_PRESS_LOST, NULL);

    // Bezel: fine ticks around the edge
    lv_obj_t *bezel = lv_scale_create(s_scr);
    lv_obj_remove_flag(bezel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(bezel, 458, 458);
    lv_obj_center(bezel);
    lv_scale_set_mode(bezel, LV_SCALE_MODE_ROUND_INNER);
    lv_scale_set_angle_range(bezel, 360);
    lv_scale_set_range(bezel, 0, 72);
    lv_scale_set_total_tick_count(bezel, 73);
    lv_scale_set_major_tick_every(bezel, 6);
    lv_scale_set_label_show(bezel, false);
    lv_obj_set_style_arc_opa(bezel, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_length(bezel, 5, LV_PART_ITEMS);
    lv_obj_set_style_line_width(bezel, 2, LV_PART_ITEMS);
    lv_obj_set_style_line_color(bezel, lv_color_hex(0x1E2A30), LV_PART_ITEMS);
    lv_obj_set_style_length(bezel, 11, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(bezel, 2, LV_PART_INDICATOR);
    lv_obj_set_style_line_color(bezel, lv_color_hex(0x37474F), LV_PART_INDICATOR);

    // The orbit the icons travel on
    lv_obj_t *track = disc(s_scr, RING_R * 2);
    lv_obj_center(track);
    lv_obj_set_style_bg_opa(track, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(track, 2, 0);
    lv_obj_set_style_border_color(track, lv_color_hex(0x17232A), 0);

    // Focus marker at 12 o'clock
    s_marker = disc(s_scr, 10);
    lv_obj_set_pos(s_marker, CX - 5, CY - MARKER_R - 5);

    // Centre disc
    s_center = disc(s_scr, CENTER_D);
    lv_obj_center(s_center);
    lv_obj_set_style_border_width(s_center, 3, 0);

    s_center_glyph = lv_label_create(s_center);
    lv_obj_set_style_text_font(s_center_glyph, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_center_glyph, lv_color_white(), 0);
    lv_obj_align(s_center_glyph, LV_ALIGN_CENTER, 0, -26);

    s_name = lv_label_create(s_center);
    lv_obj_set_style_text_font(s_name, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_name, lv_color_white(), 0);
    lv_obj_align(s_name, LV_ALIGN_CENTER, 0, 22);

    s_glance = lv_label_create(s_center);
    lv_obj_set_style_text_font(s_glance, &lv_font_montserrat_20, 0);
    lv_label_set_text(s_glance, "");
    lv_obj_align(s_glance, LV_ALIGN_CENTER, 0, 48);

    // App icons
    for (int i = 0; i < s_count; i++) {
        s_icons[i] = disc(s_scr, ICON_D);
        s_icon_d[i] = 0;
        lv_obj_set_style_border_width(s_icons[i], 2, 0);
        lv_obj_set_style_border_color(s_icons[i], lv_color_mix(lv_color_hex(apps[i]->color), lv_color_white(), 170), 0);
        lv_obj_set_style_border_opa(s_icons[i], LV_OPA_60, 0);
        lv_obj_t *glyph = lv_label_create(s_icons[i]);
        lv_label_set_text(glyph, apps[i]->icon);
        lv_obj_set_style_text_font(glyph, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(glyph, lv_color_white(), 0);
        lv_obj_center(glyph);
    }

    s_rot = 0;
    s_target = 0;
    s_snapping = true;
    s_last_us = esp_timer_get_time();
    layout();
    lv_timer_create(tick, 16, NULL);
    return s_scr;
}
