#include "web_json.h"

#include <esp_timer.h>

#include <cstdio>
#include <cstring>

#include "app_config.h"
#include "config_store.h"
#include "control_service.h"
#include "hardware_profile.h"
#include "hc_inventory.h"
#include "hc_json_writer.h"
#include "hc_live.h"
#include "hc_outputs.h"
#include "hc_phec.h"
#include "hc_records.h"
#include "ledger_store.h"
#include "maintenance_service.h"
#include "node_identity.h"

namespace web {
namespace {

const char *const kOutputLabels[hc::kOutputCount] = {
    "Pompe P1 — GPIO4",     "Pompe P2 — GPIO2",   "Pompe P3 — GPIO15",  "Pompe P4 — GPIO16",
    "Circulation — GPIO25", "Lumière 1 — GPIO26", "Lumière 2 — GPIO27", "Sortie MOSFET libre — GPIO17 (non connectée)"};

const char *outputKind(uint8_t ch) {
  if (ch < 4) return "pump";
  if (ch == hc::kOutCirculation) return "circulation";
  if (ch == hc::kOutSpare) return "spare";
  return "light";
}

void writeBits(hc::JsonWriter &w, const char *key, uint32_t bits, const char *(*namer)(uint32_t)) {
  w.key(key);
  w.beginArray();
  for (int i = 0; i < 32; ++i) {
    if (bits & (1u << i)) w.valueStr(namer(1u << i));
  }
  w.endArray();
}

// One channel of the newest PHEC frame. "value" is the MEASURED value (the
// graph and the reading cards use it); the control median is published apart
// under sensors.control. A value older than the freshness limit is marked
// stale, never presented as live; an unusable one is null, never zero.
void writePhecChannel(hc::JsonWriter &w, const char *key, const PhecSnap &p, uint8_t ch, uint64_t now,
                      uint8_t decimals, const char *unit) {
  const bool have = p.seq != 0 && p.value[ch] != hc::kUnsetI32;
  const uint32_t age = p.rx_mono_us != 0 && now > p.rx_mono_us ? (uint32_t)((now - p.rx_mono_us) / 1000ull) : 0u;
  const bool fresh = p.seq != 0 && age <= p.freshness_ms;
  w.key(key);
  w.beginObject();
  w.kvFixedI32OrNull("value", have ? p.value[ch] : hc::kUnsetI32, decimals);
  w.kvStr("unit", unit);
  w.kvStr("quality", hc::channelQualityName(p.seq == 0 ? (uint8_t)hc::kQualNotAcquired
                                            : (have && !fresh ? (uint8_t)hc::kQualStale : p.quality[ch])));
  w.kvBool("valid", have && fresh);
  w.kvU32OrNull("age_ms", p.seq != 0 ? age : hc::kUnsetU32);
  w.key("mono_s");
  if (p.rx_mono_us != 0) {
    w.valueFixed((int64_t)(p.rx_mono_us / 1000ull), 3);
  } else {
    w.valueNull();
  }
  w.kvFixedI32OrNull("decoded", p.seq != 0 ? p.decoded[ch] : hc::kUnsetI32, decimals);
  w.key("raw");
  if (p.seq != 0) {
    w.valueU64(p.raw[ch]);
  } else {
    w.valueNull();
  }
  if (ch == hc::kPhecEc) {
    w.kvFixedI32OrNull("us_cm", have ? p.value[ch] : hc::kUnsetI32, 2);
    w.kvBool("at_full_scale", p.saturated);
    // Display resolution of the confirmed electrode: K = 0.1 needs five
    // decimals of mS/cm, the others three.
    w.kvI64("decimals", p.profile == hc::kElectrodeK0_1 ? 5 : 3);
    w.kvStr("compensation", "sensor_reported_not_documented");
  }
  w.endObject();
}

// Dosing runs in the maintenance phase; every other phase is stopped, held or
// under maintenance.
bool dosingRunning(const hc::EngineStatus &st) {
  return st.batch_active && st.phase == hc::kPhaseMaintenance;
}

}  // namespace

const char *outputLabel(uint8_t channel) { return channel < hc::kOutputCount ? kOutputLabels[channel] : "?"; }

// One regulation loop, exactly as the overview needs to present it.
void writeLoop(hc::JsonWriter &w, const char *key, const hc::LoopStatus &l, uint8_t dec) {
  w.key(key);
  w.beginObject();
  w.kvBool("enabled", l.enabled);
  w.kvBool("regulating", l.regulating);
  w.kvStr("blocked", hc::loopBlockName(l.blocked));
  w.kvFixedI32OrNull("band_low", l.band_low, dec);
  w.kvFixedI32OrNull("band_high", l.band_high, dec);
  // pH has no target: no correction chases the middle of its band.
  w.kvFixedI32OrNull("target", l.target, dec);
  // The PHEC readiness of this loop, reported even when it is not the block.
  w.kvStr("sensor_gate", hc::sensorGateName(l.sensor_gate));
  w.endObject();
}

size_t buildLive(const SharedState &s, const hc::ConfigBundle &cfg, char *out, size_t cap) {
  const uint64_t now = (uint64_t)esp_timer_get_time();
  const hc::EngineStatus &st = s.ctl.st;
  const ActuatorSnap &a = s.act;
  hc::JsonWriter w(out, cap);
  w.beginObject();
  w.kvStr("type", "live");
  w.kvI64("api_version", 2);

  w.key("node");
  w.beginObject();
  w.kvStr("node_id", g_identity.node_id);
  // The machine's identity (21-Nov brief). device_id IS node_id: the factory
  // station MAC read from eFuse, the canonical key everywhere (MQTT topics,
  // PC records, this page). short_id is a visual aid only. The display name
  // and location are labels the operator may change; they never identify.
  {
    char shown[hc::kMachineNameMax + 8];
    hc::machineDisplayName(cfg.network, g_identity.mac_hex, shown, sizeof(shown));
    char mac[18];
    snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x", g_identity.mac[0], g_identity.mac[1],
             g_identity.mac[2], g_identity.mac[3], g_identity.mac[4], g_identity.mac[5]);
    w.kvStr("device_id", g_identity.node_id);
    w.kvStr("short_id", g_identity.mac_hex + 6);
    w.kvStr("mac", mac);
    w.kvStr("machine_name", shown);
    w.kvBool("machine_name_set", cfg.network.machine_name[0] != '\0');
    w.kvStr("location", cfg.network.location);
  }
  w.kvStr("boot_id", g_identity.boot_id_hex);
  w.kvStr("hostname", s.net.hostname[0] ? s.net.hostname : cfg.network.hostname);
  w.kvStr("firmware_version", app::kFirmwareVersion);
  w.kvStr("build_id", app::kBuildId);
  w.kvU64("ui_contract", app::kUiContract);
  w.kvBool("simulated", app::kSimulation);
  w.kvFixed("uptime_s", (int64_t)(now / 1000ull), 3);
  w.kvStr("payload_schema", hc::kPayloadSchema);
  w.kvStr("delivery_mode", hc::kDeliveryMode);
  w.endObject();

  // The effective live cadence, published so the page derives its polling and
  // its freshness watchdog from the node's real setting instead of a constant
  // of its own. configured_period_ms is what timing.live_period_ms holds;
  // period_ms is that value clamped to the supported range and actually used.
  w.key("live");
  w.beginObject();
  w.kvU64("period_ms", app::livePeriodMs(cfg.timing.live_period_ms));
  w.kvU64("configured_period_ms", cfg.timing.live_period_ms);
  w.kvU64("min_period_ms", app::kLivePeriodMinMs);
  w.kvU64("max_period_ms", app::kLivePeriodMaxMs);
  w.kvU64("acquisition_period_ms", cfg.sensor.poll_period_ms);
  w.kvU64("max_sensor_age_ms", cfg.sensor.freshness_ms);
  // A 1 s heartbeat ({"type":"hb"}) runs between full documents, during a
  // sensor outage too; it never advances a measurement.
  w.kvU64("heartbeat_ms", 1000);
  w.kvStr("history", "browser_ram_one_hour_maximum");
  w.endObject();

  w.key("time");
  w.beginObject();
  w.kvStr("quality", hc::timeQualityName(s.time.quality));
  w.kvI64OrNull("utc_ms", s.time.quality != hc::kTimeUnsynced ? s.time.utc_ms : hc::kNullI64);
  w.kvStrOrNull("local_time", s.time.local_time);
  w.kvBool("calendar_valid", s.time.calendar_valid);
  w.kvU32OrNull("sync_age_ms", s.time.quality != hc::kTimeUnsynced ? s.time.sync_age_ms : hc::kUnsetU32);
  w.kvStrOrNull("source", s.time.source);
  // Where the current clock came from. Losing synchronization changes the
  // QUALITY to holdover -- locally maintained -- not the source, and not the
  // clock's usability.
  w.kvStr("source_kind", hc::timeSourceName(s.time.source_kind));
  w.kvStr("timezone", cfg.network.tz);
  w.kvStr("ntp_host", cfg.network.ntp_host);
  // The optional DS3231 (format 9). "valid" is the module's own evidence
  // (oscillator-stop flag clear, fields decode): there is no battery gauge,
  // and none is invented.
  {
    const RtcSnap &r = s.periph.rtc;
    w.key("rtc");
    w.beginObject();
    w.kvBool("enabled", r.enabled);
    w.kvBool("bus_ok", s.periph.bus_started);
    w.kvStrOrNull("bus_error", s.periph.bus_error);
    w.kvBool("probed", r.probed);
    w.kvBool("present", r.present);
    w.kvBool("valid", r.valid);
    w.kvBool("oscillator_stopped", r.osf);
    w.kvI64OrNull("module_utc_ms", r.utc_ms);
    w.kvU32OrNull("read_age_s", r.read_mono_us != 0 && now > r.read_mono_us
                                    ? (uint32_t)((now - r.read_mono_us) / 1000000ull) : hc::kUnsetU32);
    w.kvI64OrNull("drift_ms", r.drift_ms);
    w.kvBool("used_at_boot", r.used_at_boot);
    w.kvU32OrNull("written_age_s", r.write_mono_us != 0 && now > r.write_mono_us
                                       ? (uint32_t)((now - r.write_mono_us) / 1000000ull) : hc::kUnsetU32);
    w.kvBool("last_write_ok", r.write_ok);
    w.kvU64("writes", r.writes);
    w.kvStrOrNull("error", r.error);
    w.endObject();
  }
  w.endObject();

  // The two reservoirs (format 9): the nutrient solution, whose volume is the
  // ONLY one dosing uses, and the water reserve. Raw, filtered and last-valid
  // values stay distinct; an extrapolated or stale volume is shown for what
  // it is and is never "usable".
  w.key("tanks");
  w.beginArray();
  for (uint8_t i = 0; i < hc::kTankCount; ++i) {
    const TankSnap &t = s.periph.tank[i];
    const hc::TankConfig &tc = cfg.tanks.tank[i];
    w.beginObject();
    w.kvStr("id", hc::tankIdName(i));
    w.kvStr("name", tc.name);
    w.kvStr("source", hc::tankSourceName(tc.source));
    w.kvStr("state", hc::tankStateName(t.tanks_revision == cfg.tanks.revision ? t.r.state : (uint8_t)hc::kTankNotStarted));
    w.kvFixedU32OrNull("volume_l", t.r.volume_ml, 3);
    w.kvFixedU32OrNull("capacity_l", tc.capacity_ml, 3);
    if (hc::isSetU32(t.r.volume_ml) && hc::isSetU32(tc.capacity_ml) && tc.capacity_ml > 0) {
      w.kvFixed("percent", (int64_t)(((uint64_t)t.r.volume_ml * 1000ull + tc.capacity_ml / 2) / tc.capacity_ml), 1);
    } else {
      w.kvNull("percent");
    }
    w.kvBool("usable", t.r.usable);
    w.kvBool("extrapolated", t.r.extrapolated);
    if (t.r.filtered_mm != hc::kUnsetU16) w.kvU64("filtered_mm", t.r.filtered_mm);
    else w.kvNull("filtered_mm");
    if (t.r.filtered_mm != hc::kUnsetU16) w.kvU64("spread_mm", t.r.spread_mm);
    else w.kvNull("spread_mm");
    if (t.r.raw_mm != hc::kUnsetU16) w.kvU64("raw_mm", t.r.raw_mm);
    else w.kvNull("raw_mm");
    w.kvBool("raw_valid", t.r.raw_valid != 0);
    w.kvU64("samples", t.r.samples);
    w.kvU64("window", tc.median_window);
    w.kvBool("stable", t.r.filtered_mm != hc::kUnsetU16 && t.r.samples >= tc.median_window &&
                           t.r.spread_mm <= tc.stable_mm);
    w.kvU32OrNull("age_ms", t.r.age_ms);
    w.kvBool("low_alarm", t.r.low_alarm != 0);
    w.kvBool("high_alarm", t.r.high_alarm != 0);
    w.kvStrOrNull("error", t.r.error);
    w.kvStr("calibration", hc::tankCalKindName(tc.cal.kind));
    w.kvBool("calibration_usable", hc::tankCalibrationUsable(tc));
    w.kvU64("samples_ok", t.samples_ok);
    w.kvU64("samples_bad", t.samples_bad);
    w.endObject();
  }
  w.endArray();

  // The PHEC instrument: one coherent frame, its link and measurement state,
  // the readiness of each loop and its identity. "cycles" is the frame
  // sequence: it advances only when a new frame is accepted.
  const PhecSnap &ph = s.phec;
  w.key("sensors");
  w.beginObject();
  w.kvStr("source", ph.simulated ? hc::kSimulatedMeasurementSource : hc::kMeasurementSource);
  w.kvBool("wiring_confirmed", ph.wiring_confirmed);
  w.kvStr("link", hc::linkStateName(ph.link));
  w.kvStr("state", hc::measureStateName(ph.measurement));
  w.key("gates");
  w.beginObject();
  w.kvStr("ph", hc::sensorGateName(ph.ph_gate));
  w.kvStr("ec", hc::sensorGateName(ph.ec_gate));
  w.endObject();
  w.kvStr("maintenance", hc::maintenanceKindName(ph.maintenance));
  w.kvStr("electrode_profile", hc::electrodeProfileName(ph.profile));
  w.kvU64("sample_seq", ph.seq);
  w.kvU64("cycles", ph.seq);
  w.kvU64("period_ms", ph.poll_period_ms);
  w.kvU64("freshness_ms", ph.freshness_ms);
  w.kvU64("boundaries", ph.boundaries);
  writePhecChannel(w, "ph", ph, hc::kPhecPh, now, 3, "pH");
  writePhecChannel(w, "ec_ms_cm", ph, hc::kPhecEc, now, 5, "mS/cm");
  writePhecChannel(w, "temperature_c", ph, hc::kPhecTemp, now, 2, "°C");
  writePhecChannel(w, "tds_ppm", ph, hc::kPhecTds, now, 2, "ppm");
  writePhecChannel(w, "salinity_ppm", ph, hc::kPhecSalinity, now, 2, "ppm");
  w.key("control");
  w.beginObject();
  w.kvFixedI32OrNull("ph", ph.ph_control, 3);
  w.kvFixedI32OrNull("ec_ms_cm", ph.ec_control_uscm, 3);
  w.endObject();
  w.kvBool("reporting_verified_off", ph.reporting_verified);
  w.kvBool("outcome_unknown", ph.outcome_unknown);
  w.kvU64("settle_remaining_ms", ph.settle_until_us > now ? (ph.settle_until_us - now) / 1000ull : 0);
  w.kvU64("consecutive_good", ph.good);
  w.kvU64("consecutive_failed", ph.failed);
  w.kvU64("polls_ok", ph.polls_ok);
  w.kvU64("polls_failed", ph.polls_failed);
  w.kvU64("ui_smoothing_ms", ph.ui_smoothing_ms);
  w.kvI64("revision", ph.sensor_rev);
  w.kvI64("calibration_revision", ph.calibration_rev);
  w.key("fault");
  w.beginObject();
  w.kvBool("latched", st.sensor_fault_latched);
  w.kvStrOrNull("code", st.sensor_fault_latched ? st.sensor_fault_code : NULL);
  w.kvU64("stops_since_boot", st.sensor_faults);
  w.kvFixed("last_stop_latency_ms", s.ctl.sensor_stop_latency_us, 3);
  w.kvFixed("max_stop_latency_ms", s.ctl.sensor_stop_latency_max_us, 3);
  w.endObject();
  w.endObject();

  w.key("control");
  w.beginObject();
  w.kvStr("mode", hc::controlModeName(st.mode));
  w.kvStr("configured_mode", hc::controlModeName(cfg.control.mode));
  // The two independent loops, each with its own activation, its own ability
  // to act and the single reason it cannot. A disabled loop keeps publishing
  // its measurement; only its active target disappears.
  w.key("loops");
  w.beginObject();
  writeLoop(w, "ph", st.ph_loop, 3);
  writeLoop(w, "ec", st.ec_loop, 3);
  w.endObject();
  w.kvBool("dosing_running", dosingRunning(st));
  w.kvBool("sensor_fault_latched", st.sensor_fault_latched);
  w.kvStr("sensor_maintenance", hc::maintenanceKindName(st.sensor_maintenance));
  w.key("recipe_phase");
  w.beginObject();
  // The recipe the SESSION follows, from its own snapshot: editing or
  // reselecting a saved template does not change what is shown here.
  w.kvStr("name", st.recipe_name);
  w.kvU64("recipe_id", st.recipe_id);
  w.kvBool("from_session_snapshot", st.recipe_from_snapshot);
  w.kvU64("index", st.phase_index);
  w.kvU64("count", st.phase_count);
  w.kvBool("final_hold", st.phase_final_hold);
  w.kvBool("unknown", st.phase_unknown);
  w.kvU32OrNull("session_day", st.session_day);
  w.kvU32OrNull("remaining_days", st.phase_remaining_days);
  w.kvU64("ratio_a", st.phase_ratio_a);
  w.kvU64("ratio_b", st.phase_ratio_b);
  w.kvFixedI32OrNull("target_ms_cm", st.ec_loop.target, 3);
  w.endObject();
  w.kvStr("phase", hc::phaseName(st.phase));
  w.kvStr("prior_phase", hc::phaseName(st.prior_phase));
  w.kvStr("action_state", hc::actionStateName(st.action_state));
  w.kvStrOrNull("hold_reason", st.hold_reason != hc::kHoldNone ? hc::holdReasonName(st.hold_reason) : NULL);
  writeBits(w, "inhibitions", st.inhibitions, hc::inhibitName);
  writeBits(w, "alarms", st.alarms, hc::alarmName);
  writeBits(w, "alarms_unacknowledged", st.alarms_unacked, hc::alarmName);
  writeBits(w, "commissioning_missing", st.commissioning_missing, hc::commissionMissingName);
  w.kvU32OrNull("mix_remaining_s", st.mix_remaining_s);
  w.kvU32OrNull("cooldown_remaining_s", st.cooldown_remaining_s);
  // The post-dose wait of each loop, and the durations a correction must
  // satisfy before one may start. The page states them; it never guesses them.
  w.kvU32OrNull("ec_wait_remaining_s", st.ec_wait_remaining_s);
  w.kvU32OrNull("ph_wait_remaining_s", st.ph_wait_remaining_s);
  w.kvU64("ec_persistence_s", cfg.install.ec_persistence_s);
  w.kvU64("ph_persistence_s", cfg.install.ph_persistence_s);
  // The committed second half of an A:B event, when one is owed.
  w.key("pair_pending");
  if (st.pair_second_pump < 4) {
    w.beginObject();
    w.kvStr("actuator_instance", hc::outputInstanceName(st.pair_second_pump));
    w.kvFixed("volume_ml", st.pair_second_ul, 3);
    w.endObject();
  } else {
    w.valueNull();
  }
  w.kvU32OrNull("next_decision_s", st.next_decision_s);
  w.kvU32OrNull("settle_elapsed_s", st.settle_elapsed_s);
  w.kvStrOrNull("last_decision", st.last_decision);
  w.kvStr("last_dose_check", hc::doseCheckName(st.last_dose_check));
  w.kvBool("armed", st.armed);
  w.kvU64("arm_remaining_s", st.arm_remaining_s);
  w.kvU64("control_revision", st.control_revision);
  w.kvU64("config_revision", s.ctl.config_revision);
  w.kvBool("ph_usable", st.ph_usable);
  w.kvBool("ec_usable", st.ec_usable);
  w.kvFixedI32OrNull("ph_filtered", st.ph_usable ? st.ph_filtered : hc::kUnsetI32, 3);
  w.kvFixedI32OrNull("ec_filtered_ms_cm", st.ec_usable ? st.ec_filtered : hc::kUnsetI32, 3);
  w.kvBool("ph_stable", st.ph_stable);
  w.kvBool("ec_stable", st.ec_stable);
  w.kvU64("ph_deviation_s", st.ph_deviation_s);
  w.kvU64("ec_deviation_s", st.ec_deviation_s);
  w.kvU64("ph_pulses_24h", st.ph_pulses_24h);
  w.kvU64("ineffective_count", st.ineffective_count);
  w.kvBool("circulation_lease", st.lease_circulation);
  w.kvBool("dose_ledger_available", s.ctl.ledger_available);
  w.kvBool("circulation_required", cfg.install.circulation_required != 0);
  w.key("response_checks");
  w.beginObject();
  w.kvBool("ph_enabled", st.response_check_ph);
  w.kvBool("ec_enabled", st.response_check_ec);
  w.endObject();
  w.key("uncertain_actions");
  w.beginArray();
  for (uint8_t i = 0; i < s.ctl.uncertain_count && i < 8; ++i) {
    const UncertainAction &u = s.ctl.uncertain[i];
    w.beginObject();
    w.key("action_id");
    w.valueU64Str(u.action_id);
    w.kvStr("actuator_instance", hc::outputInstanceName(u.pump));
    w.kvStr("kind", hc::actionKindName(u.kind));
    w.kvStr("outcome", hc::actionOutcomeName(u.outcome));
    w.kvFixedU32OrNull("requested_ml", u.requested_ul, 3);
    w.kvFixedU32OrNull("reserved_ml", u.reserved_ul, 3);
    w.kvU32OrNull("commanded_ms", u.commanded_ms);
    w.kvU32OrNull("elapsed_on_ms", u.elapsed_ms);
    w.endObject();
  }
  w.endArray();
  // Bounded outcomes of the last finite actions (newest first). "elapsed_on_ms"
  // is measured commanded-ON time, never verified fluid flow. same_boot is
  // false for an entry recovered from a previous boot: such a trial is not a
  // usable calibration.
  w.kvU64("boot_seq", s.ctl.boot_seq);
  w.key("action_results");
  w.beginArray();
  for (uint8_t i = 0; i < s.ctl.result_count && i < kActionResults; ++i) {
    const ActionResult &a = s.ctl.results[i];
    w.beginObject();
    w.key("action_id");
    w.valueU64Str(a.action_id);
    w.kvStr("actuator_instance", hc::outputInstanceName(a.pump));
    w.kvStr("kind", hc::actionKindName(a.kind));
    w.kvStr("outcome", hc::actionOutcomeName(a.outcome));
    w.kvBool("same_boot", a.boot_seq == s.ctl.boot_seq);
    w.kvBool("into_reservoir", a.into_reservoir != 0);
    w.kvFixedU32OrNull("requested_ml", a.requested_ul, 3);
    w.kvFixedU32OrNull("estimated_ml", a.estimated_ul, 3);
    w.kvU32OrNull("commanded_ms", a.commanded_ms);
    w.kvU32OrNull("elapsed_on_ms", a.elapsed_ms);
    w.endObject();
  }
  w.endArray();
  w.endObject();

  w.key("batch");
  w.beginObject();
  w.kvBool("active", st.batch_active);
  w.kvStrOrNull("batch_id", st.batch_active ? st.batch_id : NULL);
  // The solution volume dosing uses right now: the manual figure, or the
  // calibrated level sensor's fresh reading (null when it is not usable).
  w.kvFixedU32OrNull("volume_l", st.volume_basis == hc::kVolNone ? hc::kUnsetU32 : st.volume_ml, 3);
  w.kvStr("volume_basis", hc::volumeBasisName(st.volume_basis));
  // Grow-session elapsed time from the persisted session clock: not pump
  // runtime, not browser uptime, and unknown when it cannot be reconstructed.
  w.kvU32OrNull("elapsed_s", st.session_elapsed_s);
  // How that age is known. "unresolved" means the session outlived the boot
  // that anchored it without ever getting a calendar date: the node asks
  // rather than inventing an age.
  w.kvStr("age_basis", hc::sessionAgeBasisName(st.session_age_basis));
  w.endObject();

  w.key("outputs");
  w.beginObject();
  w.kvStr("owner", hc::outputOwnerName(a.owner));
  w.kvU64("generation", a.generation);
  w.kvBool("schedules_suspended", a.schedules_suspended);
  w.kvBool("maintenance", a.maintenance);
  w.kvBool("lease", a.lease);
  w.kvBool("schedule_time_valid", a.schedule_time_valid);
  w.kvStr("circulation_reason", hc::circulationReasonName(a.circulation_reason));
  w.kvBool("mode_persisted", s.ctl.mode_persisted);
  w.kvBool("outputs_simulated_off", app::kSimulation);
  w.key("channels");
  w.beginArray();
  for (uint8_t ch = 0; ch < hc::kOutputCount; ++ch) {
    w.beginObject();
    w.kvStr("instance", hc::outputInstanceName(ch));
    w.kvStr("label", kOutputLabels[ch]);
    w.kvStr("kind", outputKind(ch));
    w.kvU64("gpio", hw::kOutputPins[ch]);
    w.kvBool("connected", hc::outputConnected(cfg.schedule, ch));
    w.kvBool("commanded_on", (a.commanded >> ch) & 1u);
    w.key("on_time_s");
    if (a.on_since_us[ch] != 0 && now > a.on_since_us[ch]) {
      w.valueFixed((int64_t)((now - a.on_since_us[ch]) / 1000ull), 3);
    } else {
      w.valueNull();
    }
    if (ch < 4) {
      w.kvStr("role", hc::pumpRoleName(cfg.install.pumps[ch].role));
      const int slot = hc::bottleForPump(s.ctl.inventory, ch);
      w.kvStrOrNull("bottle", slot >= 0 ? hc::bottleId((uint8_t)slot) : NULL);
      w.kvFixedU32OrNull("rate_ml_per_s", cfg.install.pumps[ch].rate_ul_per_s, 3);
      w.kvFixed("on_time_since_boot_s", (int64_t)a.on_ms_total[ch], 3);
      w.kvFixed("display_on_time_s", (int64_t)a.display_on_ms[ch], 3);
      w.kvFixedU32OrNull("batch_estimated_ml", st.batch_active ? st.pump_est_ul[ch] : hc::kUnsetU32, 3);
      w.kvFixedU32OrNull("batch_uncertain_ml", st.batch_active ? st.pump_uncertain_ul[ch] : hc::kUnsetU32, 3);
    }
    w.kvNull("feedback");
    w.endObject();
  }
  w.endArray();
  w.key("active_dose");
  if (a.active_action_id != 0) {
    const uint64_t elapsed_ms = now > a.active_on_us ? (now - a.active_on_us) / 1000ull : 0;
    w.beginObject();
    w.key("action_id");
    w.valueU64Str(a.active_action_id);
    w.kvStr("actuator_instance", hc::outputInstanceName(a.active_pump));
    w.kvU64("commanded_ms", a.active_duration_ms);
    w.kvU64("elapsed_ms", elapsed_ms);
    w.endObject();
  } else {
    w.valueNull();
  }
  w.kvFixed("max_off_latency_ms", a.max_off_latency_us, 3);
  w.kvFixed("last_off_latency_ms", a.last_off_latency_us, 3);
  w.kvU64("doses_started", a.doses_started);
  w.kvU64("doses_refused", a.doses_refused);
  w.kvU64("stop_requests", a.stop_requests);
  w.endObject();

  // Lights and circulation: what each output must be, why, and when a
  // temporary override ends. No global manual ownership exists any more.
  w.key("lights");
  w.beginArray();
  for (uint8_t i = 0; i < 2; ++i) {
    const hc::LightConfig &l = i == 0 ? cfg.schedule.light1 : cfg.schedule.light2;
    const uint8_t ch = (uint8_t)(hc::kOutLight1 + i);
    w.beginObject();
    w.kvStr("instance", hc::outputInstanceName(ch));
    w.kvU64("gpio", hw::kOutputPins[ch]);
    hc::writeTimeOfDay(w, "on", l.on_min);
    hc::writeTimeOfDay(w, "off", l.off_min);
    w.kvBool("scheduled", l.on_min != hc::kUnsetU16 && l.off_min != hc::kUnsetU16 && l.on_min != l.off_min);
    w.kvStr("override", hc::lightOverrideName(l.override_mode));
    // A forced light stays forced until its own schedule is applied again:
    // there is no expiry time, so none is published.
    w.kvStr("override_scope", "until_schedule_applied");
    // Format 11: no relay wired to this output on this machine. It is held
    // OFF and nothing on the page can switch it.
    w.kvBool("connected", l.unwired == 0);
    w.kvBool("commanded_on", (a.commanded >> ch) & 1u);
    // What is actually driving the output right now.
    const char *source = "schedule";
    if (l.unwired) source = "not_connected";
    else if (a.maintenance) source = "maintenance";
    else if (a.schedules_suspended) source = "stopped";
    else if (l.override_mode == hc::kLightOverrideOn) source = "forced_on";
    else if (l.override_mode == hc::kLightOverrideOff) source = "forced_off";
    else if (!(l.on_min != hc::kUnsetU16 && l.off_min != hc::kUnsetU16 && l.on_min != l.off_min)) source = "no_schedule";
    else if (!a.schedule_time_valid) source = "clock_unavailable";
    w.kvStr("source", source);
    w.endObject();
  }
  w.endArray();
  w.key("circulation");
  w.beginObject();
  w.kvStr("instance", hc::outputInstanceName(hc::kOutCirculation));
  w.kvU64("gpio", hw::kOutputPins[hc::kOutCirculation]);
  w.kvBool("selected_on", cfg.schedule.circulation_on != 0);
  w.kvBool("commanded_on", (a.commanded >> hc::kOutCirculation) & 1u);
  w.kvStr("reason", hc::circulationReasonName(a.circulation_reason));
  w.endObject();

  // The operator-requested dose currently running, if any.
  w.key("manual_dose");
  if (st.manual_dose_active) {
    w.beginObject();
    w.key("action_id");
    w.valueU64Str(st.active_action_id);
    w.kvStr("actuator_instance", hc::outputInstanceName(st.manual_dose_pump));
    // A dose into the reservoir, a calibration run into a measuring vessel,
    // or priming: the page shows which, and Arrêter stops any of them.
    w.kvStr("kind", hc::actionKindName(st.manual_dose_kind));
    w.kvFixedU32OrNull("requested_ml", st.manual_dose_requested_ul, 3);
    w.kvFixedU32OrNull("commanded_s", a.active_action_id != 0 ? a.active_duration_ms : hc::kUnsetU32, 3);
    // Temps restant de l'intervalle commandé, tenu par le nœud : aucun
    // chronomètre du navigateur ne décide quand la pompe s'arrête.
    w.key("remaining_s");
    if (a.active_action_id != 0 && a.active_duration_ms != 0) {
      const uint64_t elapsed_ms = now > a.active_on_us ? (now - a.active_on_us) / 1000ull : 0;
      const uint64_t left = elapsed_ms >= a.active_duration_ms ? 0 : a.active_duration_ms - elapsed_ms;
      w.valueFixed((int64_t)left, 3);
    } else {
      w.valueNull();
    }
    w.endObject();
  } else {
    w.valueNull();
  }

  w.key("inventory");
  hc::writeInventoryJson(w, s.ctl.inventory, s.ctl.inventory_live);
  w.kvStr("inventory_gate", hc::inventoryGateName(cfg.install.inventory_gate));

  w.key("recent_events");
  w.beginArray();
  for (uint8_t i = 0; i < s.ctl.recent_count && i < kRecentEvents; ++i) {
    const RecentEvent &e = s.ctl.recent[i];
    w.beginObject();
    w.kvU64("seq", e.seq);
    // Monotonic milliseconds of this boot. The graph draws a pulse over the
    // interval a pump was actually commanded ON, from these instants; a dose
    // shorter than the telemetry period still has its true width.
    w.kvU64("t_ms", e.t_ms);
    w.kvStr("type", hc::eventTypeName(e.type));
    const bool output_subject = e.type == hc::kEvManualOutput;
    w.kvStrOrNull("subject", output_subject || e.subject < 4 ? hc::outputInstanceName(e.subject) : NULL);
    w.kvBool("on", e.flag != 0);
    w.kvU32OrNull("elapsed_on_ms", e.elapsed_ms != 0 ? e.elapsed_ms : hc::kUnsetU32);
    w.kvStrOrNull("code", e.code);
    w.endObject();
  }
  w.endArray();
  w.kvU64("recent_event_seq", s.ctl.recent_seq);

  w.key("network");
  w.beginObject();
  w.kvStr("wifi", wifiStateName(s.net.wifi));
  w.kvStrOrNull("ip", s.net.ip);
  w.kvI64("rssi_dbm", s.net.rssi);
  w.kvStrOrNull("ssid", s.net.ssid);
  w.kvStr("hostname", s.net.hostname);
  w.kvBool("mdns", s.net.mdns_started);
  w.kvBool("hostname_conflict", s.net.hostname_conflict);
  // The access point is a normal operating state, not a fault. `phase` says
  // which one the node is in; the password is never published.
  w.kvStr("phase", netPhaseName(s.net.phase));
  w.kvBool("saved_network", s.net.saved_network);
  w.key("access_point");
  w.beginObject();
  w.kvBool("active", s.net.ap_active);
  w.kvStrOrNull("ssid", s.net.ap_ssid);
  w.kvStrOrNull("ip", s.net.ap_ip);
  w.kvU64("clients", s.net.ap_clients);
  w.kvU32OrNull("ready_ms", s.net.ap_ready_ms != 0 ? s.net.ap_ready_ms : hc::kUnsetU32);
  w.endObject();
  // The last connection attempt the operator submitted.
  w.key("candidate");
  w.beginObject();
  w.kvStr("state", candidateStateName(s.net.candidate));
  w.kvStrOrNull("ssid", s.net.candidate_ssid);
  w.endObject();
  w.key("pc_logging");
  w.beginObject();
  w.kvBool("enabled", cfg.network.pc_logging_enabled != 0);
  w.kvStr("delivery_mode", hc::kDeliveryMode);
  w.kvStr("broker", brokerStateName(s.net.broker));
  w.kvStr("collector", hc::collectorReadinessName(s.net.collector));
  w.key("collector_heartbeat_age_s");
  if (s.net.collector_age_ms != hc::kUnsetU32) {
    w.valueFixed(s.net.collector_age_ms, 3);
  } else {
    w.valueNull();
  }
  w.kvStrOrNull("collector_id", s.net.collector_id);
  w.kvU64("records_published_not_confirmed", s.net.records_published);
  w.kvU64("records_discarded", s.net.records_discarded);
  w.kvU64("events_published", s.net.events_published);
  w.kvU64("events_discarded", s.net.events_discarded);
  w.kvU64("publish_failures", s.net.publish_failures);
  w.kvU64("broker_disconnects", s.net.broker_disconnects);
  w.kvU64("collector_messages_rejected", s.net.collector_rejected);
  w.endObject();
  w.endObject();

  w.key("storage");
  w.beginObject();
  w.kvStr("config_storage", configStoreStateName(s.stor.config_state));
  w.kvStr("control_storage", ledgerStoreStateName(s.stor.ledger_state));
  w.kvU64("control_writes", s.ctl.ledger_writes);
  w.kvU64("control_write_failures", s.ctl.ledger_failures);
  w.kvStr("telemetry_on_node", "none");
  w.endObject();

  w.key("system");
  w.beginObject();
  w.kvU64("heap_free", s.sys.heap_free);
  w.kvU64("heap_min", s.sys.heap_min);
  w.kvU64("heap_largest_block", s.sys.heap_largest);
  w.key("tasks");
  w.beginArray();
  for (uint8_t t = 0; t < kTaskCount; ++t) {
    w.beginObject();
    w.kvStr("name", taskSlotName(t));
    w.kvBool("running", s.sys.stack_size[t] != 0);
    w.kvU64("stack_bytes", s.sys.stack_size[t]);
    w.kvU64("stack_free_min_bytes", s.sys.stack_free_min[t]);
    w.endObject();
  }
  w.endArray();
  w.kvStr("reset_reason", maint::resetReasonName(s.sys.reset_reason));
  w.kvStr("ota", otaStateName(s.sys.ota));
  w.kvBool("rollback_pending", s.sys.rollback_pending);
  w.kvU64("ota_failures", s.sys.ota_failures);
  w.kvU64("websocket_clients", s.sys.ws_clients);
  w.kvBool("operator_password_set", !s.sys.setup_required);
  // Reported truthfully: while this is "disabled_temporarily" any client that
  // can reach the node can operate it. The stored password is kept.
  w.kvStr("web_auth", app::kWebAuthMode);
  w.kvBool("web_auth_enabled", app::kWebAuthEnabled);
  w.endObject();

  w.endObject();
  return w.ok() ? w.length() : 0;
}

size_t buildConfig(const hc::ConfigBundle &cfg, char *out, size_t cap) {
  const hc::SecretPresence sp = g_config.presence();
  hc::JsonWriter w(out, cap);
  w.beginObject();
  w.kvU64("config_revision", cfg.config_revision);
  w.kvStr("storage", configStoreStateName(g_config.state()));
  w.key("objects");
  w.beginObject();
  for (uint8_t o = hc::kObjProfile; o <= hc::kObjLast; ++o) {
    w.key(hc::configObjectName(o));
    hc::writeObjectJson(w, cfg, o, sp);
  }
  w.endObject();
  w.key("commissioning_missing");
  w.beginObject();
  for (uint8_t m = hc::kModeMonitor; m <= hc::kModePhAutoScheduled; ++m) {
    writeBits(w, hc::controlModeName(m), hc::commissioningMissing(cfg, m), hc::commissionMissingName);
  }
  w.endObject();
  // What the first boot on an older firmware's stores carried over, converted
  // or left for the operator; null when this boot migrated nothing.
  w.key("migration");
  control::writeMigration(w);
  w.key("hardware");
  w.beginObject();
  w.kvU64("max_pump_run_ms", hc::kHardMaxPumpRunMs);
  w.kvBool("outputs_active_high", hw::kOutputActiveHigh);
  w.key("outputs");
  w.beginArray();
  for (uint8_t ch = 0; ch < hc::kOutputCount; ++ch) {
    w.beginObject();
    w.kvStr("instance", hc::outputInstanceName(ch));
    w.kvStr("label", kOutputLabels[ch]);
    w.kvU64("gpio", hw::kOutputPins[ch]);
    w.kvBool("connected", hc::outputConnected(cfg.schedule, ch));
    w.endObject();
  }
  w.endArray();
  w.kvStr("measurement", "PHEC five-in-one instrument, RS-485 Modbus RTU via an external transceiver on UART2");
  w.key("rs485_pins");
  w.beginObject();
  w.kvStr("tx_rx", "GPIO18 / GPIO23, either way round, as wired");
  // The converter installed on 2026-11-17, as the operator wired it.
  w.key("installed");
  w.beginObject();
  w.kvStr("transceiver", hc::transceiverProfileName(hc::kXcvrAutoDirection));
  w.kvI64("tx_pin", hc::kSensorDefaultTxPin);
  w.kvI64("rx_pin", hc::kSensorDefaultRxPin);
  w.kvStr("wiring", "converter TXD on GPIO23 (ESP32 TX), converter RXD on GPIO18 (ESP32 RX), VCC from 3V3");
  w.endObject();
  w.key("direction_allowed");
  w.beginArray();
  for (uint8_t pin = 0; pin < 40; ++pin) {
    if (hc::sensorDirectionPinAllowed(pin)) w.valueI64(pin);
  }
  w.endArray();
  w.endObject();
  w.kvStr("retired_inputs", "GPIO34 (pH) and GPIO32 (EC) are no longer configured or read");
  w.kvStr("gpio17", "unused MOSFET gate output, not connected; not an EC switch and not a fifth pump");
  w.endObject();
  w.endObject();
  return w.ok() ? w.length() : 0;
}

const char kCapabilities[] = R"JSON({"api_version":2,
"payload_schema":"localt.hydroponics.v1","delivery_mode":"live_only",
"modes":["monitor","loops"],
"loops":{"activation":["control.ec_enabled","control.ph_enabled"],"independent":true},
"pump_roles":["unassigned","nutrient_a","nutrient_b","ph_up","ph_down"],
"outputs":["pump-1","pump-2","pump-3","pump-4","circulation-0","light-1","light-2","spare-mosfet-0"],
"bottles":["bottle-1","bottle-2","bottle-3","bottle-4"],
"inventory_actions":["configure","refill","refill_full","replace","correct"],
"inventory_gates":["warn_only","block_when_empty","require_known"],
"config_objects":["profile","recipe","installation","calibration","timing","schedule","control","network","sensor"],
"sensor":{"source":"phec_modbus_rtu","snapshot":"/api/sensor","diagnostics":"/api/sensor/diagnostics","operations":"POST /api/sensor/op","operation_status":"/api/sensor/op?id=","lease":"POST /api/sensor/lease",
"operation_types":["test_link","read_config","set_address","set_baud","set_parity","disable_reporting","reporting_test_start","reporting_test_stop","calibration_begin","calibration_immersed","calibration_point","calibration_finish","calibration_cancel","discover","discover_cancel","vendor_address_query","set_host_tuple","trace","resolve_unknown"],
"operation_states":["QUEUED","RUNNING","ACKNOWLEDGED","VERIFIED","FAILED","OUTCOME_UNKNOWN","CANCELLED"],
"bauds":[4800,9600,19200,57600,115200],"electrode_profiles":["unconfirmed","k0_1","k1","k10"],"transceivers":["unconfirmed","auto_direction","manual_de_re"],
"arbitrary_register_access":false,"acknowledge_fault":"POST /api/control {action:ack_sensor_fault}"},
"manual_dose":{"input":"volume_ml","duration":"derived_from_calibrated_flow"},
"recovery_decisions":["continue","end_session"],
"volume_bases":["operator_entered","operator_measured"],
"light_overrides":["none","force_on","force_off"],
"override_policy":"until_next_schedule_boundary",
"maintenance_actions":["initialize_control_storage","initialize_config_storage","reboot","ap_enable","ap_disable"],
"limits":{"max_pump_run_ms":300000,"max_request_body_bytes":4096,"websocket_clients":4,"live_period_min_ms":1000,"live_period_max_ms":10000},
"live":{"websocket":"/ws","polling":"/api/status","period_setting":"timing.live_period_ms","effective_period":"live.period_ms of /api/status",
"graph_history":"browser_ram_one_hour_maximum","graph_scopes_s":[600,1800,3600],"graph_default_s":600,"measurement_export":"removed_from_node"},
"endpoints":{"read":["/api/status","/api/latest","/api/sensors","/api/sensor","/api/sensor/diagnostics","/api/sensor/op","/api/config","/api/capabilities","/api/schedule","/api/dosing","/api/request","/api/auth/state"],
"write":["/api/config","/api/secrets","/api/batch","/api/control","/api/manual-dose","/api/sensor/op","/api/sensor/lease","/api/maintenance","/api/counters/reset","/api/schedule","/api/dosing/reset_elapsed","/api/dosing/reset_all_elapsed","/api/outputs/resume-schedules","/api/inventory","/api/auth/setup","/api/auth/login","/api/auth/logout","/api/auth/password"],
"stop":["/api/stop","/api/outputs/all-off"],
"retired":["/api/water-event","/api/manual/enter","/api/manual/exit","/api/manual/output"],
"removed":["/api/history","/api/events","/api/export.csv","/api/dosing/timed","/api/dosing/hold"]},
"remote_mqtt_commands":false,
"web_auth":{"mode_key":"system.web_auth","state":"/api/auth/state","note":"while disabled every client that can reach the node can operate it; stored credentials are kept"},
"units":{"ph":"pH","ec_ms_cm":"mS/cm","temperature_c":"degC","tds_ppm":"ppm","salinity_ppm":"ppm","volume":"L","additions":"mL","bottles":"mL","durations":"s or ms as named"}})JSON";

}  // namespace web
