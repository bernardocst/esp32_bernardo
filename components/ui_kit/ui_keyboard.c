// Zoom-then-tap keyboard for the round 466 px screen (after ZoomBoard,
// Oney et al., CMU 2013).
//
// The whole QWERTY layout is shown small. Tapping a letter does not type it:
// it zooms that part of the keyboard 2.2x around the finger, so the key you
// aimed for stays under it, now 84 x 110 px. The second tap types the key
// and the keyboard zooms back out. Wide keys (shift, backspace, space, mode,
// OK) are big enough already and act on the first tap. Tapping outside the
// zoomed area cancels the zoom.
//
// Everything is drawn by one object in its draw event, so zooming is a
// change of scale and offset, not hundreds of widgets.
#include <string.h>
#include "sfx.h"
#include "sysconf.h"
#include "ui_kit.h"

// Overview keyboard, in screen pixels
#define KB_X 43
#define KB_Y 150
#define UNIT 38 // one key width
#define ROW_H 50
#define COLS 10
#define ROWS 4
// Zoomed view
#define ZR_X1 53
#define ZR_Y1 134
#define ZR_X2 413
#define ZR_Y2 394
#define ZOOM 2.2f
#define ZOOM_MS 120
#define GAP 3 // px between keys, overview

typedef enum {
    K_CHAR,
    K_SHIFT,
    K_BACKSPACE,
    K_MODE,  // letters <-> symbols ("123" / "abc")
    K_MODE2, // symbols page 1 <-> 2 ("#+=" / "123")
    K_SPACE,
    K_OK,
} kind_t;

typedef struct {
    const char *label; // also the text typed, for K_CHAR
    kind_t kind;
    float w; // in key units
} kb_key_t;

typedef struct {
    const kb_key_t *keys;
    int count;
    float indent; // row start, in units
} row_t;

typedef enum { MODE_LOWER, MODE_UPPER, MODE_SYM1, MODE_SYM2, MODE_COUNT } kb_mode_t;

#define C(s) {s, K_CHAR, 1}
#define ROW(arr, indent) {arr, sizeof(arr) / sizeof(arr[0]), indent}

static const kb_key_t L0[] = {C("q"), C("w"), C("e"), C("r"), C("t"), C("y"), C("u"), C("i"), C("o"), C("p")};
static const kb_key_t L1[] = {C("a"), C("s"), C("d"), C("f"), C("g"), C("h"), C("j"), C("k"), C("l")};
static const kb_key_t L2[] = {{LV_SYMBOL_UP, K_SHIFT, 1.5f}, C("z"), C("x"), C("c"), C("v"), C("b"), C("n"), C("m"),
                           {LV_SYMBOL_BACKSPACE, K_BACKSPACE, 1.5f}};
static const kb_key_t U0[] = {C("Q"), C("W"), C("E"), C("R"), C("T"), C("Y"), C("U"), C("I"), C("O"), C("P")};
static const kb_key_t U1[] = {C("A"), C("S"), C("D"), C("F"), C("G"), C("H"), C("J"), C("K"), C("L")};
static const kb_key_t U2[] = {{LV_SYMBOL_UP, K_SHIFT, 1.5f}, C("Z"), C("X"), C("C"), C("V"), C("B"), C("N"), C("M"),
                           {LV_SYMBOL_BACKSPACE, K_BACKSPACE, 1.5f}};
static const kb_key_t S0[] = {C("1"), C("2"), C("3"), C("4"), C("5"), C("6"), C("7"), C("8"), C("9"), C("0")};
static const kb_key_t S1[] = {C("-"), C("/"), C(":"), C(";"), C("("), C(")"), C("$"), C("&"), C("@")};
static const kb_key_t S2[] = {{"#+=", K_MODE2, 1.5f}, C("."), C(","), C("?"), C("!"), C("'"), C("\""), C("_"),
                           {LV_SYMBOL_BACKSPACE, K_BACKSPACE, 1.5f}};
static const kb_key_t T0[] = {C("["), C("]"), C("{"), C("}"), C("#"), C("%"), C("^"), C("*"), C("+"), C("=")};
static const kb_key_t T1[] = {C("_"), C("\\"), C("|"), C("~"), C("<"), C(">"), C("`"), C("."), C(",")};
static const kb_key_t T2[] = {{"123", K_MODE2, 1.5f}, C("?"), C("!"), C("'"), C("\""), C("@"), C("$"), C("&"),
                           {LV_SYMBOL_BACKSPACE, K_BACKSPACE, 1.5f}};
static const kb_key_t BOTTOM_LETTERS[] = {{"123", K_MODE, 1.5f}, C(","), {"space", K_SPACE, 4}, C("."),
                                       {LV_SYMBOL_OK, K_OK, 2.5f}};
static const kb_key_t BOTTOM_SYMBOLS[] = {{"abc", K_MODE, 1.5f}, C(","), {"space", K_SPACE, 4}, C("."),
                                       {LV_SYMBOL_OK, K_OK, 2.5f}};

static const row_t LAYOUTS[MODE_COUNT][ROWS] = {
    [MODE_LOWER] = {ROW(L0, 0), ROW(L1, 0.5f), ROW(L2, 0), ROW(BOTTOM_LETTERS, 0)},
    [MODE_UPPER] = {ROW(U0, 0), ROW(U1, 0.5f), ROW(U2, 0), ROW(BOTTOM_LETTERS, 0)},
    [MODE_SYM1] = {ROW(S0, 0), ROW(S1, 0.5f), ROW(S2, 0), ROW(BOTTOM_SYMBOLS, 0)},
    [MODE_SYM2] = {ROW(T0, 0), ROW(T1, 0.5f), ROW(T2, 0), ROW(BOTTOM_SYMBOLS, 0)},
};

typedef struct {
    lv_obj_t *ta;
    ui_keyboard_done_cb_t done;
    void *user_data;
    kb_mode_t mode;
    float t;             // 0 = overview, 1 = zoomed
    float win_x, win_y;  // zoomed window origin, layout px
    const kb_key_t *pressed;
} kb_t;

static const sfx_note_t SND_KEY[] = {{2400, 2400, 12, 60, SFX_PLUCK}};
static const sfx_note_t SND_ZOOM[] = {{1200, 1600, 25, 40, SFX_SQUARE}};

static void click_sound(const sfx_note_t *n)
{
    if (sysconf_get()->ui_sounds) {
        sfx_play(n, 1, 0);
    }
}

// ---------------------------------------------------------------- geometry

static float lerp(float a, float b, float t)
{
    return a + (b - a) * t;
}

// Current mapping: screen = origin + (layout - win) * scale; clipped to clip
typedef struct {
    float ox, oy, wx, wy, scale;
    lv_area_t clip;
} view_t;

static view_t current_view(const kb_t *kb)
{
    const float t = kb->t;
    view_t v = {
        .ox = lerp(KB_X, ZR_X1, t),
        .oy = lerp(KB_Y, ZR_Y1, t),
        .wx = lerp(0, kb->win_x, t),
        .wy = lerp(0, kb->win_y, t),
        .scale = lerp(1, ZOOM, t),
    };
    v.clip.x1 = (int32_t)lerp(KB_X, ZR_X1, t);
    v.clip.y1 = (int32_t)lerp(KB_Y, ZR_Y1, t);
    v.clip.x2 = (int32_t)lerp(KB_X + COLS * UNIT - 1, ZR_X2, t);
    v.clip.y2 = (int32_t)lerp(KB_Y + ROWS * ROW_H - 1, ZR_Y2, t);
    return v;
}

// Calls fn for every key with its area in layout px; stops when fn returns true
typedef bool (*key_fn_t)(const kb_key_t *k, float x1, float y1, float x2, float y2, void *ctx);

static const kb_key_t *for_each_key(const kb_t *kb, key_fn_t fn, void *ctx)
{
    for (int r = 0; r < ROWS; r++) {
        const row_t *row = &LAYOUTS[kb->mode][r];
        float x = row->indent * UNIT;
        for (int i = 0; i < row->count; i++) {
            const kb_key_t *k = &row->keys[i];
            const float w = k->w * UNIT;
            if (fn(k, x, r * ROW_H, x + w, (r + 1) * ROW_H, ctx)) {
                return k;
            }
            x += w;
        }
    }
    return NULL;
}

typedef struct {
    float x, y;
} hit_t;

static bool hit_fn(const kb_key_t *k, float x1, float y1, float x2, float y2, void *ctx)
{
    const hit_t *h = ctx;
    return h->x >= x1 && h->x < x2 && h->y >= y1 && h->y < y2;
}

static const kb_key_t *key_at(const kb_t *kb, float lx, float ly)
{
    hit_t h = {lx, ly};
    return for_each_key(kb, hit_fn, &h);
}

static bool screen_to_layout(const kb_t *kb, const lv_point_t *p, float *lx, float *ly)
{
    const view_t v = current_view(kb);
    if (p->x < v.clip.x1 || p->x > v.clip.x2 || p->y < v.clip.y1 || p->y > v.clip.y2) {
        return false;
    }
    *lx = v.wx + (p->x - v.ox) / v.scale;
    *ly = v.wy + (p->y - v.oy) / v.scale;
    return true;
}

// ---------------------------------------------------------------- drawing

typedef struct {
    const kb_t *kb;
    lv_layer_t *layer;
    view_t view;
    const lv_font_t *font;
} draw_ctx_t;

static bool intersect(lv_area_t *out, const lv_area_t *a, const lv_area_t *b)
{
    out->x1 = LV_MAX(a->x1, b->x1);
    out->y1 = LV_MAX(a->y1, b->y1);
    out->x2 = LV_MIN(a->x2, b->x2);
    out->y2 = LV_MIN(a->y2, b->y2);
    return out->x1 <= out->x2 && out->y1 <= out->y2;
}

static bool draw_fn(const kb_key_t *k, float x1, float y1, float x2, float y2, void *ctx)
{
    draw_ctx_t *d = ctx;
    const view_t *v = &d->view;
    const float gap = GAP * v->scale;
    lv_area_t a = {
        .x1 = (int32_t)(v->ox + (x1 - v->wx) * v->scale + gap),
        .y1 = (int32_t)(v->oy + (y1 - v->wy) * v->scale + gap),
        .x2 = (int32_t)(v->ox + (x2 - v->wx) * v->scale - gap),
        .y2 = (int32_t)(v->oy + (y2 - v->wy) * v->scale - gap),
    };
    lv_area_t clipped;
    if (!intersect(&clipped, &a, &v->clip)) {
        return false;
    }
    const bool special = k->kind != K_CHAR;
    const bool active = (k->kind == K_SHIFT && d->kb->mode == MODE_UPPER) || k == d->kb->pressed;
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.radius = (int32_t)(6 * v->scale);
    r.bg_color = lv_color_hex(active ? 0x5C6BC0 : k->kind == K_OK ? 0x1E88E5 : special ? 0x2E2E2E : 0x424242);
    lv_draw_rect(d->layer, &r, &clipped);

    // Label only when the key is (almost) fully visible
    const int32_t lh = lv_font_get_line_height(d->font);
    lv_area_t la = {a.x1, (a.y1 + a.y2 - lh) / 2, a.x2, (a.y1 + a.y2 + lh) / 2};
    if (la.x1 < v->clip.x1 - 4 || la.x2 > v->clip.x2 + 4 || la.y1 < v->clip.y1 || la.y2 > v->clip.y2) {
        return false;
    }
    lv_draw_label_dsc_t l;
    lv_draw_label_dsc_init(&l);
    l.text = k->kind == K_SPACE ? "" : k->label;
    l.font = d->font;
    l.color = lv_color_white();
    l.align = LV_TEXT_ALIGN_CENTER;
    lv_draw_label(d->layer, &l, &la);
    return false;
}

static void draw_event(lv_event_t *e)
{
    const kb_t *kb = lv_event_get_user_data(e);
    draw_ctx_t d = {
        .kb = kb,
        .layer = lv_event_get_layer(e),
        .view = current_view(kb),
        .font = kb->t > 0.5f ? &lv_font_montserrat_28 : &lv_font_montserrat_20,
    };
    if (kb->t > 0) {
        // Backdrop for the zoomed view
        lv_draw_rect_dsc_t r;
        lv_draw_rect_dsc_init(&r);
        r.bg_color = lv_color_hex(0x111111);
        r.radius = 16;
        lv_area_t a = d.view.clip;
        lv_area_increase(&a, 6, 6);
        lv_draw_rect(d.layer, &r, &a);
    }
    for_each_key(kb, draw_fn, &d);
}

// ---------------------------------------------------------------- zoom

static void zoom_cb(void *obj, int32_t v)
{
    kb_t *kb = lv_obj_get_user_data(obj);
    kb->t = v / 1000.0f;
    lv_obj_invalidate(obj);
}

static void zoom_to(lv_obj_t *obj, float target)
{
    kb_t *kb = lv_obj_get_user_data(obj);
    lv_anim_delete(obj, zoom_cb);
    if (target == 0) {
        kb->t = 0; // zooming out is instant: the next tap is on the overview
        lv_obj_invalidate(obj);
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, zoom_cb);
    lv_anim_set_values(&a, (int32_t)(kb->t * 1000), 1000);
    lv_anim_set_duration(&a, ZOOM_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static void zoom_around(lv_obj_t *obj, const lv_point_t *p, float lx, float ly)
{
    kb_t *kb = lv_obj_get_user_data(obj);
    // Keep the tapped point under the finger, but never show past the layout's edges
    const float vw = (ZR_X2 - ZR_X1) / ZOOM, vh = (ZR_Y2 - ZR_Y1) / ZOOM;
    float wx = lx - (p->x - ZR_X1) / ZOOM;
    float wy = ly - (p->y - ZR_Y1) / ZOOM;
    const float maxx = COLS * UNIT - vw, maxy = ROWS * ROW_H - vh;
    kb->win_x = wx < 0 ? 0 : (wx > maxx ? maxx : wx);
    kb->win_y = wy < 0 ? 0 : (wy > maxy ? maxy : wy);
    click_sound(SND_ZOOM);
    zoom_to(obj, 1);
}

// ---------------------------------------------------------------- input

static void act(lv_obj_t *obj, const kb_key_t *k)
{
    kb_t *kb = lv_obj_get_user_data(obj);
    click_sound(SND_KEY);
    switch (k->kind) {
    case K_CHAR:
        lv_textarea_add_text(kb->ta, k->label);
        if (kb->mode == MODE_UPPER) {
            kb->mode = MODE_LOWER; // shift is one-shot
        }
        break;
    case K_SPACE:
        lv_textarea_add_char(kb->ta, ' ');
        break;
    case K_BACKSPACE:
        lv_textarea_delete_char(kb->ta);
        break;
    case K_SHIFT:
        kb->mode = kb->mode == MODE_UPPER ? MODE_LOWER : MODE_UPPER;
        break;
    case K_MODE:
        kb->mode = kb->mode >= MODE_SYM1 ? MODE_LOWER : MODE_SYM1;
        break;
    case K_MODE2:
        kb->mode = kb->mode == MODE_SYM1 ? MODE_SYM2 : MODE_SYM1;
        break;
    case K_OK:
        if (kb->done) {
            kb->done(lv_textarea_get_text(kb->ta), kb->user_data);
        }
        return; // the callback may have deleted the keyboard
    }
    lv_obj_invalidate(obj);
}

static void input_event(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING && code != LV_EVENT_PRESS_LOST &&
        code != LV_EVENT_CLICKED) {
        return;
    }
    lv_obj_t *obj = lv_event_get_current_target(e);
    kb_t *kb = lv_obj_get_user_data(obj);
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    float lx, ly;
    const bool inside = screen_to_layout(kb, &p, &lx, &ly);
    const kb_key_t *k = inside ? key_at(kb, lx, ly) : NULL;

    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
        if (kb->pressed != k) {
            kb->pressed = k;
            lv_obj_invalidate(obj);
        }
        return;
    }
    if (code == LV_EVENT_PRESS_LOST) {
        kb->pressed = NULL;
        lv_obj_invalidate(obj);
        return;
    }
    if (code == LV_EVENT_CLICKED) {
        ui_keyboard_tap(obj, p.x, p.y);
    }
}

void ui_keyboard_tap(lv_obj_t *obj, int32_t x, int32_t y)
{
    kb_t *kb = lv_obj_get_user_data(obj);
    const lv_point_t p = {x, y};
    float lx, ly;
    const bool inside = screen_to_layout(kb, &p, &lx, &ly);
    const kb_key_t *k = inside ? key_at(kb, lx, ly) : NULL;
    kb->pressed = NULL;
    const bool zoomed = kb->t > 0.5f;
    if (!k) {
        if (zoomed) {
            zoom_to(obj, 0); // tapped outside the zoomed keys: cancel
        }
        lv_obj_invalidate(obj);
        return;
    }
    if (zoomed) {
        zoom_to(obj, 0);
        act(obj, k);
    } else if (k->w > 1.0f) {
        act(obj, k); // wide keys are easy to hit as they are
    } else {
        zoom_around(obj, &p, lx, ly);
    }
}

static void delete_event(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    lv_anim_delete(obj, zoom_cb);
    lv_free(lv_obj_get_user_data(obj));
}

// ---------------------------------------------------------------- public

lv_obj_t *ui_keyboard_create(lv_obj_t *parent, lv_obj_t *textarea, ui_keyboard_done_cb_t done, void *user_data)
{
    kb_t *kb = lv_malloc_zeroed(sizeof(kb_t));
    kb->ta = textarea;
    kb->done = done;
    kb->user_data = user_data;
    kb->mode = MODE_LOWER;

    // Covers the screen so taps outside the zoomed keys can cancel the zoom;
    // the text field above stays visible because nothing is drawn there.
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, LV_PCT(100), LV_PCT(100));
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(obj, kb);
    lv_obj_add_event_cb(obj, draw_event, LV_EVENT_DRAW_MAIN, kb);
    lv_obj_add_event_cb(obj, input_event, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(obj, delete_event, LV_EVENT_DELETE, NULL);
    return obj;
}
