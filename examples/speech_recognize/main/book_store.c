#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "apps.h"
#include "book_store.h"

static const char *TAG = "books";

#define DIR_PATH      "/sdcard/books"
#define BLOCK         (8 * 1024)      // the SD card is only quick to or from internal memory, so go through this
#define VERSION       (1)
#define CHAPTERS_MAX  (600)
#define CHAPTER_MAX   (256 * 1024)    // make_book.py splits anything over 200,000 bytes
#define COVER_MAX     (200 * 1024)

typedef struct __attribute__((packed)) {
    char magic[4];
    uint32_t version, words, text_len, cover_len, chapters, start;
    char title[120], author[80];
    char unused[28];
} header_t;
_Static_assert(sizeof(header_t) == 256, "make_book.py writes 256 bytes");
_Static_assert(sizeof(book_chapter_t) == 72, "make_book.py writes 72 bytes");

static void path_of(const char *id, const char *ext, char *buf, size_t n)
{
    snprintf(buf, n, DIR_PATH "/%s.%s", id, ext);  // 8.3, long names are off
}

bool book_id_ok(const char *id)
{
    size_t n = 0;
    for (; id[n]; n++) {
        if (n >= BOOK_ID_LEN - 1 || !(isdigit((unsigned char)id[n]) || (id[n] >= 'A' && id[n] <= 'Z'))) {
            return false;
        }
    }
    return n == BOOK_ID_LEN - 1;
}

/* ---------- reading ---------- */

static size_t text_start(const book_t *b)
{
    return sizeof(header_t) + b->chapters * sizeof(book_chapter_t) + b->cover_len;
}

// Reads part of a file into PSRAM, with a zero after it.
static void *read_part(const char *id, const char *ext, size_t offset, size_t len)
{
    char path[40];
    path_of(id, ext, path, sizeof(path));
    uint8_t *out = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    uint8_t *block = heap_caps_malloc(BLOCK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    int fd = out && block ? open(path, O_RDONLY) : -1;
    size_t start = offset - offset % BLOCK, skip = offset - start, got = 0;
    bool ok = fd >= 0 && lseek(fd, start, SEEK_SET) == (off_t)start;
    while (ok && got < len) {
        ssize_t n = read(fd, block, BLOCK);
        if (n <= (ssize_t)skip) {
            ok = false;
            break;
        }
        size_t use = (size_t)n - skip < len - got ? (size_t)n - skip : len - got;
        memcpy(out + got, block + skip, use);
        got += use;
        skip = 0;
    }
    if (fd >= 0) {
        close(fd);
    }
    heap_caps_free(block);
    if (!ok) {
        ESP_LOGW(TAG, "Could not read %u bytes at %u of %s", (unsigned)len, (unsigned)offset, path);
        heap_caps_free(out);
        return NULL;
    }
    out[len] = '\0';
    return out;
}

// Reads and checks a header, against how long the file really is.
static bool read_header(const char *id, const char *ext, book_t *b)
{
    char path[40];
    path_of(id, ext, path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= (off_t)sizeof(header_t)) {
        return false;
    }
    header_t *h = read_part(id, ext, 0, sizeof(header_t));
    bool ok = h && memcmp(h->magic, "WBOK", 4) == 0 && h->version == VERSION && h->chapters > 0 &&
              h->chapters <= CHAPTERS_MAX && h->start < h->chapters && h->cover_len <= COVER_MAX &&
              h->text_len <= BOOK_MAX_BYTES &&
              (uint64_t)st.st_size == sizeof(header_t) + (uint64_t)h->chapters * sizeof(book_chapter_t) +
                                      h->cover_len + h->text_len;
    if (ok) {
        memset(b, 0, sizeof(*b));
        strlcpy(b->id, id, sizeof(b->id));
        h->title[sizeof(h->title) - 1] = h->author[sizeof(h->author) - 1] = '\0';
        strlcpy(b->title, h->title, sizeof(b->title));
        strlcpy(b->author, h->author, sizeof(b->author));
        b->words = h->words;
        b->text_len = h->text_len;
        b->cover_len = h->cover_len;
        b->chapters = h->chapters;
        b->start = b->chapter = h->start;
    } else {
        ESP_LOGW(TAG, "%s is damaged or from another version", path);
    }
    heap_caps_free(h);
    return ok;
}

static book_chapter_t *read_chapters(const book_t *b, const char *ext)
{
    book_chapter_t *c = read_part(b->id, ext, sizeof(header_t), b->chapters * sizeof(book_chapter_t));
    uint32_t end = 0;
    for (uint32_t i = 0; c && i < b->chapters; i++) {
        c[i].title[sizeof(c[i].title) - 1] = '\0';
        // One after another, and all inside the text.
        if (c[i].offset != end || c[i].len == 0 || c[i].len > CHAPTER_MAX || c[i].len > b->text_len - end) {
            ESP_LOGW(TAG, "Chapter %u of %s is damaged", (unsigned)i, b->id);
            heap_caps_free(c);
            return NULL;
        }
        end += c[i].len;
    }
    return c;
}

book_chapter_t *book_read_chapters(const book_t *b)
{
    return read_chapters(b, "BOK");
}

uint8_t *book_read_cover(const book_t *b)
{
    size_t at = sizeof(header_t) + b->chapters * sizeof(book_chapter_t);
    return b->cover_len ? read_part(b->id, "BOK", at, b->cover_len) : NULL;
}

char *book_read_text(const book_t *b, const book_chapter_t *c)
{
    return read_part(b->id, "BOK", text_start(b) + c->offset, c->len);
}

/* ---------- places ---------- */

static void load_place(book_t *b)
{
    char path[40];
    path_of(b->id, "POS", path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (f == NULL) {
        return;
    }
    unsigned chapter, at, done;
    struct stat st;
    if (fscanf(f, "%u %u %u", &chapter, &at, &done) == 3 && chapter < b->chapters) {
        b->opened = true;
        b->chapter = chapter;
        b->at = at;  // the reader checks it against the chapter
        b->done = done < b->words ? done : b->words;
        b->read_at = stat(path, &st) == 0 ? st.st_mtime : 0;
    }
    fclose(f);
}

bool book_save_place(book_t *b)
{
    char path[40], tmp[40];
    path_of(b->id, "POS", path, sizeof(path));
    path_of(b->id, "PTM", tmp, sizeof(tmp));
    FILE *f = fopen(tmp, "w");
    if (f == NULL) {
        ESP_LOGW(TAG, "Could not save your place in %s", b->title);
        return false;
    }
    bool ok = fprintf(f, "%u %u %u\n", (unsigned)b->chapter, (unsigned)b->at, (unsigned)b->done) > 0;
    ok = fclose(f) == 0 && ok;
    unlink(path);  // FAT cannot rename over a file
    if (!ok || rename(tmp, path) != 0) {
        ESP_LOGW(TAG, "Could not save your place in %s", b->title);
        return false;
    }
    b->opened = true;
    return true;
}

// If it stopped between the unlink and the rename, the new place is still there.
static void rescue_place(const char *id)
{
    char path[40], tmp[40];
    struct stat st;
    path_of(id, "POS", path, sizeof(path));
    path_of(id, "PTM", tmp, sizeof(tmp));
    if (stat(tmp, &st) == 0) {
        if (stat(path, &st) != 0) {
            rename(tmp, path);
        } else {
            unlink(tmp);
        }
    }
}

bool book_forget_place(book_t *b)
{
    char path[40];
    path_of(b->id, "POS", path, sizeof(path));
    unlink(path);
    b->opened = false;
    b->chapter = b->start;
    b->at = b->done = 0;
    return true;
}

bool book_delete(const book_t *b)
{
    char path[40];
    path_of(b->id, "BOK", path, sizeof(path));
    if (unlink(path) != 0) {
        ESP_LOGW(TAG, "Could not delete %s", path);
        return false;
    }
    path_of(b->id, "POS", path, sizeof(path));
    unlink(path);
    ESP_LOGI(TAG, "Deleted %s", b->title);
    return true;
}

/* ---------- the list ---------- */

static int compare(const void *a, const void *b)
{
    const book_t *x = a, *y = b;
    if (x->opened != y->opened) {
        return x->opened ? -1 : 1;
    }
    if (x->opened && x->read_at != y->read_at) {
        return x->read_at > y->read_at ? -1 : 1;
    }
    return strcasecmp(x->title, y->title);
}

int book_list(book_t *books, int max)
{
    int n = 0;
    DIR *d = sdcard_ok ? opendir(DIR_PATH) : NULL;
    struct dirent *e;
    while (d && n < max && (e = readdir(d)) != NULL) {
        char id[BOOK_ID_LEN];
        if (strlen(e->d_name) != 12 || strcasecmp(e->d_name + 8, ".BOK") != 0) {
            continue;
        }
        strlcpy(id, e->d_name, sizeof(id));
        for (char *c = id; *c; c++) {
            *c = (char)toupper((unsigned char)*c);
        }
        if (book_id_ok(id) && read_header(id, "BOK", &books[n])) {
            rescue_place(id);
            load_place(&books[n++]);
        }
    }
    if (d) {
        closedir(d);
    }
    qsort(books, n, sizeof(book_t), compare);
    return n;
}

/* ---------- receiving ---------- */

bool book_upload_begin(book_upload_t *u, const char *id)
{
    memset(u, 0, sizeof(*u));
    u->fd = -1;
    if (!sdcard_ok || !book_id_ok(id)) {
        return false;
    }
    mkdir(DIR_PATH, 0775);
    strlcpy(u->id, id, sizeof(u->id));
    char path[40];
    path_of(id, "TMP", path, sizeof(path));
    u->block = heap_caps_malloc(BLOCK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    u->fd = u->block ? open(path, O_WRONLY | O_CREAT | O_TRUNC, 0664) : -1;
    u->block_len = BLOCK;
    u->ok = u->fd >= 0;
    if (!u->ok) {
        book_upload_cancel(u);
    }
    return u->ok;
}

uint8_t *book_upload_space(book_upload_t *u, size_t *len)
{
    *len = u->block_len - u->used;
    return u->block + u->used;
}

static void flush(book_upload_t *u)
{
    if (u->ok && u->used > 0) {
        u->ok = write(u->fd, u->block, u->used) == (ssize_t)u->used;
    }
    u->used = 0;
}

bool book_upload_added(book_upload_t *u, size_t len)
{
    u->used += len;
    u->total += len;
    if (u->used == u->block_len) {
        flush(u);
    }
    return u->ok;
}

void book_upload_cancel(book_upload_t *u)
{
    if (u->fd >= 0) {
        close(u->fd);
        u->fd = -1;
        char path[40];
        path_of(u->id, "TMP", path, sizeof(path));
        unlink(path);
    }
    heap_caps_free(u->block);
    u->block = NULL;
    u->ok = false;
}

bool book_upload_end(book_upload_t *u)
{
    flush(u);
    bool ok = close(u->fd) == 0 && u->ok;
    u->fd = -1;
    heap_caps_free(u->block);
    u->block = NULL;

    char tmp[40], path[40];
    path_of(u->id, "TMP", tmp, sizeof(tmp));
    path_of(u->id, "BOK", path, sizeof(path));
    book_t *b = ok ? heap_caps_malloc(sizeof(book_t), MALLOC_CAP_SPIRAM) : NULL;
    ok = b && read_header(u->id, "TMP", b);
    if (ok) {
        book_chapter_t *c = read_chapters(b, "TMP");
        ok = c != NULL;
        heap_caps_free(c);
    }
    if (ok) {
        unlink(path);  // an older version of the same book
        ok = rename(tmp, path) == 0;
    }
    if (ok) {
        ESP_LOGI(TAG, "Added %s (%u bytes)", b->title, (unsigned)u->total);
    } else {
        ESP_LOGW(TAG, "That was not a whole book, so it was not added");
        unlink(tmp);
    }
    heap_caps_free(b);
    return ok;
}
