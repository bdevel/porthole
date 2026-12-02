// Books: reads books from the SD card, by scrolling, or one word at a time in
// the same place so your eyes do not have to move. The first choice in the
// hold menu switches between the two, at the same place in the book, and it is
// remembered.
//
//   library   turn or swipe to choose, click or tap the cover to open, hold
//             for a menu
//   scroll    turn to scroll, faster to go further, or drag with a finger.
//             Click or tap for the next page, hold for a menu
//   paused    for one word at a time: a page of the book, with the current
//             word highlighted. Turn slowly to move by a word, and faster to
//             move by more words and then by paragraphs. Tap a word to go to
//             it, swipe to turn the page, click to read, hold for a menu
//   reading   turn for speed, press the knob or touch the screen to pause
//
// Your place is saved when you pause or leave, a few seconds after you stop
// moving, and now and then while you read. `watcher book` on the computer adds
// books (see tools/make_book.py).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "book_store.h"
#include "games.h"
#include "jpeg_util.h"
#include "menu.h"
#include "reader.h"
#include "settings.h"
#include "touch.h"

static const char *TAG = "books";

#define ACCENT         lv_color_hex(0xFFB74D)
#define FOCUS_COLOR    lv_color_hex(0xFF3B30)
#define COVER_W        (168)        // make_book.py makes them this size or smaller
#define COVER_H        (240)
#define COVERS_KEPT    (4)          // on each side of the chosen book

// The page. Its corners just fit inside the round screen.
#define PAGE_X         (48)
#define PAGE_Y         (72)
#define PAGE_W         (316)
#define LINE_H         (26)
#define LINES          (10)
#define INDENT         (22)
#define PAGE_WORDS     (200)

// Scrolling. The lines above and below the page are cut off by the round edge,
// so they are dim.
#define SCROLL_FRAME   (16)         // ms
#define SCROLL_EASE    (0.3f)       // how much of what is left to scroll it does each frame
#define DRAG_START     (8)          // a finger that moves less than this is a tap
#define TAP_US         (500000)     // if it is this quick
#define PULL           (90)         // pulling this far past the end goes to the next chapter
#define FLICK_S        (0.25f)      // how far a flick carries on, in seconds at its speed
#define INFO_SHOW_US   (1800000)
#define SAVE_IDLE_US   (3000000)    // save this long after the last move

#define FOCUS_X        (176)        // where the letter to look at goes
#define WORD_MARGIN    (10)
// Turning the knob faster moves further. This counts the turns the same way in
// the last moment, as single turns can bunch up while the page is drawn.
#define TURNS_US       (300000)
#define TURNS_MOST     (5)          // this many is as fast as it gets
#define JUMP_LEAST     (20)         // words, as paragraphs of speech can be very short
#define JUMP_SENTENCE  (40)         // after this many, the start of a sentence will do
#define JUMP_MOST      (70)         // as some sentences are very long too

#define LEAD_IN_US     (600000)     // extra time for the first word, to find your place
#define CHAPTER_US     (900000)     // and for the first one in a chapter
#define SPEED_STEP     (10)
#define SPEED_SHOW_US  (1800000)
#define SAVE_EVERY_US  (120000000)
#define READ_REFRESH   (10)         // ms, so words change on time

typedef enum { VIEW_LIBRARY, VIEW_SCROLL, VIEW_PAUSED, VIEW_READING, VIEW_CHAPTERS } view_t;

typedef enum { LINE_WORDS, LINE_HEADING, LINE_GAP, LINE_BREAK } line_kind_t;

// A line of the chapter. Gaps, and breaks between scenes, have no words, and
// start where the next line does.
typedef struct {
    uint32_t start, end;
    int16_t x, w;
    uint8_t kind;
} line_t;

typedef struct {
    uint32_t start;
    uint16_t len;
    int16_t x, w;
    int8_t line;
    bool heading;
} placed_t;

static bool ui_alive;
static view_t view;
static lv_obj_t *screen, *root;

/* The library */
static book_t *books;
static int book_count, sel;
static struct {
    uint8_t *px;
    int w, h;
} covers[BOOKS_MAX];
static lv_img_dsc_t cover_dsc;
static lv_obj_t *cover_img, *cover_blank, *blank_title, *title, *author, *progress, *position;

/* The open book */
static bool is_open;
static book_t book;
static book_chapter_t *chapters;
static char *text;            // this chapter
static uint32_t text_size;
static uint32_t words_before;  // words in the chapters before this one
static reader_word_t word;    // the current one
static uint32_t nth;          // and how many are before it in the chapter
static bool ended, place_changed;

/* The chapter as lines, for both ways of reading */
static line_t *lines;
static int line_count, line_room;

/* The page */
static int *pages;            // the first line of each page of the chapter
static int page_count, page_room, page;
static placed_t *placed;
static int placed_count;
static int breaks[LINES], break_count;  // lines with a gap between scenes
static lv_obj_t *field, *page_top, *page_bottom, *page_hint;

/* Scrolling. How far down the chapter the top of the page is, in pixels. */
static float scroll_y, scroll_to, drag_from, flick;
static int scroll_shown;
static bool dragging, drag_moved, drag_caught;
static int64_t drag_us, press_us, info_us, moved_us;
static lv_timer_t *scroll_timer, *idle_timer;
static lv_obj_t *scroll_info;

/* Reading */
static lv_timer_t *read_timer;
static int64_t next_us, speed_us, saved_us;
static lv_obj_t *speed;
static bool swallow_click;    // it is the end of the press that paused
static bool swallow_touch;

/* Choosing a chapter */
#define CHAPTER_ROWS (5)
static int chapter_sel;
static lv_obj_t *chapter_rows[CHAPTER_ROWS];

static lv_point_t touch_from;

static void show_library(void);
static void show_scroll(void);
static void show_paused(void);
static void show_chapters(void);
static void sync_to_scroll(void);

/* ---------- helpers ---------- */

static lv_obj_t *label(const lv_font_t *font, lv_color_t color, int y, int width)
{
    lv_obj_t *l = lv_label_create(root);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_width(l, width);
    lv_obj_set_height(l, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, "");
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
}

static void time_text(uint32_t words, char *buf, size_t n)
{
    unsigned minutes = words / settings_book_wpm();
    if (minutes >= 60) {
        snprintf(buf, n, "%u h %u min", minutes / 60, minutes % 60);
    } else if (minutes > 0) {
        snprintf(buf, n, "%u min", minutes);
    } else {
        snprintf(buf, n, "under a minute");
    }
}

/* ---------- moving through the book ---------- */

static void close_book(void)
{
    heap_caps_free(text);
    heap_caps_free(chapters);
    text = NULL;
    chapters = NULL;
    line_count = page_count = placed_count = 0;
    is_open = false;
}

static void save_place(void)
{
    if (!is_open || !place_changed) {
        return;
    }
    sync_to_scroll();
    book.at = ended ? text_size : word.start;
    book.done = ended ? book.words : words_before + nth;
    if (book_save_place(&book)) {
        place_changed = false;
        saved_us = esp_timer_get_time();
    }
}

// Goes to the word at or after a place in the chapter, or else its last word.
static bool seek(uint32_t at)
{
    reader_word_t w;
    if (!reader_next(text, text_size, at, &word) && !reader_prev(text, text_size, text_size, &word)) {
        return false;
    }
    nth = 0;
    for (uint32_t from = 0; reader_next(text, text_size, from, &w) && w.start < word.start; from = w.start + w.len) {
        nth++;
    }
    ended = false;
    return true;
}

// Loads a chapter, and only lets go of the one before once that has worked.
static bool load_chapter(uint32_t chapter)
{
    char *t = book_read_text(&book, &chapters[chapter]);
    if (t == NULL) {
        return false;
    }
    heap_caps_free(text);
    text = t;
    text_size = chapters[chapter].len;
    book.chapter = chapter;
    words_before = 0;
    for (uint32_t i = 0; i < chapter; i++) {
        words_before += chapters[i].words;
    }
    line_count = page_count = 0;
    return true;
}

typedef enum { MOVED, MOVED_CHAPTER, AT_END } moved_t;

static moved_t next_word(void)
{
    reader_word_t w;
    if (reader_next(text, text_size, word.start + word.len, &w)) {
        word = w;
        nth++;
        place_changed = true;
        return MOVED;
    }
    if (book.chapter + 1 < book.chapters && load_chapter(book.chapter + 1) && seek(0)) {
        place_changed = true;
        return MOVED_CHAPTER;
    }
    return AT_END;
}

static moved_t prev_word(void)
{
    reader_word_t w;
    ended = false;
    if (reader_prev(text, text_size, word.start, &w)) {
        word = w;
        nth--;
        place_changed = true;
        return MOVED;
    }
    if (book.chapter > 0 && load_chapter(book.chapter - 1) && seek(text_size)) {
        place_changed = true;
        return MOVED_CHAPTER;
    }
    return AT_END;
}

// How fast the knob is turning, from 1 to TURNS_MOST. Changing direction
// starts again from 1, so it is easy to come back after going too far.
static int turns_lately(int by)
{
    static int64_t times[TURNS_MOST];
    static int last_by;
    int64_t now = esp_timer_get_time();
    if (by != last_by) {
        memset(times, 0, sizeof(times));
        last_by = by;
    }
    memmove(&times[1], &times[0], sizeof(times) - sizeof(times[0]));
    times[0] = now;
    int count = 0;
    while (count < TURNS_MOST && times[count] && now - times[count] < TURNS_US) {
        count++;
    }
    return count;
}

// Moves this many words, or with 0 to the start of a paragraph. If that is too
// far, the start of a sentence will do. Always stops at the start of a chapter,
// or at the end of the one before. Returns AT_END if it could not move at all.
static moved_t move_words(int by, int words)
{
    moved_t first = AT_END;
    for (int i = 1; i <= (words ? words : JUMP_MOST); i++) {
        moved_t moved = by > 0 ? next_word() : prev_word();
        first = i == 1 ? moved : first;
        if (moved != MOVED || (!words && i >= JUMP_LEAST && reader_place(text, word.start).first) ||
            (!words && i >= JUMP_SENTENCE && reader_starts_sentence(text, text_size, word.start))) {
            break;
        }
    }
    return first;
}

static void move_by_turn(int by)
{
    static const int words[TURNS_MOST] = { 1, 1, 4, 10, 0 };
    int turns = turns_lately(by), n = words[turns - 1];
    moved_t moved = move_words(by, n);
    // Turning slowly past the last word finishes the book.
    if (moved == AT_END && by > 0 && n == 1 && book.chapter + 1 == book.chapters && !ended) {
        ended = place_changed = true;
    }
}

/* ---------- the page ---------- */

static int width_of(const char *s, uint32_t len)
{
    return lv_txt_get_width(s, len, FONT_BODY, 0, LV_TEXT_FLAG_NONE);
}

static bool add_line(line_t l)
{
    if (line_count == line_room) {
        int room = line_room ? line_room * 2 : 2048;
        line_t *more = heap_caps_realloc(lines, room * sizeof(line_t), MALLOC_CAP_SPIRAM);
        if (more == NULL) {
            return false;
        }
        lines = more;
        line_room = room;
    }
    if (l.kind == LINE_HEADING) {
        l.x = (PAGE_W - l.w) / 2;
    }
    lines[line_count++] = l;
    return true;
}

// Splits the chapter into lines. In a line, w is where its words end until it
// is added, so headings can be centred.
static bool split_lines(void)
{
    int space_w = width_of(" ", 1);
    bool started = false, was_heading = false, ok = true;
    line_t l = { 0 };
    reader_word_t w;
    line_count = 0;
    for (uint32_t at = 0; ok && reader_next(text, text_size, at, &w); at = w.start + w.len) {
        int width = width_of(text + w.start, w.len);
        reader_place_t p = reader_place(text, w.start);
        if (p.first) {
            bool heading = p.mark == READER_HEADING;
            if (started) {
                ok = add_line(l);
                if (p.after_break || heading != was_heading) {  // a gap round headings
                    ok = ok && add_line((line_t){ .start = w.start, .end = w.start,
                                                  .kind = p.after_break ? LINE_BREAK : LINE_GAP });
                }
            }
            int x = p.mark == 0 && started && !was_heading && !p.after_break ? INDENT : 0;
            l = (line_t){ .start = w.start, .x = x, .w = x + width, .kind = heading ? LINE_HEADING : LINE_WORDS };
            was_heading = heading;
            started = true;
        } else {
            int gap = text[w.start - 1] == ' ' ? space_w : 0;
            if (l.w + gap + width > PAGE_W) {
                ok = add_line(l);
                l = (line_t){ .start = w.start, .w = width, .kind = l.kind };
            } else {
                l.w += gap + width;
            }
        }
        l.end = w.start + w.len;
    }
    return ok && started && add_line(l);
}

static bool has_words(int line)
{
    return lines[line].kind == LINE_WORDS || lines[line].kind == LINE_HEADING;
}

// Makes the lines and pages of a chapter the first time they are needed.
static bool find_lines(void)
{
    if (line_count > 0) {
        return true;
    }
    int64_t t0 = esp_timer_get_time();
    if (!split_lines()) {
        ESP_LOGE(TAG, "Not enough memory to show %s", chapters[book.chapter].title);
        line_count = 0;
        return false;
    }
    if (line_count > page_room) {
        int *more = heap_caps_realloc(pages, line_count * sizeof(int), MALLOC_CAP_SPIRAM);
        if (more == NULL) {
            line_count = 0;
            return false;
        }
        pages = more;
        page_room = line_count;
    }
    page_count = 0;
    for (int i = 0; i < line_count; i += LINES) {
        while (i < line_count - 1 && !has_words(i)) {
            i++;  // pages never start with a gap
        }
        pages[page_count++] = i;
    }
    ESP_LOGI(TAG, "%s has %d lines and %d pages, found in %d ms", chapters[book.chapter].title, line_count,
             page_count, (int)((esp_timer_get_time() - t0) / 1000));
    return true;
}

// The line a word is in.
static int line_of(uint32_t at)
{
    int low = 0, high = line_count - 1;
    while (low < high) {
        int middle = (low + high + 1) / 2;
        if (lines[middle].start <= at) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    while (low < line_count - 1 && !has_words(low)) {
        low++;
    }
    return low;
}

// Finds where every word on the page goes.
static void place_words(void)
{
    int space_w = width_of(" ", 1);
    placed_count = break_count = 0;
    for (int row = 0; row < LINES && pages[page] + row < line_count; row++) {
        const line_t *l = &lines[pages[page] + row];
        if (l->kind == LINE_BREAK) {
            breaks[break_count++] = row;
        }
        int x = l->x;
        reader_word_t w;
        for (uint32_t at = l->start; at < l->end && placed_count < PAGE_WORDS && reader_next(text, text_size, at, &w);
             at = w.start + w.len) {
            x += w.start > l->start && text[w.start - 1] == ' ' ? space_w : 0;
            int width = width_of(text + w.start, w.len);
            placed[placed_count++] = (placed_t){ .start = w.start, .len = w.len, .x = x, .w = width, .line = row,
                                                 .heading = l->kind == LINE_HEADING };
            x += width;
        }
    }
}

static unsigned percent(uint32_t done)
{
    return book.words ? (unsigned)(100ULL * done / book.words) : 0;
}

static void show_page(void)
{
    int old = page;
    bool new_chapter = line_count == 0;
    if (!find_lines()) {
        placed_count = break_count = 0;
        lv_label_set_text(page_bottom, "Not enough memory");
        return;
    }
    for (page = page_count - 1; page > 0 && lines[pages[page]].start > word.start; page--) {
    }
    if (new_chapter || page != old || placed_count == 0) {
        place_words();
    }
    lv_label_set_text(page_top, chapters[book.chapter].title);
    uint32_t done = words_before + nth;
    if (ended) {
        lv_label_set_text(page_bottom, "The end");
    } else {
        char left[32];
        time_text(book.words - done, left, sizeof(left));
        lv_label_set_text_fmt(page_bottom, "%u%%, %s left", percent(done), left);
    }
    lv_label_set_text(page_hint, ended ? "Hold for the menu" : "Click to read");
    lv_obj_invalidate(field);
}

static void draw_text(lv_draw_ctx_t *ctx, const char *s, uint32_t len, int x, int y, int w, const lv_font_t *font,
                      lv_color_t color)
{
    char buf[256];
    len = LV_MIN(len, sizeof(buf) - 1);
    memcpy(buf, s, len);
    buf[len] = '\0';
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = font;
    d.color = color;
    d.flag = LV_TEXT_FLAG_EXPAND;  // always on one line
    lv_area_t a = { x, y, x + w + 4, y + lv_font_get_line_height(font) - 1 };
    lv_draw_label(ctx, &d, &a, buf, NULL);
}

static void draw_break(lv_draw_ctx_t *ctx, int y, lv_color_t color);

static void draw_page(lv_draw_ctx_t *ctx)
{
    for (int i = 0; i < placed_count; i++) {
        const placed_t *p = &placed[i];
        int x = PAGE_X + p->x, y = PAGE_Y + p->line * LINE_H;
        if (y > ctx->clip_area->y2 || y + LINE_H < ctx->clip_area->y1) {
            continue;
        }
        bool current = p->start == word.start;
        if (current) {
            game_box(ctx, x - 4, y - 1, p->w + 8, LINE_H, 5, lv_color_white());
        }
        draw_text(ctx, text + p->start, p->len, x, y, p->w, FONT_BODY,
                  current ? lv_color_black() : (p->heading ? ACCENT : lv_color_white()));
    }
    for (int i = 0; i < break_count; i++) {
        draw_break(ctx, PAGE_Y + breaks[i] * LINE_H, COLOR_DIM);
    }
}

static void draw_break(lv_draw_ctx_t *ctx, int y, lv_color_t color)
{
    for (int k = -1; k <= 1; k++) {
        game_box(ctx, DRV_LCD_H_RES / 2 + k * 18 - 2, y + LINE_H / 2 - 2, 4, 4, 2, color);
    }
}

/* ---------- scrolling ---------- */

// The furthest the knob or a finger goes. Two more lines fit under the last
// one, for what comes next. The last page can be further down than this, so
// that it starts with the first line not read yet.
static float scroll_end(void)
{
    return LV_MAX(line_count + 2 - LINES, 0) * LINE_H;
}

static bool last_chapter(void)
{
    return book.chapter + 1 == book.chapters;
}

static void draw_scroll(lv_draw_ctx_t *ctx)
{
    int top = scroll_shown, first = LV_MAX((top - PAGE_Y) / LINE_H - 1, 0);
    for (int i = first; i <= line_count + 1; i++) {
        int y = PAGE_Y + i * LINE_H - top;
        if (y > ctx->clip_area->y2) {
            break;
        }
        if (y + LINE_H < ctx->clip_area->y1 || i == line_count) {
            continue;
        }
        // Dim outside the page, fading over one line.
        int out = LV_MAX(PAGE_Y - y, y + LINE_H - (PAGE_Y + LINES * LINE_H));
        uint8_t mix = out <= 0 ? 0 : (uint8_t)LV_MIN(out * 190 / LINE_H, 190);
        lv_color_t black = lv_color_black();
        if (i > line_count) {
            char next[90];
            snprintf(next, sizeof(next), "%s%s", last_chapter() ? "The end" : "Next: ",
                     last_chapter() ? "" : chapters[book.chapter + 1].title);
            int w = width_of(next, strlen(next));
            if (w > PAGE_W) {
                strlcpy(next, "Next chapter", sizeof(next));
                w = width_of(next, strlen(next));
            }
            draw_text(ctx, next, strlen(next), (DRV_LCD_H_RES - w) / 2, y, w, FONT_BODY, lv_color_mix(black, ACCENT, mix));
            continue;
        }
        const line_t *l = &lines[i];
        if (l->kind == LINE_BREAK) {
            draw_break(ctx, y, lv_color_mix(black, COLOR_DIM, mix));
        } else if (l->kind != LINE_GAP) {
            draw_text(ctx, text + l->start, l->end - l->start, PAGE_X + l->x, y, PAGE_W - l->x, FONT_BODY,
                      lv_color_mix(black, l->kind == LINE_HEADING ? ACCENT : lv_color_white(), mix));
        }
    }
}

static int top_line(void)
{
    int line = LV_CLAMP(0, (int)(scroll_to / LINE_H + 0.5f), line_count - 1);
    while (line < line_count - 1 && !has_words(line)) {
        line++;
    }
    return line;
}

// While scrolling, the place in the book is the first word on the page.
static void sync_to_scroll(void)
{
    if (view == VIEW_SCROLL && line_count > 0) {
        seek(lines[top_line()].start);
        ended = last_chapter() && scroll_to >= scroll_end() - 1;
    }
}

// A quick guess at how many words have been read, as counting them is slow.
static uint32_t words_scrolled(void)
{
    uint64_t in_chapter = (uint64_t)chapters[book.chapter].words * lines[top_line()].start / text_size;
    return words_before + (uint32_t)in_chapter;
}

static void show_scroll_info(void)
{
    if (line_count == 0) {
        return;
    }
    info_us = esp_timer_get_time();
    lv_label_set_text_fmt(scroll_info, "%s  %u%%", chapters[book.chapter].title, percent(words_scrolled()));
    lv_obj_clear_flag(scroll_info, LV_OBJ_FLAG_HIDDEN);
}

static void scroll_moved(void)
{
    place_changed = true;
    moved_us = esp_timer_get_time();
}

// Goes to the start of the next chapter, or the end of the one before.
static bool scroll_chapter(int by)
{
    if ((by > 0 && last_chapter()) || (by < 0 && book.chapter == 0) || !load_chapter(book.chapter + by) ||
        !find_lines()) {
        return false;
    }
    scroll_y = scroll_to = by > 0 ? 0 : scroll_end();
    scroll_shown = (int)scroll_y;
    dragging = false;
    scroll_moved();
    show_scroll_info();
    lv_obj_invalidate(field);
    return true;
}

// cross is whether it can go on to another chapter from the end of this one.
static void scroll_by(int by_lines, bool cross)
{
    if (line_count == 0) {
        return;
    }
    bool at_end = by_lines > 0 ? scroll_to >= scroll_end() - 1 : scroll_to <= 0;
    if (at_end) {
        if (cross) {
            scroll_chapter(by_lines);
        }
        return;
    }
    float to = ((int)(scroll_to / LINE_H + 0.5f) + by_lines) * LINE_H;  // always on a whole line
    scroll_to = LV_CLAMP(0, to, LV_MAX(scroll_end(), scroll_to));
    scroll_moved();
}

// The next page starts with the first line that was not all on this one, so
// nothing is read twice or missed.
static void scroll_page(void)
{
    if (line_count == 0) {
        return;
    }
    int next = (int)(scroll_to / LINE_H + LINES + 0.02f);
    if (next < line_count) {
        while (next < line_count - 1 && !has_words(next)) {
            next++;
        }
        scroll_to = next * LINE_H;
        scroll_moved();
    } else if (!last_chapter()) {
        scroll_chapter(1);
    } else if (scroll_to < scroll_end()) {
        scroll_to = scroll_end();  // to show that it is the end
        scroll_moved();
    }
}

static void scroll_cb(lv_timer_t *t)
{
    if (info_us && esp_timer_get_time() - info_us > INFO_SHOW_US) {
        info_us = 0;
        lv_obj_add_flag(scroll_info, LV_OBJ_FLAG_HIDDEN);
    }
    if (!dragging) {
        float left = scroll_to - scroll_y;
        scroll_y = left > -0.6f && left < 0.6f ? scroll_to : scroll_y + left * SCROLL_EASE;
    }
    int now = (int)(scroll_y < 0 ? scroll_y - 0.5f : scroll_y + 0.5f);
    if (now != scroll_shown) {
        scroll_shown = now;
        lv_obj_invalidate(field);
    }
}

static void drag(lv_event_code_t code, lv_point_t p)
{
    int64_t now = esp_timer_get_time();
    if (code == LV_EVENT_PRESSED) {
        dragging = true;
        drag_moved = false;
        drag_caught = LV_ABS(scroll_to - scroll_y) > LINE_H / 2;
        if (drag_caught) {
            scroll_to = scroll_y;  // stops it
        }
        drag_from = scroll_y;
        flick = 0;
        drag_us = press_us = now;
        return;
    }
    if (!dragging) {
        return;
    }
    drag_moved |= LV_ABS(p.y - touch_from.y) >= DRAG_START || LV_ABS(p.x - touch_from.x) >= 2 * DRAG_START;
    float end = LV_MAX(scroll_end(), drag_from), raw = drag_from - (p.y - touch_from.y);
    if (code == LV_EVENT_PRESSING && !drag_moved) {
        return;  // it may be a tap
    }
    if (code == LV_EVENT_PRESSING) {
        // Past the ends it only moves a third as far, like pulling on elastic.
        float y = raw < 0 ? raw / 3 : (raw > end ? end + (raw - end) / 3 : raw);
        float s = (now - drag_us) / 1e6f;
        if (s > 0.004f) {
            flick = 0.6f * flick + 0.4f * (y - scroll_y) / s;
            drag_us = now;
            scroll_y = scroll_to = y;
            scroll_moved();
        }
        return;
    }
    dragging = false;
    if (!drag_moved) {
        if (code == LV_EVENT_RELEASED && !drag_caught && now - press_us < TAP_US) {
            scroll_page();
        } else if (drag_caught) {
            scroll_to = (int)(scroll_y / LINE_H + 0.5f) * LINE_H;
        }
        return;
    }
    if ((raw > end + PULL && scroll_chapter(1)) || (raw < -PULL && scroll_chapter(-1))) {
        return;
    }
    float to = (int)((scroll_y + flick * FLICK_S) / LINE_H + 0.5f) * LINE_H;  // no half lines
    scroll_to = LV_CLAMP(0, to, end);
    scroll_moved();
}

// Saves your place once you have stopped moving, as you can scroll for hours.
static void idle_cb(lv_timer_t *t)
{
    if (place_changed && view != VIEW_READING && !dragging && esp_timer_get_time() - moved_us > SAVE_IDLE_US) {
        save_place();
    }
}

/* ---------- one word at a time ---------- */

static int text_width(const char *s, uint32_t len, const lv_font_t *f)
{
    return len ? lv_txt_get_width(s, len, f, 0, LV_TEXT_FLAG_NONE) : 0;
}

// Where the letter at a place in a word is drawn. Measuring up to the end of
// the letter counts the space the font puts between it and the one before.
static int letter_x(const char *s, uint32_t at, uint32_t n, const lv_font_t *f)
{
    return text_width(s, at + n, f) - text_width(s + at, n, f);
}

static void draw_word(lv_draw_ctx_t *ctx)
{
    const lv_font_t *fonts[] = { &font_48, &font_36, FONT_TITLE, FONT_BODY };
    const int middle = DRV_LCD_V_RES / 2;
    // Marks for where to look.
    game_box(ctx, FOCUS_X - 1, middle - 58, 3, 16, 1, COLOR_DIM);
    game_box(ctx, FOCUS_X - 1, middle + 42, 3, 16, 1, COLOR_DIM);

    const char *s = text + word.start;
    uint32_t at, n;
    reader_focus(s, word.len, &at, &n);
    for (int i = 0; i < 4; i++) {  // the biggest that fits
        const lv_font_t *f = fonts[i];
        int w = text_width(s, word.len, f), focus_w = text_width(s + at, n, f);
        int before = letter_x(s, at, n, f);
        int x = FOCUS_X - before - focus_w / 2;
        bool fits = x >= WORD_MARGIN && x + w <= DRV_LCD_H_RES - WORD_MARGIN;
        if (!fits && w <= DRV_LCD_H_RES - 2 * WORD_MARGIN && i == 3) {
            x = (DRV_LCD_H_RES - w) / 2;
        }
        if (fits || i == 3) {
            // In three parts, as drawing red over white would leave pale edges.
            int y = middle - lv_font_get_line_height(f) / 2;
            uint32_t rest = at + n;
            if (at > 0) {
                draw_text(ctx, s, at, x, y, before, f, lv_color_white());
            }
            draw_text(ctx, s + at, n, x + before, y, focus_w, f, FOCUS_COLOR);
            if (rest < word.len) {
                uint32_t next = _lv_txt_encoded_size(s + rest);
                int rest_x = x + letter_x(s, rest, LV_MIN(next, word.len - rest), f);
                draw_text(ctx, s + rest, word.len - rest, rest_x, y, x + w - rest_x, f, lv_color_white());
            }
            return;
        }
    }
}

static void redraw_word(void)
{
    lv_area_t a = { 0, DRV_LCD_V_RES / 2 - 36, DRV_LCD_H_RES - 1, DRV_LCD_V_RES / 2 + 36 };
    lv_obj_invalidate_area(field, &a);
}

static void draw_cb(lv_event_t *e)
{
    if (text == NULL) {
        return;
    }
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    if (view == VIEW_SCROLL) {
        draw_scroll(ctx);
    } else if (view == VIEW_PAUSED) {
        draw_page(ctx);
    } else if (view == VIEW_READING) {
        draw_word(ctx);
    }
}

static void pause_reading(void)
{
    if (view != VIEW_READING) {
        return;
    }
    lv_timer_del(read_timer);
    read_timer = NULL;
    lv_timer_set_period(_lv_disp_get_refr_timer(NULL), LV_DISP_DEF_REFR_PERIOD);
    save_place();
    settings_save();  // the speed
    show_paused();
}

static void show_speed(void)
{
    speed_us = esp_timer_get_time();
    lv_label_set_text_fmt(speed, "%d words a minute", settings_book_wpm());
    lv_obj_clear_flag(speed, LV_OBJ_FLAG_HIDDEN);
}

static void read_cb(lv_timer_t *t)
{
    int64_t now = esp_timer_get_time();
    if (game_covered()) {  // by the alarm, the timer or a question
        pause_reading();
        return;
    }
    if (speed_us && now - speed_us > SPEED_SHOW_US) {
        speed_us = 0;
        lv_obj_add_flag(speed, LV_OBJ_FLAG_HIDDEN);
    }
    if (now < next_us) {
        return;
    }
    // Save at the end of a paragraph, where a short wait does not show.
    uint32_t after = word.start + word.len;
    if (now - saved_us > SAVE_EVERY_US && after < text_size && text[after] == '\n') {
        save_place();
    }
    moved_t moved = next_word();
    if (moved == AT_END) {
        ended = book.chapter + 1 == book.chapters;
        place_changed = true;
        pause_reading();
        return;
    }
    redraw_word();
    uint32_t us = reader_duration_us(text, text_size, word, settings_book_wpm());
    // From when this word was due, so small delays do not add up.
    next_us = (moved == MOVED && now - next_us < 100000 ? next_us : esp_timer_get_time()) + us;
    next_us += moved == MOVED_CHAPTER ? CHAPTER_US : 0;
}

/* ---------- views ---------- */

static void touch_cb(lv_event_t *e);

static void end_scroll(void)
{
    if (view == VIEW_SCROLL && scroll_timer) {
        sync_to_scroll();
        lv_timer_del(scroll_timer);
        scroll_timer = NULL;
        dragging = false;
        touch_set_period(TOUCH_NORMAL_MS);
        lv_timer_set_period(_lv_disp_get_refr_timer(NULL), LV_DISP_DEF_REFR_PERIOD);
    }
}

static void new_view(view_t v)
{
    end_scroll();
    view = v;
    lv_obj_clean(root);
}

static void add_field(void)
{
    field = lv_obj_create(root);
    lv_obj_remove_style_all(field);
    lv_obj_set_size(field, DRV_LCD_H_RES, DRV_LCD_V_RES);
    lv_obj_clear_flag(field, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
}

static void show_scroll(void)
{
    new_view(VIEW_SCROLL);
    add_field();
    scroll_info = lv_label_create(root);
    lv_obj_set_style_text_font(scroll_info, FONT_BODY, 0);
    lv_obj_set_style_text_color(scroll_info, COLOR_TEXT, 0);
    lv_obj_set_style_bg_color(scroll_info, lv_color_hex(0x2A2A2A), 0);
    lv_obj_set_style_bg_opa(scroll_info, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(scroll_info, 14, 0);
    lv_obj_set_style_pad_hor(scroll_info, 12, 0);
    lv_obj_set_style_pad_ver(scroll_info, 4, 0);
    lv_obj_set_style_max_width(scroll_info, 250, 0);
    lv_label_set_long_mode(scroll_info, LV_LABEL_LONG_CLIP);
    lv_label_set_text(scroll_info, "Not enough memory");
    lv_obj_align(scroll_info, LV_ALIGN_TOP_MID, 0, 346);
    info_us = 0;
    dragging = false;
    if (find_lines()) {
        scroll_y = scroll_to = line_of(word.start) * LINE_H;
        if (ended) {
            scroll_y = scroll_to = LV_MIN(scroll_to, scroll_end());
        }
        scroll_shown = (int)scroll_y;
        show_scroll_info();
    }
    touch_set_period(SCROLL_FRAME);
    lv_timer_set_period(_lv_disp_get_refr_timer(NULL), SCROLL_FRAME);
    scroll_timer = lv_timer_create(scroll_cb, SCROLL_FRAME, NULL);
}

// Whichever way of reading was used last.
static void show_book_text(void)
{
    if (settings_book_scroll()) {
        show_scroll();
    } else {
        show_paused();
    }
}

static void switch_way(bool scroll)
{
    sync_to_scroll();
    if (!scroll) {
        ended = false;  // there may be a page of words left to read
    }
    settings_set_book_scroll(scroll);
    settings_save();
    show_book_text();
}

static void show_paused(void)
{
    new_view(VIEW_PAUSED);
    add_field();
    page_top = label(FONT_BODY, COLOR_DIM, 36, 220);
    page_bottom = label(FONT_BODY, COLOR_DIM, 344, 250);
    page_hint = label(LV_FONT_DEFAULT, COLOR_DIM, 374, 180);
    placed_count = 0;
    show_page();
}

static void start_reading(void)
{
    if (ended) {
        return;
    }
    new_view(VIEW_READING);
    add_field();
    speed = label(FONT_BODY, COLOR_DIM, 300, 300);
    show_speed();
    saved_us = esp_timer_get_time();
    next_us = saved_us + LEAD_IN_US + reader_duration_us(text, text_size, word, settings_book_wpm());
    lv_timer_set_period(_lv_disp_get_refr_timer(NULL), READ_REFRESH);
    read_timer = lv_timer_create(read_cb, 5, NULL);
}

static void free_covers(int keep_near)
{
    for (int i = 0; i < BOOKS_MAX; i++) {
        if (covers[i].px && (keep_near < 0 || abs(i - keep_near) > COVERS_KEPT)) {
            heap_caps_free(covers[i].px);
            covers[i].px = NULL;
        }
    }
}

static void show_book(void)
{
    const book_t *b = &books[sel];
    free_covers(sel);
    if (covers[sel].px == NULL && b->cover_len) {
        int64_t t0 = esp_timer_get_time();
        uint8_t *jpg = book_read_cover(b);
        int read_ms = (int)((esp_timer_get_time() - t0) / 1000);
        size_t cap = COVER_W * COVER_H * 2;
        uint8_t *px = jpg ? heap_caps_malloc(cap, MALLOC_CAP_SPIRAM) : NULL;
        if (px && jpeg_decode_fit(jpg, b->cover_len, COVER_W, COVER_H, px, cap, &covers[sel].w, &covers[sel].h) == ESP_OK) {
            covers[sel].px = px;
            ESP_LOGI(TAG, "Cover of %s: %d x %d, read in %d ms, shown after %d ms", b->title, covers[sel].w,
                     covers[sel].h, read_ms, (int)((esp_timer_get_time() - t0) / 1000));
        } else {
            heap_caps_free(px);
        }
        heap_caps_free(jpg);
    }
    if (covers[sel].px) {
        lv_img_cache_invalidate_src(&cover_dsc);
        cover_dsc = (lv_img_dsc_t){ .header.cf = LV_IMG_CF_TRUE_COLOR, .header.w = covers[sel].w,
                                    .header.h = covers[sel].h,
                                    .data_size = (uint32_t)covers[sel].w * covers[sel].h * 2, .data = covers[sel].px };
        lv_img_set_src(cover_img, &cover_dsc);
        lv_obj_align(cover_img, LV_ALIGN_TOP_MID, 0, 26 + (COVER_H - covers[sel].h) / 2);
        lv_obj_clear_flag(cover_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(cover_blank, LV_OBJ_FLAG_HIDDEN);
    } else {
        static const uint32_t cloth[] = { 0x5D4037, 0x1B5E20, 0x1A237E, 0x880E4F, 0x37474F };
        lv_obj_set_style_bg_color(cover_blank, lv_color_hex(cloth[(unsigned char)b->id[7] % 5]), 0);
        lv_label_set_text(blank_title, b->title);
        lv_obj_clear_flag(cover_blank, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(cover_img, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text(title, b->title);
    lv_label_set_text(author, b->author);
    char left[32];
    time_text(b->words - b->done, left, sizeof(left));
    if (!b->opened) {
        lv_label_set_text_fmt(progress, "New, %s", left);
    } else if (b->done >= b->words) {
        lv_label_set_text(progress, "Finished");
    } else {
        lv_label_set_text_fmt(progress, "%u%%, %s left", (unsigned)(100ULL * b->done / LV_MAX(b->words, 1)), left);
    }
    lv_label_set_text_fmt(position, "%d of %d", sel + 1, book_count);
}

static void show_library(void)
{
    char chosen[BOOK_ID_LEN] = "";
    if (is_open) {
        strlcpy(chosen, book.id, sizeof(chosen));
    } else if (sel < book_count) {
        strlcpy(chosen, books[sel].id, sizeof(chosen));
    }
    new_view(VIEW_LIBRARY);
    save_place();
    close_book();
    free_covers(-1);  // the list may be in a different order now
    int64_t t0 = esp_timer_get_time();
    book_count = book_list(books, BOOKS_MAX);
    ESP_LOGI(TAG, "%d books, listed in %d ms", book_count, (int)((esp_timer_get_time() - t0) / 1000));
    sel = 0;
    for (int i = 0; i < book_count; i++) {
        if (strcmp(books[i].id, chosen) == 0) {
            sel = i;
        }
    }
    if (book_count == 0) {
        lv_obj_t *icon = icon_obj_create(root, 130, ICON_BOOK, COLOR_DIM);
        lv_obj_align(icon, LV_ALIGN_CENTER, 0, -70);
        lv_label_set_text(label(FONT_TITLE, COLOR_TEXT, 215, 300), sdcard_ok ? "No books yet" : "No SD card");
        lv_obj_t *how = label(FONT_BODY, COLOR_DIM, 258, 290);
        lv_label_set_long_mode(how, LV_LABEL_LONG_WRAP);
        lv_obj_set_height(how, LV_SIZE_CONTENT);
        lv_label_set_text(how, sdcard_ok ? "Add them on your Mac with\ntools/watcher book\nand an EPUB file" : "Books are kept on it");
        return;
    }
    cover_img = lv_img_create(root);
    cover_blank = lv_obj_create(root);
    lv_obj_remove_style_all(cover_blank);
    lv_obj_set_size(cover_blank, COVER_W, COVER_H);
    lv_obj_align(cover_blank, LV_ALIGN_TOP_MID, 0, 26);
    lv_obj_set_style_bg_opa(cover_blank, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(cover_blank, 6, 0);
    lv_obj_clear_flag(cover_blank, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    blank_title = lv_label_create(cover_blank);
    lv_obj_set_width(blank_title, COVER_W - 24);
    lv_obj_set_style_text_font(blank_title, FONT_BODY, 0);
    lv_obj_set_style_text_align(blank_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(blank_title, LV_LABEL_LONG_WRAP);
    lv_obj_center(blank_title);
    title = label(FONT_TITLE, COLOR_TEXT, 272, 320);
    author = label(FONT_BODY, COLOR_DIM, 306, 290);
    progress = label(FONT_BODY, ACCENT, 334, 260);
    position = label(LV_FONT_DEFAULT, COLOR_DIM, 362, 180);
    lv_label_set_text(label(LV_FONT_DEFAULT, COLOR_DIM, 380, 180), EXIT_HINT);
    show_book();
}

static void open_book(void)
{
    book = books[sel];
    chapters = book_read_chapters(&book);
    bool ok = chapters && load_chapter(book.chapter) && seek(book.at);
    if (!ok) {
        ESP_LOGW(TAG, "Could not open %s", book.title);
        close_book();
        lv_label_set_text(progress, "Could not open this book");
        return;
    }
    is_open = true;
    place_changed = true;  // so it counts as read, and comes first in the list
    ended = book.opened && book.done >= book.words;
    ESP_LOGI(TAG, "Opened %s at chapter %u, word %u of %u", book.title, (unsigned)book.chapter + 1,
             (unsigned)(words_before + nth), (unsigned)book.words);
    moved_us = esp_timer_get_time();
    show_book_text();
}

static void draw_chapters(void)
{
    for (int r = 0; r < CHAPTER_ROWS; r++) {
        int i = chapter_sel - CHAPTER_ROWS / 2 + r;
        bool on = i == chapter_sel, real = i >= 0 && i < (int)book.chapters;
        lv_label_set_text(chapter_rows[r], real ? chapters[i].title : "");
        lv_obj_set_style_text_color(chapter_rows[r], on ? lv_color_black() : COLOR_DIM, 0);
        lv_obj_set_style_bg_opa(chapter_rows[r], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
}

static void show_chapters(void)
{
    new_view(VIEW_CHAPTERS);
    chapter_sel = book.chapter;
    lv_label_set_text(label(FONT_TITLE, ACCENT, 50, 250), "Chapters");
    for (int r = 0; r < CHAPTER_ROWS; r++) {
        lv_obj_t *l = label(FONT_BODY, COLOR_DIM, 100 + r * 44, 330);
        lv_obj_set_height(l, lv_font_get_line_height(FONT_BODY) + 12);
        lv_obj_set_style_pad_ver(l, 6, 0);
        lv_obj_set_style_pad_hor(l, 12, 0);
        lv_obj_set_style_radius(l, 16, 0);
        lv_obj_set_style_bg_color(l, ACCENT, 0);
        chapter_rows[r] = l;
    }
    lv_label_set_text(label(LV_FONT_DEFAULT, COLOR_DIM, 336, 290), "Click to go there, hold to go back");
    draw_chapters();
}

/* ---------- input ---------- */

static const char *const library_menu[] = { "Start again", "Delete book", "Cancel" };
static const char *const scroll_menu[] = { "One word at a time", "Chapters", "Library", "Cancel" };
static const char *const word_menu[] = { "Scroll", "Chapters", "Library", "Cancel" };

static void menu_pick(int item)
{
    if (view == VIEW_LIBRARY && item == 0) {
        book_forget_place(&books[sel]);
        show_library();
    } else if (view == VIEW_LIBRARY && item == 1) {
        book_delete(&books[sel]);
        show_library();
    } else if ((view == VIEW_PAUSED || view == VIEW_SCROLL) && item == 0) {
        switch_way(view == VIEW_PAUSED);
    } else if ((view == VIEW_PAUSED || view == VIEW_SCROLL) && item == 1) {
        show_chapters();
    } else if ((view == VIEW_PAUSED || view == VIEW_SCROLL) && item == 2) {
        show_library();
    }
}

static void choose_book(int by)
{
    sel = (sel + by + book_count) % book_count;
    show_book();
}

static void turn_page(int by)
{
    moved_us = esp_timer_get_time();
    if (!find_lines()) {
        return;
    }
    if (by > 0 && page + 1 < page_count) {
        place_changed |= seek(lines[pages[page + 1]].start);
    } else if (by > 0 && book.chapter + 1 < book.chapters) {
        place_changed |= load_chapter(book.chapter + 1) && seek(0);
    } else if (by < 0 && page > 0) {
        place_changed |= seek(lines[pages[page - 1]].start);
    } else if (by < 0 && book.chapter > 0 && load_chapter(book.chapter - 1) && find_lines()) {
        place_changed |= seek(lines[pages[page_count - 1]].start);
        placed_count = 0;
    }
    show_page();
}

static void tap_page(lv_point_t p)
{
    for (int i = 0; i < placed_count; i++) {
        const placed_t *w = &placed[i];
        int x = PAGE_X + w->x, y = PAGE_Y + w->line * LINE_H;
        if (p.x >= x - 4 && p.x <= x + w->w + 4 && p.y >= y && p.y < y + LINE_H) {
            place_changed |= seek(w->start);
            moved_us = esp_timer_get_time();
            show_page();
            return;
        }
    }
}

static void touch_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_get_act();
    if (indev == NULL || menu_is_open()) {
        dragging = false;  // it will not hear about the finger lifting
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        touch_from = p;
        swallow_touch = view == VIEW_READING;  // it only pauses
        pause_reading();
    }
    if (view == VIEW_SCROLL) {
        if (line_count > 0) {
            drag(code, p);
        }
        return;
    }
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
        return;
    }
    if (swallow_touch) {
        swallow_touch = false;
        return;
    }
    int dx = p.x - touch_from.x, dy = p.y - touch_from.y;
    bool swipe = LV_ABS(dx) > 50 && LV_ABS(dx) > LV_ABS(dy), tap = LV_ABS(dx) < 20 && LV_ABS(dy) < 20;
    if (view == VIEW_LIBRARY && book_count > 0) {
        if (swipe) {
            choose_book(dx < 0 ? 1 : -1);
        } else if (tap && p.y < 270) {
            open_book();
        }
    } else if (view == VIEW_PAUSED) {
        if (swipe) {
            turn_page(dx < 0 ? 1 : -1);
        } else if (tap) {
            tap_page(p);
        }
    }
}

static void on_input(input_event_t ev)
{
    if (books == NULL || placed == NULL) {
        return;
    }
    int by = ev == INPUT_ROTATE_RIGHT ? 1 : (ev == INPUT_ROTATE_LEFT ? -1 : 0);
    if (menu_is_open()) {
        menu_pick(menu_input(ev));
        return;
    }
    if (ev == INPUT_PRESS_DOWN) {
        // Pause now. The click only comes once it cannot be a double click,
        // which is a word or two later.
        swallow_click = view == VIEW_READING;
        pause_reading();
        return;
    }
    switch (view) {
    case VIEW_LIBRARY:
        if (book_count == 0) {
            break;
        }
        if (by) {
            choose_book(by);
        } else if (ev == INPUT_CLICK) {
            open_book();
        } else if (ev == INPUT_LONG_PRESS) {
            menu_open(screen, "This book", library_menu, 3, 2, 1);
        }
        break;
    case VIEW_SCROLL:
        if (by) {
            static const int steps[TURNS_MOST] = { 1, 1, 2, 5, LINES };
            int turns = turns_lately(by);
            scroll_by(by * steps[turns - 1], turns <= 2);
            if (turns > 2) {
                show_scroll_info();
            }
        } else if (ev == INPUT_CLICK && !swallow_click) {
            scroll_page();
        } else if (ev == INPUT_LONG_PRESS) {
            menu_open(screen, "Reading", scroll_menu, 4, 0, -1);
        }
        break;
    case VIEW_PAUSED:
        if (by) {
            move_by_turn(by);
            moved_us = esp_timer_get_time();
            show_page();
        } else if (ev == INPUT_CLICK && !swallow_click) {
            start_reading();
        } else if (ev == INPUT_LONG_PRESS) {
            menu_open(screen, "Reading", word_menu, 4, 0, -1);
        }
        break;
    case VIEW_READING:
        if (by) {
            settings_set_book_wpm(settings_book_wpm() + by * SPEED_STEP);
            show_speed();
        }
        break;
    case VIEW_CHAPTERS:
        if (by) {
            static const int steps[TURNS_MOST] = { 1, 1, 2, 5, 10 };
            int step = steps[turns_lately(by) - 1];
            chapter_sel = LV_CLAMP(0, chapter_sel + by * step, (int)book.chapters - 1);
            draw_chapters();
        } else if (ev == INPUT_CLICK) {
            place_changed |= load_chapter(chapter_sel) && seek(0);
            moved_us = esp_timer_get_time();
            show_book_text();
        } else if (ev == INPUT_LONG_PRESS) {
            show_book_text();
        }
        break;
    }
    if (ev == INPUT_CLICK || ev == INPUT_LONG_PRESS) {
        swallow_click = false;
    }
}

static void enter(lv_obj_t *scr)
{
    screen = scr;
    if (books == NULL) {
        books = heap_caps_calloc(BOOKS_MAX, sizeof(book_t), MALLOC_CAP_SPIRAM);
        placed = heap_caps_malloc(PAGE_WORDS * sizeof(placed_t), MALLOC_CAP_SPIRAM);
    }
    root = lv_obj_create(scr);
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(root, touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(root, touch_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(root, touch_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(root, touch_cb, LV_EVENT_PRESS_LOST, NULL);
    swallow_click = swallow_touch = false;
    if (books == NULL || placed == NULL) {
        lv_label_set_text(label(FONT_TITLE, COLOR_TEXT, 190, 300), "Out of memory");
        return;
    }
    ui_alive = true;
    idle_timer = lv_timer_create(idle_cb, 1000, NULL);
    show_library();
}

static void leave(void)
{
    if (!ui_alive) {
        return;
    }
    pause_reading();
    save_place();
    end_scroll();
    lv_timer_del(idle_timer);
    close_book();
    free_covers(-1);
    lv_img_cache_invalidate_src(&cover_dsc);
    view = VIEW_LIBRARY;
    ui_alive = false;
}

/* ---------- for uploads and self tests ---------- */

bool books_reading(void)
{
    return ui_alive && view == VIEW_READING;
}

bool books_is_open(const char *id)
{
    lvgl_port_lock(0);
    bool open = is_open && strcmp(book.id, id) == 0;
    lvgl_port_unlock();
    return open;
}

void books_changed(void)
{
    lvgl_port_lock(0);
    if (ui_alive && view == VIEW_LIBRARY && !menu_is_open()) {
        show_library();
    }
    lvgl_port_unlock();
}

void books_test_info(char *buf, size_t n, uint32_t *done)
{
    static const char *const names[] = { "library", "scroll", "paused", "reading", "chapters" };
    lvgl_port_lock(0);
    bool scrolling = is_open && view == VIEW_SCROLL && line_count > 0;
    bool ended_was = ended;
    sync_to_scroll();
    *done = is_open ? words_before + nth : 0;
    if (scrolling) {
        snprintf(buf, n, "scroll, %s, chapter %u, line %d of %d, word %u: \"%.*s\"%s", book.title,
                 (unsigned)book.chapter + 1, (int)(scroll_to / LINE_H + 0.5f), line_count, (unsigned)*done,
                 (int)word.len, text + word.start, ended ? ", the end" : "");
    } else if (is_open) {
        snprintf(buf, n, "%s, %s, chapter %u, page %d of %d, word %u: \"%.*s\"", names[view], book.title,
                 (unsigned)book.chapter + 1, page + 1, page_count, (unsigned)*done, (int)word.len, text + word.start);
    } else {
        snprintf(buf, n, "%s, %d books, \"%s\"", names[view], book_count, book_count ? books[sel].title : "");
    }
    ended = scrolling ? ended : ended_was;
    lvgl_port_unlock();
}

const app_t app_books = {
    .name = "Books",
    .icon = ICON_BOOK,
    .color = 0xFFB74D,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
