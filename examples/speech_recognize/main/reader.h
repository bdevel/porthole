#pragma once

#include <stdbool.h>
#include <stdint.h>

// Finds the words in a chapter, and how long each should show when reading one
// word at a time. Plain C with no LVGL or ESP-IDF, so it can also be tested on
// a computer.
//
// tools/make_book.py makes the text: UTF-8, with single spaces and a newline
// after each paragraph. A paragraph can start with one of these marks. Words
// end at a space, or after a long dash, the same as in make_book.py.

#define READER_HEADING  ('\x01')
#define READER_BREAK    ('\x02')   // a gap between scenes, with no words
#define READER_LINE     ('\x03')   // verse, part of an address and so on: not indented

typedef struct {
    uint32_t start;
    uint32_t len;   // in bytes
} reader_word_t;

// The first word that starts at or after from. False at the end.
bool reader_next(const char *text, uint32_t size, uint32_t from, reader_word_t *w);
// The last word that starts before this. False at the beginning.
bool reader_prev(const char *text, uint32_t size, uint32_t before, reader_word_t *w);

// How a word's paragraph begins, if the word is the first one in it.
typedef struct {
    bool first;       // the first word of a paragraph
    char mark;        // READER_HEADING, READER_LINE or 0
    bool after_break; // there is a READER_BREAK just before
} reader_place_t;
reader_place_t reader_place(const char *text, uint32_t start);

// Whether a word starts a sentence, going by how the word before it ends.
bool reader_starts_sentence(const char *text, uint32_t size, uint32_t start);

// How long to show a word, in microseconds. Long words and the ends of
// sentences and paragraphs get longer, and other words a little less, so that
// a whole book still takes as long as wpm says.
uint32_t reader_duration_us(const char *text, uint32_t size, reader_word_t w, int wpm);

// The letter to look at, a little before the middle, as a range of bytes.
void reader_focus(const char *word, uint32_t len, uint32_t *at, uint32_t *letter_len);
