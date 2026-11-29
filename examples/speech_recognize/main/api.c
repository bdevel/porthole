// The Watcher's HTTP API. Anything on the network that knows the token can
// send it messages and questions. It cannot read the camera, microphone or
// files. See MESSAGES.md at the repo root for the full reference.
//
//   POST /message   JSON, or a JPEG body with the fields in the query string
//   POST /ask       JSON, waits until the question is answered
//   GET  /status

#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "cJSON.h"
#include "mbedtls/base64.h"
#include "sensecap-watcher.h"
#include "api.h"
#include "apps.h"
#include "messages.h"
#include "net.h"
#include "settings.h"

static const char *TAG = "api";

#define JPEG_MAX        (640 * 1024)
#define AUDIO_MAX       (2600 * 1024)  // about 80 s of 16 kHz mono
#define JSON_MAX        ((JPEG_MAX + AUDIO_MAX) * 4 / 3 + 16 * 1024)  // both, in base64
#define ASK_DEFAULT_S   (120)
#define ASK_MAX_S       (3600)

static volatile bool asking;

/* ---------- helpers ---------- */

static esp_err_t reply(httpd_req_t *req, const char *status, cJSON *body)
{
    char *s = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_sendstr(req, s ? s : "{}");
    free(s);
    return err;
}

static esp_err_t fail(httpd_req_t *req, const char *status, const char *error)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", error);
    return reply(req, status, o);
}

static bool authorized(httpd_req_t *req)
{
    const char *token = CONFIG_WATCHER_API_TOKEN;
    if (token[0] == '\0') {
        return false;  // no token set: refuse everything
    }
    char got[96] = "";
    if (httpd_req_get_hdr_value_str(req, "Authorization", got, sizeof(got)) != ESP_OK) {
        return false;
    }
    char want[96];
    snprintf(want, sizeof(want), "Bearer %s", token);
    // Compare every byte so the time taken does not leak how much matched.
    size_t n = strlen(want);
    unsigned diff = strlen(got) ^ n;
    for (size_t i = 0; i < n; i++) {
        diff |= (unsigned char)got[i] ^ (unsigned char)want[i];
    }
    return diff == 0;
}

// Reads the whole body into PSRAM. Returns NULL (and sends the error) if it
// is missing, too large, or the connection drops.
static char *read_body(httpd_req_t *req, size_t max, size_t *len)
{
    if (req->content_len == 0) {
        fail(req, "400 Bad Request", "empty body");
        return NULL;
    }
    if (req->content_len > max) {
        fail(req, "413 Payload Too Large", "body too large");
        return NULL;
    }
    char *buf = heap_caps_malloc(req->content_len + 1, MALLOC_CAP_SPIRAM);
    if (buf == NULL) {
        fail(req, "507 Insufficient Storage", "out of memory");
        return NULL;
    }
    size_t got = 0;
    int timeouts = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) {
            continue;
        }
        if (r <= 0) {
            ESP_LOGW(TAG, "Body stopped after %u of %u bytes (recv %d)", (unsigned)got, (unsigned)req->content_len, r);
            heap_caps_free(buf);
            return NULL;
        }
        got += r;
    }
    buf[got] = '\0';
    *len = got;
    return buf;
}

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '+') {
            *o++ = ' ';
        } else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[3] = { s[1], s[2], 0 };
            *o++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *o++ = *s;
        }
    }
    *o = '\0';
}

static bool parse_color(const char *s, uint32_t *out)
{
    if (s == NULL || *s == '\0' || strcasecmp(s, "off") == 0) {
        return false;
    }
    if (*s == '#') {
        s++;
    }
    char *end;
    unsigned long v = strtoul(s, &end, 16);
    if (end - s != 6 || *end) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

static void copy(char *dst, size_t n, const char *src)
{
    strlcpy(dst, src ? src : "", n);
}

static const char *json_str(cJSON *o, const char *key)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static bool is_jpeg(const uint8_t *d, size_t n)
{
    return n > 4 && d[0] == 0xFF && d[1] == 0xD8;
}

/* ---------- WAV ---------- */

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }

static bool is_wav(const uint8_t *d, size_t n)
{
    return n > 12 && memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "WAVE", 4) == 0;
}

// Reads a 16 bit PCM WAV (mono or stereo, any rate the codec plays) into mono
// samples in PSRAM. Returns NULL with *error set if it cannot.
static int16_t *parse_wav(const uint8_t *d, size_t n, size_t *samples, int *rate, const char **error)
{
    int channels = 0, bits = 0;
    const uint8_t *data = NULL;
    size_t data_len = 0;
    for (size_t pos = 12; pos + 8 <= n;) {
        uint32_t size = le32(d + pos + 4);
        const uint8_t *body = d + pos + 8;
        if (size > n - pos - 8) {
            size = n - pos - 8;  // a truncated last chunk: use what is there
        }
        if (memcmp(d + pos, "fmt ", 4) == 0 && size >= 16) {
            uint16_t format = le16(body);
            if (format != 1 && format != 0xFFFE) {
                *error = "audio must be uncompressed PCM";
                return NULL;
            }
            channels = le16(body + 2);
            *rate = (int)le32(body + 4);
            bits = le16(body + 14);
        } else if (memcmp(d + pos, "data", 4) == 0) {
            data = body;
            data_len = size;
        }
        pos += 8 + size + (size & 1);
    }
    if (!data || channels < 1 || channels > 2 || bits != 16) {
        *error = "audio must be a 16 bit mono or stereo WAV";
        return NULL;
    }
    static const int rates[] = { 8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000 };
    bool rate_ok = false;
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        rate_ok |= *rate == rates[i];
    }
    if (!rate_ok) {
        *error = "audio sample rate must be 8, 11.025, 16, 22.05, 24, 32, 44.1 or 48 kHz";
        return NULL;
    }
    *samples = data_len / (2 * channels);
    int16_t *pcm = heap_caps_malloc(*samples * 2 + 2, MALLOC_CAP_SPIRAM);
    if (pcm == NULL) {
        *error = "out of memory";
        return NULL;
    }
    for (size_t i = 0; i < *samples; i++) {
        const uint8_t *f = data + i * 2 * channels;
        int v = (int16_t)le16(f);
        if (channels == 2) {
            v = (v + (int16_t)le16(f + 2)) / 2;  // mix to mono, the Watcher has one speaker
        }
        pcm[i] = (int16_t)v;
    }
    return pcm;
}

// base64 text into a new PSRAM buffer.
static uint8_t *unbase64(const char *b64, size_t *out)
{
    size_t n = strlen(b64);
    uint8_t *buf = heap_caps_malloc(n * 3 / 4 + 4, MALLOC_CAP_SPIRAM);
    if (buf && mbedtls_base64_decode(buf, n * 3 / 4 + 4, out, (const unsigned char *)b64, n) != 0) {
        heap_caps_free(buf);
        buf = NULL;
    }
    return buf;
}

/* ---------- POST /message ---------- */

static esp_err_t send_id(httpd_req_t *req, message_in_t *m, const char *sound)
{
    int id = messages_add(m, sound[0] ? sound : NULL);
    free(m);
    if (id < 0) {
        return fail(req, "507 Insufficient Storage", "out of memory");
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "id", id);
    return reply(req, "200 OK", o);
}

// A JPEG or WAV body, with the other fields in the query string.
static esp_err_t message_from_body(httpd_req_t *req, bool audio)
{
    size_t len = 0;
    uint8_t *body = (uint8_t *)read_body(req, audio ? AUDIO_MAX : JPEG_MAX, &len);
    if (body == NULL) {
        return ESP_OK;
    }
    message_in_t *m = calloc(1, sizeof(*m));
    if (m == NULL) {
        heap_caps_free(body);
        return fail(req, "507 Insufficient Storage", "out of memory");
    }
    if (audio) {
        const char *error = "body is not a WAV file";
        if (is_wav(body, len)) {
            m->pcm = parse_wav(body, len, &m->pcm_samples, &m->pcm_rate, &error);
        }
        heap_caps_free(body);
        if (m->pcm == NULL) {
            free(m);
            return fail(req, "415 Unsupported Media Type", error);
        }
    } else {
        if (!is_jpeg(body, len)) {
            heap_caps_free(body);
            free(m);
            return fail(req, "415 Unsupported Media Type", "body is not a JPEG");
        }
        m->jpg = body;
        m->jpg_len = len;
    }

    char sound[24] = "";
    size_t qlen = httpd_req_get_url_query_len(req);
    if (qlen > 0) {
        char *q = malloc(qlen + 1);
        char *v = malloc(MSG_TEXT_LEN);
        if (q && v && httpd_req_get_url_query_str(req, q, qlen + 1) == ESP_OK) {
            if (httpd_query_key_value(q, "title", v, MSG_TEXT_LEN) == ESP_OK) { url_decode(v); copy(m->title, sizeof(m->title), v); }
            if (httpd_query_key_value(q, "text", v, MSG_TEXT_LEN) == ESP_OK)  { url_decode(v); copy(m->text, sizeof(m->text), v); }
            if (httpd_query_key_value(q, "from", v, MSG_TEXT_LEN) == ESP_OK)  { url_decode(v); copy(m->from, sizeof(m->from), v); }
            if (httpd_query_key_value(q, "sound", v, MSG_TEXT_LEN) == ESP_OK) { url_decode(v); copy(sound, sizeof(sound), v); }
            if (httpd_query_key_value(q, "light", v, MSG_TEXT_LEN) == ESP_OK) { url_decode(v); m->has_light = parse_color(v, &m->light); }
            if (httpd_query_key_value(q, "autoplay", v, MSG_TEXT_LEN) == ESP_OK) { m->no_autoplay = v[0] == '0' || strcasecmp(v, "false") == 0; }
        }
        free(q);
        free(v);
    }
    return send_id(req, m, sound);
}

static esp_err_t message_from_json(httpd_req_t *req)
{
    size_t len = 0;
    char *body = read_body(req, JSON_MAX, &len);
    if (body == NULL) {
        return ESP_OK;
    }
    cJSON *j = cJSON_ParseWithLength(body, len);
    heap_caps_free(body);
    message_in_t *m = calloc(1, sizeof(*m));
    if (!cJSON_IsObject(j) || m == NULL) {
        cJSON_Delete(j);
        free(m);
        return fail(req, "400 Bad Request", "body is not a JSON object");
    }

    copy(m->title, sizeof(m->title), json_str(j, "title"));
    copy(m->text, sizeof(m->text), json_str(j, "text"));
    copy(m->from, sizeof(m->from), json_str(j, "from"));
    m->has_light = parse_color(json_str(j, "light"), &m->light);
    m->no_autoplay = cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(j, "autoplay"));
    char sound[24] = "";
    copy(sound, sizeof(sound), json_str(j, "sound"));

    const char *error = NULL;
    const char *image = json_str(j, "image");
    if (image) {
        m->jpg = unbase64(image, &m->jpg_len);
        if (m->jpg == NULL || !is_jpeg(m->jpg, m->jpg_len)) {
            error = "image must be a base64 JPEG";
        }
    }
    const char *audio = json_str(j, "audio");
    if (audio && !error) {
        size_t n = 0;
        uint8_t *wav = unbase64(audio, &n);
        error = "audio must be a base64 WAV";
        if (wav && is_wav(wav, n)) {
            m->pcm = parse_wav(wav, n, &m->pcm_samples, &m->pcm_rate, &error);
            if (m->pcm) {
                error = NULL;
            }
        }
        heap_caps_free(wav);
    }
    cJSON_Delete(j);

    if (!error && !m->title[0] && !m->text[0] && !m->jpg && !m->pcm) {
        error = "send at least a title, text, image or audio";
    }
    if (error) {
        heap_caps_free(m->jpg);
        heap_caps_free(m->pcm);
        free(m);
        return fail(req, "400 Bad Request", error);
    }
    return send_id(req, m, sound);
}

static esp_err_t post_message(httpd_req_t *req)
{
    ESP_LOGI(TAG, "POST /message, %u bytes", (unsigned)req->content_len);
    if (!authorized(req)) {
        return fail(req, "401 Unauthorized", "missing or wrong token");
    }
    char type[48] = "";
    httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type));
    if (strncasecmp(type, "image/jpeg", 10) == 0) {
        return message_from_body(req, false);
    }
    if (strncasecmp(type, "audio/", 6) == 0) {  // audio/wav, audio/x-wav, audio/wave
        return message_from_body(req, true);
    }
    return message_from_json(req);
}

/* ---------- POST /ask ---------- */

typedef struct {
    httpd_req_t *req;
    int timeout_s;
    char choices[ASK_MAX_CHOICES][ASK_CHOICE_LEN];
} ask_job_t;

static QueueHandle_t ask_jobs;

// Waits for answers on its own task so the server keeps taking requests. One
// long lived task, since only one question can be on screen at a time.
static void ask_task(void *arg)
{
    ask_job_t *job;
    while (xQueueReceive(ask_jobs, &job, portMAX_DELAY) == pdTRUE) {
        int a = ask_wait(job->timeout_s * 1000);
        cJSON *o = cJSON_CreateObject();
        if (a >= 0) {
            cJSON_AddStringToObject(o, "answer", job->choices[a]);
            cJSON_AddNumberToObject(o, "index", a);
        } else {
            cJSON_AddNullToObject(o, "answer");
            cJSON_AddStringToObject(o, "reason", a == -1 ? "dismissed" : "timeout");
        }
        reply(job->req, "200 OK", o);
        httpd_req_async_handler_complete(job->req);
        free(job);
        asking = false;
    }
}

static esp_err_t post_ask(httpd_req_t *req)
{
    if (!authorized(req)) {
        return fail(req, "401 Unauthorized", "missing or wrong token");
    }
    size_t len = 0;
    char *body = read_body(req, 8 * 1024, &len);
    if (body == NULL) {
        return ESP_OK;
    }
    cJSON *j = cJSON_ParseWithLength(body, len);
    heap_caps_free(body);
    const char *question = json_str(j, "question");
    cJSON *choices = cJSON_GetObjectItemCaseSensitive(j, "choices");
    int n = cJSON_GetArraySize(choices);
    if (!question || !cJSON_IsArray(choices) || n < 1 || n > ASK_MAX_CHOICES) {
        cJSON_Delete(j);
        return fail(req, "400 Bad Request", "send a question and 1 to 6 choices");
    }
    if (asking) {
        cJSON_Delete(j);
        return fail(req, "409 Conflict", "a question is already on screen");
    }

    ask_job_t *job = calloc(1, sizeof(*job));
    for (int i = 0; i < n; i++) {
        cJSON *c = cJSON_GetArrayItem(choices, i);
        copy(job->choices[i], ASK_CHOICE_LEN, cJSON_IsString(c) ? c->valuestring : "?");
    }
    cJSON *t = cJSON_GetObjectItemCaseSensitive(j, "timeout");
    job->timeout_s = cJSON_IsNumber(t) ? (int)t->valuedouble : ASK_DEFAULT_S;
    job->timeout_s = job->timeout_s < 5 ? 5 : (job->timeout_s > ASK_MAX_S ? ASK_MAX_S : job->timeout_s);
    char q[MSG_TEXT_LEN], sound[24] = "";
    copy(q, sizeof(q), question);
    copy(sound, sizeof(sound), json_str(j, "sound"));
    cJSON_Delete(j);

    asking = true;
    if (!ask_show(q, job->choices, n, sound[0] ? sound : NULL)) {
        asking = false;
        free(job);
        return fail(req, "409 Conflict", "a question is already on screen");
    }
    if (httpd_req_async_handler_begin(req, &job->req) != ESP_OK
            || xQueueSend(ask_jobs, &job, 0) != pdTRUE) {
        // Could not wait in the background: answer now so the client is not left hanging.
        asking = false;
        free(job);
        return fail(req, "500 Internal Server Error", "could not wait for the answer");
    }
    return ESP_OK;
}

/* ---------- POST /listener ---------- */

// A computer running `watcher listen` says where voice should go. It repeats
// this every 30 seconds, and sends an empty url when it stops.
static esp_err_t post_listener(httpd_req_t *req)
{
    if (!authorized(req)) {
        return fail(req, "401 Unauthorized", "missing or wrong token");
    }
    size_t len = 0;
    char *body = read_body(req, 1024, &len);
    if (body == NULL) {
        return ESP_OK;
    }
    cJSON *j = cJSON_ParseWithLength(body, len);
    heap_caps_free(body);
    const char *url = json_str(j, "url");
    if (url == NULL || (url[0] && strncmp(url, "http://", 7) != 0)) {
        cJSON_Delete(j);
        return fail(req, "400 Bad Request", "send {\"url\": \"http://host:port/voice\"} or an empty url");
    }
    settings_set_listener(url);
    cJSON_Delete(j);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "listener", settings_listener());
    return reply(req, "200 OK", o);
}

/* ---------- GET /status and / ---------- */

static esp_err_t get_status(httpd_req_t *req)
{
    if (!authorized(req)) {
        return fail(req, "401 Unauthorized", "missing or wrong token");
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", net_hostname());
    cJSON_AddStringToObject(o, "ip", net_ip());
    cJSON_AddNumberToObject(o, "battery_percent", bsp_battery_get_percent());
    cJSON_AddBoolToObject(o, "charging", bsp_system_is_charging());
    cJSON_AddNumberToObject(o, "messages", messages_count());
    cJSON_AddNumberToObject(o, "unread", messages_unread());
    cJSON_AddBoolToObject(o, "asking", asking);
    cJSON_AddStringToObject(o, "listener", settings_listener());
    cJSON_AddNumberToObject(o, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    return reply(req, "200 OK", o);
}

static esp_err_t get_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "SenseCAP Watcher. Send messages with POST /message (see MESSAGES.md).\n");
}

void api_start(void)
{
    ask_jobs = xQueueCreate(1, sizeof(ask_job_t *));
    xTaskCreateWithCaps(ask_task, "ask", 4096, NULL, 4, NULL, MALLOC_CAP_SPIRAM);

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 15;
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "Could not start the HTTP server");
        return;
    }
    const httpd_uri_t routes[] = {
        { .uri = "/message", .method = HTTP_POST, .handler = post_message },
        { .uri = "/ask",     .method = HTTP_POST, .handler = post_ask },
        { .uri = "/status",  .method = HTTP_GET,  .handler = get_status },
        { .uri = "/listener", .method = HTTP_POST, .handler = post_listener },
        { .uri = "/",        .method = HTTP_GET,  .handler = get_root },
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        httpd_register_uri_handler(server, &routes[i]);
    }
    if (CONFIG_WATCHER_API_TOKEN[0] == '\0') {
        ESP_LOGW(TAG, "No API token set, every request will be refused. Run 'make wifi'.");
    }
    ESP_LOGI(TAG, "API listening on port 80");
}
