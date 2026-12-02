#pragma once

#include <stdbool.h>

// Joins the Wi-Fi network from `make wifi`, keeps reconnecting, and announces
// itself as <hostname>.local. Does nothing if no network is configured.
void net_start(void);

bool net_configured(void);
bool net_connected(void);

// The current IP address as text, or "" when not connected.
const char *net_ip(void);
const char *net_hostname(void);

// To save power, the Wi-Fi radio sleeps between the router's beacons. The
// Watcher stays connected and things still arrive, only a little later. Sending
// or receiving much is slow like that, so call net_wake() before it and
// net_rest() after it. Several things can keep it awake at once.
void net_wake(void);
void net_rest(void);

// While Bluetooth shares the radio, Wi-Fi has to sleep, even after net_wake().
void net_share_radio(bool on);
