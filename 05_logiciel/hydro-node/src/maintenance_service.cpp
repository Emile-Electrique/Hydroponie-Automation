#include "hc_net_timing.h"
#include "maintenance_service.h"

#include <ArduinoOTA.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <mdns.h>
#include <ping/ping_sock.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

#include "actuator_service.h"
#include "app_config.h"
#include "auth_service.h"
#include "config_store.h"
#include "control_service.h"
#include "hardware_profile.h"
#include "hc_json_writer.h"
#include "hc_outputs.h"
#include "ledger_store.h"
#include "mqtt_service.h"
#include "periph_service.h"
#include "node_identity.h"
#include "phec_service.h"
#include "shared_state.h"
#include "time_service.h"
#include "web_service.h"

// Defined by the Arduino core (cores/esp32/main.cpp) without a header declaration.
extern TaskHandle_t loopTaskHandle;

namespace maint {
namespace {

// ---------------------------------------------------------------------------
//  Networking: offline-first, with a bounded fallback
//
// The access point is a normal operating state, not an error. A node with no
// saved network serves the whole application from its own AP immediately. A
// node WITH a saved network tries it, and if it is not usable ten seconds
// after boot the AP comes up beside the station (AP+STA) while the station
// keeps retrying. Nothing here reboots the controller, and nothing here blocks
// dosing: this runs in the Arduino loop task, the lowest priority in the node.
// ---------------------------------------------------------------------------

// When the access point comes up and when it goes away is decided in
// hc_net_timing, against a clock a host test can drive. What is left here is
// the radio: starting it, stopping it, and reporting what it did.
using hc::kRetryFirstMs;
// One operator-submitted attempt, including DHCP.
const uint64_t kCandidateTimeoutUs = 20ull * 1000000ull;
// A scan result older than this is refreshed on demand.
const uint64_t kScanCacheUs = 15ull * 1000000ull;
// A new access-point name or key waits this long, so the answer to the request
// that changed it can still reach a client on the old one.
const uint64_t kApRestartDelayUs = 2ull * 1000000ull;
const int kScanMax = 16;

std::atomic<bool> g_net_changed(false);
std::atomic<bool> g_ota_changed(false);
std::atomic<bool> g_ap_enable_req(false);
std::atomic<bool> g_ap_disable_req(false);
std::atomic<bool> g_forget_req(false);
std::atomic<bool> g_scan_req(false);
std::atomic<uint64_t> g_reboot_at_us(0);

hc::ConfigBundle g_cfg;
char g_hostname[32];
char g_mdns_name[32];
uint64_t g_wifi_pw_hash = 0;
uint8_t g_wifi = kWifiOff;
uint8_t g_phase = kNetUnconfigured;
bool g_have_credentials = false;
bool g_creds_from_driver = false;
bool g_was_connected = false;
uint64_t g_unusable_since_us = 0;   // continuous time without a usable station
uint64_t g_station_ok_since_us = 0; // continuous time WITH a usable station
uint64_t g_next_retry_us = 0;
uint32_t g_retry_backoff_ms = kRetryFirstMs;

bool g_mdns = false;
bool g_conflict = false;

bool g_ap_active = false;
uint64_t g_ap_last_client_us = 0;
uint32_t g_ap_ready_ms = 0;
char g_ap_ssid[33];
uint64_t g_ap_pw_hash = 0;        // the key the running access point uses
uint64_t g_ap_restart_at_us = 0;  // 0 = no new name or key waiting
// A new SSID, password or hostname restarts the station after the same short
// delay, so the HTTP reply that carried the change reaches the browser first
// (21-Nov: the page otherwise saw an "unknown outcome" for a saved hostname).
uint64_t g_sta_restart_at_us = 0;  // 0 = nothing waiting

// The station just after the access point stopped: a few pings to the gateway
// show whether it still passes traffic (see stopAp()). Only when it does not is
// it re-associated, and the fallback access point is then held off while DHCP
// completes -- about 20 s against the installed router (2026-11-17), longer
// than the ten-second outage rule, which otherwise brought the access point
// straight back and repeated the cycle.
const uint32_t kGatewayPings = 4;
const uint64_t kGatewayCheckTimeoutUs = 8ull * 1000000ull;
const uint64_t kGatewaySessionLingerUs = 300ull * 1000ull;  // the ping task is back waiting
const uint64_t kReassocHoldOffUs = 45ull * 1000000ull;
esp_ping_handle_t g_gw_ping = NULL;
bool g_gw_console = false;  // the running session is the console's `ping`, not the check
std::atomic<uint32_t> g_gw_replies(0);
std::atomic<bool> g_gw_done(false);
uint64_t g_gw_started_us = 0;
uint64_t g_gw_done_seen_us = 0;
uint64_t g_ap_hold_off_until_us = 0;  // no fallback access point before this

// Captive portal: while the access point is up, every DNS name resolves to it,
// so the connectivity check a phone makes when it joins (Android
// generate_204, Apple hotspot-detect, Windows connecttest) reaches this node
// and is redirected to the application, which the phone then opens by itself.
// Short TTL: the answers must not outlive the phone's stay on this network.
DNSServer g_dns;
bool g_dns_running = false;
std::atomic<bool> g_portal(false);
char g_portal_url[32] = "";

// Credentials the operator just submitted. They live in RAM only until they
// actually work: a failed attempt must never replace the last working network.
struct Candidate {
  bool pending;
  char ssid[33];
  char password[65];
  uint64_t started_us;
};
Candidate g_cand;
std::atomic<uint8_t> g_cand_state(kCandIdle);
char g_cand_ssid[33] = {0};
SemaphoreHandle_t g_cand_mutex = NULL;

struct ScanEntry {
  char ssid[33];
  int8_t rssi;
  uint8_t auth;      // wifi_auth_mode_t
  bool supported;    // this firmware can join it with an SSID and a password
};
ScanEntry g_scan[kScanMax];
uint8_t g_scan_count = 0;
bool g_scan_running = false;
uint64_t g_scan_done_us = 0;
SemaphoreHandle_t g_scan_mutex = NULL;

bool g_ota_listening = false;
uint8_t g_ota_state = kOtaNeedsCredential;
uint32_t g_ota_failures = 0;
uint32_t g_ota_bytes = 0;
bool g_rollback_pending = false;
bool g_rollback_confirmed = false;

uint8_t g_reset_reason = 0;
uint64_t g_boot_us = 0;
uint64_t g_last_snapshot_us = 0;
char g_line[256];
size_t g_line_len = 0;
bool g_line_overflow = false;
uint32_t g_console_seq = 0;

inline uint64_t monoUs() { return (uint64_t)esp_timer_get_time(); }

// Connected AND holding an address. An association without DHCP is not a
// usable network, and IP services are what the application needs.
bool stationUsable() {
  return WiFi.status() == WL_CONNECTED && (uint32_t)WiFi.localIP() != 0;
}

uint64_t currentWifiPasswordHash() {
  hc::SecretConfig s;
  g_config.getSecrets(&s);
  const uint64_t h = hc::fnv1a64((const uint8_t *)s.wifi_password, strlen(s.wifi_password));
  memset(&s, 0, sizeof(s));
  return h;
}

uint64_t currentApPasswordHash() {
  hc::SecretConfig s;
  g_config.getSecrets(&s);
  const uint64_t h = hc::fnv1a64((const uint8_t *)s.ap_password, strlen(s.ap_password));
  memset(&s, 0, sizeof(s));
  return h;
}

bool driverHasCredentials() {
  wifi_config_t conf;
  memset(&conf, 0, sizeof(conf));
  return esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK && conf.sta.ssid[0] != 0;
}

// The authentication modes this firmware can actually join with an SSID and a
// password. An enterprise or captive-login network is reported honestly rather
// than presented as a wrong password.
bool authSupported(uint8_t mode) {
  switch (mode) {
  case WIFI_AUTH_OPEN:
  case WIFI_AUTH_WEP:
  case WIFI_AUTH_WPA_PSK:
  case WIFI_AUTH_WPA2_PSK:
  case WIFI_AUTH_WPA_WPA2_PSK:
  case WIFI_AUTH_WPA3_PSK:
  case WIFI_AUTH_WPA2_WPA3_PSK:
    return true;
  default:
    return false;  // enterprise, WAPI, and anything newer than this firmware
  }
}

// ---------------------------------------------------------------------------
//  Access point identity
// ---------------------------------------------------------------------------
// The operator's name when one is set (network.ap_ssid), exactly as entered.
// Otherwise the last four MAC digits, so the label on the enclosure matches
// what a phone shows: "HYDRO-A1B2", the whole default in capitals.
void buildApSsid() {
  if (g_cfg.network.ap_ssid[0] != '\0') {
    hc::copyString(g_ap_ssid, sizeof(g_ap_ssid), g_cfg.network.ap_ssid);
    return;
  }
  snprintf(g_ap_ssid, sizeof(g_ap_ssid), "Hydro-%s", g_identity.mac_hex + 8);
  for (char *p = g_ap_ssid; *p != '\0'; ++p) {
    if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
  }
}

// The default AP key is DERIVED from the node's own MAC by a documented rule,
// so the same value can be printed on the enclosure label and recovered later
// without USB. It is never the router's password, never a fixed factory secret
// shared by every unit, and never published over HTTP or MQTT. An operator may
// replace it (ap-password); clearing theirs brings this one back.
void deriveApPassword(char *out, size_t cap) {
  static const char kAlphabet[] = "abcdefghijkmnpqrstuvwxyz23456789";
  const uint64_t h = hc::fnv1a64((const uint8_t *)g_identity.mac_hex, strlen(g_identity.mac_hex));
  uint64_t v = h;
  size_t n = 0;
  while (n + 1 < cap && n < 12) {
    out[n++] = kAlphabet[v % (sizeof(kAlphabet) - 1)];
    v /= (sizeof(kAlphabet) - 1);
    if (v == 0) v = h ^ (0x9E3779B97F4A7C15ull + n);
  }
  out[n] = '\0';
}

// ---------------------------------------------------------------------------
//  Wi-Fi station
// ---------------------------------------------------------------------------
const char *powerSaveName(wifi_ps_type_t ps) {
  switch (ps) {
  case WIFI_PS_NONE:
    return "off";
  case WIFI_PS_MIN_MODEM:
    return "min_modem";
  case WIFI_PS_MAX_MODEM:
    return "max_modem";
  default:
    return "unknown";
  }
}

// Station power save stays off: the node is a server that must answer ARP and
// requests at any moment. WiFi.setSleep(false) sets it once, but the core only
// re-applies it when its cached value changes, and on hardware (2026-11-17) the
// switch from AP+STA back to STA left the driver in modem sleep: the node could
// still ping the gateway itself, yet stopped answering ARP from the LAN about
// ten seconds later, for minutes. So the driver is told directly, after every
// mode switch and every connection.
void keepStationAwake(const char *why) {
  wifi_ps_type_t ps = WIFI_PS_NONE;
  if (esp_wifi_get_ps(&ps) != ESP_OK || ps == WIFI_PS_NONE) return;
  const esp_err_t err = esp_wifi_set_ps(WIFI_PS_NONE);
  Serial.printf("Wi-Fi power save was %s %s: %s\n", powerSaveName(ps), why,
                err == ESP_OK ? "turned off" : "could NOT be turned off");
}

// The transmit power ceiling (hw::kWifiMaxTxPowerQdBm, or the console's value
// for this boot). The driver resets it on some mode changes, so it is enforced
// after each of them and checked by the network supervisor.
int8_t g_tx_cap_q = hw::kWifiMaxTxPowerQdBm;
uint64_t g_tx_checked_us = 0;

void capTxPower(const char *why) {
  int8_t q = 0;
  if (esp_wifi_get_max_tx_power(&q) != ESP_OK || q <= g_tx_cap_q) return;
  const esp_err_t err = esp_wifi_set_max_tx_power(g_tx_cap_q);
  int8_t now_q = q;
  esp_wifi_get_max_tx_power(&now_q);
  Serial.printf("Wi-Fi transmit power %.2f dBm %s: %s %.2f dBm\n", q / 4.0, why,
                err == ESP_OK ? "capped at" : "could NOT be capped, still", now_q / 4.0);
}

void beginStationAttempt(const char *ssid, const char *password) {
  WiFi.persistent(false);   // attempts never rewrite the driver's flash record
  WiFi.setHostname(g_hostname);
  WiFi.mode(g_ap_active ? WIFI_AP_STA : WIFI_STA);
  capTxPower("before the connection");
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  if (ssid != NULL && ssid[0] != '\0') {
    WiFi.begin(ssid, password);
  } else {
    WiFi.begin();  // credentials already held by the driver's own storage
  }
  g_was_connected = false;
}

void startStation() {
  g_config.get(&g_cfg);
  hc::copyString(g_hostname, sizeof(g_hostname),
                 g_cfg.network.hostname[0] ? g_cfg.network.hostname : g_identity.default_hostname);
  hc::SecretConfig s;
  g_config.getSecrets(&s);
  // The SSID alone is a saved network: an open network has no password.
  const bool saved = g_cfg.network.wifi_ssid[0] != '\0';
  if (saved) {
    beginStationAttempt(g_cfg.network.wifi_ssid, s.wifi_password);
    g_have_credentials = true;
    g_creds_from_driver = false;
  } else if (driverHasCredentials()) {
    // Held by the Wi-Fi driver's own storage, for example from the previous
    // firmware. Used, never read out or exposed.
    beginStationAttempt(NULL, NULL);
    g_have_credentials = true;
    g_creds_from_driver = true;
  } else {
    // Nothing saved: the station is left idle. Repeatedly calling begin() on an
    // unset network would only burn radio time and log noise.
    WiFi.persistent(false);
    WiFi.setHostname(g_hostname);
    WiFi.mode(WIFI_AP_STA);
    capTxPower("at radio start");
    g_have_credentials = false;
    g_creds_from_driver = false;
  }
  g_wifi_pw_hash = hc::fnv1a64((const uint8_t *)s.wifi_password, strlen(s.wifi_password));
  memset(&s, 0, sizeof(s));
  g_wifi = g_have_credentials ? kWifiConnecting : kWifiNoCredentials;
  g_unusable_since_us = 0;
  g_station_ok_since_us = 0;
  g_retry_backoff_ms = kRetryFirstMs;
  g_next_retry_us = monoUs() + (uint64_t)kRetryFirstMs * 1000ull;
}

void startMdns() {
  if (g_mdns) return;
  char name[32];
  hc::copyString(name, sizeof(name), g_hostname);
  g_conflict = false;
  // Probe before claiming the name: another device answering for it is a
  // collision; the node then uses its MAC-derived name. Direct IP always works.
  if (mdns_init() == ESP_OK) {
    esp_ip4_addr_t addr;
    memset(&addr, 0, sizeof(addr));
    if (mdns_query_a(name, 1500, &addr) == ESP_OK && addr.addr != 0 && addr.addr != (uint32_t)WiFi.localIP()) {
      g_conflict = true;
    }
    mdns_free();
  }
  if (g_conflict) {
    log_w("mdns: '%s.local' already answered by another device", name);
    snprintf(name, sizeof(name), "hydro-%s", g_identity.mac_hex + 6);
  }
  g_mdns = MDNS.begin(name);
  if (g_mdns) {
    MDNS.addService("http", "tcp", app::kHttpPort);
    if (g_ota_listening) MDNS.enableArduino(app::kOtaPort, true);
  }
  hc::copyString(g_mdns_name, sizeof(g_mdns_name), name);
}

void onConnected() {
  log_i("wifi: connected, IP %s", WiFi.localIP().toString().c_str());
  keepStationAwake("on connection");
  g_time.configure(g_cfg.network.ntp_host, g_cfg.network.tz, g_cfg.network.holdover_ms);
  startMdns();
}

// ---------------------------------------------------------------------------
//  Access point
// ---------------------------------------------------------------------------
void startCaptivePortal() {
  if (g_dns_running) return;
  const IPAddress ip = WiFi.softAPIP();
  if ((uint32_t)ip == 0) return;
  g_dns.setErrorReplyCode(DNSReplyCode::NoError);
  g_dns.setTTL(5);
  g_dns_running = g_dns.start(53, "*", ip);
  snprintf(g_portal_url, sizeof(g_portal_url), "http://%u.%u.%u.%u/", ip[0], ip[1], ip[2], ip[3]);
  g_portal.store(g_dns_running);
  if (!g_dns_running) log_e("wifi: captive-portal DNS did not start");
}

void stopCaptivePortal() {
  g_portal.store(false);
  if (!g_dns_running) return;
  g_dns.stop();
  g_dns_running = false;
}

// The network the Wi-Fi driver keeps in its own flash record, independently of
// this firmware's configuration: an older firmware (the validated one, or
// revision 2.1) may have left one there, and startStation() uses it when
// nothing is saved. Forgetting the network must erase it too, or the node
// would rejoin it at the next boot instead of serving its access point.
void eraseDriverNetwork() {
  wifi_config_t empty;
  memset(&empty, 0, sizeof(empty));
  WiFi.disconnect(false, false);
  esp_wifi_set_storage(WIFI_STORAGE_FLASH);
  const esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &empty);
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  Serial.printf("Wi-Fi driver's own stored network %s\n", err == ESP_OK ? "erased" : "could NOT be erased");
}

bool startAp() {
  if (g_ap_active) return true;
  hc::SecretConfig s;
  g_config.getSecrets(&s);
  if (s.ap_password[0] == '\0') {
    deriveApPassword(s.ap_password, sizeof(s.ap_password));
    g_config.commitSecrets(s);
  }
  buildApSsid();
  // AP+STA on purpose: the node hosts the application while it scans for and
  // attempts a router connection. One radio serves both, so while the station
  // is associated the access point takes the station's channel: asking for
  // another one (channel 1 was fixed here) is a channel change for the radio
  // the station is using.
  const int32_t sta_channel = stationUsable() ? WiFi.channel() : 0;
  const int channel = sta_channel >= 1 && sta_channel <= 13 ? (int)sta_channel : 1;
  WiFi.mode(WIFI_AP_STA);
  const bool ok = WiFi.softAP(g_ap_ssid, s.ap_password, channel, 0, 4);
  capTxPower("with the access point");
  g_ap_pw_hash = hc::fnv1a64((const uint8_t *)s.ap_password, strlen(s.ap_password));
  if (ok) {
    g_ap_active = true;
    g_ap_last_client_us = monoUs();
    g_ap_ready_ms = (uint32_t)(monoUs() / 1000ull);
    // Local commissioning only: never published over MQTT or HTTP.
    Serial.printf("\nAccess point \"%s\" ready at %s after %lu ms, WPA2 password: %s\n", g_ap_ssid,
                  WiFi.softAPIP().toString().c_str(), (unsigned long)g_ap_ready_ms, s.ap_password);
    startCaptivePortal();
  }
  memset(&s, 0, sizeof(s));
  return ok;
}

void onGatewayReply(esp_ping_handle_t, void *) { g_gw_replies.fetch_add(1); }
void onGatewayEnd(esp_ping_handle_t, void *) { g_gw_done.store(true); }

// One ping session at a time: the post-AP gateway check, or the console's
// `ping` (a diagnostic: whether the node reaches a LAN host from its side).
bool startPingSession(const IPAddress &to, bool console) {
  if (g_gw_ping != NULL) return false;
  if ((uint32_t)to == 0) return false;
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  ip_addr_t target;
  memset(&target, 0, sizeof(target));
  IP_ADDR4(&target, to[0], to[1], to[2], to[3]);
  cfg.target_addr = target;
  cfg.count = kGatewayPings;
  cfg.interval_ms = 500;
  cfg.timeout_ms = 1000;
  cfg.data_size = 32;
  esp_ping_callbacks_t cbs;
  memset(&cbs, 0, sizeof(cbs));
  cbs.on_ping_success = &onGatewayReply;
  cbs.on_ping_end = &onGatewayEnd;
  g_gw_replies.store(0);
  g_gw_done.store(false);
  g_gw_done_seen_us = 0;
  if (esp_ping_new_session(&cfg, &cbs, &g_gw_ping) != ESP_OK) {
    g_gw_ping = NULL;
    return false;
  }
  g_gw_console = console;
  g_gw_started_us = monoUs();
  esp_ping_start(g_gw_ping);
  return true;
}

void startGatewayCheck() { startPingSession(WiFi.gatewayIP(), false); }

// Called from the network supervisor. The session is deleted from here, never
// from its own callback, and only once its task is back waiting.
void serviceGatewayCheck(uint64_t now) {
  if (g_gw_ping == NULL) return;
  if (g_gw_done.load()) {
    if (g_gw_done_seen_us == 0) g_gw_done_seen_us = now;
    if (now - g_gw_done_seen_us < kGatewaySessionLingerUs) return;
  } else if (now - g_gw_started_us < kGatewayCheckTimeoutUs) {
    return;
  } else {
    esp_ping_stop(g_gw_ping);
  }
  esp_ping_delete_session(g_gw_ping);
  g_gw_ping = NULL;
  const uint32_t replies = g_gw_replies.load();
  if (g_gw_console) {
    Serial.printf("ping: %lu of %lu replies\n", (unsigned long)replies, (unsigned long)kGatewayPings);
    return;
  }
  if (replies > 0) {
    Serial.printf("Station checked: the gateway answered %lu of %lu pings after the access point stopped\n",
                  (unsigned long)replies, (unsigned long)kGatewayPings);
    return;
  }
  if (!stationUsable()) return;  // already down: the outage rules take it from here
  Serial.println("Station passed no traffic after the access point stopped: re-associating");
  WiFi.reconnect();
  g_ap_hold_off_until_us = now + kReassocHoldOffUs;
}

// The access point goes; the station stays. On hardware (2026-11-17, ESP32 and
// arduino-esp32 2.0.17, an open router on channel 6), stopping it with
// softAPdisconnect(false) -- which first re-applies a blank configuration to
// the RUNNING access point -- followed by the mode switch left the station
// associated (status connected, RSSI updating) but answering nothing, not even
// ARP, until the router dropped it minutes later. Now the mode switch alone
// removes the access point, and the gateway check above confirms the station
// still passes traffic, re-associating it only if it does not.
void stopAp() {
  if (!g_ap_active) return;
  const bool check = stationUsable();
  stopCaptivePortal();
  WiFi.mode(WIFI_STA);
  g_ap_active = false;
  Serial.println("Access point stopped: the saved network is in use");
  keepStationAwake("after the switch to station only");
  capTxPower("after the switch to station only");
  if (check) startGatewayCheck();
}

// A new name or key on the running access point. softAP() reconfigures it in
// place: its clients are dropped and rejoin with the new settings. Never a
// reboot, and the station is not touched.
void restartAp() {
  if (!g_ap_active) return;
  g_ap_active = false;
  if (!startAp()) log_e("wifi: access point did not restart with its new name or key");
}

// ---------------------------------------------------------------------------
//  Scanning
// ---------------------------------------------------------------------------
void collectScan(int found) {
  if (g_scan_mutex == NULL || xSemaphoreTake(g_scan_mutex, pdMS_TO_TICKS(50)) != pdTRUE) return;
  g_scan_count = 0;
  for (int i = 0; i < found && g_scan_count < kScanMax; ++i) {
    const String ssid = WiFi.SSID(i);
    if (ssid.length() == 0) continue;  // hidden: entered by hand instead
    bool duplicate = false;
    for (uint8_t k = 0; k < g_scan_count; ++k) {
      if (strcmp(g_scan[k].ssid, ssid.c_str()) == 0) {
        duplicate = true;
        if (WiFi.RSSI(i) > g_scan[k].rssi) g_scan[k].rssi = (int8_t)WiFi.RSSI(i);
        break;
      }
    }
    if (duplicate) continue;
    ScanEntry &e = g_scan[g_scan_count++];
    hc::copyString(e.ssid, sizeof(e.ssid), ssid.c_str());
    e.rssi = (int8_t)WiFi.RSSI(i);
    e.auth = (uint8_t)WiFi.encryptionType(i);
    e.supported = authSupported(e.auth);
  }
  g_scan_done_us = monoUs();
  xSemaphoreGive(g_scan_mutex);
  WiFi.scanDelete();
}

// Scans and connection attempts share one radio, so they are serialized: a
// scan is never started while a submitted attempt is in flight.
void serviceScan(uint64_t now) {
  if (g_scan_running) {
    const int r = WiFi.scanComplete();
    if (r >= 0) {
      collectScan(r);
      g_scan_running = false;
    } else if (r == WIFI_SCAN_FAILED) {
      g_scan_running = false;
      g_scan_done_us = now;
    }
    return;
  }
  if (!g_scan_req.exchange(false)) return;
  if (g_cand.pending) return;  // the operator's attempt owns the radio
  WiFi.scanNetworks(true, true);
  g_scan_running = true;
}

// ---------------------------------------------------------------------------
//  Candidate credentials
// ---------------------------------------------------------------------------
// The last working configuration is kept until the new one actually works.
void promoteCandidate() {
  hc::ConfigBundle next;
  g_config.get(&next);
  hc::copyString(next.network.wifi_ssid, sizeof(next.network.wifi_ssid), g_cand.ssid);
  next.network.revision++;
  // The global revision too: the control task and the page adopt a commit
  // made outside them only when config_revision moves. Without it (found on
  // the COM7 board, 2026-11-20) they kept the old, empty SSID, and the next
  // setting saved from the page wrote it back over the working network.
  next.config_revision++;
  hc::SecretConfig s;
  g_config.getSecrets(&s);
  hc::copyString(s.wifi_password, sizeof(s.wifi_password), g_cand.password);
  g_config.commitSecrets(s);
  memset(&s, 0, sizeof(s));
  g_config.commit(next);
  g_config.get(&g_cfg);
  g_wifi_pw_hash = hc::fnv1a64((const uint8_t *)g_cand.password, strlen(g_cand.password));
  g_have_credentials = true;
  g_creds_from_driver = false;
  log_i("wifi: '%s' saved as the working network", g_cand.ssid);
}

void abandonCandidate(uint8_t reason) {
  g_cand_state.store(reason);
  memset(g_cand.password, 0, sizeof(g_cand.password));
  g_cand.pending = false;
  // Back to whatever was working before, without touching what is stored.
  startStation();
  g_phase = g_have_credentials ? (uint8_t)kNetFallbackAp : (uint8_t)kNetUnconfigured;
}

void serviceCandidate(uint64_t now) {
  if (!g_cand.pending) return;
  if (stationUsable() && WiFi.SSID() == String(g_cand.ssid)) {
    promoteCandidate();
    g_cand_state.store(kCandConnected);
    memset(g_cand.password, 0, sizeof(g_cand.password));
    g_cand.pending = false;
    g_phase = kNetStation;
    g_station_ok_since_us = now;
    onConnected();
    return;
  }
  if (now - g_cand.started_us < kCandidateTimeoutUs) {
    // Report the driver's own verdict when it has one: a refused password and
    // an absent network are different problems.
    const wl_status_t st = WiFi.status();
    if (st == WL_CONNECT_FAILED) return abandonCandidate(kCandBadAuth);
    if (st == WL_NO_SSID_AVAIL) return abandonCandidate(kCandNotFound);
    // Associated with the access point but no DHCP lease yet: the page shows
    // « Obtention d'une adresse… » instead of a generic « Connexion… ».
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK && strcmp((const char *)ap.ssid, g_cand.ssid) == 0) {
      g_cand_state.store(kCandObtainingIp);
    }
    return;
  }
  abandonCandidate(WiFi.status() == WL_CONNECTED ? (uint8_t)kCandNoIp : (uint8_t)kCandTimeout);
}

// ---------------------------------------------------------------------------
//  The state machine
// ---------------------------------------------------------------------------
void superviseNetwork(uint64_t now) {
  serviceScan(now);
  serviceCandidate(now);
  serviceGatewayCheck(now);
  if (now - g_tx_checked_us >= 2000000ull) {
    g_tx_checked_us = now;
    capTxPower("found");  // silent unless the driver raised it again
  }

  const bool usable = stationUsable();
  if (usable) {
    if (!g_was_connected) onConnected();
    keepStationAwake("while connected");  // silent unless something re-enabled it
    g_was_connected = true;
    g_wifi = kWifiConnected;
    g_unusable_since_us = 0;
    if (g_station_ok_since_us == 0) g_station_ok_since_us = now;
    g_retry_backoff_ms = kRetryFirstMs;
    if (!g_cand.pending) g_phase = g_ap_active ? kNetFallbackAp : kNetStation;
  } else {
    g_station_ok_since_us = 0;
    if (g_unusable_since_us == 0) {
      g_unusable_since_us = now;
      // The driver's own reconnection (and stopAp's re-association) gets the
      // first go. An immediate retry from here only collided with it on
      // hardware ("sta is connecting", connect failed 0x3007).
      g_next_retry_us = now + (uint64_t)g_retry_backoff_ms * 1000ull;
    }
    if (!g_have_credentials) {
      g_wifi = kWifiNoCredentials;
    } else {
      g_wifi = g_was_connected ? kWifiDisconnected : kWifiConnecting;
    }
    if (!g_cand.pending) {
      g_phase = g_ap_active ? kNetFallbackAp
                            : (g_have_credentials ? kNetBootAttempt : kNetUnconfigured);
    }
  }

  if (g_ap_active && WiFi.softAPgetStationNum() > 0) g_ap_last_client_us = now;

  hc::NetTiming t;
  t.now_us = now;
  t.have_credentials = g_have_credentials;
  t.station_usable = usable;
  t.was_connected = g_was_connected;
  t.unusable_since_us = g_unusable_since_us;
  t.station_ok_since_us = g_station_ok_since_us;
  t.last_client_us = g_ap_last_client_us;
  t.candidate_pending = g_cand.pending;

  // --- when the access point comes up -------------------------------------
  // Not during the hold-off that follows a deliberate re-association.
  if (!g_ap_active && now >= g_ap_hold_off_until_us) {
    const uint8_t why = hc::apShouldServe(t);
    if (why != hc::kApReasonNone) {
      if (why != hc::kApReasonUnconfigured) {
        log_w("wifi: no usable station %s; access point enabled",
              why == hc::kApReasonOutage ? "for ten seconds" : "ten seconds after boot");
      }
      startAp();
    }
  }

  // --- background retries, bounded ----------------------------------------
  if (g_have_credentials && !usable && !g_cand.pending && now >= g_next_retry_us) {
    WiFi.reconnect();  // never a reboot
    g_retry_backoff_ms = hc::nextRetryBackoffMs(g_retry_backoff_ms);
    g_next_retry_us = now + (uint64_t)g_retry_backoff_ms * 1000ull;
  }

  // --- when the access point goes down ------------------------------------
  if (g_ap_active && hc::apMayStop(t)) stopAp();
}

void applyNetworkChange() {
  // Only the network section is compared; the full copy is then refreshed in
  // place (no second 2.3 KB bundle kept for this).
  hc::NetworkConfig next;
  g_config.getNetwork(&next);
  const bool ssid_changed = strcmp(next.wifi_ssid, g_cfg.network.wifi_ssid) != 0;
  const bool host_changed = strcmp(next.hostname, g_cfg.network.hostname) != 0;
  const bool pw_changed = currentWifiPasswordHash() != g_wifi_pw_hash;
  const bool ap_changed = strcmp(next.ap_ssid, g_cfg.network.ap_ssid) != 0 ||
                          currentApPasswordHash() != g_ap_pw_hash;
  g_config.get(&g_cfg);
  // An access point that is down takes its new name and key when it next starts.
  if (ap_changed && g_ap_active) g_ap_restart_at_us = monoUs() + kApRestartDelayUs;
  g_time.configure(g_cfg.network.ntp_host, g_cfg.network.tz, g_cfg.network.holdover_ms);
  if (host_changed && g_mdns) {
    MDNS.end();
    g_mdns = false;
  }
  if ((ssid_changed || pw_changed || host_changed) && !g_cand.pending) {
    g_sta_restart_at_us = monoUs() + kApRestartDelayUs;
  }
}

// ---------------------------------------------------------------------------
//  OTA
// ---------------------------------------------------------------------------
void resumeAfterOta() {
  mqtt::resume();
  control::exitOta(false);
}

void offerOtaRecord(const hc::OtaInfo &info) {
  hc::RecordTime t;
  g_time.stamp(monoUs(), &t);
  mqtt::offerOta(info, t, g_config.revision());  // published only if the broker is connected now
}

void onOtaStart() {
  g_ota_state = kOtaQuiescing;
  g_ota_bytes = 0;
  if (ArduinoOTA.getCommand() != U_FLASH) {
    log_e("OTA: non-application image refused");
    Update.abort();
    g_ota_state = kOtaFailed;
    return;
  }
  // 1) Every output OFF at once (never waits for storage or network); manual
  //    latches end here and are not restored.
  actuator::setMaintenance(true);
  // 2) Controller: OTA maintenance, interrupted action and manual runs
  //    accounted, ledger committed.
  const bool control_ok = control::enterOta(3000);
  hc::OtaInfo info;
  memset(&info, 0, sizeof(info));
  info.dosing_stopped = 1;
  info.detail = "application_image";
  offerOtaRecord(info);
  delay(200);  // lets a connected transport publish that current record
  // 3) Transport announces the maintenance and stops publishing.
  mqtt::quiesce(2000);
  if (!control_ok) {
    log_e("OTA: maintenance barrier not reached; update refused");
    Update.abort();
    ++g_ota_failures;
    resumeAfterOta();
    g_ota_state = kOtaFailed;
    return;
  }
  g_ota_state = kOtaActive;
  log_i("OTA: outputs OFF, control state committed; writing image");
}

void onOtaProgress(unsigned int done, unsigned int total) {
  (void)total;
  g_ota_bytes = done;
}

void onOtaEnd() { log_i("OTA: image written; restarting into the ordinary recovery policy"); }

void onOtaError(ota_error_t error) {
  ++g_ota_failures;
  log_e("OTA: error %d after %lu bytes", (int)error, (unsigned long)g_ota_bytes);
  const uint8_t stage = g_ota_state;
  resumeAfterOta();
  hc::OtaInfo info;
  memset(&info, 0, sizeof(info));
  info.failed = 1;
  info.error_code = (int32_t)error;
  info.stage = stage;
  info.bytes_written = g_ota_bytes;
  info.detail = "arduino_ota_error";
  offerOtaRecord(info);
  g_ota_state = kOtaFailed;
}

void startOtaIfPossible() {
  if (g_ota_listening) {
    ArduinoOTA.end();
    g_ota_listening = false;
  }
  hc::SecretConfig s;
  g_config.getSecrets(&s);
  if (s.ota_password[0] == '\0') {
    memset(&s, 0, sizeof(s));
    g_ota_state = kOtaNeedsCredential;
    return;
  }
  ArduinoOTA.setPort(app::kOtaPort);
  ArduinoOTA.setHostname(g_mdns_name[0] ? g_mdns_name : g_hostname);
  ArduinoOTA.setPassword(s.ota_password);
  memset(&s, 0, sizeof(s));
  ArduinoOTA.setMdnsEnabled(false);  // mDNS is managed above (collision handling)
  ArduinoOTA.setRebootOnSuccess(true);
  // A label that matches no partition: filesystem images are refused, so an
  // OTA can never overwrite a data partition.
  ArduinoOTA.setPartitionLabel("hydro-fs-ota-refused");
  ArduinoOTA.onStart(&onOtaStart);
  ArduinoOTA.onEnd(&onOtaEnd);
  ArduinoOTA.onProgress(&onOtaProgress);
  ArduinoOTA.onError(&onOtaError);
  ArduinoOTA.begin();
  if (g_mdns) MDNS.enableArduino(app::kOtaPort, true);
  g_ota_listening = true;
  if (g_ota_state != kOtaFailed) g_ota_state = kOtaReady;
}

void confirmRollbackIfHealthy(uint64_t now) {
  if (g_rollback_confirmed || !g_rollback_pending) return;
  if (now - g_boot_us < (uint64_t)app::kRollbackConfirmMs * 1000ull) return;
  // Local health only: a missing broker, PC or time server must not roll back
  // a good image. The control task must be publishing its snapshot.
  uint64_t updated = 0;
  if (g_state.lock(20)) {
    updated = g_state.mut().ctl.updated_us;
    g_state.unlock();
  }
  if (updated == 0 || now - updated > 5000000ull) return;
  if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
    g_rollback_confirmed = true;
    g_rollback_pending = false;
    log_i("OTA: running image confirmed healthy; rollback cancelled");
  }
}

// ---------------------------------------------------------------------------
//  Serial console
// ---------------------------------------------------------------------------
void printResult(const char *id) {
  hc::RequestRecord rec;
  const uint64_t until = monoUs() + 3000000ull;
  while (monoUs() < until) {
    if (control::lookupRequest(id, &rec) && rec.done) {
      Serial.printf("[%u] %s\n", (unsigned)rec.http_status, rec.result);
      return;
    }
    delay(20);
  }
  Serial.println("submitted; result still pending");
}

bool submit(ControlMsg &m, const char *json, size_t len) {
  snprintf(m.request_id, sizeof(m.request_id), "console-%lu-%lu", (unsigned long)(monoUs() / 1000000ull),
           (unsigned long)++g_console_seq);
  m.body_hash = hc::fnv1a64((const uint8_t *)json, len);
  if (control::beginRequest(m.request_id, m.body_hash, NULL) != hc::kReqNew) {
    Serial.println("error: request cache busy");
    return false;
  }
  if (!control::post(m, 200)) {
    if (m.json != NULL) free(m.json);
    control::completeRequest(m.request_id, m.body_hash, 503, "{\"ok\":false,\"code\":\"controller_busy\"}");
    Serial.println("error: controller busy");
    return false;
  }
  printResult(m.request_id);
  return true;
}

void submitJson(uint8_t type, uint8_t object, const char *json, size_t len) {
  static ControlMsg m;
  controlMsgClear(&m, type);
  hc::copyString(m.source, sizeof(m.source), "serial_console");
  m.config_object = object;
  m.startup_policy = hc::kStartupPolicyKeep;
  if (type == kCtlConfig) {
    static hc::ConfigBundle *cfg = new hc::ConfigBundle();
    g_config.get(cfg);
    m.expected_revision = hc::objectRevision(*cfg, object);
  }
  m.json = (char *)malloc(len + 1);
  if (m.json == NULL) return;
  memcpy(m.json, json, len);
  m.json[len] = '\0';
  m.json_len = len;
  m.expected_control_revision = hc::kUnsetU32;
  submit(m, json, len);
}

void setField(const char *key, const char *str_value, long num_value, int kind, bool secret) {
  char buf[256];
  hc::JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.key("values");
  w.beginObject();
  if (kind == 0) {
    w.kvStr(key, str_value);
  } else if (kind == 3) {
    w.key(key);  // null: back to the default
    w.valueNull();
  } else if (kind == 1) {
    w.kvI64(key, num_value);
  } else {
    w.kvBool(key, num_value != 0);
  }
  w.endObject();
  w.endObject();
  if (!w.ok()) {
    Serial.println("error: value too long");
  } else {
    submitJson(secret ? kCtlSecrets : kCtlConfig, hc::kObjNetwork, buf, w.length());
  }
  memset(buf, 0, sizeof(buf));
}

void maintenanceCommand(uint8_t action, const char *arg, bool needs_confirm) {
  if (needs_confirm && strcmp(arg, "CONFIRM") != 0) {
    Serial.println("refused: append CONFIRM to run this maintenance operation");
    return;
  }
  static ControlMsg m;
  controlMsgClear(&m, kCtlMaintenance);
  hc::copyString(m.source, sizeof(m.source), "serial_console");
  m.maint_action = action;
  char tag[24];
  snprintf(tag, sizeof(tag), "maintenance:%u", (unsigned)action);
  submit(m, tag, strlen(tag));
}

void simpleCommand(uint8_t type) {
  static ControlMsg m;
  controlMsgClear(&m, type);
  hc::copyString(m.source, sizeof(m.source), "serial_console");
  char tag[24];
  snprintf(tag, sizeof(tag), "console:%u", (unsigned)type);
  submit(m, tag, strlen(tag));
}

void printOutputs() {
  ActuatorSnap a;
  if (!g_state.lock(100)) return;
  a = g_state.mut().act;
  g_state.unlock();
  const uint64_t now = monoUs();
  static hc::ConfigBundle *cfg = new hc::ConfigBundle();
  g_config.get(cfg);
  Serial.printf("owner %s  generation %lu  schedules %s%s\n", hc::outputOwnerName(a.owner),
                (unsigned long)a.generation, a.schedules_suspended ? "SUSPENDED" : "active",
                app::kSimulation ? "  [SIMULATION: pins held OFF]" : "");
  for (uint8_t ch = 0; ch < hc::kOutputCount; ++ch) {
    const bool on = ((a.commanded >> ch) & 1u) != 0;
    const uint64_t since = a.on_since_us[ch];
    Serial.printf("  %-15s GPIO%-2u %s", hc::outputInstanceName(ch), (unsigned)hw::kOutputPins[ch], on ? "ON " : "off");
    if (since != 0 && now > since) Serial.printf("  manual latch %lu s", (unsigned long)((now - since) / 1000000ull));
    Serial.println(ch == hc::kOutSpare                          ? "  (unused MOSFET output, not connected)"
                   : !hc::outputConnected(cfg->schedule, ch) ? "  (no relay wired on this machine: held OFF)"
                                                             : "");
  }
}

void printTasks() {
  SystemSnap sys;
  if (!g_state.lock(100)) return;
  sys = g_state.mut().sys;
  g_state.unlock();
  for (uint8_t t = 0; t < kTaskCount; ++t) {
    if (sys.stack_size[t] == 0) {
      Serial.printf("  %-10s not running\n", taskSlotName(t));
    } else {
      Serial.printf("  %-10s stack %5lu bytes  minimum free %5lu bytes\n", taskSlotName(t),
                    (unsigned long)sys.stack_size[t], (unsigned long)sys.stack_free_min[t]);
    }
  }
  Serial.printf("heap free %lu  minimum %lu  largest block %lu\n", (unsigned long)sys.heap_free,
                (unsigned long)sys.heap_min, (unsigned long)sys.heap_largest);
}

void sampleStacks(uint32_t *size, uint32_t *free_min) {
  static TaskHandle_t async_tcp = NULL;
  if (async_tcp == NULL) async_tcp = xTaskGetHandle("async_tcp");
  const TaskHandle_t handles[kTaskCount] = {phec::taskHandle(), control::taskHandle(), mqtt::taskHandle(),
                                            async_tcp, loopTaskHandle, periph::taskHandle()};
  const uint32_t sizes[kTaskCount] = {app::kPhecStack, app::kControlStack, app::kMqttStack,
                                      (uint32_t)CONFIG_ASYNC_TCP_STACK_SIZE, (uint32_t)getArduinoLoopTaskStackSize(),
                                      periph::stackBytes()};
  for (uint8_t t = 0; t < kTaskCount; ++t) {
    size[t] = handles[t] != NULL ? sizes[t] : 0;
    free_min[t] = handles[t] != NULL ? (uint32_t)uxTaskGetStackHighWaterMark(handles[t]) : 0;
  }
}

void printStatus() {
  // A console command: the copy is taken from the heap for the time it takes
  // to print, not kept as a static for the life of the node.
  std::unique_ptr<SharedState> holder(new (std::nothrow) SharedState());
  if (!holder) {
    Serial.println("status: not enough memory");
    return;
  }
  SharedState &s = *holder;
  if (!g_state.snapshot(&s, 100)) return;
  {
    char shown[hc::kMachineNameMax + 8];
    hc::machineDisplayName(g_cfg.network, g_identity.mac_hex, shown, sizeof(shown));
    Serial.printf("machine \"%s\"%s  device_id %s%s%s\n", shown, g_cfg.network.machine_name[0] ? "" : " (default)",
                  g_identity.node_id, g_cfg.network.location[0] ? "  location " : "", g_cfg.network.location);
  }
  Serial.printf("node %s  boot %s  seq %u  firmware %s (%s)%s\n", g_identity.node_id, g_identity.boot_id_hex,
                (unsigned)g_identity.boot_seq, app::kFirmwareVersion, app::kBuildId,
                app::kSimulation ? "  SIMULATION" : "");
  wifi_ps_type_t ps = WIFI_PS_NONE;
  const bool ps_known = esp_wifi_get_ps(&ps) == ESP_OK;
  Serial.printf("wifi %s ip %s rssi %d  hostname %s%s  AP %s  power save %s\n", wifiStateName(s.net.wifi), s.net.ip,
                s.net.rssi, s.net.hostname, s.net.hostname_conflict ? " (collision)" : "",
                s.net.ap_active ? s.net.ap_ssid : "off", ps_known ? powerSaveName(ps) : "unknown");
  int8_t tx_q = 0;
  esp_wifi_get_max_tx_power(&tx_q);
  if (s.net.wifi == kWifiConnected) {
    Serial.printf("station bssid %s  channel %ld  gateway %s  tx power %.2f dBm\n", WiFi.BSSIDstr().c_str(),
                  (long)WiFi.channel(), WiFi.gatewayIP().toString().c_str(), tx_q / 4.0);
  } else {
    Serial.printf("tx power %.2f dBm\n", tx_q / 4.0);
  }
  Serial.printf("pc logging %s  mqtt %s  collector %s  published %lu  discarded %lu  (live only: nothing stored)\n",
                s.net.mqtt_task_running ? "on" : "off", brokerStateName(s.net.broker),
                hc::collectorReadinessName(s.net.collector), (unsigned long)s.net.records_published,
                (unsigned long)s.net.records_discarded);
  Serial.printf("clock %s %s  config %s  ledger %s  ota %s\n", hc::timeQualityName(s.time.quality), s.time.local_time,
                configStoreStateName(s.stor.config_state), ledgerStoreStateName(s.stor.ledger_state),
                otaStateName(s.sys.ota));
  Serial.printf("loops EC %s pH %s  phase %s  action %s  hold %s  session %s\n",
                s.ctl.st.ec_loop.enabled ? (s.ctl.st.ec_loop.regulating ? "on" : "blocked") : "off",
                s.ctl.st.ph_loop.enabled ? (s.ctl.st.ph_loop.regulating ? "on" : "blocked") : "off",
                hc::phaseName(s.ctl.st.phase), hc::actionStateName(s.ctl.st.action_state),
                hc::holdReasonName(s.ctl.st.hold_reason), s.ctl.st.batch_active ? s.ctl.st.batch_id : "-");
  Serial.printf("ec phase %u/%u%s  ec %s  ph %s\n", (unsigned)(s.ctl.st.phase_index + 1),
                (unsigned)s.ctl.st.phase_count, s.ctl.st.phase_unknown ? " (timing unknown)" : "",
                hc::loopBlockName(s.ctl.st.ec_loop.blocked), hc::loopBlockName(s.ctl.st.ph_loop.blocked));
  Serial.printf("outputs owner %s  generation %lu  commanded 0x%02x  schedules %s\n", hc::outputOwnerName(s.act.owner),
                (unsigned long)s.act.generation, (unsigned)s.act.commanded,
                s.act.schedules_suspended ? "SUSPENDED" : "active");
  const PhecSnap &p = s.phec;
  char ph[16] = "-", ec[16] = "-", t[16] = "-";
  if (p.value[hc::kPhecPh] != hc::kUnsetI32) hc::formatFixed(p.value[hc::kPhecPh], 3, ph, sizeof(ph));
  if (p.value[hc::kPhecEc] != hc::kUnsetI32) hc::formatFixed(p.value[hc::kPhecEc], 5, ec, sizeof(ec));
  if (p.value[hc::kPhecTemp] != hc::kUnsetI32) hc::formatFixed(p.value[hc::kPhecTemp], 2, t, sizeof(t));
  Serial.printf("PHEC %s/%s  seq %lu  pH %s  EC %s mS/cm  %s degC  gates pH %s EC %s  raw %04X %04X %04X %04X %04X\n",
                hc::linkStateName(p.link), hc::measureStateName(p.measurement), (unsigned long)p.seq, ph, ec, t,
                hc::sensorGateName(p.ph_gate), hc::sensorGateName(p.ec_gate), p.raw[0], p.raw[1], p.raw[2], p.raw[3],
                p.raw[4]);
  if (s.ctl.st.sensor_fault_latched) Serial.printf("SENSOR FAULT latched: %s (acknowledge in the interface)\n", s.ctl.st.sensor_fault_code);
  Serial.printf("heap %lu (min %lu)  operator password %s\n", (unsigned long)s.sys.heap_free,
                (unsigned long)s.sys.heap_min, auth::provisioned() ? "set" : "NOT SET (run setup-code)");
}

void printConfig() {
  static hc::ConfigBundle *cfg = new hc::ConfigBundle();
  g_config.get(cfg);
  const hc::SecretPresence sp = g_config.presence();
  const size_t cap = 3072;
  char *buf = static_cast<char *>(malloc(cap));
  if (buf == NULL) return;
  for (uint8_t o = hc::kObjProfile; o <= hc::kObjLast; ++o) {
    hc::JsonWriter w(buf, cap);
    hc::writeObjectJson(w, *cfg, o, sp);
    Serial.printf("%s: %s\n", hc::configObjectName(o), w.ok() ? buf : "(too large)");
  }
  free(buf);
}

void printHelp() {
  Serial.println(
      "commands:\n"
      "  status | config | help\n"
      "  setup-code                     show the one-time web setup code\n"
      "  auth-password <password>       set the operator password (10-64 chars)\n"
      "  wifi-ssid <ssid> | wifi-password <passphrase|->  (- = open network, no password)\n"
      "  hostname <name> | ntp-host <host|-> | timezone <POSIX TZ>\n"
      "  machine-name <name|->          display name (1-32 bytes); - = the MAC-derived default\n"
      "  location <text|->              where the machine stands (0-48 bytes); - = none\n"
      "  mqtt-host <host|-> | mqtt-port <n> | mqtt-user <user|-> | mqtt-password <pw|->\n"
      "  logging on|off                 PC logging (live only, nothing stored on the node)\n"
      "  ota-password <password>        12-64 chars; empty disables OTA\n"
      "  ap on|off                      maintenance access point\n"
      "  wifi-forget                    forget the saved network (also the driver's copy): AP from boot\n"
      "  ping <a.b.c.d>                 four pings from the node (a LAN diagnostic)\n"
      "  i2c-scan                       who answers on the I2C bus (SDA GPIO21, SCL GPIO22); read-only\n"
      "  wifi-txpower [dBm]             transmit power ceiling for this boot (not saved)\n"
      "  wifi-proto [bg|bgn]            station 802.11 modes for this boot (not saved)\n"
      "  ap-ssid <name|->               access point name; - = HYDRO-XXXX from the MAC\n"
      "  ap-password <key|->            access point WPA2 key, 8-16 chars; - = the MAC-derived key\n"
      "  stop                           dosing pumps P1-P4 OFF now\n"
      "  all-off                        TOUT ARRETER: all eight outputs OFF, schedules suspended\n"
      "  outputs | tasks                output states; task stacks and heap\n"
      "  resume-schedules               light schedules and circulation write again\n"
      "  storage-init-control CONFIRM | storage-init-config CONFIRM\n"
      "  reboot                         every output OFF, then restart");
}

void runCommand(char *line) {
  char *arg = strchr(line, ' ');
  if (arg != NULL) {
    *arg++ = '\0';
    while (*arg == ' ') ++arg;
  } else {
    arg = line + strlen(line);
  }
  const char *cmd = line;
  const char *value = strcmp(arg, "-") == 0 ? "" : arg;
  if (strcmp(cmd, "help") == 0) {
    printHelp();
  } else if (strcmp(cmd, "status") == 0) {
    printStatus();
  } else if (strcmp(cmd, "config") == 0) {
    printConfig();
  } else if (strcmp(cmd, "setup-code") == 0) {
    char code[12];
    if (auth::setupCode(code, sizeof(code))) {
      Serial.printf("web setup code (this boot only): %s\n", code);
    } else {
      Serial.println("operator password already provisioned");
    }
  } else if (strcmp(cmd, "auth-password") == 0) {
    Serial.println(auth::setPasswordFromConsole(arg) ? "operator password set; sessions ended"
                                                     : "error: 10-64 printable ASCII characters");
  } else if (strcmp(cmd, "wifi-ssid") == 0) {
    setField("wifi_ssid", arg, 0, 0, false);
  } else if (strcmp(cmd, "wifi-password") == 0) {
    setField("wifi_password", value, 0, 0, true);
  } else if (strcmp(cmd, "hostname") == 0) {
    setField("hostname", arg, 0, 0, false);
  } else if (strcmp(cmd, "machine-name") == 0) {
    if (strcmp(arg, "-") == 0) {
      setField("machine_name", NULL, 0, 3, false);
    } else {
      setField("machine_name", arg, 0, 0, false);
    }
  } else if (strcmp(cmd, "location") == 0) {
    setField("location", value, 0, 0, false);
  } else if (strcmp(cmd, "ntp-host") == 0) {
    setField("ntp_host", value, 0, 0, false);
  } else if (strcmp(cmd, "timezone") == 0) {
    setField("timezone", arg, 0, 0, false);
  } else if (strcmp(cmd, "mqtt-host") == 0) {
    setField("mqtt_host", value, 0, 0, false);
  } else if (strcmp(cmd, "mqtt-port") == 0) {
    setField("mqtt_port", NULL, atol(arg), 1, false);
  } else if (strcmp(cmd, "mqtt-user") == 0) {
    setField("mqtt_user", value, 0, 0, true);
  } else if (strcmp(cmd, "mqtt-password") == 0) {
    setField("mqtt_password", value, 0, 0, true);
  } else if (strcmp(cmd, "logging") == 0) {
    setField("pc_logging_enabled", NULL, strcmp(arg, "on") == 0 ? 1 : 0, 2, false);
  } else if (strcmp(cmd, "ota-password") == 0) {
    setField("ota_password", value, 0, 0, true);
  } else if (strcmp(cmd, "ap-ssid") == 0) {
    setField("ap_ssid", value, 0, 0, false);
  } else if (strcmp(cmd, "ap-password") == 0) {
    setField("ap_password", value, 0, 0, true);
  } else if (strcmp(cmd, "wifi-forget") == 0) {
    // No saved network at all: the node serves its access point from boot
    // until someone chooses one (Connectivité > « Réseau… »).
    eraseDriverNetwork();
    setField("wifi_ssid", "", 0, 0, false);
    setField("wifi_password", "", 0, 0, true);
  } else if (strcmp(cmd, "i2c-scan") == 0) {
    uint8_t found[16];
    char err[32];
    int sda = -1, scl = -1;
    const int n = periph::i2cScan(found, 16, err, sizeof(err), &sda, &scl);
    if (n < 0) {
      Serial.printf("i2c-scan: %s\n", err);
    } else {
      const auto level = [](int v) { return v == 1 ? "high" : v == 0 ? "LOW" : "?"; };
      Serial.printf("i2c-scan (SDA GPIO21 %s, SCL GPIO22 %s at idle, 100 kHz): %d device(s)\n", level(sda), level(scl), n);
      if (sda == 0 || scl == 0) Serial.println("  a line is held LOW at idle: a short to GND, or a module without power clamping it");
      for (int i = 0; i < n && i < 16; ++i) {
        const uint8_t a = found[i];
        const char *what = a == 0x68 ? "DS3231 RTC"
                         : a == 0x57 ? "AT24C32 EEPROM (usual on DS3231 modules)"
                         : a == 0x29 ? "VL53L0X at its power-up address" : "";
        Serial.printf("  0x%02X %s\n", a, what);
      }
      if (n == 0) Serial.println("  nobody answered: check 3V3 and GND, SDA on GPIO21, SCL on GPIO22, and pull-ups");
    }
  } else if (strcmp(cmd, "wifi-txpower") == 0) {
    // The transmit power ceiling for this boot, in dBm (not saved: the
    // hardware profile's value returns at the next restart).
    const long dbm = strtol(arg, NULL, 10);
    if (arg[0] != '\0' && dbm >= 2 && dbm <= 20) {
      g_tx_cap_q = (int8_t)(dbm * 4);
      esp_wifi_set_max_tx_power(g_tx_cap_q);
    }
    int8_t q = 0;
    esp_wifi_get_max_tx_power(&q);
    Serial.printf("wifi tx power ceiling %.2f dBm (requested %.2f; profile %.2f, restored at restart)\n", q / 4.0,
                  g_tx_cap_q / 4.0, hw::kWifiMaxTxPowerQdBm / 4.0);
  } else if (strcmp(cmd, "wifi-proto") == 0) {
    // Diagnostic, not saved: the station's 802.11 modes, applied by a reconnection.
    uint8_t p = 0;
    if (strcmp(arg, "bg") == 0) p = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G;
    if (strcmp(arg, "bgn") == 0) p = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
    if (p != 0) {
      const esp_err_t err = esp_wifi_set_protocol(WIFI_IF_STA, p);
      Serial.printf("wifi protocol %s: %s; reconnecting\n", arg, err == ESP_OK ? "set" : "refused");
      if (err == ESP_OK) WiFi.reconnect();
    } else {
      uint8_t cur = 0;
      esp_wifi_get_protocol(WIFI_IF_STA, &cur);
      Serial.printf("wifi protocol%s%s%s  (wifi-proto bg|bgn)\n", (cur & WIFI_PROTOCOL_11B) ? " b" : "",
                    (cur & WIFI_PROTOCOL_11G) ? " g" : "", (cur & WIFI_PROTOCOL_11N) ? " n" : "");
    }
  } else if (strcmp(cmd, "ping") == 0) {
    IPAddress to;
    if (!to.fromString(arg)) {
      Serial.println("usage: ping <a.b.c.d>");
    } else if (!startPingSession(to, true)) {
      Serial.println("ping: another ping is still running");
    } else {
      Serial.printf("ping: %s, %lu requests\n", arg, (unsigned long)kGatewayPings);
    }
  } else if (strcmp(cmd, "ap") == 0) {
    if (strcmp(arg, "on") == 0) {
      g_ap_enable_req.store(true);
    } else if (strcmp(arg, "off") == 0) {
      g_ap_disable_req.store(true);
    } else {
      Serial.printf("AP %s\n", g_ap_active ? g_ap_ssid : "off");
    }
  } else if (strcmp(cmd, "stop") == 0) {
    actuator::requestStop(hc::kStopOperator);
    static ControlMsg m;
    controlMsgClear(&m, kCtlOperator);
    hc::copyString(m.source, sizeof(m.source), "serial_console");
    m.op.type = hc::kOpStop;
    control::post(m, 100);
    Serial.println("dosing pumps commanded OFF");
  } else if (strcmp(cmd, "all-off") == 0) {
    actuator::allOff();
    static ControlMsg m;
    controlMsgClear(&m, kCtlAllOff);
    hc::copyString(m.source, sizeof(m.source), "serial_console");
    control::post(m, 100);
    Serial.println("all eight outputs commanded OFF; lights and circulation stay OFF until "
                   "resume-schedules or the next operator command");
  } else if (strcmp(cmd, "manual") == 0 || strcmp(cmd, "output") == 0) {
    // The global manual mode is retired: lights and circulation are settings
    // now, and a pump runs only as a finite dose.
    Serial.println("retired: use the Eclairage tab for lights and circulation, "
                   "and the Nutriments tab for a measured dose");
  } else if (strcmp(cmd, "outputs") == 0) {
    printOutputs();
  } else if (strcmp(cmd, "tasks") == 0) {
    printTasks();
  } else if (strcmp(cmd, "resume-schedules") == 0) {
    simpleCommand(kCtlResumeSchedules);
  } else if (strcmp(cmd, "storage-init-control") == 0) {
    maintenanceCommand(kMaintInitControlStorage, arg, true);
  } else if (strcmp(cmd, "storage-init-config") == 0) {
    maintenanceCommand(kMaintInitConfigStorage, arg, true);
  } else if (strcmp(cmd, "reboot") == 0) {
    requestReboot(500);
    Serial.println("rebooting");
  } else if (cmd[0] != '\0') {
    Serial.println("unknown command; type help");
  }
}

void serviceConsole() {
  int budget = 128;
  while (budget-- > 0 && Serial.available() > 0) {
    const int c = Serial.read();
    if (c == '\r' || c == '\n') {
      if (g_line_overflow) {
        Serial.println("error: line too long");
      } else if (g_line_len > 0) {
        g_line[g_line_len] = '\0';
        runCommand(g_line);
      }
      g_line_len = 0;
      g_line_overflow = false;
      memset(g_line, 0, sizeof(g_line));  // may have held a credential
    } else if (g_line_len + 1 < sizeof(g_line)) {
      g_line[g_line_len++] = (char)c;
    } else {
      g_line_overflow = true;
    }
  }
}

void publishSnapshot(uint64_t now) {
  TimeSnap t;
  memset(&t, 0, sizeof(t));
  g_time.fill(&t, now);
  const bool connected = WiFi.status() == WL_CONNECTED;
  char ip[16] = "";
  char ap_ip[16] = "";
  if (connected) hc::copyString(ip, sizeof(ip), WiFi.localIP().toString().c_str());
  if (g_ap_active) hc::copyString(ap_ip, sizeof(ap_ip), WiFi.softAPIP().toString().c_str());
  const int8_t rssi = connected ? (int8_t)WiFi.RSSI() : 0;
  const uint8_t ap_clients = g_ap_active ? WiFi.softAPgetStationNum() : 0;
  uint32_t stack_size[kTaskCount], stack_free[kTaskCount];
  sampleStacks(stack_size, stack_free);
  if (!g_state.lock(20)) return;
  SharedState &s = g_state.mut();
  s.time = t;
  memcpy(s.sys.stack_size, stack_size, sizeof(stack_size));
  memcpy(s.sys.stack_free_min, stack_free, sizeof(stack_free));
  // 8-bit capable heap: what malloc can use (ESP.getFreeHeap() also counts
  // IRAM that only accepts 32-bit access).
  s.sys.heap_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT);
  s.sys.heap_min = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  s.sys.heap_largest = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  s.sys.reset_reason = g_reset_reason;
  s.sys.ota = g_ota_state;
  s.sys.rollback_pending = g_rollback_pending;
  s.sys.ota_failures = g_ota_failures;
  s.sys.ws_clients = web::clients();
  s.sys.setup_required = !auth::provisioned();
  NetSnap &n = s.net;
  n.wifi = g_wifi;
  hc::copyString(n.ip, sizeof(n.ip), ip);
  n.rssi = rssi;
  hc::copyString(n.ssid, sizeof(n.ssid), g_creds_from_driver ? "(stored by the Wi-Fi driver)" : g_cfg.network.wifi_ssid);
  hc::copyString(n.hostname, sizeof(n.hostname), g_mdns_name[0] ? g_mdns_name : g_hostname);
  n.mdns_started = g_mdns;
  n.hostname_conflict = g_conflict;
  n.credentials_from_driver = g_creds_from_driver;
  n.ap_active = g_ap_active;
  hc::copyString(n.ap_ssid, sizeof(n.ap_ssid), g_ap_active ? g_ap_ssid : "");
  hc::copyString(n.ap_ip, sizeof(n.ap_ip), ap_ip);
  n.ap_clients = ap_clients;
  n.phase = g_phase;
  n.candidate = g_cand_state.load();
  hc::copyString(n.candidate_ssid, sizeof(n.candidate_ssid), g_cand_ssid);
  n.ap_ready_ms = g_ap_ready_ms;
  n.saved_network = g_have_credentials;
  g_state.unlock();
}

void printBanner() {
  Serial.println();
  Serial.println("==== hydro-node ====");
  Serial.printf("firmware %s build %s env %s%s\n", app::kFirmwareVersion, app::kBuildId, app::kBuildEnv,
                app::kSimulation ? "  [SIMULATION: outputs held OFF, plant model]" : "");
  {
    char shown[hc::kMachineNameMax + 8];
    hc::machineDisplayName(g_cfg.network, g_identity.mac_hex, shown, sizeof(shown));
    Serial.printf("machine \"%s\"%s  device_id %s  mac %s\n", shown, g_cfg.network.machine_name[0] ? "" : " (default)",
                  g_identity.node_id, g_identity.mac_hex);
  }
  Serial.printf("node_id %s  boot_id %s  boot_seq %u\n", g_identity.node_id, g_identity.boot_id_hex,
                (unsigned)g_identity.boot_seq);
  Serial.printf("reset %s  config %s  control storage %s\n", resetReasonName(g_reset_reason),
                configStoreStateName(g_config.state()), ledgerStoreStateName(g_ledger_store.state()));
  Serial.printf("hostname %s  wifi %s\n", g_hostname,
                g_have_credentials ? (g_creds_from_driver ? "using driver-stored credentials" : "configured")
                                   : "NO CREDENTIALS");
  char code[12];
  if (auth::setupCode(code, sizeof(code))) {
    Serial.printf("operator password not set. Web setup code for this boot: %s\n", code);
    Serial.println("(or type: auth-password <password>)");
  }
  Serial.printf("OTA %s  rollback pending %s\n", otaStateName(g_ota_state), g_rollback_pending ? "yes" : "no");
  Serial.println("type 'help' for console commands");
}

}  // namespace

const char *resetReasonName(uint8_t reason) {
  switch ((esp_reset_reason_t)reason) {
  case ESP_RST_POWERON: return "power_on";
  case ESP_RST_EXT: return "external_pin";
  case ESP_RST_SW: return "software";
  case ESP_RST_PANIC: return "panic";
  case ESP_RST_INT_WDT: return "interrupt_watchdog";
  case ESP_RST_TASK_WDT: return "task_watchdog";
  case ESP_RST_WDT: return "other_watchdog";
  case ESP_RST_DEEPSLEEP: return "deep_sleep";
  case ESP_RST_BROWNOUT: return "brownout";
  case ESP_RST_SDIO: return "sdio";
  default: return "unknown";
  }
}

void begin() {
  g_boot_us = monoUs();
  g_reset_reason = (uint8_t)esp_reset_reason();
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  if (running != NULL && esp_ota_get_state_partition(running, &st) == ESP_OK) {
    g_rollback_pending = st == ESP_OTA_IMG_PENDING_VERIFY;
  }
  g_cand_mutex = xSemaphoreCreateMutex();
  g_scan_mutex = xSemaphoreCreateMutex();
  memset(&g_cand, 0, sizeof(g_cand));
  startStation();
  // With nothing saved, the access point is this node's normal state and comes
  // up now -- not after a countdown that has nothing to count.
  if (!g_have_credentials) {
    g_phase = kNetUnconfigured;
    startAp();
  } else {
    g_phase = kNetBootAttempt;
  }
  g_time.configure(g_cfg.network.ntp_host, g_cfg.network.tz, g_cfg.network.holdover_ms);
  startOtaIfPossible();
  printBanner();
}

void loop() {
  const uint64_t now = monoUs();
  g_time.tick(now);
  if (g_net_changed.exchange(false)) applyNetworkChange();
  if (g_ota_changed.exchange(false)) startOtaIfPossible();
  if (g_ap_enable_req.exchange(false)) startAp();
  if (g_ap_disable_req.exchange(false)) stopAp();
  if (g_forget_req.exchange(false)) {
    log_i("wifi: saved network forgotten at the operator's request");
    eraseDriverNetwork();
    setField("wifi_ssid", "", 0, 0, false);
    setField("wifi_password", "", 0, 0, true);
  }
  if (g_ap_restart_at_us != 0 && now >= g_ap_restart_at_us) {
    g_ap_restart_at_us = 0;
    restartAp();
  }
  if (g_sta_restart_at_us != 0 && now >= g_sta_restart_at_us) {
    g_sta_restart_at_us = 0;
    if (!g_cand.pending) {
      WiFi.disconnect(false, false);
      startStation();
    }
  }
  superviseNetwork(now);
  if (g_dns_running) g_dns.processNextRequest();
  if (g_ota_listening) ArduinoOTA.handle();
  serviceConsole();
  confirmRollbackIfHealthy(now);
  const uint64_t reboot_at = g_reboot_at_us.load();
  if (reboot_at != 0 && now >= reboot_at) {
    actuator::setMaintenance(true);  // every output OFF before the reset
    mqtt::quiesce(1000);
    delay(100);
    ESP.restart();
  }
  if (now - g_last_snapshot_us >= 1000000ull) {
    g_last_snapshot_us = now;
    publishSnapshot(now);
  }
}

void networkConfigChanged() { g_net_changed.store(true); }

void requestForgetNetwork() { g_forget_req.store(true); }
void otaCredentialChanged() { g_ota_changed.store(true); }

void requestReboot(uint32_t delay_ms) { g_reboot_at_us.store(monoUs() + (uint64_t)delay_ms * 1000ull); }

bool enableAp() {
  g_ap_enable_req.store(true);
  return true;
}

void disableAp() { g_ap_disable_req.store(true); }

void requestScan() { g_scan_req.store(true); }

uint8_t scanResults(WifiScanRow *out, uint8_t cap, bool *running, uint32_t *age_ms) {
  if (running != NULL) *running = g_scan_running;
  if (age_ms != NULL) *age_ms = hc::kUnsetU32;
  if (g_scan_mutex == NULL || xSemaphoreTake(g_scan_mutex, pdMS_TO_TICKS(30)) != pdTRUE) return 0;
  const uint8_t n = g_scan_count < cap ? g_scan_count : cap;
  for (uint8_t i = 0; i < n; ++i) {
    hc::copyString(out[i].ssid, sizeof(out[i].ssid), g_scan[i].ssid);
    out[i].rssi = g_scan[i].rssi;
    out[i].supported = g_scan[i].supported;
    out[i].open = g_scan[i].auth == WIFI_AUTH_OPEN;
  }
  if (age_ms != NULL && g_scan_done_us != 0) {
    *age_ms = (uint32_t)((monoUs() - g_scan_done_us) / 1000ull);
  }
  xSemaphoreGive(g_scan_mutex);
  // A cached list older than the cache window is refreshed for next time.
  if (g_scan_done_us == 0 || monoUs() - g_scan_done_us > kScanCacheUs) g_scan_req.store(true);
  return n;
}

// An explicit request from the operator takes priority over a background
// retry: the AP is secured first, then the candidate is tried, and the last
// working configuration is left exactly where it is until this one works.
bool submitCredentials(const char *ssid, const char *password) {
  if (ssid == NULL || ssid[0] == '\0') return false;
  if (g_cand.pending) return false;
  if (g_cand_mutex == NULL || xSemaphoreTake(g_cand_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return false;
  hc::copyString(g_cand.ssid, sizeof(g_cand.ssid), ssid);
  hc::copyString(g_cand.password, sizeof(g_cand.password), password != NULL ? password : "");
  hc::copyString(g_cand_ssid, sizeof(g_cand_ssid), ssid);
  g_cand.started_us = monoUs();
  g_cand.pending = true;
  g_cand_state.store(kCandConnecting);
  xSemaphoreGive(g_cand_mutex);
  // The operator is on the AP right now; it stays up through the attempt so
  // they can see the result whichever way it goes.
  startAp();
  g_phase = kNetCandidate;
  WiFi.disconnect(false, false);
  beginStationAttempt(g_cand.ssid, g_cand.password);
  return true;
}

bool captivePortalUrl(char *out, size_t cap) {
  if (!g_portal.load()) return false;
  hc::copyString(out, cap, g_portal_url);
  return out[0] != '\0';
}

uint8_t candidateState(char *ssid, size_t cap) {
  if (ssid != NULL) hc::copyString(ssid, cap, g_cand_ssid);
  return g_cand_state.load();
}

}  // namespace maint

// arduino-esp32 2.0.17 defines this hook weak in esp32-hal-misc.c (a C file)
// and calls it before setup(). No core header declares it, so the override
// needs explicit C linkage; a plain C++ definition would compile and silently
// not replace the weak symbol. Returning true defers the rollback decision to
// confirmRollbackIfHealthy(): if this image crashes or resets before it is
// confirmed, the bootloader boots the previous image.
extern "C" bool verifyRollbackLater() { return true; }
