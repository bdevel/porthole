// Translate: turn to choose a direction, hold the knob and speak. Gemini (or
// the Mac running `watcher listen`, see Settings) turns the recording into
// text, translates it and speaks the result, which plays here. Click to hear it again or to
// stop it, and drag long text with a finger.
//
// Each direction keeps its last translation. The screen asks for speech in
// the language it expects, so you can hand the Watcher to the other person.

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "gemini.h"
#include "net.h"
#include "settings.h"
#include "spinner.h"
#include "voice.h"

static const char *TAG = "translate";

#define TEXT_LEN   (2000)
#define LINE_LEN   (6 * 1024)
#define AUDIO_MAX  (2 * 1024 * 1024)
#define ACCENT     lv_color_hex(0x7E57C2)

static void on_clip(const uint8_t *clip, size_t len, bool silent);

static void play_result(int dir);

static const struct {
    const char *from, *to;
    const char *label;
    const char *prompt;    // in the language it expects
    voice_user_t voice;    // likewise
} directions[] = {
    { "en", "vi", "English " LV_SYMBOL_RIGHT " Vietnamese", "Hold the knob\nand speak English",
      { "Listening", "Let go to translate", on_clip } },
    { "vi", "en", "Vietnamese " LV_SYMBOL_RIGHT " English", "Nhấn giữ nút\nvà nói tiếng Việt",
      { "Đang nghe", "Thả nút ra để dịch", on_clip } },
    { "en", "es", "English " LV_SYMBOL_RIGHT " Spanish", "Hold the knob\nand speak English",
      { "Listening", "Let go to translate", on_clip } },
    { "es", "en", "Spanish " LV_SYMBOL_RIGHT " English", "Mantenga presionado\nel botón y hable\nen español",
      { "Escuchando", "Suelte para traducir", on_clip } },
};
#define DIRECTIONS ((int)(sizeof(directions) / sizeof(directions[0])))

typedef struct {
    char heard[TEXT_LEN], text[TEXT_LEN];
    char error[200];
    uint8_t *aac;      // the translation, spoken: AAC, or 16 bit samples if pcm_rate is set
    size_t aac_len;    // in bytes
    int pcm_rate;
} result_t;

// All of this is only touched with LVGL locked.
static result_t *results;       // one for each direction
static int sel;
static int working = -1;        // the direction being translated, or -1
static const char *doing = "";  // what is happening to it
static int pressed_for;         // the direction when the knob went down
static bool receiving;          // the answer is arriving, so the boat is put away
static bool streamed;           // the voice already played as it arrived

static bool playing_at_press;

static bool ui_alive;
static lv_obj_t *direction, *dots, *area, *heard, *text, *status, *boat;
static lv_timer_t *tick;

/* ---------- screen ---------- */

static void show_status(void)
{
    const char *s = "";
    if (working == sel) {
        s = doing;
    } else if (sounds_clip_active()) {
        s = LV_SYMBOL_STOP "  Click to stop";
    } else if (results && results[sel].aac) {
        s = LV_SYMBOL_PLAY "  Click to hear it again";
    }
    if (strcmp(lv_label_get_text(status), s) != 0) {
        lv_label_set_text(status, s);
    }
}

static void refresh(void)
{
    if (!ui_alive) {
        return;
    }
    char d[32] = "";
    for (int i = 0; i < DIRECTIONS; i++) {
        strcat(d, i == sel ? LV_SYMBOL_BULLET " " : "- ");
    }
    lv_label_set_text(dots, d);
    lv_label_set_text(direction, directions[sel].label);

    const result_t *r = results ? &results[sel] : NULL;
    bool empty = r == NULL || (!r->heard[0] && !r->error[0]);
    lv_label_set_text(heard, empty ? "" : r->heard);
    if (r && r->error[0]) {
        lv_label_set_text(text, r->text[0] ? r->text : r->error);
    } else {
        lv_label_set_text(text, empty ? (working == sel ? "" : directions[sel].prompt) : r->text);
    }
    bool only_error = r && r->error[0] && !r->text[0];
    lv_obj_set_style_text_font(text, only_error ? FONT_BODY : FONT_TITLE, 0);
    lv_obj_set_style_text_color(text, only_error ? COLOR_AMBER : (empty ? COLOR_DIM : COLOR_TEXT), 0);
    int height = 0;
    lv_obj_update_layout(area);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *l = i ? heard : text;
        if (lv_label_get_text(l)[0]) {
            lv_obj_clear_flag(l, LV_OBJ_FLAG_HIDDEN);
            lv_obj_update_layout(l);
            height += lv_obj_get_height(l) + 10;
        } else {
            lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        }
    }
    // Centred while it fits, and from the top once it has to scroll.
    bool fits = height < lv_obj_get_height(area);
    lv_obj_set_flex_align(area, fits ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_scroll_to_y(area, 0, LV_ANIM_OFF);
    if (working == sel && height == 0 && !receiving) {  // nothing to read yet
        lv_obj_clear_flag(boat, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(boat, LV_OBJ_FLAG_HIDDEN);
    }
    show_status();
}

static void tick_cb(lv_timer_t *t)
{
    show_status();
}

static lv_obj_t *wrapped(const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(area);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_line_space(l, 5, 0);  // room for two accents on one letter
    lv_obj_set_style_pad_top(l, 6, 0);
    lv_label_set_text(l, "");
    return l;
}

static void enter(lv_obj_t *scr)
{
    if (results == NULL) {
        results = heap_caps_calloc(DIRECTIONS, sizeof(result_t), MALLOC_CAP_SPIRAM);
    }
    direction = lv_label_create(scr);
    lv_obj_set_style_text_font(direction, FONT_BODY, 0);
    lv_obj_set_style_text_color(direction, lv_color_white(), 0);
    lv_obj_set_style_bg_color(direction, ACCENT, 0);
    lv_obj_set_style_bg_opa(direction, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(direction, 18, 0);
    lv_obj_set_style_pad_hor(direction, 14, 0);
    lv_obj_set_style_pad_ver(direction, 6, 0);
    lv_obj_align(direction, LV_ALIGN_TOP_MID, 0, 46);
    dots = lv_label_create(scr);
    lv_obj_set_style_text_color(dots, COLOR_DIM, 0);
    lv_obj_align(dots, LV_ALIGN_TOP_MID, 0, 86);

    area = lv_obj_create(scr);
    lv_obj_remove_style_all(area);
    lv_obj_set_size(area, 336, 210);
    lv_obj_align(area, LV_ALIGN_TOP_MID, 0, 108);
    lv_obj_set_flex_flow(area, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(area, 4, 0);
    lv_obj_set_scroll_dir(area, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(area, LV_SCROLLBAR_MODE_AUTO);
    text = wrapped(FONT_TITLE, COLOR_TEXT);  // first, so it is what shows when there is too much to fit
    heard = wrapped(FONT_BODY, COLOR_DIM);
    boat = spinner_create(scr, 150);  // while it is sent and translated
    lv_obj_align(boat, LV_ALIGN_TOP_MID, 0, 160);
    lv_obj_add_flag(boat, LV_OBJ_FLAG_HIDDEN);

    status = lv_label_create(scr);
    lv_obj_set_style_text_font(status, FONT_BODY, 0);
    lv_obj_set_style_text_color(status, lv_color_hex(0xB39DDB), 0);
    lv_label_set_text(status, "");
    lv_obj_align(status, LV_ALIGN_TOP_MID, 0, 328);
    lv_obj_t *hint = lv_label_create(scr);
    lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
    lv_label_set_text(hint, "Turn to choose, hold to talk\n" EXIT_HINT);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 356);

    ui_alive = true;
    refresh();
    tick = lv_timer_create(tick_cb, 200, NULL);
}

static void leave(void)
{
    ui_alive = false;
    lv_timer_del(tick);
    if (sounds_clip_active()) {
        sounds_stop();
    }
}

static void on_input(input_event_t ev)
{
    if (results == NULL) {
        return;
    }
    if (ev == INPUT_PRESS_DOWN) {
        // Getting ready to record stops the audio before we know if this is a
        // click, so remember it: a click can then mean stop.
        playing_at_press = sounds_clip_active();
        if (working < 0) {
            pressed_for = sel;
            voice_press_for(&directions[sel].voice);
        }
    } else if ((ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) && !input_is_pressed() && sounds_clip_active()) {
        sounds_turn_volume(ev == INPUT_ROTATE_RIGHT ? 5 : -5);  // while it plays, as in Radio
    } else if ((ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) && !input_is_pressed()) {
        sel = (sel + (ev == INPUT_ROTATE_RIGHT ? 1 : DIRECTIONS - 1)) % DIRECTIONS;
        refresh();
    } else if (ev == INPUT_CLICK) {
        if (playing_at_press || sounds_clip_active()) {
            sounds_stop();
        } else if (working < 0 && results[sel].aac) {
            play_result(sel);
        }
        playing_at_press = false;
        show_status();
    }
}

/* ---------- translating, on the voice task ---------- */

static void set_doing(const char *what)
{
    lvgl_port_lock(0);
    doing = what;
    refresh();
    lvgl_port_unlock();
}

static void fail(int dir, const char *why)
{
    ESP_LOGW(TAG, "%s", why);
    lvgl_port_lock(0);
    strlcpy(results[dir].error, why, sizeof(results[dir].error));
    refresh();
    lvgl_port_unlock();
}

// Reads up to a newline. False at the end, or if the line is too long.
static bool read_line(esp_http_client_handle_t c, char *line)
{
    for (int n = 0; n < LINE_LEN - 1; n++) {
        // One byte at a time, as a bigger read would wait for later steps.
        if (esp_http_client_read(c, line + n, 1) != 1) {
            return false;
        }
        if (line[n] == '\n') {
            line[n] = '\0';
            return true;
        }
    }
    return false;
}

static bool read_audio(esp_http_client_handle_t c, int dir, size_t len)
{
    uint8_t *aac = len > 0 && len <= AUDIO_MAX ? heap_caps_malloc(len, MALLOC_CAP_SPIRAM) : NULL;
    size_t got = 0;
    while (aac && got < len) {
        int n = esp_http_client_read(c, (char *)aac + got, LV_MIN(len - got, 4096));
        if (n <= 0) {
            break;
        }
        got += n;
    }
    if (aac == NULL || got < len) {
        heap_caps_free(aac);
        return false;
    }
    lvgl_port_lock(0);
    results[dir].aac = aac;
    results[dir].aac_len = len;
    lvgl_port_unlock();
    return true;
}

// Clears the last translation, whose audio may still be playing.
static bool clear_result(int dir)
{
    lvgl_port_lock(0);
    uint8_t *old = results[dir].aac;
    memset(&results[dir], 0, sizeof(results[dir]));
    lvgl_port_unlock();
    if (old && sounds_pcm_in_use(old)) {
        sounds_stop();
        for (int i = 0; i < 100 && sounds_pcm_in_use(old); i++) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    if (old && sounds_pcm_in_use(old)) {
        ESP_LOGW(TAG, "Leaking audio that is still playing");
        return false;
    }
    heap_caps_free(old);
    return true;
}

static void play_result(int dir)
{
    if (results[dir].pcm_rate) {
        sounds_play_pcm((const int16_t *)results[dir].aac, results[dir].aac_len / 2, results[dir].pcm_rate);
    } else {
        sounds_play_aac(results[dir].aac, results[dir].aac_len);
    }
}

static const char *language(const char *code)
{
    return strcmp(code, "vi") == 0 ? "Vietnamese" : (strcmp(code, "es") == 0 ? "Spanish" : "English");
}

typedef struct {
    sounds_stream_t *stream;
    int rate;
} voice_play_t;

static void on_voice(const int16_t *samples, size_t n, int rate, void *ctx)
{
    voice_play_t *p = ctx;
    if (p->stream == NULL) {
        lvgl_port_lock(0);
        bool showing = ui_alive && sel == working;
        lvgl_port_unlock();
        if (!showing) {
            return;  // it is kept, and plays when you come back and click
        }
        p->stream = sounds_stream_open(rate);
        p->rate = rate;
    }
    sounds_stream_write(p->stream, samples, n);
}

static void on_gemini_stage(gemini_stage_t stage)
{
    lvgl_port_lock(0);
    receiving = stage == GEMINI_RECEIVING;
    if (stage == GEMINI_WAITING && strcmp(doing, "Sending") == 0) {
        doing = "Translating";
    }
    refresh();
    lvgl_port_unlock();
}

static void ask_gemini(int dir, const uint8_t *clip, size_t len)
{
    const char *from = language(directions[dir].from), *to = language(directions[dir].to);
    char rules[600], err[200];
    snprintf(rules, sizeof(rules),
             "The recording is someone speaking %s. In heard, write exactly what they said, in %s. In reply, "
             "write only a natural translation of it into %s, as a person would say it, with nothing added. "
             "If nobody spoke, leave both empty.", from, from, to);
    char *heard_text = heap_caps_malloc(TEXT_LEN, MALLOC_CAP_SPIRAM), *translated = heap_caps_malloc(TEXT_LEN, MALLOC_CAP_SPIRAM);
    if (heard_text == NULL || translated == NULL) {
        fail(dir, "Out of memory.");
    } else {
        set_doing("Sending");
        gemini_on_stage(on_gemini_stage);
        int64_t t0 = esp_timer_get_time();
        if (!gemini_hear(rules, false, clip, len, heard_text, TEXT_LEN, translated, TEXT_LEN, err, sizeof(err))) {
            fail(dir, err);
        } else if (translated[0] == '\0') {
            fail(dir, "I did not hear anyone. Hold the knob while you talk.");
        } else {
            ESP_LOGI(TAG, "Translated after %d ms", (int)((esp_timer_get_time() - t0) / 1000));
            lvgl_port_lock(0);
            strlcpy(results[dir].heard, heard_text, TEXT_LEN);
            strlcpy(results[dir].text, translated, TEXT_LEN);
            lvgl_port_unlock();
            set_doing("Getting the voice");
            size_t samples = 0;
            int rate = 0;
            voice_play_t play = { 0 };
            int16_t *speech = NULL;
            if (gemini_speak_stream(translated, on_voice, &play, err, sizeof(err)) && play.stream) {
                speech = sounds_stream_close(play.stream, &samples);  // it goes on playing; this copy is kept
                rate = play.rate;
                streamed = true;
            }
            ESP_LOGI(TAG, "Voice after %d ms: %s", (int)((esp_timer_get_time() - t0) / 1000), speech ? "ok" : err);
            if (speech) {
                lvgl_port_lock(0);
                results[dir].aac = (uint8_t *)speech;
                results[dir].aac_len = samples * 2;
                results[dir].pcm_rate = rate;
                lvgl_port_unlock();
            }
        }
    }
    gemini_on_stage(NULL);
    heap_caps_free(heard_text);
    heap_caps_free(translated);
}

static void ask_mac(int dir, const uint8_t *clip, size_t len)
{
    char url[220], base[170];
    strlcpy(base, settings_listener(), sizeof(base));  // http://mac:8787/voice
    char *slash = strrchr(base, '/');
    if (!net_connected() || slash == NULL) {
        fail(dir, net_connected() ? "No Mac is listening. Run tools/watcher listen on your Mac." : "The Watcher is not on Wi-Fi.");
        return;
    }
    *slash = '\0';
    snprintf(url, sizeof(url), "%s/translate?from=%s&to=%s", base, directions[dir].from, directions[dir].to);

    int64_t t0 = esp_timer_get_time();
    set_doing("Sending");
    int code = 0;
    esp_http_client_handle_t c = voice_post(url, clip, len, &code);
    if (c == NULL || code != 200) {
        fail(dir, c == NULL ? "Could not reach your Mac. Is it awake, with tools/watcher listen running?"
             : (code == 404 ? "Your Mac is running an older version. Restart tools/watcher listen." : "Your Mac refused the recording."));
        voice_post_end(c);
        return;
    }
    set_doing("Working out the words");
    char *line = heap_caps_malloc(LINE_LEN, MALLOC_CAP_SPIRAM);
    bool done = false;
    while (line && !done && read_line(c, line)) {
        cJSON *j = cJSON_Parse(line);
        const char *h = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "heard"));
        const char *t = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "text"));
        const char *e = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "error"));
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(j, "audio");
        if (h || t) {
            lvgl_port_lock(0);
            strlcpy(h ? results[dir].heard : results[dir].text, h ? h : t, TEXT_LEN);
            lvgl_port_unlock();
            set_doing(h ? "Translating" : "Getting the voice");
            ESP_LOGI(TAG, "%s after %d ms", h ? "Heard" : "Translated", (int)((esp_timer_get_time() - t0) / 1000));
        } else if (e) {
            fail(dir, e);
            done = true;
        } else if (cJSON_IsNumber(a) && a->valuedouble > 0) {
            done = read_audio(c, dir, (size_t)a->valuedouble);
            ESP_LOGI(TAG, "Got the voice (%d bytes) after %d ms: %s", a->valueint,
                     (int)((esp_timer_get_time() - t0) / 1000), done ? "ok" : "failed");
            if (!done) {
                break;
            }
        }
        cJSON_Delete(j);
    }
    heap_caps_free(line);
    voice_post_end(c);
    if (!done) {
        fail(dir, "The translation stopped early. Please try again.");
    }
}

static void translate(int dir, const uint8_t *clip, size_t len, bool silent)
{
    lvgl_port_lock(0);
    working = dir;
    doing = "";
    receiving = streamed = false;
    lvgl_port_unlock();
    if (!silent) {
        clear_result(dir);  // nothing was said: keep the last translation
    }
    if (silent) {
    } else if (gemini_chosen()) {
        ask_gemini(dir, clip, len);
    } else {
        ask_mac(dir, clip, len);
    }
    lvgl_port_lock(0);
    working = -1;
    refresh();
    if (ui_alive && sel == dir && results[dir].aac && !streamed) {
        play_result(dir);
    }
    lvgl_port_unlock();
}

static void on_clip(const uint8_t *clip, size_t len, bool silent)
{
    translate(pressed_for, clip, len, silent);
}

/* ---------- for self tests ---------- */

void translate_test(int dir, const uint8_t *clip, size_t len, bool silent)
{
    lvgl_port_lock(0);
    sel = dir;
    refresh();
    lvgl_port_unlock();
    translate(dir, clip, len, silent);
}

bool translate_test_result(int dir, const char **heard_text, const char **translated, const char **error)
{
    *heard_text = results[dir].heard;
    *translated = results[dir].text;
    *error = results[dir].error;
    return results[dir].aac != NULL;
}

const app_t app_translate = {
    .name = "Translate",
    .icon = ICON_TRANSLATE,
    .color = 0x7E57C2,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
