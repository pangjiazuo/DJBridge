#include "discovery.h"
#include "host/nvs.h"
#include "mini.h"
#include "session.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
static unsigned char blobs[3][1024];
static size_t sizes[3];
static bool broken;
static unsigned slot(const char *id) {
    return !strcmp(id, "engine") ? 0 : !strcmp(id, "clock") ? 1 : 2;
}
esp_err_t nvs_open(const char *s, int m, nvs_handle_t *h) {
    (void)s;
    (void)m;
    *h = 1;
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_set_blob(nvs_handle_t h, const char *id, const void *d, size_t n) {
    (void)h;
    if (broken)
        return ESP_FAIL;
    assert(n <= 1024);
    memcpy(blobs[slot(id)], d, n);
    sizes[slot(id)] = n;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *id, void *d, size_t *n) {
    (void)h;
    unsigned i = slot(id);
    if (!sizes[i] || sizes[i] > *n)
        return ESP_FAIL;
    *n = sizes[i];
    memcpy(d, blobs[i], *n);
    return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char *id) {
    (void)h;
    sizes[slot(id)] = 0;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) {
    (void)h;
    return ESP_OK;
}
static uint64_t tick;
static uint64_t now_ms(void) { return tick; }
static bool link_bound(void) { return true; }
enum { PROFILE_READY = 1, ESP_RST_POWERON = 1, WAIT, ONLINE };
static int mode = WAIT;
static unsigned esp_reset_reason(void) { return ESP_RST_POWERON; }
static bool key = true;
static int profile_read(const char *a, char *s) {
    (void)s;
    return key && !strcmp(a, "02:00:00:00:00:01");
}
static char station[18] = "02:00:00:00:00:01", last_line[192];
static void line(const char *s) { snprintf(last_line, sizeof last_line, "%s", s); }
static session client;
static atomic_uint mobile;
static atomic_bool keep_alive;
static bool busy, pending;
static bool trusted(unsigned h) { return h == 1; }
#define settimeofday(t, zone) ((void)(t))
#include "automation.inc"
// Drive the real scheduler and protocol together. All frames stay in this process.
static unsigned sends;
static bool transmit_fake(const uint8_t *b, size_t n) {
    assert(n >= 13);
    if (b[10] == 0x63)
        sends++;
    return true;
}
static void fake_response(uint8_t cmd, const uint8_t *body, size_t n) {
    uint8_t frame[FRAME_MAX];
    size_t sz = frame_encode(frame, 0xab, 2, client.seq, 128, cmd, body, n);
    assert(sz);
    session_feed(&client, frame, sz, tick);
}
static void fake_get(uint8_t id, const uint8_t *body, size_t n) {
    uint8_t buffer[128] = {0, 0, 0, 0, 0, 0, 16};
    buffer[20] = id;
    buffer[21] = 16;
    buffer[22] = n;
    memcpy(buffer + 24, body, n);
    fake_response(0x60, buffer, 24 + n);
}
static void fake_port(unsigned state) {
    uint8_t table[] = {9, 0, 5, 0, 4, 1, state, 0xca, 0xfe};
    fake_get(13, table, sizeof table);
}
static void fake_table(unsigned state) {
    fake_port(state);
    const uint8_t rule[] = {12, 0, '1', 'e', '0', '0', '0', '0', '0', '8', '0', '0', '0', '0'};
    fake_get(14, rule, sizeof rule);
}
static void offline_execution(void) {
    tick = 0;
    mobile = 0;
    mode = WAIT;
    autom = (scheduler){0};
    work = (jobs){0};
    history = (journal){0};
    station_ready = false;
    time_source = 0;
    boot_state();
    assert(background_search && work.queued && !time_source && !mobile);
    mode = ONLINE;
    session_init(&client, transmit_fake, line);
    client.phase = IDLE;
    client.epoch_offset = 1800000000000ULL;
    station_ready = true;
    load_plan();
    background_search = false;
    run_plan(11999);
    assert(!automation_busy);
    tick = 12000;
    run_plan(tick);
    assert(automation_busy && client.phase == GET_PORTS);
    fake_table(2);
    assert(sends == 1 && client.phase == SETTING);
    uint8_t ack[] = {13, 16, 4, 0, 0, 0, 0, 0, 14, 16, 4, 0, 0, 0, 0, 0};
    fake_response(0x63, ack, sizeof ack);
    assert(client.phase == CHECK && !client.goal_verified);
    fake_port(2);
    run_plan(tick);
    assert(work.tries[0] == 1 && refreshing);
    fake_table(2);
    run_plan(tick);
    assert(!automation_busy && !refreshing && client.phase == IDLE);
    tick += 9999;
    run_plan(tick);
    assert(!automation_busy);
    tick++;
    run_plan(tick);
    assert(automation_busy);
    fake_table(1);
    assert(client.goal_verified && sends == 1);
    run_plan(tick);
    fake_table(1);
    run_plan(tick);
    assert(!work.queued && !refreshing && history.acknowledged == history.newest);
    tick += 120000;
    run_plan(tick);
    assert(!automation_busy && sends == 1);
    puts("PASS no phone + no clock: boot, SET, ACK mismatch, 10s wait, fresh match without "
         "duplicate SET");
}
static void exercise_ble_events(void) {
    assert(client.phase == IDLE && client.published && !work.queued);
    client.model = 0x98;
    assert(stage_name("0 414243") && stage_name("1 414243"));
    set_plan("0150028B00007F84018C00007F0401");
    assert(autom.cfg.n == 2 && work.queued == 0);
    unsigned before = sends;
    const uint8_t ack[] = {13, 16, 4, 0, 0, 0, 0, 0, 14, 16, 4, 0, 0, 0, 0, 0};
    for (unsigned i = 0; i < 2; i++) {
        tick += 5000;
        mobile = 0;
        presence_result(true, i ? 0 : 3, tick);
        if (i)
            presence_result(true, 0, tick);
        tick += 500;
        run_plan(tick);
        assert(automation_busy && client.phase == GET_PORTS);
        fake_table(i == 0 ? 2 : 1);
        assert(sends == before + i + 1 && client.phase == SETTING);
        fake_response(0x63, ack, sizeof ack);
        assert(!client.goal_verified && client.phase == CHECK);
        fake_port(i == 0 ? 1 : 2);
        run_plan(tick);
        assert(refreshing && client.goal_verified && !work.queued);
        fake_table(i == 0 ? 1 : 2);
        run_plan(tick);
        tick += 30000;
        presence_result(true, i ? 0 : 3, tick);
        run_plan(tick);
        assert(!work.queued && !automation_busy && sends == before + i + 1);
    }
    assert(!mobile && keep_alive && station_ready);
    puts("PASS phone-free BLE arrival and departure -> fresh table -> SET -> independent "
         "confirmation, no duplicates");
    set_plan("015000");
    assert(keep_alive && autom.cfg.n == 0);
    memset(&autom, 0, sizeof autom);
    station[0] = 0;
    keep_alive = false;
    station_ready = false;
    mode = WAIT;
    boot_state();
    assert(keep_alive && background_search && !autom.cfg.n && !work.queued &&
           !strcmp(station, "02:00:00:00:00:01"));
    puts("PASS cold restore with no tasks, no phone or clock retains the authorized station");
}
int main(void) {
    assert(!control_command("time 1800000000000 80"));
    mobile = 1;
    assert(control_command("time 1800000000000 80"));
    assert(time_source == 1 && zone == 80);
    assert(control_command("time 0 200") && !strcmp(last_line, "TIME ERROR"));
    client.model = 0x98;
    client.phase = IDLE;
    client.cap.count = 1;
    client.published = true;
    client.cap.rule11 = true;
    client.cap.row[0] = (port_row){.type = 4, .seq = 1, .sw = 2};
    station_ready = true;
    load_plan();
    assert(remember_station());
    assert(sizes[0] == sizeof(deployment));
    boot_state();
    assert(background_search && keep_alive && work.queued == 0 && autom.cfg.n == 0);
    background_search = false;
    assert(stage_name("0 414243") && stage_name("1 414243"));
    set_plan("0150028B00007F84018C00007F0401");
    assert(autom.cfg.n == 2 && !work.queued);
    assert(wants_presence(true) && !wants_survey());
    const uint8_t ad[] = {2, 1, 6, 4, 9, 'A', 'B', 'C'};
    assert(match_names(ad, sizeof ad, networks) == 3);
    scan_list found = {0};
    list_ad(&found, ad, sizeof ad, -72);
    list_ad(&found, ad, sizeof ad, -42);
    list_ad(&found, ad, sizeof ad - 1, -11);
    add_name(&found, (uint8_t *)"a\nb", 3, -20, true);
    assert(found.count == 1 && found.items[0].rssi == -42);
    for (int i = 0; i < 30; i++) {
        uint8_t name[] = {'X', 'A' + i};
        add_name(&found, name, 2, -51 + i, false);
    }
    assert(found.count == LIST_LIMIT);
    add_name(&found, (uint8_t *)"Test", 4, -11, true);
    bool strongest = false;
    for (int i = 0; i < LIST_LIMIT; i++)
        if (!strcmp(found.items[i].name, "Test"))
            strongest = true;
    assert(strongest);
    puts("PASS one-shot discovery results, deduplication, strongest 24, malformed names dropped");
    assert(!match_names(ad, sizeof ad - 1, networks));
    assert(!match_names((uint8_t[]){4, 8, 'A', 'B', 'C'}, 5, networks));
    assert(!match_names((uint8_t[]){4, 9, 'a', 'b', 'c'}, 5, networks));
    survey_result(3, 1);
    presence_result(true, 0, 2);
    presence_result(true, 0, 3);
    assert(!work.queued);
    presence_result(true, 3, 4);
    assert(work.queued == 1 && !jobs_finish(&work, 0, true, 5));
    presence_result(true, 0, 6);
    presence_result(true, 3, 7);
    presence_result(true, 0, 8);
    assert(!work.queued);
    presence_result(true, 0, 9);
    assert(work.queued == 2);
    presence_result(true, 3, 10);
    assert(work.queued == 1);
    set_plan("015000");
    assert(!work.queued && keep_alive && !autom.cfg.n);
    plan bad;
    assert(!parse_plan("0150018800007F8401", &bad) && !parse_plan("0150018E00007F8401", &bad));
    assert(!parse_plan("0150018700007F8901", &bad));
    assert(stage_name("0 414243"));
    set_plan("0150018D00007F8900");
    assert(!strcmp(last_line, "PLAN FAILED"));
    client.light_available = true;
    assert(stage_name("0 414243"));
    set_plan("0150018D00007F8900");
    assert(wants_survey());
    survey_result(0, 11);
    survey_result(0, 12);
    survey_result(1, 13);
    assert(!work.queued);
    survey_result(0, 14);
    survey_result(0, 15);
    assert(work.queued == 1);
    set_plan("015000");
    deployment old7 = {.version = 7,
                       .model = 0x98,
                       .rules = {1, 80, 2, {{136, 0, 0, 127, 132, 1}, {137, 0, 0, 127, 4, 1}}}};
    memcpy(old7.addr, station, 18);
    assert(write_item("engine", &old7, sizeof old7));
    deployment draft;
    assert(read_deployment(&draft) && valid_deployment(&draft));
    assert(draft.rules.rows[0].when == BLE_NEAR && draft.rules.rows[1].when == BLE_GONE &&
           !plan_enabled(&draft.rules) && draft.rules.rows[0].port == 132 &&
           draft.rules.rows[1].port == 4);
    assert(blobs[0][0] == 7);
    set_plan("0150020B00007F84010C00007F0401");
    assert(autom.cfg.n == 2 && !wants_presence(true));
    set_plan("0150028B00007F84010C00007F0401");
    assert(!strcmp(last_line, "PLAN FAILED"));
    set_plan("015000");
    puts("PASS BLE complete-name matching, isolation, debounce, WiFi exit, lamp capability, v7 "
         "draft migration");
    assert(!wants_survey());
    assert(!stage_name("0 2000") && !stage_name("6 5678") && !stage_name("2 70F"));
    assert(control_command("wn 0 E5AEB6E9878C"));
    set_plan("0150018A00007F8401");
    assert(wants_survey() && !strcmp(networks[0], "家里"));
    survey_result(0, 1);
    assert(!work.queued);
    survey_result(1, 2);
    assert(work.queued == 1);
    jobs_finish(&work, 0, true, 3);
    survey_result(1, 4);
    assert(!work.queued);
    survey_result(0, 5);
    survey_result(1, 6);
    assert(!work.queued);
    survey_result(0, 7);
    survey_result(0, 8);
    survey_result(1, 9);
    assert(work.queued == 1);
    jobs_finish(&work, 0, true, 10);
    assert(control_command("wn 0 E5AEB6E9878C"));
    set_plan("0150018A00007F8401");
    survey_result(1, 11);
    assert(!work.queued);
    assert(control_command("wn 0 414243"));
    assert(control_command("wn 1 414243"));
    set_plan("0150028A00007F84018A00007F0401");
    assert(!strcmp(last_line, "PLAN FAILED"));
    assert(control_command("wn 0 414243"));
    assert(control_command("wn 1 616263"));
    set_plan("0150028A00007F84018A00007F0401");
    assert(autom.cfg.n == 2);
    memset(networks, 0, sizeof networks);
    boot_state();
    assert(!strcmp(networks[0], "ABC") && !strcmp(networks[1], "abc"));
    background_search = false;
    set_plan("015000");
    assert(!wants_survey());
    deployment old = {.version = 5, .model = 0x98, .rules = autom.cfg};
    memcpy(old.addr, station, 18);
    assert(write_item("engine", &old, offsetof(deployment, names)));
    deployment test = {0};
    assert(read_deployment(&test) && valid_deployment(&test));
    puts("PASS exact UTF-8 SSIDs, duplicate rejection, entry, two misses to rearm, NVS restart, "
         "v5/v6 migration");
    const char *boot = "0150018700007F8401";
    key = false;
    set_plan(boot);
    assert(!strcmp(last_line, "PLAN NOAUTH"));
    key = true;
    broken = true;
    set_plan(boot);
    assert(!strcmp(last_line, "PLAN FAILED"));
    broken = false;
    set_plan(boot);
    assert(!strcmp(last_line, "PLAN 0150018700007F8401") && keep_alive);
    assert(!work.queued);
    // Simulated hard power loss. Only NVS survives. No phone, no clock, no station.
    autom = (scheduler){0};
    station_ready = false;
    mobile = 0;
    keep_alive = false;
    station[0] = 0;
    time_source = anchor_s = 0;
    boot_state();
    load_plan();
    assert(!time_source && background_search && keep_alive && work.queued == 1 &&
           !strcmp(station, "02:00:00:00:00:01"));
    on_report(2600, 0, 0, 0);
    for (unsigned i = 0; i < 11; i++) {
        tick = 12000 + i * 10000;
        run_plan(tick - 1);
        assert(work.tries[0] == i && !history.newest);
        run_plan(tick);
    }
    assert(history.newest == 1 && !work.queued && history.events[0].attempts == 11 &&
           !history.events[0].unix_s);
    run_plan(tick + 10000);
    assert(history.newest == 1);
    history = (journal){0};
    boot_state();
    assert(history.newest == 1);
    mobile = 1;
    assert(control_command("faults") && !strcmp(last_line, "FAULTS 1 0"));
    assert(control_command("seen 1"));
    history = (journal){0};
    boot_state();
    assert(history.newest == 1 && history.acknowledged == 1);
    assert(control_command("clearfaults") && !history.events[0].id);
    tick += 100;
    station_ready = true;
    station_clock(1800000200000ULL, tick);
    tick += 2000;
    station_clock(1800000202000ULL, tick);
    assert(time_source == 2);
    for (int i = 0; i < 19; i++)
        record_failure(&history, autom.cfg.rows[0], 1234, 2);
    assert(history.newest == 20 && history.events[3].id == 20 && history.events[4].id == 5);
    plan x;
    assert(!parse_plan("0150018701007F8401", &x) && !parse_plan("015001870000018401", &x));
    assert(!jobs_finish(&work, 0, true, tick) && !work.queued);
    offline_execution();
    exercise_ble_events();
    puts("PASS offline boot, NVS readback, no premature run, 10 x 10s retries, persistent "
         "failure/ack, clock recovery and ring");
}
