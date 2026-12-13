// config_store.h -- versioned, validated, atomic configuration persistence.
//
//   partition "cfg" (NVS), namespace "hydro", key "bundle"
//       u32 magic "HCF1" | u16 config format | u16 length | payload | u32 CRC32
//       A format-1 bundle (firmware 0.1.0) is decoded, validated, kept in
//       force and rewritten once as format 2; its per-pump bottle capacities
//       are handed to the controller for the bottle inventory.
//   default NVS partition, namespace "hydroSec", key "secrets"
//       same framing; never serialized to JSON, logs, records or exports
//
// A change is validated, encoded and written BEFORE the in-memory copy is
// swapped, so a failed write leaves the previous configuration in force.
//
// The partition is never erased automatically. When it cannot be opened the
// store runs on defaults in RAM (control stays uncommissioned/monitor) and
// reports that storage needs an explicit initialization.
//
// One-time legacy import: when no bundle exists yet, the circulation/light
// modes and schedules of the validated firmware (namespace "hydroConfig" in
// the default NVS partition) are read -- never modified -- and applied.

#pragma once

#include <Arduino.h>

#include "hc_config.h"

enum ConfigStoreState : uint8_t {
  kCfgLoaded = 0,
  kCfgDefaultsSaved = 1,
  kCfgDefaultsUnsaved = 2,     // storage unavailable: RAM only
  kCfgIncompatible = 3,        // stored bundle unreadable or newer format: kept untouched
};
const char *configStoreStateName(uint8_t s);

class ConfigStore {
public:
  bool begin(const char *default_hostname);

  void get(hc::ConfigBundle *out);
  uint32_t revision();
  // One section, copied under the same lock, for readers that need only it:
  // a full ConfigBundle (2.3 KB) per task is RAM the HTTP guard needs.
  void getSensor(hc::SensorConfig *out, uint32_t *config_revision);
  void getNetwork(hc::NetworkConfig *out);
  // What the peripheral task uses: the tanks, the solution's manual volume,
  // the RTC switch and the PHEC direction pin (never shared with I2C).
  void getPeriph(hc::TankSet *tanks, uint32_t *reservoir_ml, uint8_t *rtc_enabled, uint8_t *phec_de_pin,
                 uint32_t *config_revision);
#ifdef HYDRO_SIMULATION
  void getPump(uint8_t index, hc::PumpConfig *out);
#endif
  void getSecrets(hc::SecretConfig *out);
  hc::SecretPresence presence();

  bool commit(const hc::ConfigBundle &next);
  bool commitSecrets(const hc::SecretConfig &next);

  // Explicit maintenance: erase and re-create the "cfg" partition, then save
  // the configuration currently in force.
  bool initializeStorage();

  uint8_t state() const { return state_; }
  uint32_t writeFailures() const { return write_failures_; }
  // Filled once when a legacy import happened at this boot.
  bool takeLegacyImport(char *detail, size_t cap);
  // Once, when the stored bundle was format 1: values format 2 keeps elsewhere.
  bool takeFormat1Extras(hc::LegacyBundleExtras *out);
  // Once, when the stored bundle predates the PHEC instrument (format < 6).
  bool takeBeforePhec();
  // The format the stored bundle was read from when it was older than the
  // current one, else 0. Such a bundle is NOT rewritten at load: the
  // controller first ends the old session and completes the migration, then
  // calls commitMigrated(), so an interruption in between repeats the whole
  // migration at the next boot instead of skipping half of it.
  uint16_t migratedFrom() const { return migrated_from_; }
  bool commitMigrated(const hc::ConfigBundle &next);

private:
  bool openCfg();
  bool loadBundle(bool *found);
  bool saveBundle(const hc::ConfigBundle &c);
  void loadSecrets();
  bool saveSecrets(const hc::SecretConfig &s);
  bool importLegacy(hc::ConfigBundle *c, char *detail, size_t cap);

  SemaphoreHandle_t mutex_ = NULL;
  hc::ConfigBundle cfg_;
  hc::SecretConfig secrets_;
  uint8_t state_ = kCfgDefaultsUnsaved;
  bool cfg_available_ = false;
  uint32_t write_failures_ = 0;
  bool legacy_pending_ = false;
  char legacy_detail_[160] = {0};
  bool format1_pending_ = false;
  bool before_phec_pending_ = false;
  uint16_t migrated_from_ = 0;
  hc::LegacyBundleExtras format1_extras_ = {false, {0, 0, 0, 0}};
};

extern ConfigStore g_config;
