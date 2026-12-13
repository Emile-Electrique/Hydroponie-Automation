// hc_filter.h -- bounded measurement filtering, stability and persistence
// windows. Pure logic: no GPIO, no clocks (callers pass monotonic time).
//
// Freshness is established from SUCCESSFUL ACQUISITIONS, never from a value
// changing: identical quantized readings are legitimate. A gap longer than
// the freshness limit clears the windows, so a cached value or missing samples
// can never count as evidence of stability.

#pragma once

#include <cstdint>

namespace hc {

// Median of the last (up to) five accepted values. Resets on invalid input or
// when the time since the previous value exceeds max_gap_ms.
class Median5 {
public:
  Median5() { reset(); }
  void reset();
  // Returns the filtered value for this input.
  int32_t push(int32_t value, uint64_t mono_ms, uint32_t max_gap_ms);
  uint8_t count() const { return count_; }

private:
  int32_t values_[5];
  uint8_t count_;
  uint8_t next_;
  uint64_t last_ms_;
  bool have_last_;
};

struct StabilityResult {
  bool covered;     // full, fresh coverage of the requested window
  bool stable;      // covered AND range AND trend within limits
  uint16_t samples;
  int32_t min_value;
  int32_t max_value;
  int32_t range;
  int32_t mean;
  // Least-squares slope in value-units per minute (rounded); valid when covered.
  int32_t slope_per_min;
  uint32_t largest_gap_ms;
};

class StabilityWindow {
public:
  enum { kCapacity = 640 };

  StabilityWindow() { reset(); }
  void reset();
  // mono_ms must be non-decreasing. A push after a gap > max_gap clears the
  // older samples first (the caller normally also resets on invalid input).
  void push(uint64_t mono_ms, int32_t value, uint32_t max_gap_ms);

  StabilityResult evaluate(uint64_t now_ms, uint32_t window_ms, uint32_t expected_period_ms,
                           uint32_t max_gap_ms, int32_t max_range,
                           int32_t max_abs_slope_per_min) const;

  uint16_t size() const { return count_; }
  bool last(uint64_t *mono_ms, int32_t *value) const;

private:
  // deciseconds since boot keep the ring at 8 bytes per sample
  uint32_t t_ds_[kCapacity];
  int32_t v_[kCapacity];
  uint16_t head_;  // index of the oldest sample
  uint16_t count_;
};

// Tracks how long a condition has been continuously true across valid,
// consecutive observations.
class PersistenceTracker {
public:
  PersistenceTracker() : active_(false), since_ms_(0) {}
  void reset() {
    active_ = false;
    since_ms_ = 0;
  }
  void update(bool condition, uint64_t now_ms) {
    if (!condition) {
      active_ = false;
      return;
    }
    if (!active_) {
      active_ = true;
      since_ms_ = now_ms;
    }
  }
  bool active() const { return active_; }
  uint64_t since() const { return since_ms_; }
  uint64_t durationMs(uint64_t now_ms) const {
    return (active_ && now_ms >= since_ms_) ? now_ms - since_ms_ : 0;
  }
  bool persisted(uint64_t now_ms, uint32_t required_ms) const {
    return active_ && durationMs(now_ms) >= required_ms;
  }

private:
  bool active_;
  uint64_t since_ms_;
};

}  // namespace hc
