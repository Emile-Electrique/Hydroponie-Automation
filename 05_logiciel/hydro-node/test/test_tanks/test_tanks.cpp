// Host tests for the 20-Nov brief's pure logic: the two reservoirs (sensor
// pins, calibration, distance -> litres, filter, staleness, alarms), the
// DS3231 register image and refresh policy, and the format 8 -> 9 migration.
//
// Simulated inputs only: these prove the arithmetic and the rules, not any
// physical sensor, mounting or clock module.

#include <unity.h>

#include <cstdio>
#include <cstring>

#include "hc_config.h"
#include "hc_config_json.h"
#include "hc_json_writer.h"
#include "hc_ledger.h"
#include "hc_migration.h"
#include "hc_rtc.h"
#include "hc_tank.h"

using namespace hc;

void setUp(void) {}
void tearDown(void) {}

static ConfigBundle g_cfg;
static LedgerState g_ledger;

static TankCalibration twoPoint(uint8_t source, uint16_t d_low, uint32_t v_low, uint16_t d_high, uint32_t v_high) {
  TankCalibration c;
  memset(&c, 0, sizeof(c));
  c.kind = kTankCalTwoPoint;
  c.count = 2;
  c.source = source;
  c.pts[0].distance_mm = d_low;
  c.pts[0].volume_ml = v_low;
  c.pts[0].captured = 1;
  c.pts[1].distance_mm = d_high;
  c.pts[1].volume_ml = v_high;
  c.pts[1].captured = 1;
  c.utc_ms = kNullI64;
  return c;
}

// ===========================================================================
//  Defaults and pins
// ===========================================================================
static void test_new_tanks_start_manual_with_distinct_default_pins(void) {
  configDefaults(&g_cfg);
  const TankConfig &s = g_cfg.tanks.tank[kTankSolution];
  const TankConfig &r = g_cfg.tanks.tank[kTankReserve];
  TEST_ASSERT_EQUAL_UINT8(kTankSrcManual, s.source);
  TEST_ASSERT_EQUAL_UINT8(kTankSrcManual, r.source);
  TEST_ASSERT_EQUAL_STRING("Solution nutritive", s.name);
  TEST_ASSERT_EQUAL_UINT32(1000, s.period_ms);
  TEST_ASSERT_EQUAL_UINT8(5, s.median_window);
  TEST_ASSERT_EQUAL_UINT32(5000, s.stale_ms);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, s.capacity_ml);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, r.manual_ml);
  ValidationError e;
  TEST_ASSERT_TRUE(validateBundle(g_cfg, &e));
  // Every combination of sources validates with the default pins.
  const uint8_t srcs[3] = {kTankSrcManual, kTankSrcVl53l0x, kTankSrcHcsr04};
  for (int a = 0; a < 3; ++a) {
    for (int b = 0; b < 3; ++b) {
      TankSet t = g_cfg.tanks;
      t.tank[0].source = srcs[a];
      t.tank[1].source = srcs[b];
      char msg[64];
      snprintf(msg, sizeof(msg), "sources %d/%d: %s", a, b, "");
      TEST_ASSERT_TRUE_MESSAGE(validateTankSet(t, kSensorNoPin, &e), e.message);
    }
  }
  // The other commissioning defaults of a new installation.
  TEST_ASSERT_EQUAL_UINT32(300000, g_cfg.install.pumps[0].post_dose_wait_ms);
  TEST_ASSERT_EQUAL_UINT32(30, g_cfg.install.ph_persistence_s);
  TEST_ASSERT_EQUAL_UINT8(1, g_cfg.install.circulation_required);
  TEST_ASSERT_EQUAL_UINT8(1, g_cfg.network.rtc_enabled);
}

static void test_tank_pins_are_audited(void) {
  configDefaults(&g_cfg);
  ValidationError e;
  TankSet t = g_cfg.tanks;
  t.tank[0].source = kTankSrcHcsr04;
  t.tank[0].trig_pin = 4;  // pump P1
  TEST_ASSERT_FALSE(validateTankSet(t, kSensorNoPin, &e));
  t.tank[0].trig_pin = 21;  // the I2C bus
  TEST_ASSERT_FALSE(validateTankSet(t, kSensorNoPin, &e));
  t.tank[0].trig_pin = 13;
  t.tank[0].echo_pin = 34;  // retired pH input
  TEST_ASSERT_FALSE(validateTankSet(t, kSensorNoPin, &e));
  t.tank[0].echo_pin = 35;
  TEST_ASSERT_TRUE(validateTankSet(t, kSensorNoPin, &e));
  // The PHEC direction output is never shared.
  TEST_ASSERT_FALSE(validateTankSet(t, 13, &e));
  // Two tanks never share a pin.
  t.tank[1].source = kTankSrcHcsr04;
  t.tank[1].trig_pin = 13;
  t.tank[1].echo_pin = 33;
  TEST_ASSERT_FALSE(validateTankSet(t, kSensorNoPin, &e));
}

// Two VL53L0X both answer 0x29 at power-up: each needs its own XSHUT and a
// distinct address, and neither may sit on the RTC module's addresses.
static void test_two_vl53l0x_need_xshut_and_distinct_addresses(void) {
  configDefaults(&g_cfg);
  ValidationError e;
  TankSet t = g_cfg.tanks;
  t.tank[0].source = kTankSrcVl53l0x;
  t.tank[1].source = kTankSrcVl53l0x;
  TEST_ASSERT_TRUE_MESSAGE(validateTankSet(t, kSensorNoPin, &e), e.message);
  t.tank[1].xshut_pin = kTankNoPin;
  TEST_ASSERT_FALSE(validateTankSet(t, kSensorNoPin, &e));
  t.tank[1].xshut_pin = 33;
  t.tank[1].i2c_address = t.tank[0].i2c_address;
  TEST_ASSERT_FALSE(validateTankSet(t, kSensorNoPin, &e));
  t.tank[1].i2c_address = 0x68;  // DS3231
  TEST_ASSERT_FALSE(validateTankSet(t, kSensorNoPin, &e));
  t.tank[1].i2c_address = 0x57;  // AT24C32 on the module
  TEST_ASSERT_FALSE(validateTankSet(t, kSensorNoPin, &e));
  // A single VL53L0X may go without XSHUT.
  t.tank[1].source = kTankSrcManual;
  t.tank[0].xshut_pin = kTankNoPin;
  TEST_ASSERT_TRUE(validateTankSet(t, kSensorNoPin, &e));
}

// ===========================================================================
//  Calibration
// ===========================================================================
// V(d) = V_low + (d_low - d)/(d_low - d_high) * (V_high - V_low), reproduced
// at both references, between them, and marked outside them.
static void test_two_point_calibration_reproduces_its_references(void) {
  const TankCalibration c = twoPoint(kTankSrcHcsr04, 800, 10000, 200, 70000);
  ValidationError e;
  TEST_ASSERT_TRUE_MESSAGE(validateTankCalibration(c, 100000, &e, "c"), e.message);
  uint32_t ml = 0;
  bool extra = false;
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 800, &ml, &extra));
  TEST_ASSERT_EQUAL_UINT32(10000, ml);
  TEST_ASSERT_FALSE(extra);
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 200, &ml, &extra));
  TEST_ASSERT_EQUAL_UINT32(70000, ml);
  TEST_ASSERT_FALSE(extra);
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 500, &ml, &extra));
  TEST_ASSERT_EQUAL_UINT32(40000, ml);  // halfway: 10 + 0.5 * 60 L
  TEST_ASSERT_FALSE(extra);
  // Below the low reference (further away): extrapolated, never "usable".
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 850, &ml, &extra));
  TEST_ASSERT_EQUAL_UINT32(5000, ml);
  TEST_ASSERT_TRUE(extra);
  // Far below: clamped at 0 and still marked.
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 1000, &ml, &extra));
  TEST_ASSERT_EQUAL_UINT32(0, ml);
  TEST_ASSERT_TRUE(extra);
  // Above the high reference.
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 150, &ml, &extra));
  TEST_ASSERT_EQUAL_UINT32(75000, ml);
  TEST_ASSERT_TRUE(extra);
}

// Two known intermediate levels are enough: neither 0 L nor full is needed.
static void test_calibration_from_two_intermediate_levels(void) {
  const TankCalibration c = twoPoint(kTankSrcVl53l0x, 612, 23500, 388, 51200);
  ValidationError e;
  TEST_ASSERT_TRUE_MESSAGE(validateTankCalibration(c, 80000, &e, "c"), e.message);
  uint32_t ml = 0;
  bool extra = false;
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 500, &ml, &extra));
  // 23.5 + (612-500)/(612-388) * 27.7 = 23.5 + 0.5 * 27.7 = 37.35 L
  TEST_ASSERT_EQUAL_UINT32(37350, ml);
}

static void test_bad_calibrations_are_refused(void) {
  ValidationError e;
  // Reversed: a fuller tank must read a SHORTER distance (top-mounted).
  TEST_ASSERT_FALSE(validateTankCalibration(twoPoint(kTankSrcHcsr04, 200, 10000, 800, 70000), kUnsetU32, &e, "c"));
  // Too close together.
  TEST_ASSERT_FALSE(validateTankCalibration(twoPoint(kTankSrcHcsr04, 500, 10000, 495, 70000), kUnsetU32, &e, "c"));
  TEST_ASSERT_FALSE(validateTankCalibration(twoPoint(kTankSrcHcsr04, 800, 10000, 200, 10050), kUnsetU32, &e, "c"));
  // Outside the sensor's range (VL53L0X: 30-2000 mm).
  TEST_ASSERT_FALSE(validateTankCalibration(twoPoint(kTankSrcVl53l0x, 2500, 10000, 200, 70000), kUnsetU32, &e, "c"));
  // A reference above the capacity.
  TEST_ASSERT_FALSE(validateTankCalibration(twoPoint(kTankSrcHcsr04, 800, 10000, 200, 70000), 50000, &e, "c"));
  // A manual source has no calibration.
  TEST_ASSERT_FALSE(validateTankCalibration(twoPoint(kTankSrcManual, 800, 10000, 200, 70000), kUnsetU32, &e, "c"));
}

// An irregular container: a monotonic table, interpolated piecewise.
static void test_table_calibration_is_piecewise_linear(void) {
  TankCalibration c;
  memset(&c, 0, sizeof(c));
  c.kind = kTankCalTable;
  c.source = kTankSrcHcsr04;
  c.count = 4;
  const uint16_t d[4] = {900, 700, 400, 250};
  const uint32_t v[4] = {0, 20000, 80000, 100000};
  for (int i = 0; i < 4; ++i) {
    c.pts[i].distance_mm = d[i];
    c.pts[i].volume_ml = v[i];
  }
  ValidationError e;
  TEST_ASSERT_TRUE_MESSAGE(validateTankCalibration(c, 120000, &e, "c"), e.message);
  uint32_t ml = 0;
  bool extra = false;
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 800, &ml, &extra));
  TEST_ASSERT_EQUAL_UINT32(10000, ml);
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 550, &ml, &extra));
  TEST_ASSERT_EQUAL_UINT32(50000, ml);
  TEST_ASSERT_TRUE(tankVolumeForDistance(c, 325, &ml, &extra));
  TEST_ASSERT_EQUAL_UINT32(90000, ml);
  for (int i = 0; i < 4; ++i) {
    TEST_ASSERT_TRUE(tankVolumeForDistance(c, d[i], &ml, &extra));
    TEST_ASSERT_EQUAL_UINT32(v[i], ml);
    TEST_ASSERT_FALSE(extra);
  }
  // Non-monotonic table: refused.
  c.pts[2].distance_mm = 750;
  TEST_ASSERT_FALSE(validateTankCalibration(c, 120000, &e, "c"));
}

// Renaming keeps the calibration; another sensor type makes it unusable
// (kept, not applied) until a calibration for that sensor is saved.
static void test_calibration_follows_the_sensor_not_the_name(void) {
  configDefaults(&g_cfg);
  TankConfig &t = g_cfg.tanks.tank[kTankSolution];
  t.source = kTankSrcHcsr04;
  t.cal = twoPoint(kTankSrcHcsr04, 800, 10000, 200, 70000);
  TEST_ASSERT_TRUE(tankCalibrationUsable(t));
  copyString(t.name, sizeof(t.name), "Bac A");
  TEST_ASSERT_TRUE(tankCalibrationUsable(t));
  t.source = kTankSrcVl53l0x;
  TEST_ASSERT_FALSE(tankCalibrationUsable(t));
  t.source = kTankSrcHcsr04;
  TEST_ASSERT_TRUE(tankCalibrationUsable(t));
}

// Through the API: points in any order are sorted; a reversed set is refused;
// a failed save leaves the previous calibration in force.
static void test_calibration_json_keeps_the_previous_one_on_failure(void) {
  configDefaults(&g_cfg);
  ValidationError e;
  JsonDocument doc;
  deserializeJson(doc, "{\"solution\":{\"source\":\"hcsr04\",\"capacity_l\":100,"
                       "\"calibration\":{\"kind\":\"two_point\",\"points\":["
                       "{\"distance_mm\":200,\"volume_l\":70,\"captured\":true},"
                       "{\"distance_mm\":800,\"volume_l\":10,\"captured\":true}]}}}");
  ConfigBundle next = g_cfg;
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjTanks, doc.as<JsonObjectConst>(), &next, &e), e.message);
  TEST_ASSERT_EQUAL_UINT16(800, next.tanks.tank[0].cal.pts[0].distance_mm);
  TEST_ASSERT_EQUAL_UINT32(10000, next.tanks.tank[0].cal.pts[0].volume_ml);
  TEST_ASSERT_TRUE(tankCalibrationUsable(next.tanks.tank[0]));
  g_cfg = next;
  JsonDocument bad;
  deserializeJson(bad, "{\"solution\":{\"calibration\":{\"kind\":\"two_point\",\"points\":["
                       "{\"distance_mm\":200,\"volume_l\":10},{\"distance_mm\":800,\"volume_l\":70}]}}}");
  ConfigBundle attempt = g_cfg;
  TEST_ASSERT_FALSE(applyObjectJson(kObjTanks, bad.as<JsonObjectConst>(), &attempt, &e));
  // The caller keeps g_cfg: the earlier calibration is untouched.
  TEST_ASSERT_TRUE(tankCalibrationUsable(g_cfg.tanks.tank[0]));
  // The solution's manual volume is the control object's, never a copy.
  JsonDocument manual;
  deserializeJson(manual, "{\"solution\":{\"manual_l\":12}}");
  attempt = g_cfg;
  TEST_ASSERT_FALSE(applyObjectJson(kObjTanks, manual.as<JsonObjectConst>(), &attempt, &e));
}

// ===========================================================================
//  Filter, staleness, evaluation
// ===========================================================================
static void test_only_valid_samples_enter_the_median_and_refresh_its_age(void) {
  TankFilter f;
  tankFilterReset(&f);
  const uint16_t samples[5] = {500, 502, 498, 650, 501};
  for (int i = 0; i < 5; ++i) tankFilterPush(&f, samples[i], 5, 1000 + (uint64_t)i * 1000);
  uint16_t med = 0, spread = 0;
  TEST_ASSERT_TRUE(tankFilterMedian(f, 5, &med, &spread));
  TEST_ASSERT_EQUAL_UINT16(501, med);  // the 650 outlier does not move it
  TEST_ASSERT_EQUAL_UINT16(152, spread);
  TEST_ASSERT_EQUAL_UINT64(5000, f.last_valid_ms);

  configDefaults(&g_cfg);
  TankConfig t = g_cfg.tanks.tank[kTankSolution];
  t.source = kTankSrcHcsr04;
  t.cal = twoPoint(kTankSrcHcsr04, 800, 10000, 200, 70000);
  TankReading r;
  tankEvaluate(t, kUnsetU32, f, 501, true, "", true, 6000, &r);
  TEST_ASSERT_EQUAL_UINT8(kTankOk, r.state);
  TEST_ASSERT_TRUE(r.usable);
  TEST_ASSERT_EQUAL_UINT16(501, r.filtered_mm);
  // Invalid samples arrive for 6 s: they never entered the filter, so the
  // reading is stale -- not refreshed by the failures.
  tankEvaluate(t, kUnsetU32, f, 4001, false, "", true, 11001, &r);
  TEST_ASSERT_EQUAL_UINT8(kTankStale, r.state);
  TEST_ASSERT_FALSE(r.usable);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, r.volume_ml);
  // A device error is named while stale.
  tankEvaluate(t, kUnsetU32, f, kUnsetU16, false, "no_echo", true, 11001, &r);
  TEST_ASSERT_EQUAL_UINT8(kTankSensorFault, r.state);
  // Without a calibration the distance is shown, the volume is not.
  t.cal.kind = kTankCalNone;
  t.cal.count = 0;
  tankEvaluate(t, kUnsetU32, f, 501, true, "", true, 6000, &r);
  TEST_ASSERT_EQUAL_UINT8(kTankUncalibrated, r.state);
  TEST_ASSERT_EQUAL_UINT16(501, r.filtered_mm);
  TEST_ASSERT_FALSE(r.usable);
  // Manual: the entered value, and "unset" stays distinct from 0.
  t.source = kTankSrcManual;
  tankEvaluate(t, kUnsetU32, f, 0, false, "", false, 6000, &r);
  TEST_ASSERT_EQUAL_UINT8(kTankManualUnset, r.state);
  tankEvaluate(t, 0, f, 0, false, "", false, 6000, &r);
  TEST_ASSERT_EQUAL_UINT8(kTankOk, r.state);
  TEST_ASSERT_EQUAL_UINT32(0, r.volume_ml);
}

static void test_extrapolated_reading_is_shown_but_not_usable(void) {
  configDefaults(&g_cfg);
  TankConfig t = g_cfg.tanks.tank[kTankSolution];
  t.source = kTankSrcVl53l0x;
  t.cal = twoPoint(kTankSrcVl53l0x, 800, 10000, 200, 70000);
  TankFilter f;
  tankFilterReset(&f);
  for (int i = 0; i < 5; ++i) tankFilterPush(&f, 900, 5, 1000 + (uint64_t)i * 1000);
  TankReading r;
  tankEvaluate(t, kUnsetU32, f, 900, true, "", true, 5500, &r);
  TEST_ASSERT_EQUAL_UINT8(kTankExtrapolated, r.state);
  TEST_ASSERT_TRUE(r.extrapolated);
  TEST_ASSERT_FALSE(r.usable);
  TEST_ASSERT_EQUAL_UINT32(0, r.volume_ml);
}

// ===========================================================================
//  Alarms
// ===========================================================================
static void test_alarms_use_persistence_and_hysteresis(void) {
  configDefaults(&g_cfg);
  TankConfig t = g_cfg.tanks.tank[kTankReserve];
  t.low_ml = 20000;
  t.high_ml = 90000;
  t.hysteresis_ml = 2000;
  t.alarm_delay_s = 10;
  TankAlarmState a;
  tankAlarmReset(&a);
  tankAlarmUpdate(&a, t, true, 19000, 1000);
  TEST_ASSERT_EQUAL_UINT8(0, a.low_active);  // not yet sustained
  tankAlarmUpdate(&a, t, true, 19000, 10999);
  TEST_ASSERT_EQUAL_UINT8(0, a.low_active);
  tankAlarmUpdate(&a, t, true, 19000, 11000);
  TEST_ASSERT_EQUAL_UINT8(1, a.low_active);
  // Back above the threshold but inside the hysteresis: still low.
  tankAlarmUpdate(&a, t, true, 21000, 12000);
  tankAlarmUpdate(&a, t, true, 21000, 40000);
  TEST_ASSERT_EQUAL_UINT8(1, a.low_active);
  // An invalid reading neither clears nor raises.
  tankAlarmUpdate(&a, t, false, 50000, 41000);
  tankAlarmUpdate(&a, t, false, 50000, 90000);
  TEST_ASSERT_EQUAL_UINT8(1, a.low_active);
  // Past the hysteresis for the delay: cleared.
  tankAlarmUpdate(&a, t, true, 22000, 91000);
  tankAlarmUpdate(&a, t, true, 22000, 101000);
  TEST_ASSERT_EQUAL_UINT8(0, a.low_active);
  // High alarm, then a brief dip below it is not a clear.
  tankAlarmUpdate(&a, t, true, 95000, 102000);
  tankAlarmUpdate(&a, t, true, 95000, 112000);
  TEST_ASSERT_EQUAL_UINT8(1, a.high_active);
  tankAlarmUpdate(&a, t, true, 89000, 113000);
  tankAlarmUpdate(&a, t, true, 95000, 114000);
  tankAlarmUpdate(&a, t, true, 87000, 115000);
  tankAlarmUpdate(&a, t, true, 87000, 124000);
  TEST_ASSERT_EQUAL_UINT8(1, a.high_active);
  tankAlarmUpdate(&a, t, true, 87000, 125000);
  TEST_ASSERT_EQUAL_UINT8(0, a.high_active);
}

// ===========================================================================
//  Encoding and migration
// ===========================================================================
static void test_tanks_round_trip_through_the_bundle(void) {
  configDefaults(&g_cfg);
  TankConfig &r = g_cfg.tanks.tank[kTankReserve];
  r.source = kTankSrcHcsr04;
  r.capacity_ml = 200000;
  r.manual_ml = 150000;
  r.cal = twoPoint(kTankSrcHcsr04, 900, 20000, 300, 180000);
  g_cfg.network.rtc_enabled = 0;
  static uint8_t buf[kBundleEncodedMax];
  const size_t n = encodeBundle(g_cfg, buf, sizeof(buf));
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_TRUE(n + 256 <= (size_t)kBundleEncodedMax);
  static ConfigBundle back;
  TEST_ASSERT_TRUE(decodeBundle(buf, n, &back));
  TEST_ASSERT_EQUAL_UINT8(kTankSrcHcsr04, back.tanks.tank[1].source);
  TEST_ASSERT_EQUAL_UINT32(150000, back.tanks.tank[1].manual_ml);
  TEST_ASSERT_EQUAL_UINT16(300, back.tanks.tank[1].cal.pts[1].distance_mm);
  TEST_ASSERT_EQUAL_UINT8(0, back.network.rtc_enabled);
  TEST_ASSERT_EQUAL_STRING(g_cfg.tanks.tank[0].name, back.tanks.tank[0].name);
  // Worst case: five recipes of eight phases with the longest names, both
  // tanks with full tables. It must leave room in the encoding buffer.
  static ConfigBundle big;
  configDefaults(&big);
  big.recipes.count = kRecipeMax;
  for (int k = 0; k < kRecipeMax; ++k) {
    recipeDefaults(&big.recipes.items[k], (uint32_t)(k + 1), "R");
    memset(big.recipes.items[k].name, 'x', kNameMax - 1);
    big.recipes.items[k].name[kNameMax - 1] = '\0';
    big.recipes.items[k].phase_count = kEcPhaseMax;
  }
  memset(big.profile.name, 'p', kNameMax - 1);
  big.profile.name[kNameMax - 1] = '\0';
  for (int i = 0; i < kTankCount; ++i) {
    big.tanks.tank[i].cal.count = kTankCalPointsMax;
    big.tanks.tank[i].cal.kind = kTankCalTable;
    memset(big.tanks.tank[i].name, 'n', kTankNameMax - 1);
    big.tanks.tank[i].name[kTankNameMax - 1] = '\0';
  }
  memset(big.network.wifi_ssid, 's', kSsidMax - 1);
  big.network.wifi_ssid[kSsidMax - 1] = '\0';
  memset(big.network.mqtt_host, 'm', kHostMax - 1);
  big.network.mqtt_host[kHostMax - 1] = '\0';
  memset(big.network.ntp_host, 't', kHostMax - 1);
  big.network.ntp_host[kHostMax - 1] = '\0';
  const size_t worst = encodeBundle(big, buf, sizeof(buf));
  char msg[64];
  snprintf(msg, sizeof(msg), "worst case %u of %u bytes", (unsigned)worst, (unsigned)kBundleEncodedMax);
  TEST_ASSERT_TRUE_MESSAGE(worst > 0 && worst + 64 <= (size_t)kBundleEncodedMax, msg);
  // A fresh bundle keeps its 5 min waits through storage.
  TEST_ASSERT_EQUAL_UINT32(300000, back.install.pumps[2].post_dose_wait_ms);
}

// Format 8 -> 9: the reservoir volume IS the solution tank's manual volume
// (nothing moves, the reserve starts empty-unknown), an UNSET mixing wait
// gets the 5 min commissioning default, and a configured one is kept as it
// was, like calibrations and recipes.
static void test_format8_migrates_reservoir_and_only_missing_waits(void) {
  configDefaults(&g_cfg);
  g_cfg.config_revision = 50;
  g_cfg.control.reservoir_ml = 42000;
  g_cfg.install.pumps[0].post_dose_wait_ms = kUnsetU32;
  g_cfg.install.pumps[1].post_dose_wait_ms = 60000;
  g_cfg.install.pumps[2].post_dose_wait_ms = 120000;
  g_cfg.install.pumps[3].post_dose_wait_ms = kUnsetU32;
  g_cfg.install.pumps[0].cal_volume_ul = 33000;
  g_cfg.install.pumps[0].cal_duration_ms = 2000;
  computePumpRate(&g_cfg.install.pumps[0]);
  g_cfg.install.ph_persistence_s = 120;
  copyString(g_cfg.network.wifi_ssid, sizeof(g_cfg.network.wifi_ssid), "linksys");
  static uint8_t buf[kBundleEncodedMax];
  const size_t n = encodeBundle(g_cfg, buf, sizeof(buf));
  // Make it a format-8 bundle: drop format 9's trailer, format 10's
  // identity (two empty strings: one length byte each) and format 11's two
  // light-wiring flags.
  static uint8_t tmp[1024];
  ByteWriter w(tmp, sizeof(tmp));
  w.u8(g_cfg.network.rtc_enabled);
  encodeTankSet(w, g_cfg.tanks);
  for (int i = 0; i < kPumpCount; ++i) {
    w.u8(g_cfg.install.pumps[i].cal_method);
    w.i64(g_cfg.install.pumps[i].cal_utc_ms);
  }
  w.str(g_cfg.network.machine_name, sizeof(g_cfg.network.machine_name));
  w.str(g_cfg.network.location, sizeof(g_cfg.network.location));
  w.u8(g_cfg.schedule.light1.unwired);
  w.u8(g_cfg.schedule.light2.unwired);
  buf[0] = 8;
  buf[1] = 0;
  static ConfigBundle back;
  TEST_ASSERT_TRUE_MESSAGE(decodeBundle(buf, n - w.at, &back), "format 8 no longer decodes");
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, back.install.pumps[0].post_dose_wait_ms);  // before the migration
  ledgerInit(&g_ledger);
  MigrationReport r;
  completeMigration(&back, &g_ledger, 8, kLedgerFormatVersion, &r);
  TEST_ASSERT_TRUE(r.config_changed);
  TEST_ASSERT_TRUE(r.tanks_from_reservoir);
  TEST_ASSERT_EQUAL_UINT16(8, r.config_from);
  TEST_ASSERT_EQUAL_UINT8(0x09, r.waits_defaulted);  // pumps 1 and 4
  TEST_ASSERT_EQUAL_UINT32(300000, back.install.pumps[0].post_dose_wait_ms);
  TEST_ASSERT_EQUAL_UINT32(60000, back.install.pumps[1].post_dose_wait_ms);
  TEST_ASSERT_EQUAL_UINT32(120000, back.install.pumps[2].post_dose_wait_ms);
  TEST_ASSERT_EQUAL_UINT32(300000, back.install.pumps[3].post_dose_wait_ms);
  // Kept: the reservoir (now the solution tank's), calibration, pH timing,
  // network.
  TEST_ASSERT_EQUAL_UINT32(42000, back.control.reservoir_ml);
  TEST_ASSERT_EQUAL_UINT8(kTankSrcManual, back.tanks.tank[kTankSolution].source);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, back.tanks.tank[kTankReserve].manual_ml);
  TEST_ASSERT_EQUAL_UINT32(16500, back.install.pumps[0].rate_ul_per_s);
  TEST_ASSERT_EQUAL_UINT32(120, back.install.ph_persistence_s);
  TEST_ASSERT_EQUAL_STRING("linksys", back.network.wifi_ssid);
  TEST_ASSERT_EQUAL_UINT8(1, back.network.rtc_enabled);
  ValidationError e;
  TEST_ASSERT_TRUE_MESSAGE(validateBundle(back, &e), e.message);
  // The solution volume is "known" for commissioning purposes.
  TEST_ASSERT_EQUAL_UINT32(0, solutionVolumeMissing(back));
  back.tanks.tank[kTankSolution].source = kTankSrcHcsr04;
  TEST_ASSERT_EQUAL_UINT32(kMissSolutionCalibration, solutionVolumeMissing(back));
  // The report says so.
  static char json[2048];
  JsonWriter jw(json, sizeof(json));
  writeMigrationJson(jw, r);
  TEST_ASSERT_TRUE(jw.ok());
  TEST_ASSERT_NOT_NULL(strstr(json, "\"reservoir_to_solution_tank\":true"));
  TEST_ASSERT_NOT_NULL(strstr(json, "\"mixing_wait_defaulted\":[\"pump-1\",\"pump-4\"]"));
}

// ===========================================================================
//  DS3231
// ===========================================================================
static void test_ds3231_round_trip_and_validity(void) {
  // 2026-11-20T17:04:05Z, a Friday.
  const int64_t t = 1795194245000ll;
  uint8_t regs[7];
  TEST_ASSERT_TRUE(ds3231Encode(t, regs));
  TEST_ASSERT_EQUAL_HEX8(0x05, regs[0]);
  TEST_ASSERT_EQUAL_HEX8(0x04, regs[1]);
  TEST_ASSERT_EQUAL_HEX8(0x17, regs[2]);
  TEST_ASSERT_EQUAL_HEX8(0x05, regs[3]);  // Friday (Monday = 1)
  TEST_ASSERT_EQUAL_HEX8(0x20, regs[4]);
  TEST_ASSERT_EQUAL_HEX8(0x11, regs[5]);
  TEST_ASSERT_EQUAL_HEX8(0x26, regs[6]);
  int64_t back = 0;
  TEST_ASSERT_EQUAL_UINT8(kRtcDecodeOk, ds3231Decode(regs, &back));
  TEST_ASSERT_EQUAL_INT64(t, back);
  // Leap day, end of century range.
  TEST_ASSERT_TRUE(ds3231Encode(1835481599000ll, regs));  // 2028-02-29T23:59:59Z
  TEST_ASSERT_EQUAL_HEX8(0x29, regs[4]);
  TEST_ASSERT_EQUAL_HEX8(0x02, regs[5]);
  TEST_ASSERT_EQUAL_UINT8(kRtcDecodeOk, ds3231Decode(regs, &back));
  TEST_ASSERT_EQUAL_INT64(1835481599000ll, back);
  // A fresh module after power-up reads 2000-01-01: implausible.
  const uint8_t fresh[7] = {0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x00};
  TEST_ASSERT_EQUAL_UINT8(kRtcDecodeImplausible, ds3231Decode(fresh, &back));
  // Corrupt BCD, impossible dates, 12-hour mode.
  uint8_t bad[7];
  memcpy(bad, regs, 7);
  bad[0] = 0x6A;
  TEST_ASSERT_EQUAL_UINT8(kRtcDecodeBadField, ds3231Decode(bad, &back));
  const uint8_t feb31[7] = {0x00, 0x00, 0x00, 0x03, 0x31, 0x02, 0x27};
  TEST_ASSERT_EQUAL_UINT8(kRtcDecodeBadDate, ds3231Decode(feb31, &back));
  memcpy(bad, regs, 7);
  bad[2] = 0x40 | 0x11;
  TEST_ASSERT_EQUAL_UINT8(kRtcDecode12Hour, ds3231Decode(bad, &back));
  // The century bit does not change a 20xx year.
  memcpy(bad, regs, 7);
  bad[5] |= 0x80;
  TEST_ASSERT_EQUAL_UINT8(kRtcDecodeOk, ds3231Decode(bad, &back));
  TEST_ASSERT_FALSE(ds3231Encode(1600000000000ll, regs));  // 2020: refused
}

// The RTC is written rarely: never from an untrusted (or RTC-derived) clock,
// always when invalid, otherwise only on a real drift, at most daily.
static void test_rtc_refresh_policy(void) {
  const uint64_t never = UINT64_MAX;
  const uint64_t day = 24ull * 3600ull * 1000ull;
  TEST_ASSERT_FALSE(rtcShouldRefresh(false, false, 0, never));
  TEST_ASSERT_TRUE(rtcShouldRefresh(true, false, 0, never));
  TEST_ASSERT_FALSE(rtcShouldRefresh(true, true, 1500, never));
  TEST_ASSERT_TRUE(rtcShouldRefresh(true, true, 2500, never));
  TEST_ASSERT_TRUE(rtcShouldRefresh(true, true, -2500, never));
  TEST_ASSERT_FALSE(rtcShouldRefresh(true, true, 5000, day - 1));
  TEST_ASSERT_TRUE(rtcShouldRefresh(true, true, 5000, day));
  TEST_ASSERT_TRUE(rtcShouldRefresh(true, false, 0, 1000));  // invalid: always
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_new_tanks_start_manual_with_distinct_default_pins);
  RUN_TEST(test_tank_pins_are_audited);
  RUN_TEST(test_two_vl53l0x_need_xshut_and_distinct_addresses);
  RUN_TEST(test_two_point_calibration_reproduces_its_references);
  RUN_TEST(test_calibration_from_two_intermediate_levels);
  RUN_TEST(test_bad_calibrations_are_refused);
  RUN_TEST(test_table_calibration_is_piecewise_linear);
  RUN_TEST(test_calibration_follows_the_sensor_not_the_name);
  RUN_TEST(test_calibration_json_keeps_the_previous_one_on_failure);
  RUN_TEST(test_only_valid_samples_enter_the_median_and_refresh_its_age);
  RUN_TEST(test_extrapolated_reading_is_shown_but_not_usable);
  RUN_TEST(test_alarms_use_persistence_and_hysteresis);
  RUN_TEST(test_tanks_round_trip_through_the_bundle);
  RUN_TEST(test_format8_migrates_reservoir_and_only_missing_waits);
  RUN_TEST(test_ds3231_round_trip_and_validity);
  RUN_TEST(test_rtc_refresh_policy);
  return UNITY_END();
}
