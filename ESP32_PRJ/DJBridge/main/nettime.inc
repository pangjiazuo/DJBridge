// Optional SNTP and passive SSID detection. BLE is independent of Wi-Fi.
// Keep Wi-Fi off between sync attempts. The Wi-Fi driver must not store credentials.
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "mbedtls/base64.h"
static bool surveying, browsing_wifi;
static time_blob candidate_net;
static bool testing_net;
static unsigned ntp_failures;
static unsigned surveys, survey_errors, scan_revision;
static uint64_t next_survey, scan_until;
static atomic_int scan_result;
static atomic_bool wifi_up;
static atomic_uint wifi_off_events;
static void wifi_activity(void *ctx, esp_event_base_t base, int32_t event, void *payload) {
    if (event == WIFI_EVENT_STA_START)
        atomic_store(&wifi_up, true);
    if (event == WIFI_EVENT_STA_STOP) {
        atomic_store(&wifi_up, false);
        atomic_fetch_add(&wifi_off_events, 1);
    }
}
static void scan_done(void *unused, esp_event_base_t base, int32_t event, void *payload) {
    wifi_event_sta_scan_done_t *r = payload;
    atomic_store(&scan_result, (r && r->status == 0) ? 1 : -1);
}
static bool configured, wifi_initialized, wifi_started, ntp_started, net_manual;
static uint64_t net_next, net_deadline;
static unsigned net_state;
static atomic_uint network_time;
static atomic_bool has_ip;
static void net_status(void) {
    if (!trusted(atomic_load(&mobile)))
        return;
    char msg[36];
    snprintf(msg, sizeof msg, "NET %u %u", configured, net_state);
    line(msg);
}
static void net_restore(void) {
    time_blob b;
    configured = link_bound() && read_item("time_net", &b, sizeof b);
    erase_bytes(&b, sizeof b);
    net_next = now_ms() + 18000;
}
static void ip_up(void *context, esp_event_base_t base, int32_t event, void *data) {
    atomic_store(&has_ip, true);
}
static void ntp_synced(struct timeval *tv) {
    if (tv->tv_sec >= 1600000000LL && tv->tv_sec <= 4102444800LL)
        atomic_store(&network_time, (unsigned)tv->tv_sec);
}
static bool net_init(void) {
    if (wifi_initialized)
        return true;
    static bool stack, interface, driver;
    if (!stack) {
        esp_err_t rc = esp_netif_init();
        if (rc != ESP_OK && rc != ESP_ERR_INVALID_STATE)
            return false;
        rc = esp_event_loop_create_default();
        if (rc != ESP_OK && rc != ESP_ERR_INVALID_STATE)
            return false;
        stack = true;
    }
    if (!interface) {
        if (!esp_netif_create_default_wifi_sta())
            return false;
        interface = true;
    }
    if (!driver) {
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        cfg.nvs_enable = 0;
        if (esp_wifi_init(&cfg) != ESP_OK)
            return false;
        driver = true;
    }
    if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
        esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_activity, NULL) != ESP_OK ||
        esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, scan_done, NULL) != ESP_OK ||
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_up, NULL) != ESP_OK)
        return false;
    wifi_initialized = true;
    return true;
}
static bool net_start(void) {
    if (!net_init())
        return false;
    time_blob blob;
    time_network net;
    wifi_config_t cfg = {0};
    atomic_store(&has_ip, false);
    atomic_store(&network_time, 0);
    bool ok = testing_net || read_item("time_net", &blob, sizeof blob);
    if (testing_net)
        blob = candidate_net;
    ok = ok && open_network(&blob, &net);
    if (ok) {
        memcpy(cfg.sta.ssid, net.ssid, sizeof cfg.sta.ssid);
        memcpy(cfg.sta.password, net.password, sizeof cfg.sta.password);
        cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        cfg.sta.pmf_cfg.capable = true;
        cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
        ok = esp_wifi_set_config(WIFI_IF_STA, &cfg) == ESP_OK && esp_wifi_start() == ESP_OK;
        wifi_started = ok;
        if (ok) {
            esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
            ok = esp_wifi_connect() == ESP_OK;
        }
    }
    erase_bytes(&cfg, sizeof cfg);
    erase_bytes(&net, sizeof net);
    erase_bytes(&blob, sizeof blob);
    return ok;
}
static void net_stop(unsigned result) {
    if (ntp_started) {
        esp_sntp_stop();
        ntp_started = false;
    }
    if (wifi_started) {
        esp_wifi_disconnect();
        esp_wifi_stop();
        wifi_config_t blank = {0};
        esp_wifi_set_config(WIFI_IF_STA, &blank);
        wifi_started = false;
    }
    testing_net = false;
    erase_bytes(&candidate_net, sizeof candidate_net);
    if (result == 3) {
        if (ntp_failures < 4)
            ntp_failures++;
    } else
        ntp_failures = 0;
    BOARD_NOTE(BL_NETWORK, result, 0);
    net_state = result;
    net_manual = false;
    net_next = now_ms() + (result == 2 ? 21600000ULL : (180000ULL << ntp_failures));
    net_status();
}
static bool save_network(const char *params) {
    char *space = strchr(params, ' ');
    if (!space)
        return false;
    size_t a = 0, b = 0;
    time_network net = {0};
    time_blob blob = {0};
    bool ok =
        mbedtls_base64_decode(net.ssid, 32, &a, (const uint8_t *)params, space - params) == 0 &&
        a && !memchr(net.ssid, 0, a) &&
        mbedtls_base64_decode(net.password, 63, &b, (const uint8_t *)space + 1,
                              strlen(space + 1)) == 0 &&
        b >= 8 && !memchr(net.password, 0, b) && seal_network(&net, &blob);
    if (ok) {
        candidate_net = blob;
        testing_net = true;
    }
    erase_bytes(&net, sizeof net);
    erase_bytes(&blob, sizeof blob);
    return ok;
}
static bool net_command(const char *cmd) {
    if (!strcmp(cmd, "radio W") || !strcmp(cmd, "radio B")) {
        request_list(cmd[6]);
    } else if (!strcmp(cmd, "ntpclear")) {
        if (write_item("time_net", NULL, 0)) {
            configured = false;
            net_stop(0);
        } else
            line("NET ERROR");
    } else if (!strncmp(cmd, "ntpset ", 7) || !strcmp(cmd, "ntpnow")) {
        if (net_manual) {
            net_status();
            return true;
        }
        if (wifi_started && cmd[3] == 's')
            net_stop(0);
        if ((cmd[3] == 's' && !save_network(cmd + 7)) || (cmd[3] == 'n' && !configured))
            line("NET ERROR");
        else {
            if (wifi_started)
                net_stop(0);
            net_manual = true;
            net_state = 1;
            net_next = 0;
            net_status();
        }
    } else
        return false;
    return true;
}
static void net_tick(uint64_t now) {
    if ((!configured && !testing_net) || surveying || (!wifi_started && list_kind))
        return;
    if (!wifi_started) {
        if (now < net_next || automation_busy || busy || mode == LINKING || mode == SCANNING ||
            (station_ready && client.phase != IDLE))
            return;
        if (!net_manual && time_source && now - base_at < 21600000ULL)
            return;
        if (!net_start()) {
            net_stop(3);
            return;
        }
        net_state = 1;
        net_deadline = now + 26000;
        net_status();
    }
    if (!ntp_started && atomic_load(&has_ip)) {
        if (testing_net) {
            if (!write_item("time_net", &candidate_net, sizeof candidate_net)) {
                net_stop(3);
                return;
            }
            configured = true;
            testing_net = false;
            erase_bytes(&candidate_net, sizeof candidate_net);
            net_status();
        }
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_set_time_sync_notification_cb(ntp_synced);
        esp_sntp_init();
        ntp_started = true;
    }
    if (atomic_exchange(&network_time, 0)) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        uint64_t t = (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
        if ((!anchor_s || tv.tv_sec + 300 >= anchor_s) && calibrate(t, zone, 4)) {
            clock_state();
            net_stop(2);
            return;
        }
        net_stop(3);
        return;
    }
    if (now >= net_deadline)
        net_stop(3);
}

// No association or active probe. Consume only exact names configured by the
// owner. A timed-out, incomplete or superseded scan never generates an edge.
static void survey_tick(uint64_t now) {
    if (surveying) {
        int completed = atomic_load(&scan_result);
        if (!completed && now < scan_until)
            return;
        if (!completed)
            esp_wifi_scan_stop();
        uint16_t total = 0;
        bool valid = completed == 1 && esp_wifi_scan_get_ap_num(&total) == ESP_OK;
        uint8_t matches = 0;
        if (valid && (browsing_wifi || radio_check || scan_revision == plan_revision)) {
            for (unsigned j = 0; j < total; j++) {
                wifi_ap_record_t ap = {0};
                if (esp_wifi_scan_get_ap_record(&ap) != ESP_OK) {
                    valid = false;
                    break;
                }
                if (browsing_wifi || radio_check) {
                    bool supported = ap.authmode == WIFI_AUTH_WPA2_PSK ||
                                     ap.authmode == WIFI_AUTH_WPA_WPA2_PSK ||
                                     ap.authmode == WIFI_AUTH_WPA2_WPA3_PSK ||
                                     ap.authmode == WIFI_AUTH_WPA3_PSK;
                    add_name(&choices, ap.ssid, strnlen((char *)ap.ssid, 32), ap.rssi, supported);
                }
                for (int i = 0; i < autom.cfg.n; i++)
                    if (networks[i][0] && !strncmp((char *)ap.ssid, networks[i], 33))
                        matches |= 1u << i;
                erase_bytes(&ap, sizeof ap);
            }
        }
        esp_wifi_clear_ap_list();
        if (esp_wifi_stop() != ESP_OK)
            valid = false;
        surveying = false;
        if (valid) {
            surveys++;
            if (!browsing_wifi && !radio_check && scan_revision == plan_revision &&
                !automation_busy && atomic_load(&keep_alive))
                survey_result(matches, now);
        } else
            survey_errors++;
        if (radio_check) {
            char msg[50];
            snprintf(msg, sizeof msg, "WIFI CHECK %s names=%u", valid ? "OK" : "ERROR",
                     choices.count);
            usb_line(msg);
            if (!browsing_wifi)
                erase_bytes(&choices, sizeof choices);
            radio_check = false;
        }
        if (!valid && !browsing_wifi)
            BOARD_NOTE(BL_SCAN_WIFI, 0, 0);
        if (browsing_wifi)
            finish_list(valid);
        if (!browsing_wifi)
            next_survey = now + 28000;
        return;
    }
    if (wifi_started || busy || automation_busy || mode == LINKING)
        return;
    if (list_kind == 'B')
        return;
    if (list_kind != 'W' && !radio_check &&
        (!atomic_load(&keep_alive) || !wants_survey() || now < next_survey || now < 7000))
        return;
    // Don't compete for the radio while BLE is attempting to find the station.
    if (mode == SCANNING)
        return;
    browsing_wifi = list_kind == 'W';
    if (browsing_wifi)
        list_active = true;
    if (!net_init() || esp_wifi_start() != ESP_OK) {
        survey_errors++;
        next_survey = now + 20000;
        if (browsing_wifi)
            finish_list(false);
        if (radio_check)
            usb_line("WIFI CHECK ERROR");
        radio_check = false;
        return;
    }
    wifi_scan_config_t config = {.scan_type = WIFI_SCAN_TYPE_PASSIVE, .scan_time.passive = 160};
    scan_revision = plan_revision;
    atomic_store(&scan_result, 0);
    if (esp_wifi_scan_start(&config, false) != ESP_OK) {
        esp_wifi_stop();
        survey_errors++;
        next_survey = now + 15000;
        if (browsing_wifi)
            finish_list(false);
        if (radio_check)
            usb_line("WIFI CHECK ERROR");
        radio_check = false;
        return;
    }
    surveying = true;
    scan_until = now + 11000;
}
