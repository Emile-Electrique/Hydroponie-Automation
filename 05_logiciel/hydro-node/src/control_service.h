// control_service.h -- the control task: sole owner of hc::Engine and the
// caller of the output arbiter's periodic work.
//
// Everything that can change control or output state arrives here as a queued
// message and is executed in one task, in order:
//   * operator requests from the web interface and the serial console (with
//     request_id idempotency and revision checks)
//   * manual mode: enter, exit, one output toggle (a pump's bottle run marker
//     is persisted BEFORE its latch goes ON), resume of suspended schedules
//   * the bookkeeping of TOUT ARRÊTER (the outputs were already switched OFF
//     by the caller, without waiting for this task)
//   * bottle inventory edits, configuration and secret changes
//   * OTA and storage-maintenance coordination
// PHEC observations arrive on an overwrite-latest queue after every poll
// cycle; finished doses are collected from the arbiter. The engine's guard()
// runs on EVERY loop iteration, so a fault gate or an expired reading stops
// the dosing outputs within one control-loop cycle, whatever the bus worker,
// the network or a browser is doing.
//
// The task also offers one live sample per publication period to the MQTT
// service (only while it can be published), forwards events and publishes the
// control snapshot. It never waits on MQTT or a browser.

#pragma once

#include <Arduino.h>

#include "hc_engine.h"
#include "hc_inventory.h"
#include "hc_json_writer.h"
#include "hc_requests.h"

enum ControlMsgType : uint8_t {
  kCtlOperator = 1,         // op + request idempotency fields
  kCtlConfig = 2,           // json (heap) + object + expected revision
  kCtlSecrets = 3,          // json (heap)
  kCtlOtaEnter = 4,         // notify task when outputs are OFF and the ledger committed
  kCtlOtaExit = 5,          // flag: success
  kCtlMaintenance = 6,      // maint_action + request fields
  kCtlCounterReset = 7,     // pump (-1 = all) + request fields
  kCtlManualEnter = 8,
  kCtlManualExit = 9,
  kCtlManualOutput = 10,    // channel + flag (ON) + generation
  kCtlAllOff = 11,          // after actuator::allOff(): pause, persist, events
  kCtlResumeSchedules = 12,
  kCtlInventory = 13,       // inventory edit
  kCtlSensorMaint = 14,     // the PHEC worker takes / releases the instrument (op.maint_kind)
};

enum MaintenanceAction : uint8_t {
  kMaintInitControlStorage = 1,
  kMaintInitConfigStorage = 2,
  kMaintReboot = 3,
  kMaintApEnable = 4,
  kMaintApDisable = 5,
};

struct ControlMsg {
  uint8_t type;
  hc::OperatorCommand op;
  uint32_t expected_control_revision;  // kUnsetU32 = not checked
  uint8_t config_object;
  uint16_t expected_revision;
  uint8_t startup_policy;
  uint8_t maint_action;
  int8_t pump;
  bool flag;
  uint8_t channel;         // hc::OutputChannel
  uint32_t generation;     // output generation the request was made against
  hc::InventoryEdit inventory;
  char *json;              // heap, freed by the control task
  size_t json_len;
  char request_id[hc::kRequestIdMax];
  uint64_t body_hash;
  TaskHandle_t notify;     // optional waiter (OTA barrier)
  char source[16];         // "web_operator" or "serial_console"
};
void controlMsgClear(ControlMsg *m, uint8_t type);

namespace control {

bool begin(uint16_t boot_seq);

bool post(const ControlMsg &m, uint32_t wait_ms);
void postObservation(const hc::Observation &o);

// The PHEC bus worker asks the controller for the instrument (kind != none)
// or gives it back (hc::kMaintNone). Refused while a session runs or a dose is
// in flight; while held, Départ and every dose are refused. Blocks the caller
// up to timeout_ms; `code` receives the controller's answer.
bool sensorMaintenance(uint8_t kind, char *code, size_t cap, uint32_t timeout_ms);

// Request idempotency (shared with the web service and the console).
uint8_t beginRequest(const char *request_id, uint64_t body_hash, hc::RequestRecord *existing);
void completeRequest(const char *request_id, uint64_t body_hash, uint16_t http_status, const char *json);
bool lookupRequest(const char *request_id, hc::RequestRecord *out);

// OTA barrier: every output OFF, an interrupted action marked uncertain and
// the ledger committed before returning true (bounded).
bool enterOta(uint32_t timeout_ms);
void exitOta(bool success);

uint32_t uncertainActionsAtBoot();
uint8_t bottlesUncertainAtBoot();
bool ledgerLoaded();
// The configuration/ledger migration of this boot as JSON (null when none).
void writeMigration(hc::JsonWriter &w);
bool manualModeAtBoot();
TaskHandle_t taskHandle();

}  // namespace control
