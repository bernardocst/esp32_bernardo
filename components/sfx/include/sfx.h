// Tiny synthesiser for the on-board speaker (ES8311 codec + amplifier).
// Sounds are lists of notes rendered on the fly on a background task, so
// calling sfx_play() never blocks the UI.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SFX_SINE,
    SFX_SQUARE,
    SFX_TRIANGLE,
    SFX_NOISE,
    SFX_PLUCK, // square wave with a fast decay, carries well on a small speaker
} sfx_wave_t;

// One note. Its pitch slides from f0 to f1 Hz over ms milliseconds; f0 = 0 is a rest.
typedef struct {
    uint16_t f0;
    uint16_t f1;
    uint16_t ms;
    uint8_t vol;  // 0-100
    uint8_t wave; // sfx_wave_t
} sfx_note_t;

// Opens the speaker. volume_percent is the master volume (0-100, 0 mutes).
esp_err_t sfx_init(int volume_percent);

// Plays a WAV file held in memory or flash (e.g. EMBED_FILES): PCM, mono,
// 16-bit, 22050 Hz. tools/convert-sound.py converts any audio file to that.
void sfx_play_wav(const uint8_t *wav, size_t size, int priority);

// Streams a WAV file (e.g. from the SD card): 16-bit PCM, mono or stereo, any
// rate from 4 to 48 kHz. Cut off by later sounds like any other.
void sfx_play_file(const char *path, int priority);
bool sfx_file_playing(void);
void sfx_file_progress(uint32_t *pos_ms, uint32_t *len_ms);
// Length and format of a playable WAV file; false if it can't be played.
bool sfx_wav_info(const char *path, uint32_t *len_ms, int *rate, int *channels);

// Stops whatever is playing.
void sfx_stop(void);

// Master volume for everything played, 0-100 (0 mutes the codec).
void sfx_set_volume(int volume_percent);
int sfx_get_volume(void);

// Plays a sound. It cuts off whatever is playing unless that sound has a
// higher priority, in which case the new sound is dropped.
void sfx_play(const sfx_note_t *notes, size_t count, int priority);

#define SFX_PLAY(notes, priority) sfx_play((notes), sizeof(notes) / sizeof((notes)[0]), (priority))

#ifdef __cplusplus
}
#endif
