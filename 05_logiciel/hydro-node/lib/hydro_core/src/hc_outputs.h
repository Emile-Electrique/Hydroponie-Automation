// hc_outputs.h -- ownership and arbitration of the eight physical outputs.
//
//   channel  instance          GPIO  meaning
//   0..3     pump-1..pump-4    4, 2, 15, 16   peristaltic dosing pumps (P1-P4)
//   4        circulation-0     25    circulation pump relay
//   5        light-1           26    light relay 1
//   6        light-2           27    light relay 2
//   7        spare-mosfet-0    17    unused MOSFET gate output, not connected
//
// The channel number is also the bit position in every output mask.
//
// Pure and deterministic: the actuator service calls it under its critical
// section and writes the GPIO levels it reports; host tests drive it with
// explicit microsecond time.
//
// Owners:
//   automatic    finite doses (one dosing pump at a time, each with a deadline)
//                and the light/circulation states the operator asked for
//   maintenance  (OTA) every output OFF, doses refused
//
// There is no manual ownership: a dosing pump is ALWAYS bounded by a deadline,
// so no path can leave one ON indefinitely.
//
// Generation: a counter bumped by every stop. A dose carries a token; a
// deadline for an older token is ignored, so an old timer can never switch off
// an output that a later command turned ON.
//
// Outputs suspended: set by TOUT ARRÊTER, cleared only by an explicit operator
// output request. While set, circulation and lights stay OFF.

#pragma once

#include <cstddef>
#include <cstdint>

namespace hc {

enum OutputChannel : uint8_t {
  kOutPump1 = 0,
  kOutPump2 = 1,
  kOutPump3 = 2,
  kOutPump4 = 3,
  kOutCirculation = 4,
  kOutLight1 = 5,
  kOutLight2 = 6,
  kOutSpare = 7,
  kOutputCount = 8,
};
static const uint8_t kPumpOutputMask = 0x0F;

const char *outputInstanceName(uint8_t channel);  // "pump-1" ... "spare-mosfet-0"
bool outputFromInstanceName(const char *name, uint8_t *channel);

// Value 1 was the retired manual ownership. It is never produced any more and
// is not reused, so an archived record still reads correctly.
enum OutputOwner : uint8_t {
  kOwnerAutomatic = 0,
  kOwnerManual = 1,  // retired
  kOwnerMaintenance = 2,
};
const char *outputOwnerName(uint8_t owner);

enum DoseStartResult : uint8_t {
  kStartAccepted = 0,
  kStartManualMode = 1,  // retired
  kStartMaintenance = 2,
  kStartBusy = 3,
  kStartInvalid = 4,
  kStartNoCirculation = 5,
};
const char *doseStartResultName(uint8_t r);

// A finished finite dose, reported exactly once.
struct DoseRecord {
  uint32_t action_id;
  uint8_t pump;
  uint32_t elapsed_ms;  // measured ON time
  bool interrupted;
  uint8_t stop_reason;  // StopReason, kStopNone when the deadline ended it
};

class OutputArbiter {
public:
  OutputArbiter();
  void reset();  // every output OFF, automatic ownership, generation 1

  uint8_t commanded() const { return commanded_; }
  uint8_t owner() const;
  bool maintenance() const { return maintenance_; }
  uint32_t generation() const { return generation_; }
  bool schedulesSuspended() const { return schedules_suspended_; }
  bool isOn(uint8_t channel) const { return channel < kOutputCount && (commanded_ & (1u << channel)) != 0; }
  // Start time (µs) of the current ON state of a channel, 0 when it is OFF.
  uint64_t onSinceUs(uint8_t channel) const;

  void allOff(uint64_t now_us);      // all eight outputs, suspends lights and circulation
  void stopDosing(uint8_t reason, uint64_t now_us);  // pumps P1-P4 only
  void setMaintenance(bool on, uint64_t now_us);
  void setSchedulesSuspended(bool suspended) { schedules_suspended_ = suspended; }

  // Finite dose: the only way a dosing pump is ever commanded ON.
  uint8_t startDose(uint32_t action_id, uint8_t pump, uint32_t duration_ms, bool require_circulation,
                    uint64_t now_us, uint32_t *token);
  // Deadline timer or backstop: true when the dose identified by `token` was
  // switched OFF by this call.
  bool deadline(uint32_t token, uint64_t now_us);
  bool takeFinishedDose(DoseRecord *out);
  bool doseActive() const { return dose_active_; }
  uint32_t doseToken() const { return dose_token_; }
  uint8_t dosePump() const { return dose_active_ ? dose_pump_ : 0xFF; }
  uint32_t doseActionId() const { return dose_active_ ? dose_action_id_ : 0; }
  uint32_t doseDurationMs() const { return dose_active_ ? dose_duration_ms_ : 0; }
  uint64_t doseOnUs() const { return dose_active_ ? dose_on_us_ : 0; }
  uint64_t doseDeadlineUs() const { return dose_on_us_ + (uint64_t)dose_duration_ms_ * 1000ull; }

  // Desired circulation and light states, resolved by the caller from the
  // operator's selection, each light's schedule and its override. Ignored under
  // maintenance; OFF while the outputs are suspended. Interrupts a dose that
  // requires circulation.
  void applyInfrastructure(bool circulation, bool light1, bool light2, uint64_t now_us);

  uint32_t lastLatencyUs() const { return last_latency_us_; }
  uint32_t maxLatencyUs() const { return max_latency_us_; }
  uint32_t dosesStarted() const { return doses_started_; }
  uint32_t dosesRefused() const { return doses_refused_; }
  uint32_t stops() const { return stops_; }

private:
  void write(uint8_t channel, bool on, uint64_t now_us);
  void allOutputsOff(uint64_t now_us);
  void interruptDose(uint8_t reason, uint64_t now_us);

  uint8_t commanded_;
  bool maintenance_;
  bool schedules_suspended_;
  uint32_t generation_;
  uint64_t on_since_us_[kOutputCount];

  bool dose_active_;
  bool dose_finished_;
  uint32_t dose_action_id_;
  uint8_t dose_pump_;
  uint32_t dose_duration_ms_;
  uint64_t dose_on_us_;
  uint64_t dose_off_us_;
  bool dose_interrupted_;
  uint8_t dose_stop_reason_;
  bool dose_require_circulation_;
  uint32_t dose_token_;
  uint32_t next_token_;

  uint32_t last_latency_us_;
  uint32_t max_latency_us_;
  uint32_t doses_started_;
  uint32_t doses_refused_;
  uint32_t stops_;
};

}  // namespace hc
