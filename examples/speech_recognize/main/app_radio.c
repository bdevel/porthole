// Radio: internet radio stations, from radio.txt on the SD card (see radio.h).
//
//   stopped: turn to choose a station, click to play
//   playing: turn for volume, click to stop
//
// The radio keeps playing when you leave the app. While it plays, the screen
// turns off after a minute (see screen.c).

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "radio.h"
#include "settings.h"

#define ACCENT lv_color_hex(0xF4511E)

static int sel;
static lv_obj_t *battery, *icon, *name, *about, *status, *now, *dots, *hint;
static lv_timer_t *tick;
static int volume_shown_ticks;  // show "Volume 75" for a moment after a change

static void draw(void)
{
    const radio_station_t *st = &radio_stations[sel];
    bool playing = radio_playing() && radio_station() == sel;
    lv_label_set_text(name, st->name);
    lv_label_set_text(about, st->about);

    const char *s;
    switch (playing ? radio_state() : RADIO_STOPPED) {
    case RADIO_CONNECTING: s = "Connecting"; break;
    case RADIO_BUFFERING:  s = "Buffering"; break;
    case RADIO_PLAYING:    s = "Playing"; break;
    case RADIO_ERROR:      s = "Can't connect, retrying"; break;
    default:               s = radio_playing() ? "Another station is playing" : "Click to play"; break;
    }
    if (volume_shown_ticks > 0) {
        lv_label_set_text_fmt(status, "Volume %d", settings_volume());
    } else {
        lv_label_set_text(status, s);
    }
    lv_obj_set_style_text_color(status, playing ? ACCENT : COLOR_DIM, 0);

    char t[128] = "";
    if (playing) {
        radio_title(t, sizeof(t));
    }
    lv_label_set_text(now, t);

    char d[48] = "";
    if (radio_station_count > 10) {
        snprintf(d, sizeof(d), "%d of %d", sel + 1, radio_station_count);
    } else {
        for (int i = 0; i < radio_station_count; i++) {
            strcat(d, i == sel ? LV_SYMBOL_BULLET " " : "- ");
        }
    }
    lv_label_set_text(dots, d);
    lv_label_set_text(hint, playing ? "Turn for volume, click to stop\n" EXIT_HINT
                                    : "Turn to choose, click to play\n" EXIT_HINT);
    icon_obj_set(icon, ICON_RADIO, playing ? ACCENT : COLOR_TEXT, 100);

    char b[64];
    app_status_text(b, sizeof(b));
    if (strcmp(lv_label_get_text(battery), b) != 0) {
        lv_label_set_text(battery, b);
    }
}

static void tick_cb(lv_timer_t *t)
{
    if (volume_shown_ticks > 0) {
        volume_shown_ticks--;
    }
    draw();
}

static lv_obj_t *centred_label(lv_obj_t *scr, const lv_font_t *font, lv_color_t color, int y, int width)
{
    lv_obj_t *l = lv_label_create(scr);
    if (font) {
        lv_obj_set_style_text_font(l, font, 0);
    }
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_width(l, width);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, y);
    return l;
}

static void enter(lv_obj_t *scr)
{
    sel = radio_station();
    volume_shown_ticks = 0;
    battery = centred_label(scr, FONT_BODY, COLOR_DIM, -172, 200);
    icon = icon_obj_create(scr, 110, ICON_RADIO, COLOR_TEXT);
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -100);
    name = centred_label(scr, FONT_TITLE, COLOR_TEXT, -28, 320);
    about = centred_label(scr, FONT_BODY, COLOR_DIM, 8, 320);
    status = centred_label(scr, FONT_BODY, COLOR_DIM, 48, 320);
    now = centred_label(scr, FONT_BODY, COLOR_TEXT, 88, 300);  // a font with accents, for names
    lv_label_set_long_mode(now, LV_LABEL_LONG_DOT);
    lv_obj_set_height(now, 2 * lv_font_get_line_height(FONT_BODY));  // two lines
    dots = centred_label(scr, NULL, COLOR_DIM, 124, 200);
    hint = centred_label(scr, NULL, COLOR_DIM, 158, 300);
    draw();
    tick = lv_timer_create(tick_cb, 500, NULL);
}

static void leave(void)
{
    lv_timer_del(tick);
    settings_save();  // volume changes made here
}

static void on_input(input_event_t ev)
{
    bool playing = radio_playing() && radio_station() == sel;
    int d = ev == INPUT_ROTATE_RIGHT ? 1 : (ev == INPUT_ROTATE_LEFT ? -1 : 0);
    if (d && playing) {
        settings_set_volume(settings_volume() + d * 5);
        radio_volume_changed();  // never touch the codec from the UI task, see radio.h
        volume_shown_ticks = 3;
    } else if (d) {
        sel = (sel + d + radio_station_count) % radio_station_count;
    } else if (ev == INPUT_CLICK) {
        if (playing) {
            radio_stop();
        } else {
            radio_play(sel);  // also switches away from another station
        }
    }
    draw();
}

const app_t app_radio = {
    .name = "Radio",
    .icon = ICON_RADIO,
    .color = 0xF4511E,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
