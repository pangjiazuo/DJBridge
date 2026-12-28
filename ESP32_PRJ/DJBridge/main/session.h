#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FRAME_MAX 1023
#define ROW_MAX 64

typedef struct {
    uint8_t type, seq, sw;
    uint16_t pos, n;
} port_row;

typedef struct {
    uint8_t raw[FRAME_MAX];
    port_row row[ROW_MAX];
    size_t count;
    bool rule11, rule21;
} capabilities;

typedef enum {
    OFFLINE,
    CHALLENGE,
    VERIFY,
    GET_PORTS,
    GET_RULES,
    IDLE,
    DETAIL,
    CFG_FRESH,
    CFG_WRITE,
    CFG_CHECK,
    CFG_WAIT,
    SETTING,
    CHECK,
    DELAY,
    STOPPED
} stage;

typedef struct {
    /* All methods execute on the application task. send must copy synchronously. */
    bool (*send)(const uint8_t *, size_t);
    void (*log)(const char *);
    void (*on_verified)(void);
    stage phase;
    uint16_t seq;
    uint8_t in[FRAME_MAX], key[32];
    size_t used;
    capabilities cap;
    uint64_t deadline, epoch_offset;
    uint8_t kind, index, goal, retries;
    bool published, changed, rules_known, rule11, rule21;
    uint32_t port_reads, rule_omissions, invalid_tables;
    unsigned cfg;
    uint64_t attachment_time;
    uint8_t attachment_count, attachments[16][3];
    uint8_t config_retries, opt_rules[80], opt_rule_len;

    uint32_t value;
    uint64_t ackmask;
    uint8_t expected[228];
    size_t expected_size;
    uint8_t model;
    void (*report)(int soc, int input, int output, uint64_t now);
    bool cfg_stale;
    bool is_job, goal_verified, light_available;
    void (*timestamp)(uint64_t epoch, uint64_t now);
} session;

void erase_bytes(void *data, size_t n);
void session_init(session *s, bool (*send)(const uint8_t *, size_t), void (*log)(const char *));
void session_stop(session *s);
bool session_start(session *s, const char *key, uint64_t epoch_ms, uint64_t now);
bool session_details(session *s, unsigned field, unsigned value, uint64_t now);
const char *port_token(uint8_t t);
bool port_eligible(const capabilities *c, uint8_t t);
void session_read(session *s, uint64_t now);
void session_job(session *s, uint8_t type, uint8_t seq, bool on, uint64_t now);
void session_set(session *s, uint8_t type, uint8_t seq, bool on, uint64_t now);
void session_feed(session *s, const uint8_t *data, size_t len, uint64_t now);
void session_tick(session *s, uint64_t now);
size_t frame_encode(uint8_t out[FRAME_MAX], uint8_t src, uint8_t dst, uint16_t seq, uint8_t flags,
                    uint8_t command, const uint8_t *payload, size_t n);
