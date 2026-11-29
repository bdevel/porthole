#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "apps.h"
#include "msg_store.h"

static const char *TAG = "msg_store";

#define DIR_PATH   "/sdcard/msgs"
#define MAGIC      (0x47534D57)  // "WMSG"
#define MAX_FILES  (200)         // more than this are ignored until older ones are pruned

// Comes first in each file. A file whose record size does not match was
// written by a different version of this firmware: it is skipped, not deleted.
typedef struct {
    uint32_t magic;
    uint32_t record_size;
} file_head_t;

// How records looked before AAC and longer text.
typedef struct __attribute__((packed)) {
    uint8_t same[offsetof(msg_record_t, title)];
    char title[100];
    char text[2000];
    char from[40];
} record_v1_t;

static size_t audio_bytes(const msg_record_t *r)
{
    return r->aac_len ? r->aac_len : (size_t)r->pcm_samples * 2;
}

typedef enum { JOB_READ, JOB_DELETE, JOB_PLAY, JOB_PICTURE } job_op_t;
typedef struct {
    job_op_t op;
    int id;
} job_t;

static QueueHandle_t jobs;
static volatile int wanted;  // the message whose audio is loading to be played, or 0
static volatile int wanted_picture;  // likewise for its picture
static msg_picture_cb_t picture_cb;

static void path_of(int id, const char *ext, char *buf, size_t n)
{
    snprintf(buf, n, DIR_PATH "/M%07d.%s", id, ext);  // 8.3, long names are off
}

/* ---------- listing ---------- */

static int newest_first(const void *a, const void *b)
{
    return *(const int *)b - *(const int *)a;
}

int msg_store_list(int *ids, int max)
{
    DIR *d = sdcard_ok ? opendir(DIR_PATH) : NULL;
    if (d == NULL) {
        return 0;
    }
    int *all = heap_caps_malloc(MAX_FILES * sizeof(int), MALLOC_CAP_SPIRAM);
    int *partial = heap_caps_malloc(MAX_FILES * sizeof(int), MALLOC_CAP_SPIRAM);
    int count = 0, partials = 0;
    struct dirent *e;
    while (all && partial && (e = readdir(d)) != NULL) {
        int id;
        if (sscanf(e->d_name, "M%7d", &id) != 1) {
            continue;
        }
        const char *dot = strrchr(e->d_name, '.');
        if (dot && strcasecmp(dot, ".MSG") == 0 && count < MAX_FILES) {
            all[count++] = id;
        } else if (dot && strcasecmp(dot, ".TMP") == 0 && partials < MAX_FILES) {
            partial[partials++] = id;
        }
    }
    closedir(d);

    char path[40];
    for (int i = 0; i < partials; i++) {  // a write that never finished
        path_of(partial[i], "TMP", path, sizeof(path));
        unlink(path);
    }
    if (all) {
        qsort(all, count, sizeof(int), newest_first);
    }
    for (int i = max; i < count; i++) {
        path_of(all[i], "MSG", path, sizeof(path));
        unlink(path);
    }
    int n = count < max ? count : max;
    if (n > 0) {
        memcpy(ids, all, n * sizeof(int));
    }
    heap_caps_free(all);
    heap_caps_free(partial);
    return n;
}

/* ---------- reading and writing ---------- */

// Collects everything into one block of internal RAM and only writes whole
// blocks. The SD driver cannot send PSRAM directly and falls back to single
// 512 byte sectors, which took over a second for each second of speech.
#define BLOCK (8 * 1024)

typedef struct {
    int fd;
    uint8_t *block;
    size_t used;
    bool ok;
} writer_t;

static void flush_block(writer_t *w)
{
    if (w->ok && w->used > 0) {
        w->ok = write(w->fd, w->block, w->used) == (ssize_t)w->used;
    }
    w->used = 0;
}

static void put(writer_t *w, const void *data, size_t len)
{
    const uint8_t *p = data;
    while (w->ok && len > 0) {
        size_t n = BLOCK - w->used < len ? BLOCK - w->used : len;
        memcpy(w->block + w->used, p, n);
        w->used += n;
        p += n;
        len -= n;
        if (w->used == BLOCK) {
            flush_block(w);
        }
    }
}

bool msg_store_save(const msg_record_t *r, const uint8_t *px, const int16_t *pcm, const uint8_t *jpg, size_t jpg_len)
{
    if (!sdcard_ok) {
        return false;
    }
    char tmp[40], path[40];
    path_of(r->id, "TMP", tmp, sizeof(tmp));
    path_of(r->id, "MSG", path, sizeof(path));
    writer_t w = { .fd = -1, .ok = true };
    w.block = heap_caps_malloc(BLOCK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (w.block) {
        w.fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    }
    if (w.fd < 0) {
        ESP_LOGW(TAG, "Could not create %s", tmp);
        heap_caps_free(w.block);
        return false;
    }
    file_head_t head = { MAGIC, sizeof(*r) };
    put(&w, &head, sizeof(head));
    put(&w, r, sizeof(*r));
    put(&w, px, (size_t)r->px_w * r->px_h * 2);
    put(&w, pcm, audio_bytes(r));
    put(&w, jpg, jpg_len);
    flush_block(&w);
    bool ok = close(w.fd) == 0 && w.ok;
    heap_caps_free(w.block);
    // Only a complete file gets its real name.
    if (!ok || rename(tmp, path) != 0) {
        ESP_LOGW(TAG, "Could not save message %d", (int)r->id);
        unlink(tmp);
        return false;
    }
    return true;
}

// Opens a message and reads its record, leaving the file at the thumbnail.
static FILE *open_record(int id, msg_record_t *r)
{
    char path[40];
    path_of(id, "MSG", path, sizeof(path));
    FILE *f = sdcard_ok ? fopen(path, "rb") : NULL;
    if (f == NULL) {
        return NULL;
    }
    file_head_t head;
    bool ok = fread(&head, sizeof(head), 1, f) == 1 && head.magic == MAGIC;
    if (ok && head.record_size == sizeof(record_v1_t)) {
        record_v1_t *old = heap_caps_malloc(sizeof(*old), MALLOC_CAP_SPIRAM);
        ok = old && fread(old, sizeof(*old), 1, f) == 1;
        if (ok) {
            memset(r, 0, sizeof(*r));
            memcpy(r, old->same, sizeof(old->same));
            memcpy(r->title, old->title, sizeof(old->title));
            memcpy(r->from, old->from, sizeof(old->from));
            memcpy(r->text, old->text, sizeof(old->text));
        }
        heap_caps_free(old);
    } else {
        ok = ok && head.record_size == sizeof(*r) && fread(r, sizeof(*r), 1, f) == 1;
    }
    if (!ok || r->id != id) {
        ESP_LOGW(TAG, "Skipping %s, it is damaged or from another version", path);
        fclose(f);
        return NULL;
    }
    r->title[sizeof(r->title) - 1] = '\0';
    r->text[sizeof(r->text) - 1] = '\0';
    r->from[sizeof(r->from) - 1] = '\0';
    return f;
}

bool msg_store_load(int id, msg_record_t *r, uint8_t **px)
{
    FILE *f = open_record(id, r);
    if (f == NULL) {
        return false;
    }
    if (px) {
        *px = NULL;
        size_t len = (size_t)r->px_w * r->px_h * 2;
        if (len > 0) {
            uint8_t *buf = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
            if (buf && fread(buf, 1, len, f) == len) {
                *px = buf;
            } else {
                heap_caps_free(buf);
            }
        }
    }
    fclose(f);
    return true;
}

// Reads len bytes from offset, in whole blocks of internal RAM for the same
// reason as saving. Gives up early once *still is no longer id.
static bool read_part(int id, size_t offset, uint8_t *dst, size_t len, const volatile int *still)
{
    char path[40];
    path_of(id, "MSG", path, sizeof(path));
    uint8_t *block = heap_caps_malloc(BLOCK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    int fd = block ? open(path, O_RDONLY) : -1;
    size_t start = offset - offset % BLOCK, skip = offset - start, got = 0;
    bool ok = fd >= 0 && lseek(fd, start, SEEK_SET) == (off_t)start;
    while (ok && got < len && *still == id) {
        ssize_t n = read(fd, block, BLOCK);
        if (n <= (ssize_t)skip) {
            ok = false;
            break;
        }
        size_t use = LV_MIN((size_t)n - skip, len - got);
        memcpy(dst + got, block + skip, use);
        got += use;
        skip = 0;
    }
    if (fd >= 0) {
        close(fd);
    }
    heap_caps_free(block);
    return ok && got == len;
}

/* ---------- background task ---------- */

static void mark_read(int id)
{
    char path[40];
    path_of(id, "MSG", path, sizeof(path));
    FILE *f = fopen(path, "r+b");
    if (f == NULL) {
        return;  // already pruned
    }
    uint8_t zero = 0;
    if (fseek(f, sizeof(file_head_t) + offsetof(msg_record_t, unread), SEEK_SET) == 0) {
        fwrite(&zero, 1, 1, f);
    }
    fclose(f);
}

static void play(int id, msg_record_t *r)
{
    static int16_t *clip;  // the last one loaded, kept until it has finished playing
    FILE *f = open_record(id, r);
    if (f == NULL) {
        return;
    }
    size_t len = audio_bytes(r);
    int16_t *buf = len ? heap_caps_malloc(len, MALLOC_CAP_SPIRAM) : NULL;
    size_t offset = (size_t)ftell(f) + (size_t)r->px_w * r->px_h * 2;
    fclose(f);
    int64_t t0 = esp_timer_get_time();
    bool ok = buf && read_part(id, offset, (uint8_t *)buf, len, &wanted);
    if (wanted != id) {
        heap_caps_free(buf);  // stopped, or something else was clicked, while it loaded
        return;
    }
    if (!ok) {
        ESP_LOGW(TAG, "Could not load the audio of message %d", id);
        heap_caps_free(buf);
        return;
    }
    if (clip) {
        sounds_stop();
        for (int i = 0; i < 100 && sounds_pcm_in_use(clip); i++) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (sounds_pcm_in_use(clip)) {
            heap_caps_free(buf);  // still busy: keep the old clip and skip this one
            return;
        }
        heap_caps_free(clip);
    }
    clip = buf;
    ESP_LOGI(TAG, "Playing the audio of message %d from the SD card, %u bytes loaded in %d ms", id, (unsigned)len,
             (int)((esp_timer_get_time() - t0) / 1000));
    if (r->aac_len) {
        sounds_play_aac(clip, r->aac_len);
    } else {
        sounds_play_pcm(clip, r->pcm_samples, r->pcm_rate);
    }
}

static void load_picture(int id, msg_record_t *r)
{
    uint8_t *data = NULL;
    size_t len = 0;
    int w = 0, h = 0;
    FILE *f = open_record(id, r);
    if (f) {
        size_t thumb = ftell(f), thumb_len = (size_t)r->px_w * r->px_h * 2;
        size_t jpg = thumb + thumb_len + audio_bytes(r);
        fseek(f, 0, SEEK_END);
        size_t end = ftell(f);
        fclose(f);
        bool original = end > jpg;
        if (original) {
            len = end - jpg;
        } else {
            len = thumb_len;
            w = r->px_w;
            h = r->px_h;
        }
        data = len ? heap_caps_malloc(len, MALLOC_CAP_SPIRAM) : NULL;
        if (data && !read_part(id, original ? jpg : thumb, data, len, &wanted_picture)) {
            heap_caps_free(data);
            data = NULL;
        }
    }
    if (wanted_picture == id) {
        picture_cb(id, data, len, w, h);
    } else {
        heap_caps_free(data);
    }
}

static void store_task(void *arg)
{
    msg_record_t *r = heap_caps_malloc(sizeof(*r), MALLOC_CAP_SPIRAM);
    assert(r);
    job_t job;
    while (xQueueReceive(jobs, &job, portMAX_DELAY) == pdTRUE) {
        char path[40];
        switch (job.op) {
        case JOB_READ:
            mark_read(job.id);
            break;
        case JOB_DELETE:
            path_of(job.id, "MSG", path, sizeof(path));
            unlink(path);
            break;
        case JOB_PLAY:
            if (wanted == job.id) {
                play(job.id, r);
            }
            if (wanted == job.id) {
                wanted = 0;
            }
            break;
        case JOB_PICTURE:
            if (wanted_picture == job.id) {
                load_picture(job.id, r);
            }
            break;
        }
    }
}

static void post(job_op_t op, int id)
{
    job_t job = { op, id };
    if (jobs && xQueueSend(jobs, &job, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Too busy, skipped a job for message %d", id);
    }
}

void msg_store_mark_read(int id) { post(JOB_READ, id); }
void msg_store_delete(int id)    { post(JOB_DELETE, id); }

void msg_store_play(int id)
{
    wanted = id;
    post(JOB_PLAY, id);
}

void msg_store_open_picture(int id, msg_picture_cb_t cb)
{
    picture_cb = cb;
    wanted_picture = id;
    post(JOB_PICTURE, id);
}

void msg_store_cancel_picture(void) { wanted_picture = 0; }
void msg_store_cancel_play(void) { wanted = 0; }
bool msg_store_loading(void)     { return wanted != 0; }

void msg_store_init(void)
{
    if (!sdcard_ok) {
        return;
    }
    mkdir(DIR_PATH, 0775);
    jobs = xQueueCreate(32, sizeof(job_t));
    BaseType_t ok = xTaskCreateWithCaps(store_task, "msg_store", 8192, NULL, 2, NULL, MALLOC_CAP_SPIRAM);
    assert(jobs && ok == pdPASS);
}
