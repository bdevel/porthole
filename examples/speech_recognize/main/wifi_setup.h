#pragma once

#include <stdbool.h>
#include "esp_http_server.h"

// The page a phone uses to give the Watcher a Wi-Fi password, while the setup
// hotspot is on. Every name looked up on the hotspot points at the Watcher,
// so phones open the page by themselves ("sign in to network").

// Adds the page to the Watcher's web server. Call once, from api_start().
void wifi_setup_register(httpd_handle_t server);
// Starts or stops answering name lookups on the hotspot (net.c does this).
void wifi_setup_dns(bool on);
