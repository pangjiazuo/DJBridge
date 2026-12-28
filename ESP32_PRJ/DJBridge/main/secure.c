/* Crypto operations are performed by ESP-IDF's PSA Crypto provider. All
 * mutable channel state is confined to the application task. */
#include "secure.h"
#include "nvs.h"
#include "psa/crypto.h"
#include "session.h"
#include <string.h>
static nvs_handle_t storage;
static psa_key_id_t identity, rx, tx;
static uint8_t pub[65], remote[65];
static bool bound;
static uint32_t received, sent;

static bool agree(const uint8_t peer[65], uint8_t secret[32]) {
    size_t len = 0;
    return peer[0] == 4 &&
           psa_raw_key_agreement(PSA_ALG_ECDH, identity, peer, 65, secret, 32, &len) ==
               PSA_SUCCESS &&
           len == 32;
}
bool link_init(void) {
    if (psa_crypto_init() != PSA_SUCCESS ||
        nvs_open("pb_identity", NVS_READWRITE, &storage) != ESP_OK)
        return false;
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_algorithm(&a, PSA_ALG_ECDH);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_DERIVE | PSA_KEY_USAGE_EXPORT);
    uint8_t secret[32] = {0};
    size_t n = sizeof(secret);
    esp_err_t err = nvs_get_blob(storage, "local", secret, &n);
    bool ok = false;
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ok = psa_generate_key(&a, &identity) == PSA_SUCCESS &&
             psa_export_key(identity, secret, sizeof secret, &n) == PSA_SUCCESS &&
             n == sizeof secret && nvs_set_blob(storage, "local", secret, n) == ESP_OK &&
             nvs_commit(storage) == ESP_OK;
    } else if (err == ESP_OK && n == sizeof secret) {
        ok = psa_import_key(&a, secret, n, &identity) == PSA_SUCCESS;
    }
    erase_bytes(secret, sizeof secret);
    psa_reset_key_attributes(&a);
    if (!ok || psa_export_public_key(identity, pub, sizeof pub, &n) != PSA_SUCCESS ||
        n != sizeof pub)
        return false;
    n = sizeof remote;
    err = nvs_get_blob(storage, "peer", remote, &n);
    bound = err == ESP_OK && n == sizeof remote && remote[0] == 4;
    return bound || err == ESP_ERR_NVS_NOT_FOUND;
}
void link_identity(uint8_t out[65]) { memcpy(out, pub, 65); }
bool link_bound(void) { return bound; }
bool link_bind(const uint8_t peer[65]) {
    if (bound)
        return memcmp(remote, peer, 65) == 0;
    uint8_t secret[32];
    bool valid = memcmp(peer, pub, 65) != 0 && agree(peer, secret);
    erase_bytes(secret, sizeof secret);
    if (!valid || nvs_set_blob(storage, "peer", peer, 65) != ESP_OK ||
        nvs_commit(storage) != ESP_OK)
        return false;
    memcpy(remote, peer, 65);
    bound = true;
    return true;
}
bool link_forget(void) {
    if (!bound)
        return true;
    nvs_handle_t h;
    if (nvs_open("pb_station", NVS_READWRITE, &h) != ESP_OK)
        return false;
    bool cleared = nvs_erase_all(h) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (!cleared)
        return false;
    if (nvs_erase_key(storage, "peer") != ESP_OK || nvs_commit(storage) != ESP_OK)
        return false;
    link_close();
    bound = false;
    erase_bytes(remote, sizeof remote);
    return true;
}
void link_close(void) {
    if (rx)
        psa_destroy_key(rx);
    if (tx)
        psa_destroy_key(tx);
    rx = tx = 0;
    received = sent = 0;
}
static bool aes(psa_key_id_t *id, const uint8_t *key, psa_key_usage_t use) {
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&a, use);
    psa_set_key_algorithm(&a, PSA_ALG_GCM);
    psa_set_key_type(&a, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&a, 256);
    bool ok = psa_import_key(&a, key, 32, id) == PSA_SUCCESS;
    psa_reset_key_attributes(&a);
    return ok;
}
static bool open_peer(const uint8_t peer[65], const uint8_t challenge[16],
                      const uint8_t client[16]) {
    link_close();
    uint8_t salt[32], secret[32], keys[64];
    memcpy(salt, challenge, 16);
    memcpy(salt + 16, client, 16);
    static const uint8_t info[] = "PowerBridge/2";
    psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
    bool ok = agree(peer, secret) &&
              psa_key_derivation_setup(&op, PSA_ALG_HKDF(PSA_ALG_SHA_256)) == PSA_SUCCESS &&
              psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, salt,
                                             sizeof salt) == PSA_SUCCESS &&
              psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SECRET, secret,
                                             sizeof secret) == PSA_SUCCESS &&
              psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_INFO, info,
                                             sizeof info - 1) == PSA_SUCCESS &&
              psa_key_derivation_output_bytes(&op, keys, sizeof keys) == PSA_SUCCESS &&
              aes(&rx, keys, PSA_KEY_USAGE_DECRYPT) && aes(&tx, keys + 32, PSA_KEY_USAGE_ENCRYPT);
    psa_key_derivation_abort(&op);
    erase_bytes(secret, sizeof secret);
    erase_bytes(keys, sizeof keys);
    if (!ok)
        link_close();
    return ok;
}
bool link_open(const uint8_t challenge[16], const uint8_t client[16]) {
    if (!bound) {
        link_close();
        return false;
    }
    return open_peer(remote, challenge, client);
}

// JOIN | phone public key (65) | client random (16) | sealed "pair1" (21).
// Only persist after proof of possession against this connection's fresh challenge.
// Retrying with the original phone is safe even if its first acknowledgement was lost.
bool link_join(const uint8_t challenge[16], const uint8_t *frame, size_t size,
               uint64_t uptime_ms, int rssi) {
    if (size != JOIN_SIZE || memcmp(frame, "JOIN", 4))
        return false;
    const uint8_t *peer = frame + 4;
    if (bound ? memcmp(peer, remote, 65) != 0
              : uptime_ms >= JOIN_WINDOW_MS || rssi < -60 || rssi >= 0)
        return false;
    uint8_t proof[16] = {0};
    bool ok = memcmp(peer, pub, 65) != 0 && open_peer(peer, challenge, frame + 69) &&
              link_read(frame + 85, size - 85, proof, sizeof proof) == 5 &&
              memcmp(proof, "pair1", 5) == 0 && link_bind(peer);
    erase_bytes(proof, sizeof proof);
    if (!ok)
        link_close();
    return ok;
}
static void nonce(uint8_t iv[12], uint32_t value) {
    for (int i = 0; i < 4; i++)
        iv[11 - i] = (uint8_t)(value >> (8 * i));
}
size_t link_read(const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    if (!rx || received == UINT32_MAX || n <= 16 || n - 16 > cap)
        return 0;
    uint8_t iv[12] = {0};
    nonce(iv, received);
    size_t len = 0;
    if (psa_aead_decrypt(rx, PSA_ALG_GCM, iv, sizeof iv, NULL, 0, in, n, out, cap, &len) !=
        PSA_SUCCESS)
        return 0;
    received++;
    return len;
}
size_t link_write(const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    if (!tx || sent == UINT32_MAX || !n || n + 16 > cap)
        return 0;
    uint8_t iv[12] = {0};
    nonce(iv, sent);
    size_t len = 0;
    if (psa_aead_encrypt(tx, PSA_ALG_GCM, iv, sizeof iv, NULL, 0, in, n, out, cap, &len) !=
        PSA_SUCCESS)
        return 0;
    sent++;
    return len;
}

#include "mini.h"
// NVS commits one self-contained value. The address is never taken from an
// auth request. The caller supplies the selected scan result.
typedef struct {
    uint8_t version, nonce[12], sealed[32 + 16];
} station_record;
static bool profile_name(const char *address, char name[13]) {
    if (!mini_valid_address(address) || !bound)
        return false;
    size_t n = 0;
    for (int i = 0; i < 17; i++)
        if (address[i] != ':')
            name[n++] = address[i];
    name[n] = 0;
    return n == 12;
}
static bool profile_aes(psa_key_id_t *slot, const char *name, psa_key_usage_t usage) {
    static const uint8_t purpose[] = "PowerBridge/station/v1";
    uint8_t secret[32], material[32];
    psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
    bool ok = bound && agree(remote, secret) &&
              psa_key_derivation_setup(&op, PSA_ALG_HKDF(PSA_ALG_SHA_256)) == PSA_SUCCESS &&
              psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT,
                                             (const uint8_t *)name, 12) == PSA_SUCCESS &&
              psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SECRET, secret, 32) ==
                  PSA_SUCCESS &&
              psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_INFO, purpose,
                                             sizeof purpose - 1) == PSA_SUCCESS &&
              psa_key_derivation_output_bytes(&op, material, 32) == PSA_SUCCESS &&
              aes(slot, material, usage);
    psa_key_derivation_abort(&op);
    erase_bytes(secret, sizeof secret);
    erase_bytes(material, sizeof material);
    return ok;
}
profile_state profile_read(const char *address, char out[33]) {
    erase_bytes(out, 33);
    char name[13];
    if (!profile_name(address, name))
        return PROFILE_ERROR;
    nvs_handle_t h;
    esp_err_t err = nvs_open("pb_station", NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return PROFILE_EMPTY;
    if (err != ESP_OK)
        return PROFILE_ERROR;
    station_record r;
    size_t len = sizeof r;
    err = nvs_get_blob(h, name, &r, &len);
    nvs_close(h);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return PROFILE_EMPTY;
    if (err != ESP_OK || len != sizeof r || r.version != 1)
        return PROFILE_ERROR;
    psa_key_id_t slot = 0;
    bool ok =
        profile_aes(&slot, name, PSA_KEY_USAGE_DECRYPT) &&
        psa_aead_decrypt(slot, PSA_ALG_GCM, r.nonce, sizeof r.nonce, (const uint8_t *)name, 12,
                         r.sealed, sizeof r.sealed, (uint8_t *)out, 32, &len) == PSA_SUCCESS &&
        len == 32;
    if (slot)
        psa_destroy_key(slot);
    erase_bytes(&r, sizeof r);
    if (!ok)
        erase_bytes(out, 33);
    return ok ? PROFILE_READY : PROFILE_ERROR;
}
bool profile_save(const char *address, const char key[33]) {
    char name[13];
    if (!profile_name(address, name) || strlen(key) != 32 ||
        strspn(key, "0123456789abcdefABCDEF") != 32)
        return false;
    station_record r = {.version = 1};
    size_t len = 0;
    psa_key_id_t slot = 0;
    bool ok = profile_aes(&slot, name, PSA_KEY_USAGE_ENCRYPT) &&
              psa_generate_random(r.nonce, sizeof r.nonce) == PSA_SUCCESS &&
              psa_aead_encrypt(slot, PSA_ALG_GCM, r.nonce, sizeof r.nonce, (const uint8_t *)name,
                               12, (const uint8_t *)key, 32, r.sealed, sizeof r.sealed,
                               &len) == PSA_SUCCESS &&
              len == sizeof r.sealed;
    if (slot)
        psa_destroy_key(slot);
    nvs_handle_t h;
    if (ok && nvs_open("pb_station", NVS_READWRITE, &h) == ESP_OK) {
        ok = nvs_set_blob(h, name, &r, sizeof r) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    } else
        ok = false;
    erase_bytes(&r, sizeof r);
    char check[33];
    ok = ok && profile_read(address, check) == PROFILE_READY && !memcmp(check, key, 32);
    erase_bytes(check, sizeof check);
    return ok;
}
bool profile_drop(const char *address) {
    char name[13];
    if (!profile_name(address, name))
        return false;
    nvs_handle_t h;
    if (nvs_open("pb_station", NVS_READWRITE, &h) != ESP_OK)
        return false;
    esp_err_t err = nvs_erase_key(h, name);
    bool ok = (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    char check[33];
    ok = ok && profile_read(address, check) == PROFILE_EMPTY;
    erase_bytes(check, sizeof check);
    return ok;
}

static const char net_label[] = "clockwifi_v1";
bool seal_network(const time_network *net, time_blob *out) {
    psa_key_id_t k = 0;
    size_t n = 0;
    bool ok = profile_aes(&k, net_label, PSA_KEY_USAGE_ENCRYPT) &&
              psa_generate_random(out->nonce, sizeof out->nonce) == PSA_SUCCESS &&
              psa_aead_encrypt(k, PSA_ALG_GCM, out->nonce, sizeof out->nonce,
                               (const uint8_t *)net_label, 12, (const uint8_t *)net, sizeof *net,
                               out->bytes, sizeof out->bytes, &n) == PSA_SUCCESS &&
              n == sizeof out->bytes;
    if (k)
        psa_destroy_key(k);
    if (!ok)
        erase_bytes(out, sizeof *out);
    return ok;
}
bool open_network(const time_blob *in, time_network *net) {
    psa_key_id_t k = 0;
    size_t n = 0;
    bool ok = profile_aes(&k, net_label, PSA_KEY_USAGE_DECRYPT) &&
              psa_aead_decrypt(k, PSA_ALG_GCM, in->nonce, sizeof in->nonce,
                               (const uint8_t *)net_label, 12, in->bytes, sizeof in->bytes,
                               (uint8_t *)net, sizeof *net, &n) == PSA_SUCCESS &&
              n == sizeof *net && net->ssid[0] && !net->ssid[32] && !net->password[63] &&
              strlen((const char *)net->password) >= 8;
    if (k)
        psa_destroy_key(k);
    if (!ok)
        erase_bytes(net, sizeof *net);
    return ok;
}
