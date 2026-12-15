#include <math.h>
#include <stdio.h>
#include <string.h>
#include "sfx.h"
#include "bsp/esp32_s3_touch_amoled_1_75.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define RATE 22050 // matches the BSP's default I2S setup
#define CHUNK 256  // samples per write, about 12 ms

typedef struct {
    sfx_note_t note;
    const int16_t *pcm; // when set, play these samples instead of the note
    size_t pcm_len;
    bool file;          // when set, stream s_file_path
    uint32_t gen;
} item_t;

typedef struct {
    uint16_t format, channels, bits;
    uint32_t rate;
    long data_offset;
    uint32_t data_len;
} wav_t;

static const char *TAG = "sfx";
static esp_codec_dev_handle_t s_spk;
static QueueHandle_t s_queue;
static volatile uint32_t s_gen;  // bumped whenever a new sound cuts in
static volatile int s_prio = -1; // priority of what is playing, -1 when idle
static int s_volume = 70;
static char s_file_path[256];
static volatile bool s_file_playing;
static volatile uint32_t s_file_pos_ms, s_file_len_ms;

static void render(const item_t *it)
{
    static int16_t buf[CHUNK];
    static uint32_t noise = 0x1234567u;
    const sfx_note_t *n = &it->note;
    const int total = RATE * n->ms / 1000;
    const int attack = RATE / 500;                                  // 2 ms, avoids clicks
    const int release = total / 4 < RATE / 50 ? total / 4 : RATE / 50; // up to 20 ms
    const float amp = 12000.0f * n->vol / 100.0f;
    float phase = 0;

    for (int done = 0; done < total; done += CHUNK) {
        if (it->gen != s_gen) {
            return; // cut off by a newer sound
        }
        const int len = total - done < CHUNK ? total - done : CHUNK;
        for (int i = 0; i < len; i++) {
            const int k = done + i;
            const float f = n->f0 + (float)(n->f1 - n->f0) * k / total;
            float env = 1.0f;
            if (k < attack) {
                env = (float)k / attack;
            } else if (k > total - release) {
                env = (float)(total - k) / release;
            }
            float s;
            switch (n->wave) {
            case SFX_SQUARE:
                s = phase < 0.5f ? 0.5f : -0.5f;
                break;
            case SFX_TRIANGLE:
                s = 4.0f * fabsf(phase - 0.5f) - 1.0f;
                break;
            case SFX_PLUCK:
                // Bright attack that dies away, like a plucked string
                s = (phase < 0.5f ? 0.55f : -0.55f) * expf(-4.0f * k / total);
                break;
            case SFX_NOISE:
                noise ^= noise << 13;
                noise ^= noise >> 17;
                noise ^= noise << 5;
                s = (int32_t)noise / 2147483648.0f * 0.6f;
                break;
            default:
                s = sinf(2.0f * (float)M_PI * phase);
                break;
            }
            phase += f / RATE;
            if (phase >= 1.0f) {
                phase -= 1.0f;
            }
            buf[i] = n->f0 ? (int16_t)(s * env * amp) : 0;
        }
        esp_codec_dev_write(s_spk, buf, len * sizeof(int16_t));
    }
}

static void render_pcm(const item_t *it)
{
    static int16_t buf[CHUNK];
    for (size_t done = 0; done < it->pcm_len; done += CHUNK) {
        if (it->gen != s_gen) {
            return; // cut off by a newer sound
        }
        const size_t len = it->pcm_len - done < CHUNK ? it->pcm_len - done : CHUNK;
        memcpy(buf, it->pcm + done, len * sizeof(int16_t)); // the source may be in flash; the codec wants RAM
        esp_codec_dev_write(s_spk, buf, len * sizeof(int16_t));
    }
}

// ---------------------------------------------------------------- WAV files

static bool wav_parse(FILE *f, wav_t *w)
{
    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0) {
        return false;
    }
    bool have_fmt = false;
    uint8_t c[8];
    while (fread(c, 1, 8, f) == 8) {
        uint32_t len;
        memcpy(&len, c + 4, 4);
        if (memcmp(c, "fmt ", 4) == 0 && len >= 16) {
            uint8_t b[16];
            if (fread(b, 1, 16, f) != 16) {
                return false;
            }
            memcpy(&w->format, b, 2);
            memcpy(&w->channels, b + 2, 2);
            memcpy(&w->rate, b + 4, 4);
            memcpy(&w->bits, b + 14, 2);
            have_fmt = true;
            fseek(f, (long)(len - 16 + (len & 1)), SEEK_CUR);
        } else if (memcmp(c, "data", 4) == 0) {
            w->data_offset = ftell(f);
            // An unfinished recording may say 0: use what the file holds
            fseek(f, 0, SEEK_END);
            const long avail = ftell(f) - w->data_offset;
            fseek(f, w->data_offset, SEEK_SET);
            w->data_len = (len == 0 || len > (uint32_t)avail) ? (uint32_t)avail : len;
            return have_fmt;
        } else {
            fseek(f, (long)(len + (len & 1)), SEEK_CUR);
        }
    }
    return false;
}

static bool wav_playable(const wav_t *w)
{
    return w->format == 1 && w->bits == 16 && (w->channels == 1 || w->channels == 2) && w->rate >= 4000 &&
           w->rate <= 48000;
}

// Streams a 16-bit PCM WAV from a file, mixing stereo to mono and resampling
// (nearest sample) to the output rate.
static void render_file(const item_t *it)
{
    static int16_t src[512 * 2];
    static int16_t out[CHUNK];
    char path[sizeof(s_file_path)];
    strlcpy(path, s_file_path, sizeof(path));

    FILE *f = fopen(path, "rb");
    wav_t w;
    if (!f || !wav_parse(f, &w) || !wav_playable(&w)) {
        ESP_LOGW(TAG, "Can't play %s", path);
        if (f) {
            fclose(f);
        }
        return;
    }
    const size_t frame_bytes = 2 * w.channels;
    const size_t total = w.data_len / frame_bytes;
    const double step = (double)w.rate / RATE;
    size_t base = 0, have = 0;
    double pos = 0;
    s_file_len_ms = (uint32_t)(total * 1000ULL / w.rate);
    s_file_pos_ms = 0;
    s_file_playing = true;

    while (it->gen == s_gen) {
        size_t n = 0;
        for (; n < CHUNK; n++) {
            const size_t idx = (size_t)pos;
            while (idx >= base + have) {
                base += have;
                const size_t want = total - base < 512 ? total - base : 512;
                have = want ? fread(src, frame_bytes, want, f) : 0;
                if (have == 0) {
                    break;
                }
            }
            if (idx >= base + have) {
                break; // end of file
            }
            const size_t k = idx - base;
            out[n] = w.channels == 2 ? (int16_t)(((int32_t)src[2 * k] + src[2 * k + 1]) / 2) : src[k];
            pos += step;
        }
        if (n == 0) {
            break;
        }
        esp_codec_dev_write(s_spk, out, n * sizeof(int16_t));
        s_file_pos_ms = (uint32_t)(pos * 1000.0 / w.rate);
        if (n < CHUNK) {
            break;
        }
    }
    fclose(f);
    s_file_playing = false;
}

static void sfx_task(void *arg)
{
    item_t it;
    while (true) {
        if (xQueueReceive(s_queue, &it, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (it.gen == s_gen) {
            if (it.file) {
                render_file(&it);
            } else if (it.pcm) {
                render_pcm(&it);
            } else {
                render(&it);
            }
        }
        if (uxQueueMessagesWaiting(s_queue) == 0) {
            s_prio = -1;
        }
    }
}

esp_err_t sfx_init(int volume_percent)
{
    if (s_queue) {
        return ESP_OK;
    }
    s_spk = bsp_audio_codec_speaker_init();
    if (!s_spk) {
        ESP_LOGE(TAG, "Speaker codec init failed");
        return ESP_FAIL;
    }
    esp_codec_dev_sample_info_t fs = {
        .sample_rate = RATE,
        .channel = 1,
        .bits_per_sample = 16,
    };
    if (esp_codec_dev_open(s_spk, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Could not open the speaker");
        return ESP_FAIL;
    }
    sfx_set_volume(volume_percent);

    s_queue = xQueueCreate(32, sizeof(item_t));
    xTaskCreate(sfx_task, "sfx", 6144, NULL, 5, NULL); // file streaming needs the extra stack
    return ESP_OK;
}

void sfx_play(const sfx_note_t *notes, size_t count, int priority)
{
    if (!s_queue) {
        return;
    }
    if (s_prio >= 0 && priority < s_prio) {
        return;
    }
    s_prio = priority;
    const uint32_t gen = ++s_gen;
    xQueueReset(s_queue);
    for (size_t i = 0; i < count; i++) {
        item_t it = {.note = notes[i], .gen = gen};
        if (xQueueSend(s_queue, &it, 0) != pdTRUE) {
            break;
        }
    }
}

void sfx_set_volume(int volume_percent)
{
    s_volume = volume_percent < 0 ? 0 : (volume_percent > 100 ? 100 : volume_percent);
    if (!s_spk) {
        return;
    }
    esp_codec_dev_set_out_mute(s_spk, s_volume == 0);
    esp_codec_dev_set_out_vol(s_spk, s_volume);
}

int sfx_get_volume(void)
{
    return s_volume;
}

void sfx_play_wav(const uint8_t *wav, size_t size, int priority)
{
    // A WAV file is RIFF chunks: find "fmt " to check the format, then "data"
    if (!s_queue || size < 12 || memcmp(wav, "RIFF", 4) != 0 || memcmp(wav + 8, "WAVE", 4) != 0) {
        ESP_LOGE(TAG, "Not a WAV file");
        return;
    }
    const int16_t *pcm = NULL;
    size_t pcm_len = 0;
    bool format_ok = false;
    for (size_t off = 12; off + 8 <= size;) {
        uint32_t len;
        memcpy(&len, wav + off + 4, 4);
        const uint8_t *body = wav + off + 8;
        if (memcmp(wav + off, "fmt ", 4) == 0 && len >= 16) {
            uint16_t fmt, ch, bits;
            uint32_t rate;
            memcpy(&fmt, body, 2);
            memcpy(&ch, body + 2, 2);
            memcpy(&rate, body + 4, 4);
            memcpy(&bits, body + 14, 2);
            format_ok = fmt == 1 && ch == 1 && rate == RATE && bits == 16;
        } else if (memcmp(wav + off, "data", 4) == 0) {
            pcm = (const int16_t *)body;
            pcm_len = (len < size - off - 8 ? len : size - off - 8) / 2;
            break;
        }
        off += 8 + len + (len & 1);
    }
    if (!format_ok || !pcm) {
        ESP_LOGE(TAG, "WAV must be PCM, mono, 16-bit, %d Hz (see tools/convert-sound.py)", RATE);
        return;
    }
    if (s_prio >= 0 && priority < s_prio) {
        return;
    }
    s_prio = priority;
    const uint32_t gen = ++s_gen;
    xQueueReset(s_queue);
    const item_t it = {.pcm = pcm, .pcm_len = pcm_len, .gen = gen};
    xQueueSend(s_queue, &it, 0);
}

void sfx_play_file(const char *path, int priority)
{
    if (!s_queue || (s_prio >= 0 && priority < s_prio)) {
        return;
    }
    s_prio = priority;
    const uint32_t gen = ++s_gen;
    xQueueReset(s_queue);
    strlcpy(s_file_path, path, sizeof(s_file_path));
    s_file_pos_ms = 0;
    s_file_len_ms = 0;
    s_file_playing = true; // until the task finishes or is cut off
    const item_t it = {.file = true, .gen = gen};
    xQueueSend(s_queue, &it, 0);
}

void sfx_stop(void)
{
    if (!s_queue) {
        return;
    }
    ++s_gen;
    xQueueReset(s_queue);
    s_prio = -1;
    s_file_playing = false;
}

bool sfx_file_playing(void)
{
    return s_file_playing;
}

void sfx_file_progress(uint32_t *pos_ms, uint32_t *len_ms)
{
    *pos_ms = s_file_pos_ms;
    *len_ms = s_file_len_ms;
}

bool sfx_wav_info(const char *path, uint32_t *len_ms, int *rate, int *channels)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    wav_t w;
    const bool ok = wav_parse(f, &w) && wav_playable(&w);
    fclose(f);
    if (ok) {
        if (len_ms) *len_ms = (uint32_t)((uint64_t)w.data_len / (2 * w.channels) * 1000 / w.rate);
        if (rate) *rate = (int)w.rate;
        if (channels) *channels = w.channels;
    }
    return ok;
}
