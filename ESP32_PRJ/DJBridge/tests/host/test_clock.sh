#!/bin/bash
# Run the production SNTP and network-save state machine without radio hardware.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
awk '/^static void net_stop\(/{copy=1} /^static bool save_network\(/{copy=0} /^static bool net_command\(/{copy=1} /^static void survey_tick\(/{copy=0} copy' main/nettime.inc > "$tmp/clock.inc"
cat > "$tmp/clock.c" <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/time.h>
enum { IDLE, SCANNING, LINKING, WIFI_IF_STA, SNTP_OPMODE_POLL };
typedef int wifi_config_t;
static struct {int phase;} client;
static uint64_t tick,base_at,net_next,net_deadline;
static bool ntp_started,wifi_started,testing_net,net_manual,configured,surveying;
static bool list_kind,automation_busy,busy,station_ready=true,can_save=true;
static int time_source,zone,mode,ntp_failures,net_state,anchor_s,stops,saved;
static atomic_bool has_ip, network_time;
static uint8_t candidate_net;
#define esp_sntp_stop() ((void)0)
#define esp_wifi_disconnect() ((void)0)
#define esp_wifi_stop() (stops++)
#define esp_wifi_set_config(i,data) ((void)(data))
#define erase_bytes(p,n) memset(p,0,n)
#define now_ms() tick
#define net_status() ((void)0)
#define request_list(k) (list_kind=true)
#define line(text) ((void)0)
#define esp_sntp_setoperatingmode(m) ((void)0)
#define esp_sntp_setservername(i,n) ((void)0)
#define esp_sntp_set_time_sync_notification_cb(c) ((void)0)
#define esp_sntp_init() ((void)0)
#define clock_state() ((void)0)
static bool net_start(void){wifi_started=true;has_ip=false;return true;}
static bool calibrate(uint64_t t,int z,int source){(void)z;time_source=source;base_at=tick;return t>0;}
static bool write_item(const char *key,void *val,size_t n){
    (void)key;(void)n;if(!can_save)return false;saved=val?*(uint8_t*)val:0;return true;
}
static bool save_network(const char *text){testing_net=true;candidate_net=*text;return true;}
#define BOARD_NOTE(code,a,b) ((void)0)
#include "clock.inc"
int main(void) {
  tick=1000;
  net_tick(tick);
  assert(!wifi_started);
  assert(net_command("ntpset A"));
  surveying=true;net_tick(tick);assert(!wifi_started && !saved);
  surveying=false;net_tick(tick);assert(wifi_started && !saved);
  has_ip=true;net_tick(++tick);
  assert(ntp_started && saved=='A' && configured && !candidate_net);
  network_time=true;net_tick(++tick);
  assert(stops==1 && !wifi_started && !ntp_started && net_state==2);
  tick+=21000000;net_tick(tick);assert(!wifi_started);
  assert(net_command("ntpset B"));
  net_tick(++tick);
  tick=net_deadline;net_tick(tick);
  assert(stops==2 && !wifi_started && net_state==3 && saved=='A' && !candidate_net);
  uint64_t delay=net_next-tick;
  assert(net_command("ntpset C"));net_tick(++tick);
  can_save=false;has_ip=true;net_tick(++tick);
  assert(stops==3 && !wifi_started && saved=='A' && net_next-tick>delay);
  can_save=true;
  assert(net_command("ntpnow"));net_tick(++tick);
  assert(wifi_started);assert(net_command("ntpclear"));
  assert(!configured && !saved && !wifi_started && stops==4);
  puts("PASS SNTP state machine with simulated network: IP-gated save, invalid network timeout, backoff, no overlap, forget and Wi-Fi off");
}
C
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined "$tmp/clock.c" -o "$tmp/test"
"$tmp/test"
