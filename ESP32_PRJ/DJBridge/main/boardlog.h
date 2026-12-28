#pragma once
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

// Application-task only. Numeric events, never wire payloads or user strings.
// The snapshot remains stable while the journal wraps during an export.
#define LOG_CAPACITY 96
typedef enum {
    BL_BOOT = 1,
    BL_RESTORE,
    BL_PHONE,
    BL_PHONE_OFF,
    BL_STATION,
    BL_LOST,
    BL_PORTS,
    BL_CLOCK,
    BL_SAVED,
    BL_RUN,
    BL_OK,
    BL_MISS,
    BL_FAILED,
    BL_SCAN_WIFI,
    BL_SCAN_BLE,
    BL_NETWORK,
    BL_SETTING,
    BL_PORT,
    BL_ERROR,
    BL_STATE,
    BL_TOTALS,
    BL_HEAP,
    BL_AUTH,
    BL_WIFI_OFF,
    BL_SEARCH
} board_code;
typedef struct {
    uint64_t ms;
    uint32_t a, b;
    board_code code;
} board_entry;
typedef struct {
    board_entry data[LOG_CAPACITY];
    unsigned next, count;
} board_ring;
typedef struct {
    board_entry rows[LOG_CAPACITY];
    unsigned count, pos, owner, id;
    uint64_t at;
    bool active;
} board_snapshot;
static inline void board_add(board_ring *r, uint64_t ms, board_code code, uint32_t a, uint32_t b) {
    r->data[r->next] = (board_entry){ms, a, b, code};
    r->next = (r->next + 1) % LOG_CAPACITY;
    if (r->count < LOG_CAPACITY)
        r->count++;
}
static inline void board_begin(board_snapshot *s, const board_ring *r, uint64_t at, unsigned owner,
                               unsigned id) {
    s->owner = owner;
    s->id = id;
    s->count = r->count;
    s->pos = 0;
    s->at = at;
    s->active = true;
    for (unsigned i = 0; i < r->count; i++)
        s->rows[i] = r->data[(r->next + LOG_CAPACITY - r->count + i) % LOG_CAPACITY];
}
static inline bool board_next(board_snapshot *s, unsigned owner, char out[96]) {
    if (!s->active || !owner || owner != s->owner) {
        s->active = false;
        return false;
    }
    unsigned i = s->pos++;
    if (!i)
        snprintf(out, 96, "DLOG %u BEGIN %u %" PRIu64, s->id, s->count, s->at);
    else if (i <= s->count) {
        board_entry e = s->rows[i - 1];
        snprintf(out, 96, "DLOG %u %u %" PRIu64 " %u %" PRIu32 " %" PRIu32, s->id, i, e.ms,
                 (unsigned)e.code, e.a, e.b);
    } else {
        snprintf(out, 96, "DLOG %u END", s->id);
        s->active = false;
    }
    return true;
}
