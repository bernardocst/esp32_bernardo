// Tilt Rush: tilt the board to roll a ball onto targets before the clock
// runs out. Every target adds points and a few seconds. Every 5 targets the
// level goes up: gaps open in the wall (roll out and the game is over), the
// wall starts turning, a barrier splits the arena, portals appear.
//
// Uses the QMI8658 accelerometer (board_extras), the speaker (sfx) and NVS
// for the best score.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_core.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "board_extras.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "nvs.h"
#include "sfx.h"

static const char *TAG = "tiltrush";

// Arena, in pixels from the screen centre
#define CX (BSP_LCD_H_RES / 2)
#define CY (BSP_LCD_V_RES / 2)
#define WALL_R 212        // inner edge of the wall
#define WALL_W 8
#define SEGMENTS 36       // the wall is built from 10-degree segments
#define SEG_DEG (360.0f / SEGMENTS)
#define GAP_SEGS 3        // each gap is 30 degrees wide
#define BALL_R 13
#define TARGET_R 16
#define PORTAL_R 24
#define PORTAL_DIST 120
#define BAR_W 8
#define BAR_OPENING 48    // half-width of the door in the middle of the barrier

// Feel
#define ACCEL 1100.0f     // px/s^2 per g of tilt
#define DRAG 0.9f         // share of speed lost per second
#define MAX_SPEED 650.0f
#define BOUNCE 0.55f
#define SUBSTEPS 3
#define START_TIME 20.0f
#define MAX_TIME 60.0f
#define HITS_PER_LEVEL 5

typedef struct {
    int gaps;           // openings in the wall
    float wall_spin;    // degrees per second
    bool barrier;
    float barrier_spin; // degrees per second
    bool portals;
    float bonus;        // seconds added per target
    const char *hint;
} level_t;

static const level_t LEVELS[] = {
    {0, 0, false, 0, false, 3.0f, "Tilt to roll"},
    {2, 0, false, 0, false, 3.0f, "Mind the gaps!"},
    {3, 12, false, 0, false, 2.5f, "The wall is turning"},
    {3, 12, true, 0, false, 2.5f, "Barrier ahead"},
    {4, -15, true, 0, true, 2.5f, "Portals open"},
    {4, 20, true, 15, true, 2.0f, "Everything spins"},
    {5, -25, true, -25, true, 2.0f, "Good luck"},
};
#define NUM_LEVELS ((int)(sizeof(LEVELS) / sizeof(LEVELS[0])))

typedef enum { ST_TITLE, ST_PLAY, ST_OVER } state_t;

static struct {
    state_t state;
    int level, hits, score, best;
    float time_left;
    float bx, by, vx, vy; // ball, relative to the centre
    float tx, ty;         // target
    bool solid[SEGMENTS];
    float wall_rot;       // degrees
    float bar_angle;      // degrees
    float px[2], py[2];   // portals
    int portal_lock;      // portal the ball just arrived at, -1 if none
    bool outside;         // ball has slipped through a gap
    float bounce_cool;
    int last_beep;
    int64_t last_us;
    uint32_t over_at, banner_until, popup_until, last_log;
} g;

static lv_obj_t *s_scr;
static lv_obj_t *s_ball, *s_target, *s_portal[2], *s_bar[2];
static lv_obj_t *s_wall[SEGMENTS];
static int s_wall_n, s_wall_drawn_rot;
static lv_point_precise_t s_bar_pts[2][2];
static lv_obj_t *s_time, *s_score, *s_level, *s_banner, *s_popup, *s_title, *s_sub;

// ---------------------------------------------------------------- sounds

static const sfx_note_t SND_START[] = {{523, 523, 80, 60, SFX_SQUARE}, {784, 784, 140, 60, SFX_SQUARE}};
static const sfx_note_t SND_HIT[] = {{880, 880, 50, 60, SFX_SQUARE}, {1320, 1320, 100, 60, SFX_SQUARE}};
static const sfx_note_t SND_BOUNCE[] = {{220, 110, 45, 70, SFX_TRIANGLE}};
static const sfx_note_t SND_PORTAL[] = {{300, 1600, 220, 50, SFX_SINE}};
static const sfx_note_t SND_TICK[] = {{1200, 1200, 40, 45, SFX_SINE}};
static const sfx_note_t SND_LEVEL[] = {
    {523, 523, 90, 55, SFX_SQUARE}, {659, 659, 90, 55, SFX_SQUARE},
    {784, 784, 90, 55, SFX_SQUARE}, {1047, 1047, 220, 55, SFX_SQUARE},
};
static const sfx_note_t SND_FELL[] = {{700, 60, 700, 60, SFX_SQUARE}, {1, 1, 250, 40, SFX_NOISE}};
static const sfx_note_t SND_TIMEUP[] = {
    {440, 440, 160, 60, SFX_SQUARE}, {370, 370, 160, 60, SFX_SQUARE}, {294, 294, 400, 60, SFX_SQUARE},
};

// Higher numbers win; a bounce never cuts off a hit or a level-up
enum { PRIO_BOUNCE = 0, PRIO_TICK = 1, PRIO_EVENT = 2, PRIO_END = 3 };

// ---------------------------------------------------------------- helpers

static float frand(void) { return esp_random() / 4294967296.0f; }

static const level_t *lvl(void) { return &LEVELS[(g.level < NUM_LEVELS ? g.level : NUM_LEVELS) - 1]; }

static lv_obj_t *circle(int d, lv_color_t color, bool ring)
{
    lv_obj_t *o = lv_obj_create(s_scr);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(o, d, d);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    if (ring) {
        lv_obj_set_style_border_width(o, 4, 0);
        lv_obj_set_style_border_color(o, color, 0);
    } else {
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(o, color, 0);
    }
    lv_obj_set_user_data(o, (void *)(intptr_t)d);
    return o;
}

static void place(lv_obj_t *o, float x, float y)
{
    const int d = (int)(intptr_t)lv_obj_get_user_data(o);
    lv_obj_set_pos(o, (int32_t)lroundf(CX + x) - d / 2, (int32_t)lroundf(CY + y) - d / 2);
}

static lv_obj_t *label(const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(s_scr);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

static void show(lv_obj_t *o, bool visible)
{
    if (visible) {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

static void save_best(void)
{
    nvs_handle_t h;
    if (nvs_open("tiltrush", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "best", g.best);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void load_best(void)
{
    nvs_handle_t h;
    int32_t best = 0;
    if (nvs_open("tiltrush", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "best", &best);
        nvs_close(h);
    }
    g.best = best;
}

// ---------------------------------------------------------------- wall

static void add_wall_arc(int start_deg, int end_deg)
{
    lv_obj_t *a = lv_arc_create(s_scr);
    const int d = 2 * (WALL_R + WALL_W);
    lv_obj_set_size(a, d, d);
    lv_obj_center(a);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_bg_angles(a, start_deg, end_deg);
    lv_arc_set_rotation(a, s_wall_drawn_rot);
    lv_obj_set_style_pad_all(a, 0, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, WALL_W, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(a, false, LV_PART_MAIN);
    lv_obj_set_style_arc_color(a, lv_color_hex(0x4FC3F7), LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(a, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(a, 0, LV_PART_KNOB);
    lv_obj_move_background(a);
    s_wall[s_wall_n++] = a;
}

static void build_wall(int gaps)
{
    for (int i = 0; i < s_wall_n; i++) {
        lv_obj_delete(s_wall[i]);
    }
    s_wall_n = 0;
    for (int i = 0; i < SEGMENTS; i++) {
        g.solid[i] = true;
    }
    if (gaps == 0) {
        add_wall_arc(0, 360);
        return;
    }
    // Spread the gaps around the circle with some jitter
    const int spacing = SEGMENTS / gaps;
    const int offset = esp_random() % SEGMENTS;
    for (int k = 0; k < gaps; k++) {
        const int start = offset + k * spacing + (int)(esp_random() % (spacing - GAP_SEGS));
        for (int j = 0; j < GAP_SEGS; j++) {
            g.solid[(start + j) % SEGMENTS] = false;
        }
    }
    // One arc per run of solid segments
    for (int i = 0; i < SEGMENTS; i++) {
        if (g.solid[i] && !g.solid[(i + SEGMENTS - 1) % SEGMENTS]) {
            int j = i;
            while (g.solid[j % SEGMENTS]) {
                j++;
            }
            add_wall_arc((int)(i * SEG_DEG), (int)(j * SEG_DEG) % 360);
        }
    }
}

static bool wall_solid_at(float angle_deg)
{
    float local = fmodf(angle_deg - g.wall_rot, 360.0f);
    if (local < 0) {
        local += 360.0f;
    }
    return g.solid[(int)(local / SEG_DEG) % SEGMENTS];
}

// ---------------------------------------------------------------- barrier and portals

static void barrier_dir(float *ux, float *uy)
{
    const float a = g.bar_angle * (float)M_PI / 180.0f;
    *ux = cosf(a);
    *uy = sinf(a);
}

// Two arms from the wall towards the centre, leaving a door in the middle;
// the portals sit on either side of it.
static void update_barrier(void)
{
    float ux, uy;
    barrier_dir(&ux, &uy);
    for (int s = 0; s < 2; s++) {
        const float sign = s ? -1.0f : 1.0f;
        s_bar_pts[s][0].x = (int32_t)(CX + sign * ux * BAR_OPENING);
        s_bar_pts[s][0].y = (int32_t)(CY + sign * uy * BAR_OPENING);
        s_bar_pts[s][1].x = (int32_t)(CX + sign * ux * (WALL_R + 2));
        s_bar_pts[s][1].y = (int32_t)(CY + sign * uy * (WALL_R + 2));
        lv_line_set_points(s_bar[s], s_bar_pts[s], 2);

        g.px[s] = sign * -uy * PORTAL_DIST;
        g.py[s] = sign * ux * PORTAL_DIST;
        place(s_portal[s], g.px[s], g.py[s]);
    }
}

static void bounce_sound(float impact)
{
    if (impact > 90.0f && g.bounce_cool <= 0) {
        SFX_PLAY(SND_BOUNCE, PRIO_BOUNCE);
        g.bounce_cool = 0.1f;
    }
}

static void collide_segment(float x1, float y1, float x2, float y2)
{
    const float dx = x2 - x1, dy = y2 - y1;
    float t = ((g.bx - x1) * dx + (g.by - y1) * dy) / (dx * dx + dy * dy);
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    const float qx = x1 + t * dx, qy = y1 + t * dy;
    const float ex = g.bx - qx, ey = g.by - qy;
    const float d = sqrtf(ex * ex + ey * ey);
    const float min = BALL_R + BAR_W * 0.5f;
    if (d >= min || d < 0.001f) {
        return;
    }
    const float nx = ex / d, ny = ey / d;
    g.bx = qx + nx * min;
    g.by = qy + ny * min;
    const float vn = g.vx * nx + g.vy * ny;
    if (vn < 0) {
        g.vx -= (1 + BOUNCE) * vn * nx;
        g.vy -= (1 + BOUNCE) * vn * ny;
        bounce_sound(-vn);
    }
}

static void collide_barrier(void)
{
    float ux, uy;
    barrier_dir(&ux, &uy);
    for (int s = 0; s < 2; s++) {
        const float sign = s ? -1.0f : 1.0f;
        collide_segment(sign * ux * BAR_OPENING, sign * uy * BAR_OPENING,
                        sign * ux * WALL_R, sign * uy * WALL_R);
    }
}

static void check_portals(void)
{
    for (int i = 0; i < 2; i++) {
        const float d = hypotf(g.bx - g.px[i], g.by - g.py[i]);
        if (g.portal_lock == i) {
            if (d > PORTAL_R + BALL_R) {
                g.portal_lock = -1; // left the exit portal; it is armed again
            }
        } else if (d < PORTAL_R - 6) {
            const int j = 1 - i;
            g.bx = g.px[j];
            g.by = g.py[j];
            g.portal_lock = j;
            SFX_PLAY(SND_PORTAL, PRIO_EVENT);
            return;
        }
    }
}

// ---------------------------------------------------------------- game flow

static void game_over(bool fell)
{
    g.state = ST_OVER;
    g.over_at = lv_tick_get();
    if (g.score > g.best) {
        g.best = g.score;
        save_best();
    }
    if (fell) {
        SFX_PLAY(SND_FELL, PRIO_END);
    } else {
        SFX_PLAY(SND_TIMEUP, PRIO_END);
    }
    lv_label_set_text(s_title, fell ? "Fell out!" : "Time's up!");
    lv_label_set_text_fmt(s_sub, "Score %d   Best %d\nLevel %d\n\nTap to play again", g.score, g.best, g.level);
    show(s_title, true);
    show(s_sub, true);
    show(s_banner, false);
    ESP_LOGI(TAG, "Game over (%s): score %d, level %d", fell ? "fell" : "time", g.score, g.level);
}

static void spawn_target(void)
{
    const level_t *L = lvl();
    float ux, uy;
    barrier_dir(&ux, &uy);
    for (int tries = 0; tries < 60; tries++) {
        const float r = sqrtf(frand()) * (WALL_R - 40 - TARGET_R);
        const float a = frand() * 2.0f * (float)M_PI;
        const float x = r * cosf(a), y = r * sinf(a);
        if (hypotf(x - g.bx, y - g.by) < 90) {
            continue; // too easy
        }
        if (L->barrier) {
            // keep clear of the barrier so the ball can reach it
            const float along = x * ux + y * uy;
            const float across = fabsf(-x * uy + y * ux);
            if (fabsf(along) > BAR_OPENING - TARGET_R && across < TARGET_R + BALL_R + BAR_W) {
                continue;
            }
        }
        if (L->portals && (hypotf(x - g.px[0], y - g.py[0]) < PORTAL_R + TARGET_R + 10 ||
                           hypotf(x - g.px[1], y - g.py[1]) < PORTAL_R + TARGET_R + 10)) {
            continue;
        }
        g.tx = x;
        g.ty = y;
        break;
    }
    place(s_target, g.tx, g.ty);
}

static void apply_level(void)
{
    const level_t *L = lvl();
    build_wall(L->gaps);
    g.bar_angle = frand() * 180.0f;
    g.portal_lock = -1;
    show(s_bar[0], L->barrier);
    show(s_bar[1], L->barrier);
    show(s_portal[0], L->portals);
    show(s_portal[1], L->portals);
    if (L->barrier) {
        update_barrier();
    }
    lv_label_set_text_fmt(s_level, "LEVEL %d", g.level);
    lv_label_set_text_fmt(s_banner, "LEVEL %d\n%s", g.level, L->hint);
    show(s_banner, true);
    g.banner_until = lv_tick_get() + 1800;
}

static void start_game(void)
{
    g.state = ST_PLAY;
    g.level = 1;
    g.hits = 0;
    g.score = 0;
    g.time_left = START_TIME;
    g.bx = g.by = g.vx = g.vy = 0;
    g.wall_rot = 0;
    s_wall_drawn_rot = 0;
    g.outside = false;
    g.last_beep = -1;
    g.last_us = esp_timer_get_time();
    apply_level();
    spawn_target();
    show(s_title, false);
    show(s_sub, false);
    show(s_ball, true);
    show(s_target, true);
    lv_label_set_text(s_score, "0");
    SFX_PLAY(SND_START, PRIO_EVENT);
}

static bool s_no_imu;

static void on_tap(lv_event_t *e)
{
    if (s_no_imu) {
        return;
    }
    if (g.state == ST_TITLE || (g.state == ST_OVER && lv_tick_elaps(g.over_at) > 1000)) {
        start_game();
    }
}

static void hit_target(void)
{
    const level_t *L = lvl();
    g.hits++;
    g.score += 10 * g.level;
    g.time_left = fminf(g.time_left + L->bonus, MAX_TIME);
    lv_label_set_text_fmt(s_score, "%d", g.score);
    lv_label_set_text_fmt(s_popup, "+%.1fs", (double)L->bonus);
    lv_obj_align(s_popup, LV_ALIGN_CENTER, (int32_t)g.tx, (int32_t)g.ty - 30);
    show(s_popup, true);
    g.popup_until = lv_tick_get() + 700;

    if (g.hits % HITS_PER_LEVEL == 0) {
        g.level++;
        apply_level();
        SFX_PLAY(SND_LEVEL, PRIO_EVENT);
    } else {
        SFX_PLAY(SND_HIT, PRIO_EVENT);
    }
    spawn_target();
}

static void physics(float h, float tilt_x, float tilt_y)
{
    const level_t *L = lvl();
    g.vx += tilt_x * ACCEL * h;
    g.vy += tilt_y * ACCEL * h;
    const float keep = 1.0f - DRAG * h;
    g.vx *= keep;
    g.vy *= keep;
    const float speed = hypotf(g.vx, g.vy);
    if (speed > MAX_SPEED) {
        g.vx *= MAX_SPEED / speed;
        g.vy *= MAX_SPEED / speed;
    }
    g.bx += g.vx * h;
    g.by += g.vy * h;

    if (L->barrier) {
        collide_barrier();
    }

    const float d = hypotf(g.bx, g.by);
    if (g.outside) {
        if (d <= WALL_R) {
            g.outside = false; // rolled back in through the gap
        } else if (d > WALL_R + WALL_W + BALL_R) {
            game_over(true);
            return;
        }
    } else if (d + BALL_R > WALL_R) {
        const float angle = atan2f(g.by, g.bx) * 180.0f / (float)M_PI;
        if (wall_solid_at(angle)) {
            const float nx = g.bx / d, ny = g.by / d;
            g.bx = nx * (WALL_R - BALL_R);
            g.by = ny * (WALL_R - BALL_R);
            const float vn = g.vx * nx + g.vy * ny;
            if (vn > 0) {
                g.vx -= (1 + BOUNCE) * vn * nx;
                g.vy -= (1 + BOUNCE) * vn * ny;
                bounce_sound(vn);
            }
        } else if (d > WALL_R) {
            g.outside = true; // through a gap, on the way out
        }
    }

    if (L->portals) {
        check_portals();
    }
}

static void frame(lv_timer_t *t)
{
    const int64_t now = esp_timer_get_time();
    float dt = (now - g.last_us) / 1e6f;
    g.last_us = now;
    if (app_core_panel_open()) {
        return; // paused under the control panel
    }
    if (dt > 0.05f) {
        dt = 0.05f;
    }

    if (g.banner_until && lv_tick_get() > g.banner_until) {
        show(s_banner, false);
        g.banner_until = 0;
    }
    if (g.popup_until && lv_tick_get() > g.popup_until) {
        show(s_popup, false);
        g.popup_until = 0;
    }

    float tilt_x = 0, tilt_y = 0;
    board_imu_read_tilt(&tilt_x, &tilt_y);

    if (g.state != ST_PLAY) {
        // Handy for checking the axis signs: tilt right should give x > 0
        if (lv_tick_elaps(g.last_log) > 1000) {
            g.last_log = lv_tick_get();
            ESP_LOGI(TAG, "tilt x=%+.2f y=%+.2f", (double)tilt_x, (double)tilt_y);
        }
        return;
    }

    const level_t *L = lvl();
    g.bounce_cool -= dt;

    if (L->wall_spin != 0) {
        g.wall_rot = fmodf(g.wall_rot + L->wall_spin * dt + 360.0f, 360.0f);
        const int rot = (int)g.wall_rot;
        if (rot != s_wall_drawn_rot) {
            s_wall_drawn_rot = rot;
            for (int i = 0; i < s_wall_n; i++) {
                lv_arc_set_rotation(s_wall[i], rot);
            }
        }
    }
    if (L->barrier && L->barrier_spin != 0) {
        g.bar_angle += L->barrier_spin * dt;
        update_barrier();
    }

    for (int i = 0; i < SUBSTEPS && g.state == ST_PLAY; i++) {
        physics(dt / SUBSTEPS, tilt_x, tilt_y);
    }
    if (g.state != ST_PLAY) {
        return;
    }

    place(s_ball, g.bx, g.by);

    if (hypotf(g.bx - g.tx, g.by - g.ty) < BALL_R + TARGET_R) {
        hit_target();
    }

    g.time_left -= dt;
    if (g.time_left <= 0) {
        g.time_left = 0;
        lv_label_set_text(s_time, "0.0");
        game_over(false);
        return;
    }
    lv_label_set_text_fmt(s_time, "%.1f", (double)g.time_left);
    const bool low = g.time_left < 5.0f;
    lv_obj_set_style_text_color(s_time, low ? lv_palette_main(LV_PALETTE_RED) : lv_color_white(), 0);
    const int whole = (int)ceilf(g.time_left);
    if (low && whole != g.last_beep) {
        g.last_beep = whole;
        SFX_PLAY(SND_TICK, PRIO_TICK);
    }
}

// ---------------------------------------------------------------- setup

static void build_ui(void)
{
    lv_obj_t *scr = s_scr;
    lv_obj_add_event_cb(scr, on_tap, LV_EVENT_CLICKED, NULL);

    for (int s = 0; s < 2; s++) {
        s_bar[s] = lv_line_create(scr);
        lv_obj_remove_flag(s_bar[s], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(s_bar[s], 0, 0);
        lv_obj_set_style_line_width(s_bar[s], BAR_W, 0);
        lv_obj_set_style_line_rounded(s_bar[s], true, 0);
        lv_obj_set_style_line_color(s_bar[s], lv_color_hex(0x4FC3F7), 0);
        show(s_bar[s], false);
    }
    s_portal[0] = circle(PORTAL_R * 2, lv_palette_main(LV_PALETTE_PURPLE), true);
    s_portal[1] = circle(PORTAL_R * 2, lv_palette_main(LV_PALETTE_PURPLE), true);
    show(s_portal[0], false);
    show(s_portal[1], false);

    s_target = circle(TARGET_R * 2, lv_palette_main(LV_PALETTE_GREEN), false);
    lv_obj_set_style_border_width(s_target, 3, 0);
    lv_obj_set_style_border_color(s_target, lv_color_white(), 0);
    show(s_target, false);

    s_ball = circle(BALL_R * 2, lv_palette_main(LV_PALETTE_AMBER), false);
    place(s_ball, 0, 0);

    s_time = label(&lv_font_montserrat_28, lv_color_white());
    lv_label_set_text(s_time, "");
    lv_obj_align(s_time, LV_ALIGN_TOP_MID, 0, 36);

    s_level = label(&lv_font_montserrat_20, lv_color_hex(0x90A4AE));
    lv_label_set_text(s_level, "");
    lv_obj_align(s_level, LV_ALIGN_TOP_MID, 0, 74);

    s_score = label(&lv_font_montserrat_28, lv_palette_main(LV_PALETTE_AMBER));
    lv_label_set_text(s_score, "");
    lv_obj_align(s_score, LV_ALIGN_BOTTOM_MID, 0, -36);

    s_popup = label(&lv_font_montserrat_20, lv_palette_main(LV_PALETTE_GREEN));
    show(s_popup, false);

    s_banner = label(&lv_font_montserrat_28, lv_palette_main(LV_PALETTE_AMBER));
    lv_obj_align(s_banner, LV_ALIGN_CENTER, 0, -90);
    show(s_banner, false);

    s_title = label(&lv_font_montserrat_48, lv_color_white());
    lv_label_set_text(s_title, "TILT RUSH");
    lv_obj_align(s_title, LV_ALIGN_CENTER, 0, -60);

    s_sub = label(&lv_font_montserrat_20, lv_color_hex(0xB0BEC5));
    lv_label_set_text_fmt(s_sub, "Roll onto the targets\nbefore time runs out\n\nTap to start\nBest %d", g.best);
    lv_obj_align(s_sub, LV_ALIGN_CENTER, 0, 60);

    build_wall(0);
}

static void start(lv_obj_t *scr)
{
    memset(&g, 0, sizeof(g));
    s_scr = scr;
    s_wall_n = 0;
    s_wall_drawn_rot = 0;
    s_no_imu = false;
    load_best();

    build_ui();
    float x, y;
    if (board_imu_read_tilt(&x, &y) != ESP_OK) {
        lv_label_set_text(s_sub, "Accelerometer not found");
        s_no_imu = true;
    } else {
        g.state = ST_TITLE;
        g.last_us = esp_timer_get_time();
        app_timer_create(frame, 16, NULL);
    }
}

static void glance(char *buf, size_t size)
{
    load_best();
    if (g.best > 0) {
        snprintf(buf, size, "Best %d", g.best);
    } else {
        snprintf(buf, size, "Tap to play");
    }
}

const app_t app_tiltrush = {
    .name = "Tilt Rush",
    .icon = LV_SYMBOL_SHUFFLE,
    .color = 0xFFC107,
    .start = start,
    .glance = glance,
    .keep_awake = true, // played by tilting, not touching
};
