#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app.h"

// Set in app_main once the SD card is mounted at /sdcard.
extern bool sdcard_ok;

extern const app_t app_recorder;
extern const app_t app_camera;
extern const app_t app_photos;
extern const app_t app_sounds;
extern const app_t app_messages;
extern const app_t app_settings;
extern const app_t app_radio;
extern const app_t app_clock;
extern const app_t app_draw;
extern const app_t app_games;
extern const app_t app_translate;
extern const app_t app_books;
extern const app_t app_bluetooth;
extern const app_t app_lighthouse;
extern const app_t app_wifi;       // opened from Settings

// Background work each app needs before it is first opened.
void recorder_init(void);
void camera_init(void);
void sounds_init(void);
void messages_init(void);

// Sets the screen for the page the clock is on, or back to normal.
void clock_apply_brightness(void);
int64_t stopwatch_us(void);

// True while USB power is connected.
bool power_on_usb(void);

// For self tests: translate a recording as if it had just been made, and read
// the result. Returns whether there is a voice to play.
void translate_test(int direction, const uint8_t *clip, size_t len, bool silent);
bool translate_test_result(int direction, const char **heard, const char **translated, const char **error);

// For self tests, with Messages open and LVGL locked. The first selects a
// message with both voice and a picture, if there is one. The second opens the
// picture of a message that is only on the card.
bool messages_test_select_both(void);
void messages_test_open_picture(int id);
bool messages_picture_is_open(void);

// For uploads, safe from any task: whether this book is being read, and that
// there is a new one to list.
bool books_is_open(const char *id);
void books_changed(void);
// Whether a book is showing one word after another by itself. LVGL task only.
bool books_reading(void);
// For self tests: what Books is showing, and how many words come before this one.
void books_test_info(char *buf, size_t n, uint32_t *done);

// Puts the LED back to what unread messages want shown.
void messages_refresh_light(void);

// Plays a Sounds app entry by name, ignoring case, spaces and dashes
// ("chime", "Timer done", "low-battery"). Does nothing if the name is unknown
// or the recorder is using the speaker. Safe from any task.
bool sounds_play_named(const char *name);
bool sounds_play_now(const char *name);  // the same, but cuts off a game's sound that is still playing

// Plays mono 16 bit samples through the speaker at the Sounds volume. The
// buffer must stay valid until sounds_pcm_in_use() says it is no longer used.
bool sounds_play_pcm(const int16_t *pcm, size_t samples, int rate);
bool sounds_play_aac(const void *aac, size_t len);  // the same, for AAC (ADTS), decoded as it plays
bool sounds_pcm_in_use(const void *pcm);
bool sounds_clip_active(void);  // a clip or a stream is playing, or about to
bool sounds_playing(void);      // anything at all
void sounds_stop(void);
// Applies settings_volume() to what is playing now. Only sets a flag, as the
// play task changes the codec itself.
void sounds_volume_changed(void);
// Turns the volume up or down by d while something plays, saves it, and shows
// it for a moment over the screen. LVGL task only.
void sounds_turn_volume(int d);

// Plays audio that is still arriving, such as Gemini's voice, starting as soon
// as there is a little of it. Mono 16 bit samples at rate. Safe from any task.
typedef struct sounds_stream sounds_stream_t;
sounds_stream_t *sounds_stream_open(int rate);
void sounds_stream_write(sounds_stream_t *st, const int16_t *s, size_t n);
// Ends it. Returns a copy of all of it in PSRAM, to keep (free it with
// heap_caps_free), or NULL if there was none. It goes on playing to the end
// and then frees itself.
int16_t *sounds_stream_close(sounds_stream_t *st, size_t *samples);
// Plays the wake up sound until alarm_ringing() is false or sounds_stop(). It
// starts quiet and takes a minute to reach full volume (the speaker is at 80
// or more). Does nothing while any sound is playing, so it can be called over
// and over.
void sounds_play_alarm(void);
// Plays the timer sound once, at volume 70 or more, unless something is playing.
void sounds_play_timer(void);

// True while the recorder is recording or playing back.
bool recorder_busy(void);

// Where photos are saved, and how the camera and photos apps find them.
#define PHOTOS_DIR "/sdcard/photos"
#define PHOTO_NAME_LEN (16)
// Saves a JPEG as the next photo and fills in its file name. Not for two tasks
// at once.
bool photos_save(const void *jpg, size_t len, char name[PHOTO_NAME_LEN]);
