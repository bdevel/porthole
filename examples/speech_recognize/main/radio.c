// Internet radio. Two tasks and a buffer between them:
//
//   net task:  HTTP GET the stream (following redirects), take out the ICY
//              metadata that carries song titles, push MP3 into the buffer
//   play task: wait for a little buffered, decode MP3 or AAC, mix to mono, play
//
// Starting or stopping bumps a generation number; both tasks notice and drop
// what they were doing, so switching stations never mixes two streams.

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_audio_dec_default.h"
#include "esp_audio_simple_dec_default.h"
#include "esp_audio_simple_dec.h"
#include "esp_aac_dec.h"
#include "sensecap-watcher.h"
#include "apps.h"
#include "net.h"
#include "settings.h"
#include "radio.h"

static const char *TAG = "radio";

#define STATIONS_PATH "/sdcard/radio.txt"
#define STATIONS_MAX  (50)

// Written to radio.txt when there is none.
static const radio_station_t built_in[] = {
    { "KUOW", "94.9 FM, NPR news, Seattle",
      "http://playerservices.streamtheworld.com/api/livestream-redirect/KUOWFM_HIGH_MP3.mp3" },
    { "KNKX", "88.5 FM, jazz, blues and NPR",
      "http://knkx-live-a.edge.audiocdn.com/6284_128k" },
    { "C89.5", "89.5 FM, dance, Seattle",
      "http://knhc-ice.streamguys1.com/live" },
    { "Christmas", "The Christmas Station, no ads",
      "http://stream.thechristmasstation.org/main/64.aac" },
    { "Jack 96.5", "KJAQ, a bit of everything",
      "http://stream.revma.ihrhls.com/zc7788" },
    { "NW Newsradio", "KNWN, 1000 AM and 97.7 FM",
      "http://playerservices.streamtheworld.com/api/livestream-redirect/KNWNAM.mp3" },
    { "Seattle Sports", "KIRO, 710 AM",
      "http://bonneville.cdnstream1.com/2642_64.mp3" },
};

const radio_station_t *radio_stations = built_in;
int radio_station_count = sizeof(built_in) / sizeof(built_in[0]);

static const char *STATIONS_HELP =
    "# Radio stations for the Radio app, one per line, in the order shown:\n"
    "#\n"
    "#   name | what it is | stream address\n"
    "#\n"
    "# The middle part can be left out (name | stream address). The stream must\n"
    "# be MP3 or AAC over plain http, not https. Lines starting with # are\n"
    "# ignored. Restart the Watcher after changing this file. Delete it to get\n"
    "# the built in stations back.\n\n";

// Copies at most n - 1 bytes of s, without cutting a letter in half.
static void copy_field(char *out, size_t n, const char *s)
{
    size_t len = strlen(s);
    if (len >= n) {
        len = n - 1;
        while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) {
            len--;  // the middle of a UTF-8 letter
        }
    }
    memcpy(out, s, len);
    out[len] = '\0';
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) {
        s++;
    }
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) {
        *--end = '\0';
    }
    return s;
}

// One line of radio.txt. False, with the reason, if it is not a station.
static bool parse_station(char *line, radio_station_t *st, const char **why)
{
    char *part[4];
    int n = 0;
    for (char *p = line; n < 4; n++) {
        part[n] = p;
        char *bar = strchr(p, '|');
        if (bar == NULL) {
            n++;
            break;
        }
        *bar = '\0';
        p = bar + 1;
    }
    if (n < 2 || n > 3) {
        *why = "needs a name and an address, with | between them";
        return false;
    }
    const char *name = trim(part[0]), *url = trim(part[n - 1]);
    if (*name == '\0') {
        *why = "has no name";
        return false;
    }
    if (strncmp(url, "http://", 7) != 0) {
        *why = strncmp(url, "https://", 8) == 0 ? "is https, which the radio cannot play" : "has no http:// address";
        return false;
    }
    if (strlen(url) >= sizeof(st->url)) {
        *why = "has an address that is too long";
        return false;
    }
    copy_field(st->name, sizeof(st->name), name);
    copy_field(st->about, sizeof(st->about), n == 3 ? trim(part[1]) : "");
    copy_field(st->url, sizeof(st->url), url);
    return true;
}

static void write_built_in(void)
{
    FILE *f = fopen(STATIONS_PATH, "w");
    if (f == NULL) {
        ESP_LOGW(TAG, "Could not write %s", STATIONS_PATH);
        return;
    }
    fputs(STATIONS_HELP, f);
    for (int i = 0; i < sizeof(built_in) / sizeof(built_in[0]); i++) {
        fprintf(f, "%s | %s | %s\n", built_in[i].name, built_in[i].about, built_in[i].url);
    }
    fclose(f);
    ESP_LOGI(TAG, "Wrote the built in stations to %s", STATIONS_PATH);
}

static void load_stations(void)
{
    if (!sdcard_ok) {
        return;
    }
    FILE *f = fopen(STATIONS_PATH, "r");
    if (f == NULL) {
        write_built_in();
        return;
    }
    radio_station_t *list = heap_caps_calloc(STATIONS_MAX, sizeof(*list), MALLOC_CAP_SPIRAM);
    char *line = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    int count = 0, number = 0;
    while (list && line && fgets(line, 512, f)) {
        number++;
        char *s = trim(line);
        if (*s == '\0' || *s == '#') {
            continue;
        }
        const char *why = "";
        if (count == STATIONS_MAX) {
            ESP_LOGW(TAG, "%s: only the first %d stations are used", STATIONS_PATH, STATIONS_MAX);
            break;
        } else if (parse_station(s, &list[count], &why)) {
            count++;
        } else {
            ESP_LOGW(TAG, "%s line %d %s, so it is left out", STATIONS_PATH, number, why);
        }
    }
    fclose(f);
    heap_caps_free(line);
    if (count == 0) {
        ESP_LOGW(TAG, "No stations in %s, using the built in ones", STATIONS_PATH);
        heap_caps_free(list);
        return;
    }
    radio_stations = list;
    radio_station_count = count;
    ESP_LOGI(TAG, "%d stations from %s", count, STATIONS_PATH);
}

#define BUFFER_BYTES   (96 * 1024)   // about 6 s at 128 kbit/s
#define START_BYTES    (24 * 1024)   // start playing with about 1.5 s in hand
#define NET_CHUNK      (2048)
#define PCM_MAX        (8 * 1024)    // one MP3 frame is at most 1152 x 2 ch x 2 bytes

static StreamBufferHandle_t sb;
static volatile int gen;             // bumped on every play and stop
static volatile int stream_gen;      // the gen whose audio is now going into the buffer
static volatile int want = -1;       // station to play, -1 for none
static volatile int current;
static volatile radio_state_t state = RADIO_STOPPED;
static volatile bool speaker_busy;   // the play task has the codec open
static char title[128];
static portMUX_TYPE title_lock = portMUX_INITIALIZER_UNLOCKED;
static int metaint;                  // ICY metadata interval from the headers
static volatile bool volume_dirty;
static volatile bool header_aac;     // Content-Type said AAC
static volatile bool stream_aac;     // ...for the stream now in the buffer

/* ---------- control ---------- */

void radio_play(int station)
{
    if (station < 0 || station >= radio_station_count) {
        return;
    }
    current = station;
    want = station;
    gen++;
    state = RADIO_CONNECTING;
    taskENTER_CRITICAL(&title_lock);
    title[0] = '\0';
    taskEXIT_CRITICAL(&title_lock);
    ESP_LOGI(TAG, "Playing %s", radio_stations[station].name);
}

void radio_stop(void)
{
    if (want >= 0) {
        ESP_LOGI(TAG, "Stopping");
    }
    want = -1;
    gen++;
    state = RADIO_STOPPED;
}

void radio_stop_and_wait(void)
{
    radio_stop();
    for (int i = 0; i < 100 && speaker_busy; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void radio_volume_changed(void)
{
    volume_dirty = true;
}

bool radio_playing(void) { return want >= 0; }
radio_state_t radio_state(void) { return state; }
int radio_station(void) { return current; }

void radio_title(char *buf, int len)
{
    taskENTER_CRITICAL(&title_lock);
    strlcpy(buf, title, len);
    taskEXIT_CRITICAL(&title_lock);
}

/* ---------- network ---------- */

static esp_err_t on_http_event(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_HEADER && strcasecmp(e->header_key, "icy-metaint") == 0) {
        metaint = atoi(e->header_value);
    }
    if (e->event_id == HTTP_EVENT_ON_HEADER && strcasecmp(e->header_key, "Content-Type") == 0) {
        header_aac = strcasestr(e->header_value, "aac") != NULL;  // audio/aac, audio/aacp
    }
    return ESP_OK;
}

// Copies the value of key="value" (key includes the =") to out.
static void quoted(const char *s, const char *key, char *out, size_t size)
{
    const char *v = strstr(s, key);
    out[0] = '\0';
    if (v) {
        v += strlen(key);
        const char *end = strstr(v, "\",");  // a quote on its own can be part of a title
        size_t n = end ? (size_t)(end - v) : strcspn(v, "\"");
        strlcpy(out, v, n + 1 < size ? n + 1 : size);
    }
}

// Picks StreamTitle='...' out of an ICY metadata block.
static void parse_metadata(const char *meta)
{
    const char *p = strstr(meta, "StreamTitle='");
    if (p == NULL) {
        return;
    }
    p += 13;
    const char *end = strstr(p, "';");
    int n = end ? (int)(end - p) : (int)strlen(p);
    char t[sizeof(title)];
    n = n < (int)sizeof(t) - 1 ? n : (int)sizeof(t) - 1;
    memcpy(t, p, n);
    t[n] = '\0';
    if (strncmp(p, "title=\"", 7) == 0) {  // iHeart stations: title="Song",artist="Band",url=...
        char song[60], artist[60];
        quoted(p, "title=\"", song, sizeof(song));
        quoted(p, "artist=\"", artist, sizeof(artist));
        snprintf(t, sizeof(t), "%s%s%s", artist, artist[0] && song[0] ? " - " : "", song);
    }
    taskENTER_CRITICAL(&title_lock);
    bool changed = strcmp(t, title) != 0;
    strlcpy(title, t, sizeof(title));
    taskEXIT_CRITICAL(&title_lock);
    if (changed && t[0]) {
        ESP_LOGI(TAG, "Now playing: %s", t);
    }
}

// Reads exactly n bytes unless the stream ends or the station changes.
static bool read_full(esp_http_client_handle_t c, char *buf, int n, int my_gen)
{
    for (int got = 0; got < n;) {
        int r = esp_http_client_read(c, buf + got, n - got);
        if (r <= 0 || gen != my_gen) {
            return false;
        }
        got += r;
    }
    return true;
}

static void stream(int station, int my_gen, char *buf)
{
    esp_http_client_config_t cfg = {
        .url = radio_stations[station].url,
        .timeout_ms = 8000,
        .buffer_size = 4096,
        .user_agent = "SenseCAP-Watcher",
        .event_handler = on_http_event,
        .disable_auto_redirect = true,  // handled below, open() does not follow them
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c == NULL) {
        return;
    }
    esp_http_client_set_header(c, "Icy-MetaData", "1");

    int status = 0;
    for (int hop = 0; hop < 4; hop++) {
        metaint = 0;
        header_aac = false;
        if (esp_http_client_open(c, 0) != ESP_OK) {
            status = -1;
            break;
        }
        esp_http_client_fetch_headers(c);
        status = esp_http_client_get_status_code(c);
        if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) {
            break;
        }
        esp_http_client_set_redirection(c);  // follow Location
        esp_http_client_close(c);
    }
    if (status != 200) {
        ESP_LOGW(TAG, "%s answered %d", radio_stations[station].name, status);
        state = RADIO_ERROR;
        esp_http_client_cleanup(c);
        return;
    }
    ESP_LOGI(TAG, "Connected to %s, %s (metadata every %d bytes)", radio_stations[station].name,
             header_aac ? "AAC" : "MP3", metaint);
    // Let the play task drain anything left from the previous station, then
    // mark where this one starts.
    for (int i = 0; i < 100 && !xStreamBufferIsEmpty(sb) && gen == my_gen; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    stream_aac = header_aac;
    stream_gen = my_gen;
    if (state == RADIO_CONNECTING || state == RADIO_ERROR) {
        state = RADIO_BUFFERING;
    }

    int until_meta = metaint;
    while (gen == my_gen) {
        int want_n = NET_CHUNK;
        if (metaint && until_meta < want_n) {
            want_n = until_meta;
        }
        int r = want_n > 0 ? esp_http_client_read(c, buf, want_n) : 0;
        if (want_n > 0 && r <= 0) {
            ESP_LOGW(TAG, "Stream ended, reconnecting");
            break;
        }
        // Push into the buffer, waiting while it is full but noticing a station change.
        for (int sent = 0; sent < r && gen == my_gen;) {
            sent += xStreamBufferSend(sb, buf + sent, r - sent, pdMS_TO_TICKS(200));
        }
        if (metaint) {
            until_meta -= r;
            if (until_meta == 0) {
                char len_byte;
                if (!read_full(c, &len_byte, 1, my_gen)) {
                    break;
                }
                int len = (unsigned char)len_byte * 16;
                if (len > 0) {
                    if (!read_full(c, buf, len, my_gen)) {
                        break;
                    }
                    buf[len] = '\0';
                    parse_metadata(buf);
                }
                until_meta = metaint;
            }
        }
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
}

static void net_task(void *arg)
{
    char *buf = heap_caps_malloc(16 * 255 + 1 + NET_CHUNK, MALLOC_CAP_SPIRAM);  // a chunk or the largest metadata block
    while (1) {
        int station = want;
        int my_gen = gen;
        if (station < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        net_wake();
        stream(station, my_gen, buf);
        net_rest();
        if (gen == my_gen) {
            vTaskDelay(pdMS_TO_TICKS(2000));  // dropped or refused: try again shortly
        }
    }
}

/* ---------- playback ---------- */

static void play_task(void *arg)
{
    uint8_t *in = heap_caps_malloc(NET_CHUNK, MALLOC_CAP_SPIRAM);
    uint8_t *pcm = heap_caps_malloc(PCM_MAX, MALLOC_CAP_SPIRAM);
    int pcm_cap = PCM_MAX;

    while (1) {
        if (want < 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        int my_gen = gen;
        esp_audio_simple_dec_handle_t dec = NULL;  // opened once the stream says what it is
        int rate = 0;
        bool started = false;

        while (gen == my_gen) {
            if (stream_gen != my_gen) {
                // Still the previous station's data: throw it away.
                xStreamBufferReceive(sb, in, NET_CHUNK, pdMS_TO_TICKS(50));
                continue;
            }
            if (dec == NULL) {
                esp_aac_dec_cfg_t aac = ESP_AAC_DEC_CONFIG_DEFAULT();
                aac.aac_plus_enable = true;  // most AAC stations are AAC+, which sounds muffled without this
                esp_audio_simple_dec_cfg_t dcfg = { .dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_MP3 };
                if (stream_aac) {
                    dcfg = (esp_audio_simple_dec_cfg_t){ .dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_AAC,
                                                         .dec_cfg = &aac, .cfg_size = sizeof(aac) };
                }
                if (esp_audio_simple_dec_open(&dcfg, &dec) != ESP_AUDIO_ERR_OK) {
                    ESP_LOGE(TAG, "Could not open the decoder");
                    dec = NULL;
                    vTaskDelay(pdMS_TO_TICKS(1000));
                    continue;
                }
            }
            if (!started) {
                // Fill up first, so short network hiccups do not stutter.
                if (xStreamBufferBytesAvailable(sb) < START_BYTES) {
                    if (state == RADIO_PLAYING) {
                        state = RADIO_BUFFERING;
                    }
                    vTaskDelay(pdMS_TO_TICKS(50));
                    continue;
                }
                started = true;
            }
            size_t n = xStreamBufferReceive(sb, in, NET_CHUNK, pdMS_TO_TICKS(1000));
            if (n == 0) {
                started = false;  // ran dry: wait to refill
                continue;
            }
            esp_audio_simple_dec_raw_t raw = { .buffer = in, .len = n };
            while (raw.len && gen == my_gen) {
                esp_audio_simple_dec_out_t out = { .buffer = pcm, .len = pcm_cap };
                esp_audio_err_t err = esp_audio_simple_dec_process(dec, &raw, &out);
                if (err == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
                    uint8_t *bigger = heap_caps_realloc(pcm, out.needed_size, MALLOC_CAP_SPIRAM);
                    if (bigger == NULL) {
                        break;
                    }
                    pcm = bigger;
                    pcm_cap = out.needed_size;
                    continue;
                }
                if (err != ESP_AUDIO_ERR_OK) {
                    ESP_LOGW(TAG, "Decode error %d, skipping", err);
                    break;
                }
                if (out.decoded_size) {
                    esp_audio_simple_dec_info_t info = { 0 };
                    esp_audio_simple_dec_get_info(dec, &info);
                    if ((int)info.sample_rate != rate) {
                        rate = info.sample_rate;
                        ESP_LOGI(TAG, "Stream is %d Hz, %d channel(s)", rate, info.channel);
                        speaker_busy = true;
                        bsp_codec_set_fs(rate, 16, 1);
                        bsp_codec_volume_set(LV_MIN(settings_volume(), 95), NULL);
                    }
                    // Mix to mono for the one speaker, in place.
                    int16_t *s = (int16_t *)pcm;
                    size_t frames = out.decoded_size / 2 / LV_MAX(info.channel, 1);
                    if (info.channel == 2) {
                        for (size_t i = 0; i < frames; i++) {
                            s[i] = (int16_t)(((int)s[2 * i] + s[2 * i + 1]) / 2);
                        }
                    }
                    state = RADIO_PLAYING;
                    if (volume_dirty) {
                        volume_dirty = false;
                        bsp_codec_volume_set(LV_MIN(settings_volume(), 95), NULL);
                    }
                    size_t done = 0;
                    bsp_i2s_write(pcm, frames * 2, &done, 0);
                }
                raw.len -= raw.consumed;
                raw.buffer += raw.consumed;
            }
        }
        if (dec) {
            esp_audio_simple_dec_close(dec);
        }
        if (speaker_busy) {
            bsp_codec_dev_stop();
            speaker_busy = false;
        }
    }
}

void radio_init(void)
{
    load_stations();
    esp_audio_dec_register_default();
    esp_audio_simple_dec_register_default();
    sb = xStreamBufferCreateWithCaps(BUFFER_BYTES, 1, MALLOC_CAP_SPIRAM);
    assert(sb);
    BaseType_t ok = xTaskCreateWithCaps(net_task, "radio_net", 6144, NULL, 5, NULL, MALLOC_CAP_SPIRAM);
    ok &= xTaskCreateWithCaps(play_task, "radio_play", 16 * 1024, NULL, 6, NULL, MALLOC_CAP_SPIRAM);
    assert(ok == pdPASS);
}
