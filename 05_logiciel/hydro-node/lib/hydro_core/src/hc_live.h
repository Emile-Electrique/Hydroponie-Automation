// hc_live.h -- the live-only delivery profile of localt.hydroponics.v1.
//
// The node publishes a record when it is created and never stores, retries or
// replays it. This module holds the parts of that profile that can be tested
// on a host:
//   * the PC collector's readiness heartbeat (topic localt/v1/collector/status,
//     QoS 0, not retained), its validation and a tracker that reports the
//     collector as ready only while a fresh heartbeat says so. A broker
//     connection alone is never reported as "data saved";
//   * the freshness rule for publishing a sample;
//   * the retained /meta document declaring delivery_mode "live_only".
//
// Readiness is diagnostic only: it never gates local control or manual outputs.

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_config.h"
#include "hc_records.h"

namespace hc {

extern const char kCollectorStatusTopic[];  // "localt/v1/collector/status"

enum {
  kCollectorStaleMs = 15000,       // node monotonic time since the last heartbeat
  kCollectorStatusMaxJson = 512,   // larger messages are refused unparsed
  kCollectorIdMax = 48,
};

enum CollectorReadiness : uint8_t {
  kCollectorLoggingDisabled = 0,  // PC logging deliberately off
  kCollectorUnknown = 1,          // not connected, or no heartbeat since the connection
  kCollectorReady = 2,            // fresh heartbeat: collector and database ready
  kCollectorNotReady = 3,         // fresh heartbeat reporting not ready
  kCollectorStale = 4,            // the last heartbeat is older than kCollectorStaleMs
};
const char *collectorReadinessName(uint8_t r);

enum CollectorParse : uint8_t {
  kCollectorParseOk = 0,
  kCollectorParseInvalidJson = 1,
  kCollectorParseWrongSchema = 2,
  kCollectorParseWrongKind = 3,
  kCollectorParseBadField = 4,
  kCollectorParseTooLarge = 5,
};
const char *collectorParseName(uint8_t p);

struct CollectorStatusMsg {
  char collector_id[kCollectorIdMax];
  char status[16];               // ready | not_ready | stopping
  uint8_t database_ready;        // absent counts as true
  uint8_t accepts_profile;       // absent list counts as true
  uint8_t ready;                 // status ready, database ready and this profile accepted
  uint32_t heartbeat_period_ms;  // kUnsetU32 when absent
};
uint8_t parseCollectorStatus(const char *json, size_t len, CollectorStatusMsg *out);

class CollectorTracker {
public:
  CollectorTracker() { reset(); }
  // Broker connection established or lost: readiness is unknown until a new
  // heartbeat arrives.
  void reset();
  void onHeartbeat(const CollectorStatusMsg &m, uint64_t now_ms);
  void onRejected() { ++rejected_; }
  uint8_t state(bool logging_enabled, bool connected, uint64_t now_ms) const;
  uint32_t ageMs(uint64_t now_ms) const;  // kUnsetU32 when no heartbeat since the connection
  const char *collectorId() const { return have_ ? id_ : ""; }
  uint32_t heartbeats() const { return heartbeats_; }
  uint32_t rejected() const { return rejected_; }

private:
  bool have_;
  bool ready_;
  uint64_t last_ms_;
  char id_[kCollectorIdMax];
  uint32_t heartbeats_;
  uint32_t rejected_;
};

// A sample is published only while the attempt is at most max_delay_ms after
// its creation; otherwise it is discarded, never re-stamped as fresh.
inline bool livePublishFresh(uint64_t created_ms, uint64_t now_ms, uint32_t max_delay_ms) {
  return now_ms >= created_ms && now_ms - created_ms <= (uint64_t)max_delay_ms;
}

struct LiveMetaInfo {
  const RecordOrigin *origin;
  const ConfigBundle *cfg;
  const BootInfo *boot;           // this boot's facts, or NULL
  const uint8_t *output_gpios;    // eight entries in channel order, or NULL
  const char *hostname;
  const char *ip;
  // The machine's display name and location (format 10); NULL = not
  // published (the fixtures). They label the node; node_id identifies it.
  const char *machine_name;
  const char *location;
  const char *hardware_profile;
  const char *partition_layout;
  const char *topic_records;
  const char *topic_availability;
  const char *topic_meta;
  const char *topic_health;
  uint32_t uptime_s;
};
// Retained /meta document. Returns bytes written or 0 when it does not fit.
size_t liveMetaToJson(const LiveMetaInfo &m, char *out, size_t cap);

// Retained /availability (QoS 1): state "online", "updating" or "offline".
size_t liveAvailabilityToJson(const RecordOrigin &origin, const char *state, uint32_t uptime_s, char *out,
                              size_t cap);
// The last will the broker publishes on /availability after an unexpected
// disconnect: state "offline", reason "last_will".
size_t liveLastWillToJson(const RecordOrigin &origin, char *out, size_t cap);

struct EngineStatus;

struct LiveHealthChannel {
  uint8_t quality;   // ChannelQuality
  int32_t control;   // value on the control basis, kUnsetI32 when none
  uint64_t mono_us;  // acquisition time, 0 when never acquired
};

struct LiveHealthInfo {
  const RecordOrigin *origin;
  const EngineStatus *st;
  uint64_t now_us;
  uint32_t heap_free;
  uint32_t heap_min;
  uint32_t heap_largest_block;
  int8_t rssi_dbm;
  const char *wifi;  // state names owned by the application layer
  const char *broker;
  const char *ota;
  uint8_t collector;  // CollectorReadiness
  uint8_t clock;      // TimeQuality
  uint8_t output_owner;
  bool control_storage_available;
  bool schedules_suspended;
  uint32_t records_published;
  uint32_t records_discarded;
  uint32_t events_published;
  uint32_t events_discarded;
  uint32_t publish_failures;
  uint32_t broker_disconnects;
  uint32_t collector_heartbeat_age_ms;  // kUnsetU32 when no heartbeat since the connection
  uint32_t max_input_age_ms;
  LiveHealthChannel ph;
  LiveHealthChannel ec;
};
// /health (QoS 0, not retained): current diagnostics, never archival data.
// Returns bytes written or 0 when it does not fit or a state name is missing.
size_t liveHealthToJson(const LiveHealthInfo &h, char *out, size_t cap);

}  // namespace hc
