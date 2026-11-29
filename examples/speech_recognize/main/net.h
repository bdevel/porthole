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
