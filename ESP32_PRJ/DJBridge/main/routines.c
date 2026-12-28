#include "routines.h"
#include <string.h>
_Static_assert(sizeof(plan) == 39, "wire format");
static int digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
static unsigned threshold(routine r) { return r.lo + 256u * r.hi; }
bool parse_plan(const char *text, plan *out) {
    size_t size = strlen(text);
    if (size < 6 || size > 78 || size % 2)
        return false;
    plan p = {0};
    for (size_t i = 0; i < size; i += 2) {
        int a = digit(text[i]), b = digit(text[i + 1]);
        if (a < 0 || b < 0)
            return false;
        ((uint8_t *)&p)[i / 2] = (a << 4) | b;
    }
    if (p.version != 1 || p.n > LIMIT_RULES || size != 6 + 12 * p.n || p.zone > 104)
        return false;
    for (int i = 0; i < p.n; i++) {
        routine r = p.rows[i];
        unsigned type = r.when & 127, port = r.port & 127, v = threshold(r);
        if (type > WIFI_GONE || type == PHONE_JOIN || type == PHONE_LEAVE ||
            (type >= BOOT_TRIGGER && (v || r.days != 127)) || port < 2 ||
            (port > 7 && !(port == LIGHT_ACTION && !r.seq)) || !r.days || r.days > 127 ||
            (type == 0 ? v >= 1440 : (type <= 2 ? v > 100 : v > 20000)))
            return false;
        for (int j = 0; j < i; j++) {
            routine other = p.rows[j];
            if ((r.when & 128) && (other.when & 128) && r.when == other.when &&
                !named_condition(type) && threshold(other) == v && (r.days & other.days) &&
                port == (other.port & 127) && r.seq == other.seq)
                return false;
        }
    }
    *out = p;
    return true;
}
void encode_plan(const plan *cfg, char out[79]) {
    static const char *hex = "0123456789ABCDEF";
    size_t n = 3 + 6 * cfg->n;
    for (size_t i = 0; i < n; i++) {
        uint8_t b = ((const uint8_t *)cfg)[i];
        out[2 * i] = hex[b >> 4];
        out[2 * i + 1] = hex[b & 15];
    }
    out[2 * n] = 0;
}
bool plan_enabled(const plan *p) {
    for (int i = 0; i < p->n; i++)
        if (p->rows[i].when & 128)
            return true;
    return false;
}
static void ready(scheduler *s, int i, uint64_t now) {
    if (now < s->cooldown[i])
        return;
    s->pending |= 1u << i;
    s->deadline[i] = now + 15000;
}
void trigger(scheduler *s, int soc, int input, int output, uint64_t now) {
    int values[] = {soc, input, output};
    for (int i = 0; i < s->cfg.n; i++) {
        routine r = s->cfg.rows[i];
        unsigned t = r.when & 127;
        if (!(r.when & 128) || !t || t >= BOOT_TRIGGER)
            continue;
        unsigned f = (t - 1) / 2;
        if (values[f] < 0)
            continue;
        int v = values[f], limit = threshold(r) * (f ? 1 : 100);
        uint8_t bit = 1u << i;
        if (now - s->last[f] > 25000)
            s->known &= ~bit;
        bool hit = t % 2 ? v <= limit : v >= limit;
        if (hit && !(s->active & bit) && (s->known & bit))
            ready(s, i, now);
        if (hit)
            s->active |= bit;
        else {
            s->pending &= ~bit;
            s->active &= ~bit;
        }
        s->known |= bit;
    }
    for (int f = 0; f < 3; f++)
        if (values[f] >= 0)
            s->last[f] = now;
}
void clock_tick(scheduler *s, uint64_t now, uint64_t unix_ms) {
    uint64_t minute = (int64_t)(unix_ms / 60000) + ((int)s->cfg.zone - 48) * 15;
    if (s->minute == minute)
        return;
    bool live = s->minute && minute == s->minute + 1;
    s->minute = minute;
    if (!live)
        return;
    for (int i = 0; i < s->cfg.n; i++) {
        routine r = s->cfg.rows[i];
        if (r.when == 128 && threshold(r) == minute % 1440 &&
            ((r.days >> ((minute / 1440 + 3) % 7)) & 1))
            ready(s, i, now);
    }
}
int dequeue_action(scheduler *s, uint64_t now) {
    for (int i = 0; i < s->cfg.n; i++) {
        if (!(s->pending & (1u << i)))
            continue;
        s->pending &= ~(1u << i);
        if (now > s->deadline[i])
            continue;
        routine r = s->cfg.rows[i];
        bool conflict = false;
        for (int j = 0; j < s->cfg.n; j++) {
            routine q = s->cfg.rows[j];
            if ((q.port & 127) != (r.port & 127) || r.seq != q.seq)
                continue;
            if ((s->pending & (1u << j)) && q.port != r.port)
                conflict = true;
            s->pending &= ~(1u << j);
            s->cooldown[j] = now + 30000;
        }
        if (!conflict)
            return i;
    }
    return -1;
}

void jobs_cancel_port(jobs *j, const plan *p, uint8_t type, uint8_t seq) {
    for (int i = 0; i < p->n; i++)
        if ((p->rows[i].port & 127) == type && p->rows[i].seq == seq) {
            j->queued &= ~(1u << i);
            j->tries[i] = 0;
            j->due[i] = 0;
        }
}
void jobs_enqueue(jobs *j, const plan *p, int i, uint64_t now) {
    if (i < 0 || i >= p->n || !(p->rows[i].when & 128) || (j->queued & (1u << i)))
        return;
    routine r = p->rows[i];
    jobs_cancel_port(j, p, r.port & 127, r.seq);
    j->queued |= 1u << i;
    j->due[i] = now;
}
void jobs_boot(jobs *j, const plan *p, uint64_t now) { jobs_event(j, p, BOOT_TRIGGER, now); }
void jobs_event(jobs *j, const plan *p, unsigned event, uint64_t now) {
    if (event < BOOT_TRIGGER || event > PHONE_LEAVE)
        return;
    for (int i = 0; i < p->n; i++)
        if (p->rows[i].when == (128 + event))
            jobs_enqueue(j, p, i, now);
}
int jobs_due(const jobs *j, uint64_t now) {
    int first = -1;
    for (int i = 0; i < LIMIT_RULES; i++)
        if ((j->queued & (1u << i)) && j->due[i] <= now && (first < 0 || j->due[i] < j->due[first]))
            first = i;
    return first;
}
// true exactly once when the initial attempt and all ten retries failed.
bool jobs_finish(jobs *j, int i, bool matched, uint64_t now) {
    if (i < 0 || i >= LIMIT_RULES || !(j->queued & (1u << i)))
        return false;
    if (!matched && ++j->tries[i] < MAX_ATTEMPTS) {
        j->due[i] = now + RETRY_MS;
        return false;
    }
    j->queued &= ~(1u << i);
    j->tries[i] = 0;
    j->due[i] = 0;
    return !matched;
}
void record_failure(journal *book, routine r, uint32_t unix_s, uint8_t cause) {
    if (book->newest == UINT32_MAX)
        memset(book, 0, sizeof *book);
    uint32_t id = ++book->newest;
    memset(book->names[(id - 1) % HISTORY], 0, 33);
    book->events[(id - 1) % HISTORY] = (failure){id, unix_s, r, MAX_ATTEMPTS, cause};
}

// Only match the complete local name (including a scan response). A shortened
// name is ambiguous. Do not retain advertiser addresses or other AD fields.
uint8_t match_names(const uint8_t *ad, size_t length, ssid_list names) {
    uint8_t bits = 0;
    while (length) {
        size_t size = *ad++;
        length--;
        if (!size)
            break;
        if (size > length)
            return 0;
        if (*ad == 9 && size > 1 && size <= 33) {
            for (int i = 0; i < LIMIT_RULES; i++)
                if (strlen(names[i]) == size - 1 && !memcmp(ad + 1, names[i], size - 1))
                    bits |= 1u << i;
        }
        ad += size;
        length -= size;
    }
    return bits;
}
