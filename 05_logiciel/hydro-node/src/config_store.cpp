#include "config_store.h"

#include <Preferences.h>
#include <nvs_flash.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

#include "hc_config_json.h"
#include "hc_util.h"

ConfigStore g_config;

namespace {

const char *kCfgPartition = "cfg";
const char *kCfgNamespace = "hydro";
const char *kBundleKey = "bundle";
const char *kSecretsNamespace = "hydroSec";
const char *kSecretsKey = "secrets";
const uint32_t kBundleMagic = 0x31464348u;   // "HCF1"
const uint32_t kSecretsMagic = 0x31534348u;  // "HCS1"
const size_t kFrameOverhead = 12;

uint8_t g_buf[hc::kBundleEncodedMax + 16];

size_t frame(uint32_t magic, uint16_t format, const uint8_t *payload, size_t len, uint8_t *out, size_t cap) {
  if (len + kFrameOverhead > cap || len > 0xFFFF) return 0;
  hc::ByteWriter w(out, cap);
  w.u32(magic);
  w.u16(format);
  w.u16((uint16_t)len);
  w.bytes(payload, len);
  w.u32(hc::crc32(payload, len));
  return w.ok ? w.at : 0;
}

// Returns payload pointer/length inside `in` after validating the framing.
// Formats from oldest_format to expected_format are accepted.
bool unframe(uint32_t magic, uint16_t oldest_format, uint16_t expected_format, const uint8_t *in, size_t len,
             const uint8_t **payload, size_t *plen, bool *newer_format, uint16_t *format_out) {
  *newer_format = false;
  *format_out = 0;
  if (len < kFrameOverhead) return false;
  hc::ByteReader r(in, len);
  if (r.u32() != magic) return false;
  const uint16_t format = r.u16();
  const uint16_t n = r.u16();
  if ((size_t)n + kFrameOverhead != len) return false;
  const uint32_t crc = (uint32_t)in[8 + n] | ((uint32_t)in[9 + n] << 8) | ((uint32_t)in[10 + n] << 16) |
                       ((uint32_t)in[11 + n] << 24);
  if (hc::crc32(in + 8, n) != crc) return false;
  if (format < oldest_format || format > expected_format) {
    *newer_format = format > expected_format;
    return false;
  }
  *format_out = format;
  *payload = in + 8;
  *plen = n;
  return true;
}

bool parseLegacyMode(const String &s, uint8_t *out) {
  if (s == "scheduled") {
    *out = hc::kOutModeScheduled;
  } else if (s == "always_on") {
    *out = hc::kOutModeAlwaysOn;
  } else if (s == "always_off") {
    *out = hc::kOutModeAlwaysOff;
  } else {
    return false;
  }
  return true;
}

}  // namespace

const char *configStoreStateName(uint8_t s) {
  switch (s) {
  case kCfgLoaded: return "loaded";
  case kCfgDefaultsSaved: return "defaults_saved";
  case kCfgDefaultsUnsaved: return "defaults_in_ram_storage_unavailable";
  case kCfgIncompatible: return "stored_configuration_unreadable_kept_untouched";
  default: return "unknown";
  }
}

bool ConfigStore::openCfg() {
  // nvs_flash_init_partition() does NOT erase; an unformatted region simply
  // reports an error and the store stays in RAM.
  const esp_err_t err = nvs_flash_init_partition(kCfgPartition);
  cfg_available_ = (err == ESP_OK);
  if (!cfg_available_) log_e("config: partition '%s' unavailable (%s)", kCfgPartition, esp_err_to_name(err));
  return cfg_available_;
}

bool ConfigStore::begin(const char *default_hostname) {
  mutex_ = xSemaphoreCreateMutex();
  hc::configDefaults(&cfg_);
  hc::secretDefaults(&secrets_);
  loadSecrets();

  bool found = false;
  if (openCfg() && loadBundle(&found)) {
    state_ = kCfgLoaded;
  } else if (cfg_available_ && found) {
    // Present but unreadable or from a newer firmware: keep it untouched and
    // run on safe defaults until an operator decides.
    hc::configDefaults(&cfg_);
    state_ = kCfgIncompatible;
  } else {
    hc::configDefaults(&cfg_);
    importLegacy(&cfg_, legacy_detail_, sizeof(legacy_detail_));
    if (cfg_.network.hostname[0] == '\0') {
      hc::copyString(cfg_.network.hostname, sizeof(cfg_.network.hostname), default_hostname);
    }
    if (cfg_available_ && saveBundle(cfg_)) {
      state_ = kCfgDefaultsSaved;
    } else {
      state_ = kCfgDefaultsUnsaved;
    }
  }
  if (cfg_.network.hostname[0] == '\0') {
    hc::copyString(cfg_.network.hostname, sizeof(cfg_.network.hostname), default_hostname);
  }
  return state_ == kCfgLoaded || state_ == kCfgDefaultsSaved;
}

bool ConfigStore::loadBundle(bool *found) {
  *found = false;
  Preferences p;
  if (!p.begin(kCfgNamespace, true, kCfgPartition)) return false;
  const size_t n = p.getBytesLength(kBundleKey);
  if (n == 0) {
    p.end();
    return false;
  }
  *found = true;
  if (n > sizeof(g_buf)) {
    p.end();
    return false;
  }
  const size_t got = p.getBytes(kBundleKey, g_buf, n);
  p.end();
  const uint8_t *payload = NULL;
  size_t plen = 0;
  bool newer = false;
  uint16_t format = 0;
  if (got != n || !unframe(kBundleMagic, 1, hc::kConfigFormatVersion, g_buf, n, &payload, &plen, &newer, &format)) {
    log_e("config: stored bundle rejected (%s)", newer ? "newer format" : "framing/CRC");
    return false;
  }
  // Boot-only decode target, returned to the heap afterwards.
  std::unique_ptr<hc::ConfigBundle> holder(new (std::nothrow) hc::ConfigBundle());
  if (!holder) {
    log_e("config: not enough memory to decode the stored bundle");
    return false;
  }
  hc::ConfigBundle &loaded = *holder;
  hc::LegacyBundleExtras extras;
  if (!hc::decodeBundle(payload, plen, &loaded, &extras)) {
    log_e("config: stored bundle (format %u) does not decode", (unsigned)format);
    return false;
  }
  hc::ValidationError e;
  if (!hc::validateBundle(loaded, &e)) {
    log_e("config: stored bundle invalid at %s: %s", e.field, e.message);
    return false;
  }
  cfg_ = loaded;
  if (extras.from_format1) {
    format1_extras_ = extras;
    format1_pending_ = true;
  }
  if (extras.before_phec) {
    // The first boot on the PHEC source: the controller ends a session that
    // was interpreted the analog way, and the sensor waits for commissioning.
    before_phec_pending_ = true;
  }
  if (format < hc::kConfigFormatVersion) {
    // Rewritten in the current format only by commitMigrated(), after the
    // controller has ended the old session and completed the migration. Until
    // then the old bundle stays the stored one, so an interruption repeats the
    // migration at the next boot (ending a session again: the safe direction).
    migrated_from_ = format;
    log_w("config: format %u configuration migrated in RAM; stored once the controller has completed it",
          (unsigned)format);
  }
  return true;
}

bool ConfigStore::saveBundle(const hc::ConfigBundle &c) {
  if (!cfg_available_) return false;
  static uint8_t payload[hc::kBundleEncodedMax];
  const size_t plen = hc::encodeBundle(c, payload, sizeof(payload));
  const size_t n = plen == 0 ? 0 : frame(kBundleMagic, hc::kConfigFormatVersion, payload, plen, g_buf, sizeof(g_buf));
  if (n == 0) {
    ++write_failures_;
    return false;
  }
  Preferences p;
  if (!p.begin(kCfgNamespace, false, kCfgPartition)) {
    ++write_failures_;
    return false;
  }
  const size_t wrote = p.putBytes(kBundleKey, g_buf, n);
  p.end();
  if (wrote != n) {
    ++write_failures_;
    return false;
  }
  return true;
}

void ConfigStore::loadSecrets() {
  Preferences p;
  if (!p.begin(kSecretsNamespace, true)) return;
  const size_t n = p.getBytesLength(kSecretsKey);
  uint8_t buf[hc::kSecretsEncodedMax + 16];
  if (n == 0 || n > sizeof(buf)) {
    p.end();
    return;
  }
  const size_t got = p.getBytes(kSecretsKey, buf, n);
  p.end();
  const uint8_t *payload = NULL;
  size_t plen = 0;
  bool newer = false;
  uint16_t format = 0;
  hc::SecretConfig s;
  if (got == n &&
      unframe(kSecretsMagic, hc::kSecretFormatVersion, hc::kSecretFormatVersion, buf, n, &payload, &plen, &newer,
              &format) &&
      hc::decodeSecrets(payload, plen, &s)) {
    secrets_ = s;
  } else {
    log_e("config: stored secrets unreadable; treated as not provisioned");
  }
  memset(buf, 0, sizeof(buf));
}

bool ConfigStore::saveSecrets(const hc::SecretConfig &s) {
  uint8_t payload[hc::kSecretsEncodedMax];
  uint8_t buf[hc::kSecretsEncodedMax + 16];
  const size_t plen = hc::encodeSecrets(s, payload, sizeof(payload));
  const size_t n = plen == 0 ? 0 : frame(kSecretsMagic, hc::kSecretFormatVersion, payload, plen, buf, sizeof(buf));
  bool ok = false;
  if (n != 0) {
    Preferences p;
    if (p.begin(kSecretsNamespace, false)) {
      ok = p.putBytes(kSecretsKey, buf, n) == n;
      p.end();
    }
  }
  memset(payload, 0, sizeof(payload));
  memset(buf, 0, sizeof(buf));
  if (!ok) ++write_failures_;
  return ok;
}

bool ConfigStore::importLegacy(hc::ConfigBundle *c, char *detail, size_t cap) {
  Preferences p;
  if (!p.begin("hydroConfig", true)) return false;  // read-only, default partition
  if (!p.isKey("circ_mode") && !p.isKey("circ_on") && !p.isKey("light1_mode")) {
    p.end();
    return false;
  }
  struct Item {
    const char *mode_key;
    const char *on_key;
    const char *off_key;
    hc::LightConfig *light;   // NULL for the circulation entry
  };
  Item items[3] = {{"circ_mode", "circ_on", "circ_off", NULL},
                   {"light1_mode", "light1_on", "light1_off", &c->schedule.light1},
                   {"light2_mode", "light2_on", "light2_off", &c->schedule.light2}};
  int imported = 0;
  for (Item &it : items) {
    uint8_t mode = 0;
    uint16_t on = 0, off = 0;
    const String m = p.getString(it.mode_key, "");
    const String a = p.getString(it.on_key, "");
    const String b = p.getString(it.off_key, "");
    if (!parseLegacyMode(m, &mode) || !hc::parseTimeOfDay(a.c_str(), &on) ||
        !hc::parseTimeOfDay(b.c_str(), &off)) {
      continue;
    }
    if (it.light == NULL) {
      // Circulation has no schedule any more: only a deliberate always-ON
      // selection carries over, so nothing can switch it later on its own.
      c->schedule.circulation_on = mode == hc::kOutModeAlwaysOn ? 1 : 0;
    } else if (mode == hc::kOutModeAlwaysOn) {
      it.light->on_min = hc::kUnsetU16;
      it.light->off_min = hc::kUnsetU16;
      it.light->override_mode = hc::kLightOverrideOn;
    } else if (mode == hc::kOutModeAlwaysOff || on == off) {
      it.light->on_min = hc::kUnsetU16;
      it.light->off_min = hc::kUnsetU16;
      it.light->override_mode = hc::kLightOverrideNone;
    } else {
      it.light->on_min = on;
      it.light->off_min = off;
      it.light->override_mode = hc::kLightOverrideNone;
    }
    ++imported;
  }
  p.end();
  if (imported == 0) return false;
  const hc::ScheduleConfig &s = c->schedule;
  char l1[24] = "aucun horaire";
  char l2[24] = "aucun horaire";
  if (s.light1.on_min != hc::kUnsetU16) {
    snprintf(l1, sizeof(l1), "%02u:%02u-%02u:%02u", s.light1.on_min / 60, s.light1.on_min % 60,
             s.light1.off_min / 60, s.light1.off_min % 60);
  }
  if (s.light2.on_min != hc::kUnsetU16) {
    snprintf(l2, sizeof(l2), "%02u:%02u-%02u:%02u", s.light2.on_min / 60, s.light2.on_min % 60,
             s.light2.off_min / 60, s.light2.off_min % 60);
  }
  snprintf(detail, cap, "circulation %s; light1 %s%s; light2 %s%s", s.circulation_on ? "on" : "off", l1,
           s.light1.override_mode == hc::kLightOverrideOn ? " (force_on)" : "", l2,
           s.light2.override_mode == hc::kLightOverrideOn ? " (force_on)" : "");
  legacy_pending_ = true;
  log_i("config: legacy schedules imported (%s)", detail);
  return true;
}

void ConfigStore::get(hc::ConfigBundle *out) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  *out = cfg_;
  xSemaphoreGive(mutex_);
}

void ConfigStore::getSensor(hc::SensorConfig *out, uint32_t *config_revision) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  *out = cfg_.sensor;
  if (config_revision != NULL) *config_revision = cfg_.config_revision;
  xSemaphoreGive(mutex_);
}

void ConfigStore::getNetwork(hc::NetworkConfig *out) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  *out = cfg_.network;
  xSemaphoreGive(mutex_);
}

void ConfigStore::getPeriph(hc::TankSet *tanks, uint32_t *reservoir_ml, uint8_t *rtc_enabled, uint8_t *phec_de_pin,
                            uint32_t *config_revision) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  *tanks = cfg_.tanks;
  *reservoir_ml = cfg_.control.reservoir_ml;
  *rtc_enabled = cfg_.network.rtc_enabled;
  *phec_de_pin = cfg_.sensor.de_pin;
  if (config_revision != NULL) *config_revision = cfg_.config_revision;
  xSemaphoreGive(mutex_);
}

#ifdef HYDRO_SIMULATION
void ConfigStore::getPump(uint8_t index, hc::PumpConfig *out) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  *out = cfg_.install.pumps[index < hc::kPumpCount ? index : 0];
  xSemaphoreGive(mutex_);
}
#endif

uint32_t ConfigStore::revision() {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const uint32_t r = cfg_.config_revision;
  xSemaphoreGive(mutex_);
  return r;
}

void ConfigStore::getSecrets(hc::SecretConfig *out) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  *out = secrets_;
  xSemaphoreGive(mutex_);
}

hc::SecretPresence ConfigStore::presence() {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const hc::SecretPresence p = hc::secretPresence(secrets_);
  xSemaphoreGive(mutex_);
  return p;
}

bool ConfigStore::commit(const hc::ConfigBundle &next) {
  hc::ValidationError e;
  if (!hc::validateBundle(next, &e)) return false;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const bool ok = saveBundle(next);
  if (ok) {
    cfg_ = next;
    if (state_ != kCfgLoaded) state_ = kCfgLoaded;
  }
  xSemaphoreGive(mutex_);
  return ok;
}

bool ConfigStore::commitSecrets(const hc::SecretConfig &next) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const bool ok = saveSecrets(next);
  if (ok) secrets_ = next;
  xSemaphoreGive(mutex_);
  return ok;
}

bool ConfigStore::initializeStorage() {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  nvs_flash_deinit_partition(kCfgPartition);
  bool ok = nvs_flash_erase_partition(kCfgPartition) == ESP_OK && nvs_flash_init_partition(kCfgPartition) == ESP_OK;
  cfg_available_ = ok;
  if (ok) ok = saveBundle(cfg_);
  if (ok) state_ = kCfgLoaded;
  xSemaphoreGive(mutex_);
  return ok;
}

bool ConfigStore::takeLegacyImport(char *detail, size_t cap) {
  if (!legacy_pending_) return false;
  legacy_pending_ = false;
  hc::copyString(detail, cap, legacy_detail_);
  return true;
}

bool ConfigStore::commitMigrated(const hc::ConfigBundle &next) {
  const uint16_t from = migrated_from_;
  if (from == 0) return true;
  const bool ok = commit(next);
  if (ok) {
    migrated_from_ = 0;
    log_w("config: format %u configuration stored as format %u", (unsigned)from, (unsigned)hc::kConfigFormatVersion);
  } else {
    log_e("config: the migrated configuration could not be stored; format %u stays and migrates again", (unsigned)from);
  }
  return ok;
}

bool ConfigStore::takeBeforePhec() {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const bool pending = before_phec_pending_;
  before_phec_pending_ = false;
  xSemaphoreGive(mutex_);
  return pending;
}

bool ConfigStore::takeFormat1Extras(hc::LegacyBundleExtras *out) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const bool pending = format1_pending_;
  if (pending) *out = format1_extras_;
  format1_pending_ = false;
  xSemaphoreGive(mutex_);
  return pending;
}
