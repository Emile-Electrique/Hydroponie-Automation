#include "hc_live.h"

#include <ArduinoJson.h>

#include <cstdio>
#include <cstring>

#include "hc_engine.h"
#include "hc_json_writer.h"
#include "hc_ledger.h"
#include "hc_outputs.h"
#include "hc_phec.h"

namespace hc {

const char kCollectorStatusTopic[] = "localt/v1/collector/status";

const char *collectorReadinessName(uint8_t r) {
  switch (r) {
  case kCollectorLoggingDisabled: return "logging_disabled";
  case kCollectorReady: return "ready";
  case kCollectorNotReady: return "not_ready";
  case kCollectorStale: return "no_recent_heartbeat";
  default: return "unknown";
  }
}

const char *collectorParseName(uint8_t p) {
  switch (p) {
  case kCollectorParseOk: return "ok";
  case kCollectorParseInvalidJson: return "invalid_json";
  case kCollectorParseWrongSchema: return "unsupported_schema_version";
  case kCollectorParseWrongKind: return "not_a_collector_status";
  case kCollectorParseBadField: return "invalid_field";
  case kCollectorParseTooLarge: return "too_large";
  default: return "unknown";
  }
}

uint8_t parseCollectorStatus(const char *json, size_t len, CollectorStatusMsg *out) {
  memset(out, 0, sizeof(*out));
  out->heartbeat_period_ms = kUnsetU32;
  if (json == NULL || len == 0) return kCollectorParseInvalidJson;
  if (len > (size_t)kCollectorStatusMaxJson) return kCollectorParseTooLarge;
  JsonDocument doc;
  if (deserializeJson(doc, json, len) || !doc.is<JsonObjectConst>()) return kCollectorParseInvalidJson;
  JsonObjectConst o = doc.as<JsonObjectConst>();
  if (!o["schema_version"].is<int>() || o["schema_version"].as<int>() != 1) return kCollectorParseWrongSchema;
  if (!o["kind"].is<const char *>() || strcmp(o["kind"].as<const char *>(), "collector_status") != 0) {
    return kCollectorParseWrongKind;
  }
  if (!o["collector_id"].is<const char *>()) return kCollectorParseBadField;
  const char *id = o["collector_id"].as<const char *>();
  if (id[0] == '\0' || strlen(id) >= sizeof(out->collector_id)) return kCollectorParseBadField;
  if (!o["status"].is<const char *>()) return kCollectorParseBadField;
  const char *status = o["status"].as<const char *>();
  if (strcmp(status, "ready") != 0 && strcmp(status, "not_ready") != 0 && strcmp(status, "stopping") != 0) {
    return kCollectorParseBadField;
  }
  bool database_ready = true;
  if (!o["database_ready"].isNull()) {
    if (!o["database_ready"].is<bool>()) return kCollectorParseBadField;
    database_ready = o["database_ready"].as<bool>();
  }
  if (!o["heartbeat_seq"].isNull() && !o["heartbeat_seq"].is<const char *>()) return kCollectorParseBadField;
  if (!o["heartbeat_period_ms"].isNull()) {
    if (!o["heartbeat_period_ms"].is<uint32_t>()) return kCollectorParseBadField;
    const uint32_t period = o["heartbeat_period_ms"].as<uint32_t>();
    if (period < 100u || period > 600000u) return kCollectorParseBadField;
    out->heartbeat_period_ms = period;
  }
  bool accepts = true;
  if (!o["accepted_payload_schemas"].isNull()) {
    if (!o["accepted_payload_schemas"].is<JsonArrayConst>()) return kCollectorParseBadField;
    accepts = false;
    for (JsonVariantConst v : o["accepted_payload_schemas"].as<JsonArrayConst>()) {
      if (!v.is<const char *>()) return kCollectorParseBadField;
      if (strcmp(v.as<const char *>(), kPayloadSchema) == 0) accepts = true;
    }
  }
  copyString(out->collector_id, sizeof(out->collector_id), id);
  copyString(out->status, sizeof(out->status), status);
  out->database_ready = database_ready ? 1 : 0;
  out->accepts_profile = accepts ? 1 : 0;
  out->ready = (strcmp(status, "ready") == 0 && database_ready && accepts) ? 1 : 0;
  return kCollectorParseOk;
}

void CollectorTracker::reset() {
  have_ = false;
  ready_ = false;
  last_ms_ = 0;
  id_[0] = '\0';
  heartbeats_ = 0;
  rejected_ = 0;
}

void CollectorTracker::onHeartbeat(const CollectorStatusMsg &m, uint64_t now_ms) {
  have_ = true;
  ready_ = m.ready != 0;
  last_ms_ = now_ms;
  copyString(id_, sizeof(id_), m.collector_id);
  ++heartbeats_;
}

uint8_t CollectorTracker::state(bool logging_enabled, bool connected, uint64_t now_ms) const {
  if (!logging_enabled) return kCollectorLoggingDisabled;
  if (!connected || !have_) return kCollectorUnknown;
  if (now_ms < last_ms_ || now_ms - last_ms_ > (uint64_t)kCollectorStaleMs) return kCollectorStale;
  return ready_ ? kCollectorReady : kCollectorNotReady;
}

uint32_t CollectorTracker::ageMs(uint64_t now_ms) const {
  if (!have_ || now_ms < last_ms_) return kUnsetU32;
  const uint64_t age = now_ms - last_ms_;
  return age > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)age;
}

// ===========================================================================
//  /meta
// ===========================================================================
namespace {

const char *outputType(uint8_t ch) {
  if (ch < 4) return "peristaltic_dosing_pump";
  if (ch == kOutCirculation) return "circulation_pump_relay";
  if (ch == kOutSpare) return "unused_mosfet_output";
  return "light_relay";
}

}  // namespace

size_t liveMetaToJson(const LiveMetaInfo &m, char *out, size_t cap) {
  if (m.origin == NULL || m.cfg == NULL) return 0;
  const ConfigBundle &c = *m.cfg;
  char boot_hex[2 * kBootIdBytes + 1];
  hexEncode(m.origin->boot_id, kBootIdBytes, boot_hex);
  JsonWriter w(out, cap);
  w.beginObject();
  w.kvI64("schema_version", kSchemaVersion);
  w.kvStr("kind", "meta");
  w.kvStr("node_id", m.origin->node_id);
  w.kvStr("boot_id", boot_hex);
  w.kvStrOrNull("hostname", m.hostname);
  w.kvStrOrNull("ip", m.ip);
  if (m.machine_name != NULL) w.kvStr("machine_name", m.machine_name);
  if (m.location != NULL) {
    if (m.location[0] != '\0') w.kvStr("location", m.location);
    else w.kvNull("location");
  }
  w.kvStr("firmware_version", m.origin->firmware_version);
  w.kvStr("build_id", m.origin->build_id);
  w.kvBool("simulated", m.origin->simulated != 0);
  w.kvStr("payload_schema", kPayloadSchema);
  w.kvStr("delivery_mode", kDeliveryMode);
  w.kvU64("config_format_version", kConfigFormatVersion);
  w.kvU64("ledger_format_version", kLedgerFormatVersion);
  w.kvU64("config_revision", c.config_revision);
  w.kvStrOrNull("hardware_profile", m.hardware_profile);
  w.kvStrOrNull("partition_layout", m.partition_layout);
  w.kvStr("sensor", "hydroponics-system");
  w.kvStr("sensor_instance", "reservoir-0");
  w.kvStr("control_mode", controlModeName(c.control.mode));
  w.kvU64("uptime_s", m.uptime_s);

  w.key("boot");
  if (m.boot != NULL) {
    w.beginObject();
    w.kvU64("boot_sequence", m.boot->boot_seq);
    w.kvStrOrNull("reset_reason", m.boot->reset_reason_name);
    w.kvBool("control_storage_available", m.boot->ledger_available != 0);
    w.kvU64("uncertain_actions_at_boot", m.boot->uncertain_actions);
    w.key("bottles_uncertain_at_boot");
    w.beginArray();
    for (uint8_t i = 0; i < kBottleCount; ++i) {
      if (m.boot->bottles_uncertain & (1u << i)) w.valueStr(bottleId(i));
    }
    w.endArray();
    w.kvBool("configuration_loaded_from_storage", m.boot->config_from_storage != 0);
    w.kvStr("outputs_at_boot", "all_off_schedules_evaluated_when_time_is_reliable");
    w.endObject();
  } else {
    w.valueNull();
  }

  // One PHEC instrument on RS-485 / Modbus RTU provides all five channels.
  // Its identity is local: the instrument reports no serial number, firmware
  // or sample timestamp, so none is invented here.
  w.key("sensor_instances");
  w.beginArray();
  static const char *const kKeys[5] = {"ph", "ec_ms_cm", "temperature_c", "tds_ppm", "salinity_ppm"};
  static const char *const kUnits[5] = {"pH", "mS/cm", "degC", "ppm", "ppm"};
  for (uint8_t i = 0; i < 5; ++i) {
    w.beginObject();
    char inst[24];
    snprintf(inst, sizeof(inst), "phec-0/%s", phecChannelName(i));
    w.kvStr("instance", inst);
    w.kvStr("measurement", kKeys[i]);
    w.kvStr("unit", kUnits[i]);
    w.kvStr("interface", "PHEC five-in-one, RS-485 Modbus RTU FC03 0x0000-0x0004");
    if (i == kPhecEc || i == kPhecTds || i == kPhecSalinity) {
      w.kvStr("electrode_profile", electrodeProfileName(c.sensor.electrode));
    }
    if (i == kPhecEc) w.kvStr("compensation", "sensor_reported_not_documented");
    w.kvStrOrNull("instrument_label", c.sensor.instrument_label[0] ? c.sensor.instrument_label : NULL);
    w.endObject();
  }
  w.endArray();

  w.key("actuator_instances");
  w.beginArray();
  for (uint8_t ch = 0; ch < kOutputCount; ++ch) {
    w.beginObject();
    w.kvStr("instance", outputInstanceName(ch));
    w.kvStr("type", outputType(ch));
    if (ch < 4) w.kvStr("role", pumpRoleName(c.install.pumps[ch].role));
    if (m.output_gpios != NULL) w.kvU64("gpio", m.output_gpios[ch]);
    w.kvBool("connected", outputConnected(c.schedule, ch));
    w.kvNull("feedback");
    w.endObject();
  }
  w.endArray();

  w.key("delivery");
  w.beginObject();
  w.kvStr("mode", kDeliveryMode);
  w.kvU64("records_qos", 0);
  w.kvBool("records_retained", false);
  w.kvBool("application_ack", false);
  w.kvStr("node_backlog", "none");
  w.kvBool("reconnect_replay", false);
  w.kvU64("sample_period_ms", c.timing.archive_period_ms);
  w.kvStr("samples", "fresh_acquisition_published_when_connected_else_discarded");
  w.kvStr("events", "published_only_while_connected");
  w.kvStr("collector_status_topic", kCollectorStatusTopic);
  w.kvU64("collector_status_stale_ms", kCollectorStaleMs);
  w.endObject();

  w.key("capabilities");
  w.beginObject();
  w.kvBool("local_autonomous_control", true);
  // The two independent loops replace the retired mutually exclusive modes,
  // and a dosing pump only ever runs as one finite interval.
  w.kvBool("independent_ec_ph_loops", true);
  w.kvBool("ec_recipe_phases", true);
  w.kvBool("operator_finite_doses", true);
  w.kvBool("bottle_inventory", true);
  w.kvBool("browser_session_graphs", true);
  w.kvBool("node_history", false);
  w.kvBool("remote_commands", false);
  w.kvBool("ota", true);
  w.kvBool("local_web_interface", true);
  w.kvU64("max_record_bytes", kMaxRecordJson);
  w.endObject();

  w.key("topics");
  w.beginObject();
  w.kvStrOrNull("records", m.topic_records);
  w.kvStrOrNull("availability", m.topic_availability);
  w.kvStrOrNull("meta", m.topic_meta);
  w.kvStrOrNull("health", m.topic_health);
  w.kvStr("collector_status", kCollectorStatusTopic);
  w.endObject();

  w.endObject();
  return w.ok() ? w.length() : 0;
}

// ===========================================================================
//  /availability and /health
// ===========================================================================
size_t liveAvailabilityToJson(const RecordOrigin &origin, const char *state, uint32_t uptime_s, char *out,
                              size_t cap) {
  if (state == NULL) return 0;
  char boot_hex[2 * kBootIdBytes + 1];
  hexEncode(origin.boot_id, kBootIdBytes, boot_hex);
  JsonWriter w(out, cap);
  w.beginObject();
  w.kvI64("schema_version", kSchemaVersion);
  w.kvStr("node_id", origin.node_id);
  w.kvStr("boot_id", boot_hex);
  w.kvStr("state", state);
  w.kvStr("firmware_version", origin.firmware_version);
  w.kvStr("payload_schema", kPayloadSchema);
  w.kvStr("delivery_mode", kDeliveryMode);
  w.kvBool("simulated", origin.simulated != 0);
  w.kvU64("uptime_s", uptime_s);
  w.endObject();
  return w.ok() ? w.length() : 0;
}

size_t liveLastWillToJson(const RecordOrigin &origin, char *out, size_t cap) {
  char boot_hex[2 * kBootIdBytes + 1];
  hexEncode(origin.boot_id, kBootIdBytes, boot_hex);
  JsonWriter w(out, cap);
  w.beginObject();
  w.kvI64("schema_version", kSchemaVersion);
  w.kvStr("node_id", origin.node_id);
  w.kvStr("boot_id", boot_hex);
  w.kvStr("state", "offline");
  w.kvStr("reason", "last_will");
  w.endObject();
  return w.ok() ? w.length() : 0;
}

namespace {

void writeBits(JsonWriter &w, const char *key, uint32_t bits, const char *(*namer)(uint32_t)) {
  w.key(key);
  w.beginArray();
  for (int i = 0; i < 32; ++i) {
    if (bits & (1u << i)) w.valueStr(namer(1u << i));
  }
  w.endArray();
}

void writeLatest(JsonWriter &w, const char *key, const LiveHealthChannel &c, const char *unit, uint64_t now_us,
                 uint32_t max_age_ms) {
  const bool have = c.quality == kQualOk && c.control != kUnsetI32;
  const uint32_t age = c.mono_us != 0 && now_us > c.mono_us ? (uint32_t)((now_us - c.mono_us) / 1000ull) : 0u;
  w.key(key);
  w.beginObject();
  w.kvFixedI32OrNull("value", have ? c.control : kUnsetI32, 3);
  w.kvStr("unit", unit);
  w.kvStr("quality", channelQualityName(c.quality));
  w.kvBool("valid", have && c.mono_us != 0 && age <= max_age_ms);
  w.kvU32OrNull("age_ms", c.mono_us != 0 ? age : kUnsetU32);
  w.endObject();
}

}  // namespace

size_t liveHealthToJson(const LiveHealthInfo &h, char *out, size_t cap) {
  if (h.origin == NULL || h.st == NULL || h.wifi == NULL || h.broker == NULL || h.ota == NULL) return 0;
  const EngineStatus &st = *h.st;
  char boot_hex[2 * kBootIdBytes + 1];
  hexEncode(h.origin->boot_id, kBootIdBytes, boot_hex);
  JsonWriter w(out, cap);
  w.beginObject();
  w.kvI64("schema_version", kSchemaVersion);
  w.kvStr("kind", "health");
  w.kvStr("node_id", h.origin->node_id);
  w.kvStr("boot_id", boot_hex);
  w.kvStr("payload_schema", kPayloadSchema);
  w.kvStr("delivery_mode", kDeliveryMode);
  w.kvBool("simulated", h.origin->simulated != 0);
  w.kvU64("uptime_s", h.now_us / 1000000ull);
  w.kvU64("heap_free", h.heap_free);
  w.kvU64("heap_min", h.heap_min);
  w.kvU64("heap_largest_block", h.heap_largest_block);
  w.kvI64("rssi_dbm", h.rssi_dbm);

  w.key("state");
  w.beginObject();
  w.kvStr("wifi", h.wifi);
  w.kvStr("broker", h.broker);
  w.kvStr("collector", collectorReadinessName(h.collector));
  w.kvStr("clock", timeQualityName(h.clock));
  w.kvBool("control_storage_available", h.control_storage_available);
  w.kvStr("ota", h.ota);
  w.kvStr("output_owner", outputOwnerName(h.output_owner));
  w.kvBool("schedules_suspended", h.schedules_suspended);
  w.endObject();

  w.key("transport");
  w.beginObject();
  w.kvU64("records_published_qos0_not_confirmed", h.records_published);
  w.kvU64("records_discarded", h.records_discarded);
  w.kvU64("events_published", h.events_published);
  w.kvU64("events_discarded", h.events_discarded);
  w.kvU64("publish_failures", h.publish_failures);
  w.kvU64("broker_disconnects", h.broker_disconnects);
  w.kvU32OrNull("collector_heartbeat_age_ms", h.collector_heartbeat_age_ms);
  w.endObject();

  w.key("control");
  w.beginObject();
  w.kvStr("mode", controlModeName(st.mode));
  w.kvStr("phase", phaseName(st.phase));
  w.kvStr("action_state", actionStateName(st.action_state));
  w.kvStrOrNull("hold_reason", st.hold_reason != kHoldNone ? holdReasonName(st.hold_reason) : NULL);
  w.kvStrOrNull("batch_id", st.batch_active ? st.batch_id : NULL);
  writeBits(w, "inhibitions", st.inhibitions, inhibitName);
  writeBits(w, "alarms", st.alarms, alarmName);
  w.kvU64("uncertain_actions", st.uncertain_actions);
  // The two independent loops, so the PC can tell "pH only" from "EC only"
  // without reconstructing it from a retired mode selector.
  w.kvBool("ec_loop_enabled", st.ec_loop.enabled);
  w.kvBool("ph_loop_enabled", st.ph_loop.enabled);
  w.endObject();

  w.key("latest");
  w.beginObject();
  writeLatest(w, "ph", h.ph, "pH", h.now_us, h.max_input_age_ms);
  writeLatest(w, "ec_ms_cm", h.ec, "mS/cm", h.now_us, h.max_input_age_ms);
  w.endObject();

  w.endObject();
  return w.ok() ? w.length() : 0;
}

}  // namespace hc
