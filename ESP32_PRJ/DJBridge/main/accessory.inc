/* Accessory settings are distinct from power switch rows. Never map a charger
 * by list index. Demand a current matching SDC attachment on this session. */
static bool attached(const session *s, uint8_t type, uint8_t seq, uint8_t acc, uint64_t now) {
    if (!s->attachment_time || now - s->attachment_time > 12000)
        return false;
    int count = 0;
    for (int i = 0; i < s->attachment_count; i++) {
        const uint8_t *a = s->attachments[i];
        if (a[0] == type && a[1] == seq) {
            if (a[2] != acc)
                return false;
            count++;
        }
    }
    return count == 1;
}
static bool charger_fields(session *s, const config_map *m, uint64_t now) {
    field f = m->key[10];
    uint8_t buf[160];
    if (!f.n || f.n > sizeof buf)
        return false;
    bool single = false;
    bool x, y, validRules = m->key[14].p && rules(m->key[14].p, m->key[14].n, &x, &y);
    if (validRules)
        single = config_rule(m->key[14], 0);
    unsigned target = s->cfg, goal = s->value, found = 0;
    uint8_t seen[2][32] = {{0}};
    memcpy(buf, f.p, f.n);
    for (size_t i = 0; i < f.n;) {
        if (f.n - i < 4)
            return false;
        size_t len = u16(buf + i + 2);
        if (len < 65 || len > f.n - i - 4)
            return false;
        uint8_t *p = buf + i + 4;
        i += 4 + len;
        unsigned type = p[0], seq = p[1], acc = p[2], mode = p[4];
        if (type != 5 && type != 6)
            return false;
        uint8_t *slot = &seen[type - 5][seq / 8], bit = 1u << (seq % 8);
        if (*slot & bit)
            return false;
        *slot |= bit;
        if ((acc != 1 && acc != 3 && acc != 4) || !known(p[3]) || mode < 1 || mode > 3 ||
            !attached(s, type, seq, acc, now))
            continue;
        unsigned base = acc * 100000 + type * 10000 + seq * 10;
        for (unsigned op = 0; op <= 6; op++) {
            unsigned id = base + op;
            if (target && target != id)
                continue;
            if (acc == 1 && op != 2)
                continue;
            if (acc != 1 && op && p[3] != 1)
                continue;
            unsigned lo = 1, hi = op == 0 ? 2 : 3, cur = p[op == 0 ? 3 : 4];
            if (op >= 2) {
                if (mode == 2 && op != 2 && op != 4)
                    continue;
                if (mode == 3 && op != 3 && op != 5)
                    continue;
                if (mode == 1 && op >= 4 && (!validRules || (single ? (op != 6) : (op == 6))))
                    continue;
                uint8_t *range = p + 5 + (op - 2) * 12;
                hi = opt32(range);
                lo = opt32(range + 4);
                cur = opt32(range + 8);
                if (!hi || hi > 20000 || lo > hi || cur > hi || cur < lo)
                    continue;
            }
            if (!target) {
                msg(s, "OPT %u %u %u %u", id, cur, lo, hi);
                continue;
            }
            if (goal < lo || goal > hi)
                return false;
            if (op < 2)
                p[op == 0 ? 3 : 4] = goal;
            else
                set32(p + 13 + (op - 2) * 12, goal);
            found++;
        }
    }
    return target && found == 1 && stage_record(s, 10, buf, f.n);
}
