#include "hc_engine.h"

#include <cstdio>
#include <cstring>

namespace hc {
namespace {

const uint64_t kStartAckTimeoutMs = 3000;
const uint32_t kMaxArmSeconds = 1800;
const uint32_t kMinArmSeconds = 60;
const uint32_t kMinBatchVolumeMl = 1000;       // 1 L
const uint32_t kMaxBatchVolumeMl = 10000000;   // 10 m3

bool isAutomaticPhase(uint8_t p) {
  return p == kPhaseBaseline || p == kPhaseStartup || p == kPhaseMaintenance;
}

uint64_t elapsedSince(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }

uint32_t alarmForHold(uint8_t reason) {
  switch (reason) {
  case kHoldLedgerFailure: return kAlmLedger;
  case kHoldCirculationLoss: return kAlmCirculation;
  case kHoldSettleTimeout: return kAlmSettleTimeout;
  case kHoldWrongDirection: return kAlmWrongDirection;
  case kHoldIneffective: return kAlmIneffective;
  case kHoldReversalReview: return kAlmReversal;
  case kHoldStartupResultReview:
  case kHoldBaselineReview: return kAlmStartupReview;
  default: return 0;
  }
}

uint8_t holdForStop(uint8_t stop) {
  switch (stop) {
  case kStopOperator: return kHoldOperatorStop;
  case kStopInputInvalid: return kHoldSensorFault;
  case kStopCirculation: return kHoldCirculationLoss;
  case kStopOta: return kHoldOtaInterrupted;
  case kStopLedger: return kHoldLedgerFailure;
  case kStopAllOff: return kHoldOperatorStop;
  default: return kHoldActionInterrupted;
  }
}

OperatorResult okResult(const char *code) {
  OperatorResult r;
  memset(&r, 0, sizeof(r));
  r.status = kOpStatusOk;
  copyString(r.code, sizeof(r.code), code);
  return r;
}

OperatorResult rejectResult(const char *code, const char *message) {
  OperatorResult r;
  memset(&r, 0, sizeof(r));
  r.status = kOpStatusRejected;
  copyString(r.code, sizeof(r.code), code);
  copyString(r.message, sizeof(r.message), message);
  return r;
}

}  // namespace

// ===========================================================================
//  Names and helpers
// ===========================================================================
const char *operatorCommandName(uint8_t t) {
  switch (t) {
  case kOpCreateBatch: return "create_batch";
  case kOpEndBatch: return "end_batch";
  case kOpPause: return "pause";
  case kOpResume: return "resume";
  case kOpStop: return "stop";
  case kOpTopUp: return "top_up";
  case kOpConfirmVolume: return "confirm_volume";
  case kOpManualDose: return "manual_dose";
  case kOpAckAlarms: return "acknowledge_alarms";
  case kOpReconcile: return "reconcile_action";
  case kOpRecoveryDecision: return "recovery_decision";
  case kOpArm: return "arm_commissioning";
  case kOpDisarm: return "disarm_commissioning";
  case kOpSetSessionAge: return "set_session_age";
  case kOpStart: return "start";
  case kOpSetLoops: return "set_loops";
  case kOpAckSensorFault: return "acknowledge_sensor_fault";
  case kOpSensorMaintenance: return "sensor_maintenance";
  default: return "none";
  }
}

void engineEventClear(EngineEvent *e) {
  memset(e, 0, sizeof(*e));
  e->pump = 0xFF;
  e->stage = 0xFF;
  e->channel = 0xFF;
  e->requested_ul = kUnsetU32;
  e->estimated_ul = kUnsetU32;
  e->v1 = kUnsetI32;
  e->v2 = kUnsetI32;
  e->v3 = kUnsetI32;
}

void observationClear(Observation *o) {
  memset(o, 0, sizeof(*o));
  o->ph.quality = kQualNotAcquired;
  o->ph.value = kUnsetI32;
  o->ec.quality = kQualNotAcquired;
  o->ec.value = kUnsetI32;
  o->temp.quality = kQualNotAcquired;
  o->temp.value = kUnsetI32;
  o->ph_gate = kGateWiringUnconfirmed;
  o->ec_gate = kGateWiringUnconfirmed;
  o->link = kLinkNotConfigured;
  o->measurement = kMeasUnconfigured;
}

void operatorCommandClear(OperatorCommand *c) {
  memset(c, 0, sizeof(*c));
  c->volume_ml = kUnsetU32;
  c->added_ml = kUnsetU32;
  c->amount_ul = kUnsetU32;
  c->duration_ms = kUnsetU32;
  c->estimated_ul = kUnsetU32;
  c->age_days = kUnsetU32;
  c->into_reservoir = 1;
}

// ===========================================================================
//  Construction and boot
// ===========================================================================
Engine::Engine() : ports_(NULL) {
  configDefaults(&cfg_);
  ledgerInit(&ledger_);
  resetRuntime();
}

void Engine::resetChannel(ChannelState *c, bool full) {
  c->window.reset();
  c->below_band.reset();
  c->above_band.reset();
  c->below_warn.reset();
  c->above_warn.reset();
  if (full) {
    c->usable = false;
    c->have_valid = false;
    c->last_valid_ms = 0;
    c->filtered = kUnsetI32;
    c->quality = kQualNotAcquired;
    c->fault_active = false;
    c->bad_active = false;
    c->bad_since_ms = 0;
  }
}

void Engine::resetRuntime() {
  for (uint8_t i = 0; i < kBottleCount; ++i) bottle_level_[i] = kLevelUnknown;
  ledger_loaded_ = false;
  ledger_ok_ = false;
  boot_seq_ = 0;
  commissioning_missing_ = 0;
  end_session_after_stop_ = false;
  copyString(end_session_code_, sizeof(end_session_code_), "operator_stop");
  ph_gate_ = kGateOffline;
  ec_gate_ = kGateOffline;
  link_ = kLinkNotConfigured;
  measurement_ = kMeasUnconfigured;
  last_sample_ms_ = 0;
  sensor_fault_latched_ = false;
  sensor_fault_code_[0] = '\0';
  sensor_maint_ = kMaintNone;
  sensor_faults_ = 0;
  last_start_request_id_[0] = '\0';
  action_state_ = kActReady;
  mix_until_ms_ = 0;
  mix_duration_ms_ = 0;
  settle_start_ms_ = 0;
  last_output_off_ms_ = 0;
  next_decision_ms_ = 0;
  clearActive();
  pair_pending_ = 0;
  pair_second_pump_ = 0;
  pair_second_kind_ = 0;
  pair_second_ul_ = 0;
  pair_op_id_ = 0;
  startup_op_id_ = 0;
  startup_pointer_saved_ = false;
  saved_stage_ = 0;
  saved_second_ = 0;
  ec_band_target_ = kUnsetI32;
  ec_band_ = ecBandForTarget(cfg_.profile.ec_tol, kUnsetI32);
  phase_index_ = 0;
  phase_unknown_ = true;
  phase_final_hold_ = false;
  session_day_ = kUnsetU32;
  ph_block_ = kLoopDisabled;
  ec_block_ = kLoopDisabled;
  dir_saved_ = false;
  saved_dir_ = 0;
  saved_dir_boot_ = 0;
  saved_dir_mono_ = 0;
  response_kind_ = 0;
  response_pre_value_ = kUnsetI32;
  resetChannel(&ph_, true);
  resetChannel(&ec_, true);
  alarms_ = 0;
  latched_alarms_ = 0;
  alarms_unacked_ = 0;
  for (int i = 0; i < 8; ++i) value_alarm_clear_since_[i] = 0;
  inhibitions_ = 0;
  control_revision_ = 1;
  last_dose_check_ = kDoseOk;
  dose_check_reported_ = false;
  copyString(last_decision_, sizeof(last_decision_), "idle");
  armed_ = false;
  arm_until_ms_ = 0;
  ph_pulses_24h_ = 0;
  feed_next_due_ms_ = 0;
  calendar_initialized_ = false;
  interval_restart_reported_ = false;
  // The retired scheduled-feeding mode left these in place; they are reset for
  // completeness and never read again.
  ota_active_ = false;
  ota_interrupted_action_ = false;
}

void Engine::begin(const ConfigBundle &cfg, const LedgerState &ledger, bool ledger_loaded,
                   const EngineEnv &env, EnginePorts *ports) {
  // Everything starts again from the stored state. A caller re-initializing a
  // running node (control storage maintenance) re-applies the sensor latch
  // and maintenance it holds itself.
  resetRuntime();
  cfg_ = cfg;
  ports_ = ports;
  boot_seq_ = env.boot_seq;
  ledger_loaded_ = ledger_loaded;
  ledger_ok_ = ledger_loaded && env.ledger_available;
  commissioning_missing_ = commissioningMissing(cfg_, cfg_.control.mode);
  if (!ledger_loaded) {
    ledgerInit(&ledger_);
    for (uint8_t i = 0; i < kBottleCount; ++i) bottle_level_[i] = bottleLevel(ledger_.inventory.slots[i]);
    refreshPhase(env);
    return;
  }
  ledger_ = ledger;
  // Seeded from stored state: a restart is not four fresh alerts, and the
  // level a bottle already had still reaches a logger through every sample.
  for (uint8_t i = 0; i < kBottleCount; ++i) bottle_level_[i] = bottleLevel(ledger_.inventory.slots[i]);
  refreshPhase(env);
  const RecoveryReport rep = ledgerRecoverAfterBoot(&ledger_, env.boot_seq);
  // Unknown elapsed time across the reset: correction intervals are measured
  // from this boot's start, and mixing/stability start fresh on any resume.
  last_output_off_ms_ = 0;
  settle_start_ms_ = env.now_ms;
  if (rep.uncertain_actions > 0 || rep.batch_was_active) {
    EngineEvent e = baseEvent(kEvRecoveryHold, env);
    e.phase = ledger_.batch.active ? ledger_.batch.phase : idlePhase();
    e.prior_phase = rep.prior_phase;
    e.hold_reason = ledger_.batch.active ? ledger_.batch.hold_reason : kHoldNone;
    e.action_id = rep.last_uncertain_action_id;
    e.u1 = rep.uncertain_actions;
    uint64_t total = 0;
    for (int i = 0; i < 4; ++i) total += rep.uncertain_ul[i];
    e.u2 = total > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)total;
    copyString(e.code, sizeof(e.code),
               rep.batch_was_active ? "batch_active_at_reset" : "uncertain_action_at_reset");
    emit(e);
    if (rep.batch_was_active) ++control_revision_;
  }
  for (uint8_t i = 0; i < kBottleCount; ++i) {
    if ((rep.bottles_uncertain & (1u << i)) == 0) continue;
    const BottleSlot &slot = ledger_.inventory.slots[i];
    EngineEvent e = baseEvent(kEvInventoryUncertain, env);
    e.u1 = i;
    e.pump = slot.pump;
    e.bits = slot.uncertainty;
    e.estimated_ul = bottleQuantityKnown(slot) ? slot.remaining_ul : kUnsetU32;
    copyString(e.code, sizeof(e.code), "run_cut_by_reset_last_saved_estimate_kept");
    emit(e);
  }
  if (rep.uncertain_actions > 0 || rep.batch_was_active || rep.bottles_uncertain != 0) persist();
}

// The session regulates on the recipe it was CREATED with. Selecting or
// editing a saved template therefore changes the next session, never this one.
// A session created before snapshots existed carries none; the selected
// template is used and the difference is reported rather than hidden.
const RecipeConfig &Engine::activeRecipe() const {
  const BatchState &b = ledger_.batch;
  if (b.active && b.recipe.id != 0) return b.recipe;
  return recipeSelected(cfg_.recipes);
}

uint32_t Engine::loopWaitRemaining(uint8_t pump_loop, const EngineEnv &env) const {
  if (pump_loop > kPumpLoopPh) return 0;
  return loopWaitRemainingMs(ledger_.loop_wait[pump_loop], env.boot_seq, env.now_ms, env.utc_ms);
}

// Sensor calibration and dosing are mutually exclusive: a reference solution
// in the probe is not the reservoir, and a dose decided from it would be
// decided from the wrong liquid.
bool Engine::calibrationLocked() const {
  if (active_action_id_ != 0) return true;   // any dose in flight, automatic or not
  const BatchState &b = ledger_.batch;
  return b.active != 0 && isAutomaticPhase(b.phase);
}

void Engine::armLoopWait(uint8_t pump, const EngineEnv &env) {
  if (pump >= kPumpCount) return;
  const uint8_t loop = pumpLoopForRole(cfg_.install.pumps[pump].role);
  if (loop > kPumpLoopPh) return;
  const uint32_t wait_ms = cfg_.install.pumps[pump].post_dose_wait_ms;
  if (!isSetU32(wait_ms) || wait_ms == 0) return;
  LoopWait &w = ledger_.loop_wait[loop];
  const uint64_t until = env.now_ms + wait_ms;
  // A wait already running longer than this one is never shortened: whichever
  // deadline is later wins.
  const uint32_t left = loopWaitRemainingMs(w, env.boot_seq, env.now_ms, env.utc_ms);
  if (w.boot == env.boot_seq && left > wait_ms) return;
  w.boot = env.boot_seq;
  w.until_mono_ms = until;
  w.until_utc_ms = env.utc_ms == kNullI64 ? kNullI64 : env.utc_ms + (int64_t)wait_ms;
  w.total_ms = wait_ms;
}

// How long this session has been running, and on what basis.
//
//   calendar   a reliable UTC start anchor: downtime across a restart counts;
//   monotonic  no clock was available when it was created, so the anchor is
//              this boot's monotonic clock. Exact while the node keeps
//              running, and meaningless across a restart -- monotonic
//              timestamps from different boots are not comparable;
//   unresolved the session outlived the boot that anchored it without ever
//              acquiring a calendar anchor. The age is NOT guessed.
bool Engine::sessionElapsedMs(const EngineEnv &env, int64_t *elapsed_ms, uint8_t *basis) const {
  const BatchState &b = ledger_.batch;
  if (basis != NULL) *basis = kAgeNone;
  if (elapsed_ms != NULL) *elapsed_ms = 0;
  if (!b.active) return false;
  if (b.created_utc_ms != kNullI64) {
    // A session WITH a calendar anchor is measured against the calendar, and
    // only against it. Its monotonic anchor measures this boot, not the
    // session, so falling back to it would move a session that has been
    // running for weeks back to its first hours -- and back through phases it
    // has already completed. Without a usable clock the age is unresolved and
    // the last applied phase is retained.
    if (env.utc_ms == kNullI64) {
      if (basis != NULL) *basis = kAgeUnresolved;
      return false;
    }
    const int64_t delta = env.utc_ms - b.created_utc_ms;
    if (delta < 0) {
      // A clock behind the session's own start is not an age.
      if (basis != NULL) *basis = kAgeUnresolved;
      return false;
    }
    if (basis != NULL) *basis = kAgeCalendar;
    if (elapsed_ms != NULL) *elapsed_ms = delta;
    return true;
  }
  if (b.created_boot == env.boot_seq) {
    const uint64_t now_ms = env.now_ms;
    const uint64_t from = b.created_mono_ms;
    if (basis != NULL) *basis = kAgeMonotonic;
    if (elapsed_ms != NULL) *elapsed_ms = now_ms > from ? (int64_t)(now_ms - from) : 0;
    return true;
  }
  if (basis != NULL) *basis = kAgeUnresolved;
  return false;
}

uint8_t Engine::activePhase(const EngineEnv &env, bool *unknown, bool *final_hold,
                            uint32_t *elapsed_days) const {
  const BatchState &b = ledger_.batch;
  if (unknown != NULL) *unknown = false;
  if (final_hold != NULL) *final_hold = false;
  if (elapsed_days != NULL) *elapsed_days = 0;
  int64_t elapsed = 0;
  if (!sessionElapsedMs(env, &elapsed, NULL)) {
    // The condition is exposed rather than restarting phase 1 or guessing an
    // elapsed duration. The last applied phase is retained.
    if (unknown != NULL) *unknown = true;
    return b.active ? b.phase_index : 0;
  }
  const uint32_t days = (uint32_t)(elapsed / 86400000ll);
  if (elapsed_days != NULL) *elapsed_days = days;
  // recipePhaseAt bounds the index to the final phase: past the sum of the
  // durations the last phase is MAINTAINED, never wrapped and never N+1.
  return recipePhaseAt(activeRecipe(), days, final_hold);
}

// A session created with no clock adopts one the first time a usable UTC
// appears in the SAME boot. Its start is derived from the elapsed duration
// already established, so the session is not restarted and its phase does not
// move: only the basis of its age changes.
void Engine::adoptCalendarAnchor(const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  if (!b.active || b.created_utc_ms != kNullI64) return;
  if (env.utc_ms == kNullI64 || b.created_boot != env.boot_seq) return;
  const uint64_t now_ms = env.now_ms;
  const int64_t elapsed = now_ms > b.created_mono_ms ? (int64_t)(now_ms - b.created_mono_ms) : 0;
  b.created_utc_ms = env.utc_ms - elapsed;
  b.age_basis = kAgeCalendar;
  EngineEvent e = baseEvent(kEvBatchCreated, env);
  e.u1 = (uint32_t)(elapsed / 1000ll);
  copyString(e.code, sizeof(e.code), "session_start_dated_from_elapsed_time");
  emit(e);
  persist();
}

int32_t Engine::activeEcTarget(const EngineEnv &env) const {
  bool unknown = false;
  const uint8_t idx = activePhase(env, &unknown, NULL, NULL);
  const RecipeConfig &r = activeRecipe();
  if (unknown || idx >= r.phase_count) return kUnsetI32;
  return r.phases[idx].target_uscm;
}

// Recomputes the active phase and the EC band it implies. A phase change is
// reported once and persisted, so a reset never replays it.
void Engine::refreshPhase(const EngineEnv &env) {
  adoptCalendarAnchor(env);
  BatchState &b = ledger_.batch;
  bool unknown = false, final_hold = false;
  uint32_t days = 0;
  const uint8_t idx = activePhase(env, &unknown, &final_hold, &days);
  phase_unknown_ = unknown;
  phase_final_hold_ = final_hold;
  session_day_ = unknown ? kUnsetU32 : days;
  if (!unknown && b.active && idx != b.phase_index) {
    EngineEvent e = baseEvent(kEvPhaseAdvanced, env);
    e.u1 = b.phase_index;
    e.u2 = idx;
    e.v1 = idx < activeRecipe().phase_count ? activeRecipe().phases[idx].target_uscm : kUnsetI32;
    uint32_t ra = 0, rb = 0;
    if (recipeRatio(activeRecipe(), idx, &ra, &rb)) {
      e.requested_ul = ra;
      e.reserved_ul = rb;
    }
    copyString(e.code, sizeof(e.code), final_hold ? "final_phase_maintained" : "phase_duration_elapsed");
    b.phase_index = idx;
    emit(e);
    persist();
  }
  phase_index_ = unknown ? b.phase_index : idx;
  const int32_t target = unknown || phase_index_ >= activeRecipe().phase_count
                             ? kUnsetI32
                             : activeRecipe().phases[phase_index_].target_uscm;
  if (target != ec_band_target_) {
    ec_band_target_ = target;
    ec_band_ = ecBandForTarget(cfg_.profile.ec_tol, target);
    // A new target means the previous deviation windows describe another band.
    ec_.below_band.reset();
    ec_.above_band.reset();
    ec_.below_warn.reset();
    ec_.above_warn.reset();
  }
}

void Engine::reportBottleLevels(const EngineEnv &env) {
  for (uint8_t i = 0; i < kBottleCount; ++i) {
    const BottleSlot &bs = ledger_.inventory.slots[i];
    const uint8_t now_level = bottleLevel(bs);
    if (now_level == bottle_level_[i]) continue;
    const uint8_t was = bottle_level_[i];
    bottle_level_[i] = now_level;
    EngineEvent e = baseEvent(kEvBottleLevel, env);
    e.u1 = i;
    e.u2 = bs.pump < kPumpCount ? bs.pump : 0xFF;
    e.pump = bs.pump < kPumpCount ? bs.pump : 0xFF;
    e.estimated_ul = bottleQuantityKnown(bs) ? bs.remaining_ul : kUnsetU32;
    e.reserved_ul = bs.low_ul;
    e.v1 = (int32_t)was;
    e.v2 = (int32_t)now_level;
    copyString(e.code, sizeof(e.code), bottleLevelName(now_level));
    emit(e);
  }
}

uint8_t Engine::idlePhase() const {
  return (modeIsAutomatic(cfg_.control.mode) && commissioning_missing_ != 0) ? kPhaseUncommissioned
                                                                           : kPhaseIdle;
}

// ===========================================================================
//  Small helpers
// ===========================================================================
bool Engine::persist() {
  if (!ledger_loaded_ || ports_ == NULL) {
    ledger_ok_ = false;
    return false;
  }
  if (!ports_->persistLedger(ledger_)) {
    ledger_ok_ = false;
    return false;
  }
  return true;
}

void Engine::emit(const EngineEvent &e) {
  if (ports_ != NULL) ports_->emitEvent(e);
}

EngineEvent Engine::baseEvent(uint16_t type, const EngineEnv &env) const {
  EngineEvent e;
  engineEventClear(&e);
  e.type = type;
  e.mono_ms = env.now_ms;
  const BatchState &b = ledger_.batch;
  e.phase = b.active ? b.phase : idlePhase();
  e.prior_phase = b.active ? b.prior_phase : e.phase;
  e.hold_reason = b.active ? b.hold_reason : kHoldNone;
  e.mode = b.active ? b.mode : cfg_.control.mode;
  if (b.active) copyString(e.batch_id, sizeof(e.batch_id), b.batch_id);
  return e;
}

void Engine::setDecision(const char *d) { copyString(last_decision_, sizeof(last_decision_), d); }

void Engine::clearActive() {
  active_action_id_ = 0;
  active_pump_ = 0xFF;
  active_kind_ = kKindNone;
  active_requested_ul_ = 0;
  active_started_ = false;
  active_sent_ms_ = 0;
  pending_stop_reason_ = kStopNone;
}

void Engine::requestStop(uint8_t reason) {
  if (ports_ != NULL) ports_->stopDosing(reason);
  if (active_action_id_ != 0 && pending_stop_reason_ == kStopNone) pending_stop_reason_ = reason;
}

void Engine::setPhase(uint8_t phase, const EngineEnv &env, uint16_t event_type, const char *code) {
  BatchState &b = ledger_.batch;
  const uint8_t previous = b.phase;
  b.phase = phase;
  ++control_revision_;
  if (event_type != kEvNone) {
    EngineEvent e = baseEvent(event_type, env);
    e.phase = phase;
    e.prior_phase = previous;
    e.hold_reason = b.hold_reason;
    if (code != NULL) copyString(e.code, sizeof(e.code), code);
    emit(e);
  }
}

void Engine::enterFaultHold(uint8_t reason, const EngineEnv &env, const char *code) {
  BatchState &b = ledger_.batch;
  latched_alarms_ |= alarmForHold(reason);
  if (active_action_id_ != 0 && pending_stop_reason_ == kStopNone) {
    requestStop(reason == kHoldLedgerFailure ? kStopLedger : kStopFault);
  }
  pair_pending_ = 0;
  response_kind_ = 0;
  setDecision(code != NULL ? code : holdReasonName(reason));
  if (!b.active) return;
  if (b.phase == kPhaseFaultHold || b.phase == kPhaseRecoveryHold || b.phase == kPhaseOta) return;
  if (isAutomaticPhase(b.phase)) b.prior_phase = b.phase;
  b.hold_reason = reason;
  if (active_action_id_ == 0) action_state_ = kActReady;
  setPhase(kPhaseFaultHold, env, kEvHoldEntered, code);
  if (reason != kHoldLedgerFailure) persist();
}

void Engine::resumeInto(uint8_t phase, const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  b.hold_reason = kHoldNone;
  resetDecisionWindows();
  response_kind_ = 0;
  pair_pending_ = 0;
  dose_check_reported_ = false;
  last_dose_check_ = kDoseOk;
  next_decision_ms_ = 0;
  settle_start_ms_ = env.now_ms;
  if (phase == kPhaseBaseline) {
    startMix(kActFinalMix, cfg_.timing.baseline_mix_s, env);
  } else {
    startMix(kActFinalMix, cfg_.timing.final_mix_s, env);
  }
  setPhase(phase, env, kEvResumed, NULL);
}

// ===========================================================================
//  Channels
// ===========================================================================
void Engine::resetDecisionWindows() {
  ChannelState *cs[2] = {&ph_, &ec_};
  for (int i = 0; i < 2; ++i) {
    cs[i]->window.reset();
    cs[i]->below_band.reset();
    cs[i]->above_band.reset();
    cs[i]->below_warn.reset();
    cs[i]->above_warn.reset();
  }
}

// Freshness on the ENGINE's clock, from the newest accepted frame: a bus
// worker that stops publishing cannot keep a value alive. Qualification gaps
// after one failed poll are not staleness -- new frames keep arriving.
uint32_t Engine::solutionMl(const EngineEnv &env) const {
  if (env.solution_from_sensor) return env.solution_ml;
  return cfg_.control.reservoir_ml;
}

uint8_t Engine::solutionBlock(const EngineEnv &env) const {
  if (env.solution_from_sensor) {
    if (!isSetU32(env.solution_ml)) return kLoopSolutionVolume;
    if (env.solution_ml == 0) return kLoopReservoir;  // a calibrated empty tank
  } else if (!isSetU32(cfg_.control.reservoir_ml) || cfg_.control.reservoir_ml == 0) {
    return kLoopReservoir;
  }
  if (env.solution_low) return kLoopSolutionLow;
  return kLoopOk;
}

bool Engine::locallyFresh(const ChannelState &c, uint64_t now) const {
  (void)c;
  if (last_sample_ms_ == 0) return false;
  if (last_sample_ms_ > now) return true;
  return now - last_sample_ms_ <= cfg_.sensor.freshness_ms;
}

bool Engine::channelUsable(const ChannelState &c, uint64_t now) const {
  if (!c.usable) return false;
  if (!locallyFresh(c, now)) return false;
  return gateOf(c) == kGateReady;
}

StabilityResult Engine::evalStability(const ChannelState &c, bool is_ph, uint64_t now) const {
  const TimingConfig &t = cfg_.timing;
  return c.window.evaluate(now, t.stable_window_s * 1000u, cfg_.sensor.poll_period_ms,
                           cfg_.sensor.freshness_ms,
                           is_ph ? t.ph_stable_range_mph : t.ec_stable_range_uscm,
                           is_ph ? t.ph_stable_slope_mph_per_min : t.ec_stable_slope_uscm_per_min);
}

void Engine::updateChannel(ChannelState *c, const ChannelObservation &o, const Band &band) {
  c->quality = o.quality;
  if (o.quality != kQualOk || o.value == kUnsetI32) {
    // Invalid data follows sensor-fault logic: it can never become a believable
    // extreme value, and it clears every stability/persistence window.
    c->usable = false;
    c->window.reset();
    c->below_band.reset();
    c->above_band.reset();
    c->below_warn.reset();
    c->above_warn.reset();
    return;
  }
  const uint32_t max_age = cfg_.sensor.freshness_ms;
  // Already the control median of new accepted samples (hc_phec): it is not
  // filtered a second time here.
  const int32_t f = o.value;
  c->filtered = f;
  c->usable = true;
  c->have_valid = true;
  c->last_valid_ms = o.mono_ms;
  c->window.push(o.mono_ms, f, max_age);
  c->below_band.update(f < band.band_low, o.mono_ms);
  c->above_band.update(f > band.band_high, o.mono_ms);
  c->below_warn.update(f < band.warn_low, o.mono_ms);
  c->above_warn.update(f > band.warn_high, o.mono_ms);
}

void Engine::refreshChannel(ChannelState *c, bool is_ph, const EngineEnv &env) {
  const uint64_t now = env.now_ms;
  if (c->usable && !channelUsable(*c, now)) {
    // Freshness lapsed: a cached value is never evidence of anything.
    c->usable = false;
    c->window.reset();
    c->below_band.reset();
    c->above_band.reset();
    c->below_warn.reset();
    c->above_warn.reset();
  }
  // A channel is expected once its bus is commissioned (and, for EC, its
  // electrode profile confirmed). Settling, qualification and maintenance
  // are normal states, not faults; offline, stale or invalid data is.
  const uint8_t gate = gateOf(*c);
  const bool expected = cfg_.sensor.transceiver != kXcvrUnconfirmed &&
                        (is_ph || cfg_.sensor.electrode != kElectrodeUnconfirmed);
  const bool bad = expected && sensorGateIsFault(gate) && gate != kGateMaintenance;
  if (bad) {
    if (!c->bad_active) {
      c->bad_active = true;
      c->bad_since_ms = c->have_valid ? c->last_valid_ms : now;
    }
    if (!c->fault_active && elapsedSince(now, c->bad_since_ms) >= cfg_.sensor.freshness_ms) {
      c->fault_active = true;
      EngineEvent e = baseEvent(kEvSensorFault, env);
      e.channel = is_ph ? 0 : 1;
      e.v1 = c->quality;
      e.v2 = gate;
      e.u1 = (uint32_t)elapsedSince(now, c->bad_since_ms);
      copyString(e.code, sizeof(e.code), sensorGateName(gate));
      emit(e);
    }
  } else {
    if (c->fault_active) {
      c->fault_active = false;
      EngineEvent e = baseEvent(kEvSensorRecovered, env);
      e.channel = is_ph ? 0 : 1;
      e.u1 = (uint32_t)elapsedSince(now, c->bad_since_ms);
      copyString(e.code, sizeof(e.code), "fresh_valid_acquisitions");
      emit(e);
    }
    c->bad_active = false;
  }
}

void Engine::checkHardBounds(const EngineEnv &env) {
  const BatchState &b = ledger_.batch;
  if (!b.active || !isAutomaticPhase(b.phase)) return;
  const CropProfile &p = cfg_.profile;
  // Each loop protects only its own channel: a pH lockout never stops EC and
  // an EC lockout never stops pH.
  if (phLoopEnabled() && ph_.usable) {
    if (ph_.filtered < p.ph.hard_low) {
      enterFaultHold(kHoldPhHardLockout, env, "ph_below_hard_low");
      return;
    }
    if (ph_.filtered > p.ph.hard_high) {
      enterFaultHold(kHoldPhHardLockout, env, "ph_above_hard_high");
      return;
    }
  }
  if (ecLoopEnabled() && ec_.usable && ec_band_target_ != kUnsetI32) {
    // High EC never requests nutrients: it needs a water/solution review.
    if (ec_.filtered > ec_band_.hard_high) {
      enterFaultHold(kHoldEcHardLockout, env, "ec_above_hard_high");
      return;
    }
    if (ec_.filtered < ec_band_.hard_low) {
      enterFaultHold(kHoldEcHardLockout, env, "ec_below_hard_low");
    }
  }
}

// ===========================================================================
//  Observations and time
// ===========================================================================
void Engine::onObservation(const Observation &obs, const EngineEnv &env) {
  const uint8_t prev_ph = ph_gate_;
  const uint8_t prev_ec = ec_gate_;
  ph_gate_ = obs.ph_gate;
  ec_gate_ = obs.ec_gate;
  link_ = obs.link;
  measurement_ = obs.measurement;
  // A gate that closes, even only to inhibit, restarts that loop's correction
  // qualification: history from before a gap never justifies a dose after it.
  if (prev_ph == kGateReady && ph_gate_ != kGateReady) resetChannel(&ph_, false);
  if (prev_ec == kGateReady && ec_gate_ != kGateReady) resetChannel(&ec_, false);
  if (!obs.new_sample) return;
  last_sample_ms_ = env.now_ms;
  updateChannel(&ph_, obs.ph, cfg_.profile.ph);
  updateChannel(&ec_, obs.ec, ec_band_);
  checkHardBounds(env);
}

// ===========================================================================
//  Sensor faults
// ===========================================================================
// The first reason a running session must stop, or NULL. Only the loops the
// session regulates count: a missing EC profile never stops a pH session.
const char *Engine::sessionSensorFault(uint64_t now) const {
  if (phLoopEnabled()) {
    if (sensorGateIsFault(ph_gate_)) return sensorGateName(ph_gate_);
    if (!locallyFresh(ph_, now)) return "stale";
  }
  if (ecLoopEnabled()) {
    if (sensorGateIsFault(ec_gate_)) return sensorGateName(ec_gate_);
    if (!locallyFresh(ec_, now)) return "stale";
  }
  return NULL;
}

// Every dosing output OFF now, pending A:B work dropped for good, the session
// ended through the ordinary stop lifecycle with reason sensor_fault, and a
// latch that only an acknowledgement on a healthy sensor clears. The partial
// injection is recorded by onDoseEnded() from its measured ON time.
void Engine::sensorFaultStop(const EngineEnv &env, const char *code) {
  ++sensor_faults_;
  sensor_fault_latched_ = true;
  copyString(sensor_fault_code_, sizeof(sensor_fault_code_), code);
  requestStop(kStopSensorFault);
  pair_pending_ = 0;
  response_kind_ = 0;
  EngineEvent e = baseEvent(kEvSensorFault, env);
  e.u1 = link_;
  e.v1 = ph_gate_;
  e.v2 = ec_gate_;
  e.action_id = active_action_id_;
  copyString(e.code, sizeof(e.code), code);
  emit(e);
  setDecision("sensor_fault_stop");
  ++control_revision_;
  BatchState &b = ledger_.batch;
  if (!b.active) return;
  if (active_action_id_ != 0) {
    end_session_after_stop_ = true;
    copyString(end_session_code_, sizeof(end_session_code_), "sensor_fault");
    return;
  }
  action_state_ = kActReady;
  endBatch(env, "sensor_fault");
}

bool Engine::guard(const EngineEnv &env) {
  if (end_session_after_stop_ || pending_stop_reason_ != kStopNone) return false;  // a stop is already under way
  const uint64_t now = env.now_ms;
  const BatchState &b = ledger_.batch;
  if (b.active && isAutomaticPhase(b.phase)) {
    const char *why = sessionSensorFault(now);
    if (why != NULL) {
      sensorFaultStop(env, why);
      return true;
    }
    return false;
  }
  // An operator dose into the reservoir: the channel of the loop it feeds.
  // A flow trial into a measuring container does not depend on the reading.
  if (active_action_id_ == 0 || active_pump_ >= kPumpCount) return false;
  const ActionEntry *e = ledgerFindConst(ledger_, active_action_id_);
  if (e == NULL || !e->into_reservoir) return false;
  const uint8_t loop = pumpLoopForRole(cfg_.install.pumps[active_pump_].role);
  if (loop > kPumpLoopPh) return false;
  const ChannelState &c = loop == kPumpLoopPh ? ph_ : ec_;
  const uint8_t g = gateOf(c);
  if (sensorGateIsFault(g) || !locallyFresh(c, now)) {
    sensorFaultStop(env, sensorGateIsFault(g) ? sensorGateName(g) : "stale");
    return true;
  }
  return false;
}

void Engine::restoreSensorFault(const char *code) {
  sensor_fault_latched_ = true;
  copyString(sensor_fault_code_, sizeof(sensor_fault_code_), code != NULL && code[0] ? code : "sensor_fault");
}

void Engine::endSessionForSourceChange(const EngineEnv &env) {
  if (!ledger_.batch.active) return;
  pair_pending_ = 0;
  response_kind_ = 0;
  action_state_ = kActReady;
  endBatch(env, "sensor_source_changed");
}

// The one reason a session may not start or resume on the current sensor
// state, or NULL.
const char *Engine::sensorRefusal(uint64_t now) const {
  if (sensor_maint_ != kMaintNone) return "sensor_maintenance";
  if (sensor_fault_latched_) return "sensor_fault_unacknowledged";
  if (phLoopEnabled() && (ph_gate_ != kGateReady || !locallyFresh(ph_, now))) return "sensor_not_ready";
  if (ecLoopEnabled() && (ec_gate_ != kGateReady || !locallyFresh(ec_, now))) return "sensor_not_ready";
  return NULL;
}

void Engine::tick(const EngineEnv &env) {
  const uint64_t now = env.now_ms;
  boot_seq_ = env.boot_seq;
  ledger_ok_ = ledger_ok_ && env.ledger_available;
  commissioning_missing_ = commissioningMissing(cfg_, cfg_.control.mode);
  guard(env);
  refreshChannel(&ph_, true, env);
  refreshChannel(&ec_, false, env);
  refreshPhase(env);
  const TimeRef tr = {env.boot_seq, now};
  ph_pulses_24h_ = ledgerPhPulses24h(&ledger_, tr);
  reportBottleLevels(env);
  BatchState &b = ledger_.batch;

  if (active_action_id_ != 0) {
    if (!active_started_) {
      if (elapsedSince(now, active_sent_ms_) > kStartAckTimeoutMs) {
        // Never confirmed as started: stop defensively and treat the outcome
        // as uncertain rather than assuming the pump never ran.
        requestStop(kStopStartTimeout);
        onDoseEnded(active_action_id_, kUnsetU32, kEndInterrupted, env);
      }
    } else if (pending_stop_reason_ == kStopNone && actionKindAutomatic(active_kind_)) {
      // A lost or invalid measurement is guard()'s: it stops the dose AND ends
      // the session. A bounded injection otherwise finishes while its reading
      // stays fresh, even through a degraded poll.
      if (cfg_.install.circulation_required && !env.circulation_commanded) requestStop(kStopCirculation);
    }
  } else if (b.active && isAutomaticPhase(b.phase)) {
    if (!ledger_ok_) {
      enterFaultHold(kHoldLedgerFailure, env, "dose_ledger_unavailable");
    } else {
      stepMaintenance(env);
    }
  }
  updateAlarms(env);
  computeInhibitions(env);
}

// ===========================================================================
//  Substates
// ===========================================================================
void Engine::startMix(uint8_t state, uint32_t seconds, const EngineEnv &env) {
  action_state_ = state;
  mix_duration_ms_ = seconds * 1000u;
  mix_until_ms_ = env.now_ms + mix_duration_ms_;
}

// Stability of the channels the ENABLED loops actually need. A disabled or
// unavailable loop never holds the other one in "wait stable".
bool Engine::requiredStable(const EngineEnv &env, StabilityResult *ph, StabilityResult *ec) const {
  const uint64_t now = env.now_ms;
  memset(ph, 0, sizeof(*ph));
  memset(ec, 0, sizeof(*ec));
  bool any = false;
  if (phLoopEnabled()) {
    if (!channelUsable(ph_, now)) return false;
    *ph = evalStability(ph_, true, now);
    if (!ph->stable) return false;
    any = true;
  } else if (channelUsable(ph_, now)) {
    *ph = evalStability(ph_, true, now);  // informational only
  }
  if (ecLoopEnabled()) {
    if (!channelUsable(ec_, now)) return false;
    *ec = evalStability(ec_, false, now);
    if (!ec->stable) return false;
    any = true;
  } else if (channelUsable(ec_, now)) {
    *ec = evalStability(ec_, false, now);
  }
  // With no loop enabled there is nothing to settle for: the substate machine
  // moves on instead of waiting for a measurement nobody regulates.
  (void)any;
  return true;
}

bool Engine::advanceSubstate(const EngineEnv &env) {
  const uint64_t now = env.now_ms;
  const uint64_t max_settle_ms = (uint64_t)cfg_.timing.max_settle_s * 1000ull;
  switch (action_state_) {
  case kActReady:
    return true;
  case kActDosing:
    return false;
  case kActInterStageMix:
  case kActFinalMix: {
    if (cfg_.install.circulation_required && !env.circulation_commanded) {
      // No circulation, no mixing: the minimum mixing time restarts.
      mix_until_ms_ = now + mix_duration_ms_;
      if (elapsedSince(now, settle_start_ms_) > max_settle_ms) {
        enterFaultHold(kHoldCirculationLoss, env, "circulation_not_commanded_during_mixing");
      }
      return false;
    }
    if (now < mix_until_ms_) return false;
    if (action_state_ == kActInterStageMix) {
      action_state_ = kActReady;
      return true;
    }
    // Stability and deviation persistence are measured after mixing only.
    resetDecisionWindows();
    action_state_ = kActWaitStable;
    return false;
  }
  case kActWaitStable: {
    StabilityResult phs, ecs;
    if (requiredStable(env, &phs, &ecs)) {
      onSettled(env, phs, ecs);
      return false;
    }
    if (elapsedSince(now, settle_start_ms_) > max_settle_ms) {
      enterFaultHold(kHoldSettleTimeout, env, "not_stable_within_max_settle");
    }
    return false;
  }
  case kActCooldown:
    // Value kept in the vocabulary, never produced any more: waiting between
    // corrections is now each loop's own post-dose wait, evaluated in decide()
    // so one loop can dose while the other is still waiting.
    action_state_ = kActReady;
    return true;
  default:
    action_state_ = kActReady;
    return true;
  }
}

void Engine::onSettled(const EngineEnv &env, const StabilityResult &phs, const StabilityResult &ecs) {
  BatchState &b = ledger_.batch;
  if (response_kind_ != 0) {
    const bool is_ph = response_kind_ == 1 || response_kind_ == 2;
    const int32_t threshold =
        is_ph ? cfg_.install.ph_min_response_mph : cfg_.install.ec_min_response_uscm;
    const int32_t post = is_ph ? (phs.covered ? phs.mean : kUnsetI32)
                               : (ecs.covered ? ecs.mean : kUnsetI32);
    EngineEvent e = baseEvent(kEvResponseCheck, env);
    e.channel = is_ph ? 0 : 1;
    e.v1 = response_pre_value_;
    e.v2 = post;
    e.v3 = threshold;
    e.u1 = response_kind_;
    const uint8_t kind = response_kind_;
    response_kind_ = 0;
    if (!isSetI32(threshold) || post == kUnsetI32 || response_pre_value_ == kUnsetI32) {
      // Uncharacterized installation: no response threshold is invented.
      copyString(e.code, sizeof(e.code), "check_disabled_uncharacterized");
      emit(e);
    } else {
      const int32_t delta = post - response_pre_value_;
      const int32_t along = kind == 2 ? -delta : delta;
      if (along >= threshold) {
        b.ineffective_count = 0;
        copyString(e.code, sizeof(e.code), "expected_direction");
        emit(e);
      } else if (along <= -threshold) {
        copyString(e.code, sizeof(e.code), "wrong_direction");
        emit(e);
        enterFaultHold(kHoldWrongDirection, env, "wrong_direction_response");
        return;
      } else {
        ++b.ineffective_count;
        e.u2 = b.ineffective_count;
        copyString(e.code, sizeof(e.code), "insufficient_response");
        emit(e);
        if (b.ineffective_count >= cfg_.install.max_ineffective) {
          enterFaultHold(kHoldIneffective, env, "repeated_insufficient_response");
          return;
        }
      }
      persist();
    }
  }
  action_state_ = kActReady;
}

bool Engine::preStepChecks(const EngineEnv &env, bool startup) {
  (void)startup;
  const uint64_t now = env.now_ms;
  const bool waited_too_long =
      elapsedSince(now, settle_start_ms_) > (uint64_t)cfg_.timing.max_settle_s * 1000ull;
  if (!ledger_ok_) {
    enterFaultHold(kHoldLedgerFailure, env, "dose_ledger_unavailable");
    return false;
  }
  // Only the channel that drives the pending half of the operation matters.
  const bool ec_pair = pair_second_kind_ == kKindEcIncrementA || pair_second_kind_ == kKindEcIncrementB;
  if (ec_pair ? !channelUsable(ec_, now) : !channelUsable(ph_, now)) {
    setDecision("waiting_for_required_inputs");
    if (waited_too_long) enterFaultHold(kHoldSensorFault, env, "inputs_unavailable_between_stages");
    return false;
  }
  if (cfg_.install.circulation_required && !env.circulation_commanded) {
    setDecision("waiting_for_circulation");
    if (waited_too_long) enterFaultHold(kHoldCirculationLoss, env, "circulation_not_commanded_between_stages");
    return false;
  }
  {
    const uint8_t sb = solutionBlock(env);
    if (sb != kLoopOk) {
      setDecision(sb == kLoopSolutionLow ? "solution_low"
                  : sb == kLoopSolutionVolume ? "solution_volume_unavailable" : "reservoir_volume_unknown");
      if (waited_too_long) enterFaultHold(kHoldDoseRefused, env, "reservoir_volume_unknown_mid_operation");
      return false;
    }
  }
  // EC reaching or crossing its setpoint during the wait between A and B is
  // NOT an interruption. B is the committed second half of one event that was
  // planned, bounded and reserved before A ran; cancelling it here would leave
  // a correction the operator never asked for -- A alone, at the wrong ratio.
  // Hard lockouts, invalid readings, faults and Stop still take precedence and
  // are checked above and in tick().
  return true;
}

// ===========================================================================
//  Regulation
// ===========================================================================
void Engine::stepMaintenance(const EngineEnv &env) {
  if (!advanceSubstate(env)) return;
  if (pair_pending_ != 0) {
    continuePair(env);
    return;
  }
  const uint64_t now = env.now_ms;
  if (next_decision_ms_ != 0 && now < next_decision_ms_) return;
  next_decision_ms_ = now + (uint64_t)cfg_.timing.decision_interval_s * 1000ull;
  decide(env);
}

uint8_t Engine::planChecked(uint8_t pump, uint32_t amount, uint32_t *duration, const EngineEnv &env) {
  if (pump >= kPumpCount) return kDoseRoleUnassigned;
  const PumpConfig &p = cfg_.install.pumps[pump];
  uint8_t c = planVolumePulse(p, amount, duration);
  if (c != kDoseOk) return c;
  const TimeRef tr = {env.boot_seq, env.now_ms};
  const BudgetUsage u = ledgerUsage(&ledger_, pump, tr);
  c = checkBudget(p, u, amount, true);
  if (c != kDoseOk) return c;
  c = inventoryCheckDose(ledger_.inventory, pump, amount, cfg_.install.inventory_gate);
  if (c != kDoseOk) return c;
  if (!ledgerHasRoom(ledger_)) return kDoseLedgerFull;
  return kDoseOk;
}

void Engine::handleDoseCheck(uint8_t check, const EngineEnv &env, bool structural_hold) {
  last_dose_check_ = check;
  if (!dose_check_reported_) {
    EngineEvent e = baseEvent(kEvBudgetHold, env);
    e.bits = check;
    copyString(e.code, sizeof(e.code), doseCheckName(check));
    emit(e);
    dose_check_reported_ = true;
  }
  char d[48];
  snprintf(d, sizeof(d), "blocked:%s", doseCheckName(check));
  setDecision(d);
  if (structural_hold) enterFaultHold(kHoldDoseRefused, env, doseCheckName(check));
}

bool Engine::reversalWindowActive(const EngineEnv &env) const {
  const BatchState &b = ledger_.batch;
  if (b.last_ph_direction == 0) return false;
  if (b.last_ph_boot != env.boot_seq) return true;  // unknown elapsed time: conservative
  const uint64_t window =
      2ull * ((uint64_t)cfg_.timing.max_settle_s + cfg_.timing.min_correction_interval_s) * 1000ull;
  return elapsedSince(env.now_ms, b.last_ph_mono_ms) < window;
}

namespace {
uint8_t loopBlockForDoseCheck(uint8_t check) {
  switch (check) {
  case kDoseOk: return kLoopOk;
  case kDoseBottleEmpty:
  case kDoseInventoryUnknown: return kLoopBottle;
  case kDoseHourBudget:
  case kDoseDayBudget:
  case kDoseBatchBudget:
  case kDosePhPulseLimit:
  case kDoseFeedLimit:
  case kDoseLedgerFull: return kLoopBudget;
  default: return kLoopSetup;
  }
}
}  // namespace

// One EC correction. `total_ul` is the phase's nutrient volume for the whole
// reservoir; the effective ratio splits it into the A and B VOLUMES, and each
// pump's own calibration turns its share into a run time. Different flow
// rates therefore cannot distort the intended proportion, and a pulse
// constraint can never turn an A:B volume ratio into equal ON times.
// What is left of each cumulative budget, expressed as a per-dose ceiling, so
// the pair planner can respect the hourly, daily, session and bottle limits on
// the same axis as the operator's own bounds.
uint32_t Engine::remainingAllowance(uint8_t pump, const EngineEnv &env) const {
  const PumpConfig &p = cfg_.install.pumps[pump];
  const TimeRef tr = {env.boot_seq, env.now_ms};
  LedgerState &l = const_cast<LedgerState &>(ledger_);
  const BudgetUsage u = ledgerUsage(&l, pump, tr);
  uint64_t left = 0xFFFFFFFEull;
  const uint32_t caps[3] = {p.max_hour_ul, p.max_24h_ul, p.max_batch_ul};
  const uint32_t used[3] = {u.hour_ul, u.day_ul, u.batch_ul};
  for (int i = 0; i < 3; ++i) {
    if (!isSetU32(caps[i])) continue;
    const uint64_t remaining = caps[i] > used[i] ? (uint64_t)(caps[i] - used[i]) : 0ull;
    if (remaining < left) left = remaining;
  }
  // What the bottle is believed to hold is a ceiling too, when it is known.
  const int slot = bottleForPump(ledger_.inventory, pump);
  if (slot >= 0 && cfg_.install.inventory_gate != kGateWarnOnly) {
    const BottleSlot &bs = ledger_.inventory.slots[slot];
    if (bottleQuantityKnown(bs) && (uint64_t)bs.remaining_ul < left) left = bs.remaining_ul;
  }
  return (uint32_t)left;
}

bool Engine::tryStartEcPair(uint32_t total_ul, uint32_t ratio_a, uint32_t ratio_b,
                            int32_t pre_value, const EngineEnv &env) {
  const int pa = pumpIndexForRole(cfg_.install, kRoleNutrientA);
  const int pb = pumpIndexForRole(cfg_.install, kRoleNutrientB);
  if (pa < 0 || pb < 0) {
    handleDoseCheck(kDoseRoleUnassigned, env, false);
    ec_block_ = kLoopSetup;
    return false;
  }
  // The readiness of each bottle is judged first, so an empty one is reported
  // as an empty bottle rather than as an impossible ratio.
  for (int k = 0; k < 2; ++k) {
    const uint8_t pump = (uint8_t)(k == 0 ? pa : pb);
    const uint32_t share = k == 0 ? ratio_a : ratio_b;
    if (share == 0) continue;
    const uint8_t inv = inventoryCheckDose(ledger_.inventory, pump, 1u, cfg_.install.inventory_gate);
    if (inv != kDoseOk) {
      handleDoseCheck(inv, env, false);
      ec_block_ = loopBlockForDoseCheck(inv);
      return false;
    }
  }
  // The whole pair is planned, bounded and checked BEFORE A starts. The ratio
  // is preserved by scaling the pair together; A is never clamped alone.
  DoseWindow cap_a = {1u, remainingAllowance((uint8_t)pa, env)};
  DoseWindow cap_b = {1u, remainingAllowance((uint8_t)pb, env)};
  PairPlan plan;
  uint8_t c = planEcPair(cfg_.install.pumps[pa], cfg_.install.pumps[pb], ratio_a, ratio_b, total_ul,
                         &cap_a, &cap_b, &plan);
  if (c != kDoseOk) {
    handleDoseCheck(c, env, false);
    ec_block_ = loopBlockForDoseCheck(c);
    return false;
  }
  const uint32_t ua = plan.a_ul;
  const uint32_t ub = plan.b_ul;
  uint32_t da = 0, db = 0;
  // Every remaining limit is verified on the planned pair before anything runs.
  c = kDoseOk;
  if (ua > 0) c = planChecked((uint8_t)pa, ua, &da, env);
  if (c == kDoseOk && ub > 0) c = planChecked((uint8_t)pb, ub, &db, env);
  if (c != kDoseOk) {
    handleDoseCheck(c, env, false);
    ec_block_ = loopBlockForDoseCheck(c);
    return false;
  }
  if (ua == 0 && ub == 0) {
    handleDoseCheck(kDoseZeroAmount, env, false);
    ec_block_ = kLoopSetup;
    return false;
  }
  const bool a_first = activeRecipe().b_first == 0;
  uint8_t first_pump = (uint8_t)(a_first ? pa : pb);
  uint32_t first_ul = a_first ? ua : ub;
  uint32_t first_ms = a_first ? da : db;
  uint8_t first_kind = a_first ? (uint8_t)kKindEcIncrementA : (uint8_t)kKindEcIncrementB;
  pair_second_pump_ = (uint8_t)(a_first ? pb : pa);
  pair_second_ul_ = a_first ? ub : ua;
  pair_second_kind_ = a_first ? (uint8_t)kKindEcIncrementB : (uint8_t)kKindEcIncrementA;
  // A one-sided ratio ("150:0") is a legitimate proportion: the empty half is
  // simply not commanded, and the other half runs alone.
  if (first_ul == 0) {
    first_pump = pair_second_pump_;
    first_ul = pair_second_ul_;
    first_kind = pair_second_kind_;
    first_ms = a_first ? db : da;
    pair_second_ul_ = 0;
  }
  pair_op_id_ = ledger_.next_op_id++;
  pair_pending_ = pair_second_ul_ > 0 ? 1 : 0;
  response_kind_ = 3;
  response_pre_value_ = pre_value;
  if (!beginDose(first_pump, first_ul, first_ms, first_kind, 0xFF, pair_op_id_, 1, "", env)) {
    pair_pending_ = 0;
    response_kind_ = 0;
    return false;
  }
  return true;
}

void Engine::continuePair(const EngineEnv &env) {
  if (!preStepChecks(env, false)) return;
  // The delay between A and B is A's own post-dose wait: the same setting,
  // not a second timer beside it.
  if (loopWaitRemaining(kPumpLoopEc, env) > 0) {
    setDecision("ec_pair_waiting_after_first_half");
    return;
  }
  uint32_t duration = 0;
  const uint8_t c = planChecked(pair_second_pump_, pair_second_ul_, &duration, env);
  if (c != kDoseOk) {
    // The second half cannot be delivered: never compensate or guess.
    pair_pending_ = 0;
    last_dose_check_ = c;
    enterFaultHold(kHoldDoseRefused, env, doseCheckName(c));
    return;
  }
  pair_pending_ = 0;
  if (!beginDose(pair_second_pump_, pair_second_ul_, duration, pair_second_kind_, 0xFF, pair_op_id_, 1,
                 "", env)) {
    if (ledger_.batch.phase != kPhaseFaultHold) {
      enterFaultHold(kHoldDoseRefused, env, "second_half_not_started");
    }
  }
}

// Two independent decisions sharing one dosing scheduler.
//
// Each loop is evaluated on its OWN measurement, its OWN target and its OWN
// readiness. A loop that cannot act records its reason and the other loop is
// still evaluated. Only one pump runs at a time, so the loops are ordered
// (EC first, then pH) rather than allowed to race.
void Engine::decide(const EngineEnv &env) {
  const uint64_t now = env.now_ms;
  BatchState &b = ledger_.batch;
  // Three conditions, kept distinct and never added twice:
  //   persistence  how long the reading has been asking for a correction;
  //   wait         how long since the previous dose of THIS loop ended;
  //   stability    the existing settling requirement.
  const uint32_t ec_persist_ms = cfg_.install.ec_persistence_s * 1000u;
  const uint32_t ph_persist_ms = cfg_.install.ph_persistence_s * 1000u;
  const uint32_t ec_wait_ms = loopWaitRemaining(kPumpLoopEc, env);
  const uint32_t ph_wait_ms = loopWaitRemaining(kPumpLoopPh, env);
  last_dose_check_ = kDoseOk;
  ph_block_ = phLoopEnabled() ? (uint8_t)kLoopOk : (uint8_t)kLoopDisabled;
  ec_block_ = ecLoopEnabled() ? (uint8_t)kLoopOk : (uint8_t)kLoopDisabled;

  if (!phLoopEnabled() && !ecLoopEnabled()) {
    setDecision("no_loop_enabled_monitoring_only");
    return;
  }
  if (!ledger_ok_) {
    if (phLoopEnabled()) ph_block_ = kLoopLedger;
    if (ecLoopEnabled()) ec_block_ = kLoopLedger;
    setDecision("dose_ledger_unavailable");
    return;
  }
  if (cfg_.install.circulation_required && !env.circulation_commanded) {
    // The dosing side enforces the interlock; the operator's circulation
    // selection is never overridden to satisfy it.
    if (phLoopEnabled()) ph_block_ = kLoopCirculation;
    if (ecLoopEnabled()) ec_block_ = kLoopCirculation;
    setDecision("circulation_not_commanded");
    return;
  }

  // ---------------------------------------------------------------- EC ----
  if (ecLoopEnabled()) {
    if (!channelUsable(ec_, now)) {
      ec_block_ = kLoopSensor;
    } else if (phase_unknown_ || ec_band_target_ == kUnsetI32) {
      ec_block_ = kLoopPhaseUnknown;
    } else if (ecTargetOutsideSensorRange(cfg_.sensor, ec_band_target_)) {
      // A higher number on a slider does not extend the instrument's range.
      ec_block_ = kLoopSensorRange;
    } else if (solutionBlock(env) != kLoopOk) {
      ec_block_ = solutionBlock(env);
    } else if (!isSetU32(cfg_.install.ec_dose_ul_per_l)) {
      ec_block_ = kLoopSetup;
    } else if (ec_wait_ms > 0) {
      // The wait belongs to the bottle that dosed last and blocks both.
      ec_block_ = kLoopCooldown;
    } else {
      const StabilityResult ecs = evalStability(ec_, false, now);
      if (!ecs.stable) {
        ec_block_ = kLoopUnstable;
      } else if (ec_.filtered > ec_band_.band_high) {
        // A lower target in a later phase is NOT something nutrients can
        // achieve: additions stop while EC is above the band.
        ec_block_ = kLoopAboveTarget;
      } else if (ec_.below_band.persisted(now, ec_persist_ms)) {
        uint32_t ra = 0, rb = 0;
        if (!recipeRatio(activeRecipe(), phase_index_, &ra, &rb)) {
          ec_block_ = kLoopSetup;
          handleDoseCheck(kDoseLimitsUnset, env, false);
        } else {
          // The shared amount per litre is scaled by the reservoir EXACTLY
          // once; the ratio then divides that one total.
          const uint32_t total =
              scaleByVolume(cfg_.install.ec_dose_ul_per_l, solutionMl(env));
          if (tryStartEcPair(total, ra, rb, ecs.mean, env)) {
            setDecision("ec_increment_requested");
            return;
          }
        }
      } else if (ec_.below_band.active()) {
        ec_block_ = kLoopUnstable;
        setDecision("ec_deviation_not_persistent");
      } else {
        ec_block_ = kLoopInBand;
      }
    }
  }

  // ---------------------------------------------------------------- pH ----
  if (!phLoopEnabled()) {
    if (ec_block_ != kLoopOk && ec_block_ != kLoopInBand) {
      char d[48];
      snprintf(d, sizeof(d), "ec_blocked:%s", loopBlockName(ec_block_));
      setDecision(d);
    } else if (ec_block_ == kLoopInBand) {
      setDecision("within_working_band");
    }
    return;
  }
  if (!channelUsable(ph_, now)) {
    ph_block_ = kLoopSensor;
    setDecision("ph_measurement_unavailable");
    return;
  }
  const StabilityResult phs = evalStability(ph_, true, now);
  if (!phs.stable) {
    ph_block_ = kLoopUnstable;
    setDecision("waiting_for_stability");
    return;
  }
  if (ph_wait_ms > 0) {
    ph_block_ = kLoopCooldown;
    setDecision("ph_post_dose_wait");
    return;
  }
  const bool low = ph_.below_band.persisted(now, ph_persist_ms);
  const bool high = ph_.above_band.persisted(now, ph_persist_ms);
  if (!low && !high) {
    const bool deviating = ph_.below_band.active() || ph_.above_band.active();
    ph_block_ = deviating ? (uint8_t)kLoopUnstable : (uint8_t)kLoopInBand;
    // Inside the band there is nothing to correct: no midpoint is pursued.
    setDecision(deviating ? "ph_deviation_not_persistent" : "within_working_band");
    return;
  }
  const uint8_t dir = low ? 1 : 2;  // 1 = up, 2 = down
  if (!cfg_.install.allow_reversal && b.last_ph_direction != 0 && b.last_ph_direction != dir &&
      reversalWindowActive(env)) {
    ph_block_ = kLoopHold;
    enterFaultHold(kHoldReversalReview, env, dir == 1 ? "ph_up_requested_after_down" : "ph_down_requested_after_up");
    return;
  }
  const TimeRef tr = {env.boot_seq, now};
  if (!isSetU32(cfg_.install.ph_max_pulses_24h) ||
      ledgerPhPulses24h(&ledger_, tr) >= cfg_.install.ph_max_pulses_24h) {
    ph_block_ = kLoopBudget;
    handleDoseCheck(kDosePhPulseLimit, env, false);
    return;
  }
  const int pump = pumpIndexForRole(cfg_.install, dir == 1 ? kRolePhUp : kRolePhDown);
  const uint32_t per_l = dir == 1 ? cfg_.install.ph_up_ul_per_l : cfg_.install.ph_down_ul_per_l;
  if (pump < 0) {
    ph_block_ = kLoopSetup;
    handleDoseCheck(kDoseRoleUnassigned, env, false);
    return;
  }
  if (!isSetU32(per_l)) {
    ph_block_ = kLoopSetup;
    handleDoseCheck(kDoseLimitsUnset, env, false);
    return;
  }
  if (solutionBlock(env) != kLoopOk) {
    // A preferred amount per litre needs a solution volume to scale by: the
    // manual figure, or the calibrated sensor's fresh reading -- never a
    // stale one, and never the water reserve.
    ph_block_ = solutionBlock(env);
    return;
  }
  // Only the bottle the direction of the error calls for: pH+ and pH- are
  // never dispensed together. The volume is read ONCE for this decision.
  uint32_t pulse = scaleByVolume(per_l, solutionMl(env));
  const PumpConfig &php = cfg_.install.pumps[pump];
  DoseWindow win = {1u, 0xFFFFFFFEu};
  if (pumpDoseWindow(php, &win)) {
    // Never enlarged to reach the minimum: a correction the installation
    // cannot deliver reliably is refused by planChecked and explained.
    if (pulse > win.hi_ul) pulse = win.hi_ul;
  }
  // A budget or a bottle may shrink the correction, but never below what the
  // pump can deliver: under that floor the refusal belongs to the budget or
  // the bottle, and planChecked names it.
  const uint32_t allowed = remainingAllowance((uint8_t)pump, env);
  if (pulse > allowed) pulse = allowed > win.lo_ul ? allowed : win.lo_ul;
  uint32_t duration = 0;
  const uint8_t c = planChecked((uint8_t)pump, pulse, &duration, env);
  if (c != kDoseOk) {
    ph_block_ = loopBlockForDoseCheck(c);
    handleDoseCheck(c, env, false);
    return;
  }
  dir_saved_ = true;
  saved_dir_ = b.last_ph_direction;
  saved_dir_boot_ = b.last_ph_boot;
  saved_dir_mono_ = b.last_ph_mono_ms;
  b.last_ph_direction = dir;
  b.last_ph_boot = env.boot_seq;
  b.last_ph_mono_ms = now;
  response_kind_ = dir;
  response_pre_value_ = phs.mean;
  const uint32_t op = ledger_.next_op_id++;
  if (!beginDose((uint8_t)pump, pulse, duration, kKindPhCorrection, 0xFF, op, 1, "", env)) {
    if (dir_saved_) {
      b.last_ph_direction = saved_dir_;
      b.last_ph_boot = saved_dir_boot_;
      b.last_ph_mono_ms = saved_dir_mono_;
    }
    dir_saved_ = false;
    response_kind_ = 0;
    return;
  }
  dir_saved_ = false;
  setDecision(dir == 1 ? "ph_up_pulse_requested" : "ph_down_pulse_requested");
}

// ===========================================================================
//  Dose lifecycle
// ===========================================================================
bool Engine::beginDose(uint8_t pump, uint32_t ul, uint32_t duration_ms, uint8_t kind, uint8_t stage,
                       uint32_t op_id, uint8_t into_reservoir, const char *request_id,
                       const EngineEnv &env) {
  if (!ledger_ok_ || ports_ == NULL || active_action_id_ != 0 || pump >= kPumpCount) return false;
  const TimeRef tr = {env.boot_seq, env.now_ms};
  const PumpConfig &p = cfg_.install.pumps[pump];
  ActionEntry *e = ledgerRecordIntent(&ledger_, tr, env.utc_ms, pump, p.role, kind, into_reservoir, stage,
                                      ul, duration_ms, op_id, cfg_.config_revision);
  if (e == NULL) {
    last_dose_check_ = kDoseLedgerFull;
    return false;
  }
  const uint32_t id = e->action_id;
  const uint32_t reserved = e->reserved_ul;
  if (!persist()) {
    // The intent is not durable: the pump is never commanded ON.
    ledgerRecordOutcome(&ledger_, tr, id, kOutRefused, 0, kUnsetU32);
    startup_pointer_saved_ = false;
    enterFaultHold(kHoldLedgerFailure, env, "intent_write_failed");
    return false;
  }
  active_action_id_ = id;
  active_pump_ = pump;
  active_kind_ = kind;
  active_requested_ul_ = ul;
  active_started_ = false;
  active_sent_ms_ = env.now_ms;
  pending_stop_reason_ = kStopNone;
  action_state_ = kActDosing;
  dose_check_reported_ = false;
  last_dose_check_ = kDoseOk;

  EngineEvent ev = baseEvent(kEvActionIntent, env);
  ev.action_id = id;
  ev.op_id = op_id;
  ev.pump = pump;
  ev.role = p.role;
  ev.kind = kind;
  ev.stage = stage;
  ev.outcome = kOutIntent;
  ev.requested_ul = ul;
  ev.commanded_ms = duration_ms;
  ev.reserved_ul = reserved;
  ev.u1 = into_reservoir;
  ev.u2 = p.rate_ul_per_s;
  copyString(ev.request_id, sizeof(ev.request_id), request_id != NULL ? request_id : "");
  copyString(ev.code, sizeof(ev.code), actionKindName(kind));
  emit(ev);

  DoseCommand cmd;
  cmd.action_id = id;
  cmd.pump = pump;
  cmd.duration_ms = duration_ms;
  cmd.kind = kind;
  cmd.require_circulation = actionKindAutomatic(kind) && cfg_.install.circulation_required != 0;
  if (!ports_->startDose(cmd)) {
    onDoseRefused(id, "actuator_queue_unavailable", env);
    return false;
  }
  return true;
}

void Engine::onDoseStarted(uint32_t action_id, const EngineEnv &env) {
  if (action_id == 0 || action_id != active_action_id_ || active_started_) return;
  active_started_ = true;
  EngineEvent e = baseEvent(kEvActionStarted, env);
  e.action_id = action_id;
  e.pump = active_pump_;
  e.kind = active_kind_;
  e.requested_ul = active_requested_ul_;
  copyString(e.code, sizeof(e.code), "output_commanded_on");
  emit(e);
}

void Engine::onDoseRefused(uint32_t action_id, const char *reason, const EngineEnv &env) {
  if (action_id == 0 || action_id != active_action_id_) return;
  const TimeRef tr = {env.boot_seq, env.now_ms};
  const uint8_t kind = active_kind_;
  const uint8_t pump = active_pump_;
  BatchState &b = ledger_.batch;
  ledgerRecordOutcome(&ledger_, tr, action_id, kOutRefused, 0, kUnsetU32);
  if ((kind == kKindStartupA || kind == kKindStartupB) && startup_pointer_saved_) {
    b.startup_next_stage = saved_stage_;
    b.startup_next_second = saved_second_;
  }
  startup_pointer_saved_ = false;
  if (kind == kKindPhCorrection && dir_saved_) {
    b.last_ph_direction = saved_dir_;
    b.last_ph_boot = saved_dir_boot_;
    b.last_ph_mono_ms = saved_dir_mono_;
    dir_saved_ = false;
  }
  clearActive();
  action_state_ = kActReady;
  pair_pending_ = 0;
  response_kind_ = 0;
  EngineEvent e = baseEvent(kEvActionRefused, env);
  e.action_id = action_id;
  e.pump = pump;
  e.kind = kind;
  e.outcome = kOutRefused;
  copyString(e.code, sizeof(e.code), reason != NULL ? reason : "actuator_refused");
  emit(e);
  if (!persist()) {
    enterFaultHold(kHoldLedgerFailure, env, "outcome_write_failed");
    return;
  }
  if (b.active && isAutomaticPhase(b.phase) && actionKindAutomatic(kind)) {
    enterFaultHold(kHoldDoseRefused, env, reason != NULL ? reason : "actuator_refused");
  }
}

void Engine::onDoseEnded(uint32_t action_id, uint32_t elapsed_ms, uint8_t end_outcome,
                         const EngineEnv &env) {
  const TimeRef tr = {env.boot_seq, env.now_ms};
  if (action_id == 0 || action_id != active_action_id_) {
    // A late report for an action no longer tracked: record it conservatively.
    ActionEntry *stray = ledgerFind(&ledger_, action_id);
    if (stray != NULL && stray->outcome == kOutIntent) {
      ledgerRecordOutcome(&ledger_, tr, action_id, kOutInterrupted, elapsed_ms,
                          cfg_.install.pumps[stray->pump].rate_ul_per_s, env.utc_ms);
      persist();
    }
    return;
  }
  const uint8_t pump = active_pump_;
  const uint8_t kind = active_kind_;
  const uint8_t stop_reason = pending_stop_reason_;
  const bool active_started_or_ran = active_started_;
  const bool interrupted = end_outcome != kEndCompleted || stop_reason != kStopNone || !active_started_;
  ledgerRecordOutcome(&ledger_, tr, action_id, interrupted ? kOutInterrupted : kOutCompleted, elapsed_ms,
                      cfg_.install.pumps[pump].rate_ul_per_s, env.utc_ms);
  BatchState &b = ledger_.batch;
  const ActionEntry *e = ledgerFindConst(ledger_, action_id);
  const bool pair_first_half = pair_pending_ != 0;
  const bool into = e != NULL && e->into_reservoir;
  if (b.active && into && e->batch_seq == b.batch_seq) {
    if (kind == kKindPhCorrection) ++b.ph_pulses;
    if (!interrupted && !pair_first_half && (kind == kKindEcIncrementA || kind == kKindEcIncrementB)) ++b.ec_increments;
  }
  last_output_off_ms_ = env.now_ms;
  settle_start_ms_ = env.now_ms;
  // A pump that actually ran INTO THE RESERVOIR starts its bottle's wait,
  // whether the dose was automatic, operator-requested or stopped early. A
  // calibration or priming run into a measuring vessel puts nothing in the
  // solution and starts none; a command refused before the output moved does
  // not either (that path is onDoseRefused).
  if (active_started_or_ran && into) armLoopWait(pump, env);
  startup_pointer_saved_ = false;
  dir_saved_ = false;
  if (interrupted && stop_reason == kStopOta) ota_interrupted_action_ = true;

  EngineEvent ev = baseEvent(kEvActionEnded, env);
  ev.action_id = action_id;
  ev.pump = pump;
  ev.kind = kind;
  if (e != NULL) {
    ev.op_id = e->op_id;
    ev.role = e->role;
    ev.outcome = e->outcome;
    ev.stage = e->stage;
    ev.requested_ul = e->requested_ul;
    ev.commanded_ms = e->commanded_ms;
    ev.estimated_ul = e->estimated_ul;
    ev.reserved_ul = e->reserved_ul;
    ev.u1 = e->into_reservoir;
  }
  ev.elapsed_ms = elapsed_ms;
  ev.u2 = cfg_.install.pumps[pump].rate_ul_per_s;
  copyString(ev.code, sizeof(ev.code),
             interrupted ? (stop_reason != kStopNone ? stopReasonName(stop_reason) : "ended_early")
                         : "software_timer_completed");
  clearActive();
  emit(ev);

  if (!persist()) {
    action_state_ = kActReady;
    pair_pending_ = 0;
    enterFaultHold(kHoldLedgerFailure, env, "outcome_write_failed");
    return;
  }
  if (interrupted) {
    pair_pending_ = 0;
    response_kind_ = 0;
    action_state_ = kActReady;
    if (end_session_after_stop_) {
      // Arrêter, or a sensor fault, issued while this pump was running. The
      // interrupted action is already recorded as such above; its unfinished
      // B half goes with the session and never reappears in the next one.
      end_session_after_stop_ = false;
      if (b.active) endBatch(env, end_session_code_);
      return;
    }
    if (b.active && into && stop_reason != kStopManualMode &&
        (isAutomaticPhase(b.phase) || b.phase == kPhasePaused)) {
      // Never resumed automatically: explicit review and rearming required.
      // (Manual mode already paused the batch and requires its own review.)
      enterFaultHold(holdForStop(stop_reason), env, ev.code);
    }
    return;
  }
  if (!b.active || !isAutomaticPhase(b.phase) || !actionKindAutomatic(kind)) {
    action_state_ = kActReady;
    return;
  }
  if (pair_first_half) {
    // Between the two halves of one A:B event the ONLY delay is A's own
    // post-dose wait, already armed above. The plan decided when the event
    // started is kept whatever the reading does meanwhile.
    action_state_ = kActReady;
    return;
  }
  startMix(kActFinalMix, cfg_.timing.final_mix_s, env);
}

// ===========================================================================
//  Volume
// ===========================================================================
void Engine::updateAlarms(const EngineEnv &env) {
  const uint64_t now = env.now_ms;
  const uint32_t warn_ms = cfg_.timing.warning_persistence_s * 1000u;
  const CropProfile &p = cfg_.profile;
  // Each channel is judged against its own loop's bounds: pH against its band,
  // EC against the band the active phase target implies. A channel whose loop
  // is disabled is still measured, but never alarmed as a regulation failure.
  uint32_t value = 0;
  if (ph_.usable && phLoopEnabled()) {
    if (ph_.below_warn.persisted(now, warn_ms)) value |= kAlmPhWarnLow;
    if (ph_.above_warn.persisted(now, warn_ms)) value |= kAlmPhWarnHigh;
    if (ph_.filtered < p.ph.hard_low) value |= kAlmPhHardLow;
    if (ph_.filtered > p.ph.hard_high) value |= kAlmPhHardHigh;
  }
  if (ec_.usable && ecLoopEnabled() && ec_band_target_ != kUnsetI32) {
    if (ec_.below_warn.persisted(now, warn_ms)) value |= kAlmEcWarnLow;
    if (ec_.filtered < ec_band_.hard_low) value |= kAlmEcHardLow;
    if (ec_.above_warn.persisted(now, warn_ms)) value |= kAlmEcWarnHigh;
    if (ec_.filtered > ec_band_.hard_high) value |= kAlmEcHardHigh;
  }
  // Value alarms clear only after the condition has stayed absent for the
  // warning persistence, so noise near a threshold does not chatter.
  uint32_t held_value = value;
  for (int i = 0; i < 8; ++i) {
    const uint32_t bit = 1u << i;
    if (value & bit) {
      value_alarm_clear_since_[i] = 0;
    } else if (alarms_ & bit) {
      if (value_alarm_clear_since_[i] == 0) value_alarm_clear_since_[i] = now == 0 ? 1 : now;
      if (elapsedSince(now, value_alarm_clear_since_[i]) < warn_ms) held_value |= bit;
    }
  }
  uint32_t a = held_value | latched_alarms_;
  const BatchState &b = ledger_.batch;
  if (ph_.fault_active) a |= kAlmPhSensor;
  if (ec_.fault_active) a |= kAlmEcSensor;
  if (!ledger_ok_) a |= kAlmLedger;
  if (b.active && isAutomaticPhase(b.phase) && cfg_.install.circulation_required &&
      !env.circulation_commanded) {
    a |= kAlmCirculation;
  }
  if (ledgerUncertainCount(ledger_) > 0) a |= kAlmUncertainAction;
  for (int i = 0; i < kBottleCount; ++i) {
    const BottleSlot &bs = ledger_.inventory.slots[i];
    if (bs.pump >= kPumpCount) continue;
    if (bs.uncertainty != 0) a |= kAlmInventoryUncertain;
    if (bottleQuantityKnown(bs) && bs.low_ul != kUnsetU32 && bs.remaining_ul <= bs.low_ul) {
      a |= kAlmBottleLow;
    }
  }

  const uint32_t raised = a & ~alarms_;
  const uint32_t cleared = alarms_ & ~a;
  for (int i = 0; i < 32; ++i) {
    const uint32_t bit = 1u << i;
    if (raised & bit) {
      EngineEvent e = baseEvent(kEvAlarmRaised, env);
      e.bits = bit;
      copyString(e.code, sizeof(e.code), alarmName(bit));
      if (bit & (kAlmPhWarnLow | kAlmPhWarnHigh | kAlmPhHardLow | kAlmPhHardHigh)) {
        e.channel = 0;
        e.v1 = ph_.filtered;
      } else if (bit & (kAlmEcWarnLow | kAlmEcWarnHigh | kAlmEcHardLow | kAlmEcHardHigh)) {
        e.channel = 1;
        e.v1 = ec_.filtered;
      }
      emit(e);
    } else if (cleared & bit) {
      EngineEvent e = baseEvent(kEvAlarmCleared, env);
      e.bits = bit;
      copyString(e.code, sizeof(e.code), alarmName(bit));
      emit(e);
    }
  }
  alarms_unacked_ |= raised;
  alarms_ = a;
}

void Engine::computeInhibitions(const EngineEnv &env) {
  const uint64_t now = env.now_ms;
  const BatchState &b = ledger_.batch;
  uint32_t inh = 0;
  if (!b.active) inh |= kInhNoBatch;
  if (commissioning_missing_ != 0) inh |= kInhNotCommissioned;
  if (!phLoopEnabled() && !ecLoopEnabled()) inh |= kInhModeMonitor;
  if (b.active) {
    if (b.phase == kPhasePaused) inh |= kInhPaused;
    if (b.phase == kPhaseFaultHold) inh |= kInhFaultHold;
    if (b.phase == kPhaseRecoveryHold) inh |= kInhRecoveryHold;
    if (b.phase == kPhaseOta) inh |= kInhOta;
  }
  if (!ledger_ok_) inh |= kInhLedgerUnavailable;
  if (phLoopEnabled() && !channelUsable(ph_, now)) inh |= kInhPhUnavailable;
  if (ecLoopEnabled() && !channelUsable(ec_, now)) inh |= kInhEcUnavailable;
  if (b.active && cfg_.install.circulation_required && !env.circulation_commanded) inh |= kInhCirculationOff;
  if (ecLoopEnabled() && phase_unknown_) inh |= kInhPhaseUnknown;
  if (ecLoopEnabled() && solutionBlock(env) != kLoopOk) inh |= kInhReservoirUnknown;
  if (active_action_id_ != 0) inh |= kInhActionInFlight;
  if (action_state_ == kActInterStageMix || action_state_ == kActFinalMix) inh |= kInhMixing;
  if (action_state_ == kActWaitStable) inh |= kInhUnstable;
  if (action_state_ == kActCooldown) inh |= kInhCooldown;
  if (b.active && b.phase == kPhaseMaintenance && action_state_ == kActReady && next_decision_ms_ > now) {
    inh |= kInhDecisionWait;
  }
  switch (last_dose_check_) {
  case kDoseHourBudget:
  case kDoseDayBudget:
  case kDoseBatchBudget:
  case kDosePhPulseLimit:
  case kDoseLedgerFull:
    inh |= kInhBudget;
    break;
  case kDoseBelowMinPulse:
    inh |= kInhBelowMinPulse;
    break;
  case kDoseRateUnset:
  case kDosePulseRangeUnset:
  case kDoseLimitsUnset:
  case kDoseRoleUnassigned:
  case kDoseAboveMaxPulse:
  case kDoseAboveActionLimit:
    inh |= kInhConfigIncomplete;
    break;
  case kDoseBottleEmpty:
    inh |= kInhBottleEmpty;
    break;
  case kDoseInventoryUnknown:
    inh |= kInhInventoryUnknown;
    break;
  default:
    break;
  }
  if (alarms_ & (kAlmPhHardLow | kAlmPhHardHigh | kAlmEcHardLow | kAlmEcHardHigh)) inh |= kInhHardLockout;
  const uint32_t persist_ms = cfg_.timing.persistence_s * 1000u;
  const bool ph_dev = phLoopEnabled() && (ph_.below_band.active() || ph_.above_band.active());
  const bool ec_dev = ecLoopEnabled() && ec_.below_band.active();
  if (!ph_dev && !ec_dev && (ph_.usable || ec_.usable)) inh |= kInhInBand;
  if ((ph_dev && !ph_.below_band.persisted(now, persist_ms) && !ph_.above_band.persisted(now, persist_ms)) ||
      (ec_dev && !ec_.below_band.persisted(now, persist_ms))) {
    inh |= kInhPersistence;
  }
  if (phLoopEnabled() && channelUsable(ph_, now) && !evalStability(ph_, true, now).covered) {
    inh |= kInhWarmup;
  }
  inhibitions_ = inh;
}

// Circulation belongs to the operator now: nothing in the dosing process
// switches GPIO25. When circulation is required for dosing, the requirement is
// enforced on the dosing side with an explicit reason instead.
bool Engine::leaseCirculation() const { return false; }

// ===========================================================================
//  Configuration
// ===========================================================================
// A setting change is refused only while it could corrupt work already in
// flight. Enabling or disabling a loop, editing the recipe or correcting the
// reservoir volume never requires stopping the session first.
bool Engine::canApplyConfig(uint8_t object, const ConfigBundle &next, uint8_t startup_policy,
                            char *reason, size_t cap) const {
  (void)startup_policy;
  // Which loops a session regulates is chosen before it starts. Changing it
  // halfway through is not an edit to a session, it is a different session.
  // Enforced here so another client, or a stale page, cannot go around the
  // reading cards on the overview.
  if (object == kObjControl && ledger_.batch.active &&
      (next.control.ec_enabled != cfg_.control.ec_enabled ||
       next.control.ph_enabled != cfg_.control.ph_enabled)) {
    copyString(reason, cap, "session_running");
    return false;
  }
  if (object == kObjSensor) {
    // The interpretation of the measurement does not change under a running
    // session, nor while calibration or a configuration change holds the
    // instrument.
    if (ledger_.batch.active && isAutomaticPhase(ledger_.batch.phase)) {
      copyString(reason, cap, "session_running");
      return false;
    }
    if (sensor_maint_ != kMaintNone) {
      copyString(reason, cap, "sensor_maintenance");
      return false;
    }
  }
  if (!configObjectAffectsControl(object)) return true;
  if (active_action_id_ != 0 || pair_pending_ != 0) {
    // Never resize or reroute a pulse that is already executing.
    copyString(reason, cap, "action_in_progress");
    return false;
  }
  // A sensor calibration cannot be changed while dosing runs. The probe may be
  // in a reference solution instead of the reservoir, and a correction decided
  // from that reading would be decided from the wrong liquid. Enforced here,
  // so a second page or another client cannot go around a disabled button.
  if (object == kObjCalibration && calibrationLocked()) {
    copyString(reason, cap, "dosing_running");
    return false;
  }
  return true;
}

void Engine::applyConfig(const ConfigBundle &cfg, uint8_t object, uint8_t startup_policy,
                         const EngineEnv &env) {
  (void)startup_policy;
  const uint8_t was_ec = cfg_.control.ec_enabled;
  const uint8_t was_ph = cfg_.control.ph_enabled;
  cfg_ = cfg;
  commissioning_missing_ = commissioningMissing(cfg_, cfg_.control.mode);
  if (configObjectAffectsControl(object)) {
    // Changes take effect at this boundary; affected windows start again and
    // pending volume-dependent work is recomputed rather than executed with an
    // obsolete reservoir volume, target or ratio.
    resetDecisionWindows();
    response_kind_ = 0;
    pair_pending_ = 0;
    dose_check_reported_ = false;
    last_dose_check_ = kDoseOk;
    next_decision_ms_ = 0;
  }
  BatchState &b = ledger_.batch;
  if (object == kObjControl) {
    // The session keeps the derived mode so records stay coherent, and the
    // reservoir volume actually used stays visible in the ledger.
    if (b.active) {
      b.mode = cfg_.control.mode;
      if (isSetU32(cfg_.control.reservoir_ml)) b.volume_ml = cfg_.control.reservoir_ml;
    }
    if (was_ec != cfg_.control.ec_enabled || was_ph != cfg_.control.ph_enabled) {
      // Disabling a loop cancels ITS pending work without touching the other
      // loop or the session.
      if (was_ec && !cfg_.control.ec_enabled) {
        ec_.below_band.reset();
        ec_.above_band.reset();
        if (active_action_id_ == 0) pair_pending_ = 0;
      }
      if (was_ph && !cfg_.control.ph_enabled) {
        ph_.below_band.reset();
        ph_.above_band.reset();
      }
      ++control_revision_;
      EngineEvent e = baseEvent(kEvLoopEnabled, env);
      e.u1 = (uint32_t)((was_ec ? 1u : 0u) | (was_ph ? 2u : 0u));
      e.u2 = (uint32_t)((cfg_.control.ec_enabled ? 1u : 0u) | (cfg_.control.ph_enabled ? 2u : 0u));
      copyString(e.code, sizeof(e.code), "loop_activation_changed");
      emit(e);
      persist();
    }
  }
  refreshPhase(env);
}

// ===========================================================================
//  OTA
// ===========================================================================
void Engine::enterOta(const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  ota_active_ = true;
  ota_interrupted_action_ = false;
  if (active_action_id_ != 0) requestStop(kStopOta);
  if (b.active && b.phase != kPhaseOta) {
    b.reset_phase = b.phase;
    b.reset_hold_reason = b.hold_reason;
    if (isAutomaticPhase(b.phase)) b.prior_phase = b.phase;
    pair_pending_ = 0;
    response_kind_ = 0;
    if (active_action_id_ == 0) action_state_ = kActReady;
    setPhase(kPhaseOta, env, kEvNone, NULL);
    persist();
  }
}

void Engine::exitOta(bool success, const EngineEnv &env) {
  ota_active_ = false;
  if (success) return;  // the node reboots into ordinary recovery
  BatchState &b = ledger_.batch;
  if (!b.active || b.phase != kPhaseOta) return;
  if (ota_interrupted_action_) {
    b.hold_reason = kHoldOtaInterrupted;
    setPhase(kPhaseFaultHold, env, kEvHoldEntered, "dose_interrupted_by_ota");
  } else if (b.reset_phase == kPhaseFaultHold || b.reset_phase == kPhaseRecoveryHold) {
    b.hold_reason = b.reset_hold_reason;
    setPhase(b.reset_phase, env, kEvNone, NULL);
  } else if (b.reset_phase == kPhasePaused) {
    setPhase(kPhasePaused, env, kEvNone, NULL);
  } else {
    resumeInto(isAutomaticPhase(b.prior_phase) ? b.prior_phase : kPhaseMaintenance, env);
  }
  ota_interrupted_action_ = false;
  persist();
}

// ===========================================================================
//  Operator commands
// ===========================================================================
OperatorResult Engine::handle(const OperatorCommand &cmd, const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  switch (cmd.type) {
  case kOpCreateBatch:
  case kOpEndBatch:
  case kOpPause:
  case kOpResume:
    // The session lifecycle is two buttons. Creating, ending, pausing and
    // resuming separately are gone, and no surface may reach them: a client
    // built against the old model is told so rather than half-working.
    return rejectResult("retired_command", "use Départ to start a session and Arrêter to end it");

  case kOpSetSessionAge:
    return opSetSessionAge(cmd, env);

  case kOpStart:
    return opStart(cmd, env);

  case kOpSetLoops:
    return opSetLoops(cmd, env);

  case kOpAckSensorFault:
    return opAckSensorFault(cmd, env);

  case kOpSensorMaintenance:
    return opSensorMaintenance(cmd, env);

  case kOpStop: {
    // Finite and idempotent; never blocked by revisions, storage or network.
    // TOUT ARRÊTER (all_outputs) and ARRÊT DOSAGE share this path; the output
    // arbiter has already switched the outputs OFF.
    const uint8_t reason = cmd.all_outputs ? (uint8_t)kStopAllOff : (uint8_t)kStopOperator;
    if (ports_ != NULL) ports_->stopDosing(reason);
    EngineEvent e = baseEvent(kEvOperatorStop, env);
    e.u1 = cmd.all_outputs ? 1u : 0u;
    copyString(e.request_id, sizeof(e.request_id), cmd.request_id);
    if (active_action_id_ != 0) {
      // The pump owns its deadline. The session ends when that pump has
      // actually stopped and its outcome has been written, not before.
      if (pending_stop_reason_ == kStopNone) pending_stop_reason_ = reason;
      if (b.active) {
        end_session_after_stop_ = true;
        copyString(end_session_code_, sizeof(end_session_code_), "operator_stop");
      }
      e.action_id = active_action_id_;
      copyString(e.code, sizeof(e.code), "running_action_stopping");
      emit(e);
      return okResult("stopping_running_action");
    }
    if (b.active) {
      // Arrêter ends the session. The next Départ prepares phase 1; nothing
      // of this session's timing is carried into it. What IS carried is the
      // accounting: the ledger, the hourly and daily budgets and the waits
      // owed after a pump really ran all live outside the session.
      pair_pending_ = 0;
      response_kind_ = 0;
      action_state_ = kActReady;
      copyString(e.code, sizeof(e.code), "session_ended_by_operator");
      emit(e);
      endBatch(env, "operator_stop");
      return okResult("session_ended");
    }
    copyString(e.code, sizeof(e.code), "no_action_running");
    emit(e);
    return okResult("no_action_running");
  }

  case kOpTopUp:
  case kOpConfirmVolume:
    // The reservoir is one absolute value in the settings now; there is no
    // separate top-up or confirmation workflow left to run.
    return rejectResult("use_reservoir_setting", "set the reservoir volume in the settings");

  case kOpManualDose:
    return opManualDose(cmd, env);

  case kOpAckAlarms: {
    EngineEvent e = baseEvent(kEvAlarmAcknowledged, env);
    e.bits = alarms_unacked_;
    copyString(e.request_id, sizeof(e.request_id), cmd.request_id);
    copyString(e.code, sizeof(e.code), "operator_acknowledged");
    emit(e);
    // Acknowledging never clears a condition, a hold or a dose budget.
    alarms_unacked_ = 0;
    return okResult("acknowledged");
  }

  case kOpReconcile: {
    const ActionEntry *e = ledgerFindConst(ledger_, cmd.action_id);
    if (e == NULL) return rejectResult("unknown_action", "the action is no longer in the ledger");
    if (e->outcome != kOutInterrupted && e->outcome != kOutUncertainReboot) {
      return rejectResult("action_not_uncertain", "only uncertain actions can be reconciled");
    }
    if (cmd.estimated_ul == kUnsetU32 || cmd.estimated_ul > e->requested_ul) {
      return rejectResult("invalid_estimate", "estimate must be between 0 and the requested volume");
    }
    const uint32_t requested = e->requested_ul;
    const uint8_t pump = e->pump;
    const TimeRef tr = {env.boot_seq, env.now_ms};
    if (!ledgerReconcile(&ledger_, tr, cmd.action_id, cmd.estimated_ul)) {
      return rejectResult("reconcile_failed", "the action could not be reconciled");
    }
    if (!persist()) {
      enterFaultHold(kHoldLedgerFailure, env, "reconcile_write_failed");
      return rejectResult("dose_ledger_write_failed", "the reconciliation could not be recorded");
    }
    EngineEvent ev = baseEvent(kEvActionReconciled, env);
    ev.action_id = cmd.action_id;
    ev.pump = pump;
    ev.outcome = kOutReconciled;
    ev.requested_ul = requested;
    ev.estimated_ul = cmd.estimated_ul;
    copyString(ev.request_id, sizeof(ev.request_id), cmd.request_id);
    copyString(ev.code, sizeof(ev.code), "operator_estimate");
    emit(ev);
    return okResult("reconciled");
  }

  case kOpRecoveryDecision:
    return opRecovery(cmd, env);

  case kOpArm:
  case kOpDisarm:
    // Retired: an operator dose is a finite volume request that needs no
    // arming step. Accepted so an old client is not left hanging.
    return okResult("arming_not_required");

  default:
    return rejectResult("unknown_command", "unsupported operation");
  }
}

void Engine::endBatch(const EngineEnv &env, const char *code) {
  BatchState &b = ledger_.batch;
  EngineEvent e = baseEvent(kEvBatchEnded, env);
  e.u1 = b.volume_ml;
  e.u2 = b.ph_pulses;
  e.v1 = (int32_t)b.ec_increments;
  e.v2 = (int32_t)b.feeds;
  e.requested_ul = b.pump_est_ul[0];
  e.estimated_ul = b.pump_est_ul[1];
  e.reserved_ul = b.pump_uncertain_ul[0] + b.pump_uncertain_ul[1] + b.pump_uncertain_ul[2] + b.pump_uncertain_ul[3];
  copyString(e.code, sizeof(e.code), code);
  batchClear(&b);
  action_state_ = kActReady;
  pair_pending_ = 0;
  response_kind_ = 0;
  resetDecisionWindows();
  ++control_revision_;
  e.phase = idlePhase();
  emit(e);
  persist();
}

// Creating a grow session is a deliberate, separate action. Start never
// creates one silently, and this never replaces a running session.
OperatorResult Engine::opCreateBatch(const OperatorCommand &cmd, const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  if (b.active) {
    if (cmd.request_id[0] != '\0' && strcmp(cmd.request_id, b.create_request_id) == 0) {
      OperatorResult r = okResult("session_already_created_by_this_request");
      copyString(r.batch_id, sizeof(r.batch_id), b.batch_id);
      return r;
    }
    return rejectResult("session_already_active", "end the current grow session first");
  }
  if (!ledger_ok_) return rejectResult("dose_ledger_unavailable", "control storage must be initialized and healthy");
  if (active_action_id_ != 0) return rejectResult("action_in_progress", "wait for the running action to end");
  // A session may be created with no calendar clock at all: it is then
  // anchored on this boot's monotonic clock and ages correctly for as long as
  // the node keeps running. Setting the clock later dates the same session
  // from the elapsed time it has already accumulated.
  const BatchState previous = b;
  const uint32_t prev_seq = ledger_.next_batch_seq;
  batchClear(&b);
  b.active = 1;
  b.batch_seq = ledger_.next_batch_seq++;
  snprintf(b.batch_id, sizeof(b.batch_id), "b%u-%lu", (unsigned)env.boot_seq, (unsigned long)b.batch_seq);
  b.mode = cfg_.control.mode;
  // Départ starts it. There is no stopped-but-existing session any more: a
  // session exists exactly while it runs, and Arrêter ends it.
  b.phase = kPhaseMaintenance;
  b.prior_phase = kPhaseMaintenance;
  b.startup_done = 1;  // the retired startup recipe no longer exists
  b.phase_index = 0;
  {
    const uint32_t v = solutionMl(env);
    b.volume_ml = isSetU32(v) ? v : 0;
    b.volume_basis = env.solution_from_sensor ? (uint8_t)kVolSensor : (uint8_t)kVolOperatorEntered;
  }
  b.created_boot = env.boot_seq;
  b.created_utc_ms = env.utc_ms;
  b.created_mono_ms = env.now_ms;
  b.age_basis = env.utc_ms != kNullI64 ? (uint8_t)kAgeCalendar : (uint8_t)kAgeMonotonic;
  b.created_config_revision = cfg_.config_revision;
  // The session takes a COPY of the selected recipe. From here on the saved
  // templates can be reselected, edited or deleted without touching it.
  b.recipe = recipeSelected(cfg_.recipes);
  copyString(b.create_request_id, sizeof(b.create_request_id), cmd.request_id);
  if (!persist()) {
    b = previous;
    ledger_.next_batch_seq = prev_seq;
    return rejectResult("dose_ledger_write_failed", "the session could not be recorded durably; nothing was started");
  }
  resetDecisionWindows();
  response_kind_ = 0;
  pair_pending_ = 0;
  dose_check_reported_ = false;
  last_dose_check_ = kDoseOk;
  settle_start_ms_ = env.now_ms;
  next_decision_ms_ = 0;
  action_state_ = kActReady;
  refreshPhase(env);
  ++control_revision_;
  EngineEvent e = baseEvent(kEvBatchCreated, env);
  e.u1 = b.volume_ml;
  e.u2 = b.volume_basis;
  e.v1 = (int32_t)cfg_.config_revision;
  copyString(e.request_id, sizeof(e.request_id), cmd.request_id);
  copyString(e.code, sizeof(e.code), "grow_session_started");
  emit(e);
  OperatorResult r = okResult("session_started");
  copyString(r.batch_id, sizeof(r.batch_id), b.batch_id);
  return r;
}

// The one reason a session cannot start, in the operator's terms, or NULL when
// it can. Départ checks this BEFORE creating anything, so a refusal never
// leaves a session behind that the operator then has to end.
const char *Engine::startRefusal(const EngineEnv &env) const {
  if (!ledger_ok_ || !env.ledger_available) return "dose_ledger_unavailable";
  if (active_action_id_ != 0) return "manual_dose_running";
  if (!phLoopEnabled() && !ecLoopEnabled()) return "no_loop_enabled";
  if (commissioning_missing_ != 0) return "setup_incomplete";
  return sensorRefusal(env.now_ms);
}

// Départ. With no session it creates one at phase 1 and runs it; with a
// session held by a fault it clears the hold and continues that SAME session,
// because a hold is not a reason to throw away three weeks of growing.
OperatorResult Engine::opStart(const OperatorCommand &cmd, const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  if (b.active) {
    // A repeated click, or a retried request, never creates a second session
    // and never restarts this one.
    if (isAutomaticPhase(b.phase)) return okResult("already_running");
    return opResume(env);
  }
  if (cmd.request_id[0] != '\0' && strcmp(cmd.request_id, last_start_request_id_) == 0) {
    // The same request arriving twice after the session it started was ended
    // must not start another one.
    return okResult("already_handled");
  }
  const char *refusal = startRefusal(env);
  if (refusal != NULL) {
    if (strcmp(refusal, "no_loop_enabled") == 0) {
      return rejectResult(refusal, "choose the pH loop, the EC loop, or both on the overview");
    }
    if (strcmp(refusal, "setup_incomplete") == 0) {
      char msg[112];
      uint32_t first = 0;
      for (int i = 0; i < 32; ++i) {
        if (commissioning_missing_ & (1u << i)) {
          first = 1u << i;
          break;
        }
      }
      snprintf(msg, sizeof(msg), "missing configuration: %s", commissionMissingName(first));
      return rejectResult(refusal, msg);
    }
    if (strcmp(refusal, "manual_dose_running") == 0) {
      return rejectResult(refusal, "wait for the dose in progress, or stop it");
    }
    if (strncmp(refusal, "sensor_", 7) == 0) {
      OperatorResult r = rejectResult(refusal, "");
      if (strcmp(refusal, "sensor_not_ready") == 0) {
        snprintf(r.message, sizeof(r.message), "pH: %s, EC: %s", phLoopEnabled() ? sensorGateName(ph_gate_) : "-",
                 ecLoopEnabled() ? sensorGateName(ec_gate_) : "-");
      } else if (strcmp(refusal, "sensor_maintenance") == 0) {
        copyString(r.message, sizeof(r.message), maintenanceKindName(sensor_maint_));
      } else {
        copyString(r.message, sizeof(r.message), sensor_fault_code_);
      }
      return r;
    }
    return rejectResult(refusal, "control storage must be initialized and healthy");
  }
  const OperatorResult r = opCreateBatch(cmd, env);
  if (r.status == kOpStatusOk) copyString(last_start_request_id_, sizeof(last_start_request_id_), cmd.request_id);
  return r;
}

// Which loops the next session will run. This is the reading card on the
// overview, and it is refused while a session runs: changing what a running
// session regulates halfway through is not an edit, it is a different session.
OperatorResult Engine::opSetLoops(const OperatorCommand &cmd, const EngineEnv &env) {
  if (ledger_.batch.active) {
    return rejectResult("session_running", "arrêter la session avant de changer les boucles");
  }
  if (active_action_id_ != 0) return rejectResult("action_in_progress", "wait for the running action to end");
  const uint8_t want_ec = cmd.want_ec != 0 ? 1u : 0u;
  const uint8_t want_ph = cmd.want_ph != 0 ? 1u : 0u;
  if (cfg_.control.ec_enabled == want_ec && cfg_.control.ph_enabled == want_ph) {
    // Two clients pressing the same card converge instead of alternating.
    return okResult("loops_unchanged");
  }
  ControlConfig next = cfg_.control;
  next.ec_enabled = want_ec;
  next.ph_enabled = want_ph;
  controlDeriveMode(&next);
  cfg_.control = next;
  commissioning_missing_ = commissioningMissing(cfg_, cfg_.control.mode);
  ++control_revision_;
  EngineEvent e = baseEvent(kEvConfigChanged, env);
  e.u1 = want_ec;
  e.u2 = want_ph;
  copyString(e.request_id, sizeof(e.request_id), cmd.request_id);
  copyString(e.code, sizeof(e.code), "loops_selected");
  emit(e);
  return okResult("loops_set");
}

// Start. Runs the loops enabled for this session; starting an already running
// session is a no-op rather than a reset or a duplicate.
// A session created without a clock, restarted before it ever acquired one,
// cannot have its age recovered from the current date: the node has no way to
// know how long it was without power. Rather than fabricate an age, it asks,
// and the operator's answer becomes a real calendar anchor.
OperatorResult Engine::opSetSessionAge(const OperatorCommand &cmd, const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  if (!b.active) return rejectResult("no_active_batch", "there is no active grow session");
  if (env.utc_ms == kNullI64) {
    return rejectResult("clock_required", "set the node clock first, then give the session's age");
  }
  if (cmd.age_days == kUnsetU32 || cmd.age_days > 3650u) {
    return rejectResult("invalid_age", "the session's age must be 0 to 3650 days");
  }
  if (active_action_id_ != 0 || pair_pending_ != 0) {
    return rejectResult("action_in_progress", "wait for the running action to end");
  }
  const int64_t previous = b.created_utc_ms;
  const uint8_t previous_basis = b.age_basis;
  b.created_utc_ms = env.utc_ms - (int64_t)cmd.age_days * 86400000ll;
  b.created_mono_ms = env.now_ms;
  b.created_boot = env.boot_seq;
  b.age_basis = kAgeCalendar;
  if (!persist()) {
    b.created_utc_ms = previous;
    b.age_basis = previous_basis;
    return rejectResult("dose_ledger_write_failed", "the age could not be stored; nothing changed");
  }
  // The phase follows from the new age at the next refresh, and applies to
  // SUBSEQUENT events only: a committed A:B pair is never rewritten.
  refreshPhase(env);
  ++control_revision_;
  EngineEvent e = baseEvent(kEvBatchCreated, env);
  e.u1 = cmd.age_days;
  copyString(e.request_id, sizeof(e.request_id), cmd.request_id);
  copyString(e.code, sizeof(e.code), "session_age_set_by_operator");
  emit(e);
  OperatorResult r = okResult("session_age_set");
  copyString(r.batch_id, sizeof(r.batch_id), b.batch_id);
  return r;
}

OperatorResult Engine::opResume(const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  if (!b.active) return rejectResult("no_active_session", "create a grow session first");
  if (!isAutomaticPhase(b.phase)) {
    // A held session continues only on a healthy, qualified measurement.
    const char *s = sensorRefusal(env.now_ms);
    if (s != NULL) return rejectResult(s, "the PHEC measurement is not ready for dosing");
  }
  if (active_action_id_ != 0) {
    // An operator dose owns the pump: Start never overlaps it or queues behind
    // it silently.
    return rejectResult("manual_dose_running", "wait for the dose in progress, or stop it");
  }
  if (!phLoopEnabled() && !ecLoopEnabled()) {
    return rejectResult("no_loop_enabled", "enable the EC loop, the pH loop, or both");
  }
  if (commissioning_missing_ != 0) {
    char msg[112];
    uint32_t first = 0;
    for (int i = 0; i < 32; ++i) {
      if (commissioning_missing_ & (1u << i)) {
        first = 1u << i;
        break;
      }
    }
    snprintf(msg, sizeof(msg), "missing configuration: %s", commissionMissingName(first));
    return rejectResult("setup_incomplete", msg);
  }
  if (isAutomaticPhase(b.phase)) return okResult("already_running");
  if (b.phase == kPhaseRecoveryHold) {
    return rejectResult("recovery_decision_required", "review the interrupted operation first");
  }
  if (b.phase == kPhasePaused) {
    resumeInto(kPhaseMaintenance, env);
    persist();
    return okResult("running");
  }
  if (b.phase != kPhaseFaultHold) return rejectResult("nothing_to_start", phaseName(b.phase));

  const uint8_t reason = b.hold_reason;
  const CropProfile &p = cfg_.profile;
  switch (reason) {
  case kHoldLedgerFailure:
    if (!env.ledger_available || !ledger_loaded_) {
      return rejectResult("dose_ledger_still_unavailable", "control storage is not healthy");
    }
    ledger_ok_ = true;
    if (!persist()) return rejectResult("dose_ledger_write_failed", "control storage write still fails");
    break;
  case kHoldPhHardLockout:
    if (ph_.usable && (ph_.filtered < p.ph.hard_low || ph_.filtered > p.ph.hard_high)) {
      return rejectResult("condition_persists", "pH is still outside the hard bounds");
    }
    break;
  case kHoldEcHardLockout:
    if (ec_.usable && ec_band_target_ != kUnsetI32 &&
        (ec_.filtered > ec_band_.hard_high || ec_.filtered < ec_band_.hard_low)) {
      return rejectResult("condition_persists", "EC is still outside the hard bounds");
    }
    break;
  case kHoldReversalReview:
    b.last_ph_direction = 0;
    break;
  case kHoldWrongDirection:
  case kHoldIneffective:
    b.ineffective_count = 0;
    b.last_ph_direction = 0;
    break;
  case kHoldEcHighReview:
    // Accepting this review needs a fresh, valid EC reading: it accepts a
    // chemistry result, never a missing or stale input.
    if (ecLoopEnabled() && !channelUsable(ec_, env.now_ms)) {
      return rejectResult("required_inputs_not_valid", "a fresh, valid EC measurement is required");
    }
    break;
  default:
    break;
  }
  latched_alarms_ &= ~alarmForHold(reason);
  EngineEvent hc = baseEvent(kEvHoldCleared, env);
  hc.hold_reason = reason;
  copyString(hc.code, sizeof(hc.code), "operator_start");
  emit(hc);
  resumeInto(kPhaseMaintenance, env);
  persist();
  return okResult("running");
}

OperatorResult Engine::opRecovery(const OperatorCommand &cmd, const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  if (!b.active || b.phase != kPhaseRecoveryHold) {
    return rejectResult("not_in_recovery_hold", "no recovery review is pending");
  }
  EngineEvent hc = baseEvent(kEvHoldCleared, env);
  hc.hold_reason = b.hold_reason;
  copyString(hc.request_id, sizeof(hc.request_id), cmd.request_id);
  switch (cmd.decision) {
  case kRecContinue:
  case kRecMarkStartupComplete:
    // The startup recipe is retired: both accept the interrupted operation and
    // return the session to the state it was in.
    copyString(hc.code, sizeof(hc.code), "recovery_continue");
    emit(hc);
    b.manual_intervention = 0;
    b.manual_pumps_used = 0;
    if (b.reset_phase == kPhaseFaultHold) {
      b.hold_reason = b.reset_hold_reason;
      setPhase(kPhaseFaultHold, env, kEvHoldEntered, "hold_restored_after_recovery");
    } else {
      // Nothing is replayed and nothing restarts on its own: the session
      // returns to Arrêt and Start remains the operator's action.
      b.hold_reason = kHoldNone;
      setPhase(kPhasePaused, env, kEvPaused, "stopped_after_recovery");
    }
    persist();
    return okResult("recovery_continue");
  case kRecEndBatch:
    if (active_action_id_ != 0) return rejectResult("stop_dosing_first", "stop the running action first");
    copyString(hc.code, sizeof(hc.code), "recovery_end_session");
    emit(hc);
    endBatch(env, "ended_after_recovery_review");
    return okResult("session_ended");
  default:
    return rejectResult("invalid_decision", "choose continue or end_session");
  }
}

// An operator-requested dose: ONE finite ON interval whose duration comes from
// the pump's calibrated flow. One click starts it, one click stops it, and
// only one runs at a time.
OperatorResult Engine::opManualDose(const OperatorCommand &cmd, const EngineEnv &env) {
  BatchState &b = ledger_.batch;
  if (ota_active_ || (b.active && b.phase == kPhaseOta)) return rejectResult("ota_maintenance", "not during OTA");
  // Sensor calibration and pump work never share the hardware: not even a
  // flow trial into a measuring container while the probes are in a standard.
  if (sensor_maint_ != kMaintNone) {
    return rejectResult("sensor_maintenance", "the PHEC instrument is in calibration or maintenance");
  }
  if (b.active && isAutomaticPhase(b.phase)) {
    // Automatic dosing owns the pumps while the session runs.
    return rejectResult("automatic_dosing_running", "stop automatic dosing to dispense by hand");
  }
  if (b.active && b.phase == kPhaseFaultHold && b.hold_reason == kHoldLedgerFailure) {
    return rejectResult("dose_ledger_unavailable", "control storage must be healthy");
  }
  if (active_action_id_ != 0 || pair_pending_ != 0) {
    // Repeated clicks never queue a hidden second dose.
    return rejectResult("dose_in_progress", "one dose at a time");
  }
  if (!ledger_ok_) return rejectResult("dose_ledger_unavailable", "control storage must be healthy");
  if (cmd.pump >= kPumpCount) return rejectResult("invalid_pump", "pump must be pump-1 to pump-4");
  const PumpConfig &p = cfg_.install.pumps[cmd.pump];
  if (cmd.into_reservoir) {
    // Dosing into the reservoir respects the measurement interlocks of the
    // loop the bottle feeds; the flow-trial path (into_reservoir = 0) is not a
    // way around them.
    if (sensor_fault_latched_) return rejectResult("sensor_fault_unacknowledged", sensor_fault_code_);
    const uint8_t dl = pumpLoopForRole(p.role);
    if (dl <= kPumpLoopPh) {
      const ChannelState &c = dl == kPumpLoopPh ? ph_ : ec_;
      const uint8_t g = gateOf(c);
      if (sensorGateIsFault(g) || !locallyFresh(c, env.now_ms)) {
        OperatorResult r = rejectResult("measurement_unavailable", "");
        snprintf(r.message, sizeof(r.message), "%s: %s", dl == kPumpLoopPh ? "pH" : "EC",
                 sensorGateIsFault(g) ? sensorGateName(g) : "stale");
        return r;
      }
    }
  }
  // A timed run into a measuring vessel (flow calibration) or to fill the
  // tubing (priming). It needs NO calibrated flow -- that is what it measures
  // -- and nothing it delivers reaches the reservoir, so no measurement
  // interlock, mixing wait or dose budget applies. It is still one finite,
  // recorded ON interval, bounded here whatever the page asked, serialized
  // with every other pump action and stopped by Arrêter.
  if (cmd.kind == kKindFlowCalibration || cmd.kind == kKindTestPulse) {
    if (cmd.into_reservoir) return rejectResult("invalid_run", "a calibration or priming run never doses the reservoir");
    const bool prime = cmd.kind == kKindTestPulse;
    const uint32_t lo = prime ? kPrimeRunMinMs : kCalRunMinMs;
    const uint32_t hi = prime ? kPrimeRunMaxMs : kCalRunMaxMs;
    if (!isSetU32(cmd.duration_ms)) return rejectResult("duration_required", "send duration_s");
    if (cmd.duration_ms < lo || cmd.duration_ms > hi) {
      OperatorResult r = rejectResult("duration_out_of_range", "");
      snprintf(r.message, sizeof(r.message), "%s run: %lu to %lu s", prime ? "priming" : "calibration",
               (unsigned long)(lo / 1000u), (unsigned long)(hi / 1000u));
      return r;
    }
    if (isSetU32(p.max_pulse_ms) && cmd.duration_ms > p.max_pulse_ms) {
      return rejectResult("above_max_pulse", "above this pump's maximum pulse");
    }
    // What the bottle loses: estimated only from a rate that exists; without
    // one the inventory marks the bottle uncertain rather than guess.
    uint32_t est = kUnsetU32;
    if (isSetU32(p.rate_ul_per_s) && p.rate_ul_per_s > 0) {
      est = (uint32_t)(((uint64_t)p.rate_ul_per_s * cmd.duration_ms + 500u) / 1000u);
    }
    if (!ledgerHasRoom(ledger_)) return rejectResult(doseCheckName(kDoseLedgerFull), "reconcile uncertain actions first");
    const uint32_t op = ledger_.next_op_id++;
    if (!beginDose(cmd.pump, est, cmd.duration_ms, cmd.kind, 0xFF, op, 0, cmd.request_id, env)) {
      return rejectResult("dose_not_started", "the run could not be recorded or queued");
    }
    OperatorResult r = okResult(prime ? "prime_started" : "calibration_started");
    r.action_id = active_action_id_;
    return r;
  }
  // The post-dose wait of this loop applies to an operator dose INTO THE
  // RESERVOIR as well. A request that arrives too early is REFUSED with the
  // time remaining; it is never queued to fire by itself later on.
  const uint8_t loop = pumpLoopForRole(p.role);
  const uint32_t wait_ms = loop <= kPumpLoopPh && cmd.into_reservoir ? loopWaitRemaining(loop, env) : 0u;
  if (wait_ms > 0) {
    OperatorResult w = rejectResult(doseCheckName(kDosePostDoseWait), "");
    snprintf(w.message, sizeof(w.message), "wait %lu s after the previous dose of this loop",
             (unsigned long)((wait_ms + 999u) / 1000u));
    return w;
  }
  if (cmd.amount_ul == kUnsetU32) return rejectResult("amount_required", "enter a volume in mL");
  if (cmd.amount_ul == 0) return rejectResult("zero_amount", "enter a volume above zero");
  const uint32_t amount = cmd.amount_ul;
  uint32_t duration = 0;
  if (!durationForVolume(amount, p.rate_ul_per_s, &duration)) {
    return rejectResult("rate_unset", "set this pump's flow rate first");
  }
  if (duration == 0) return rejectResult("zero_duration", "the run time rounds to zero");
  // An oversized request is refused with its reason; it is never truncated.
  if (duration > kHardMaxPumpRunMs) return rejectResult("above_hardware_ceiling", "above the 300 s hardware ceiling");
  if (isSetU32(p.max_pulse_ms) && duration > p.max_pulse_ms) return rejectResult("above_max_pulse", "above this pump's maximum pulse");
  if (isSetU32(p.min_pulse_ms) && duration < p.min_pulse_ms) return rejectResult(doseCheckName(kDoseBelowMinPulse), "below this pump's minimum pulse");
  // The operator's explicit volume is never replaced by the preferred amount,
  // and never silently resized: it is accepted as asked, or refused.
  if (isSetU32(p.max_action_ul) && amount > p.max_action_ul) return rejectResult(doseCheckName(kDoseAboveActionLimit), "above this bottle's maximum per dose");
  if (isSetU32(p.min_action_ul) && amount < p.min_action_ul) return rejectResult(doseCheckName(kDoseBelowMinAction), "below this bottle's minimum per dose");
  const uint8_t inv = inventoryCheckDose(ledger_.inventory, cmd.pump, amount, cfg_.install.inventory_gate);
  if (inv != kDoseOk) return rejectResult(doseCheckName(inv), "not enough left in this bottle");
  if (!ledgerHasRoom(ledger_)) return rejectResult(doseCheckName(kDoseLedgerFull), "reconcile uncertain actions first");
  const uint32_t op = ledger_.next_op_id++;
  if (!beginDose(cmd.pump, amount, duration, kKindManualAddition, 0xFF, op, cmd.into_reservoir ? 1 : 0,
                 cmd.request_id, env)) {
    return rejectResult("dose_not_started", "the dose could not be recorded or queued");
  }
  OperatorResult r = okResult("dose_started");
  r.action_id = active_action_id_;
  if (b.active) copyString(r.batch_id, sizeof(r.batch_id), b.batch_id);
  return r;
}

// ===========================================================================
//  Status
// ===========================================================================
// What the pH loop can do right now, and the single reason when it cannot.
LoopStatus Engine::phLoopStatus(const EngineEnv &env) const {
  LoopStatus l;
  memset(&l, 0, sizeof(l));
  l.target = kUnsetI32;  // no midpoint is ever pursued
  l.band_low = cfg_.profile.ph.band_low;
  l.band_high = cfg_.profile.ph.band_high;
  l.enabled = phLoopEnabled();
  if (!l.enabled) {
    l.blocked = kLoopDisabled;
    return l;
  }
  l.sensor_gate = ph_gate_;
  const BatchState &b = ledger_.batch;
  const uint64_t now = env.now_ms;
  if (sensor_fault_latched_) {
    l.blocked = kLoopSensorFault;
  } else if (sensor_maint_ != kMaintNone) {
    l.blocked = kLoopSensorMaintenance;
  } else if (!b.active) {
    l.blocked = kLoopNoSession;
  } else if (b.phase == kPhasePaused || b.phase == kPhaseOta) {
    l.blocked = kLoopStopped;
  } else if (b.phase == kPhaseFaultHold || b.phase == kPhaseRecoveryHold) {
    l.blocked = kLoopHold;
  } else if (!ledger_ok_) {
    l.blocked = kLoopLedger;
  } else if (commissioningMissingPh(cfg_) != 0) {
    const uint32_t miss = commissioningMissingPh(cfg_);
    l.blocked = (miss & kMissReservoir) ? (uint8_t)kLoopReservoir
                : (miss & kMissSolutionCalibration) ? (uint8_t)kLoopSolutionVolume : (uint8_t)kLoopSetup;
  } else if (solutionBlock(env) != kLoopOk) {
    l.blocked = solutionBlock(env);
  } else if (!channelUsable(ph_, now)) {
    l.blocked = kLoopSensor;
  } else if (cfg_.install.circulation_required && !env.circulation_commanded) {
    l.blocked = kLoopCirculation;
  } else if (active_action_id_ != 0 && !actionKindAutomatic(active_kind_)) {
    l.blocked = kLoopManualDose;
  } else {
    l.blocked = ph_block_;
    l.regulating = true;
  }
  return l;
}

LoopStatus Engine::ecLoopStatus(const EngineEnv &env) const {
  LoopStatus l;
  memset(&l, 0, sizeof(l));
  l.target = ec_band_target_;
  l.band_low = ec_band_target_ == kUnsetI32 ? kUnsetI32 : ec_band_.band_low;
  l.band_high = ec_band_target_ == kUnsetI32 ? kUnsetI32 : ec_band_.band_high;
  l.enabled = ecLoopEnabled();
  if (!l.enabled) {
    l.blocked = kLoopDisabled;
    return l;
  }
  l.sensor_gate = ec_gate_;
  const BatchState &b = ledger_.batch;
  const uint64_t now = env.now_ms;
  if (sensor_fault_latched_) {
    l.blocked = kLoopSensorFault;
  } else if (sensor_maint_ != kMaintNone) {
    l.blocked = kLoopSensorMaintenance;
  } else if (!b.active) {
    l.blocked = kLoopNoSession;
  } else if (b.phase == kPhasePaused || b.phase == kPhaseOta) {
    l.blocked = kLoopStopped;
  } else if (b.phase == kPhaseFaultHold || b.phase == kPhaseRecoveryHold) {
    l.blocked = kLoopHold;
  } else if (!ledger_ok_) {
    l.blocked = kLoopLedger;
  } else if (commissioningMissingEc(cfg_) != 0) {
    const uint32_t miss = commissioningMissingEc(cfg_);
    if (miss & kMissEcRange) {
      l.blocked = kLoopSensorRange;
    } else if (miss & kMissReservoir) {
      l.blocked = kLoopReservoir;
    } else if (miss & kMissSolutionCalibration) {
      l.blocked = kLoopSolutionVolume;
    } else {
      l.blocked = kLoopSetup;
    }
  } else if (phase_unknown_) {
    l.blocked = kLoopPhaseUnknown;
  } else if (solutionBlock(env) != kLoopOk) {
    l.blocked = solutionBlock(env);
  } else if (!channelUsable(ec_, now)) {
    l.blocked = kLoopSensor;
  } else if (cfg_.install.circulation_required && !env.circulation_commanded) {
    l.blocked = kLoopCirculation;
  } else if (active_action_id_ != 0 && !actionKindAutomatic(active_kind_)) {
    l.blocked = kLoopManualDose;
  } else {
    l.blocked = ec_block_;
    l.regulating = true;
  }
  return l;
}

EngineStatus Engine::status(const EngineEnv &env) const {
  EngineStatus s;
  memset(&s, 0, sizeof(s));
  const uint64_t now = env.now_ms;
  const BatchState &b = ledger_.batch;
  s.mode = cfg_.control.mode;
  s.phase = b.active ? b.phase : idlePhase();
  s.action_state = action_state_;
  s.hold_reason = b.active ? b.hold_reason : kHoldNone;
  s.prior_phase = b.active ? b.prior_phase : s.phase;
  s.inhibitions = inhibitions_;
  s.alarms = alarms_;
  s.alarms_unacked = alarms_unacked_;
  s.commissioning_missing = commissioning_missing_;
  s.control_revision = control_revision_;
  s.batch_active = b.active != 0;
  copyString(s.batch_id, sizeof(s.batch_id), b.active ? b.batch_id : "");
  {
    const uint32_t v = solutionMl(env);
    s.volume_ml = isSetU32(v) ? v : 0;
    s.volume_basis = !isSetU32(v) ? (uint8_t)kVolNone
                     : env.solution_from_sensor ? (uint8_t)kVolSensor : (uint8_t)kVolOperatorEntered;
  }
  s.volume_age_s = kUnsetU32;
  s.volume_expired = false;
  s.mix_remaining_s = (action_state_ == kActInterStageMix || action_state_ == kActFinalMix)
                          ? (uint32_t)(elapsedSince(mix_until_ms_, now) / 1000ull)
                          : kUnsetU32;
  // Waiting between corrections is per loop now. The single figure kept for
  // the record vocabulary is the longer of the two.
  const uint32_t ec_wait_ms = loopWaitRemaining(kPumpLoopEc, env);
  const uint32_t ph_wait_ms = loopWaitRemaining(kPumpLoopPh, env);
  s.ec_wait_remaining_s = ec_wait_ms > 0 ? (ec_wait_ms + 999u) / 1000u : kUnsetU32;
  s.ph_wait_remaining_s = ph_wait_ms > 0 ? (ph_wait_ms + 999u) / 1000u : kUnsetU32;
  const uint32_t longest = ec_wait_ms > ph_wait_ms ? ec_wait_ms : ph_wait_ms;
  s.cooldown_remaining_s = longest > 0 ? (longest + 999u) / 1000u : kUnsetU32;
  s.next_decision_s = (b.active && b.phase == kPhaseMaintenance && action_state_ == kActReady && next_decision_ms_ > now)
                          ? (uint32_t)((next_decision_ms_ - now) / 1000ull)
                          : kUnsetU32;
  s.settle_elapsed_s = (action_state_ == kActWaitStable || action_state_ == kActFinalMix ||
                        action_state_ == kActInterStageMix)
                           ? (uint32_t)(elapsedSince(now, settle_start_ms_) / 1000ull)
                           : kUnsetU32;
  s.startup_done = 1;
  s.startup_stages = 0;
  s.startup_next_stage = 0;
  s.startup_next_second = 0;
  for (int i = 0; i < 4; ++i) {
    s.pump_est_ul[i] = b.active ? b.pump_est_ul[i] : 0;
    s.pump_uncertain_ul[i] = b.active ? b.pump_uncertain_ul[i] : 0;
  }
  s.active_action_id = active_action_id_;
  s.active_pump = active_pump_;
  s.active_kind = active_kind_;
  s.active_requested_ul = active_requested_ul_;
  s.ph_usable = channelUsable(ph_, now);
  s.ec_usable = channelUsable(ec_, now);
  s.ph_filtered = s.ph_usable ? ph_.filtered : kUnsetI32;
  s.ec_filtered = s.ec_usable ? ec_.filtered : kUnsetI32;
  s.ph_stable = s.ph_usable && evalStability(ph_, true, now).stable;
  s.ec_stable = s.ec_usable && evalStability(ec_, false, now).stable;
  const uint64_t ph_dev = ph_.below_band.durationMs(now) > ph_.above_band.durationMs(now)
                              ? ph_.below_band.durationMs(now)
                              : ph_.above_band.durationMs(now);
  s.ph_deviation_s = (uint32_t)(ph_dev / 1000ull);
  s.ec_deviation_s = (uint32_t)(ec_.below_band.durationMs(now) / 1000ull);
  s.uncertain_actions = ledgerUncertainCount(ledger_);
  s.armed = false;
  s.arm_remaining_s = 0;
  s.last_dose_check = last_dose_check_;
  copyString(s.last_decision, sizeof(s.last_decision), last_decision_);
  s.ph_pulses_24h = ph_pulses_24h_;
  s.ineffective_count = b.ineffective_count;
  s.lease_circulation = false;
  s.pair_pending = pair_pending_;

  s.ph_loop = phLoopStatus(env);
  s.ec_loop = ecLoopStatus(env);
  const RecipeConfig &ar = activeRecipe();
  copyString(s.recipe_name, sizeof(s.recipe_name), ar.name);
  s.recipe_id = ar.id;
  s.recipe_from_snapshot = b.active && b.recipe.id != 0;
  s.phase_index = phase_index_;
  s.phase_count = ar.phase_count;
  s.phase_final_hold = phase_final_hold_;
  s.phase_unknown = phase_unknown_;
  s.session_day = session_day_;
  s.phase_remaining_days = kUnsetU32;
  if (!phase_unknown_ && !phase_final_hold_ && session_day_ != kUnsetU32) {
    const uint32_t end = recipePhaseEndDay(ar, phase_index_);
    s.phase_remaining_days = end > session_day_ ? end - session_day_ : 0;
  }
  // Grow-session elapsed time from the persisted session clock: not pump
  // runtime, not uptime. Unknown stays unknown.
  int64_t elapsed_ms = 0;
  uint8_t basis = kAgeNone;
  s.session_elapsed_s = sessionElapsedMs(env, &elapsed_ms, &basis) ? (uint32_t)(elapsed_ms / 1000)
                                                                  : kUnsetU32;
  s.session_age_basis = basis;
  uint32_t ra = 0, rb = 0;
  if (recipeRatio(ar, phase_index_, &ra, &rb)) {
    s.phase_ratio_a = ra;
    s.phase_ratio_b = rb;
  }
  s.pair_second_pump = pair_pending_ != 0 ? pair_second_pump_ : (uint8_t)0xFF;
  s.pair_second_ul = pair_pending_ != 0 ? pair_second_ul_ : 0u;
  s.manual_dose_active = active_action_id_ != 0 && !actionKindAutomatic(active_kind_);
  s.manual_dose_pump = s.manual_dose_active ? active_pump_ : 0xFF;
  s.manual_dose_requested_ul = s.manual_dose_active ? active_requested_ul_ : 0;
  s.manual_dose_kind = s.manual_dose_active ? active_kind_ : (uint8_t)kKindNone;
  s.manual_dose_remaining_ms = 0;

  s.response_check_ph = isSetI32(cfg_.install.ph_min_response_mph);
  s.response_check_ec = isSetI32(cfg_.install.ec_min_response_uscm);
  for (uint8_t i = 0; i < kBottleCount; ++i) {
    const BottleSlot &bs = ledger_.inventory.slots[i];
    if (bs.uncertainty != 0) s.bottles_uncertain |= (uint8_t)(1u << i);
    if (bottleLow(bs)) s.bottles_low |= (uint8_t)(1u << i);
  }
  s.sensor_link = link_;
  s.sensor_measurement = measurement_;
  s.ph_gate = ph_gate_;
  s.ec_gate = ec_gate_;
  s.sensor_fault_latched = sensor_fault_latched_;
  copyString(s.sensor_fault_code, sizeof(s.sensor_fault_code), sensor_fault_code_);
  s.sensor_maintenance = sensor_maint_;
  s.sensor_faults = sensor_faults_;
  return s;
}

// Clears a latched sensor fault once the sensor is healthy again. It never
// starts a pump or a session: Départ remains the operator's next gesture.
OperatorResult Engine::opAckSensorFault(const OperatorCommand &cmd, const EngineEnv &env) {
  if (!sensor_fault_latched_) return okResult("no_sensor_fault");
  const uint64_t now = env.now_ms;
  if (link_ != kLinkOnline || !locallyFresh(ph_, now)) {
    return rejectResult("sensor_not_recovered", "the PHEC link has not recovered");
  }
  if (phLoopEnabled() && sensorGateIsFault(ph_gate_)) {
    return rejectResult("sensor_not_recovered", sensorGateName(ph_gate_));
  }
  if (ecLoopEnabled() && sensorGateIsFault(ec_gate_)) {
    return rejectResult("sensor_not_recovered", sensorGateName(ec_gate_));
  }
  EngineEvent e = baseEvent(kEvSensorFaultAcknowledged, env);
  copyString(e.request_id, sizeof(e.request_id), cmd.request_id);
  copyString(e.code, sizeof(e.code), sensor_fault_code_);
  sensor_fault_latched_ = false;
  sensor_fault_code_[0] = '\0';
  ++control_revision_;
  emit(e);
  return okResult("sensor_fault_cleared");
}

// The PHEC worker takes the instrument for calibration or a configuration
// change, and gives it back. Granted only while nothing doses; while held,
// Départ, a held session's resumption and every dose are refused, so another
// browser cannot go around it.
OperatorResult Engine::opSensorMaintenance(const OperatorCommand &cmd, const EngineEnv &env) {
  if (cmd.maint_kind == kMaintNone) {
    const uint8_t was = sensor_maint_;
    sensor_maint_ = kMaintNone;
    if (was != kMaintNone) {
      ++control_revision_;
      EngineEvent e = baseEvent(kEvSensorMaintenance, env);
      e.u1 = was;
      copyString(e.request_id, sizeof(e.request_id), cmd.request_id);
      copyString(e.code, sizeof(e.code), "maintenance_released");
      emit(e);
    }
    return okResult("maintenance_released");
  }
  if (cmd.maint_kind > kMaintReportingTest) return rejectResult("invalid_maintenance", "unknown maintenance kind");
  if (sensor_maint_ != kMaintNone && sensor_maint_ != cmd.maint_kind) {
    return rejectResult("sensor_maintenance_busy", maintenanceKindName(sensor_maint_));
  }
  const BatchState &b = ledger_.batch;
  if (b.active && isAutomaticPhase(b.phase)) {
    return rejectResult("session_running", "arrêter la session avant de toucher au capteur");
  }
  if (active_action_id_ != 0 || pair_pending_ != 0) {
    return rejectResult("dose_in_progress", "wait for the running dose to end");
  }
  if (sensor_maint_ == cmd.maint_kind) return okResult("maintenance_already_held");
  sensor_maint_ = cmd.maint_kind;
  ++control_revision_;
  EngineEvent e = baseEvent(kEvSensorMaintenance, env);
  e.u1 = cmd.maint_kind;
  copyString(e.request_id, sizeof(e.request_id), cmd.request_id);
  copyString(e.code, sizeof(e.code), "maintenance_granted");
  emit(e);
  return okResult("maintenance_granted");
}

uint8_t Engine::runningPumps() const {
  if (active_action_id_ == 0 || active_pump_ >= kPumpCount) return 0;
  return (uint8_t)(1u << active_pump_);
}

OperatorResult Engine::editInventory(const InventoryEdit &edit, uint8_t busy_pumps, const char *request_id,
                                     const EngineEnv &env) {
  if (!ledger_loaded_) {
    return rejectResult("control_storage_unavailable", "the bottle inventory needs healthy control storage");
  }
  // A quantity is only meaningful between doses. While the session runs, or
  // while any dose is in flight, the controller refuses the change itself --
  // a disabled button in one page cannot protect the ledger from another.
  const BatchState &bs = ledger_.batch;
  if (bs.active && isAutomaticPhase(bs.phase)) {
    return rejectResult("automatic_dosing_running", "stop dosing before changing a bottle");
  }
  if (active_action_id_ != 0) {
    return rejectResult("dose_in_progress", "wait for the dose in progress to finish");
  }
  const InventoryState before = ledger_.inventory;
  const InventoryEditResult r =
      inventoryApplyEdit(&ledger_.inventory, edit, (uint8_t)(busy_pumps | runningPumps()), env.utc_ms);
  if (!r.ok) return rejectResult(r.code, r.message);
  if (!persist()) {
    ledger_.inventory = before;
    return rejectResult("control_storage_write_failed", "the inventory change could not be stored; nothing changed");
  }
  const BottleSlot &slot = ledger_.inventory.slots[edit.slot];
  EngineEvent e = baseEvent(kEvInventoryChanged, env);
  e.u1 = edit.slot;
  e.u2 = edit.action;
  e.pump = slot.pump;
  e.estimated_ul = bottleQuantityKnown(slot) ? slot.remaining_ul : kUnsetU32;
  e.reserved_ul = slot.capacity_ul;
  e.requested_ul = edit.action == kInvRefill ? edit.added_ul : kUnsetU32;
  e.v1 = (int32_t)slot.revision;
  e.bits = slot.uncertainty;
  copyString(e.request_id, sizeof(e.request_id), request_id != NULL ? request_id : "");
  copyString(e.code, sizeof(e.code), inventoryActionName(edit.action));
  emit(e);
  ++control_revision_;
  return okResult(r.code);
}

void Engine::migrateFormat1Capacities(const uint32_t capacity_ul[kPumpCount], const EngineEnv &env) {
  InventoryState &inv = ledger_.inventory;
  bool changed = false;
  for (uint8_t p = 0; p < kPumpCount; ++p) {
    if (capacity_ul[p] == kUnsetU32 || capacity_ul[p] == 0) continue;
    if (bottleForPump(inv, p) >= 0) continue;  // the inventory already maps this pump
    BottleSlot &b = inv.slots[p];
    const bool blank = b.pump == kNoPump && b.capacity_ul == kUnsetU32 && b.remaining_ul == kUnsetU32 &&
                       b.revision == 0 && b.label[0] == '\0';
    if (!blank) continue;
    b.pump = p;
    b.capacity_ul = capacity_ul[p];
    b.basis = kInvBasisUnknown;  // a stored capacity says nothing about what is left
    b.uncertainty |= kInvUncMigrated;
    ++b.revision;
    ++inv.revision;
    changed = true;
    EngineEvent e = baseEvent(kEvInventoryChanged, env);
    e.u1 = p;
    e.u2 = kInvConfigure;
    e.pump = p;
    e.estimated_ul = kUnsetU32;
    e.reserved_ul = b.capacity_ul;
    e.requested_ul = kUnsetU32;
    e.v1 = (int32_t)b.revision;
    e.bits = b.uncertainty;
    copyString(e.code, sizeof(e.code), "migrated_format1_capacity_remaining_unknown");
    emit(e);
  }
  if (!changed) return;
  ++control_revision_;
  persist();
}

}  // namespace hc
