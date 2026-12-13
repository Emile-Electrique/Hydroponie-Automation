// hc_fixtures.h -- deterministic fixture inputs shared by the fixture
// generator (tools/gen_fixtures) and the host tests.
//
// ILLUSTRATIVE ONLY: these values exercise the serializers. They are not
// observed measurements, not this installation's calibration, and the node id
// and boot id are documentation examples, never a real enrolled identity.

#pragma once

#include <cstring>

#include "hc_config.h"
#include "hc_engine.h"
#include "hc_inventory.h"
#include "hc_outputs.h"
#include "hc_phec.h"
#include "hc_records.h"
#include "hc_util.h"

namespace fx {

using namespace hc;

inline void origin(RecordOrigin *o, uint8_t boot_variant = 0) {
  memset(o, 0, sizeof(*o));
  copyString(o->node_id, sizeof(o->node_id), "lt-a1b2c3d4e5f6");
  hexDecode("82ce36c025864d4baf536c939c663821", 32, o->boot_id, kBootIdBytes);
  o->boot_id[15] = (uint8_t)(o->boot_id[15] ^ boot_variant);
  copyString(o->firmware_version, sizeof(o->firmware_version), "0.1.0");
  copyString(o->build_id, sizeof(o->build_id), "fixture");
  o->simulated = 0;
}

inline void config(ConfigBundle *c, bool ph_only) {
  configDefaults(c);
  c->config_revision = 7;
  c->profile.revision = 2;
  c->recipes.revision = 2;
  c->install.revision = 3;
  c->calib.revision = 4;
  c->schedule.revision = 2;
  c->control.revision = 2;
  // Independent loops: pH always, EC unless the fixture asks for pH only.
  c->control.ph_enabled = 1;
  c->control.ec_enabled = ph_only ? 0 : 1;
  c->control.reservoir_ml = 60000u;  // 60 L
  controlDeriveMode(&c->control);
  // The established assignment of this board: P1 A, P2 B, P3 pH+, P4 pH-.
  c->install.pumps[0].role = kRoleNutrientA;
  c->install.pumps[1].role = kRoleNutrientB;
  c->install.pumps[2].role = kRolePhUp;
  c->install.pumps[3].role = kRolePhDown;
  for (int i = 0; i < kPumpCount; ++i) {
    PumpConfig &p = c->install.pumps[i];
    // 33 mL in 2 s = 16.5 mL/s, the example the operator notes describe.
    p.cal_volume_ul = 33000u;
    p.cal_duration_ms = 2000u;
    p.cal_legacy = 0;
    computePumpRate(&p);
    p.min_pulse_ms = 200u;
    p.max_pulse_ms = 30000u;
    p.max_action_ul = 60000u;
    p.max_hour_ul = 200000u;
    p.max_24h_ul = 800000u;
    p.max_batch_ul = 2000000u;
  }
  // Volumes par litre : 0,05 mL/L sur 60 L = 3 mL par correction, la valeur
  // absolue que la revision 3 stockait.
  c->install.ph_up_ul_per_l = 50u;
  c->install.ph_down_ul_per_l = 50u;
  c->install.ph_max_pulses_24h = 8u;
  for (int i = 0; i < kPumpCount; ++i) c->install.pumps[i].post_dose_wait_ms = 300000u;  // 5 min
  c->install.ec_dose_ul_per_l = 500u;  // 0.5 mL/L of A+B per correction
  // Three ordered phases: 0.6 -> 1.4 -> 1.5 mS/cm, the middle one at 150:100.
  copyString(c->recipes.items[0].name, sizeof(c->recipes.items[0].name), "Laitue");
  c->recipes.items[0].phase_count = 3;
  c->recipes.items[0].ratio_a = 1;
  c->recipes.items[0].ratio_b = 1;
  c->recipes.items[0].phases[0].days = 7;
  c->recipes.items[0].phases[0].target_uscm = 600;
  c->recipes.items[0].phases[1].days = 7;
  c->recipes.items[0].phases[1].target_uscm = 1400;
  c->recipes.items[0].phases[1].ratio_a = 150;
  c->recipes.items[0].phases[1].ratio_b = 100;
  c->recipes.items[0].phases[2].days = 7;
  c->recipes.items[0].phases[2].target_uscm = 1500;
  // The PHEC instrument, commissioned with a K = 1.0 electrode (0-2000 uS/cm).
  c->sensor.revision = 3;
  c->sensor.transceiver = kXcvrAutoDirection;
  c->sensor.electrode = kElectrodeK1;
  copyString(c->sensor.instrument_label, sizeof(c->sensor.instrument_label), "phec-bac-1");
  copyString(c->network.ntp_host, sizeof(c->network.ntp_host), "192.168.1.50");
}

inline void context(SampleContextV1 *ctx, bool ph_only) {
  ConfigBundle c;
  config(&c, ph_only);
  contextFromConfig(c, "b3-12", "192.168.1.50", ph_only ? kUnsetI32 : c.recipes.items[0].phases[0].target_uscm,
                    2, ctx);
}

// Four bottles: A and B partly used (estimated), pH up entered without a known
// capacity, pH down low and uncertain after a reset during a run.
inline void inventoryExample(InventoryState *inv) {
  inventoryInit(inv);
  inv->revision = 9;
  const char *labels[4] = {"Nutriment A", "Nutriment B", "pH +", "pH \xE2\x88\x92"};
  for (uint8_t i = 0; i < 4; ++i) {
    BottleSlot &b = inv->slots[i];
    copyString(b.label, sizeof(b.label), labels[i]);
    b.pump = i;
    b.revision = 2;
  }
  inv->slots[0].capacity_ul = 1000000u;
  inv->slots[0].remaining_ul = 742500u;
  inv->slots[0].basis = kInvBasisEstimated;
  inv->slots[1].capacity_ul = 1000000u;
  inv->slots[1].remaining_ul = 760000u;
  inv->slots[1].basis = kInvBasisEstimated;
  inv->slots[2].remaining_ul = 480000u;
  inv->slots[2].basis = kInvBasisEntered;
  inv->slots[3].capacity_ul = 1000000u;
  inv->slots[3].remaining_ul = 61000u;
  inv->slots[3].basis = kInvBasisEstimated;
  inv->slots[3].low_ul = 100000u;
  inv->slots[3].uncertainty = kInvUncResetDuringRun;
  inv->slots[3].updated_utc_ms = 1789199000000ll;
}

// Automatic ownership, schedules active, calibrated rates on every pump.
inline void extras(SampleLiveExtras *x, const InventoryState *inv) {
  sampleExtrasClear(x);
  x->output_owner = kOwnerAutomatic;
  x->output_generation = 3;
  x->ec_loop_enabled = 1;
  x->ph_loop_enabled = 1;
  x->inventory = inv;
  x->inventory_live.pump_roles[0] = kRoleNutrientA;
  x->inventory_live.pump_roles[1] = kRoleNutrientB;
  x->inventory_live.pump_roles[2] = kRolePhUp;
  x->inventory_live.pump_roles[3] = kRolePhDown;
  x->inventory_live.rate_known = 0x0F;
}

// The migration note's corrected example reply, decoded for K = 1.0: pH 6.86,
// EC 1234 uS/cm, 25.5 degC, TDS 617 ppm, salinity 802 ppm.
inline void goldenRaw(uint16_t raw[5]) {
  raw[0] = 0x02AE;
  raw[1] = 0x04D2;
  raw[2] = 0x00FF;
  raw[3] = 0x0269;
  raw[4] = 0x0322;
}

// pH + EC regulation, every channel fresh and valid, clock unsynced.
inline void samplePhEcUnsynced(SampleV1 *s) {
  sampleClear(s);
  s->record_seq = 42;
  s->time.mono_us = 120000000ull;
  s->duration_us = 0;
  s->sample_seq = 118;
  s->link_state = kLinkOnline;
  s->measurement_state = kMeasValid;
  s->ph_gate = kGateReady;
  s->ec_gate = kGateReady;
  uint16_t raw[5];
  goldenRaw(raw);
  PhecMeasurement m;
  phecDecode(raw, kElectrodeK1, &m);
  sampleFromMeasurement(m, 6850, 1231, 51, s);
  s->mode = kModeLoops;
  s->phase = kPhaseMaintenance;
  s->action_state = kActReady;
  s->inhibitions = kInhInBand | kInhDecisionWait;
  s->next_decision_s = 18;
  s->volume_ml = 40000;
  s->volume_basis = kVolOperatorEntered;
  s->volume_age_s = 5400;
  s->pump_est_ul[0] = 40000;
  s->pump_est_ul[1] = 40000;
  s->pump_est_ul[3] = 6000;
  s->outputs_commanded = kOutBitCirculation | kOutBitLight1;
  s->circulation_reason = kCircOnSchedule;
  s->sample_valid = 1;
}

// pH-only session, no confirmed electrode profile: EC, TDS and salinity keep
// their raw words but are not interpreted -- null with a reason, never zero.
inline void samplePhOnly(SampleV1 *s) {
  samplePhEcUnsynced(s);
  s->record_seq = 43;
  s->time.mono_us = 125000000ull;
  s->sample_seq = 123;
  s->ec_gate = kGateProfileUnconfirmed;
  uint16_t raw[5];
  goldenRaw(raw);
  PhecMeasurement m;
  phecDecode(raw, kElectrodeUnconfirmed, &m);
  sampleFromMeasurement(m, 6850, kUnsetI32, 51, s);
  s->mode = kModeLoops;
  s->pump_est_ul[0] = 0;
  s->pump_est_ul[1] = 0;
}

// Synced clock, a pH-down pulse running.
inline void sampleSyncedDosing(SampleV1 *s) {
  samplePhEcUnsynced(s);
  s->record_seq = 181;
  s->time.mono_us = 905000000ull;
  s->time.utc_ms = 1789200000000ll;
  s->time.quality = kTimeSynced;
  s->time.sync_age_ms = 42000;
  s->time.uncertainty_ms = 8;
  s->sample_seq = 903;
  uint16_t raw[5];
  goldenRaw(raw);
  raw[0] = 612;  // pH 6.12
  PhecMeasurement m;
  phecDecode(raw, kElectrodeK1, &m);
  sampleFromMeasurement(m, 6120, 1234, 40, s);
  s->action_state = kActDosing;
  s->inhibitions = kInhActionInFlight;
  s->next_decision_s = kUnsetU32;
  s->active_action_id = 58;
  s->pump_uncertain_ul[3] = 2000;
  s->outputs_commanded = kOutBitPump4 | kOutBitCirculation | kOutBitLight1;
  s->circulation_reason = kCircOnLease;
}

// Partial failure: the last frame is too old (link degraded), and its
// temperature word decodes to -5.0 degC, outside the 0-60 degC range.
inline void samplePartialFailure(SampleV1 *s) {
  samplePhEcUnsynced(s);
  s->record_seq = 190;
  s->time.mono_us = 950000000ull;
  s->sample_seq = 940;
  s->link_state = kLinkDegraded;
  s->measurement_state = kMeasInvalid;
  s->ph_gate = kGateTemperature;
  s->ec_gate = kGateTemperature;
  uint16_t raw[5];
  goldenRaw(raw);
  raw[2] = 0xFFCE;
  PhecMeasurement m;
  phecDecode(raw, kElectrodeK1, &m);
  sampleFromMeasurement(m, kUnsetI32, kUnsetI32, 4061, s);
  s->inhibitions = kInhPhUnavailable | kInhEcUnavailable;
  s->alarms = kAlmEcSensor;
  s->next_decision_s = kUnsetU32;
  s->sample_valid = 0;
  s->error_count = 3;
  s->errors[0] = kSErrPhStale;
  s->errors[1] = kSErrLinkNotOnline;
  s->errors[2] = kSErrTemperatureInvalid;
}

inline void eventActionEnded(EngineEvent *e, bool interrupted) {
  engineEventClear(e);
  e->type = kEvActionEnded;
  e->mono_ms = 907000;
  e->action_id = 58;
  e->op_id = 31;
  e->pump = 3;
  e->role = kRolePhDown;
  e->kind = kKindPhCorrection;
  e->outcome = interrupted ? kOutInterrupted : kOutCompleted;
  e->phase = kPhaseMaintenance;
  e->prior_phase = kPhaseMaintenance;
  e->mode = kModePhEcAuto;
  e->requested_ul = 2000;
  e->commanded_ms = 2000;
  e->elapsed_ms = interrupted ? 1200 : 2004;
  e->estimated_ul = interrupted ? 1200 : 2004;
  e->reserved_ul = interrupted ? 2000 : 2004;
  e->u1 = 1;
  e->u2 = 1000;
  copyString(e->batch_id, sizeof(e->batch_id), "b3-12");
  copyString(e->code, sizeof(e->code), interrupted ? "sensor_fault" : "software_timer_completed");
}

inline void eventActionIntent(EngineEvent *e) {
  eventActionEnded(e, false);
  e->type = kEvActionIntent;
  e->outcome = kOutIntent;
  e->elapsed_ms = 0;
  e->estimated_ul = kUnsetU32;
  e->reserved_ul = 2000;
  copyString(e->code, sizeof(e->code), "ph_correction");
}

inline void eventRecoveryHold(EngineEvent *e) {
  engineEventClear(e);
  e->type = kEvRecoveryHold;
  e->mono_ms = 1500;
  e->phase = kPhaseRecoveryHold;
  e->prior_phase = kPhaseStartup;
  e->hold_reason = kHoldActionInterrupted;
  e->mode = kModePhEcAuto;
  e->action_id = 12;
  e->u1 = 1;
  e->u2 = 10000;
  copyString(e->batch_id, sizeof(e->batch_id), "b3-12");
  copyString(e->code, sizeof(e->code), "batch_active_at_reset");
}

inline void eventBatchCreated(EngineEvent *e) {
  engineEventClear(e);
  e->type = kEvBatchCreated;
  e->mono_ms = 60000;
  e->phase = kPhaseBaseline;
  e->prior_phase = kPhaseBaseline;
  e->mode = kModePhEcAuto;
  e->u1 = 40000;
  e->u2 = kVolOperatorEntered;
  e->v1 = 7;
  copyString(e->batch_id, sizeof(e->batch_id), "b3-12");
  copyString(e->request_id, sizeof(e->request_id), "6f1c2a9e-4b0d-4e8a-9c1b-2f5a7d3e8b10");
  copyString(e->code, sizeof(e->code), "baseline_mixing_started");
}

inline void eventHoldEntered(EngineEvent *e) {
  engineEventClear(e);
  e->type = kEvHoldEntered;
  e->mono_ms = 950000;
  e->phase = kPhaseFaultHold;
  e->prior_phase = kPhaseMaintenance;
  e->hold_reason = kHoldEcHardLockout;
  e->mode = kModePhEcAuto;
  copyString(e->batch_id, sizeof(e->batch_id), "b3-12");
  copyString(e->code, sizeof(e->code), "ec_above_hard_high");
}

inline void eventAlarmRaised(EngineEvent *e) {
  engineEventClear(e);
  e->type = kEvAlarmRaised;
  e->mono_ms = 950000;
  e->phase = kPhaseFaultHold;
  e->prior_phase = kPhaseMaintenance;
  e->hold_reason = kHoldEcHardLockout;
  e->mode = kModePhEcAuto;
  e->bits = kAlmEcHardHigh;
  e->channel = 1;
  e->v1 = 2610;
  copyString(e->batch_id, sizeof(e->batch_id), "b3-12");
  copyString(e->code, sizeof(e->code), "ec_hard_high");
}

inline void eventTopUp(EngineEvent *e) {
  engineEventClear(e);
  e->type = kEvWaterTopUp;
  e->mono_ms = 2000000;
  e->phase = kPhaseMaintenance;
  e->prior_phase = kPhaseMaintenance;
  e->mode = kModePhEcAuto;
  e->u1 = 40000;
  e->u2 = 45000;
  e->v1 = 5000;
  e->v2 = kVolTopUpComputed;
  copyString(e->batch_id, sizeof(e->batch_id), "b3-12");
  copyString(e->request_id, sizeof(e->request_id), "0b8e5c7d-1f2a-4c3b-8d9e-7a6b5c4d3e2f");
  copyString(e->code, sizeof(e->code), "top_up_computed");
}

inline void eventResponseCheck(EngineEvent *e) {
  engineEventClear(e);
  e->type = kEvResponseCheck;
  e->mono_ms = 1330000;
  e->phase = kPhaseMaintenance;
  e->prior_phase = kPhaseMaintenance;
  e->mode = kModePhEcAuto;
  e->channel = 0;
  e->v1 = 6120;
  e->v2 = 5980;
  e->v3 = 30;
  e->u1 = 2;
  e->u2 = 0;
  copyString(e->batch_id, sizeof(e->batch_id), "b3-12");
  copyString(e->code, sizeof(e->code), "expected_direction");
}

inline void eventScheduleSkipped(EngineEvent *e) {
  engineEventClear(e);
  e->type = kEvScheduleSkipped;
  e->mono_ms = 400000;
  e->phase = kPhaseMaintenance;
  e->prior_phase = kPhaseMaintenance;
  e->mode = kModePhAutoScheduled;
  e->u1 = 13622880;
  copyString(e->batch_id, sizeof(e->batch_id), "b3-12");
  copyString(e->code, sizeof(e->code), "missed_while_clock_uncertain_or_rebooting");
}

inline RecordTime eventTimeUnsynced(uint64_t mono_us) {
  RecordTime t;
  recordTimeClear(&t);
  t.mono_us = mono_us;
  return t;
}

inline RecordTime eventTimeSynced(uint64_t mono_us, int64_t utc_ms) {
  RecordTime t;
  recordTimeClear(&t);
  t.mono_us = mono_us;
  t.utc_ms = utc_ms;
  t.quality = kTimeSynced;
  t.sync_age_ms = 44000;
  t.uncertainty_ms = 8;
  return t;
}

}  // namespace fx
