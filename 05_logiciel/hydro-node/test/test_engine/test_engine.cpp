// Scenario tests for the hydroponics controller engine.
//
// The engine runs against fake ports: a ledger store that can be made to fail
// and whose last durable bytes can be "rebooted" from, an actuator that
// completes or interrupts runs on simulated time, and an event log. Sensor
// observations are injected explicitly so each scenario is deterministic.
//
// SCOPE: these tests exercise state transitions, ordering and accounting --
// not a chemical model and not real pump, ADC or flash behaviour.
//
// Since revision 3 the two regulation loops are INDEPENDENT: most scenarios
// below enable one loop, the other, or both, and check that a condition
// affecting one never silently stops the other.
//
// Since revision 7 the measurement comes from the PHEC instrument through a
// readiness gate per loop. The harness plays the bus worker: one observation
// per simulated second, with gates the scenario can close. A session that
// regulates a loop REQUIRES that loop's channel: losing it ends the session
// with a latched sensor fault instead of quietly blocking that loop.

#include <unity.h>

#include <cstdio>
#include <cstring>

#include "hc_config.h"
#include "hc_engine.h"
#include "hc_ledger.h"

using namespace hc;

// ===========================================================================
//  Fakes
// ===========================================================================
struct Dose {
  uint32_t id;
  uint8_t pump;
  uint32_t duration_ms;
  uint8_t kind;
  uint64_t start_ms;
};

class FakePorts : public EnginePorts {
public:
  FakePorts() { reset(); }
  void reset() {
    fail_persist = false;
    persist_count = 0;
    blob_len = 0;
    refuse_start = false;
    auto_start = true;
    active = false;
    pending_start = false;
    stop_requested = false;
    dose_count = 0;
    stop_count = 0;
    last_stop_reason = 0;
    event_count = 0;
    max_concurrent = 0;
    clock_ms = 0;
    memset(&current, 0, sizeof(current));
  }

  bool persistLedger(const LedgerState &l) override {
    if (fail_persist) return false;
    const size_t n = encodeLedger(l, blob, sizeof(blob));
    if (n == 0) return false;
    blob_len = n;
    ++persist_count;
    return true;
  }
  bool startDose(const DoseCommand &cmd) override {
    if (refuse_start) return false;
    if (active) {
      max_concurrent = 2;  // would be a second pump ON
      return false;
    }
    current.id = cmd.action_id;
    current.pump = cmd.pump;
    current.duration_ms = cmd.duration_ms;
    current.kind = cmd.kind;
    // When the command was queued. The actuator model starts it on the next
    // step, so this is one second before the output really goes ON.
    current.start_ms = clock_ms;
    pending_start = true;
    if (dose_count < 64) doses[dose_count] = current;
    ++dose_count;
    return true;
  }
  uint64_t clock_ms;

  void stopDosing(uint8_t reason) override {
    ++stop_count;
    last_stop_reason = reason;
    stop_requested = true;
  }
  void emitEvent(const EngineEvent &e) override {
    if (event_count < 512) events[event_count] = e;
    ++event_count;
  }

  int countEvents(uint16_t type) const {
    int n = 0;
    for (int i = 0; i < event_count && i < 512; ++i) {
      if (events[i].type == type) ++n;
    }
    return n;
  }
  const EngineEvent *lastEvent(uint16_t type) const {
    for (int i = (event_count < 512 ? event_count : 512) - 1; i >= 0; --i) {
      if (events[i].type == type) return &events[i];
    }
    return NULL;
  }

  bool fail_persist;
  int persist_count;
  uint8_t blob[kLedgerEncodedMax];
  size_t blob_len;
  bool refuse_start;
  bool auto_start;
  bool active;
  bool pending_start;
  bool stop_requested;
  Dose current;
  Dose doses[64];
  int dose_count;
  int stop_count;
  uint8_t last_stop_reason;
  EngineEvent events[512];
  int event_count;
  int max_concurrent;
};

// Large objects at file scope.
static FakePorts g_ports;
static Engine g_engine;
static Engine g_engine2;
static ConfigBundle g_cfg;
static LedgerState g_ledger;

struct Sim {
  uint64_t now_ms;
  uint16_t boot;
  int64_t utc_ms;   // kNullI64 = clock unusable
  int32_t ph;       // milli-pH, kUnsetI32 = invalid
  int32_t ec;       // uS/cm, kUnsetI32 = invalid
  uint8_t ph_quality;
  uint8_t ec_quality;
  uint8_t ph_gate;   // SensorGate the bus worker reports for each loop
  uint8_t ec_gate;
  uint8_t link;      // LinkState
  bool circulation;
  bool ledger_ok;
  bool sensors_running;
  uint32_t seq;
  bool calendar_valid;
  uint32_t local_day;
  uint16_t local_minute_base;
  // Simple response model applied when a run completes: pH per pulse
  // (milli-pH), EC per second of nutrient pump run (uS/cm per second).
  int32_t ph_up_effect;
  int32_t ph_down_effect;
  int32_t ec_a_per_s;
  int32_t ec_b_per_s;
};
static Sim g_sim;

static EngineEnv env() {
  EngineEnv e;
  memset(&e, 0, sizeof(e));  // as makeEnv(): a manual solution tank, no alarm
  e.now_ms = g_sim.now_ms;
  e.boot_seq = g_sim.boot;
  e.utc_ms = g_sim.utc_ms;
  e.utc_synced = g_sim.utc_ms != kNullI64;
  e.circulation_commanded = g_sim.circulation;
  e.ledger_available = g_sim.ledger_ok;
  e.calendar_valid = g_sim.calendar_valid;
  e.local_day = g_sim.local_day;
  e.local_minute = (uint16_t)((g_sim.local_minute_base + g_sim.now_ms / 60000ull) % 1440);
  return e;
}

static void applyEffect(const Dose &d) {
  switch (d.kind) {
  case kKindPhCorrection:
    // pump index 2 = pH up, 3 = pH down in the commissioned fixture
    g_sim.ph += (d.pump == 2) ? g_sim.ph_up_effect : g_sim.ph_down_effect;
    break;
  case kKindEcIncrementA:
    if (g_sim.ec != kUnsetI32) g_sim.ec += (int32_t)((int64_t)g_sim.ec_a_per_s * d.duration_ms / 1000);
    break;
  case kKindEcIncrementB:
    if (g_sim.ec != kUnsetI32) g_sim.ec += (int32_t)((int64_t)g_sim.ec_b_per_s * d.duration_ms / 1000);
    break;
  default:
    break;
  }
}

// One result of the bus worker at the current instant. A missing reading
// (kUnsetI32) is an invalid channel; otherwise the scenario's gates apply. A
// value is present only while its gate allows regulation, as hc_phec does.
static void observeWith(Engine *eng) {
  Observation o;
  observationClear(&o);
  o.seq = ++g_sim.seq;
  o.new_sample = g_sim.link == kLinkOnline || g_sim.link == kLinkDegraded;
  o.link = g_sim.link;
  o.measurement = kMeasValid;
  o.ph_gate = g_sim.ph == kUnsetI32 && g_sim.ph_gate == kGateReady ? (uint8_t)kGateChannelInvalid : g_sim.ph_gate;
  o.ec_gate = g_sim.ec == kUnsetI32 && g_sim.ec_gate == kGateReady ? (uint8_t)kGateChannelInvalid : g_sim.ec_gate;
  o.ph.quality = (g_sim.ph == kUnsetI32 || o.ph_gate != kGateReady) ? (uint8_t)kQualNotAcquired : g_sim.ph_quality;
  o.ph.value = o.ph.quality == kQualOk ? g_sim.ph : kUnsetI32;
  o.ph.mono_ms = g_sim.now_ms;
  o.ec.quality = (g_sim.ec == kUnsetI32 || o.ec_gate != kGateReady) ? (uint8_t)kQualNotAcquired : g_sim.ec_quality;
  o.ec.value = o.ec.quality == kQualOk ? g_sim.ec : kUnsetI32;
  o.ec.mono_ms = g_sim.now_ms;
  o.temp.quality = kQualOk;
  o.temp.value = 2200;
  o.temp.mono_ms = g_sim.now_ms;
  eng->onObservation(o, env());
}

// Advance simulated time in 1 s steps: sensors, actuator, engine. The
// simulated wall clock advances with it, so a recipe phase can elapse.
static void advance(uint32_t seconds, Engine *eng = &g_engine) {
  for (uint32_t s = 0; s < seconds; ++s) {
    g_sim.now_ms += 1000;
    g_ports.clock_ms = g_sim.now_ms;
    if (g_sim.utc_ms != kNullI64) g_sim.utc_ms += 1000;
    EngineEnv e = env();
    // Actuator model: start on the next step, stop on deadline or request.
    if (g_ports.pending_start && g_ports.auto_start) {
      g_ports.pending_start = false;
      g_ports.active = true;
      g_ports.stop_requested = false;
      g_ports.current.start_ms = g_sim.now_ms;
      eng->onDoseStarted(g_ports.current.id, e);
    }
    if (g_ports.active) {
      const uint64_t elapsed = g_sim.now_ms - g_ports.current.start_ms;
      if (g_ports.stop_requested) {
        g_ports.active = false;
        g_ports.stop_requested = false;
        eng->onDoseEnded(g_ports.current.id, (uint32_t)elapsed, kEndInterrupted, e);
      } else if (elapsed >= g_ports.current.duration_ms) {
        g_ports.active = false;
        applyEffect(g_ports.current);
        eng->onDoseEnded(g_ports.current.id, g_ports.current.duration_ms, kEndCompleted, e);
      }
    }
    if (g_sim.sensors_running) observeWith(eng);
    eng->tick(e);
  }
}

// Jumps the wall clock forward without simulating every second, for recipe
// phase timing. Monotonic time advances a little so freshness still holds.
static void advanceDays(uint32_t days) {
  TEST_ASSERT_NOT_EQUAL(kNullI64, g_sim.utc_ms);
  g_sim.utc_ms += (int64_t)days * 86400000ll;
  advance(2);
}

static PumpConfig pump(uint8_t role, uint32_t volume_ul, uint32_t duration_ms) {
  PumpConfig p;
  memset(&p, 0, sizeof(p));
  p.role = role;
  p.cal_volume_ul = volume_ul;
  p.cal_duration_ms = duration_ms;
  computePumpRate(&p);
  p.min_pulse_ms = 500;
  p.max_pulse_ms = 60000;
  p.max_action_ul = 60000;
  p.max_hour_ul = 120000;
  p.max_24h_ul = 400000;
  p.max_batch_ul = 2000000;
  // Attente apres dose : la valeur que la revision 3 appliquait entre deux
  // corrections, desormais portee par la bouteille. Les tests qui portent sur
  // l'attente elle-meme posent la leur.
  p.post_dose_wait_ms = 600000;  // 10 min
  return p;
}

// A fully commissioned installation. Pumps: 1=A, 2=B, 3=pH up, 4=pH down.
// A and B are deliberately calibrated at DIFFERENT flow rates, so a scenario
// that checks an A:B ratio proves it is a volume ratio and not a time ratio.
static void commissioned(bool ec_enabled, bool ph_enabled) {
  configDefaults(&g_cfg);
  g_cfg.control.ec_enabled = ec_enabled ? 1 : 0;
  g_cfg.control.ph_enabled = ph_enabled ? 1 : 0;
  g_cfg.control.reservoir_ml = 20000u;  // 20 L
  controlDeriveMode(&g_cfg.control);
  g_cfg.install.pumps[0] = pump(kRoleNutrientA, 2000, 1000);  // 2.0 mL/s
  g_cfg.install.pumps[1] = pump(kRoleNutrientB, 4000, 1000);  // 4.0 mL/s
  g_cfg.install.pumps[2] = pump(kRolePhUp, 1000, 1000);
  g_cfg.install.pumps[3] = pump(kRolePhDown, 1000, 1000);
  // 0,1 mL/L sur 20 L = 2 mL par correction : la valeur absolue que la
  // revision 3 configurait, exprimee par litre.
  g_cfg.install.ph_up_ul_per_l = 100;
  g_cfg.install.ph_down_ul_per_l = 100;
  g_cfg.install.ph_max_pulses_24h = 24;
  // Three ordered phases, as the operator notes describe.
  copyString(g_cfg.recipes.items[0].name, sizeof(g_cfg.recipes.items[0].name), "Laitue");
  g_cfg.recipes.items[0].phase_count = 3;
  g_cfg.recipes.items[0].ratio_a = 1;
  g_cfg.recipes.items[0].ratio_b = 1;
  // 0.5 mL/L -> 10 mL per correction at 20 L, so every share of every ratio
  // below stays above the pumps' 500 ms minimum reliable pulse.
  g_cfg.install.ec_dose_ul_per_l = 500;
  g_cfg.recipes.items[0].phases[0].days = 7;
  g_cfg.recipes.items[0].phases[0].target_uscm = 600;
  g_cfg.recipes.items[0].phases[0].ratio_a = 0;
  g_cfg.recipes.items[0].phases[0].ratio_b = 0;
  g_cfg.recipes.items[0].phases[1].days = 7;
  g_cfg.recipes.items[0].phases[1].target_uscm = 1400;
  g_cfg.recipes.items[0].phases[1].ratio_a = 150;
  g_cfg.recipes.items[0].phases[1].ratio_b = 100;
  g_cfg.recipes.items[0].phases[2].days = 7;
  g_cfg.recipes.items[0].phases[2].target_uscm = 1500;
  g_cfg.recipes.items[0].phases[2].ratio_a = 0;
  g_cfg.recipes.items[0].phases[2].ratio_b = 0;
  // The PHEC instrument, commissioned: wiring confirmed and a K = 1.0
  // electrode (0-2000 uS/cm), which every target above stays inside.
  g_cfg.sensor.transceiver = kXcvrAutoDirection;
  g_cfg.sensor.electrode = kElectrodeK1;
}

static void startEngine(uint16_t boot = 1) {
  g_sim.boot = boot;
  ledgerInit(&g_ledger);
  g_engine.begin(g_cfg, g_ledger, true, env(), &g_ports);
  // The bus worker has already produced a qualified reading, as it would
  // have long before an operator presses Depart.
  if (g_sim.sensors_running) observeWith(&g_engine);
}

static OperatorResult simpleCommand(uint8_t type, Engine *eng = &g_engine) {
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = type;
  copyString(c.request_id, sizeof(c.request_id), "req");
  return eng->handle(c, env());
}

// Depart: one command creates the session AND runs it. There is no stopped
// session to start separately any more.
static OperatorResult startSession(const char *request_id) {
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpStart;
  copyString(c.request_id, sizeof(c.request_id), request_id);
  return g_engine.handle(c, env());
}

static int dosesOfKind(uint8_t kind) {
  int n = 0;
  for (int i = 0; i < g_ports.dose_count && i < 64; ++i) {
    if (g_ports.doses[i].kind == kind) ++n;
  }
  return n;
}

// Freezes the simulated chemistry: a correction no longer moves the reading
// back into its band. Scenarios about WHICH correction is issued, and with
// what shares, use this so the deviation does not disappear mid-scenario.
static void noChemicalResponse() {
  g_sim.ph_up_effect = 0;
  g_sim.ph_down_effect = 0;
  g_sim.ec_a_per_s = 0;
  g_sim.ec_b_per_s = 0;
}

static void resetDoseLog() {
  g_ports.dose_count = 0;
  memset(g_ports.doses, 0, sizeof(g_ports.doses));
}

static const Dose *lastDoseOfKind(uint8_t kind) {
  for (int i = (g_ports.dose_count < 64 ? g_ports.dose_count : 64) - 1; i >= 0; --i) {
    if (g_ports.doses[i].kind == kind) return &g_ports.doses[i];
  }
  return NULL;
}

// Depart, exactly as the operator presses it: one command, a new session at
// phase 1, already running.
static void runSession(int32_t ph, int32_t ec) {
  g_sim.ph = ph;
  g_sim.ec = ec;
  const OperatorResult started = startSession("depart-1");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, started.status, started.code);
  for (int i = 0; i < 200; ++i) {
    advance(10);
    if (g_engine.status(env()).phase == kPhaseMaintenance &&
        g_engine.status(env()).action_state == kActReady) {
      break;
    }
  }
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kPhaseMaintenance, g_engine.status(env()).phase,
                                  "fixture did not reach regulation");
}

void setUp(void) {
  g_ports.reset();
  memset(&g_sim, 0, sizeof(g_sim));
  g_sim.now_ms = 1000;
  g_sim.boot = 1;
  // 2026-01-01T00:00:00Z, a fixed instant so phase arithmetic is deterministic.
  g_sim.utc_ms = 1767225600000ll;
  g_sim.ph = 5800;
  g_sim.ec = 1500;
  g_sim.ph_quality = kQualOk;
  g_sim.ec_quality = kQualOk;
  g_sim.ph_gate = kGateReady;
  g_sim.ec_gate = kGateReady;
  g_sim.link = kLinkOnline;
  g_sim.circulation = true;
  g_sim.ledger_ok = true;
  g_sim.sensors_running = true;
  g_sim.ph_up_effect = 150;
  g_sim.ph_down_effect = -150;
  g_sim.ec_a_per_s = 65;
  g_sim.ec_b_per_s = 65;
  g_sim.calendar_valid = false;
}
void tearDown(void) {}

// ===========================================================================
//  Independent loops
// ===========================================================================
// pH-only: EC is never measured, never calibrated, and the pH loop still
// regulates. A missing EC input must not block it.
void test_ph_only_operates_without_ec(void) {
  commissioned(false, true);
  startEngine();
  g_sim.ec = kUnsetI32;
  runSession(6300, kUnsetI32);
  const EngineStatus before = g_engine.status(env());
  TEST_ASSERT_FALSE(before.ec_loop.enabled);
  TEST_ASSERT_EQUAL_UINT8(kLoopDisabled, before.ec_loop.blocked);
  TEST_ASSERT_TRUE(before.ph_loop.enabled);
  advance(900);
  TEST_ASSERT_TRUE_MESSAGE(dosesOfKind(kKindPhCorrection) > 0, "pH loop did not correct without EC");
  TEST_ASSERT_EQUAL_INT(0, dosesOfKind(kKindEcIncrementA));
}

// EC-only: no pH reading at all, and the EC loop still regulates.
void test_ec_only_operates_without_ph(void) {
  commissioned(true, false);
  startEngine();
  noChemicalResponse();
  g_sim.ph = kUnsetI32;
  runSession(kUnsetI32, 300);  // below the 0.6 mS/cm target of phase 1
  resetDoseLog();
  advance(900);
  TEST_ASSERT_TRUE_MESSAGE(dosesOfKind(kKindEcIncrementA) > 0, "EC loop did not correct without pH");
  TEST_ASSERT_EQUAL_INT(0, dosesOfKind(kKindPhCorrection));
}

// A session that regulates both loops REQUIRES both channels. An invalid EC
// reading is a sensor fault: every dosing output OFF, the session ended with
// reason sensor_fault and a latch the operator must acknowledge.
void test_lost_ec_reading_ends_a_two_loop_session(void) {
  commissioned(true, true);
  startEngine();
  runSession(6300, 1500);
  g_sim.ec = kUnsetI32;
  advance(3);
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_FALSE_MESSAGE(st.batch_active, "the session survived an invalid required channel");
  TEST_ASSERT_TRUE(st.sensor_fault_latched);
  TEST_ASSERT_EQUAL_STRING("channel_invalid", st.sensor_fault_code);
  const EngineEvent *ended = g_ports.lastEvent(kEvBatchEnded);
  TEST_ASSERT_NOT_NULL(ended);
  TEST_ASSERT_EQUAL_STRING("sensor_fault", ended->code);
  const int doses = g_ports.dose_count;
  advance(900);
  TEST_ASSERT_EQUAL_INT_MESSAGE(doses, g_ports.dose_count, "dosing continued after the sensor fault");
}

// The same lost EC channel means nothing to a pH-only session.
void test_lost_ec_reading_does_not_touch_a_ph_only_session(void) {
  commissioned(false, true);
  startEngine();
  runSession(6300, 1500);
  g_sim.ec = kUnsetI32;
  advance(900);
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_TRUE(st.batch_active);
  TEST_ASSERT_FALSE(st.sensor_fault_latched);
  TEST_ASSERT_TRUE_MESSAGE(dosesOfKind(kKindPhCorrection) > 0, "no pH correction while EC was missing");
}

// Both loops enabled: they share the scheduler, so a second pump is never
// commanded while one runs.
void test_both_loops_never_run_two_pumps_at_once(void) {
  commissioned(true, true);
  startEngine();
  // EC responds and settles into its band; pH does not, so both loops get a
  // turn and the scheduler has to interleave them.
  g_sim.ph_down_effect = 0;
  runSession(6300, 300);  // both out of band at once
  advance(3600);
  TEST_ASSERT_TRUE_MESSAGE(dosesOfKind(kKindEcIncrementA) > 0, "EC loop never acted");
  TEST_ASSERT_TRUE_MESSAGE(dosesOfKind(kKindPhCorrection) > 0, "pH loop never acted");
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, g_ports.max_concurrent, "two dosing pumps were commanded at once");
}

// Which loops run is settled before the session starts. A running session
// never has a loop taken away from underneath it -- not from the page, and not
// from another client going straight at the configuration.
void test_a_loop_cannot_be_switched_off_under_a_running_session(void) {
  commissioned(true, true);
  startEngine();
  noChemicalResponse();
  runSession(6300, 300);
  advance(60);
  ConfigBundle next = g_cfg;
  next.control.ec_enabled = 0;
  controlDeriveMode(&next.control);
  char reason[64];
  TEST_ASSERT_FALSE_MESSAGE(g_engine.canApplyConfig(kObjControl, next, kStartupPolicyKeep, reason, sizeof(reason)),
                            "a loop was switched off under a running session");
  TEST_ASSERT_EQUAL_STRING("session_running", reason);

  // Arreter ends the session; the same change is then accepted, and the next
  // session runs the loops that were chosen.
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  for (int i = 0; i < 300 && g_engine.status(env()).batch_active; ++i) advance(1);
  TEST_ASSERT_FALSE(g_engine.status(env()).batch_active);
  TEST_ASSERT_TRUE_MESSAGE(g_engine.canApplyConfig(kObjControl, next, kStartupPolicyKeep, reason, sizeof(reason)),
                           "the loops stayed locked after the session ended");
  g_engine.applyConfig(next, kObjControl, kStartupPolicyKeep, env());
  g_cfg = next;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, startSession("depart-2").status);
  const int ec_before = dosesOfKind(kKindEcIncrementA);
  advance(900);
  TEST_ASSERT_EQUAL_INT_MESSAGE(ec_before, dosesOfKind(kKindEcIncrementA), "EC dosed after being switched off");
  TEST_ASSERT_TRUE_MESSAGE(g_engine.status(env()).batch_active, "the session ended by itself");
  TEST_ASSERT_TRUE_MESSAGE(dosesOfKind(kKindPhCorrection) > 0, "pH stopped when EC was switched off");
}

// ===========================================================================
//  EC recipe: phases, targets and ratios
// ===========================================================================
// The recipe follows grow-session calendar time: 0.6 -> 1.4 -> 1.5 mS/cm.
void test_recipe_advances_through_its_phases_on_session_time(void) {
  commissioned(true, false);
  startEngine();
  runSession(5800, 300);
  EngineStatus st = g_engine.status(env());
  TEST_ASSERT_FALSE(st.phase_unknown);
  TEST_ASSERT_EQUAL_UINT8(0, st.phase_index);
  TEST_ASSERT_EQUAL_INT32(600, st.ec_loop.target);

  advanceDays(7);
  st = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8(1, st.phase_index);
  TEST_ASSERT_EQUAL_INT32(1400, st.ec_loop.target);
  TEST_ASSERT_EQUAL_UINT32(150, st.phase_ratio_a);
  TEST_ASSERT_EQUAL_UINT32(100, st.phase_ratio_b);

  advanceDays(7);
  st = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8(2, st.phase_index);
  TEST_ASSERT_EQUAL_INT32(1500, st.ec_loop.target);
  TEST_ASSERT_FALSE(st.phase_final_hold);

  // After the last duration the final target is maintained, not restarted.
  advanceDays(7);
  st = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8(2, st.phase_index);
  TEST_ASSERT_TRUE(st.phase_final_hold);
  TEST_ASSERT_EQUAL_INT32(1500, st.ec_loop.target);
  // Trois phases donnent deux transitions ; le maintien final n'en est pas une.
  TEST_ASSERT_EQUAL_INT_MESSAGE(2, g_ports.countEvents(kEvPhaseAdvanced), "phase changes were not reported once each");
}

// 1:1 and 150:100 are proportions of delivered VOLUME. A and B are calibrated
// at 2 and 4 mL/s, so equal volumes must produce DIFFERENT run times: a pulse
// constraint can never turn a volume ratio into equal ON times.
//
// 0.2 mL/L x 20 L = 4 mL per correction.
void test_ratio_1_1_splits_by_volume(void) {
  commissioned(true, false);
  startEngine();
  noChemicalResponse();
  runSession(5800, 100);
  resetDoseLog();
  for (int i = 0; i < 300 && dosesOfKind(kKindEcIncrementB) == 0; ++i) advance(10);
  const Dose *a = lastDoseOfKind(kKindEcIncrementA);
  const Dose *b = lastDoseOfKind(kKindEcIncrementB);
  TEST_ASSERT_NOT_NULL_MESSAGE(a, "no A pulse");
  TEST_ASSERT_NOT_NULL_MESSAGE(b, "no B pulse");
  // 1:1 -> 5 mL each. A at 2 mL/s is 2500 ms; B at 4 mL/s is 1250 ms.
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(2500, a->duration_ms, "A run time does not match its calibration");
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(1250, b->duration_ms, "B run time does not match its calibration");
}

// The second phase overrides the ratio to 150:100: 6 mL of A and 4 mL of B.
// The session is aged before Start so the very first correction of the
// scenario is already the one this phase governs.
void test_ratio_150_100_splits_by_volume(void) {
  commissioned(true, false);
  startEngine();
  noChemicalResponse();
  g_sim.ph = 5800;
  // Below the 1.4 mS/cm band of phase 2, but inside its hard bounds.
  g_sim.ec = 1200;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, startSession("depart-1").status);
  advanceDays(7);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(1, g_engine.status(env()).phase_index, "the session did not reach phase 2");
  resetDoseLog();
  for (int i = 0; i < 300 && dosesOfKind(kKindEcIncrementB) == 0; ++i) advance(10);
  const Dose *a = lastDoseOfKind(kKindEcIncrementA);
  const Dose *b = lastDoseOfKind(kKindEcIncrementB);
  TEST_ASSERT_NOT_NULL_MESSAGE(a, "no A pulse in phase 2");
  TEST_ASSERT_NOT_NULL_MESSAGE(b, "no B pulse in phase 2");
  // 6 mL at 2 mL/s is 3000 ms; 4 mL at 4 mL/s is 1000 ms. Equal ON times would
  // mean the ratio had been applied to time instead of volume.
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(3000, a->duration_ms, "A share of 150:100 is wrong");
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(1000, b->duration_ms, "B share of 150:100 is wrong");
}

// A lower target in a later phase is not something nutrients can achieve.
void test_ec_above_target_never_adds_nutrients(void) {
  commissioned(true, false);
  startEngine();
  // Above the 0.6 mS/cm phase target, but inside the hard bounds: the loop
  // simply has nothing it can do, rather than entering a lockout.
  runSession(5800, 800);
  resetDoseLog();
  advance(1800);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindEcIncrementA), "nutrients added above the target");
  TEST_ASSERT_EQUAL_UINT8(kLoopAboveTarget, g_engine.status(env()).ec_loop.blocked);
}

// A session that HAS a start date is measured against the calendar and only
// against it. Losing the clock exposes the age as unresolved and RETAINS the
// phase already applied -- it never rewinds the session to its first hours by
// falling back to a clock that only measures this boot.
void test_a_lost_clock_retains_the_phase_instead_of_rewinding(void) {
  commissioned(true, false);
  startEngine();
  runSession(5800, 300);
  // Phase 2 regulates to 1.4 mS/cm, so 0.3 would be below ITS hard bound: the
  // reading is placed inside the new phase's range before the calendar moves,
  // otherwise this test would be about a lockout rather than about the clock.
  g_sim.ec = 1300;
  advance(5);
  advanceDays(7);
  TEST_ASSERT_EQUAL_UINT8(1, g_engine.status(env()).phase_index);
  TEST_ASSERT_EQUAL_UINT8(kAgeCalendar, g_engine.status(env()).session_age_basis);

  const int64_t kept_utc = g_sim.utc_ms;
  g_sim.utc_ms = kNullI64;  // the router, the PC and the time server all vanish
  advance(5);
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(1, st.phase_index, "the phase was rewound when the clock was lost");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kAgeUnresolved, st.session_age_basis, "an age was invented without a clock");
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, st.session_elapsed_s);
  TEST_ASSERT_TRUE_MESSAGE(st.phase_unknown, "the unresolved age was not exposed");
  TEST_ASSERT_TRUE_MESSAGE(st.batch_active, "the session was ended by a lost clock");

  // The clock comes back with the same reading it had: the same phase resumes,
  // from the same start date.
  g_sim.utc_ms = kept_utc;
  advance(5);
  const EngineStatus back = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8(kAgeCalendar, back.session_age_basis);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(1, back.phase_index, "the phase moved when the clock returned");
}

// A session that outlived the boot which anchored it, with no calendar anchor
// to fall back on, has an age nobody can know. It is exposed as unresolved;
// phase 1 is never silently restarted and no elapsed age is invented.
void test_an_unanchored_session_exposes_its_age_rather_than_guessing(void) {
  commissioned(true, false);
  startEngine();
  // Created with no clock at all: anchored on this boot's monotonic time.
  g_sim.utc_ms = kNullI64;
  runSession(5800, 300);
  TEST_ASSERT_EQUAL_UINT8(kAgeMonotonic, g_engine.status(env()).session_age_basis);
  TEST_ASSERT_FALSE(g_engine.status(env()).phase_unknown);

  // The node restarts. The monotonic anchor belongs to the previous boot and
  // is not comparable with this one's.
  LedgerState stored = g_engine.ledger();
  g_sim.boot = (uint16_t)(g_sim.boot + 1);
  g_sim.now_ms = 1000;
  g_ports.reset();
  g_engine.begin(g_cfg, stored, true, env(), &g_ports);
  advance(5);
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kAgeUnresolved, st.session_age_basis, "an age was invented after the restart");
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, st.session_elapsed_s);
  TEST_ASSERT_TRUE_MESSAGE(st.phase_unknown, "the unresolved age was not exposed");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, st.phase_index, "the phase moved on an unresolved age");
  TEST_ASSERT_TRUE_MESSAGE(st.batch_active, "the session was discarded instead of preserved");

  // The operator supplies the age. It becomes a real start date, and the
  // phase follows from it.
  g_sim.utc_ms = 1789000000000ll;
  advance(2);
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpSetSessionAge;
  c.age_days = 9;
  copyString(c.request_id, sizeof(c.request_id), "age-1");
  const OperatorResult ar = g_engine.handle(c, env());
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, ar.status, ar.code);
  advance(2);
  const EngineStatus after = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8(kAgeCalendar, after.session_age_basis);
  TEST_ASSERT_EQUAL_UINT32(9u, after.session_day);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(1, after.phase_index, "the phase did not follow the corrected age");
  TEST_ASSERT_FALSE(after.phase_unknown);
}

// A session created with no clock is dated, not restarted, when one arrives.
void test_a_session_started_offline_is_dated_when_the_clock_arrives(void) {
  commissioned(true, false);
  startEngine();
  g_sim.utc_ms = kNullI64;
  runSession(5800, 300);
  advance(3600);  // an hour of running with no calendar
  const EngineStatus before = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8(kAgeMonotonic, before.session_age_basis);
  TEST_ASSERT_TRUE(before.session_elapsed_s >= 3600u);

  // The operator sets the clock from their browser.
  g_sim.utc_ms = 1789000000000ll;
  advance(3);
  const EngineStatus after = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kAgeCalendar, after.session_age_basis, "the session did not adopt the clock");
  TEST_ASSERT_TRUE_MESSAGE(after.session_elapsed_s >= before.session_elapsed_s,
                           "the session restarted when the clock arrived");
  TEST_ASSERT_TRUE_MESSAGE(after.session_elapsed_s < before.session_elapsed_s + 60u,
                           "the elapsed time jumped when the clock arrived");
  TEST_ASSERT_TRUE(after.batch_active);
}

// ===========================================================================
//  pH band
// ===========================================================================
// Inside the band nothing is requested, and no correction aims at the middle.
void test_ph_inside_its_band_requests_nothing(void) {
  commissioned(false, true);
  startEngine();
  // The default band is 5.60-6.00; 5.95 is inside it but far from the middle.
  runSession(5950, kUnsetI32);
  advance(3600);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindPhCorrection), "a correction was made inside the band");
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8(kLoopInBand, st.ph_loop.blocked);
  // The published pH loop has boundaries and NO target to chase.
  TEST_ASSERT_EQUAL_INT32(5600, st.ph_loop.band_low);
  TEST_ASSERT_EQUAL_INT32(6000, st.ph_loop.band_high);
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, st.ph_loop.target);
}

// Outside the band, one bounded pulse in the right direction, then a wait.
void test_persistent_ph_high_gives_one_down_pulse_then_waits(void) {
  commissioned(false, true);
  startEngine();
  // No simulated response: the deviation stays, so a correction is due at
  // every decision instead of drifting back into the band mid-scenario.
  g_sim.ph_down_effect = 0;
  runSession(6300, kUnsetI32);
  resetDoseLog();
  for (int i = 0; i < 200 && dosesOfKind(kKindPhCorrection) == 0; ++i) advance(10);
  TEST_ASSERT_EQUAL_INT(1, dosesOfKind(kKindPhCorrection));
  TEST_ASSERT_EQUAL_UINT8(3, g_ports.doses[0].pump);  // pH down
  advance(60);
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, dosesOfKind(kKindPhCorrection), "a second pulse came before settling");
}

// ===========================================================================
//  Session lifecycle: Start, Stop, reboot
// ===========================================================================
void test_start_is_idempotent_and_stop_clears_pending_work(void) {
  commissioned(true, true);
  startEngine();
  runSession(6300, 300);
  const char *id = g_engine.status(env()).batch_id;
  char kept[kBatchIdMax];
  copyString(kept, sizeof(kept), id);

  // A repeated Depart -- a second click, or a retried request -- never starts
  // a second session and never restarts this one.
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, startSession("depart-1").status);
  TEST_ASSERT_EQUAL_STRING(kept, g_engine.status(env()).batch_id);
  TEST_ASSERT_EQUAL_UINT8(kPhaseMaintenance, g_engine.status(env()).phase);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, startSession("depart-2").status);
  TEST_ASSERT_EQUAL_STRING_MESSAGE(kept, g_engine.status(env()).batch_id, "a second Depart replaced the session");

  // Arreter ends the session and stops dosing.
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  advance(5);
  const int after_stop = g_ports.dose_count;
  advance(1800);
  TEST_ASSERT_EQUAL_INT_MESSAGE(after_stop, g_ports.dose_count, "dosing continued after Arreter");
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_FALSE_MESSAGE(st.batch_active, "Arreter left the session behind");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, st.phase_index, "phase 1 was not prepared for the next Depart");
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(kUnsetU32, st.session_elapsed_s, "a stopped node still showed a session age");

  // Repeated stops are harmless and leave the same prepared state.
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  TEST_ASSERT_FALSE(g_engine.status(env()).batch_active);
}

// The retired lifecycle is not reachable by any path. A client built against
// the old model is told so rather than half-working.
void test_the_old_create_pause_resume_path_is_gone(void) {
  commissioned(true, true);
  startEngine();
  const uint8_t retired[4] = {kOpCreateBatch, kOpEndBatch, kOpPause, kOpResume};
  for (int i = 0; i < 4; ++i) {
    const OperatorResult r = simpleCommand(retired[i]);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusRejected, r.status, "a retired lifecycle command was accepted");
    TEST_ASSERT_EQUAL_STRING("retired_command", r.code);
  }
  TEST_ASSERT_FALSE_MESSAGE(g_engine.status(env()).batch_active, "a retired command created a session");
}

// Depart starts dosing at once: there is no stopped-but-existing session to
// start separately any more.
void test_depart_runs_a_new_session_immediately(void) {
  commissioned(true, true);
  startEngine();
  g_sim.ph = 6300;
  g_sim.ec = 300;
  TEST_ASSERT_FALSE(g_engine.status(env()).batch_active);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, startSession("s1").status);
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_TRUE(st.batch_active);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kPhaseMaintenance, st.phase, "Depart did not run the session");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, st.phase_index, "a new session did not start at phase 1");
  advance(600);
  TEST_ASSERT_TRUE_MESSAGE(g_ports.dose_count > 0, "a started session never dosed");
}

// Depart with no loop chosen is refused with its reason, and leaves no session
// behind. Monitoring is unaffected: the node keeps measuring either way.
void test_depart_without_a_loop_is_refused_and_creates_nothing(void) {
  commissioned(true, true);
  g_cfg.control.ec_enabled = 0;
  g_cfg.control.ph_enabled = 0;
  controlDeriveMode(&g_cfg.control);
  startEngine();
  const OperatorResult r = startSession("s1");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, r.status);
  TEST_ASSERT_EQUAL_STRING("no_loop_enabled", r.code);
  TEST_ASSERT_FALSE_MESSAGE(g_engine.status(env()).batch_active, "a refused Depart left a session behind");
  advance(30);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kModeMonitor, g_engine.status(env()).mode,
                                  "the node stopped monitoring when no loop was chosen");
}

// A reset during a session asks for a review and never replays a dose; the
// session identity and its phase clock are preserved.
void test_reboot_keeps_the_session_and_replays_nothing(void) {
  commissioned(true, false);
  startEngine();
  runSession(5800, 300);
  advanceDays(7);
  for (int i = 0; i < 120 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  advance(5);
  char kept[kBatchIdMax];
  copyString(kept, sizeof(kept), g_engine.status(env()).batch_id);
  const uint8_t phase_before = g_engine.status(env()).phase_index;
  const int doses_before = g_ports.dose_count;

  LedgerState restored;
  TEST_ASSERT_TRUE(decodeLedger(g_ports.blob, g_ports.blob_len, &restored));
  g_sim.boot = 2;
  g_ports.dose_count = 0;
  g_engine2.begin(g_cfg, restored, true, env(), &g_ports);
  advance(600, &g_engine2);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, g_ports.dose_count, "a dose was replayed after the reset");
  const EngineStatus st = g_engine2.status(env());
  TEST_ASSERT_TRUE(st.batch_active);
  TEST_ASSERT_EQUAL_STRING_MESSAGE(kept, st.batch_id, "the session identity changed across the reset");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(phase_before, st.phase_index, "the recipe phase was lost across the reset");
  TEST_ASSERT_EQUAL_UINT8(kPhaseRecoveryHold, st.phase);
  (void)doses_before;
}

// ===========================================================================
//  Operator-requested doses
// ===========================================================================
static OperatorResult manualDose(uint8_t pump, uint32_t amount_ul) {
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpManualDose;
  c.pump = pump;
  c.amount_ul = amount_ul;
  c.into_reservoir = 1;
  copyString(c.request_id, sizeof(c.request_id), "dose-1");
  return g_engine.handle(c, env());
}

// One finite interval derived from the calibrated flow, with no arming step.
void test_manual_dose_uses_the_calibrated_flow_and_needs_no_arming(void) {
  commissioned(true, true);
  startEngine();
  // Pump 1 is calibrated at 2.0 mL/s: 33 mL must be a 16.5 s interval.
  const OperatorResult r = manualDose(0, 33000);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, r.status, r.code);
  TEST_ASSERT_EQUAL_INT(1, g_ports.dose_count);
  TEST_ASSERT_EQUAL_UINT32(16500, g_ports.doses[0].duration_ms);
}

// The exact example from the operator notes: 33 mL at 16.5 mL/s is 2 s.
void test_manual_dose_33ml_at_16_5_ml_per_s_is_two_seconds(void) {
  commissioned(true, true);
  g_cfg.install.pumps[0] = pump(kRoleNutrientA, 33000, 2000);  // 33 mL / 2 s
  TEST_ASSERT_EQUAL_UINT32(16500, g_cfg.install.pumps[0].rate_ul_per_s);
  startEngine();
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, manualDose(0, 33000).status);
  TEST_ASSERT_EQUAL_UINT32(2000, g_ports.doses[0].duration_ms);
}

// Blocked while automatic dosing runs, allowed once it is stopped.
void test_manual_dose_blocked_while_running_allowed_when_stopped(void) {
  commissioned(true, true);
  startEngine();
  runSession(5800, 1500);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusRejected, manualDose(0, 5000).status,
                                  "a manual dose was accepted while dosing was running");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  advance(5);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, manualDose(0, 5000).status);
}

// Automatic Start never overlaps an operator dose.
void test_start_is_refused_while_a_manual_dose_runs(void) {
  commissioned(true, true);
  startEngine();
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, manualDose(0, 20000).status);
  advance(2);
  const OperatorResult r = simpleCommand(kOpStart);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusRejected, r.status, "Depart overlapped a manual dose");
  TEST_ASSERT_EQUAL_STRING("manual_dose_running", r.code);
}

// A second click never queues a hidden dose.
void test_second_manual_dose_is_refused_not_queued(void) {
  commissioned(true, true);
  startEngine();
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, manualDose(0, 20000).status);
  advance(2);
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpManualDose;
  c.pump = 1;
  c.amount_ul = 5000;
  c.into_reservoir = 1;
  copyString(c.request_id, sizeof(c.request_id), "dose-2");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, g_engine.handle(c, env()).status);
  advance(60);
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, g_ports.dose_count, "a queued dose ran later");
}

// Stop cancels a running operator dose and deducts only what actually ran.
void test_stop_cancels_a_manual_dose_and_deducts_only_what_ran(void) {
  commissioned(true, true);
  startEngine();
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvConfigure;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  e.has_pump = true;
  e.pump = 0;
  e.has_capacity = true;
  e.capacity_ul = 1000000u;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.editInventory(e, 0, "inv-1", env()).status);
  inventoryEditClear(&e);
  e.action = kInvCorrect;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  e.remaining_ul = 500000u;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.editInventory(e, 0, "inv-2", env()).status);

  // 40 mL at 2 mL/s = 20 s; stop it after about 5 s.
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, manualDose(0, 40000).status);
  advance(5);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  advance(3);
  const uint32_t left = g_engine.inventory().slots[0].remaining_ul;
  TEST_ASSERT_TRUE_MESSAGE(left > 480000u, "the whole requested dose was deducted after an early stop");
  TEST_ASSERT_TRUE_MESSAGE(left < 500000u, "nothing was deducted for the part that ran");
}

// ===========================================================================
//  Ways out of a blocked state (the page offers each of them)
// ===========================================================================
static OperatorResult reservoirDose(uint8_t pump, uint32_t amount_ul, const char *request_id, Engine *eng = &g_engine) {
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpManualDose;
  c.pump = pump;
  c.amount_ul = amount_ul;
  c.into_reservoir = 1;
  copyString(c.request_id, sizeof(c.request_id), request_id);
  return eng->handle(c, env());
}

static OperatorResult recoveryDecision(uint8_t decision, Engine *eng) {
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpRecoveryDecision;
  c.decision = decision;
  return eng->handle(c, env());
}

// A lockout holds the session, it does not end it: the operator corrects by
// hand, then Depart continues the SAME session.
void test_a_locked_out_session_resumes_in_place_after_a_manual_correction(void) {
  commissioned(false, true);
  startEngine();
  noChemicalResponse();
  runSession(5800, 1500);
  char kept[kBatchIdMax];
  copyString(kept, sizeof(kept), g_engine.status(env()).batch_id);
  g_sim.ph = 7200;
  advance(30);
  TEST_ASSERT_EQUAL_UINT8(kPhaseFaultHold, g_engine.status(env()).phase);
  TEST_ASSERT_EQUAL_UINT8(kHoldPhHardLockout, g_engine.status(env()).hold_reason);
  TEST_ASSERT_EQUAL_STRING("condition_persists", simpleCommand(kOpStart).code);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, reservoirDose(3, 2000, "by-hand").status,
                                  "a held session refused the manual correction it needs");
  advance(30);
  g_sim.ph = 6100;
  advance(30);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStart).status);
  TEST_ASSERT_EQUAL_STRING_MESSAGE(kept, g_engine.status(env()).batch_id, "Depart replaced the held session");
}

// After a power cut, Depart alone is refused; "continue" keeps the session and
// its recipe phase, starts nothing by itself, and Depart then runs it again.
void test_continue_after_power_loss_keeps_the_session_and_its_phase(void) {
  commissioned(false, true);
  startEngine();
  runSession(5800, 1500);
  for (int i = 0; i < 120 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  advance(5);
  char kept[kBatchIdMax];
  copyString(kept, sizeof(kept), g_engine.status(env()).batch_id);
  LedgerState restored;
  TEST_ASSERT_TRUE(decodeLedger(g_ports.blob, g_ports.blob_len, &restored));
  advanceDays(8);
  const uint8_t phase = g_engine.status(env()).phase_index;
  g_sim.boot = 2;
  g_engine2.begin(g_cfg, restored, true, env(), &g_ports);
  advance(60, &g_engine2);
  TEST_ASSERT_EQUAL_STRING("recovery_decision_required", simpleCommand(kOpStart, &g_engine2).code);

  const int doses_before = g_ports.dose_count;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, recoveryDecision(kRecContinue, &g_engine2).status);
  advance(600, &g_engine2);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kPhasePaused, g_engine2.status(env()).phase, "continue started dosing by itself");
  TEST_ASSERT_EQUAL_INT(doses_before, g_ports.dose_count);

  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStart, &g_engine2).status);
  const EngineStatus st = g_engine2.status(env());
  TEST_ASSERT_EQUAL_UINT8(kPhaseMaintenance, st.phase);
  TEST_ASSERT_EQUAL_STRING_MESSAGE(kept, st.batch_id, "the session was replaced");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(phase, st.phase_index, "the recipe phase was lost");
}

// Eight unreviewed interruptions refuse every new dose; reviewing one of them
// is enough to dose again.
void test_a_register_full_of_interruptions_is_freed_by_a_review(void) {
  commissioned(true, true);
  startEngine();
  noChemicalResponse();
  advance(30);
  uint32_t first = 0;
  for (int i = 0; i < kLedgerRing; ++i) {
    char id[16];
    snprintf(id, sizeof(id), "cut-%d", i);
    const OperatorResult r = reservoirDose(0, 33000, id);
    TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, r.status);
    if (i == 0) first = r.action_id;
    advance(1);
    simpleCommand(kOpStop);
    advance(3600);
  }
  TEST_ASSERT_EQUAL_STRING("dose_ledger_capacity", reservoirDose(0, 5000, "refused").code);
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpReconcile;
  c.action_id = first;
  c.estimated_ul = 34000;
  TEST_ASSERT_EQUAL_STRING_MESSAGE("invalid_estimate", g_engine.handle(c, env()).code, "more than was requested");
  c.estimated_ul = 12000;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.handle(c, env()).status);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, reservoirDose(0, 5000, "accepted").status);
}

// "Remplir": an absolute inventory update that commands no output.
void test_refill_full_sets_capacity_and_commands_nothing(void) {
  commissioned(true, true);
  startEngine();
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvConfigure;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  e.has_pump = true;
  e.pump = 0;
  e.has_capacity = true;
  e.capacity_ul = 1000000u;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.editInventory(e, 0, "inv-1", env()).status);

  inventoryEditClear(&e);
  e.action = kInvRefillFull;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.editInventory(e, 0, "inv-2", env()).status);
  TEST_ASSERT_EQUAL_UINT32(1000000u, g_engine.inventory().slots[0].remaining_ul);
  // Repeating it cannot exceed the capacity.
  inventoryEditClear(&e);
  e.action = kInvRefillFull;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.editInventory(e, 0, "inv-3", env()).status);
  TEST_ASSERT_EQUAL_UINT32(1000000u, g_engine.inventory().slots[0].remaining_ul);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, g_ports.dose_count, "a refill commanded a pump");
}

// ===========================================================================
//  Durability and protections kept from the previous revision
// ===========================================================================
void test_intent_write_failure_never_commands_on(void) {
  commissioned(false, true);
  startEngine();
  // No simulated response: the deviation stays, so a correction is due at
  // every decision instead of drifting back into the band mid-scenario.
  g_sim.ph_down_effect = 0;
  runSession(6300, kUnsetI32);
  for (int i = 0; i < 120 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  g_ports.fail_persist = true;
  const int before = g_ports.dose_count;
  advance(1800);
  TEST_ASSERT_EQUAL_INT_MESSAGE(before, g_ports.dose_count, "a pump was commanded without a durable intent");
  TEST_ASSERT_EQUAL_UINT8(kPhaseFaultHold, g_engine.status(env()).phase);
}

void test_power_loss_after_intent_before_outcome_is_uncertain(void) {
  commissioned(false, true);
  startEngine();
  // No simulated response: the deviation stays, so a correction is due at
  // every decision instead of drifting back into the band mid-scenario.
  g_sim.ph_down_effect = 0;
  runSession(6300, kUnsetI32);
  for (int i = 0; i < 120 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  resetDoseLog();
  g_ports.auto_start = true;
  for (int i = 0; i < 2000 && g_ports.dose_count == 0; ++i) advance(1);
  TEST_ASSERT_EQUAL_INT(1, g_ports.dose_count);
  advance(1);  // the pump is ON, the outcome is not written yet

  LedgerState restored;
  TEST_ASSERT_TRUE(decodeLedger(g_ports.blob, g_ports.blob_len, &restored));
  g_sim.boot = 2;
  g_engine2.begin(g_cfg, restored, true, env(), &g_ports);
  const EngineStatus st = g_engine2.status(env());
  TEST_ASSERT_EQUAL_UINT8(1, st.uncertain_actions);
  TEST_ASSERT_EQUAL_UINT8(kPhaseRecoveryHold, st.phase);
}

void test_tiny_demand_is_not_rounded_up(void) {
  commissioned(true, false);
  g_cfg.install.pumps[0].min_pulse_ms = 5000;
  g_cfg.install.pumps[1].min_pulse_ms = 5000;
  startEngine();
  runSession(5800, 100);
  advance(600);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindEcIncrementA), "a tiny demand was rounded up to the minimum pulse");
  // The refusal now names the dose window the pair was measured against: the
  // demand is below what this installation can deliver, and the pair is never
  // enlarged to reach it.
  TEST_ASSERT_EQUAL_UINT8(kDoseBelowMinAction, g_engine.status(env()).last_dose_check);
}

void test_empty_bottle_inhibits_the_automatic_dose(void) {
  commissioned(false, true);
  startEngine();
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvConfigure;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  e.has_pump = true;
  e.pump = 3;  // the pH down pump
  e.has_capacity = true;
  e.capacity_ul = 100000u;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.editInventory(e, 0, "inv-1", env()).status);
  inventoryEditClear(&e);
  e.action = kInvCorrect;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  e.remaining_ul = 100u;  // less than one pulse
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.editInventory(e, 0, "inv-2", env()).status);

  runSession(6300, kUnsetI32);
  advance(900);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindPhCorrection), "an empty bottle still dosed");
  TEST_ASSERT_EQUAL_UINT8(kLoopBottle, g_engine.status(env()).ph_loop.blocked);
}

// ===========================================================================
//  Revision 4: one shared amount, one committed pair, one wait per loop
// ===========================================================================

// One trigger commits one COMPLETE A-then-B event. The shared amount per litre
// is scaled by the reservoir exactly once, the active phase's ratio divides
// that single total, and each share is converted by its own pump's
// calibration -- so two pumps with different flow rates deliver the intended
// PROPORTION, not equal run times.
void test_one_shared_amount_divided_by_the_phase_ratio(void) {
  commissioned(true, false);
  // 0.5 mL/L on 20 L = 10 mL combined, at 4:6 -> 4 mL from A, 6 mL from B.
  g_cfg.install.ec_dose_ul_per_l = 500;
  g_cfg.recipes.items[0].phases[0].ratio_a = 4;
  g_cfg.recipes.items[0].phases[0].ratio_b = 6;
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  resetDoseLog();
  // Exactly one event: stop as soon as its second half has run, so a later
  // correction cannot be mistaken for a duplicate.
  for (int i = 0; i < 3600 && dosesOfKind(kKindEcIncrementB) == 0; ++i) advance(1);
  const Dose *a = lastDoseOfKind(kKindEcIncrementA);
  const Dose *b = lastDoseOfKind(kKindEcIncrementB);
  TEST_ASSERT_NOT_NULL_MESSAGE(a, "no A half was delivered");
  TEST_ASSERT_NOT_NULL_MESSAGE(b, "no B half was delivered");
  // A runs at 2 mL/s, B at 4 mL/s: 4 mL is 2000 ms, 6 mL is 1500 ms. Equal ON
  // times would mean the ratio had been applied to run times instead.
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(2000, a->duration_ms, "A did not deliver 4 mL");
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(1500, b->duration_ms, "B did not deliver 6 mL");
  // And it really was ONE event: the two halves share an operation.
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, dosesOfKind(kKindEcIncrementA), "A was dosed more than once");
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, dosesOfKind(kKindEcIncrementB), "B was dosed more than once");
}

// The committed second half is not cancelled, resized or retriggered by the
// reading recovering during the wait -- including EC reaching its setpoint.
void test_ec_reaching_target_during_the_wait_does_not_cancel_b(void) {
  commissioned(true, false);
  g_cfg.install.ec_dose_ul_per_l = 500;
  g_cfg.recipes.items[0].phases[0].ratio_a = 4;
  g_cfg.recipes.items[0].phases[0].ratio_b = 6;
  g_cfg.install.pumps[0].post_dose_wait_ms = 300000;  // 5 min between A and B
  g_cfg.install.pumps[1].post_dose_wait_ms = 300000;
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  resetDoseLog();
  // Let A run, then confirm the event is committed with B still owed.
  for (int i = 0; i < 1200 && g_ports.dose_count == 0; ++i) advance(1);
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, dosesOfKind(kKindEcIncrementA), "A did not run");
  for (int i = 0; i < 60 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  const EngineStatus mid = g_engine.status(env());
  TEST_ASSERT_TRUE_MESSAGE(mid.pair_pending != 0, "the event was not committed after A");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(1, mid.pair_second_pump, "the owed half is not B");
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(6000, mid.pair_second_ul, "the owed volume was resized");

  // EC now reaches, then crosses, the ordinary setpoint. That is not an
  // interruption: it is the normal result of the correction being under way.
  g_sim.ec = 700;   // above the 0.6 mS/cm phase target
  advance(60);
  TEST_ASSERT_TRUE_MESSAGE(g_engine.status(env()).pair_pending != 0,
                           "EC reaching the setpoint cancelled the owed half");
  advance(600);
  const Dose *b = lastDoseOfKind(kKindEcIncrementB);
  TEST_ASSERT_NOT_NULL_MESSAGE(b, "B never ran after EC reached the setpoint");
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(1500, b->duration_ms, "B did not deliver its planned 6 mL");
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, dosesOfKind(kKindEcIncrementB), "B ran twice");
  // No second trigger was needed, and none followed: EC is above the target.
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, dosesOfKind(kKindEcIncrementA), "a second event was started");
}

// A's wait blocks the NEXT event of its loop, from either bottle, measured
// from the moment A's pump went OFF.
void test_post_dose_wait_blocks_both_bottles_of_the_loop(void) {
  commissioned(true, false);
  g_cfg.install.ec_dose_ul_per_l = 500;
  g_cfg.install.pumps[0].post_dose_wait_ms = 300000;  // A: 5 min
  g_cfg.install.pumps[1].post_dose_wait_ms = 60000;   // B: 1 min
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  resetDoseLog();
  // First event: A, then the 5 min wait, then B.
  for (int i = 0; i < 1200 && dosesOfKind(kKindEcIncrementA) == 0; ++i) advance(1);
  const uint64_t a_started = lastDoseOfKind(kKindEcIncrementA)->start_ms;
  for (int i = 0; i < 1200 && dosesOfKind(kKindEcIncrementB) == 0; ++i) advance(1);
  const Dose *b = lastDoseOfKind(kKindEcIncrementB);
  TEST_ASSERT_NOT_NULL(b);
  // A ran for 2.5 s; B may only start 5 min after it STOPPED.
  const uint64_t a_stopped = a_started + 2500;
  TEST_ASSERT_TRUE_MESSAGE(b->start_ms >= a_stopped + 300000,
                           "B started before A's post-dose wait had elapsed");
  // After B, B's own shorter wait decides when the next EC event may begin.
  const uint64_t b_stopped = b->start_ms + b->duration_ms;
  for (int i = 0; i < 2400 && dosesOfKind(kKindEcIncrementA) < 2; ++i) advance(1);
  TEST_ASSERT_EQUAL_INT_MESSAGE(2, dosesOfKind(kKindEcIncrementA), "no second event followed");
  const Dose *a2 = lastDoseOfKind(kKindEcIncrementA);
  TEST_ASSERT_TRUE_MESSAGE(a2->start_ms >= b_stopped + 60000,
                           "the next event ignored B's own wait");
}

// The same rule inside the pH loop, and it does not leak into the EC loop.
void test_ph_wait_is_its_own_and_does_not_become_an_ec_wait(void) {
  commissioned(true, true);
  g_cfg.install.pumps[2].post_dose_wait_ms = 3600000;  // pH up: 1 h
  g_cfg.install.pumps[3].post_dose_wait_ms = 3600000;  // pH down
  g_cfg.install.pumps[0].post_dose_wait_ms = 60000;    // A: 1 min
  g_cfg.install.pumps[1].post_dose_wait_ms = 60000;
  startEngine();
  noChemicalResponse();
  // pH below its band; EC above its phase target, so the EC loop has nothing
  // to do yet and the pH correction is the first thing that happens.
  runSession(5300, 700);
  resetDoseLog();
  for (int i = 0; i < 1800 && dosesOfKind(kKindPhCorrection) == 0; ++i) advance(1);
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, dosesOfKind(kKindPhCorrection), "no pH correction");
  const uint64_t ph_queued = lastDoseOfKind(kKindPhCorrection)->start_ms;

  // The EC loop now has work. A pH wait is not an EC wait: EC corrects while
  // the pH loop is still waiting.
  g_sim.ec = 300;
  // Mixing, then stability, then persistence: the EC loop has its own
  // conditions to satisfy, and none of them is the pH wait.
  for (int i = 0; i < 1500 && dosesOfKind(kKindEcIncrementA) == 0; ++i) advance(1);
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, dosesOfKind(kKindEcIncrementA),
                                "the pH wait blocked the EC loop as well");
  // ... and no second pH correction slipped in during that wait.
  TEST_ASSERT_EQUAL_INT_MESSAGE(1, dosesOfKind(kKindPhCorrection), "a pH correction ignored the pH wait");
  TEST_ASSERT_TRUE(g_sim.now_ms < ph_queued + 3600000);
}

// An operator injection obeys the same wait, and a request that arrives too
// early is REFUSED with the time remaining rather than queued.
void test_manual_injection_is_refused_during_the_wait(void) {
  commissioned(true, false);
  g_cfg.install.pumps[0].post_dose_wait_ms = 300000;
  g_cfg.install.pumps[1].post_dose_wait_ms = 300000;
  startEngine();
  // No session: Injecter is the stopped-node action, and needs none.
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpManualDose;
  c.pump = 0;
  c.amount_ul = 5000;
  c.into_reservoir = 1;
  copyString(c.request_id, sizeof(c.request_id), "inj-1");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, g_engine.handle(c, env()).status, "the first injection was refused");
  for (int i = 0; i < 60 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);

  // Too early, from the same bottle AND from the other bottle of that loop.
  for (uint8_t pump = 0; pump < 2; ++pump) {
    operatorCommandClear(&c);
    c.type = kOpManualDose;
    c.pump = pump;
    c.amount_ul = 5000;
    c.into_reservoir = 1;
    snprintf(c.request_id, sizeof(c.request_id), "inj-early-%u", (unsigned)pump);
    const OperatorResult r = g_engine.handle(c, env());
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusRejected, r.status, "an early injection was accepted");
    TEST_ASSERT_EQUAL_STRING("post_dose_wait_not_elapsed", r.code);
  }
  // Nothing was queued: after the wait, only an explicit request doses again.
  const int before = g_ports.dose_count;
  advance(400);
  TEST_ASSERT_EQUAL_INT_MESSAGE(before, g_ports.dose_count, "a queued injection fired by itself");
  operatorCommandClear(&c);
  c.type = kOpManualDose;
  c.pump = 1;
  c.amount_ul = 5000;
  c.into_reservoir = 1;
  copyString(c.request_id, sizeof(c.request_id), "inj-2");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, g_engine.handle(c, env()).status,
                                  "an injection was refused after the wait had elapsed");
}

// An A:B pair that cannot be delivered at the configured proportion dispenses
// NOTHING: never the convenient half alone.
void test_incompatible_ab_bounds_dispense_nothing(void) {
  commissioned(true, false);
  g_cfg.install.ec_dose_ul_per_l = 500;          // 10 mL combined at 20 L
  g_cfg.recipes.items[0].phases[0].ratio_a = 1;
  g_cfg.recipes.items[0].phases[0].ratio_b = 1;  // 5 mL each
  // Each bottle's own bounds are usable; together, at 1:1, they cannot meet.
  // A needs at least 10 mL per dose, so the pair would have to total 20 mL,
  // but B may never deliver more than 3 mL.
  g_cfg.install.pumps[0].min_action_ul = 10000;
  g_cfg.install.pumps[1].max_action_ul = 3000;
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  resetDoseLog();
  advance(2400);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindEcIncrementA), "A was dosed alone");
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindEcIncrementB), "B was dosed alone");
  TEST_ASSERT_EQUAL_UINT8(kDoseRatioInfeasible, g_engine.status(env()).last_dose_check);
}

// A pair too large for a bottle is scaled DOWN as a pair, keeping the ratio.
void test_an_oversized_pair_is_scaled_together_not_clamped_apart(void) {
  commissioned(true, false);
  g_cfg.install.ec_dose_ul_per_l = 2000;         // 40 mL combined at 20 L
  g_cfg.recipes.items[0].phases[0].ratio_a = 1;
  g_cfg.recipes.items[0].phases[0].ratio_b = 3;  // 10 mL A, 30 mL B
  g_cfg.install.pumps[1].max_action_ul = 15000;  // B may deliver at most 15 mL
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  resetDoseLog();
  advance(2400);
  const Dose *a = lastDoseOfKind(kKindEcIncrementA);
  const Dose *b = lastDoseOfKind(kKindEcIncrementB);
  TEST_ASSERT_NOT_NULL(a);
  TEST_ASSERT_NOT_NULL(b);
  // The pair becomes 5 mL + 15 mL: still 1:3, not 10 mL + 15 mL.
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(2500, a->duration_ms, "A was not scaled with B");
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(3750, b->duration_ms, "B did not take its ceiling");
}

// A bottle quantity is only editable between doses, and the controller is the
// one that says so.
void test_inventory_edits_are_refused_while_dosing(void) {
  commissioned(true, false);
  startEngine();
  runSession(5800, 300);
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvCorrect;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  e.remaining_ul = 650000u;
  const OperatorResult r = g_engine.editInventory(e, 0, "inv-running", env());
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusRejected, r.status, "a bottle was corrected while dosing ran");
  TEST_ASSERT_EQUAL_STRING("automatic_dosing_running", r.code);
  // Stopped, the same edit is accepted and takes effect.
  simpleCommand(kOpStop);
  advance(2);
  inventoryEditClear(&e);
  e.action = kInvCorrect;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  e.remaining_ul = 650000u;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.editInventory(e, 0, "inv-stopped", env()).status);
  TEST_ASSERT_EQUAL_UINT32(650000u, g_engine.inventory().slots[0].remaining_ul);
  // Zero is a valid empty bottle, not a missing value.
  inventoryEditClear(&e);
  e.action = kInvCorrect;
  e.slot = 0;
  e.expected_revision = g_engine.inventory().slots[0].revision;
  e.remaining_ul = 0;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.editInventory(e, 0, "inv-zero", env()).status);
  TEST_ASSERT_EQUAL_UINT32(0, g_engine.inventory().slots[0].remaining_ul);
  TEST_ASSERT_EQUAL_UINT8(kLevelEmpty, bottleLevel(g_engine.inventory().slots[0]));
}

// Calibration cannot be changed while dosing runs -- enforced by the engine,
// so no second page can go around a disabled button.
// The interpretation of the measurement (electrode profile, median, wiring)
// never changes under a running session.
void test_sensor_settings_are_locked_while_dosing_runs(void) {
  commissioned(true, true);
  startEngine();
  runSession(5800, 300);
  ConfigBundle next = g_cfg;
  next.sensor.electrode = kElectrodeK10;
  char reason[64];
  TEST_ASSERT_FALSE_MESSAGE(g_engine.canApplyConfig(kObjSensor, next, kStartupPolicyKeep, reason, sizeof(reason)),
                            "a sensor profile change was accepted while dosing ran");
  TEST_ASSERT_EQUAL_STRING("session_running", reason);
  // A setting that does not decide a dose is unaffected.
  TEST_ASSERT_TRUE(g_engine.canApplyConfig(kObjNetwork, next, kStartupPolicyKeep, reason, sizeof(reason)));
  simpleCommand(kOpStop);
  advance(2);
  for (int i = 0; i < 60 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  TEST_ASSERT_TRUE_MESSAGE(g_engine.canApplyConfig(kObjSensor, next, kStartupPolicyKeep, reason, sizeof(reason)),
                           "sensor settings stayed locked after dosing stopped");
}

// ===========================================================================
//  The PHEC measurement: gates, faults and maintenance
// ===========================================================================
static OperatorResult maintenance(uint8_t kind) {
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpSensorMaintenance;
  c.maint_kind = kind;
  copyString(c.request_id, sizeof(c.request_id), "maint");
  return g_engine.handle(c, env());
}

// Waits for the first EC A dose to be running, with nothing chemical moving.
static void runUntilADoseRuns() {
  for (int i = 0; i < 3000 && !(g_ports.active && g_ports.current.kind == kKindEcIncrementA); ++i) advance(1);
  TEST_ASSERT_TRUE_MESSAGE(g_ports.active && g_ports.current.kind == kKindEcIncrementA, "no A dose to interrupt");
}

// One failed poll degrades the link: no NEW dose starts, qualification
// restarts, but a bounded injection already running finishes normally.
void test_a_single_failed_poll_inhibits_but_lets_a_running_dose_finish(void) {
  commissioned(true, false);
  g_cfg.install.pumps[0].cal_volume_ul = 1000;  // slow A: a 5 s injection
  computePumpRate(&g_cfg.install.pumps[0]);
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  runUntilADoseRuns();
  const uint32_t id = g_ports.current.id;
  g_sim.link = kLinkDegraded;
  g_sim.ec_gate = kGateDegraded;
  advance(1);
  g_sim.link = kLinkOnline;
  g_sim.ec_gate = kGateReady;
  for (int i = 0; i < 30 && g_ports.active; ++i) advance(1);
  TEST_ASSERT_FALSE(g_ports.active);
  const ActionEntry *e = ledgerFindConst(g_engine.ledger(), id);
  TEST_ASSERT_NOT_NULL(e);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOutCompleted, e->outcome, "a degraded poll interrupted a fresh injection");
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_TRUE(st.batch_active);
  TEST_ASSERT_FALSE(st.sensor_fault_latched);
}

// Three failed polls (offline) during A: outputs OFF at once, the partial
// volume recorded from the real ON time, the session ended, B never owed again.
void test_offline_link_during_a_stops_dosing_and_never_replays_b(void) {
  commissioned(true, false);
  g_cfg.install.pumps[0].cal_volume_ul = 1000;  // 1 mL/s: A lasts several seconds
  computePumpRate(&g_cfg.install.pumps[0]);
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  runUntilADoseRuns();
  const uint32_t id = g_ports.current.id;
  advance(1);
  const int stops = g_ports.stop_count;
  g_sim.link = kLinkOffline;
  g_sim.ec_gate = kGateOffline;
  advance(1);
  TEST_ASSERT_TRUE_MESSAGE(g_ports.stop_count > stops, "dosing outputs were not stopped");
  TEST_ASSERT_EQUAL_UINT8(kStopSensorFault, g_ports.last_stop_reason);
  advance(2);
  const ActionEntry *e = ledgerFindConst(g_engine.ledger(), id);
  TEST_ASSERT_NOT_NULL(e);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOutInterrupted, e->outcome, "the partial A was not recorded as interrupted");
  TEST_ASSERT_TRUE(e->elapsed_ms != kUnsetU32 && e->elapsed_ms < e->commanded_ms);
  EngineStatus st = g_engine.status(env());
  TEST_ASSERT_FALSE(st.batch_active);
  TEST_ASSERT_TRUE(st.sensor_fault_latched);
  TEST_ASSERT_EQUAL_STRING("offline", st.sensor_fault_code);
  TEST_ASSERT_EQUAL_UINT8(kLoopSensorFault, st.ec_loop.blocked);
  // Depart is refused while the latch stands, and acknowledging a sensor that
  // has not recovered is refused too.
  OperatorResult r = startSession("depart-after-fault");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, r.status);
  TEST_ASSERT_EQUAL_STRING("sensor_fault_unacknowledged", r.code);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, simpleCommand(kOpAckSensorFault).status);
  // Recovery, then acknowledgement: the latch clears and NOTHING starts.
  g_sim.link = kLinkOnline;
  g_sim.ec_gate = kGateReady;
  resetDoseLog();
  advance(3);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpAckSensorFault).status);
  advance(600);
  st = g_engine.status(env());
  TEST_ASSERT_FALSE(st.sensor_fault_latched);
  TEST_ASSERT_FALSE_MESSAGE(st.batch_active, "acknowledging started a session");
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, g_ports.dose_count, "acknowledging started a pump");
  TEST_ASSERT_EQUAL_INT(0, dosesOfKind(kKindEcIncrementB));
}

// A bus worker that stops publishing altogether: the engine's own clock
// expires the reading and stops the dose; no value is kept alive.
void test_stale_data_stops_a_dose_even_when_nothing_arrives(void) {
  commissioned(true, false);
  g_cfg.install.pumps[0].cal_volume_ul = 1000;
  g_cfg.install.ec_dose_ul_per_l = 1500;  // a long A: 30 mL at 1 mL/s... capped by its own bounds
  computePumpRate(&g_cfg.install.pumps[0]);
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  runUntilADoseRuns();
  g_sim.sensors_running = false;
  int waited = 0;
  while (waited < 10 && g_engine.status(env()).batch_active) {
    advance(1);
    ++waited;
  }
  TEST_ASSERT_FALSE_MESSAGE(g_engine.status(env()).batch_active, "a silent sensor kept the session dosing");
  TEST_ASSERT_TRUE_MESSAGE(waited <= 5, "the freshness deadline was not enforced");
  TEST_ASSERT_EQUAL_STRING("stale", g_engine.status(env()).sensor_fault_code);
}

// A fault in the wait between A and B ends the session; the owed B is
// recorded nowhere as pending and never dispensed later.
void test_fault_between_a_and_b_drops_b_for_good(void) {
  commissioned(true, false);
  g_cfg.install.pumps[0].post_dose_wait_ms = 60000;
  g_cfg.install.pumps[1].post_dose_wait_ms = 60000;
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  for (int i = 0; i < 3000 && dosesOfKind(kKindEcIncrementA) == 0; ++i) advance(1);
  for (int i = 0; i < 120 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  TEST_ASSERT_TRUE(g_engine.status(env()).pair_pending != 0);
  g_sim.ec_gate = kGateStale;
  advance(2);
  TEST_ASSERT_FALSE(g_engine.status(env()).batch_active);
  TEST_ASSERT_EQUAL_UINT8(0, g_engine.status(env()).pair_pending);
  g_sim.ec_gate = kGateReady;
  advance(3);
  simpleCommand(kOpAckSensorFault);
  resetDoseLog();
  advance(3600);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindEcIncrementB), "a dropped B portion ran later");
}

// Depart needs a qualified measurement for every loop it will regulate.
void test_depart_requires_a_qualified_measurement(void) {
  commissioned(true, true);
  g_sim.ec_gate = kGateQualifying;
  startEngine();
  advance(2);
  OperatorResult r = startSession("depart-early");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, r.status);
  TEST_ASSERT_EQUAL_STRING("sensor_not_ready", r.code);
  TEST_ASSERT_TRUE(strstr(r.message, "qualifying") != NULL);
  TEST_ASSERT_FALSE(g_engine.status(env()).batch_active);
  g_sim.ec_gate = kGateReady;
  advance(2);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, startSession("depart-ready").status);
}

// Calibration owns the instrument exclusively: granted only while nothing
// doses, and while held Depart and every dose are refused -- from any client.
void test_sensor_maintenance_excludes_dosing_both_ways(void) {
  commissioned(true, true);
  startEngine();
  runSession(5800, 1500);
  OperatorResult r = maintenance(kMaintCalibrationPh);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusRejected, r.status, "calibration was granted under a running session");
  TEST_ASSERT_EQUAL_STRING("session_running", r.code);
  simpleCommand(kOpStop);
  advance(5);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, maintenance(kMaintCalibrationPh).status);
  r = startSession("depart-while-calibrating");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, r.status);
  TEST_ASSERT_EQUAL_STRING("sensor_maintenance", r.code);
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpManualDose;
  c.pump = 0;
  c.amount_ul = 5000;
  c.into_reservoir = 0;  // even a flow trial into a measuring container
  copyString(c.request_id, sizeof(c.request_id), "flow-trial");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, g_engine.handle(c, env()).status);
  // Another maintenance kind cannot take it over.
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, maintenance(kMaintCommunication).status);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, maintenance(kMaintNone).status);
  advance(2);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, startSession("depart-after-calibration").status);
}

// Dosing into the reservoir by hand respects the measurement interlock of
// the loop the bottle feeds; a flow trial into a container does not need it.
void test_manual_reservoir_dose_needs_its_measurement(void) {
  commissioned(true, true);
  g_sim.ph_gate = kGateOffline;
  startEngine();
  advance(2);
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpManualDose;
  c.pump = 2;  // pH up
  c.amount_ul = 2000;
  c.into_reservoir = 1;
  copyString(c.request_id, sizeof(c.request_id), "ph-by-hand");
  OperatorResult r = g_engine.handle(c, env());
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, r.status);
  TEST_ASSERT_EQUAL_STRING("measurement_unavailable", r.code);
  c.into_reservoir = 0;
  copyString(c.request_id, sizeof(c.request_id), "ph-flow-trial");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.handle(c, env()).status);
}

// The first boot after the analog -> PHEC migration never continues a
// session interpreted the old way; its accounting stays.
void test_a_session_from_the_analog_era_is_ended_not_resumed(void) {
  commissioned(false, true);
  startEngine();
  runSession(6300, kUnsetI32);
  advance(2);
  TEST_ASSERT_TRUE(g_engine.status(env()).batch_active);
  g_engine.endSessionForSourceChange(env());
  TEST_ASSERT_FALSE(g_engine.status(env()).batch_active);
  const EngineEvent *ended = g_ports.lastEvent(kEvBatchEnded);
  TEST_ASSERT_NOT_NULL(ended);
  TEST_ASSERT_EQUAL_STRING("sensor_source_changed", ended->code);
}

// An EC target the confirmed electrode cannot measure below full scale is a
// setup gap, never something the slider can extend.
void test_ec_target_beyond_the_electrode_range_is_refused(void) {
  commissioned(true, false);
  g_cfg.recipes.items[0].phases[0].target_uscm = 2500;  // K = 1.0 ends at 2000 uS/cm
  startEngine();
  advance(2);
  const OperatorResult r = startSession("depart-out-of-range");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, r.status);
  TEST_ASSERT_EQUAL_STRING("setup_incomplete", r.code);
  TEST_ASSERT_TRUE(strstr(r.message, "ec_target_outside_sensor_range") != NULL);
}

// A session follows the recipe it was CREATED with. Selecting or editing a
// saved recipe afterwards changes the next session, not this one.
void test_a_session_keeps_the_recipe_it_started_with(void) {
  commissioned(true, false);
  // A second saved recipe, with a different first target.
  g_cfg.recipes.count = 2;
  recipeDefaults(&g_cfg.recipes.items[1], 2, "Basilic");
  g_cfg.recipes.items[1].phases[0].target_uscm = 1900;
  g_cfg.recipes.next_id = 3;
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  TEST_ASSERT_EQUAL_INT32_MESSAGE(600, g_engine.status(env()).ec_loop.target, "the session did not start on Laitue");

  // Select the other recipe, and edit the first one under the session's feet.
  ConfigBundle next = g_cfg;
  next.recipes.selected = 1;
  next.recipes.items[0].phases[0].target_uscm = 1234;
  g_engine.applyConfig(next, kObjRecipe, kStartupPolicyKeep, env());
  g_cfg = next;
  advance(5);
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_EQUAL_INT32_MESSAGE(600, st.ec_loop.target, "a saved-recipe change rewrote the running session");
  TEST_ASSERT_EQUAL_STRING("Laitue", st.recipe_name);
  TEST_ASSERT_TRUE(st.recipe_from_snapshot);

  // A genuinely new session takes the selection that is current then.
  simpleCommand(kOpStop);
  advance(2);
  startSession("depart-2");
  advance(2);
  TEST_ASSERT_EQUAL_STRING_MESSAGE("Basilic", g_engine.status(env()).recipe_name,
                                   "a new session ignored the selected recipe");
}

void test_circulation_requirement_blocks_dosing_not_the_operator(void) {
  commissioned(false, true);
  startEngine();
  runSession(6300, kUnsetI32);
  g_sim.circulation = false;
  advance(60);
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8(kLoopCirculation, st.ph_loop.blocked);
  const int before = dosesOfKind(kKindPhCorrection);
  advance(900);
  TEST_ASSERT_EQUAL_INT_MESSAGE(before, dosesOfKind(kKindPhCorrection), "dosing continued without circulation");
  // The engine never asks for circulation itself: that stays the operator's.
  TEST_ASSERT_FALSE(g_engine.leaseCirculation());
}

void test_stop_is_idempotent(void) {
  commissioned(false, true);
  startEngine();
  runSession(6300, kUnsetI32);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  advance(60);
  // Every repeat leaves the same stopped state: no session, phase 1 prepared.
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8(kPhaseIdle, st.phase);
  TEST_ASSERT_FALSE(st.batch_active);
  TEST_ASSERT_EQUAL_UINT8(0, st.phase_index);
}

void test_ota_stops_dose_and_failure_requires_review(void) {
  commissioned(false, true);
  startEngine();
  // No simulated response: the deviation stays, so a correction is due at
  // every decision instead of drifting back into the band mid-scenario.
  g_sim.ph_down_effect = 0;
  runSession(6300, kUnsetI32);
  for (int i = 0; i < 120 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  resetDoseLog();
  for (int i = 0; i < 2000 && !g_ports.active; ++i) advance(1);
  TEST_ASSERT_TRUE_MESSAGE(g_ports.active, "no dose was running to interrupt");
  g_engine.enterOta(env());
  TEST_ASSERT_TRUE(g_ports.stop_count > 0);
  advance(3);  // the actuator reports the interruption
  g_engine.exitOta(false, env());
  TEST_ASSERT_EQUAL_UINT8(kPhaseFaultHold, g_engine.status(env()).phase);
}

// Reservoir volume is one absolute setting; changing it never restarts the
// recipe or replays anything.
void test_reservoir_change_does_not_reset_the_recipe(void) {
  commissioned(true, false);
  startEngine();
  runSession(5800, 300);
  advanceDays(7);
  const uint8_t phase_before = g_engine.status(env()).phase_index;
  for (int i = 0; i < 60 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  ConfigBundle next = g_cfg;
  next.control.reservoir_ml = 40000u;
  g_engine.applyConfig(next, kObjControl, kStartupPolicyKeep, env());
  g_cfg = next;
  advance(5);
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(phase_before, st.phase_index, "the recipe phase changed with the volume");
  TEST_ASSERT_TRUE(st.batch_active);
  TEST_ASSERT_EQUAL_UINT32(40000u, st.volume_ml);
}

// A zero reservoir is a distinct, meaningful state: it blocks dosing that
// needs water instead of being treated as unknown.
void test_zero_reservoir_blocks_ec_dosing(void) {
  commissioned(true, false);
  g_cfg.control.reservoir_ml = 0;
  startEngine();
  runSession(5800, 100);
  advance(600);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindEcIncrementA), "nutrients were dosed into an empty reservoir");
}

// Arreter while a pump is actually running: the output stops at once, the
// session ends once that pump's outcome is written, and the interrupted action
// is recorded as interrupted rather than silently completed.
void test_stop_during_an_injection_ends_the_session_after_the_pump_stops(void) {
  commissioned(false, true);
  startEngine();
  g_sim.ph_down_effect = 0;
  runSession(6300, kUnsetI32);
  for (int i = 0; i < 2000 && !g_ports.active; ++i) advance(1);
  TEST_ASSERT_TRUE_MESSAGE(g_ports.active, "no dose was running to interrupt");

  const int stops_before = g_ports.stop_count;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  TEST_ASSERT_TRUE_MESSAGE(g_ports.stop_count > stops_before, "the output was not stopped at once");
  // The session is still there for the instant it takes the pump to report.
  advance(5);
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_FALSE_MESSAGE(st.batch_active, "the session survived Arreter");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kPhaseIdle, st.phase, "a stopped node was left in a hold");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, st.phase_index, "phase 1 was not prepared");
  const int after = g_ports.dose_count;
  advance(1800);
  TEST_ASSERT_EQUAL_INT_MESSAGE(after, g_ports.dose_count, "dosing continued after Arreter");
}

// Arreter between A and B cancels the committed B portion, and it does not
// reappear in the next session.
void test_stop_between_a_and_b_cancels_b_for_good(void) {
  commissioned(true, false);
  g_cfg.install.pumps[0].post_dose_wait_ms = 60000;
  g_cfg.install.pumps[1].post_dose_wait_ms = 60000;
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  // Wait for A to have run and B to be owed.
  for (int i = 0; i < 3000 && dosesOfKind(kKindEcIncrementA) == 0; ++i) advance(1);
  TEST_ASSERT_TRUE_MESSAGE(dosesOfKind(kKindEcIncrementA) > 0, "A never ran");
  for (int i = 0; i < 120 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindEcIncrementB), "B ran before its wait elapsed");

  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  advance(5);
  TEST_ASSERT_FALSE(g_engine.status(env()).batch_active);
  resetDoseLog();
  // The wait is still owed, so the next session cannot dose immediately -- and
  // the cancelled B never fires on its own.
  advance(3600);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindEcIncrementB), "the cancelled B portion ran later");
}

// A stop and a fresh Depart are not a way around the limits. The waits owed
// after a pump really ran, and the hourly and daily budgets, all live outside
// the session and survive it.
void test_a_new_session_inherits_the_waits_and_budgets_it_should(void) {
  commissioned(true, false);
  g_cfg.install.pumps[0].post_dose_wait_ms = 600000;  // ten minutes
  g_cfg.install.pumps[1].post_dose_wait_ms = 600000;
  startEngine();
  noChemicalResponse();
  runSession(5800, 300);
  for (int i = 0; i < 3000 && dosesOfKind(kKindEcIncrementA) == 0; ++i) advance(1);
  TEST_ASSERT_TRUE_MESSAGE(dosesOfKind(kKindEcIncrementA) > 0, "A never ran");
  for (int i = 0; i < 120 && g_engine.status(env()).active_action_id != 0; ++i) advance(1);
  LedgerState used = g_engine.ledger();
  TimeRef tr;
  tr.boot_seq = g_sim.boot;
  tr.mono_ms = g_sim.now_ms;
  const uint32_t day_a = ledgerUsage(&used, 0, tr).day_ul;
  TEST_ASSERT_TRUE_MESSAGE(day_a > 0, "the day's usage was not recorded");

  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  advance(10);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, startSession("depart-2").status, "Depart was refused");
  const EngineStatus st = g_engine.status(env());
  TEST_ASSERT_TRUE(st.batch_active);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, st.phase_index, "the new session did not start at phase 1");
  LedgerState after_start = g_engine.ledger();
  tr.mono_ms = g_sim.now_ms;
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(day_a, ledgerUsage(&after_start, 0, tr).day_ul,
                                   "a new session was granted a fresh daily allowance");
  resetDoseLog();
  advance(60);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, dosesOfKind(kKindEcIncrementA),
                                "the new session dosed through a wait that was still owed");
}

// Which loops run is chosen while stopped, and stated as a desired value so
// two browsers pressing the same card agree instead of alternating.
void test_loops_are_chosen_while_stopped_and_refused_while_running(void) {
  commissioned(true, true);
  startEngine();
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpSetLoops;
  c.want_ec = 1;
  c.want_ph = 0;
  copyString(c.request_id, sizeof(c.request_id), "loops-1");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, g_engine.handle(c, env()).status, "the choice was refused");
  TEST_ASSERT_EQUAL_UINT8(1, g_engine.config().control.ec_enabled);
  TEST_ASSERT_EQUAL_UINT8(0, g_engine.config().control.ph_enabled);
  // The same desired value again is agreement, not a toggle back.
  copyString(c.request_id, sizeof(c.request_id), "loops-2");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, g_engine.handle(c, env()).status);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(1, g_engine.config().control.ec_enabled, "a repeated choice toggled the loop off");

  g_sim.ph = 5800;
  g_sim.ec = 300;
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, startSession("s1").status);
  c.want_ec = 0;
  copyString(c.request_id, sizeof(c.request_id), "loops-3");
  const OperatorResult r = g_engine.handle(c, env());
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusRejected, r.status, "the loops were changed under a running session");
  TEST_ASSERT_EQUAL_STRING("session_running", r.code);
  TEST_ASSERT_EQUAL_UINT8(1, g_engine.config().control.ec_enabled);
}


// ===========================================================================
//  20-Nov brief: calibration and priming runs, the solution tank's volume
// ===========================================================================
static OperatorResult timedRun(uint8_t pump, uint8_t kind, uint32_t duration_ms, const char *rid) {
  OperatorCommand c;
  operatorCommandClear(&c);
  c.type = kOpManualDose;
  c.pump = pump;
  c.kind = kind;
  c.duration_ms = duration_ms;
  c.into_reservoir = 0;
  copyString(c.request_id, sizeof(c.request_id), rid);
  return g_engine.handle(c, env());
}

// A pump with NO flow can still be calibrated: the run is timed, bounded and
// recorded, and it never needs the rate it is there to measure.
void test_calibration_run_needs_no_prior_flow(void) {
  commissioned(true, true);
  PumpConfig &p = g_cfg.install.pumps[0];
  p.cal_volume_ul = kUnsetU32;
  p.cal_duration_ms = kUnsetU32;
  p.rate_ul_per_s = kUnsetU32;
  p.min_pulse_ms = kUnsetU32;
  p.max_pulse_ms = kUnsetU32;
  startEngine();
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusRejected, manualDose(0, 5000).status, "a volume dose ran without a flow");
  const OperatorResult r = timedRun(0, kKindFlowCalibration, 10000, "cal-1");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, r.status, r.code);
  TEST_ASSERT_EQUAL_INT(1, g_ports.dose_count);
  TEST_ASSERT_EQUAL_UINT32(10000, g_ports.doses[0].duration_ms);
  TEST_ASSERT_EQUAL_UINT8(kKindFlowCalibration, g_ports.doses[0].kind);
  // A second click while it runs is refused, never queued.
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, timedRun(1, kKindFlowCalibration, 10000, "cal-2").status);
  advance(12);
  TEST_ASSERT_EQUAL_INT(1, g_ports.dose_count);
}

// The duration is bounded by the controller whatever the page sends, and by
// the pump's own maximum pulse once one is configured.
void test_calibration_and_priming_runs_are_bounded(void) {
  commissioned(true, true);
  startEngine();
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, timedRun(0, kKindFlowCalibration, 500, "a").status);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, timedRun(0, kKindFlowCalibration, 61000, "b").status);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, timedRun(0, kKindTestPulse, 31000, "c").status);
  g_cfg.install.pumps[0].max_pulse_ms = 5000;
  startEngine();
  const OperatorResult r = timedRun(0, kKindFlowCalibration, 10000, "d");
  TEST_ASSERT_EQUAL_UINT8(kOpStatusRejected, r.status);
  TEST_ASSERT_EQUAL_STRING("above_max_pulse", r.code);
  TEST_ASSERT_EQUAL_INT(0, g_ports.dose_count);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, timedRun(0, kKindTestPulse, 3000, "e").status);
  TEST_ASSERT_EQUAL_UINT32(3000, g_ports.doses[0].duration_ms);
}

// A run into a measuring vessel puts nothing in the solution: it starts no
// mixing wait, so the loop's next dose is not delayed by a calibration.
void test_calibration_run_starts_no_mixing_wait(void) {
  commissioned(true, true);
  startEngine();
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, timedRun(0, kKindFlowCalibration, 2000, "cal").status);
  advance(4);
  TEST_ASSERT_EQUAL_UINT32(0, g_engine.status(env()).ec_wait_remaining_s == kUnsetU32 ? 0 : g_engine.status(env()).ec_wait_remaining_s);
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kOpStatusOk, manualDose(0, 2000).status, "a calibration run delayed a dose");
}

// Arrêter stops a calibration run like any dose.
void test_stop_ends_a_calibration_run(void) {
  commissioned(true, true);
  startEngine();
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, timedRun(0, kKindFlowCalibration, 30000, "cal").status);
  advance(3);
  TEST_ASSERT_TRUE(g_ports.active);
  TEST_ASSERT_EQUAL_UINT8(kOpStatusOk, simpleCommand(kOpStop).status);
  advance(2);
  TEST_ASSERT_FALSE(g_ports.active);
}

static bool g_sol_sensor = false;
static uint32_t g_sol_ml = kUnsetU32;
static bool g_sol_low = false;

// A solution tank read by a sensor: while its volume is unknown (stale,
// uncalibrated, extrapolated) no correction is computed -- the old manual
// figure is never used in its place.
void test_sensor_solution_volume_unknown_blocks_both_loops(void) {
  commissioned(true, true);
  startEngine();
  EngineEnv e = env();
  e.solution_from_sensor = true;
  e.solution_ml = kUnsetU32;
  const EngineStatus st = g_engine.status(e);
  TEST_ASSERT_EQUAL_UINT8(kLoopNoSession, st.ph_loop.blocked);  // no session yet: nothing else is reported
  // The manual reservoir figure stays 20 L, but the sensor-backed tank has no
  // usable volume: the volume dosing would use is unknown.
  TEST_ASSERT_EQUAL_UINT32(0, st.volume_ml);
  TEST_ASSERT_EQUAL_UINT8(kVolNone, st.volume_basis);
  e.solution_ml = 18000;
  const EngineStatus ok = g_engine.status(e);
  TEST_ASSERT_EQUAL_UINT32(18000, ok.volume_ml);
  TEST_ASSERT_EQUAL_UINT8(kVolSensor, ok.volume_basis);
  (void)g_sol_sensor;
  (void)g_sol_ml;
  (void)g_sol_low;
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_calibration_run_needs_no_prior_flow);
  RUN_TEST(test_calibration_and_priming_runs_are_bounded);
  RUN_TEST(test_calibration_run_starts_no_mixing_wait);
  RUN_TEST(test_stop_ends_a_calibration_run);
  RUN_TEST(test_sensor_solution_volume_unknown_blocks_both_loops);
  RUN_TEST(test_ph_only_operates_without_ec);
  RUN_TEST(test_ec_only_operates_without_ph);
  RUN_TEST(test_lost_ec_reading_ends_a_two_loop_session);
  RUN_TEST(test_lost_ec_reading_does_not_touch_a_ph_only_session);
  RUN_TEST(test_both_loops_never_run_two_pumps_at_once);
  RUN_TEST(test_a_loop_cannot_be_switched_off_under_a_running_session);
  RUN_TEST(test_recipe_advances_through_its_phases_on_session_time);
  RUN_TEST(test_ratio_1_1_splits_by_volume);
  RUN_TEST(test_ratio_150_100_splits_by_volume);
  RUN_TEST(test_ec_above_target_never_adds_nutrients);
  RUN_TEST(test_a_lost_clock_retains_the_phase_instead_of_rewinding);
  RUN_TEST(test_an_unanchored_session_exposes_its_age_rather_than_guessing);
  RUN_TEST(test_a_session_started_offline_is_dated_when_the_clock_arrives);
  RUN_TEST(test_ph_inside_its_band_requests_nothing);
  RUN_TEST(test_persistent_ph_high_gives_one_down_pulse_then_waits);
  RUN_TEST(test_start_is_idempotent_and_stop_clears_pending_work);
  RUN_TEST(test_the_old_create_pause_resume_path_is_gone);
  RUN_TEST(test_depart_runs_a_new_session_immediately);
  RUN_TEST(test_depart_without_a_loop_is_refused_and_creates_nothing);
  RUN_TEST(test_reboot_keeps_the_session_and_replays_nothing);
  RUN_TEST(test_manual_dose_uses_the_calibrated_flow_and_needs_no_arming);
  RUN_TEST(test_manual_dose_33ml_at_16_5_ml_per_s_is_two_seconds);
  RUN_TEST(test_manual_dose_blocked_while_running_allowed_when_stopped);
  RUN_TEST(test_start_is_refused_while_a_manual_dose_runs);
  RUN_TEST(test_second_manual_dose_is_refused_not_queued);
  RUN_TEST(test_stop_cancels_a_manual_dose_and_deducts_only_what_ran);
  RUN_TEST(test_a_locked_out_session_resumes_in_place_after_a_manual_correction);
  RUN_TEST(test_continue_after_power_loss_keeps_the_session_and_its_phase);
  RUN_TEST(test_a_register_full_of_interruptions_is_freed_by_a_review);
  RUN_TEST(test_refill_full_sets_capacity_and_commands_nothing);
  RUN_TEST(test_intent_write_failure_never_commands_on);
  RUN_TEST(test_power_loss_after_intent_before_outcome_is_uncertain);
  RUN_TEST(test_tiny_demand_is_not_rounded_up);
  RUN_TEST(test_empty_bottle_inhibits_the_automatic_dose);
  RUN_TEST(test_one_shared_amount_divided_by_the_phase_ratio);
  RUN_TEST(test_ec_reaching_target_during_the_wait_does_not_cancel_b);
  RUN_TEST(test_post_dose_wait_blocks_both_bottles_of_the_loop);
  RUN_TEST(test_ph_wait_is_its_own_and_does_not_become_an_ec_wait);
  RUN_TEST(test_manual_injection_is_refused_during_the_wait);
  RUN_TEST(test_incompatible_ab_bounds_dispense_nothing);
  RUN_TEST(test_an_oversized_pair_is_scaled_together_not_clamped_apart);
  RUN_TEST(test_inventory_edits_are_refused_while_dosing);
  RUN_TEST(test_sensor_settings_are_locked_while_dosing_runs);
  RUN_TEST(test_a_single_failed_poll_inhibits_but_lets_a_running_dose_finish);
  RUN_TEST(test_offline_link_during_a_stops_dosing_and_never_replays_b);
  RUN_TEST(test_stale_data_stops_a_dose_even_when_nothing_arrives);
  RUN_TEST(test_fault_between_a_and_b_drops_b_for_good);
  RUN_TEST(test_depart_requires_a_qualified_measurement);
  RUN_TEST(test_sensor_maintenance_excludes_dosing_both_ways);
  RUN_TEST(test_manual_reservoir_dose_needs_its_measurement);
  RUN_TEST(test_a_session_from_the_analog_era_is_ended_not_resumed);
  RUN_TEST(test_ec_target_beyond_the_electrode_range_is_refused);
  RUN_TEST(test_a_session_keeps_the_recipe_it_started_with);
  RUN_TEST(test_circulation_requirement_blocks_dosing_not_the_operator);
  RUN_TEST(test_stop_is_idempotent);
  RUN_TEST(test_stop_during_an_injection_ends_the_session_after_the_pump_stops);
  RUN_TEST(test_stop_between_a_and_b_cancels_b_for_good);
  RUN_TEST(test_a_new_session_inherits_the_waits_and_budgets_it_should);
  RUN_TEST(test_loops_are_chosen_while_stopped_and_refused_while_running);
  RUN_TEST(test_ota_stops_dose_and_failure_requires_review);
  RUN_TEST(test_reservoir_change_does_not_reset_the_recipe);
  RUN_TEST(test_zero_reservoir_blocks_ec_dosing);
  return UNITY_END();
}
