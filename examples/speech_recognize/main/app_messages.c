// Messages: an inbox that anything on the network can send to (see api.c).
//
//  - New messages pop up as a banner over any app. Click the banner to open.
//  - The app is a vertical feed, newest at the top. Turn clockwise to go down
//    (older), anticlockwise to go up. A message taller than the screen scrolls
//    through before moving on. Click plays a voice message or opens a picture
//    (with both, it asks which). Hold to talk: the recording goes to the Mac
//    running `watcher listen` (see voice.c).
//  - A question (POST /ask) takes over the screen until it is answered: turn to
//    choose, click to answer, double click to dismiss.
//
// Pictures are shrunk to a thumbnail once, when they arrive, so scrolling never
// decodes anything. The original stays on the SD card for the full screen view. The store is only touched with LVGL locked, which also
// keeps it consistent with the screens that show it.

#include <stdio.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "sensecap-watcher.h"
#include "alarm.h"
#include "app.h"
#include "apps.h"
#include "radio.h"
#include "menu.h"
#include "messages.h"
#include "msg_store.h"
#include "net.h"
#include "jpeg_util.h"
#include "audio_fx.h"
#include "settings.h"
#include "voice.h"

static const char *TAG = "messages";

#define MAX_MESSAGES  (20)
#define MAX_PICTURES  (10)    // older messages keep their text but drop the picture
#define MAX_AUDIO     (5)     // likewise for voice
#define THUMB_W       (296)   // fits inside a card
#define THUMB_H       (296)
#define CARD_W        (330)
#define CARD_PAD      (16)
#define CARD_BORDER   (3)
#define TEXT_W        (CARD_W - 2 * (CARD_PAD + CARD_BORDER))
#define VIEW_MAX      (2 * DRV_LCD_H_RES)  // opened pictures are decoded no bigger than this
#define BANNER_MS     (6000)
#define STEP_PX       (110)   // how far one knob click scrolls inside a tall message
#define ACCENT        lv_color_hex(0x00ACC1)

typedef struct {
    int id;
    int64_t at_us;          // uptime when it arrived, 0 if loaded from the SD card
    int64_t epoch;          // clock time when it arrived, 0 if the clock was not set
    bool saved;             // it is on the SD card
    bool unread;
    char title[MSG_TITLE_LEN];
    char text[MSG_TEXT_LEN];
    char from[MSG_FROM_LEN];
    uint16_t *lines;        // where each line of text starts, see add_text()
    int line_count;
    uint8_t *px;            // thumbnail, RGB565 for LVGL, NULL if only on the SD card
    bool has_picture;
    lv_img_dsc_t img;
    int16_t *pcm;           // NULL when the audio is only on the SD card
    size_t aac_len;         // not 0: the audio is AAC, pcm points at its bytes
    size_t pcm_samples;     // 0 when there is no audio at all
    int pcm_rate;
    bool has_light;
    uint32_t light;
} message_t;

static message_t *store[MAX_MESSAGES];  // newest first
static int count, next_id = 1;
static int16_t *deferred_free[8];       // audio that was still playing when dropped

/* ---------- memory ---------- */

static void free_pcm(int16_t *pcm)
{
    if (pcm == NULL) {
        return;
    }
    if (!sounds_pcm_in_use(pcm)) {
        heap_caps_free(pcm);
        return;
    }
    for (int i = 0; i < 8; i++) {
        if (deferred_free[i] == NULL) {
            deferred_free[i] = pcm;
            return;
        }
    }
    ESP_LOGW(TAG, "Leaking audio that is still playing");
}

static void free_deferred(void)
{
    for (int i = 0; i < 8; i++) {
        if (deferred_free[i] && !sounds_pcm_in_use(deferred_free[i])) {
            heap_caps_free(deferred_free[i]);
            deferred_free[i] = NULL;
        }
    }
}

static void free_message(message_t *m)
{
    heap_caps_free(m->lines);
    heap_caps_free(m->px);
    free_pcm(m->pcm);
    heap_caps_free(m);
}

// Keeps memory bounded: only the newest few messages keep pictures and audio.
static void enforce_caps(void)
{
    int pictures = 0, audio = 0;
    for (int i = 0; i < count; i++) {
        message_t *m = store[i];
        if (m->px && ++pictures > MAX_PICTURES) {
            heap_caps_free(m->px);
            m->px = NULL;
        }
        if (m->pcm && ++audio > MAX_AUDIO) {
            free_pcm(m->pcm);
            m->pcm = NULL;
        }
    }
}

static void play_clip(const int16_t *pcm, size_t aac_len, size_t samples, int rate)
{
    if (aac_len) {
        sounds_play_aac(pcm, aac_len);
    } else {
        sounds_play_pcm(pcm, samples, rate);
    }
}

static int playing_id;        // the message whose audio was started last
static int playing_at_press;  // what was playing when the knob went down, or 0

// The message being played or loaded, 0 for none.
static int now_playing(void)
{
    return sounds_clip_active() || msg_store_loading() ? playing_id : 0;
}

static void stop_playing(void)
{
    if (now_playing()) {
        msg_store_cancel_play();
        sounds_stop();
    }
}

/* ---------- LED ---------- */

static void update_light(void)
{
    for (int i = 0; i < count; i++) {
        if (store[i]->unread && store[i]->has_light) {
            led_show(store[i]->light);
            return;
        }
    }
    led_show(0);
}

void messages_refresh_light(void)
{
    lvgl_port_lock(0);
    update_light();
    lvgl_port_unlock();
}

/* ---------- the feed ---------- */

static bool ui_alive;
static int sel;
static lv_obj_t *screen, *feed, *counter;
static lv_obj_t *cards[MAX_MESSAGES];
static lv_obj_t *ages[MAX_MESSAGES];
static lv_obj_t *voices[MAX_MESSAGES];  // the line about the audio, NULL if none
static int voice_shown;                  // which message says it is playing
static lv_timer_t *age_timer, *voice_timer;

static int64_t clock_now(void)
{
    time_t now = time(NULL);
    return now > 1700000000 ? now : 0;  // 0 until NTP has set the clock
}

static void ago(char *buf, size_t n, const message_t *m)
{
    int64_t now = clock_now();
    int64_t s = -1;
    if (m->at_us) {
        s = (esp_timer_get_time() - m->at_us) / 1000000;
    } else if (m->epoch && now) {
        s = now > m->epoch ? now - m->epoch : 0;
    }
    if (s < 0) {
        snprintf(buf, n, "earlier");  // from before a restart, with no clock to go by
    } else if (s < 60) {
        snprintf(buf, n, "just now");
    } else if (s < 3600) {
        snprintf(buf, n, "%d min ago", (int)(s / 60));
    } else if (s < 86400) {
        snprintf(buf, n, "%d h ago", (int)(s / 3600));
    } else {
        snprintf(buf, n, "%d days ago", (int)(s / 86400));
    }
}

static void set_age(int i)
{
    char when[24];
    ago(when, sizeof(when), store[i]);
    if (store[i]->from[0]) {
        lv_label_set_text_fmt(ages[i], "%s  " LV_SYMBOL_BULLET "  %s", store[i]->from, when);
    } else {
        lv_label_set_text(ages[i], when);
    }
}

static void age_tick(lv_timer_t *t)
{
    for (int i = 0; i < count; i++) {
        set_age(i);
    }
}

static bool has_voice(const message_t *m)
{
    return m->pcm || (m->saved && m->pcm_samples);
}

static bool has_picture(const message_t *m)
{
    return m->px || (m->saved && m->has_picture);
}

static void set_voice_text(int i)
{
    if (voices[i]) {
        int s = (int)(store[i]->pcm_samples / store[i]->pcm_rate);
        bool on = store[i]->id == voice_shown;
        lv_label_set_text_fmt(voices[i], "%s  Voice, %d:%02d. %s", on ? LV_SYMBOL_STOP : LV_SYMBOL_PLAY, s / 60, s % 60,
                              on ? "Playing. Click to stop." : (has_picture(store[i]) ? "Click to choose." : "Click to play."));
    }
}

static void voice_tick(lv_timer_t *t)
{
    int now = now_playing();
    if (now != voice_shown) {
        voice_shown = now;
        for (int i = 0; i < count; i++) {
            set_voice_text(i);
        }
    }
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_color(l, color, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    if (font) {
        lv_obj_set_style_text_font(l, font, 0);
    }
    return l;
}

// Draws a message's text. A label would work through its text from the start,
// for every strip of the screen: six minutes of text took a second a frame.
// This knows where each line starts, so it only looks at the ones in the strip.
static void text_draw_cb(lv_event_t *e)
{
    const message_t *m = lv_event_get_user_data(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_area_t area;
    lv_obj_get_coords(lv_event_get_target(e), &area);
    int height = lv_font_get_line_height(FONT_BODY);
    int first = LV_MAX(ctx->clip_area->y1 - area.y1, 0) / height;
    if (first >= m->line_count) {
        return;
    }
    area.y1 += first * height;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = FONT_BODY;
    d.color = COLOR_TEXT;
    lv_draw_label(ctx, &d, &area, m->text + m->lines[first], NULL);  // stops below the strip by itself
}

static void add_text(lv_obj_t *card, message_t *m)
{
    if (m->lines == NULL) {
        // Wrap it once, exactly as LVGL will when it draws. A line has at least
        // one byte, so this is always big enough, and it is trimmed afterwards.
        uint16_t *lines = heap_caps_malloc((strlen(m->text) + 1) * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
        size_t pos = 0;
        int n = 0;
        while (lines && m->text[pos]) {
            lines[n++] = pos;
            uint32_t len = _lv_txt_get_next_line(m->text + pos, FONT_BODY, 0, TEXT_W, NULL, LV_TEXT_FLAG_NONE);
            if (len == 0) {
                break;
            }
            pos += len;
        }
        uint16_t *trimmed = lines ? heap_caps_realloc(lines, n * sizeof(uint16_t), MALLOC_CAP_SPIRAM) : NULL;
        m->lines = trimmed ? trimmed : lines;
        m->line_count = m->lines ? n : 0;
    }
    lv_obj_t *t = lv_obj_create(card);
    lv_obj_remove_style_all(t);
    lv_obj_set_size(t, TEXT_W, m->line_count * lv_font_get_line_height(FONT_BODY));
    lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(t, text_draw_cb, LV_EVENT_DRAW_MAIN, m);
}

static lv_obj_t *build_card(int i)
{
    message_t *m = store[i];
    lv_obj_t *c = lv_obj_create(feed);
    lv_obj_remove_style_all(c);
    lv_obj_set_width(c, CARD_W);
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x161C20), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 24, 0);
    lv_obj_set_style_pad_all(c, CARD_PAD, 0);
    lv_obj_set_style_pad_row(c, 6, 0);
    lv_obj_set_style_border_width(c, CARD_BORDER, 0);
    lv_obj_set_style_border_color(c, ACCENT, 0);
    lv_obj_set_style_border_opa(c, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    ages[i] = label(c, NULL, COLOR_DIM);
    set_age(i);
    if (m->title[0]) {
        lv_label_set_text_static(label(c, FONT_TITLE, COLOR_TEXT), m->title);
    }
    if (m->text[0]) {
        add_text(c, m);
    }
    if (m->px) {
        lv_obj_t *img = lv_img_create(c);
        lv_img_set_src(img, &m->img);
    } else if (has_picture(m)) {
        lv_label_set_text(label(c, FONT_BODY, ACCENT), LV_SYMBOL_IMAGE "  Picture");
    }
    if (has_voice(m)) {
        voices[i] = label(c, FONT_BODY, ACCENT);
        set_voice_text(i);
    }
    return c;
}

static int content_y(lv_obj_t *child)
{
    return child->coords.y1 - feed->coords.y1 + lv_obj_get_scroll_y(feed);
}

// Puts card i in view: centred if it fits, otherwise its top near the top.
static void select_card(int i, lv_anim_enable_t anim)
{
    if (count == 0) {
        return;
    }
    lv_obj_set_style_border_opa(cards[sel], LV_OPA_TRANSP, 0);
    sel = i;
    lv_obj_set_style_border_opa(cards[sel], LV_OPA_COVER, 0);
    lv_obj_update_layout(feed);
    int view_h = lv_obj_get_height(feed);
    int card_h = lv_obj_get_height(cards[sel]);
    int y = content_y(cards[sel]);
    int target = card_h < view_h - 140 ? y - (view_h - card_h) / 2 : y - 70;
    lv_obj_scroll_to_y(feed, LV_MAX(target, 0), anim);

    if (store[sel]->unread) {
        store[sel]->unread = false;
        if (store[sel]->saved) {
            msg_store_mark_read(store[sel]->id);
        }
        update_light();
    }
    lv_label_set_text_fmt(counter, "%d of %d    hold to talk", sel + 1, count);
}

static void build_feed(void)
{
    lv_obj_clean(feed);
    memset(cards, 0, sizeof(cards));
    memset(voices, 0, sizeof(voices));
    voice_shown = now_playing();
    for (int i = 0; i < count; i++) {
        cards[i] = build_card(i);
    }
    sel = 0;
    select_card(0, LV_ANIM_OFF);
}

static void enter(lv_obj_t *scr)
{
    screen = scr;
    feed = NULL;
    if (count == 0) {
        lv_obj_align(app_status_create(scr), LV_ALIGN_TOP_MID, 0, 28);
        lv_obj_t *icon = icon_obj_create(scr, 140, ICON_MESSAGE, COLOR_DIM);
        lv_obj_align(icon, LV_ALIGN_CENTER, 0, -60);
        lv_obj_t *l = label(scr, FONT_TITLE, COLOR_TEXT);
        lv_obj_set_width(l, 300);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(l, "No messages yet");
        lv_obj_align(l, LV_ALIGN_CENTER, 0, 40);
        lv_obj_t *h = label(scr, FONT_BODY, COLOR_DIM);
        lv_obj_set_width(h, 300);
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
        if (!net_configured()) {
            lv_label_set_text(h, "Wi-Fi is not set up.\nRun 'make wifi' on your computer.");
        } else if (!net_connected()) {
            lv_label_set_text(h, "Connecting to Wi-Fi...");
        } else {
            lv_label_set_text_fmt(h, "Send to http://%s.local\n%s\nHold the knob to talk to your Mac.", net_hostname(), net_ip());
        }
        lv_obj_align(h, LV_ALIGN_CENTER, 0, 105);
        ui_alive = true;
        return;
    }

    feed = lv_obj_create(scr);
    lv_obj_remove_style_all(feed);
    lv_obj_set_size(feed, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(feed, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(feed, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(feed, 120, 0);     // room so the first and last cards can sit mid screen
    lv_obj_set_style_pad_bottom(feed, 160, 0);
    lv_obj_set_style_pad_row(feed, 14, 0);
    lv_obj_set_scroll_dir(feed, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(feed, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(feed, LV_OBJ_FLAG_CLICKABLE);

    counter = lv_label_create(scr);
    lv_obj_set_style_text_color(counter, COLOR_DIM, 0);
    lv_obj_set_style_bg_color(counter, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(counter, LV_OPA_70, 0);
    lv_obj_set_style_pad_hor(counter, 10, 0);
    lv_obj_set_style_radius(counter, 10, 0);
    lv_obj_align(counter, LV_ALIGN_BOTTOM_MID, 0, -22);

    lv_obj_t *status = app_status_create(scr);  // over the messages
    lv_obj_set_style_bg_color(status, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(status, LV_OPA_70, 0);
    lv_obj_set_style_pad_hor(status, 10, 0);
    lv_obj_set_style_radius(status, 10, 0);
    lv_obj_align(status, LV_ALIGN_TOP_MID, 0, 28);

    ui_alive = true;
    build_feed();
    age_timer = lv_timer_create(age_tick, 30000, NULL);
    voice_timer = lv_timer_create(voice_tick, 200, NULL);
}

static void play_message(const message_t *m)
{
    msg_store_cancel_play();
    playing_id = m->id;
    if (m->pcm) {
        play_clip(m->pcm, m->aac_len, m->pcm_samples, m->pcm_rate);
    } else {
        msg_store_play(m->id);  // its audio is only on the SD card
    }
}

/* ---------- opening a picture ---------- */

static lv_obj_t *viewer, *viewer_img, *viewer_note;
static int viewer_id;
static uint8_t *viewer_px;  // what it shows, its own copy
static lv_img_dsc_t viewer_dsc;

// Takes over px. Scales it to fill as much of the screen as it can.
static void viewer_show(uint8_t *px, int w, int h)
{
    lv_img_cache_invalidate_src(&viewer_dsc);
    viewer_dsc = (lv_img_dsc_t){ .header.cf = LV_IMG_CF_TRUE_COLOR, .header.w = w, .header.h = h,
                                 .data_size = (uint32_t)w * h * 2, .data = px };
    lv_img_set_src(viewer_img, &viewer_dsc);
    lv_img_set_zoom(viewer_img, LV_MIN(256 * DRV_LCD_H_RES / w, 256 * DRV_LCD_V_RES / h));
    lv_obj_center(viewer_img);
    lv_obj_add_flag(viewer_note, LV_OBJ_FLAG_HIDDEN);
    heap_caps_free(viewer_px);
    viewer_px = px;
}

static void viewer_close(void)
{
    msg_store_cancel_picture();
    if (viewer) {
        lv_obj_del(viewer);
        viewer = NULL;
        lv_img_cache_invalidate_src(&viewer_dsc);
        heap_caps_free(viewer_px);
        viewer_px = NULL;
    }
}

// On the message store's task.
static void picture_loaded(int id, uint8_t *data, size_t len, int w, int h)
{
    int64_t t0 = esp_timer_get_time();
    uint8_t *px = data;
    if (data && w == 0) {
        px = heap_caps_malloc(VIEW_MAX * VIEW_MAX * 2, MALLOC_CAP_SPIRAM);
        esp_err_t err = px ? jpeg_decode_fit(data, len, VIEW_MAX, VIEW_MAX, px, VIEW_MAX * VIEW_MAX * 2, &w, &h)
                           : ESP_ERR_NO_MEM;
        heap_caps_free(data);
        if (err == ESP_OK) {
            uint8_t *exact = heap_caps_realloc(px, (size_t)w * h * 2, MALLOC_CAP_SPIRAM);
            px = exact ? exact : px;
            ESP_LOGI(TAG, "Opened the picture of message %d, %d x %d, decoded in %d ms", id, w, h,
                     (int)((esp_timer_get_time() - t0) / 1000));
        } else {
            ESP_LOGW(TAG, "Could not open the picture of message %d: %s", id, esp_err_to_name(err));
            heap_caps_free(px);
            px = NULL;
        }
    }
    lvgl_port_lock(0);
    if (viewer && viewer_id == id && px && w > 0 && h > 0) {
        viewer_show(px, w, h);
    } else {
        heap_caps_free(px);
        if (viewer && viewer_id == id && viewer_px == NULL) {
            lv_label_set_text(viewer_note, "Could not open the picture");
        }
    }
    lvgl_port_unlock();
}

static void open_picture(const message_t *m)
{
    viewer_close();
    viewer_id = m->id;
    viewer = lv_obj_create(screen);
    lv_obj_remove_style_all(viewer);
    lv_obj_set_size(viewer, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(viewer, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(viewer, LV_OPA_COVER, 0);
    lv_obj_clear_flag(viewer, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    viewer_img = lv_img_create(viewer);
    viewer_note = lv_label_create(viewer);
    lv_obj_set_style_text_font(viewer_note, FONT_BODY, 0);
    lv_label_set_text(viewer_note, "Opening");
    lv_obj_center(viewer_note);

    // Show the thumbnail, enlarged, until the original has been loaded.
    int w = m->img.header.w, h = m->img.header.h;
    uint8_t *copy = m->px ? heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM) : NULL;
    if (copy) {
        memcpy(copy, m->px, (size_t)w * h * 2);
        viewer_show(copy, w, h);
    }
    if (m->saved) {
        msg_store_open_picture(m->id, picture_loaded);
    }
}

/* ---------- the menu for messages with both ---------- */

enum { MENU_PLAY, MENU_PICTURE, MENU_CANCEL, MENU_ITEMS };
static const char *const menu_items[MENU_ITEMS] = { "Play voice", "Open picture", "Cancel" };
static int menu_id;  // the message it is about: new ones can arrive while it is open

static void menu_pick(int item)
{
    for (int i = 0; i < count; i++) {
        if (store[i]->id == menu_id && item == MENU_PLAY) {
            play_message(store[i]);
        } else if (store[i]->id == menu_id && item == MENU_PICTURE) {
            open_picture(store[i]);
        }
    }
}

static void leave(void)
{
    ui_alive = false;
    feed = NULL;
    viewer_close();
    stop_playing();
    if (age_timer) {
        lv_timer_del(age_timer);
        lv_timer_del(voice_timer);
        age_timer = voice_timer = NULL;
    }
    app_manager_refresh_home();
}

static void on_input(input_event_t ev)
{
    if ((ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) && sounds_clip_active() && !viewer && !menu_is_open()) {
        sounds_turn_volume(ev == INPUT_ROTATE_RIGHT ? 5 : -5);  // like the radio
        return;
    }
    if (viewer) {
        if (ev == INPUT_CLICK) {
            viewer_close();
        }
        return;
    }
    if (menu_is_open()) {
        menu_pick(menu_input(ev));
        return;
    }
    if (ev == INPUT_PRESS_DOWN) {
        // Every press gets hold to talk ready, which stops the audio before we
        // know whether this is a click. Remember it, so a click can mean stop.
        playing_at_press = now_playing();
        voice_press();  // hold to talk to the Mac
        return;
    }
    if (feed == NULL || count == 0) {
        return;
    }
    lv_obj_t *card = cards[sel];
    int scroll = lv_obj_get_scroll_y(feed);
    if (ev == INPUT_ROTATE_RIGHT) {
        if (card->coords.y2 > feed->coords.y2 - 70) {
            lv_obj_scroll_to_y(feed, scroll + STEP_PX, LV_ANIM_ON);  // more of this message
        } else if (sel + 1 < count) {
            select_card(sel + 1, LV_ANIM_ON);
        }
    } else if (ev == INPUT_ROTATE_LEFT) {
        if (card->coords.y1 < feed->coords.y1 + 70) {
            lv_obj_scroll_to_y(feed, LV_MAX(scroll - STEP_PX, 0), LV_ANIM_ON);
        } else if (sel > 0) {
            select_card(sel - 1, LV_ANIM_ON);
        }
    } else if (ev == INPUT_CLICK && (now_playing() == store[sel]->id || playing_at_press == store[sel]->id)) {
        stop_playing();
    } else if (ev == INPUT_CLICK && has_voice(store[sel]) && has_picture(store[sel])) {
        menu_id = store[sel]->id;
        menu_open(screen, "This message", menu_items, MENU_ITEMS, MENU_PLAY, -1);
    } else if (ev == INPUT_CLICK && has_voice(store[sel])) {
        play_message(store[sel]);
    } else if (ev == INPUT_CLICK && has_picture(store[sel])) {
        open_picture(store[sel]);
    }
    if (ev == INPUT_CLICK) {
        playing_at_press = 0;
    }
}

static int badge(void)
{
    return messages_unread();
}

const app_t app_messages = {
    .name = "Messages",
    .icon = ICON_MESSAGE,
    .color = 0x00ACC1,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
    .badge = badge,
};

bool messages_picture_is_open(void)
{
    return viewer != NULL;
}

bool messages_test_select_both(void)
{
    for (int i = 0; feed && i < count; i++) {
        if (has_voice(store[i]) && has_picture(store[i])) {
            select_card(i, LV_ANIM_OFF);
            return true;
        }
    }
    return false;
}

void messages_test_open_picture(int id)
{
    message_t *m = heap_caps_calloc(1, sizeof(*m), MALLOC_CAP_SPIRAM);
    m->id = id;
    m->saved = m->has_picture = true;
    open_picture(m);
    heap_caps_free(m);
}

/* ---------- banner over other apps ---------- */

static lv_obj_t *banner;
static lv_timer_t *banner_timer;

static void banner_close(void)
{
    if (banner) {
        lv_obj_del(banner);
        banner = NULL;
    }
    if (banner_timer) {
        lv_timer_del(banner_timer);
        banner_timer = NULL;
    }
}

static void banner_timeout(lv_timer_t *t)
{
    banner_timer = NULL;  // a one shot timer deletes itself
    banner_close();
}

static void banner_show(const message_t *m)
{
    banner_close();
    banner = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(banner);
    lv_obj_set_size(banner, 300, LV_SIZE_CONTENT);
    lv_obj_align(banner, LV_ALIGN_TOP_MID, 0, 44);
    lv_obj_set_style_bg_color(banner, lv_color_hex(0x1F2A30), 0);
    lv_obj_set_style_bg_opa(banner, LV_OPA_90, 0);
    lv_obj_set_style_radius(banner, 22, 0);
    lv_obj_set_style_pad_all(banner, 14, 0);
    lv_obj_set_style_pad_row(banner, 2, 0);
    lv_obj_set_flex_flow(banner, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(banner, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *f = label(banner, NULL, ACCENT);
    lv_label_set_text(f, m->from[0] ? m->from : "Message");
    lv_obj_t *t = label(banner, FONT_BODY, COLOR_TEXT);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_height(t, 50);  // two lines at most
    lv_label_set_text(t, m->title[0] ? m->title : (m->text[0] ? m->text : (m->pcm ? "Voice message" : "Picture")));
    lv_obj_t *h = label(banner, NULL, COLOR_DIM);
    lv_label_set_text(h, "Click to open");

    banner_timer = lv_timer_create(banner_timeout, BANNER_MS, NULL);
    lv_timer_set_repeat_count(banner_timer, 1);
}

/* ---------- questions ---------- */

static QueueHandle_t answer_q;
static lv_obj_t *ask_layer;
static lv_obj_t *ask_items[ASK_MAX_CHOICES];
static int ask_count, ask_sel;

static void ask_draw(void)
{
    for (int i = 0; i < ask_count; i++) {
        bool on = i == ask_sel;
        lv_obj_set_style_bg_opa(ask_items[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(ask_items[i], on ? lv_color_black() : COLOR_TEXT, 0);
    }
}

static void ask_close(void)
{
    if (ask_layer) {
        lv_obj_del(ask_layer);
        ask_layer = NULL;
    }
}

static void ask_answer(int index)
{
    ESP_LOGI(TAG, "Question answered: %d", index);
    ask_close();
    xQueueOverwrite(answer_q, &index);
}

/* ---------- input routing for the banner and questions ---------- */

static bool input_hook(input_event_t ev)
{
    if (ask_layer) {
        switch (ev) {
        case INPUT_ROTATE_LEFT:
            ask_sel = (ask_sel + ask_count - 1) % ask_count;
            ask_draw();
            break;
        case INPUT_ROTATE_RIGHT:
            ask_sel = (ask_sel + 1) % ask_count;
            ask_draw();
            break;
        case INPUT_CLICK:
            ask_answer(ask_sel);
            break;
        case INPUT_DOUBLE_CLICK:
            ask_answer(-1);
            break;
        default:
            break;
        }
        return true;  // nothing gets past a question
    }
    if (banner && ev == INPUT_CLICK && app_manager_active() != &app_messages) {
        banner_close();
        app_manager_show(&app_messages);
        return true;
    }
    return false;
}

bool ask_show(const char *question, char choices[][ASK_CHOICE_LEN], int n, const char *sound)
{
    lvgl_port_lock(0);
    if (ask_layer) {
        lvgl_port_unlock();
        return false;
    }
    xQueueReset(answer_q);
    banner_close();

    ask_layer = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(ask_layer);
    lv_obj_set_size(ask_layer, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(ask_layer, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(ask_layer, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(ask_layer, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(ask_layer, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(ask_layer, 8, 0);
    lv_obj_clear_flag(ask_layer, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *q = label(ask_layer, FONT_TITLE, COLOR_TEXT);
    lv_obj_set_width(q, 300);
    lv_obj_set_style_text_align(q, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(q, question);
    lv_obj_set_style_pad_bottom(q, 10, 0);

    ask_count = n;
    ask_sel = 0;
    for (int i = 0; i < n; i++) {
        lv_obj_t *c = lv_label_create(ask_layer);
        lv_label_set_text(c, choices[i]);
        lv_obj_set_style_text_font(c, FONT_BODY, 0);
        lv_obj_set_style_bg_color(c, ACCENT, 0);
        lv_obj_set_style_radius(c, 18, 0);
        lv_obj_set_style_pad_hor(c, 20, 0);
        lv_obj_set_style_pad_ver(c, 7, 0);
        ask_items[i] = c;
    }
    lv_obj_t *h = label(ask_layer, NULL, COLOR_DIM);
    lv_obj_set_width(h, 260);
    lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(h, "Turn to choose, click to answer");
    lv_obj_set_style_pad_top(h, 10, 0);
    ask_draw();
    lvgl_port_unlock();

    if (sound == NULL || strcasecmp(sound, "none") != 0) {
        sounds_play_named(sound ? sound : "Chime");
    }
    return true;
}

bool ask_is_open(void)
{
    return ask_layer != NULL;
}

int ask_wait(int timeout_ms)
{
    int answer;
    if (xQueueReceive(answer_q, &answer, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) {
        return answer;
    }
    lvgl_port_lock(0);
    ask_close();
    lvgl_port_unlock();
    ESP_LOGI(TAG, "Question timed out");
    return -2;
}

/* ---------- store ---------- */

// Writes a new message to the SD card. Runs on the sender's task before anyone
// else can see the message, so nothing can free it half way through.
static bool save_message(const message_t *m, const uint8_t *jpg, size_t jpg_len)
{
    msg_record_t *r = heap_caps_calloc(1, sizeof(*r), MALLOC_CAP_SPIRAM);
    if (r == NULL) {
        return false;
    }
    r->id = m->id;
    r->unread = m->unread;
    r->has_light = m->has_light;
    r->light = m->light;
    r->px_w = m->px ? m->img.header.w : 0;
    r->px_h = m->px ? m->img.header.h : 0;
    r->pcm_samples = m->pcm ? m->pcm_samples : 0;
    r->pcm_rate = m->pcm_rate;
    r->aac_len = m->pcm ? m->aac_len : 0;
    r->epoch = m->epoch;
    strlcpy(r->title, m->title, sizeof(r->title));
    strlcpy(r->text, m->text, sizeof(r->text));
    strlcpy(r->from, m->from, sizeof(r->from));
    int64_t t0 = esp_timer_get_time();
    bool ok = msg_store_save(r, m->px, m->pcm, jpg, jpg ? jpg_len : 0);
    if (ok) {
        ESP_LOGI(TAG, "Saved message %d to the SD card in %d ms", m->id, (int)((esp_timer_get_time() - t0) / 1000));
    }
    heap_caps_free(r);
    return ok;
}

// Brings back the messages from before the restart. Audio stays on the card
// until it is played, so this stays quick.
static void load_messages(void)
{
    int ids[MAX_MESSAGES];
    int64_t t0 = esp_timer_get_time();
    int n = msg_store_list(ids, MAX_MESSAGES), pictures = 0;
    if (n > 0) {
        next_id = ids[0] + 1;  // even if that newest file turns out to be unreadable
    }
    msg_record_t *r = heap_caps_malloc(sizeof(*r), MALLOC_CAP_SPIRAM);
    for (int i = 0; r && i < n; i++) {
        uint8_t *px = NULL;
        bool loaded = false;
        for (int tries = 0; !loaded && tries < 3; tries++) {  // one bad read must not hide a message
            loaded = msg_store_load(ids[i], r, pictures < MAX_PICTURES ? &px : NULL);
        }
        if (!loaded) {
            ESP_LOGE(TAG, "Could not read message %d, it is still on the card", ids[i]);
            continue;
        }
        message_t *m = heap_caps_calloc(1, sizeof(*m), MALLOC_CAP_SPIRAM);
        if (m == NULL) {
            heap_caps_free(px);
            break;
        }
        m->id = r->id;
        m->epoch = r->epoch;
        m->saved = true;
        m->has_picture = r->px_w > 0 && r->px_h > 0;
        m->unread = r->unread;
        m->has_light = r->has_light;
        m->light = r->light;
        m->pcm_samples = r->pcm_rate > 0 ? r->pcm_samples : 0;
        m->pcm_rate = r->pcm_rate;
        m->aac_len = r->aac_len;
        strlcpy(m->title, r->title, sizeof(m->title));
        strlcpy(m->text, r->text, sizeof(m->text));
        strlcpy(m->from, r->from, sizeof(m->from));
        if (px) {
            pictures++;
            m->px = px;
            m->img = (lv_img_dsc_t){ .header.cf = LV_IMG_CF_TRUE_COLOR, .header.w = r->px_w, .header.h = r->px_h,
                                     .data_size = (uint32_t)r->px_w * r->px_h * 2, .data = px };
        }
        store[count++] = m;  // ids are newest first, like the store
    }
    heap_caps_free(r);
    ESP_LOGI(TAG, "Loaded %d messages (%d unread) from the SD card in %d ms", count, messages_unread(),
             (int)((esp_timer_get_time() - t0) / 1000));
}

// Shrinks a picture to a thumbnail. Runs on the sender's task, not the UI's.
static uint8_t *make_thumbnail(const uint8_t *jpg, size_t len, int *w, int *h)
{
    uint8_t *full = heap_caps_malloc(THUMB_W * THUMB_H * 2, MALLOC_CAP_SPIRAM);
    if (full == NULL) {
        return NULL;
    }
    esp_err_t err = jpeg_decode_fit(jpg, len, THUMB_W, THUMB_H, full, THUMB_W * THUMB_H * 2, w, h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not read the picture: %s", esp_err_to_name(err));
        heap_caps_free(full);
        return NULL;
    }
    uint8_t *px = heap_caps_malloc((size_t)*w * *h * 2, MALLOC_CAP_SPIRAM);  // exact size
    if (px) {
        memcpy(px, full, (size_t)*w * *h * 2);
    }
    heap_caps_free(full);
    return px;
}

int messages_add(message_in_t *in, const char *sound)
{
    message_t *m = heap_caps_calloc(1, sizeof(message_t), MALLOC_CAP_SPIRAM);
    if (m == NULL) {
        heap_caps_free(in->jpg);
        heap_caps_free(in->pcm);
        in->jpg = NULL;
        in->pcm = NULL;
        ESP_LOGE(TAG, "Out of memory for a message");
        return -1;
    }
    strlcpy(m->title, in->title, sizeof(m->title));
    strlcpy(m->text, in->text, sizeof(m->text));
    strlcpy(m->from, in->from, sizeof(m->from));
    m->has_light = in->has_light;
    m->light = in->light;
    m->unread = true;
    m->at_us = esp_timer_get_time();

    if (in->jpg) {
        int w = 0, h = 0;
        m->px = make_thumbnail(in->jpg, in->jpg_len, &w, &h);
        m->has_picture = m->px != NULL;
        if (m->px == NULL) {  // then the original would not open either
            heap_caps_free(in->jpg);
            in->jpg = NULL;
        }
        if (m->px) {
            m->img = (lv_img_dsc_t){ .header.cf = LV_IMG_CF_TRUE_COLOR, .header.w = w, .header.h = h,
                                     .data_size = (uint32_t)w * h * 2, .data = m->px };
        } else if (!m->text[0]) {
            strlcpy(m->text, "(The picture could not be shown.)", sizeof(m->text));
        }
    }
    bool autoplay = !in->no_autoplay;
    if (in->pcm) {
        if (in->aac_len) {  // boosted while it plays
            ESP_LOGI(TAG, "Voice message: %u s in %u bytes of AAC", (unsigned)(in->pcm_samples / in->pcm_rate),
                     (unsigned)in->aac_len);
        } else {
            audio_fx_result_t fx = audio_fx_normalize(in->pcm, in->pcm_samples, in->pcm_rate, false);
            ESP_LOGI(TAG, "Voice message: %u samples at %d Hz, boosted %.1fx",
                     (unsigned)in->pcm_samples, in->pcm_rate, fx.gain);
        }
        m->aac_len = in->aac_len;
        m->pcm = in->pcm;
        m->pcm_samples = in->pcm_samples;
        m->pcm_rate = in->pcm_rate;
        in->pcm = NULL;
    }

    lvgl_port_lock(0);
    m->id = next_id++;
    lvgl_port_unlock();
    m->epoch = clock_now();
    m->saved = save_message(m, in->jpg, in->jpg_len);
    heap_caps_free(in->jpg);
    in->jpg = NULL;

    lvgl_port_lock(0);
    free_deferred();
    if (count == MAX_MESSAGES) {
        message_t *oldest = store[--count];
        if (oldest->saved) {
            msg_store_delete(oldest->id);
        }
        free_message(oldest);
    }
    memmove(&store[1], &store[0], count * sizeof(store[0]));
    store[0] = m;
    count++;
    enforce_caps();
    int id = m->id;
    ESP_LOGI(TAG, "Message %d from \"%s\": %s%s%s", id, m->from, m->title,
             m->px ? " (picture)" : "", m->pcm ? " (voice)" : "");

    update_light();
    if (app_manager_active() == &app_messages && ui_alive) {
        if (feed) {
            build_feed();  // already showing messages: rebuild with the new one on top
        } else {
            app_manager_go_home();  // was the empty screen: rebuild it
            app_manager_show(&app_messages);
        }
    } else if (ask_layer == NULL) {
        banner_show(m);
    }
    app_manager_refresh_home();
    const int16_t *pcm = m->pcm;
    size_t samples = m->pcm_samples, aac_len = m->aac_len;
    int rate = m->pcm_rate;
    lvgl_port_unlock();

    bool quiet = (sound && strcasecmp(sound, "none") == 0) || radio_playing()
                 || alarm_ringing();  // never talk over the radio or the alarm
    if (pcm && !quiet && autoplay) {
        msg_store_cancel_play();
        playing_id = id;
        play_clip(pcm, aac_len, samples, rate);  // a voice message plays itself
    } else if (!quiet) {
        sounds_play_named(sound ? sound : "Notification");
    }
    return id;
}

static message_t *find_message(int id)
{
    for (int i = 0; i < count; i++) {
        if (store[i]->id == id) {
            return store[i];
        }
    }
    return NULL;
}

void messages_voice_playing(int id)
{
    lvgl_port_lock(0);
    playing_id = id;
    lvgl_port_unlock();
}

void messages_attach_voice(int id, int16_t *pcm, size_t samples, int rate)
{
    msg_record_t *r = heap_caps_calloc(1, sizeof(*r), MALLOC_CAP_SPIRAM);
    lvgl_port_lock(0);
    message_t *m = find_message(id);
    bool ok = r && pcm && samples && m && !m->pcm && !m->pcm_samples && !m->px && !m->has_picture;
    if (ok) {
        r->id = m->id;
        r->unread = m->unread;
        r->has_light = m->has_light;
        r->light = m->light;
        r->pcm_samples = samples;
        r->pcm_rate = rate;
        r->epoch = m->epoch;
        strlcpy(r->title, m->title, sizeof(r->title));
        strlcpy(r->text, m->text, sizeof(r->text));
        strlcpy(r->from, m->from, sizeof(r->from));
    }
    lvgl_port_unlock();
    // Saved again with its voice, outside the lock, as writing it takes a moment.
    bool saved = ok && msg_store_save(r, NULL, pcm, NULL, 0);
    lvgl_port_lock(0);
    m = find_message(id);
    if (ok && m && !m->pcm) {
        m->pcm = pcm;
        m->pcm_samples = samples;
        m->pcm_rate = rate;
        m->aac_len = 0;
        m->saved = m->saved || saved;
        pcm = NULL;
        enforce_caps();
        if (ui_alive && feed) {
            build_feed();  // shows that it can be played
        }
    }
    lvgl_port_unlock();
    heap_caps_free(pcm);
    heap_caps_free(r);
}

int messages_unread(void)
{
    int n = 0;
    for (int i = 0; i < count; i++) {
        n += store[i]->unread;
    }
    return n;
}

int messages_count(void)
{
    return count;
}

void messages_init(void)
{
    answer_q = xQueueCreate(1, sizeof(int));
    bsp_rgb_init();
    led_show(0);
    msg_store_init();
    lvgl_port_lock(0);
    load_messages();
    update_light();
    lvgl_port_unlock();
    app_manager_add_input_hook(input_hook);
}
