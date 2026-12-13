// gen_fixtures.cpp -- writes the localt.hydroponics.v1 wire fixtures from the
// REAL hydro_core serializers, so documentation and PC-side tests can never
// drift from what the firmware transmits.
//
// Outputs:
//   <fixtures>/valid/*.json      records exactly as serialized
//   <fixtures>/invalid/*.json    deliberate contract violations (for parsers)
//   <golden header>              C string literals checked by test_records,
//                                freezing the live-only wire bytes
//
// Build and run: tools/gen_fixtures.ps1

#include <cstdio>
#include <cstring>
#include <string>

#include "hc_config.h"
#include "hc_engine.h"
#include "hc_fixtures.h"
#include "hc_inventory.h"
#include "hc_json_writer.h"
#include "hc_live.h"
#include "hc_outputs.h"
#include "hc_outputs.h"
#include "hc_records.h"

using namespace hc;

namespace {

std::string g_golden;
bool g_ok = true;

bool writeFile(const std::string &path, const std::string &content) {
  if (content.empty()) {
    fprintf(stderr, "no content for %s\n", path.c_str());
    g_ok = false;
    return false;
  }
  FILE *f = fopen(path.c_str(), "wb");
  if (f == NULL) {
    fprintf(stderr, "cannot write %s\n", path.c_str());
    g_ok = false;
    return false;
  }
  fwrite(content.data(), 1, content.size(), f);
  fputc('\n', f);
  fclose(f);
  printf("  %-62s %5u bytes\n", path.c_str(), (unsigned)content.size());
  return true;
}

void addGolden(const char *name, const std::string &json) {
  g_golden += "static const char ";
  g_golden += name;
  g_golden += "[] =\n    \"";
  for (size_t i = 0; i < json.size(); ++i) {
    const char c = json[i];
    if (c == '"' || c == '\\') g_golden += '\\';
    g_golden += c;
    if (i % 96 == 95 && i + 1 < json.size()) g_golden += "\"\n    \"";
  }
  g_golden += "\";\n\n";
}

// An invalid fixture must differ from its valid source: a missing anchor is an
// error, never a silently valid "invalid" fixture.
std::string replaceOnce(const std::string &s, const std::string &from, const std::string &to) {
  const size_t at = s.find(from);
  if (at == std::string::npos) {
    fprintf(stderr, "mutation anchor not found: %s\n", from.c_str());
    g_ok = false;
    return std::string();
  }
  return s.substr(0, at) + to + s.substr(at + from.size());
}

std::string sampleJson(const SampleV1 &s, const SampleContextV1 *ctx, const RecordOrigin &o,
                       const SampleLiveExtras *x) {
  static char buf[kMaxRecordJson + 1];
  const size_t n = sampleToJson(s, ctx, o, x, buf, sizeof(buf));
  if (n == 0) {
    fprintf(stderr, "sample %llu did not serialize\n", (unsigned long long)s.record_seq);
    g_ok = false;
  }
  return std::string(buf, n);
}

std::string eventJson(const EngineEvent &e, uint64_t seq, const RecordTime &t, const RecordOrigin &o) {
  static char buf[kMaxRecordJson + 1];
  const size_t n = engineEventToJson(e, seq, t, o, 7, "192.168.1.50", buf, sizeof(buf));
  if (n == 0) {
    fprintf(stderr, "event %u did not serialize\n", (unsigned)e.type);
    g_ok = false;
  }
  return std::string(buf, n);
}

const char kExampleRequestId[] = "6f1c2a9e-4b0d-4e8a-9c1b-2f5a7d3e8b10";

// One populated event per event kind, so every body shape the firmware can
// emit has a serializer-generated fixture. Values are illustrative.
void populateKind(EngineEvent *e, uint16_t type) {
  engineEventClear(e);
  e->type = type;
  copyString(e->batch_id, sizeof(e->batch_id), "b3-12");
  e->mode = kModePhEcAuto;
  e->phase = kPhaseMaintenance;
  e->prior_phase = kPhaseMaintenance;
  e->hold_reason = kHoldNone;
  switch (type) {
  case kEvActionIntent:
  case kEvActionStarted:
  case kEvActionEnded:
  case kEvActionRefused:
  case kEvActionReconciled:
    e->action_id = 58;
    e->op_id = 31;
    e->pump = 3;
    e->role = kRolePhDown;
    e->kind = kKindPhCorrection;
    e->outcome = type == kEvActionEnded        ? kOutCompleted
                 : type == kEvActionRefused    ? kOutRefused
                 : type == kEvActionReconciled ? kOutReconciled
                                               : kOutIntent;
    e->requested_ul = 2000;
    e->commanded_ms = 2000;
    e->elapsed_ms = 2004;
    e->estimated_ul = type == kEvActionReconciled ? 1500 : 2004;
    e->reserved_ul = 2004;
    e->u1 = 1;     // into the reservoir
    e->u2 = 1000;  // delivery rate, uL/s
    copyString(e->code, sizeof(e->code), type == kEvActionRefused ? "hourly_budget_exhausted" : "ph_correction");
    if (type == kEvActionReconciled) copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    break;
  case kEvHoldEntered:
  case kEvRecoveryHold:
    e->phase = type == kEvRecoveryHold ? kPhaseRecoveryHold : kPhaseFaultHold;
    e->hold_reason = kHoldActionInterrupted;
    copyString(e->code, sizeof(e->code),
               type == kEvRecoveryHold ? "batch_active_at_reset" : "required_input_invalid_or_stale");
    if (type == kEvRecoveryHold) {
      e->prior_phase = kPhaseStartup;
      e->u1 = 1;
      e->u2 = 10000;
      e->action_id = 12;
    }
    break;
  case kEvHoldCleared:
  case kEvPaused:
  case kEvResumed:
  case kEvOperatorStop:
    e->phase = (type == kEvPaused || type == kEvOperatorStop) ? kPhasePaused : kPhaseMaintenance;
    copyString(e->code, sizeof(e->code),
               type == kEvHoldCleared ? "operator_rearm"
               : type == kEvPaused    ? "automatic_dosing_paused"
               : type == kEvResumed   ? "recovery_continue"
                                      : "running_action_stopping");
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    if (type == kEvOperatorStop) e->action_id = 58;
    break;
  case kEvAlarmRaised:
  case kEvAlarmCleared:
    e->bits = kAlmPhWarnHigh;
    e->channel = 0;
    e->v1 = 6350;
    break;
  case kEvAlarmAcknowledged:
    e->bits = kAlmPhWarnHigh | kAlmVolumeDue;
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    break;
  case kEvBatchCreated:
    e->phase = kPhaseBaseline;
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    e->u1 = 40000;
    e->u2 = kVolOperatorEntered;
    e->v1 = 7;
    copyString(e->code, sizeof(e->code), "baseline_mixing_started");
    break;
  case kEvBatchEnded:
    e->phase = kPhaseIdle;
    e->u1 = 45000;
    e->u2 = 14;
    e->v1 = 3;
    e->v2 = 0;
    e->reserved_ul = 0;
    copyString(e->code, sizeof(e->code), "operator_end_batch");
    break;
  case kEvBaselineComplete:
    e->phase = kPhaseStartup;
    e->prior_phase = kPhaseBaseline;
    e->v1 = 7100;
    e->v2 = 180;
    copyString(e->code, sizeof(e->code), "stable_baseline_accepted");
    break;
  case kEvStartupComplete:
    e->prior_phase = kPhaseStartup;
    e->u1 = 8;
    e->requested_ul = 40000;
    e->reserved_ul = 40000;
    copyString(e->code, sizeof(e->code), "startup_recorded_complete");
    break;
  case kEvModeChanged:
    e->phase = kPhasePaused;
    e->prior_phase = kPhasePaused;
    e->u1 = kModeMonitor;
    e->u2 = kModePhEcAuto;
    copyString(e->code, sizeof(e->code), "operator_configuration");
    break;
  case kEvBudgetHold:
    copyString(e->code, sizeof(e->code), "daily_budget_exhausted");
    break;
  case kEvSensorFault:
    // The fault stop of a running session: the PHEC link went offline during
    // a pH correction, every dosing output was commanded OFF and latched.
    e->channel = 0xFF;
    e->u1 = kLinkOffline;
    e->v1 = kGateOffline;
    e->v2 = kGateOffline;
    e->action_id = 58;
    copyString(e->code, sizeof(e->code), "offline");
    break;
  case kEvSensorRecovered:
    e->channel = 1;
    e->u1 = 42000;
    copyString(e->code, sizeof(e->code), "fresh_valid_acquisitions");
    break;
  case kEvSensorMaintenance:
    e->phase = kPhaseIdle;
    e->prior_phase = kPhaseIdle;
    e->u1 = kMaintCalibrationPh;
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code), "maintenance_granted");
    break;
  case kEvSensorFaultAcknowledged:
    e->phase = kPhaseIdle;
    e->prior_phase = kPhaseIdle;
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code), "offline");
    break;
  case kEvResponseCheck:
    e->channel = 0;
    e->u1 = 2;
    e->u2 = 0;
    e->v1 = 6120;
    e->v2 = 5980;
    e->v3 = 30;
    copyString(e->code, sizeof(e->code), "expected_direction");
    break;
  case kEvWaterTopUp:
  case kEvVolumeConfirmed:
  case kEvSolutionReplaced:
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    e->u1 = 40000;
    e->u2 = type == kEvVolumeConfirmed ? 40000 : 45000;
    e->v1 = type == kEvWaterTopUp ? 5000 : kUnsetI32;
    e->v2 = type == kEvWaterTopUp ? kVolTopUpComputed : kVolOperatorEntered;
    break;
  case kEvScheduleSkipped:
    e->mode = kModePhAutoScheduled;
    e->u1 = 13622880;
    copyString(e->code, sizeof(e->code), "grace_expired_without_eligibility");
    break;
  case kEvManualModeEntered:
    e->mode = kModeManual;
    e->phase = kPhasePaused;
    e->u1 = kModePhEcAuto;  // previous mode
    e->u2 = 1;              // active batch paused
    e->action_id = 58;      // pulse interrupted by the transition
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code), "outputs_off_manual_ownership");
    break;
  case kEvManualModeExited:
    e->mode = kModeMonitor;
    e->phase = kPhasePaused;
    e->u1 = kModeMonitor;  // next mode
    e->u2 = 1;             // batch needs a manual-intervention review
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code), "outputs_off_schedules_suspended");
    break;
  case kEvManualOutput:
    e->mode = kModeManual;
    e->phase = kPhasePaused;
    e->u1 = kOutPump2;
    e->u2 = 0;              // switched OFF
    e->v1 = 5;              // output generation the request named
    e->elapsed_ms = 12500;  // latched ON time of this run
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code), "operator_toggle");
    break;
  case kEvAllOutputsOff:
    e->phase = kPhasePaused;
    e->v1 = 6;
    e->action_id = 58;
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code), "tout_arreter");
    break;
  case kEvSchedulesSuspended:
  case kEvSchedulesResumed:
    e->mode = kModeMonitor;
    e->phase = kPhasePaused;
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code),
               type == kEvSchedulesSuspended ? "all_outputs_off" : "operator_resume_schedules");
    break;
  case kEvPhaseAdvanced:
    // The EC recipe's second phase began: its target and effective A:B ratio
    // apply together from the next dosing cycle.
    e->u1 = 0;               // previous phase index
    e->u2 = 1;               // new phase index
    e->v1 = 1400;            // target of the new phase, uS/cm
    e->requested_ul = 150;   // effective A part
    e->reserved_ul = 100;    // effective B part
    copyString(e->code, sizeof(e->code), "phase_duration_elapsed");
    break;
  case kEvLoopEnabled:
    e->u1 = 3;  // EC and pH were both enabled (bit 0 = EC, bit 1 = pH)
    e->u2 = 2;  // the EC loop was switched off; pH is untouched
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code), "loop_activation_changed");
    break;
  case kEvLightOverride:
    e->u1 = kOutLight1;
    e->u2 = 0;  // released: the light follows its schedule again
    copyString(e->code, sizeof(e->code), "override_expired_at_boundary");
    break;
  case kEvCirculationSet:
    e->u1 = kOutCirculation;
    e->u2 = 1;  // the operator selected it ON
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code), "operator_toggle");
    break;
  case kEvInventoryChanged:
    e->u1 = 0;  // bottle-1
    e->u2 = kInvRefill;
    e->pump = 0;
    e->estimated_ul = 900000;   // entered fill after the refill
    e->reserved_ul = 1000000;   // capacity
    e->requested_ul = 400000;   // added
    e->v1 = 3;
    copyString(e->request_id, sizeof(e->request_id), kExampleRequestId);
    copyString(e->code, sizeof(e->code), "refill");
    break;
  case kEvInventoryUncertain:
    e->u1 = 3;  // bottle-4
    e->pump = 3;
    e->estimated_ul = 61000;
    e->bits = kInvUncResetDuringRun;
    copyString(e->code, sizeof(e->code), "run_cut_by_reset_last_saved_estimate_kept");
    break;
  case kEvBottleLevel:
    // bottle-4 crossing its configured low threshold, once.
    e->u1 = 3;
    e->pump = 3;
    e->estimated_ul = 61000;
    e->reserved_ul = 100000;
    e->v1 = kLevelOk;
    e->v2 = kLevelLow;
    copyString(e->code, sizeof(e->code), bottleLevelName(kLevelLow));
    break;
  default:  // circulation_loss, runtime_counter_reset
    copyString(e->code, sizeof(e->code),
               type == kEvCirculationLoss ? "circulation_not_commanded" : "operator_display_reset");
    break;
  }
}

}  // namespace

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: gen_fixtures <fixtures-dir> <golden-header>\n");
    return 2;
  }
  const std::string dir = argv[1];
  const std::string valid = dir + "/valid/";
  const std::string kinds = valid + "kinds/";
  const std::string invalid = dir + "/invalid/";
  const std::string collector = dir + "/collector/";
  const std::string status = dir + "/status/";

  RecordOrigin origin;
  fx::origin(&origin);
  SampleContextV1 ctx_phec, ctx_ph;
  fx::context(&ctx_phec, false);
  fx::context(&ctx_ph, true);
  static InventoryState inventory;
  fx::inventoryExample(&inventory);
  SampleLiveExtras extras;
  fx::extras(&extras, &inventory);

  printf("writing fixtures to %s\n", dir.c_str());

  // ---- samples: built from the current snapshot at publication time ----
  SampleV1 s;
  fx::samplePhEcUnsynced(&s);
  const std::string sample_phec = sampleJson(s, &ctx_phec, origin, &extras);
  writeFile(valid + "sample_ph_ec_unsynced.json", sample_phec);
  addGolden("kGoldenSamplePhEcUnsynced", sample_phec);

  fx::samplePhOnly(&s);
  const std::string sample_ph = sampleJson(s, &ctx_ph, origin, &extras);
  writeFile(valid + "sample_ph_only_ec_disabled.json", sample_ph);
  addGolden("kGoldenSamplePhOnly", sample_ph);

  fx::sampleSyncedDosing(&s);
  const std::string sample_dosing = sampleJson(s, &ctx_phec, origin, &extras);
  writeFile(valid + "sample_synced_dosing.json", sample_dosing);
  addGolden("kGoldenSampleSyncedDosing", sample_dosing);

  fx::samplePartialFailure(&s);
  const std::string sample_partial = sampleJson(s, &ctx_phec, origin, &extras);
  writeFile(valid + "sample_partial_failure.json", sample_partial);
  addGolden("kGoldenSamplePartialFailure", sample_partial);

  fx::samplePhEcUnsynced(&s);
  s.record_seq = 7;
  writeFile(valid + "sample_context_unavailable.json", sampleJson(s, NULL, origin, NULL));

  // ---- engine events ----
  EngineEvent e;
  fx::eventActionIntent(&e);
  writeFile(valid + "event_action_intent.json",
            eventJson(e, 57, fx::eventTimeSynced(905000000ull, 1789199998000ll), origin));
  fx::eventActionEnded(&e, false);
  const std::string ended = eventJson(e, 60, fx::eventTimeSynced(907004000ull, 1789200002004ll), origin);
  writeFile(valid + "event_action_ended_completed.json", ended);
  addGolden("kGoldenEventActionEnded", ended);
  fx::eventActionEnded(&e, true);
  writeFile(valid + "event_action_ended_interrupted.json", eventJson(e, 61, fx::eventTimeUnsynced(907200000ull), origin));
  fx::eventRecoveryHold(&e);
  writeFile(valid + "event_recovery_hold.json", eventJson(e, 3, fx::eventTimeUnsynced(1500000ull), origin));
  fx::eventBatchCreated(&e);
  writeFile(valid + "event_batch_created.json", eventJson(e, 20, fx::eventTimeUnsynced(60000000ull), origin));
  fx::eventHoldEntered(&e);
  writeFile(valid + "event_hold_entered.json", eventJson(e, 300, fx::eventTimeUnsynced(950000000ull), origin));
  fx::eventAlarmRaised(&e);
  writeFile(valid + "event_alarm_raised.json", eventJson(e, 301, fx::eventTimeUnsynced(950000000ull), origin));
  fx::eventTopUp(&e);
  writeFile(valid + "event_water_top_up.json", eventJson(e, 400, fx::eventTimeUnsynced(2000000000ull), origin));
  fx::eventResponseCheck(&e);
  writeFile(valid + "event_response_check.json",
            eventJson(e, 350, fx::eventTimeSynced(1330000000ull, 1789200427000ll), origin));
  fx::eventScheduleSkipped(&e);
  writeFile(valid + "event_schedule_skipped.json", eventJson(e, 90, fx::eventTimeUnsynced(400000000ull), origin));
  populateKind(&e, kEvManualModeEntered);
  writeFile(valid + "event_manual_mode_entered.json", eventJson(e, 410, fx::eventTimeUnsynced(2100000000ull), origin));
  populateKind(&e, kEvInventoryChanged);
  writeFile(valid + "event_inventory_changed_refill.json",
            eventJson(e, 420, fx::eventTimeSynced(2200000000ull, 1789201300000ll), origin));

  // ---- retained /meta: current identity, boot facts and delivery contract ----
  static char buf[kMaxRecordJson + 1];
  {
    static ConfigBundle meta_cfg;
    fx::config(&meta_cfg, false);
    BootInfo boot;
    memset(&boot, 0, sizeof(boot));
    boot.reset_reason = 1;
    boot.reset_reason_name = "power_on";
    boot.boot_seq = 3;
    boot.ledger_available = 1;
    boot.uncertain_actions = 1;
    boot.bottles_uncertain = 1u << 3;
    boot.config_from_storage = 1;
    const uint8_t gpios[8] = {4, 2, 15, 16, 25, 26, 27, 17};
    LiveMetaInfo m;
    memset(&m, 0, sizeof(m));
    m.origin = &origin;
    m.cfg = &meta_cfg;
    m.boot = &boot;
    m.output_gpios = gpios;
    m.hostname = "hydro-node";
    m.ip = "192.168.1.60";
    m.hardware_profile = "esp32dev-hydro-node-v1";
    m.partition_layout = "hydro_4mb_v1";
    m.topic_records = "localt/v1/nodes/lt-a1b2c3d4e5f6/records";
    m.topic_availability = "localt/v1/nodes/lt-a1b2c3d4e5f6/availability";
    m.topic_meta = "localt/v1/nodes/lt-a1b2c3d4e5f6/meta";
    m.topic_health = "localt/v1/nodes/lt-a1b2c3d4e5f6/health";
    m.uptime_s = 42;
    const size_t mn = liveMetaToJson(m, buf, sizeof(buf));
    writeFile(status + "meta.json", std::string(buf, mn));
  }

  // ---- /availability and /health: current state, never archival data ----
  {
    size_t an = liveAvailabilityToJson(origin, "online", 42, buf, sizeof(buf));
    writeFile(status + "availability_online.json", std::string(buf, an));
    an = liveLastWillToJson(origin, buf, sizeof(buf));
    writeFile(status + "availability_last_will.json", std::string(buf, an));

    static EngineStatus st;
    memset(&st, 0, sizeof(st));
    st.mode = kModePhEcAuto;
    st.phase = kPhaseMaintenance;
    st.action_state = kActReady;
    st.hold_reason = kHoldNone;
    st.batch_active = true;
    copyString(st.batch_id, sizeof(st.batch_id), "b3-12");
    st.inhibitions = kInhDecisionWait | kInhInBand;
    LiveHealthInfo h;
    memset(&h, 0, sizeof(h));
    h.origin = &origin;
    h.st = &st;
    h.now_us = 7260000000ull;
    h.heap_free = 187000;
    h.heap_min = 151000;
    h.heap_largest_block = 110000;
    h.rssi_dbm = -61;
    h.wifi = "connected";
    h.broker = "connected";
    h.ota = "ready";
    h.collector = kCollectorReady;
    h.clock = kTimeSynced;
    h.output_owner = kOwnerAutomatic;
    h.control_storage_available = true;
    h.records_published = 1204;
    h.records_discarded = 3;
    h.events_published = 57;
    h.broker_disconnects = 1;
    h.collector_heartbeat_age_ms = 2150;
    h.max_input_age_ms = 10000;
    h.ph.quality = kQualOk;
    h.ph.control = 5830;
    h.ph.mono_us = 7259950000ull;  // 50 ms old
    h.ec.quality = kQualStale;
    h.ec.control = kUnsetI32;
    h.ec.mono_us = 7240000000ull;  // 20 s old
    const size_t hn = liveHealthToJson(h, buf, sizeof(buf));
    writeFile(status + "health.json", std::string(buf, hn));
  }

  // ---- system events ----
  size_t n = 0;
  {
    ConfigBundle cfg;
    fx::config(&cfg, false);
    char obj[2048];
    JsonWriter w(obj, sizeof(obj));
    writeProfileJson(w, cfg.profile);
    n = configChangedToJson(kObjProfile, 2, 1, "c9d1f0e2-3a4b-4c5d-8e6f-7a8b9c0d1e2f", "web_operator", obj,
                            w.length(), 21, fx::eventTimeUnsynced(61000000ull), origin, 7, buf, sizeof(buf));
    writeFile(valid + "event_config_changed_profile.json", std::string(buf, n));
  }

  OtaInfo ota;
  memset(&ota, 0, sizeof(ota));
  ota.dosing_stopped = 1;
  ota.detail = "application_image";
  n = otaEventToJson(ota, 5000, fx::eventTimeUnsynced(40000000000ull), origin, 7, buf, sizeof(buf));
  writeFile(valid + "event_ota_started.json", std::string(buf, n));

  // ---- valid/kinds: every event kind and the remaining sample variants ----
  static const uint16_t kEngineKinds[] = {
      kEvSensorFault,        kEvSensorRecovered,   kEvBatchCreated,      kEvBatchEnded,        kEvBaselineComplete,
      kEvStartupComplete,    kEvModeChanged,       kEvActionIntent,      kEvActionStarted,     kEvActionEnded,
      kEvActionRefused,      kEvActionReconciled,  kEvHoldEntered,       kEvHoldCleared,       kEvPaused,
      kEvResumed,            kEvRecoveryHold,      kEvAlarmRaised,       kEvAlarmCleared,      kEvAlarmAcknowledged,
      kEvBudgetHold,         kEvCirculationLoss,   kEvWaterTopUp,        kEvVolumeConfirmed,   kEvSolutionReplaced,
      kEvScheduleSkipped,    kEvResponseCheck,     kEvOperatorStop,      kEvRuntimeCounterReset,
      kEvManualModeEntered,  kEvManualModeExited,  kEvManualOutput,      kEvAllOutputsOff,
      kEvSchedulesSuspended, kEvSchedulesResumed,  kEvInventoryChanged,  kEvInventoryUncertain,
      kEvPhaseAdvanced,      kEvLoopEnabled,       kEvLightOverride,     kEvCirculationSet,
      kEvBottleLevel,        kEvSensorMaintenance, kEvSensorFaultAcknowledged};
  const size_t kind_count = sizeof(kEngineKinds) / sizeof(kEngineKinds[0]);
  std::string manual_output;
  for (size_t i = 0; i < kind_count; ++i) {
    populateKind(&e, kEngineKinds[i]);
    const std::string json = eventJson(e, 1000 + i, fx::eventTimeUnsynced(500000000ull + 1000000ull * i), origin);
    writeFile(kinds + eventTypeName(kEngineKinds[i]) + ".json", json);
    if (kEngineKinds[i] == kEvManualOutput) manual_output = json;
  }

  OtaInfo failed;
  memset(&failed, 0, sizeof(failed));
  failed.failed = 1;
  failed.error_code = 4;
  failed.stage = 2;
  failed.bytes_written = 262144u;
  failed.detail = "receive_timeout";
  n = otaEventToJson(failed, 5001, fx::eventTimeUnsynced(40100000000ull), origin, 7, buf, sizeof(buf));
  writeFile(kinds + "ota_failed.json", std::string(buf, n));

  // The dose ledger (with the bottle inventory) could not be written.
  n = storageFaultToJson("ledger", "write", 4357, "nvs_not_enough_space", 5002, fx::eventTimeUnsynced(40200000000ull),
                         origin, 7, buf, sizeof(buf));
  writeFile(kinds + "storage_fault.json", std::string(buf, n));

  {
    // Network object change: secrets appear only as presence flags.
    ConfigBundle net_cfg;
    fx::config(&net_cfg, false);
    SecretPresence present;
    memset(&present, 0, sizeof(present));
    present.wifi_password = true;
    present.mqtt_user = true;
    present.mqtt_password = true;
    present.ota_password = true;
    present.operator_password = true;
    present.ap_password = false;
    char net_obj[2048];
    JsonWriter nw(net_obj, sizeof(net_obj));
    writeObjectJson(nw, net_cfg, kObjNetwork, present);
    n = configChangedToJson(kObjNetwork, 3, 2, "console-120-4", "serial_console", net_obj, nw.length(), 30,
                            fx::eventTimeUnsynced(90000000ull), origin, 7, buf, sizeof(buf));
    writeFile(kinds + "config_changed.json", std::string(buf, n));
  }

  // No active batch: water and additions are null.
  SampleContextV1 ctx_nobatch = ctx_phec;
  ctx_nobatch.batch_id[0] = '\0';
  fx::samplePhEcUnsynced(&s);
  s.record_seq = 44;
  s.volume_ml = 0;
  s.phase = kPhaseIdle;
  s.inhibitions = kInhNoBatch;
  s.next_decision_s = kUnsetU32;
  writeFile(kinds + "sample_no_batch.json", sampleJson(s, &ctx_nobatch, origin, &extras));

  // A K = 0.1 electrode: 0.01 uS/cm resolution survives on the wire (mS/cm
  // with five decimals), and the manual's 146.5 uS/cm standard reads exactly.
  SampleContextV1 ctx_k01 = ctx_phec;
  ctx_k01.electrode = kElectrodeK0_1;
  fx::samplePhEcUnsynced(&s);
  s.record_seq = 45;
  {
    uint16_t raw[5] = {686, 14650, 255, 7325, 9000};
    PhecMeasurement m;
    phecDecode(raw, kElectrodeK0_1, &m);
    sampleFromMeasurement(m, 6860, 147, 30, &s);
  }
  writeFile(kinds + "sample_ec_k0_1_electrode.json", sampleJson(s, &ctx_k01, origin, &extras));

  // Holdover: UTC still mapped from an older synchronization.
  fx::sampleSyncedDosing(&s);
  s.record_seq = 182;
  s.time.quality = kTimeHoldover;
  s.time.sync_age_ms = 1200000u;
  writeFile(kinds + "sample_holdover.json", sampleJson(s, &ctx_phec, origin, &extras));

  // pH only: the EC loop is off, so EC carries no active target and the
  // sample must not imply one. The session is stopped by the operator.
  fx::samplePhEcUnsynced(&s);
  s.record_seq = 46;
  s.phase = kPhasePaused;
  s.action_state = kActReady;
  s.inhibitions = kInhPaused;
  s.mix_remaining_s = kUnsetU32;
  s.cooldown_remaining_s = kUnsetU32;
  s.next_decision_s = kUnsetU32;
  s.active_action_id = 0;
  s.outputs_commanded = kOutBitLight2;
  s.circulation_reason = kCircOffAlwaysOff;
  SampleLiveExtras ph_only_loop = extras;
  ph_only_loop.output_generation = 12;
  ph_only_loop.ec_loop_enabled = 0;
  writeFile(kinds + "sample_ph_loop_only.json", sampleJson(s, &ctx_phec, origin, &ph_only_loop));

  // A new installation: no bottle configured, every quantity unknown (null).
  static InventoryState fresh;
  inventoryInit(&fresh);
  SampleLiveExtras unknown_inv;
  sampleExtrasClear(&unknown_inv);
  unknown_inv.output_owner = kOwnerAutomatic;
  unknown_inv.output_generation = 1;
  unknown_inv.inventory = &fresh;
  fx::samplePhEcUnsynced(&s);
  s.record_seq = 47;
  const std::string sample_unknown = sampleJson(s, &ctx_phec, origin, &unknown_inv);
  writeFile(kinds + "sample_inventory_unknown.json", sample_unknown);

  // ---- collector readiness heartbeat (published by the PC collector, not the
  // node; topic localt/v1/collector/status, QoS 0, not retained) ----
  const std::string collector_ready =
      "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"localt-pc-collector\","
      "\"status\":\"ready\",\"database_ready\":true,\"heartbeat_seq\":\"118\",\"heartbeat_period_ms\":5000,"
      "\"accepted_payload_schemas\":[\"localt.hydroponics.v1\"]}";
  writeFile(collector + "valid/ready.json", collector_ready);
  const std::string collector_not_ready =
      "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"localt-pc-collector\","
      "\"status\":\"not_ready\",\"database_ready\":false,\"heartbeat_seq\":\"119\",\"heartbeat_period_ms\":5000,"
      "\"accepted_payload_schemas\":[\"localt.hydroponics.v1\"]}";
  writeFile(collector + "valid/not_ready.json", collector_not_ready);

  // ---- invalid: each violates exactly one rule ----
  writeFile(invalid + "sample_record_seq_as_number.json",
            replaceOnce(sample_phec, "\"record_seq\":\"42\"", "\"record_seq\":42"));
  writeFile(invalid + "sample_ambiguous_ec_key.json", replaceOnce(sample_phec, "\"ec_ms_cm\":{", "\"ec\":{"));
  writeFile(invalid + "sample_wrong_payload_schema.json",
            replaceOnce(sample_phec, "localt.hydroponics.v1", "localt.hydroponics.v9"));
  writeFile(invalid + "sample_missing_boot_id.json",
            replaceOnce(sample_phec, "\"boot_id\":\"82ce36c025864d4baf536c939c663821\",", ""));
  writeFile(invalid + "sample_zero_instead_of_null.json",
            replaceOnce(sample_ph, "\"value\":null,\"unit\":\"mS/cm\"", "\"value\":0,\"unit\":\"mS/cm\""));
  writeFile(invalid + "sample_utc_without_valid_time.json",
            replaceOnce(sample_phec, "\"utc_ms\":null", "\"utc_ms\":1789200000000"));
  writeFile(invalid + "sample_nan_value.json", replaceOnce(sample_phec, "\"value\":6.860", "\"value\":NaN"));
  writeFile(invalid + "sample_unknown_bottle_as_zero.json",
            replaceOnce(sample_unknown, "\"remaining_ml\":null", "\"remaining_ml\":0.000"));
  writeFile(invalid + "sample_spare_output_connected.json",
            replaceOnce(sample_phec, "\"connected\":false", "\"connected\":true"));
  writeFile(invalid + "event_manual_output_unknown_instance.json",
            replaceOnce(manual_output, "\"actuator_instance\":\"pump-2\"", "\"actuator_instance\":\"pump-5\""));
  writeFile(collector + "invalid/unknown_status.json",
            replaceOnce(collector_ready, "\"status\":\"ready\"", "\"status\":\"probably\""));
  writeFile(collector + "invalid/wrong_kind.json",
            replaceOnce(collector_ready, "\"kind\":\"collector_status\"", "\"kind\":\"ack\""));
  writeFile(collector + "invalid/period_as_string.json",
            replaceOnce(collector_ready, "\"heartbeat_period_ms\":5000", "\"heartbeat_period_ms\":\"5000\""));

  // ---- golden header ----
  const std::string header =
      "// golden_records.h -- GENERATED by tools/gen_fixtures. Do not edit.\n"
      "//\n"
      "// Exact wire bytes of fixture records of the live-only localt.hydroponics.v1\n"
      "// profile. A mismatch means the serializer changed what the PC receives:\n"
      "// revert it, or make the change deliberately together with the PC adapter,\n"
      "// the schemas and the documentation, then regenerate with\n"
      "// tools/gen_fixtures.ps1.\n\n"
      "#pragma once\n\n" +
      g_golden;
  FILE *f = fopen(argv[2], "wb");
  if (f == NULL) {
    fprintf(stderr, "cannot write %s\n", argv[2]);
    return 1;
  }
  fwrite(header.data(), 1, header.size(), f);
  fclose(f);
  printf("  %-62s (golden header)\n", argv[2]);
  printf(g_ok ? "done\n" : "done WITH ERRORS\n");
  return g_ok ? 0 : 1;
}
