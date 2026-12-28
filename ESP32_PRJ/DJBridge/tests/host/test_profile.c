// Real PSA provider and production code, with a replaceable NVS backend.
// Run as two separate processes so no in-memory link state survives.
#include "nvs.h"
#include "secure.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
    unsigned ns;
    char name[16];
    size_t len;
    unsigned char data[96];
} item;
static item slots[8];
static bool disk_full;
esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *out) {
    (void)mode;
    *out = !strcmp(name, "pb_identity") ? 1 : 2;
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { (void)h; }
static item *lookup(unsigned h, const char *name) {
    for (size_t i = 0; i < 8; i++)
        if (slots[i].ns == h && !strcmp(name, slots[i].name))
            return slots + i;
    return NULL;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *name, const void *in, size_t n) {
    if (disk_full)
        return ESP_FAIL;
    assert(strlen(name) < 16 && n <= 96);
    item *i = lookup(h, name);
    for (int j = 0; j < 8 && !i; j++)
        if (!slots[j].ns)
            i = slots + j;
    assert(i);
    strcpy(i->name, name);
    i->len = n;
    i->ns = h;
    memcpy(i->data, in, n);
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *name, void *out, size_t *n) {
    item *i = lookup(h, name);
    if (!i)
        return ESP_ERR_NVS_NOT_FOUND;
    if (*n < i->len)
        return ESP_FAIL;
    *n = i->len;
    memcpy(out, i->data, *n);
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) {
    (void)h;
    return ESP_OK;
}
esp_err_t nvs_erase_all(nvs_handle_t h) {
    for (int i = 0; i < 8; i++)
        if (slots[i].ns == h)
            memset(&slots[i], 0, sizeof(item));
    return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char *name) {
    item *i = lookup(h, name);
    if (!i)
        return ESP_ERR_NVS_NOT_FOUND;
    memset(i, 0, sizeof(item));
    return ESP_OK;
}
// Host integration test: all identities are temporary. No radio or USB device is used.
static int test_join(void) {
    assert(link_init() && !link_bound());
    uint8_t pub[65], challenge[16] = {1}, frame[JOIN_SIZE], other[JOIN_SIZE], out[128];
    link_identity(pub);
    assert(fwrite(pub, 1, sizeof pub, stdout) == sizeof pub);
    fflush(stdout);
    assert(fread(frame, 1, sizeof frame, stdin) == sizeof frame);
    assert(fread(other, 1, sizeof other, stdin) == sizeof other);
    assert(!link_join(challenge, frame, sizeof frame - 1, 500, -40));
    assert(!link_join(challenge, frame, sizeof frame, JOIN_WINDOW_MS, -40));
    assert(!link_join(challenge, frame, sizeof frame, 500, -90));
    assert(!link_join(challenge, frame, sizeof frame, 500, 127));
    challenge[0] = 2;
    assert(!link_join(challenge, frame, sizeof frame, 500, -40));
    challenge[0] = 1;
    disk_full = true;
    assert(!link_join(challenge, frame, sizeof frame, 500, -40));
    disk_full = false;
    assert(!link_bound() && !lookup(1, "peer"));
    assert(link_join(challenge, frame, sizeof frame, 500, -40));
    assert(link_bound() && lookup(1, "peer"));
    const uint8_t ack[] = "PAIRED\nHELLO 5\n";
    size_t n = link_write(ack, sizeof ack - 1, out, sizeof out);
    assert(n == sizeof ack - 1 + 16 && fwrite(out, 1, n, stdout) == n);
    fflush(stdout);
    uint8_t cmd[20];
    assert(fread(cmd, 1, sizeof cmd, stdin) == sizeof cmd);
    assert(link_read(cmd, sizeof cmd, out, sizeof out) == 4 && !memcmp(out, "scan", 4));
    link_close();
    assert(!link_join(challenge, other, sizeof other, 600, -40));
    assert(!memcmp(lookup(1, "peer")->data, frame + 4, 65));
    challenge[0] = 3;
    assert(fread(frame, 1, sizeof frame, stdin) == sizeof frame);
    assert(link_join(challenge, frame, sizeof frame, JOIN_WINDOW_MS + 1, 127));
    assert(link_forget() && !link_bound());
    assert(link_join((uint8_t[16]){1}, other, sizeof other, 1500, -40));
    return 0;
}
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "pair-test")) return test_join();
    assert(argc == 3);
    const char *addr = "02:00:00:00:00:01", *addr2 = "02:00:00:00:00:02";
    char key[33] = {0}, other[33] = {0}, check[33];
    memset(key, 'a', 32);
    memset(other, 'b', 32);
    if (!strcmp(argv[1], "save")) {
        assert(link_init() && !link_bound());
        assert(!profile_save(addr, key));
        uint8_t phone[65];
        link_identity(phone);
        memset(slots, 0, sizeof slots);
        assert(link_init() && link_bind(phone));
        assert(profile_read(addr, check) == PROFILE_EMPTY);
        assert(profile_save(addr, key));
        assert(!profile_save("bad", key));
        assert(profile_save(addr2, other));
        assert(profile_read(addr, check) == PROFILE_READY && !strcmp(key, check));
        assert(profile_read(addr2, check) == PROFILE_READY && !strcmp(other, check));
        time_network net={.ssid="lab",.password="fictional-test-only"},readback;
        time_blob saved={0};
        assert(seal_network(&net,&saved)&&open_network(&saved,&readback));
        assert(!memcmp(&net,&readback,sizeof net));
        saved.bytes[60]^=1;
        assert(!open_network(&saved,&readback)&&!readback.password[0]);
        puts("PASS optional clock profile encrypted roundtrip and rejected corrupt record");
        disk_full = true;
        assert(!profile_save(addr, other));
        disk_full = false;
        assert(profile_read(addr, check) == PROFILE_READY && !strcmp(key, check));
        FILE *f = fopen(argv[2], "wb");
        assert(f && fwrite(slots, sizeof slots, 1, f) == 1);
        fclose(f);
        puts("PASS: bound board, station isolation, failed write preserves previous authorization");
    } else {
        FILE *f = fopen(argv[2], "rb");
        assert(f && fread(slots, sizeof slots, 1, f) == 1);
        fclose(f);
        assert(link_init() && link_bound());
        assert(profile_read(addr, check) == PROFILE_READY && !strcmp(check, key));
        assert(profile_drop(addr));
        assert(profile_read(addr, check) == PROFILE_EMPTY && !check[0]);
        assert(profile_read(addr2, check) == PROFILE_READY && !strcmp(check, other));
        assert(link_forget() && !link_bound() && !lookup(2, "020000000002"));
        puts("PASS: process restart/load, readback, per-device removal, unbind clears profiles");
    }
}
