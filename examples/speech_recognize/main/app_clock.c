// Clock: digital numbers only. Turn the knob to move between four pages.
//
//   Clock      white. Click switches between 12 and 24 hour time.
//   Alarm      for next to the bed: dim red on black. Click to set the alarm
//              (hour, minute, on or off), hold to turn it on or off.
//   Stopwatch  click to start and stop, hold to reset. Keeps running while
//              other pages or apps are open.
//   Timer      counts down. Click to start and pause. Hold to set it, or to
//              reset it once it has started.
//
// The alarm and timer are in alarm.c and countdown.c, and ring whatever app is
// open.

#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "alarm.h"
#include "app.h"
#include "apps.h"
#include "countdown.h"
#include "seg.h"
#include "settings.h"

#define RED           lv_color_hex(0xFF0000)
#define RED_DIM       lv_color_hex(0x900000)
#define NIGHT_SCREEN  (10)     // percent, for the alarm page
#define HINT_US       (6000000)  // how long hints stay up, so the room stays dark

typedef enum { PAGE_CLOCK, PAGE_ALARM, PAGE_STOPWATCH, PAGE_TIMER, PAGE_COUNT } page_t;
typedef enum {
    EDIT_NONE,
    EDIT_HOUR, EDIT_MINUTE, EDIT_ON,   // the alarm
    EDIT_TIMER_MIN, EDIT_TIMER_SEC,    // the timer
} edit_t;

static bool open;
static page_t page;
static edit_t edit;
static int edit_minutes;       // the alarm being set, minutes after midnight
static bool edit_on;
static int edit_seconds;       // the timer being set
static int64_t last_input_us;
static lv_obj_t *big, *seconds, *watch, *top, *below, *hint, *exit_hint;
static lv_timer_t *timer;

/* ---------- stopwatch ---------- */

static int64_t sw_total_us, sw_started_us;  // started is 0 while stopped

int64_t stopwatch_us(void)
{
    return sw_total_us + (sw_started_us ? esp_timer_get_time() - sw_started_us : 0);
}

static void stopwatch_toggle(void)
{
    int64_t now = esp_timer_get_time();
    if (sw_started_us) {
        sw_total_us += now - sw_started_us;
        sw_started_us = 0;
    } else {
        sw_started_us = now;
    }
}

/* ---------- drawing ---------- */

void clock_apply_brightness(void)
{
    if (alarm_ringing() || countdown_ringing()) {
        return;
    }
    bool night = open && page == PAGE_ALARM;
    bsp_lcd_brightness_set(night ? LV_MIN(settings_screen(), NIGHT_SCREEN) : settings_screen());
}

static void alarm_text(char *buf, size_t n)
{
    char t[8];
    const char *suffix;
    time_t snooze = alarm_snoozed_until();
    if (snooze) {
        struct tm s;
        localtime_r(&snooze, &s);
        clock_format(s.tm_hour, s.tm_min, t, sizeof(t), &suffix);
        snprintf(buf, n, "Snoozing until %s %s", t, suffix);
    } else if (settings_alarm_on()) {
        clock_format(settings_alarm_minutes() / 60, settings_alarm_minutes() % 60, t, sizeof(t), &suffix);
        snprintf(buf, n, "Alarm %s %s", t, suffix);
    } else {
        snprintf(buf, n, "Alarm off");
    }
}

static void set_label(lv_obj_t *l, const char *text, lv_color_t color)
{
    if (strcmp(lv_label_get_text(l), text) != 0) {
        lv_label_set_text(l, text);
    }
    if (lv_obj_get_style_text_color(l, 0).full != color.full) {
        lv_obj_set_style_text_color(l, color, 0);  // always redraws, so only when it differs
    }
}

// Blinks the part being set, but keeps it lit while it is being turned.
static void blink(char *show)
{
    int64_t since = esp_timer_get_time() - last_input_us;
    if (since > 600000 && (since / 400000) % 2) {
        bool left = edit == EDIT_HOUR || edit == EDIT_TIMER_MIN;
        bool right = edit == EDIT_MINUTE || edit == EDIT_TIMER_SEC;
        char *colon = strchr(show, ':');
        for (char *c = show; *c; c++) {
            if ((left && c < colon) || (right && c > colon)) {
                *c = ' ';
            }
        }
    }
}

static void draw_timer(bool hints)
{
    char t[16];
    bool editing = edit != EDIT_NONE, running = countdown_running(), fresh = countdown_fresh();
    int s = editing ? edit_seconds : (int)((countdown_left_ms() + 999) / 1000);
    snprintf(t, sizeof(t), "%02d:%02d", s / 60 % 100, s % 60);
    if (editing) {
        blink(t);
    }
    seg_set(big, "", COLOR_TEXT);
    seg_set(seconds, "", COLOR_TEXT);
    seg_set(watch, t, editing ? COLOR_AMBER : (running ? COLOR_GREEN : COLOR_TEXT));
    set_label(top, editing ? (edit == EDIT_TIMER_MIN ? "Set the minutes" : "Set the seconds") : "Timer", COLOR_DIM);
    set_label(below, !editing && !running && !fresh ? "Paused" : "", COLOR_DIM);
    const char *h = "";
    if (edit == EDIT_TIMER_MIN) {
        h = "Turn to change, click for next";
    } else if (edit == EDIT_TIMER_SEC) {
        h = "Turn to change, click to start";
    } else if (hints) {
        h = fresh ? "Click to start, hold to set" : (running ? "Click to pause, hold to reset" : "Click to go on, hold to reset");
    }
    set_label(hint, h, COLOR_DIM);
}

static void draw_edit(void)
{
    char t[8], show[8];
    const char *suffix;
    clock_format(edit_minutes / 60, edit_minutes % 60, t, sizeof(t), &suffix);
    strlcpy(show, t, sizeof(show));
    blink(show);
    seg_set(big, show, edit == EDIT_ON && !edit_on ? RED_DIM : RED);
    seg_set(seconds, "", RED);
    set_label(top, edit == EDIT_HOUR ? "Set the hour" : (edit == EDIT_MINUTE ? "Set the minutes" : "Alarm on or off"), RED);
    set_label(below, edit == EDIT_ON ? (edit_on ? "On" : "Off") : suffix, RED);
    set_label(hint, edit == EDIT_ON ? "Turn to change, click to save" : "Turn to change, click for next", RED_DIM);
}

static void draw(void)
{
    if (page == PAGE_ALARM && edit != EDIT_NONE) {
        set_label(exit_hint, "", RED_DIM);
        draw_edit();
        return;
    }
    bool hints = esp_timer_get_time() - last_input_us < HINT_US;
    set_label(exit_hint, hints ? EXIT_HINT : "", page == PAGE_ALARM ? RED_DIM : COLOR_DIM);

    if (page == PAGE_TIMER) {
        draw_timer(hints);
        return;
    }
    if (page == PAGE_STOPWATCH) {
        int64_t ms = stopwatch_us() / 1000;
        int s = (int)(ms / 1000);
        char t[40];
        if (s < 3600) {
            snprintf(t, sizeof(t), "%02d:%02d.%d", s / 60, s % 60, (int)(ms / 100 % 10));
        } else {
            snprintf(t, sizeof(t), "%d:%02d:%02d", s / 3600 % 100, s / 60 % 60, s % 60);
        }
        seg_set(big, "", COLOR_TEXT);
        seg_set(seconds, "", COLOR_TEXT);
        seg_set(watch, t, sw_started_us ? COLOR_GREEN : COLOR_TEXT);
        set_label(top, "Stopwatch", COLOR_DIM);
        set_label(below, "", COLOR_DIM);
        set_label(hint, hints ? (sw_started_us ? "Click to stop, hold to reset" : "Click to start, hold to reset") : "", COLOR_DIM);
        return;
    }

    seg_set(watch, "", COLOR_TEXT);
    struct tm now;
    bool valid = clock_local(&now);
    char t[8] = "--:--", info[48];
    const char *suffix = "";
    if (valid) {
        clock_format(now.tm_hour, now.tm_min, t, sizeof(t), &suffix);
    }
    alarm_text(info, sizeof(info));

    if (page == PAGE_ALARM) {
        seg_set(big, t, RED);
        seg_set(seconds, "", RED);
        set_label(top, suffix, RED_DIM);
        set_label(below, info, RED_DIM);
        set_label(hint, !hints ? "" : (alarm_snoozed_until() ? "Hold to cancel the snooze" : "Click to set, hold for on or off"), RED_DIM);
    } else {
        char date[48] = "Waiting for the time from Wi-Fi", secs[12] = "";
        if (valid) {
            strftime(date, sizeof(date), "%A, %B %d", &now);
            snprintf(secs, sizeof(secs), "%02d", now.tm_sec);
        }
        seg_set(big, t, COLOR_TEXT);
        seg_set(seconds, secs, COLOR_DIM);
        set_label(top, settings_alarm_on() || alarm_snoozed_until() ? info : suffix, COLOR_DIM);
        set_label(below, "", COLOR_DIM);
        // The date shares the bottom line with the hint.
        set_label(hint, hints && valid ? "Turn for alarm and timers" : date, COLOR_DIM);
    }
}

static void timer_cb(lv_timer_t *t)
{
    draw();
}

static lv_obj_t *text(lv_obj_t *scr, int y)
{
    lv_obj_t *l = lv_label_create(scr);
    lv_obj_set_style_text_font(l, FONT_BODY, 0);
    lv_label_set_text(l, "");
    lv_obj_align(l, LV_ALIGN_CENTER, 0, y);
    return l;
}

static void enter(lv_obj_t *scr)
{
    edit = EDIT_NONE;
    last_input_us = esp_timer_get_time();
    big = seg_create(scr, 120);
    lv_obj_align(big, LV_ALIGN_CENTER, 0, -25);
    seconds = seg_create(scr, 48);
    lv_obj_align(seconds, LV_ALIGN_CENTER, 0, 78);
    watch = seg_create(scr, 84);
    lv_obj_align(watch, LV_ALIGN_CENTER, 0, -10);
    top = text(scr, -125);
    below = text(scr, 72);
    hint = text(scr, 130);
    exit_hint = text(scr, 158);
    lv_obj_set_style_text_font(exit_hint, LV_FONT_DEFAULT, 0);
    open = true;
    clock_apply_brightness();
    draw();
    timer = lv_timer_create(timer_cb, 50, NULL);
}

static void leave(void)
{
    open = false;
    lv_timer_del(timer);
    clock_apply_brightness();
}

/* ---------- input ---------- */

// Turning quickly moves minutes by five, so setting them is not sixty clicks.
static int turn_step(int64_t since_last_us)
{
    return (edit == EDIT_MINUTE || edit == EDIT_TIMER_MIN || edit == EDIT_TIMER_SEC) && since_last_us < 70000 ? 5 : 1;
}

static void edit_timer_input(input_event_t ev, int d, int64_t since_last_us)
{
    int minute = edit_seconds / 60, second = edit_seconds % 60;
    if (d && edit == EDIT_TIMER_MIN) {
        minute = (minute + d * turn_step(since_last_us) + 100) % 100;
    } else if (d) {
        second = (second + d * turn_step(since_last_us) + 60) % 60;
    } else if (ev == INPUT_CLICK && edit == EDIT_TIMER_MIN) {
        edit = EDIT_TIMER_SEC;
    } else if (ev == INPUT_CLICK && edit_seconds == 0) {
        edit = EDIT_TIMER_MIN;  // nothing to count down from yet
    } else if (ev == INPUT_CLICK) {
        edit = EDIT_NONE;
        countdown_set(edit_seconds);
        countdown_toggle();
    }
    edit_seconds = minute * 60 + second;
}

static void edit_input(input_event_t ev, int64_t since_last_us)
{
    int d = ev == INPUT_ROTATE_RIGHT ? 1 : (ev == INPUT_ROTATE_LEFT ? -1 : 0);
    if (edit == EDIT_TIMER_MIN || edit == EDIT_TIMER_SEC) {
        edit_timer_input(ev, d, since_last_us);
        return;
    }
    if (d) {
        int hour = edit_minutes / 60, minute = edit_minutes % 60;
        if (edit == EDIT_HOUR) {
            hour = (hour + d + 24) % 24;
        } else if (edit == EDIT_MINUTE) {
            minute = (minute + d * turn_step(since_last_us) + 60) % 60;
        } else {
            edit_on = !edit_on;
        }
        edit_minutes = hour * 60 + minute;
    } else if (ev == INPUT_CLICK && edit == EDIT_ON) {
        settings_set_alarm(edit_on, edit_minutes);
        settings_save();
        alarm_changed();
        edit = EDIT_NONE;
    } else if (ev == INPUT_CLICK) {
        edit++;
    }
}

static void on_input(input_event_t ev)
{
    int64_t now = esp_timer_get_time(), since = now - last_input_us;
    last_input_us = now;

    if (edit != EDIT_NONE) {
        edit_input(ev, since);
    } else if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        page = (page + (ev == INPUT_ROTATE_RIGHT ? 1 : PAGE_COUNT - 1)) % PAGE_COUNT;
        clock_apply_brightness();
    } else if (page == PAGE_CLOCK && ev == INPUT_CLICK) {
        settings_set_clock_24h(!settings_clock_24h());
        settings_save();
    } else if (page == PAGE_ALARM && ev == INPUT_CLICK) {
        edit = EDIT_HOUR;
        edit_minutes = settings_alarm_minutes();
        edit_on = true;  // setting an alarm nearly always means wanting it on
    } else if (page == PAGE_ALARM && ev == INPUT_LONG_PRESS) {
        if (alarm_snoozed_until()) {
            alarm_cancel_snooze();
        } else {
            settings_set_alarm(!settings_alarm_on(), settings_alarm_minutes());
            settings_save();
            alarm_changed();
        }
    } else if (page == PAGE_STOPWATCH && ev == INPUT_CLICK) {
        stopwatch_toggle();
    } else if (page == PAGE_STOPWATCH && ev == INPUT_LONG_PRESS) {
        sw_total_us = sw_started_us = 0;
    } else if (page == PAGE_TIMER && ev == INPUT_CLICK) {
        countdown_toggle();
    } else if (page == PAGE_TIMER && ev == INPUT_LONG_PRESS && countdown_fresh()) {
        edit = EDIT_TIMER_MIN;
        edit_seconds = settings_timer_seconds();
    } else if (page == PAGE_TIMER && ev == INPUT_LONG_PRESS) {
        countdown_reset();
    }
    draw();
}

const app_t app_clock = {
    .name = "Clock",
    .icon = ICON_CLOCK,
    .color = 0xFF1744,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
