#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define LIMIT_RULES 6
typedef struct {
    uint8_t when, lo, hi, days, port, seq;
} routine;
typedef struct {
    uint8_t version, zone, n;
    routine rows[LIMIT_RULES];
} plan;
typedef struct {
    plan cfg;
    uint8_t known, active, pending;
    uint64_t minute, deadline[LIMIT_RULES], last[3], cooldown[LIMIT_RULES];
} scheduler;
bool parse_plan(const char *text, plan *out);
void encode_plan(const plan *cfg, char out[79]);
bool plan_enabled(const plan *cfg);
void trigger(scheduler *s, int soc, int input, int output, uint64_t now);
void clock_tick(scheduler *s, uint64_t now, uint64_t unix_ms);
int dequeue_action(scheduler *s, uint64_t now);

#define BOOT_TRIGGER 7
#define PHONE_JOIN 8
#define PHONE_LEAVE 9
#define WIFI_NEAR 10
#define BLE_NEAR 11
#define BLE_GONE 12
#define WIFI_GONE 13
#define LIGHT_ACTION 9
static inline bool bluetooth_condition(unsigned t) { return t == BLE_NEAR || t == BLE_GONE; }
static inline bool named_condition(unsigned t) { return t >= WIFI_NEAR && t <= WIFI_GONE; }
typedef char ssid_list[LIMIT_RULES][33];
uint8_t match_names(const uint8_t *ad, size_t length, ssid_list names);
typedef struct {
    uint8_t nearby, misses[LIMIT_RULES];
} presence;
#define MAX_ATTEMPTS 11
#define RETRY_MS 10000ULL
typedef struct {
    uint64_t due[LIMIT_RULES];
    uint8_t tries[LIMIT_RULES], queued;
} jobs;
void jobs_event(jobs *j, const plan *p, unsigned event, uint64_t now);
void jobs_boot(jobs *j, const plan *p, uint64_t now);
void jobs_enqueue(jobs *j, const plan *p, int index, uint64_t now);
void jobs_cancel_port(jobs *j, const plan *p, uint8_t type, uint8_t seq);
int jobs_due(const jobs *j, uint64_t now);
bool jobs_finish(jobs *j, int index, bool matched, uint64_t now);
typedef struct {
    uint32_t id;
    uint32_t unix_s;
    routine action;
    uint8_t attempts, cause;
} failure;
#define HISTORY 16
typedef struct {
    uint32_t newest, acknowledged;
    failure events[HISTORY];
    char names[HISTORY][33];
} journal;
void record_failure(journal *book, routine r, uint32_t unix_s, uint8_t cause);
