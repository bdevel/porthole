#include <string.h>
#include "reader.h"

// What an average word weighs, over the six books this was tested with. It
// keeps words a minute honest.
#define AVERAGE  (114)

static bool is_gap(char c)
{
    return c == ' ' || c == '\n' || (c >= '\x01' && c <= '\x03');
}

// How long the letter starting here is, in bytes.
static uint32_t letter_len(const char *s, uint32_t left)
{
    unsigned char c = (unsigned char)*s;
    uint32_t n = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
    return n < left ? n : left;
}

static bool starts_with(const char *s, uint32_t left, const char *what)
{
    uint32_t n = (uint32_t)strlen(what);
    return left >= n && memcmp(s, what, n) == 0;
}

#define DASH "\xE2\x80\x94"

// The length of one closing quote or punctuation mark here, or 0.
static uint32_t closing_len(const char *s, uint32_t left)
{
    if (left > 0 && *s && strchr("\"'),.;:!?", *s)) {
        return 1;
    }
    // Closing double and single quotes, and three dots.
    return starts_with(s, left, "\xE2\x80\x9D") || starts_with(s, left, "\xE2\x80\x99") ||
           starts_with(s, left, "\xE2\x80\xA6") ? 3 : 0;
}

bool reader_next(const char *text, uint32_t size, uint32_t from, reader_word_t *w)
{
    uint32_t i = from;
    while (i < size && is_gap(text[i])) {
        i++;
    }
    if (i >= size) {
        return false;
    }
    w->start = i;
    while (i < size && !is_gap(text[i]) && !starts_with(text + i, size - i, DASH)) {
        i++;
    }
    if (i < size && !is_gap(text[i])) {
        while (starts_with(text + i, size - i, DASH)) {
            i += 3;
        }
        uint32_t n;
        while (i < size && (n = closing_len(text + i, size - i)) > 0) {
            i += n;
        }
    }
    w->len = i - w->start;
    return true;
}

bool reader_prev(const char *text, uint32_t size, uint32_t before, reader_word_t *w)
{
    uint32_t i = before < size ? before : size;
    while (i > 0 && is_gap(text[i - 1])) {
        i--;
    }
    if (i == 0) {
        return false;
    }
    // Go back to a place a word is sure to start, then forward to the last one.
    uint32_t start = i;
    while (start > 0 && !is_gap(text[start - 1])) {
        start--;
    }
    reader_word_t next;
    bool found = false;
    while (reader_next(text, size, start, &next) && next.start < i) {
        *w = next;
        found = true;
        start = next.start + next.len;
    }
    return found;
}

reader_place_t reader_place(const char *text, uint32_t start)
{
    reader_place_t p = { .first = start == 0, .mark = 0 };
    for (uint32_t i = start; i > 0 && is_gap(text[i - 1]); i--) {
        char c = text[i - 1];
        if (c == READER_BREAK) {
            p.after_break = true;
        } else if (c != ' ' && c != '\n' && i == start) {
            p.mark = c;
        }
        p.first |= c == '\n' || c == p.mark;
    }
    return p;
}

// Whether this ends with a word like Mr. or Dr., whose dot does not end a sentence.
static bool is_title(const char *word, uint32_t len)
{
    static const char *const titles[] = { "Mr.", "Mrs.", "Ms.", "Dr.", "St.", "Mme.", "Messrs.", "Capt.", "Rev." };
    for (unsigned i = 0; i < sizeof(titles) / sizeof(titles[0]); i++) {
        uint32_t n = (uint32_t)strlen(titles[i]);
        if (len >= n && memcmp(word + len - n, titles[i], n) == 0) {
            return true;
        }
    }
    return false;
}

// Goes by the punctuation after a word's last letter.
static bool ends_sentence(const char *word, uint32_t len)
{
    bool sentence = false;
    for (uint32_t i = 0; i < len;) {
        uint32_t n = letter_len(word + i, len - i);
        if (n == 1 && strchr(".!?", word[i])) {
            sentence = true;
        } else if (closing_len(word + i, len - i) == 0) {
            sentence = false;
        }
        i += n;
    }
    return sentence && !is_title(word, len);
}

bool reader_starts_sentence(const char *text, uint32_t size, uint32_t start)
{
    reader_word_t before;
    return reader_place(text, start).first || !reader_prev(text, size, start, &before) ||
           ends_sentence(text + before.start, before.len);
}

static int weight(const char *text, uint32_t size, reader_word_t w)
{
    const char *word = text + w.start;
    int letters = 0, result = 100;
    bool clause = false;
    for (uint32_t i = 0; i < w.len;) {
        uint32_t n = letter_len(word + i, w.len - i);
        unsigned char c = (unsigned char)word[i];
        if (c >= '0' && c <= '9') {
            result += 15;  // numbers are slower to read
        }
        // Only what comes after the last letter counts.
        if ((n == 1 && strchr(",;:", c)) || starts_with(word + i, w.len - i, DASH) ||
                   starts_with(word + i, w.len - i, "\xE2\x80\xA6")) {
            clause = true;
        } else if (closing_len(word + i, w.len - i) == 0) {
            clause = false;
            letters++;
        }
        i += n;
    }
    if (letters > 7) {
        result += letters < 16 ? (letters - 7) * 8 : 72;
    }
    if (ends_sentence(word, w.len)) {
        result += 110;
    } else if (clause) {
        result += 50;
    }
    uint32_t after = w.start + w.len;
    if (after >= size || text[after] == '\n') {
        result += 70;
        if (after + 1 < size && text[after + 1] == READER_BREAK) {
            result += 150;
        }
    }
    return result;
}

uint32_t reader_duration_us(const char *text, uint32_t size, reader_word_t w, int wpm)
{
    return (uint32_t)(60000000LL * weight(text, size, w) / AVERAGE / (wpm > 0 ? wpm : 1));
}

// Letters and digits, including accented ones, but not quotes, dashes or other punctuation.
static bool is_letter(const char *s, uint32_t len)
{
    unsigned char c = (unsigned char)*s;
    if (len == 1) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    }
    return c != 0xE2 && c != 0xC2;  // general punctuation, and the likes of a pound sign
}

void reader_focus(const char *word, uint32_t len, uint32_t *at, uint32_t *n)
{
    int letters = 0;
    for (uint32_t i = 0; i < len; i += letter_len(word + i, len - i)) {
        letters += is_letter(word + i, letter_len(word + i, len - i));
    }
    int skip = letters <= 1 ? 0 : (letters <= 5 ? 1 : (letters <= 9 ? 2 : (letters <= 13 ? 3 : 4)));
    for (uint32_t i = 0; i < len; i += letter_len(word + i, len - i)) {
        *at = i;
        *n = letter_len(word + i, len - i);
        if (is_letter(word + i, *n) && skip-- == 0) {
            return;
        }
    }
    *at = 0;  // only punctuation
    *n = len ? letter_len(word, len) : 0;
}
