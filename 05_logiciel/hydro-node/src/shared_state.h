// shared_state.h -- the immutable-snapshot hub every reader uses.
//
// Each service writes only its own section, under one short mutex hold.
// Readers (web, WebSocket, MQTT health, serial console) take a COPY and format
// it outside the lock. No reader ever triggers an acquisition or an output
// change: a page refresh only reads what the tasks already produced.
//
// Nothing here is a history. The few recent events kept for the browser's
// graph markers are present state and are never replayed.

#pragma once

#include <Arduino.h>

#include "hc_engine.h"
#include "hc_inventory.h"
#include "hc_live.h"
#include "hc_tank.h"

enum WifiState : uint8_t {
  kWifiOff = 0,
  kWifiNoCredentials = 1,   // no saved working network: the node serves its own AP
  kWifiConnecting = 2,
  kWifiConnected = 3,
  kWifiDisconnected = 4,
};

// What the network service is doing right now. The AP is a normal, usable
// state, not a failure: a shipped node lives in kNetUnconfigured until someone
// gives it a network.
enum NetPhase : uint8_t {
  kNetUnconfigured = 0,  // no saved network: AP only, no station attempts
  kNetBootAttempt = 1,   // saved network, before the 10 s fallback deadline
  kNetStation = 2,       // connected with a usable IP, AP down
  kNetFallbackAp = 3,    // AP up while the station keeps retrying (AP+STA)
  kNetCandidate = 4,     // trying credentials the operator just submitted
};
const char *netPhaseName(uint8_t p);

// Outcome of the last operator-submitted connection attempt.
enum CandidateState : uint8_t {
  kCandIdle = 0,
  kCandConnecting = 1,
  kCandConnected = 2,
  kCandBadAuth = 3,
  kCandNotFound = 4,
  kCandNoIp = 5,
  kCandTimeout = 6,
  kCandUnsupported = 7,   // an authentication mode this firmware does not implement
  kCandBusy = 8,
  kCandObtainingIp = 9,   // associated, waiting for the DHCP lease
};
const char *candidateStateName(uint8_t s);
enum BrokerState : uint8_t {
  kBrokerLoggingDisabled = 0,  // PC logging deliberately off: not a failure
  kBrokerUnconfigured = 1,
  kBrokerWaitingNetwork = 2,
  kBrokerDisconnected = 3,
  kBrokerConnecting = 4,
  kBrokerConnected = 5,
  kBrokerQuiesced = 6,
};
enum OtaState : uint8_t {
  kOtaNeedsCredential = 0,
  kOtaReady = 1,
  kOtaQuiescing = 2,
  kOtaActive = 3,
  kOtaFailed = 4,
};

const char *wifiStateName(uint8_t s);
const char *brokerStateName(uint8_t s);
const char *otaStateName(uint8_t s);

// The PHEC instrument as the bus worker last published it: ONE coherent
// frame (all five channels from the same response), its identity and the
// readiness of each loop. Values are the decoder's hundredths (pH x1000, EC
// uS/cm x100, degC x100, ppm x100).
struct PhecSnap {
  bool simulated;
  bool wiring_confirmed;
  uint8_t link;              // hc::LinkState
  uint8_t measurement;       // hc::MeasureState
  uint8_t ph_gate;           // hc::SensorGate
  uint8_t ec_gate;
  uint8_t maintenance;       // hc::MaintenanceKind
  uint8_t profile;           // hc::ElectrodeProfile
  uint32_t seq;              // sample sequence, 0 = never received
  uint64_t rx_mono_us;       // controller receipt of that frame
  uint32_t boundaries;       // interpretation segments started (history boundaries)
  uint16_t raw[5];
  int32_t value[5];          // usable, kUnsetI32 when invalid
  int32_t decoded[5];        // decoded regardless of validity
  uint8_t quality[5];        // hc::ChannelQuality
  bool saturated;
  int32_t ph_control;        // control medians, kUnsetI32 until ready
  int32_t ec_control_uscm;
  uint32_t poll_period_ms;
  uint32_t freshness_ms;
  uint32_t polls_ok;
  uint32_t polls_failed;
  uint16_t sensor_rev;
  uint16_t calibration_rev;
  bool reporting_verified;
  bool outcome_unknown;
  uint64_t settle_until_us;
  uint32_t good;
  uint32_t failed;
  uint32_t ui_smoothing_ms;
};

// Commanded output state from the output arbiter (not measured).
struct ActuatorSnap {
  uint8_t commanded;             // bit per hc::OutputChannel
  uint8_t owner;                 // hc::OutputOwner
  uint32_t generation;           // a manual request must name this value
  bool schedules_suspended;
  bool maintenance;
  bool lease;
  bool schedule_time_valid;
  uint8_t circulation_reason;    // hc::CirculationReason
  uint64_t on_since_us[8];  // when this output was last commanded ON, 0 = OFF
  uint32_t active_action_id;
  uint8_t active_pump;           // 0xFF none
  uint32_t active_duration_ms;
  uint64_t active_on_us;
  uint64_t on_ms_total[4];       // finite doses and manual latches, since boot
  uint64_t display_on_ms[4];     // operator-resettable display counters
  uint32_t max_off_latency_us;   // measured deadline -> output OFF
  uint32_t last_off_latency_us;
  uint32_t doses_started;
  uint32_t doses_refused;
  uint32_t stop_requests;
};

// An action whose delivered quantity is uncertain (interrupted or found as an
// intent after a reset). Kept until an operator reconciles it.
struct UncertainAction {
  uint32_t action_id;
  uint8_t pump;
  uint8_t kind;
  uint8_t outcome;
  uint32_t requested_ul;
  uint32_t reserved_ul;
  uint32_t commanded_ms;
  uint32_t elapsed_ms;   // kUnsetU32 when unknown (reset during the action)
};

// The outcome of the last few finite actions, so a browser can bind a measured
// volume to the action it actually started (pump-flow calibration). It is the
// bounded projection of the control ledger's ring, not a dose history: nothing
// is added to storage and entries disappear as the ring turns.
enum { kActionResults = 6 };
struct ActionResult {
  uint32_t action_id;
  uint16_t boot_seq;      // the boot that ran it; a trial never crosses a restart
  uint8_t pump;
  uint8_t kind;           // hc::ActionKind
  uint8_t outcome;        // hc::ActionOutcome
  uint8_t into_reservoir;
  uint32_t requested_ul;
  uint32_t commanded_ms;
  uint32_t elapsed_ms;    // measured commanded-ON time, kUnsetU32 when unknown
  uint32_t estimated_ul;
};

// The last few control/output events, for graph markers in an open browser.
// A bounded batch of the events themselves, not a sampled flag. A 400 ms
// injection is a complete start/end pair here; polling the ON state every two
// seconds would miss it entirely. Ten is enough for one A:B event and its
// decision records between two pushes, and it is all the node keeps: the
// browser draws from these, and nothing accumulates on the ESP32.
enum { kRecentEvents = 10 };
struct RecentEvent {
  uint32_t seq;        // increases by one per event this boot
  uint64_t t_ms;       // node monotonic milliseconds: a short pulse has a width
  uint32_t elapsed_ms; // commanded ON time on an action_ended, else 0
  uint16_t type;       // hc::EventType
  uint8_t subject;     // output channel or pump, 0xFF = none
  uint8_t flag;        // commanded state for output events
  char code[32];
};

struct ControlSnap {
  hc::EngineStatus st;
  uint32_t sensor_stop_latency_us;      // last sensor-fault stop: observation -> outputs OFF
  uint32_t sensor_stop_latency_max_us;
  UncertainAction uncertain[8];
  uint8_t uncertain_count;
  ActionResult results[kActionResults];  // newest first
  uint8_t result_count;
  uint16_t boot_seq;                     // this boot's ledger sequence
  uint32_t config_revision;
  uint16_t object_rev[hc::kObjLast + 1];  // indexed by ConfigObject (1..kObjLast)
  uint64_t updated_us;
  bool ledger_available;
  uint32_t ledger_writes;
  uint32_t ledger_failures;
  uint32_t queue_drops;
  hc::InventoryState inventory;
  hc::InventoryLive inventory_live;
  RecentEvent recent[kRecentEvents];  // oldest first
  uint8_t recent_count;
  uint32_t recent_seq;
  bool mode_persisted;          // false while a manual-mode transition could not be stored
};

struct TimeSnap {
  uint8_t quality;              // TimeQuality
  int64_t utc_ms;               // at snapshot time, kNullI64 unsynced
  uint32_t sync_age_ms;
  uint32_t sync_count;
  bool calendar_valid;
  uint16_t local_minute;
  char local_time[24];          // "YYYY-MM-DD HH:MM" or empty
  char source[64];               // the configured time server, when there is one
  uint8_t source_kind;           // hc::TimeSource: where the current clock came from
};

struct NetSnap {
  uint8_t wifi;                 // WifiState
  char ip[16];
  int8_t rssi;
  char ssid[33];
  char hostname[32];
  bool mdns_started;
  bool hostname_conflict;
  bool credentials_from_driver;
  bool ap_active;
  char ap_ssid[33];
  char ap_ip[16];
  uint8_t ap_clients;
  uint8_t phase;                // NetPhase
  uint8_t candidate;            // CandidateState of the last submitted attempt
  char candidate_ssid[33];
  uint32_t ap_ready_ms;         // boot-relative instant the AP became available
  bool saved_network;           // a working network has been saved
  bool mqtt_task_running;
  uint8_t broker;               // BrokerState
  uint8_t collector;            // hc::CollectorReadiness
  uint32_t collector_age_ms;    // kUnsetU32 without a heartbeat since the connection
  char collector_id[hc::kCollectorIdMax];
  uint64_t broker_since_us;
  uint32_t records_published;   // handed to the broker at QoS 0: not confirmed stored
  uint32_t records_discarded;   // not connected, no longer fresh, or publish failed
  uint32_t events_published;
  uint32_t events_discarded;
  uint32_t publish_failures;
  uint32_t broker_disconnects;
  uint32_t collector_rejected;  // heartbeat messages that failed validation
  int32_t last_mqtt_error;
};

struct StorageSnap {
  uint8_t config_state;         // ConfigStoreState
  uint8_t ledger_state;         // LedgerStoreState
};

enum TaskSlot : uint8_t {
  kTaskPhec = 0,
  kTaskControl = 1,
  kTaskMqtt = 2,
  kTaskAsyncTcp = 3,
  kTaskLoop = 4,
  kTaskPeriph = 5,   // I2C bus, DS3231 and the two level sensors (format 9)
  kTaskCount = 6,
};
const char *taskSlotName(uint8_t t);

struct SystemSnap {
  uint32_t heap_free;
  uint32_t heap_min;
  uint32_t heap_largest;
  uint32_t stack_size[kTaskCount];      // bytes, 0 = not running
  uint32_t stack_free_min[kTaskCount];  // high-water mark in bytes
  uint8_t reset_reason;
  uint8_t ota;                  // OtaState
  bool rollback_pending;
  uint32_t ota_failures;
  uint32_t ws_clients;
  bool setup_required;          // no operator password provisioned
};

// The two reservoirs and the DS3231, as the peripheral task last saw them
// (periph_service). Readings only: nothing here is a control decision.
struct TankSnap {
  hc::TankReading r;
  bool configured;              // a distance sensor is configured for this tank
  uint16_t tanks_revision;      // configuration the reading was computed with
  uint32_t samples_ok;
  uint32_t samples_bad;
};

struct RtcSnap {
  bool enabled;                 // network.rtc_enabled
  bool probed;                  // at least one detection attempt was made
  bool present;                 // the module acknowledged at 0x68
  bool valid;                   // OSF clear and the time fields decode
  bool osf;                     // oscillator-stop flag set: time not trusted
  uint8_t decode;               // hc::RtcDecode of the last read
  int64_t utc_ms;               // module time at the last read, kNullI64 when none
  uint64_t read_mono_us;        // when that read happened
  int64_t drift_ms;             // module - node clock at that read, kNullI64 unknown
  bool used_at_boot;            // the node's clock came from it at this boot
  uint64_t write_mono_us;       // last write this boot, 0 = none
  bool write_ok;
  uint32_t writes;
  char error[24];               // last actionable error, "" = none
};

struct PeriphSnap {
  bool bus_started;             // I2C bus on GPIO21/22 running
  char bus_error[32];           // why it is not, "" = running or not needed
  TankSnap tank[hc::kTankCount];
  RtcSnap rtc;
};

struct SharedState {
  PeriphSnap periph;
  PhecSnap phec;
  ActuatorSnap act;
  ControlSnap ctl;
  TimeSnap time;
  NetSnap net;
  StorageSnap stor;
  SystemSnap sys;
};

class StateHub {
public:
  void begin();
  bool lock(uint32_t timeout_ms = 50);
  void unlock();
  SharedState &mut() { return s_; }  // only between lock() and unlock()
  bool snapshot(SharedState *out, uint32_t timeout_ms = 100);

private:
  SemaphoreHandle_t mutex_ = NULL;
  SharedState s_;
};

extern StateHub g_state;
