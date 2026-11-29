#pragma once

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

int settings_screen(void);        // display backlight, 10 to 100 percent
void settings_set_screen(int percent);

// Where to send voice from the Watcher (http://mac:8787/voice), set by
// `watcher listen` on the computer. "" when nothing is listening.
const char *settings_listener(void);
void settings_set_listener(const char *url);
// Seconds since the listener last checked in, or -1 if never.
int settings_listener_age(void);

// Shows a colour on the LED, scaled by the brightness setting. 0 turns it off.
void led_show(uint32_t rgb);
