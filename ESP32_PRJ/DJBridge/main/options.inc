/* Included by session.c. A write is scoped to one fresh GET, followed by
   per-key acknowledgements and a second GET. No raw settings cross the BLE UI. */
static uint32_t opt32(const uint8_t *p) { return u16(p) | ((uint32_t)u16(p + 2) << 16); }
static void set32(uint8_t *p, uint32_t n) {
    put16(p, n);
    put16(p + 2, n >> 16);
}
typedef struct {
    field key[34];
    uint64_t mask;
} config_map;
static bool options_parse(config_map *m, const uint8_t *p, size_t n, bool ack) {
    fields f;
    if (!keyed(p, n, &f, ack))
        return false;
    *m = (config_map){0};
    while (n) {
        unsigned id = p[0];
        size_t len = u16(p + 2);
        if (id < 34) {
            m->key[id] = (field){p + 4, len};
            m->mask |= 1ULL << id;
        }
        p += 4 + len;
        n -= 4 + len;
    }
    return true;
}
static void config_get(session *s, stage st, uint64_t now) {
    const uint8_t all[] = {0, 2, 5, 6, 12, 14, 21, 27, 30, 33, 1, 4, 10};
    uint8_t payload[32] = {0};
    size_t n = 1;
    for (size_t j = 0; j < sizeof all; j++) {
        uint8_t k = all[j];
        if (s->cfg == 0) {
            // Split basic properties, attached devices and expansion packs to
            // avoid a truncated configuration snapshot on larger stations.
            if (s->config_retries == 0 && (k == 1 || k == 4 || k == 10))
                continue;
            if (s->config_retries == 1 && k != 4 && k != 10 && k != 14)
                continue;
            if (s->config_retries == 2 && k != 1)
                continue;
        } else if (s->cfg >= 100000) {
            if (k != 10 && k != 14)
                continue;
        } else if (s->cfg <= 4) {
            if (k != 5 && k != 6)
                continue;
        } else if (s->cfg <= 6) {
            if (k != 14 && k != 27)
                continue;
        } else if (s->cfg == 7) {
            if (k != 14 && k != 30)
                continue;
        } else if (s->cfg == 8) {
            if (k != 33)
                continue;
        } else if (k != 12)
            continue;
        payload[n++] = k;
        payload[n++] = 16;
    }
    request(s, st, GET, payload, n, now);
    if (st == DETAIL)
        s->deadline = now + 2600;
}
bool session_details(session *s, unsigned id, unsigned value, uint64_t now) {
    if (s->phase != IDLE || (id > 11 && id < 100000) || id > 462556 ||
        (id && !s->published && !(s->is_job && id == 5)))
        return false;
    if (!id)
        s->light_available = false;
    s->cfg = id;
    s->config_retries = 0;
    s->value = value;
    s->expected_size = 0;
    s->ackmask = 0;
    s->cfg_stale = false;
    config_get(s, id ? CFG_FRESH : DETAIL, now);
    return true;
}
static bool config_rule(field f, unsigned bit) {
    bool a, b;
    if (!f.p || !rules(f.p, f.n, &a, &b))
        return false;
    uint8_t val[4] = {0};
    size_t count = (f.n - 2) / 2;
    for (size_t i = 0; i < count && i < 4; i++) {
        int h = hex_digit(f.p[2 + i * 2]), l = hex_digit(f.p[3 + i * 2]);
        if (h < 0 || l < 0)
            break;
        val[i] = h * 16 + l;
    }
    return bit < 16 && bit < u16(val) && (val[2 + bit / 8] & (1u << (bit % 8)));
}
static void printable_version(char out[17], const uint8_t *p) {
    strcpy(out, "-");
    for (int i = 0; i < 16 && p[i]; i++) {
        uint8_t c = p[i];
        if (!((c >= '0' && c <= '9') || c == '.' || c == '-' || c == 'V' || c == 'v')) {
            strcpy(out, "-");
            return;
        }
        out[i] = c;
        out[i + 1] = 0;
    }
}
static void describe(session *s, const config_map *m) {
    field x = m->key[0];
    if (x.n >= 46) {
        char a[17], b[17];
        printable_version(a, x.p + 7);
        printable_version(b, x.p + 24);
        msg(s, "INFO firmware=%s radio=%s capacity=%u cycles=%u charge=%u", a, b,
            (unsigned)opt32(x.p + 40), u16(x.p + 44), x.n >= 53 ? x.p[52] : 0);
    }
    if (m->key[2].n)
        msg(s, "INFO cloud=%u", m->key[2].p[0] != 0);
    if (m->key[21].n == 2)
        msg(s, "INFO zone=%d", (int16_t)u16(m->key[21].p));
    x = m->key[4];
    if (x.n % 33 == 0)
        for (unsigned j = 0; j < x.n / 33 && j < 8; j++) {
            const uint8_t *q = x.p + j * 33;
            char v[17];
            printable_version(v, q + 17);
            if (q[16] >= 1 && q[16] <= 5)
                msg(s, "INFO accessory%u=%u-%s", j, q[16], v);
        }
    x = m->key[1];
    for (unsigned i = 0; i < 8 && x.n >= 4; i++) {
        size_t n = u16(x.p + 2);
        if (n > x.n - 4)
            break;
        const uint8_t *q = x.p + 4;
        if (u16(x.p) == 0x100f && n >= 31 && opt32(q + 7) && u16(q + 1) <= 10000) {
            char v[17] = "-";
            if (n >= 50)
                printable_version(v, q + 34);
            msg(s, "PACK %u %u %u %u %d %s", q[0], u16(q + 1), (unsigned)opt32(q + 7),
                (unsigned)opt32(q + 11),
                (n >= 34 && q[33] >= 1 && q[33] <= 3) ? (int16_t)u16(q + 31) : 32767, v);
        }
        x.p += 4 + n;
        x.n -= 4 + n;
    }
}
static bool stage_record(session *s, unsigned key, const uint8_t *p, size_t n) {
    if (4 + n > sizeof s->expected - s->expected_size)
        return false;
    uint8_t *to = s->expected + s->expected_size;
    to[0] = key;
    to[1] = 16;
    put16(to + 2, n);
    memcpy(to + 4, p, n);
    s->expected_size += 4 + n;
    s->ackmask |= 1ULL << key;
    return true;
}
static bool valid_timeout(unsigned id, unsigned v) {
    return v == 0 || v == 1800 ||
           (id == 10 ? (v == 10 || v == 30 || v == 60 || v == 300)
                     : (v == 3600 || v == 10800 || v == 18000 || v == 43200));
}
/* id: 1/2 upper/lower charge, 3/4 reserve switch/level, 5/6 light mode/brightness,
   7 charge rate, 8 alarm, 9/10/11 station/display/AC timeouts. */
#include "accessory.inc"
static bool config_fields(session *s, const config_map *m, uint64_t now) {
    if (s->cfg >= 100000)
        return charger_fields(s, m, now);
    if (!s->cfg)
        charger_fields(s, m, now);
    unsigned id = s->cfg, v = s->value;
    field a = m->key[5], b = m->key[6], rule = m->key[14];
    uint8_t data[160];
    if ((!id || id <= 4) && a.n >= 24 && a.n <= sizeof data && (!b.p || (b.n >= 4 && b.n <= 64))) {
        unsigned hi = opt32(a.p), lo = opt32(a.p + 4), top = opt32(a.p + 8), dhi = opt32(a.p + 12),
                 dlo = opt32(a.p + 16), bottom = opt32(a.p + 20);
        bool valid = hi <= 100 && dhi <= 100 && lo <= top && top <= hi && dlo <= bottom &&
                     bottom <= dhi && bottom < top;
        if (valid) {
            bool reserve = b.p && b.p[0] == 1 && known(b.p[1]) && bottom + 5 <= top;
            if (!id) {
                msg(s, "OPT 1 %u %u %u", top, lo > bottom + 1 ? lo : bottom + 1, hi);
                msg(s, "OPT 2 %u %u %u", bottom, dlo, dhi < top - 1 ? dhi : top - 1);
                if (reserve) {
                    msg(s, "OPT 3 %u 1 2", b.p[1]);
                    msg(s, "OPT 4 %u %u %u", u16(b.p + 2), bottom + 5, top);
                }
            } else if (id <= 2) {
                if (id == 1)
                    top = v;
                else
                    bottom = v;
                if (top < lo || top > hi || bottom < dlo || bottom > dhi || bottom >= top ||
                    (b.p && bottom + 5 > top))
                    return false;
                memcpy(data, a.p, a.n);
                set32(data + (id == 1 ? 8 : 20), v);
                if (!stage_record(s, 5, data, a.n))
                    return false;
                if (b.p) {
                    memcpy(data, b.p, b.n);
                    unsigned pct = u16(data + 2);
                    if (pct < bottom + 5)
                        pct = bottom + 5;
                    if (pct > top)
                        pct = top;
                    put16(data + 2, pct);
                    return stage_record(s, 6, data, b.n);
                }
                return true;
            } else if (reserve) {
                memcpy(data, b.p, b.n);
                if (id == 3) {
                    if (v != 1 && v != 2)
                        return false;
                    data[1] = v;
                } else {
                    if (v < bottom + 5 || v > top)
                        return false;
                    put16(data + 2, v);
                }
                return stage_record(s, 6, data, b.n);
            }
        }
    }
    a = m->key[27];
    if ((!id || id == 5 || id == 6) && a.n == 4 && config_rule(rule, 7) && a.p[0] >= 1 &&
        a.p[0] <= 3 && a.p[2] < a.p[1] && a.p[1] <= 100 && a.p[3] >= a.p[2] && a.p[3] <= a.p[1]) {
        if (!id) {
            s->light_available = true;
            msg(s, "OPT 5 %u 1 3", a.p[0]);
            msg(s, "OPT 6 %u %u %u", a.p[3], a.p[2], a.p[1]);
        } else {
            memcpy(data, a.p, 4);
            if (id == 5) {
                if (v < 1 || v > 3)
                    return false;
                data[0] = v;
            } else {
                if (v < a.p[2] || v > a.p[1])
                    return false;
                data[0] = 2;
                data[3] = v;
            }
            return stage_record(s, 27, data, 4);
        }
    }
    a = m->key[30];
    if ((!id || id == 7) && a.n >= 20 && a.n <= 100 && !(a.n % 10) && config_rule(rule, 8)) {
        unsigned current = 0, selected = 0, match = 0;
        bool valid = true;
        char list[100] = {0};
        memcpy(data, a.p, a.n);
        for (size_t i = 0; i < a.n; i += 10) {
            const uint8_t *p = a.p + i;
            unsigned w = opt32(p + 5);
            if (u16(p) != 0x101f || u16(p + 2) != 6 || !known(p[9]) || w == 0 || w > 20000)
                valid = false;
            for (size_t j = 0; j < i; j += 10)
                if (a.p[j + 4] == p[4] || opt32(a.p + j + 5) == w)
                    valid = false;
            if (!valid)
                break;
            if (p[9] == 1) {
                selected++;
                current = w;
            }
            if (w == v)
                match++;
            data[i + 9] = w == v ? 1 : 2;
            size_t used = strlen(list);
            snprintf(list + used, sizeof list - used, " %u", w);
        }
        if (valid && selected == 1) {
            if (!id)
                msg(s, "OPT 7 %u%s", current, list);
            else
                return match == 1 && stage_record(s, 30, data, a.n);
        }
    }
    a = m->key[33];
    if ((!id || id == 8) && a.n == 3 && a.p[0] == 1 && known(a.p[1])) {
        if (!id) {
            msg(s, "OPT 8 %u 1 2", a.p[1]);
            msg(s, "INFO margin=%u", a.p[2]);
        } else {
            if (v != 1 && v != 2)
                return false;
            memcpy(data, a.p, 3);
            data[1] = v;
            return stage_record(s, 33, data, 3);
        }
    }
    a = m->key[12];
    if (a.n == 13 && (!id || id >= 9)) {
        if (!id) {
            msg(s, "INFO screen=%u", (unsigned)opt32(a.p + 4));
            if (s->model == 0x97)
                for (unsigned i = 0; i < 3; i++)
                    msg(s, "OPT %u %u 0 43200", 9 + i, (unsigned)opt32(a.p + 4 * i));
        } else if (s->model == 0x97 && valid_timeout(id, v)) {
            memcpy(data, a.p, 13);
            set32(data + 4 * (id - 9), v);
            return stage_record(s, 12, data, 13);
        }
    }
    return id == 0;
}
static bool same_settings(const session *s, const config_map *m) {
    size_t off = 0;
    while (off < s->expected_size) {
        const uint8_t *p = s->expected + off;
        size_t n = u16(p + 2);
        field x = m->key[*p];
        if (x.n != n || !x.p || memcmp(x.p, p + 4, n))
            return false;
        off += n + 4;
    }
    return s->expected_size > 0;
}
static void config_result(session *s, const uint8_t *p, size_t n, uint64_t now) {
    config_map m;
    if (s->phase == CFG_WRITE) {
        if (n >= 16 && u16(p + 2) == 16) {
            p += 16;
            n -= 16;
        } else if (n >= 20 && !opt32(p) && u16(p + 6) == 16) {
            p += 20;
            n -= 20;
        }
        uint64_t ack = s->ackmask | (1ULL << RULES);
        if (!s->is_job && (!options_parse(&m, p, n, true) || (m.mask & ack) != ack)) {
            done(s, "CONFIG FAILED");
            return;
        }
        config_get(s, CFG_CHECK, now);
        return;
    }
    fields f;
    if (!get_body(p, n, &f) || !options_parse(&m, p + 20, n - 20, false)) {
        done(s, s->phase == DETAIL && s->config_retries ? "CONFIG LIST" : "CONFIG FAILED");
        return;
    }
    if (!observe_rules(s, f.rules)) {
        done(s, "CONFIG FAILED");
        return;
    }
    if (!m.key[14].p && s->rules_known && s->opt_rule_len)
        m.key[14] = (field){s->opt_rules, s->opt_rule_len};
    if (s->phase == DETAIL) {
        describe(s, &m);
        config_fields(s, &m, now);
        if (s->config_retries < (s->model == 0x98 ? 1 : 2)) {
            s->config_retries++;
            config_get(s, DETAIL, now);
            return;
        }
        done(s, "CONFIG LIST");
        return;
    }
    if (s->phase == CFG_CHECK) {
        if (same_settings(s, &m)) {
            if (s->is_job)
                s->goal_verified = true;
            done(s, "CONFIG OK");
        } else if (s->config_retries++ < 3) {
            s->phase = CFG_WAIT;
            s->deadline = now + 1100;
        } else
            done(s, "CONFIG FAILED");
        return;
    }
    if (s->cfg_stale || !config_fields(s, &m, now) || !s->expected_size) {
        done(s, "CONFIG BLOCKED");
        return;
    }
    if (same_settings(s, &m)) {
        if (s->is_job)
            s->goal_verified = true;
        done(s, "CONFIG OK");
        return;
    }
    uint8_t buf[16 + 228 + 18] = {0, 0, 16, 0};
    uint64_t stamp = now + s->epoch_offset;
    for (int i = 0; i < 8; i++)
        buf[i + 4] = stamp >> (i * 8);
    memcpy(buf + 16, s->expected, s->expected_size);
    if (s->cfg >= 100000) {
        // SET nested tags identify the property, not the snapshot row index.
        for (size_t i = 20; i < 16 + s->expected_size;) {
            put16(buf + i, 10);
            i += 4 + u16(buf + i + 2);
        }
    }
    size_t pos = 16 + s->expected_size;
    memcpy(buf + pos, (uint8_t[]){14, 16, 14, 0, 12, 0}, 6);
    memcpy(buf + pos + 6,
           ((s->cfg >= 9 && s->cfg <= 11) || s->cfg / 100000 == 1) ? "1f00efffff7f"
                                                                   : "1e00efffff3f",
           12);
    request(s, CFG_WRITE, SET, buf, pos + 18, now);
}
