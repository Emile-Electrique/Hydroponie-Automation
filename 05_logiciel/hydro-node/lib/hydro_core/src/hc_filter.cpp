#include "hc_filter.h"

namespace hc {

// ===========================================================================
//  Median5
// ===========================================================================
void Median5::reset() {
  for (int i = 0; i < 5; ++i) values_[i] = 0;
  count_ = 0;
  next_ = 0;
  last_ms_ = 0;
  have_last_ = false;
}

int32_t Median5::push(int32_t value, uint64_t mono_ms, uint32_t max_gap_ms) {
  if (have_last_ && (mono_ms < last_ms_ || mono_ms - last_ms_ > max_gap_ms)) {
    reset();
  }
  values_[next_] = value;
  next_ = (uint8_t)((next_ + 1) % 5);
  if (count_ < 5) ++count_;
  last_ms_ = mono_ms;
  have_last_ = true;

  int32_t sorted[5];
  // Before the ring wraps the valid entries are 0..count_-1; afterwards all
  // five slots hold the most recent values. Order is irrelevant for a median.
  for (uint8_t i = 0; i < count_; ++i) sorted[i] = values_[i];
  for (uint8_t i = 1; i < count_; ++i) {
    int32_t key = sorted[i];
    int j = (int)i - 1;
    while (j >= 0 && sorted[j] > key) {
      sorted[j + 1] = sorted[j];
      --j;
    }
    sorted[j + 1] = key;
  }
  // Lower median for even counts: deterministic and never interpolated.
  return sorted[(count_ - 1) / 2];
}

// ===========================================================================
//  StabilityWindow
// ===========================================================================
void StabilityWindow::reset() {
  head_ = 0;
  count_ = 0;
}

bool StabilityWindow::last(uint64_t *mono_ms, int32_t *value) const {
  if (count_ == 0) return false;
  const uint16_t idx = (uint16_t)((head_ + count_ - 1) % kCapacity);
  *mono_ms = (uint64_t)t_ds_[idx] * 100ull;
  *value = v_[idx];
  return true;
}

void StabilityWindow::push(uint64_t mono_ms, int32_t value, uint32_t max_gap_ms) {
  uint64_t last_ms = 0;
  int32_t last_value = 0;
  if (last(&last_ms, &last_value)) {
    // Stored times are quantized to 100 ms, so a slightly smaller mono_ms is
    // the same instant; anything else out of order, or a gap, restarts.
    if (mono_ms < last_ms) {
      if (last_ms - mono_ms > 100) reset();
    } else if (mono_ms - last_ms > (uint64_t)max_gap_ms) {
      reset();
    }
  }
  const uint32_t ds = (uint32_t)(mono_ms / 100ull);
  if (count_ == kCapacity) {
    head_ = (uint16_t)((head_ + 1) % kCapacity);
    --count_;
  }
  const uint16_t idx = (uint16_t)((head_ + count_) % kCapacity);
  t_ds_[idx] = ds;
  v_[idx] = value;
  ++count_;
}

StabilityResult StabilityWindow::evaluate(uint64_t now_ms, uint32_t window_ms,
                                          uint32_t expected_period_ms, uint32_t max_gap_ms,
                                          int32_t max_range,
                                          int32_t max_abs_slope_per_min) const {
  StabilityResult r;
  r.covered = false;
  r.stable = false;
  r.samples = 0;
  r.min_value = 0;
  r.max_value = 0;
  r.range = 0;
  r.mean = 0;
  r.slope_per_min = 0;
  r.largest_gap_ms = 0;
  if (count_ == 0 || now_ms < window_ms) return r;

  const uint64_t start_ms = now_ms - window_ms;
  // Find the first sample inside the window.
  uint16_t first = 0;
  bool found = false;
  for (uint16_t i = 0; i < count_; ++i) {
    const uint16_t idx = (uint16_t)((head_ + i) % kCapacity);
    if ((uint64_t)t_ds_[idx] * 100ull >= start_ms) {
      first = i;
      found = true;
      break;
    }
  }
  if (!found) return r;

  uint64_t prev_ms = 0;
  int64_t sum_x = 0, sum_y = 0, sum_xx = 0, sum_xy = 0;
  uint16_t n = 0;
  const uint16_t idx0 = (uint16_t)((head_ + first) % kCapacity);
  const uint32_t x0 = t_ds_[idx0];
  const int32_t y0 = v_[idx0];
  int64_t sum_raw = 0;
  for (uint16_t i = first; i < count_; ++i) {
    const uint16_t idx = (uint16_t)((head_ + i) % kCapacity);
    const uint64_t t_ms = (uint64_t)t_ds_[idx] * 100ull;
    if (t_ms > now_ms + 100) break;
    const int32_t v = v_[idx];
    if (n == 0) {
      r.min_value = v;
      r.max_value = v;
      // Gap between the window start and the first sample.
      r.largest_gap_ms = (uint32_t)(t_ms - start_ms);
    } else {
      if (v < r.min_value) r.min_value = v;
      if (v > r.max_value) r.max_value = v;
      const uint32_t gap = (uint32_t)(t_ms - prev_ms);
      if (gap > r.largest_gap_ms) r.largest_gap_ms = gap;
    }
    prev_ms = t_ms;
    const int64_t x = (int64_t)(t_ds_[idx] - x0);
    const int64_t y = (int64_t)v - (int64_t)y0;
    sum_x += x;
    sum_y += y;
    sum_xx += x * x;
    sum_xy += x * y;
    sum_raw += v;
    ++n;
  }
  if (n == 0) return r;
  const uint32_t tail_gap = now_ms > prev_ms ? (uint32_t)(now_ms - prev_ms) : 0;
  if (tail_gap > r.largest_gap_ms) r.largest_gap_ms = tail_gap;

  r.samples = n;
  r.range = r.max_value - r.min_value;
  r.mean = (int32_t)(sum_raw / (int64_t)n);

  const uint32_t expected = expected_period_ms > 0 ? window_ms / expected_period_ms : 0;
  const bool enough = expected == 0 || (uint32_t)n * 10u >= expected * 7u;
  r.covered = enough && n >= 3 && r.largest_gap_ms <= max_gap_ms;
  if (!r.covered) return r;

  const int64_t den = (int64_t)n * sum_xx - sum_x * sum_x;
  int64_t num = (int64_t)n * sum_xy - sum_x * sum_y;
  if (den <= 0) {
    r.covered = false;
    return r;
  }
  // slope per decisecond = num/den; per minute = 600 * num / den
  const int64_t scaled = num * 600;
  r.slope_per_min = (int32_t)(scaled >= 0 ? (scaled + den / 2) / den : (scaled - den / 2) / den);
  const int64_t abs_scaled = scaled < 0 ? -scaled : scaled;
  const bool trend_ok = abs_scaled <= (int64_t)max_abs_slope_per_min * den;
  r.stable = trend_ok && r.range <= max_range;
  return r;
}

}  // namespace hc
