// hc_engine.h -- the hydroponics controller: grow-session lifecycle, action
// substates, the two INDEPENDENT regulation loops (EC on the active recipe
// phase, pH on its band), holds, recovery and bottle inventory accounting.
//
// Pure and deterministic. It never touches GPIO, flash or clocks: time, the
// applied circulation state and ledger health arrive in EngineEnv; the ledger
// is persisted and pumps are commanded through EnginePorts. The firmware's
// control task and the host tests provide those ports.
//
// Ordering guarantees implemented here:
//   * intent (with the full reservation, the advanced batch progress and the
//     bottle's run marker) is persisted BEFORE a pump is commanded ON; the
//     outcome, with the bottle's estimated consumption, after it is OFF;
//   * automatic control commands at most one dosing pump at a time and
//     proposes at most one correction operation per decision;
//   * a failed intent write never commands ON; a failed outcome write holds;
//   * interrupted actions are recorded as uncertain and never resumed;
//   * an operator-requested dose is one finite ON interval computed from the
//     pump's calibrated flow; it is refused while automatic dosing runs, and
//     automatic Start is refused while it runs;
//   * the two loops are independent: a missing EC reading blocks EC only, a
//     missing pH reading blocks pH only, and disabling one cancels only its
//     own pending work. They share the dosing scheduler, so they can never
//     command the same hardware at the same time;
//   * one EC trigger commits one COMPLETE A-then-B event. Its ratio, its two
//     volumes and its timing are decided once, before A starts, and survive
//     the wait between the halves: EC reaching the setpoint during that wait
//     is not an interruption, and B needs no second trigger;
//   * after a pump stops, its own "Attente apres dose" blocks the next dosing
//     event of BOTH bottles in that loop, automatic or operator-requested;
//   * the measurement comes from the PHEC instrument with a readiness GATE
//     per loop. A fault gate (offline, stale, invalid required channel,
//     temperature, maintenance...) affecting a running session or a dose into
//     the reservoir stops every dosing output at once, ends the session with
//     reason sensor_fault and latches until the operator acknowledges a
//     recovered fault; an inhibit gate (degraded, settling, qualifying, EC at
//     full scale) only holds back the next dose or the next half of a pair.
//     guard() checks this every control-loop iteration, with the engine's own
//     clock, so a hung bus worker cannot extend a dose.

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_config.h"
#include "hc_dose.h"
#include "hc_filter.h"
#include "hc_inventory.h"
#include "hc_ledger.h"
#include "hc_phec.h"
#include "hc_types.h"

namespace hc {

struct ChannelObservation {
  uint8_t quality;   // ChannelQuality
  int32_t value;     // engineering value on the CONTROL basis, kUnsetI32 unless quality ok
  uint64_t mono_ms;  // acquisition time of this observation
};

// One result of the PHEC bus worker, published after EVERY poll cycle,
// successful or not. Values are the CONTROL values (the median of new
// accepted samples) and are present only while the corresponding gate allows
// regulation; the gates say why not otherwise.
struct Observation {
  uint32_t seq;            // sample sequence of the newest accepted frame
  bool new_sample;         // this observation carries a newly accepted frame
  ChannelObservation ph;   // milli-pH
  ChannelObservation ec;   // uS/cm
  ChannelObservation temp; // centi-degC (measured, for the record)
  uint8_t ph_gate;         // SensorGate for the pH loop
  uint8_t ec_gate;         // SensorGate for the EC loop
  uint8_t link;            // LinkState
  uint8_t measurement;     // MeasureState
  uint64_t published_us;   // when the bus worker published it (stop-latency measurement)
};
// Gates closed, link not configured, every value unset.
void observationClear(Observation *o);

struct DoseCommand {
  uint32_t action_id;
  uint8_t pump;
  uint32_t duration_ms;
  uint8_t kind;
  bool require_circulation;
};

enum EndOutcome : uint8_t {
  kEndCompleted = 0,
  kEndInterrupted = 1,
};

// One immutable event produced by the engine. Field meaning per type is
// documented in docs/localt_hydroponics_profile.md (event payloads).
struct EngineEvent {
  uint16_t type;  // EventType
  uint64_t mono_ms;
  uint32_t action_id;
  uint32_t op_id;
  uint8_t pump;  // 0xFF = none
  uint8_t role;
  uint8_t kind;
  uint8_t outcome;
  uint8_t phase;
  uint8_t prior_phase;
  uint8_t hold_reason;
  uint8_t mode;
  uint8_t stage;    // 0xFF = none
  uint8_t channel;  // 0 = pH, 1 = EC, 0xFF = none
  uint32_t bits;
  uint32_t requested_ul;
  uint32_t commanded_ms;
  uint32_t elapsed_ms;
  uint32_t estimated_ul;
  uint32_t reserved_ul;
  int32_t v1;
  int32_t v2;
  int32_t v3;
  uint32_t u1;
  uint32_t u2;
  char batch_id[kBatchIdMax];
  char request_id[kRequestIdMax];
  char code[48];
};
void engineEventClear(EngineEvent *e);

class EnginePorts {
public:
  virtual ~EnginePorts() {}
  virtual bool persistLedger(const LedgerState &l) = 0;
  // Queue a finite pump run. The actuator enforces the deadline on its own.
  virtual bool startDose(const DoseCommand &cmd) = 0;
  // Immediate, idempotent stop of every dosing pump.
  virtual void stopDosing(uint8_t reason) = 0;
  virtual void emitEvent(const EngineEvent &e) = 0;
};

struct EngineEnv {
  uint64_t now_ms;
  uint16_t boot_seq;
  int64_t utc_ms;              // kNullI64 when unsynced
  bool utc_synced;             // accepted sync, not holdover
  bool circulation_commanded;  // applied circulation output (not measured flow)
  bool ledger_available;
  bool calendar_valid;         // local date/time usable for calendar schedules
  uint32_t local_day;          // days since 2000-01-01, local
  uint16_t local_minute;       // minutes since local midnight
  // The solution tank (format 9). With a manual source the engine uses
  // control.reservoir_ml and ignores these. With a sensor, `solution_ml` is
  // the level service's calibrated volume, kUnsetU32 whenever it is stale,
  // invalid, uncalibrated or extrapolated: a sensor-backed tank NEVER falls
  // back silently to an old manual figure.
  bool solution_from_sensor;
  uint32_t solution_ml;
  bool solution_low;           // its low alarm is active and blocks dosing
};

enum OperatorCommandType : uint8_t {
  kOpNone = 0,
  kOpCreateBatch = 1,   // deliberate new grow session
  kOpEndBatch = 2,
  kOpPause = 3,         // Stop
  kOpResume = 4,        // Start
  kOpStop = 5,
  kOpTopUp = 6,         // retired water-top-up workflow
  kOpConfirmVolume = 7, // single absolute reservoir volume
  kOpManualDose = 8,
  kOpAckAlarms = 9,
  kOpReconcile = 10,
  kOpRecoveryDecision = 11,
  kOpArm = 12,          // retired: an operator dose needs no arming
  kOpDisarm = 13,
  kOpSetSessionAge = 14,  // resolve the age of a session that outlived its anchor
  kOpStart = 15,          // Départ: start a new session, or release a held one
  kOpSetLoops = 16,       // choose which loops a session will run, while stopped
  kOpAckSensorFault = 17, // clear a latched sensor fault once the sensor is healthy
  kOpSensorMaintenance = 18,  // the PHEC worker takes / releases the instrument
};
const char *operatorCommandName(uint8_t t);

enum RecoveryDecision : uint8_t {
  kRecContinue = 1,
  kRecMarkStartupComplete = 2,
  kRecEndBatch = 3,
};

struct OperatorCommand {
  uint8_t type;
  char request_id[kRequestIdMax];
  uint32_t volume_ml;    // kUnsetU32 when not given
  uint32_t added_ml;     // kUnsetU32 when not given
  uint8_t volume_basis;
  uint8_t pump;
  uint32_t amount_ul;    // kUnsetU32 when duration-based
  uint32_t duration_ms;  // kUnsetU32 when volume-based
  uint8_t kind;          // manual kind
  uint8_t into_reservoir;
  uint32_t action_id;
  uint32_t estimated_ul;
  uint8_t decision;
  uint32_t arm_seconds;
  uint8_t confirm_mapping;
  uint8_t confirm_calibration;
  uint8_t confirm_circulation;
  uint8_t confirm_limits;
  uint8_t all_outputs;   // kOpStop: 1 = TOUT ARRÊTER (all eight outputs), 0 = dosing pumps
  uint32_t age_days;     // kOpSetSessionAge: the session's age, in whole days
  // kOpSetLoops: the DESIRED state of each loop, never a toggle. Two clients
  // pressing the same card must converge on the same answer, so the command
  // says what it wants rather than "the other one".
  uint8_t want_ec;
  uint8_t want_ph;
  // kOpSensorMaintenance: the MaintenanceKind to hold, kMaintNone to release.
  uint8_t maint_kind;
};
void operatorCommandClear(OperatorCommand *c);

enum OperatorStatus : uint8_t {
  kOpStatusOk = 0,
  kOpStatusRejected = 1,
};

struct OperatorResult {
  uint8_t status;
  char code[48];
  char message[112];
  uint32_t action_id;
  char batch_id[kBatchIdMax];
};

enum StartupPolicy : uint8_t {
  kStartupPolicyKeep = 0,          // no startup decision needed
  kStartupPolicyMarkComplete = 1,  // startup already done manually
  kStartupPolicyRun = 2,           // run startup (only if nothing was dosed)
};

// One regulation loop as the interface has to present it: enabled or not,
// able to act or not, and the single reason it cannot.
struct LoopStatus {
  bool enabled;
  bool regulating;   // enabled and able to issue a correction right now
  uint8_t blocked;   // LoopBlock, kLoopOk when regulating
  int32_t band_low;  // active boundaries, kUnsetI32 when not applicable
  int32_t band_high;
  int32_t target;    // EC: the phase target. pH: kUnsetI32 - no midpoint is chased.
  uint8_t sensor_gate;  // SensorGate of this loop, reported even when it is not the block
};

struct EngineStatus {
  uint8_t mode;
  uint8_t phase;
  uint8_t action_state;
  uint8_t hold_reason;
  uint8_t prior_phase;
  uint32_t inhibitions;
  uint32_t alarms;
  uint32_t alarms_unacked;
  uint32_t commissioning_missing;
  uint32_t control_revision;
  bool batch_active;
  char batch_id[kBatchIdMax];
  uint32_t volume_ml;
  uint8_t volume_basis;
  uint32_t volume_age_s;  // kUnsetU32 when unknown
  bool volume_expired;
  uint32_t mix_remaining_s;       // kUnsetU32 when not mixing
  uint32_t cooldown_remaining_s;  // kUnsetU32 when no loop wait is pending
  // Post-dose wait still to run, per loop. kUnsetU32 when nothing is pending.
  uint32_t ec_wait_remaining_s;
  uint32_t ph_wait_remaining_s;
  uint32_t next_decision_s;       // kUnsetU32 when not scheduled
  uint32_t settle_elapsed_s;      // kUnsetU32 when not settling
  uint8_t startup_done;
  uint8_t startup_stages;
  uint8_t startup_next_stage;
  uint8_t startup_next_second;    // 0 = first bottle of the next stage is next
  uint32_t pump_est_ul[4];
  uint32_t pump_uncertain_ul[4];
  uint32_t active_action_id;
  uint8_t active_pump;  // 0xFF = none
  uint8_t active_kind;
  uint32_t active_requested_ul;
  bool ph_usable;
  bool ec_usable;
  int32_t ph_filtered;
  int32_t ec_filtered;
  bool ph_stable;
  bool ec_stable;
  uint32_t ph_deviation_s;
  uint32_t ec_deviation_s;
  uint8_t uncertain_actions;
  bool armed;
  uint32_t arm_remaining_s;
  uint8_t last_dose_check;
  char last_decision[48];
  uint32_t ph_pulses_24h;
  uint8_t ineffective_count;
  bool lease_circulation;
  uint8_t pair_pending;
  // The two independent loops.
  LoopStatus ph_loop;
  LoopStatus ec_loop;
  // The recipe the ACTIVE SESSION follows: its snapshot, not the saved
  // template that may since have been edited or replaced.
  char recipe_name[kNameMax];
  uint32_t recipe_id;
  bool recipe_from_snapshot;   // false: session older than snapshots
  // Active EC recipe phase, derived from the session start timestamp.
  uint8_t phase_index;
  uint8_t phase_count;
  bool phase_final_hold;   // every duration elapsed: the last target is maintained
  bool phase_unknown;      // the phase clock could not be reconstructed
  uint32_t session_day;    // whole days since the session started, kUnsetU32 when unknown
  uint32_t phase_remaining_days;
  uint32_t phase_ratio_a;  // effective parts of the active phase
  uint32_t phase_ratio_b;
  // An operator-requested dose (Nutriments tab) currently running.
  bool manual_dose_active;
  uint8_t manual_dose_pump;        // 0xFF = none
  uint32_t manual_dose_remaining_ms;
  uint32_t manual_dose_requested_ul;
  uint8_t manual_dose_kind;       // ActionKind of that operator run (dose, calibration, priming)
  bool response_check_ph;         // a minimum pH response threshold is configured
  bool response_check_ec;         // a minimum EC response threshold is configured
  // The committed A:B event, if one is under way. It is reported so the page
  // can say that B is owed rather than leaving a half-finished correction
  // looking like an idle loop.
  uint8_t pair_second_pump;       // 0xFF = none
  uint32_t pair_second_ul;
  // Grow-session elapsed time from the persisted session clock, in seconds.
  // kUnsetU32 with no session or no usable creation timestamp.
  uint32_t session_elapsed_s;
  // How that age is known: a calendar anchor (downtime included), this boot's
  // monotonic clock (a session created with no clock), or unresolved.
  uint8_t session_age_basis;
  uint8_t bottles_uncertain;      // slot bits
  uint8_t bottles_low;            // slot bits
  // The PHEC instrument, as the engine last saw it.
  uint8_t sensor_link;            // LinkState
  uint8_t sensor_measurement;     // MeasureState
  uint8_t ph_gate;                // SensorGate
  uint8_t ec_gate;
  bool sensor_fault_latched;      // dosing was stopped by a sensor fault: acknowledge
  char sensor_fault_code[32];
  uint8_t sensor_maintenance;     // MaintenanceKind holding the instrument
  uint32_t sensor_faults;         // fault stops since boot
};

class Engine {
public:
  Engine();

  // `ledger_loaded` false means the dose-ledger store is unavailable: the
  // engine monitors but never doses. Boot recovery runs once, here.
  void begin(const ConfigBundle &cfg, const LedgerState &ledger, bool ledger_loaded,
             const EngineEnv &env, EnginePorts *ports);

  // Configuration objects that affect dosing may only change while no action
  // runs and the batch is not in an automatic phase (idle/paused/held).
  bool canApplyConfig(uint8_t object, const ConfigBundle &next, uint8_t startup_policy,
                      char *reason, size_t cap) const;
  void applyConfig(const ConfigBundle &cfg, uint8_t object, uint8_t startup_policy,
                   const EngineEnv &env);

  void onObservation(const Observation &obs, const EngineEnv &env);
  // Every control-loop iteration: the freshness and fault checks that stop a
  // dose. Cheap, and independent of the bus worker's cadence. Returns true
  // when it commanded a stop.
  bool guard(const EngineEnv &env);
  // Boot: a latch persisted before a reset is restored (the session is
  // already ended; Départ stays refused until it is acknowledged).
  void restoreSensorFault(const char *code);
  bool sensorFaultLatched() const { return sensor_fault_latched_; }
  const char *sensorFaultCode() const { return sensor_fault_code_; }
  uint8_t sensorMaintenance() const { return sensor_maint_; }
  // First boot after the analog -> PHEC migration: a session that was
  // running on the old interpretation is ended, never resumed.
  void endSessionForSourceChange(const EngineEnv &env);
  void onDoseStarted(uint32_t action_id, const EngineEnv &env);
  void onDoseRefused(uint32_t action_id, const char *reason, const EngineEnv &env);
  void onDoseEnded(uint32_t action_id, uint32_t elapsed_ms, uint8_t end_outcome,
                   const EngineEnv &env);
  void tick(const EngineEnv &env);

  OperatorResult handle(const OperatorCommand &cmd, const EngineEnv &env);

  void enterOta(const EngineEnv &env);
  void exitOta(bool success, const EngineEnv &env);

  // ---- Loops and the EC recipe phase -------------------------------------
  bool ecLoopEnabled() const { return cfg_.control.ec_enabled != 0; }
  bool phLoopEnabled() const { return cfg_.control.ph_enabled != 0; }
  // Active phase index, or 0 with *unknown set when the session start
  // timestamp is missing. Never guesses an elapsed duration.
  uint8_t activePhase(const EngineEnv &env, bool *unknown, bool *final_hold,
                      uint32_t *elapsed_days) const;
  int32_t activeEcTarget(const EngineEnv &env) const;  // kUnsetI32 when unknown

  // The recipe the active session follows: the snapshot when it has one, the
  // selected template otherwise (older sessions, and no session at all).
  const RecipeConfig &activeRecipe() const;
  // Milliseconds still to wait before that loop may dose again, 0 when free.
  uint32_t loopWaitRemaining(uint8_t pump_loop, const EngineEnv &env) const;
  // True while a sensor calibration must not be mutated: dosing is running or
  // a dose is in flight. Enforced here so another client cannot bypass it.
  bool calibrationLocked() const;

  // ---- Bottle inventory ---------------------------------------------------
  OperatorResult editInventory(const InventoryEdit &edit, uint8_t busy_pumps, const char *request_id,
                               const EngineEnv &env);
  // Configuration format 1 kept one bottle capacity per pump. Each capacity
  // becomes the capacity of bottle-N feeding pump-N, only when that slot is
  // still blank and the pump has no bottle: remaining quantity unknown,
  // flagged as migrated. Idempotent; never overrides operator data.
  void migrateFormat1Capacities(const uint32_t capacity_ul[kPumpCount], const EngineEnv &env);
  const InventoryState &inventory() const { return ledger_.inventory; }
  uint8_t runningPumps() const;  // finite action pump and manual runs

  EngineStatus status(const EngineEnv &env) const;
  const LedgerState &ledger() const { return ledger_; }
  const ConfigBundle &config() const { return cfg_; }
  bool leaseCirculation() const;
  bool dosingActive() const { return active_action_id_ != 0; }
  uint32_t controlRevision() const { return control_revision_; }

private:
  struct ChannelState {
    StabilityWindow window;
    PersistenceTracker below_band;
    PersistenceTracker above_band;
    PersistenceTracker below_warn;
    PersistenceTracker above_warn;
    bool usable;
    bool have_valid;
    uint64_t last_valid_ms;
    int32_t filtered;
    uint8_t quality;
    bool fault_active;
    bool bad_active;
    uint64_t bad_since_ms;
  };

  void resetRuntime();
  void resetChannel(ChannelState *c, bool full);
  void resetDecisionWindows();
  bool channelUsable(const ChannelState &c, uint64_t now) const;
  uint8_t gateOf(const ChannelState &c) const { return &c == &ph_ ? ph_gate_ : ec_gate_; }
  bool locallyFresh(const ChannelState &c, uint64_t now) const;
  // The volume every nutrient and pH amount is scaled by, and why it cannot
  // be used right now (kLoopOk when it can).
  uint32_t solutionMl(const EngineEnv &env) const;
  uint8_t solutionBlock(const EngineEnv &env) const;
  // The reason a running session must stop on a sensor fault, or NULL.
  const char *sessionSensorFault(uint64_t now) const;
  void sensorFaultStop(const EngineEnv &env, const char *code);
  const char *sensorRefusal(uint64_t now) const;
  StabilityResult evalStability(const ChannelState &c, bool is_ph, uint64_t now) const;
  void updateChannel(ChannelState *c, const ChannelObservation &o, const Band &band);
  const Band &ecBand() const { return ec_band_; }
  void refreshChannel(ChannelState *c, bool is_ph, const EngineEnv &env);
  void checkHardBounds(const EngineEnv &env);
  void updateAlarms(const EngineEnv &env);
  void computeInhibitions(const EngineEnv &env);
  uint8_t idlePhase() const;
  bool establishingPhase() const;

  bool persist();
  void emit(const EngineEvent &e);
  EngineEvent baseEvent(uint16_t type, const EngineEnv &env) const;
  void setDecision(const char *d);
  void enterFaultHold(uint8_t reason, const EngineEnv &env, const char *code);
  void setPhase(uint8_t phase, const EngineEnv &env, uint16_t event_type, const char *code);
  void resumeInto(uint8_t phase, const EngineEnv &env);
  void requestStop(uint8_t reason);
  void clearActive();

  bool advanceSubstate(const EngineEnv &env);
  void startMix(uint8_t state, uint32_t seconds, const EngineEnv &env);
  void onSettled(const EngineEnv &env, const StabilityResult &ph, const StabilityResult &ec);
  bool requiredStable(const EngineEnv &env, StabilityResult *ph, StabilityResult *ec) const;
  bool preStepChecks(const EngineEnv &env, bool startup);

  void stepMaintenance(const EngineEnv &env);
  void decide(const EngineEnv &env);
  void continuePair(const EngineEnv &env);
  // One EC correction: the shared preferred volume for the whole reservoir,
  // divided by the phase's effective A:B ratio and scaled as a PAIR to fit
  // both bottles' bounds. Each share is then converted by its own pump's
  // calibration, so unequal flow rates cannot distort the proportion.
  bool tryStartEcPair(uint32_t total_ul, uint32_t ratio_a, uint32_t ratio_b, int32_t pre_value,
                      const EngineEnv &env);
  // Arms the loop wait of the pump that just stopped.
  void armLoopWait(uint8_t pump, const EngineEnv &env);
  // What is left of this pump's cumulative budgets and of its bottle, as one
  // per-dose ceiling the pair planner can work against.
  uint32_t remainingAllowance(uint8_t pump, const EngineEnv &env) const;
  bool reversalWindowActive(const EngineEnv &env) const;
  void refreshPhase(const EngineEnv &env);
  // Emits one event per bottle whose level actually changed. Seeded at boot
  // from stored state, so a restart is not four false alerts and a bottle that
  // went low while the node was off is still reported by the next sample.
  void reportBottleLevels(const EngineEnv &env);
  void endBatch(const EngineEnv &env, const char *code);
  LoopStatus phLoopStatus(const EngineEnv &env) const;
  LoopStatus ecLoopStatus(const EngineEnv &env) const;

  uint8_t planChecked(uint8_t pump, uint32_t amount, uint32_t *duration, const EngineEnv &env);
  void handleDoseCheck(uint8_t check, const EngineEnv &env, bool structural_hold);
  bool beginDose(uint8_t pump, uint32_t ul, uint32_t duration_ms, uint8_t kind, uint8_t stage,
                 uint32_t op_id, uint8_t into_reservoir, const char *request_id,
                 const EngineEnv &env);

  uint32_t volumeAgeS(const EngineEnv &env) const;
  bool volumeExpired(const EngineEnv &env) const;

  OperatorResult opCreateBatch(const OperatorCommand &cmd, const EngineEnv &env);
  OperatorResult opManualDose(const OperatorCommand &cmd, const EngineEnv &env);
  OperatorResult opResume(const EngineEnv &env);
  OperatorResult opRecovery(const OperatorCommand &cmd, const EngineEnv &env);
  OperatorResult opWater(const OperatorCommand &cmd, const EngineEnv &env);
  OperatorResult opSetSessionAge(const OperatorCommand &cmd, const EngineEnv &env);
  OperatorResult opStart(const OperatorCommand &cmd, const EngineEnv &env);
  OperatorResult opSetLoops(const OperatorCommand &cmd, const EngineEnv &env);
  OperatorResult opAckSensorFault(const OperatorCommand &cmd, const EngineEnv &env);
  OperatorResult opSensorMaintenance(const OperatorCommand &cmd, const EngineEnv &env);
  const char *startRefusal(const EngineEnv &env) const;
  // Elapsed milliseconds of the active session, with the basis used. Returns
  // false when the age cannot be established at all.
  bool sessionElapsedMs(const EngineEnv &env, int64_t *elapsed_ms, uint8_t *basis) const;
  // A session created without a clock adopts one the first time a usable UTC
  // appears in the SAME boot: its start is derived from the elapsed duration
  // already established, so nothing restarts.
  void adoptCalendarAnchor(const EngineEnv &env);

  ConfigBundle cfg_;
  LedgerState ledger_;
  EnginePorts *ports_;
  bool ledger_loaded_;
  bool ledger_ok_;
  uint16_t boot_seq_;
  uint32_t commissioning_missing_;

  uint8_t action_state_;
  uint64_t mix_until_ms_;
  uint32_t mix_duration_ms_;
  uint64_t settle_start_ms_;
  uint64_t last_output_off_ms_;
  uint64_t next_decision_ms_;

  uint32_t active_action_id_;
  uint8_t active_pump_;
  uint8_t active_kind_;
  uint32_t active_requested_ul_;
  bool active_started_;
  uint64_t active_sent_ms_;
  uint8_t pending_stop_reason_;

  // Active EC band, rebuilt whenever the phase target changes. EC has no fixed
  // profile band any more.
  Band ec_band_;
  int32_t ec_band_target_;
  // An operator stop (or a sensor fault) that arrives while a pump is running
  // ends the session once that pump has actually stopped and its outcome is
  // recorded, with this code.
  bool end_session_after_stop_;
  char end_session_code_[32];
  // The request id of the last accepted Départ. A retried request that arrives
  // after its own session has been ended must not start a second one.
  char last_start_request_id_[kRequestIdMax];
  uint8_t phase_index_;
  // Per-loop reason recorded by the last decision, so a blocked EC loop never
  // reports its reason on the pH loop or the other way round.
  uint8_t ph_block_;
  uint8_t ec_block_;
  bool phase_unknown_;
  bool phase_final_hold_;
  uint32_t session_day_;

  uint8_t pair_pending_;
  uint8_t pair_second_pump_;
  uint8_t pair_second_kind_;
  uint32_t pair_second_ul_;
  uint32_t pair_op_id_;
  uint32_t startup_op_id_;
  bool startup_pointer_saved_;
  uint8_t saved_stage_;
  uint8_t saved_second_;
  bool dir_saved_;
  uint8_t saved_dir_;
  uint16_t saved_dir_boot_;
  uint64_t saved_dir_mono_;

  uint8_t response_kind_;  // 0 none, 1 pH up, 2 pH down, 3 EC increment
  int32_t response_pre_value_;

  ChannelState ph_;
  ChannelState ec_;

  uint32_t alarms_;
  uint32_t latched_alarms_;
  uint32_t alarms_unacked_;
  uint64_t value_alarm_clear_since_[8];
  uint32_t inhibitions_;
  uint32_t control_revision_;
  uint8_t last_dose_check_;
  bool dose_check_reported_;
  char last_decision_[48];
  bool armed_;
  uint64_t arm_until_ms_;
  uint32_t ph_pulses_24h_;
  uint64_t feed_next_due_ms_;
  bool calendar_initialized_;
  bool interval_restart_reported_;
  bool ota_active_;
  bool ota_interrupted_action_;
  uint8_t bottle_level_[kBottleCount];

  // The PHEC instrument.
  uint64_t last_sample_ms_;  // the newest accepted frame, on the engine's clock
  uint8_t ph_gate_;
  uint8_t ec_gate_;
  uint8_t link_;
  uint8_t measurement_;
  bool sensor_fault_latched_;
  char sensor_fault_code_[32];
  uint8_t sensor_maint_;
  uint32_t sensor_faults_;
};

}  // namespace hc
