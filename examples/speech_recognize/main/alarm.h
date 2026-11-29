#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// The time of day and the alarm. Runs in the background, whatever app is open.
//
// The time comes from the network and is copied to the battery backed clock
// chip, so the clock and alarm still work after a restart without Wi-Fi.

#define ALARM_SNOOZE_MIN (9)

void alarm_init(void);       // after settings_load() and the display, before messages_init()
void alarm_time_synced(void);  // the network has just set the time

// The local time. False until the time is known.
bool clock_local(struct tm *out);
// "7:05" or "07:05", and "AM", "PM" or "" to go with it, as the setting says.
void clock_format(int hour, int minute, char *buf, size_t n, const char **suffix);

// "Nov 28, 3:42 PM", or with the year "Nov 28, 2026, 3:42 PM". For files saved
// before the clock was set it returns false and leaves buf empty.
bool clock_stamp(time_t when, bool year, char *buf, size_t n);

bool alarm_ringing(void);
time_t alarm_snoozed_until(void);  // 0 when it is not snoozing
void alarm_cancel_snooze(void);
void alarm_changed(void);          // call after changing the alarm settings

// For self tests: end the snooze now. Needs LVGL locked.
void alarm_end_snooze(void);
