#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define LIST_LIMIT 24
typedef struct {
    char name[33];
    int rssi;
    bool supported;
} scan_item;
typedef struct {
    unsigned count;
    scan_item items[LIST_LIMIT];
} scan_list;
// Strongest unique UTF-8 candidates. The phone checks UTF-8 before display.
static inline void add_name(scan_list *out, const uint8_t *name, size_t n, int rssi,
                            bool supported) {
    if (!n || n > 32 || rssi > 0 || rssi < -127)
        return;
    for (size_t i = 0; i < n; i++)
        if (name[i] < 32 || name[i] == 127)
            return;
    unsigned weakest = 0;
    for (unsigned i = 0; i < out->count; i++) {
        scan_item *it = &out->items[i];
        if (!memcmp(name, it->name, n) && !it->name[n]) {
            if (it->rssi < rssi)
                it->rssi = rssi;
            it->supported |= supported;
            return;
        }
        if (it->rssi < out->items[weakest].rssi)
            weakest = i;
    }
    if (out->count == LIST_LIMIT && rssi <= out->items[weakest].rssi)
        return;
    scan_item *it = &out->items[out->count < LIST_LIMIT ? out->count++ : weakest];
    *it = (scan_item){.rssi = rssi, .supported = supported};
    memcpy(it->name, name, n);
}
static inline void list_ad(scan_list *out, const uint8_t *ad, size_t length, int rssi) {
    while (length) {
        size_t size = *ad++;
        if (!size || size > --length)
            break;
        if (*ad == 9) {
            add_name(out, ad + 1, size - 1, rssi, true);
            return;
        }
        ad += size;
        length -= size;
    }
}
