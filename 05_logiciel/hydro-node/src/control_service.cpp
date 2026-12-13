#include "control_service.h"

#include <ArduinoJson.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>

#include <cstdio>
#include <cstring>
#include <new>

#include "actuator_service.h"
#include "app_config.h"
#include "config_store.h"
#include "hc_config_json.h"
#include "hc_json_writer.h"
#include "hc_migration.h"
#include "hc_outputs.h"
#include "hc_records.h"
#include "ledger_store.h"
#include "maintenance_service.h"
#include "mqtt_service.h"
#include "periph_service.h"
#include "phec_service.h"
#include "shared_state.h"
#include "time_service.h"

void controlMsgClear(ControlMsg *m, uint8_t type) {
  memset(m, 0, sizeof(*m));
  m->type = type;
  hc::operatorCommandClear(&m->op);
  hc::inventoryEditClear(&m->inventory);
  m->expected_control_revision = hc::kUnsetU32;
  hc::copyString(m->source, sizeof(m->source), "web_operator");
}

namespace control {
namespace {

QueueHandle_t g_queue = NULL;
QueueHandle_t g_obs_queue = NULL;
TaskHandle_t g_task = NULL;
SemaphoreHandle_t g_req_mutex = NULL;

// The large objects are allocated in begin(), never in a global initializer:
// during C++ static initialization only part of the heap exists yet, and a
// failed new there aborts the boot before setup() can report anything.
hc::Engine *g_engine_ptr = NULL;
hc::RequestCache *g_requests_ptr = NULL;
#define g_engine (*g_engine_ptr)
#define g_requests (*g_requests_ptr)
hc::ConfigBundle g_cfg;
hc::ConfigBundle g_scratch_cfg;  // control task only

uint16_t g_boot_seq = 0;
bool g_ledger_loaded = false;
uint32_t g_uncertain_at_boot = 0;
uint8_t g_bottles_uncertain_at_boot = 0;
bool g_manual_at_boot = false;
uint32_t g_queue_drops = 0;
uint32_t g_last_sample_seq = 0;
bool g_mode_persisted = true;
// What the first boot on an older firmware's stores carried over, kept for
// the page until the next reboot (hc_migration.h).
hc::MigrationReport g_migration;

void logMigration(const hc::MigrationReport &m) {
  log_w("migration: config format %u -> %u, ledger format %u; session ended %s; reservoir %s; pH+ %s, pH- %s; "
        "circulation %s; %u post-dose wait(s) restored",
        (unsigned)m.config_from, (unsigned)hc::kConfigFormatVersion, (unsigned)m.ledger_from,
        m.session_ended ? "yes" : "no", hc::migrationReservoirName(m.reservoir), hc::migrationPhName(m.ph_up),
        hc::migrationPhName(m.ph_down), m.circulation_choice ? "schedule retired, OFF until chosen" : "unchanged",
        (unsigned)m.waits_restored);
  if (m.sensor_wiring != hc::kMigWiringNone) {
    // On the console whatever the log level: the operator commissioning the
    // bus needs to see which wiring the node now drives.
    Serial.printf("PHEC wiring: %s (stored: %s, TX GPIO%u / RX GPIO%u)\n", hc::migrationWiringName(m.sensor_wiring),
                  hc::transceiverProfileName(m.wiring_from_transceiver), (unsigned)m.wiring_from_tx,
                  (unsigned)m.wiring_from_rx);
  }
}

// The sensor-maintenance handshake with the PHEC worker: one caller at a time,
// answered through a semaphore (never the worker's task notification, which
// wakes it for its own queue).
struct SensorMaintResult {
  uint32_t seq;
  bool ok;
  char code[40];
};
SensorMaintResult g_smr = {0, false, ""};
SemaphoreHandle_t g_smr_sem = NULL;
uint32_t g_smr_seq = 0;

// Sensor-fault stop latency: from the publication of the observation that
// carried the fault to the dosing outputs being commanded OFF (the actuator
// writes the pins inside requestStop()).
uint64_t g_obs_published_us = 0;
uint32_t g_stop_latency_us = 0;
uint32_t g_stop_latency_max_us = 0;
bool g_latch_persisted = false;
const char *kFaultKey = "sfault";

RecentEvent g_recent[kRecentEvents];
uint8_t g_recent_count = 0;
uint32_t g_recent_seq = 0;

// A dose admitted or refused by the arbiter while the engine was running; the
// engine is told once its call has returned.
struct PendingStart {
  bool valid;
  uint32_t action_id;
  uint8_t result;
};
PendingStart g_start = {false, 0, 0};

inline uint64_t monoUs() { return (uint64_t)esp_timer_get_time(); }

hc::EngineEnv makeEnv() {
  hc::EngineEnv env;
  memset(&env, 0, sizeof(env));
  const uint64_t mono = monoUs();
  env.now_ms = mono / 1000ull;
  env.boot_seq = g_boot_seq;
  env.utc_ms = g_time.utcForMono(mono);
  env.utc_synced = g_time.quality() == hc::kTimeSynced;
  env.circulation_commanded = actuator::circulationCommanded();
  const uint8_t ls = g_ledger_store.state();
  env.ledger_available = g_ledger_store.available() && (ls == kLedgerOk || ls == kLedgerFresh);
  env.calendar_valid = g_time.calendar(mono, &env.local_day, &env.local_minute);
  // The solution tank. With a distance sensor, only a reading computed for
  // THIS configuration revision, fresh and inside its calibrated range is a
  // volume; anything else is unknown and blocks dosing -- never the old
  // manual figure.
  const hc::TankConfig &sol = g_cfg.tanks.tank[hc::kTankSolution];
  periph::SolutionForControl p;
  periph::solutionForControl(&p);
  const bool current = p.tanks_revision == g_cfg.tanks.revision;
  env.solution_from_sensor = sol.source != hc::kTankSrcManual;
  env.solution_ml = env.solution_from_sensor && current && p.usable ? p.ml : hc::kUnsetU32;
  env.solution_low = current && p.low_alarm;
  return env;
}

// ---------------------------------------------------------------------------
//  Events
// ---------------------------------------------------------------------------
void rememberEvent(const hc::EngineEvent &e) {
  RecentEvent r;
  memset(&r, 0, sizeof(r));
  r.seq = ++g_recent_seq;
  r.t_ms = e.mono_ms;
  r.elapsed_ms = e.type == hc::kEvActionEnded ? e.elapsed_ms : 0u;
  r.type = e.type;
  r.subject = e.type == hc::kEvManualOutput ? (uint8_t)e.u1 : e.pump;
  // An action event carries the commanded state of its pump: started is ON,
  // ended is OFF. The browser pairs them into one drawn interval.
  r.flag = e.type == hc::kEvActionStarted ? 1
           : (e.type == hc::kEvManualOutput && e.u2 != 0 ? 1 : 0);
  hc::copyString(r.code, sizeof(r.code), e.code);
  if (g_recent_count == kRecentEvents) {
    memmove(g_recent, g_recent + 1, sizeof(RecentEvent) * (kRecentEvents - 1));
    --g_recent_count;
  }
  g_recent[g_recent_count++] = r;
}

void forwardEvent(const hc::EngineEvent &e) {
  hc::RecordTime t;
  g_time.stamp(e.mono_ms * 1000ull, &t);
  mqtt::offerEngineEvent(e, t, g_cfg.config_revision);  // dropped unless it can be published now
  rememberEvent(e);
  if (e.type == hc::kEvWaterTopUp && e.u2 > e.u1) phec::simWater(e.u2 - e.u1, e.u2);
}

class Ports : public hc::EnginePorts {
public:
  bool persistLedger(const hc::LedgerState &l) override { return g_ledger_store.save(l); }
  bool startDose(const hc::DoseCommand &cmd) override {
    g_start.valid = true;
    g_start.action_id = cmd.action_id;
    g_start.result = actuator::startDose(cmd);
    return true;
  }
  void stopDosing(uint8_t reason) override {
    actuator::requestStop(reason);
    if (reason == hc::kStopSensorFault) {
      // Measured, not assumed: a tested software timing, not a certified
      // safety function.
      const uint64_t now = monoUs();
      g_stop_latency_us = g_obs_published_us != 0 && now > g_obs_published_us
                              ? (uint32_t)(now - g_obs_published_us)
                              : 0u;
      if (g_stop_latency_us > g_stop_latency_max_us) g_stop_latency_max_us = g_stop_latency_us;
    }
  }
  void emitEvent(const hc::EngineEvent &e) override { forwardEvent(e); }
};
Ports g_ports;

void deliverStart() {
  for (int guard = 0; guard < 2 && g_start.valid; ++guard) {
    const PendingStart s = g_start;
    g_start.valid = false;
    const hc::EngineEnv env = makeEnv();
    if (s.result == hc::kStartAccepted) {
      g_engine.onDoseStarted(s.action_id, env);
    } else {
      g_engine.onDoseRefused(s.action_id, hc::doseStartResultName(s.result), env);
    }
  }
}

void emitControlEvent(uint16_t type, uint8_t subject, bool on, uint32_t generation, uint32_t elapsed_ms,
                      uint32_t action_id, const char *request_id, const char *code, const hc::EngineEnv &env) {
  const hc::EngineStatus st = g_engine.status(env);
  hc::EngineEvent e;
  hc::engineEventClear(&e);
  e.type = type;
  e.mono_ms = env.now_ms;
  e.mode = st.mode;
  e.phase = st.phase;
  e.prior_phase = st.prior_phase;
  e.hold_reason = st.hold_reason;
  e.u1 = subject;
  e.u2 = on ? 1u : 0u;
  e.v1 = (int32_t)generation;
  e.elapsed_ms = elapsed_ms;
  e.reserved_ul = hc::kUnsetU32;
  e.action_id = action_id;
  hc::copyString(e.batch_id, sizeof(e.batch_id), st.batch_active ? st.batch_id : "");
  hc::copyString(e.request_id, sizeof(e.request_id), request_id != NULL ? request_id : "");
  hc::copyString(e.code, sizeof(e.code), code);
  forwardEvent(e);
}

// ---------------------------------------------------------------------------
//  Request results
// ---------------------------------------------------------------------------
void finishRequest(const ControlMsg &m, uint16_t http, const char *json) {
  if (m.request_id[0] != '\0') completeRequest(m.request_id, m.body_hash, http, json);
}

void resultJson(char *out, size_t cap, bool ok, const char *status, const char *code, const char *message,
                const char *request_id, uint32_t action_id, const char *batch_id, const char *extra_key,
                int64_t extra_value) {
  hc::JsonWriter w(out, cap);
  w.beginObject();
  w.kvBool("ok", ok);
  w.kvStr("status", status);
  w.kvStrOrNull("code", code);
  w.kvStrOrNull("message", message);
  w.kvStrOrNull("request_id", request_id);
  w.key("action_id");
  if (action_id != 0) {
    w.valueU64Str(action_id);
  } else {
    w.valueNull();
  }
  w.kvStrOrNull("batch_id", batch_id);
  w.kvU64("control_revision", g_engine.controlRevision());
  w.kvU64("config_revision", g_cfg.config_revision);
  w.kvU64("output_generation", actuator::generation());
  if (extra_key != NULL) w.kvI64(extra_key, extra_value);
  w.endObject();
  if (!w.ok()) hc::copyString(out, cap, "{\"ok\":false,\"status\":\"error\",\"code\":\"result_too_large\"}");
}

void outputResultJson(char *out, size_t cap, bool ok, const char *code, const char *message, const ControlMsg &m) {
  const bool on = m.channel < hc::kOutputCount && ((actuator::commanded() >> m.channel) & 1u) != 0;
  hc::JsonWriter w(out, cap);
  w.beginObject();
  w.kvBool("ok", ok);
  w.kvStr("status", ok ? "applied" : "rejected");
  w.kvStr("code", code);
  w.kvStrOrNull("message", message);
  w.kvStrOrNull("request_id", m.request_id);
  w.kvStr("output", hc::outputInstanceName(m.channel));
  w.kvBool("commanded_on", on);
  w.kvU64("output_generation", actuator::generation());
  w.kvStr("output_owner", hc::outputOwnerName(actuator::owner()));
  w.kvU64("control_revision", g_engine.controlRevision());
  w.endObject();
  if (!w.ok()) hc::copyString(out, cap, "{\"ok\":false,\"status\":\"error\",\"code\":\"result_too_large\"}");
}

// ---------------------------------------------------------------------------
//  Configuration
// ---------------------------------------------------------------------------
// Every configuration object has a case here. The sensor object (revision 7)
// was missing until 2026-11-17: its writes advanced only config_revision, so
// the sensor's expected_revision check never saw a concurrent edit and records
// kept the old revisions.sensor after the electrode profile changed.
static_assert(hc::kObjLast == hc::kObjTanks, "bumpRevision() must handle every configuration object");
void bumpRevision(hc::ConfigBundle *c, uint8_t object) {
  switch (object) {
  case hc::kObjProfile: c->profile.revision++; break;
  case hc::kObjRecipe: c->recipes.revision++; break;
  case hc::kObjInstallation: c->install.revision++; break;
  case hc::kObjCalibration: c->calib.revision++; break;
  case hc::kObjTiming: c->timing.revision++; break;
  case hc::kObjSchedule: c->schedule.revision++; break;
  case hc::kObjControl: c->control.revision++; break;
  case hc::kObjNetwork: c->network.revision++; break;
  case hc::kObjSensor: c->sensor.revision++; break;
  case hc::kObjTanks: c->tanks.revision++; break;
  default: break;
  }
  c->config_revision++;
}

void emitConfigChanged(uint8_t object, uint16_t previous_rev, const char *request_id, const char *source,
                       const hc::EngineEnv &env) {
  if (!mqtt::acceptingRecords()) return;  // live only: nothing is kept for later
  const hc::SecretPresence sp = g_config.presence();
  const size_t cap = 2048;
  char *buf = static_cast<char *>(malloc(cap));
  if (buf == NULL) return;
  hc::JsonWriter w(buf, cap);
  hc::writeObjectJson(w, g_cfg, object, sp);
  if (!w.ok()) {
    free(buf);
    return;
  }
  hc::RecordTime t;
  g_time.stamp(env.now_ms * 1000ull, &t);
  mqtt::offerConfigChanged(object, hc::objectRevision(g_cfg, object), previous_rev, request_id, source, buf,
                           w.length(), t, g_cfg.config_revision);
}

void afterOutputSettingChange(const hc::EngineEnv &env);

void afterConfigApplied(uint8_t object) {
  // Tanks, the RTC switch, the solution's manual volume and the PHEC
  // direction pin all concern the peripheral task: it reloads on any change.
  periph::configChanged();
  if (object == hc::kObjNetwork) {
    maint::networkConfigChanged();
    mqtt::reconfigure();
  }
  if (object == hc::kObjSchedule) actuator::setSchedule(g_cfg.schedule);
}

// An accepted light or circulation command lifts an emergency-stop suspension
// for these outputs, because the operator has just asked for them again.
//
// A light override is not touched here: it holds until that light's own
// schedule is applied again, and nothing else -- a boundary, a phase change,
// dosing Start/Stop, a reconnection or a reboot -- releases it.
void afterOutputSettingChange(const hc::EngineEnv &env) {
  (void)env;
  actuator::setSchedulesSuspended(false);
  actuator::setSchedule(g_cfg.schedule);
}

void handleConfig(ControlMsg &m) {
  char out[400];
  const hc::EngineEnv env = makeEnv();
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, m.json, m.json_len);
  free(m.json);
  m.json = NULL;
  if (err || !doc["values"].is<JsonObjectConst>()) {
    resultJson(out, sizeof(out), false, "rejected", "invalid_json", "a 'values' object is required", m.request_id,
               0, NULL, NULL, 0);
    return finishRequest(m, 400, out);
  }
  const uint16_t current = hc::objectRevision(g_cfg, m.config_object);
  if (m.expected_revision != current) {
    resultJson(out, sizeof(out), false, "rejected", "stale_revision",
               "the configuration changed since it was loaded; reload and retry", m.request_id, 0, NULL,
               "current_revision", current);
    return finishRequest(m, 409, out);
  }
  hc::ConfigBundle &next = g_scratch_cfg;
  next = g_cfg;
  hc::ValidationError ve;
  memset(&ve, 0, sizeof(ve));
  if (!hc::applyObjectJson(m.config_object, doc["values"].as<JsonObjectConst>(), &next, &ve)) {
    char msg[168];
    snprintf(msg, sizeof(msg), "%s: %s", ve.field, ve.message);
    resultJson(out, sizeof(out), false, "rejected", "validation_failed", msg, m.request_id, 0, NULL, NULL, 0);
    return finishRequest(m, 400, out);
  }
  if (hc::configObjectAffectsControl(m.config_object)) {
    char reason[112];
    reason[0] = '\0';
    if (!g_engine.canApplyConfig(m.config_object, next, m.startup_policy, reason, sizeof(reason))) {
      resultJson(out, sizeof(out), false, "rejected", "not_allowed_in_current_state", reason, m.request_id, 0, NULL,
                 NULL, 0);
      return finishRequest(m, 409, out);
    }
  }
  if (m.config_object == hc::kObjInstallation) {
    // A flow calibration that changed is dated now (null without a clock).
    for (int i = 0; i < hc::kPumpCount; ++i) {
      hc::PumpConfig &a = next.install.pumps[i];
      const hc::PumpConfig &b = g_cfg.install.pumps[i];
      if (a.cal_volume_ul != b.cal_volume_ul || a.cal_duration_ms != b.cal_duration_ms || a.cal_method != b.cal_method) {
        a.cal_utc_ms = hc::isSetU32(a.rate_ul_per_s) ? env.utc_ms : hc::kNullI64;
      }
    }
  }
  if (m.config_object == hc::kObjTanks) {
    // A calibration that changed is dated now (null without a valid clock).
    for (uint8_t i = 0; i < hc::kTankCount; ++i) {
      hc::TankCalibration &a = next.tanks.tank[i].cal;
      const hc::TankCalibration &b = g_cfg.tanks.tank[i].cal;
      const bool same = a.kind == b.kind && a.count == b.count && a.source == b.source &&
                        memcmp(a.pts, b.pts, sizeof(a.pts)) == 0;
      if (!same) a.utc_ms = a.kind == hc::kTankCalNone ? hc::kNullI64 : env.utc_ms;
    }
  }
  bumpRevision(&next, m.config_object);
  if (!g_config.commit(next)) {
    resultJson(out, sizeof(out), false, "rejected", "configuration_write_failed",
               "the change could not be stored; nothing was applied", m.request_id, 0, NULL, NULL, 0);
    return finishRequest(m, 500, out);
  }
  g_engine.applyConfig(next, m.config_object, m.startup_policy, env);
  g_cfg = next;
  g_mode_persisted = true;
  emitConfigChanged(m.config_object, current, m.request_id, m.source, env);
  afterConfigApplied(m.config_object);
  // A light override or a circulation selection the operator just saved takes
  // effect now, with a real expiry and without an emergency-stop suspension
  // silently keeping the output OFF.
  if (m.config_object == hc::kObjSchedule) afterOutputSettingChange(makeEnv());
  resultJson(out, sizeof(out), true, "applied", NULL, NULL, m.request_id, 0, NULL, "revision",
             hc::objectRevision(g_cfg, m.config_object));
  finishRequest(m, 200, out);
}

void handleSecrets(ControlMsg &m) {
  char out[400];
  const hc::EngineEnv env = makeEnv();
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, m.json, m.json_len);
  memset(m.json, 0, m.json_len);
  free(m.json);
  m.json = NULL;
  if (err || !doc["values"].is<JsonObjectConst>()) {
    resultJson(out, sizeof(out), false, "rejected", "invalid_json", "a 'values' object is required", m.request_id,
               0, NULL, NULL, 0);
    return finishRequest(m, 400, out);
  }
  static hc::SecretConfig s;
  g_config.getSecrets(&s);
  hc::ValidationError ve;
  memset(&ve, 0, sizeof(ve));
  const bool valid = hc::applySecretsJson(doc["values"].as<JsonObjectConst>(), &s, &ve);
  doc.clear();
  if (!valid) {
    memset(&s, 0, sizeof(s));
    char msg[168];
    snprintf(msg, sizeof(msg), "%s: %s", ve.field, ve.message);
    resultJson(out, sizeof(out), false, "rejected", "validation_failed", msg, m.request_id, 0, NULL, NULL, 0);
    return finishRequest(m, 400, out);
  }
  const bool stored = g_config.commitSecrets(s);
  memset(&s, 0, sizeof(s));
  if (!stored) {
    resultJson(out, sizeof(out), false, "rejected", "secret_write_failed", "the credential could not be stored",
               m.request_id, 0, NULL, NULL, 0);
    return finishRequest(m, 500, out);
  }
  const uint16_t previous = g_cfg.network.revision;
  hc::ConfigBundle &next = g_scratch_cfg;
  next = g_cfg;
  bumpRevision(&next, hc::kObjNetwork);
  if (g_config.commit(next)) g_cfg = next;
  emitConfigChanged(hc::kObjNetwork, previous, m.request_id, m.source, env);
  maint::networkConfigChanged();
  mqtt::reconfigure();
  maint::otaCredentialChanged();
  resultJson(out, sizeof(out), true, "applied", NULL, NULL, m.request_id, 0, NULL, "revision", g_cfg.network.revision);
  finishRequest(m, 200, out);
}

// ---------------------------------------------------------------------------
//  Operator commands
// ---------------------------------------------------------------------------
void handleOperator(ControlMsg &m) {
  char out[400];
  const hc::EngineEnv env = makeEnv();
  const bool is_stop = m.op.type == hc::kOpStop;
  if (is_stop) actuator::requestStop(hc::kStopOperator);  // idempotent: already done by the caller
  // One rule for every producer (page, console): Arreter never depends on the
  // revision; everything else must carry the current one (hc_requests.h).
  const uint8_t rev = hc::checkControlRevision(is_stop, m.expected_control_revision != hc::kUnsetU32,
                                               m.expected_control_revision, g_engine.controlRevision());
  if (rev != hc::kCtlRevOk) {
    resultJson(out, sizeof(out), false, "rejected", hc::controlRevisionCheckCode(rev),
               rev == hc::kCtlRevMissing ? "send the control_revision shown by the interface"
                                         : "the controller state changed; review the current state and retry",
               m.request_id, 0, NULL, "current_control_revision", g_engine.controlRevision());
    return finishRequest(m, rev == hc::kCtlRevMissing ? 400 : 409, out);
  }
  const hc::OperatorResult r = g_engine.handle(m.op, env);
  deliverStart();
  const bool ok = r.status == hc::kOpStatusOk;
  resultJson(out, sizeof(out), ok, ok ? "accepted" : "rejected", r.code, r.message[0] ? r.message : NULL,
             m.request_id, r.action_id, r.batch_id[0] ? r.batch_id : NULL, NULL, 0);
  finishRequest(m, ok ? 200 : 409, out);
}

// ---------------------------------------------------------------------------
//  Lights, circulation, TOUT ARRÊTER, inventory
// ---------------------------------------------------------------------------
// The global manual mode is retired. Lights and circulation are commanded by
// editing their own settings (schedule.light1/light2/circulation_on), which
// goes through the ordinary configuration path; a dosing pump runs only as a
// finite dose. These handlers keep the request-id contract for the old
// endpoints so an outdated client gets a clear answer instead of a timeout.
void handleManualEnter(ControlMsg &m) {
  char out[400];
  resultJson(out, sizeof(out), false, "rejected", "manual_mode_retired",
             "lights and circulation are controlled from the Éclairage tab; pumps take finite doses",
             m.request_id, 0, NULL, NULL, 0);
  finishRequest(m, 410, out);
}

void handleManualExit(ControlMsg &m) {
  char out[400];
  resultJson(out, sizeof(out), true, "accepted", "manual_mode_retired", NULL, m.request_id, 0, NULL, NULL, 0);
  finishRequest(m, 200, out);
}

void handleManualOutput(ControlMsg &m) {
  char out[400];
  outputResultJson(out, sizeof(out), false, "manual_mode_retired",
                   "use the light schedule/override or the circulation selection", m);
  finishRequest(m, 410, out);
}

void handleAllOff(ControlMsg &m) {
  char out[400];
  actuator::allOff();  // idempotent: the caller already switched everything OFF
  const hc::EngineEnv env = makeEnv();
  const uint32_t interrupted = g_engine.status(env).active_action_id;
  hc::OperatorCommand op;
  hc::operatorCommandClear(&op);
  op.type = hc::kOpStop;
  op.all_outputs = 1;
  hc::copyString(op.request_id, sizeof(op.request_id), m.request_id);
  g_engine.handle(op, env);
  deliverStart();
  emitControlEvent(hc::kEvAllOutputsOff, 0xFF, false, actuator::generation(), hc::kUnsetU32, interrupted, m.request_id,
                   "tout_arreter", env);
  emitControlEvent(hc::kEvSchedulesSuspended, 0xFF, false, actuator::generation(), hc::kUnsetU32, 0, m.request_id,
                   "all_outputs_off", env);
  // The suspension is runtime state: it holds until the operator commands a
  // light or circulation again, and a reboot re-evaluates the schedules under
  // the existing safe-initialization policy.
  resultJson(out, sizeof(out), true, "accepted", "all_outputs_off",
             "lights and circulation stay OFF until you command them again", m.request_id, 0, NULL, NULL, 0);
  finishRequest(m, 200, out);
}

void handleResumeSchedules(ControlMsg &m) {
  char out[400];
  const hc::EngineEnv env = makeEnv();
  if (actuator::owner() == hc::kOwnerMaintenance) {
    resultJson(out, sizeof(out), false, "rejected", "maintenance_in_progress", NULL, m.request_id, 0, NULL, NULL, 0);
    return finishRequest(m, 409, out);
  }
  actuator::setSchedulesSuspended(false);
  emitControlEvent(hc::kEvSchedulesResumed, 0xFF, false, actuator::generation(), hc::kUnsetU32, 0, m.request_id,
                   "operator_resume_schedules", env);
  resultJson(out, sizeof(out), true, "accepted", "schedules_resumed", NULL, m.request_id, 0, NULL, NULL, 0);
  finishRequest(m, 200, out);
}

void handleInventory(ControlMsg &m) {
  char out[400];
  const hc::EngineEnv env = makeEnv();
  const uint8_t busy = (uint8_t)(actuator::busyPumps() | g_engine.runningPumps());
  const hc::OperatorResult r = g_engine.editInventory(m.inventory, busy, m.request_id, env);
  const bool ok = r.status == hc::kOpStatusOk;
  const uint16_t revision = m.inventory.slot < hc::kBottleCount ? g_engine.inventory().slots[m.inventory.slot].revision : 0;
  uint16_t http = 200;
  if (!ok) http = (strstr(r.code, "revision") != NULL || strstr(r.code, "running") != NULL) ? 409 : 400;
  resultJson(out, sizeof(out), ok, ok ? "applied" : "rejected", r.code, r.message[0] ? r.message : NULL, m.request_id,
             0, NULL, "bottle_revision", revision);
  finishRequest(m, http, out);
}

// ---------------------------------------------------------------------------
//  Maintenance
// ---------------------------------------------------------------------------
void handleMaintenance(ControlMsg &m) {
  char out[400];
  bool ok = false;
  const char *code = NULL;
  const char *message = NULL;
  switch (m.maint_action) {
  case kMaintInitControlStorage: {
    const uint8_t s = g_ledger_store.state();
    if (s == kLedgerOk || s == kLedgerFresh) {
      code = "control_storage_healthy";
      message = "control storage is healthy; it is never erased while it holds a readable ledger";
      break;
    }
    if (g_engine.dosingActive() || actuator::busyPumps() != 0) {
      code = "stop_dosing_first";
      break;
    }
    actuator::requestStop(hc::kStopFault);
    ok = g_ledger_store.initializeStorage();
    if (ok) {
      hc::LedgerState *fresh_ptr = new (std::nothrow) hc::LedgerState();
      if (fresh_ptr == NULL) {
        code = "out_of_memory";
        ok = false;
        break;
      }
      hc::LedgerState &fresh = *fresh_ptr;
      hc::ledgerInit(&fresh);
      bool persisted = false;
      g_boot_seq = g_ledger_store.advanceBootSeq(&persisted);
      g_ledger_loaded = g_ledger_store.save(fresh);
      // A re-initialization keeps what the PHEC worker holds and a sensor
      // fault the operator has not acknowledged.
      const hc::EngineStatus before = g_engine.status(makeEnv());
      g_engine.begin(g_cfg, fresh, g_ledger_loaded, makeEnv(), &g_ports);
      delete fresh_ptr;
      if (before.sensor_fault_latched) g_engine.restoreSensorFault(before.sensor_fault_code);
      if (before.sensor_maintenance != hc::kMaintNone) {
        hc::OperatorCommand op;
        hc::operatorCommandClear(&op);
        op.type = hc::kOpSensorMaintenance;
        op.maint_kind = before.sensor_maintenance;
        g_engine.handle(op, makeEnv());
      }
      code = g_ledger_loaded ? "control_storage_initialized" : "control_storage_write_failed";
      ok = g_ledger_loaded;
    } else {
      code = "control_storage_initialization_failed";
    }
    break;
  }
  case kMaintInitConfigStorage: {
    const uint8_t s = g_config.state();
    if (s == kCfgLoaded || s == kCfgDefaultsSaved) {
      code = "config_storage_healthy";
      break;
    }
    ok = g_config.initializeStorage();
    code = ok ? "config_storage_initialized" : "config_storage_initialization_failed";
    break;
  }
  case kMaintReboot:
    if (g_engine.dosingActive() || actuator::busyPumps() != 0) {
      code = "stop_dosing_first";
      break;
    }
    ok = true;
    code = "rebooting";
    maint::requestReboot(1500);
    break;
  case kMaintApEnable:
    ok = maint::enableAp();
    code = ok ? "maintenance_ap_enabled" : "maintenance_ap_failed";
    break;
  case kMaintApDisable:
    maint::disableAp();
    ok = true;
    code = "maintenance_ap_disabled";
    break;
  default:
    code = "unknown_action";
    break;
  }
  resultJson(out, sizeof(out), ok, ok ? "accepted" : "rejected", code, message, m.request_id, 0, NULL, NULL, 0);
  finishRequest(m, ok ? 200 : 409, out);
}

void handleCounterReset(ControlMsg &m) {
  char out[400];
  const hc::EngineEnv env = makeEnv();
  actuator::resetDisplayCounters(m.pump);
  emitControlEvent(hc::kEvRuntimeCounterReset, m.pump < 0 ? 0xFF : (uint8_t)m.pump, false, actuator::generation(),
                   hc::kUnsetU32, 0, m.request_id, "display_counters_only_budgets_unchanged", env);
  resultJson(out, sizeof(out), true, "accepted", "display_counters_reset", NULL, m.request_id, 0, NULL, NULL, 0);
  finishRequest(m, 200, out);
}

// ---------------------------------------------------------------------------
//  Periodic work
// ---------------------------------------------------------------------------
hc::InventoryLive inventoryLive() {
  hc::InventoryLive live;
  hc::inventoryLiveClear(&live);
  for (uint8_t p = 0; p < hc::kPumpCount; ++p) {
    live.pump_roles[p] = g_cfg.install.pumps[p].role;
    live.unsaved_ul[p] = 0;  // no unpersisted manual-latch consumption exists any more
    const uint32_t rate = g_cfg.install.pumps[p].rate_ul_per_s;
    if (rate != hc::kUnsetU32 && rate > 0) live.rate_known |= (uint8_t)(1u << p);
  }
  live.manual_running = 0;
  return live;
}

// One sample per publication period, built only when it can be published now
// and only from a PHEC frame newer than the previous sample: a frame is one
// sample, identified by (node_id, boot_id, sample_sequence), never re-stamped.
void publishLiveSample(const hc::EngineEnv &env) {
  if (!mqtt::acceptingRecords()) return;
  static PhecSnap phec;
  ActuatorSnap act;
  if (!g_state.lock(50)) return;
  phec = g_state.mut().phec;
  act = g_state.mut().act;
  g_state.unlock();
  if (phec.seq == 0 || phec.seq == g_last_sample_seq) return;  // never a pretend fresh frame
  g_last_sample_seq = phec.seq;

  const hc::EngineStatus st = g_engine.status(env);
  const uint64_t now_us = monoUs();
  static hc::SampleV1 s;
  hc::sampleClear(&s);
  g_time.stamp(phec.rx_mono_us, &s.time);
  s.duration_us = 0;
  s.sample_seq = phec.seq;
  s.link_state = phec.link;
  s.measurement_state = phec.measurement;
  s.ph_gate = phec.ph_gate;
  s.ec_gate = phec.ec_gate;
  hc::PhecMeasurement m;
  memset(&m, 0, sizeof(m));
  for (int i = 0; i < 5; ++i) {
    m.raw[i] = phec.raw[i];
    m.value[i] = phec.value[i];
    m.decoded[i] = phec.decoded[i];
    m.quality[i] = phec.quality[i];
  }
  const uint32_t age_ms = now_us > phec.rx_mono_us ? (uint32_t)((now_us - phec.rx_mono_us) / 1000ull) : 0u;
  hc::sampleFromMeasurement(m, phec.ph_control, phec.ec_control_uscm, age_ms, &s);
  s.mode = st.mode;
  s.phase = st.phase;
  s.action_state = st.action_state;
  s.hold_reason = st.hold_reason;
  s.inhibitions = st.inhibitions;
  s.alarms = st.alarms;
  s.mix_remaining_s = st.mix_remaining_s;
  s.cooldown_remaining_s = st.cooldown_remaining_s;
  s.next_decision_s = st.next_decision_s;
  s.active_action_id = st.active_action_id;
  s.volume_ml = st.batch_active ? st.volume_ml : 0;
  s.volume_basis = st.volume_basis;
  s.volume_age_s = st.volume_age_s;
  s.volume_expired = st.volume_expired ? 1 : 0;
  for (int i = 0; i < 4; ++i) {
    s.pump_est_ul[i] = st.pump_est_ul[i];
    s.pump_uncertain_ul[i] = st.pump_uncertain_ul[i];
  }
  s.outputs_commanded = act.commanded;
  s.circulation_reason = act.circulation_reason;

  // Validity follows the loops actually selected: pH (and temperature) for a
  // pH session, EC for an EC session, both for both.
  const uint32_t max_age = g_cfg.sensor.freshness_ms;
  const bool fresh = age_ms <= max_age;
  const bool ph_ok = s.ph.value != hc::kUnsetI32 && fresh;
  const bool ec_ok = s.ec.value != hc::kUnsetI32 && fresh;
  const bool temp_ok = s.temp.value != hc::kUnsetI32;
  const bool need_ph = g_cfg.control.ph_enabled != 0;
  const bool need_ec = g_cfg.control.ec_enabled != 0;
  s.sample_valid = ((!need_ph || ph_ok) && (!need_ec || ec_ok) && temp_ok && fresh) ? 1 : 0;
  uint8_t n = 0;
  if (s.ph.value == hc::kUnsetI32) {
    s.errors[n++] = hc::kSErrPhUnavailable;
  } else if (!ph_ok) {
    s.errors[n++] = hc::kSErrPhStale;
  }
  if (need_ec) {
    if (s.ec.value == hc::kUnsetI32) {
      s.errors[n++] = hc::kSErrEcUnavailable;
    } else if (!ec_ok) {
      s.errors[n++] = hc::kSErrEcStale;
    }
  }
  if (phec.link != hc::kLinkOnline && n < 4) s.errors[n++] = hc::kSErrLinkNotOnline;
  if (!temp_ok && n < 4) s.errors[n++] = hc::kSErrTemperatureInvalid;
  s.error_count = n;

  static hc::SampleContextV1 ctx;
  char source[64];
  g_time.source(source, sizeof(source));
  hc::contextFromConfig(g_cfg, st.batch_active ? st.batch_id : "", source, st.ec_loop.target, phec.calibration_rev,
                        &ctx);
  ctx.simulated_source = phec.simulated ? 1 : 0;
  hc::SampleLiveExtras extras;
  hc::sampleExtrasClear(&extras);
  extras.output_owner = act.owner;
  extras.output_generation = act.generation;
  extras.schedules_suspended = act.schedules_suspended ? 1 : 0;
  extras.ec_loop_enabled = st.ec_loop.enabled ? 1 : 0;
  extras.ph_loop_enabled = st.ph_loop.enabled ? 1 : 0;
  extras.inventory = &g_engine.inventory();  // copied by offerSample
  extras.inventory_live = inventoryLive();
  mqtt::offerSample(s, ctx, extras, env.now_ms);
}

void publishSnapshot(const hc::EngineStatus &st) {
  const hc::InventoryLive live = inventoryLive();
  if (!g_state.lock(20)) return;
  ControlSnap &c = g_state.mut().ctl;
  c.st = st;
  c.sensor_stop_latency_us = g_stop_latency_us;
  c.sensor_stop_latency_max_us = g_stop_latency_max_us;
  c.uncertain_count = 0;
  const hc::LedgerState &l = g_engine.ledger();
  for (uint8_t i = 0; i < l.ring_count && c.uncertain_count < 8; ++i) {
    const hc::ActionEntry *e = hc::ledgerAt(l, i);
    if (e == NULL || (e->outcome != hc::kOutInterrupted && e->outcome != hc::kOutUncertainReboot)) continue;
    UncertainAction &u = c.uncertain[c.uncertain_count++];
    u.action_id = e->action_id;
    u.pump = e->pump;
    u.kind = e->kind;
    u.outcome = e->outcome;
    u.requested_ul = e->requested_ul;
    u.reserved_ul = e->reserved_ul;
    u.commanded_ms = e->commanded_ms;
    u.elapsed_ms = e->elapsed_ms;
  }
  // Bounded action outcomes, newest first: what a browser needs to bind a
  // measured volume to the trial it started. The ring is the same one already
  // kept for recovery; nothing extra is stored.
  c.result_count = 0;
  c.boot_seq = g_boot_seq;
  for (int8_t i = (int8_t)l.ring_count - 1; i >= 0 && c.result_count < kActionResults; --i) {
    const hc::ActionEntry *e = hc::ledgerAt(l, (uint8_t)i);
    if (e == NULL || e->action_id == 0) continue;
    ActionResult &a = c.results[c.result_count++];
    a.action_id = e->action_id;
    a.boot_seq = e->boot_seq;
    a.pump = e->pump;
    a.kind = e->kind;
    a.outcome = e->outcome;
    a.into_reservoir = e->into_reservoir;
    a.requested_ul = e->requested_ul;
    a.commanded_ms = e->commanded_ms;
    a.elapsed_ms = e->elapsed_ms;
    a.estimated_ul = e->estimated_ul;
  }
  c.config_revision = g_cfg.config_revision;
  // An index past the array is undefined behaviour: GCC then dropped this
  // loop's exit test and the stores ran on through memory (the revision-7
  // boot crash, found with a hardware watchpoint). The array must hold every
  // object.
  static_assert(sizeof(ControlSnap::object_rev) / sizeof(ControlSnap::object_rev[0]) > hc::kObjLast,
                "ControlSnap::object_rev must hold every ConfigObject");
  for (uint8_t o = hc::kObjProfile; o <= hc::kObjLast; ++o) c.object_rev[o] = hc::objectRevision(g_cfg, o);
  c.updated_us = monoUs();
  c.ledger_available = g_ledger_store.available();
  c.ledger_writes = g_ledger_store.writes();
  c.ledger_failures = g_ledger_store.failures();
  c.queue_drops = g_queue_drops;
  c.inventory = l.inventory;
  c.inventory_live = live;
  memcpy(c.recent, g_recent, sizeof(g_recent));
  c.recent_count = g_recent_count;
  c.recent_seq = g_recent_seq;
  c.mode_persisted = g_mode_persisted;
  g_state.mut().stor.config_state = g_config.state();
  g_state.mut().stor.ledger_state = g_ledger_store.state();
  g_state.unlock();
}

void handleSensorMaint(ControlMsg &m) {
  const hc::OperatorResult r = g_engine.handle(m.op, makeEnv());
  g_smr.seq = m.generation;
  g_smr.ok = r.status == hc::kOpStatusOk;
  hc::copyString(g_smr.code, sizeof(g_smr.code), r.code);
  if (g_smr_sem != NULL) xSemaphoreGive(g_smr_sem);
}

// The sensor-fault latch survives a reset: the session it ended is already
// recorded as ended, and Départ stays refused until it is acknowledged.
void persistSensorLatch(const hc::EngineStatus &st) {
  if (st.sensor_fault_latched == g_latch_persisted) return;
  uint8_t blob[34];
  blob[0] = st.sensor_fault_latched ? 1 : 0;
  const size_t n = strnlen(st.sensor_fault_code, sizeof(st.sensor_fault_code) - 1);
  blob[1] = (uint8_t)n;
  memcpy(blob + 2, st.sensor_fault_code, n);
  if (g_ledger_store.saveBlob(kFaultKey, blob, 2 + n)) g_latch_persisted = st.sensor_fault_latched;
}

void dispatch(ControlMsg &m) {
  const hc::EngineEnv env = makeEnv();
  switch (m.type) {
  case kCtlSensorMaint: handleSensorMaint(m); break;
  case kCtlOperator: handleOperator(m); break;
  case kCtlConfig: handleConfig(m); break;
  case kCtlSecrets: handleSecrets(m); break;
  case kCtlOtaEnter:
    actuator::setMaintenance(true);
    g_engine.enterOta(env);
    deliverStart();
    if (m.notify != NULL) xTaskNotifyGive(m.notify);
    break;
  case kCtlOtaExit:
    g_engine.exitOta(m.flag, env);
    actuator::setMaintenance(false);
    break;
  case kCtlMaintenance: handleMaintenance(m); break;
  case kCtlCounterReset: handleCounterReset(m); break;
  case kCtlManualEnter: handleManualEnter(m); break;
  case kCtlManualExit: handleManualExit(m); break;
  case kCtlManualOutput: handleManualOutput(m); break;
  case kCtlAllOff: handleAllOff(m); break;
  case kCtlResumeSchedules: handleResumeSchedules(m); break;
  case kCtlInventory: handleInventory(m); break;
  default:
    if (m.json != NULL) free(m.json);
    break;
  }
}

void run(void *) {
  esp_task_wdt_add(NULL);
  uint64_t last_tick_ms = 0, last_sample_ms = 0, last_snapshot_ms = 0;
  uint32_t cfg_seen = g_cfg.config_revision;
  for (;;) {
    esp_task_wdt_reset();
    static ControlMsg m;
    if (xQueueReceive(g_queue, &m, pdMS_TO_TICKS(20)) == pdTRUE) dispatch(m);

    actuator::service(monoUs());
    hc::DoseRecord rec;
    while (actuator::takeFinishedDose(&rec)) {
      g_engine.onDoseEnded(rec.action_id, rec.elapsed_ms, rec.interrupted ? hc::kEndInterrupted : hc::kEndCompleted,
                           makeEnv());
      deliverStart();
    }

    // A configuration committed outside this task: adopt it.
    if (g_config.revision() != cfg_seen) {
      hc::ConfigBundle &latest = g_scratch_cfg;
      g_config.get(&latest);
      if (latest.config_revision != g_cfg.config_revision) {
        g_cfg = latest;
        g_engine.applyConfig(g_cfg, hc::kObjNetwork, hc::kStartupPolicyKeep, makeEnv());
        actuator::setSchedule(g_cfg.schedule);
      }
      cfg_seen = g_config.revision();
    }

    hc::Observation obs;
    if (xQueueReceive(g_obs_queue, &obs, 0) == pdTRUE) {
      g_obs_published_us = obs.published_us;
      g_engine.onObservation(obs, makeEnv());
      deliverStart();
    }
    // Every iteration, on the engine's own clock: a fault gate or an expired
    // reading stops the dosing outputs now, not at the next one-second tick.
    if (g_engine.guard(makeEnv())) deliverStart();

    const uint64_t now_ms = monoUs() / 1000ull;
    if (now_ms - last_tick_ms >= 1000ull) {
      last_tick_ms = now_ms;
      const hc::EngineEnv env = makeEnv();
      g_engine.tick(env);
      deliverStart();
    }
    const uint32_t period_ms = g_cfg.timing.archive_period_ms < 1000u ? 1000u : g_cfg.timing.archive_period_ms;
    if (now_ms - last_sample_ms >= period_ms) {
      last_sample_ms = now_ms;
      publishLiveSample(makeEnv());
    }
    if (now_ms - last_snapshot_ms >= 500ull) {
      last_snapshot_ms = now_ms;
      const hc::EngineStatus st = g_engine.status(makeEnv());
      persistSensorLatch(st);
      publishSnapshot(st);
    }
  }
}

}  // namespace

bool begin(uint16_t boot_seq) {
  if (g_engine_ptr == NULL) g_engine_ptr = new (std::nothrow) hc::Engine();
  if (g_requests_ptr == NULL) g_requests_ptr = new (std::nothrow) hc::RequestCache();
  if (g_engine_ptr == NULL || g_requests_ptr == NULL) {
    log_e("control: not enough memory for the controller; dosing stays off");
    return false;
  }
  g_boot_seq = boot_seq;
  g_req_mutex = xSemaphoreCreateMutex();
  g_queue = xQueueCreate(app::kControlQueueDepth, sizeof(ControlMsg));
  g_obs_queue = xQueueCreate(1, sizeof(hc::Observation));
  g_smr_sem = xSemaphoreCreateBinary();
  if (g_queue == NULL || g_obs_queue == NULL || g_req_mutex == NULL || g_smr_sem == NULL) return false;

  g_config.get(&g_cfg);
  // Outputs are all OFF. The stored light schedules and the operator's
  // circulation selection are evaluated from here under the existing safe
  // initialization policy; nothing is replayed.
  actuator::setSchedule(g_cfg.schedule);
  actuator::setSchedulesSuspended(false);
  g_manual_at_boot = false;

  // Boot-only: taken from the heap and returned once the engine holds its
  // copy, instead of a static that would keep 1.7 KB for the life of the node.
  hc::LedgerState *boot = new (std::nothrow) hc::LedgerState();
  if (boot == NULL) {
    log_e("control: not enough memory to load the dose ledger; dosing stays off");
    return false;
  }
  hc::LedgerState &boot_ledger = *boot;
  hc::ledgerInit(&boot_ledger);
  bool found = false;
  g_ledger_loaded = g_ledger_store.available() && g_ledger_store.load(&boot_ledger, &found);
  if (!g_ledger_loaded) hc::ledgerInit(&boot_ledger);
  // An older firmware's stores: what needs the configuration AND the ledger
  // (the active session's volume, the waits its action ring still owes) is
  // carried over here, before the controller starts (hc_migration.h).
  const uint16_t cfg_from = g_config.migratedFrom();
  hc::completeMigration(&g_cfg, &boot_ledger, cfg_from, g_ledger_loaded ? g_ledger_store.loadedFormat() : 0,
                        &g_migration);
  const hc::EngineEnv env = makeEnv();
  // Boot recovery runs inside begin(): intents and run markers become
  // uncertain, an active batch enters RECOVERY_HOLD, nothing is replayed.
  g_engine.begin(g_cfg, boot_ledger, g_ledger_loaded, env, &g_ports);
  delete boot;
  const hc::EngineStatus st = g_engine.status(env);
  g_uncertain_at_boot = st.uncertain_actions;
  g_bottles_uncertain_at_boot = st.bottles_uncertain;
  if (g_ledger_loaded) {
    hc::LegacyBundleExtras extras;
    if (g_config.takeFormat1Extras(&extras)) g_engine.migrateFormat1Capacities(extras.bottle_capacity_ul, env);
    if (g_ledger_store.loadedFormat() == 1) g_ledger_store.save(g_engine.ledger());  // stored once as format 2
  }
  if (g_config.takeBeforePhec()) {
    // First boot on the PHEC source: a session that ran on the analog
    // interpretation is ENDED (its accounting stays), never resumed.
    g_migration.session_ended = g_engine.ledger().batch.active != 0;
    g_engine.endSessionForSourceChange(env);
  }
  if (g_migration.ledger_changed && g_ledger_loaded) g_ledger_store.save(g_engine.ledger());
  if (cfg_from != 0) {
    // Only now, with the session ended and the ledger saved, does the
    // configuration take the current format (config_store.h).
    g_config.commitMigrated(g_cfg);
    if (g_migration.config_from != 0) logMigration(g_migration);
  }
  {
    uint8_t blob[34];
    size_t n = 0;
    if (g_ledger_store.loadBlob(kFaultKey, blob, sizeof(blob), &n) && n >= 2 && blob[0] == 1) {
      char code[32];
      const size_t len = blob[1] < sizeof(code) - 1 ? blob[1] : sizeof(code) - 1;
      memcpy(code, blob + 2, len < n - 2 ? len : n - 2);
      code[len < n - 2 ? len : n - 2] = '\0';
      g_engine.restoreSensorFault(code);
      g_latch_persisted = true;
    }
  }
  publishSnapshot(g_engine.status(env));
  return xTaskCreatePinnedToCore(&run, "control", app::kControlStack, NULL, app::kControlPrio, &g_task, 1) == pdPASS;
}

bool post(const ControlMsg &m, uint32_t wait_ms) {
  if (g_queue == NULL) return false;
  if (xQueueSend(g_queue, &m, pdMS_TO_TICKS(wait_ms)) == pdTRUE) return true;
  ++g_queue_drops;
  return false;
}

void postObservation(const hc::Observation &o) {
  if (g_obs_queue != NULL) xQueueOverwrite(g_obs_queue, &o);
}

bool sensorMaintenance(uint8_t kind, char *code, size_t cap, uint32_t timeout_ms) {
  if (g_queue == NULL || g_smr_sem == NULL) {
    hc::copyString(code, cap, "controller_unavailable");
    return false;
  }
  ControlMsg m;
  controlMsgClear(&m, kCtlSensorMaint);
  m.op.type = hc::kOpSensorMaintenance;
  m.op.maint_kind = kind;
  m.generation = ++g_smr_seq;
  snprintf(m.op.request_id, sizeof(m.op.request_id), "phec-maint-%lu", (unsigned long)m.generation);
  hc::copyString(m.source, sizeof(m.source), "phec_service");
  xSemaphoreTake(g_smr_sem, 0);  // a late answer to an earlier call is discarded
  if (!post(m, 100)) {
    hc::copyString(code, cap, "controller_busy");
    return false;
  }
  const uint64_t until = monoUs() + (uint64_t)timeout_ms * 1000ull;
  while (monoUs() < until) {
    if (xSemaphoreTake(g_smr_sem, pdMS_TO_TICKS(20)) == pdTRUE && g_smr.seq == m.generation) {
      hc::copyString(code, cap, g_smr.code);
      return g_smr.ok;
    }
  }
  hc::copyString(code, cap, "controller_timeout");
  return false;
}

uint8_t beginRequest(const char *request_id, uint64_t body_hash, hc::RequestRecord *existing) {
  if (g_req_mutex == NULL || g_requests_ptr == NULL) return hc::kReqBusy;
  xSemaphoreTake(g_req_mutex, portMAX_DELAY);
  const uint8_t r = g_requests.begin(request_id, body_hash, monoUs() / 1000ull, existing);
  xSemaphoreGive(g_req_mutex);
  return r;
}

void completeRequest(const char *request_id, uint64_t body_hash, uint16_t http_status, const char *json) {
  if (g_req_mutex == NULL || g_requests_ptr == NULL) return;
  xSemaphoreTake(g_req_mutex, portMAX_DELAY);
  g_requests.complete(request_id, body_hash, http_status, json, monoUs() / 1000ull);
  xSemaphoreGive(g_req_mutex);
}

bool lookupRequest(const char *request_id, hc::RequestRecord *out) {
  if (g_req_mutex == NULL || g_requests_ptr == NULL) return false;
  xSemaphoreTake(g_req_mutex, portMAX_DELAY);
  const bool found = g_requests.lookup(request_id, out);
  xSemaphoreGive(g_req_mutex);
  return found;
}

bool enterOta(uint32_t timeout_ms) {
  // The outputs go OFF at once; the barrier then waits for the ledger commit.
  actuator::setMaintenance(true);
  ControlMsg m;
  controlMsgClear(&m, kCtlOtaEnter);
  m.notify = xTaskGetCurrentTaskHandle();
  xTaskNotifyStateClear(NULL);
  if (!post(m, 100)) return false;
  return ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms)) > 0;
}

void exitOta(bool success) {
  ControlMsg m;
  controlMsgClear(&m, kCtlOtaExit);
  m.flag = success;
  post(m, 100);
}

uint32_t uncertainActionsAtBoot() { return g_uncertain_at_boot; }
uint8_t bottlesUncertainAtBoot() { return g_bottles_uncertain_at_boot; }
bool ledgerLoaded() { return g_ledger_loaded; }

void writeMigration(hc::JsonWriter &w) { hc::writeMigrationJson(w, g_migration); }
bool manualModeAtBoot() { return g_manual_at_boot; }
TaskHandle_t taskHandle() { return g_task; }

}  // namespace control
