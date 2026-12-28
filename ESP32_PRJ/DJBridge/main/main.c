/* Power Mini Bridge: station central + authenticated phone peripheral. */
#include "boardlog.h"
#include "driver/usb_serial_jtag.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "mini.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "session.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define ATT_MAX 247
#define NO_LINK 0xffff
static session client;
static uint64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static board_ring journal_log;
static board_snapshot log_export;
static unsigned logged_phone;
#define BOARD_NOTE(code, a, b) board_add(&journal_log, now_ms(), code, a, b)
typedef enum { EV_SYNC, EV_SCAN_END, EV_READY, EV_RX, EV_CMD, EV_SENT } event_type;
typedef struct {
    event_type type;
    uint16_t len;
    uint32_t token;
    uint8_t challenge[16];
    uint8_t data[ATT_MAX];
} event;
static QueueHandle_t q;
static atomic_bool failed;
static atomic_uint conn = NO_LINK;
static uint8_t own_type;
/* C3 peripheral. Station and phone handles use different GAP callbacks. */
#include "esp_random.h"
#include "esp_system.h"
#include "secure.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static atomic_uint mobile = NO_LINK;
static atomic_bool subscribed_phone, keep_alive;
static atomic_uint generation, verified, expiry;
static uint8_t banner[20] = {'M', 'B', '/', '2'};
static uint32_t attempted;
static unsigned scans;
static unsigned seen;
static atomic_uint connections;
static uint16_t outbound;
static char bridge_name[24];
static const ble_uuid128_t service_id = BLE_UUID128_INIT(
    0x01, 0xa0, 0x08, 0x1e, 0x42, 0x7a, 0xb1, 0xb8, 0xfd, 0x41, 0x24, 0x39, 0x11, 0x02, 0x59, 0xc3);
static const ble_uuid128_t command_id = BLE_UUID128_INIT(
    0x02, 0xa0, 0x08, 0x1e, 0x42, 0x7a, 0xb1, 0xb8, 0xfd, 0x41, 0x24, 0x39, 0x11, 0x02, 0x59, 0xc3);
static const ble_uuid128_t event_id = BLE_UUID128_INIT(
    0x03, 0xa0, 0x08, 0x1e, 0x42, 0x7a, 0xb1, 0xb8, 0xfd, 0x41, 0x24, 0x39, 0x11, 0x02, 0x59, 0xc3);

static const ble_uuid128_t enrollment_id = BLE_UUID128_INIT(
    0x04, 0xa0, 0x08, 0x1e, 0x42, 0x7a, 0xb1, 0xb8, 0xfd, 0x41, 0x24, 0x39, 0x11, 0x02, 0x59, 0xc3);
// Immutable after initialization. The NimBLE task never accesses PSA keys or NVS.
static uint8_t board_public[65];
static atomic_bool claimed;
static int enrollment_access(uint16_t h, uint16_t handle, struct ble_gatt_access_ctxt *ctxt,
                             void *arg) {
    if (h != atomic_load(&mobile) || ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR)
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    uint8_t offer[70] = {'D', 'J', '/', '1'};
    offer[4] = atomic_load(&claimed) ? 1 : now_ms() >= JOIN_WINDOW_MS ? 2 : 0;
    memcpy(offer + 5, board_public, 65);
    return os_mbuf_append(ctxt->om, offer, sizeof offer) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}

static bool trusted(uint16_t h) {
    unsigned v = atomic_load(&verified);
    return v && v == atomic_load(&generation) && h != NO_LINK && h == atomic_load(&mobile);
}
/* Expose only the per-connection challenge and authenticated ciphertext.
 * Never execute raw GATT bytes as console commands. */
static int phone_access(uint16_t h, uint16_t handle, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    if (h != atomic_load(&mobile))
        return BLE_ATT_ERR_UNLIKELY;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR)
        return os_mbuf_append(ctxt->om, banner, sizeof banner) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR || !atomic_load(&subscribed_phone))
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    size_t n = OS_MBUF_PKTLEN(ctxt->om);
    if (n <= 16 || n > 165)
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    event e = {.type = EV_CMD, .len = n, .token = atomic_load(&generation)};
    memcpy(e.challenge, banner + 4, 16);
    if (os_mbuf_copydata(ctxt->om, 0, n, e.data))
        return BLE_ATT_ERR_UNLIKELY;
    return xQueueSend(q, &e, 0) == pdTRUE ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}
static const struct ble_gatt_svc_def services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &service_id.u,
     .characteristics =
         (struct ble_gatt_chr_def[]){
             {.uuid = &command_id.u, .access_cb = phone_access, .flags = BLE_GATT_CHR_F_WRITE},
             {.uuid = &event_id.u,
              .access_cb = phone_access,
              .val_handle = &outbound,
              .flags = BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ},
             {.uuid = &enrollment_id.u, .access_cb = enrollment_access, .flags = BLE_GATT_CHR_F_READ},
             {0}}},
    {0}};
static void usb_line(const char *text) {
    char b[200];
    int n = snprintf(b, sizeof b, "MINI %s\r\n", text);
    if (n > 0 && n < sizeof b)
        usb_serial_jtag_write_bytes(b, n, pdMS_TO_TICKS(20));
}
// Batch consecutive status lines into bounded authenticated records.
static uint8_t phone_out[6144];
static size_t output_len;
static uint64_t next_delivery;
static uint32_t output_gen;
static void line(const char *text) {
    unsigned h = atomic_load(&mobile);
    if (h == NO_LINK) {
        if (atomic_load(&conn) == NO_LINK && strncmp(text, "DLOG ", 5) &&
            strncmp(text, "RADIO ", 6) && strncmp(text, "WNAME ", 6) && strncmp(text, "FAULT ", 6))
            usb_line(text);
        return;
    }
    if (!atomic_load(&subscribed_phone) || !trusted(h))
        return;
    uint32_t g = atomic_load(&generation);
    if (g != output_gen) {
        output_len = 0;
        output_gen = g;
    }
    size_t n = strlen(text);
    if (!n || n > 177 || output_len + n + 1 > sizeof phone_out) {
        atomic_store(&failed, true);
        return;
    }
    memcpy(phone_out + output_len, text, n);
    output_len += n;
    phone_out[output_len++] = '\n';
}
// No USB fallback. Stop sending a snapshot when its authenticated session ends.
static void stream_board_log(void) {
    unsigned h = atomic_load(&mobile);
    unsigned owner = trusted(h) ? atomic_load(&verified) : 0;
    if (logged_phone && logged_phone != owner) {
        BOARD_NOTE(BL_PHONE_OFF, 0, 0);
        logged_phone = 0;
    }
    if (!log_export.active)
        return;
    if (!owner || log_export.owner != owner) {
        log_export.active = false;
        return;
    }
    char row[96];
    for (int i = 0; i < 5 && output_len < 384 && trusted(h) && board_next(&log_export, owner, row);
         i++)
        line(row);
}
static void deliver(uint64_t now) {
    if (!output_len || now < next_delivery)
        return;
    uint16_t h = atomic_load(&mobile);
    if (output_gen != atomic_load(&generation) || !trusted(h) || !atomic_load(&subscribed_phone)) {
        output_len = 0;
        return;
    }
    int mtu = (int)ble_att_mtu(h) - 19;
    if (mtu < 20) {
        atomic_store(&failed, true);
        return;
    }
    size_t n = output_len < (size_t)mtu ? output_len : (size_t)mtu;
    if (n > ATT_MAX - 16)
        n = ATT_MAX - 16;
    uint8_t sealed[ATT_MAX];
    size_t total = link_write(phone_out, n, sealed, sizeof sealed);
    struct os_mbuf *om = total ? ble_hs_mbuf_from_flat(sealed, total) : NULL;
    if (!om || ble_gatts_notify_custom(h, outbound, om)) {
        if (trusted(h))
            ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
        output_len = 0;
        return;
    }
    output_len -= n;
    memmove(phone_out, phone_out + n, output_len);
    next_delivery = now + 9;
}
static int mobile_gap(struct ble_gap_event *e, void *arg);
static void advertise(void) {
    struct ble_hs_adv_fields a = {0}, s = {0};
    a.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    a.uuids128 = (ble_uuid128_t *)&service_id;
    a.num_uuids128 = 1;
    a.uuids128_is_complete = 1;
    s.name = (uint8_t *)bridge_name;
    s.name_len = strlen(bridge_name);
    s.name_is_complete = 1;
    struct ble_gap_adv_params params = {.conn_mode = BLE_GAP_CONN_MODE_UND,
                                        .disc_mode = BLE_GAP_DISC_MODE_GEN,
                                        .itvl_min = 320,
                                        .itvl_max = 384};
    if (ble_gap_adv_set_fields(&a) || ble_gap_adv_rsp_set_fields(&s) ||
        ble_gap_adv_start(own_type, NULL, BLE_HS_FOREVER, &params, mobile_gap, NULL))
        usb_line("ERROR advertising");
    else
        usb_line(bridge_name);
}
static int mobile_gap(struct ble_gap_event *e, void *arg) {
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status) {
            advertise();
            break;
        }
        atomic_fetch_add(&connections, 1);
        atomic_fetch_add(&generation, 1);
        atomic_store(&verified, 0);
        atomic_store(&subscribed_phone, false);
        esp_fill_random(banner + 4, 16);
        atomic_store(&expiry, (uint32_t)now_ms() + 12000);
        atomic_store(&mobile, e->connect.conn_handle);
        usb_line("PHONE LINK");
        break;
    case BLE_GAP_EVENT_DISCONNECT: {
        bool was_trusted = atomic_exchange(&verified, 0) != 0;
        atomic_store(&mobile, NO_LINK);
        atomic_store(&subscribed_phone, false);
        usb_line("PHONE OFF");
        if ((was_trusted || atomic_load(&conn) != NO_LINK) && !atomic_load(&keep_alive))
            atomic_store(&failed, true);
        else
            advertise();
        break;
    }
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (e->subscribe.attr_handle == outbound)
            atomic_store(&subscribed_phone, e->subscribe.cur_notify);
        break;
    }
    return 0;
}
static void phone_init(void) {
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_ERROR_CHECK(ble_gatts_count_cfg(services));
    ESP_ERROR_CHECK(ble_gatts_add_svcs(services));
}
static bool radio_check, ble_check;
static void engine_status(void);
static bool maintenance(const char *cmd) {
    if (!strcmp(cmd, "ble-check")) {
        ble_check = true;
        return true;
    }
    if (!strcmp(cmd, "wifi-check")) {
        radio_check = true;
        return true;
    }
    if (!strcmp(cmd, "status")) {
        engine_status();
        return true;
    }
    if (!strcmp(cmd, "diag")) {
        char buf[170];
        snprintf(buf, sizeof buf,
                 "BRIDGE v%s %s adv=%u phone=%u secure=%u station=%u bound=%u links=%u scans=%u "
                 "found=%u",
                 esp_app_get_description()->version, bridge_name, ble_gap_adv_active(),
                 atomic_load(&mobile) != NO_LINK, trusted(atomic_load(&mobile)),
                 atomic_load(&conn) != NO_LINK, link_bound(), (unsigned)atomic_load(&connections),
                 scans, seen);
        usb_line(buf);
    } else
        return false;
    return true;
}
static void post(event *e) {
    if (xQueueSend(q, e, 0) != pdTRUE)
        atomic_store(&failed, true);
}
static void signal_event(event_type t) {
    event e = {.type = t};
    post(&e);
}
static void fail(const char *why) {
    if (!atomic_exchange(&failed, true) && !atomic_load(&keep_alive))
        line(why);
}
static int gap_event(struct ble_gap_event *e, void *arg);

typedef struct {
    uint16_t service, rx, tx, start, end, notify_handle, write_handle, last_rx, cccd;
    bool duplicate;
} profile;
static profile profiles[] = {{.service = 0xa002, .rx = 0xc305, .tx = 0xc304},
                             {.service = 0xfff0, .rx = 0xfff4, .tx = 0xfff5}};
static profile *chosen;
static size_t next_profile;
static void probe_next(uint16_t h);
static bool same_uuid(const ble_uuid_t *u, uint16_t code) {
    if (u->type == BLE_UUID_TYPE_16)
        return ble_uuid_u16(u) == code;
    if (u->type != BLE_UUID_TYPE_128)
        return false;
    char actual[BLE_UUID_STR_LEN], expected[BLE_UUID_STR_LEN];
    snprintf(expected, sizeof expected, "0000%04x-0000-1000-8000-00805f9b34fb", (unsigned)code);
    ble_uuid_to_str(u, actual);
    return !strcasecmp(actual, expected);
}
static int subscribed(uint16_t h, const struct ble_gatt_error *err, struct ble_gatt_attr *attr,
                      void *arg) {
    if (err->status)
        fail("ERROR subscribe");
    else
        signal_event(EV_READY);
    return 0;
}
static int descriptor(uint16_t h, const struct ble_gatt_error *err, uint16_t chr,
                      const struct ble_gatt_dsc *d, void *arg) {
    profile *p = arg;
    if (err->status == BLE_HS_EDONE) {
        if (!p->cccd || p->duplicate) {
            probe_next(h);
            return 0;
        }
        chosen = p;
        const uint8_t on[] = {1, 0};
        if (ble_gattc_write_flat(h, p->cccd, on, 2, subscribed, NULL))
            fail("ERROR subscribe request");
    } else if (err->status || !d)
        fail("ERROR descriptor discovery");
    else if (chr == p->notify_handle && same_uuid(&d->uuid.u, 0x2902)) {
        if (p->cccd)
            p->duplicate = true;
        p->cccd = d->handle;
    }
    return 0;
}
static int characteristic(uint16_t h, const struct ble_gatt_error *err,
                          const struct ble_gatt_chr *ch, void *arg) {
    profile *p = arg;
    if (err->status == BLE_HS_EDONE) {
        if (p->duplicate || !p->notify_handle || !p->write_handle ||
            p->last_rx <= p->notify_handle) {
            probe_next(h);
            return 0;
        }
        if (ble_gattc_disc_all_dscs(h, p->notify_handle, p->last_rx, descriptor, p))
            fail("ERROR descriptor request");
    } else if (err->status || !ch)
        fail("ERROR characteristic discovery");
    else {
        if (p->notify_handle && ch->def_handle > p->notify_handle && ch->def_handle <= p->last_rx)
            p->last_rx = ch->def_handle - 1;
        if (same_uuid(&ch->uuid.u, p->rx) && (ch->properties & BLE_GATT_CHR_PROP_NOTIFY)) {
            if (p->notify_handle)
                p->duplicate = true;
            p->notify_handle = ch->val_handle;
            p->last_rx = p->end;
        }
        if (same_uuid(&ch->uuid.u, p->tx) && (ch->properties & BLE_GATT_CHR_PROP_WRITE)) {
            if (p->write_handle)
                p->duplicate = true;
            p->write_handle = ch->val_handle;
        }
    }
    return 0;
}
static void probe_next(uint16_t h) {
    while (next_profile < 2) {
        profile *p = &profiles[next_profile++];
        if (p->start && !p->duplicate &&
            !ble_gattc_disc_all_chrs(h, p->start, p->end, characteristic, p))
            return;
    }
    fail("ERROR no supported GATT profile");
}
static int service(uint16_t h, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc,
                   void *arg) {
    if (err->status == BLE_HS_EDONE)
        probe_next(h);
    else if (err->status || !svc)
        fail("ERROR service discovery");
    else
        for (int i = 0; i < 2; i++) {
            profile *p = &profiles[i];
            if (!same_uuid(&svc->uuid.u, p->service))
                continue;
            if (p->start)
                p->duplicate = true;
            p->start = svc->start_handle;
            p->end = svc->end_handle;
        }
    return 0;
}
static int mtu_done(uint16_t h, const struct ble_gatt_error *err, uint16_t mtu, void *arg) {
    if (err->status || mtu < 54)
        fail("ERROR negotiated MTU below 54 or exchange failed");
    else if (ble_gattc_disc_all_svcs(h, service, NULL))
        fail("ERROR service request");
    return 0;
}
static struct {
    ble_addr_t addr;
    char mac[18];
    uint8_t model;
    bool ambiguous;
} found[12];
static size_t count;
static void candidate(const struct ble_gap_disc_desc *d) {
    uint8_t model = power_model(d->data, d->length_data);
    if (!model)
        return;
    const uint8_t *a = d->addr.val;
    for (size_t i = 0; i < count; i++) {
        if (memcmp(found[i].addr.val, a, 6))
            continue;
        if (found[i].addr.type != d->addr.type || found[i].model != model)
            found[i].ambiguous = true;
        return;
    }
    if (count == 12)
        return;
    found[count].model = model;
    found[count].addr = d->addr;
    snprintf(found[count].mac, 18, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1],
             a[0]);
    count++;
}
static int gap_event(struct ble_gap_event *e, void *arg) {
    switch (e->type) {
    case BLE_GAP_EVENT_DISC:
        candidate(&e->disc);
        break;
    case BLE_GAP_EVENT_DISC_COMPLETE:
        signal_event(EV_SCAN_END);
        break;
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status)
            fail("ERROR BLE connection");
        else {
            atomic_store(&conn, e->connect.conn_handle);
            if (ble_gattc_exchange_mtu(e->connect.conn_handle, mtu_done, NULL))
                fail("ERROR MTU request");
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        atomic_store(&conn, NO_LINK);
        fail(atomic_load(&keep_alive) ? "STATION LOST" : "DISCONNECTED");
        break;
    case BLE_GAP_EVENT_NOTIFY_RX: {
        if (!chosen || e->notify_rx.attr_handle != chosen->notify_handle ||
            e->notify_rx.conn_handle != atomic_load(&conn))
            break;
        event ev = {.type = EV_RX, .len = OS_MBUF_PKTLEN(e->notify_rx.om)};
        if (ev.len > sizeof ev.data || os_mbuf_copydata(e->notify_rx.om, 0, ev.len, ev.data))
            fail("ERROR receive buffer");
        else
            post(&ev);
        break;
    }
    }
    return 0;
}
static void synced(void) {
    if (ble_hs_util_ensure_addr(0) || ble_hs_id_infer_auto(0, &own_type))
        fail("ERROR local address");
    else {
        uint8_t a[6] = {0};
        ble_hs_id_copy_addr(own_type, a, NULL);
        snprintf(bridge_name, sizeof bridge_name, "DJBridge-%02X%02X", a[1], a[0]);
        ble_svc_gap_device_name_set(bridge_name);
        signal_event(EV_SYNC);
    }
}
static void reset_cb(int reason) { fail("ERROR host reset"); }
static void host_task(void *arg) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* Copy frames here, release the copy once NimBLE owns its own buffer.
 * No request is ever split into multiple unrelated ATT writes. */
typedef struct {
    uint8_t data[ATT_MAX];
    size_t n;
} item;
static item tx[8];
static size_t head, pending;
static bool busy;
static uint64_t write_deadline;
static int written(uint16_t h, const struct ble_gatt_error *err, struct ble_gatt_attr *attr,
                   void *arg) {
    if (err->status)
        fail("ERROR ATT write");
    else
        signal_event(EV_SENT);
    return 0;
}
static bool pump(void) {
    if (busy || !pending)
        return true;
    item *v = &tx[head];
    if (atomic_load(&failed) || ble_gattc_write_flat(atomic_load(&conn), chosen->write_handle,
                                                     v->data, v->n, written, NULL))
        return false;
    erase_bytes(v, sizeof *v);
    head = (head + 1) % 8;
    pending--;
    busy = true;
    write_deadline = now_ms() + 4000;
    return true;
}
static bool send_bytes(const uint8_t *p, size_t n) {
    uint16_t h = atomic_load(&conn);
    if (atomic_load(&failed) || h == NO_LINK || !chosen || pending == 8 || n > ATT_MAX ||
        n + 3 > ble_att_mtu(h))
        return false;
    item *v = &tx[(head + pending) % 8];
    memcpy(v->data, p, n);
    v->n = n;
    pending++;
    return pump();
}
enum mode { BOOT, WAIT, SCANNING, LISTED, LINKING, ONLINE };
static enum mode mode = BOOT;
static uint64_t limit;
static char station[18], pending_key[33];

#include "automation.inc"
#include "listing.inc"
#include "nettime.inc"

#include "nearby.inc"
static bool internal, auth_rejected, reauthorize;
static void engine_status(void) {
    char caps[120];
    unsigned drafts = 0;
    for (int i = 0; i < autom.cfg.n; i++)
        if (bluetooth_condition(autom.cfg.rows[i].when) && !networks[i][0])
            drafts++;
    snprintf(caps, sizeof caps,
             "SURVEY done=%u errors=%u drafts=%u light=%u wifi=%u stop=%u sleep=%u dfs=%u", surveys,
             survey_errors, drafts, client.light_available, atomic_load(&wifi_up),
             atomic_load(&wifi_off_events), CONFIG_BT_CTRL_SLEEP_MODE_EFF, CONFIG_PM_DFS_INIT_AUTO);
    usb_line(caps);
    snprintf(caps, sizeof caps, "CAP known=%u published=%u count=%u reads=%u omitted=%u invalid=%u",
             client.rules_known, client.published, (unsigned)client.cap.count,
             (unsigned)client.port_reads, (unsigned)client.rule_omissions,
             (unsigned)client.invalid_tables);
    usb_line(caps);
    char b[130];
    snprintf(b, sizeof b,
             "ENGINE active=%u rules=%u clock=%u failures=%u queue=%u verified=%u misses=%u",
             atomic_load(&keep_alive), autom.cfg.n, time_source, (unsigned)history.newest,
             work.queued, job_matches, job_misses);
    usb_line(b);
}
static void attached(void) {
    char txt[64];
    snprintf(txt, sizeof txt, "ATTACHED5 %s %02X", station, client.model);
    line(txt);
}
static void station_line(const char *msg) {
    if (!strncmp(msg, "CAPS ", 5))
        BOARD_NOTE(BL_PORTS, client.cap.count, client.invalid_tables);
    else if (!strncmp(msg, "CONFIRMED ", 10) || !strncmp(msg, "ALREADY ", 8))
        BOARD_NOTE(BL_PORT, client.kind, client.index);
    else if (!strcmp(msg, "CONFIG OK"))
        BOARD_NOTE(BL_SETTING, client.cfg, 1);
    else if (!strcmp(msg, "CONFIG FAILED") || !strcmp(msg, "CONFIG BLOCKED"))
        BOARD_NOTE(BL_SETTING, client.cfg, 0);
    else if (!strncmp(msg, "UNCONFIRMED", 11) || !strncmp(msg, "BLOCKED", 7) ||
             !strncmp(msg, "ERROR", 5))
        BOARD_NOTE(BL_ERROR, client.phase, client.kind);
    if (!strcmp(msg, "ERROR station rejected login") || !strcmp(msg, "ERROR challenge rejected"))
        auth_rejected = true;
    if (background_search || (atomic_load(&keep_alive) && !strncmp(msg, "ERROR ", 6)))
        return;
    line(msg);
}
static unsigned search_misses;
static void verified_station(void);
static void init_session(void) {
    session_init(&client, send_bytes, station_line);
    client.on_verified = verified_station;
    client.report = on_report;
    client.timestamp = station_clock;
}
static void verified_station(void) {
    search_misses = 0;
    station_ready = true;
    port_audit = now_ms() + 42000;
    reauthorize = false;
    bool recovered = background_search;
    BOARD_NOTE(BL_STATION, client.model, recovered);

    load_plan();
    background_search = false;
    if (recovered && trusted(atomic_load(&mobile)))
        attached();
    free_after = now_ms() + 2500;
    if (recovered)
        return;
    bool provision = pending_key[0] != 0;
    bool ok = !provision || (trusted(atomic_load(&mobile)) && !atomic_load(&failed) &&
                             profile_save(station, pending_key));
    erase_bytes(pending_key, sizeof pending_key);
    bool retained = ok && remember_station();
    atomic_store(&keep_alive, retained);
    if (provision)
        line(retained ? "SAVED OK" : "SAVE FAILED");
    if (!retained && !provision)
        line("OFFLINE DISABLED");
}
static void announce_profile(void) {
    char key[33];
    profile_state state = profile_read(station, key);
    erase_bytes(key, sizeof key);
    line(state == PROFILE_READY   ? "SUBSCRIBED STORED"
         : state == PROFILE_EMPTY ? "SUBSCRIBED EMPTY"
                                  : "SUBSCRIBED DAMAGED");
}
static void authenticate(char *args, bool save, bool stored) {
    if (client.phase != OFFLINE || !trusted(atomic_load(&mobile)) || !station[0] ||
        strlen(args) != (stored ? 13 : 46) || strspn(args, "0123456789") != 13 ||
        (!stored && args[13] != ' ')) {
        line("ERROR syntax");
        return;
    }
    char key[33] = {0};
    if (stored) {
        if (profile_read(station, key) != PROFILE_READY) {
            line("PROFILE UNAVAILABLE");
            return;
        }
    } else {
        args[13] = 0;
        memcpy(key, args + 14, sizeof key);
    }
    bool ok = session_start(&client, key, strtoull(args, NULL, 10), now_ms());
    if (ok && save)
        memcpy(pending_key, key, sizeof key);
    erase_bytes(key, sizeof key);
    if (!ok)
        fail("ERROR local provisioning");
}
static void command(char *cmd);
static void process_phone(event *e) {
    uint16_t h = atomic_load(&mobile);
    if (h == NO_LINK || e->token != atomic_load(&generation) || atomic_load(&failed))
        return;
    bool initial = !trusted(h);
    uint8_t plain[150] = {0};
    bool joining = initial && e->len == JOIN_SIZE;
    if (initial) {
        if (attempted == e->token)
            goto reject;
        attempted = e->token;
    }
    if (joining) {
        int8_t signal = 127;
        if (!link_bound() && ble_gap_conn_rssi(h, &signal) != 0)
            goto reject;
        if (e->token != atomic_load(&generation) || h != atomic_load(&mobile) ||
            !link_join(e->challenge, e->data, e->len, now_ms(), signal))
            goto reject;
        atomic_store(&claimed, true);
        memcpy(plain, "hello", 6);
    } else {
        size_t skip = initial ? 16 : 0;
        if (initial && (e->len != 37 || !link_open(e->challenge, e->data)))
            goto reject;
        size_t n = link_read(e->data + skip, e->len - skip, plain, sizeof plain - 1);
        if (!n)
            goto reject;
        for (size_t i = 0; i < n; i++)
            if (plain[i] < 32 || plain[i] > 126)
                goto reject;
        if (initial && strcmp((char *)plain, "hello"))
            goto reject;
    }
    if (e->token != atomic_load(&generation) || h != atomic_load(&mobile))
        goto reject;
    if (initial) {
        atomic_store(&verified, e->token);
        if (logged_phone && logged_phone != e->token)
            BOARD_NOTE(BL_PHONE_OFF, 0, 0);
        logged_phone = e->token;
        BOARD_NOTE(BL_PHONE, 0, 0);
        memset(staged, 0, sizeof staged);
        usb_line("PHONE SECURE");
        if (joining)
            line("PAIRED");
    }
    // Only the authenticated owner can release a board. Pre-seal the final response
    // because forgetting the owner destroys the session keys. Never send it on failure.
    if (!initial && trusted(h) && !strcmp((char *)plain, "release-phone")) {
        // Terminate any partial telemetry line already sent before the release.
        const uint8_t ack[] = "\nPHONE RELEASED\n";
        uint8_t sealed[48];
        size_t n = link_write(ack, sizeof ack - 1, sealed, sizeof sealed);
        if (!n)
            goto reject;
        bool cleared = link_forget();
        if (cleared && e->token == atomic_load(&generation) && trusted(h)) {
            struct os_mbuf *om = ble_hs_mbuf_from_flat(sealed, n);
            if (om)
                ble_gatts_notify_custom(h, outbound, om);
        }
        atomic_store(&verified, 0);
        vTaskDelay(pdMS_TO_TICKS(650));
        esp_restart();
    }
    if (trusted(h) && !atomic_load(&failed))
        command((char *)plain);
    erase_bytes(plain, sizeof plain);
    return;
reject:
    erase_bytes(plain, sizeof plain);
    link_close();
    BOARD_NOTE(BL_AUTH, 0, 0);
    usb_line("PHONE AUTH FAILED");
    if (e->token == atomic_load(&generation))
        ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
}
static void handle(event *e) {
    switch (e->type) {
    case EV_SYNC:
        if (!link_init()) {
            usb_line("ERROR identity init");
            return;
        }
        link_identity(board_public);
        atomic_store(&claimed, link_bound());
        boot_state();
        BOARD_NOTE(BL_RESTORE, autom.cfg.n, atomic_load(&keep_alive));
        net_restore();
        advertise();
        mode = WAIT;
        line("HELLO");
        break;
    case EV_SCAN_END:
        scans++;
        seen = count;
        if (!background_search || search_misses == 0 || search_misses == 5)
            BOARD_NOTE(BL_SEARCH, count, background_search);
        mode = LISTED;
        if (background_search) {
            if (search_misses < 8)
                search_misses++;
            next_scan =
                now_ms() + (search_misses < 3 || work.queued || trusted(atomic_load(&mobile)) ? 2400
                            : search_misses < 6 ? 10000
                                                : 24000);
            for (size_t i = 0; i < count; i++) {
                if (!found[i].ambiguous && found[i].model == model_code &&
                    !strcmp(station, found[i].mac)) {
                    char msg[26];
                    snprintf(msg, sizeof msg, "link %s", station);
                    internal = true;
                    command(msg);
                    internal = false;
                    break;
                }
            }
            break;
        }
        for (size_t i = 0; i < count; i++)
            if (!found[i].ambiguous) {
                char b[40];
                snprintf(b, sizeof b, "FOUND %s %02X", found[i].mac, found[i].model);
                line(b);
            }
        line("SCAN_DONE");
        break;
    case EV_READY:
        mode = ONLINE;
        limit = now_ms() + 600000;
        if (background_search) {
            char key[33] = {0};
            uint64_t now = now_ms();
            uint64_t epoch = time_source ? utc(now) : (uint64_t)anchor_s * 1000 + now;
            if (profile_read(station, key) != PROFILE_READY ||
                !session_start(&client, key, epoch, now))
                fail("ERROR recovery");
            erase_bytes(key, sizeof key);
        } else
            announce_profile();
        break;
    case EV_CMD:
        process_phone(e);
        erase_bytes(e->data, sizeof e->data);
        break;
    case EV_RX:
        session_feed(&client, e->data, e->len, now_ms());
        break;
    case EV_SENT:
        busy = false;
        if (!pump())
            fail("ERROR ATT request");
        break;
    }
}
static void command(char *cmd) {
    if (!strcmp(cmd, "hello")) {
        if (reauthorize)
            line("REAUTH 5");
        else if (background_search)
            line("RECOVER 5");
        else if (mode == WAIT || mode == LISTED)
            line("HELLO 5");
        else if (mode == ONLINE && station_ready && atomic_load(&keep_alive) &&
                 trusted(atomic_load(&mobile)))
            attached();
        else if (mode != BOOT)
            line("RESET_REQUIRED");
        if (trusted(atomic_load(&mobile))) {
            line("FEATURE 8");
            char firmware[64];
            snprintf(firmware, sizeof firmware, "FIRMWARE %s LOG1",
                     esp_app_get_description()->version);
            line(firmware);
            net_status();
        }
    } else if (!internal && trusted(atomic_load(&mobile)) && !strncmp(cmd, "dlog ", 5)) {
        unsigned id;
        char extra;
        if (sscanf(cmd + 5, "%9u%c", &id, &extra) != 1 || !id)
            return;
        BOARD_NOTE(BL_STATE, station_ready, autom.cfg.n);
        BOARD_NOTE(BL_TOTALS, job_matches, job_misses);
        BOARD_NOTE(BL_HEAP, esp_get_free_heap_size(), esp_get_minimum_free_heap_size());
        board_begin(&log_export, &journal_log, now_ms(), atomic_load(&verified), id);
    } else if (!internal && trusted(atomic_load(&mobile)) && net_command(cmd))
        return;
    else if (!internal && control_command(cmd))
        return;
    else if (!internal && background_search) {
        if (!strcmp(cmd, "plan"))
            tell_plan();
        else if (!strncmp(cmd, "plan ", 5)) {
            set_plan(cmd + 5);
            if (!atomic_load(&keep_alive))
                fail("CLOSING");
        } else if (strcmp(cmd, "quit"))
            line("RECOVER 5");
    } else if (!strcmp(cmd, "scan") && (mode == WAIT || mode == LISTED)) {
        count = 0;
        memset(found, 0, sizeof found);
        struct ble_gap_disc_params scan = {
            .passive = 0, .filter_duplicates = 1, .itvl = 160, .window = 80};
        mode = SCANNING;
        limit = now_ms() + 16000;
        if (ble_gap_disc(own_type, 5500, &scan, gap_event, NULL))
            fail("ERROR scan");
    } else if (mode == LISTED && !strncmp(cmd, "link ", 5) && mini_valid_address(cmd + 5)) {
        for (size_t i = 0; i < count; i++)
            if (!strcasecmp(cmd + 5, found[i].mac) && !found[i].ambiguous) {
                if (reauthorize && strcmp(cmd + 5, station)) {
                    line("REAUTH 5");
                    return;
                }
                if (found[i].model == 0x91) {
                    line("ERROR unsupported transport");
                    return;
                }
                client.model = found[i].model;
                memcpy(station, found[i].mac, sizeof station);
                mode = LINKING;
                limit = now_ms() + 30000;
                if (ble_gap_connect(own_type, &found[i].addr, 10000, NULL, gap_event, NULL))
                    fail("ERROR link");
                return;
            }
        line("ERROR device not listed");
    } else if (!strcmp(cmd, "quit")) {
        resume_wait = false;
        if (!atomic_load(&keep_alive))
            fail("CLOSING");
    } else if (mode == ONLINE) {
        free_after = now_ms() + 1200;
        if (!strcmp(cmd, "resume") && atomic_load(&keep_alive) && station_ready)
            resume_wait = true;
        else if (!strcmp(cmd, "plan"))
            tell_plan();
        else if (!strncmp(cmd, "plan ", 5))
            set_plan(cmd + 5);
        else if (automation_busy || refreshing) {
            line("BUSY");
        } else if (!strncmp(cmd, "auth ", 5))
            authenticate(cmd + 5, false, false);
        else if (!strncmp(cmd, "authsave ", 9))
            authenticate(cmd + 9, true, false);
        else if (!strncmp(cmd, "use ", 4))
            authenticate(cmd + 4, false, true);
        else if (!strcmp(cmd, "forget") && (client.phase == OFFLINE || client.phase == IDLE)) {
            if (store_plan(NULL) && profile_drop(station)) {
                autom = (scheduler){0};
                work = (jobs){0};
                atomic_store(&keep_alive, false);
                line("FORGOTTEN");
            } else
                line("FORGET FAILED");
        } else if (!strcmp(cmd, "details")) {
            if (!session_details(&client, 0, 0, now_ms()))
                line("BUSY");
        } else if (!strncmp(cmd, "cfg ", 4)) {
            unsigned f, v;
            char extra;
            if (sscanf(cmd + 4, "%6u %6u%c", &f, &v, &extra) != 2 || !f ||
                !session_details(&client, f, v, now_ms()))
                line("BUSY");
            else if ((f == 5 || f == 6) && client.light_available)
                jobs_cancel_port(&work, &autom.cfg, LIGHT_ACTION, 0);
        } else if (!strcmp(cmd, "ports"))
            session_read(&client, now_ms());
        else if (!strncmp(cmd, "confirm ", 8) && strchr("AC234567", cmd[8]) && cmd[8] &&
                 cmd[9] == ' ') {
            char *end = NULL;
            unsigned long number = strtoul(cmd + 10, &end, 10);
            if (end == cmd + 10 || end - cmd > 13 || cmd[10] < '0' || cmd[10] > '9' ||
                number > 255 || (strcmp(end, " on") && strcmp(end, " off"))) {
                line("ERROR syntax");
                return;
            }
            if (client.phase == IDLE && client.published)
                jobs_cancel_port(&work, &autom.cfg,
                                 cmd[8] == 'A'   ? 3
                                 : cmd[8] == 'C' ? 4
                                                 : cmd[8] - '0',
                                 number);
            session_set(&client,
                        cmd[8] == 'A'   ? 3
                        : cmd[8] == 'C' ? 4
                                        : cmd[8] - '0',
                        number, !strcmp(end, " on"), now_ms());
        } else
            line("ERROR command");
    }
}
// Keep the scheduler, phone, and retry counters alive across station link loss.
// Drain old station callbacks before reusing GATT handles.
static bool recover_station(void) {
    if (!atomic_load(&keep_alive))
        return false;
    BOARD_NOTE(BL_LOST, mode, client.phase);
    if (ble_surveying && diagnostic_scan) {
        stop_presence();
        erase_bytes(&choices, sizeof choices);
    }
    if (ble_surveying && list_active && list_kind == 'B') {
        stop_presence();
        finish_list(false);
    } else
        stop_presence();
    station_ready = false;
    background_search = true;
    if (automation_busy)
        end_attempt(running, client.goal_verified, 1, now_ms());
    running = -1;
    automation_busy = false;
    refreshing = false;
    resume_wait = false;
    if (client.phase != STOPPED)
        session_stop(&client);
    if (mode == SCANNING)
        ble_gap_disc_cancel();
    if (mode == LINKING && atomic_load(&conn) == NO_LINK)
        ble_gap_conn_cancel();
    uint64_t until = now_ms() + 3200;
    unsigned prev = NO_LINK;
    do {
        unsigned h = atomic_load(&conn);
        if (h != NO_LINK && h != prev) {
            ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
            prev = h;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    } while (atomic_load(&conn) != NO_LINK && now_ms() < until);
    if (atomic_load(&conn) != NO_LINK)
        return false;
    vTaskDelay(pdMS_TO_TICKS(150));
    erase_bytes(pending_key, sizeof pending_key);
    erase_bytes(tx, sizeof tx);
    busy = false;
    head = pending = next_profile = 0;
    chosen = NULL;
    profiles[0] = (profile){.service = 0xa002, .rx = 0xc305, .tx = 0xc304};
    profiles[1] = (profile){.service = 0xfff0, .rx = 0xfff4, .tx = 0xfff5};
    init_session();
    mode = WAIT;
    next_scan = now_ms() + 2200;
    atomic_store(&failed, false);
    if (auth_rejected || reauthorize) {
        // Do not repeat a rejected credential. Request reauthorization.
        auth_rejected = false;
        reauthorize = true;
        background_search = false;
        if (trusted(atomic_load(&mobile)))
            line("REAUTH 5");
    } else if (trusted(atomic_load(&mobile)))
        line("RECOVER 5");
    event e;
    while (xQueueReceive(q, &e, 0) == pdTRUE)
        if (e.type == EV_CMD)
            handle(&e);
    return true;
}
void app_main(void) {
    BOARD_NOTE(BL_BOOT, esp_reset_reason(), 0);
    usb_serial_jtag_driver_config_t driver = {.tx_buffer_size = 2048, .rx_buffer_size = 1024};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&driver));
    if (nvs_flash_init() != ESP_OK) {
        line("ERROR NVS; nothing erased");
        return;
    }

    q = xQueueCreate(24, sizeof(event));
    if (!q) {
        line("ERROR memory");
        return;
    }
    init_session();
    ESP_ERROR_CHECK(nimble_port_init());
    phone_init();
    ble_hs_cfg.sync_cb = synced;
    ble_hs_cfg.reset_cb = reset_cb;
    nimble_port_freertos_init(host_task);
    char input[180] = {0};
    size_t len = 0;
    bool bad = false;
    while (true) {
        if (atomic_load(&failed) || client.phase == STOPPED) {
            if (recover_station())
                continue;
            break;
        }
        event ev;
        // BLE callbacks wake us immediately. Only short TX pacing needs a one-tick poll.
        TickType_t idle = (output_len || pending || busy || len) ? 1 : pdMS_TO_TICKS(100);
        if (xQueueReceive(q, &ev, idle) == pdTRUE && !atomic_load(&failed))
            handle(&ev);
        if (atomic_load(&failed) || client.phase == STOPPED)
            continue;
        uint8_t c;
        while (usb_serial_jtag_read_bytes(&c, 1, 0) > 0) {
            if (c == '\r' || c == '\n') {
                if (len && !bad && mode != BOOT && !maintenance(input)) {
                    if (atomic_load(&mobile) == NO_LINK &&
                        (!strcmp(input, "hello") ||
                         (!atomic_load(&keep_alive) && !strcmp(input, "scan"))))
                        command(input);
                    else
                        usb_line("PHONE IN USE");
                }
                erase_bytes(input, sizeof input);
                len = 0;
                bad = false;
                break;
            }
            if (c < 32 || c > 126 || len >= sizeof(input) - 1)
                bad = true;
            else if (!bad)
                input[len++] = c;
        }
        uint64_t now = now_ms();
        if ((busy && now >= write_deadline) ||
            ((mode == LINKING || mode == SCANNING || (mode == ONLINE && client.phase == OFFLINE)) &&
             now >= limit))
            fail("ERROR link timeout");
        unsigned phone = atomic_load(&mobile);
        if (phone != NO_LINK && !trusted(phone) &&
            (int32_t)((uint32_t)now - atomic_load(&expiry)) >= 0) {
            atomic_store(&expiry, (uint32_t)now + 2000);
            ble_gap_terminate(phone, BLE_ERR_REM_USER_CONN_TERM);
        }
        session_tick(&client, now);
        if (!atomic_load(&failed) && client.phase != STOPPED) {
            run_plan(now);
            if (list_kind && !list_active && (!owner_here() || now >= list_until))
                finish_list(false);
            if (!ble_surveying) {
                net_tick(now);
                survey_tick(now);
            }
            presence_tick(now);
        }
        if (!trusted(phone))
            resume_wait = false;
        if (background_search && !surveying && (mode == WAIT || mode == LISTED) &&
            now >= next_scan) {
            internal = true;
            command("scan");
            internal = false;
        }
        static unsigned last_wifi_stop;
        unsigned stops = atomic_load(&wifi_off_events);
        if (stops != last_wifi_stop) {
            last_wifi_stop = stops;
            if (!wants_survey() || stops == 1 || stops % 100 == 0)
                BOARD_NOTE(BL_WIFI_OFF, stops, survey_errors);
        }
        stream_board_log();
        deliver(now);
    }
    erase_bytes(pending_key, sizeof pending_key);
    deliver(UINT64_MAX - 10);
    link_close();
    erase_bytes(input, sizeof input);
    erase_bytes(tx, sizeof tx);
    if (client.phase != STOPPED)
        session_stop(&client);
    unsigned h = atomic_load(&conn);
    if (h != NO_LINK)
        ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
    line("STOP restarting");
    vTaskDelay(pdMS_TO_TICKS(450));
    esp_restart();
}
