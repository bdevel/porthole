#pragma once

#include <stdbool.h>
#include <stdint.h>

// User settings, kept in /sdcard/settings.txt (the flash near the factory
// data is off limits, see partitions.csv). Without an SD card they still work,
// but reset at every start.

void settings_load(void);   // call once the SD card is mounted
void settings_save(void);

int settings_volume(void);        // speaker volume, 0 to 100
void settings_set_volume(int v);

int settings_light(void);         // LED brightness, 0 (off) to 100 percent
void settings_set_light(int percent);

int settings_screen(void);        // display backlight, 5 to 100 percent
void settings_set_screen(int percent);

bool settings_clock_24h(void);
void settings_set_clock_24h(bool on);
bool settings_alarm_on(void);
int settings_alarm_minutes(void);   // after midnight, local time
void settings_set_alarm(bool on, int minutes);
int settings_timer_seconds(void);   // what the countdown timer is set to
void settings_set_timer_seconds(int seconds);
int settings_drive_best(void);      // best score in Night Drive
void settings_set_drive_best(int score);
int settings_pairs_best(void);      // fewest tries in Animal Pairs, 0 if none yet
void settings_set_pairs_best(int tries);
int settings_herd_best(void);       // best score in Sheepdog
void settings_set_herd_best(int score);
int settings_nectar_best(void);     // best score in Hummingbird
void settings_set_nectar_best(int score);
int settings_geode_best(void);      // best score in Geode
void settings_set_geode_best(int score);
bool settings_book_scroll(void);    // reading by scrolling, not one word at a time
void settings_set_book_scroll(bool scroll);
int settings_book_wpm(void);        // reading speed, in words a minute
void settings_set_book_wpm(int wpm);
bool settings_rtc_set(void);        // this firmware has set the clock chip
void settings_set_rtc_set(bool set);

// Gemini speaks in its female voice instead of its male one.
bool settings_voice_female(void);
void settings_set_voice_female(bool female);

// Hold to talk and Translate use the Mac even when there is a Gemini key.
bool settings_voice_mac(void);
void settings_set_voice_mac(bool mac);

// Where to send voice from the Watcher (http://mac:8787/voice), set by
// `watcher listen` on the computer. "" when nothing is listening.
const char *settings_listener(void);
void settings_set_listener(const char *url);
// Seconds since the listener last checked in, or -1 if never.
int settings_listener_age(void);

// Shows a colour on the LED, scaled by the brightness setting. 0 turns it off.
void led_show(uint32_t rgb);
