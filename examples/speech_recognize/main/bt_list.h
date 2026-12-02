#pragma once

#include <stdbool.h>
#include <stdint.h>

// The Bluetooth devices heard nearby, for the Bluetooth app. Plain C with no
// ESP-IDF, so it can also be built and checked on a computer. bt_scan.c feeds it
// what the radio hears.
//
// Each device keeps how strong it was heard, second by second, for a while. A
// device that has not been heard for a minute is forgotten, unless it is being
// followed in the chart. Phones and many other devices change their address
// every few minutes, so one of them can show up again as a new device.

#define BT_MAX       (128)   // devices kept at once
#define BT_SECONDS   (90)    // how much history each one keeps
#define BT_NAME_LEN  (28)
#define BT_NONE      (-128)  // a second with nothing heard
#define BT_FORGET_MS (60000)

typedef struct {
    bool used;
    uint8_t addr[6], addr_type;
    char name[BT_NAME_LEN];  // what it calls itself, if it says
    char kind[BT_NAME_LEN];  // who made it or what it is, if that can be told
    int8_t rssi;             // the last time it was heard, in dBm
    float level;             // smoothed, for sorting
    uint32_t first_ms, last_ms;
    uint32_t heard;          // how many times
    uint32_t second;         // the second history[BT_SECONDS - 1] is for
    int8_t history[BT_SECONDS];  // the strongest each second, oldest first
} bt_device_t;

typedef struct {
    bt_device_t devices[BT_MAX];
    uint8_t follow[6];       // kept even when it is quiet
    bool following;
} bt_list_t;

typedef enum { BT_CLOSER, BT_FURTHER, BT_SAME, BT_UNSURE } bt_trend_t;

void bt_list_clear(bt_list_t *l);
// adv is the advertising data, or the answer to a scan request.
void bt_list_heard(bt_list_t *l, const uint8_t addr[6], uint8_t addr_type, int rssi, const uint8_t *adv, int len,
                   uint32_t now_ms);
// Forgets quiet devices and moves the history along. Call about once a second.
void bt_list_tick(bt_list_t *l, uint32_t now_ms);
void bt_list_follow(bt_list_t *l, const uint8_t addr[6]);  // NULL to stop
// Fills order with indexes into devices, strongest first. Returns how many.
int bt_list_sorted(const bt_list_t *l, int order[BT_MAX]);
int bt_list_find(const bt_list_t *l, const uint8_t addr[6]);  // -1 if it is not there

// Whether the last few seconds are stronger than the ones before.
bt_trend_t bt_trend(const bt_device_t *d);
// A rough word for how near it might be. Walls and bodies make it weaker.
const char *bt_nearness(int rssi);
// The name if it has one, or else what it is.
const char *bt_label(const bt_device_t *d);
