// main.cpp -- hydro-node: autonomous hydroponics controller and live LocalT
// sensor node for the validated ESP32 hydroponics hardware.
//
// The previously validated firmware is preserved (credentials redacted) as
// Reference/legacy_validated_firmware/main_validated_redacted.cpp; its output
// wiring and polarity are carried over unchanged in hardware_profile. Its
// analog pH/EC acquisition is retired: the PHEC instrument on RS-485 /
// Modbus RTU (phec_service) provides all five measurements.
//
// Boot order matters:
//   1. all eight outputs OFF (static constructor, again here), boot identity
//      (true RNG before the ADC and radio start)
//   2. control storage, configuration (format-1 migration), time, operator auth
//   3. output arbiter (every output OFF), controller: stored manual ownership
//      and schedule suspension first, then dose-ledger and bottle recovery
//      BEFORE any action; manual latches are never restored
//   4. the PHEC bus worker (idle until its wiring is confirmed),
//      Wi-Fi/OTA/console, web, MQTT (only once PC logging is enabled)
// Control never waits for Wi-Fi, MQTT, a browser or the PC.

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_system.h>

#include <cstring>

#include "actuator_service.h"
#include "app_config.h"
#include "auth_service.h"
#include "config_store.h"
#include "control_service.h"
#include "hardware_profile.h"
#include "ledger_store.h"
#include "maintenance_service.h"
#include "mqtt_service.h"
#include "node_identity.h"
#include "periph_service.h"
#include "phec_service.h"
#include "shared_state.h"
#include "time_service.h"
#include "web_service.h"

namespace {

bool imagePendingVerify() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  return running != NULL && esp_ota_get_state_partition(running, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
}

void report(bool ok, const char *what) {
  if (!ok) log_e("boot: %s did not start", what);
}

// Heap after each boot stage, on the serial console, for commissioning.
void heapReport(const char *stage) {
  Serial.printf("boot heap %-8s free %6u  minimum %6u  largest block %6u\n", stage,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

}  // namespace

void setup() {
  hw::forceAllOutputsOff();
  Serial.begin(115200);
  heapReport("start");

  g_state.begin();
  identityInit(&g_identity);
  identityGenerateBootId(&g_identity);

  g_ledger_store.begin();
  bool persisted = false;
  g_identity.boot_seq = g_ledger_store.advanceBootSeq(&persisted);
  g_identity.boot_seq_persisted = persisted;
  g_config.begin(g_identity.default_hostname);
  g_time.begin();
  auth::begin();
  // The optional DS3231 sets the calendar before the controller starts, so a
  // node without network keeps its schedules across a power cut; then the
  // level-sensor task starts (absent devices are reported, never awaited).
  report(periph::begin(), "peripheral task");
  heapReport("stores");

  report(actuator::begin(), "output arbiter");
  report(control::begin(g_identity.boot_seq), "controller");
  heapReport("control");

  hc::BootInfo boot;
  memset(&boot, 0, sizeof(boot));
  const uint8_t reset_reason = (uint8_t)esp_reset_reason();
  boot.reset_reason = reset_reason;
  boot.reset_reason_name = maint::resetReasonName(reset_reason);
  boot.boot_seq = g_identity.boot_seq;
  boot.chip_revision = (uint8_t)ESP.getChipRevision();
  boot.flash_bytes = ESP.getFlashChipSize();
  boot.heap_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT);
  boot.ledger_available = control::ledgerLoaded() ? 1 : 0;
  boot.uncertain_actions = (uint8_t)control::uncertainActionsAtBoot();
  boot.bottles_uncertain = control::bottlesUncertainAtBoot();
  boot.config_from_storage = g_config.state() == kCfgLoaded ? 1 : 0;
  boot.rollback_pending = imagePendingVerify() ? 1 : 0;
  boot.manual_mode = control::manualModeAtBoot() ? 1 : 0;
  boot.hardware_profile = app::kHardwareProfile;
  boot.partition_layout = app::kPartitionLayout;
  mqtt::setBootInfo(boot);  // published in the retained /meta document
  char detail[160];
  if (g_config.takeLegacyImport(detail, sizeof(detail))) log_i("config: validated-firmware schedules imported: %s", detail);

  report(phec::begin(), "PHEC bus worker");
  maint::begin();
  heapReport("network");
  report(web::begin(), "web service");
  report(mqtt::begin(), "MQTT service");
  heapReport("ready");
}

void loop() {
  maint::loop();
  web::loop();
  delay(5);
}
