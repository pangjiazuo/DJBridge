#include "routines.h"
/* All replies are synthetic. No serial, Bluetooth, network or real credentials. */
#include "mini.h"
#include "session.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static session s;
static uint8_t last[FRAME_MAX], sent_set[FRAME_MAX];
static size_t last_n, set_n;
static int writes, confirms, unconfirmed, live, acks;
static uint64_t now;
static bool accept = true;
static int verified;
static void on_verified(void) {
    assert(s.phase == VERIFY);
    verified++;
}
static bool tx(const uint8_t *b, size_t n) {
    assert(n >= 13 && n <= FRAME_MAX && b[4] == 2 && b[5] == 171 && b[9] == 90);
    if (!accept)
        return false;
    memcpy(last, b, n);
    last_n = n;
    if (b[10] == 0x63) {
        writes++;
        memcpy(sent_set, b, n);
        set_n = n;
    }
    if (b[10] == 0x62)
        acks++;
    return true;
}
static void log_line(const char *m) {
    if (!strncmp(m, "CONFIRMED ", 10))
        confirms++;
    if (!strncmp(m, "UNCONFIRMED", 11))
        unconfirmed++;
    if (!strncmp(m, "LIVE ", 5))
        live++;
    assert(!strstr(m, "aaaaaaaaaaaa"));
}
static void receive(uint16_t seq, uint8_t flags, uint8_t cmd, const uint8_t *p, size_t len) {
    uint8_t b[FRAME_MAX];
    size_t n = frame_encode(b, 0xab, 2, seq, flags, cmd, p, len);
    assert(n);
    for (size_t i = 0; i < n; i++)
        session_feed(&s, b + i, 1, now);
}
static void reply(uint8_t cmd, const uint8_t *p, size_t n) { receive(s.seq, 128, cmd, p, n); }
static void match(const uint8_t *buf, size_t n, const char *hex) {
    assert(n * 2 == strlen(hex));
    for (size_t i = 0; i < n; i++) {
        unsigned b;
        assert(sscanf(hex + i * 2, "%2x", &b) == 1);
        assert(b == buf[i]);
    }
}
static void start(void) {
    writes = confirms = unconfirmed = live = acks = 0;
    now = 0;
    accept = true;
    session_init(&s, tx, log_line);
    verified = 0;
    s.on_verified = on_verified;
    char credential[33] = {0};
    memset(credential, 'A', 32);
    assert(!session_start(&s, "short", 1800000000000ULL, now));
    assert(session_start(&s, credential, 1800000000000ULL, now));
    match(last, last_n, "550e046602ab0100205a6a00332a");
}
static void challenge(void) {
    uint8_t data[] = {0, 1, 2, 3, 4};
    reply(0x6a, data, sizeof data);
    assert(s.phase == VERIFY && last_n == 51 && last[11] == 1 && !memcmp(last + 12, data + 1, 4) &&
           !last[48]);
    for (int i = 0; i < 32; i++)
        assert(last[16 + i] == 'a' && !s.key[i]);
}
static void login(void) {
    start();
    challenge();
    uint8_t zero = 0;
    reply(0x6a, &zero, 1);
    assert(verified == 1);
    assert(s.phase == GET_PORTS && last[10] == 0x60 && last[12] == 13);
}
static void get_reply(uint8_t key, const uint8_t *p, size_t n) {
    uint8_t data[256] = {0, 0, 0, 0, 0, 0, 16};
    assert(n < 230);
    if (p) {
        data[20] = key;
        data[21] = 16;
        data[22] = n;
        memcpy(data + 24, p, n);
    }
    reply(0x60, data, p ? 24 + n : 20);
}
static uint8_t table[] = {16, 0, 3,    0,    2, 1, 1, 9, 0, 5, 0, 4,
                          0,  2, 0xca, 0xfe, 8, 0, 3, 0, 3, 2, 1};
static void ports(uint8_t sw) {
    uint8_t p[sizeof table];
    memcpy(p, table, sizeof p);
    p[13] = sw;
    get_reply(13, p, sizeof p);
}
static void rules_reply(bool offered, bool full) {
    uint8_t r[] = {12, 0, '1', 'e', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0'};
    if (offered)
        r[9] = '8';
    if (full)
        r[10] = '2';
    get_reply(14, r, sizeof r);
}
static void offered(void) {
    login();
    ports(2);
    rules_reply(true, false);
    assert(s.phase == IDLE && s.published && s.cap.rule11 && !s.cap.rule21);
}
static void set_start(bool full) {
    offered();
    session_set(&s, 4, 0, true, now);
    assert(s.phase == GET_PORTS && !writes);
    ports(2);
    rules_reply(true, full);
    assert(s.phase == SETTING && writes == 1 && !confirms);
    /* Golden independent vectors from ha-dji-power-ble 6e6f2fd, fictitious snapshot. */
    match(sent_set, set_n,
          full ? "554a04c602ab0700205a630000100000505c18a3010000000000000d1017000d0003000201010d000"
                 "500040001cafe0d0003000302010e100e000c00316530306566666666663366f924"
               : "553c04da02ab0700205a630000100000505c18a3010000000000000d1009000d000500040001cafe0"
                 "e100e000c00316530306566666666663366ef9a");
}
static void ack(int status) {
    uint8_t p[] = {13, 16, 4, 0, 0, 0, 0, 0, 14, 16, 4, 0, 0, 0, 0, 0};
    if (status > 0)
        p[12] = status;
    reply(0x63, p, status < 0 ? 8 : 16);
}
static void test_auth_and_stream(void) {
    start();
    uint8_t data[] = {0, 1, 2, 3, 4};
    receive(s.seq + 1, 128, 0x6a, data, 5);
    receive(s.seq, 128, 0x60, data, 5);
    receive(s.seq, 128 | 6, 0x6a, data, 5);
    uint8_t b[FRAME_MAX];
    size_t n = frame_encode(b, 0xab, 2, s.seq, 128, 0x6a, data, 5);
    b[n - 1] ^= 4;
    session_feed(&s, b, n, now);
    b[3] ^= 2;
    session_feed(&s, b, n, now);
    assert(s.phase == CHALLENGE);
    challenge();
    uint8_t bad = 3;
    reply(0x6a, &bad, 1);
    assert(s.phase == STOPPED && !writes && verified == 0);
    session_set(&s, 4, 0, true, now);
    assert(!writes);
    start();
    session_tick(&s, 5501);
    assert(s.phase == STOPPED && !s.key[5] && verified == 0);
    start();
    accept = false;
    reply(0x6a, data, 5);
    assert(s.phase == STOPPED);
    offered();
    uint8_t report[] = {0, 0, 16, 0, 0,  0,  0, 0, 0,  0, 0,  0,
                        0, 0, 0,  0, 48, 48, 4, 0, 15, 0, 10, 0};
    uint8_t both[FRAME_MAX * 2];
    n = frame_encode(both, 0xab, 2, 100, 0, 0x61, report, sizeof report);
    n += frame_encode(both + n, 0xab, 2, 101, 32, 0x62, report, 16);
    session_feed(&s, both, n, now);
    assert(live == 1 && acks == 1 && last[6] == 101 && last[8] == 128 && last[11] == 1);
    puts("PASS auth gating, failure, timeout, MTU rejection, fragment/CRC, coalesced push and ACK");
}
static void test_policy(void) {
    offered();
    session_set(&s, 1, 1, true, now);
    session_set(&s, 4, 1, true, now);
    assert(s.phase == IDLE && !writes);
    session_set(&s, 4, 0, true, now);
    ports(2);
    rules_reply(false, true);
    assert(!writes && s.phase == IDLE);
    offered();
    session_set(&s, 4, 0, true, now);
    ports(1);
    rules_reply(true, true);
    assert(!writes && s.phase == IDLE);
    login();
    ports(3);
    rules_reply(true, true);
    session_set(&s, 4, 0, true, now);
    assert(!writes && s.phase == IDLE);
    login();
    ports(1);
    get_reply(14, NULL, 0);
    assert(!s.published && s.phase == IDLE);
    uint8_t copy[sizeof table];
    memcpy(copy, table, sizeof table);
    copy[20] = 4;
    copy[21] = 0;
    login();
    get_reply(13, copy, sizeof copy);
    assert(!s.published && s.phase == IDLE);
    login();
    get_reply(13, table, sizeof table - 1);
    assert(!s.published && s.phase == IDLE);
    login();
    ports(2);
    uint8_t malformed[] = {4, 0, '1', 'e', '0', '0'};
    get_reply(14, malformed, sizeof malformed);
    assert(!s.published && !writes);
    login();
    ports(2);
    uint8_t push[34] = {0, 0, 16};
    uint8_t rule[] = {14,  16,  14,  0,   12,  0,   '1', 'e', '0',
                      '0', '0', '0', '0', '8', '0', '0', '0', '0'};
    memcpy(push + 16, rule, sizeof rule);
    receive(19, 32, 0x62, push, sizeof push);
    get_reply(14, NULL, 0);
    assert(s.published && s.cap.rule11);
    now = 323000;
    session_read(&s, now);
    ports(1);
    get_reply(14, NULL, 0);
    assert(s.published && s.cap.rule11 && s.cap.row[1].sw == 1);
    session_set(&s, 4, 0, true, now);
    ports(1);
    get_reply(14, NULL, 0);
    assert(!writes && s.goal_verified);
    session_read(&s, now);
    ports(1);
    get_reply(14, malformed, sizeof malformed);
    assert(!s.rules_known && !s.published);
    session_read(&s, now);
    ports(2);
    get_reply(14, NULL, 0);
    assert(!writes && !s.published);
    offered();
    session_read(&s, now);
    ports(2);
    get_reply(14, NULL, 0);
    assert(s.published && s.cap.rule11);
    session_read(&s, now);
    ports(2);
    rules_reply(false, false);
    assert(s.published && !s.cap.rule11);
    session_read(&s, now);
    ports(2);
    get_reply(14, NULL, 0);
    assert(s.published && !s.cap.rule11);
    puts("PASS rule 11, session-only masks, late refresh and invalidation, extensions, "
         "missing/duplicate rows, unsupported, no-op, wrong "
         "type");
}
static void test_write(void) {
    set_start(false);
    ack(-1);
    assert(unconfirmed == 1 && !confirms && writes == 1);
    set_start(true);
    ack(1);
    assert(unconfirmed == 1 && !confirms && writes == 1);
    set_start(false);
    ack(0);
    assert(s.phase == CHECK && !confirms);
    ports(2);
    assert(s.phase == DELAY);
    now += 2000;
    session_tick(&s, now);
    ports(1);
    assert(confirms == 1 && writes == 1 && s.phase == IDLE);
    set_start(true);
    ack(0);
    ports(1);
    assert(confirms == 1 && writes == 1);
    set_start(true);
    ack(0);
    get_reply(13, NULL, 0);
    assert(!confirms && unconfirmed == 1);
    set_start(true);
    session_stop(&s);
    session_tick(&s, 99999);
    assert(!confirms && writes == 1 && unconfirmed == 1);
    set_start(false);
    ack(0);
    for (int i = 0; i < 9; i++) {
        ports(2);
        now += 2000;
        session_tick(&s, now);
    }
    assert(writes == 1 && !confirms && unconfirmed == 1 && s.phase == IDLE);
    offered();
    session_set(&s, 3, 2, false, now);
    ports(2);
    rules_reply(true, false);
    assert(writes == 1 && last[35] == 3 && last[36] == 2 && last[37] == 2);
    ack(0);
    uint8_t off[sizeof table];
    memcpy(off, table, sizeof table);
    off[22] = 2;
    get_reply(13, off, sizeof off);
    assert(confirms == 1);
    puts("PASS rule 21 single/full golden frames, seq 0, A off, C on, ACK failures and fresh "
         "readback");
}
static void test_meters(void) {
    uint8_t data[] = {0,    0,    16,   0, 0,    0,    0,  0, 0,  0,    0,    0,
                      0,    0,    0,    0, 0x30, 0x30, 28, 0, 13, 0,    7,    0,
                      0x31, 0x30, 20,   0, 0x32, 0x30, 16, 0, 3,  0x33, 0x30, 11,
                      0,    0x34, 0x30, 7, 0,    1,    4,  1, 13, 0,    7,    0};
    mini_report_t r;
    assert(mini_report61(data, sizeof data, &r) && r.usb_count == 1);
    assert(r.meters[0].type == 4 && r.meters[0].seq == 1 && r.meters[0].output_w == 13 &&
           r.meters[0].input_w == 7);
    data[39] = 1;
    assert(mini_report61(data, sizeof data, &r) && r.usb_count == 0 && r.has_power);
    puts("PASS live USB meters independent of switch capability");
}
#include "extra.inc"
static void test_jobs(void) {
    offered();
    session_job(&s, 4, 0, true, now);
    ports(2);
    rules_reply(true, false);
    assert(writes == 1);
    ack(0);
    assert(!s.goal_verified);
    ports(2);
    assert(!s.goal_verified && s.phase == IDLE);
    now += 10000;
    session_job(&s, 4, 0, true, now);
    ports(1);
    rules_reply(true, false);
    assert(s.goal_verified && s.phase == IDLE && writes == 1);
    session_job(&s, 4, 0, true, now);
    assert(!s.goal_verified);
    ports(2);
    rules_reply(true, false);
    now += 6000;
    session_tick(&s, now);
    assert(s.phase == CHECK);
    ports(1);
    assert(s.goal_verified && writes == 2 && s.phase == IDLE);
    session_job(&s, 4, 0, true, now);
    ports(2);
    rules_reply(false, false);
    assert(!s.goal_verified && writes == 2);
    puts("PASS automation: readback required, lost ACK, retry without duplicate writes, capability "
         "change");
}
int main(void) {
    test_jobs();
    test_djbridge();
    test_meters();
    test_auth_and_stream();
    test_policy();
    test_write();
    return 0;
}
