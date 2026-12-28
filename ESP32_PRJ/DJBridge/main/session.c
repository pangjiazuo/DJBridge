/* Plain DUML Power models. Protocol reference and provenance in README.md.
 * One outstanding request per connection. No timer path ever sends a SET. */
#include "session.h"
#include "mini.h"
#include "routines.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum {
    APP = 2,
    POWER = 0xab,
    POWER_SET = 0x5a,
    GET = 0x60,
    REPORT = 0x61,
    UPDATE = 0x62,
    SET = 0x63,
    AUTH = 0x6a,
    PORTS = 13,
    RULES = 14
};

static uint16_t u16(const uint8_t *p) { return p[0] + 256u * p[1]; }
static void put16(uint8_t *p, unsigned v) {
    p[0] = v;
    p[1] = v >> 8;
}
void erase_bytes(void *data, size_t n) {
    volatile uint8_t *p = data;
    while (n--)
        *p++ = 0;
}
static void msg(session *s, const char *fmt, ...) {
    char line[160];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    s->log(line);
}
static uint16_t checksum(const uint8_t *p, size_t n, uint16_t v, uint16_t poly) {
    while (n--) {
        v ^= *p++;
        for (int i = 0; i < 8; ++i)
            v = (v & 1) ? (v >> 1) ^ poly : v >> 1;
    }
    return v;
}
static uint16_t crc16(const uint8_t *p, size_t n) { return checksum(p, n, 0x3692, 0x8408); }
static uint8_t crc8(const uint8_t *p) { return checksum(p, 3, 0x77, 0x8c); }

size_t frame_encode(uint8_t out[FRAME_MAX], uint8_t src, uint8_t dst, uint16_t seq, uint8_t flags,
                    uint8_t cmd, const uint8_t *p, size_t n) {
    if (n > FRAME_MAX - 13 || (n && !p))
        return 0;
    out[0] = 0x55;
    put16(out + 1, (n + 13) | 0x400);
    out[3] = crc8(out);
    out[4] = src;
    out[5] = dst;
    put16(out + 6, seq);
    out[8] = flags;
    out[9] = POWER_SET;
    out[10] = cmd;
    if (n)
        memcpy(out + 11, p, n);
    put16(out + 11 + n, crc16(out, n + 11));
    return n + 13;
}

const char *port_token(uint8_t t) {
    static const char *names[] = {"?",   "GRID", "AC",  "USB-A", "USB-C",
                                  "SDC", "LITE", "CAR", "XT60"};
    return t <= 8 ? names[t] : "?";
}
bool port_eligible(const capabilities *c, uint8_t t) {
    return t == 2 || t == 7 || (t >= 3 && t <= 6 && c->rule11);
}
static bool known(uint8_t v) { return v == 1 || v == 2; }
static const char *state(uint8_t v) { return v == 1 ? "ON" : v == 2 ? "OFF" : "UNKNOWN"; }
static port_row *find(capabilities *c, uint8_t type, uint8_t seq) {
    for (size_t i = 0; i < c->count; i++) {
        port_row *r = c->row + i;
        if (r->type == type && r->seq == seq)
            return r;
    }
    return NULL;
}
static bool rows(capabilities *c, const uint8_t *p, size_t n) {
    c->count = 0;
    if (n > sizeof c->raw)
        return false;
    memcpy(c->raw, p, n);
    for (size_t i = 0; i < n;) {
        if (n - i < 4 || c->count == ROW_MAX)
            return false;
        size_t len = u16(p + i + 2);
        i += 4;
        if (len < 3 || len > n - i || find(c, p[i], p[i + 1]))
            return false;
        c->row[c->count++] = (port_row){p[i], p[i + 1], p[i + 2], i, len};
        i += len;
    }
    return true;
}
static int hex_digit(unsigned b) {
    if (b >= '0' && b <= '9')
        return b - '0';
    b |= 32;
    return b >= 'a' && b <= 'f' ? (int)(b - 'a' + 10) : -1;
}
static bool rules(const uint8_t *p, size_t n, bool *r11, bool *r21) {
    if (n < 2 || u16(p) != n - 2)
        return false;
    p += 2;
    n -= 2;
    while (n && !p[n - 1])
        n--;
    if (n < 4 || n % 2)
        return false;
    uint8_t bytes[5] = {0};
    for (size_t i = 0; i < n; i += 2) {
        int hi = hex_digit(p[i]), lo = hex_digit(p[i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        if (i / 2 < sizeof bytes)
            bytes[i / 2] = hi * 16 + lo;
    }
    unsigned count = u16(bytes);
    if (count > (n / 2 - 2) * 8)
        return false; /* don't infer a clear rule from truncation */
    *r11 = count > 11 && (bytes[3] & 8);
    *r21 = count > 21 && (bytes[4] & 32);
    return true;
}
typedef struct {
    const uint8_t *p;
    size_t n;
} field;
typedef struct {
    field ports, rules;
} fields;
static bool keyed(const uint8_t *p, size_t n, fields *f, bool ack) {
    *f = (fields){0};
    uint8_t seen[32] = {0};
    while (n) {
        if (n < 4 || p[1] != 0x10 || u16(p + 2) > n - 4)
            return false;
        uint8_t k = p[0], bit = 1u << (k % 8);
        if (seen[k / 8] & bit)
            return false;
        seen[k / 8] |= bit;
        size_t len = u16(p + 2);
        if (ack && (len != 4 || memcmp(p + 4, "\0\0\0\0", 4)))
            return false;
        if (k == PORTS)
            f->ports = (field){p + 4, len};
        if (k == RULES)
            f->rules = (field){p + 4, len};
        p += len + 4;
        n -= len + 4;
    }
    return true;
}
// A complete reply may omit key 14. Some stations announce the hardware
// mask only at subscription. Keep only this authenticated session's last
// valid capabilities. Never reuse switch values or copy across sessions.
static void forget_rules(session *s) {
    s->rules_known = false;
    s->rule11 = false;
    s->rule21 = false;
    s->opt_rule_len = 0;
}
static bool observe_rules(session *s, field r) {
    if (!r.p)
        return true;
    forget_rules(s);
    if (!rules(r.p, r.n, &s->rule11, &s->rule21))
        return false;
    s->rules_known = true;
    if (r.n <= sizeof s->opt_rules) {
        memcpy(s->opt_rules, r.p, r.n);
        s->opt_rule_len = r.n;
    }
    return true;
}
static bool get_body(const uint8_t *p, size_t n, fields *f) {
    if (n < 20 || u16(p + 6) != 16 || (p[0] != 0 && p[0] != 2) || p[1] || p[2] || p[3])
        return false;
    return keyed(p + 20, n - 20, f, false);
}
static bool set_ack(const uint8_t *p, size_t n) {
    fields f;
    if (n >= 16 && u16(p + 2) == 16) {
        p += 16;
        n -= 16;
    } else if (n >= 20 && u16(p + 6) == 16 && !memcmp(p, "\0\0\0\0", 4)) {
        p += 20;
        n -= 20;
    }
    return keyed(p, n, &f, true) && f.ports.p && f.rules.p;
}

void session_init(session *s, bool (*send)(const uint8_t *, size_t), void (*log)(const char *)) {
    *s = (session){.send = send, .log = log};
}
void session_stop(session *s) {
    erase_bytes(s->key, sizeof s->key);
    if (s->phase == SETTING || s->phase == CHECK || s->phase == DELAY)
        msg(s, "UNCONFIRMED no automatic repeat; check the actual state");
    s->phase = STOPPED;
    s->goal = 0;
    s->published = false;
    s->rules_known = false;
    s->opt_rule_len = 0;
}
static bool transmit(session *s, uint16_t seq, uint8_t flags, uint8_t cmd, const uint8_t *p,
                     size_t n) {
    uint8_t buf[FRAME_MAX];
    size_t size = frame_encode(buf, APP, POWER, seq, flags, cmd, p, n);
    bool ok = size && s->send(buf, size);
    erase_bytes(buf, size);
    if (!ok) {
        msg(s, "ERROR TX unavailable or MTU too small");
        session_stop(s);
    }
    return ok;
}
static void request(session *s, stage st, uint8_t cmd, const uint8_t *p, size_t n, uint64_t now) {
    s->phase = st;
    s->deadline = now + 5500;
    if (!++s->seq)
        s->seq = 1;
    transmit(s, s->seq, 0x20, cmd, p, n);
}
static void get(session *s, stage st, uint64_t now) {
    const uint8_t payload[] = {0, st == GET_RULES ? RULES : PORTS, 0x10};
    request(s, st, GET, payload, sizeof payload, now);
}
bool session_start(session *s, const char *key, uint64_t epoch_ms, uint64_t now) {
    if (s->phase != OFFLINE || strlen(key) != 32 || epoch_ms < 1600000000000ULL ||
        epoch_ms > 4102444800000ULL || now > epoch_ms)
        return false;
    for (int i = 0; i < 32; i++)
        if (hex_digit(key[i]) < 0)
            return false;
    for (int i = 0; i < 32; i++)
        s->key[i] = "0123456789abcdef"[hex_digit(key[i])];
    s->epoch_offset = epoch_ms - now;
    const uint8_t start = 0;
    request(s, CHALLENGE, AUTH, &start, 1, now);
    return s->phase != STOPPED;
}
static void done(session *s, const char *why) {
    if (why)
        msg(s, "%s", why);
    s->is_job = false;
    s->goal = 0;
    s->phase = IDLE;
    msg(s, "READY");
}
void session_read(session *s, uint64_t now) {
    if (s->phase != IDLE) {
        msg(s, "BUSY or not authenticated");
        return;
    }
    s->published = false;
    s->goal = 0;
    get(s, GET_PORTS, now);
}
// Each automation attempt, including a retry, first reads the real port
// and rules. This also recovers a lost SET response without toggling twice.
void session_job(session *s, uint8_t type, uint8_t seq, bool on, uint64_t now) {
    if (s->phase != IDLE)
        return;
    s->is_job = true;
    s->goal_verified = false;
    if (type == LIGHT_ACTION) {
        if (seq || !session_details(s, 5, on ? 2 : 1, now))
            done(s, "CONFIG BLOCKED");
        return;
    }
    s->published = false;
    s->kind = type;
    s->index = seq;
    s->goal = on ? 1 : 2;
    get(s, GET_PORTS, now);
}
void session_set(session *s, uint8_t type, uint8_t seq, bool on, uint64_t now) {
    if (s->phase != IDLE) {
        msg(s, "BUSY or not authenticated");
        return;
    }
    port_row *r = find(&s->cap, type, seq);
    if (!s->published || !port_eligible(&s->cap, type) || !r || !known(r->sw)) {
        done(s, "BLOCKED run ports and choose a listed controllable port");
        return;
    }
    s->published = false;
    s->kind = type;
    s->index = seq;
    s->goal = on ? 1 : 2;
    get(s, GET_PORTS, now);
}

#include "options.inc"
static void show(session *s) {
    capabilities *c = &s->cap;
    size_t present = 0, available = 0;
    for (size_t i = 0; i < c->count; i++) {
        port_row r = c->row[i];
        if (!r.type || r.type > 8)
            continue;
        bool offered = port_eligible(c, r.type) && known(r.sw);
        msg(s, "%s seq=%u state=%s control=%s", port_token(r.type), r.seq, state(r.sw),
            offered ? "YES" : "NO");
        present++;
        available += offered;
    }
    msg(s, "CAPS rule11=%d rule21=%d ports=%u controllable=%u", c->rule11, c->rule21,
        (unsigned)present, (unsigned)available);
    s->published = true;
}
static void prepare_set(session *s, uint64_t now) {
    capabilities *c = &s->cap;
    port_row *target = find(c, s->kind, s->index);
    if (s->changed || !target || !port_eligible(c, s->kind) || !known(target->sw)) {
        done(s, "BLOCKED changed, missing or unsupported port; run ports");
        return;
    }
    if (target->sw == s->goal) {
        s->goal_verified = true;
        show(s);
        done(s, "ALREADY in requested state, no SET");
        return;
    }
    uint8_t buf[FRAME_MAX] = {0, 0, 16, 0};
    uint64_t stamp = now + s->epoch_offset;
    for (int i = 0; i < 8; i++)
        buf[4 + i] = stamp >> (8 * i);
    buf[16] = PORTS;
    buf[17] = 16;
    size_t pos = 20;
    /* Client declaration for port controls, independent of station mask. */
    static const uint8_t client[] = {RULES, 16,  14,  0,   12,  0,   '1', 'e', '0',
                                     '0',   'e', 'f', 'f', 'f', 'f', 'f', '3', 'f'};
    for (size_t i = 0; i < c->count; i++) {
        const port_row *r = &c->row[i];
        if (r != target && !c->rule21)
            continue;
        if (pos + 4 + r->n + sizeof client > FRAME_MAX - 13) {
            done(s, "BLOCKED full snapshot too large");
            return;
        }
        put16(buf + pos, PORTS);
        put16(buf + pos + 2, r->n);
        memcpy(buf + pos + 4, c->raw + r->pos, r->n);
        if (r == target)
            buf[pos + 6] = s->goal;
        pos += 4 + r->n;
    }
    put16(buf + 18, pos - 20);
    memcpy(buf + pos, client, sizeof client);
    request(s, SETTING, SET, buf, pos + sizeof client, now);
}
static void result(session *s, const uint8_t *p, size_t n, uint64_t now) {
    if (s->phase == CHALLENGE) {
        if (n < 5 || p[0]) {
            msg(s, "ERROR challenge rejected");
            session_stop(s);
            return;
        }
        uint8_t proof[38] = {1};
        memcpy(proof + 1, p + 1, 4);
        memcpy(proof + 5, s->key, 32);
        erase_bytes(s->key, sizeof s->key);
        request(s, VERIFY, AUTH, proof, sizeof proof, now);
        erase_bytes(proof, sizeof proof);
    } else if (s->phase == VERIFY) {
        if (!n || p[0]) {
            msg(s, "ERROR station rejected login");
            session_stop(s);
            return;
        }
        if (s->on_verified)
            s->on_verified();
        msg(s, "AUTH OK");
        s->phase = IDLE;
        session_read(s, now);
    } else if (s->phase == SETTING) {
        if (!set_ack(p, n)) {
            if (s->is_job) {
                get(s, CHECK, now);
                return;
            }
            done(s, "UNCONFIRMED SET rejected or incomplete ACK; run ports");
            return;
        }
        msg(s, "ACK OK (not yet confirmed)");
        s->retries = 0;
        get(s, CHECK, now);
    } else {
        fields f;
        if (!get_body(p, n, &f)) {
            forget_rules(s);
            s->invalid_tables++;
            done(s, s->phase == CHECK ? "UNCONFIRMED malformed readback"
                                      : "UNKNOWN invalid GET response");
            return;
        }
        if (!observe_rules(s, f.rules)) {
            done(s, "UNKNOWN invalid rules; no SET");
            return;
        }
        if (s->phase == GET_RULES) {
            if (!f.rules.p)
                s->rule_omissions++;
            if (!s->rules_known) {
                done(s, "UNKNOWN rules absent; no SET");
                return;
            }
            s->cap.rule11 = s->rule11;
            s->cap.rule21 = s->rule21;
            s->port_reads++;
            if (s->goal)
                prepare_set(s, now);
            else {
                show(s);
                done(s, NULL);
            }
            return;
        }
        if (!f.ports.p || !rows(&s->cap, f.ports.p, f.ports.n)) {
            s->invalid_tables++;
            done(s, s->phase == CHECK ? "UNCONFIRMED missing or invalid readback"
                                      : "UNKNOWN missing or invalid port table");
            return;
        }
        if (s->phase == GET_PORTS) {
            s->changed = false;
            get(s, GET_RULES, now);
            return;
        }
        port_row *r = find(&s->cap, s->kind, s->index);
        if (!r || !known(r->sw)) {
            done(s, "UNCONFIRMED missing or unknown target");
            return;
        }
        if (r->sw == s->goal) {
            s->goal_verified = true;
            msg(s, "CONFIRMED %s seq=%u state=%s", port_token(s->kind), s->index, state(r->sw));
            done(s, "Run ports for a fresh list before another SET");
        } else if (!s->is_job && s->retries++ < 8) {
            s->phase = DELAY;
            s->deadline = now + 2000;
        } else
            done(s, "UNCONFIRMED readback did not match; no repeated SET");
    }
}
static void packet(session *s, const uint8_t *b, size_t len, uint64_t now) {
    if (b[4] != POWER || b[5] != APP || b[9] != POWER_SET || (b[8] & 15))
        return;
    uint16_t seq = u16(b + 6);
    uint8_t cmd = b[10];
    const uint8_t *p = b + 11;
    size_t n = len - 13;
    if (b[8] & 0x80) {
        if (seq != s->seq)
            return;
        if (s->phase == DETAIL || s->phase == CFG_FRESH || s->phase == CFG_CHECK ||
            s->phase == CFG_WRITE) {
            if (cmd == (s->phase == CFG_WRITE ? SET : GET))
                config_result(s, p, n, now);
            return;
        }
        if (((s->phase == CHALLENGE || s->phase == VERIFY) && cmd == AUTH) ||
            ((s->phase == GET_PORTS || s->phase == GET_RULES || s->phase == CHECK) && cmd == GET) ||
            (s->phase == SETTING && cmd == SET))
            result(s, p, n, now);
        return;
    }
    if (s->phase == OFFLINE || s->phase == CHALLENGE || s->phase == VERIFY)
        return;
    if ((cmd == REPORT || cmd == UPDATE) && s->timestamp && n >= 16 && u16(p + 2) == 16 &&
        !u16(p)) {
        uint64_t epoch = 0;
        for (int i = 0; i < 8; i++)
            epoch |= (uint64_t)p[i + 4] << (i * 8);
        s->timestamp(epoch, now);
    }
    if (cmd == UPDATE) {
        if (s->phase == CFG_FRESH)
            s->cfg_stale = true;
        if (b[8] & 0x60) {
            const uint8_t ok = 1;
            if (!transmit(s, seq, 0x80, UPDATE, &ok, 1))
                return;
        }
        fields f;
        if (n < 16 || u16(p + 2) != 16 || !keyed(p + 16, n - 16, &f, false)) {
            forget_rules(s);
            s->changed = true;
            return;
        }
        if (!observe_rules(s, f.rules))
            s->changed = true;
        if (f.ports.p && s->phase == GET_RULES)
            s->changed = true;
    } else if (cmd == REPORT) {
        mini_report_t r;
        if (!mini_report61(p, n, &r))
            return;
        if (s->report)
            s->report(r.has_battery ? (int)r.soc_x100 : -1, r.has_power ? (int)r.input_w : -1,
                      r.has_power ? (int)r.output_w : -1, now);
        if (r.has_battery)
            msg(s,
                "LIVE soc=%u.%02u%% minutes=%u direction=%u temp=%d thermal=%u primary=%u "
                "runtime=%u",
                r.soc_x100 / 100, r.soc_x100 % 100, r.minutes, r.time_type, r.temp, r.temp_status,
                r.primary, r.runtime);
        if (r.has_power)
            msg(s, "LIVE input=%uW output=%uW", r.input_w, r.output_w);
        if (r.has_power) {
            s->attachment_time = now;
            s->attachment_count = 0;
        }
        for (size_t i = 0; i < r.meter_count; i++) {
            const usb_meter *m = &r.meters[i];
            msg(s, "LIVE %s meter_seq=%u state=%s input=%uW output=%uW", port_token(m->type),
                m->seq, state(m->sw), m->input_w, m->output_w);
            if (m->accessory) {
                uint8_t *a = s->attachments[s->attachment_count++];
                a[0] = m->type;
                a[1] = m->seq;
                a[2] = m->accessory;
                msg(s, "ATT %u %u %u", m->type, m->seq, m->accessory);
                for (int j = 0; j < m->inputs; j++) {
                    msg(s, "INLET %u %u %u %u %u %u %u %u", m->type, m->seq, j + 1,
                        m->readings[j].form, m->readings[j].in_w, m->readings[j].out_w,
                        (unsigned)m->readings[j].in_cv, (unsigned)m->readings[j].out_cv);
                }
            }
        }
    }
}
void session_feed(session *s, const uint8_t *data, size_t n, uint64_t now) {
    if (s->phase == OFFLINE || s->phase == STOPPED)
        return;
    while (n--) {
        s->in[s->used++] = *data++;
        while (s->used) {
            const uint8_t *b = s->in;
            size_t discard = 1;
            if (b[0] == 0x55) {
                if (s->used < 4)
                    break;
                size_t len = u16(b + 1) & 1023;
                if ((b[2] >> 2) == 1 && len >= 13 && crc8(b) == b[3]) {
                    if (s->used < len)
                        break;
                    if (u16(b + len - 2) == crc16(b, len - 2)) {
                        packet(s, b, len, now);
                        if (s->phase == STOPPED)
                            return;
                        discard = len;
                    }
                }
            }
            s->used -= discard;
            if (s->used)
                memmove(s->in, s->in + discard, s->used);
        }
    }
}
void session_tick(session *s, uint64_t now) {
    if (now < s->deadline)
        return;
    if (s->phase == CFG_WAIT || (s->phase == CFG_WRITE && s->is_job)) {
        config_get(s, CFG_CHECK, now);
        return;
    }
    if (s->phase == DETAIL || s->phase == CFG_FRESH || s->phase == CFG_CHECK ||
        s->phase == CFG_WRITE) {
        done(s, s->phase == DETAIL && s->config_retries ? "CONFIG LIST" : "CONFIG FAILED");
    } else if (s->phase == DELAY)
        get(s, CHECK, now);
    else if (s->phase != IDLE && s->phase != OFFLINE && s->phase != STOPPED) {
        if (s->phase == GET_RULES)
            forget_rules(s);
        if (s->is_job) {
            if (s->phase == SETTING) {
                get(s, CHECK, now);
                return;
            }
            done(s, "UNCONFIRMED job timeout");
            return;
        }
        msg(s, "ERROR response timeout");
        session_stop(s);
    }
}
