// Independent of the station discovery callback. Only compare complete local
// names in RAM. Never log or cache any peers, addresses or scan payloads.
static bool ble_surveying, diagnostic_scan, browsing_ble;
static uint64_t ble_started, next_ble;
static unsigned ble_revision, scan_token;
static ssid_list targets;
static atomic_uint ble_seen, ble_complete, reports;
static portMUX_TYPE scan_lock = portMUX_INITIALIZER_UNLOCKED;
static int presence_gap(struct ble_gap_event *e, void *arg) {
    portENTER_CRITICAL(&scan_lock);
    if ((uintptr_t)arg == scan_token) {
        if (e->type == BLE_GAP_EVENT_DISC) {
            atomic_fetch_add(&reports, 1);
            if (browsing_ble || diagnostic_scan)
                list_ad(&choices, e->disc.data, e->disc.length_data, e->disc.rssi);
            atomic_fetch_or(&ble_seen, match_names(e->disc.data, e->disc.length_data, targets));
        } else if (e->type == BLE_GAP_EVENT_DISC_COMPLETE) {
            atomic_store(&ble_complete, e->disc_complete.reason == 0 ? 1 : 2);
        }
    }
    portEXIT_CRITICAL(&scan_lock);
    return 0;
}
static void stop_presence(void) {
    if (ble_surveying) {
        portENTER_CRITICAL(&scan_lock);
        ++scan_token;
        memset(targets, 0, sizeof targets);
        portEXIT_CRITICAL(&scan_lock);
        ble_gap_disc_cancel();
        ble_surveying = false;
    }
}
static void presence_tick(uint64_t now) {
    if (ble_surveying) {
        unsigned completed = atomic_load(&ble_complete);
        if (!completed && now < ble_started + 7100)
            return;
        stop_presence();
        bool ok = completed == 1 && now >= ble_started + 4350;
        if (browsing_ble)
            finish_list(ok);
        else if (diagnostic_scan) {
            char msg[72];
            snprintf(msg, sizeof msg, "BLE CHECK %s names=%u reports=%u", ok ? "OK" : "ERROR",
                     choices.count, atomic_load(&reports));
            usb_line(msg);
            erase_bytes(&choices, sizeof choices);
            ble_check = false;
        } else if (ok && ble_revision == plan_revision && atomic_load(&keep_alive) &&
                   !automation_busy && station_ready && mode == ONLINE) {
            presence_result(true, atomic_load(&ble_seen), now);
        }
        if (!browsing_ble && !diagnostic_scan)
            next_ble = now + 12000;
        return;
    }
    if (mode != ONLINE || !station_ready || surveying || wifi_started || busy || pending ||
        automation_busy || client.phase != IDLE || (list_kind && list_kind != 'B') ||
        (list_kind != 'B' && !ble_check &&
         (!atomic_load(&keep_alive) || now < next_ble || !wants_presence(true))))
        return;
    diagnostic_scan = ble_check && list_kind != 'B';
    ble_revision = plan_revision;
    ble_started = now;
    portENTER_CRITICAL(&scan_lock);
    ++scan_token;
    browsing_ble = list_kind == 'B';
    if (browsing_ble)
        list_active = true;
    atomic_store(&ble_seen, 0);
    atomic_store(&ble_complete, 0);
    atomic_store(&reports, 0);
    if (!diagnostic_scan && !browsing_ble)
        memcpy(targets, networks, sizeof targets);
    portEXIT_CRITICAL(&scan_lock);
    struct ble_gap_disc_params scan = {
        .passive = 0, .filter_duplicates = 0, .itvl = 160, .window = browsing_ble ? 85 : 48};
    ble_surveying = true;
    if (ble_gap_disc(own_type, 4500, &scan, presence_gap, (void *)(uintptr_t)scan_token)) {
        ble_surveying = false;
        if (browsing_ble)
            finish_list(false);
        next_ble = now + 12000;
        if (diagnostic_scan) {
            ble_check = false;
            usb_line("BLE CHECK ERROR");
        }
    }
}
