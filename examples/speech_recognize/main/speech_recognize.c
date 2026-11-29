// Startup: mounts the SD card, starts the display and opens the home screen.
//
// The wake word code below (feed_Task, detect_Task, wakeup_init) is not used
// yet. It is kept for trying on device speech recognition later.

#include <dirent.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "mbedtls/base64.h"
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "esp_afe_sr_models.h"
#include "model_path.h"

#include "sensecap-watcher.h"
#include "apps.h"
#include "alarm.h"
#include "countdown.h"
#include "games.h"
#include "menu.h"
#include "jpeg_util.h"
#include "radio.h"
#include "settings.h"
#include "touch.h"
#include "voice.h"
#include "lv_psram.h"
#include "messages.h"
#include "msg_store.h"
#include "net.h"

static const char *TAG = "main";

// Set to 1 to run a self test at startup that goes through every app without
// touching the knob, and logs what happens. Watch it with `make monitor`.
// 9 plays both games, and logs pictures of them.
// 8 logs pictures of the newer screens (never messages, photos or the camera),
// and tests the timer, saved message pictures and Night Drive.
// 7 saves a drawing and deletes it again, and briefly rings a real alarm.
// 6 times scrolling in Messages, and checks that click and leaving stop audio.
// 5 tests long voice messages, the clock, a real alarm, the stopwatch and Draw.
// 4 opens Messages and clicks the newest one (to play saved audio).
// 3 plays each radio station for 10 seconds.
// 2 runs only the hold to talk test: once on Wi-Fi it opens Messages and holds
// the knob for 6 seconds, so something can be said to the Watcher meanwhile.
#define SELF_TEST (0)

static void log_memory(const char *when);

static void wait_ms(int ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static void self_test(void)
{
    ESP_LOGI(TAG, "Self test: recorder, hold for 2 s then let go");
    app_manager_open(1);
    wait_ms(1500);
    app_manager_inject(INPUT_PRESS_DOWN);
    wait_ms(2000);
    app_manager_inject(INPUT_PRESS_UP);
    wait_ms(4000);
    ESP_LOGI(TAG, "Self test: recorder, play the newest from the list");
    app_manager_inject(INPUT_CLICK);
    wait_ms(3500);
    ESP_LOGI(TAG, "Self test: recorder, going home");
    app_manager_go_home();
    ESP_LOGI(TAG, "Self test: recorder, back home");

    ESP_LOGI(TAG, "Self test: messages, a local message and a question");
    message_in_t *m = calloc(1, sizeof(*m));  // too big for this task's stack
    m->has_light = true;
    m->light = 0x00ACC1;
    strlcpy(m->title, "Self test", sizeof(m->title));
    strlcpy(m->text, "This message was added on the device.", sizeof(m->text));
    strlcpy(m->from, "Watcher", sizeof(m->from));
    messages_add(m, "none");
    free(m);
    wait_ms(1500);
    char choices[2][ASK_CHOICE_LEN] = { "Yes", "No" };
    ask_show("Did the banner show?", choices, 2, "none");
    wait_ms(1000);
    app_manager_inject(INPUT_CLICK);
    ESP_LOGI(TAG, "Self test: question answer %d (0 expected)", ask_wait(3000));
    app_manager_open(0);
    wait_ms(1500);

    ESP_LOGI(TAG, "Self test: camera, take a photo");
    app_manager_open(2);
    wait_ms(3000);
    app_manager_inject(INPUT_CLICK);
    wait_ms(2000);
    ESP_LOGI(TAG, "Self test: photos, delete the photo just taken from the hold menu");
    app_manager_open(3);
    wait_ms(1500);
    app_manager_inject(INPUT_LONG_PRESS);
    wait_ms(500);
    app_manager_inject(INPUT_ROTATE_RIGHT);  // from Cancel to Delete photo
    wait_ms(300);
    app_manager_inject(INPUT_CLICK);
    wait_ms(1500);
    ESP_LOGI(TAG, "Self test: settings, scroll through the rows");
    app_manager_open(9);
    for (int i = 0; i < 6; i++) {
        wait_ms(300);
        app_manager_inject(INPUT_ROTATE_RIGHT);
    }
    wait_ms(1000);
    ESP_LOGI(TAG, "Self test: sounds, play the sweep and then a chime");
    app_manager_open(4);
    wait_ms(500);
    app_manager_inject(INPUT_CLICK);
    wait_ms(9500);  // the sweep is 8 s, a click while playing would stop it
    for (int i = 0; i < 4; i++) {
        app_manager_inject(INPUT_ROTATE_RIGHT);
    }
    wait_ms(300);
    app_manager_inject(INPUT_CLICK);
    wait_ms(2000);
    ESP_LOGI(TAG, "Self test: done, back to home");
    app_manager_go_home();
}

static void press(input_event_t ev, int times, int then_ms);

#define SNAP_MAX (460 * 460 * 2)
static uint8_t *snap_px;
static lv_img_dsc_t snap_dsc;
static volatile int snap_done;

static void snap_cb(lv_timer_t *t)  // on the LVGL task, which has the stack for drawing
{
    lv_obj_t *over = lv_obj_get_child(lv_layer_sys(), 0);
    lv_res_t r = lv_snapshot_take_to_buf(over ? over : lv_scr_act(), LV_IMG_CF_TRUE_COLOR, &snap_dsc, snap_px, SNAP_MAX);
    snap_done = r == LV_RES_OK ? 1 : -1;
}

// Logs what is on screen as a base64 JPEG.
static void snapshot(const char *what)
{
    if (snap_px == NULL) {
        snap_px = heap_caps_malloc(SNAP_MAX, MALLOC_CAP_SPIRAM);
    }
    snap_done = 0;
    lvgl_port_lock(0);
    lv_timer_set_repeat_count(lv_timer_create(snap_cb, 1, NULL), 1);
    lvgl_port_unlock();
    while (snap_done == 0) {
        wait_ms(10);
    }
    size_t len = 0, out = 0;
    uint8_t *jpg = snap_done > 0 ? jpeg_encode_rgb565(snap_px, snap_dsc.header.w, snap_dsc.header.h, 80, &len) : NULL;
    unsigned char line[128];
    printf("\nSNAP begin %s %d\n", what, (int)len);
    for (size_t pos = 0; jpg && pos < len; pos += 90) {
        mbedtls_base64_encode(line, sizeof(line), &out, jpg + pos, LV_MIN(90, len - pos));
        printf("SNAP:%s\n", line);
        if (pos % 900 == 0) {
            wait_ms(10);
        }
    }
    printf("SNAP end\n");
    heap_caps_free(jpg);
}

static volatile int picture_result;

static void test_picture_cb(int id, uint8_t *data, size_t len, int w, int h)
{
    bool same = data && len == 5000 && w == 0 && h == 0;
    for (size_t i = 0; same && i < len; i++) {
        same = data[i] == (uint8_t)(i * 7);
    }
    heap_caps_free(data);
    picture_result = same ? 1 : -1;
}

// Saves a message file with a picture at the end and reads the picture back.
// Its id is lower than any real one, so it can never push out a real message.
static void message_picture_test(void)
{
    msg_record_t *r = heap_caps_calloc(1, sizeof(*r), MALLOC_CAP_SPIRAM);
    uint8_t *jpg = heap_caps_malloc(5000, MALLOC_CAP_SPIRAM), *px = heap_caps_calloc(1, 800, MALLOC_CAP_SPIRAM);
    for (int i = 0; i < 5000; i++) {
        jpg[i] = (uint8_t)(i * 7);
    }
    r->id = 1;
    r->px_w = r->px_h = 20;
    r->aac_len = 333;
    struct stat st;
    if (stat("/sdcard/msgs/M0000001.MSG", &st) == 0) {
        ESP_LOGW(TAG, "Screens test: message 1 exists, skipping the picture test");
    } else {
        bool saved = msg_store_save(r, px, (const int16_t *)px, jpg, 5000);
        picture_result = 0;
        msg_store_open_picture(1, test_picture_cb);
        for (int i = 0; i < 200 && picture_result == 0; i++) {
            wait_ms(10);
        }
        ESP_LOGI(TAG, "Screens test: message picture saved %d, read back %d (1 and 1 expected)", saved, picture_result);
        msg_store_cancel_picture();
        msg_store_delete(1);
    }
    heap_caps_free(r);
    heap_caps_free(jpg);
    heap_caps_free(px);
}

static int newest_photo(char name[PHOTO_NAME_LEN]);

// Opens a picture far bigger than the screen, saved the way new messages are.
static void viewer_test(void)
{
    const int w = 880, h = 480;  // enough to be shrunk by half when it opens
    uint8_t *px = heap_caps_malloc(w * h * 2, MALLOC_CAP_SPIRAM);
    static const uint16_t stripes[] = { 0xF800, 0x07E0, 0x001F, 0xFFFF, 0xFFE0 };
    for (int i = 0; px && i < w * h; i++) {
        uint16_t c = stripes[(i % w / 60 + i / w / 100) % 5];
        px[2 * i] = c >> 8;
        px[2 * i + 1] = c & 0xFF;
    }
    size_t len = 0;
    uint8_t *jpg = px ? jpeg_encode_rgb565(px, w, h, 80, &len) : NULL;
    msg_record_t *r = heap_caps_calloc(1, sizeof(*r), MALLOC_CAP_SPIRAM);
    r->id = 1;
    r->px_w = r->px_h = 20;
    struct stat st;
    wait_ms(500);
    bool ok = jpg && stat("/sdcard/msgs/M0000001.MSG", &st) != 0 && msg_store_save(r, px, NULL, jpg, len);
    heap_caps_free(px);
    heap_caps_free(jpg);
    heap_caps_free(r);
    ESP_LOGI(TAG, "Screens test: big picture of %u bytes, saved %d", (unsigned)len, ok);
    app_manager_open(0);
    wait_ms(800);
    if (ok) {
        lvgl_port_lock(0);
        messages_test_open_picture(1);
        lvgl_port_unlock();
        wait_ms(3000);
        snapshot("viewer");  // it covers the messages
        press(INPUT_CLICK, 1, 500);
        ESP_LOGI(TAG, "Screens test: viewer open %d after a click (0 expected)", messages_picture_is_open());
        msg_store_delete(1);
    }

    lvgl_port_lock(0);
    bool both = messages_test_select_both();
    lvgl_port_unlock();
    ESP_LOGI(TAG, "Screens test: a message with voice and a picture: %d", both);
    if (both) {
        wait_ms(500);
        press(INPUT_PRESS_DOWN, 1, 0);
        press(INPUT_PRESS_UP, 1, 100);
        press(INPUT_CLICK, 1, 500);
        ESP_LOGI(TAG, "Screens test: menu %d (1 expected)", menu_is_open());
        press(INPUT_ROTATE_RIGHT, 1, 0);
        press(INPUT_CLICK, 1, 1500);
        ESP_LOGI(TAG, "Screens test: menu %d, picture %d (0 and 1 expected)", menu_is_open(), messages_picture_is_open());
        press(INPUT_CLICK, 1, 500);
        press(INPUT_CLICK, 1, 500);
        press(INPUT_CLICK, 1, 1500);
        ESP_LOGI(TAG, "Screens test: picture %d, voice playing %d (0 and 1 expected)", messages_picture_is_open(),
                 sounds_clip_active());
        press(INPUT_CLICK, 1, 1000);
        ESP_LOGI(TAG, "Screens test: after a click, voice playing %d, menu %d (0 and 0 expected)", sounds_clip_active(),
                 menu_is_open());
    }
}

// Takes a photo and deletes it again, and shows the details in Photos with the
// photo itself hidden.
static void photo_test(void)
{
    char before[PHOTO_NAME_LEN], after[PHOTO_NAME_LEN], path[48];
    int n0 = newest_photo(before);
    app_manager_open(2);
    wait_ms(5000);
    press(INPUT_CLICK, 1, 2500);
    app_manager_go_home();
    wait_ms(500);
    int n1 = newest_photo(after);
    ESP_LOGI(TAG, "Screens test: %d photos, then %d (one more expected). Least free stack on the camera task: %u", n0, n1,
             (unsigned)uxTaskGetStackHighWaterMark(xTaskGetHandle("camera")));
    if (n1 == n0 + 1 && strcmp(after, before) > 0) {  // only ever delete the one just taken
        snprintf(path, sizeof(path), PHOTOS_DIR "/%s", after);
        unlink(path);
        ESP_LOGI(TAG, "Screens test: deleted it, %d photos", newest_photo(after));
    }
    app_manager_open(3);
    wait_ms(1000);
    press(INPUT_CLICK, 1, 300);
    lvgl_port_lock(0);
    lv_obj_add_flag(lv_obj_get_child(lv_scr_act(), 0), LV_OBJ_FLAG_HIDDEN);
    lvgl_port_unlock();
    snapshot("photo-details");
}

static void screens_test(void)
{
    struct tm now;
    while (!clock_local(&now)) {
        wait_ms(500);
    }
    message_picture_test();
    app_manager_go_home();
    wait_ms(1500);
    snapshot("home");
    app_manager_open(1);
    wait_ms(1000);
    snapshot("recorder");

    app_manager_open(6);
    press(INPUT_ROTATE_LEFT, 1, 500);
    snapshot("timer");
    int timer_was = settings_timer_seconds();
    press(INPUT_LONG_PRESS, 1, 300);
    press(INPUT_ROTATE_RIGHT, 1, 300);
    snapshot("timer-set");
    lvgl_port_lock(0);
    settings_set_timer_seconds(5);
    countdown_reset();
    countdown_toggle();
    lvgl_port_unlock();
    app_manager_open(1);
    wait_ms(2000);
    ESP_LOGI(TAG, "Screens test: timer running %d with %d ms left", countdown_running(), (int)countdown_left_ms());
    wait_ms(4500);
    ESP_LOGI(TAG, "Screens test: ringing %d over %s (1 and Clock expected)", countdown_ringing(), app_manager_active()->name);
    snapshot("timer-ringing");
    press(INPUT_CLICK, 1, 1000);
    ESP_LOGI(TAG, "Screens test: after a click, ringing %d (0 expected)", countdown_ringing());
    lvgl_port_lock(0);
    settings_set_timer_seconds(timer_was);
    countdown_reset();
    lvgl_port_unlock();

    viewer_test();
    photo_test();

    int best_was = settings_drive_best();
    app_manager_open(8);
    wait_ms(800);
    snapshot("games");
    press(INPUT_CLICK, 1, 6500);
    press(INPUT_ROTATE_RIGHT, 2, 300);
    press(INPUT_CLICK, 1, 300);
    snapshot("drive-paused");
    press(INPUT_CLICK, 1, 2500);
    snapshot("drive");
    wait_ms(50000);  // long enough to run out of cars
    snapshot("drive-over");
    press(INPUT_LONG_PRESS, 1, 800);
    snapshot("games-after");
    settings_set_drive_best(best_was);
    settings_save();

    app_manager_go_home();
    log_memory("after the screens test");
}

// Taps a tile, through the same event that a finger causes.
static void tap_tile(int tile)
{
    lvgl_port_lock(0);
    lv_event_send(lv_obj_get_child(lv_obj_get_child(lv_scr_act(), 0), tile), LV_EVENT_PRESSED, NULL);
    lvgl_port_unlock();
}

static void games_test(void)
{
    int drive_was = settings_drive_best(), pairs_was = settings_pairs_best();
    wait_ms(4000);
    app_manager_open(8);
    wait_ms(500);
    snapshot("list-drive");
    press(INPUT_CLICK, 1, 8000);
    press(INPUT_CLICK, 1, 500);       // pause, as taking pictures would compete with the game
    snapshot("drive-gauge");
    press(INPUT_LONG_PRESS, 1, 500);  // back to the list
    press(INPUT_ROTATE_RIGHT, 1, 500);
    snapshot("list-pairs");
    press(INPUT_CLICK, 1, 500);
    snapshot("pairs-start");

    const pairs_t *p = game_pairs_state();
    int other = 1;
    while (p->animal[other] == p->animal[0]) {
        other++;
    }
    press(INPUT_CLICK, 1, 0);  // the first tile, with the knob
    tap_tile(other);           // and one that does not match, by touch
    wait_ms(200);
    ESP_LOGI(TAG, "Games test: %d try, %d and %d face up (1, 1 and 1 expected)", p->tries, p->up[0], p->up[other]);
    wait_ms(1800);
    ESP_LOGI(TAG, "Games test: after a miss, %d and %d face up (0 and 0 expected)", p->up[0], p->up[other]);
    for (int a = 0; a < PAIRS_ANIMALS; a++) {
        for (int i = 0; i < PAIRS_TILES; i++) {
            if (p->animal[i] == a) {
                tap_tile(i);
                wait_ms(250);
            }
        }
        if (a == PAIRS_ANIMALS / 2) {
            wait_ms(500);
            snapshot("pairs-half");
        }
    }
    snapshot("pairs-all");
    ESP_LOGI(TAG, "Games test: %d pairs left after %d tries (0 and 9 expected)", p->pairs_left, p->tries);
    wait_ms(2500);
    snapshot("pairs-result");
    press(INPUT_CLICK, 1, 500);
    ESP_LOGI(TAG, "Games test: new game, %d pairs left, %d tries (8 and 0 expected)", p->pairs_left, p->tries);
    press(INPUT_LONG_PRESS, 1, 500);
    settings_set_drive_best(drive_was);
    settings_set_pairs_best(pairs_was);
    settings_save();
    ESP_LOGI(TAG, "Games test: your best scores are %d and %d", settings_drive_best(), settings_pairs_best());
    app_manager_go_home();
    log_memory("after the games test");
}

static void voice_test(void)
{
    for (int i = 0; i < 120 && (!net_connected() || settings_listener_age() < 0); i++) {
        wait_ms(500);  // Wi-Fi, then a check in from `watcher listen` (every 30 s)
    }
    ESP_LOGI(TAG, "Voice test: holding the knob for 6 s, speak now");
    app_manager_open(0);
    wait_ms(1000);
    app_manager_inject(INPUT_PRESS_DOWN);
    wait_ms(6000);
    app_manager_inject(INPUT_PRESS_UP);
    ESP_LOGI(TAG, "Voice test: released");
}

static void radio_test(void)
{
    for (int i = 0; i < 60 && !net_connected(); i++) {
        wait_ms(500);
    }
    app_manager_open(5);
    for (int station = 0; station < radio_station_count; station++) {
        ESP_LOGI(TAG, "Radio test: %s for 10 s", radio_stations[station].name);
        radio_play(station);
        for (int t = 0; t < 10; t++) {
            wait_ms(1000);
            char title[128];
            radio_title(title, sizeof(title));
            ESP_LOGI(TAG, "Radio test: %d s, state %d, title \"%s\"", t + 1, radio_state(), title);
        }
    }
    ESP_LOGI(TAG, "Radio test: C89.5 again, turn the volume, click, then double click home");
    radio_play(2);
    wait_ms(6000);
    for (int i = 0; i < 4; i++) {
        app_manager_inject(INPUT_ROTATE_RIGHT);
        wait_ms(300);
    }
    for (int i = 0; i < 4; i++) {
        app_manager_inject(INPUT_ROTATE_LEFT);
        wait_ms(300);
    }
    app_manager_inject(INPUT_CLICK);  // stop
    wait_ms(1500);
    app_manager_inject(INPUT_DOUBLE_CLICK);
    wait_ms(1500);
    ESP_LOGI(TAG, "Radio test: home screen is %s", app_manager_active() == NULL ? "showing" : "NOT showing");
    radio_stop();
    ESP_LOGI(TAG, "Radio test: stopped");
}

static void saved_messages_test(void)
{
    ESP_LOGI(TAG, "Saved messages test: %d messages, %d unread. Clicking the newest.", messages_count(),
             messages_unread());
    app_manager_open(0);
    wait_ms(1500);
    app_manager_inject(INPUT_CLICK);
}

static void press(input_event_t ev, int times, int then_ms)
{
    for (int i = 0; i < times; i++) {
        app_manager_inject(ev);
        wait_ms(400);
    }
    wait_ms(then_ms);
}

static const char *open_app_name(void)
{
    return app_manager_active() ? app_manager_active()->name : "home";
}

static volatile int redraw_ms;

static void redraw_cb(lv_timer_t *t)
{
    int64_t t0 = esp_timer_get_time();
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(NULL);
    redraw_ms = (int)((esp_timer_get_time() - t0) / 1000);
}

// How long the whole screen takes to draw, which is what limits scrolling.
static void log_redraw(const char *what)
{
    wait_ms(1200);  // let scrolling finish
    int total = 0;
    for (int i = 0; i < 5; i++) {
        redraw_ms = -1;
        lvgl_port_lock(0);
        lv_timer_set_repeat_count(lv_timer_create(redraw_cb, 1, NULL), 1);
        lvgl_port_unlock();
        for (int w = 0; w < 200 && redraw_ms < 0; w++) {
            wait_ms(10);
        }
        total += redraw_ms;
    }
    ESP_LOGI(TAG, "Scroll test: %s: %d ms to draw the screen", what, total / 5);
}

static void press(input_event_t ev, int times, int then_ms);

static void scroll_test(void)
{
    int64_t t0 = esp_timer_get_time();
    app_manager_open(0);
    ESP_LOGI(TAG, "Scroll test: Messages opened in %d ms", (int)((esp_timer_get_time() - t0) / 1000));
    log_redraw("newest message");
    press(INPUT_ROTATE_RIGHT, 6, 0);
    log_redraw("top of the 6 minute message");
    press(INPUT_ROTATE_RIGHT, 25, 0);
    log_redraw("middle of it");
    press(INPUT_ROTATE_RIGHT, 25, 0);
    log_redraw("further down");

    lv_mem_monitor_t mem;
    lvgl_port_lock(0);
    lv_mem_monitor(&mem);
    lvgl_port_unlock();
    ESP_LOGI(TAG, "Scroll test: LVGL memory, %d%% used, %d bytes free", mem.used_pct, (int)mem.free_size);

    // Back to the top of this long message, by leaving and coming back.
    app_manager_go_home();
    app_manager_open(0);
    press(INPUT_ROTATE_RIGHT, 6, 1000);

    // A real click also presses the knob first, which is what broke stopping.
    for (int click = 0; click < 3; click++) {
        app_manager_inject(INPUT_PRESS_DOWN);
        wait_ms(80);
        app_manager_inject(INPUT_PRESS_UP);
        wait_ms(260);
        app_manager_inject(INPUT_CLICK);
        wait_ms(5000);
        ESP_LOGI(TAG, "Scroll test: after click %d, playing %d, loading %d (%d and 0 expected)", click + 1,
                 sounds_clip_active(), msg_store_loading(), click != 1);
    }
    ESP_LOGI(TAG, "Scroll test: playing %d, now leaving Messages", sounds_clip_active());
    app_manager_go_home();
    wait_ms(1000);
    ESP_LOGI(TAG, "Scroll test: after leaving, playing %d (0 expected)", sounds_clip_active());
}

// The number of photos, and the name of the newest.
static int newest_photo(char name[PHOTO_NAME_LEN])
{
    int n = 0;
    name[0] = 0;
    DIR *d = opendir(PHOTOS_DIR);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (strlen(e->d_name) < PHOTO_NAME_LEN && strncasecmp(e->d_name, "IMG", 3) == 0) {
            n++;
            if (strcmp(e->d_name, name) > 0) {
                strcpy(name, e->d_name);
            }
        }
    }
    if (d) {
        closedir(d);
    }
    return n;
}

// Saves a drawing and deletes it again, then rings the alarm.
static void draw_test(void)
{
    // Coloured stripes, to check that the JPEG keeps the colours.
    static const uint16_t stripes[] = { 0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000, 0xFFE0 };
    const int size = 412;
    uint8_t *px = heap_caps_malloc(size * size * 2, MALLOC_CAP_SPIRAM), *back = jpeg_alloc_pixels(416 * 416 * 2);
    size_t len = 0;
    int w = 0, h = 0, worst = 0;
    for (int i = 0; i < size * size; i++) {
        uint16_t c = stripes[i % size / 32 % 6];
        px[2 * i] = c >> 8;
        px[2 * i + 1] = c & 0xFF;
    }
    uint8_t *jpg = jpeg_encode_rgb565(px, size, size, 90, &len);
    esp_err_t err = jpg ? jpeg_decode_rgb565(jpg, len, back, 416 * 416 * 2, &w, &h) : ESP_FAIL;
    for (int y = 0; err == ESP_OK && y < size; y++) {
        for (int x = 16; x < size; x += 32) {  // the middle of each stripe
            unsigned a = px[2 * (y * size + x)] << 8 | px[2 * (y * size + x) + 1];
            unsigned b = back[2 * (y * w + x)] << 8 | back[2 * (y * w + x) + 1];
            worst = LV_MAX(worst, abs((int)(a >> 11) - (int)(b >> 11)));
            worst = LV_MAX(worst, abs((int)(a >> 6 & 0x1F) - (int)(b >> 6 & 0x1F)));
            worst = LV_MAX(worst, abs((int)(a & 0x1F) - (int)(b & 0x1F)));
        }
    }
    ESP_LOGI(TAG, "Draw test: stripes: %s, %d x %d, %u bytes, colours off by at most %d of 31", esp_err_to_name(err),
             w, h, (unsigned)len, worst);
    heap_caps_free(jpg);
    heap_caps_free(px);
    heap_caps_free(back);

    char before[PHOTO_NAME_LEN], after[PHOTO_NAME_LEN];
    int n0 = newest_photo(before);
    app_manager_open(7);
    wait_ms(1000);
    press(INPUT_LONG_PRESS, 1, 500);
    press(INPUT_CLICK, 1, 2500);
    int n1 = newest_photo(after);
    ESP_LOGI(TAG, "Draw test: %d photos, then %d (one more expected), newest %s, then %s", n0, n1, before, after);
    ESP_LOGI(TAG, "Draw test: least free stack on the LVGL task: %u", (unsigned)uxTaskGetStackHighWaterMark(xTaskGetHandle("LVGL task")));
    app_manager_open(3);
    wait_ms(1500);
    press(INPUT_LONG_PRESS, 1, 500);
    press(INPUT_CLICK, 1, 500);
    ESP_LOGI(TAG, "Draw test: after Cancel, %d photos (%d expected)", newest_photo(before), n1);
    if (n1 == n0 + 1 && strcmp(before, after) == 0) {  // only ever delete the one made above
        press(INPUT_LONG_PRESS, 1, 500);
        press(INPUT_ROTATE_LEFT, 1, 300);
        press(INPUT_CLICK, 1, 1500);
        ESP_LOGI(TAG, "Draw test: after Delete, %d photos (%d expected), newest %s", newest_photo(before), n0, before);
    }

    struct tm now;
    while (!clock_local(&now)) {
        wait_ms(500);
    }
    bool was_on = settings_alarm_on();  // nothing here saves the settings
    int was_minutes = settings_alarm_minutes();
    lvgl_port_lock(0);
    settings_set_alarm(true, (now.tm_hour * 60 + now.tm_min + 1) % 1440);
    alarm_changed();
    lvgl_port_unlock();
    for (int i = 0; i < 150 && !alarm_ringing(); i++) {
        wait_ms(500);
    }
    ESP_LOGI(TAG, "Draw test: ringing %d, listening for 5 s", alarm_ringing());
    wait_ms(5000);
    press(INPUT_CLICK, 1, 1000);
    ESP_LOGI(TAG, "Draw test: after a click, ringing %d, snoozed for %d s", alarm_ringing(),
             (int)(alarm_snoozed_until() - time(NULL)));
    lvgl_port_lock(0);
    alarm_end_snooze();
    lvgl_port_unlock();
    wait_ms(6000);
    ESP_LOGI(TAG, "Draw test: snooze over, ringing %d", alarm_ringing());
    press(INPUT_LONG_PRESS, 1, 1500);
    ESP_LOGI(TAG, "Draw test: after a hold, ringing %d, snoozing %d", alarm_ringing(), alarm_snoozed_until() != 0);
    lvgl_port_lock(0);
    settings_set_alarm(was_on, was_minutes);
    alarm_changed();
    lvgl_port_unlock();
    app_manager_go_home();
    log_memory("after the draw test");
}

static void clock_test(void)
{
    ESP_LOGI(TAG, "Clock test: playing the newest message, then 10 s of the one below it");
    app_manager_open(0);
    wait_ms(1500);
    press(INPUT_CLICK, 1, 8000);
    press(INPUT_ROTATE_RIGHT, 6, 500);
    press(INPUT_CLICK, 1, 12000);
    sounds_stop();

    struct tm now, chip = { 0 };
    for (int i = 0; i < 60 && !(clock_local(&now) && settings_rtc_set()); i++) {
        wait_ms(500);
    }
    time_t t = time(NULL);
    struct tm utc;
    gmtime_r(&t, &utc);
    bsp_rtc_get_time(&chip);
    ESP_LOGI(TAG, "Clock test: UTC is %02d:%02d:%02d, the clock chip says %02d:%02d:%02d", utc.tm_hour, utc.tm_min,
             utc.tm_sec, chip.tm_hour, chip.tm_min, chip.tm_sec);

    // Nothing here saves the settings, so your own alarm is back even after a crash.
    bool was_on = settings_alarm_on();
    int was_minutes = settings_alarm_minutes();
    clock_local(&now);
    lvgl_port_lock(0);
    settings_set_alarm(true, (now.tm_hour * 60 + now.tm_min + 1) % 1440);
    alarm_changed();
    lvgl_port_unlock();
    app_manager_open(1);
    ESP_LOGI(TAG, "Clock test: alarm set for the next minute, %d s away, with %s open", 60 - now.tm_sec, open_app_name());
    for (int i = 0; i < 150 && !alarm_ringing(); i++) {
        wait_ms(500);
    }
    ESP_LOGI(TAG, "Clock test: ringing %d, open app %s", alarm_ringing(), open_app_name());
    wait_ms(4000);
    press(INPUT_ROTATE_RIGHT, 1, 0);
    ESP_LOGI(TAG, "Clock test: after a turn, ringing %d (1 expected)", alarm_ringing());
    press(INPUT_CLICK, 1, 500);
    ESP_LOGI(TAG, "Clock test: after a click, ringing %d, snoozed for %d s (0 and about 540 expected)", alarm_ringing(),
             (int)(alarm_snoozed_until() - time(NULL)));
    lvgl_port_lock(0);
    alarm_end_snooze();
    lvgl_port_unlock();
    wait_ms(3000);
    ESP_LOGI(TAG, "Clock test: snooze over, ringing %d (1 expected)", alarm_ringing());
    press(INPUT_LONG_PRESS, 1, 2000);
    ESP_LOGI(TAG, "Clock test: after a hold, ringing %d, snoozing %d (0 and 0 expected)", alarm_ringing(),
             alarm_snoozed_until() != 0);
    lvgl_port_lock(0);
    settings_set_alarm(was_on, was_minutes);
    alarm_changed();
    lvgl_port_unlock();

    press(INPUT_ROTATE_LEFT, 2, 500);  // from the clock page round to the stopwatch
    press(INPUT_CLICK, 1, 2600);
    press(INPUT_CLICK, 1, 1000);
    int64_t stopped = stopwatch_us();
    wait_ms(500);
    ESP_LOGI(TAG, "Clock test: stopwatch %d ms, still %d ms half a second later (both about 3000)",
             (int)(stopped / 1000), (int)(stopwatch_us() / 1000));
    press(INPUT_LONG_PRESS, 1, 300);
    ESP_LOGI(TAG, "Clock test: stopwatch reset to %d", (int)stopwatch_us());

    app_manager_open(7);
    press(INPUT_ROTATE_RIGHT, 3, 0);
    press(INPUT_CLICK, 2, 1000);
    ESP_LOGI(TAG, "Clock test: %s is open", open_app_name());
    app_manager_go_home();
    log_memory("after the clock test");
}

bool sdcard_ok = false;

void *lv_psram_pool_alloc(size_t size)
{
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    assert(p != NULL);
    return p;
}

// Like bsp_lvgl_init(), but with small drawing buffers in DMA capable internal
// RAM. The BSP default draws the whole screen into PSRAM, which the SPI DMA
// cannot read, so every transfer needs a bounce buffer from internal RAM. With
// Wi-Fi and the microphone running there is not always one to be had, a
// transfer fails, and the UI freezes waiting for it.
#define DRAW_ROWS (24)  // 412 x 24 x 2 bytes fits one LCD transfer (412*412*2/16)

static lv_disp_t *display_init(void)
{
    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = DRV_LCD_H_RES * DRAW_ROWS,
        .double_buffer = true,
        .flags = { .buff_dma = true, .buff_spiram = false },
    };
    cfg.lvgl_port_cfg.task_priority = CONFIG_LVGL_PORT_TASK_PRIORITY;
    cfg.lvgl_port_cfg.task_affinity = CONFIG_LVGL_PORT_TASK_AFFINITY;
    cfg.lvgl_port_cfg.task_stack = CONFIG_LVGL_PORT_TASK_STACK_SIZE;
    cfg.lvgl_port_cfg.task_max_sleep_ms = CONFIG_LVGL_PORT_TASK_MAX_SLEEP_MS;
    cfg.lvgl_port_cfg.timer_period_ms = CONFIG_LVGL_PORT_TIMER_PERIOD_MS;
    return bsp_lvgl_init_with_cfg(&cfg);
}

static void log_memory(const char *when)
{
    ESP_LOGI(TAG, "Memory %s: internal %u free (DMA block %u), PSRAM %u free", when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static esp_afe_sr_iface_t *afe_handle = NULL;
static esp_afe_sr_data_t *afe_data = NULL;
static volatile int task_flag = 0;

void feed_Task(void *arg)
{
    esp_afe_sr_data_t *afe_data = arg;
    int audio_chunksize = afe_handle->get_feed_chunksize(afe_data);
    int feed_channel = bsp_get_feed_channel();
    // assert(nch<feed_channel);
    int16_t *i2s_buff = malloc(audio_chunksize * sizeof(int16_t) * feed_channel);
    assert(i2s_buff);

    while (task_flag)
    {
        bsp_get_feed_data(false, i2s_buff, audio_chunksize * sizeof(int16_t) * feed_channel);
        afe_handle->feed(afe_data, i2s_buff);
    }
    if (i2s_buff)
    {
        free(i2s_buff);
        i2s_buff = NULL;
    }
    vTaskDelete(NULL);
}

void detect_Task(void *arg)
{
    esp_afe_sr_data_t *afe_data = arg;
    int afe_chunksize = afe_handle->get_fetch_chunksize(afe_data);
    int16_t *buff = malloc(afe_chunksize * sizeof(int16_t));
    assert(buff);
    printf("------------detect start------------\n");
    while (task_flag)
    {
        afe_fetch_result_t *res = afe_handle->fetch(afe_data);
        if (!res || res->ret_value == ESP_FAIL)
        {
            printf("fetch error!\n");
            break;
        }

        if (res->wakeup_state == WAKENET_DETECTED)
        {
            printf("wakeword detected\n");
            printf("model index:%d, word index:%d\n", res->wakenet_model_index, res->wake_word_index);
            printf("-----------LISTENING-----------\n");
        }
    }
    if (buff)
    {
        free(buff);
        buff = NULL;
    }
    vTaskDelete(NULL);
}

static void __attribute__((unused)) wakeup_init(void)
{
    ESP_ERROR_CHECK(bsp_codec_init());
    srmodel_list_t *models = esp_srmodel_init("model");
    char *wn_name = NULL;
    char *wn_name_2 = NULL;
    if (models != NULL)
    {
        for (int i = 0; i < models->num; i++)
        {
            if (strstr(models->model_name[i], ESP_WN_PREFIX) != NULL)
            {
                if (wn_name == NULL)
                {
                    wn_name = models->model_name[i];
                    printf("The first wakenet model: %s\n", wn_name);
                }
                else if (wn_name_2 == NULL)
                {
                    wn_name_2 = models->model_name[i];
                    printf("The second wakenet model: %s\n", wn_name_2);
                }
            }
        }
    }
    else
    {
        printf("Please enable wakenet model and select wake word by menuconfig!\n");
        return;
    }

    afe_handle = (esp_afe_sr_iface_t *)&ESP_AFE_SR_HANDLE;
    afe_config_t afe_config = AFE_CONFIG_DEFAULT();
    afe_config.aec_init = false;
    afe_config.pcm_config.total_ch_num = 1;
    afe_config.pcm_config.mic_num = 1;
    afe_config.pcm_config.ref_num = 0;

    afe_config.memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    afe_config.wakenet_init = true;
    afe_config.wakenet_model_name = wn_name;
    afe_config.wakenet_model_name_2 = wn_name_2;
    afe_config.voice_communication_init = false;
    afe_data = afe_handle->create_from_config(&afe_config);

    task_flag = 1;
    xTaskCreatePinnedToCore(&feed_Task, "feed", 8 * 1024, (void *)afe_data, 5, NULL, 0);
    xTaskCreatePinnedToCore(&detect_Task, "detect", 4 * 1024, (void *)afe_data, 5, NULL, 1);
}

void app_main(void)
{
    // The SD card shares an SPI bus with the Himax AI chip (the camera).
    // Creating the Himax client first sets up both chip selects, so the Himax
    // stays off the bus while the SD card is mounted. The SD card also has to
    // be mounted before the display starts, as in the factory firmware.
    bsp_io_expander_init();
    bsp_sscma_client_init();

    sdcard_ok = bsp_sdcard_is_inserted() && bsp_sdcard_init_default() == ESP_OK;
    if (sdcard_ok) {
        struct stat st;
        if (stat(PHOTOS_DIR, &st) != 0 && mkdir(PHOTOS_DIR, 0775) != 0) {
            ESP_LOGE(TAG, "Could not create %s, the SD card may not be writable", PHOTOS_DIR);
        }
    } else {
        ESP_LOGW(TAG, "No SD card, recordings and photos will not be saved");
    }

    lv_disp_t *disp = display_init();
    assert(disp != NULL);
    touch_init();
    settings_load();  // needs the SD card and the display

    ESP_ERROR_CHECK(bsp_codec_init());  // shared by the recorder and sounds apps
    recorder_init();
    sounds_init();
    voice_init();
    radio_init();

    alarm_init();  // before messages, so a ringing alarm gets the knob first
    countdown_init();
    messages_init();
    camera_init();  // only once the messages are loaded, see start_chip()

    static const app_t *const apps[] = { &app_messages, &app_recorder, &app_camera, &app_photos, &app_sounds, &app_radio, &app_clock,
                                          &app_draw, &app_games, &app_settings };
    app_manager_start(apps, sizeof(apps) / sizeof(apps[0]));

    net_start();  // Wi-Fi and the API, if 'make wifi' has been run
    log_memory("after startup");
    if (SELF_TEST == 1) {
        self_test();
    } else if (SELF_TEST == 2) {
        voice_test();
    } else if (SELF_TEST == 3) {
        radio_test();
    } else if (SELF_TEST == 6) {
        scroll_test();
    } else if (SELF_TEST == 5) {
        clock_test();
    } else if (SELF_TEST == 9) {
        games_test();
    } else if (SELF_TEST == 8) {
        screens_test();
    } else if (SELF_TEST == 7) {
        draw_test();
    } else if (SELF_TEST == 4) {
        saved_messages_test();
    }

    (void)wakeup_init;  // see the note at the top of this file
}
