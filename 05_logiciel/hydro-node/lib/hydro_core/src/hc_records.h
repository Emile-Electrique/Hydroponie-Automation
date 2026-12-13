// hc_records.h -- localt.hydroponics.v1 records for the live-only delivery
// profile: the periodic sample built from the current snapshot, engine and
// system events, and their JSON wire serializers.
//
// VERSION DOMAINS (independent):
//   schema_version 1           MQTT envelope shared with every LocalT node
//   payload_schema             "localt.hydroponics.v1" (this profile)
//   delivery_mode              "live_only", declared in /meta: a record is
//                              published when it is created and is never
//                              stored, retried or replayed by the node
//   config / ledger formats    NVS blobs (hc_config, hc_ledger)
//   firmware_version/build_id  the image that produced the record
//
// DETERMINISM: integers and fixed-point decimals only, fixed key order, name
// tables that may only be appended to. tests/test_records checks golden bytes
// so every wire change is deliberate and regenerated into the fixtures.

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_config.h"
#include "hc_engine.h"
#include "hc_inventory.h"
#include "hc_phec.h"
#include "hc_types.h"
#include "hc_util.h"

namespace hc {

class JsonWriter;

static const int kSchemaVersion = 1;
extern const char kPayloadSchema[];  // "localt.hydroponics.v1"
extern const char kDeliveryMode[];   // "live_only"

enum {
  kNodeIdMax = 24,
  kBootIdBytes = 16,
  kFwVersionMax = 16,
  kBuildIdMax = 24,
  kTimeSourceMax = 64,
  // Wire size bounds. The sample bound covers the measured worst case (every
  // inhibition, alarm and error set, maximal identifiers, four bottles with
  // every uncertainty, the five PHEC channels: 6880 bytes, printed by
  // test_records) plus 512 bytes, rounded up. A typical sample is about
  // 4.9 KB. The MQTT write buffer is sized from kMaxRecordJson.
  kMaxSampleJson = 7680,
  kMaxEventJson = 3072,
  kMaxRecordJson = kMaxSampleJson,
};

struct RecordOrigin {
  char node_id[kNodeIdMax];
  uint8_t boot_id[kBootIdBytes];
  char firmware_version[kFwVersionMax];
  char build_id[kBuildIdMax];
  uint8_t simulated;  // 1 = produced by the simulation build (never a real observation)
};

struct RecordTime {
  uint64_t mono_us;         // event time, or sample acquisition-cycle start
  int64_t utc_ms;           // kNullI64 while unsynced
  uint8_t quality;          // TimeQuality
  uint32_t sync_age_ms;     // kUnsetU32 when unsynced
  uint32_t uncertainty_ms;  // kUnsetU32 unless estimated from a measured exchange
};
void recordTimeClear(RecordTime *t);

// Where a sample's measurements come from. Records of the analog era carried
// ADC calibration schemes instead; a collector keeps them with their own
// source and units and never reinterprets them.
extern const char kMeasurementSource[];      // "phec_modbus_rtu"
extern const char kSimulatedMeasurementSource[];  // "phec_simulated"

enum CirculationReason : uint8_t {
  kCircOffSchedule = 0,
  kCircOnSchedule = 1,
  kCircOnLease = 2,
  kCircOnAlwaysOn = 3,
  kCircOffAlwaysOff = 4,
  kCircOffTimeInvalid = 5,
  kCircOffInhibited = 6,
  kCircManual = 7,          // manual mode owns the output
  kCircOffSuspended = 8,    // schedules suspended until an explicit resume
  kCircOffMaintenance = 9,  // firmware maintenance
};
const char *circulationReasonName(uint8_t r);

enum SampleError : uint8_t {
  kSErrNone = 0,
  kSErrPhUnavailable = 1,
  kSErrEcUnavailable = 2,
  kSErrPhStale = 3,
  kSErrEcStale = 4,
  kSErrAcquisitionOverrun = 5,   // retired with the analog acquisition
  kSErrLinkNotOnline = 6,        // the PHEC link is degraded, offline or not configured
  kSErrTemperatureInvalid = 7,   // temperature invalid or outside 0-60 degC
};
const char *sampleErrorName(uint8_t e);

// Bit positions in SampleV1::outputs_commanded (== hc_outputs channel numbers).
enum OutputBit : uint8_t {
  kOutBitPump1 = 1u << 0,
  kOutBitPump2 = 1u << 1,
  kOutBitPump3 = 1u << 2,
  kOutBitPump4 = 1u << 3,
  kOutBitCirculation = 1u << 4,
  kOutBitLight1 = 1u << 5,
  kOutBitLight2 = 1u << 6,
  kOutBitSpare = 1u << 7,  // GPIO17, unused MOSFET gate output
};

// One measured quantity of the PHEC frame a sample carries. Units are the
// decoder's: pH x1000, EC uS/cm x100, temperature degC x100, TDS and
// salinity ppm x100.
struct SampleChannelV1 {
  uint8_t quality;        // ChannelQuality of that frame
  uint8_t has_raw;        // 1 when a frame was decoded (every 16-bit word is legitimate)
  uint16_t raw;           // the instrument's register word
  int32_t value;          // usable measured value, kUnsetI32 when invalid
  int32_t decoded;        // decoded regardless of validity, kUnsetI32 when not interpretable
  int32_t control;        // pH/EC: the control median, kUnsetI32 otherwise
  uint32_t age_ms;        // frame age when the record was created, kUnsetU32
};

struct SampleV1 {
  uint64_t record_seq;  // per-boot publication counter
  uint32_t duration_us; // 0: one bus transaction, received at time.mono_us
  RecordTime time;      // controller RECEIPT of the frame (the instrument has no clock)
  // Deduplication identity: (node_id, boot_id, sample_sequence).
  uint32_t sample_seq;
  uint8_t link_state;         // LinkState
  uint8_t measurement_state;  // MeasureState
  uint8_t ph_gate;            // SensorGate
  uint8_t ec_gate;
  SampleChannelV1 ph;
  SampleChannelV1 ec;
  SampleChannelV1 temp;
  SampleChannelV1 tds;
  SampleChannelV1 sal;
  uint8_t mode;
  uint8_t phase;
  uint8_t action_state;
  uint8_t hold_reason;
  uint32_t inhibitions;
  uint32_t alarms;
  uint32_t mix_remaining_s;
  uint32_t cooldown_remaining_s;
  uint32_t next_decision_s;
  uint32_t active_action_id;  // 0 = none
  uint32_t volume_ml;         // 0 = no active batch
  uint8_t volume_basis;
  uint32_t volume_age_s;      // kUnsetU32 = unknown
  uint8_t volume_expired;
  uint32_t pump_est_ul[4];
  uint32_t pump_uncertain_ul[4];
  uint8_t outputs_commanded;
  uint8_t circulation_reason;
  uint8_t sample_valid;
  uint8_t error_count;
  uint8_t errors[4];
};
void sampleClear(SampleV1 *s);
// Fills the five channels from a decoded frame and its control values.
void sampleFromMeasurement(const PhecMeasurement &m, int32_t ph_control, int32_t ec_control_uscm,
                           uint32_t age_ms, SampleV1 *s);

// The configuration facts a sample reports (current settings at publication).
struct SampleContextV1 {
  uint32_t config_revision;
  uint16_t rev_profile;
  uint16_t rev_recipe;
  uint16_t rev_installation;
  uint16_t rev_calibration;
  uint16_t rev_timing;
  uint16_t rev_schedule;
  uint16_t rev_control;
  uint16_t rev_sensor;               // the local sensor object
  uint16_t sensor_calibration_rev;   // controller-recorded instrument calibrations
  char batch_id[kBatchIdMax];
  int32_t ph_target;
  int32_t ph_band_low;
  int32_t ph_band_high;
  int32_t ec_target;
  int32_t ec_band_low;
  int32_t ec_band_high;
  uint8_t ec_enabled;
  uint8_t electrode;           // ElectrodeProfile used to decode EC/TDS/salinity
  uint32_t acquisition_period_ms;  // PHEC poll period
  uint32_t archive_period_ms;  // PC publication period of samples
  uint32_t max_sensor_age_ms;  // PHEC freshness deadline
  uint8_t pump_roles[4];
  uint8_t simulated_source;    // measurements from the simulation build's plant model
  char time_source[kTimeSourceMax];
};
// `ec_target_uscm` is the ACTIVE recipe phase's target (kUnsetI32 when the EC
// loop is off or the phase is unknown): EC has no fixed profile band any more,
// so the record carries the target the controller was actually regulating to.
void contextFromConfig(const ConfigBundle &cfg, const char *batch_id, const char *time_source,
                       int32_t ec_target_uscm, uint16_t sensor_calibration_rev, SampleContextV1 *out);

// Present-state facts published with each sample.
struct SampleLiveExtras {
  uint8_t output_owner;        // OutputOwner
  uint32_t output_generation;
  uint8_t schedules_suspended;
  // The two independent regulation loops at the time of this sample.
  uint8_t ec_loop_enabled;
  uint8_t ph_loop_enabled;
  const InventoryState *inventory;  // NULL: "inventory": null
  InventoryLive inventory_live;
};
void sampleExtrasClear(SampleLiveExtras *x);

// `ctx` or `extras` may be NULL: the fields they provide are then null.
// Returns bytes written (no NUL) or 0 if it would not fit.
size_t sampleToJson(const SampleV1 &s, const SampleContextV1 *ctx, const RecordOrigin &origin,
                    const SampleLiveExtras *extras, char *out, size_t cap);

// Shared envelope for events: schema_version, kind, payload_schema, identity,
// firmware, simulated flag, config_revision.
void writeEventEnvelope(JsonWriter &w, const char *kind, const RecordOrigin &origin, uint64_t seq,
                        uint32_t config_revision);
void writeEventTime(JsonWriter &w, const RecordTime &t, const char *source);

size_t engineEventToJson(const EngineEvent &e, uint64_t seq, const RecordTime &t,
                         const RecordOrigin &origin, uint32_t config_revision,
                         const char *time_source, char *out, size_t cap);

// Facts of this boot, published in the retained /meta document (hc_live). The
// live-only profile has no boot record: an event from before the broker
// connection is never delivered later.
struct BootInfo {
  uint8_t reset_reason;
  const char *reset_reason_name;
  uint16_t boot_seq;
  uint8_t chip_revision;
  uint32_t flash_bytes;
  uint32_t heap_free;
  uint8_t ledger_available;
  uint8_t uncertain_actions;
  uint8_t bottles_uncertain;  // slot bits
  uint8_t config_from_storage;
  uint8_t rollback_pending;
  uint8_t manual_mode;        // the remembered mode is manual: outputs stay OFF until operated
  const char *hardware_profile;
  const char *partition_layout;
};

// config_changed carries the redacted effective object as a pre-serialized
// JSON fragment (from hc_config writers; secrets are never included).
size_t configChangedToJson(uint8_t object, uint16_t object_revision, uint16_t previous_revision,
                           const char *request_id, const char *source, const char *effective_json,
                           size_t effective_len, uint64_t seq, const RecordTime &t,
                           const RecordOrigin &origin, uint32_t config_revision, char *out, size_t cap);

struct OtaInfo {
  uint8_t failed;
  int32_t error_code;
  uint8_t stage;
  uint32_t bytes_written;
  uint32_t interrupted_action_id;
  uint8_t dosing_stopped;
  const char *detail;
};
size_t otaEventToJson(const OtaInfo &o, uint64_t seq, const RecordTime &t, const RecordOrigin &origin,
                      uint32_t config_revision, char *out, size_t cap);

size_t storageFaultToJson(const char *store, const char *operation, int32_t error_code,
                          const char *detail, uint64_t seq, const RecordTime &t,
                          const RecordOrigin &origin, uint32_t config_revision, char *out, size_t cap);

}  // namespace hc
