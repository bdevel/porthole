#include <stdio.h>
#include <string.h>
#include <sys/lock.h>
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "mdns.h"
#include "net.h"
#include "alarm.h"
#include "api.h"

static const char *TAG = "net";

static volatile bool connected;
static char ip[16];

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

bool net_configured(void)
{
    return CONFIG_WATCHER_WIFI_SSID[0] != '\0';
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

static void on_time_synced(struct timeval *tv)
{
    alarm_time_synced();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (connected) {
            ESP_LOGW(TAG, "Wi-Fi lost, reconnecting");
        }
        connected = false;
        esp_wifi_connect();  // the driver paces retries itself
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
        connected = true;
        ESP_LOGI(TAG, "Connected as http://%s.local (%s)", CONFIG_WATCHER_HOSTNAME, ip);
    }
}

void net_start(void)
{
    if (!net_configured()) {
        ESP_LOGW(TAG, "No Wi-Fi configured. Run 'make wifi' to set it up.");
        return;
    }

    // No nvs_flash_init() on purpose: the flash right after the partition
    // table holds the Watcher's factory data, and Wi-Fi is configured not to
    // need NVS (CONFIG_ESP_WIFI_NVS_ENABLED=n, no stored PHY calibration).

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(netif, CONFIG_WATCHER_HOSTNAME);

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, CONFIG_WATCHER_WIFI_SSID, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, CONFIG_WATCHER_WIFI_PASSWORD, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = CONFIG_WATCHER_WIFI_PASSWORD[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));  // credentials stay in the firmware, not NVS
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    // Sleeping made sending a few seconds of voice take five seconds, so voice,
    // the radio and big uploads call net_wake().
    _lock_acquire(&radio_lock);
    started = true;
    update_radio();
    _lock_release(&radio_lock);
    ESP_LOGI(TAG, "Joining Wi-Fi network \"%s\"", CONFIG_WATCHER_WIFI_SSID);

    // Real time from the network, so messages keep their age across restarts.
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.sync_cb = on_time_synced;
    esp_netif_sntp_init(&sntp);

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(CONFIG_WATCHER_HOSTNAME);
        mdns_instance_name_set("SenseCAP Watcher");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    } else {
        ESP_LOGW(TAG, "mDNS did not start, use the IP address instead of %s.local", CONFIG_WATCHER_HOSTNAME);
    }

    api_start();
}
