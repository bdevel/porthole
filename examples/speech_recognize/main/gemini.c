#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/lock.h>
#include <time.h>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "alarm.h"
#include "net.h"
#include "settings.h"
#include "gemini.h"

static const char *TAG = "gemini";

#define API          "https://generativelanguage.googleapis.com/v1beta/models/"
#define BODY_MAX     (4 * 1024 * 1024)  // a spoken answer of about a minute and a half
#define RATE         (16000)            // of recordings
#define TURNS        (8)                // remembered, for follow up questions
#define FORGET_US    (30LL * 60 * 1000000)  // a new conversation after half an hour
#define HEARD_MAX    (600)
#define REPLY_MAX    (1500)
#define AUDIO_MARK   "@AUDIO@"

typedef struct {
    char heard[HEARD_MAX];
    char reply[REPLY_MAX];
} turn_t;

static _lock_t lock;          // one request at a time
static void (*stage_cb)(gemini_stage_t stage);

void gemini_on_stage(void (*cb)(gemini_stage_t stage))
{
    stage_cb = cb;
}

static void stage(gemini_stage_t s)
{
    if (stage_cb) {
        stage_cb(s);
    }
}
static turn_t *turns;         // the conversation, oldest first, in PSRAM
static int turn_count;
static int64_t last_turn_us;

bool gemini_has_key(void)
{
    return CONFIG_WATCHER_GEMINI_KEY[0] != '\0';
}

bool gemini_chosen(void)
{
    return gemini_has_key() && !settings_voice_mac();
}

bool gemini_ready(void)
{
    return CONFIG_WATCHER_GEMINI_KEY[0] != '\0' && net_connected();
}

void gemini_forget(void)
{
    _lock_acquire(&lock);
    turn_count = 0;
    _lock_release(&lock);
}

/* ---------- HTTPS ---------- */

static esp_http_client_handle_t open_post_to(const char *model, const char *method, size_t len)
{
    char url[220];
    snprintf(url, sizeof(url), API "%s:%s", model, method);
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 60000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c == NULL) {
        return NULL;
    }
    esp_http_client_set_header(c, "Content-Type", "application/json");
    esp_http_client_set_header(c, "x-goog-api-key", CONFIG_WATCHER_GEMINI_KEY);
    if (esp_http_client_open(c, len) != ESP_OK) {
        esp_http_client_cleanup(c);
        return NULL;
    }
    return c;
}

static esp_http_client_handle_t open_post(const char *model, size_t len)
{
    return open_post_to(model, "generateContent", len);
}

static bool send_all(esp_http_client_handle_t c, const char *data, size_t len)
{
    while (len > 0) {
        int n = esp_http_client_write(c, data, len > 8192 ? 8192 : len);
        if (n <= 0) {
            return false;
        }
        data += n;
        len -= n;
    }
    return true;
}

// The whole answer, in PSRAM with a 0 at the end. NULL if it could not be read.
static char *read_body(esp_http_client_handle_t c, size_t *len);

static char *read_answer(esp_http_client_handle_t c, int *status, size_t *len)
{
    stage(GEMINI_WAITING);
    esp_http_client_fetch_headers(c);
    stage(GEMINI_RECEIVING);
    *status = esp_http_client_get_status_code(c);
    return read_body(c, len);
}

// The rest of the answer, once its headers are read.
static char *read_body(esp_http_client_handle_t c, size_t *len)
{
    size_t cap = 16 * 1024, got = 0;
    char *body = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM);
    while (body) {
        if (got == cap) {
            if (cap >= BODY_MAX) {
                ESP_LOGW(TAG, "The answer is over %d bytes", BODY_MAX);
                heap_caps_free(body);
                return NULL;
            }
            cap *= 2;
            char *bigger = heap_caps_realloc(body, cap + 1, MALLOC_CAP_SPIRAM);
            if (bigger == NULL) {
                heap_caps_free(body);
                return NULL;
            }
            body = bigger;
        }
        int n = esp_http_client_read(c, body + got, cap - got);
        if (n < 0) {
            heap_caps_free(body);
            return NULL;
        }
        if (n == 0) {
            break;
        }
        got += n;
    }
    if (body) {
        body[got] = '\0';
        *len = got;
    }
    return body;
}

static void finish(esp_http_client_handle_t c)
{
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
}

// The reason in an error answer, such as "API key not valid".
static void error_text(const char *body, int status, char *err, size_t n)
{
    cJSON *j = cJSON_Parse(body);
    const char *msg = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(j, "error"), "message"));
    if (msg) {
        snprintf(err, n, "Gemini said: %s", msg);
    } else {
        snprintf(err, n, "Gemini answered %d.", status);
    }
    ESP_LOGW(TAG, "Answer %d: %s", status, msg ? msg : "(no message)");
    cJSON_Delete(j);
}

/* ---------- base64, streamed so a recording is never copied ---------- */

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_len(size_t n)
{
    return (n + 2) / 3 * 4;
}

static void b64_encode(const uint8_t *in, size_t n, char *out)
{
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        *out++ = B64[v >> 18 & 63];
        *out++ = B64[v >> 12 & 63];
        *out++ = i + 1 < n ? B64[v >> 6 & 63] : '=';
        *out++ = i + 2 < n ? B64[v & 63] : '=';
    }
}

// Decodes in place, skipping anything that is not base64 (such as a \ before
// a /). Stops at the closing quote. Returns the number of bytes.
static size_t b64_decode_in_place(char *s)
{
    uint32_t v = 0;
    int bits = 0;
    size_t out = 0;
    for (char *p = s; *p && *p != '"'; p++) {
        const char *at = strchr(B64, *p);
        if (*p == '=' || at == NULL) {
            continue;
        }
        v = v << 6 | (uint32_t)(at - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            s[out++] = (char)(v >> bits & 0xFF);
        }
    }
    return out;
}

/* ---------- hearing ---------- */

typedef struct __attribute__((packed)) {
    char riff[4];
    uint32_t riff_size;
    char wave[4], fmt[4];
    uint32_t fmt_size;
    uint16_t format, channels;
    uint32_t rate, byte_rate;
    uint16_t align, bits;
    char data[4];
    uint32_t data_size;
} wav_header_t;

// Sends the WAV header and the samples as one base64 string.
static bool send_wav_base64(esp_http_client_handle_t c, const uint8_t *pcm, size_t len)
{
    wav_header_t h = {
        { 'R', 'I', 'F', 'F' }, 36 + len, { 'W', 'A', 'V', 'E' }, { 'f', 'm', 't', ' ' }, 16, 1, 1, RATE, RATE * 2, 2, 16,
        { 'd', 'a', 't', 'a' }, len,
    };
    enum { IN = 3 * 1024 };
    uint8_t *chunk = heap_caps_malloc(IN, MALLOC_CAP_SPIRAM);
    char *out = heap_caps_malloc(b64_len(IN), MALLOC_CAP_SPIRAM);
    bool ok = chunk && out;
    size_t total = sizeof(h) + len, done = 0;
    while (ok && done < total) {
        size_t n = 0;
        while (n < IN && done + n < total) {  // header first, then the samples
            size_t at = done + n;
            chunk[n++] = at < sizeof(h) ? ((const uint8_t *)&h)[at] : pcm[at - sizeof(h)];
        }
        b64_encode(chunk, n, out);
        ok = send_all(c, out, b64_len(n));
        done += n;
    }
    heap_caps_free(chunk);
    heap_caps_free(out);
    return ok;
}

static cJSON *text_part(const char *text)
{
    cJSON *part = cJSON_CreateObject();
    cJSON_AddStringToObject(part, "text", text);
    return part;
}

static cJSON *turn(const char *role, const char *text)
{
    cJSON *t = cJSON_CreateObject();
    cJSON_AddStringToObject(t, "role", role);
    cJSON *parts = cJSON_AddArrayToObject(t, "parts");
    cJSON_AddItemToArray(parts, text_part(text));
    return t;
}

// The request, with AUDIO_MARK where the recording goes.
static char *hear_request(const char *instructions, bool chat)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *sys = cJSON_AddObjectToObject(root, "systemInstruction");
    cJSON_AddItemToArray(cJSON_AddArrayToObject(sys, "parts"), text_part(instructions));

    cJSON *contents = cJSON_AddArrayToObject(root, "contents");
    for (int i = 0; chat && i < turn_count; i++) {
        cJSON_AddItemToArray(contents, turn("user", turns[i].heard));
        cJSON *answer = cJSON_CreateObject();
        cJSON_AddStringToObject(answer, "heard", turns[i].heard);
        cJSON_AddStringToObject(answer, "reply", turns[i].reply);
        char *as_json = cJSON_PrintUnformatted(answer);
        cJSON_AddItemToArray(contents, turn("model", as_json ? as_json : turns[i].reply));
        cJSON_free(as_json);
        cJSON_Delete(answer);
    }
    cJSON *now = cJSON_CreateObject();
    cJSON_AddStringToObject(now, "role", "user");
    cJSON *audio = cJSON_CreateObject();
    cJSON_AddStringToObject(audio, "mimeType", "audio/wav");
    cJSON_AddStringToObject(audio, "data", AUDIO_MARK);
    cJSON *part = cJSON_CreateObject();
    cJSON_AddItemToObject(part, "inlineData", audio);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(now, "parts"), part);
    cJSON_AddItemToArray(contents, now);

    cJSON *gen = cJSON_AddObjectToObject(root, "generationConfig");
    cJSON_AddStringToObject(gen, "responseMimeType", "application/json");
    cJSON *schema = cJSON_AddObjectToObject(gen, "responseSchema");
    cJSON_AddStringToObject(schema, "type", "OBJECT");
    cJSON *props = cJSON_AddObjectToObject(schema, "properties");
    cJSON_AddStringToObject(cJSON_AddObjectToObject(props, "heard"), "type", "STRING");
    cJSON_AddStringToObject(cJSON_AddObjectToObject(props, "reply"), "type", "STRING");
    cJSON *required = cJSON_AddArrayToObject(schema, "required");
    cJSON_AddItemToArray(required, cJSON_CreateString("heard"));
    cJSON_AddItemToArray(required, cJSON_CreateString("reply"));

    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return s;
}

// The text of the first answer, skipping any thoughts. Owned by j.
static const char *answer_text(cJSON *j)
{
    cJSON *cand = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(j, "candidates"), 0);
    cJSON *parts = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cand, "content"), "parts");
    cJSON *part;
    cJSON_ArrayForEach(part, parts) {
        const char *t = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(part, "text"));
        if (t && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(part, "thought"))) {
            return t;
        }
    }
    return NULL;
}

static void remember(const char *heard, const char *reply)
{
    if (turns == NULL && (turns = heap_caps_calloc(TURNS, sizeof(turn_t), MALLOC_CAP_SPIRAM)) == NULL) {
        return;
    }
    if (turn_count == TURNS) {
        memmove(&turns[0], &turns[1], (TURNS - 1) * sizeof(turn_t));
        turn_count--;
    }
    strlcpy(turns[turn_count].heard, heard, HEARD_MAX);
    strlcpy(turns[turn_count].reply, reply, REPLY_MAX);
    turn_count++;
    last_turn_us = esp_timer_get_time();
}

bool gemini_hear(const char *instructions, bool chat, const uint8_t *pcm, size_t len, char *heard, size_t heard_len,
                 char *reply, size_t reply_len, char *err, size_t err_len)
{
    heard[0] = reply[0] = err[0] = '\0';
    if (!gemini_ready()) {
        snprintf(err, err_len, CONFIG_WATCHER_GEMINI_KEY[0] ? "The Watcher is not on Wi-Fi." : "No Gemini key. Run make gemini.");
        return false;
    }
    _lock_acquire(&lock);
    if (chat && esp_timer_get_time() - last_turn_us > FORGET_US) {
        turn_count = 0;
    }
    int64_t t0 = esp_timer_get_time();
    char *request = hear_request(instructions, chat);
    char *mark = request ? strstr(request, AUDIO_MARK) : NULL;
    bool ok = false;
    if (mark == NULL) {
        snprintf(err, err_len, "Out of memory.");
    } else {
        size_t before = mark - request, after = strlen(mark + strlen(AUDIO_MARK));
        size_t total = before + b64_len(sizeof(wav_header_t) + len) + after;
        net_wake();
        esp_http_client_handle_t c = open_post(CONFIG_WATCHER_GEMINI_MODEL, total);
        if (c == NULL) {
            snprintf(err, err_len, "Could not reach Gemini.");
        } else if (!send_all(c, request, before) || !send_wav_base64(c, pcm, len) ||
                   !send_all(c, mark + strlen(AUDIO_MARK), after)) {
            snprintf(err, err_len, "Sending to Gemini stopped.");
            finish(c);
        } else {
            int status = 0;
            size_t body_len = 0;
            char *body = read_answer(c, &status, &body_len);
            finish(c);
            ESP_LOGI(TAG, "Sent %u ms of speech, answer %d (%u bytes) after %d ms", (unsigned)(len * 1000 / (RATE * 2)),
                     status, (unsigned)body_len, (int)((esp_timer_get_time() - t0) / 1000));
            if (body == NULL) {
                snprintf(err, err_len, "Gemini's answer could not be read.");
            } else if (status != 200) {
                error_text(body, status, err, err_len);
            } else {
                cJSON *j = cJSON_Parse(body);
                const char *text = answer_text(j);
                cJSON *answer = text ? cJSON_Parse(text) : NULL;
                const char *h = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer, "heard"));
                const char *r = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer, "reply"));
                if (h && r) {
                    strlcpy(heard, h, heard_len);
                    strlcpy(reply, r, reply_len);
                    ok = true;
                    if (chat && h[0]) {
                        remember(h, r);
                    }
                } else if (text) {
                    strlcpy(reply, text, reply_len);  // not in the shape asked for, but still an answer
                    ok = true;
                } else {
                    snprintf(err, err_len, "Gemini did not answer that.");
                    ESP_LOGW(TAG, "No answer in: %.200s", body);
                }
                cJSON_Delete(answer);
                cJSON_Delete(j);
            }
            heap_caps_free(body);
        }
        net_rest();
    }
    cJSON_free(request);
    _lock_release(&lock);
    return ok;
}

/* ---------- speaking ---------- */

static char *speak_request(const char *text, bool older_shape)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddItemToArray(cJSON_AddArrayToObject(root, "contents"), turn("user", text));
    cJSON *gen = cJSON_AddObjectToObject(root, "generationConfig");
    cJSON *modes = cJSON_AddArrayToObject(gen, "responseModalities");
    cJSON_AddItemToArray(modes, cJSON_CreateString("AUDIO"));
    cJSON *voice = cJSON_AddObjectToObject(cJSON_AddObjectToObject(gen, "speechConfig"), "voiceConfig");
    const char *name = settings_voice_female() ? CONFIG_WATCHER_GEMINI_VOICE_FEMALE : CONFIG_WATCHER_GEMINI_VOICE_MALE;
    if (older_shape) {
        cJSON_AddStringToObject(cJSON_AddObjectToObject(voice, "prebuiltVoiceConfig"), "voiceName", name);
    } else {
        cJSON_AddStringToObject(voice, "voice", name);
    }
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return s;
}

// Finds "key": "value" after from, and returns where the value starts.
static char *find_value(char *from, const char *key)
{
    char quoted[32];
    snprintf(quoted, sizeof(quoted), "\"%s\"", key);
    char *p = strstr(from, quoted);
    if (p == NULL) {
        return NULL;
    }
    p = strchr(p + strlen(quoted), '"');
    return p ? p + 1 : NULL;
}

// Turns the answer into samples, in place. Returns how many.
static size_t audio_from_answer(char *body, int *rate)
{
    char *inline_data = strstr(body, "\"inlineData\"");
    if (inline_data == NULL) {
        inline_data = strstr(body, "\"inline_data\"");
    }
    char *mime = inline_data ? find_value(inline_data, "mimeType") : NULL;
    if (inline_data && mime == NULL) {
        mime = find_value(inline_data, "mime_type");
    }
    char *data = inline_data ? find_value(inline_data, "data") : NULL;
    if (data == NULL) {
        return 0;
    }
    *rate = 24000;
    const char *r = mime ? strstr(mime, "rate=") : NULL;
    if (r && r < data) {
        *rate = atoi(r + 5);
    }
    size_t n = b64_decode_in_place(data);
    uint8_t *bytes = (uint8_t *)data;
    if (n > 12 && memcmp(bytes, "RIFF", 4) == 0) {  // a WAV: find its format and samples
        size_t at = 12, start = 0, size = 0;
        while (at + 8 <= n) {
            uint32_t chunk = bytes[at + 4] | bytes[at + 5] << 8 | bytes[at + 6] << 16 | (uint32_t)bytes[at + 7] << 24;
            if (memcmp(bytes + at, "fmt ", 4) == 0 && at + 16 <= n) {
                *rate = (int)(bytes[at + 12] | bytes[at + 13] << 8 | bytes[at + 14] << 16 | (uint32_t)bytes[at + 15] << 24);
            } else if (memcmp(bytes + at, "data", 4) == 0) {
                start = at + 8;
                size = chunk < n - start ? chunk : n - start;
                break;
            }
            at += 8 + chunk + (chunk & 1);
        }
        n = size;
        memmove(body, bytes + start, n);
    } else {
        memmove(body, bytes, n);
    }
    if (*rate < 8000 || *rate > 48000) {
        *rate = 24000;
    }
    return n / 2;
}

int16_t *gemini_speak(const char *text, size_t *samples, int *rate, char *err, size_t err_len)
{
    *samples = 0;
    err[0] = '\0';
    if (!gemini_ready() || text == NULL || text[0] == '\0') {
        snprintf(err, err_len, "Nothing to say, or no Gemini.");
        return NULL;
    }
    _lock_acquire(&lock);
    int16_t *out = NULL;
    net_wake();
    for (int attempt = 0; attempt < 2 && out == NULL && err[0] == '\0'; attempt++) {
        int64_t t0 = esp_timer_get_time();
        char *request = speak_request(text, attempt == 1);
        size_t len = request ? strlen(request) : 0;
        esp_http_client_handle_t c = request ? open_post(CONFIG_WATCHER_GEMINI_TTS_MODEL, len) : NULL;
        if (c == NULL || !send_all(c, request, len)) {
            snprintf(err, err_len, "Could not reach Gemini for the voice.");
            if (c) {
                finish(c);
            }
            cJSON_free(request);
            break;
        }
        cJSON_free(request);
        int status = 0;
        size_t body_len = 0;
        char *body = read_answer(c, &status, &body_len);
        finish(c);
        ESP_LOGI(TAG, "Voice answer %d (%u bytes) after %d ms", status, (unsigned)body_len,
                 (int)((esp_timer_get_time() - t0) / 1000));
        if (body == NULL) {
            snprintf(err, err_len, "The voice was too long, or could not be read.");
        } else if (status == 400 && attempt == 0) {
            error_text(body, status, err, err_len);
            ESP_LOGI(TAG, "Trying the older way of choosing a voice");
            err[0] = '\0';
        } else if (status != 200) {
            error_text(body, status, err, err_len);
        } else {
            *samples = audio_from_answer(body, rate);
            if (*samples == 0) {
                snprintf(err, err_len, "Gemini sent no voice.");
                ESP_LOGW(TAG, "No audio in: %.200s", body);
            } else {
                out = heap_caps_realloc(body, *samples * 2, MALLOC_CAP_SPIRAM);  // smaller, so this keeps it
                body = out ? NULL : body;
                if (out == NULL) {
                    snprintf(err, err_len, "Out of memory for the voice.");
                    break;
                }
                ESP_LOGI(TAG, "%u ms of voice at %d Hz", (unsigned)(*samples * 1000 / *rate), *rate);
            }
        }
        heap_caps_free(body);
    }
    net_rest();
    _lock_release(&lock);
    return out;
}

/* ---------- speaking, as it arrives ---------- */

#define EVENT_MAX (1024 * 1024)  // one piece of the answer

typedef struct {
    gemini_voice_cb cb;
    void *ctx;
    size_t samples;
    bool odd;          // a byte was left over from the last piece
    uint8_t carry;
} stream_state_t;

// One "data: {...}" line of the answer: its piece of voice goes to the callback.
static void stream_event(stream_state_t *st, char *json)
{
    char *inline_data = strstr(json, "\"inlineData\"");
    if (inline_data == NULL) {
        inline_data = strstr(json, "\"inline_data\"");
    }
    char *data = inline_data ? find_value(inline_data, "data") : NULL;
    if (data == NULL) {
        return;
    }
    char *mime = find_value(inline_data, "mimeType");
    if (mime == NULL) {
        mime = find_value(inline_data, "mime_type");
    }
    int rate = 24000;
    const char *r = mime ? strstr(mime, "rate=") : NULL;
    if (r && r < data) {
        rate = atoi(r + 5);
    }
    rate = rate < 8000 || rate > 48000 ? 24000 : rate;
    // Make room in front for a byte left over last time, then decode after it.
    size_t n = b64_decode_in_place(data);
    uint8_t *bytes = (uint8_t *)data;
    if (n > 12 && memcmp(bytes, "RIFF", 4) == 0) {  // a WAV header on the first piece
        size_t at = 12;
        while (at + 8 <= n && memcmp(bytes + at, "data", 4) != 0) {
            uint32_t size = bytes[at + 4] | bytes[at + 5] << 8 | bytes[at + 6] << 16 | (uint32_t)bytes[at + 7] << 24;
            if (memcmp(bytes + at, "fmt ", 4) == 0 && at + 16 <= n) {
                rate = (int)(bytes[at + 12] | bytes[at + 13] << 8 | bytes[at + 14] << 16 | (uint32_t)bytes[at + 15] << 24);
            }
            at += 8 + size + (size & 1);
        }
        at = at + 8 <= n ? at + 8 : n;
        bytes += at;
        n -= at;
    }
    if (st->odd && n > 0) {
        memmove(bytes + 1, bytes, n);
        bytes[0] = st->carry;
        n++;
        st->odd = false;
    }
    if (n & 1) {
        st->carry = bytes[n - 1];
        st->odd = true;
        n--;
    }
    if (n >= 2) {
        uint8_t *even = (uint8_t *)((uintptr_t)bytes & ~(uintptr_t)1);  // lined up for 16 bit samples
        if (even != bytes) {
            memmove(even, bytes, n);
        }
        st->cb((const int16_t *)even, n / 2, rate, st->ctx);
        st->samples += n / 2;
    }
}

bool gemini_speak_stream(const char *text, gemini_voice_cb cb, void *ctx, char *err, size_t err_len)
{
    err[0] = '\0';
    if (!gemini_ready() || text == NULL || text[0] == '\0') {
        snprintf(err, err_len, "Nothing to say, or no Gemini.");
        return false;
    }
    _lock_acquire(&lock);
    stream_state_t st = { .cb = cb, .ctx = ctx };
    net_wake();
    for (int attempt = 0; attempt < 2 && st.samples == 0 && err[0] == '\0'; attempt++) {
        int64_t t0 = esp_timer_get_time();
        char *request = speak_request(text, attempt == 1);
        size_t len = request ? strlen(request) : 0;
        esp_http_client_handle_t c = request ? open_post_to(CONFIG_WATCHER_GEMINI_TTS_MODEL, "streamGenerateContent?alt=sse", len) : NULL;
        bool sent = c && send_all(c, request, len);
        cJSON_free(request);
        if (!sent) {
            snprintf(err, err_len, "Could not reach Gemini for the voice.");
            if (c) {
                finish(c);
            }
            break;
        }
        stage(GEMINI_WAITING);
        esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (status != 200) {
            size_t body_len = 0;
            char *body = read_body(c, &body_len);
            if (status == 400 && attempt == 0) {
                ESP_LOGI(TAG, "Trying the older way of choosing a voice");
            } else {
                error_text(body ? body : "", status, err, err_len);
            }
            heap_caps_free(body);
            finish(c);
            continue;
        }
        stage(GEMINI_RECEIVING);
        size_t cap = 64 * 1024, used = 0;
        char *buf = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM);
        int64_t first_us = 0;
        while (buf) {
            if (used == cap) {
                if (cap >= EVENT_MAX) {
                    ESP_LOGW(TAG, "A piece of the voice was too big");
                    break;
                }
                char *bigger = heap_caps_realloc(buf, cap * 2 + 1, MALLOC_CAP_SPIRAM);
                if (bigger == NULL) {
                    break;
                }
                buf = bigger;
                cap *= 2;
            }
            int n = esp_http_client_read(c, buf + used, cap - used);
            if (n <= 0) {
                break;
            }
            used += n;
            buf[used] = '\0';
            char *line = buf, *nl;
            while ((nl = memchr(line, '\n', used - (line - buf))) != NULL) {
                *nl = '\0';
                if (strncmp(line, "data:", 5) == 0) {
                    size_t before = st.samples;
                    stream_event(&st, line + 5);
                    if (before == 0 && st.samples > 0) {
                        first_us = esp_timer_get_time();
                        ESP_LOGI(TAG, "First voice after %d ms", (int)((first_us - t0) / 1000));
                    }
                }
                line = nl + 1;
            }
            used -= line - buf;
            memmove(buf, line, used);
        }
        heap_caps_free(buf);
        finish(c);
        ESP_LOGI(TAG, "Streamed %u ms of voice, done after %d ms", (unsigned)(st.samples * 1000 / 24000),
                 (int)((esp_timer_get_time() - t0) / 1000));
        if (st.samples == 0 && err[0] == '\0') {
            snprintf(err, err_len, "Gemini sent no voice.");
        }
    }
    net_rest();
    _lock_release(&lock);
    return st.samples > 0;
}
