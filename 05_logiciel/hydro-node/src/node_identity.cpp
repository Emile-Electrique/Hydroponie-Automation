#include "node_identity.h"

#include <Arduino.h>
#include <bootloader_random.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <esp_timer.h>

#include <cstdio>
#include <cstring>

#include "app_config.h"
#include "hc_util.h"

NodeIdentity g_identity;

bool identityInit(NodeIdentity *out) {
  memset(out, 0, sizeof(*out));
  // Factory station MAC from eFuse: survives any Wi-Fi reconfiguration.
  if (esp_read_mac(out->mac, ESP_MAC_WIFI_STA) != ESP_OK) return false;
  hc::hexEncode(out->mac, 6, out->mac_hex);
  snprintf(out->node_id, sizeof(out->node_id), "%s%s", app::kNodeIdPrefix, out->mac_hex);
  if (app::kLegacyHostname[0] != '\0' && !app::kSimulation) {
    hc::copyString(out->default_hostname, sizeof(out->default_hostname), app::kLegacyHostname);
  } else {
    snprintf(out->default_hostname, sizeof(out->default_hostname), "hydro-%s%s",
             app::kSimulation ? "sim-" : "", out->mac_hex + 6);
  }
  snprintf(out->topic_root, sizeof(out->topic_root), "%s/%s", app::kTopicNamespace, out->node_id);
  return true;
}

void identityGenerateBootId(NodeIdentity *out) {
  // The bootloader entropy source makes esp_fill_random() a true RNG while
  // the radio is off. It uses the SAR ADC, so it runs before the ADC is
  // configured for the sensors.
  bootloader_random_enable();
  esp_fill_random(out->boot_id, sizeof(out->boot_id));
  bootloader_random_disable();
  // Defence in depth against a weak RNG: mix in the MAC and boot-time counter.
  const uint64_t now = (uint64_t)esp_timer_get_time();
  for (int i = 0; i < 6; ++i) out->boot_id[i] ^= out->mac[i];
  for (int i = 0; i < 8; ++i) out->boot_id[8 + i] ^= (uint8_t)((now >> (8 * i)) & 0xFF);
  hc::hexEncode(out->boot_id, sizeof(out->boot_id), out->boot_id_hex);
}

bool identityTopic(const NodeIdentity &id, const char *suffix, char *out, size_t cap) {
  const int n = snprintf(out, cap, "%s/%s", id.topic_root, suffix);
  return n > 0 && (size_t)n < cap;
}

void identityOrigin(const NodeIdentity &id, hc::RecordOrigin *out) {
  memset(out, 0, sizeof(*out));
  hc::copyString(out->node_id, sizeof(out->node_id), id.node_id);
  memcpy(out->boot_id, id.boot_id, sizeof(out->boot_id));
  hc::copyString(out->firmware_version, sizeof(out->firmware_version), app::kFirmwareVersion);
  hc::copyString(out->build_id, sizeof(out->build_id), app::kBuildId);
  out->simulated = app::kSimulation ? 1 : 0;
}
