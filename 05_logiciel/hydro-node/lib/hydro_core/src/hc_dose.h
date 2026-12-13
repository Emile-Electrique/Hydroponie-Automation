// hc_dose.h -- calibrated delivery arithmetic, pulse limits and startup plans.
//
//   duration_ms = 1000 * requested_uL / calibrated_uL_per_s
//
// Runtime is a NOMINAL command. A finished software timer does not prove that
// liquid moved; delivered volume is always reported as an estimate.
//
// A tiny demand is never rounded up to the minimum reliable pulse: it is
// rejected with kDoseBelowMinPulse so the controller holds and explains that
// the installation cannot deliver that increment.

#pragma once

#include <cstdint>

#include "hc_config.h"

namespace hc {

enum DoseCheck : uint8_t {
  kDoseOk = 0,
  kDoseZeroAmount = 1,
  kDoseRateUnset = 2,
  kDosePulseRangeUnset = 3,
  kDoseBelowMinPulse = 4,
  kDoseAboveMaxPulse = 5,
  kDoseAboveHardCeiling = 6,
  kDoseAboveActionLimit = 7,
  kDoseHourBudget = 8,
  kDoseDayBudget = 9,
  kDoseBatchBudget = 10,
  kDoseBottleEmpty = 11,
  kDoseLimitsUnset = 12,
  kDosePhPulseLimit = 13,
  kDoseTooManyStages = 14,
  kDoseRoleUnassigned = 15,
  kDoseAboveManualLimit = 16,
  kDoseLedgerFull = 17,
  kDoseFeedLimit = 18,
  kDoseInventoryUnknown = 19,  // readiness policy requires a known, certain bottle quantity
  kDoseBelowMinAction = 20,    // below this bottle's minimum per dose
  kDoseRatioInfeasible = 21,   // no A:B pair fits both bottles' bounds
  kDosePostDoseWait = 22,      // the loop's post-dose wait has not elapsed
};
const char *doseCheckName(uint8_t c);

// Rounded to the nearest millisecond. False when the rate is unset/zero or
// the result does not fit 32 bits.
bool durationForVolume(uint32_t ul, uint32_t rate_ul_per_s, uint32_t *duration_ms);
// Estimated volume for a measured ON time (saturating).
uint32_t volumeForDuration(uint32_t ms, uint32_t rate_ul_per_s);
// uL per litre times reservoir millilitres (saturating).
uint32_t scaleByVolume(uint32_t ul_per_l, uint32_t volume_ml);

// Automatic/volume-based pulse: measured rate, reliable pulse range, hardware
// ceiling and the per-dose volume bounds all apply.
uint8_t planVolumePulse(const PumpConfig &p, uint32_t ul, uint32_t *duration_ms);

// The volume window one dose from this pump can actually occupy, in
// microlitres. It is the intersection of the operator's per-dose bounds with
// what the calibrated pulse range can deliver, so the A:B planner works in one
// unit instead of juggling volumes and run times.
//
// Returns false when the pump cannot dose at all (no rate, no pulse range, no
// bounds, or an empty intersection); *lo/*hi are then meaningless.
struct DoseWindow {
  uint32_t lo_ul;
  uint32_t hi_ul;
};
bool pumpDoseWindow(const PumpConfig &p, DoseWindow *out);

// One EC correction as a PAIR that keeps its ratio.
//
// `preferred_total_ul` is the shared amount per litre already scaled by the
// reservoir, exactly once. The ratio splits it; if the split does not fit both
// bottles, the PAIR is scaled together -- never one component alone, which
// would silently change the proportion the operator chose.
//
// Returns kDoseOk with the two volumes, or kDoseRatioInfeasible when no total
// satisfies both windows. A one-sided ratio ("150:0") is legitimate: the empty
// half is simply not commanded.
struct PairPlan {
  uint32_t a_ul;
  uint32_t b_ul;
  uint32_t total_ul;   // a_ul + b_ul, after any scaling
  bool scaled;         // the preferred total could not be used as it stood
};
uint8_t planEcPair(const PumpConfig &pa, const PumpConfig &pb, uint32_t ratio_a, uint32_t ratio_b,
                   uint32_t preferred_total_ul, const DoseWindow *cap_a, const DoseWindow *cap_b,
                   PairPlan *out);

struct BudgetUsage {
  uint32_t hour_ul;   // conservative: covers between 1 and 2 hours
  uint32_t day_ul;    // conservative: covers between 24 and 25 hours
  uint32_t batch_ul;  // estimated + unreconciled reservations
};

// Cumulative limits; require_limits=true rejects when any limit is unset.
uint8_t checkBudget(const PumpConfig &p, const BudgetUsage &u, uint32_t ul, bool require_limits);

}  // namespace hc
