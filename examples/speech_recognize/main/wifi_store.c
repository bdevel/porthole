#include <stdlib.h>
#include <string.h>
#include <sys/lock.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_partition.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "wifi_store.h"

static const char *TAG = "wifi_store";

#define PARTITION "porthole"
#define FIRST_OK  (0x340000)  // anything before this is the app or the factory data

static _lock_t lock;
static bool ready;

typedef struct {
    int count;
    wifi_net_t nets[WIFI_STORE_MAX];
} stored_t;

static bool open_store(void)
{
    if (ready) {
        return true;
    }
    // Make sure the name points where it should, so nothing else gets erased.
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, PARTITION);
    if (p == NULL || p->address < FIRST_OK) {
        ESP_LOGE(TAG, "No safe \"%s\" partition, so Wi-Fi networks cannot be saved", PARTITION);
        return false;
    }
    esp_err_t err = nvs_flash_init_partition(PARTITION);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGI(TAG, "Setting up the \"%s\" partition at 0x%lx", PARTITION, (unsigned long)p->address);
        err = nvs_flash_erase_partition(PARTITION);
        if (err == ESP_OK) {
            err = nvs_flash_init_partition(PARTITION);
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not open the \"%s\" partition: %s", PARTITION, esp_err_to_name(err));
        return false;
    }
    ready = true;
    return true;
}

// Opened only while in use, as an open store keeps internal memory.
static void close_store(void)
{
    if (ready) {
        nvs_flash_deinit_partition(PARTITION);
        ready = false;
    }
}

static void load(stored_t *s)
{
    memset(s, 0, sizeof(*s));
    nvs_handle_t h;
    if (!open_store() || nvs_open_from_partition(PARTITION, "wifi", NVS_READONLY, &h) != ESP_OK) {
        return;  // nothing saved yet
    }
    size_t len = sizeof(*s);
    if (nvs_get_blob(h, "nets", s, &len) != ESP_OK || len != sizeof(*s) || s->count < 0 || s->count > WIFI_STORE_MAX) {
        memset(s, 0, sizeof(*s));
    }
    for (int i = 0; i < s->count; i++) {
        s->nets[i].ssid[sizeof(s->nets[i].ssid) - 1] = '\0';
        s->nets[i].password[sizeof(s->nets[i].password) - 1] = '\0';
    }
    nvs_close(h);
}

static bool save(const stored_t *s)
{
    nvs_handle_t h;
    if (!open_store() || nvs_open_from_partition(PARTITION, "wifi", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    bool ok = nvs_set_blob(h, "nets", s, sizeof(*s)) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

typedef enum { REMEMBER, FORGET, PREFER } change_t;

static bool change(const char *ssid, const char *password, change_t how)
{
    stored_t *s = calloc(1, sizeof(*s));
    if (s == NULL) {
        return false;
    }
    load(s);
    int at = -1;
    for (int i = 0; i < s->count; i++) {
        at = strcmp(s->nets[i].ssid, ssid) == 0 ? i : at;
    }
    if (how == REMEMBER && at >= 0) {
        strlcpy(s->nets[at].password, password, sizeof(s->nets[at].password));  // it keeps its place
    } else if (how == REMEMBER) {
        // New ones go last, so the network set up first (usually home) stays the first choice.
        int i = s->count < WIFI_STORE_MAX ? s->count++ : WIFI_STORE_MAX - 1;
        memset(&s->nets[i], 0, sizeof(wifi_net_t));
        strlcpy(s->nets[i].ssid, ssid, sizeof(s->nets[i].ssid));
        strlcpy(s->nets[i].password, password, sizeof(s->nets[i].password));
    } else if (at >= 0) {
        wifi_net_t n = s->nets[at];
        memmove(&s->nets[at], &s->nets[at + 1], (s->count - at - 1) * sizeof(wifi_net_t));
        s->count--;
        if (how == PREFER) {
            memmove(&s->nets[1], &s->nets[0], s->count * sizeof(wifi_net_t));
            s->nets[0] = n;
            s->count++;
        }
        memset(&n, 0, sizeof(n));
    }
    bool ok = save(s);
    memset(s, 0, sizeof(*s));
    free(s);
    close_store();
    return ok;
}

/* Flash cannot be written, or even read, from a task whose stack is in PSRAM:
   the cache that reaches PSRAM is off while flash is busy. The Wi-Fi task's
   stack is in PSRAM to save internal memory, so its jobs run on a short lived
   task with an internal stack. */

typedef enum { JOB_LOAD, JOB_CHANGE } job_kind_t;

typedef struct {
    job_kind_t kind;
    change_t how;
    const char *ssid, *password;
    wifi_net_t *out;
    int result;
    SemaphoreHandle_t done;
} job_t;

static void do_job(job_t *j)
{
    if (j->kind == JOB_LOAD) {
        stored_t *s = calloc(1, sizeof(*s));
        j->result = 0;
        if (s) {
            load(s);
            j->result = s->count;
            memcpy(j->out, s->nets, s->count * sizeof(wifi_net_t));
            memset(s, 0, sizeof(*s));
            free(s);
        }
        close_store();
    } else {
        j->result = change(j->ssid, j->password, j->how);
    }
}

static void job_task(void *arg)
{
    job_t *j = arg;
    do_job(j);
    xSemaphoreGive(j->done);
    vTaskDelete(NULL);
}

static int run(job_t *j)
{
    _lock_acquire(&lock);
    int here = 0;
    if (esp_ptr_internal(&here)) {
        do_job(j);
    } else {
        j->done = xSemaphoreCreateBinary();
        if (j->done && xTaskCreate(job_task, "wifi_store", 4096, j, 5, NULL) == pdPASS) {
            xSemaphoreTake(j->done, portMAX_DELAY);
        } else {
            ESP_LOGE(TAG, "No memory to reach the flash");
            j->result = 0;
        }
        if (j->done) {
            vSemaphoreDelete(j->done);
        }
    }
    _lock_release(&lock);
    return j->result;
}

int wifi_store_load(wifi_net_t nets[WIFI_STORE_MAX])
{
    job_t j = { .kind = JOB_LOAD, .out = nets };
    return run(&j);
}

bool wifi_store_remember(const char *ssid, const char *password)
{
    job_t j = { .kind = JOB_CHANGE, .how = REMEMBER, .ssid = ssid, .password = password ? password : "" };
    bool ok = run(&j);
    ESP_LOGI(TAG, "%s a network", ok ? "Saved" : "Could not save");
    return ok;
}

bool wifi_store_forget(const char *ssid)
{
    job_t j = { .kind = JOB_CHANGE, .how = FORGET, .ssid = ssid };
    return run(&j);
}

bool wifi_store_prefer(const char *ssid)
{
    job_t j = { .kind = JOB_CHANGE, .how = PREFER, .ssid = ssid };
    return run(&j);
}

bool wifi_store_has(const char *ssid)
{
    wifi_net_t *nets = calloc(WIFI_STORE_MAX, sizeof(wifi_net_t));
    bool found = false;
    int n = nets ? wifi_store_load(nets) : 0;
    for (int i = 0; i < n; i++) {
        found |= strcmp(nets[i].ssid, ssid) == 0;
    }
    if (nets) {
        memset(nets, 0, WIFI_STORE_MAX * sizeof(wifi_net_t));
        free(nets);
    }
    return found;
}
