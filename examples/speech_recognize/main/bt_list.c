#include <math.h>
#include <stdio.h>
#include <string.h>
#include "bt_list.h"

#define SMOOTH_MS   (1500.0f)  // how quickly the level for sorting follows
#define RECENT_S    (4)        // the trend compares these last seconds
#define BEFORE_S    (8)        // with these before them
#define TREND_DB    (3.0f)     // and needs this much difference

// Who made it, from the start of its maker's data.
static const struct {
    uint16_t id;
    const char *name;
} makers[] = {
    { 0x004C, "Apple" }, { 0x0006, "Microsoft" }, { 0x0075, "Samsung" }, { 0x00E0, "Google" },
    { 0x0087, "Garmin" }, { 0x009E, "Bose" }, { 0x012D, "Sony" }, { 0x0171, "Amazon" },
    { 0x038F, "Xiaomi" }, { 0x027D, "Huawei" }, { 0x006B, "Polar" }, { 0x0059, "Nordic" },
    { 0x02E5, "Espressif" },
};

// What it is, from a 16 bit service it mentions.
static const struct {
    uint16_t uuid;
    const char *name;
} services[] = {
    { 0xFD6F, "Phone" },          // exposure notifications
    { 0xFEED, "Tile tracker" }, { 0xFEEC, "Tile tracker" },
    { 0xFD5A, "Samsung tracker" },
    { 0xFE2C, "Google device" },  // Fast Pair
    { 0xFEAA, "Beacon" },         // Eddystone
    { 0x180D, "Heart rate monitor" },
    { 0x1812, "Keyboard or mouse" },
};

static const char *apple_kind(const uint8_t *data, int len)
{
    if (len < 3) {
        return "Apple device";
    }
    switch (data[2]) {  // after the two bytes of Apple's id
    case 0x12: return "Apple Find My";  // AirTags, and lost Apple devices
    case 0x07: return "AirPods or Beats";
    case 0x09: return "Apple TV or AirPlay";
    case 0x02: return "Apple beacon";
    default:   return "Apple device";
    }
}

static void read_adv(bt_device_t *d, const uint8_t *adv, int len)
{
    for (int at = 0; at + 1 < len;) {
        int n = adv[at];  // the length of this part, after this byte
        if (n == 0 || at + 1 + n > len) {
            break;
        }
        int type = adv[at + 1];
        const uint8_t *data = adv + at + 2;
        int size = n - 1;
        if ((type == 0x09 || (type == 0x08 && d->name[0] == 0)) && size > 0) {  // the full name, or a short one
            int k = 0;
            for (int i = 0; i < size && k < BT_NAME_LEN - 1; i++) {
                k += snprintf(d->name + k, BT_NAME_LEN - k, "%c", data[i] >= 32 && data[i] < 127 ? data[i] : '?');
            }
        } else if (type == 0xFF && size >= 2) {
            uint16_t id = data[0] | data[1] << 8;
            for (unsigned i = 0; i < sizeof(makers) / sizeof(makers[0]); i++) {
                if (makers[i].id == id) {
                    snprintf(d->kind, BT_NAME_LEN, "%s", id == 0x004C ? apple_kind(data, size) : makers[i].name);
                }
            }
        } else if ((type == 0x02 || type == 0x03 || type == 0x16) && size >= 2 && d->kind[0] == 0) {
            for (int i = 0; i + 1 < size; i += 2) {
                uint16_t uuid = data[i] | data[i + 1] << 8;
                for (unsigned k = 0; k < sizeof(services) / sizeof(services[0]); k++) {
                    if (services[k].uuid == uuid) {
                        snprintf(d->kind, BT_NAME_LEN, "%s", services[k].name);
                    }
                }
                if (type == 0x16) {
                    break;  // the rest is the service's data
                }
            }
        }
        at += 1 + n;
    }
}

// Moves the history on to the given second.
static void move_to(bt_device_t *d, uint32_t second)
{
    if (second <= d->second) {
        return;
    }
    uint32_t by = second - d->second;
    if (by >= BT_SECONDS) {
        memset(d->history, BT_NONE, sizeof(d->history));
    } else {
        memmove(d->history, d->history + by, BT_SECONDS - by);
        memset(d->history + BT_SECONDS - by, BT_NONE, by);
    }
    d->second = second;
}

void bt_list_clear(bt_list_t *l)
{
    memset(l, 0, sizeof(*l));
}

int bt_list_find(const bt_list_t *l, const uint8_t addr[6])
{
    for (int i = 0; i < BT_MAX; i++) {
        if (l->devices[i].used && memcmp(l->devices[i].addr, addr, 6) == 0) {
            return i;
        }
    }
    return -1;
}

static bool followed(const bt_list_t *l, const bt_device_t *d)
{
    return l->following && memcmp(l->follow, d->addr, 6) == 0;
}

void bt_list_heard(bt_list_t *l, const uint8_t addr[6], uint8_t addr_type, int rssi, const uint8_t *adv, int len,
                   uint32_t now_ms)
{
    if (rssi >= 20 || rssi < -127) {
        return;  // 127 means it is not known
    }
    int i = bt_list_find(l, addr);
    if (i < 0) {
        // A free place, or else the one heard least recently, but never the one being followed.
        for (int k = 0; k < BT_MAX; k++) {
            const bt_device_t *d = &l->devices[k];
            if (!d->used) {
                i = k;
                break;
            }
            if (!followed(l, d) && (i < 0 || d->last_ms < l->devices[i].last_ms)) {
                i = k;
            }
        }
        if (i < 0) {
            return;
        }
        bt_device_t *d = &l->devices[i];
        memset(d, 0, sizeof(*d));
        d->used = true;
        memcpy(d->addr, addr, 6);
        d->addr_type = addr_type;
        d->first_ms = now_ms;
        d->level = rssi;
        d->second = now_ms / 1000;
        memset(d->history, BT_NONE, sizeof(d->history));
    }
    bt_device_t *d = &l->devices[i];
    float since = (float)(now_ms - d->last_ms);
    d->level += (rssi - d->level) * (d->heard ? 1 - expf(-since / SMOOTH_MS) : 1);
    d->rssi = (int8_t)rssi;
    d->last_ms = now_ms;
    d->heard++;
    move_to(d, now_ms / 1000);
    int8_t *now = &d->history[BT_SECONDS - 1];
    *now = rssi > *now ? (int8_t)rssi : *now;
    read_adv(d, adv, len);
}

void bt_list_tick(bt_list_t *l, uint32_t now_ms)
{
    for (int i = 0; i < BT_MAX; i++) {
        bt_device_t *d = &l->devices[i];
        if (!d->used) {
            continue;
        }
        if (now_ms - d->last_ms > BT_FORGET_MS && !followed(l, d)) {
            d->used = false;
            continue;
        }
        move_to(d, now_ms / 1000);
    }
}

void bt_list_follow(bt_list_t *l, const uint8_t addr[6])
{
    l->following = addr != NULL;
    if (addr) {
        memcpy(l->follow, addr, 6);
    }
}

int bt_list_sorted(const bt_list_t *l, int order[BT_MAX])
{
    int n = 0;
    for (int i = 0; i < BT_MAX; i++) {
        if (l->devices[i].used) {
            int k = n++;
            while (k > 0 && l->devices[order[k - 1]].level < l->devices[i].level) {
                order[k] = order[k - 1];
                k--;
            }
            order[k] = i;
        }
    }
    return n;
}

static float average(const bt_device_t *d, int from, int to, int *count)
{
    float sum = 0;
    *count = 0;
    for (int i = from; i < to; i++) {
        if (d->history[i] != BT_NONE) {
            sum += d->history[i];
            (*count)++;
        }
    }
    return *count ? sum / *count : 0;
}

bt_trend_t bt_trend(const bt_device_t *d)
{
    int recent_n, before_n;
    float recent = average(d, BT_SECONDS - RECENT_S, BT_SECONDS, &recent_n);
    float before = average(d, BT_SECONDS - RECENT_S - BEFORE_S, BT_SECONDS - RECENT_S, &before_n);
    if (recent_n < 2 || before_n < 3) {
        return BT_UNSURE;
    }
    return recent - before >= TREND_DB ? BT_CLOSER : (before - recent >= TREND_DB ? BT_FURTHER : BT_SAME);
}

const char *bt_nearness(int rssi)
{
    return rssi >= -50 ? "Very close" : rssi >= -65 ? "Close" : rssi >= -80 ? "Nearby" : "Far";
}

const char *bt_label(const bt_device_t *d)
{
    return d->name[0] ? d->name : d->kind[0] ? d->kind : "Unknown";
}
