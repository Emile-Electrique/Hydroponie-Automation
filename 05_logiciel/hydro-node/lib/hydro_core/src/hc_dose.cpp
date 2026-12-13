#include "hc_dose.h"

namespace hc {

const char *doseCheckName(uint8_t c) {
  switch (c) {
  case kDoseOk: return "ok";
  case kDoseZeroAmount: return "zero_amount";
  case kDoseRateUnset: return "delivery_rate_unset";
  case kDosePulseRangeUnset: return "reliable_pulse_range_unset";
  case kDoseBelowMinPulse: return "below_minimum_reliable_pulse";
  case kDoseAboveMaxPulse: return "above_maximum_pulse";
  case kDoseAboveHardCeiling: return "above_hardware_runtime_ceiling";
  case kDoseAboveActionLimit: return "above_per_action_limit";
  case kDoseHourBudget: return "hourly_budget_exhausted";
  case kDoseDayBudget: return "daily_budget_exhausted";
  case kDoseBatchBudget: return "batch_budget_exhausted";
  case kDoseBottleEmpty: return "bottle_estimated_empty";
  case kDoseLimitsUnset: return "dose_limits_unset";
  case kDosePhPulseLimit: return "ph_pulse_daily_limit";
  case kDoseTooManyStages: return "too_many_startup_stages";
  case kDoseRoleUnassigned: return "pump_role_unassigned";
  case kDoseAboveManualLimit: return "above_manual_runtime_limit";
  case kDoseLedgerFull: return "dose_ledger_capacity";
  case kDoseFeedLimit: return "feeding_daily_limit";
  case kDoseInventoryUnknown: return "bottle_inventory_unknown";
  case kDoseBelowMinAction: return "below_minimum_per_dose";
  case kDoseRatioInfeasible: return "ratio_bounds_incompatible";
  case kDosePostDoseWait: return "post_dose_wait_not_elapsed";
  default: return "unknown";
  }
}

bool durationForVolume(uint32_t ul, uint32_t rate_ul_per_s, uint32_t *duration_ms) {
  if (rate_ul_per_s == 0 || rate_ul_per_s == kUnsetU32) return false;
  const uint64_t num = (uint64_t)ul * 1000ull + (uint64_t)rate_ul_per_s / 2ull;
  const uint64_t ms = num / (uint64_t)rate_ul_per_s;
  if (ms > 0xFFFFFFFEull) return false;
  *duration_ms = (uint32_t)ms;
  return true;
}

uint32_t volumeForDuration(uint32_t ms, uint32_t rate_ul_per_s) {
  if (rate_ul_per_s == kUnsetU32) return kUnsetU32;
  const uint64_t ul = ((uint64_t)ms * (uint64_t)rate_ul_per_s + 500ull) / 1000ull;
  return ul > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)ul;
}

uint32_t scaleByVolume(uint32_t ul_per_l, uint32_t volume_ml) {
  if (ul_per_l == kUnsetU32) return kUnsetU32;
  const uint64_t ul = ((uint64_t)ul_per_l * (uint64_t)volume_ml + 500ull) / 1000ull;
  return ul > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)ul;
}

uint8_t planVolumePulse(const PumpConfig &p, uint32_t ul, uint32_t *duration_ms) {
  if (ul == 0) return kDoseZeroAmount;
  if (!isSetU32(p.rate_ul_per_s)) return kDoseRateUnset;
  if (!isSetU32(p.min_pulse_ms) || !isSetU32(p.max_pulse_ms)) return kDosePulseRangeUnset;
  if (isSetU32(p.min_action_ul) && ul < p.min_action_ul) return kDoseBelowMinAction;
  if (isSetU32(p.max_action_ul) && ul > p.max_action_ul) return kDoseAboveActionLimit;
  uint32_t ms = 0;
  if (!durationForVolume(ul, p.rate_ul_per_s, &ms)) return kDoseAboveHardCeiling;
  if (ms < p.min_pulse_ms) return kDoseBelowMinPulse;
  if (ms > kHardMaxPumpRunMs) return kDoseAboveHardCeiling;
  if (ms > p.max_pulse_ms) return kDoseAboveMaxPulse;
  *duration_ms = ms;
  return kDoseOk;
}

bool pumpDoseWindow(const PumpConfig &p, DoseWindow *out) {
  if (!isSetU32(p.rate_ul_per_s) || p.rate_ul_per_s == 0) return false;
  if (!isSetU32(p.min_pulse_ms) || !isSetU32(p.max_pulse_ms)) return false;
  if (!isSetU32(p.max_action_ul)) return false;  // a ceiling is required
  // Volume equivalents of the reliable pulse range. The minimum rounds UP and
  // the maximum rounds DOWN, so a rounded duration can never fall outside the
  // pulse range the pump was measured on.
  const uint64_t rate = p.rate_ul_per_s;
  const uint64_t pulse_lo = ((uint64_t)p.min_pulse_ms * rate + 999ull) / 1000ull;
  const uint32_t ceiling_ms = p.max_pulse_ms < kHardMaxPumpRunMs ? p.max_pulse_ms : kHardMaxPumpRunMs;
  const uint64_t pulse_hi = ((uint64_t)ceiling_ms * rate) / 1000ull;
  // An unset minimum per dose is not zero: the smallest reliable pulse is
  // still a floor, because a shorter run does not deliver predictably.
  uint64_t lo = isSetU32(p.min_action_ul) && (uint64_t)p.min_action_ul > pulse_lo
                    ? (uint64_t)p.min_action_ul : pulse_lo;
  uint64_t hi = (uint64_t)p.max_action_ul < pulse_hi ? (uint64_t)p.max_action_ul : pulse_hi;
  if (lo == 0) lo = 1;
  if (hi < lo) return false;
  out->lo_ul = (uint32_t)lo;
  out->hi_ul = (uint32_t)(hi > 0xFFFFFFFEull ? 0xFFFFFFFEull : hi);
  return true;
}

namespace {
// Smallest total T with T * num / den >= bound, and largest with <= bound.
uint64_t totalForShareAtLeast(uint64_t bound, uint64_t num, uint64_t den) {
  if (num == 0) return 0;
  return (bound * den + num - 1) / num;  // ceil
}
uint64_t totalForShareAtMost(uint64_t bound, uint64_t num, uint64_t den) {
  if (num == 0) return 0xFFFFFFFFFFFFull;
  return (bound * den) / num;            // floor
}
}  // namespace

uint8_t planEcPair(const PumpConfig &pa, const PumpConfig &pb, uint32_t ratio_a, uint32_t ratio_b,
                   uint32_t preferred_total_ul, const DoseWindow *cap_a, const DoseWindow *cap_b,
                   PairPlan *out) {
  out->a_ul = 0;
  out->b_ul = 0;
  out->total_ul = 0;
  out->scaled = false;
  const uint64_t den = (uint64_t)ratio_a + (uint64_t)ratio_b;
  if (den == 0) return kDoseLimitsUnset;
  if (preferred_total_ul == 0) return kDoseZeroAmount;

  // The feasible band of totals is the intersection of what each participating
  // bottle allows, expressed on the SAME axis: the combined volume.
  uint64_t lo = 1;
  uint64_t hi = 0xFFFFFFFEull;
  if (ratio_a > 0) {
    DoseWindow wa;
    if (!pumpDoseWindow(pa, &wa)) {
      return isSetU32(pa.rate_ul_per_s) ? (uint8_t)kDoseLimitsUnset : (uint8_t)kDoseRateUnset;
    }
    if (cap_a != NULL) {
      if (cap_a->lo_ul > wa.lo_ul) wa.lo_ul = cap_a->lo_ul;
      if (cap_a->hi_ul < wa.hi_ul) wa.hi_ul = cap_a->hi_ul;
      if (wa.hi_ul < wa.lo_ul) return kDoseRatioInfeasible;
    }
    const uint64_t l = totalForShareAtLeast(wa.lo_ul, ratio_a, den);
    const uint64_t h = totalForShareAtMost(wa.hi_ul, ratio_a, den);
    if (l > lo) lo = l;
    if (h < hi) hi = h;
  }
  if (ratio_b > 0) {
    DoseWindow wb;
    if (!pumpDoseWindow(pb, &wb)) {
      return isSetU32(pb.rate_ul_per_s) ? (uint8_t)kDoseLimitsUnset : (uint8_t)kDoseRateUnset;
    }
    if (cap_b != NULL) {
      if (cap_b->lo_ul > wb.lo_ul) wb.lo_ul = cap_b->lo_ul;
      if (cap_b->hi_ul < wb.hi_ul) wb.hi_ul = cap_b->hi_ul;
      if (wb.hi_ul < wb.lo_ul) return kDoseRatioInfeasible;
    }
    const uint64_t l = totalForShareAtLeast(wb.lo_ul, ratio_b, den);
    const uint64_t h = totalForShareAtMost(wb.hi_ul, ratio_b, den);
    if (l > lo) lo = l;
    if (h < hi) hi = h;
  }
  if (hi < lo) return kDoseRatioInfeasible;

  // The feasible total NEAREST the preferred one, with one asymmetry that is
  // deliberate: a pair may be scaled DOWN to fit a ceiling, because delivering
  // less is safe, but it is never scaled UP to reach a minimum. A demand the
  // installation cannot deliver reliably is reported, not quietly enlarged.
  uint64_t total = preferred_total_ul;
  if (total < lo) return kDoseBelowMinAction;
  if (total > hi) { total = hi; out->scaled = true; }

  splitByRatio((uint32_t)total, ratio_a, ratio_b, &out->a_ul, &out->b_ul);
  // splitByRatio gives B the remainder; re-verify both halves so rounding can
  // never push a component one microlitre outside its own window.
  if (ratio_a > 0 && out->a_ul == 0) return kDoseRatioInfeasible;
  if (ratio_b > 0 && out->b_ul == 0) return kDoseRatioInfeasible;
  out->total_ul = out->a_ul + out->b_ul;
  return kDoseOk;
}

uint8_t checkBudget(const PumpConfig &p, const BudgetUsage &u, uint32_t ul, bool require_limits) {
  if (require_limits && !pumpLimitsConfigured(p)) return kDoseLimitsUnset;
  if (isSetU32(p.max_action_ul) && ul > p.max_action_ul) return kDoseAboveActionLimit;
  if (isSetU32(p.max_hour_ul) && (uint64_t)u.hour_ul + ul > p.max_hour_ul) return kDoseHourBudget;
  if (isSetU32(p.max_24h_ul) && (uint64_t)u.day_ul + ul > p.max_24h_ul) return kDoseDayBudget;
  if (isSetU32(p.max_batch_ul) && (uint64_t)u.batch_ul + ul > p.max_batch_ul) return kDoseBatchBudget;
  return kDoseOk;
}

}  // namespace hc
