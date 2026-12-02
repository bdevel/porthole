#pragma once

#include <stdbool.h>
#include "bt_list.h"

// Listens for Bluetooth devices nearby while the Bluetooth app is open. It only
// listens and asks for names: it never connects to anything or advertises
// itself, and nothing it hears leaves the Watcher. Bluetooth is off at all
// other times, so its memory is free for the rest.

bool bt_scan_start(void);   // false if Bluetooth would not start
void bt_scan_stop(void);
bool bt_scan_running(void);

// Copies the list, for drawing, and follows addr (NULL for none) so that it is
// kept while the chart shows it.
void bt_scan_copy(bt_list_t *out, const uint8_t *follow);
