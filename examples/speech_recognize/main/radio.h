#pragma once

#include <stdbool.h>

// Internet radio: streams MP3 over HTTP and plays it, in the background.

typedef enum {
    RADIO_STOPPED,
    RADIO_CONNECTING,
    RADIO_BUFFERING,
    RADIO_PLAYING,
    RADIO_ERROR,      // could not connect, retrying
} radio_state_t;

// The stations come from radio.txt on the SD card, one per line. If there is
// no such file, radio_init() writes one with the built in stations, to edit.
typedef struct {
    char name[32];
    char about[64];
    char url[224];
} radio_station_t;

extern const radio_station_t *radio_stations;
extern int radio_station_count;

void radio_init(void);  // after the SD card is mounted

void radio_play(int station);
void radio_stop(void);
// Stops and waits (up to a second) until the speaker is free for something else.
void radio_stop_and_wait(void);

bool radio_playing(void);           // connecting, buffering or playing
radio_state_t radio_state(void);
int radio_station(void);            // the one playing or last played
// The song or show the station says is on, or "". Copy it, it changes.
void radio_title(char *buf, int len);

// Applies settings_volume() to the stream that is playing. Only sets a flag:
// the play task changes the codec itself, because it holds the codec lock
// almost all the time and a caller waiting on it would freeze.
void radio_volume_changed(void);
