#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "messages.h"

// Messages on the SD card, one file each: /sdcard/msgs/Mnnnnnnn.MSG holds this
// record, then the thumbnail (px_w * px_h * 2 bytes), then the audio (aac_len
// bytes of AAC, or pcm_samples * 2 bytes), then the original picture as a JPEG
// (whatever is left; older files have none). It is over 6 KB, so keep it off the
// stack. Fields up to title must not move: older files are still read.
typedef struct __attribute__((packed)) {
    int32_t id;
    uint8_t unread;
    uint8_t has_light;
    uint16_t px_w, px_h;    // 0 when there is no picture
    uint32_t light;
    uint32_t pcm_samples;   // 0 when there is no audio
    int32_t pcm_rate;
    int64_t epoch;          // when it arrived, 0 if the clock was not set yet
    char title[MSG_TITLE_LEN];
    char from[MSG_FROM_LEN];
    uint32_t aac_len;       // not 0: the audio is AAC
    char text[MSG_TEXT_LEN];
} msg_record_t;

// Starts the background task. Call once the SD card is mounted (or not: with
// no card everything here does nothing and returns false).
void msg_store_init(void);

// Fills ids with the newest messages, newest first, and returns how many.
// Deletes older files beyond max, and leftovers from interrupted writes.
int msg_store_list(int *ids, int max);

// Writes a message. Slow for long audio, so never call it with LVGL locked.
bool msg_store_save(const msg_record_t *r, const uint8_t *px, const int16_t *pcm, const uint8_t *jpg, size_t jpg_len);

// Reads a message. With px not NULL, also reads its thumbnail into a new PSRAM
// buffer (*px is NULL if it has none).
bool msg_store_load(int id, msg_record_t *r, uint8_t **px);

// These return at once and do the work on the background task.
void msg_store_mark_read(int id);
void msg_store_delete(int id);
void msg_store_play(int id);   // loads the audio and plays it
// Loads the picture and passes it to the callback, on the background task. It
// is the original JPEG, with w and h 0, or for older messages the thumbnail's
// pixels. The callback frees data, which is NULL if it could not be loaded.
typedef void (*msg_picture_cb_t)(int id, uint8_t *data, size_t len, int w, int h);
void msg_store_open_picture(int id, msg_picture_cb_t cb);
void msg_store_cancel_picture(void);
// Forgets a msg_store_play() that is still loading.
void msg_store_cancel_play(void);
bool msg_store_loading(void);
