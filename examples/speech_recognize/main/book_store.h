#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// Books on the SD card: /sdcard/books/XXXXXXXX.BOK, which tools/make_book.py
// makes and describes, and XXXXXXXX.POS, which says where you are in it.
// Nothing here is safe to call from two tasks at once for the same book.

#define BOOKS_MAX        (100)
#define BOOK_ID_LEN      (9)            // 8 letters or digits, and the zero
#define BOOK_MAX_BYTES   (16 * 1024 * 1024)

typedef struct {
    char id[BOOK_ID_LEN];
    char title[120], author[80];
    uint32_t words, text_len, cover_len;
    uint32_t chapters;
    uint32_t start;        // the chapter the story starts at
    bool opened;           // there is a saved place
    uint32_t chapter, at;  // which is this chapter, and this far into it in bytes
    uint32_t done;         // and this many words from the beginning
    time_t read_at;        // when the place was last saved
} book_t;

typedef struct __attribute__((packed)) {
    uint32_t offset, len, words;
    char title[60];
} book_chapter_t;

// Fills books, the last read first and the rest by title. Returns how many.
int book_list(book_t *books, int max);
// The chapters, and a JPEG of the cover. NULL if they cannot be read. Free
// them with heap_caps_free().
book_chapter_t *book_read_chapters(const book_t *b);
uint8_t *book_read_cover(const book_t *b);
// A chapter's text, with a zero after it.
char *book_read_text(const book_t *b, const book_chapter_t *c);

// Saves the place in b->chapter, b->at and b->done.
bool book_save_place(book_t *b);
bool book_forget_place(book_t *b);
bool book_delete(const book_t *b);

bool book_id_ok(const char *id);

// Receiving a book. Nothing changes until book_upload_end() has checked the
// whole file. Give up with book_upload_cancel().
typedef struct {
    char id[BOOK_ID_LEN];
    int fd;
    uint8_t *block;
    size_t block_len, used, total;
    bool ok;
} book_upload_t;
bool book_upload_begin(book_upload_t *u, const char *id);
// Where the next bytes go, and how many fit. Then say how many were put there.
uint8_t *book_upload_space(book_upload_t *u, size_t *len);
bool book_upload_added(book_upload_t *u, size_t len);
bool book_upload_end(book_upload_t *u);
void book_upload_cancel(book_upload_t *u);
