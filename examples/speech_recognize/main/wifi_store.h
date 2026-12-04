#pragma once

#include <stdbool.h>

// The Wi-Fi networks set up on the Watcher, in order of choice. They are
// kept in the "porthole" flash partition, never in the factory data. The
// network from `make wifi`, if any, is not stored here.

#define WIFI_STORE_MAX (5)

typedef struct {
    char ssid[33];
    char password[65];
} wifi_net_t;

// Fills nets and returns how many. Safe to call more than once.
int wifi_store_load(wifi_net_t nets[WIFI_STORE_MAX]);
// The order is the order of choice. A new network goes last, and one already
// saved keeps its place with the new password.
bool wifi_store_remember(const char *ssid, const char *password);
bool wifi_store_forget(const char *ssid);
bool wifi_store_prefer(const char *ssid);  // makes it the first choice
bool wifi_store_has(const char *ssid);
