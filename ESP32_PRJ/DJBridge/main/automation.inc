#include "routines.h"
#ifndef BOARD_NOTE
#define BOARD_NOTE(code, a, b) ((void)0)
#endif
#include <inttypes.h>
#include <sys/time.h>
static scheduler autom;
static jobs work;
static journal history;
static bool refreshing, automation_busy, resume_wait, background_search, station_ready,
    report_dirty;
static int running = -1;
static unsigned job_matches, job_misses;
static uint64_t port_audit;
static uint64_t free_after, next_scan, save_after;
static uint8_t time_source, zone = 48;
static uint64_t stamp_candidate, candidate_at, base_unix, base_at;
static uint32_t anchor_s;
static uint8_t model_code;
typedef struct {
    uint8_t version, model;
    char addr[18];
    plan rules;
    ssid_list names;
} deployment;
static ssid_list networks, staged;
static presence visible;
static unsigned plan_revision;
static void encode_ssid(const char *name, char out[65]) {
    static const char h[] = "0123456789ABCDEF";
    unsigned n = 0;
    while (n < 32 && name[n]) {
        unsigned v = (uint8_t)name[n];
        out[n * 2] = h[v >> 4];
        out[n * 2 + 1] = h[v & 15];
        n++;
    }
    out[n * 2] = 0;
}
static bool stage_name(const char *cmd) {
    if (cmd[0] < '0' || cmd[0] >= '0' + LIMIT_RULES || cmd[1] != ' ')
        return false;
    char *name = staged[cmd[0] - '0'];
    memset(name, 0, 33);
    const char *text = cmd + 2;
    size_t n = strlen(text);
    if (!n || n > 64 || n % 2)
        return false;
    char temp[33] = {0};
    for (size_t j = 0; j < n; j += 2) {
        unsigned val;
        if (strspn(text + j, "0123456789ABCDEF") < 2 || sscanf(text + j, "%2x", &val) != 1 ||
            val < 32 || val == 127)
            return false;
        temp[j / 2] = (char)val;
    }
    memcpy(name, temp, sizeof temp);
    return true;
}
static bool names_valid(const plan *p, ssid_list names) {
    for (int i = 0; i < p->n; i++) {
        routine r = p->rows[i];
        if (!named_condition(r.when & 127))
            continue;
        if (!names[i][0] && !(r.when & 128) && bluetooth_condition(r.when))
            continue;
        if (!names[i][0] || names[i][32])
            return false;
        for (int j = 0; j < i; j++) {
            routine other = p->rows[j];
            if ((r.when & 128) && other.when == r.when && other.seq == r.seq &&
                (other.port & 127) == (r.port & 127) && !strcmp(names[i], names[j]))
                return false;
        }
    }
    return true;
}
static bool wants_presence(bool bluetooth) {
    for (int i = 0; i < autom.cfg.n; i++) {
        unsigned t = autom.cfg.rows[i].when;
        if ((t & 128) && named_condition(t & 127) && bluetooth_condition(t & 127) == bluetooth)
            return true;
    }
    return false;
}
static bool wants_survey(void) { return wants_presence(false); }
// Only complete scans count. Absence needs a prior sighting and two misses.
static void presence_result(bool bluetooth, uint8_t seen, uint64_t now) {
    for (int i = 0; i < autom.cfg.n; i++) {
        unsigned t = autom.cfg.rows[i].when;
        if (!(t & 128) || !named_condition(t & 127) || bluetooth_condition(t & 127) != bluetooth)
            continue;
        bool departure = (t & 127) == BLE_GONE || (t & 127) == WIFI_GONE;
        unsigned bit = 1u << i;
        if (seen & bit) {
            if (!(visible.nearby & bit) && !departure)
                jobs_enqueue(&work, &autom.cfg, i, now);
            visible.nearby |= bit;
            visible.misses[i] = 0;
        } else if ((visible.nearby & bit) && ++visible.misses[i] >= 2) {
            visible.nearby &= ~bit;
            visible.misses[i] = 0;
            if (departure)
                jobs_enqueue(&work, &autom.cfg, i, now);
        }
    }
}
static void survey_result(uint8_t seen, uint64_t now) { presence_result(false, seen, now); }

typedef struct {
    uint32_t seconds;
    uint8_t offset;
    uint8_t padding[3];
} clock_data;
static bool read_item(const char *id, void *data, size_t n) {
    nvs_handle_t h;
    if (nvs_open("pb_station", NVS_READONLY, &h) != ESP_OK)
        return false;
    size_t m = n;
    bool ok = nvs_get_blob(h, id, data, &m) == ESP_OK && m == n;
    nvs_close(h);
    return ok;
}
static bool write_item(const char *id, const void *data, size_t n) {
    nvs_handle_t h;
    if (n > sizeof(journal) || nvs_open("pb_station", NVS_READWRITE, &h) != ESP_OK)
        return false;
    esp_err_t err = data ? nvs_set_blob(h, id, data, n) : nvs_erase_key(h, id);
    bool ok = (err == ESP_OK || (!data && err == ESP_ERR_NVS_NOT_FOUND)) && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (ok && data) {
        uint8_t check[sizeof(journal)];
        ok = read_item(id, check, n) && !memcmp(check, data, n);
        erase_bytes(check, sizeof check);
    }
    return ok;
}
static bool read_deployment(deployment *d) {
    *d = (deployment){0};
    if (read_item("engine", d, sizeof *d)) {
        if (d->version == 8)
            return true;
        if (d->version != 7)
            return false;
    } else {
        *d = (deployment){0};
        if (!read_item("engine", d, offsetof(deployment, names)) || d->version != 5)
            return false;
    }
    // No safe way to infer a broadcast name from an authenticated handset.
    // Keep old actions as disabled drafts; do not rewrite NVS on read.
    if (d->rules.n > LIMIT_RULES)
        return false;
    for (int i = 0; i < d->rules.n; i++) {
        routine *r = &d->rules.rows[i];
        unsigned t = r->when & 127;
        if (t == PHONE_JOIN || t == PHONE_LEAVE) {
            r->when = t == PHONE_JOIN ? BLE_NEAR : BLE_GONE;
            memset(d->names[i], 0, 33);
        }
    }
    d->version = 8;
    return true;
}
static bool valid_deployment(deployment *d) {
    if (d->version != 8 || d->addr[17] || !mini_valid_address(d->addr) ||
        d->rules.n > LIMIT_RULES ||
        (d->model != 0x98 && d->model != 0x97 && d->model != 0x94 && d->model != 0x9e))
        return false;
    plan check;
    char hex[79];
    encode_plan(&d->rules, hex);
    return parse_plan(hex, &check) && names_valid(&d->rules, d->names);
}
static bool write_deployment(const plan *p, ssid_list labels) {
    if (!link_bound() || !mini_valid_address(station))
        return false;
    if (!p)
        return write_item("engine", NULL, 0);
    deployment d = {
        .version = 8, .model = background_search ? model_code : client.model, .rules = *p};
    memcpy(d.addr, station, sizeof d.addr);
    memcpy(d.names, labels, sizeof d.names);
    return valid_deployment(&d) && write_item("engine", &d, sizeof d);
}
static bool store_plan(const plan *p) { return write_deployment(p, networks); }
static bool saved_key(void) {
    char secret[33];
    bool valid = profile_read(station, secret) == PROFILE_READY;
    erase_bytes(secret, sizeof secret);
    return valid;
}
static uint64_t utc(uint64_t now) {
    return time_source ? base_unix + (now > base_at ? now - base_at : 0) : 0;
}
static void clock_state(void) {
    char txt[86];
    snprintf(txt, sizeof txt, "TIME %u %" PRIu64 " %u", time_source, utc(now_ms()), zone);
    line(txt);
}
static bool calibrate(uint64_t epoch, unsigned z, unsigned source) {
    uint64_t now = now_ms();
    if (epoch < 1600000000000ULL || epoch > 4102444800000ULL || epoch <= now || z > 104)
        return false;
    clock_data cfg = {.seconds = epoch / 1000, .offset = z};
    if ((!anchor_s || zone != z || cfg.seconds > anchor_s + 21600 ||
         cfg.seconds + 300 < anchor_s)) {
        if (!write_item("clock", &cfg, sizeof cfg))
            return false;
        anchor_s = cfg.seconds;
    }
    // Reset the minute baseline on jumps. No backfill for missed schedules.
    if (!time_source || z != zone || epoch + 3000 < utc(now) || epoch > utc(now) + 3000)
        autom.minute = 0;
    zone = z;
    autom.cfg.zone = z;
    base_unix = epoch;
    base_at = now;
    time_source = source;
    BOARD_NOTE(BL_CLOCK, source, 0);
    if (client.epoch_offset)
        client.epoch_offset = epoch - now;
    struct timeval t = {.tv_sec = epoch / 1000, .tv_usec = (epoch % 1000) * 1000};
    settimeofday(&t, NULL);
    return true;
}
static void station_clock(uint64_t epoch, uint64_t now) {
    if (time_source || !station_ready || !anchor_s || epoch < (uint64_t)anchor_s * 1000 ||
        epoch > (uint64_t)(anchor_s + 366u * 86400u) * 1000)
        return;
    if (stamp_candidate && epoch > stamp_candidate && now > candidate_at + 900 &&
        now - candidate_at < 30000) {
        int64_t diff = (int64_t)(epoch - stamp_candidate) - (int64_t)(now - candidate_at);
        if (diff >= -750 && diff <= 750 && calibrate(epoch, zone, 2)) {
            clock_state();
            return;
        }
    }
    if (!stamp_candidate || now >= candidate_at + 1000) {
        stamp_candidate = epoch;
        candidate_at = now;
    }
}
static void tell_history(void) {
    char msg[128];
    for (int i = 0; i < HISTORY; i++) {
        failure f = history.events[i];
        if (!f.id)
            continue;
        routine r = f.action;
        snprintf(msg, sizeof msg, "FAULT %u %u %u %u %u %u %u %u", (unsigned)f.id,
                 (unsigned)f.unix_s, r.when & 127, r.lo + 256 * r.hi, r.port, r.seq, f.attempts,
                 f.cause);
        if (named_condition(r.when & 127) && history.names[i][0]) {
            size_t length = strlen(msg);
            msg[length] = ' ';
            encode_ssid(history.names[i], msg + length + 1);
        }
        line(msg);
    }
    snprintf(msg, sizeof msg, "FAULTS %u %u", (unsigned)history.newest,
             (unsigned)history.acknowledged);
    line(msg);
}
static void checkpoint(void) {
    if (!report_dirty || now_ms() < save_after)
        return;
    if (write_item("failures", &history, sizeof history))
        report_dirty = false;
    else {
        save_after = now_ms() + 5000;
        line("HISTORY ERROR");
    }
}
static bool control_command(const char *cmd) {
    if (!trusted(atomic_load(&mobile)))
        return false;
    if (!strncmp(cmd, "wn ", 3)) {
        if (!stage_name(cmd + 3))
            line("PLAN FAILED");
    } else if (!strcmp(cmd, "faults"))
        tell_history();
    else if (!strcmp(cmd, "time"))
        clock_state();
    else if (!strncmp(cmd, "time ", 5)) {
        unsigned z;
        unsigned long long stamp;
        char ext;
        if (sscanf(cmd + 5, "%13llu %3u%c", &stamp, &z, &ext) == 2 && calibrate(stamp, z, 1))
            clock_state();
        else
            line("TIME ERROR");
    } else if (!strncmp(cmd, "seen ", 5)) {
        char *end = NULL;
        unsigned long id = strtoul(cmd + 5, &end, 10);
        if (!*end && id > history.acknowledged && id <= history.newest) {
            history.acknowledged = id;
            report_dirty = true;
            checkpoint();
        }
    } else if (!strcmp(cmd, "clearfaults")) {
        journal cleared = {.newest = history.newest, .acknowledged = history.newest};
        if (write_item("failures", &cleared, sizeof cleared)) {
            history = cleared;
            report_dirty = false;
            tell_history();
        } else
            line("HISTORY ERROR");
    } else
        return false;
    return true;
}
static void boot_state(void) {
    clock_data cfg = {0};
    deployment d = {0};
    if (!link_bound())
        return;
    if (!read_item("failures", &history, sizeof history) &&
        !read_item("failures", &history, offsetof(journal, names)))
        history = (journal){0};
    if (read_item("clock", &cfg, sizeof cfg) && cfg.offset <= 104 && cfg.seconds >= 1600000000 &&
        cfg.seconds <= 4102444800u) {
        anchor_s = cfg.seconds;
        zone = cfg.offset;
        struct timeval tv;
        gettimeofday(&tv, NULL);
        if (tv.tv_sec >= anchor_s && tv.tv_sec < 4102444800LL &&
            esp_reset_reason() != ESP_RST_POWERON)
            calibrate((uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000, zone, 3);
    }
    if (!read_deployment(&d) || !valid_deployment(&d))
        return;
    memcpy(station, d.addr, sizeof station);
    if (!saved_key()) {
        station[0] = 0;
        return;
    }
    model_code = d.model;
    autom.cfg = d.rules;
    memcpy(networks, d.names, sizeof networks);
    if (anchor_s)
        autom.cfg.zone = zone;
    else
        zone = autom.cfg.zone;
    background_search = true;
    atomic_store(&keep_alive, true);
    next_scan = now_ms() + 350;
    // Reconnecting either peer does not run boot_state again.
    jobs_boot(&work, &autom.cfg, now_ms() + 12000);
}
static void load_plan(void) {
    if (background_search)
        return;
    deployment d = {0};
    work = (jobs){0};
    visible = (presence){0};
    memset(networks, 0, sizeof networks);
    autom = (scheduler){.cfg = {.version = 1, .zone = zone}};
    model_code = client.model;
    if (read_deployment(&d) && valid_deployment(&d) && d.model == client.model &&
        !strcmp(station, d.addr)) {
        autom.cfg = d.rules;
        memcpy(networks, d.names, sizeof networks);
        autom.cfg.zone = zone;
    }
}
// Persist station selection independently of enabled rules. Only an authorized
// session can change the target. Keep v5 records readable across upgrades.
static bool remember_station(void) {
    if (!saved_key())
        return false;
    deployment d = {0};
    if (read_deployment(&d) && valid_deployment(&d) && !strcmp(station, d.addr) &&
        d.model == client.model && anchor_s)
        return true;
    if (!anchor_s && client.epoch_offset) {
        clock_data cfg = {.seconds = (client.epoch_offset + now_ms()) / 1000,
                          .offset = autom.cfg.zone};
        if (!write_item("clock", &cfg, sizeof cfg))
            return false;
        anchor_s = cfg.seconds;
    }
    return store_plan(&autom.cfg);
}
static void tell_plan(void) {
    char msg[96] = "PLAN ";
    for (int i = 0; i < autom.cfg.n; i++)
        if (named_condition(autom.cfg.rows[i].when & 127) && networks[i][0]) {
            char record[78];
            snprintf(record, sizeof record, "WNAME %d ", i);
            encode_ssid(networks[i], record + 8);
            line(record);
        }
    encode_plan(&autom.cfg, msg + 5);
    line(msg);
}
static void set_plan(const char *hex) {
    ssid_list incoming = {0};
    memcpy(incoming, staged, sizeof staged);
    memset(staged, 0, sizeof staged);
    plan p = {0};
    if (!parse_plan(hex, &p) || !names_valid(&p, incoming) ||
        (!background_search &&
         (!station_ready || client.phase != IDLE || automation_busy || refreshing))) {
        line("PLAN FAILED");
        return;
    }
    if (background_search && plan_enabled(&p)) {
        line("PLAN FAILED");
        return;
    }
    if (plan_enabled(&p) && !saved_key()) {
        line("PLAN NOAUTH");
        return;
    }
    for (int i = 0; i < p.n; i++) {
        routine r = p.rows[i];
        if (!(r.when & 128))
            continue;
        if ((r.port & 127) == LIGHT_ACTION) {
            if (!client.light_available) {
                line("PLAN FAILED");
                return;
            }
            continue;
        }
        bool ok = false;
        for (size_t k = 0; k < client.cap.count; k++) {
            port_row row = client.cap.row[k];
            if (row.type == (r.port & 127) && row.seq == r.seq && (row.sw == 1 || row.sw == 2) &&
                port_eligible(&client.cap, row.type))
                ok = true;
        }
        if (!client.published || !ok) {
            line("PLAN FAILED");
            return;
        }
    }
    if ((!anchor_s || zone != p.zone) && client.epoch_offset) {
        clock_data cfg = {.seconds = (client.epoch_offset + now_ms()) / 1000, .offset = p.zone};
        if (!write_item("clock", &cfg, sizeof cfg)) {
            line("PLAN FAILED");
            return;
        }
        anchor_s = cfg.seconds;
    }
    for (int i = 0; i < LIMIT_RULES; i++)
        if (i >= p.n || !named_condition(p.rows[i].when & 127))
            memset(incoming[i], 0, 33);
    if (!write_deployment(&p, incoming)) {
        line("PLAN FAILED");
        return;
    }
    if (memcmp(&p, &autom.cfg, sizeof p) || memcmp(incoming, networks, sizeof networks)) {
        jobs restored = {0};
        presence retained = {0};
        for (int i = 0; i < p.n; i++)
            for (int j = 0; j < autom.cfg.n; j++) {
                if (memcmp(&p.rows[i], &autom.cfg.rows[j], sizeof(routine)) ||
                    strcmp(incoming[i], networks[j]))
                    continue;
                if (visible.nearby & (1u << j)) {
                    retained.nearby |= 1u << i;
                    retained.misses[i] = visible.misses[j];
                }
                if (work.queued & (1u << j)) {
                    restored.queued |= 1u << i;
                    restored.tries[i] = work.tries[j];
                    restored.due[i] = work.due[j];
                }
            }
        visible = retained;
        memcpy(networks, incoming, sizeof networks);
        plan_revision++;
        work = restored;
        autom = (scheduler){.cfg = p};
    }
    if (!background_search)
        model_code = client.model;
    if (zone != p.zone)
        autom.minute = 0;
    zone = p.zone;
    atomic_store(&keep_alive, saved_key());
    BOARD_NOTE(BL_SAVED, p.n, 0);
    tell_plan();
}
static void on_report(int soc, int input, int output, uint64_t now) {
    trigger(&autom, soc, input, output, now);
}
static void end_attempt(int i, bool success, uint8_t cause, uint64_t now) {
    if (i < 0 || i >= autom.cfg.n)
        return;
    char text[96];
    if (success)
        job_matches++;
    else
        job_misses++;
    BOARD_NOTE(success ? BL_OK : BL_MISS, i + 1, work.tries[i] + 1);
    if (jobs_finish(&work, i, success, now)) {
        BOARD_NOTE(BL_FAILED, i + 1, cause);
        record_failure(&history, autom.cfg.rows[i], utc(now) / 1000, cause);
        memcpy(history.names[(history.newest - 1) % HISTORY], networks[i], 33);
        report_dirty = true;
        checkpoint();
        if (trusted(atomic_load(&mobile)))
            tell_history();
    } else if (!success) {
        snprintf(text, sizeof text, "RETRY %d %u", i + 1, work.tries[i]);
        line(text);
    }
}
static void run_plan(uint64_t now) {
    checkpoint();
    if (atomic_load(&keep_alive)) {
        if (time_source)
            clock_tick(&autom, now, utc(now));
        if (!automation_busy) {
            int i;
            while ((i = dequeue_action(&autom, now)) >= 0)
                jobs_enqueue(&work, &autom.cfg, i, now);
        }
    }
    if (mode != ONLINE || !station_ready) {
        int i = jobs_due(&work, now);
        if (i >= 0)
            end_attempt(i, false, 1, now);
        return;
    }
    if (client.phase != IDLE || busy || pending)
        return;
    if (automation_busy) {
        automation_busy = false;
        end_attempt(running, client.goal_verified, 2, now);
        running = -1;
        refreshing = true;
        session_read(&client, now);
        return;
    }
    if (refreshing) {
        refreshing = false;
        line("AUTO DONE");
        free_after = now + 300;
    }
    if (resume_wait && trusted(atomic_load(&mobile))) {
        resume_wait = false;
        line("RESUMED");
        session_read(&client, now);
        return;
    }
    if (!atomic_load(&keep_alive) || now < free_after)
        return;
    int index = jobs_due(&work, now);
    if (index < 0) {
        // Refresh the station state after initial subscription settles. Never
        // compete with a foreground refresh, queued job or a pending readback.
        if (port_audit && now >= port_audit && !work.queued && !trusted(atomic_load(&mobile))) {
            port_audit = client.published ? 0 : now + 45000;
            session_read(&client, now);
        }
        return;
    }
    routine r = autom.cfg.rows[index];
    char txt[42];
    snprintf(txt, sizeof txt, "AUTO START %d", index + 1);
    line(txt);
    BOARD_NOTE(BL_RUN, index + 1, r.port);
    running = index;
    automation_busy = true;
    session_job(&client, r.port & 127, r.seq, (r.port & 128) != 0, now);
}
