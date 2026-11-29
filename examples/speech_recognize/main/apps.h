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

// Background work each app needs before it is first opened.
void recorder_init(void);
void camera_init(void);
void sounds_init(void);
void messages_init(void);

// Puts the LED back to what unread messages want shown.
void messages_refresh_light(void);

// Plays a Sounds app entry by name, ignoring case, spaces and dashes
// ("chime", "Timer done", "low-battery"). Does nothing if the name is unknown
// or the recorder is using the speaker. Safe from any task.
bool sounds_play_named(const char *name);

// Plays mono 16 bit samples through the speaker at the Sounds volume. The
// buffer must stay valid until sounds_pcm_in_use() says it is no longer used.
bool sounds_play_pcm(const int16_t *pcm, size_t samples, int rate);
bool sounds_pcm_in_use(const void *pcm);
void sounds_stop(void);

// True while the recorder is recording or playing back.
bool recorder_busy(void);

// Where photos are saved, and how the camera and photos apps find them.
#define PHOTOS_DIR "/sdcard/photos"
