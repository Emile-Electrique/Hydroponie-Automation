#include "actuator_service.h"

#include <esp_timer.h>

#include <atomic>
#include <cstring>

#include "hardware_profile.h"
#include "hc_records.h"
#include "phec_service.h"
#include "shared_state.h"
#include "time_service.h"

namespace actuator {
namespace {

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
// Guarded by g_mux.
hc::OutputArbiter g_arb;
uint8_t g_written = 0;       // mask last written to the pins
uint32_t g_timer_token = 0;  // dose the armed deadline belongs to

esp_timer_handle_t g_timer = NULL;
std::atomic<bool> g_circulation_on(false);
std::atomic<bool> g_infra_now(true);
std::atomic<int> g_reset_counters(-2);  // -2 none, -1 all, 0..3 one pump
// A light whose override reached its boundary; the control task clears it.

// Control task only.
hc::ScheduleConfig g_schedule;
bool g_schedule_set = false;
uint8_t g_circ_reason = hc::kCircOffSchedule;
bool g_time_valid = false;
uint64_t g_last_infra_us = 0;
uint64_t g_last_publish_us = 0;
uint64_t g_on_ms_total[4] = {0, 0, 0, 0};
uint64_t g_display_on_ms[4] = {0, 0, 0, 0};

inline uint64_t nowUs() { return (uint64_t)esp_timer_get_time(); }

// g_mux held: bring the pins to the commanded state. OFF writes go first, so a
// change never has an extra output ON in between.
void syncPinsLocked() {
  const uint8_t want = g_arb.commanded();
  const uint8_t diff = (uint8_t)(want ^ g_written);
  if (diff == 0) return;
  for (uint8_t ch = 0; ch < hc::kOutputCount; ++ch) {
    const uint8_t bit = (uint8_t)(1u << ch);
    if ((diff & bit) && !(want & bit)) hw::writeOutput(hw::kOutputPins[ch], false);
  }
  for (uint8_t ch = 0; ch < hc::kOutputCount; ++ch) {
    const uint8_t bit = (uint8_t)(1u << ch);
    if ((diff & bit) && (want & bit)) hw::writeOutput(hw::kOutputPins[ch], true);
  }
  g_written = want;
}

// esp_timer task. The token check inside the arbiter ignores a deadline that
// belongs to an older dose.
void deadlineCallback(void *) {
  portENTER_CRITICAL(&g_mux);
  g_arb.deadline(g_timer_token, nowUs());
  syncPinsLocked();
  portEXIT_CRITICAL(&g_mux);
}

void evaluateInfrastructure(uint64_t now) {
  uint32_t day = 0;
  uint16_t minute = 0;
  g_time_valid = g_time.calendar(now, &day, &minute);
  bool circ = false, l1 = false, l2 = false;
  uint8_t reason = hc::kCircOffAlwaysOff;
  if (g_schedule_set) {
    // Circulation is the operator's own selection: nothing else writes it.
    circ = g_schedule.circulation_on != 0;
    reason = circ ? hc::kCircOnAlwaysOn : hc::kCircOffAlwaysOff;
    // An override holds until the operator applies that light's schedule
     // again, so there is no expiry for the scheduler to detect.
    l1 = hc::lightRequiredState(g_schedule.light1, g_time_valid, minute);
    l2 = hc::lightRequiredState(g_schedule.light2, g_time_valid, minute);
    (void)day;
  }
  portENTER_CRITICAL(&g_mux);
  // Forced OFF while the outputs are suspended by TOUT ARRÊTER or by firmware
  // maintenance; interrupts a dose that requires circulation.
  g_arb.applyInfrastructure(circ, l1, l2, now);
  syncPinsLocked();
  const uint8_t owner = g_arb.owner();
  const bool suspended = g_arb.schedulesSuspended();
  const bool circ_on = g_arb.isOn(hc::kOutCirculation);
  portEXIT_CRITICAL(&g_mux);
  if (owner == hc::kOwnerMaintenance) {
    reason = hc::kCircOffMaintenance;
  } else if (suspended) {
    reason = hc::kCircOffSuspended;
  }
  g_circ_reason = reason;
  g_circulation_on.store(circ_on);
}

void publish() {
  ActuatorSnap a;
  memset(&a, 0, sizeof(a));
  portENTER_CRITICAL(&g_mux);
  a.commanded = g_arb.commanded();
  a.owner = g_arb.owner();
  a.generation = g_arb.generation();
  a.schedules_suspended = g_arb.schedulesSuspended();
  a.maintenance = g_arb.maintenance();
  for (uint8_t ch = 0; ch < hc::kOutputCount; ++ch) a.on_since_us[ch] = g_arb.onSinceUs(ch);
  a.active_action_id = g_arb.doseActionId();
  a.active_pump = g_arb.dosePump();
  a.active_duration_ms = g_arb.doseDurationMs();
  a.active_on_us = g_arb.doseOnUs();
  a.max_off_latency_us = g_arb.maxLatencyUs();
  a.last_off_latency_us = g_arb.lastLatencyUs();
  a.doses_started = g_arb.dosesStarted();
  a.doses_refused = g_arb.dosesRefused();
  a.stop_requests = g_arb.stops();
  portEXIT_CRITICAL(&g_mux);
  a.lease = false;  // the dosing circulation lease is retired
  a.schedule_time_valid = g_time_valid;
  a.circulation_reason = g_circ_reason;
  for (int p = 0; p < 4; ++p) {
    a.on_ms_total[p] = g_on_ms_total[p];
    a.display_on_ms[p] = g_display_on_ms[p];
  }
  if (!g_state.lock(20)) return;
  g_state.mut().act = a;
  g_state.unlock();
}

}  // namespace

bool begin() {
  hw::configureOutputs();
  portENTER_CRITICAL(&g_mux);
  g_arb.reset();
  g_written = 0;  // configureOutputs() left every pin at its inactive level
  portEXIT_CRITICAL(&g_mux);
  esp_timer_create_args_t args;
  memset(&args, 0, sizeof(args));
  args.callback = &deadlineCallback;
  args.dispatch_method = ESP_TIMER_TASK;
  args.name = "dose_deadline";
  if (esp_timer_create(&args, &g_timer) != ESP_OK) return false;
  publish();
  return true;
}

void service(uint64_t now_us) {
  // Backstop for the deadline timer.
  portENTER_CRITICAL(&g_mux);
  if (g_arb.doseActive()) {
    g_arb.deadline(g_arb.doseToken(), now_us);
    syncPinsLocked();
  }
  portEXIT_CRITICAL(&g_mux);
  const int reset = g_reset_counters.exchange(-2);
  if (reset == -1) {
    memset(g_display_on_ms, 0, sizeof(g_display_on_ms));
  } else if (reset >= 0 && reset < 4) {
    g_display_on_ms[reset] = 0;
  }
  if (g_infra_now.exchange(false) || g_last_infra_us == 0 || now_us - g_last_infra_us >= 1000000ull) {
    g_last_infra_us = now_us;
    evaluateInfrastructure(now_us);
  }
  if (g_last_publish_us == 0 || now_us - g_last_publish_us >= 250000ull) {
    g_last_publish_us = now_us;
    publish();
  }
}

void setSchedule(const hc::ScheduleConfig &s) {
  g_schedule = s;
  g_schedule_set = true;
  g_infra_now.store(true);
}

uint8_t startDose(const hc::DoseCommand &cmd) {
  uint32_t token = 0;
  portENTER_CRITICAL(&g_mux);
  const uint8_t r = g_arb.startDose(cmd.action_id, cmd.pump, cmd.duration_ms, cmd.require_circulation, nowUs(), &token);
  if (r == hc::kStartAccepted) {
    g_timer_token = token;
    syncPinsLocked();
  }
  portEXIT_CRITICAL(&g_mux);
  if (r == hc::kStartAccepted && g_timer != NULL) {
    esp_timer_stop(g_timer);
    esp_timer_start_once(g_timer, (uint64_t)cmd.duration_ms * 1000ull);
  }
  return r;
}

bool takeFinishedDose(hc::DoseRecord *out) {
  portENTER_CRITICAL(&g_mux);
  const bool got = g_arb.takeFinishedDose(out);
  portEXIT_CRITICAL(&g_mux);
  if (!got) return false;
  if (g_timer != NULL) esp_timer_stop(g_timer);
  if (out->pump < 4) {
    g_on_ms_total[out->pump] += out->elapsed_ms;
    g_display_on_ms[out->pump] += out->elapsed_ms;
    phec::simDelivery(out->pump, out->elapsed_ms);
  }
  return true;
}

void requestStop(uint8_t reason) {
  portENTER_CRITICAL(&g_mux);
  g_arb.stopDosing(reason, nowUs());
  syncPinsLocked();
  portEXIT_CRITICAL(&g_mux);
}

void allOff() {
  portENTER_CRITICAL(&g_mux);
  g_arb.allOff(nowUs());
  syncPinsLocked();
  portEXIT_CRITICAL(&g_mux);
  g_circulation_on.store(false);
  g_infra_now.store(true);
}

void setSchedulesSuspended(bool suspended) {
  portENTER_CRITICAL(&g_mux);
  g_arb.setSchedulesSuspended(suspended);
  portEXIT_CRITICAL(&g_mux);
  g_infra_now.store(true);
}

bool schedulesSuspended() {
  portENTER_CRITICAL(&g_mux);
  const bool s = g_arb.schedulesSuspended();
  portEXIT_CRITICAL(&g_mux);
  return s;
}

uint32_t generation() {
  portENTER_CRITICAL(&g_mux);
  const uint32_t g = g_arb.generation();
  portEXIT_CRITICAL(&g_mux);
  return g;
}

uint8_t owner() {
  portENTER_CRITICAL(&g_mux);
  const uint8_t o = g_arb.owner();
  portEXIT_CRITICAL(&g_mux);
  return o;
}

uint8_t commanded() {
  portENTER_CRITICAL(&g_mux);
  const uint8_t c = g_arb.commanded();
  portEXIT_CRITICAL(&g_mux);
  return c;
}

uint64_t onSinceUs(uint8_t channel) {
  portENTER_CRITICAL(&g_mux);
  const uint64_t since = g_arb.onSinceUs(channel);
  portEXIT_CRITICAL(&g_mux);
  return since;
}

uint8_t busyPumps() { return (uint8_t)(commanded() & 0x0F); }

void setMaintenance(bool on) {
  portENTER_CRITICAL(&g_mux);
  g_arb.setMaintenance(on, nowUs());
  syncPinsLocked();
  portEXIT_CRITICAL(&g_mux);
  if (on) g_circulation_on.store(false);
  g_infra_now.store(true);
}

void resetDisplayCounters(int pump) { g_reset_counters.store(pump < 0 ? -1 : pump); }

bool circulationCommanded() { return g_circulation_on.load(); }

}  // namespace actuator
