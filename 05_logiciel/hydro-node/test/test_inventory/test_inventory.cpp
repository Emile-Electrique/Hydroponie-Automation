// Host tests for the persistent bottle inventory (hc_inventory) and its
// integration with the control ledger (hc_ledger format 2).
//
// Covers: unknown is not zero, validated and revision-checked edits, refills
// that never assume a full container, no cross-bottle quantity swap, edits
// refused while the pump runs, consumption applied exactly once with an
// action's outcome, reset during a run leaving explicit uncertainty, manual
// latch consumption without invented millilitres, readiness gates, budgets
// untouched by refills, and migration of a format-1 ledger.
//
// SCOPE: accounting logic. Real delivered volume depends on measured pump
// rates; NVS atomicity on power loss needs the board.

#include <unity.h>

#include <cstring>

#include "hc_dose.h"
#include "hc_inventory.h"
#include "hc_ledger.h"
#include "hc_types.h"

using namespace hc;

static LedgerState g_ledger;
static LedgerState g_back;

void setUp(void) { ledgerInit(&g_ledger); }
void tearDown(void) {}

static InventoryEditResult configure(InventoryState *inv, uint8_t slot, uint8_t pump, uint32_t capacity_ul,
                                     const char *label) {
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvConfigure;
  e.slot = slot;
  e.expected_revision = inv->slots[slot].revision;
  e.has_pump = true;
  e.pump = pump;
  e.has_capacity = true;
  e.capacity_ul = capacity_ul;
  e.has_label = true;
  copyString(e.label, sizeof(e.label), label);
  return inventoryApplyEdit(inv, e, 0, kNullI64);
}

static InventoryEditResult correct(InventoryState *inv, uint8_t slot, uint32_t remaining_ul) {
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvCorrect;
  e.slot = slot;
  e.expected_revision = inv->slots[slot].revision;
  e.remaining_ul = remaining_ul;
  return inventoryApplyEdit(inv, e, 0, 1789200000000ll);
}

// ===========================================================================
static void test_new_inventory_is_unknown_not_zero(void) {
  const InventoryState &inv = g_ledger.inventory;
  for (int i = 0; i < kBottleCount; ++i) {
    TEST_ASSERT_EQUAL_UINT8(kNoPump, inv.slots[i].pump);
    TEST_ASSERT_EQUAL_UINT32(kUnsetU32, inv.slots[i].remaining_ul);
    TEST_ASSERT_EQUAL_UINT32(kUnsetU32, inv.slots[i].capacity_ul);
    TEST_ASSERT_FALSE(bottleQuantityKnown(inv.slots[i]));
    TEST_ASSERT_FALSE(bottleEmpty(inv.slots[i]));
  }
  TEST_ASSERT_EQUAL_UINT8(kDoseOk, inventoryCheckDose(inv, 0, 1000, kGateBlockWhenEmpty));
  TEST_ASSERT_EQUAL_UINT8(kDoseInventoryUnknown, inventoryCheckDose(inv, 0, 1000, kGateRequireKnown));
  TEST_ASSERT_EQUAL_UINT8(kDoseOk, inventoryCheckDose(inv, 0, 1000, kGateWarnOnly));
}

static void test_configure_is_revision_checked_and_never_double_assigns_a_pump(void) {
  InventoryState &inv = g_ledger.inventory;
  TEST_ASSERT_TRUE(configure(&inv, 0, 0, 1000000u, "A").ok);
  TEST_ASSERT_EQUAL_UINT16(1, inv.slots[0].revision);
  InventoryEditResult r = configure(&inv, 1, 0, kUnsetU32, "B");
  TEST_ASSERT_FALSE(r.ok);
  TEST_ASSERT_EQUAL_STRING("pump_already_assigned", r.code);
  InventoryEdit stale;
  inventoryEditClear(&stale);
  stale.action = kInvConfigure;
  stale.slot = 0;
  stale.expected_revision = 0;  // shown before the first edit
  stale.has_low = true;
  stale.low_ul = 100000u;
  TEST_ASSERT_EQUAL_STRING("stale_inventory_revision", inventoryApplyEdit(&inv, stale, 0, kNullI64).code);
  TEST_ASSERT_EQUAL_INT(0, bottleForPump(inv, 0));
  TEST_ASSERT_EQUAL_INT(-1, bottleForPump(inv, 1));
}

static void test_refill_never_assumes_full_and_additions_need_a_known_quantity(void) {
  InventoryState &inv = g_ledger.inventory;
  configure(&inv, 2, 3, 1000000u, "pH down");
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvRefill;
  e.slot = 2;
  e.expected_revision = inv.slots[2].revision;
  e.added_ul = 250000u;
  TEST_ASSERT_EQUAL_STRING("remaining_unknown", inventoryApplyEdit(&inv, e, 0, kNullI64).code);
  e.added_ul = kUnsetU32;
  e.remaining_ul = 600000u;  // partially filled, not the 1 L capacity
  TEST_ASSERT_TRUE(inventoryApplyEdit(&inv, e, 0, kNullI64).ok);
  TEST_ASSERT_EQUAL_UINT32(600000u, inv.slots[2].remaining_ul);
  TEST_ASSERT_EQUAL_UINT8(kInvBasisEntered, inv.slots[2].basis);
  e.expected_revision = inv.slots[2].revision;
  e.remaining_ul = kUnsetU32;
  e.added_ul = 300000u;
  TEST_ASSERT_TRUE(inventoryApplyEdit(&inv, e, 0, kNullI64).ok);
  TEST_ASSERT_EQUAL_UINT32(900000u, inv.slots[2].remaining_ul);
  e.expected_revision = inv.slots[2].revision;
  e.added_ul = 200000u;
  TEST_ASSERT_EQUAL_STRING("remaining_exceeds_capacity", inventoryApplyEdit(&inv, e, 0, kNullI64).code);
  TEST_ASSERT_EQUAL_UINT32(900000u, inv.slots[2].remaining_ul);  // a refused edit changes nothing
}

static void test_replace_and_correct(void) {
  InventoryState &inv = g_ledger.inventory;
  configure(&inv, 1, 1, kUnsetU32, "B");
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvReplace;
  e.slot = 1;
  e.expected_revision = inv.slots[1].revision;
  e.has_label = true;
  copyString(e.label, sizeof(e.label), "B lot 2");
  TEST_ASSERT_TRUE(inventoryApplyEdit(&inv, e, 0, kNullI64).ok);
  TEST_ASSERT_EQUAL_UINT8(kInvBasisUnknown, inv.slots[1].basis);  // quantity not entered: unknown
  TEST_ASSERT_EQUAL_STRING("B lot 2", inv.slots[1].label);
  TEST_ASSERT_TRUE(correct(&inv, 1, 0).ok);
  TEST_ASSERT_TRUE(bottleQuantityKnown(inv.slots[1]));
  TEST_ASSERT_TRUE(bottleEmpty(inv.slots[1]));
  TEST_ASSERT_EQUAL_INT64(1789200000000ll, inv.slots[1].updated_utc_ms);
}

static void test_edits_are_refused_while_the_pump_runs(void) {
  InventoryState &inv = g_ledger.inventory;
  configure(&inv, 0, 2, kUnsetU32, "pH up");
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvCorrect;
  e.slot = 0;
  e.expected_revision = inv.slots[0].revision;
  e.remaining_ul = 500000u;
  TEST_ASSERT_EQUAL_STRING("pump_running", inventoryApplyEdit(&inv, e, 1u << 2, kNullI64).code);
  // A persisted run marker refuses the edit even when the caller reports no
  // busy pump: the stored state is the authority.
  inv.slots[0].run = kRunAction;
  TEST_ASSERT_EQUAL_STRING("pump_running", inventoryApplyEdit(&inv, e, 0, kNullI64).code);
  inv.slots[0].run = kRunNone;
  TEST_ASSERT_TRUE(inventoryApplyEdit(&inv, e, 0, kNullI64).ok);
}

static void test_action_consumption_is_applied_once_with_the_outcome(void) {
  configure(&g_ledger.inventory, 3, 3, 1000000u, "pH down");
  correct(&g_ledger.inventory, 3, 50000u);
  const TimeRef now = {1, 5000};
  ActionEntry *a = ledgerRecordIntent(&g_ledger, now, kNullI64, 3, kRolePhDown, kKindTestPulse, 0, 0xFF, 2000,
                                      2000, 1, 1);
  TEST_ASSERT_NOT_NULL(a);
  const uint32_t id = a->action_id;
  TEST_ASSERT_EQUAL_UINT8(kRunAction, g_ledger.inventory.slots[3].run);
  TEST_ASSERT_EQUAL_UINT32(50000u, g_ledger.inventory.slots[3].remaining_ul);  // nothing yet
  TEST_ASSERT_TRUE(ledgerRecordOutcome(&g_ledger, now, id, kOutCompleted, 2000, 1000, kNullI64));
  TEST_ASSERT_EQUAL_UINT32(48000u, g_ledger.inventory.slots[3].remaining_ul);
  TEST_ASSERT_EQUAL_UINT8(kInvBasisEstimated, g_ledger.inventory.slots[3].basis);
  TEST_ASSERT_EQUAL_UINT8(kRunNone, g_ledger.inventory.slots[3].run);
  // A second outcome report (retry, late message) never subtracts again.
  TEST_ASSERT_FALSE(ledgerRecordOutcome(&g_ledger, now, id, kOutCompleted, 2000, 1000, kNullI64));
  TEST_ASSERT_EQUAL_UINT32(48000u, g_ledger.inventory.slots[3].remaining_ul);
  // And the persisted state carries it exactly once across a reboot.
  static uint8_t blob[kLedgerEncodedMax];
  const size_t n = encodeLedger(g_ledger, blob, sizeof(blob));
  TEST_ASSERT_TRUE(n > 0 && n <= (size_t)kLedgerEncodedMax);
  TEST_ASSERT_TRUE(decodeLedger(blob, n, &g_back));
  const RecoveryReport rep = ledgerRecoverAfterBoot(&g_back, 2);
  TEST_ASSERT_EQUAL_UINT8(0, rep.bottles_uncertain);
  TEST_ASSERT_EQUAL_UINT32(48000u, g_back.inventory.slots[3].remaining_ul);
  TEST_ASSERT_EQUAL_UINT16(0, g_back.inventory.slots[3].uncertainty);
}

static void test_reset_during_an_action_leaves_the_bottle_uncertain_not_exact(void) {
  configure(&g_ledger.inventory, 0, 0, kUnsetU32, "A");
  correct(&g_ledger.inventory, 0, 400000u);
  const TimeRef now = {4, 1000};
  ActionEntry *a = ledgerRecordIntent(&g_ledger, now, kNullI64, 0, kRoleNutrientA, kKindEcIncrementA, 1, 0xFF,
                                      20000, 10000, 1, 1);
  TEST_ASSERT_NOT_NULL(a);
  static uint8_t blob[kLedgerEncodedMax];
  const size_t n = encodeLedger(g_ledger, blob, sizeof(blob));  // the intent write
  TEST_ASSERT_TRUE(decodeLedger(blob, n, &g_back));             // power lost mid-run
  const RecoveryReport rep = ledgerRecoverAfterBoot(&g_back, 5);
  TEST_ASSERT_EQUAL_UINT8(1, rep.uncertain_actions);
  TEST_ASSERT_EQUAL_UINT8(1u << 0, rep.bottles_uncertain);
  const BottleSlot &b = g_back.inventory.slots[0];
  TEST_ASSERT_EQUAL_UINT32(400000u, b.remaining_ul);  // last saved estimate kept...
  TEST_ASSERT_TRUE(b.uncertainty & kInvUncResetDuringRun);  // ...and marked uncertain
  TEST_ASSERT_EQUAL_UINT8(kRunNone, b.run);
  TEST_ASSERT_EQUAL_UINT8(kDoseInventoryUnknown, inventoryCheckDose(g_back.inventory, 0, 1000, kGateRequireKnown));
  TEST_ASSERT_EQUAL_UINT8(kDoseOk, inventoryCheckDose(g_back.inventory, 0, 1000, kGateBlockWhenEmpty));
  // Only an explicit correction clears it.
  TEST_ASSERT_TRUE(correct(&g_back.inventory, 0, 380000u).ok);
  TEST_ASSERT_EQUAL_UINT16(0, g_back.inventory.slots[0].uncertainty);
}

static void test_unconfirmed_start_and_unknown_rate_never_invent_millilitres(void) {
  configure(&g_ledger.inventory, 1, 1, kUnsetU32, "B");
  correct(&g_ledger.inventory, 1, 100000u);
  const TimeRef now = {1, 1000};
  ActionEntry *a = ledgerRecordIntent(&g_ledger, now, kNullI64, 1, kRoleNutrientB, kKindTestPulse, 0, 0xFF, 1000,
                                      1000, 1, 1);
  const uint32_t id = a->action_id;
  TEST_ASSERT_TRUE(ledgerRecordOutcome(&g_ledger, now, id, kOutInterrupted, kUnsetU32, 1000, kNullI64));
  TEST_ASSERT_EQUAL_UINT32(100000u, g_ledger.inventory.slots[1].remaining_ul);
  TEST_ASSERT_TRUE(g_ledger.inventory.slots[1].uncertainty & kInvUncStartUnconfirmed);

  // A run without a calibrated rate: the outcome carries no usable estimate, so
  // the quantity is left unchanged and the bottle is flagged rather than given
  // invented millilitres.
  InventoryState &inv = g_ledger.inventory;
  TEST_ASSERT_TRUE(correct(&inv, 1, 100000u).ok);
  ActionEntry *b = ledgerRecordIntent(&g_ledger, now, kNullI64, 1, kRoleNutrientB, kKindManualAddition, 1, 0xFF,
                                      1000, 1000, 2, 1);
  TEST_ASSERT_NOT_NULL(b);
  TEST_ASSERT_EQUAL_UINT8(kRunAction, inv.slots[1].run);
  TEST_ASSERT_TRUE(ledgerRecordOutcome(&g_ledger, now, b->action_id, kOutCompleted, 1000, kUnsetU32, kNullI64));
  TEST_ASSERT_EQUAL_UINT32(100000u, inv.slots[1].remaining_ul);
  TEST_ASSERT_TRUE(inv.slots[1].uncertainty & kInvUncRateUnknown);
  TEST_ASSERT_EQUAL_UINT8(kRunNone, inv.slots[1].run);
}

static void test_consumption_beyond_the_estimate_clamps_at_zero_and_is_uncertain(void) {
  InventoryState &inv = g_ledger.inventory;
  configure(&inv, 2, 2, kUnsetU32, "pH up");
  correct(&inv, 2, 3000u);
  // A dose estimated larger than what the bottle was thought to hold.
  const TimeRef now = {1, 9000};
  ActionEntry *a = ledgerRecordIntent(&g_ledger, now, kNullI64, 2, kRolePhUp, kKindManualAddition, 1, 0xFF,
                                      5000, 5000, 3, 1);
  TEST_ASSERT_NOT_NULL(a);
  TEST_ASSERT_TRUE(ledgerRecordOutcome(&g_ledger, now, a->action_id, kOutCompleted, 5000, 1000, kNullI64));
  TEST_ASSERT_EQUAL_UINT32(0, inv.slots[2].remaining_ul);
  TEST_ASSERT_TRUE(inv.slots[2].uncertainty & kInvUncExceededEstimate);
  TEST_ASSERT_TRUE(bottleEmpty(inv.slots[2]));
}

static void test_readiness_gates(void) {
  InventoryState &inv = g_ledger.inventory;
  configure(&inv, 0, 3, kUnsetU32, "pH down");
  correct(&inv, 0, 1500u);
  TEST_ASSERT_EQUAL_UINT8(kDoseBottleEmpty, inventoryCheckDose(inv, 3, 2000, kGateBlockWhenEmpty));
  TEST_ASSERT_EQUAL_UINT8(kDoseOk, inventoryCheckDose(inv, 3, 1500, kGateBlockWhenEmpty));
  TEST_ASSERT_EQUAL_UINT8(kDoseOk, inventoryCheckDose(inv, 3, 2000, kGateWarnOnly));
  TEST_ASSERT_EQUAL_UINT8(kDoseInventoryUnknown, inventoryCheckDose(inv, 2, 10, kGateRequireKnown));  // unassigned
  TEST_ASSERT_EQUAL_UINT8(kDoseOk, inventoryCheckDose(inv, 3, 1000, kGateRequireKnown));
}

static void test_refill_leaves_dose_budgets_unchanged(void) {
  configure(&g_ledger.inventory, 0, 0, kUnsetU32, "A");
  correct(&g_ledger.inventory, 0, 50000u);
  const TimeRef now = {1, 1000};
  ActionEntry *a = ledgerRecordIntent(&g_ledger, now, kNullI64, 0, kRoleNutrientA, kKindManualAddition, 1, 0xFF,
                                      10000, 5000, 1, 1);
  ledgerRecordOutcome(&g_ledger, now, a->action_id, kOutCompleted, 5000, 2000, kNullI64);
  const BudgetUsage before = ledgerUsage(&g_ledger, 0, now);
  TEST_ASSERT_EQUAL_UINT32(10000u, before.hour_ul);
  InventoryEdit e;
  inventoryEditClear(&e);
  e.action = kInvRefill;
  e.slot = 0;
  e.expected_revision = g_ledger.inventory.slots[0].revision;
  e.remaining_ul = 900000u;
  TEST_ASSERT_TRUE(inventoryApplyEdit(&g_ledger.inventory, e, 0, kNullI64).ok);
  const BudgetUsage after = ledgerUsage(&g_ledger, 0, now);
  TEST_ASSERT_EQUAL_UINT32(before.hour_ul, after.hour_ul);
  TEST_ASSERT_EQUAL_UINT32(before.day_ul, after.day_ul);
}

// ===========================================================================
//  Ledger format 1 migration (encoder reproduced from firmware 0.1.0)
// ===========================================================================
static void encodeEntryV1(ByteWriter &w, uint32_t id, uint8_t outcome) {
  w.u32(id);
  w.u32(id);
  w.u16(3);
  w.u8(1);   // pump
  w.u8(kRoleNutrientB);
  w.u8(kKindTestPulse);
  w.u8(outcome);
  w.u8(0);   // into_reservoir
  w.u8(0xFF);
  w.u64(1000ull * id);
  w.i64(kNullI64);
  w.u32(0);
  w.u32(1000);
  w.u32(1000);
  w.u32(outcome == kOutCompleted ? 1000 : kUnsetU32);
  w.u32(outcome == kOutCompleted ? 1000 : kUnsetU32);
  w.u32(0);
  w.u32(5);
  w.u32(0);
}

static size_t encodeLedgerV1(uint8_t *out, size_t cap, uint8_t count, const uint8_t *outcomes) {
  ByteWriter w(out, cap - 4);
  w.u16(1);
  w.u32(40);  // next_action_id
  w.u32(40);
  w.u32(2);
  // batch (format 1: no manual fields)
  w.u8(1);
  w.u32(1);
  w.str("b3-1", kBatchIdMax);
  w.u8(kModePhAuto);
  w.u8(kPhaseMaintenance);
  w.u8(kPhaseMaintenance);
  w.u8(kHoldNone);
  w.u8(0);
  w.u8(0);
  w.u8(1);  // startup_done
  w.u8(0);
  w.u8(0);
  w.u8(0);
  w.u32(0);
  w.u32(0);
  w.u32(40000);  // volume
  w.u8(kVolOperatorEntered);
  w.u16(3);
  w.u64(0);
  w.i64(kNullI64);
  w.u16(3);
  w.i64(kNullI64);
  w.u32(7);
  for (int i = 0; i < 4; ++i) w.u32(0);
  for (int i = 0; i < 4; ++i) w.u32(0);
  w.u32(0);
  w.u32(0);
  w.u32(0);
  w.u32(0);
  w.u8(0);
  w.u16(0);
  w.u64(0);
  w.u8(0);
  w.str("", kRequestIdMax);
  w.u8(count);
  for (uint8_t i = 0; i < count; ++i) encodeEntryV1(w, (uint32_t)(i + 1), outcomes[i]);
  w.u16(3);
  w.u32(0);
  for (int i = 0; i < kBudgetBuckets; ++i) {
    for (int p = 0; p < 4; ++p) w.u32(0);
    w.u8(0);
    w.u8(0);
  }
  const uint32_t crc = crc32(out, w.at);
  size_t at = w.at;
  for (int i = 0; i < 4; ++i) out[at++] = (uint8_t)((crc >> (8 * i)) & 0xFF);
  return at;
}

static void test_format1_ledger_migrates_keeping_every_uncertain_action(void) {
  uint8_t outcomes[12];
  for (int i = 0; i < 12; ++i) outcomes[i] = kOutCompleted;
  outcomes[1] = kOutInterrupted;      // old uncertain actions must survive
  outcomes[3] = kOutUncertainReboot;
  outcomes[5] = kOutInterrupted;
  static uint8_t blob[4096];
  const size_t n = encodeLedgerV1(blob, sizeof(blob), 12, outcomes);
  TEST_ASSERT_TRUE(decodeLedger(blob, n, &g_back));
  TEST_ASSERT_EQUAL_UINT8(kLedgerRing, g_back.ring_count);
  TEST_ASSERT_EQUAL_UINT8(3, ledgerUncertainCount(g_back));
  TEST_ASSERT_NOT_NULL(ledgerFindConst(g_back, 2));
  TEST_ASSERT_NOT_NULL(ledgerFindConst(g_back, 4));
  TEST_ASSERT_NOT_NULL(ledgerFindConst(g_back, 6));
  TEST_ASSERT_NOT_NULL(ledgerFindConst(g_back, 12));  // newest resolved kept
  TEST_ASSERT_NULL(ledgerFindConst(g_back, 1));       // oldest resolved dropped
  // Chronological order is preserved.
  for (uint8_t i = 1; i < g_back.ring_count; ++i) {
    TEST_ASSERT_TRUE(ledgerAt(g_back, i)->action_id > ledgerAt(g_back, (uint8_t)(i - 1))->action_id);
  }
  TEST_ASSERT_EQUAL_UINT32(40, g_back.next_action_id);
  TEST_ASSERT_EQUAL_STRING("b3-1", g_back.batch.batch_id);
  TEST_ASSERT_EQUAL_UINT8(0, g_back.batch.manual_intervention);
  // No inventory existed: every bottle is unknown, nothing is invented.
  for (int i = 0; i < kBottleCount; ++i) TEST_ASSERT_FALSE(bottleQuantityKnown(g_back.inventory.slots[i]));
  // Re-encoding writes format 2 and round-trips.
  static uint8_t v2[kLedgerEncodedMax];
  const size_t m = encodeLedger(g_back, v2, sizeof(v2));
  TEST_ASSERT_TRUE(m > 0);
  TEST_ASSERT_EQUAL_UINT16(kLedgerFormatVersion, (uint16_t)(v2[0] | (v2[1] << 8)));
  TEST_ASSERT_TRUE(decodeLedger(v2, m, &g_ledger));
  TEST_ASSERT_EQUAL_UINT8(3, ledgerUncertainCount(g_ledger));
  blob[20] ^= 0x33;
  TEST_ASSERT_FALSE(decodeLedger(blob, n, &g_back));  // corruption refused
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_new_inventory_is_unknown_not_zero);
  RUN_TEST(test_configure_is_revision_checked_and_never_double_assigns_a_pump);
  RUN_TEST(test_refill_never_assumes_full_and_additions_need_a_known_quantity);
  RUN_TEST(test_replace_and_correct);
  RUN_TEST(test_edits_are_refused_while_the_pump_runs);
  RUN_TEST(test_action_consumption_is_applied_once_with_the_outcome);
  RUN_TEST(test_reset_during_an_action_leaves_the_bottle_uncertain_not_exact);
  RUN_TEST(test_unconfirmed_start_and_unknown_rate_never_invent_millilitres);
  RUN_TEST(test_consumption_beyond_the_estimate_clamps_at_zero_and_is_uncertain);
  RUN_TEST(test_readiness_gates);
  RUN_TEST(test_refill_leaves_dose_budgets_unchanged);
  RUN_TEST(test_format1_ledger_migrates_keeping_every_uncertain_action);
  return UNITY_END();
}
