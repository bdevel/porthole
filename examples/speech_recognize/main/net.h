#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Joins the strongest Wi-Fi network it knows (those set up from a phone, and
// the one from `make wifi`), keeps reconnecting with longer and longer pauses
// when it cannot, and announces itself as <hostname>.local. New networks are
// set up with a phone: the Watcher opens a hotspot, and a page on the phone
// takes the password (see app_wifi.c).
void net_start(void);

bool net_configured(void);  // it knows at least one network
bool net_connected(void);

// The current IP address as text, or "" when not connected.
const char *net_ip(void);
const char *net_hostname(void);
// The network it is on, or trying to join. Copy it, it changes.
void net_ssid(char *buf, size_t n);

// To save power, the Wi-Fi radio sleeps between the router's beacons. The
// Watcher stays connected and things still arrive, only a little later. Sending
// or receiving much is slow like that, so call net_wake() before it and
// net_rest() after it. Several things can keep it awake at once.
void net_wake(void);
void net_rest(void);

// While Bluetooth shares the radio, Wi-Fi has to sleep, even after net_wake().
void net_share_radio(bool on);

/* ---------- Finding and setting up networks ---------- */

#define NET_SCAN_MAX (24)

typedef struct {
    char ssid[33];
    int8_t rssi;
    uint8_t channel;
    bool locked;  // needs a password
    bool known;   // saved, or from `make wifi`
    int8_t rank;  // 0 for the first choice, and so on, or -1 if not known
} net_ap_t;

void net_scan(void);  // looks for networks, in the background
bool net_scanning(void);
// The networks found by the last scan, strongest first.
int net_scan_results(net_ap_t *out, int max);

// Tries a network. Without a password it must be open. If it works, it is
// saved and used from then on.
void net_join(const char *ssid, const char *password);
// Saves a network without trying it, such as a phone's hotspot, which is off
// while the phone is on the Watcher's. It is joined when it is in range.
void net_save(const char *ssid, const char *password);
// The same, for the network net_join() just failed to join.
void net_save_last(void);
bool net_can_save_last(void);
void net_forget(const char *ssid);  // a saved network
// Makes a saved network the first choice. The Watcher moves to it when it is
// in range. On any other, it looks for a better one every two minutes.
void net_prefer(const char *ssid);

typedef enum {
    JOIN_NONE,
    JOIN_TRYING,
    JOIN_DONE,
    JOIN_FAILED,
    JOIN_SAVED,   // saved for later, without joining
} net_join_state_t;
// How the last net_join() went, with a sentence about it.
net_join_state_t net_join_state(char *message, size_t n);

// The hotspot a phone joins to set up a network. channel is the chosen
// network's, or 0 if not known.
void net_setup_start(const char *ssid, int channel);
void net_setup_stop(void);
bool net_setup_active(void);
// Its name and password, and the network chosen on the Watcher.
void net_setup_info(char *hotspot, size_t hn, char *password, size_t pn, char *chosen, size_t cn);
int net_setup_phones(void);  // how many are joined to the hotspot
void net_setup_page_seen(void);
bool net_setup_page_was_seen(void);
