// Host tests for output ownership and arbitration (hc_outputs).
//
// Covers: every dosing pump run bounded by a deadline, dose tokens that stop an
// old deadline from touching a newer command, generation checks after stops,
// the light and circulation states resolved by the caller, the suspension left
// by TOUT ARRÊTER, maintenance, and the unused spare output.
//
// Since revision 3 there is no manual ownership and no latched output: a pump
// is only ever commanded ON by a finite dose.
//
// SCOPE: the arbitration logic only. GPIO levels, timer dispatch latency and
// reset-time pin states need the board.

#include <unity.h>

#include "hc_outputs.h"
#include "hc_types.h"

using namespace hc;

static OutputArbiter g_arb;
static const uint64_t kSecond = 1000000ull;

void setUp(void) { g_arb.reset(); }
void tearDown(void) {}

static void test_starts_all_off_under_automatic_ownership(void) {
  TEST_ASSERT_EQUAL_UINT8(0, g_arb.commanded());
  TEST_ASSERT_EQUAL_UINT8(kOwnerAutomatic, g_arb.owner());
  TEST_ASSERT_EQUAL_UINT32(1, g_arb.generation());
  TEST_ASSERT_FALSE(g_arb.schedulesSuspended());
  uint8_t ch = 0xFF;
  TEST_ASSERT_TRUE(outputFromInstanceName("spare-mosfet-0", &ch));
  TEST_ASSERT_EQUAL_UINT8(kOutSpare, ch);
  TEST_ASSERT_EQUAL_STRING("circulation-0", outputInstanceName(kOutCirculation));
  TEST_ASSERT_FALSE(outputFromInstanceName("pump-5", &ch));
}

// The only way a dosing pump goes ON, and it always carries a deadline.
static void test_a_pump_is_only_ever_commanded_by_a_finite_dose(void) {
  // Infrastructure states never touch the pumps, whatever is asked for.
  g_arb.applyInfrastructure(true, true, true, kSecond);
  TEST_ASSERT_FALSE(g_arb.isOn(kOutPump1));
  TEST_ASSERT_FALSE(g_arb.isOn(kOutPump2));
  TEST_ASSERT_FALSE(g_arb.isOn(kOutPump3));
  TEST_ASSERT_FALSE(g_arb.isOn(kOutPump4));
  uint32_t token = 0;
  TEST_ASSERT_EQUAL_UINT8(kStartAccepted, g_arb.startDose(1, kOutPump1, 1000, true, 2 * kSecond, &token));
  TEST_ASSERT_TRUE(g_arb.isOn(kOutPump1));
  TEST_ASSERT_TRUE(g_arb.doseActive());
  // Its ON time is observable for accounting, and clears at OFF.
  TEST_ASSERT_EQUAL_UINT64(2 * kSecond, g_arb.onSinceUs(kOutPump1));
  TEST_ASSERT_TRUE(g_arb.deadline(token, 3 * kSecond));
  TEST_ASSERT_FALSE(g_arb.isOn(kOutPump1));
  TEST_ASSERT_EQUAL_UINT64(0, g_arb.onSinceUs(kOutPump1));
}

static void test_stop_invalidates_pending_on_requests(void) {
  g_arb.applyInfrastructure(true, true, false, kSecond);
  const uint32_t before = g_arb.generation();
  uint32_t token = 0;
  TEST_ASSERT_EQUAL_UINT8(kStartAccepted, g_arb.startDose(5, kOutPump2, 60000, true, 2 * kSecond, &token));
  g_arb.allOff(3 * kSecond);
  TEST_ASSERT_EQUAL_UINT8(0, g_arb.commanded());
  TEST_ASSERT_TRUE(g_arb.schedulesSuspended());
  TEST_ASSERT_TRUE(g_arb.generation() > before);
  // The stopped dose is reported once, as interrupted.
  DoseRecord rec;
  TEST_ASSERT_TRUE(g_arb.takeFinishedDose(&rec));
  TEST_ASSERT_TRUE(rec.interrupted);
  TEST_ASSERT_EQUAL_UINT8(kStopAllOff, rec.stop_reason);
  // The suspension keeps the lights and circulation OFF until it is lifted.
  g_arb.applyInfrastructure(true, true, true, 4 * kSecond);
  TEST_ASSERT_EQUAL_UINT8(0, g_arb.commanded());
  g_arb.setSchedulesSuspended(false);
  g_arb.applyInfrastructure(true, true, false, 5 * kSecond);
  TEST_ASSERT_TRUE(g_arb.isOn(kOutCirculation));
  TEST_ASSERT_TRUE(g_arb.isOn(kOutLight1));
  TEST_ASSERT_FALSE(g_arb.isOn(kOutLight2));
}

static void test_dosing_stop_touches_the_pumps_only(void) {
  g_arb.applyInfrastructure(true, true, true, kSecond);
  uint32_t token = 0;
  TEST_ASSERT_EQUAL_UINT8(kStartAccepted, g_arb.startDose(9, kOutPump4, 60000, true, 2 * kSecond, &token));
  g_arb.stopDosing(kStopOperator, 3 * kSecond);
  TEST_ASSERT_FALSE(g_arb.isOn(kOutPump4));
  // Lights and circulation are untouched by an ordinary dosing stop.
  TEST_ASSERT_TRUE(g_arb.isOn(kOutCirculation));
  TEST_ASSERT_TRUE(g_arb.isOn(kOutLight1));
  TEST_ASSERT_TRUE(g_arb.isOn(kOutLight2));
  TEST_ASSERT_FALSE(g_arb.schedulesSuspended());
  DoseRecord rec;
  TEST_ASSERT_TRUE(g_arb.takeFinishedDose(&rec));
  TEST_ASSERT_EQUAL_UINT8(kStopOperator, rec.stop_reason);
}

// An old timer must never switch off an output a later command turned ON.
static void test_old_deadline_never_switches_off_a_newer_dose(void) {
  g_arb.applyInfrastructure(true, false, false, kSecond);
  uint32_t first = 0;
  TEST_ASSERT_EQUAL_UINT8(kStartAccepted, g_arb.startDose(1, kOutPump1, 2000, true, 2 * kSecond, &first));
  g_arb.stopDosing(kStopOperator, 3 * kSecond);
  DoseRecord rec;
  TEST_ASSERT_TRUE(g_arb.takeFinishedDose(&rec));
  uint32_t second = 0;
  TEST_ASSERT_EQUAL_UINT8(kStartAccepted, g_arb.startDose(2, kOutPump2, 60000, true, 4 * kSecond, &second));
  TEST_ASSERT_TRUE(second != first);
  // The first dose's deadline arrives late: it changes nothing.
  TEST_ASSERT_FALSE(g_arb.deadline(first, 5 * kSecond));
  TEST_ASSERT_TRUE(g_arb.isOn(kOutPump2));
}

static void test_spare_output_has_no_owner_at_all(void) {
  g_arb.applyInfrastructure(true, true, true, kSecond);
  TEST_ASSERT_FALSE(g_arb.isOn(kOutSpare));
  uint32_t token = 0;
  // It is not a pump: a dose can never name it.
  TEST_ASSERT_EQUAL_UINT8(kStartInvalid, g_arb.startDose(3, kOutSpare, 1000, false, kSecond, &token));
  TEST_ASSERT_FALSE(g_arb.isOn(kOutSpare));
}

static void test_finite_dose_deadline_and_one_pump_at_a_time(void) {
  g_arb.applyInfrastructure(true, false, false, kSecond);
  uint32_t token = 0;
  TEST_ASSERT_EQUAL_UINT8(kStartAccepted, g_arb.startDose(7, kOutPump3, 2000, true, 10 * kSecond, &token));
  uint32_t other = 0;
  TEST_ASSERT_EQUAL_UINT8(kStartBusy, g_arb.startDose(8, kOutPump2, 2000, false, 10 * kSecond, &other));
  TEST_ASSERT_FALSE(g_arb.deadline(token, 10 * kSecond + 1999000ull));
  TEST_ASSERT_TRUE(g_arb.isOn(kOutPump3));
  TEST_ASSERT_TRUE(g_arb.deadline(token, 10 * kSecond + 2000300ull));
  TEST_ASSERT_FALSE(g_arb.isOn(kOutPump3));
  TEST_ASSERT_EQUAL_UINT32(300, g_arb.lastLatencyUs());
  // Still busy until the outcome has been taken exactly once.
  TEST_ASSERT_EQUAL_UINT8(kStartBusy, g_arb.startDose(8, kOutPump2, 2000, false, 13 * kSecond, &other));
  DoseRecord rec;
  TEST_ASSERT_TRUE(g_arb.takeFinishedDose(&rec));
  TEST_ASSERT_FALSE(rec.interrupted);
  TEST_ASSERT_EQUAL_UINT32(2000, rec.elapsed_ms);
  TEST_ASSERT_EQUAL_UINT8(kStartAccepted, g_arb.startDose(8, kOutPump2, 2000, false, 13 * kSecond, &other));
  TEST_ASSERT_EQUAL_UINT8(kStartInvalid, g_arb.startDose(0, kOutPump2, 2000, false, 13 * kSecond, &other));
}

static void test_dose_limits_and_circulation_requirement(void) {
  uint32_t token = 0;
  TEST_ASSERT_EQUAL_UINT8(kStartNoCirculation, g_arb.startDose(3, kOutPump1, 1000, true, kSecond, &token));
  TEST_ASSERT_EQUAL_UINT8(kStartInvalid, g_arb.startDose(3, kOutPump1, 300001, false, kSecond, &token));
  TEST_ASSERT_EQUAL_UINT8(kStartInvalid, g_arb.startDose(3, kOutCirculation, 1000, false, kSecond, &token));
  g_arb.applyInfrastructure(true, false, false, kSecond);
  TEST_ASSERT_EQUAL_UINT8(kStartAccepted, g_arb.startDose(3, kOutPump1, 60000, true, kSecond, &token));
  // Circulation stops under a dose that requires it: interrupted at once.
  g_arb.applyInfrastructure(false, false, false, 4 * kSecond);
  TEST_ASSERT_FALSE(g_arb.isOn(kOutPump1));
  DoseRecord rec;
  TEST_ASSERT_TRUE(g_arb.takeFinishedDose(&rec));
  TEST_ASSERT_TRUE(rec.interrupted);
  TEST_ASSERT_EQUAL_UINT8(kStopCirculation, rec.stop_reason);
}

static void test_maintenance_switches_everything_off_and_blocks_commands(void) {
  g_arb.applyInfrastructure(true, true, true, kSecond);
  uint32_t token = 0;
  TEST_ASSERT_EQUAL_UINT8(kStartAccepted, g_arb.startDose(4, kOutPump1, 60000, true, kSecond, &token));
  g_arb.setMaintenance(true, 2 * kSecond);
  TEST_ASSERT_EQUAL_UINT8(0, g_arb.commanded());
  TEST_ASSERT_EQUAL_UINT8(kOwnerMaintenance, g_arb.owner());
  DoseRecord rec;
  TEST_ASSERT_TRUE(g_arb.takeFinishedDose(&rec));
  TEST_ASSERT_TRUE(rec.interrupted);
  TEST_ASSERT_EQUAL_UINT8(kStopOta, rec.stop_reason);
  // No output can be commanded while maintenance owns them.
  TEST_ASSERT_EQUAL_UINT8(kStartMaintenance, g_arb.startDose(5, kOutPump1, 1000, false, 3 * kSecond, &token));
  g_arb.applyInfrastructure(true, true, true, 3 * kSecond);
  TEST_ASSERT_EQUAL_UINT8(0, g_arb.commanded());
  g_arb.setMaintenance(false, 4 * kSecond);
  TEST_ASSERT_EQUAL_UINT8(kOwnerAutomatic, g_arb.owner());
  g_arb.applyInfrastructure(true, false, false, 5 * kSecond);
  TEST_ASSERT_TRUE(g_arb.isOn(kOutCirculation));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_starts_all_off_under_automatic_ownership);
  RUN_TEST(test_a_pump_is_only_ever_commanded_by_a_finite_dose);
  RUN_TEST(test_stop_invalidates_pending_on_requests);
  RUN_TEST(test_dosing_stop_touches_the_pumps_only);
  RUN_TEST(test_old_deadline_never_switches_off_a_newer_dose);
  RUN_TEST(test_spare_output_has_no_owner_at_all);
  RUN_TEST(test_finite_dose_deadline_and_one_pump_at_a_time);
  RUN_TEST(test_dose_limits_and_circulation_requirement);
  RUN_TEST(test_maintenance_switches_everything_off_and_blocks_commands);
  return UNITY_END();
}
