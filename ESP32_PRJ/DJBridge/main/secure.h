#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// BLE enrollment uses the same identity and authenticated channel as reconnects.
#define JOIN_SIZE 106
#define JOIN_WINDOW_MS 120000
bool link_join(const uint8_t challenge[16], const uint8_t *frame, size_t size,
               uint64_t uptime_ms, int rssi);
bool link_init(void);
void link_identity(uint8_t out[65]);
bool link_bind(const uint8_t peer[65]);
bool link_bound(void);
bool link_forget(void);
bool link_open(const uint8_t challenge[16], const uint8_t client[16]);
void link_close(void);
size_t link_read(const uint8_t *in, size_t n, uint8_t *out, size_t cap);
size_t link_write(const uint8_t *in, size_t n, uint8_t *out, size_t cap);

// A record belongs to the bound handset and one selected station.
typedef enum { PROFILE_EMPTY, PROFILE_READY, PROFILE_ERROR } profile_state;
profile_state profile_read(const char *address, char out[33]);
bool profile_save(const char *address, const char key[33]);
bool profile_drop(const char *address);

// Optional time network, scoped to the current paired identity.
typedef struct {
    uint8_t ssid[33], password[64];
} time_network;
typedef struct {
    uint8_t nonce[12], bytes[sizeof(time_network) + 16];
} time_blob;
bool seal_network(const time_network *net, time_blob *out);
bool open_network(const time_blob *in, time_network *net);
