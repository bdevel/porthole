// Sounds: speaker range tests and alert tones, all synthesized on the fly.
// Turn to choose, click to play (click again to stop). The Volume item cycles
// the speaker volume.

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_audio_simple_dec.h"
#include "esp_heap_caps.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "radio.h"
#include "settings.h"
#include "audio_fx.h"
#include "alarm.h"
#include "sparkle.h"
#include "animal.h"

static const char *TAG = "sounds";

#define RATE        (48000)  // tones up to 16 kHz need more than 32 kHz
#define CHUNK       (256)    // samples per I2S write
#define FADE_MS     (4)      // every note fades in and out so it never clicks

typedef enum { W_SINE, W_BUZZ, W_BELL } wave_t;

typedef struct {
    float f0, f1;     // start and end frequency, 0 = silence
    uint16_t ms;
    wave_t wave;
    float amp;        // 0 to 1
    uint8_t volume;   // speaker volume for this note, 0 keeps the current one
    const char *label;
    const animal_t *animal;  // an animal instead of a tone
} note_t;

typedef struct {
    const char *name;
    const char *group;
    const note_t *notes;
    int count;        // 0 for the wake up sound, which sparkle.c makes
} sound_t;

#define N(...) ((const note_t[]){ __VA_ARGS__ })
#define REST(ms) { 0, 0, ms, W_SINE, 0, 0, NULL, NULL }
#define T(f0, f1, ms, wave, amp) { f0, f1, ms, wave, amp, 0, NULL, NULL }
#define V(v) { .animal = &(v) }
#define SOUND(name, group, ...) { name, group, N(__VA_ARGS__), sizeof(N(__VA_ARGS__)) / sizeof(note_t) }

// Musical notes used by the alerts
#define A4 440.0f
#define C5 523.3f
#define E5 659.3f
#define G5 784.0f
#define F5 698.5f
#define A5 880.0f
#define C6 1046.5f
#define E6 1318.5f

// The loudest parts are from 700 Hz to 3 kHz, as the speaker is weak below that.
static const animal_t ewe = {
    .ms = 820, .pitch = { 235, 262, 205 }, .breath = 0.10f,
    .shake_hz = 8.2f, .shake_pitch = 0.055f, .shake_level = 0.62f,
    .open_ms = 110, .shut = { 320, 1050, 2300 }, .open = { 820, 1750, 2700 },
    .rise_ms = 35, .fall_ms = 200, .level = 1.9f,
};
static const animal_t lamb = {
    .ms = 560, .pitch = { 410, 500, 395 }, .breath = 0.08f,
    .shake_hz = 10.5f, .shake_pitch = 0.06f, .shake_level = 0.55f,
    .open_ms = 80, .shut = { 420, 1300, 2700 }, .open = { 1000, 2100, 3300 },
    .rise_ms = 25, .fall_ms = 150, .level = 1.2f,
};
static const animal_t woof = {
    .ms = 170, .pitch = { 330, 430, 190 }, .breath = 0.22f,
    .open_ms = 60, .shut = { 450, 1000, 2200 }, .open = { 900, 1450, 2600 },
    .rise_ms = 6, .fall_ms = 95, .level = 1.7f,
};
static const animal_t howl = {
    .ms = 1900, .pitch = { 300, 590, 400 }, .breath = 0.05f,
    .shake_hz = 4.5f, .shake_pitch = 0.012f, .shake_level = 0.12f,
    .open_ms = 700, .shut = { 420, 900, 2300 }, .open = { 640, 1180, 2500 },
    .rise_ms = 180, .fall_ms = 700, .level = 0.9f,
};
static const animal_t grunt = {
    .ms = 130, .pitch = { 120, 165, 105 }, .breath = 0.35f,
    .shake_hz = 34, .shake_pitch = 0.05f, .shake_level = 0.6f,
    .open_ms = 60, .shut = { 450, 1200, 2300 }, .open = { 750, 1500, 2500 },
    .rise_ms = 10, .fall_ms = 60, .level = 2.2f,
};
static const animal_t squeal = {
    .ms = 260, .pitch = { 190, 420, 300 }, .breath = 0.30f,
    .shake_hz = 30, .shake_pitch = 0.04f, .shake_level = 0.4f,
    .open_ms = 120, .shut = { 500, 1300, 2400 }, .open = { 950, 1900, 2900 },
    .rise_ms = 12, .fall_ms = 110, .level = 1.8f,
};
static const animal_t bok = {
    .ms = 65, .pitch = { 430, 520, 380 }, .breath = 0.12f,
    .open_ms = 30, .shut = { 700, 1500, 2800 }, .open = { 1000, 1900, 3200 },
    .rise_ms = 5, .fall_ms = 35, .level = 1.6f,
};
static const animal_t gawk = {
    .ms = 260, .pitch = { 480, 900, 640 }, .breath = 0.16f,
    .shake_hz = 22, .shake_pitch = 0.03f, .shake_level = 0.25f,
    .open_ms = 90, .shut = { 800, 1600, 2900 }, .open = { 1300, 2300, 3500 },
    .rise_ms = 8, .fall_ms = 120, .level = 1.5f,
};
static const animal_t crunch = {
    .ms = 380, .pitch = { 120, 90, 60 }, .breath = 0.9f,
    .shake_hz = 27, .shake_level = 0.5f,
    .open_ms = 300, .shut = { 900, 2000, 3800 }, .open = { 300, 900, 2000 },
    .rise_ms = 2, .fall_ms = 300, .level = 7.0f,
};
static const animal_t swish = {  // all breath, so it has no pitch
    .ms = 190, .pitch = { 200, 200, 200 }, .breath = 1.0f,
    .open_ms = 190, .shut = { 2600, 3600, 5200 }, .open = { 900, 1500, 2400 },
    .rise_ms = 45, .fall_ms = 130, .level = 2.2f,
};

static const sound_t sounds[] = {
    SOUND("Sweep", "Speaker test",
          { 60, 16000, 8000, W_SINE, 0.7f, 0, "60 Hz to 16 kHz", NULL }),
    SOUND("Tone ladder", "Speaker test",
          { 100, 100, 700, W_SINE, 0.7f, 0, "100 Hz", NULL }, REST(150),
          { 250, 250, 700, W_SINE, 0.7f, 0, "250 Hz", NULL }, REST(150),
          { 500, 500, 700, W_SINE, 0.7f, 0, "500 Hz", NULL }, REST(150),
          { 1000, 1000, 700, W_SINE, 0.7f, 0, "1 kHz", NULL }, REST(150),
          { 2000, 2000, 700, W_SINE, 0.7f, 0, "2 kHz", NULL }, REST(150),
          { 4000, 4000, 700, W_SINE, 0.7f, 0, "4 kHz", NULL }, REST(150),
          { 8000, 8000, 700, W_SINE, 0.7f, 0, "8 kHz", NULL }, REST(150),
          { 9000, 9000, 700, W_SINE, 0.7f, 0, "9 kHz", NULL }, REST(150),
          { 10000, 10000, 700, W_SINE, 0.7f, 0, "10 kHz", NULL }, REST(150),
          { 11000, 11000, 700, W_SINE, 0.7f, 0, "11 kHz", NULL }, REST(150),
          { 12000, 12000, 700, W_SINE, 0.7f, 0, "12 kHz", NULL }, REST(150),
          { 13000, 13000, 700, W_SINE, 0.7f, 0, "13 kHz", NULL }, REST(150),
          { 14000, 14000, 700, W_SINE, 0.7f, 0, "14 kHz", NULL }, REST(150),
          { 15000, 15000, 700, W_SINE, 0.7f, 0, "15 kHz", NULL }, REST(150),
          { 16000, 16000, 700, W_SINE, 0.7f, 0, "16 kHz", NULL }),
    SOUND("Volume steps", "Speaker test",
          { 1000, 1000, 600, W_SINE, 0.7f, 20, "Volume 20", NULL }, REST(200),
          { 1000, 1000, 600, W_SINE, 0.7f, 40, "Volume 40", NULL }, REST(200),
          { 1000, 1000, 600, W_SINE, 0.7f, 60, "Volume 60", NULL }, REST(200),
          { 1000, 1000, 600, W_SINE, 0.7f, 80, "Volume 80", NULL }, REST(200),
          { 1000, 1000, 600, W_SINE, 0.7f, 95, "Volume 95", NULL }, REST(200),
          { 1000, 1000, 600, W_SINE, 0.7f, 100, "Volume 100", NULL }),
    // Every step has the same strength, so any change in loudness is the
    // speaker itself. The loudest steps are the best pitches for alerts.
    SOUND("Loudness by pitch", "Speaker test",
          { 300, 300, 450, W_SINE, 0.8f, 0, "300 Hz, same strength", NULL }, REST(150),
          { 500, 500, 450, W_SINE, 0.8f, 0, "500 Hz, same strength", NULL }, REST(150),
          { 700, 700, 450, W_SINE, 0.8f, 0, "700 Hz, same strength", NULL }, REST(150),
          { 1000, 1000, 450, W_SINE, 0.8f, 0, "1 kHz, same strength", NULL }, REST(150),
          { 1500, 1500, 450, W_SINE, 0.8f, 0, "1.5 kHz, same strength", NULL }, REST(150),
          { 2000, 2000, 450, W_SINE, 0.8f, 0, "2 kHz, same strength", NULL }, REST(150),
          { 2500, 2500, 450, W_SINE, 0.8f, 0, "2.5 kHz, same strength", NULL }, REST(150),
          { 3000, 3000, 450, W_SINE, 0.8f, 0, "3 kHz, same strength", NULL }, REST(150),
          { 3500, 3500, 450, W_SINE, 0.8f, 0, "3.5 kHz, same strength", NULL }, REST(150),
          { 4000, 4000, 450, W_SINE, 0.8f, 0, "4 kHz, same strength", NULL }, REST(150),
          { 5000, 5000, 450, W_SINE, 0.8f, 0, "5 kHz, same strength", NULL }, REST(150),
          { 6000, 6000, 450, W_SINE, 0.8f, 0, "6 kHz, same strength", NULL }, REST(150),
          { 8000, 8000, 450, W_SINE, 0.8f, 0, "8 kHz, same strength", NULL }),
    SOUND("Chime", "Alert",
          T(E5, E5, 350, W_BELL, 0.8f), T(A5, A5, 700, W_BELL, 0.8f)),
    SOUND("Success", "Alert",
          T(C5, C5, 110, W_BELL, 0.8f), T(E5, E5, 110, W_BELL, 0.8f), T(G5, G5, 110, W_BELL, 0.8f),
          T(C6, C6, 450, W_BELL, 0.8f)),
    SOUND("Error", "Alert",
          T(A4, A4, 180, W_BUZZ, 0.8f), REST(90), T(A4, A4, 350, W_BUZZ, 0.8f)),
    SOUND("Notification", "Alert",
          T(E6, E6, 600, W_BELL, 0.8f)),
    SOUND("Timer done", "Alert",
          T(2000, 2000, 120, W_SINE, 0.9f), REST(100), T(2000, 2000, 120, W_SINE, 0.9f), REST(100),
          T(2000, 2000, 120, W_SINE, 0.9f), REST(500),
          T(2000, 2000, 120, W_SINE, 0.9f), REST(100), T(2000, 2000, 120, W_SINE, 0.9f), REST(100),
          T(2000, 2000, 120, W_SINE, 0.9f)),
    SOUND("Alarm", "Alert",
          T(880, 880, 250, W_BUZZ, 0.9f), T(660, 660, 250, W_BUZZ, 0.9f),
          T(880, 880, 250, W_BUZZ, 0.9f), T(660, 660, 250, W_BUZZ, 0.9f),
          T(880, 880, 250, W_BUZZ, 0.9f), T(660, 660, 250, W_BUZZ, 0.9f),
          T(880, 880, 250, W_BUZZ, 0.9f), T(660, 660, 250, W_BUZZ, 0.9f)),
    { "Wake up", "Alarm clock", NULL, 0 },
    SOUND("Start listening", "Alert",
          T(700, 1400, 160, W_SINE, 0.8f)),
    SOUND("Stop listening", "Alert",
          T(1400, 700, 160, W_SINE, 0.8f)),
    SOUND("Crash", "Game",
          V(crunch), T(1240, 1190, 70, W_BELL, 0.5f), T(870, 820, 160, W_BELL, 0.45f)),
    SOUND("Slip", "Game", V(swish)),
    SOUND("Coin", "Game",
          T(1760, 1760, 60, W_BELL, 0.6f), T(2217, 2217, 260, W_BELL, 0.6f)),
    SOUND("Woof", "Game", V(woof)),
    SOUND("Baa", "Game", V(ewe)),
    SOUND("Lamb", "Game", V(lamb)),
    SOUND("Cluck", "Game", V(bok), REST(50), V(bok), REST(60), V(gawk)),
    SOUND("Oink", "Game", V(grunt), REST(45), V(grunt), REST(55), V(squeal)),
    SOUND("Howl", "Game", V(howl)),
    SOUND("Crystal", "Game",
          T(1568, 1568, 70, W_BELL, 0.6f), T(2093, 2093, 70, W_BELL, 0.6f), T(3136, 3136, 260, W_BELL, 0.5f)),
    SOUND("Settle", "Game",
          T(1568, 1568, 110, W_BELL, 0.45f), T(1319, 1319, 110, W_BELL, 0.45f), T(1047, 1047, 420, W_BELL, 0.45f)),
    SOUND("Spark", "Game",
          T(3200, 900, 130, W_SINE, 0.5f), T(1800, 3600, 160, W_SINE, 0.4f)),
    SOUND("Bonk", "Game",
          T(330, 560, 80, W_SINE, 0.7f), T(560, 260, 130, W_SINE, 0.6f)),
    // Hummingbirds: short, sharp and very high.
    SOUND("Chirp", "Game",
          T(7200, 4800, 26, W_SINE, 0.7f), REST(38), T(7400, 4900, 26, W_SINE, 0.7f), REST(30),
          T(5000, 7600, 34, W_SINE, 0.7f)),
    SOUND("Tweet", "Game",
          T(5200, 7800, 22, W_SINE, 0.7f), T(7800, 5600, 24, W_SINE, 0.7f), REST(46),
          T(5400, 8000, 22, W_SINE, 0.7f), T(8000, 5200, 30, W_SINE, 0.7f)),
    SOUND("Chitter", "Game",
          T(6900, 5000, 16, W_SINE, 0.7f), REST(22), T(6700, 4900, 16, W_SINE, 0.7f), REST(20),
          T(6900, 5000, 16, W_SINE, 0.7f), REST(18), T(7100, 5100, 16, W_SINE, 0.7f), REST(16),
          T(7300, 5200, 16, W_SINE, 0.7f), REST(14), T(7500, 5300, 16, W_SINE, 0.7f), REST(14),
          T(7700, 5400, 16, W_SINE, 0.7f), REST(14), T(7900, 5000, 40, W_SINE, 0.7f)),
    SOUND("Low battery", "Alert",
          T(C6, C6, 200, W_SINE, 0.7f), T(A5, A5, 200, W_SINE, 0.7f), T(F5, F5, 400, W_SINE, 0.7f)),
};
#define SOUND_COUNT ((int)(sizeof(sounds) / sizeof(sounds[0])))
#define VOLUME_ITEM SOUND_COUNT  // the last item in the list

static const uint8_t volume_steps[] = { 25, 50, 75, 95, 100 };

#define STREAM_BLOCK   (16000)  // samples in each piece of a stream
#define STREAM_BLOCKS  (180)    // up to two minutes at 24 kHz
#define STREAM_START_MS (300)   // buffered before it starts, so it does not stutter

struct sounds_stream {
    int rate;
    int16_t *blocks[STREAM_BLOCKS];
    volatile size_t written;
    volatile bool closed;   // by the writer
    volatile bool played;   // by the play task
};
static portMUX_TYPE stream_mux = portMUX_INITIALIZER_UNLOCKED;

typedef struct {
    int sound;            // index into sounds[], or -1 to play pcm
    sounds_stream_t *stream;  // or this, as it arrives
    const int16_t *pcm;   // mono samples, owned by the caller
    size_t aac_len;       // not 0: pcm is this many bytes of AAC instead
    size_t samples;
    int rate;
    bool alarm;           // the alarm clock: plays until it stops ringing
    int min_volume;       // play at least this loud, whatever the setting
} job_t;

static QueueHandle_t play_q;
static const int16_t *volatile pcm_playing;
static const int16_t *volatile pcm_queued;
static volatile bool stop_requested;
static volatile bool playing;
static volatile bool playing_game;   // a game's sound, which another one can cut off
static const char *volatile now_label;

/* UI */
static bool ui_alive;
static int selected;
static lv_obj_t *group, *name, *hint, *icon;
static lv_timer_t *tick;

/* ---------- synthesis ---------- */

// The BSP caps volume at 95 to avoid distortion. Above that, go to the codec
// directly so 100 is really 100.
static volatile bool volume_changed;

static void stream_free(sounds_stream_t *st)
{
    for (int i = 0; i < STREAM_BLOCKS && st->blocks[i]; i++) {
        heap_caps_free(st->blocks[i]);
    }
    heap_caps_free(st);
}

// The writer and the play task each let go once; the second frees it.
static void stream_let_go(sounds_stream_t *st, bool writer)
{
    portENTER_CRITICAL(&stream_mux);
    if (writer) {
        st->closed = true;
    } else {
        st->played = true;
    }
    bool both = st->closed && st->played;
    portEXIT_CRITICAL(&stream_mux);
    if (both) {
        stream_free(st);
    }
}

void sounds_volume_changed(void)
{
    volume_changed = true;
}

static void set_volume(int v)
{
    if (v > 95) {
        esp_codec_dev_set_out_vol(bsp_codec_speaker_get(), v);
    } else {
        bsp_codec_volume_set(v, NULL);
    }
}

static float wave_sample(wave_t w, float phase)
{
    float s = sinf(phase);
    switch (w) {
    case W_BUZZ: return 0.7f * s + 0.25f * sinf(3 * phase) + 0.12f * sinf(5 * phase);  // square-ish
    case W_BELL: return 0.75f * s + 0.2f * sinf(2 * phase) + 0.08f * sinf(4.2f * phase);
    default:     return s;
    }
}

// Fades a block out if it is the last one, so stopping early does not click.
static void write_chunk(int16_t *buf, int n)
{
    for (int k = 0; stop_requested && k < n; k++) {
        buf[k] = buf[k] * (n - k) / n;
    }
    size_t done = 0;
    bsp_i2s_write(buf, n * sizeof(int16_t), &done, 0);
}

static void play_animal(const animal_t *v, int16_t *buf)
{
    static animal_run_t run;
    animal_start(&run, v, RATE);
    while (!stop_requested) {
        int n = animal_run(&run, buf, CHUNK);
        if (n == 0) {
            return;
        }
        write_chunk(buf, n);
    }
}

static void play_note(const note_t *n, int16_t *buf)
{
    if (n->animal) {
        play_animal(n->animal, buf);
        return;
    }
    if (n->volume) {
        set_volume(n->volume);
    }
    if (n->label) {
        now_label = n->label;
    }
    int total = RATE * n->ms / 1000;
    int fade = RATE * FADE_MS / 1000;
    float phase = 0;
    // Exponential sweeps sound even across the range, so use a ratio per sample.
    float ratio = (n->f0 > 0 && n->f1 > 0 && total > 0) ? powf(n->f1 / n->f0, 1.0f / total) : 1.0f;
    float f = n->f0;
    for (int i = 0; i < total && !stop_requested;) {
        int k = 0;
        for (; k < CHUNK && i < total; k++, i++) {
            float v = 0;
            if (n->f0 > 0) {
                float env = 1.0f;
                if (n->wave == W_BELL) {
                    env = expf(-4.0f * i / total);  // ring out
                }
                if (i < fade) {
                    env *= (float)i / fade;
                } else if (total - i < fade) {
                    env *= (float)(total - i) / fade;
                }
                v = n->amp * env * wave_sample(n->wave, phase);
                phase += 2 * (float)M_PI * f / RATE;
                if (phase > 2 * (float)M_PI) {
                    phase -= 2 * (float)M_PI;
                }
                f *= ratio;
            }
            buf[k] = (int16_t)(v * 32000);
        }
        write_chunk(buf, k);
    }
}

static void write_silence(int16_t *buf, int rate, int ms)
{
    memset(buf, 0, CHUNK * sizeof(int16_t));
    for (int left = rate * ms / 1000; left > 0; left -= CHUNK) {
        size_t done = 0;
        bsp_i2s_write(buf, LV_MIN(left, CHUNK) * sizeof(int16_t), &done, 0);
    }
}

static void play_pcm(const job_t *job, int16_t *buf)
{
    ESP_LOGI(TAG, "Playing %u samples of audio at %d Hz", (unsigned)job->samples, job->rate);
    if (bsp_codec_set_fs(job->rate, 16, 1) != ESP_OK) {
        ESP_LOGE(TAG, "Codec does not accept %d Hz", job->rate);
        return;
    }
    set_volume(settings_volume());
    write_silence(buf, job->rate, 60);  // let the amplifier's switch on pop pass
    for (size_t i = 0; i < job->samples && !stop_requested; i += CHUNK) {
        if (volume_changed) {
            volume_changed = false;
            set_volume(settings_volume());
        }
        size_t n = LV_MIN(job->samples - i, CHUNK), done = 0;
        bsp_i2s_write((void *)(job->pcm + i), n * sizeof(int16_t), &done, 0);
    }
    write_silence(buf, job->rate, 60);
}

static void play_stream(sounds_stream_t *st, int16_t *buf)
{
    size_t start = (size_t)st->rate * STREAM_START_MS / 1000, pos = 0;
    while (!stop_requested && !st->closed && st->written < start) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!stop_requested && st->written > 0 && bsp_codec_set_fs(st->rate, 16, 1) == ESP_OK) {
        ESP_LOGI(TAG, "Playing a stream at %d Hz", st->rate);
        set_volume(settings_volume());
        write_silence(buf, st->rate, 60);
        while (!stop_requested) {
            size_t have = st->written;
            if (pos >= have) {
                if (st->closed && pos >= st->written) {
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(10));  // waiting for more
                continue;
            }
            if (volume_changed) {
                volume_changed = false;
                set_volume(settings_volume());
            }
            size_t in_block = STREAM_BLOCK - pos % STREAM_BLOCK;
            size_t n = LV_MIN(LV_MIN(have - pos, in_block), CHUNK), done = 0;
            bsp_i2s_write(st->blocks[pos / STREAM_BLOCK] + pos % STREAM_BLOCK, n * sizeof(int16_t), &done, 0);
            pos += n;
        }
        write_silence(buf, st->rate, 60);
        ESP_LOGI(TAG, "Played %u ms of the stream%s", (unsigned)(pos * 1000 / st->rate), stop_requested ? ", stopped" : "");
    }
    stream_let_go(st, false);
}

/* ---------- turning the volume while something plays ---------- */

static lv_obj_t *vol_pill;
static lv_timer_t *vol_timer;

static void vol_hide(lv_timer_t *t)
{
    if (vol_pill) {
        lv_obj_del(vol_pill);
        vol_pill = NULL;
    }
    vol_timer = NULL;
    settings_save();
}

void sounds_turn_volume(int d)
{
    settings_set_volume(LV_CLAMP(0, settings_volume() + d, 100));
    sounds_volume_changed();
    if (vol_pill == NULL) {
        vol_pill = lv_label_create(lv_layer_top());
        lv_obj_set_style_text_font(vol_pill, FONT_BODY, 0);
        lv_obj_set_style_text_color(vol_pill, COLOR_TEXT, 0);
        lv_obj_set_style_bg_color(vol_pill, lv_color_hex(0x262626), 0);
        lv_obj_set_style_bg_opa(vol_pill, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(vol_pill, 18, 0);
        lv_obj_set_style_pad_hor(vol_pill, 16, 0);
        lv_obj_set_style_pad_ver(vol_pill, 6, 0);
        lv_obj_align(vol_pill, LV_ALIGN_TOP_MID, 0, 34);
    }
    lv_label_set_text_fmt(vol_pill, LV_SYMBOL_VOLUME_MAX "  Volume %d", settings_volume());
    if (vol_timer) {
        lv_timer_reset(vol_timer);
    } else {
        vol_timer = lv_timer_create(vol_hide, 1500, NULL);
        lv_timer_set_repeat_count(vol_timer, 1);
    }
}

sounds_stream_t *sounds_stream_open(int rate)
{
    sounds_stream_t *st = heap_caps_calloc(1, sizeof(*st), MALLOC_CAP_SPIRAM);
    if (st == NULL || recorder_busy()) {
        heap_caps_free(st);
        return NULL;
    }
    st->rate = rate;
    if (playing) {
        stop_requested = true;  // like a new voice message, it cuts off what is playing
    }
    pcm_queued = (const int16_t *)st;
    job_t job = { .sound = -1, .stream = st };
    if (xQueueSend(play_q, &job, pdMS_TO_TICKS(500)) != pdTRUE) {
        pcm_queued = NULL;
        heap_caps_free(st);
        return NULL;
    }
    return st;
}

void sounds_stream_write(sounds_stream_t *st, const int16_t *s, size_t n)
{
    while (st && n > 0) {
        size_t at = st->written, block = at / STREAM_BLOCK;
        if (block >= STREAM_BLOCKS) {
            return;  // too long: the rest is left out
        }
        if (st->blocks[block] == NULL &&
            (st->blocks[block] = heap_caps_malloc(STREAM_BLOCK * sizeof(int16_t), MALLOC_CAP_SPIRAM)) == NULL) {
            return;
        }
        size_t room = STREAM_BLOCK - at % STREAM_BLOCK, k = LV_MIN(room, n);
        memcpy(st->blocks[block] + at % STREAM_BLOCK, s, k * sizeof(int16_t));
        st->written = at + k;  // only after the samples are there
        s += k;
        n -= k;
    }
}

int16_t *sounds_stream_close(sounds_stream_t *st, size_t *samples)
{
    *samples = 0;
    if (st == NULL) {
        return NULL;
    }
    size_t n = st->written;
    int16_t *copy = n ? heap_caps_malloc(n * sizeof(int16_t), MALLOC_CAP_SPIRAM) : NULL;
    for (size_t at = 0; copy && at < n; at += STREAM_BLOCK) {
        memcpy(copy + at, st->blocks[at / STREAM_BLOCK], LV_MIN(STREAM_BLOCK, n - at) * sizeof(int16_t));
    }
    *samples = copy ? n : 0;
    stream_let_go(st, true);
    return copy;
}

/* ---------- AAC ---------- */

#define AAC_SLICE      (2048)
#define AAC_PCM_MAX    (8 * 1024)
#define MEASURE_SEC    (6)       // how much to listen to before choosing the boost

typedef bool (*aac_cb_t)(int16_t *mono, size_t count, int rate, void *ctx);

// Decodes AAC and hands each frame to cb as mono, until it returns false.
static bool decode_aac(const uint8_t *data, size_t len, aac_cb_t cb, void *ctx)
{
    esp_audio_simple_dec_cfg_t cfg = { .dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_AAC };
    esp_audio_simple_dec_handle_t dec = NULL;
    if (esp_audio_simple_dec_open(&cfg, &dec) != ESP_AUDIO_ERR_OK) {
        ESP_LOGE(TAG, "Could not open the AAC decoder");
        return false;
    }
    uint32_t cap = AAC_PCM_MAX;
    uint8_t *out_buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    bool ok = out_buf != NULL, more = ok;
    for (size_t pos = 0; more && pos < len;) {
        size_t slice = LV_MIN(len - pos, AAC_SLICE);
        esp_audio_simple_dec_raw_t raw = { .buffer = (uint8_t *)data + pos, .len = slice, .eos = pos + slice == len };
        pos += slice;
        while (more && raw.len) {
            esp_audio_simple_dec_out_t out = { .buffer = out_buf, .len = cap };
            esp_audio_err_t err = esp_audio_simple_dec_process(dec, &raw, &out);
            if (err == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
                uint8_t *bigger = heap_caps_realloc(out_buf, out.needed_size, MALLOC_CAP_SPIRAM);
                if (bigger == NULL) {
                    ok = more = false;
                    break;
                }
                out_buf = bigger;
                cap = out.needed_size;
                continue;
            }
            if (err != ESP_AUDIO_ERR_OK || (raw.consumed == 0 && out.decoded_size == 0)) {
                ESP_LOGW(TAG, "AAC decode stopped at byte %u of %u (%d)", (unsigned)(pos - raw.len), (unsigned)len, err);
                ok = more = false;
                break;
            }
            if (out.decoded_size) {
                esp_audio_simple_dec_info_t info = { 0 };
                esp_audio_simple_dec_get_info(dec, &info);
                int16_t *s = (int16_t *)out_buf;
                size_t frames = out.decoded_size / 2 / LV_MAX(info.channel, 1);
                if (info.channel == 2) {
                    for (size_t i = 0; i < frames; i++) {
                        s[i] = (int16_t)(((int)s[2 * i] + s[2 * i + 1]) / 2);
                    }
                }
                more = cb(s, frames, info.sample_rate, ctx);
            }
            raw.len -= raw.consumed;
            raw.buffer += raw.consumed;
        }
    }
    heap_caps_free(out_buf);
    esp_audio_simple_dec_close(dec);
    return ok;
}

typedef struct {
    double sum_sq;
    size_t count;
} measure_t;

static bool measure_cb(int16_t *s, size_t n, int rate, void *ctx)
{
    measure_t *m = ctx;
    for (size_t i = 0; i < n; i++) {
        m->sum_sq += (double)s[i] * s[i];
    }
    m->count += n;
    return !stop_requested && m->count < (size_t)rate * MEASURE_SEC;
}

typedef struct {
    audio_fx_stream_t fx;
    float gain;
    int rate;        // 0 until the first frame opens the speaker
    int16_t *silence;
    size_t played;
} aac_play_t;

static bool play_aac_cb(int16_t *s, size_t n, int rate, void *ctx)
{
    aac_play_t *p = ctx;
    if (p->rate == 0) {
        if (bsp_codec_set_fs(rate, 16, 1) != ESP_OK) {
            ESP_LOGE(TAG, "Codec does not accept %d Hz", rate);
            return false;
        }
        p->rate = rate;
        audio_fx_stream_init(&p->fx, p->gain, rate);
        set_volume(settings_volume());
        write_silence(p->silence, rate, 60);
    }
    if (volume_changed) {
        volume_changed = false;
        set_volume(settings_volume());
    }
    audio_fx_stream_run(&p->fx, s, n);
    size_t done = 0;
    bsp_i2s_write(s, n * sizeof(int16_t), &done, 0);
    p->played += n;
    return !stop_requested;
}

static void play_aac(const job_t *job, int16_t *buf)
{
    const uint8_t *data = (const uint8_t *)job->pcm;
    measure_t m = { 0 };
    int64_t t0 = esp_timer_get_time();
    decode_aac(data, job->aac_len, measure_cb, &m);
    aac_play_t p = { .gain = audio_fx_gain_for(m.count ? sqrtf((float)(m.sum_sq / m.count)) : 0), .silence = buf };
    ESP_LOGI(TAG, "Playing %u bytes of AAC, boosted %.1fx (measured in %d ms)", (unsigned)job->aac_len, p.gain,
             (int)((esp_timer_get_time() - t0) / 1000));
    bool ok = !stop_requested && decode_aac(data, job->aac_len, play_aac_cb, &p);
    if (p.rate) {
        write_silence(buf, p.rate, 60);
        ESP_LOGI(TAG, "Played %u s of AAC at %d Hz%s", (unsigned)(p.played / p.rate), p.rate,
                 stop_requested ? ", stopped early" : (ok ? "" : ", then it failed"));
    }
}

#define WAKE_RISE_S     (60)      // the alarm clock takes this long to reach full volume
#define PREVIEW_RISE_S  (8)       // everywhere else it plays three phrases, rising faster
#define PREVIEW_PHRASES (3)

static void play_sparkle(bool alarm, int16_t *buf)
{
    static sparkle_t s;
    sparkle_start(&s, RATE, alarm ? WAKE_RISE_S : PREVIEW_RISE_S);
    int64_t busy_us = 0;
    bool more = true;
    // The alarm also checks that it is still ringing, so it can never be left
    // playing. It is one long sound, because opening the speaker for every
    // phrase would make it pop.
    while (more) {
        more = !stop_requested && (alarm ? alarm_ringing() : s.phrase < PREVIEW_PHRASES);
        int64_t t0 = esp_timer_get_time();
        sparkle_run(&s, buf, CHUNK);
        busy_us += esp_timer_get_time() - t0;
        for (int k = 0; !more && k < CHUNK; k++) {
            buf[k] = buf[k] * (CHUNK - k) / CHUNK;  // a short fade, so stopping does not click
        }
        size_t done = 0;
        bsp_i2s_write(buf, CHUNK * sizeof(int16_t), &done, 0);
    }
    ESP_LOGI(TAG, "Wake up sound: %d s, using %d%% of one core", (int)s.t, (int)(busy_us / 10000 / LV_MAX(s.t, 1)));
}

static void sound_task(void *arg)
{
    static int16_t buf[CHUNK];
    job_t job;
    while (1) {
        xQueueReceive(play_q, &job, portMAX_DELAY);
        stop_requested = false;  // before anything slow, so a stop from now on counts
        playing = true;
        radio_stop_and_wait();  // only things played on purpose get this far
        now_label = NULL;
        if (job.stream) {
            pcm_playing = (const int16_t *)job.stream;
            if (pcm_queued == pcm_playing) {
                pcm_queued = NULL;
            }
            play_stream(job.stream, buf);
            pcm_playing = NULL;
            bsp_codec_dev_stop();
            playing = false;
            continue;
        }
        if (job.sound < 0) {
            pcm_playing = job.pcm;
            if (pcm_queued == job.pcm) {
                pcm_queued = NULL;
            }
            if (job.aac_len) {
                play_aac(&job, buf);
            } else {
                play_pcm(&job, buf);
            }
            pcm_playing = NULL;
            bsp_codec_dev_stop();
            playing = false;
            continue;
        }
        const sound_t *s = &sounds[job.sound];
        playing_game = strcmp(s->group, "Game") == 0;
        ESP_LOGI(TAG, "Playing %s at volume %d", s->name, settings_volume());
        if (bsp_codec_set_fs(RATE, 16, 1) != ESP_OK) {
            ESP_LOGE(TAG, "Codec does not accept %d Hz", RATE);
        }
        set_volume(LV_MAX(settings_volume(), job.min_volume));
        // A little silence first, so the amplifier's switch on pop is not mixed in.
        play_note(&(note_t)REST(60), buf);
        if (s->count == 0) {
            play_sparkle(job.alarm, buf);
        }
        for (int i = 0; i < s->count && !stop_requested; i++) {
            play_note(&s->notes[i], buf);
        }
        play_note(&(note_t)REST(60), buf);
        bsp_codec_dev_stop();
        playing_game = false;
        playing = false;
    }
}

/* ---------- UI ---------- */

static void refresh(void)
{
    static char buf[32];
    if (selected == VOLUME_ITEM) {
        lv_label_set_text(group, "Setting");
        snprintf(buf, sizeof(buf), "Volume %d", settings_volume());
        lv_label_set_text(name, buf);
        lv_label_set_text(hint, "Click to change");
        icon_obj_set(icon, ICON_SPEAKER, COLOR_TEXT, 100);
        return;
    }
    const sound_t *s = &sounds[selected];
    lv_label_set_text(group, s->group);
    lv_label_set_text(name, s->name);
    if (playing) {
        lv_label_set_text(hint, now_label ? now_label : "Playing");
        icon_obj_set(icon, ICON_PLAY, COLOR_GREEN, 100);
    } else {
        snprintf(buf, sizeof(buf), "Click to play, volume %d", settings_volume());
        lv_label_set_text(hint, buf);
        bool test = strcmp(s->group, "Speaker test") == 0;
        icon_obj_set(icon, test ? ICON_PLAY : ICON_SPEAKER, test ? COLOR_BLUE : COLOR_AMBER, 100);
    }
}

static void tick_cb(lv_timer_t *t)
{
    refresh();
}

static void enter(lv_obj_t *scr)
{
    group = lv_label_create(scr);
    lv_obj_set_style_text_color(group, COLOR_DIM, 0);
    lv_obj_align(group, LV_ALIGN_TOP_MID, 0, 60);

    icon = icon_obj_create(scr, 150, ICON_PLAY, COLOR_BLUE);
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -35);

    name = lv_label_create(scr);
    lv_obj_set_style_text_font(name, FONT_TITLE, 0);
    lv_obj_align(name, LV_ALIGN_CENTER, 0, 75);

    hint = lv_label_create(scr);
    lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 115);

    lv_obj_t *back = lv_label_create(scr);
    lv_label_set_text(back, EXIT_HINT);
    lv_obj_set_style_text_color(back, COLOR_DIM, 0);
    lv_obj_align(back, LV_ALIGN_BOTTOM_MID, 0, -40);

    ui_alive = true;
    refresh();
    tick = lv_timer_create(tick_cb, 100, NULL);
}

static void leave(void)
{
    ui_alive = false;
    stop_requested = true;
    lv_timer_del(tick);
}

static void on_input(input_event_t ev)
{
    int items = SOUND_COUNT + 1;
    switch (ev) {
    case INPUT_ROTATE_RIGHT:
        selected = (selected + 1) % items;
        break;
    case INPUT_ROTATE_LEFT:
        selected = (selected + items - 1) % items;
        break;
    case INPUT_CLICK:
        if (playing) {
            stop_requested = true;
        } else if (selected == VOLUME_ITEM) {
            int v = volume_steps[0];
            for (int i = 0; i < (int)sizeof(volume_steps); i++) {
                if (volume_steps[i] > settings_volume()) {
                    v = volume_steps[i];
                    break;
                }
            }
            settings_set_volume(v);  // the same volume as in the Settings app
            settings_save();
        } else {
            job_t job = { .sound = selected };
            xQueueSend(play_q, &job, 0);
            playing = true;  // show it right away; the task confirms
        }
        break;
    default:
        return;
    }
    refresh();
}

void sounds_init(void)
{
    play_q = xQueueCreate(1, sizeof(job_t));
    BaseType_t ok = xTaskCreateWithCaps(sound_task, "sounds", 16 * 1024, NULL, 5, NULL, MALLOC_CAP_SPIRAM);
    assert(ok == pdPASS);
}

const app_t app_sounds = {
    .name = "Sounds",
    .icon = ICON_SPEAKER,
    .color = 0x8E24AA,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};

static bool same_name(const char *a, const char *b)
{
    while (*a || *b) {
        while (*a == ' ' || *a == '-' || *a == '_') a++;
        while (*b == ' ' || *b == '-' || *b == '_') b++;
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        if (*a) a++;
        if (*b) b++;
    }
    return true;
}

bool sounds_play_named(const char *name)
{
    if (name == NULL || recorder_busy() || radio_playing()) {
        return false;  // notifications do not interrupt the radio
    }
    for (int i = 0; i < SOUND_COUNT; i++) {
        if (same_name(name, sounds[i].name)) {
            job_t job = { .sound = i };
            return xQueueSend(play_q, &job, 0) == pdTRUE;
        }
    }
    ESP_LOGW(TAG, "No sound named \"%s\"", name);
    return false;
}

bool sounds_play_now(const char *name)
{
    if (playing_game) {
        stop_requested = true;
    }
    return sounds_play_named(name);
}

static bool play_buffer(job_t job)
{
    if (job.pcm == NULL || recorder_busy()) {
        return false;
    }
    if (playing) {
        stop_requested = true;  // a new voice message cuts off whatever is playing
    }
    job.sound = -1;
    pcm_queued = job.pcm;  // counts as in use from now, not only once it starts
    if (xQueueSend(play_q, &job, pdMS_TO_TICKS(500)) != pdTRUE) {
        pcm_queued = NULL;
        return false;
    }
    return true;
}

bool sounds_play_pcm(const int16_t *pcm, size_t samples, int rate)
{
    return samples > 0 && play_buffer((job_t){ .pcm = pcm, .samples = samples, .rate = rate });
}

bool sounds_play_aac(const void *aac, size_t len)
{
    return len > 0 && play_buffer((job_t){ .pcm = aac, .aac_len = len });
}

bool sounds_pcm_in_use(const void *pcm)
{
    return pcm != NULL && (pcm == pcm_playing || pcm == pcm_queued);
}

void sounds_play_alarm(void)
{
    for (int i = 0; !playing && i < SOUND_COUNT; i++) {
        if (sounds[i].count == 0) {
            job_t job = { .sound = i, .alarm = true, .min_volume = 80 };
            xQueueSend(play_q, &job, 0);
            return;
        }
    }
}

void sounds_play_timer(void)
{
    for (int i = 0; !playing && i < SOUND_COUNT; i++) {
        if (strcmp(sounds[i].name, "Timer done") == 0) {
            job_t job = { .sound = i, .min_volume = 70 };
            xQueueSend(play_q, &job, 0);
            return;
        }
    }
}

bool sounds_playing(void)
{
    return playing || sounds_clip_active();
}

bool sounds_clip_active(void)
{
    return pcm_playing != NULL || pcm_queued != NULL;
}

void sounds_stop(void)
{
    stop_requested = true;
    job_t waiting;
    if (xQueueReceive(play_q, &waiting, 0) == pdTRUE && waiting.pcm == pcm_queued) {
        pcm_queued = NULL;  // it had not started yet, now it will not
    }
}
