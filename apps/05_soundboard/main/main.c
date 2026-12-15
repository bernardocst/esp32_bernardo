// 05_soundboard: eight note pads in a ring play a C-major scale through the
// ES8311 codec and the on-board speaker; the centre pad plays a short tune.
// Tones are synthesised on the fly, so no audio files are needed.
#include <math.h>
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "lvgl.h"

#define SAMPLE_RATE 22050 // matches the BSP's default I2S setup
#define CHUNK 256
#define VOLUME 65

typedef struct {
    float freq; // 0 = rest
    int ms;
} note_t;

static const char *TAG = "soundboard";
static esp_codec_dev_handle_t s_spk;
static QueueHandle_t s_notes;

static const char *NAMES[] = {"C", "D", "E", "F", "G", "A", "B", "C'"};
static const float FREQS[] = {261.63f, 293.66f, 329.63f, 349.23f, 392.00f, 440.00f, 493.88f, 523.25f};

static void play(const note_t *n)
{
    static int16_t buf[CHUNK];
    const int total = SAMPLE_RATE * n->ms / 1000;
    const int attack = SAMPLE_RATE / 200;  // 5 ms
    const int release = SAMPLE_RATE / 20;  // 50 ms
    float phase = 0;
    const float step = 2.0f * (float)M_PI * n->freq / SAMPLE_RATE;

    for (int done = 0; done < total; done += CHUNK) {
        int len = total - done < CHUNK ? total - done : CHUNK;
        for (int i = 0; i < len; i++) {
            int k = done + i;
            float env = 1.0f;
            if (k < attack) {
                env = (float)k / attack;
            } else if (k > total - release) {
                env = (float)(total - k) / release;
            }
            buf[i] = n->freq > 0 ? (int16_t)(sinf(phase) * env * 12000) : 0;
            phase += step;
            if (phase > 2.0f * (float)M_PI) {
                phase -= 2.0f * (float)M_PI;
            }
        }
        esp_codec_dev_write(s_spk, buf, len * sizeof(int16_t));
    }
}

static void audio_task(void *arg)
{
    note_t n;
    while (xQueueReceive(s_notes, &n, portMAX_DELAY)) {
        play(&n);
    }
}

static void on_pad(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    note_t n = {FREQS[i], 220};
    xQueueSend(s_notes, &n, 0);
}

static void on_tune(lv_event_t *e)
{
    static const note_t tune[] = {
        {392.00f, 150}, {392.00f, 150}, {440.00f, 300}, {392.00f, 300}, {523.25f, 300}, {493.88f, 500}, {0, 120},
    };
    for (size_t i = 0; i < sizeof(tune) / sizeof(tune[0]); i++) {
        xQueueSend(s_notes, &tune[i], 0);
    }
}

static void audio_init(void)
{
    s_spk = bsp_audio_codec_speaker_init();
    if (!s_spk) {
        ESP_LOGE(TAG, "Speaker codec init failed");
        return;
    }
    esp_codec_dev_sample_info_t fs = {
        .sample_rate = SAMPLE_RATE,
        .channel = 1,
        .bits_per_sample = 16,
    };
    if (esp_codec_dev_open(s_spk, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Could not open the speaker");
        s_spk = NULL;
        return;
    }
    esp_codec_dev_set_out_vol(s_spk, VOLUME);

    s_notes = xQueueCreate(16, sizeof(note_t));
    xTaskCreate(audio_task, "audio", 4096, NULL, 5, NULL);
}

void app_main(void)
{
    audio_init();

    bsp_display_start();
    bsp_display_lock(-1);

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    if (!s_spk) {
        lv_obj_t *err = lv_label_create(scr);
        lv_label_set_text(err, "Speaker not available");
        lv_obj_set_style_text_color(err, lv_color_white(), 0);
        lv_obj_center(err);
        bsp_display_unlock();
        return;
    }

    for (int i = 0; i < 8; i++) {
        float a = (-90.0f + 45.0f * i) * (float)M_PI / 180.0f; // start at the top, go clockwise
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
