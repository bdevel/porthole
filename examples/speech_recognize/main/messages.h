#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MSG_TITLE_LEN   (100)
#define MSG_TEXT_LEN    (6000)  // about six minutes when spoken
#define MSG_FROM_LEN    (40)
#define ASK_QUESTION_LEN (300)
#define ASK_MAX_CHOICES (6)
#define ASK_CHOICE_LEN  (32)

// What a sender provides. messages_add() takes ownership of jpg and pcm.
typedef struct {
    char title[MSG_TITLE_LEN];
    char text[MSG_TEXT_LEN];
    char from[MSG_FROM_LEN];
    uint8_t *jpg;          // optional picture, in PSRAM. Shrunk, saved to the card and freed.
    size_t jpg_len;
    int16_t *pcm;          // optional audio in PSRAM: mono 16 bit samples, or AAC, see aac_len
    size_t aac_len;        // not 0: pcm really points at this many bytes of AAC (ADTS)
    size_t pcm_samples;    // how long it plays, for both kinds
    int pcm_rate;
    bool no_autoplay;      // audio waits for a click and the message plays its sound
    bool has_light;
    uint32_t light;        // 0xRRGGBB, the LED shows it until the message is read
} message_in_t;

// Adds a message and announces it: plays its audio if it has some, otherwise
// its sound (a Sounds app name, NULL for the default, or "none"), and shows a
// banner over whatever app is open. Safe from any task. Returns the id.
int messages_add(message_in_t *m, const char *sound);

// For a voice that plays as it arrives: marks message id as the one playing
// (so clicking it stops the voice), and later gives it the whole voice to keep
// (it takes ownership of pcm). Safe from any task.
void messages_voice_playing(int id);
void messages_attach_voice(int id, int16_t *pcm, size_t samples, int rate);

int messages_unread(void);
int messages_count(void);

// Asks a question on screen. Returns false if a question is already showing.
// The answer arrives through ask_wait().
bool ask_show(const char *question, char choices[][ASK_CHOICE_LEN], int count, const char *sound);

bool ask_is_open(void);

// Waits for the answer: the choice index, -1 if dismissed, -2 on timeout
// (the question is taken off screen).
int ask_wait(int timeout_ms);
