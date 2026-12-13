#include "hc_outputs.h"

#include <cstring>

#include "hc_config.h"
#include "hc_types.h"

namespace hc {
namespace {

const char *const kInstanceNames[kOutputCount] = {"pump-1",        "pump-2",  "pump-3",  "pump-4",
                                                  "circulation-0", "light-1", "light-2", "spare-mosfet-0"};

inline uint8_t bitFor(uint8_t channel) { return (uint8_t)(1u << channel); }

}  // namespace

const char *outputInstanceName(uint8_t channel) {
  return channel < kOutputCount ? kInstanceNames[channel] : "unknown";
}

bool outputFromInstanceName(const char *name, uint8_t *channel) {
  if (name == NULL) return false;
  for (uint8_t i = 0; i < kOutputCount; ++i) {
    if (strcmp(name, kInstanceNames[i]) == 0) {
      *channel = i;
      return true;
    }
  }
  return false;
}

const char *outputOwnerName(uint8_t owner) {
  switch (owner) {
  case kOwnerManual: return "manual";
  case kOwnerMaintenance: return "maintenance";
  default: return "automatic";
  }
}

const char *doseStartResultName(uint8_t r) {
  switch (r) {
  case kStartAccepted: return "accepted";
  case kStartManualMode: return "manual_mode_owns_outputs";
  case kStartMaintenance: return "maintenance_in_progress";
  case kStartBusy: return "another_dosing_pump_active";
  case kStartInvalid: return "invalid_dose_command";
  case kStartNoCirculation: return "circulation_not_commanded";
  default: return "unknown";
  }
}

OutputArbiter::OutputArbiter() { reset(); }

void OutputArbiter::reset() {
  commanded_ = 0;

  maintenance_ = false;
  schedules_suspended_ = false;
  generation_ = 1;
  for (int i = 0; i < kOutputCount; ++i) {
    on_since_us_[i] = 0;
  }
  dose_active_ = false;
  dose_finished_ = false;
  dose_action_id_ = 0;
  dose_pump_ = 0xFF;
  dose_duration_ms_ = 0;
  dose_on_us_ = 0;
  dose_off_us_ = 0;
  dose_interrupted_ = false;
  dose_stop_reason_ = kStopNone;
  dose_require_circulation_ = false;
  dose_token_ = 0;
  next_token_ = 0;
  last_latency_us_ = 0;
  max_latency_us_ = 0;
  doses_started_ = 0;
  doses_refused_ = 0;
  stops_ = 0;
}

uint8_t OutputArbiter::owner() const {
  if (maintenance_) return kOwnerMaintenance;
  return kOwnerAutomatic;
}

uint64_t OutputArbiter::onSinceUs(uint8_t channel) const {
  return channel < kOutputCount && isOn(channel) ? on_since_us_[channel] : 0;
}

void OutputArbiter::write(uint8_t channel, bool on, uint64_t now_us) {
  const uint8_t b = bitFor(channel);
  const bool was = (commanded_ & b) != 0;
  if (was == on) return;
  if (on) {
    commanded_ |= b;
    on_since_us_[channel] = now_us;
    return;
  }
  commanded_ &= (uint8_t)~b;
  on_since_us_[channel] = 0;
}

void OutputArbiter::allOutputsOff(uint64_t now_us) {
  for (uint8_t ch = 0; ch < kOutputCount; ++ch) write(ch, false, now_us);
}

void OutputArbiter::interruptDose(uint8_t reason, uint64_t now_us) {
  if (!dose_active_) return;
  write(dose_pump_, false, now_us);
  dose_active_ = false;
  dose_finished_ = true;
  dose_interrupted_ = true;
  dose_stop_reason_ = reason;
  dose_off_us_ = now_us;
}

void OutputArbiter::allOff(uint64_t now_us) {
  interruptDose(kStopAllOff, now_us);
  allOutputsOff(now_us);
  schedules_suspended_ = true;
  ++generation_;
  ++stops_;
}

void OutputArbiter::stopDosing(uint8_t reason, uint64_t now_us) {
  interruptDose(reason, now_us);
  for (uint8_t ch = 0; ch < 4; ++ch) write(ch, false, now_us);
  ++generation_;
  ++stops_;
}

void OutputArbiter::setMaintenance(bool on, uint64_t now_us) {
  if (on) {
    interruptDose(kStopOta, now_us);
    allOutputsOff(now_us);
  }
  maintenance_ = on;
  ++generation_;
}

uint8_t OutputArbiter::startDose(uint32_t action_id, uint8_t pump, uint32_t duration_ms, bool require_circulation,
                                 uint64_t now_us, uint32_t *token) {
  uint8_t r = kStartAccepted;
  if (maintenance_) {
    r = kStartMaintenance;
  } else if (action_id == 0 || pump >= 4 || duration_ms == 0 || duration_ms > kHardMaxPumpRunMs) {
    r = kStartInvalid;
  } else if (dose_active_ || dose_finished_) {
    r = kStartBusy;
  } else if (require_circulation && !isOn(kOutCirculation)) {
    r = kStartNoCirculation;
  }
  if (r != kStartAccepted) {
    ++doses_refused_;
    return r;
  }
  dose_active_ = true;
  dose_finished_ = false;
  dose_action_id_ = action_id;
  dose_pump_ = pump;
  dose_duration_ms_ = duration_ms;
  dose_on_us_ = now_us;
  dose_off_us_ = 0;
  dose_interrupted_ = false;
  dose_stop_reason_ = kStopNone;
  dose_require_circulation_ = require_circulation;
  dose_token_ = ++next_token_;
  if (dose_token_ == 0) dose_token_ = ++next_token_;
  write(pump, true, now_us);
  ++doses_started_;
  if (token != NULL) *token = dose_token_;
  return kStartAccepted;
}

bool OutputArbiter::deadline(uint32_t token, uint64_t now_us) {
  if (!dose_active_ || token != dose_token_) return false;
  const uint64_t due = doseDeadlineUs();
  if (now_us < due) return false;
  write(dose_pump_, false, now_us);
  dose_active_ = false;
  dose_finished_ = true;
  dose_interrupted_ = false;
  dose_stop_reason_ = kStopNone;
  dose_off_us_ = now_us;
  const uint64_t late = now_us - due;
  last_latency_us_ = late > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)late;
  if (last_latency_us_ > max_latency_us_) max_latency_us_ = last_latency_us_;
  return true;
}

bool OutputArbiter::takeFinishedDose(DoseRecord *out) {
  if (!dose_finished_) return false;
  out->action_id = dose_action_id_;
  out->pump = dose_pump_;
  const uint64_t us = dose_off_us_ > dose_on_us_ ? dose_off_us_ - dose_on_us_ : 0;
  const uint64_t ms = (us + 500ull) / 1000ull;
  out->elapsed_ms = ms > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)ms;
  out->interrupted = dose_interrupted_;
  out->stop_reason = dose_stop_reason_;
  dose_finished_ = false;
  dose_action_id_ = 0;
  dose_pump_ = 0xFF;
  return true;
}

void OutputArbiter::applyInfrastructure(bool circulation, bool light1, bool light2, uint64_t now_us) {
  if (maintenance_) return;
  if (schedules_suspended_) {
    circulation = false;
    light1 = false;
    light2 = false;
  }
  write(kOutCirculation, circulation, now_us);
  write(kOutLight1, light1, now_us);
  write(kOutLight2, light2, now_us);
  write(kOutSpare, false, now_us);  // no automatic owner for the spare output
  if (dose_active_ && dose_require_circulation_ && !circulation) interruptDose(kStopCirculation, now_us);
}

}  // namespace hc
