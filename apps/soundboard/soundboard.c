// Soundboard: eight note pads in a ring play a C-major scale (C5-C6) through
// the speaker; the centre pad plays a short tune. Sounds come from the shared
// sfx synthesiser in common/components/sfx, so no audio files are needed.
#include <math.h>
#include "app_core.h"
#include "sfx.h"

static const char *NAMES[] = {"C", "D", "E", "F", "G", "A", "B", "C'"};
// One octave up from middle C: a small speaker barely reproduces the octave below
static const uint16_t FREQS[] = {523, 587, 659, 698, 784, 880, 988, 1047};

static void on_pad(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    const sfx_note_t note = {FREQS[i], FREQS[i], 450, 100, SFX_PLUCK};
    sfx_play(&note, 1, 0);
}

static void on_tune(lv_event_t *e)
{
    static const sfx_note_t tune[] = {
        {784, 784, 180, 100, SFX_PLUCK},  {784, 784, 180, 100, SFX_PLUCK}, {880, 880, 340, 100, SFX_PLUCK},
        {784, 784, 340, 100, SFX_PLUCK},  {1047, 1047, 340, 100, SFX_PLUCK}, {988, 988, 600, 100, SFX_PLUCK},
    };
    SFX_PLAY(tune, 0);
}

static void start(lv_obj_t *scr)
{
    for (int i = 0; i < 8; i++) {
        const float a = (-90.0f + 45.0f * i) * (float)M_PI / 180.0f; // start at the top, go clockwise
        lv_obj_t *pad = lv_button_create(scr);
        lv_obj_set_size(pad, 92, 92);
        lv_obj_set_style_radius(pad, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(pad, lv_color_hsv_to_rgb(i * 40, 75, 90), 0);
        lv_obj_align(pad, LV_ALIGN_CENTER, (int)(165 * cosf(a)), (int)(165 * sinf(a)));
        lv_obj_add_event_cb(pad, on_pad, LV_EVENT_PRESSED, (void *)(intptr_t)i);

        lv_obj_t *label = lv_label_create(pad);
        lv_label_set_text(label, NAMES[i]);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_28, 0);
        lv_obj_center(label);
    }

    lv_obj_t *tune = lv_button_create(scr);
    lv_obj_set_size(tune, 140, 140);
    lv_obj_set_style_radius(tune, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(tune);
    lv_obj_add_event_cb(tune, on_tune, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(tune);
    lv_label_set_text(label, LV_SYMBOL_PLAY "\nTune");
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(label);
}

const app_t app_soundboard = {
    .name = "Sounds",
    .icon = LV_SYMBOL_AUDIO,
    .color = 0x9C27B0,
    .start = start,
};
