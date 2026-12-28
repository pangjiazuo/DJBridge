#include "mini.h"
#include <ctype.h>
#include <string.h>

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }

/* Match a complete BLE AD element, never a substring of unrelated data.
 * Name-only detections are diagnostics, not permission to connect. */
uint8_t power_model(const uint8_t *p, size_t n) {
    uint8_t model = 0;
    while (p && n) {
        size_t size = *p++;
        n--;
        if (!size)
            break;
        if (size > n)
            return 0;
        if (size >= 5 && p[0] == 0xff && le16(p + 1) == 0x08aa) {
            if (model && model != p[3])
                return 0;
            model = p[3];
            if (model != 0x97 && model != 0x98 && model != 0x94 && model != 0x9e && model != 0x91)
                return 0;
        }
        p += size;
        n -= size;
    }
    return model;
}
mini_match_t mini_adv(const uint8_t *p, size_t n) {
    const char name[] = "Power1000Mini-";
    bool has_name = false, mini = false, different = false;
    if (!p)
        return MINI_OTHER;
    while (n > 0) {
        size_t size = *p++;
        --n;
        if (!size)
            break;
        if (size > n)
            return MINI_OTHER;
        const uint8_t *v = p + 1;
        size_t len = size - 1;
        if (p[0] == 0xff && len >= 4 && le16(v) == 0x08aa) {
            if (v[2] == 0x98)
                mini = true;
            else
                different = true;
        } else if ((p[0] == 0x08 || p[0] == 0x09) && len >= sizeof(name) - 1 &&
                   !memcmp(v, name, sizeof(name) - 1)) {
            has_name = true;
        }
        p += size;
        n -= size;
    }
    if (different)
        return MINI_OTHER;
    if (mini)
        return MINI_MODEL;
    return has_name ? MINI_NAME_ONLY : MINI_OTHER;
}

bool mini_valid_address(const char *s) {
    if (!s || strlen(s) != 17)
        return false;
    for (unsigned i = 0; i < 17; ++i) {
        if ((i % 3 == 2) ? s[i] != ':' : !isxdigit((unsigned char)s[i]))
            return false;
    }
    return true;
}

/* Nested per-port readings are optional. A malformed optional subtree must
 * never create a switch or invalidate a separate authenticated GET. */
static uint32_t le32(const uint8_t *p) { return le16(p) | ((uint32_t)le16(p + 2) << 16); }
static bool extra_meter(usb_meter *m, const uint8_t *p, size_t n, unsigned tag) {
    while (n) {
        if (n < 4)
            return false;
        unsigned t = le16(p), len = le16(p + 2);
        p += 4;
        n -= 4;
        if (len > n)
            return false;
        if (t == tag) {
            if (tag == 0x3038) {
                if (len < 17 || m->accessory || p[16] < 1 || p[16] > 5)
                    return false;
                m->accessory = p[16];
                if (!extra_meter(m, p + 17, len - 17, tag + 1))
                    return false;
            } else if (tag == 0x3039) {
                if (!extra_meter(m, p, len, tag + 1))
                    return false;
            } else {
                if (len < 13 || m->inputs == 3)
                    return false;
                if (p[0] >= 1 && p[0] <= 3) {
                    unsigned j = m->inputs++;
                    m->readings[j].form = p[0];
                    m->readings[j].out_w = le16(p + 1);
                    m->readings[j].in_w = le16(p + 3);
                    m->readings[j].out_cv = le32(p + 5);
                    m->readings[j].in_cv = le32(p + 9);
                }
            }
        }
        n -= len;
        p += len;
    }
    return true;
}
static bool parse_meters(const uint8_t *p, size_t n, uint16_t expected, mini_report_t *r) {
    while (n) {
        if (n < 4)
            return false;
        uint16_t tag = le16(p), size = le16(p + 2);
        n -= 4;
        p += 4;
        if (size > n)
            return false;
        if (tag == expected) {
            if (tag == 0x3034) {
                if (size < 7)
                    return false;
                if (p[1] >= 1 && p[1] <= 8) {
                    if (p[1] == 3 || p[1] == 4)
                        r->usb_count++;
                    if (r->meter_count >= 16)
                        return false;
                    usb_meter *m = &r->meters[r->meter_count++];
                    *m = (usb_meter){.type = p[1],
                                     .seq = p[0],
                                     .sw = p[2],
                                     .output_w = le16(p + 3),
                                     .input_w = le16(p + 5)};
                    if (size > 8 && !extra_meter(m, p + 8, size - 8, 0x3038)) {
                        m->accessory = 0;
                        m->inputs = 0;
                    }
                }
            } else {
                size_t skip = tag == 0x3032 ? 1 : 0;
                if (size < skip || !parse_meters(p + skip, size - skip, expected + 1, r))
                    return false;
            }
        }
        n -= size;
        p += size;
    }
    return true;
}

/* Independent implementation of the public telemetry field layout.
 * Reject truncated records, ambiguous duplicates, and implausible SOC.
 * Unknown tags are skipped. A missing reading is not a zero reading. */
bool mini_report61(const uint8_t *p, size_t n, mini_report_t *out) {
    if (!out)
        return false;
    *out = (mini_report_t){0};
    if (!p || n < 20 || le16(p + 2) != 16)
        return false;
    mini_report_t r = {0};
    p += 16;
    n -= 16;
    while (n) {
        if (n < 4)
            return false;
        uint16_t tag = le16(p), len = le16(p + 2);
        n -= 4;
        p += 4;
        if (len > n)
            return false;
        if (tag == 0x3020) {
            if (r.has_battery || len < 9)
                return false;
            r.soc_x100 = le16(p);
            if (r.soc_x100 > 10000)
                return false;
            r.minutes = le16(p + 2);
            r.time_type = p[4];
            r.runtime = le16(p + 7);
            if (len >= 12 && p[11] >= 1 && p[11] <= 3) {
                r.temp = (int16_t)le16(p + 9);
                r.temp_status = p[11];
            }
            if (len >= 13 && p[12] <= 2)
                r.primary = p[12];
            r.has_battery = true;
        } else if (tag == 0x3030) {
            if (r.has_power || len < 4)
                return false;
            r.output_w = le16(p);
            r.input_w = le16(p + 2);
            r.has_power = true;
            if (!parse_meters(p + 4, len - 4, 0x3031, &r))
                r.meter_count = r.usb_count = 0;
        }
        p += len;
        n -= len;
    }
    *out = r;
    return r.has_power || r.has_battery;
}
