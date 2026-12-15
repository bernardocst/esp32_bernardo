// 05_soundboard: eight note pads in a ring play a C-major scale through the
// speaker; the centre pad plays a short tune. Sounds come from the shared
// sfx synthesiser in common/components/sfx, so no audio files are needed.
#include <math.h>
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "lvgl.h"
#include "sfx.h"

#define VOLUME 70

static const char *NAMES[] = {"C", "D", "E", "F", "G", "A", "B", "C'"};
static const uint16_t FREQS[] = {262, 294, 330, 349, 392, 440, 494, 523};

static void on_pad(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    const sfx_note_t note = {FREQS[i], FREQS[i], 300, 80, SFX_SINE};
    sfx_play(&note, 1, 0);
}

static void on_tune(lv_event_t *e)
{
    static const sfx_note_t tune[] = {
        {392, 392, 150, 80, SFX_SINE}, {392, 392, 150, 80, SFX_SINE}, {440, 440, 300, 80, SFX_SINE},
        {392, 392, 300, 80, SFX_SINE}, {523, 523, 300, 80, SFX_SINE}, {494, 494, 500, 80, SFX_SINE},
    };
    SFX_PLAY(tune, 0);
}

void app_main(void)
{
    const bool sound = sfx_init(VOLUME) == ESP_OK;

    bsp_display_start();
    bsp_display_lock(-1);

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    if (!sound) {
        lv_obj_t *err = lv_label_create(scr);
        lv_label_set_text(err, "Speaker not available");
        lv_obj_set_style_text_color(err, lv_color_white(), 0);
        lv_obj_center(err);
        bsp_display_unlock();
        return;
    }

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

    bsp_display_unlock();
}
