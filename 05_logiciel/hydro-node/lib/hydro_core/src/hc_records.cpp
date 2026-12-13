#include "hc_records.h"

#include <cstdio>
#include <cstring>

#include "hc_json_writer.h"
#include "hc_outputs.h"

namespace hc {

const char kPayloadSchema[] = "localt.hydroponics.v1";
const char kDeliveryMode[] = "live_only";

namespace {

const char *const kPumpInstances[4] = {"pump-1", "pump-2", "pump-3", "pump-4"};

void writeBits(JsonWriter &w, const char *key, uint32_t bits, const char *(*namer)(uint32_t)) {
  w.key(key);
  w.beginArray();
  for (int i = 0; i < 32; ++i) {
    const uint32_t bit = 1u << i;
    if (bits & bit) w.valueStr(namer(bit));
  }
  w.endArray();
}

void writeUncertainty(JsonWriter &w, uint32_t bits) {
  w.key("uncertainty");
  w.beginArray();
  for (int i = 0; i < 16; ++i) {
    if (bits & (1u << i)) w.valueStr(inventoryUncertaintyName((uint16_t)(1u << i)));
  }
  w.endArray();
}

void writeActionIdOrNull(JsonWriter &w, const char *key, uint32_t id) {
  w.key(key);
  if (id != 0) {
    w.valueU64Str(id);
  } else {
    w.valueNull();
  }
}

// Decimals and units of each PHEC channel on the wire. Values are exact
// renderings of the decoder's hundredths: EC in mS/cm needs five decimals to
// keep a K = 0.1 electrode's 0.01 uS/cm resolution.
struct ChannelWire {
  const char *key;
  const char *unit;
  const char *instance;
  uint8_t decimals;
};
const ChannelWire kChannelWire[5] = {
    {"ph", "pH", "phec-0/ph", 3},
    {"ec_ms_cm", "mS/cm", "phec-0/ec", 5},
    {"temperature_c", "degC", "phec-0/temperature", 2},
    {"tds_ppm", "ppm", "phec-0/tds", 2},
    {"salinity_ppm", "ppm", "phec-0/salinity", 2},
};

// A measurement object exactly as it appears under "measurements". A value
// is valid only while it is fresh; an invalid or stale value is null with a
// reason, never a plausible zero.
void writeChannel(JsonWriter &w, const SampleChannelV1 &c, uint8_t ch, const SampleV1 &s,
                  const SampleContextV1 *ctx) {
  const ChannelWire &cw = kChannelWire[ch];
  const uint32_t max_age = ctx != NULL ? ctx->max_sensor_age_ms : 0;
  const bool fresh = c.has_raw && c.age_ms != kUnsetU32 && ctx != NULL && c.age_ms <= max_age;
  const bool have_value = c.value != kUnsetI32 && (c.quality == kQualOk || c.quality == kQualSaturated);
  const bool valid = have_value && fresh;
  w.beginObject();
  w.kvFixedI32OrNull("value", valid ? c.value : kUnsetI32, cw.decimals);
  w.kvStr("unit", cw.unit);
  w.kvBool("valid", valid);
  w.kvStr("quality", channelQualityName(c.quality));
  w.key("reason");
  if (valid) {
    w.valueNull();
  } else if (have_value && !fresh) {
    w.valueStr("stale");
  } else {
    w.valueStr(channelQualityName(c.quality));
  }
  w.kvStr("sensor_instance", cw.instance);
  w.kvU32OrNull("age_ms", c.has_raw ? c.age_ms : kUnsetU32);
  w.kvFixedI32OrNull("decoded_value", c.decoded, cw.decimals);
  w.key("raw");
  if (c.has_raw) {
    w.valueU64(c.raw);
  } else {
    w.valueNull();
  }
  if (ch == kPhecPh || ch == kPhecEc) {
    // The control median, from new accepted samples only. EC regulates on
    // whole uS/cm, so its control value is rendered from that unit.
    w.kvFixedI32OrNull("control_value", valid ? c.control : kUnsetI32, 3);
    w.kvStr("gate", sensorGateName(ch == kPhecPh ? s.ph_gate : s.ec_gate));
  }
  if (ch == kPhecEc) {
    w.kvFixedI32OrNull("us_cm", valid ? c.value : kUnsetI32, 2);
    // The instrument does not document its Modbus EC temperature reference:
    // the value is reported as sensor-reported, never relabelled EC25.
    w.kvStr("compensation", "sensor_reported_not_documented");
  }
  w.endObject();
}

void writeOutput(JsonWriter &w, const char *key, bool on, const char *reason) {
  w.key(key);
  w.beginObject();
  w.kvBool("commanded_on", on);
  if (reason != NULL) w.kvStr("reason", reason);
  w.kvNull("feedback");
  w.endObject();
}

}  // namespace

// ===========================================================================
//  Names (append-only tables)
// ===========================================================================
const char kMeasurementSource[] = "phec_modbus_rtu";
const char kSimulatedMeasurementSource[] = "phec_simulated";

const char *circulationReasonName(uint8_t r) {
  switch (r) {
  case kCircOnSchedule: return "schedule_on";
  case kCircOnLease: return "batch_mixing_lease";
  case kCircOnAlwaysOn: return "mode_always_on";
  case kCircOffAlwaysOff: return "mode_always_off";
  case kCircOffTimeInvalid: return "schedule_time_invalid";
  case kCircOffInhibited: return "inhibited";
  case kCircManual: return "manual_mode";
  case kCircOffSuspended: return "schedules_suspended";
  case kCircOffMaintenance: return "maintenance";
  default: return "schedule_off";
  }
}

const char *sampleErrorName(uint8_t e) {
  switch (e) {
  case kSErrPhUnavailable: return "ph_unavailable";
  case kSErrEcUnavailable: return "ec_unavailable";
  case kSErrPhStale: return "ph_stale";
  case kSErrEcStale: return "ec_stale";
  case kSErrAcquisitionOverrun: return "acquisition_overrun";
  case kSErrLinkNotOnline: return "sensor_link_not_online";
  case kSErrTemperatureInvalid: return "temperature_invalid";
  default: return "none";
  }
}

void recordTimeClear(RecordTime *t) {
  t->mono_us = 0;
  t->utc_ms = kNullI64;
  t->quality = kTimeUnsynced;
  t->sync_age_ms = kUnsetU32;
  t->uncertainty_ms = kUnsetU32;
}

void sampleClear(SampleV1 *s) {
  memset(s, 0, sizeof(*s));
  recordTimeClear(&s->time);
  SampleChannelV1 *chs[5] = {&s->ph, &s->ec, &s->temp, &s->tds, &s->sal};
  for (int i = 0; i < 5; ++i) {
    SampleChannelV1 *c = chs[i];
    c->quality = kQualNotAcquired;
    c->has_raw = 0;
    c->raw = 0;
    c->value = kUnsetI32;
    c->decoded = kUnsetI32;
    c->control = kUnsetI32;
    c->age_ms = kUnsetU32;
  }
  s->link_state = kLinkNotConfigured;
  s->measurement_state = kMeasUnconfigured;
  s->ph_gate = kGateWiringUnconfirmed;
  s->ec_gate = kGateWiringUnconfirmed;
  s->mix_remaining_s = kUnsetU32;
  s->cooldown_remaining_s = kUnsetU32;
  s->next_decision_s = kUnsetU32;
  s->volume_age_s = kUnsetU32;
}

void sampleFromMeasurement(const PhecMeasurement &m, int32_t ph_control, int32_t ec_control_uscm,
                           uint32_t age_ms, SampleV1 *s) {
  SampleChannelV1 *chs[5] = {&s->ph, &s->ec, &s->temp, &s->tds, &s->sal};
  for (int i = 0; i < 5; ++i) {
    SampleChannelV1 *c = chs[i];
    c->quality = m.quality[i];
    c->has_raw = 1;
    c->raw = m.raw[i];
    c->value = m.value[i];
    c->decoded = m.decoded[i];
    c->control = kUnsetI32;
    c->age_ms = age_ms;
  }
  s->ph.control = ph_control;
  s->ec.control = ec_control_uscm;
}

void sampleExtrasClear(SampleLiveExtras *x) {
  memset(x, 0, sizeof(*x));
  x->inventory = NULL;
  inventoryLiveClear(&x->inventory_live);
}

void contextFromConfig(const ConfigBundle &cfg, const char *batch_id, const char *time_source,
                       int32_t ec_target_uscm, uint16_t sensor_calibration_rev, SampleContextV1 *c) {
  memset(c, 0, sizeof(*c));
  c->config_revision = cfg.config_revision;
  c->rev_profile = cfg.profile.revision;
  c->rev_recipe = cfg.recipes.revision;
  c->rev_installation = cfg.install.revision;
  c->rev_calibration = cfg.calib.revision;
  c->rev_timing = cfg.timing.revision;
  c->rev_schedule = cfg.schedule.revision;
  c->rev_control = cfg.control.revision;
  c->rev_sensor = cfg.sensor.revision;
  c->sensor_calibration_rev = sensor_calibration_rev;
  copyString(c->batch_id, sizeof(c->batch_id), batch_id != NULL ? batch_id : "");
  c->ph_target = cfg.profile.ph.target;
  c->ph_band_low = cfg.profile.ph.band_low;
  c->ph_band_high = cfg.profile.ph.band_high;
  const Band ec_band = ecBandForTarget(cfg.profile.ec_tol, ec_target_uscm);
  c->ec_target = ec_band.target;
  c->ec_band_low = ec_band.band_low;
  c->ec_band_high = ec_band.band_high;
  c->ec_enabled = cfg.control.ec_enabled;
  c->electrode = cfg.sensor.electrode;
  c->acquisition_period_ms = cfg.sensor.poll_period_ms;
  c->archive_period_ms = cfg.timing.archive_period_ms;
  c->max_sensor_age_ms = cfg.sensor.freshness_ms;
  for (int i = 0; i < 4; ++i) c->pump_roles[i] = cfg.install.pumps[i].role;
  copyString(c->time_source, sizeof(c->time_source), time_source != NULL ? time_source : "");
}

// ===========================================================================
//  JSON: envelope and time
// ===========================================================================
void writeEventEnvelope(JsonWriter &w, const char *kind, const RecordOrigin &origin, uint64_t seq,
                        uint32_t config_revision) {
  char boot_hex[2 * kBootIdBytes + 1];
  hexEncode(origin.boot_id, kBootIdBytes, boot_hex);
  w.kvI64("schema_version", kSchemaVersion);
  w.kvStr("kind", kind);
  w.kvStr("payload_schema", kPayloadSchema);
  w.kvStr("node_id", origin.node_id);
  w.kvStr("boot_id", boot_hex);
  w.kvU64Str("record_seq", seq);
  w.kvStr("firmware_version", origin.firmware_version);
  w.kvStr("build_id", origin.build_id);
  w.kvBool("simulated", origin.simulated != 0);
  w.kvU64("config_revision", config_revision);
}

void writeEventTime(JsonWriter &w, const RecordTime &t, const char *source) {
  w.key("time");
  w.beginObject();
  w.kvU64Str("mono_us", t.mono_us);
  const bool valid = t.quality != kTimeUnsynced && t.utc_ms != kNullI64;
  w.kvI64OrNull("utc_ms", valid ? t.utc_ms : kNullI64);
  w.kvBool("time_valid", valid);
  w.kvStr("quality", timeQualityName(t.quality));
  w.kvStrOrNull("source", valid ? source : NULL);
  w.kvU32OrNull("sync_age_ms", valid ? t.sync_age_ms : kUnsetU32);
  w.kvU32OrNull("uncertainty_ms", valid ? t.uncertainty_ms : kUnsetU32);
  w.endObject();
}

// ===========================================================================
//  JSON: sample
// ===========================================================================
size_t sampleToJson(const SampleV1 &s, const SampleContextV1 *ctx, const RecordOrigin &origin,
                    const SampleLiveExtras *extras, char *out, size_t cap) {
  JsonWriter w(out, cap < (size_t)kMaxRecordJson + 1 ? cap : (size_t)kMaxRecordJson + 1);
  w.beginObject();
  char boot_hex[2 * kBootIdBytes + 1];
  hexEncode(origin.boot_id, kBootIdBytes, boot_hex);
  w.kvI64("schema_version", kSchemaVersion);
  w.kvStr("kind", "sample");
  w.kvStr("payload_schema", kPayloadSchema);
  w.kvStr("node_id", origin.node_id);
  w.kvStr("boot_id", boot_hex);
  w.kvU64Str("record_seq", s.record_seq);
  w.kvStr("firmware_version", origin.firmware_version);
  w.kvStr("build_id", origin.build_id);
  w.kvBool("simulated", origin.simulated != 0);
  w.key("config_revision");
  if (ctx != NULL) {
    w.valueU64(ctx->config_revision);
  } else {
    w.valueNull();
  }
  w.key("revisions");
  if (ctx != NULL) {
    w.beginObject();
    w.kvI64("profile", ctx->rev_profile);
    w.kvI64("recipe", ctx->rev_recipe);
    w.kvI64("installation", ctx->rev_installation);
    w.kvI64("calibration", ctx->rev_calibration);
    w.kvI64("timing", ctx->rev_timing);
    w.kvI64("schedule", ctx->rev_schedule);
    w.kvI64("control", ctx->rev_control);
    w.kvI64("sensor", ctx->rev_sensor);
    w.kvI64("sensor_calibration", ctx->sensor_calibration_rev);
    w.endObject();
  } else {
    w.valueNull();
  }
  w.kvStr("sensor", "hydroponics-system");
  w.kvStr("sensor_instance", "reservoir-0");
  w.kvStrOrNull("batch_id", ctx != NULL ? ctx->batch_id : NULL);

  // time: the controller's receipt of the PHEC frame
  w.key("time");
  w.beginObject();
  const uint64_t start = s.time.mono_us;
  const uint64_t end = start + s.duration_us;
  w.kvU64Str("mono_start_us", start);
  w.kvU64Str("mono_end_us", end);
  w.kvU64Str("mono_mid_us", start + s.duration_us / 2u);
  const bool tvalid = s.time.quality != kTimeUnsynced && s.time.utc_ms != kNullI64;
  w.kvI64OrNull("utc_ms", tvalid ? s.time.utc_ms : kNullI64);
  w.kvBool("time_valid", tvalid);
  w.kvStr("quality", timeQualityName(s.time.quality));
  w.kvStrOrNull("source", (tvalid && ctx != NULL) ? ctx->time_source : NULL);
  w.kvU32OrNull("sync_age_ms", tvalid ? s.time.sync_age_ms : kUnsetU32);
  w.kvU32OrNull("uncertainty_ms", tvalid ? s.time.uncertainty_ms : kUnsetU32);
  w.endObject();

  w.key("acquisition");
  w.beginObject();
  w.kvStr("source", ctx != NULL && ctx->simulated_source ? kSimulatedMeasurementSource : kMeasurementSource);
  w.kvU32OrNull("period_ms", ctx != NULL ? ctx->acquisition_period_ms : kUnsetU32);
  w.kvU32OrNull("publication_period_ms", ctx != NULL ? ctx->archive_period_ms : kUnsetU32);
  w.kvU32OrNull("max_input_age_ms", ctx != NULL ? ctx->max_sensor_age_ms : kUnsetU32);
  w.kvStr("method", "modbus_rtu_fc03_five_registers");
  // Deduplication key with node_id and boot_id: a frame is one sample, however
  // many times a publication period re-offers it.
  w.kvU64StrOrNull("sample_sequence", s.sample_seq, s.sample_seq != 0);
  w.kvStr("link_state", linkStateName(s.link_state));
  w.kvStr("measurement_state", measureStateName(s.measurement_state));
  w.kvStrOrNull("electrode_profile", ctx != NULL ? electrodeProfileName(ctx->electrode) : NULL);
  w.key("raw_registers");
  if (s.ph.has_raw) {
    w.beginArray();
    const SampleChannelV1 *chs[5] = {&s.ph, &s.ec, &s.temp, &s.tds, &s.sal};
    for (int i = 0; i < 5; ++i) w.valueU64(chs[i]->raw);
    w.endArray();
  } else {
    w.valueNull();
  }
  w.endObject();

  w.key("measurements");
  w.beginObject();
  const SampleChannelV1 *chs[5] = {&s.ph, &s.ec, &s.temp, &s.tds, &s.sal};
  for (uint8_t i = 0; i < 5; ++i) {
    w.key(kChannelWire[i].key);
    writeChannel(w, *chs[i], i, s, ctx);
  }
  w.endObject();

  w.key("control");
  w.beginObject();
  w.kvStr("mode", controlModeName(s.mode));
  w.kvStr("phase", phaseName(s.phase));
  w.kvStr("action_state", actionStateName(s.action_state));
  w.key("hold_reason");
  if (s.hold_reason != kHoldNone) {
    w.valueStr(holdReasonName(s.hold_reason));
  } else {
    w.valueNull();
  }
  writeBits(w, "inhibitions", s.inhibitions, inhibitName);
  writeBits(w, "alarms", s.alarms, alarmName);
  w.kvU32OrNull("mix_remaining_s", s.mix_remaining_s);
  w.kvU32OrNull("cooldown_remaining_s", s.cooldown_remaining_s);
  w.kvU32OrNull("next_decision_s", s.next_decision_s);
  writeActionIdOrNull(w, "active_action_id", s.active_action_id);
  w.key("targets");
  if (ctx != NULL) {
    w.beginObject();
    w.kvFixed("ph_target", ctx->ph_target, 3);
    w.kvFixed("ph_band_low", ctx->ph_band_low, 3);
    w.kvFixed("ph_band_high", ctx->ph_band_high, 3);
    w.kvFixedI32OrNull("ec_target_ms_cm", ctx->ec_enabled ? ctx->ec_target : kUnsetI32, 3);
    w.kvFixedI32OrNull("ec_band_low_ms_cm", ctx->ec_enabled ? ctx->ec_band_low : kUnsetI32, 3);
    w.kvFixedI32OrNull("ec_band_high_ms_cm", ctx->ec_enabled ? ctx->ec_band_high : kUnsetI32, 3);
    w.endObject();
  } else {
    w.valueNull();
  }
  w.key("output_owner");
  if (extras != NULL) {
    w.valueStr(outputOwnerName(extras->output_owner));
  } else {
    w.valueNull();
  }
  w.key("output_generation");
  if (extras != NULL) {
    w.valueU64(extras->output_generation);
  } else {
    w.valueNull();
  }
  w.key("schedules_suspended");
  if (extras != NULL) {
    w.valueBool(extras->schedules_suspended != 0);
  } else {
    w.valueNull();
  }
  w.key("ec_loop_enabled");
  if (extras != NULL) {
    w.valueBool(extras->ec_loop_enabled != 0);
  } else {
    w.valueNull();
  }
  w.key("ph_loop_enabled");
  if (extras != NULL) {
    w.valueBool(extras->ph_loop_enabled != 0);
  } else {
    w.valueNull();
  }
  w.endObject();

  w.key("water");
  if (s.volume_ml != 0) {
    w.beginObject();
    w.kvFixed("volume_l", s.volume_ml, 3);
    w.kvStr("basis", volumeBasisName(s.volume_basis));
    w.kvU32OrNull("confirmation_age_s", s.volume_age_s);
    w.kvBool("confirmation_expired", s.volume_expired != 0);
    w.kvBool("estimated", true);
    w.endObject();
  } else {
    w.valueNull();
  }

  w.key("additions_estimated");
  if (s.volume_ml != 0) {
    w.beginObject();
    for (int i = 0; i < 4; ++i) {
      w.key(kPumpInstances[i]);
      w.beginObject();
      w.kvStrOrNull("role", ctx != NULL ? pumpRoleName(ctx->pump_roles[i]) : NULL);
      w.kvFixed("estimated_ml", s.pump_est_ul[i], 3);
      w.kvFixed("uncertain_reserved_ml", s.pump_uncertain_ul[i], 3);
      w.endObject();
    }
    w.endObject();
  } else {
    w.valueNull();
  }

  w.key("actuators");
  w.beginObject();
  for (int i = 0; i < 4; ++i) {
    writeOutput(w, kPumpInstances[i], (s.outputs_commanded >> i) & 1u, NULL);
  }
  writeOutput(w, "circulation-0", (s.outputs_commanded & kOutBitCirculation) != 0,
              circulationReasonName(s.circulation_reason));
  writeOutput(w, "light-1", (s.outputs_commanded & kOutBitLight1) != 0, NULL);
  writeOutput(w, "light-2", (s.outputs_commanded & kOutBitLight2) != 0, NULL);
  w.key("spare-mosfet-0");
  w.beginObject();
  w.kvBool("commanded_on", (s.outputs_commanded & kOutBitSpare) != 0);
  w.kvBool("connected", false);
  w.kvNull("feedback");
  w.endObject();
  w.endObject();

  w.key("inventory");
  if (extras != NULL && extras->inventory != NULL) {
    writeInventoryJson(w, *extras->inventory, extras->inventory_live);
  } else {
    w.valueNull();
  }

  w.key("quality");
  w.beginObject();
  w.kvBool("sample_valid", s.sample_valid != 0);
  w.kvStr("validity_basis", "required_inputs_for_selected_loops");
  w.key("errors");
  w.beginArray();
  for (uint8_t i = 0; i < s.error_count && i < 4; ++i) w.valueStr(sampleErrorName(s.errors[i]));
  w.endArray();
  w.endObject();

  w.endObject();
  if (!w.ok() || w.length() > (size_t)kMaxRecordJson) return 0;
  return w.length();
}

// ===========================================================================
//  JSON: engine events
// ===========================================================================
size_t engineEventToJson(const EngineEvent &e, uint64_t seq, const RecordTime &t,
                         const RecordOrigin &origin, uint32_t config_revision,
                         const char *time_source, char *out, size_t cap) {
  const char *kind = eventTypeName(e.type);
  JsonWriter w(out, cap);
  w.beginObject();
  writeEventEnvelope(w, kind, origin, seq, config_revision);
  w.kvStrOrNull("batch_id", e.batch_id);
  writeEventTime(w, t, time_source);
  w.key("control");
  w.beginObject();
  w.kvStr("mode", controlModeName(e.mode));
  w.kvStr("phase", phaseName(e.phase));
  w.kvStr("prior_phase", phaseName(e.prior_phase));
  w.key("hold_reason");
  if (e.hold_reason != kHoldNone) {
    w.valueStr(holdReasonName(e.hold_reason));
  } else {
    w.valueNull();
  }
  w.endObject();

  w.key(kind);
  w.beginObject();
  switch (e.type) {
  case kEvActionIntent:
  case kEvActionStarted:
  case kEvActionEnded:
  case kEvActionRefused:
  case kEvActionReconciled: {
    w.key("action_id");
    w.valueU64Str(e.action_id);
    writeActionIdOrNull(w, "op_id", e.op_id);
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("actuator_instance", e.pump < 4 ? kPumpInstances[e.pump] : NULL);
    w.kvStr("role_at_action", pumpRoleName(e.role));
    w.kvStr("action_kind", actionKindName(e.kind));
    w.kvStr("outcome", actionOutcomeName(e.outcome));
    w.key("startup_stage");
    if (e.stage != 0xFF) {
      w.valueU64(e.stage);
    } else {
      w.valueNull();
    }
    w.kvFixedU32OrNull("requested_ml", e.requested_ul, 3);
    w.kvU32OrNull("commanded_runtime_ms", e.type == kEvActionReconciled ? kUnsetU32 : (e.commanded_ms ? e.commanded_ms : kUnsetU32));
    w.kvU32OrNull("elapsed_on_ms", e.type == kEvActionEnded ? e.elapsed_ms : kUnsetU32);
    w.kvFixedU32OrNull("estimated_delivered_ml", e.estimated_ul, 3);
    w.kvFixedU32OrNull("budget_reserved_ml", (e.type == kEvActionIntent || e.type == kEvActionEnded) ? e.reserved_ul : kUnsetU32, 3);
    w.key("into_reservoir");
    if (e.type == kEvActionIntent || e.type == kEvActionEnded) {
      w.valueBool(e.u1 != 0);
    } else {
      w.valueNull();
    }
    w.kvFixedU32OrNull("delivery_rate_ml_per_s", (e.type == kEvActionIntent || e.type == kEvActionEnded) ? e.u2 : kUnsetU32, 3);
    w.kvNull("measured_feedback");
    w.kvStr("delivery_basis", "software_timer_estimate_not_measured_flow");
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvHoldEntered:
  case kEvHoldCleared:
  case kEvPaused:
  case kEvResumed:
  case kEvOperatorStop:
  case kEvRecoveryHold: {
    w.kvStr("hold_reason_name", holdReasonName(e.hold_reason));
    w.kvStrOrNull("reason", e.code);
    w.kvStrOrNull("request_id", e.request_id);
    if (e.type == kEvRecoveryHold) {
      w.kvU64("uncertain_actions", e.u1);
      w.kvFixed("uncertain_reserved_ml", e.u2, 3);
      writeActionIdOrNull(w, "last_uncertain_action_id", e.action_id);
      w.kvStr("policy", "no_replay_explicit_review_required");
    }
    if (e.type == kEvOperatorStop) {
      w.kvStr("scope", e.u1 != 0 ? "all_outputs" : "dosing_pumps");
      writeActionIdOrNull(w, "action_id", e.action_id);
    }
    break;
  }
  case kEvAlarmRaised:
  case kEvAlarmCleared:
  case kEvAlarmAcknowledged: {
    if (e.type == kEvAlarmAcknowledged) {
      writeBits(w, "alarms", e.bits, alarmName);
      w.kvStrOrNull("request_id", e.request_id);
    } else {
      w.kvStr("alarm", alarmName(e.bits));
      w.key("sensor_instance");
      if (e.channel == 0) {
        w.valueStr("phec-0/ph");
      } else if (e.channel == 1) {
        w.valueStr("phec-0/ec");
      } else {
        w.valueNull();
      }
      w.kvFixedI32OrNull("value", e.v1, 3);
    }
    break;
  }
  case kEvBatchCreated: {
    w.kvStrOrNull("request_id", e.request_id);
    w.kvFixed("volume_l", e.u1, 3);
    w.kvStr("volume_basis", volumeBasisName((uint8_t)e.u2));
    w.kvI64("config_revision_at_creation", e.v1);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvBatchEnded: {
    w.kvFixed("volume_l", e.u1, 3);
    w.kvU64("ph_pulses", e.u2);
    w.kvI64("ec_increments", e.v1);
    w.kvI64("scheduled_feeds", e.v2);
    w.kvFixed("uncertain_reserved_ml_total", e.reserved_ul, 3);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvBaselineComplete: {
    w.kvFixedI32OrNull("ph", e.v1, 3);
    w.kvFixedI32OrNull("ec_ms_cm", e.v2, 3);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvStartupComplete: {
    w.kvU64("stages", e.u1);
    w.kvFixed("startup_a_planned_ml", e.requested_ul == kUnsetU32 ? 0 : e.requested_ul, 3);
    w.kvFixed("startup_b_planned_ml", e.reserved_ul, 3);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvModeChanged: {
    w.kvStr("from", controlModeName((uint8_t)e.u1));
    w.kvStr("to", controlModeName((uint8_t)e.u2));
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvBudgetHold: {
    w.kvStr("check", e.code);
    break;
  }
  case kEvSensorFault:
  case kEvSensorRecovered: {
    // Two producers: a channel that stays unusable (channel 0/1, monitoring)
    // and the fault stop of a running session or reservoir dose (no channel:
    // every dosing output was commanded OFF and a latch was set).
    const bool stop = e.type == kEvSensorFault && e.channel == 0xFF;
    w.kvStrOrNull("sensor_instance", stop ? NULL : (e.channel == 1 ? "phec-0/ec" : "phec-0/ph"));
    w.kvStrOrNull("reason", e.code);
    w.kvBool("dosing_stopped", stop);
    if (stop) {
      w.kvStr("link_state", linkStateName((uint8_t)e.u1));
      w.kvStr("ph_gate", sensorGateName((uint8_t)e.v1));
      w.kvStr("ec_gate", sensorGateName((uint8_t)e.v2));
      writeActionIdOrNull(w, "interrupted_action_id", e.action_id);
    } else {
      w.kvU32OrNull(e.type == kEvSensorFault ? "unusable_for_ms" : "outage_ms", e.u1);
    }
    break;
  }
  case kEvSensorMaintenance: {
    w.kvStr("maintenance", maintenanceKindName((uint8_t)e.u1));
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvSensorFaultAcknowledged: {
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("acknowledged_fault", e.code);
    w.kvStr("effect", "latch_cleared_nothing_started");
    break;
  }
  case kEvResponseCheck: {
    w.kvStr("sensor_instance", e.channel == 1 ? "phec-0/ec" : "phec-0/ph");
    w.kvStr("direction", e.u1 == 1 ? "ph_up" : (e.u1 == 2 ? "ph_down" : "ec_increase"));
    w.kvFixedI32OrNull("before_stable_mean", e.v1, 3);
    w.kvFixedI32OrNull("after_stable_mean", e.v2, 3);
    w.kvFixedI32OrNull("minimum_response", e.v3, 3);
    w.kvStr("result", e.code);
    w.kvU64("consecutive_insufficient", e.u2);
    break;
  }
  case kEvWaterTopUp:
  case kEvVolumeConfirmed:
  case kEvSolutionReplaced: {
    w.kvStrOrNull("request_id", e.request_id);
    w.kvFixed("old_volume_l", e.u1, 3);
    w.kvFixed("new_volume_l", e.u2, 3);
    w.kvFixedI32OrNull("added_l", e.v1, 3);
    w.kvStr("basis", volumeBasisName((uint8_t)(e.v2 == kUnsetI32 ? 0 : e.v2)));
    w.kvStr("volume_measurement", "operator_entered_estimate_no_level_sensor");
    break;
  }
  case kEvScheduleSkipped: {
    w.kvStr("reason", e.code);
    w.key("occurrence_local_minute_index");
    if (e.u1 != 0) {
      w.valueU64(e.u1);
    } else {
      w.valueNull();
    }
    w.kvStr("policy", "missed_feedings_never_caught_up");
    break;
  }
  case kEvManualModeEntered: {
    w.kvStr("previous_mode", controlModeName((uint8_t)e.u1));
    w.kvBool("batch_paused", e.u2 != 0);
    writeActionIdOrNull(w, "interrupted_action_id", e.action_id);
    w.kvStr("outputs", "all_commanded_off_before_manual_ownership");
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvManualModeExited: {
    w.kvStr("next_mode", controlModeName((uint8_t)e.u1));
    w.kvBool("batch_review_required", e.u2 != 0);
    w.kvBool("schedules_suspended", true);
    w.kvStr("outputs", "all_commanded_off");
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvManualOutput: {
    w.kvStr("actuator_instance", outputInstanceName((uint8_t)e.u1));
    w.kvBool("commanded_on", e.u2 != 0);
    w.kvU64("output_generation", (uint32_t)e.v1);
    w.kvU32OrNull("latched_on_ms", e.elapsed_ms);
    w.kvNull("measured_feedback");
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvAllOutputsOff: {
    w.kvStr("scope", "all_eight_outputs");
    w.kvU64("output_generation", (uint32_t)e.v1);
    w.kvBool("schedules_suspended", true);
    writeActionIdOrNull(w, "interrupted_action_id", e.action_id);
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvSchedulesSuspended:
  case kEvSchedulesResumed: {
    w.kvStr("outputs", "circulation-0, light-1, light-2");
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvInventoryChanged:
  case kEvInventoryUncertain: {
    w.kvStr("bottle", bottleId((uint8_t)e.u1));
    if (e.type == kEvInventoryChanged) w.kvStr("action", inventoryActionName((uint8_t)e.u2));
    w.kvStrOrNull("pump", e.pump < 4 ? kPumpInstances[e.pump] : NULL);
    w.kvFixedU32OrNull("remaining_ml", e.estimated_ul, 3);
    if (e.type == kEvInventoryChanged) {
      w.kvFixedU32OrNull("capacity_ml", e.reserved_ul, 3);
      w.kvFixedU32OrNull("added_ml", e.requested_ul, 3);
      w.kvU64("bottle_revision", (uint32_t)e.v1);
    }
    writeUncertainty(w, e.bits);
    w.kvStr("estimate_basis", "commanded_on_time_x_calibrated_rate_not_measured_flow");
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  case kEvBottleLevel: {
    // One event per real transition, with the identity a logger can key on.
    w.kvStr("bottle", bottleId((uint8_t)e.u1));
    w.kvStrOrNull("pump", e.pump < 4 ? kPumpInstances[e.pump] : NULL);
    w.kvFixedU32OrNull("remaining_ml", e.estimated_ul, 3);
    w.kvFixedU32OrNull("low_ml", e.reserved_ul, 3);
    w.kvStr("previous_state", bottleLevelName((uint8_t)e.v1));
    w.kvStr("state", bottleLevelName((uint8_t)e.v2));
    w.kvStrOrNull("request_id", e.request_id);
    w.kvStrOrNull("reason", e.code);
    break;
  }
  default: {
    w.kvStrOrNull("reason", e.code);
    break;
  }
  }
  w.endObject();
  w.endObject();
  if (!w.ok() || w.length() > (size_t)kMaxEventJson) return 0;
  return w.length();
}

// ===========================================================================
//  JSON: system events
// ===========================================================================
namespace {

bool finish(JsonWriter &w) { return w.ok() && w.length() <= (size_t)kMaxEventJson; }

}  // namespace

size_t configChangedToJson(uint8_t object, uint16_t object_revision, uint16_t previous_revision,
                           const char *request_id, const char *source, const char *effective_json,
                           size_t effective_len, uint64_t seq, const RecordTime &t,
                           const RecordOrigin &origin, uint32_t config_revision, char *out, size_t cap) {
  JsonWriter w(out, cap);
  w.beginObject();
  writeEventEnvelope(w, "config_changed", origin, seq, config_revision);
  writeEventTime(w, t, NULL);
  w.key("config_changed");
  w.beginObject();
  w.kvStr("object", configObjectName(object));
  w.kvU64("object_revision", object_revision);
  w.kvU64("previous_object_revision", previous_revision);
  w.kvStrOrNull("request_id", request_id);
  w.kvStrOrNull("source", source);
  w.key("effective");
  if (effective_json != NULL && effective_len > 0) {
    w.valueRaw(effective_json, effective_len);
  } else {
    w.valueNull();
  }
  w.kvStr("redaction", "secrets_never_included");
  w.endObject();
  w.endObject();
  return finish(w) ? w.length() : 0;
}

size_t otaEventToJson(const OtaInfo &o, uint64_t seq, const RecordTime &t, const RecordOrigin &origin,
                      uint32_t config_revision, char *out, size_t cap) {
  JsonWriter w(out, cap);
  const char *kind = o.failed ? "ota_failed" : "ota_started";
  w.beginObject();
  writeEventEnvelope(w, kind, origin, seq, config_revision);
  writeEventTime(w, t, NULL);
  w.key(kind);
  w.beginObject();
  if (o.failed) {
    w.kvI64("error_code", o.error_code);
    w.kvU64("stage", o.stage);
    w.kvU64("bytes_written", o.bytes_written);
  } else {
    w.kvBool("outputs_off_before_write", o.dosing_stopped != 0);
    writeActionIdOrNull(w, "interrupted_action_id", o.interrupted_action_id);
  }
  w.kvStrOrNull("detail", o.detail);
  w.endObject();
  w.endObject();
  return finish(w) ? w.length() : 0;
}

size_t storageFaultToJson(const char *store, const char *operation, int32_t error_code,
                          const char *detail, uint64_t seq, const RecordTime &t,
                          const RecordOrigin &origin, uint32_t config_revision, char *out, size_t cap) {
  JsonWriter w(out, cap);
  w.beginObject();
  writeEventEnvelope(w, "storage_fault", origin, seq, config_revision);
  writeEventTime(w, t, NULL);
  w.key("storage_fault");
  w.beginObject();
  w.kvStrOrNull("store", store);
  w.kvStrOrNull("operation", operation);
  w.kvI64("error_code", error_code);
  w.kvStrOrNull("detail", detail);
  w.endObject();
  w.endObject();
  return finish(w) ? w.length() : 0;
}

}  // namespace hc
