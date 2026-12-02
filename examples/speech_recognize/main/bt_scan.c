#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_bt.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "bt_scan.h"
#include "net.h"

static const char *TAG = "bt_scan";

// Listening 30 ms in every 50 leaves the radio to Wi-Fi the rest of the time.
#define SCAN_ITVL   (80)   // in 0.625 ms steps
#define SCAN_WINDOW (48)
#define NEEDS       (48 * 1024)  // internal RAM free to start, as it uses about 32 KB of it

static bt_list_t *list;        // in PSRAM, and kept between scans
static SemaphoreHandle_t lock;
static bool running;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static int on_gap(struct ble_gap_event *e, void *arg)
{
    if (e->type == BLE_GAP_EVENT_DISC) {
        const struct ble_gap_disc_desc *d = &e->disc;
        xSemaphoreTake(lock, portMAX_DELAY);
        bt_list_heard(list, d->addr.val, d->addr.type, d->rssi, d->data, d->length_data, now_ms());
        xSemaphoreGive(lock);
    } else if (e->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        ESP_LOGW(TAG, "Scanning stopped (%d)", e->disc_complete.reason);
    }
    return 0;
}

static void on_sync(void)
{
    uint8_t own;
    if (ble_hs_id_infer_auto(0, &own) != 0) {
        own = BLE_OWN_ADDR_PUBLIC;
    }
    // Active, to ask for names, and every time a device is heard, for its strength.
    struct ble_gap_disc_params p = { .itvl = SCAN_ITVL, .window = SCAN_WINDOW, .passive = 0, .filter_duplicates = 0 };
    int rc = ble_gap_disc(own, BLE_HS_FOREVER, &p, on_gap, NULL);
    ESP_LOGI(TAG, "Scanning %s", rc == 0 ? "started" : "did not start");
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "Bluetooth reset (%d)", reason);
}

static void host_task(void *arg)
{
    nimble_port_run();  // until nimble_port_stop()
    nimble_port_freertos_deinit();
}

// Wi-Fi must keep sleeping for as long as Bluetooth's radio code runs, even if
// stopping it failed.
static void share_radio_if_on(void)
{
    net_share_radio(esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_IDLE);
}

bool bt_scan_start(void)
{
    if (running) {
        return true;
    }
    if (list == NULL) {
        list = heap_caps_calloc(1, sizeof(bt_list_t), MALLOC_CAP_SPIRAM);
        lock = xSemaphoreCreateMutex();
        if (list == NULL || lock == NULL) {
            return false;
        }
    }
    size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (before < NEEDS) {
        ESP_LOGW(TAG, "Not starting Bluetooth, with only %d bytes of internal RAM free", (int)before);
        return false;
    }
    net_share_radio(true);
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluetooth did not start: %s", esp_err_to_name(err));
        share_radio_if_on();
        return false;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    nimble_port_freertos_init(host_task);
    running = true;
    ESP_LOGI(TAG, "Bluetooth started, using %d bytes of internal RAM, %d left", (int)(before - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return true;
}

void bt_scan_stop(void)
{
    if (!running) {
        return;
    }
    running = false;
    ble_gap_disc_cancel();
    if (nimble_port_stop() == 0) {
        nimble_port_deinit();
    }
    share_radio_if_on();
    xSemaphoreTake(lock, portMAX_DELAY);
    bt_list_follow(list, NULL);
    xSemaphoreGive(lock);
    ESP_LOGI(TAG, "Bluetooth stopped, %d bytes of internal RAM free", (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

bool bt_scan_running(void)
{
    return running;
}

void bt_scan_copy(bt_list_t *out, const uint8_t *follow)
{
    if (list == NULL) {
        bt_list_clear(out);
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    bt_list_follow(list, follow);
    bt_list_tick(list, now_ms());
    memcpy(out, list, sizeof(*out));
    xSemaphoreGive(lock);
}
