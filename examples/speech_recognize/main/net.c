// Wi-Fi. One task does everything: Wi-Fi events, requests from the screen and
// the phone page, and timers all become commands in its queue, so the steps
// of joining a network never step on each other.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/lock.h>
#include <sys/socket.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "alarm.h"
#include "api.h"
#include "wifi_setup.h"
#include "wifi_store.h"
#include "net.h"

static const char *TAG = "net";

#define KNOWN_MAX     (WIFI_STORE_MAX + 1)
#define RETRY_MAX_S   (300)     // the longest pause between tries, away from home
#define JOIN_TIMEOUT_US (25 * 1000000LL)
#define DONE_CLOSE_US (10 * 1000000LL)  // the hotspot stays a little, so the phone sees it worked
#define SETUP_IP      "192.168.4.1"
#define ROAM_US       (120 * 1000000LL)  // how often to look for a better network, when not on the first choice
#define ROAM_RSSI     (-78)              // good enough to move to

typedef enum {
    CMD_DISCONNECTED,  // from Wi-Fi events
    CMD_GOT_IP,
    CMD_SCAN_DONE,
    CMD_PHONE,
    CMD_RETRY,         // from the timer
    CMD_JOIN_TIMEOUT,
    CMD_SETUP_CLOSE,
    CMD_SCAN,          // asked for
    CMD_JOIN,
    CMD_FORGET,
    CMD_SAVE,
    CMD_SAVE_LAST,
    CMD_PREFER,
    CMD_ROAM,          // from the timer: is a better network here?
    CMD_SETUP_START,
    CMD_SETUP_STOP,
} cmd_type_t;

typedef struct {
    cmd_type_t type;
    int value;  // reason, channel or phone count
    char ssid[33];
    char password[65];
} cmd_t;

static QueueHandle_t cmds;
static esp_timer_handle_t retry_timer, join_timer, close_timer, roam_timer;

static volatile bool connected;
static char ip[16];

/* ---------- radio power, as before ---------- */

static _lock_t radio_lock;  // for the next three, and changing the radio to match
static bool started;
static bool shared;         // with Bluetooth
static int awake;           // how many things need it awake

static void update_radio(void)
{
    if (started) {
        esp_wifi_set_ps(awake > 0 && !shared ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM);
    }
}

void net_wake(void)
{
    _lock_acquire(&radio_lock);
    if (++awake == 1) {
        update_radio();
    }
    _lock_release(&radio_lock);
}

void net_rest(void)
{
    _lock_acquire(&radio_lock);
    if (--awake == 0) {
        update_radio();
    }
    _lock_release(&radio_lock);
}

void net_share_radio(bool on)
{
    _lock_acquire(&radio_lock);
    shared = on;
    update_radio();
    _lock_release(&radio_lock);
}

/* ---------- what others can read, under a lock ---------- */

static _lock_t state_lock;
static char current_ssid[33];      // on, or trying
static net_ap_t *found;            // NET_SCAN_MAX of them, in PSRAM
static int found_count;
static volatile bool scanning;
static net_join_state_t join_state;
static char join_message[120];
static volatile bool setup_on, page_seen;
static volatile int phones;
static char hotspot_name[33], hotspot_pass[16], setup_chosen[33];
static int known_total;

bool net_configured(void)
{
    return known_total > 0;
}

bool net_connected(void)
{
    return connected;
}

const char *net_ip(void)
{
    return connected ? ip : "";
}

const char *net_hostname(void)
{
    return CONFIG_WATCHER_HOSTNAME;
}

void net_ssid(char *buf, size_t n)
{
    _lock_acquire(&state_lock);
    strlcpy(buf, current_ssid, n);
    _lock_release(&state_lock);
}

bool net_scanning(void)
{
    return scanning;
}

int net_scan_results(net_ap_t *out, int max)
{
    _lock_acquire(&state_lock);
    int n = found_count < max ? found_count : max;
    if (n > 0) {
        memcpy(out, found, n * sizeof(net_ap_t));
    }
    _lock_release(&state_lock);
    return n;
}

net_join_state_t net_join_state(char *message, size_t n)
{
    _lock_acquire(&state_lock);
    net_join_state_t s = join_state;
    if (message) {
        strlcpy(message, join_message, n);
    }
    _lock_release(&state_lock);
    return s;
}

bool net_setup_active(void)
{
    return setup_on;
}

void net_setup_info(char *hotspot, size_t hn, char *password, size_t pn, char *chosen, size_t cn)
{
    _lock_acquire(&state_lock);
    strlcpy(hotspot, hotspot_name, hn);
    strlcpy(password, hotspot_pass, pn);
    strlcpy(chosen, setup_chosen, cn);
    _lock_release(&state_lock);
}

int net_setup_phones(void)
{
    return phones;
}

void net_setup_page_seen(void)
{
    page_seen = true;
}

bool net_setup_page_was_seen(void)
{
    return page_seen;
}

static void set_join(net_join_state_t s, const char *message)
{
    _lock_acquire(&state_lock);
    join_state = s;
    strlcpy(join_message, message, sizeof(join_message));
    _lock_release(&state_lock);
}

static void set_current(const char *ssid)
{
    _lock_acquire(&state_lock);
    strlcpy(current_ssid, ssid, sizeof(current_ssid));
    _lock_release(&state_lock);
}

/* ---------- commands ---------- */

static void post(cmd_type_t type, int value, const char *ssid, const char *password)
{
    if (cmds == NULL) {
        return;
    }
    cmd_t c = { .type = type, .value = value };
    if (ssid) {
        strlcpy(c.ssid, ssid, sizeof(c.ssid));
    }
    if (password) {
        strlcpy(c.password, password, sizeof(c.password));
    }
    xQueueSend(cmds, &c, pdMS_TO_TICKS(100));
    memset(&c, 0, sizeof(c));  // no password left on the stack
}

void net_scan(void)
{
    scanning = true;
    post(CMD_SCAN, 0, NULL, NULL);
}

void net_join(const char *ssid, const char *password)
{
    set_join(JOIN_TRYING, "Joining");
    post(CMD_JOIN, 0, ssid, password);
}

static volatile bool have_last_failed;

void net_save(const char *ssid, const char *password)
{
    set_join(JOIN_TRYING, "Saving");
    post(CMD_SAVE, 0, ssid, password);
}

void net_save_last(void)
{
    post(CMD_SAVE_LAST, 0, NULL, NULL);
}

bool net_can_save_last(void)
{
    return have_last_failed;
}

void net_prefer(const char *ssid)
{
    post(CMD_PREFER, 0, ssid, NULL);
}

void net_forget(const char *ssid)
{
    post(CMD_FORGET, 0, ssid, NULL);
}

void net_setup_start(const char *ssid, int channel)
{
    post(CMD_SETUP_START, channel, ssid, NULL);
}

void net_setup_stop(void)
{
    post(CMD_SETUP_STOP, 0, NULL, NULL);
}

static void timer_cb(void *arg)
{
    post((cmd_type_t)(intptr_t)arg, 0, NULL, NULL);
}

/* ---------- the networks it knows ---------- */

static wifi_net_t *known;           // KNOWN_MAX of them, in PSRAM
static int known_count;

static void load_known(void)
{
    known_count = wifi_store_load(known);
    if (CONFIG_WATCHER_WIFI_SSID[0]) {
        bool already = false;
        for (int i = 0; i < known_count; i++) {
            already |= strcmp(known[i].ssid, CONFIG_WATCHER_WIFI_SSID) == 0;
        }
        if (!already) {
            strlcpy(known[known_count].ssid, CONFIG_WATCHER_WIFI_SSID, sizeof(known[0].ssid));
            strlcpy(known[known_count].password, CONFIG_WATCHER_WIFI_PASSWORD, sizeof(known[0].password));
            known_count++;
        }
    }
    known_total = known_count;
}

// Where it is in the order of choice, 0 first, or -1 if not known.
static int rank_of(const char *ssid)
{
    for (int i = 0; i < known_count; i++) {
        if (strcmp(known[i].ssid, ssid) == 0) {
            return i;
        }
    }
    return -1;
}

static const wifi_net_t *find_known(const char *ssid)
{
    for (int i = 0; i < known_count; i++) {
        if (strcmp(known[i].ssid, ssid) == 0) {
            return &known[i];
        }
    }
    return NULL;
}

/* ---------- joining ---------- */

typedef enum { MODE_AUTO, MODE_TRYING } mode_t_;

static mode_t_ mode = MODE_AUTO;
static wifi_net_t target;      // the network being tried or used
static int failures;           // in a row, on the current network
static bool leaving;           // we asked to disconnect, so the next disconnect is expected
static bool attempting;        // esp_wifi_connect() was called and has not finished

static void try_connect(void)
{
    attempting = true;
    esp_wifi_connect();
}

// Stops joining or leaves the network. Its disconnect event is then ignored.
static void leave(void)
{
    if (attempting || connected) {
        leaving = true;
        esp_wifi_disconnect();
    }
    attempting = false;
}
static bool want_scan_after;   // a scan was asked for while connecting
static wifi_net_t last_failed; // what net_join() could not join, to save if asked

static void forget_last_failed(void)
{
    memset(&last_failed, 0, sizeof(last_failed));
    have_last_failed = false;
}

static void choose_and_connect(bool after_scan);

static void save_for_later(const char *ssid, const char *password)
{
    bool ok = wifi_store_remember(ssid, password);
    load_known();
    forget_last_failed();
    failures = 0;  // try it soon, in case it is about to appear
    char m[120];
    if (ok) {
        snprintf(m, sizeof(m), "Saved %s. The Watcher will join it when it is in range.", ssid);
    } else {
        snprintf(m, sizeof(m), "%s could not be saved.", ssid);
    }
    set_join(ok ? JOIN_SAVED : JOIN_FAILED, m);
    if (setup_on) {
        esp_timer_start_once(close_timer, DONE_CLOSE_US);
    } else if (!connected) {
        choose_and_connect(false);
    }
}

static void stop_timer(esp_timer_handle_t t)
{
    esp_timer_stop(t);
}

static void connect_to(const wifi_net_t *n)
{
    target = *n;
    set_current(n->ssid);
    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, n->ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, n->password, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = n->password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    leave();
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    memset(&cfg, 0, sizeof(cfg));
    ESP_LOGI(TAG, "Joining Wi-Fi network \"%s\"", n->ssid);
    try_connect();
}

static void schedule_retry(void)
{
    // Quick at first, as a router often turns the first try away, then slower
    // and slower, to save the battery when there is no network to find.
    static const int pauses[] = { 0, 0, 1, 2, 5, 10, 20, 40, 80, 160, RETRY_MAX_S };
    int last = sizeof(pauses) / sizeof(pauses[0]) - 1;
    int s = pauses[failures < last ? failures : last];
    if (s == 0) {
        post(CMD_RETRY, 0, NULL, NULL);  // straight away, as the driver itself would
        return;
    }
    stop_timer(retry_timer);
    esp_timer_start_once(retry_timer, (uint64_t)s * 1000000);
    ESP_LOGI(TAG, "Trying again in %d s", s);
}

static void start_scan(void)
{
    if (!connected) {
        stop_timer(retry_timer);
        leave();  // a scan cannot run while it is connecting
    }
    scanning = true;
    wifi_scan_config_t sc = { .show_hidden = false };
    if (esp_wifi_scan_start(&sc, false) != ESP_OK) {
        ESP_LOGW(TAG, "Could not start a scan");
        scanning = false;
    }
}

// Picks the strongest known network in the last scan, or the first known one.
// The first choice among the known networks the last scan found, skipping one
// that keeps failing unless it is the only one. NULL if none is in range.
static char failing[33];

static const wifi_net_t *best_in_range(int better_than)
{
    const wifi_net_t *best = NULL, *fallback = NULL;
    int best_rank = better_than < 0 ? KNOWN_MAX : better_than;
    _lock_acquire(&state_lock);
    for (int i = 0; i < found_count; i++) {
        int r = rank_of(found[i].ssid);
        if (r < 0 || r >= best_rank || (better_than >= 0 && found[i].rssi < ROAM_RSSI)) {
            continue;
        }
        if (strcmp(found[i].ssid, failing) == 0) {
            fallback = &known[r];
            continue;
        }
        best = &known[r];
        best_rank = r;
    }
    _lock_release(&state_lock);
    return best ? best : (better_than < 0 ? fallback : NULL);
}

static void choose_and_connect(bool after_scan)
{
    if (setup_on || mode != MODE_AUTO || connected || known_count == 0) {
        return;
    }
    if (known_count == 1) {
        connect_to(&known[0]);
        return;
    }
    if (!after_scan) {
        start_scan();
        return;
    }
    const wifi_net_t *best = best_in_range(-1);
    if (best) {
        connect_to(best);
    } else {
        ESP_LOGI(TAG, "None of the networks it knows is in range");
        failures++;
        schedule_retry();
    }
}

static void scan_done(void)
{
    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    n = n > 40 ? 40 : n;
    wifi_ap_record_t *recs = heap_caps_calloc(n ? n : 1, sizeof(*recs), MALLOC_CAP_SPIRAM);
    if (recs == NULL) {
        esp_wifi_clear_ap_list();
        scanning = false;
        return;
    }
    esp_wifi_scan_get_ap_records(&n, recs);
    net_ap_t list[NET_SCAN_MAX];
    int count = 0;
    for (int i = 0; i < n; i++) {  // they come strongest first; keep one of each name
        const char *ssid = (const char *)recs[i].ssid;
        bool seen = ssid[0] == '\0';
        for (int j = 0; j < count && !seen; j++) {
            seen = strcmp(list[j].ssid, ssid) == 0;
        }
        if (seen || count == NET_SCAN_MAX) {
            continue;
        }
        net_ap_t *a = &list[count++];
        strlcpy(a->ssid, ssid, sizeof(a->ssid));
        a->rssi = recs[i].rssi;
        a->channel = recs[i].primary;
        a->locked = recs[i].authmode != WIFI_AUTH_OPEN;
        a->known = find_known(ssid) != NULL;
        a->rank = rank_of(ssid);
    }
    heap_caps_free(recs);
    _lock_acquire(&state_lock);
    memcpy(found, list, count * sizeof(net_ap_t));
    found_count = count;
    _lock_release(&state_lock);
    scanning = false;
    ESP_LOGI(TAG, "Found %d networks", count);
}

static const char *why(int reason)
{
    switch (reason) {
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_MIC_FAILURE:
        return "The password did not work.";
    case WIFI_REASON_NO_AP_FOUND:
        return "The network could not be found.";
    default:
        return "The network did not let the Watcher join.";
    }
}

static void handle(cmd_t *c)
{
    switch (c->type) {
    case CMD_GOT_IP:
        attempting = false;
        failures = 0;
        failing[0] = '\0';
        stop_timer(retry_timer);
        if (mode == MODE_AUTO && target.ssid[0] && !wifi_store_has(target.ssid)) {
            // The network from `make wifi`: give it a place in the order, first if it was here first.
            wifi_store_remember(target.ssid, target.password);
            load_known();
        }
        if (mode == MODE_TRYING) {
            mode = MODE_AUTO;
            stop_timer(join_timer);
            wifi_store_remember(target.ssid, target.password);
            load_known();
            char m[120];
            snprintf(m, sizeof(m), "Connected to %s.", target.ssid);
            set_join(JOIN_DONE, m);
            if (setup_on) {
                esp_timer_start_once(close_timer, DONE_CLOSE_US);
            }
        }
        stop_timer(roam_timer);
        if (rank_of(target.ssid) != 0 && known_count > 1) {
            esp_timer_start_periodic(roam_timer, ROAM_US);
        }
        break;

    case CMD_DISCONNECTED:
        attempting = false;
        stop_timer(roam_timer);
        if (leaving) {
            leaving = false;
            break;
        }
        if (scanning) {
            break;  // the scan said goodbye; it reconnects when it is done
        }
        failures++;
        if (mode == MODE_TRYING) {
            if (failures >= 2 || c->value == WIFI_REASON_NO_AP_FOUND) {
                stop_timer(join_timer);
                mode = MODE_AUTO;
                last_failed = target;
                have_last_failed = true;
                set_join(JOIN_FAILED, why(c->value));
                failures = 0;
                if (!setup_on) {
                    choose_and_connect(false);
                }
            } else {
                try_connect();
            }
        } else if (!setup_on && known_count) {
            if (failures >= 3 && known_count > 1) {
                strlcpy(failing, target.ssid, sizeof(failing));  // try the others first
                start_scan();  // perhaps another known network is here instead
            } else {
                schedule_retry();
            }
        }
        break;

    case CMD_RETRY:
        if (!connected && !setup_on && mode == MODE_AUTO && !scanning) {
            if (known_count > 1 && failures >= 3) {
                start_scan();
            } else if (target.ssid[0] && find_known(target.ssid)) {
                try_connect();
            } else {
                choose_and_connect(false);
            }
        }
        break;

    case CMD_SCAN:
        if (mode == MODE_TRYING) {
            want_scan_after = true;
            scanning = false;
        } else {
            start_scan();
        }
        break;

    case CMD_SCAN_DONE:
        scan_done();
        if (!connected && mode == MODE_AUTO && !setup_on) {
            choose_and_connect(true);
        } else if (connected && mode == MODE_AUTO && !setup_on && awake == 0) {
            const wifi_net_t *better = best_in_range(rank_of(target.ssid));
            if (better) {
                ESP_LOGI(TAG, "Moving to \"%s\", which comes first", better->ssid);
                stop_timer(roam_timer);
                connect_to(better);
            }
        }
        break;

    case CMD_ROAM:
        // Only when nothing is using the network, as moving would cut it off.
        if (connected && mode == MODE_AUTO && !setup_on && awake == 0 && !scanning) {
            start_scan();
        }
        break;

    case CMD_PREFER:
        if (!wifi_store_has(c->ssid)) {
            const wifi_net_t *k = find_known(c->ssid);  // the one from `make wifi`
            if (k) {
                wifi_net_t n = *k;
                wifi_store_remember(n.ssid, n.password);
                memset(&n, 0, sizeof(n));
            }
        }
        wifi_store_prefer(c->ssid);
        load_known();
        if (connected && strcmp(c->ssid, target.ssid) != 0) {
            start_scan();  // moves there if it is in range
        } else if (connected) {
            stop_timer(roam_timer);
        }
        break;

    case CMD_JOIN: {
        stop_timer(retry_timer);
        forget_last_failed();
        const wifi_net_t *k = find_known(c->ssid);
        wifi_net_t n = { 0 };
        strlcpy(n.ssid, c->ssid, sizeof(n.ssid));
        strlcpy(n.password, c->password[0] || k == NULL ? c->password : k->password, sizeof(n.password));
        mode = MODE_TRYING;
        failures = 0;
        set_join(JOIN_TRYING, "Joining");
        esp_timer_start_once(join_timer, JOIN_TIMEOUT_US);
        connect_to(&n);
        memset(&n, 0, sizeof(n));
        break;
    }

    case CMD_JOIN_TIMEOUT:
        if (mode == MODE_TRYING) {
            mode = MODE_AUTO;
            leave();
            last_failed = target;
            have_last_failed = true;
            set_join(JOIN_FAILED, "Joining took too long. Check the password and try again.");
            if (!setup_on) {
                choose_and_connect(false);
            }
        }
        break;

    case CMD_SAVE:
        save_for_later(c->ssid, c->password);
        break;

    case CMD_SAVE_LAST:
        if (have_last_failed) {
            wifi_net_t n = last_failed;
            save_for_later(n.ssid, n.password);
            memset(&n, 0, sizeof(n));
        }
        break;

    case CMD_FORGET:
        wifi_store_forget(c->ssid);
        load_known();
        if (strcmp(c->ssid, target.ssid) == 0 && find_known(c->ssid) == NULL) {
            leave();
            target.ssid[0] = '\0';
            set_current("");
            choose_and_connect(false);
        }
        break;

    case CMD_SETUP_START: {
        if (setup_on) {
            break;
        }
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
        _lock_acquire(&state_lock);
        snprintf(hotspot_name, sizeof(hotspot_name), "Porthole-%02X%02X", mac[4], mac[5]);
        snprintf(hotspot_pass, sizeof(hotspot_pass), "%08lu", (unsigned long)(esp_random() % 100000000));
        strlcpy(setup_chosen, c->ssid, sizeof(setup_chosen));
        _lock_release(&state_lock);
        page_seen = false;
        phones = 0;
        set_join(JOIN_NONE, "");
        stop_timer(retry_timer);
        if (!connected) {
            leave();  // or its tries would move the hotspot between channels
        }
        wifi_config_t ap = { 0 };
        strlcpy((char *)ap.ap.ssid, hotspot_name, sizeof(ap.ap.ssid));
        ap.ap.ssid_len = strlen(hotspot_name);
        strlcpy((char *)ap.ap.password, hotspot_pass, sizeof(ap.ap.password));
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap.ap.channel = c->value > 0 && c->value <= 13 ? c->value : 6;
        ap.ap.max_connection = 2;
        ap.ap.pmf_cfg.required = false;
        static esp_netif_t *ap_netif;
        if (ap_netif == NULL) {
            ap_netif = esp_netif_create_default_wifi_ap();  // 192.168.4.1, made the first time it is needed
        }
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        esp_wifi_set_config(WIFI_IF_AP, &ap);
        setup_on = true;
        wifi_setup_dns(true);
        ESP_LOGI(TAG, "Setup hotspot \"%s\" is on, channel %d", hotspot_name, ap.ap.channel);
        break;
    }

    case CMD_SETUP_CLOSE:
    case CMD_SETUP_STOP:
        if (!setup_on) {
            break;
        }
        stop_timer(close_timer);
        forget_last_failed();
        wifi_setup_dns(false);
        setup_on = false;
        esp_wifi_set_mode(WIFI_MODE_STA);
        ESP_LOGI(TAG, "Setup hotspot is off");
        if (mode == MODE_TRYING) {
            stop_timer(join_timer);
            mode = MODE_AUTO;
            leave();
            set_join(JOIN_NONE, "");
        }
        if (!connected) {
            failures = 0;
            choose_and_connect(false);
        }
        break;

    case CMD_PHONE:
        phones = c->value;
        break;
    }
    if (want_scan_after && mode == MODE_AUTO) {
        want_scan_after = false;
        start_scan();
    }
}

static void net_task(void *arg)
{
    cmd_t c;
    while (1) {
        if (xQueueReceive(cmds, &c, portMAX_DELAY) == pdTRUE) {
            handle(&c);
            memset(&c, 0, sizeof(c));
        }
    }
}

/* ---------- events ---------- */

static void on_time_synced(struct timeval *tv)
{
    alarm_time_synced();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = data;
        if (connected) {
            ESP_LOGW(TAG, "Wi-Fi lost (reason %d)", e->reason);
        } else {
            ESP_LOGI(TAG, "Could not join (reason %d)", e->reason);
        }
        connected = false;
        post(CMD_DISCONNECTED, e->reason, NULL, NULL);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        post(CMD_SCAN_DONE, 0, NULL, NULL);
    } else if (base == WIFI_EVENT && (id == WIFI_EVENT_AP_STACONNECTED || id == WIFI_EVENT_AP_STADISCONNECTED)) {
        wifi_sta_list_t list;
        int n = esp_wifi_ap_get_sta_list(&list) == ESP_OK ? list.num : 0;
        ESP_LOGI(TAG, "%d phone%s on the setup hotspot", n, n == 1 ? "" : "s");
        post(CMD_PHONE, n, NULL, NULL);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
        connected = true;
        ESP_LOGI(TAG, "Connected as http://%s.local (%s)", CONFIG_WATCHER_HOSTNAME, ip);
        post(CMD_GOT_IP, 0, NULL, NULL);
    }
}

void net_start(void)
{
    // No nvs_flash_init() on purpose: the flash right after the partition
    // table holds the Watcher's factory data, and Wi-Fi is configured not to
    // need NVS (CONFIG_ESP_WIFI_NVS_ENABLED=n, no stored PHY calibration).
    // Networks set up from a phone live in the "porthole" partition instead.
    found = heap_caps_calloc(NET_SCAN_MAX, sizeof(net_ap_t), MALLOC_CAP_SPIRAM);
    known = heap_caps_calloc(KNOWN_MAX, sizeof(wifi_net_t), MALLOC_CAP_SPIRAM);
    assert(found && known);
    load_known();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(netif, CONFIG_WATCHER_HOSTNAME);

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));  // passwords are kept by wifi_store, not by Wi-Fi itself

    cmds = xQueueCreateWithCaps(8, sizeof(cmd_t), MALLOC_CAP_SPIRAM);
    const esp_timer_create_args_t retry = { .callback = timer_cb, .arg = (void *)CMD_RETRY, .name = "wifi_retry" };
    const esp_timer_create_args_t join = { .callback = timer_cb, .arg = (void *)CMD_JOIN_TIMEOUT, .name = "wifi_join" };
    const esp_timer_create_args_t close = { .callback = timer_cb, .arg = (void *)CMD_SETUP_CLOSE, .name = "wifi_close" };
    esp_timer_create(&retry, &retry_timer);
    esp_timer_create(&join, &join_timer);
    esp_timer_create(&close, &close_timer);
    const esp_timer_create_args_t roam = { .callback = timer_cb, .arg = (void *)CMD_ROAM, .name = "wifi_roam" };
    esp_timer_create(&roam, &roam_timer);
    xTaskCreateWithCaps(net_task, "net", 6144, NULL, 5, NULL, MALLOC_CAP_SPIRAM);

    ESP_ERROR_CHECK(esp_wifi_start());
    // Sleeping made sending a few seconds of voice take five seconds, so voice,
    // the radio and big uploads call net_wake().
    _lock_acquire(&radio_lock);
    started = true;
    update_radio();
    _lock_release(&radio_lock);
    if (known_count == 0) {
        ESP_LOGW(TAG, "No Wi-Fi network yet. Set one up in Settings, Wi-Fi.");
    } else {
        post(CMD_RETRY, 0, NULL, NULL);  // the first try
    }

    // Real time from the network, so messages keep their age across restarts.
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.sync_cb = on_time_synced;
    esp_netif_sntp_init(&sntp);

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(CONFIG_WATCHER_HOSTNAME);
        mdns_instance_name_set("Porthole");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    } else {
        ESP_LOGW(TAG, "mDNS did not start, use the IP address instead of %s.local", CONFIG_WATCHER_HOSTNAME);
    }

    api_start();
}
