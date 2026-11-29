// Messages: an inbox that anything on the network can send to (see api.c).
//
//  - New messages pop up as a banner over any app. Click the banner to open.
//  - The app is a vertical feed, newest at the top. Turn clockwise to go down
//    (older), anticlockwise to go up. A message taller than the screen scrolls
//    through before moving on. Click plays a voice message. Hold to talk: the
//    recording goes to the Mac running `watcher listen` (see voice.c).
//  - A question (POST /ask) takes over the screen until it is answered: turn to
//    choose, click to answer, double click to dismiss.
//
// Pictures are shrunk to a thumbnail once, when they arrive, so scrolling never
// decodes anything. The store is only touched with LVGL locked, which also
// keeps it consistent with the screens that show it.

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "radio.h"
#include "messages.h"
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
#define BANNER_MS     (6000)
#define STEP_PX       (110)   // how far one knob click scrolls inside a tall message
#define ACCENT        lv_color_hex(0x00ACC1)

typedef struct {
    int id;
    int64_t at_us;
    bool unread;
    char title[MSG_TITLE_LEN];
    char text[MSG_TEXT_LEN];
    char from[MSG_FROM_LEN];
    uint8_t *px;            // thumbnail, RGB565 for LVGL
    lv_img_dsc_t img;
    int16_t *pcm;
    size_t pcm_samples;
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
static lv_obj_t *feed, *counter;
static lv_obj_t *cards[MAX_MESSAGES];
static lv_obj_t *ages[MAX_MESSAGES];
static lv_timer_t *age_timer;

static void ago(char *buf, size_t n, int64_t at_us)
{
    int s = (int)((esp_timer_get_time() - at_us) / 1000000);
    if (s < 60) {
        snprintf(buf, n, "just now");
    } else if (s < 3600) {
        snprintf(buf, n, "%d min ago", s / 60);
    } else if (s < 86400) {
        snprintf(buf, n, "%d h ago", s / 3600);
    } else {
        snprintf(buf, n, "%d days ago", s / 86400);
    }
}

static void set_age(int i)
{
    char when[24];
    ago(when, sizeof(when), store[i]->at_us);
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

static lv_obj_t *build_card(int i)
{
    message_t *m = store[i];
    lv_obj_t *c = lv_obj_create(feed);
    lv_obj_remove_style_all(c);
    lv_obj_set_width(c, 330);
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x161C20), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 24, 0);
    lv_obj_set_style_pad_all(c, 16, 0);
    lv_obj_set_style_pad_row(c, 6, 0);
    lv_obj_set_style_border_width(c, 3, 0);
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
        lv_label_set_text_static(label(c, FONT_BODY, COLOR_TEXT), m->text);
    }
    if (m->px) {
        lv_obj_t *img = lv_img_create(c);
        lv_img_set_src(img, &m->img);
    }
    if (m->pcm) {
        lv_obj_t *a = label(c, FONT_BODY, ACCENT);
        int s = (int)(m->pcm_samples / m->pcm_rate);
        lv_label_set_text_fmt(a, LV_SYMBOL_PLAY "  Voice, %d:%02d. Click to play.", s / 60, s % 60);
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
        update_light();
    }
    lv_label_set_text_fmt(counter, "%d of %d    hold to talk", sel + 1, count);
}

static void build_feed(void)
{
    lv_obj_clean(feed);
    memset(cards, 0, sizeof(cards));
    for (int i = 0; i < count; i++) {
        cards[i] = build_card(i);
    }
    sel = 0;
    select_card(0, LV_ANIM_OFF);
}

static void enter(lv_obj_t *scr)
{
    feed = NULL;
    if (count == 0) {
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

    ui_alive = true;
    build_feed();
    age_timer = lv_timer_create(age_tick, 30000, NULL);
}

static void leave(void)
{
    ui_alive = false;
    feed = NULL;
    if (age_timer) {
        lv_timer_del(age_timer);
        age_timer = NULL;
    }
    app_manager_refresh_home();
}

static void on_input(input_event_t ev)
{
    if (ev == INPUT_PRESS_DOWN) {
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
    } else if (ev == INPUT_CLICK && store[sel]->pcm) {
        sounds_play_pcm(store[sel]->pcm, store[sel]->pcm_samples, store[sel]->pcm_rate);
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
        heap_caps_free(in->jpg);
        in->jpg = NULL;
        if (m->px) {
            m->img = (lv_img_dsc_t){ .header.cf = LV_IMG_CF_TRUE_COLOR, .header.w = w, .header.h = h,
                                     .data_size = (uint32_t)w * h * 2, .data = m->px };
        } else if (!m->text[0]) {
            strlcpy(m->text, "(The picture could not be shown.)", sizeof(m->text));
        }
    }
    bool autoplay = !in->no_autoplay;
    if (in->pcm) {
        audio_fx_result_t fx = audio_fx_normalize(in->pcm, in->pcm_samples, in->pcm_rate, false);
        ESP_LOGI(TAG, "Voice message: %u samples at %d Hz, boosted %.1fx",
                 (unsigned)in->pcm_samples, in->pcm_rate, fx.gain);
        m->pcm = in->pcm;
        m->pcm_samples = in->pcm_samples;
        m->pcm_rate = in->pcm_rate;
        in->pcm = NULL;
    }

    lvgl_port_lock(0);
    free_deferred();
    m->id = next_id++;
    if (count == MAX_MESSAGES) {
        free_message(store[--count]);  // drop the oldest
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
    size_t samples = m->pcm_samples;
    int rate = m->pcm_rate;
    lvgl_port_unlock();

    bool quiet = (sound && strcasecmp(sound, "none") == 0) || radio_playing();  // never talk over the radio
    if (pcm && !quiet && autoplay) {
        sounds_play_pcm(pcm, samples, rate);  // a voice message plays itself
    } else if (!quiet) {
        sounds_play_named(sound ? sound : "Notification");
    }
    return id;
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
    app_manager_set_input_hook(input_hook);
}
