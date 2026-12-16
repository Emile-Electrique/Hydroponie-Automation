#include "hc_config.h"

#include <cstdio>
#include <cstring>

#include "hc_inventory.h"
#include "hc_json_writer.h"
#include "hc_outputs.h"
#include "hc_phec.h"

namespace hc {
namespace {

bool fail(ValidationError *e, const char *field, const char *msg) {
  if (e != NULL) {
    copyString(e->field, sizeof(e->field), field);
    copyString(e->message, sizeof(e->message), msg);
  }
  return false;
}

bool failRange(ValidationError *e, const char *field, long lo, long hi) {
  char msg[112];
  snprintf(msg, sizeof(msg), "must be between %ld and %ld", lo, hi);
  return fail(e, field, msg);
}

bool inRange(uint32_t v, uint32_t lo, uint32_t hi) { return v >= lo && v <= hi; }
bool optRange(uint32_t v, uint32_t lo, uint32_t hi) {
  return v == kUnsetU32 || (v >= lo && v <= hi);
}
bool optRangeI(int32_t v, int32_t lo, int32_t hi) {
  return v == kUnsetI32 || (v >= lo && v <= hi);
}

bool validBand(const Band &b, int32_t lo, int32_t hi, const char *prefix, ValidationError *e) {
  const int32_t v[7] = {b.hard_low, b.warn_low, b.band_low, b.target,
                        b.band_high, b.warn_high, b.hard_high};
  for (int i = 0; i < 7; ++i) {
    if (v[i] == kUnsetI32 || v[i] < lo || v[i] > hi) {
      return fail(e, prefix, "every threshold must be set and inside the plausible range");
    }
  }
  if (!(b.hard_low < b.warn_low && b.warn_low < b.band_low && b.band_low <= b.target &&
        b.target <= b.band_high && b.band_high < b.warn_high && b.warn_high < b.hard_high)) {
    return fail(e, prefix,
                "thresholds must be nested: hard_low < warn_low < band_low <= target <= "
                "band_high < warn_high < hard_high");
  }
  return true;
}

bool validTimeOfDay(uint16_t m) { return m < 1440; }

void setPumpDefaults(PumpConfig *p) {
  p->role = kRoleUnassigned;
  p->cal_volume_ul = kUnsetU32;
  p->cal_duration_ms = kUnsetU32;
  p->cal_legacy = 0;
  p->rate_ul_per_s = kUnsetU32;
  p->min_pulse_ms = kUnsetU32;
  p->max_pulse_ms = kUnsetU32;
  p->min_action_ul = kUnsetU32;
  p->max_action_ul = kUnsetU32;
  p->max_hour_ul = kUnsetU32;
  p->max_24h_ul = kUnsetU32;
  p->max_batch_ul = kUnsetU32;
  p->post_dose_wait_ms = kUnsetU32;
  p->cal_method = kPumpCalUnknown;
  p->cal_utc_ms = kNullI64;
}

uint32_t gcd32(uint32_t a, uint32_t b) {
  while (b != 0) {
    const uint32_t t = a % b;
    a = b;
    b = t;
  }
  return a;
}

void writeBand(JsonWriter &w, const char *k, const Band &b, uint8_t dec) {
  w.key(k);
  w.beginObject();
  w.kvFixedI32OrNull("hard_low", b.hard_low, dec);
  w.kvFixedI32OrNull("warn_low", b.warn_low, dec);
  w.kvFixedI32OrNull("band_low", b.band_low, dec);
  w.kvFixedI32OrNull("target", b.target, dec);
  w.kvFixedI32OrNull("band_high", b.band_high, dec);
  w.kvFixedI32OrNull("warn_high", b.warn_high, dec);
  w.kvFixedI32OrNull("hard_high", b.hard_high, dec);
  w.endObject();
}

void writeFloatOrNull(JsonWriter &w, const char *k, float v, bool present, int sig) {
  w.key(k);
  if (!present || v != v) {
    w.valueNull();
    return;
  }
  char tmp[32];
  int n = snprintf(tmp, sizeof(tmp), "%.*g", sig, (double)v);
  if (n <= 0 || n >= (int)sizeof(tmp)) {
    w.valueNull();
    return;
  }
  // "%g" may produce "inf"/"nan" only for non-finite input, excluded above.
  w.valueRaw(tmp, (size_t)n);
}

void encodeBand(ByteWriter &w, const Band &b) {
  w.i32(b.hard_low);
  w.i32(b.warn_low);
  w.i32(b.band_low);
  w.i32(b.target);
  w.i32(b.band_high);
  w.i32(b.warn_high);
  w.i32(b.hard_high);
}

void decodeBand(ByteReader &r, Band *b) {
  b->hard_low = r.i32();
  b->warn_low = r.i32();
  b->band_low = r.i32();
  b->target = r.i32();
  b->band_high = r.i32();
  b->warn_high = r.i32();
  b->hard_high = r.i32();
}

void decodeSchedule(ByteReader &r, OutputSchedule *s) {
  s->mode = r.u8();
  s->on_min = r.u16();
  s->off_min = r.u16();
}

void encodeRecipe(ByteWriter &w, const RecipeConfig &r) {
  w.u32(r.id);
  w.str(r.name, sizeof(r.name));
  w.u8(r.phase_count);
  w.u16(r.ratio_a);
  w.u16(r.ratio_b);
  for (int i = 0; i < kEcPhaseMax; ++i) {
    w.u16(r.phases[i].days);
    w.i32(r.phases[i].target_uscm);
    w.u16(r.phases[i].ratio_a);
    w.u16(r.phases[i].ratio_b);
  }
  w.u8(r.b_first);
}

void decodeRecipe(ByteReader &r, RecipeConfig *out) {
  out->id = r.u32();
  r.str(out->name, sizeof(out->name));
  out->phase_count = r.u8();
  out->ratio_a = r.u16();
  out->ratio_b = r.u16();
  for (int i = 0; i < kEcPhaseMax; ++i) {
    out->phases[i].days = r.u16();
    out->phases[i].target_uscm = r.i32();
    out->phases[i].ratio_a = r.u16();
    out->phases[i].ratio_b = r.u16();
  }
  out->b_first = r.u8();
}

void encodeLight(ByteWriter &w, const LightConfig &l) {
  w.u16(l.on_min);
  w.u16(l.off_min);
  w.u8(l.override_mode);
}

// Format 3 stored an expiry slot for the override. Overrides no longer expire,
// so the field is read and discarded: a light that was forced stays forced.
void decodeLight(ByteReader &r, LightConfig *l, bool with_expiry) {
  l->on_min = r.u16();
  l->off_min = r.u16();
  l->override_mode = r.u8();
  if (with_expiry) r.u32();
}

// A legacy always-ON output has no schedule equivalent: it becomes "no
// schedule" plus a standing override, which is exactly what it was doing.
void migrateLight(const OutputSchedule &legacy, LightConfig *l) {
  l->override_mode = kLightOverrideNone;
  if (legacy.mode == kOutModeAlwaysOn) {
    l->on_min = kUnsetU16;
    l->off_min = kUnsetU16;
    l->override_mode = kLightOverrideOn;
  } else if (legacy.mode == kOutModeAlwaysOff || legacy.on_min == legacy.off_min) {
    l->on_min = kUnsetU16;
    l->off_min = kUnsetU16;
  } else {
    l->on_min = legacy.on_min;
    l->off_min = legacy.off_min;
  }
}

}  // namespace

// ===========================================================================
//  Names
// ===========================================================================
const char *pumpCalMethodName(uint8_t m) {
  switch (m) {
  case kPumpCalMeasuredRun: return "measured_run";
  case kPumpCalOperatorEntered: return "operator_entered";
  default: return "unknown";
  }
}

const char *configObjectName(uint8_t o) {
  switch (o) {
  case kObjProfile: return "profile";
  case kObjRecipe: return "recipe";
  case kObjInstallation: return "installation";
  case kObjCalibration: return "calibration";
  case kObjTiming: return "timing";
  case kObjSchedule: return "schedule";
  case kObjControl: return "control";
  case kObjNetwork: return "network";
  case kObjSensor: return "sensor";
  case kObjTanks: return "tanks";
  default: return "unknown";
  }
}

bool configObjectFromName(const char *name, uint8_t *out) {
  for (uint8_t o = kObjProfile; o <= kObjLast; ++o) {
    if (strcmp(name, configObjectName(o)) == 0) {
      *out = o;
      return true;
    }
  }
  return false;
}

const char *commissionMissingName(uint32_t bit) {
  switch (bit) {
  case kMissPhCalibration: return "ph_calibration";
  case kMissEcCalibration: return "ec_calibration";
  case kMissRoleA: return "pump_role_nutrient_a";
  case kMissRoleB: return "pump_role_nutrient_b";
  case kMissPhRole: return "pump_role_ph_up_or_down";
  case kMissPumpRate: return "pump_delivery_rate";
  case kMissPulseRange: return "pump_reliable_pulse_range";
  case kMissPumpLimits: return "pump_dose_limits";
  case kMissPhPulse: return "ph_pulse_volume";
  case kMissStartupQuantities: return "startup_quantities";
  case kMissIncrement: return "nutrient_increment";
  case kMissFeedSchedule: return "feeding_schedule";
  case kMissPhPulseLimit: return "ph_pulse_daily_limit";
  case kMissEcDisabled: return "ec_input_disabled";
  case kMissRecipe: return "ec_recipe";
  case kMissReservoir: return "reservoir_volume";
  case kMissSolutionCalibration: return "solution_tank_calibration";
  case kMissPersistence: return "trigger_duration";
  case kMissPostDoseWait: return "post_dose_wait";
  case kMissSensorWiring: return "phec_wiring_unconfirmed";
  case kMissElectrodeProfile: return "ec_electrode_profile_unconfirmed";
  case kMissEcRange: return "ec_target_outside_sensor_range";
  default: return "unknown";
  }
}

// ===========================================================================
//  Defaults
// ===========================================================================
void sensorDefaults(SensorConfig *s) {
  memset(s, 0, sizeof(*s));
  s->revision = 1;
  // The converter the operator installed and described (hc_config.h): the
  // bus is operated from the first boot, at the instrument's documented
  // factory tuple. A valid reply is what confirms the TX/RX reading.
  sensorApplyInstalledWiring(s);
  // Never silently K = 1.0: EC, TDS and salinity wait for a confirmed profile.
  s->electrode = kElectrodeUnconfirmed;
  s->extended_address = 0;
  s->parity_capability = 0;
  s->instrument_label[0] = '\0';
  s->poll_period_ms = 1000u;
  s->response_timeout_ms = 300u;
  s->read_retries = 0;
  s->freshness_ms = 3000u;
  s->fail_cycles = 3;
  s->ready_polls = 3;
  s->settle_s = 10u;
  s->median_window = 3;
  s->ui_smoothing_ms = 3000u;
  s->cal_reminder_days = 90u;
  s->cal_window_s = 20u;
  s->cal_min_samples = 10;
  s->cal_ph_p2p_mph = 30;      // 0.03 pH
  s->cal_temp_p2p_cc = 20;     // 0.2 degC
  s->cal_ph_verify_mph = 50;   // +-0.05 pH
  s->cal_ec_immersion_s = 60u;
  s->cal_exit_settle_s = 20u;
}

void configDefaults(ConfigBundle *c) {
  memset(c, 0, sizeof(*c));
  c->config_revision = 1;

  CropProfile &p = c->profile;
  p.revision = 1;
  // "Lettuce - established plants": a starting point for tuning, not a
  // universal prescription and not a seedling profile.
  copyString(p.name, sizeof(p.name), "Lettuce \xE2\x80\x94 established plants");
  copyString(p.stage, sizeof(p.stage), "established");
  // pH: the operator edits band_low/band_high; target is only the ordering
  // anchor for the warning and hard bounds, never a correction objective.
  Band ph = {4800, 5300, 5600, 5800, 6000, 6300, 6800};
  p.ph = ph;
  // EC deltas around the ACTIVE PHASE target, keeping the previous absolute
  // default band (1.40-1.60 around 1.50, warn 1.20/1.80, hard 0.50/2.50).
  EcTolerance tol = {100, 100, 300, 300, 1000, 1000};
  p.ec_tol = tol;

  RecipeBook &rb = c->recipes;
  rb.revision = 1;
  rb.count = 1;
  rb.selected = 0;
  rb.next_id = 2;
  memset(rb.items, 0, sizeof(rb.items));
  recipeDefaults(&rb.items[0], 1, "Laitue");
  rb.items[0].phases[0].target_uscm = 1500;

  InstallationConfig &in = c->install;
  in.revision = 1;
  for (int i = 0; i < kPumpCount; ++i) setPumpDefaults(&in.pumps[i]);
  // Commissioning default for a NEW installation (20-Nov brief): five minutes
  // of mixing after each delivery, the same for both loops and tunable per
  // loop. A proposal for commissioning, not proof of chemical suitability.
  for (int i = 0; i < kPumpCount; ++i) in.pumps[i].post_dose_wait_ms = kDefaultMixingWaitMs;
  in.ec_dose_ul_per_l = kUnsetU32;
  in.ph_up_ul_per_l = kUnsetU32;
  in.ph_down_ul_per_l = kUnsetU32;
  in.ph_max_pulses_24h = kUnsetU32;
  // Both loops start from the single duration revision 3 applied to both, so
  // a migrated installation keeps the trigger behaviour it already had.
  in.ec_persistence_s = 120u;
  // A new installation corrects pH after 30 s of sustained out-of-band
  // readings; a stored value always wins (decodeBundle reads it).
  in.ph_persistence_s = kDefaultPhPersistenceS;
  in.ph_min_response_mph = kUnsetI32;
  in.ec_min_response_uscm = kUnsetI32;
  in.max_ineffective = 3;
  in.allow_reversal = 0;
  in.circulation_required = 1;
  in.inventory_gate = kGateBlockWhenEmpty;
  in.inventory_checkpoint_s = 60u;
  in.legacy_ph_up_pulse_ul = kUnsetU32;
  in.legacy_ph_down_pulse_ul = kUnsetU32;

  CalibrationConfig &cal = c->calib;
  cal.revision = 1;
  cal.ph.method = kPhCalNone;
  cal.ph.cal_id[0] = '\0';
  cal.ph.slope_mph_per_ua = 0.0f;
  cal.ph.offset_mph = 0.0f;
  cal.ph.p1_ua = kUnsetI32;
  cal.ph.p1_mph = kUnsetI32;
  cal.ph.p2_ua = kUnsetI32;
  cal.ph.p2_mph = kUnsetI32;
  cal.ph.shunt_centiohm = 15000u;
  cal.ph.loop_min_ua = 3600;
  cal.ph.loop_max_ua = 20500;
  cal.ph.plaus_min_mph = 0;
  cal.ph.plaus_max_mph = 14000;
  cal.ph.calibrated_utc_ms = kNullI64;
  cal.ec.enabled = 1;
  cal.ec.method = kEcCalNone;
  cal.ec.cal_id[0] = '\0';
  cal.ec.slope_uscm_per_mv = 0.0f;
  cal.ec.offset_uscm = 0.0f;
  cal.ec.p1_mv = kUnsetI32;
  cal.ec.p1_uscm = kUnsetI32;
  cal.ec.p2_mv = kUnsetI32;
  cal.ec.p2_uscm = kUnsetI32;
  cal.ec.basis = kEcBasisUncompensated;
  cal.ec.assumed_temp_cc = kUnsetI32;
  cal.ec.alpha_ppm_per_c = 20000u;
  cal.ec.min_valid_mv = 100;
  cal.ec.max_valid_mv = 950;
  cal.ec.plaus_max_uscm = 10000;
  cal.ec.calibrated_utc_ms = kNullI64;

  TimingConfig &t = c->timing;
  t.revision = 1;
  t.acquisition_period_ms = 1000u;
  t.live_period_ms = 2000u;
  t.archive_period_ms = 5000u;
  t.decision_interval_s = 30u;
  t.persistence_s = 120u;
  t.warning_persistence_s = 120u;
  t.final_mix_s = 300u;
  t.stable_window_s = 120u;
  t.min_correction_interval_s = 600u;
  t.max_settle_s = 1200u;
  t.max_sensor_age_ms = 10000u;
  t.baseline_mix_s = 300u;
  t.ph_stable_range_mph = 50;
  t.ph_stable_slope_mph_per_min = 20;
  t.ec_stable_range_uscm = 30;
  t.ec_stable_slope_uscm_per_min = 20;

  // Light times preserved from the validated firmware defaults. Circulation is
  // now a direct operator selection and starts OFF.
  ScheduleConfig &s = c->schedule;
  s.revision = 1;
  s.light1.on_min = 7 * 60;
  s.light1.off_min = 21 * 60;
  s.light1.override_mode = kLightOverrideNone;
  s.light1.unwired = 0;
  s.light2.on_min = 8 * 60;
  s.light2.off_min = 20 * 60;
  s.light2.override_mode = kLightOverrideNone;
  s.light2.unwired = 0;
  s.circulation_on = 0;
  s.legacy_circ_scheduled = 0;
  s.legacy_circ_on_min = kUnsetU16;
  s.legacy_circ_off_min = kUnsetU16;

  c->control.revision = 1;
  c->control.ec_enabled = 0;
  c->control.ph_enabled = 0;
  c->control.reservoir_ml = kUnsetU32;
  controlDeriveMode(&c->control);

  sensorDefaults(&c->sensor);

  NetworkConfig &n = c->network;
  n.revision = 1;
  // A shipped node has NO saved network. It starts its own access point and
  // serves the whole application there; the operator chooses a network from
  // inside it. Development credentials are never baked into a default.
  n.wifi_ssid[0] = '\0';
  n.hostname[0] = '\0';  // filled from node identity at boot
  n.pc_logging_enabled = 0;
  n.mqtt_host[0] = '\0';
  n.mqtt_port = 1883;
  n.mqtt_keepalive_s = 30;
  n.heartbeat_ms = 30000u;
  n.ntp_host[0] = '\0';
  // Timezone of the validated installation (Montreal / Eastern).
  copyString(n.tz, sizeof(n.tz), "EST5EDT,M3.2.0/2,M11.1.0/2");
  n.holdover_ms = 900000u;
  n.ap_ssid[0] = '\0';  // the MAC-derived name
  n.rtc_enabled = 1;    // detected if present; absent hardware changes nothing
  n.machine_name[0] = '\0';  // never named: the MAC-derived default is shown
  n.location[0] = '\0';

  tankSetDefaults(&c->tanks);
}

void secretDefaults(SecretConfig *s) { memset(s, 0, sizeof(*s)); }

// ===========================================================================
//  Validation
// ===========================================================================
bool isValidHostname(const char *s) {
  const size_t n = strlen(s);
  if (n == 0 || n >= kHostnameMax) return false;
  if (s[0] == '-' || s[n - 1] == '-') return false;
  for (size_t i = 0; i < n; ++i) {
    const char c = s[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    if (!ok) return false;
  }
  return true;
}

bool isValidEndpointHost(const char *s) {
  const size_t n = strlen(s);
  if (n == 0) return true;
  if (n >= kHostMax) return false;
  if (s[0] == '.' || s[0] == '-' || s[n - 1] == '.' || s[n - 1] == '-') return false;
  for (size_t i = 0; i < n; ++i) {
    const char c = s[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '.';
    if (!ok) return false;
  }
  return true;
}

bool validateProfile(const CropProfile &p, ValidationError *e) {
  if (p.name[0] == '\0' || !isSafeUtf8Text(p.name)) return fail(e, "profile.name", "required text");
  if (!isSafeUtf8Text(p.stage)) return fail(e, "profile.stage", "invalid text");
  if (!validBand(p.ph, 0, 14000, "profile.ph", e)) return false;
  const EcTolerance &t = p.ec_tol;
  const int32_t v[6] = {t.band_low, t.band_high, t.warn_low, t.warn_high, t.hard_low, t.hard_high};
  for (int k = 0; k < 6; ++k) {
    if (v[k] == kUnsetI32 || v[k] < 0 || v[k] > 20000) {
      return fail(e, "profile.ec_tolerance", "every EC margin must be set between 0 and 20 mS/cm");
    }
  }
  if (!(t.band_low <= t.warn_low && t.warn_low <= t.hard_low && t.band_high <= t.warn_high &&
        t.warn_high <= t.hard_high)) {
    return fail(e, "profile.ec_tolerance",
                "EC margins must be nested: deadband <= warning <= hard lockout");
  }
  if (t.band_low == 0 && t.band_high == 0) {
    return fail(e, "profile.ec_tolerance", "the EC deadband cannot be zero on both sides");
  }
  return true;
}

// The pH band is what the operator edits. `target` only anchors the ordering
// of the warning and hard bounds, so it is recentred here rather than asking
// for a setpoint the controller never chases.
void phBandRecentre(Band *b) {
  const int32_t mid = (int32_t)(((int64_t)b->band_low + (int64_t)b->band_high) / 2);
  b->target = mid;
}

Band ecBandForTarget(const EcTolerance &t, int32_t target_uscm) {
  Band b;
  if (target_uscm == kUnsetI32) {
    b.hard_low = b.warn_low = b.band_low = b.target = b.band_high = b.warn_high = b.hard_high =
        kUnsetI32;
    return b;
  }
  const int64_t tgt = target_uscm;
  b.target = target_uscm;
  b.band_low = (int32_t)(tgt - t.band_low < 0 ? 0 : tgt - t.band_low);
  b.warn_low = (int32_t)(tgt - t.warn_low < 0 ? 0 : tgt - t.warn_low);
  b.hard_low = (int32_t)(tgt - t.hard_low < 0 ? 0 : tgt - t.hard_low);
  b.band_high = (int32_t)(tgt + t.band_high);
  b.warn_high = (int32_t)(tgt + t.warn_high);
  b.hard_high = (int32_t)(tgt + t.hard_high);
  // Keep the ordering strict even when a low margin was clamped at zero.
  if (b.warn_low >= b.band_low) b.warn_low = b.band_low > 0 ? b.band_low - 1 : 0;
  if (b.hard_low >= b.warn_low) b.hard_low = b.warn_low > 0 ? b.warn_low - 1 : 0;
  if (b.warn_high <= b.band_high) b.warn_high = b.band_high + 1;
  if (b.hard_high <= b.warn_high) b.hard_high = b.warn_high + 1;
  return b;
}

void recipeDefaults(RecipeConfig *r, uint32_t id, const char *name) {
  memset(r, 0, sizeof(*r));
  r->id = id;
  copyString(r->name, sizeof(r->name), name);
  r->phase_count = 1;
  r->ratio_a = 1;
  r->ratio_b = 1;
  r->phases[0].days = 7;  // a new phase lasts 7 days
  r->phases[0].target_uscm = kUnsetI32;  // a target is required, never invented
  r->phases[0].ratio_a = 0;              // inherits the recipe ratio
  r->phases[0].ratio_b = 0;
  r->b_first = 0;
}

int recipeIndexById(const RecipeBook &b, uint32_t id) {
  if (id == 0) return -1;
  for (uint8_t i = 0; i < b.count && i < kRecipeMax; ++i) {
    if (b.items[i].id == id) return (int)i;
  }
  return -1;
}

const RecipeConfig &recipeSelected(const RecipeBook &b) {
  const uint8_t i = b.selected < b.count && b.selected < kRecipeMax ? b.selected : 0;
  return b.items[i];
}

uint8_t pumpLoopForRole(uint8_t role) {
  switch (role) {
  case kRoleNutrientA:
  case kRoleNutrientB: return kPumpLoopEc;
  case kRolePhUp:
  case kRolePhDown: return kPumpLoopPh;
  default: return kPumpLoopNone;
  }
}

bool recipeRatio(const RecipeConfig &r, uint8_t index, uint32_t *a, uint32_t *b) {
  uint32_t ra = 0, rb = 0;
  if (index < r.phase_count && (r.phases[index].ratio_a > 0 || r.phases[index].ratio_b > 0)) {
    ra = r.phases[index].ratio_a;
    rb = r.phases[index].ratio_b;
  } else {
    ra = r.ratio_a;
    rb = r.ratio_b;
  }
  if (ra == 0 && rb == 0) return false;
  if (a != NULL) *a = ra;
  if (b != NULL) *b = rb;
  return true;
}

void splitByRatio(uint32_t total_ul, uint32_t ratio_a, uint32_t ratio_b, uint32_t *a_ul,
                  uint32_t *b_ul) {
  const uint64_t sum = (uint64_t)ratio_a + (uint64_t)ratio_b;
  if (sum == 0) {
    if (a_ul != NULL) *a_ul = 0;
    if (b_ul != NULL) *b_ul = 0;
    return;
  }
  // Rounded A share; B takes the remainder so the pair always totals exactly
  // the requested volume, whatever each pump's flow rate happens to be.
  const uint64_t a = ((uint64_t)total_ul * ratio_a + sum / 2) / sum;
  if (a_ul != NULL) *a_ul = (uint32_t)a;
  if (b_ul != NULL) *b_ul = (uint32_t)(total_ul - a);
}

uint32_t recipePhaseEndDay(const RecipeConfig &r, uint8_t index) {
  uint32_t day = 0;
  for (uint8_t i = 0; i < r.phase_count && i <= index; ++i) day += r.phases[i].days;
  return day;
}

uint8_t recipePhaseAt(const RecipeConfig &r, uint32_t elapsed_days, bool *final_hold) {
  if (final_hold != NULL) *final_hold = false;
  if (r.phase_count == 0) return 0;
  uint32_t cumulative = 0;
  for (uint8_t i = 0; i < r.phase_count; ++i) {
    cumulative += r.phases[i].days;
    if (elapsed_days < cumulative) return i;
  }
  // Every duration has elapsed: the final target and ratio are maintained.
  if (final_hold != NULL) *final_hold = true;
  return (uint8_t)(r.phase_count - 1);
}

bool validateRecipe(const RecipeConfig &r, ValidationError *e) {
  if (r.id == 0) return fail(e, "recipe.id", "a saved recipe needs a stable identity");
  if (r.name[0] == '\0' || !isSafeUtf8Text(r.name)) return fail(e, "recipe.name", "required text");
  if (r.phase_count < 1 || r.phase_count > kEcPhaseMax) {
    return failRange(e, "recipe.phases", 1, kEcPhaseMax);
  }
  if (r.ratio_a == 0 && r.ratio_b == 0) {
    return fail(e, "recipe.ratio", "the default A:B ratio needs at least one positive part");
  }
  char field[48];
  for (uint8_t i = 0; i < r.phase_count; ++i) {
    const EcPhase &ph = r.phases[i];
    snprintf(field, sizeof(field), "recipe.phases[%u].days", (unsigned)i);
    if (ph.days < 1 || ph.days > 365) return failRange(e, field, 1, 365);
    snprintf(field, sizeof(field), "recipe.phases[%u].target_ms_cm", (unsigned)i);
    if (ph.target_uscm == kUnsetI32 || ph.target_uscm < 1 || ph.target_uscm > 20000) {
      return fail(e, field, "EC target must be between 0.001 and 20 mS/cm");
    }
    snprintf(field, sizeof(field), "recipe.phases[%u].ratio", (unsigned)i);
    if ((ph.ratio_a == 0) != (ph.ratio_b == 0)) {
      // A one-sided override is accepted: "150:0" is a legitimate proportion.
      if (ph.ratio_a > 10000 || ph.ratio_b > 10000) return fail(e, field, "parts must be 0-10000");
    }
    if (ph.ratio_a > 10000 || ph.ratio_b > 10000) return fail(e, field, "parts must be 0-10000");
  }
  if (r.ratio_a > 10000 || r.ratio_b > 10000) return fail(e, "recipe.ratio", "parts must be 0-10000");
  if (r.b_first > 1) return fail(e, "recipe.order", "invalid order");
  return true;
}

bool validateRecipeBook(const RecipeBook &b, ValidationError *e) {
  if (b.count < 1 || b.count > kRecipeMax) return failRange(e, "recipe.recipes", 1, kRecipeMax);
  if (b.selected >= b.count) return fail(e, "recipe.selected", "the selected recipe does not exist");
  for (uint8_t i = 0; i < b.count; ++i) {
    if (!validateRecipe(b.items[i], e)) return false;
    for (uint8_t k = 0; k < i; ++k) {
      if (b.items[k].id == b.items[i].id) return fail(e, "recipe.id", "two recipes share one identity");
    }
  }
  return true;
}

bool validateInstallation(const InstallationConfig &in, ValidationError *e) {
  bool seen[5] = {false, false, false, false, false};
  for (int i = 0; i < kPumpCount; ++i) {
    const PumpConfig &p = in.pumps[i];
    char field[48];
    if (p.role > kRolePhDown) {
      snprintf(field, sizeof(field), "installation.pumps[%d].role", i);
      return fail(e, field, "invalid role");
    }
    if (p.role != kRoleUnassigned) {
      if (seen[p.role]) {
        snprintf(field, sizeof(field), "installation.pumps[%d].role", i);
        return fail(e, field, "each bottle role may be assigned to only one pump");
      }
      seen[p.role] = true;
    }
    snprintf(field, sizeof(field), "installation.pumps[%d]", i);
    if (!optRange(p.cal_volume_ul, 1u, 10000000u)) return fail(e, field, "measured volume must be unset or 0.001-10000 mL");
    if (!optRange(p.cal_duration_ms, 1u, 3600000u)) return fail(e, field, "measured time must be unset or 0.001-3600 s");
    if (isSetU32(p.cal_volume_ul) != isSetU32(p.cal_duration_ms)) {
      return fail(e, field, "set both the measured volume and the measured time, or neither");
    }
    if (p.cal_legacy > 1) return fail(e, field, "invalid calibration flag");
    if (!optRange(p.rate_ul_per_s, 1u, 100000u)) return fail(e, field, "rate must be unset or 0.001-100 mL/s");
    if (!optRange(p.min_pulse_ms, 10u, kHardMaxPumpRunMs)) return fail(e, field, "min pulse must be unset or 10 ms - 300 s");
    if (!optRange(p.max_pulse_ms, 10u, kHardMaxPumpRunMs)) return fail(e, field, "max pulse must be unset or 10 ms - 300 s (hardware ceiling)");
    if (isSetU32(p.min_pulse_ms) != isSetU32(p.max_pulse_ms)) return fail(e, field, "set both pulse bounds or neither");
    if (isSetU32(p.min_pulse_ms) && p.min_pulse_ms > p.max_pulse_ms) return fail(e, field, "min pulse exceeds max pulse");
    const uint32_t lim[5] = {p.min_action_ul, p.max_action_ul, p.max_hour_ul, p.max_24h_ul, p.max_batch_ul};
    for (int k = 0; k < 5; ++k) {
      if (!optRange(lim[k], 1u, 5000000u)) return fail(e, field, "dose bounds must be unset or 0.001-5000 mL");
    }
    if (isSetU32(p.min_action_ul) && isSetU32(p.max_action_ul) && p.min_action_ul > p.max_action_ul) {
      return fail(e, field, "minimum per dose exceeds the maximum");
    }
    if (isSetU32(p.max_action_ul) && isSetU32(p.max_hour_ul) && p.max_action_ul > p.max_hour_ul) {
      return fail(e, field, "per-dose limit exceeds hourly limit");
    }
    if (isSetU32(p.max_hour_ul) && isSetU32(p.max_24h_ul) && p.max_hour_ul > p.max_24h_ul) {
      return fail(e, field, "hourly limit exceeds 24 h limit");
    }
    // Up to 12 h: long enough for a daily rhythm, short enough that a typo
    // cannot silently disable a loop for a week.
    if (!optRange(p.post_dose_wait_ms, 1000u, 43200000u)) {
      return fail(e, field, "post-dose wait must be unset or 0.017-720 min");
    }
  }
  if (!optRange(in.ec_dose_ul_per_l, 1u, 20000u)) return fail(e, "installation.ec_dose_ml_per_l", "must be unset or 0.001-20 mL/L");
  if (!optRange(in.ph_up_ul_per_l, 1u, 20000u)) return fail(e, "installation.ph_up_ml_per_l", "must be unset or 0.001-20 mL/L");
  if (!optRange(in.ph_down_ul_per_l, 1u, 20000u)) return fail(e, "installation.ph_down_ml_per_l", "must be unset or 0.001-20 mL/L");
  if (!optRange(in.ph_max_pulses_24h, 1u, 96u)) return failRange(e, "installation.ph_max_pulses_24h", 1, 96);
  if (!inRange(in.ec_persistence_s, 10u, 7200u)) return failRange(e, "installation.ec_persistence_s", 10, 7200);
  if (!inRange(in.ph_persistence_s, 10u, 7200u)) return failRange(e, "installation.ph_persistence_s", 10, 7200);
  if (!optRangeI(in.ph_min_response_mph, 1, 2000)) return fail(e, "installation.ph_min_response", "must be unset or 0.001-2 pH");
  if (!optRangeI(in.ec_min_response_uscm, 1, 2000)) return fail(e, "installation.ec_min_response_ms_cm", "must be unset or 0.001-2 mS/cm");
  if (in.max_ineffective < 1 || in.max_ineffective > 10) return failRange(e, "installation.max_ineffective", 1, 10);
  if (in.allow_reversal > 1 || in.circulation_required > 1) return fail(e, "installation", "invalid flag");
  if (in.inventory_gate > kGateRequireKnown) return fail(e, "installation.inventory_gate", "warn_only, block_when_empty or require_known");
  if (!inRange(in.inventory_checkpoint_s, 30u, 600u)) return failRange(e, "installation.inventory_checkpoint_s", 30, 600);
  // Reference values only: any positive volume an older firmware accepted.
  if (!optRange(in.legacy_ph_up_pulse_ul, 1u, 10000000u) || !optRange(in.legacy_ph_down_pulse_ul, 1u, 10000000u)) {
    return fail(e, "installation.legacy_ph", "invalid retained volume");
  }
  // The preferred amounts are per litre: whether they fit a bottle's bounds
  // depends on the reservoir volume, so that check belongs to dose planning,
  // where the volume is known. Nothing is clamped here.
  return true;
}

bool computePhCalibration(PhCalibration *cal, ValidationError *e) {
  if (cal->method == kPhCalNone) return true;
  if (cal->p1_ua == kUnsetI32 || cal->p2_ua == kUnsetI32 || cal->p1_mph == kUnsetI32 ||
      cal->p2_mph == kUnsetI32) {
    return fail(e, "calibration.ph.points", "both calibration points are required");
  }
  const int32_t du = cal->p2_ua - cal->p1_ua;
  const int32_t dp = cal->p2_mph - cal->p1_mph;
  if (du > -1000 && du < 1000) return fail(e, "calibration.ph.points", "points must be at least 1 mA apart");
  if (dp > -500 && dp < 500) return fail(e, "calibration.ph.points", "points must be at least 0.5 pH apart");
  const double slope = (double)dp / (double)du;
  const double mag = slope < 0 ? -slope : slope;
  if (mag < 0.05 || mag > 10.0) {
    return fail(e, "calibration.ph.slope", "implausible slope (expected 0.05-10 pH per 1000 mA... check points)");
  }
  cal->slope_mph_per_ua = (float)slope;
  cal->offset_mph = (float)((double)cal->p1_mph - slope * (double)cal->p1_ua);
  return true;
}

bool computeEcCalibration(EcCalibration *cal, ValidationError *e) {
  if (cal->method == kEcCalNone) return true;
  if (cal->method == kEcCalOnePointMv) {
    if (cal->p1_mv == kUnsetI32 || cal->p1_uscm == kUnsetI32 || cal->p1_mv <= 0 || cal->p1_uscm <= 0) {
      return fail(e, "calibration.ec.point1", "one-point calibration needs a positive mV and EC");
    }
    cal->slope_uscm_per_mv = (float)((double)cal->p1_uscm / (double)cal->p1_mv);
    cal->offset_uscm = 0.0f;
    return true;
  }
  if (cal->p1_mv == kUnsetI32 || cal->p2_mv == kUnsetI32 || cal->p1_uscm == kUnsetI32 ||
      cal->p2_uscm == kUnsetI32) {
    return fail(e, "calibration.ec.points", "both calibration points are required");
  }
  const int32_t dm = cal->p2_mv - cal->p1_mv;
  const int32_t dc = cal->p2_uscm - cal->p1_uscm;
  if (dm > -20 && dm < 20) return fail(e, "calibration.ec.points", "points must be at least 20 mV apart");
  const double slope = (double)dc / (double)dm;
  if (slope <= 0.0) return fail(e, "calibration.ec.slope", "EC must increase with the measured voltage");
  cal->slope_uscm_per_mv = (float)slope;
  cal->offset_uscm = (float)((double)cal->p1_uscm - slope * (double)cal->p1_mv);
  return true;
}

bool validateCalibration(const CalibrationConfig &c, ValidationError *e) {
  const PhCalibration &ph = c.ph;
  if (ph.method > kPhCalTransmitterRange) return fail(e, "calibration.ph.method", "invalid method");
  if (!inRange(ph.shunt_centiohm, 1000u, 100000u)) return fail(e, "calibration.ph.shunt_ohm", "must be 10-1000 ohm");
  if (ph.loop_min_ua < 0 || ph.loop_max_ua > 25000 || ph.loop_min_ua >= ph.loop_max_ua) {
    return fail(e, "calibration.ph.loop", "loop current limits must satisfy 0 <= min < max <= 25 mA");
  }
  if (ph.plaus_min_mph < 0 || ph.plaus_max_mph > 14000 || ph.plaus_min_mph >= ph.plaus_max_mph) {
    return fail(e, "calibration.ph.plausible", "plausible pH range must satisfy 0 <= min < max <= 14");
  }
  if (!isIdentifierSafe(ph.cal_id)) return fail(e, "calibration.ph.calibration_id", "letters, digits, . _ - only");
  if (ph.method != kPhCalNone) {
    if (ph.cal_id[0] == '\0') return fail(e, "calibration.ph.calibration_id", "required when calibrated");
    PhCalibration tmp = ph;
    if (!computePhCalibration(&tmp, e)) return false;
  }
  const EcCalibration &ec = c.ec;
  if (ec.enabled > 1) return fail(e, "calibration.ec.enabled", "invalid flag");
  if (ec.method > kEcCalOnePointMv) return fail(e, "calibration.ec.method", "invalid method");
  if (ec.basis > kEcBasisAssumedTemperature) return fail(e, "calibration.ec.basis", "invalid basis");
  if (ec.basis == kEcBasisAssumedTemperature) {
    if (ec.assumed_temp_cc == kUnsetI32 || ec.assumed_temp_cc < 0 || ec.assumed_temp_cc > 5000) {
      return fail(e, "calibration.ec.assumed_temperature_c", "assumed temperature (0-50 C) is required for compensated EC");
    }
    if (ec.alpha_ppm_per_c < 1000u || ec.alpha_ppm_per_c > 50000u) {
      return fail(e, "calibration.ec.alpha_percent_per_c", "must be 0.1-5 %/C");
    }
  }
  if (ec.min_valid_mv < 0 || ec.max_valid_mv > 3300 || ec.min_valid_mv >= ec.max_valid_mv) {
    return fail(e, "calibration.ec.measurable_mv", "measurable range must satisfy 0 <= min < max <= 3300 mV");
  }
  if (ec.plaus_max_uscm <= 0 || ec.plaus_max_uscm > 50000) return fail(e, "calibration.ec.plausible_max_ms_cm", "must be 0.001-50");
  if (!isIdentifierSafe(ec.cal_id)) return fail(e, "calibration.ec.calibration_id", "letters, digits, . _ - only");
  if (ec.method != kEcCalNone) {
    if (ec.cal_id[0] == '\0') return fail(e, "calibration.ec.calibration_id", "required when calibrated");
    EcCalibration tmp = ec;
    if (!computeEcCalibration(&tmp, e)) return false;
  }
  return true;
}

bool validateTiming(const TimingConfig &t, ValidationError *e) {
  if (!inRange(t.acquisition_period_ms, 1000u, 10000u)) return failRange(e, "timing.acquisition_period_ms", 1000, 10000);
  if (!inRange(t.live_period_ms, 1000u, 10000u)) return failRange(e, "timing.live_period_ms", 1000, 10000);
  if (!inRange(t.archive_period_ms, 1000u, 600000u) || t.archive_period_ms < t.acquisition_period_ms) {
    return fail(e, "timing.archive_period_ms", "must be 1-600 s and not faster than acquisition");
  }
  if (!inRange(t.decision_interval_s, 5u, 3600u)) return failRange(e, "timing.decision_interval_s", 5, 3600);
  if (!inRange(t.persistence_s, 0u, 3600u)) return failRange(e, "timing.persistence_s", 0, 3600);
  if (!inRange(t.warning_persistence_s, 0u, 3600u)) return failRange(e, "timing.warning_persistence_s", 0, 3600);
  if (!inRange(t.final_mix_s, 0u, 7200u)) return failRange(e, "timing.final_mix_s", 0, 7200);
  if (!inRange(t.stable_window_s, 30u, 600u)) return failRange(e, "timing.stable_window_s", 30, 600);
  if (!inRange(t.min_correction_interval_s, 60u, 86400u)) return failRange(e, "timing.min_correction_interval_s", 60, 86400);
  if (!inRange(t.max_settle_s, 60u, 86400u) || t.max_settle_s < t.final_mix_s + t.stable_window_s) {
    return fail(e, "timing.max_settle_s", "must be at least final_mix_s + stable_window_s (and <= 24 h)");
  }
  if (!inRange(t.max_sensor_age_ms, 2000u, 60000u) || t.max_sensor_age_ms < 2 * t.acquisition_period_ms) {
    return fail(e, "timing.max_sensor_age_ms", "must be 2-60 s and at least twice the acquisition period");
  }
  if (!inRange(t.baseline_mix_s, 0u, 7200u)) return failRange(e, "timing.baseline_mix_s", 0, 7200);
  if (t.ph_stable_range_mph <= 0 || t.ph_stable_range_mph > 1000) return fail(e, "timing.ph_stable_range", "must be 0.001-1 pH");
  if (t.ph_stable_slope_mph_per_min <= 0 || t.ph_stable_slope_mph_per_min > 1000) return fail(e, "timing.ph_stable_slope_per_min", "must be 0.001-1 pH/min");
  if (t.ec_stable_range_uscm <= 0 || t.ec_stable_range_uscm > 2000) return fail(e, "timing.ec_stable_range_ms_cm", "must be 0.001-2 mS/cm");
  if (t.ec_stable_slope_uscm_per_min <= 0 || t.ec_stable_slope_uscm_per_min > 2000) return fail(e, "timing.ec_stable_slope_ms_cm_per_min", "must be 0.001-2 mS/cm/min");
  return true;
}

const char *lightOverrideName(uint8_t o) {
  switch (o) {
  case kLightOverrideNone: return "none";
  case kLightOverrideOn: return "force_on";
  case kLightOverrideOff: return "force_off";
  default: return "unknown";
  }
}

namespace {
bool lightHasSchedule(const LightConfig &l) {
  return l.on_min != kUnsetU16 && l.off_min != kUnsetU16 && l.on_min != l.off_min;
}
}  // namespace

bool lightRequiredState(const LightConfig &l, bool time_valid, uint16_t local_minute) {
  // Nothing is wired to this output on this machine: it stays OFF, whatever
  // the schedule or a stored override says.
  if (l.unwired) return false;
  // An override holds. It is released only by applying this light's schedule
  // again, so no boundary, reconnection or reboot can lift it silently, and a
  // forced light keeps its state even without a usable clock.
  if (l.override_mode != kLightOverrideNone) return l.override_mode == kLightOverrideOn;
  if (!lightHasSchedule(l)) return false;
  // Validated fail-safe: a scheduled output stays OFF until time is valid.
  if (!time_valid) return false;
  // ON inclusive, OFF exclusive; on_min > off_min crosses midnight.
  if (l.on_min < l.off_min) return local_minute >= l.on_min && local_minute < l.off_min;
  return local_minute >= l.on_min || local_minute < l.off_min;
}

bool outputConnected(const ScheduleConfig &s, uint8_t ch) {
  if (ch == kOutSpare) return false;
  if (ch == kOutLight1) return s.light1.unwired == 0;
  if (ch == kOutLight2) return s.light2.unwired == 0;
  return ch < kOutputCount;
}

bool validateSchedule(const ScheduleConfig &s, ValidationError *e) {
  const LightConfig *items[2] = {&s.light1, &s.light2};
  const char *names[2] = {"schedule.light1", "schedule.light2"};
  for (int i = 0; i < 2; ++i) {
    const LightConfig &l = *items[i];
    const bool on_set = l.on_min != kUnsetU16;
    const bool off_set = l.off_min != kUnsetU16;
    if (on_set != off_set) return fail(e, names[i], "set both times, or neither");
    if (on_set) {
      if (!validTimeOfDay(l.on_min) || !validTimeOfDay(l.off_min)) {
        return fail(e, names[i], "times must be HH:MM");
      }
      if (l.on_min == l.off_min) {
        return fail(e, names[i], "the ON and OFF times must differ");
      }
    }
    if (l.override_mode > kLightOverrideOff) return fail(e, names[i], "invalid override");
    if (l.unwired > 1) return fail(e, names[i], "invalid wiring flag");
    if (l.unwired && l.override_mode != kLightOverrideNone) {
      return fail(e, names[i], "no relay is wired to this light: it cannot be forced");
    }
  }
  if (s.circulation_on > 1) return fail(e, "schedule.circulation_on", "invalid flag");
  if (s.legacy_circ_scheduled > 1) return fail(e, "schedule.legacy_circulation", "invalid flag");
  if (s.legacy_circ_scheduled &&
      (!validTimeOfDay(s.legacy_circ_on_min) || !validTimeOfDay(s.legacy_circ_off_min))) {
    return fail(e, "schedule.legacy_circulation", "times must be HH:MM");
  }
  return true;
}

void controlDeriveMode(ControlConfig *c) {
  c->mode = (c->ec_enabled || c->ph_enabled) ? (uint8_t)kModeLoops : (uint8_t)kModeMonitor;
}

bool validateControl(const ControlConfig &c, ValidationError *e) {
  if (c.ec_enabled > 1 || c.ph_enabled > 1) return fail(e, "control", "invalid flag");
  if (c.reservoir_ml != kUnsetU32 && c.reservoir_ml > kMaxReservoirMl) {
    return fail(e, "control.reservoir_l", "must be between 0 and 10000 L");
  }
  if (c.mode != kModeMonitor && c.mode != kModeLoops) return fail(e, "control.mode", "derived value");
  return true;
}

bool validateNetwork(const NetworkConfig &n, ValidationError *e) {
  // An EMPTY SSID is the shipped state, not an error: the node then serves
  // its own access point and the operator chooses a network from inside it.
  // What is refused is an unusable one.
  if (!isSafeUtf8Text(n.wifi_ssid)) return fail(e, "network.wifi_ssid", "invalid characters");
  if (n.hostname[0] != '\0' && !isValidHostname(n.hostname)) {
    return fail(e, "network.hostname", "lowercase letters, digits and '-' (1-31 chars)");
  }
  if (n.pc_logging_enabled > 1) return fail(e, "network", "invalid flag");
  if (!isValidEndpointHost(n.mqtt_host)) return fail(e, "network.mqtt_host", "must be a hostname or IPv4 address");
  if (n.pc_logging_enabled && n.mqtt_host[0] == '\0') {
    return fail(e, "network.mqtt_host", "PC logging needs a configured broker address");
  }
  if (n.mqtt_port == 0) return fail(e, "network.mqtt_port", "must be 1-65535");
  if (n.mqtt_keepalive_s < 10 || n.mqtt_keepalive_s > 300) return failRange(e, "network.mqtt_keepalive_s", 10, 300);
  if (!inRange(n.heartbeat_ms, 5000u, 600000u)) return fail(e, "network.heartbeat_s", "must be 5-600 s");
  if (!isValidEndpointHost(n.ntp_host)) return fail(e, "network.ntp_host", "must be a hostname or IPv4 address");
  if (n.tz[0] == '\0' || !isPrintableAscii(n.tz)) return fail(e, "network.timezone", "POSIX TZ string required");
  if (!inRange(n.holdover_ms, 60000u, 86400000u)) return fail(e, "network.holdover_min", "must be 1-1440 min");
  // Empty keeps the MAC-derived name. A name that differs from what a phone
  // shows only by an invisible space is refused.
  const size_t ap_len = strlen(n.ap_ssid);
  if (!isSafeUtf8Text(n.ap_ssid)) return fail(e, "network.ap_ssid", "invalid characters");
  if (ap_len > 0 && (n.ap_ssid[0] == ' ' || n.ap_ssid[ap_len - 1] == ' ')) {
    return fail(e, "network.ap_ssid", "no leading or trailing space");
  }
  if (!isValidMachineText(n.machine_name)) {
    return fail(e, "network.machine_name", "letters, digits and punctuation; no leading or trailing space");
  }
  if (!isValidMachineText(n.location)) {
    return fail(e, "network.location", "letters, digits and punctuation; no leading or trailing space");
  }
  return true;
}

bool isValidMachineText(const char *s) {
  if (s == NULL) return false;
  const size_t len = strlen(s);
  if (len == 0) return true;
  if (!isSafeUtf8Text(s)) return false;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = (unsigned char)s[i];
    if (c < 0x20 || c == 0x7F) return false;
  }
  return s[0] != ' ' && s[len - 1] != ' ';
}

void machineDisplayName(const NetworkConfig &n, const char *mac_hex, char *out, size_t cap) {
  if (out == NULL || cap == 0) return;
  if (n.machine_name[0] != '\0') {
    copyString(out, cap, n.machine_name);
    return;
  }
  const size_t len = mac_hex != NULL ? strlen(mac_hex) : 0;
  snprintf(out, cap, "Hydro-node %s", len >= 6 ? mac_hex + len - 6 : "");
}

bool sensorDirectionPinAllowed(uint8_t pin) {
  static const uint8_t kAllowed[] = {13, 14, 19, 21, 22, 33};
  for (size_t i = 0; i < sizeof(kAllowed); ++i) {
    if (kAllowed[i] == pin) return true;
  }
  return false;
}

bool sensorWiringIsInstalled(const SensorConfig &s) {
  return s.transceiver == kXcvrAutoDirection && s.tx_pin == kSensorDefaultTxPin &&
         s.rx_pin == kSensorDefaultRxPin && s.de_pin == kSensorNoPin;
}

void sensorApplyInstalledWiring(SensorConfig *s) {
  s->transceiver = kXcvrAutoDirection;  // no DE/RE output to assign
  s->tx_pin = kSensorDefaultTxPin;
  s->rx_pin = kSensorDefaultRxPin;
  s->de_pin = kSensorNoPin;
  s->de_active_high = 1;
}

bool validateSensor(const SensorConfig &s, ValidationError *e) {
  if (s.transceiver > kXcvrManualDeRe) return fail(e, "sensor.transceiver", "unknown transceiver profile");
  // The requested D18/D23 pair, either way round: the actual wiring decides
  // which is TX. No other pin is probed or offered.
  const bool pins_ok = (s.tx_pin == 18 && s.rx_pin == 23) || (s.tx_pin == 23 && s.rx_pin == 18);
  if (!pins_ok) return fail(e, "sensor.tx_pin", "TX/RX must be GPIO18 and GPIO23");
  if (s.transceiver == kXcvrManualDeRe && !sensorDirectionPinAllowed(s.de_pin)) {
    return fail(e, "sensor.de_pin", "manual DE/RE needs a verified free output: GPIO13, 14, 19, 21, 22 or 33");
  }
  if (s.de_pin != kSensorNoPin && !sensorDirectionPinAllowed(s.de_pin)) {
    return fail(e, "sensor.de_pin", "not an allowed direction output");
  }
  if (s.de_active_high > 1 || s.extended_address > 1 || s.parity_capability > 1) {
    return fail(e, "sensor", "invalid flag");
  }
  if (s.electrode > kElectrodeK10) return fail(e, "sensor.electrode", "unknown electrode profile");
  if (!isSafeUtf8Text(s.instrument_label)) return fail(e, "sensor.instrument_label", "contains invalid characters");
  if (!inRange(s.poll_period_ms, 500u, 5000u)) return failRange(e, "sensor.poll_period_ms", 500, 5000);
  if (!inRange(s.response_timeout_ms, 100u, 1000u)) return failRange(e, "sensor.response_timeout_ms", 100, 1000);
  if (s.read_retries > 2) return failRange(e, "sensor.read_retries", 0, 2);
  if (s.fail_cycles < 1 || s.fail_cycles > 10) return failRange(e, "sensor.fail_cycles", 1, 10);
  if (s.ready_polls < 1 || s.ready_polls > 10) return failRange(e, "sensor.ready_polls", 1, 10);
  if (s.settle_s > 600u) return failRange(e, "sensor.settle_s", 0, 600);
  if (s.median_window != 1 && s.median_window != 3) return fail(e, "sensor.median_window", "must be 1 or 3");
  if (s.ui_smoothing_ms > 10000u) return failRange(e, "sensor.ui_smoothing_ms", 0, 10000);
  if (s.cal_reminder_days > 3650u) return failRange(e, "sensor.cal_reminder_days", 0, 3650);
  if (!inRange(s.cal_window_s, 10u, 300u)) return failRange(e, "sensor.cal_window_s", 10, 300);
  if (s.cal_min_samples < 3 || s.cal_min_samples > CalWindow::kCapacity) {
    return failRange(e, "sensor.cal_min_samples", 3, CalWindow::kCapacity);
  }
  if (s.cal_ph_p2p_mph < 1 || s.cal_ph_p2p_mph > 500) return failRange(e, "sensor.cal_ph_p2p", 1, 500);
  if (s.cal_temp_p2p_cc < 1 || s.cal_temp_p2p_cc > 500) return failRange(e, "sensor.cal_temp_p2p", 1, 500);
  if (s.cal_ph_verify_mph < 10 || s.cal_ph_verify_mph > 500) return failRange(e, "sensor.cal_ph_verify", 10, 500);
  if (s.cal_ec_immersion_s > 600u) return failRange(e, "sensor.cal_ec_immersion_s", 0, 600);
  if (!inRange(s.cal_exit_settle_s, 20u, 600u)) return failRange(e, "sensor.cal_exit_settle_s", 20, 600);
  // Freshness and the poll budget are checked against the slowest supported
  // rate, so a later change of the host serial tuple cannot break them.
  return sensorTimingValid(s, 4800u, kParityNone, e);
}

bool validateBundle(const ConfigBundle &c, ValidationError *e) {
  return validateProfile(c.profile, e) && validateRecipeBook(c.recipes, e) &&
         validateInstallation(c.install, e) && validateCalibration(c.calib, e) &&
         validateTiming(c.timing, e) && validateSchedule(c.schedule, e) &&
         validateControl(c.control, e) && validateNetwork(c.network, e) &&
         validateSensor(c.sensor, e) && validateTankSet(c.tanks, c.sensor.de_pin, e);
}

uint32_t solutionVolumeMissing(const ConfigBundle &c) {
  const TankConfig &t = c.tanks.tank[kTankSolution];
  if (t.source == kTankSrcManual) return isSetU32(c.control.reservoir_ml) ? 0u : (uint32_t)kMissReservoir;
  return tankCalibrationUsable(t) ? 0u : (uint32_t)kMissSolutionCalibration;
}

// ===========================================================================
//  Commissioning
// ===========================================================================
int pumpIndexForRole(const InstallationConfig &in, uint8_t role) {
  if (role == kRoleUnassigned) return -1;
  int found = -1;
  for (int i = 0; i < kPumpCount; ++i) {
    if (in.pumps[i].role == role) {
      if (found >= 0) return -1;  // duplicate: unusable
      found = i;
    }
  }
  return found;
}

bool pumpDeliveryConfigured(const PumpConfig &p) {
  return isSetU32(p.rate_ul_per_s) && isSetU32(p.min_pulse_ms) && isSetU32(p.max_pulse_ms);
}

bool pumpLimitsConfigured(const PumpConfig &p) {
  return isSetU32(p.max_action_ul) && isSetU32(p.max_hour_ul) && isSetU32(p.max_24h_ul) &&
         isSetU32(p.max_batch_ul);
}

void computePumpRate(PumpConfig *p) {
  if (!isSetU32(p->cal_volume_ul) || !isSetU32(p->cal_duration_ms) || p->cal_duration_ms == 0) {
    p->rate_ul_per_s = kUnsetU32;
    return;
  }
  const uint64_t rate =
      ((uint64_t)p->cal_volume_ul * 1000ull + p->cal_duration_ms / 2) / p->cal_duration_ms;
  p->rate_ul_per_s = rate == 0 || rate > 100000ull ? kUnsetU32 : (uint32_t)rate;
}

bool ecTargetOutsideSensorRange(const SensorConfig &s, int32_t target_uscm) {
  const ElectrodeSpec *spec = electrodeSpec(s.electrode);
  if (spec == NULL) return true;
  if (!isSetI32(target_uscm)) return false;
  // A target at or within one resolution step of full scale could only ever be
  // reached by a saturated reading, which is never used for correction.
  return (int64_t)target_uscm * 100 >= (int64_t)spec->ec_max_cuscm - spec->ec_res_cuscm;
}

bool ecTargetsOutsideSensorRange(const ConfigBundle &c) {
  const RecipeConfig &r = recipeSelected(c.recipes);
  if (electrodeSpec(c.sensor.electrode) == NULL) return true;
  for (uint8_t i = 0; i < r.phase_count && i < kEcPhaseMax; ++i) {
    if (ecTargetOutsideSensorRange(c.sensor, r.phases[i].target_uscm)) return true;
  }
  return false;
}

uint32_t commissioningMissingPh(const ConfigBundle &c) {
  uint32_t miss = 0;
  const InstallationConfig &in = c.install;
  // The instrument reports calibrated pH: what pH needs is a confirmed bus.
  if (c.sensor.transceiver == kXcvrUnconfirmed) miss |= kMissSensorWiring;
  const int up = pumpIndexForRole(in, kRolePhUp);
  const int down = pumpIndexForRole(in, kRolePhDown);
  if (up < 0 && down < 0) miss |= kMissPhRole;
  if (up >= 0) {
    if (!pumpDeliveryConfigured(in.pumps[up])) miss |= kMissPumpRate | kMissPulseRange;
    if (!pumpLimitsConfigured(in.pumps[up])) miss |= kMissPumpLimits;
    if (!isSetU32(in.pumps[up].post_dose_wait_ms)) miss |= kMissPostDoseWait;
    if (!isSetU32(in.ph_up_ul_per_l)) miss |= kMissPhPulse;
  }
  if (down >= 0) {
    if (!pumpDeliveryConfigured(in.pumps[down])) miss |= kMissPumpRate | kMissPulseRange;
    if (!pumpLimitsConfigured(in.pumps[down])) miss |= kMissPumpLimits;
    if (!isSetU32(in.pumps[down].post_dose_wait_ms)) miss |= kMissPostDoseWait;
    if (!isSetU32(in.ph_down_ul_per_l)) miss |= kMissPhPulse;
  }
  if (!isSetU32(in.ph_max_pulses_24h)) miss |= kMissPhPulseLimit;
  // A pH correction is a volume per litre: without the reservoir volume there
  // is nothing to scale it by.
  miss |= solutionVolumeMissing(c);
  return miss;
}

uint32_t commissioningMissingEc(const ConfigBundle &c) {
  uint32_t miss = 0;
  const InstallationConfig &in = c.install;
  if (c.sensor.transceiver == kXcvrUnconfirmed) miss |= kMissSensorWiring;
  // EC is never interpreted, let alone dosed against, under an assumed K.
  if (electrodeSpec(c.sensor.electrode) == NULL) {
    miss |= kMissElectrodeProfile;
  } else if (ecTargetsOutsideSensorRange(c)) {
    miss |= kMissEcRange;
  }
  ValidationError ignored;
  if (!validateRecipe(recipeSelected(c.recipes), &ignored)) miss |= kMissRecipe;
  if (!isSetU32(in.ec_dose_ul_per_l)) miss |= kMissIncrement;
  miss |= solutionVolumeMissing(c);
  const int a = pumpIndexForRole(in, kRoleNutrientA);
  const int b = pumpIndexForRole(in, kRoleNutrientB);
  if (a < 0) miss |= kMissRoleA;
  if (b < 0) miss |= kMissRoleB;
  if (a >= 0) {
    if (!pumpDeliveryConfigured(in.pumps[a])) miss |= kMissPumpRate | kMissPulseRange;
    if (!pumpLimitsConfigured(in.pumps[a])) miss |= kMissPumpLimits;
    if (!isSetU32(in.pumps[a].post_dose_wait_ms)) miss |= kMissPostDoseWait;
  }
  if (b >= 0) {
    if (!pumpDeliveryConfigured(in.pumps[b])) miss |= kMissPumpRate | kMissPulseRange;
    if (!pumpLimitsConfigured(in.pumps[b])) miss |= kMissPumpLimits;
    if (!isSetU32(in.pumps[b].post_dose_wait_ms)) miss |= kMissPostDoseWait;
  }
  return miss;
}

// Only the loops the operator actually enabled. A disabled loop is never a
// commissioning failure, so missing EC setup cannot block pH-only operation.
uint32_t commissioningMissing(const ConfigBundle &c, uint8_t mode) {
  (void)mode;
  uint32_t miss = 0;
  if (c.control.ph_enabled) miss |= commissioningMissingPh(c);
  if (c.control.ec_enabled) miss |= commissioningMissingEc(c);
  return miss;
}

// ===========================================================================
//  Persistence encoding
// ===========================================================================
size_t encodeBundle(const ConfigBundle &c, uint8_t *out, size_t cap) {
  ByteWriter w(out, cap);
  w.u16(kConfigFormatVersion);
  w.u32(c.config_revision);

  const CropProfile &p = c.profile;
  w.u16(p.revision);
  w.str(p.name, sizeof(p.name));
  w.str(p.stage, sizeof(p.stage));
  encodeBand(w, p.ph);
  w.i32(p.ec_tol.band_low);
  w.i32(p.ec_tol.band_high);
  w.i32(p.ec_tol.warn_low);
  w.i32(p.ec_tol.warn_high);
  w.i32(p.ec_tol.hard_low);
  w.i32(p.ec_tol.hard_high);

  const RecipeBook &rb = c.recipes;
  w.u16(rb.revision);
  w.u8(rb.count);
  w.u8(rb.selected);
  w.u32(rb.next_id);
  for (int k = 0; k < kRecipeMax; ++k) encodeRecipe(w, rb.items[k]);

  const InstallationConfig &in = c.install;
  w.u16(in.revision);
  for (int i = 0; i < kPumpCount; ++i) {
    const PumpConfig &pc = in.pumps[i];
    w.u8(pc.role);
    w.u32(pc.cal_volume_ul);
    w.u32(pc.cal_duration_ms);
    w.u8(pc.cal_legacy);
    w.u32(pc.rate_ul_per_s);
    w.u32(pc.min_pulse_ms);
    w.u32(pc.max_pulse_ms);
    w.u32(pc.min_action_ul);
    w.u32(pc.max_action_ul);
    w.u32(pc.max_hour_ul);
    w.u32(pc.max_24h_ul);
    w.u32(pc.max_batch_ul);
    w.u32(pc.post_dose_wait_ms);
  }
  w.u32(in.ec_dose_ul_per_l);
  w.u32(in.ph_up_ul_per_l);
  w.u32(in.ph_down_ul_per_l);
  w.u32(in.ph_max_pulses_24h);
  w.u32(in.ec_persistence_s);
  w.u32(in.ph_persistence_s);
  w.i32(in.ph_min_response_mph);
  w.i32(in.ec_min_response_uscm);
  w.u8(in.max_ineffective);
  w.u8(in.allow_reversal);
  w.u8(in.circulation_required);
  w.u8(in.inventory_gate);
  w.u32(in.inventory_checkpoint_s);

  const CalibrationConfig &cal = c.calib;
  w.u16(cal.revision);
  w.u8(cal.ph.method);
  w.str(cal.ph.cal_id, sizeof(cal.ph.cal_id));
  w.f32(cal.ph.slope_mph_per_ua);
  w.f32(cal.ph.offset_mph);
  w.i32(cal.ph.p1_ua);
  w.i32(cal.ph.p1_mph);
  w.i32(cal.ph.p2_ua);
  w.i32(cal.ph.p2_mph);
  w.u32(cal.ph.shunt_centiohm);
  w.i32(cal.ph.loop_min_ua);
  w.i32(cal.ph.loop_max_ua);
  w.i32(cal.ph.plaus_min_mph);
  w.i32(cal.ph.plaus_max_mph);
  w.i64(cal.ph.calibrated_utc_ms);
  w.u8(cal.ec.enabled);
  w.u8(cal.ec.method);
  w.str(cal.ec.cal_id, sizeof(cal.ec.cal_id));
  w.f32(cal.ec.slope_uscm_per_mv);
  w.f32(cal.ec.offset_uscm);
  w.i32(cal.ec.p1_mv);
  w.i32(cal.ec.p1_uscm);
  w.i32(cal.ec.p2_mv);
  w.i32(cal.ec.p2_uscm);
  w.u8(cal.ec.basis);
  w.i32(cal.ec.assumed_temp_cc);
  w.u32(cal.ec.alpha_ppm_per_c);
  w.i32(cal.ec.min_valid_mv);
  w.i32(cal.ec.max_valid_mv);
  w.i32(cal.ec.plaus_max_uscm);
  w.i64(cal.ec.calibrated_utc_ms);

  const TimingConfig &t = c.timing;
  w.u16(t.revision);
  w.u32(t.acquisition_period_ms);
  w.u32(t.live_period_ms);
  w.u32(t.archive_period_ms);
  w.u32(t.decision_interval_s);
  w.u32(t.persistence_s);
  w.u32(t.warning_persistence_s);
  w.u32(t.final_mix_s);
  w.u32(t.stable_window_s);
  w.u32(t.min_correction_interval_s);
  w.u32(t.max_settle_s);
  w.u32(t.max_sensor_age_ms);
  w.u32(t.baseline_mix_s);
  w.i32(t.ph_stable_range_mph);
  w.i32(t.ph_stable_slope_mph_per_min);
  w.i32(t.ec_stable_range_uscm);
  w.i32(t.ec_stable_slope_uscm_per_min);

  const ScheduleConfig &s = c.schedule;
  w.u16(s.revision);
  encodeLight(w, s.light1);
  encodeLight(w, s.light2);
  w.u8(s.circulation_on);

  w.u16(c.control.revision);
  w.u8(c.control.ec_enabled);
  w.u8(c.control.ph_enabled);
  w.u32(c.control.reservoir_ml);
  w.u8(c.control.mode);

  const NetworkConfig &n = c.network;
  w.u16(n.revision);
  w.str(n.wifi_ssid, sizeof(n.wifi_ssid));
  w.str(n.hostname, sizeof(n.hostname));
  w.u8(n.pc_logging_enabled);
  w.str(n.mqtt_host, sizeof(n.mqtt_host));
  w.u16(n.mqtt_port);
  w.u16(n.mqtt_keepalive_s);
  w.u32(n.heartbeat_ms);
  w.str(n.ntp_host, sizeof(n.ntp_host));
  w.str(n.tz, sizeof(n.tz));
  w.u32(n.holdover_ms);

  const SensorConfig &sn = c.sensor;
  w.u16(sn.revision);
  w.u8(sn.transceiver);
  w.u8(sn.tx_pin);
  w.u8(sn.rx_pin);
  w.u8(sn.de_pin);
  w.u8(sn.de_active_high);
  w.u8(sn.electrode);
  w.u8(sn.extended_address);
  w.u8(sn.parity_capability);
  w.str(sn.instrument_label, sizeof(sn.instrument_label));
  w.u32(sn.poll_period_ms);
  w.u32(sn.response_timeout_ms);
  w.u8(sn.read_retries);
  w.u32(sn.freshness_ms);
  w.u8(sn.fail_cycles);
  w.u8(sn.ready_polls);
  w.u32(sn.settle_s);
  w.u8(sn.median_window);
  w.u32(sn.ui_smoothing_ms);
  w.u32(sn.cal_reminder_days);
  w.u32(sn.cal_window_s);
  w.u16(sn.cal_min_samples);
  w.i32(sn.cal_ph_p2p_mph);
  w.i32(sn.cal_temp_p2p_cc);
  w.i32(sn.cal_ph_verify_mph);
  w.u32(sn.cal_ec_immersion_s);
  w.u32(sn.cal_exit_settle_s);

  // Values an older format held that have no equivalent, kept for reference.
  w.u32(c.install.legacy_ph_up_pulse_ul);
  w.u32(c.install.legacy_ph_down_pulse_ul);
  w.u8(c.schedule.legacy_circ_scheduled);
  w.u16(c.schedule.legacy_circ_on_min);
  w.u16(c.schedule.legacy_circ_off_min);

  // Format 7: the access point's name.
  w.str(n.ap_ssid, sizeof(n.ap_ssid));

  // Format 9: the optional RTC, the two reservoirs and how each pump's flow
  // was obtained.
  w.u8(n.rtc_enabled);
  encodeTankSet(w, c.tanks);
  for (int i = 0; i < kPumpCount; ++i) {
    w.u8(c.install.pumps[i].cal_method);
    w.i64(c.install.pumps[i].cal_utc_ms);
  }

  // Format 10: the machine's display name and location.
  w.str(n.machine_name, sizeof(n.machine_name));
  w.str(n.location, sizeof(n.location));

  // Format 11: which light outputs have no relay wired on this machine.
  w.u8(s.light1.unwired);
  w.u8(s.light2.unwired);

  return w.ok ? w.at : 0;
}

namespace {

// Everything a format-1/2 bundle held that revision 3 replaced. Decoded into
// this holder, then converted once by migrateLegacy().
struct LegacyObjects {
  uint32_t min_correction_interval_s;  // retired global spacing between corrections
  uint32_t inter_stage_mix_s;          // retired delay between A and B
  // Format 3 and older: values revision 4 expresses differently.
  uint32_t recipe_dose_ul_per_l;   // combined A+B per litre, already correct
  uint32_t ph_up_pulse_ul;         // ABSOLUTE volume of one pH correction
  uint32_t ph_down_pulse_ul;
  uint32_t manual_max_run_ms;      // retired global ceiling on operator doses
  uint32_t persistence_s;          // one duration shared by both loops
  Band ec_band;
  int32_t baseline_ph_min;
  int32_t baseline_ph_max;
  int32_t baseline_ec_max;
  uint32_t increment_a_ul_per_l;
  uint32_t increment_b_ul_per_l;
  uint8_t mode;
  OutputSchedule circulation;
  OutputSchedule light1;
  OutputSchedule light2;
};

// Keeps the boundaries the installation was actually configured with: the EC
// deltas are measured from the legacy absolute band, and the legacy A:B
// increments become a ratio plus one total volume per correction.
// Formats 1 and 2. The combined amount it derives is handed back through
// `l` so the revision-4 step below places it, rather than two migrations
// writing the same value in two places.
void migrateLegacy(ConfigBundle *c, LegacyObjects &l) {
  CropProfile &p = c->profile;
  const Band &b = l.ec_band;
  if (b.target != kUnsetI32 && b.band_low != kUnsetI32) {
    EcTolerance t;
    t.band_low = b.target - b.band_low;
    t.band_high = b.band_high - b.target;
    t.warn_low = b.target - b.warn_low;
    t.warn_high = b.warn_high - b.target;
    t.hard_low = b.target - b.hard_low;
    t.hard_high = b.hard_high - b.target;
    const int32_t *v[6] = {&t.band_low, &t.band_high, &t.warn_low, &t.warn_high, &t.hard_low, &t.hard_high};
    bool usable = true;
    for (int k = 0; k < 6; ++k) {
      if (*v[k] < 0) usable = false;
    }
    if (usable) p.ec_tol = t;
  }
  phBandRecentre(&p.ph);

  RecipeConfig &r = c->recipes.items[0];
  if (p.name[0] != '\0') copyString(r.name, sizeof(r.name), p.name);
  r.phase_count = 1;
  r.phases[0].days = 7;
  r.phases[0].target_uscm = b.target != kUnsetI32 ? b.target : 1500;
  r.phases[0].ratio_a = 0;
  r.phases[0].ratio_b = 0;
  if (isSetU32(l.increment_a_ul_per_l) && isSetU32(l.increment_b_ul_per_l)) {
    const uint32_t total = l.increment_a_ul_per_l + l.increment_b_ul_per_l;
    const uint32_t g = gcd32(l.increment_a_ul_per_l, l.increment_b_ul_per_l);
    uint32_t ra = g ? l.increment_a_ul_per_l / g : 1;
    uint32_t rb = g ? l.increment_b_ul_per_l / g : 1;
    while (ra > 10000u || rb > 10000u) {
      ra = (ra + 1) / 2;
      rb = (rb + 1) / 2;
    }
    r.ratio_a = (uint16_t)(ra == 0 ? 1 : ra);
    r.ratio_b = (uint16_t)rb;
    // The two legacy per-litre increments really were separate component
    // contributions, so here -- and only here -- they are added to form the
    // one combined amount revision 4 keeps.
    l.recipe_dose_ul_per_l = total > 20000u ? 20000u : total;
  }

  for (int i = 0; i < kPumpCount; ++i) {
    PumpConfig &pc = c->install.pumps[i];
    // A legacy bundle stored only a rate. It is kept and shown as an
    // equivalent volume/time pair, explicitly flagged as not a measurement.
    if (isSetU32(pc.rate_ul_per_s) && !isSetU32(pc.cal_volume_ul)) {
      pc.cal_volume_ul = pc.rate_ul_per_s;
      pc.cal_duration_ms = 1000u;
      pc.cal_legacy = 1;
    }
  }

  migrateLight(l.light1, &c->schedule.light1);
  migrateLight(l.light2, &c->schedule.light2);
  // The retired circulation scheduler is not carried over: only a deliberate
  // always-ON selection survives, so nothing can switch it later on its own.
  // A real SCHEDULE has no equivalent: the output starts OFF and the schedule
  // is kept for reference until the operator chooses ON or OFF.
  ScheduleConfig &sc = c->schedule;
  sc.circulation_on = l.circulation.mode == kOutModeAlwaysOn ? 1 : 0;
  if (l.circulation.mode == kOutModeScheduled && validTimeOfDay(l.circulation.on_min) &&
      validTimeOfDay(l.circulation.off_min) && l.circulation.on_min != l.circulation.off_min) {
    sc.legacy_circ_scheduled = 1;
    sc.legacy_circ_on_min = l.circulation.on_min;
    sc.legacy_circ_off_min = l.circulation.off_min;
  }

  controlModeToLoops(l.mode, &c->control.ec_enabled, &c->control.ph_enabled);
  controlDeriveMode(&c->control);
}

}  // namespace

uint32_t phPerLitre(uint32_t pulse_ul, uint32_t reservoir_ml) {
  if (!isSetU32(pulse_ul) || pulse_ul == 0 || !isSetU32(reservoir_ml) || reservoir_ml == 0) return kUnsetU32;
  const uint64_t per_l = ((uint64_t)pulse_ul * 1000ull + reservoir_ml / 2) / reservoir_ml;
  // Outside what the per-litre field accepts it is not a usable conversion.
  return per_l >= 1u && per_l <= 20000u ? (uint32_t)per_l : kUnsetU32;
}

namespace {

// Revision 3 and older kept the dose strength inside the recipe, the pH
// correction as an absolute volume, one persistence duration for both loops
// and a global ceiling on operator doses. Each of those moves exactly once,
// and nothing is added to anything: the stored combined amount stays the
// combined amount, and a tighter old ceiling is folded into the pump bound it
// used to protect rather than dropped.
void migrateToRecipeBook(ConfigBundle *c, const LegacyObjects &l) {
  RecipeBook &b = c->recipes;
  b.count = 1;
  b.selected = 0;
  if (b.items[0].id == 0) b.items[0].id = 1;
  b.next_id = b.items[0].id + 1;
  for (int k = 1; k < kRecipeMax; ++k) memset(&b.items[k], 0, sizeof(b.items[k]));

  InstallationConfig &in = c->install;
  // The recipe's combined A+B amount per litre becomes the shared EC amount.
  // It already WAS the total of one correction, so it is reused as it stands.
  in.ec_dose_ul_per_l = l.recipe_dose_ul_per_l;

  // The pH corrections were absolute millilitres. Expressing them per litre
  // needs the reservoir volume; without it the value cannot be converted, and
  // an uncalibrated number is never invented -- the loop reports the gap. The
  // old figure is KEPT for reference so the operator re-enters it knowingly;
  // completeMigration() converts it later if the dose ledger holds a volume.
  in.ph_up_ul_per_l = phPerLitre(l.ph_up_pulse_ul, c->control.reservoir_ml);
  in.ph_down_ul_per_l = phPerLitre(l.ph_down_pulse_ul, c->control.reservoir_ml);
  in.legacy_ph_up_pulse_ul = isSetU32(l.ph_up_pulse_ul) && !isSetU32(in.ph_up_ul_per_l) ? l.ph_up_pulse_ul : kUnsetU32;
  in.legacy_ph_down_pulse_ul =
      isSetU32(l.ph_down_pulse_ul) && !isSetU32(in.ph_down_ul_per_l) ? l.ph_down_pulse_ul : kUnsetU32;

  // One duration became two, with the same value, so trigger behaviour is
  // unchanged until the operator separates them.
  const uint32_t persist = l.persistence_s >= 10u && l.persistence_s <= 7200u ? l.persistence_s : 120u;
  in.ec_persistence_s = persist;
  in.ph_persistence_s = persist;

  // Revision 3 spaced dosing with TWO timers: one between corrections and one
  // between the halves of a pair. Revision 4 has one setting per bottle, so
  // the LONGER of the two is carried over and nothing is shortened.
  uint32_t wait_s = l.min_correction_interval_s > l.inter_stage_mix_s ? l.min_correction_interval_s
                                                                      : l.inter_stage_mix_s;
  if (wait_s < 1u) wait_s = 600u;              // neither was usable
  if (wait_s > 43200u) wait_s = 43200u;        // the accepted ceiling
  for (int i = 0; i < kPumpCount; ++i) {
    if (!isSetU32(in.pumps[i].post_dose_wait_ms)) in.pumps[i].post_dose_wait_ms = wait_s * 1000u;
  }

  // The retired global ceiling on one operator dose is not discarded: where it
  // was tighter than a pump's own maximum pulse, that pump keeps the shorter
  // of the two.
  if (isSetU32(l.manual_max_run_ms) && l.manual_max_run_ms >= 10u) {
    for (int i = 0; i < kPumpCount; ++i) {
      PumpConfig &p = in.pumps[i];
      if (isSetU32(p.max_pulse_ms) && p.max_pulse_ms > l.manual_max_run_ms) {
        p.max_pulse_ms = l.manual_max_run_ms;
        if (isSetU32(p.min_pulse_ms) && p.min_pulse_ms > p.max_pulse_ms) p.min_pulse_ms = p.max_pulse_ms;
      }
    }
  }
}

}  // namespace

bool decodeBundle(const uint8_t *in, size_t len, ConfigBundle *out, LegacyBundleExtras *extras) {
  ConfigBundle c;
  configDefaults(&c);
  // The new-installation values are NOT stored values: a decoded bundle starts
  // from what the older format meant, and the one-time migration decides what
  // to fill (hc_migration.h).
  for (int i = 0; i < kPumpCount; ++i) c.install.pumps[i].post_dose_wait_ms = kUnsetU32;
  c.install.ph_persistence_s = 120u;
  LegacyBundleExtras legacy;
  legacy.from_format1 = false;
  legacy.before_phec = false;
  for (int i = 0; i < kPumpCount; ++i) legacy.bottle_capacity_ul[i] = kUnsetU32;
  LegacyObjects lo;
  memset(&lo, 0, sizeof(lo));
  lo.increment_a_ul_per_l = kUnsetU32;
  lo.increment_b_ul_per_l = kUnsetU32;
  lo.recipe_dose_ul_per_l = kUnsetU32;
  lo.ph_up_pulse_ul = kUnsetU32;
  lo.ph_down_pulse_ul = kUnsetU32;
  lo.manual_max_run_ms = kUnsetU32;
  lo.persistence_s = 0;
  lo.mode = kModeMonitor;
  ByteReader r(in, len);
  const uint16_t version = r.u16();
  if (version < 1 || version > kConfigFormatVersion) return false;
  const bool legacy_format = version < 3;
  const bool pre_book = version < 4;   // one recipe, absolute pH pulses
  legacy.from_format1 = version == 1;
  c.config_revision = r.u32();

  CropProfile &p = c.profile;
  p.revision = r.u16();
  r.str(p.name, sizeof(p.name));
  r.str(p.stage, sizeof(p.stage));
  decodeBand(r, &p.ph);
  if (legacy_format) {
    decodeBand(r, &lo.ec_band);
    lo.baseline_ph_min = r.i32();
    lo.baseline_ph_max = r.i32();
    lo.baseline_ec_max = r.i32();
  } else {
    p.ec_tol.band_low = r.i32();
    p.ec_tol.band_high = r.i32();
    p.ec_tol.warn_low = r.i32();
    p.ec_tol.warn_high = r.i32();
    p.ec_tol.hard_low = r.i32();
    p.ec_tol.hard_high = r.i32();
  }

  RecipeBook &rbook = c.recipes;
  RecipeConfig &rc = rbook.items[0];
  rbook.revision = r.u16();
  rbook.count = 1;
  rbook.selected = 0;
  rbook.next_id = 2;
  rc.id = 1;
  if (legacy_format) {
    char label[kLabelMax];
    r.str(label, sizeof(label));
    r.str(label, sizeof(label));
    r.u32();  // startup_a_ul_per_l
    r.u32();  // startup_b_ul_per_l
    lo.increment_a_ul_per_l = r.u32();
    lo.increment_b_ul_per_l = r.u32();
    rc.b_first = r.u8();
    r.u32();  // max_stage_ul
    lo.inter_stage_mix_s = r.u32();  // the A->B delay is the bottle's own wait now
    r.i32();  // expected_startup_ec_min
    r.i32();  // expected_startup_ec_max
    r.u8();   // feed_enabled
    r.u8();   // feed_calendar
    r.u32();  // feed_interval_min
    for (int i = 0; i < kFeedTimesMax; ++i) r.u16();
    r.u32();  // feed_a_ul_per_l
    r.u32();  // feed_b_ul_per_l
    r.u8();   // feed_max_per_24h
    r.u32();  // feed_grace_min
  } else if (pre_book) {
    r.str(rc.name, sizeof(rc.name));
    rc.phase_count = r.u8();
    rc.ratio_a = r.u16();
    rc.ratio_b = r.u16();
    for (int i = 0; i < kEcPhaseMax; ++i) {
      rc.phases[i].days = r.u16();
      rc.phases[i].target_uscm = r.i32();
      rc.phases[i].ratio_a = r.u16();
      rc.phases[i].ratio_b = r.u16();
    }
    lo.recipe_dose_ul_per_l = r.u32();  // becomes the shared EC amount
    rc.b_first = r.u8();
    lo.inter_stage_mix_s = r.u32();
  } else {
    rbook.count = r.u8();
    rbook.selected = r.u8();
    rbook.next_id = r.u32();
    for (int k = 0; k < kRecipeMax; ++k) decodeRecipe(r, &rbook.items[k]);
  }

  InstallationConfig &inst = c.install;
  inst.revision = r.u16();
  for (int i = 0; i < kPumpCount; ++i) {
    PumpConfig &pc = inst.pumps[i];
    pc.role = r.u8();
    if (!legacy_format) {
      pc.cal_volume_ul = r.u32();
      pc.cal_duration_ms = r.u32();
      pc.cal_legacy = r.u8();
    }
    pc.rate_ul_per_s = r.u32();
    pc.min_pulse_ms = r.u32();
    pc.max_pulse_ms = r.u32();
    if (!pre_book) pc.min_action_ul = r.u32();
    pc.max_action_ul = r.u32();
    pc.max_hour_ul = r.u32();
    pc.max_24h_ul = r.u32();
    pc.max_batch_ul = r.u32();
    if (!pre_book) pc.post_dose_wait_ms = r.u32();
    if (version == 1) legacy.bottle_capacity_ul[i] = r.u32();
    if (legacy_format) {
      char cal_id[kCalIdMax];
      r.str(cal_id, sizeof(cal_id));
    }
  }
  if (pre_book) {
    lo.ph_up_pulse_ul = r.u32();
    lo.ph_down_pulse_ul = r.u32();
    inst.ph_max_pulses_24h = r.u32();
    if (legacy_format) r.u32();  // volume_confirm_max_age_s
    lo.manual_max_run_ms = r.u32();
  } else {
    inst.ec_dose_ul_per_l = r.u32();
    inst.ph_up_ul_per_l = r.u32();
    inst.ph_down_ul_per_l = r.u32();
    inst.ph_max_pulses_24h = r.u32();
    inst.ec_persistence_s = r.u32();
    inst.ph_persistence_s = r.u32();
  }
  inst.ph_min_response_mph = r.i32();
  inst.ec_min_response_uscm = r.i32();
  inst.max_ineffective = r.u8();
  inst.allow_reversal = r.u8();
  inst.circulation_required = r.u8();
  if (version >= 2) {
    inst.inventory_gate = r.u8();
    inst.inventory_checkpoint_s = r.u32();
  }

  CalibrationConfig &cal = c.calib;
  cal.revision = r.u16();
  cal.ph.method = r.u8();
  r.str(cal.ph.cal_id, sizeof(cal.ph.cal_id));
  cal.ph.slope_mph_per_ua = r.f32();
  cal.ph.offset_mph = r.f32();
  cal.ph.p1_ua = r.i32();
  cal.ph.p1_mph = r.i32();
  cal.ph.p2_ua = r.i32();
  cal.ph.p2_mph = r.i32();
  cal.ph.shunt_centiohm = r.u32();
  cal.ph.loop_min_ua = r.i32();
  cal.ph.loop_max_ua = r.i32();
  cal.ph.plaus_min_mph = r.i32();
  cal.ph.plaus_max_mph = r.i32();
  cal.ph.calibrated_utc_ms = r.i64();
  cal.ec.enabled = r.u8();
  cal.ec.method = r.u8();
  r.str(cal.ec.cal_id, sizeof(cal.ec.cal_id));
  cal.ec.slope_uscm_per_mv = r.f32();
  cal.ec.offset_uscm = r.f32();
  cal.ec.p1_mv = r.i32();
  cal.ec.p1_uscm = r.i32();
  cal.ec.p2_mv = r.i32();
  cal.ec.p2_uscm = r.i32();
  cal.ec.basis = r.u8();
  cal.ec.assumed_temp_cc = r.i32();
  cal.ec.alpha_ppm_per_c = r.u32();
  cal.ec.min_valid_mv = r.i32();
  cal.ec.max_valid_mv = r.i32();
  cal.ec.plaus_max_uscm = r.i32();
  cal.ec.calibrated_utc_ms = r.i64();

  TimingConfig &t = c.timing;
  t.revision = r.u16();
  t.acquisition_period_ms = r.u32();
  t.live_period_ms = r.u32();
  t.archive_period_ms = r.u32();
  t.decision_interval_s = r.u32();
  t.persistence_s = r.u32();
  lo.persistence_s = t.persistence_s;
  t.warning_persistence_s = r.u32();
  t.final_mix_s = r.u32();
  t.stable_window_s = r.u32();
  t.min_correction_interval_s = r.u32();
  lo.min_correction_interval_s = t.min_correction_interval_s;
  t.max_settle_s = r.u32();
  t.max_sensor_age_ms = r.u32();
  t.baseline_mix_s = r.u32();
  t.ph_stable_range_mph = r.i32();
  t.ph_stable_slope_mph_per_min = r.i32();
  t.ec_stable_range_uscm = r.i32();
  t.ec_stable_slope_uscm_per_min = r.i32();

  ScheduleConfig &s = c.schedule;
  s.revision = r.u16();
  if (legacy_format) {
    decodeSchedule(r, &lo.circulation);
    decodeSchedule(r, &lo.light1);
    decodeSchedule(r, &lo.light2);
    r.u8();  // circulation_lease
  } else {
    decodeLight(r, &s.light1, pre_book);
    decodeLight(r, &s.light2, pre_book);
    s.circulation_on = r.u8();
  }

  c.control.revision = r.u16();
  if (legacy_format) {
    lo.mode = r.u8();
    if (version >= 2) {
      r.u8();  // schedules_suspended
      r.u8();  // previous_mode
    }
  } else {
    c.control.ec_enabled = r.u8();
    c.control.ph_enabled = r.u8();
    c.control.reservoir_ml = r.u32();
    c.control.mode = r.u8();
  }

  NetworkConfig &n = c.network;
  n.revision = r.u16();
  r.str(n.wifi_ssid, sizeof(n.wifi_ssid));
  r.str(n.hostname, sizeof(n.hostname));
  n.pc_logging_enabled = r.u8();
  r.str(n.mqtt_host, sizeof(n.mqtt_host));
  n.mqtt_port = r.u16();
  n.mqtt_keepalive_s = r.u16();
  n.heartbeat_ms = r.u32();
  if (version == 1) {
    // Retired archive-delivery settings (ACK retry, retry maximum, replay rate).
    r.u32();
    r.u32();
    r.u16();
  }
  r.str(n.ntp_host, sizeof(n.ntp_host));
  r.str(n.tz, sizeof(n.tz));
  n.holdover_ms = r.u32();
  if (version < 5) {
    // Retired: whether to raise the access point on a first boot, and how long
    // to leave it up. Neither is a choice any more. A node with no saved
    // network always serves its access point, a configured one raises it ten
    // seconds after power-on if its network is not usable, and it goes away
    // only once the station has been stable and nobody is using it.
    r.u8();
    r.u32();
  }

  // Format 6: the PHEC instrument. An older bundle keeps the sensor defaults
  // -- wiring and electrode unconfirmed -- so its first boot after the
  // migration requires commissioning, and its analog calibration stays an
  // archive that nothing reads.
  legacy.before_phec = version < kConfigFormatPhec;
  if (version >= kConfigFormatPhec) {
    SensorConfig &sn = c.sensor;
    sn.revision = r.u16();
    sn.transceiver = r.u8();
    sn.tx_pin = r.u8();
    sn.rx_pin = r.u8();
    sn.de_pin = r.u8();
    sn.de_active_high = r.u8();
    sn.electrode = r.u8();
    sn.extended_address = r.u8();
    sn.parity_capability = r.u8();
    r.str(sn.instrument_label, sizeof(sn.instrument_label));
    sn.poll_period_ms = r.u32();
    sn.response_timeout_ms = r.u32();
    sn.read_retries = r.u8();
    sn.freshness_ms = r.u32();
    sn.fail_cycles = r.u8();
    sn.ready_polls = r.u8();
    sn.settle_s = r.u32();
    sn.median_window = r.u8();
    sn.ui_smoothing_ms = r.u32();
    sn.cal_reminder_days = r.u32();
    sn.cal_window_s = r.u32();
    sn.cal_min_samples = r.u16();
    sn.cal_ph_p2p_mph = r.i32();
    sn.cal_temp_p2p_cc = r.i32();
    sn.cal_ph_verify_mph = r.i32();
    sn.cal_ec_immersion_s = r.u32();
    sn.cal_exit_settle_s = r.u32();
    inst.legacy_ph_up_pulse_ul = r.u32();
    inst.legacy_ph_down_pulse_ul = r.u32();
    s.legacy_circ_scheduled = r.u8();
    s.legacy_circ_on_min = r.u16();
    s.legacy_circ_off_min = r.u16();
  }
  // Format 7: the access point's name. An older bundle keeps the default (empty:
  // the MAC-derived name it already served).
  if (version >= 7) r.str(n.ap_ssid, sizeof(n.ap_ssid));
  // Format 9: the RTC setting and the two tanks. An older bundle keeps the
  // defaults: RTC detected if present, both tanks manual, the solution tank's
  // manual volume being the reservoir volume it already stored.
  if (version >= kConfigFormatTanks) {
    n.rtc_enabled = r.u8();
    decodeTankSet(r, &c.tanks);
    for (int i = 0; i < kPumpCount; ++i) {
      c.install.pumps[i].cal_method = r.u8();
      c.install.pumps[i].cal_utc_ms = r.i64();
    }
  }
  // Format 10: the display name and location. An older bundle keeps both
  // unset (the defaults): the unit shows its MAC-derived name.
  if (version >= kConfigFormatIdentity) {
    r.str(n.machine_name, sizeof(n.machine_name));
    r.str(n.location, sizeof(n.location));
  }
  // Format 11: the wiring of the two light relays. An older bundle reads both
  // as wired (the defaults), which is what every machine did before.
  if (version >= kConfigFormatLightWiring) {
    s.light1.unwired = r.u8();
    s.light2.unwired = r.u8();
  }

  if (!r.atEnd()) return false;
  if (legacy_format) migrateLegacy(&c, lo);
  if (pre_book) migrateToRecipeBook(&c, lo);
  if (c.recipes.count < 1) c.recipes.count = 1;
  if (c.recipes.selected >= c.recipes.count) c.recipes.selected = 0;
  for (int i = 0; i < kPumpCount; ++i) computePumpRate(&c.install.pumps[i]);
  controlDeriveMode(&c.control);
  *out = c;
  if (extras != NULL) *extras = legacy;
  return true;
}

size_t encodeSecrets(const SecretConfig &s, uint8_t *out, size_t cap) {
  ByteWriter w(out, cap);
  w.u16(kSecretFormatVersion);
  w.str(s.wifi_password, sizeof(s.wifi_password));
  w.str(s.mqtt_user, sizeof(s.mqtt_user));
  w.str(s.mqtt_password, sizeof(s.mqtt_password));
  w.str(s.ota_password, sizeof(s.ota_password));
  w.bytes(s.op_salt, sizeof(s.op_salt));
  w.bytes(s.op_hash, sizeof(s.op_hash));
  w.u32(s.op_iterations);
  w.str(s.ap_password, sizeof(s.ap_password));
  return w.ok ? w.at : 0;
}

bool decodeSecrets(const uint8_t *in, size_t len, SecretConfig *out) {
  SecretConfig s;
  secretDefaults(&s);
  ByteReader r(in, len);
  if (r.u16() != kSecretFormatVersion) return false;
  r.str(s.wifi_password, sizeof(s.wifi_password));
  r.str(s.mqtt_user, sizeof(s.mqtt_user));
  r.str(s.mqtt_password, sizeof(s.mqtt_password));
  r.str(s.ota_password, sizeof(s.ota_password));
  r.bytes(s.op_salt, sizeof(s.op_salt));
  r.bytes(s.op_hash, sizeof(s.op_hash));
  s.op_iterations = r.u32();
  // An older firmware wrote the same format without the trailing access-point
  // key. That blob is complete as it stands: the key stays empty and the node
  // derives its documented default, while the Wi-Fi, MQTT, OTA and operator
  // secrets before it are kept.
  if (r.ok && r.atEnd()) {
    *out = s;
    return true;
  }
  r.str(s.ap_password, sizeof(s.ap_password));
  if (!r.atEnd()) return false;
  *out = s;
  return true;
}

// ===========================================================================
//  Redacted JSON
// ===========================================================================
SecretPresence secretPresence(const SecretConfig &s) {
  SecretPresence p;
  p.wifi_password = s.wifi_password[0] != '\0';
  p.mqtt_user = s.mqtt_user[0] != '\0';
  p.mqtt_password = s.mqtt_password[0] != '\0';
  p.ota_password = s.ota_password[0] != '\0';
  p.operator_password = s.op_iterations != 0;
  p.ap_password = s.ap_password[0] != '\0';
  return p;
}

void writeTimeOfDay(JsonWriter &w, const char *key, uint16_t minutes) {
  w.key(key);
  if (minutes >= 1440) {
    w.valueNull();
    return;
  }
  char tmp[12];
  snprintf(tmp, sizeof(tmp), "%02u:%02u", (unsigned)(minutes / 60), (unsigned)(minutes % 60));
  w.valueStr(tmp);
}

void writeProfileJson(JsonWriter &w, const CropProfile &p) {
  w.beginObject();
  w.kvI64("revision", p.revision);
  w.kvStr("name", p.name);
  w.kvStr("stage", p.stage);
  writeBand(w, "ph", p.ph, 3);
  // What the operator edits: the two pH boundaries. No correction aims at a
  // midpoint, so no setpoint is published as an objective.
  w.kvFixedI32OrNull("ph_min", p.ph.band_low, 3);
  w.kvFixedI32OrNull("ph_max", p.ph.band_high, 3);
  w.key("ec_tolerance_ms_cm");
  w.beginObject();
  w.kvFixedI32OrNull("band_low", p.ec_tol.band_low, 3);
  w.kvFixedI32OrNull("band_high", p.ec_tol.band_high, 3);
  w.kvFixedI32OrNull("warn_low", p.ec_tol.warn_low, 3);
  w.kvFixedI32OrNull("warn_high", p.ec_tol.warn_high, 3);
  w.kvFixedI32OrNull("hard_low", p.ec_tol.hard_low, 3);
  w.kvFixedI32OrNull("hard_high", p.ec_tol.hard_high, 3);
  w.endObject();
  w.kvStr("threshold_semantics", "working band inclusive; warning and hard bounds strict");
  w.endObject();
}

void writeOneRecipeJson(JsonWriter &w, const RecipeConfig &r) {
  w.beginObject();
  w.kvU64("id", r.id);
  w.kvStr("name", r.name);
  w.kvI64("ratio_a", r.ratio_a);
  w.kvI64("ratio_b", r.ratio_b);
  w.key("phases");
  w.beginArray();
  uint32_t start_day = 0;
  for (uint8_t i = 0; i < r.phase_count && i < kEcPhaseMax; ++i) {
    const EcPhase &ph = r.phases[i];
    uint32_t ea = 0, eb = 0;
    const bool has_ratio = recipeRatio(r, i, &ea, &eb);
    w.beginObject();
    w.kvI64("index", i);
    w.kvI64("days", ph.days);
    w.kvFixedI32OrNull("target_ms_cm", ph.target_uscm, 3);
    // 0:0 means "inherit"; the effective pair is published so the page never
    // has to reproduce the inheritance rule.
    w.kvI64("ratio_a", ph.ratio_a);
    w.kvI64("ratio_b", ph.ratio_b);
    w.kvBool("ratio_inherited", ph.ratio_a == 0 && ph.ratio_b == 0);
    w.kvI64("effective_ratio_a", has_ratio ? (int64_t)ea : 0);
    w.kvI64("effective_ratio_b", has_ratio ? (int64_t)eb : 0);
    w.kvI64("start_day", start_day);
    start_day += ph.days;
    w.kvI64("end_day", start_day);
    w.endObject();
  }
  w.endArray();
  w.kvI64("total_days", start_day);
  w.kvStr("order", r.b_first ? "b_then_a" : "a_then_b");
  w.kvStr("ratio_semantics", "relative parts of delivered nutrient volume, not run times");
  w.endObject();
}

void writeRecipeJson(JsonWriter &w, const RecipeBook &b) {
  w.beginObject();
  w.kvI64("revision", b.revision);
  w.kvI64("max", kRecipeMax);
  w.kvI64("selected", b.selected);
  w.kvU64("selected_id", recipeSelected(b).id);
  // How much is delivered per correction is NOT here: it is one shared amount
  // per litre on the installation, edited from the A or B bottle.
  w.kvStr("dose_strength", "installation.ec_dose_ml_per_l");
  w.kvStr("selection_scope", "next_session");
  w.key("recipes");
  w.beginArray();
  for (uint8_t i = 0; i < b.count && i < kRecipeMax; ++i) writeOneRecipeJson(w, b.items[i]);
  w.endArray();
  w.endObject();
}

void writeInstallationJson(JsonWriter &w, const InstallationConfig &in) {
  w.beginObject();
  w.kvI64("revision", in.revision);
  w.key("pumps");
  w.beginArray();
  for (int i = 0; i < kPumpCount; ++i) {
    const PumpConfig &p = in.pumps[i];
    char inst[8];
    snprintf(inst, sizeof(inst), "pump-%d", i + 1);
    w.beginObject();
    w.kvStr("instance", inst);
    w.kvStr("role", pumpRoleName(p.role));
    w.kvFixedU32OrNull("cal_volume_ml", p.cal_volume_ul, 3);
    w.kvFixedU32OrNull("cal_duration_s", p.cal_duration_ms, 3);
    w.kvBool("cal_from_legacy_rate", p.cal_legacy != 0);
    w.kvStr("cal_method", pumpCalMethodName(p.cal_method));
    w.kvI64OrNull("cal_utc_ms", p.cal_utc_ms);
    w.kvFixedU32OrNull("rate_ml_per_s", p.rate_ul_per_s, 3);
    w.kvU32OrNull("min_pulse_ms", p.min_pulse_ms);
    w.kvU32OrNull("max_pulse_ms", p.max_pulse_ms);
    w.kvFixedU32OrNull("min_action_ml", p.min_action_ul, 3);
    w.kvFixedU32OrNull("max_action_ml", p.max_action_ul, 3);
    w.kvFixedU32OrNull("max_hour_ml", p.max_hour_ul, 3);
    w.kvFixedU32OrNull("max_24h_ml", p.max_24h_ul, 3);
    w.kvFixedU32OrNull("max_batch_ml", p.max_batch_ul, 3);
    // Seconds on the wire; the page shows the minutes the operator typed.
    w.kvFixedU32OrNull("post_dose_wait_s", p.post_dose_wait_ms, 3);
    w.kvStr("loop", pumpLoopForRole(p.role) == kPumpLoopEc ? "ec"
                    : pumpLoopForRole(p.role) == kPumpLoopPh ? "ph" : "none");
    w.endObject();
  }
  w.endArray();
  w.kvFixedU32OrNull("ec_dose_ml_per_l", in.ec_dose_ul_per_l, 3);
  w.kvFixedU32OrNull("ph_up_ml_per_l", in.ph_up_ul_per_l, 3);
  w.kvFixedU32OrNull("ph_down_ml_per_l", in.ph_down_ul_per_l, 3);
  w.kvU32OrNull("ph_max_pulses_24h", in.ph_max_pulses_24h);
  w.kvU64("ec_persistence_s", in.ec_persistence_s);
  w.kvU64("ph_persistence_s", in.ph_persistence_s);
  w.kvFixedI32OrNull("ph_min_response", in.ph_min_response_mph, 3);
  w.kvFixedI32OrNull("ec_min_response_ms_cm", in.ec_min_response_uscm, 3);
  w.kvI64("max_ineffective", in.max_ineffective);
  w.kvBool("allow_reversal", in.allow_reversal != 0);
  w.kvBool("circulation_required", in.circulation_required != 0);
  w.kvStr("inventory_gate", inventoryGateName(in.inventory_gate));
  w.kvI64("inventory_checkpoint_s", in.inventory_checkpoint_s);
  w.kvI64("hardware_max_run_ms", kHardMaxPumpRunMs);
  // Reference only, never dosed from: an older firmware's absolute pH volume
  // waiting for the operator to enter the per-litre amount.
  w.kvFixedU32OrNull("legacy_ph_up_ml_per_correction", in.legacy_ph_up_pulse_ul, 3);
  w.kvFixedU32OrNull("legacy_ph_down_ml_per_correction", in.legacy_ph_down_pulse_ul, 3);
  w.endObject();
}

void writeCalibrationJson(JsonWriter &w, const CalibrationConfig &c) {
  static const char *kPhMethods[] = {"none", "two_point_current", "transmitter_range"};
  static const char *kEcMethods[] = {"none", "two_point_mv", "one_point_mv"};
  w.beginObject();
  w.kvI64("revision", c.revision);

  const PhCalibration &ph = c.ph;
  w.key("ph");
  w.beginObject();
  w.kvStr("method", ph.method <= 2 ? kPhMethods[ph.method] : "unknown");
  w.kvStrOrNull("calibration_id", ph.cal_id);
  w.key("point1");
  w.beginObject();
  w.kvFixedI32OrNull("current_ma", ph.p1_ua, 3);
  w.kvFixedI32OrNull("ph", ph.p1_mph, 3);
  w.endObject();
  w.key("point2");
  w.beginObject();
  w.kvFixedI32OrNull("current_ma", ph.p2_ua, 3);
  w.kvFixedI32OrNull("ph", ph.p2_mph, 3);
  w.endObject();
  // slope stored as milli-pH per microamp == pH per milliamp
  writeFloatOrNull(w, "slope_ph_per_ma", ph.slope_mph_per_ua, ph.method != kPhCalNone, 6);
  writeFloatOrNull(w, "offset_ph", ph.offset_mph / 1000.0f, ph.method != kPhCalNone, 6);
  w.kvFixed("shunt_ohm", ph.shunt_centiohm, 2);
  w.kvFixed("loop_min_ma", ph.loop_min_ua, 3);
  w.kvFixed("loop_max_ma", ph.loop_max_ua, 3);
  w.kvFixed("plausible_min", ph.plaus_min_mph, 3);
  w.kvFixed("plausible_max", ph.plaus_max_mph, 3);
  w.kvI64OrNull("calibrated_utc_ms", ph.calibrated_utc_ms);
  w.endObject();

  const EcCalibration &ec = c.ec;
  w.key("ec");
  w.beginObject();
  w.kvBool("enabled", ec.enabled != 0);
  w.kvStr("method", ec.method <= 2 ? kEcMethods[ec.method] : "unknown");
  w.kvStrOrNull("calibration_id", ec.cal_id);
  w.key("point1");
  w.beginObject();
  w.kvI32OrNull("adc_mv", ec.p1_mv);
  w.kvFixedI32OrNull("ec_ms_cm", ec.p1_uscm, 3);
  w.endObject();
  w.key("point2");
  w.beginObject();
  w.kvI32OrNull("adc_mv", ec.p2_mv);
  w.kvFixedI32OrNull("ec_ms_cm", ec.p2_uscm, 3);
  w.endObject();
  writeFloatOrNull(w, "slope_ms_cm_per_mv", ec.slope_uscm_per_mv / 1000.0f, ec.method != kEcCalNone, 6);
  writeFloatOrNull(w, "offset_ms_cm", ec.offset_uscm / 1000.0f, ec.method != kEcCalNone, 6);
  w.kvStr("basis", ecBasisName(ec.basis));
  w.kvFixedI32OrNull("assumed_temperature_c", ec.assumed_temp_cc, 2);
  w.kvFixed("alpha_percent_per_c", ec.alpha_ppm_per_c / 10, 3);
  w.kvI64("measurable_min_mv", ec.min_valid_mv);
  w.kvI64("measurable_max_mv", ec.max_valid_mv);
  w.kvFixed("plausible_max_ms_cm", ec.plaus_max_uscm, 3);
  w.kvI64OrNull("calibrated_utc_ms", ec.calibrated_utc_ms);
  w.endObject();
  w.endObject();
}

void writeTimingJson(JsonWriter &w, const TimingConfig &t) {
  w.beginObject();
  w.kvI64("revision", t.revision);
  w.kvI64("acquisition_period_ms", t.acquisition_period_ms);
  w.kvI64("live_period_ms", t.live_period_ms);
  w.kvI64("archive_period_ms", t.archive_period_ms);
  w.kvI64("decision_interval_s", t.decision_interval_s);
  w.kvI64("persistence_s", t.persistence_s);
  w.kvI64("warning_persistence_s", t.warning_persistence_s);
  w.kvI64("final_mix_s", t.final_mix_s);
  w.kvI64("stable_window_s", t.stable_window_s);
  w.kvI64("min_correction_interval_s", t.min_correction_interval_s);
  w.kvI64("max_settle_s", t.max_settle_s);
  w.kvI64("max_sensor_age_ms", t.max_sensor_age_ms);
  w.kvI64("baseline_mix_s", t.baseline_mix_s);
  w.kvFixed("ph_stable_range", t.ph_stable_range_mph, 3);
  w.kvFixed("ph_stable_slope_per_min", t.ph_stable_slope_mph_per_min, 3);
  w.kvFixed("ec_stable_range_ms_cm", t.ec_stable_range_uscm, 3);
  w.kvFixed("ec_stable_slope_ms_cm_per_min", t.ec_stable_slope_uscm_per_min, 3);
  w.endObject();
}

void writeLightJson(JsonWriter &w, const char *key, const LightConfig &l) {
  w.key(key);
  w.beginObject();
  writeTimeOfDay(w, "on", l.on_min);
  writeTimeOfDay(w, "off", l.off_min);
  w.kvBool("scheduled", l.on_min != kUnsetU16 && l.off_min != kUnsetU16 && l.on_min != l.off_min);
  w.kvStr("override", lightOverrideName(l.override_mode));
  // An override holds until the schedule is applied again: there is no expiry
  // time to publish, and none is invented.
  w.kvStr("override_scope", "until_schedule_applied");
  // Whether a relay is wired to this output on this machine.
  w.kvBool("connected", l.unwired == 0);
  w.endObject();
}

void writeScheduleJson(JsonWriter &w, const ScheduleConfig &s) {
  w.beginObject();
  w.kvI64("revision", s.revision);
  writeLightJson(w, "light1", s.light1);
  writeLightJson(w, "light2", s.light2);
  w.kvBool("circulation_on", s.circulation_on != 0);
  // An older firmware's circulation schedule, kept until the operator chooses.
  w.key("legacy_circulation");
  if (s.legacy_circ_scheduled) {
    w.beginObject();
    writeTimeOfDay(w, "on", s.legacy_circ_on_min);
    writeTimeOfDay(w, "off", s.legacy_circ_off_min);
    w.endObject();
  } else {
    w.valueNull();
  }
  w.kvStr("semantics", "ON inclusive, OFF exclusive; an override lasts until the next boundary");
  w.endObject();
}

void writeControlJson(JsonWriter &w, const ControlConfig &c) {
  w.beginObject();
  w.kvI64("revision", c.revision);
  w.kvBool("ec_enabled", c.ec_enabled != 0);
  w.kvBool("ph_enabled", c.ph_enabled != 0);
  w.kvFixedU32OrNull("reservoir_l", c.reservoir_ml, 3);
  w.kvStr("mode", controlModeName(c.mode));
  w.endObject();
}

void writeNetworkJson(JsonWriter &w, const NetworkConfig &n, const SecretPresence &sp) {
  w.beginObject();
  w.kvI64("revision", n.revision);
  w.kvStr("wifi_ssid", n.wifi_ssid);
  w.kvBool("wifi_password_set", sp.wifi_password);
  w.kvStr("hostname", n.hostname);
  w.kvBool("pc_logging_enabled", n.pc_logging_enabled != 0);
  w.kvStr("mqtt_host", n.mqtt_host);
  w.kvI64("mqtt_port", n.mqtt_port);
  w.kvI64("mqtt_keepalive_s", n.mqtt_keepalive_s);
  w.kvBool("mqtt_user_set", sp.mqtt_user);
  w.kvBool("mqtt_password_set", sp.mqtt_password);
  w.kvI64("heartbeat_s", n.heartbeat_ms / 1000);
  w.kvStr("delivery_mode", "live_only");
  w.kvStr("ntp_host", n.ntp_host);
  w.kvStr("timezone", n.tz);
  w.kvI64("holdover_min", n.holdover_ms / 60000);
  w.kvStr("ap_ssid", n.ap_ssid);
  w.kvBool("rtc_enabled", n.rtc_enabled != 0);
  w.kvStr("machine_name", n.machine_name);
  w.kvStr("location", n.location);
  w.kvBool("ota_password_set", sp.ota_password);
  w.kvBool("operator_password_set", sp.operator_password);
  w.endObject();
}

// The local sensor object. Only the editable fields are named here; observed
// instrument registers and the serial tuple are published by the bus worker.
void writeSensorJson(JsonWriter &w, const SensorConfig &s) {
  w.beginObject();
  w.kvI64("revision", s.revision);
  w.kvStr("transceiver", transceiverProfileName(s.transceiver));
  w.kvI64("tx_pin", s.tx_pin);
  w.kvI64("rx_pin", s.rx_pin);
  w.key("de_pin");
  if (s.de_pin != kSensorNoPin) {
    w.valueI64(s.de_pin);
  } else {
    w.valueNull();
  }
  w.kvBool("de_active_high", s.de_active_high != 0);
  w.kvStr("electrode", electrodeProfileName(s.electrode));
  w.kvBool("extended_address", s.extended_address != 0);
  w.kvBool("parity_capability", s.parity_capability != 0);
  w.kvStr("instrument_label", s.instrument_label);
  w.kvI64("poll_period_ms", s.poll_period_ms);
  w.kvI64("response_timeout_ms", s.response_timeout_ms);
  w.kvI64("read_retries", s.read_retries);
  w.kvI64("freshness_ms", s.freshness_ms);
  w.kvI64("fail_cycles", s.fail_cycles);
  w.kvI64("ready_polls", s.ready_polls);
  w.kvI64("settle_s", s.settle_s);
  w.kvI64("median_window", s.median_window);
  w.kvI64("ui_smoothing_ms", s.ui_smoothing_ms);
  w.kvI64("cal_reminder_days", s.cal_reminder_days);
  w.kvI64("cal_window_s", s.cal_window_s);
  w.kvI64("cal_min_samples", s.cal_min_samples);
  w.kvFixed("cal_ph_p2p", s.cal_ph_p2p_mph, 3);
  w.kvFixed("cal_temp_p2p_c", s.cal_temp_p2p_cc, 2);
  w.kvFixed("cal_ph_verify", s.cal_ph_verify_mph, 3);
  w.kvI64("cal_ec_immersion_s", s.cal_ec_immersion_s);
  w.kvI64("cal_exit_settle_s", s.cal_exit_settle_s);
  w.endObject();
}

void writeObjectJson(JsonWriter &w, const ConfigBundle &c, uint8_t object, const SecretPresence &sp) {
  switch (object) {
  case kObjProfile: writeProfileJson(w, c.profile); break;
  case kObjRecipe: writeRecipeJson(w, c.recipes); break;
  case kObjInstallation: writeInstallationJson(w, c.install); break;
  case kObjCalibration: writeCalibrationJson(w, c.calib); break;
  case kObjTiming: writeTimingJson(w, c.timing); break;
  case kObjSchedule: writeScheduleJson(w, c.schedule); break;
  case kObjControl: writeControlJson(w, c.control); break;
  case kObjNetwork: writeNetworkJson(w, c.network, sp); break;
  case kObjSensor: writeSensorJson(w, c.sensor); break;
  case kObjTanks: writeTanksJson(w, c); break;
  default: w.valueNull(); break;
  }
}

void writeTanksJson(JsonWriter &w, const ConfigBundle &c) { writeTankSetJson(w, c.tanks, c.control.reservoir_ml); }

uint16_t objectRevision(const ConfigBundle &c, uint8_t object) {
  switch (object) {
  case kObjProfile: return c.profile.revision;
  case kObjRecipe: return c.recipes.revision;
  case kObjInstallation: return c.install.revision;
  case kObjCalibration: return c.calib.revision;
  case kObjTiming: return c.timing.revision;
  case kObjSchedule: return c.schedule.revision;
  case kObjControl: return c.control.revision;
  case kObjNetwork: return c.network.revision;
  case kObjSensor: return c.sensor.revision;
  case kObjTanks: return c.tanks.revision;
  default: return 0;
  }
}

}  // namespace hc
