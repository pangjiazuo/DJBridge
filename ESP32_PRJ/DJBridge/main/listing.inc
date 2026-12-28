#include "discovery.h"
// A user scan belongs to one authenticated connection. No station or AP
// addresses are sent to the phone. Never include results in console output.
static scan_list choices;
static char list_kind;
static unsigned list_owner;
static uint64_t list_until;
static bool list_active;
static bool owner_here(void) {
    return list_owner == atomic_load(&generation) && trusted(atomic_load(&mobile));
}
static void finish_list(bool ok) {
    if (list_kind && owner_here()) {
        char msg[96], hex[65];
        BOARD_NOTE(list_kind == 'B' ? BL_SCAN_BLE : BL_SCAN_WIFI, choices.count, ok);
        if (output_len > sizeof phone_out - 2300)
            ok = false;
        for (unsigned i = 0; ok && i < choices.count && owner_here(); i++) {
            scan_item *it = &choices.items[i];
            encode_ssid(it->name, hex);
            snprintf(msg, sizeof msg, "RADIO %c %d %u %s", list_kind, it->rssi, it->supported, hex);
            line(msg);
        }
        snprintf(msg, sizeof msg, "RADIO %c %s", list_kind, ok ? "DONE" : "ERROR");
        line(msg);
    }
    list_kind = 0;
    list_active = false;
    erase_bytes(&choices, sizeof choices);
}
static void request_list(char kind) {
    if (list_kind || (kind == 'B' && (!station_ready || mode != ONLINE))) {
        line(kind == 'B' ? "RADIO B ERROR" : "RADIO W ERROR");
        return;
    }
    list_kind = kind;
    list_owner = atomic_load(&generation);
    list_until = now_ms() + 14000;
}
