// Host tests for the hydro_core foundation: text/number helpers, the
// deterministic JSON writer, configuration validation and persistence (the
// sensor object and the format 5 -> 6 migration included), filters and
// stability windows, dose arithmetic and the dose ledger. The PHEC protocol
// and its acquisition quality are in test_phec.
//
// SCOPE: these exercise pure logic compiled for the host. They say nothing
// about flash behaviour on power loss, UART timing or GPIO behaviour.

#include <unity.h>

#include <cstdio>
#include <cstring>

#include <ArduinoJson.h>

#include "hc_config.h"
#include "hc_config_json.h"
#include "hc_dose.h"
#include "hc_filter.h"
#include "hc_inventory.h"
#include "hc_json_writer.h"
#include "hc_ledger.h"
#include "hc_migration.h"
#include "hc_net_timing.h"
#include "hc_outputs.h"
#include "hc_phec.h"
#include "hc_util.h"

using namespace hc;

// Format 11 appended one wiring flag per light after the identity.
static const size_t kFormat11TrailerBytes = 2;

// Format 10 appended the machine's display name and location (and format 11
// its two bytes after them): what a test cuts to build a format-9 bundle.
static size_t format10TrailerBytes(const ConfigBundle &c) {
  return 1 + strlen(c.network.machine_name) + 1 + strlen(c.network.location) + kFormat11TrailerBytes;
}

// Format 9 appended the RTC switch and the two tanks after format 7's access
// point name, and format 10 the identity after them. A test that builds an
// OLDER format (8 or below) from a current encoding cuts exactly these bytes.
static size_t format9TrailerBytes(const ConfigBundle &c) {
  static uint8_t tmp[1024];
  ByteWriter w(tmp, sizeof(tmp));
  w.u8(c.network.rtc_enabled);
  encodeTankSet(w, c.tanks);
  for (int i = 0; i < kPumpCount; ++i) {
    w.u8(c.install.pumps[i].cal_method);
    w.i64(c.install.pumps[i].cal_utc_ms);
  }
  return w.ok ? w.at + format10TrailerBytes(c) : 0;
}

void setUp(void) {}
void tearDown(void) {}

// ===========================================================================
//  Utilities
// ===========================================================================
static void test_crc32_known_vector(void) {
  const char *s = "123456789";
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, crc32((const uint8_t *)s, 9));
  // Streaming equals one-shot.
  uint32_t c = crc32Update(0, (const uint8_t *)s, 4);
  c = crc32Update(c, (const uint8_t *)s + 4, 5);
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, c);
}

static void test_u64_strings(void) {
  char buf[24];
  u64ToString(18446744073709551615ull, buf);
  TEST_ASSERT_EQUAL_STRING("18446744073709551615", buf);
  uint64_t v = 0;
  TEST_ASSERT_TRUE(stringToU64("9007199254740993", 16, &v));
  TEST_ASSERT_TRUE(v == 9007199254740993ull);
  TEST_ASSERT_FALSE(stringToU64("0042", 4, &v));
  TEST_ASSERT_FALSE(stringToU64("-1", 2, &v));
  TEST_ASSERT_FALSE(stringToU64("18446744073709551616", 20, &v));
  i64ToString(INT64_MIN, buf);
  TEST_ASSERT_EQUAL_STRING("-9223372036854775808", buf);
}

static void test_format_fixed(void) {
  char buf[32];
  formatFixed(5830, 3, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("5.830", buf);
  formatFixed(-5, 3, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("-0.005", buf);
  formatFixed(0, 2, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("0.00", buf);
  formatFixed(1500, 3, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("1.500", buf);
  formatFixed(42, 0, buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("42", buf);
  TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)formatFixed(123456, 3, buf, 4));
}

static void test_utf8_validation(void) {
  TEST_ASSERT_TRUE(isSafeUtf8Text("Laitue \xE2\x80\x94 plants \xC3\xA9tablis"));
  TEST_ASSERT_FALSE(isSafeUtf8Text("bad\x01"));
  TEST_ASSERT_FALSE(isSafeUtf8Text("\xC0\xAF"));  // overlong
  TEST_ASSERT_FALSE(isSafeUtf8Text("\xE2\x80"));  // truncated
  char dst[6];
  copyString(dst, sizeof(dst), "ab\xC3\xA9\xC3\xA9");  // must not split a sequence
  TEST_ASSERT_TRUE(isSafeUtf8Text(dst));
}

// ===========================================================================
//  JSON writer
// ===========================================================================
static void test_json_writer_structure_and_escaping(void) {
  char buf[256];
  JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvStr("s", "a\"b\\c\n");
  w.kvNull("n");
  w.kvBool("t", true);
  w.kvU64Str("seq", 18446744073709551615ull);
  w.kvFixed("ph", 5830, 3);
  w.kvU32OrNull("u", kUnsetU32);
  w.key("arr");
  w.beginArray();
  w.valueI64(-1);
  w.valueStr("x");
  w.beginObject();
  w.endObject();
  w.endArray();
  w.endObject();
  TEST_ASSERT_TRUE(w.ok());
  TEST_ASSERT_EQUAL_STRING(
      "{\"s\":\"a\\\"b\\\\c\\n\",\"n\":null,\"t\":true,\"seq\":\"18446744073709551615\","
      "\"ph\":5.830,\"u\":null,\"arr\":[-1,\"x\",{}]}",
      buf);
  // And it parses.
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, buf));
}

static void test_json_writer_never_truncates_silently(void) {
  char buf[16];
  JsonWriter w(buf, sizeof(buf));
  w.beginObject();
  w.kvStr("key", "a long value that cannot fit");
  w.endObject();
  TEST_ASSERT_FALSE(w.ok());
}

// ===========================================================================
//  Configuration
// ===========================================================================
static ConfigBundle g_cfg;

static void test_defaults_validate_and_start_unset(void) {
  configDefaults(&g_cfg);
  ValidationError e;
  TEST_ASSERT_TRUE_MESSAGE(validateBundle(g_cfg, &e), e.message);
  // pH: the operator's two boundaries; the target is only the ordering anchor.
  TEST_ASSERT_EQUAL_INT32(5600, g_cfg.profile.ph.band_low);
  TEST_ASSERT_EQUAL_INT32(6000, g_cfg.profile.ph.band_high);
  // EC has no fixed band: only margins around whatever the phase target is.
  TEST_ASSERT_EQUAL_INT32(100, g_cfg.profile.ec_tol.band_low);
  TEST_ASSERT_EQUAL_INT32(1000, g_cfg.profile.ec_tol.hard_high);
  // Neither loop is enabled until the operator asks: monitoring only.
  TEST_ASSERT_EQUAL_UINT8(0, g_cfg.control.ec_enabled);
  TEST_ASSERT_EQUAL_UINT8(0, g_cfg.control.ph_enabled);
  TEST_ASSERT_EQUAL_UINT8(kModeMonitor, g_cfg.control.mode);
  // Calibration-dependent values start unset, never zero.
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_cfg.install.pumps[0].rate_ul_per_s);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_cfg.install.pumps[0].cal_volume_ul);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_cfg.install.pumps[0].cal_duration_ms);
  TEST_ASSERT_EQUAL_UINT8(kRoleUnassigned, g_cfg.install.pumps[0].role);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_cfg.install.ec_dose_ul_per_l);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_cfg.control.reservoir_ml);
  TEST_ASSERT_EQUAL_UINT8(kGateBlockWhenEmpty, g_cfg.install.inventory_gate);
  // The PHEC instrument: the converter the operator installed (automatic
  // direction, ESP32 TX GPIO23 -> TXD, RX GPIO18 <- RXD, no DE/RE output);
  // the electrode constant is never assumed.
  TEST_ASSERT_EQUAL_UINT8(kXcvrAutoDirection, g_cfg.sensor.transceiver);
  TEST_ASSERT_EQUAL_UINT8(23, g_cfg.sensor.tx_pin);
  TEST_ASSERT_EQUAL_UINT8(18, g_cfg.sensor.rx_pin);
  TEST_ASSERT_EQUAL_UINT8(kSensorNoPin, g_cfg.sensor.de_pin);
  TEST_ASSERT_TRUE(sensorWiringIsInstalled(g_cfg.sensor));
  TEST_ASSERT_EQUAL_UINT8(kElectrodeUnconfirmed, g_cfg.sensor.electrode);
  TEST_ASSERT_EQUAL_UINT32(1000, g_cfg.sensor.poll_period_ms);
  TEST_ASSERT_EQUAL_UINT32(300, g_cfg.sensor.response_timeout_ms);
  TEST_ASSERT_EQUAL_UINT32(3000, g_cfg.sensor.freshness_ms);
  TEST_ASSERT_EQUAL_UINT8(3, g_cfg.sensor.median_window);
  // A new recipe keeps one phase, and a new phase lasts 7 days.
  TEST_ASSERT_EQUAL_UINT8(1, g_cfg.recipes.items[0].phase_count);
  TEST_ASSERT_EQUAL_UINT16(7, g_cfg.recipes.items[0].phases[0].days);
  TEST_ASSERT_EQUAL_UINT16(1, g_cfg.recipes.items[0].ratio_a);
  TEST_ASSERT_EQUAL_UINT16(1, g_cfg.recipes.items[0].ratio_b);
  // Nothing is missing while nothing is enabled: a disabled loop is never a
  // commissioning failure.
  TEST_ASSERT_EQUAL_UINT32(0, commissioningMissing(g_cfg, kModeMonitor));
  const uint32_t ph_miss = commissioningMissingPh(g_cfg);
  TEST_ASSERT_FALSE(ph_miss & kMissSensorWiring);      // the installed converter
  TEST_ASSERT_FALSE(ph_miss & kMissElectrodeProfile);  // pH never needs the EC constant
  TEST_ASSERT_FALSE(ph_miss & kMissPhCalibration);     // retired: the instrument is calibrated
  TEST_ASSERT_TRUE(ph_miss & kMissPhRole);
  const uint32_t ec_miss = commissioningMissingEc(g_cfg);
  TEST_ASSERT_FALSE(ec_miss & kMissSensorWiring);
  TEST_ASSERT_TRUE(ec_miss & kMissElectrodeProfile);
  TEST_ASSERT_FALSE(ec_miss & kMissEcCalibration);
  TEST_ASSERT_TRUE(ec_miss & kMissRoleA);
  TEST_ASSERT_TRUE(ec_miss & kMissIncrement);
  TEST_ASSERT_TRUE(ec_miss & kMissReservoir);
  // Enabling only pH must not import the EC loop's missing setup.
  g_cfg.control.ph_enabled = 1;
  controlDeriveMode(&g_cfg.control);
  TEST_ASSERT_EQUAL_UINT32(ph_miss, commissioningMissing(g_cfg, g_cfg.control.mode));
}

static void test_band_nesting_enforced(void) {
  configDefaults(&g_cfg);
  ValidationError e;
  g_cfg.profile.ph.warn_low = 5600;  // equal to band_low: must be strictly below
  TEST_ASSERT_FALSE(validateProfile(g_cfg.profile, &e));
  configDefaults(&g_cfg);
  g_cfg.profile.ph.hard_high = kUnsetI32;
  TEST_ASSERT_FALSE(validateProfile(g_cfg.profile, &e));
  // EC margins must stay nested: deadband <= warning <= hard lockout.
  configDefaults(&g_cfg);
  g_cfg.profile.ec_tol.warn_high = 50;  // below the deadband
  TEST_ASSERT_FALSE(validateProfile(g_cfg.profile, &e));
  configDefaults(&g_cfg);
  g_cfg.profile.ec_tol.band_low = 0;
  g_cfg.profile.ec_tol.band_high = 0;
  TEST_ASSERT_FALSE_MESSAGE(validateProfile(g_cfg.profile, &e), "a zero deadband was accepted");
}

// The working EC band is built around the ACTIVE phase target, never stored
// as absolute bounds, and never allowed to go negative.
static void test_ec_band_follows_the_phase_target(void) {
  configDefaults(&g_cfg);
  Band b = ecBandForTarget(g_cfg.profile.ec_tol, 1400);
  TEST_ASSERT_EQUAL_INT32(1400, b.target);
  TEST_ASSERT_EQUAL_INT32(1300, b.band_low);
  TEST_ASSERT_EQUAL_INT32(1500, b.band_high);
  TEST_ASSERT_EQUAL_INT32(1100, b.warn_low);
  TEST_ASSERT_EQUAL_INT32(400, b.hard_low);
  // A low target clamps at zero and keeps a strict ordering.
  b = ecBandForTarget(g_cfg.profile.ec_tol, 600);
  TEST_ASSERT_EQUAL_INT32(500, b.band_low);
  TEST_ASSERT_TRUE(b.warn_low < b.band_low);
  TEST_ASSERT_TRUE(b.hard_low < b.warn_low);
  TEST_ASSERT_TRUE(b.hard_low >= 0);
  // No target: no band at all rather than a fabricated one.
  b = ecBandForTarget(g_cfg.profile.ec_tol, kUnsetI32);
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, b.target);
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, b.band_low);
}

// Ratios are proportions of delivered volume. The split is exact: the two
// shares always add up to the requested total.
static void test_ratio_split_is_exact_and_inherits(void) {
  configDefaults(&g_cfg);
  g_cfg.recipes.items[0].ratio_a = 1;
  g_cfg.recipes.items[0].ratio_b = 1;
  g_cfg.recipes.items[0].phase_count = 2;
  g_cfg.recipes.items[0].phases[0].ratio_a = 0;  // inherits
  g_cfg.recipes.items[0].phases[0].ratio_b = 0;
  g_cfg.recipes.items[0].phases[1].days = 7;
  g_cfg.recipes.items[0].phases[1].target_uscm = 1400;
  g_cfg.recipes.items[0].phases[1].ratio_a = 150;
  g_cfg.recipes.items[0].phases[1].ratio_b = 100;

  uint32_t a = 0, b = 0;
  TEST_ASSERT_TRUE(recipeRatio(g_cfg.recipes.items[0], 0, &a, &b));
  TEST_ASSERT_EQUAL_UINT32(1, a);
  TEST_ASSERT_EQUAL_UINT32(1, b);
  TEST_ASSERT_TRUE(recipeRatio(g_cfg.recipes.items[0], 1, &a, &b));
  TEST_ASSERT_EQUAL_UINT32(150, a);
  TEST_ASSERT_EQUAL_UINT32(100, b);

  uint32_t ua = 0, ub = 0;
  splitByRatio(4000, 1, 1, &ua, &ub);
  TEST_ASSERT_EQUAL_UINT32(2000, ua);
  TEST_ASSERT_EQUAL_UINT32(2000, ub);
  splitByRatio(4000, 150, 100, &ua, &ub);
  TEST_ASSERT_EQUAL_UINT32(2400, ua);
  TEST_ASSERT_EQUAL_UINT32(1600, ub);
  // An awkward total still adds up exactly: the remainder goes to B.
  splitByRatio(1001, 1, 2, &ua, &ub);
  TEST_ASSERT_EQUAL_UINT32(1001, ua + ub);
  // A one-sided proportion is legitimate.
  splitByRatio(1000, 150, 0, &ua, &ub);
  TEST_ASSERT_EQUAL_UINT32(1000, ua);
  TEST_ASSERT_EQUAL_UINT32(0, ub);
}

// Phase boundaries are cumulative durations in grow-session days; after the
// last one the final phase is maintained rather than restarted.
static void test_phase_lookup_uses_cumulative_days(void) {
  configDefaults(&g_cfg);
  g_cfg.recipes.items[0].phase_count = 3;
  g_cfg.recipes.items[0].phases[0].days = 7;
  g_cfg.recipes.items[0].phases[1].days = 7;
  g_cfg.recipes.items[0].phases[2].days = 7;
  bool final_hold = false;
  TEST_ASSERT_EQUAL_UINT8(0, recipePhaseAt(g_cfg.recipes.items[0], 0, &final_hold));
  TEST_ASSERT_EQUAL_UINT8(0, recipePhaseAt(g_cfg.recipes.items[0], 6, &final_hold));
  TEST_ASSERT_EQUAL_UINT8(1, recipePhaseAt(g_cfg.recipes.items[0], 7, &final_hold));
  TEST_ASSERT_EQUAL_UINT8(2, recipePhaseAt(g_cfg.recipes.items[0], 14, &final_hold));
  TEST_ASSERT_FALSE(final_hold);
  TEST_ASSERT_EQUAL_UINT8(2, recipePhaseAt(g_cfg.recipes.items[0], 21, &final_hold));
  TEST_ASSERT_TRUE_MESSAGE(final_hold, "the recipe restarted instead of maintaining its final phase");
  TEST_ASSERT_EQUAL_UINT32(7, recipePhaseEndDay(g_cfg.recipes.items[0], 0));
  TEST_ASSERT_EQUAL_UINT32(21, recipePhaseEndDay(g_cfg.recipes.items[0], 2));
}

// Flow is derived from the measured volume/time pair, and stays unset when
// the pair is incomplete.
static void test_pump_rate_derives_from_the_measured_pair(void) {
  PumpConfig p;
  memset(&p, 0, sizeof(p));
  p.cal_volume_ul = 33000;
  p.cal_duration_ms = 2000;
  computePumpRate(&p);
  TEST_ASSERT_EQUAL_UINT32(16500, p.rate_ul_per_s);
  p.cal_duration_ms = kUnsetU32;
  computePumpRate(&p);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, p.rate_ul_per_s);
  p.cal_duration_ms = 0;
  computePumpRate(&p);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, p.rate_ul_per_s);
}

// ON inclusive, OFF exclusive, midnight crossing, and an override that HOLDS
// until the operator applies that light's schedule again.
static void test_light_schedule_and_override(void) {
  LightConfig l;
  memset(&l, 0, sizeof(l));
  l.on_min = 7 * 60;
  l.off_min = 21 * 60;
  l.override_mode = kLightOverrideNone;
  TEST_ASSERT_FALSE(lightRequiredState(l, true, 6 * 60 + 59));
  TEST_ASSERT_TRUE(lightRequiredState(l, true, 7 * 60));       // ON inclusive
  TEST_ASSERT_TRUE(lightRequiredState(l, true, 20 * 60 + 59));
  TEST_ASSERT_FALSE(lightRequiredState(l, true, 21 * 60));     // OFF exclusive
  // Without valid time a scheduled light stays OFF: the validated fail-safe.
  TEST_ASSERT_FALSE(lightRequiredState(l, false, 12 * 60));

  // Across midnight.
  l.on_min = 20 * 60;
  l.off_min = 6 * 60;
  TEST_ASSERT_TRUE(lightRequiredState(l, true, 23 * 60));
  TEST_ASSERT_TRUE(lightRequiredState(l, true, 2 * 60));
  TEST_ASSERT_FALSE(lightRequiredState(l, true, 12 * 60));

  // A forced light stays forced: without a usable clock, at every minute of
  // the day, and in particular ACROSS its own ON and OFF boundaries. Nothing
  // but applying the schedule again releases it.
  l.override_mode = kLightOverrideOn;
  TEST_ASSERT_TRUE(lightRequiredState(l, false, 12 * 60));
  for (uint16_t m = 0; m < 1440; m += 37) {
    TEST_ASSERT_TRUE_MESSAGE(lightRequiredState(l, true, m), "a forced light was released by a boundary");
  }
  l.override_mode = kLightOverrideOff;
  for (uint16_t m = 0; m < 1440; m += 37) {
    TEST_ASSERT_FALSE_MESSAGE(lightRequiredState(l, true, m), "a forced-off light switched itself back on");
  }
  // Applying the schedule is what releases it; the light then follows the
  // interval again from that same minute.
  l.override_mode = kLightOverrideNone;
  TEST_ASSERT_TRUE(lightRequiredState(l, true, 23 * 60));
  TEST_ASSERT_FALSE(lightRequiredState(l, true, 12 * 60));

  // An unconfigured schedule is not a 24 h ON, and identical times are refused.
  ConfigBundle c;
  configDefaults(&c);
  ValidationError e;
  c.schedule.light1.on_min = kUnsetU16;
  c.schedule.light1.off_min = kUnsetU16;
  TEST_ASSERT_TRUE(validateSchedule(c.schedule, &e));
  c.schedule.light1.on_min = 8 * 60;
  c.schedule.light1.off_min = 8 * 60;
  TEST_ASSERT_FALSE_MESSAGE(validateSchedule(c.schedule, &e), "identical ON/OFF times were accepted");
}

static void test_duplicate_role_rejected(void) {
  configDefaults(&g_cfg);
  g_cfg.install.pumps[0].role = kRoleNutrientA;
  g_cfg.install.pumps[2].role = kRoleNutrientA;
  ValidationError e;
  TEST_ASSERT_FALSE(validateInstallation(g_cfg.install, &e));
  TEST_ASSERT_EQUAL_INT(-1, pumpIndexForRole(g_cfg.install, kRoleNutrientA));
}

static void test_pulse_bounds_respect_hardware_ceiling(void) {
  configDefaults(&g_cfg);
  ValidationError e;
  g_cfg.install.pumps[1].min_pulse_ms = 200;
  g_cfg.install.pumps[1].max_pulse_ms = 300001;
  TEST_ASSERT_FALSE(validateInstallation(g_cfg.install, &e));
  g_cfg.install.pumps[1].max_pulse_ms = 300000;
  TEST_ASSERT_TRUE(validateInstallation(g_cfg.install, &e));
}

// The persisted blobs must fit the buffers the stores allocate, with margin
// that is measured rather than assumed: these sizes are static RAM on the
// node, twice over, so they are not rounded up "just in case".
static void test_persisted_blobs_fit_their_buffers(void) {
  configDefaults(&g_cfg);
  // A full collection of recipes, each with every phase used, and the longest
  // machine name and location: the largest a valid configuration can be.
  memset(g_cfg.network.machine_name, 'N', kMachineNameMax - 1);
  g_cfg.network.machine_name[kMachineNameMax - 1] = '\0';
  memset(g_cfg.network.location, 'L', kLocationMax - 1);
  g_cfg.network.location[kLocationMax - 1] = '\0';
  g_cfg.recipes.count = kRecipeMax;
  for (int r = 0; r < kRecipeMax; ++r) {
    recipeDefaults(&g_cfg.recipes.items[r], (uint32_t)(r + 1), "Une recette au nom plutot long");
    g_cfg.recipes.items[r].phase_count = kEcPhaseMax;
    for (int p = 0; p < kEcPhaseMax; ++p) {
      g_cfg.recipes.items[r].phases[p].days = 30;
      g_cfg.recipes.items[r].phases[p].target_uscm = 1500;
    }
  }
  static uint8_t buf[kBundleEncodedMax];
  const size_t n = encodeBundle(g_cfg, buf, sizeof(buf));
  TEST_ASSERT_TRUE_MESSAGE(n > 0, "the largest valid bundle did not fit its buffer");
  char msg[96];
  snprintf(msg, sizeof(msg), "bundle %u of %u bytes", (unsigned)n, (unsigned)kBundleEncodedMax);
  TEST_ASSERT_TRUE_MESSAGE(n + 128 <= (size_t)kBundleEncodedMax, msg);

  LedgerState l;
  ledgerInit(&l);
  l.batch.active = 1;
  l.batch.recipe = g_cfg.recipes.items[0];
  l.ring_count = kLedgerRing;
  for (int i = 0; i < kLedgerRing; ++i) l.ring[i].action_id = (uint32_t)(i + 1);
  static uint8_t lbuf[kLedgerEncodedMax];
  const size_t m = encodeLedger(l, lbuf, sizeof(lbuf));
  TEST_ASSERT_TRUE_MESSAGE(m > 0, "a full ledger did not fit its buffer");
  snprintf(msg, sizeof(msg), "ledger %u of %u bytes", (unsigned)m, (unsigned)kLedgerEncodedMax);
  TEST_ASSERT_TRUE_MESSAGE(m + 128 <= (size_t)kLedgerEncodedMax, msg);
}

static void test_bundle_encode_roundtrip(void) {
  configDefaults(&g_cfg);
  g_cfg.config_revision = 77;
  g_cfg.install.pumps[3].role = kRolePhDown;
  g_cfg.install.pumps[3].cal_volume_ul = 2500;
  g_cfg.install.pumps[3].cal_duration_ms = 2000;
  computePumpRate(&g_cfg.install.pumps[3]);
  g_cfg.control.ec_enabled = 1;
  g_cfg.control.reservoir_ml = 45000;
  controlDeriveMode(&g_cfg.control);
  g_cfg.recipes.items[0].phase_count = 2;
  g_cfg.recipes.items[0].phases[1].days = 10;
  g_cfg.recipes.items[0].phases[1].target_uscm = 1400;
  g_cfg.recipes.items[0].phases[1].ratio_a = 150;
  g_cfg.recipes.items[0].phases[1].ratio_b = 100;
  g_cfg.schedule.light2.override_mode = kLightOverrideOff;
  g_cfg.schedule.circulation_on = 1;
  g_cfg.calib.ph.method = kPhCalTwoPointCurrent;
  g_cfg.calib.ph.slope_mph_per_ua = 0.75f;
  copyString(g_cfg.network.mqtt_host, sizeof(g_cfg.network.mqtt_host), "192.168.1.50");
  g_cfg.sensor.transceiver = kXcvrManualDeRe;
  g_cfg.sensor.de_pin = 21;
  g_cfg.sensor.de_active_high = 0;
  g_cfg.sensor.tx_pin = 23;
  g_cfg.sensor.rx_pin = 18;
  g_cfg.sensor.electrode = kElectrodeK10;
  g_cfg.sensor.revision = 5;
  copyString(g_cfg.sensor.instrument_label, sizeof(g_cfg.sensor.instrument_label), "PHEC bac 1");
  copyString(g_cfg.network.ap_ssid, sizeof(g_cfg.network.ap_ssid), "hydro-node1");
  static uint8_t buf[kBundleEncodedMax];
  const size_t n = encodeBundle(g_cfg, buf, sizeof(buf));
  TEST_ASSERT_TRUE(n > 0);
  static ConfigBundle back;
  TEST_ASSERT_TRUE(decodeBundle(buf, n, &back));
  TEST_ASSERT_EQUAL_UINT32(77, back.config_revision);
  TEST_ASSERT_EQUAL_UINT8(kRolePhDown, back.install.pumps[3].role);
  TEST_ASSERT_EQUAL_UINT32(1250, back.install.pumps[3].rate_ul_per_s);
  TEST_ASSERT_EQUAL_UINT32(2500, back.install.pumps[3].cal_volume_ul);
  TEST_ASSERT_EQUAL_UINT8(1, back.control.ec_enabled);
  TEST_ASSERT_EQUAL_UINT32(45000, back.control.reservoir_ml);
  TEST_ASSERT_EQUAL_UINT8(2, back.recipes.items[0].phase_count);
  TEST_ASSERT_EQUAL_UINT16(150, back.recipes.items[0].phases[1].ratio_a);
  TEST_ASSERT_EQUAL_UINT8(kLightOverrideOff, back.schedule.light2.override_mode);
  TEST_ASSERT_EQUAL_UINT8(1, back.schedule.circulation_on);
  TEST_ASSERT_EQUAL_STRING("192.168.1.50", back.network.mqtt_host);
  // The analog calibration survives as an archive; nothing applies it.
  TEST_ASSERT_TRUE(back.calib.ph.slope_mph_per_ua == 0.75f);
  TEST_ASSERT_EQUAL_UINT8(kXcvrManualDeRe, back.sensor.transceiver);
  TEST_ASSERT_EQUAL_UINT8(21, back.sensor.de_pin);
  TEST_ASSERT_EQUAL_UINT8(0, back.sensor.de_active_high);
  TEST_ASSERT_EQUAL_UINT8(23, back.sensor.tx_pin);
  TEST_ASSERT_EQUAL_UINT8(kElectrodeK10, back.sensor.electrode);
  TEST_ASSERT_EQUAL_UINT16(5, back.sensor.revision);
  TEST_ASSERT_EQUAL_STRING("PHEC bac 1", back.sensor.instrument_label);
  TEST_ASSERT_EQUAL_STRING("hydro-node1", back.network.ap_ssid);
  // Truncated input is rejected rather than half-applied.
  TEST_ASSERT_FALSE(decodeBundle(buf, n - 1, &back));
}

// Format 6 = format 5 + the sensor object and the retained references, and
// format 7 appends the access point's name (format 8 keeps that layout), so a
// genuine format-5 bundle is today's encoding without those last sections and
// with the old version number. It must decode with the installed converter's
// wiring and an UNCONFIRMED electrode, and say it predates the PHEC source, so
// the controller can end a session interpreted the old way.
static void test_format5_configuration_migrates_to_the_phec_source(void) {
  configDefaults(&g_cfg);
  g_cfg.config_revision = 31;
  g_cfg.control.ph_enabled = 1;
  g_cfg.control.reservoir_ml = 40000;
  controlDeriveMode(&g_cfg.control);
  g_cfg.install.pumps[2].role = kRolePhUp;
  g_cfg.install.pumps[2].cal_volume_ul = 12000;
  g_cfg.install.pumps[2].cal_duration_ms = 4000;
  computePumpRate(&g_cfg.install.pumps[2]);
  g_cfg.recipes.items[0].phases[0].target_uscm = 1500;  // 1.5 mS/cm stays 1500 uS/cm
  g_cfg.calib.ph.method = kPhCalTwoPointCurrent;
  copyString(g_cfg.calib.ph.cal_id, sizeof(g_cfg.calib.ph.cal_id), "ph-analog");
  g_cfg.calib.ph.p1_ua = 8000;
  g_cfg.calib.ph.p1_mph = 4000;
  g_cfg.calib.ph.p2_ua = 12000;
  g_cfg.calib.ph.p2_mph = 7000;
  ValidationError e;
  TEST_ASSERT_TRUE(computePhCalibration(&g_cfg.calib.ph, &e));
  static uint8_t buf[kBundleEncodedMax];
  const size_t n6 = encodeBundle(g_cfg, buf, sizeof(buf));
  TEST_ASSERT_TRUE(n6 > 0);
  // Measure the sensor section by encoding a bundle with an empty label.
  size_t sensor_bytes = 2 + 8 + 1 + strlen(g_cfg.sensor.instrument_label) + 4 + 4 + 1 + 4 + 1 + 1 + 4 + 1 +
                        4 + 4 + 4 + 2 + 4 + 4 + 4 + 4 + 4;
  // ...the retained older-firmware references that follow it in format 6...
  sensor_bytes += 4 + 4 + 1 + 2 + 2;
  // ...and format 7's access-point name, then format 9's trailer.
  sensor_bytes += 1 + strlen(g_cfg.network.ap_ssid);
  sensor_bytes += format9TrailerBytes(g_cfg);
  const size_t n5 = n6 - sensor_bytes;
  buf[0] = 5;
  buf[1] = 0;
  static ConfigBundle back;
  LegacyBundleExtras extras;
  TEST_ASSERT_TRUE_MESSAGE(decodeBundle(buf, n5, &back, &extras), "format 5 no longer decodes");
  TEST_ASSERT_TRUE(extras.before_phec);
  TEST_ASSERT_EQUAL_UINT32(31, back.config_revision);
  TEST_ASSERT_TRUE(sensorWiringIsInstalled(back.sensor));
  TEST_ASSERT_EQUAL_UINT8(kElectrodeUnconfirmed, back.sensor.electrode);
  // Pump-flow calibration, recipes, loops and the reservoir are preserved;
  // EC targets keep their unit (no 1000x error).
  TEST_ASSERT_EQUAL_UINT32(3000, back.install.pumps[2].rate_ul_per_s);
  TEST_ASSERT_EQUAL_INT32(1500, back.recipes.items[0].phases[0].target_uscm);
  TEST_ASSERT_EQUAL_UINT8(1, back.control.ph_enabled);
  TEST_ASSERT_EQUAL_UINT32(40000, back.control.reservoir_ml);
  // The analog calibration is archived, never a commissioning requirement.
  TEST_ASSERT_EQUAL_STRING("ph-analog", back.calib.ph.cal_id);
  TEST_ASSERT_TRUE(validateBundle(back, &e));
  // A current bundle is not "before PHEC".
  const size_t again = encodeBundle(back, buf, sizeof(buf));
  TEST_ASSERT_TRUE(decodeBundle(buf, again, &back, &extras));
  TEST_ASSERT_FALSE(extras.before_phec);
}

// The local sensor object: wiring, profile and processing, edited in human
// units and validated as a whole. The archived analog calibration refuses
// every edit.
static void test_sensor_json_and_the_archived_calibration(void) {
  configDefaults(&g_cfg);
  JsonDocument doc;
  ValidationError e;
  deserializeJson(doc, "{\"transceiver\":\"auto_direction\",\"electrode\":\"k1\",\"poll_period_ms\":1000,"
                       "\"cal_ph_p2p\":0.03,\"instrument_label\":\"Bac 1\",\"de_pin\":null}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjSensor, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT8(kXcvrAutoDirection, g_cfg.sensor.transceiver);
  TEST_ASSERT_EQUAL_UINT8(kElectrodeK1, g_cfg.sensor.electrode);
  TEST_ASSERT_EQUAL_INT32(30, g_cfg.sensor.cal_ph_p2p_mph);
  // Manual DE/RE without a verified direction output is refused.
  deserializeJson(doc, "{\"transceiver\":\"manual_de_re\"}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjSensor, doc.as<JsonObjectConst>(), &g_cfg, &e));
  deserializeJson(doc, "{\"transceiver\":\"manual_de_re\",\"de_pin\":22,\"de_active_high\":true}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjSensor, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  // An incoherent timing set is refused as a whole.
  deserializeJson(doc, "{\"poll_period_ms\":500,\"freshness_ms\":800}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjSensor, doc.as<JsonObjectConst>(), &g_cfg, &e));
  // No invented controls: compensation or TDS factors do not exist.
  deserializeJson(doc, "{\"tds_factor\":0.5}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjSensor, doc.as<JsonObjectConst>(), &g_cfg, &e));
  deserializeJson(doc, "{\"ph\":{\"method\":\"two_point_current\"}}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjCalibration, doc.as<JsonObjectConst>(), &g_cfg, &e));
  uint8_t o = 0;
  TEST_ASSERT_TRUE(configObjectFromName("sensor", &o));
  TEST_ASSERT_EQUAL_UINT8(kObjSensor, o);
  // EC commissioning follows the confirmed profile and the recipe's targets.
  g_cfg.recipes.items[0].phases[0].target_uscm = 2500;  // above a K = 1.0 cell's 2000 uS/cm
  TEST_ASSERT_TRUE((commissioningMissingEc(g_cfg) & kMissEcRange) != 0);
  g_cfg.recipes.items[0].phases[0].target_uscm = 1500;
  TEST_ASSERT_FALSE((commissioningMissingEc(g_cfg) & kMissEcRange) != 0);
  TEST_ASSERT_FALSE((commissioningMissingEc(g_cfg) & kMissSensorWiring) != 0);
}

static void test_secrets_roundtrip_and_never_in_json(void) {
  SecretConfig s;
  secretDefaults(&s);
  copyString(s.wifi_password, sizeof(s.wifi_password), "not-a-real-psk-123");
  copyString(s.ota_password, sizeof(s.ota_password), "ota-credential-xyz");
  uint8_t buf[kSecretsEncodedMax];
  const size_t n = encodeSecrets(s, buf, sizeof(buf));
  SecretConfig back;
  TEST_ASSERT_TRUE(decodeSecrets(buf, n, &back));
  TEST_ASSERT_EQUAL_STRING("not-a-real-psk-123", back.wifi_password);

  configDefaults(&g_cfg);
  char json[1024];
  JsonWriter w(json, sizeof(json));
  writeNetworkJson(w, g_cfg.network, secretPresence(s));
  TEST_ASSERT_TRUE(w.ok());
  TEST_ASSERT_NULL(strstr(json, "not-a-real-psk-123"));
  TEST_ASSERT_NULL(strstr(json, "ota-credential-xyz"));
  TEST_ASSERT_NOT_NULL(strstr(json, "\"wifi_password_set\":true"));
}

static void test_config_json_apply(void) {
  configDefaults(&g_cfg);
  JsonDocument doc;
  ValidationError e;
  // The pH band is what the operator edits; the ordering anchor follows it.
  deserializeJson(doc, "{\"revision\":1,\"name\":\"Laitue\",\"ph_min\":5.7,\"ph_max\":6.1}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjProfile, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_INT32(5700, g_cfg.profile.ph.band_low);
  TEST_ASSERT_EQUAL_INT32(6100, g_cfg.profile.ph.band_high);
  TEST_ASSERT_EQUAL_INT32(5900, g_cfg.profile.ph.target);  // recentred, never chased
  TEST_ASSERT_TRUE(g_cfg.profile.ph.warn_low < g_cfg.profile.ph.band_low);
  TEST_ASSERT_TRUE(g_cfg.profile.ph.warn_high > g_cfg.profile.ph.band_high);

  // A lower boundary above the upper one is refused.
  deserializeJson(doc, "{\"ph_min\":6.5,\"ph_max\":6.1}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjProfile, doc.as<JsonObjectConst>(), &g_cfg, &e));

  // Unknown field -> rejected.
  deserializeJson(doc, "{\"nmae\":\"typo\"}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjProfile, doc.as<JsonObjectConst>(), &g_cfg, &e));

  // Null returns a nullable field to unset. A pH correction is a volume PER
  // LITRE now, so the reservoir is what turns it into millilitres.
  deserializeJson(doc, "{\"ph_up_ml_per_l\":0.5}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT32(500, g_cfg.install.ph_up_ul_per_l);
  deserializeJson(doc, "{\"ph_up_ml_per_l\":null}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_cfg.install.ph_up_ul_per_l);
  // The retired absolute pulse is not silently accepted under its old name.
  deserializeJson(doc, "{\"ph_up_pulse_ml\":0.5}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &g_cfg, &e));

  // Writing the calibration pair derives the rate.
  deserializeJson(doc, "{\"pumps\":[{\"instance\":\"pump-1\",\"cal_volume_ml\":33,\"cal_duration_s\":2},"
                       "{\"instance\":\"pump-2\"},{\"instance\":\"pump-3\"},{\"instance\":\"pump-4\"}]}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT32(16500, g_cfg.install.pumps[0].rate_ul_per_s);

  uint16_t minutes = 0;
  TEST_ASSERT_TRUE(parseTimeOfDay("22:30", &minutes));
  TEST_ASSERT_EQUAL_UINT16(1350, minutes);
  TEST_ASSERT_FALSE(parseTimeOfDay("24:00", &minutes));
}

// The bottle overlay writes a pump's timing and budgets as one installation
// object, with the three pumps it did not touch reduced to their instance and
// an emptied field sent as null. The payload below is the shape that overlay
// produces; it must be accepted, and each rule it mirrors must still be the
// controller's own.
static void test_installation_json_pump_timing_from_the_overlay(void) {
  configDefaults(&g_cfg);
  // The roles come from commissioning, not from the overlay: pump-4 is pH down,
  // which is what makes its correction volume answerable to its own limit.
  g_cfg.install.pumps[3].role = kRolePhDown;
  JsonDocument doc;
  ValidationError e;
  const char *overlay =
      "{\"pumps\":[{\"instance\":\"pump-1\"},{\"instance\":\"pump-2\"},{\"instance\":\"pump-3\"},"
      "{\"instance\":\"pump-4\",\"min_pulse_ms\":200,\"max_pulse_ms\":25000,"
      "\"max_action_ml\":60,\"max_hour_ml\":200,\"max_24h_ml\":800,\"max_batch_ml\":2000,"
      "\"cal_volume_ml\":33,\"cal_duration_s\":2}],\"ph_down_ml_per_l\":4}";
  deserializeJson(doc, overlay);
  if (!applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &g_cfg, &e)) { char m[200]; snprintf(m, sizeof(m), "%s: %s", e.field, e.message); TEST_FAIL_MESSAGE(m); }
  const PumpConfig &p = g_cfg.install.pumps[3];
  TEST_ASSERT_EQUAL_UINT32(200, p.min_pulse_ms);
  TEST_ASSERT_EQUAL_UINT32(25000, p.max_pulse_ms);
  TEST_ASSERT_EQUAL_UINT32(60000, p.max_action_ul);
  TEST_ASSERT_EQUAL_UINT32(2000000, p.max_batch_ul);
  TEST_ASSERT_EQUAL_UINT32(16500, p.rate_ul_per_s);
  TEST_ASSERT_EQUAL_UINT32(4000, g_cfg.install.ph_down_ul_per_l);
  TEST_ASSERT_TRUE(pumpLimitsConfigured(p));

  // A dose of this pump is now plannable; it was not before the pulse range.
  uint32_t ms = 0;
  TEST_ASSERT_EQUAL_UINT8(kDoseOk, planVolumePulse(p, 33000, &ms));
  TEST_ASSERT_EQUAL_UINT32(2000, ms);

  // An emptied field is a null, and it really unsets the value: the same pump
  // then refuses every dose instead of falling back to a default.
  deserializeJson(doc, "{\"pumps\":[{\"instance\":\"pump-1\"},{\"instance\":\"pump-2\"},"
                       "{\"instance\":\"pump-3\"},{\"instance\":\"pump-4\",\"min_pulse_ms\":null,"
                       "\"max_pulse_ms\":null}]}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_cfg.install.pumps[3].min_pulse_ms);
  TEST_ASSERT_EQUAL_UINT8(kDosePulseRangeUnset, planVolumePulse(g_cfg.install.pumps[3], 33000, &ms));

  // The rules the overlay checks before writing are the controller's own. Each
  // one is tried the way the service does it: on a copy that is thrown away
  // unless it validates, so a refusal can never leave the live bundle half
  // written.
  static ConfigBundle scratch;
  const char *refused[] = {
      // a single pulse bound
      "{\"pumps\":[{\"instance\":\"pump-1\"},{\"instance\":\"pump-2\"},{\"instance\":\"pump-3\"},"
      "{\"instance\":\"pump-4\",\"min_pulse_ms\":200}]}",
      // a minimum above the maximum
      "{\"pumps\":[{\"instance\":\"pump-1\"},{\"instance\":\"pump-2\"},{\"instance\":\"pump-3\"},"
      "{\"instance\":\"pump-4\",\"min_pulse_ms\":40000,\"max_pulse_ms\":25000}]}",
      // a per-dose limit above the hourly one
      "{\"pumps\":[{\"instance\":\"pump-1\"},{\"instance\":\"pump-2\"},{\"instance\":\"pump-3\"},"
      "{\"instance\":\"pump-4\",\"max_action_ml\":60,\"max_hour_ml\":10}]}",
      // a pH correction larger than that pump's per-action limit
      "{\"ph_down_ml_per_l\":99}",
      // zero daily corrections: unset or 1-96, never 0
      "{\"ph_max_pulses_24h\":0}",
  };
  for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
    scratch = g_cfg;
    deserializeJson(doc, refused[i]);
    TEST_ASSERT_FALSE_MESSAGE(applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &scratch, &e),
                              refused[i]);
  }
  // Nothing above reached the live bundle.
  TEST_ASSERT_EQUAL_UINT32(60000, g_cfg.install.pumps[3].max_action_ul);
  TEST_ASSERT_EQUAL_UINT32(4000, g_cfg.install.ph_down_ul_per_l);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_cfg.install.pumps[3].min_pulse_ms);

  deserializeJson(doc, "{\"ph_max_pulses_24h\":8}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT32(8, g_cfg.install.ph_max_pulses_24h);
}

// The two loop switches are independent, and the reservoir is one absolute
// value where zero and unknown stay distinct.
static void test_control_json_loops_and_reservoir(void) {
  configDefaults(&g_cfg);
  JsonDocument doc;
  ValidationError e;
  deserializeJson(doc, "{\"ph_enabled\":true}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjControl, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT8(1, g_cfg.control.ph_enabled);
  TEST_ASSERT_EQUAL_UINT8(0, g_cfg.control.ec_enabled);
  TEST_ASSERT_EQUAL_UINT8(kModeLoops, g_cfg.control.mode);

  deserializeJson(doc, "{\"ec_enabled\":true}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjControl, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT8(1, g_cfg.control.ph_enabled);  // untouched
  TEST_ASSERT_EQUAL_UINT8(1, g_cfg.control.ec_enabled);

  deserializeJson(doc, "{\"ph_enabled\":false,\"ec_enabled\":false}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjControl, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT8(kModeMonitor, g_cfg.control.mode);

  // Zero is an empty reservoir; null is unknown. They are not the same.
  deserializeJson(doc, "{\"reservoir_l\":0}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjControl, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT32(0, g_cfg.control.reservoir_ml);
  deserializeJson(doc, "{\"reservoir_l\":null}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjControl, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_cfg.control.reservoir_ml);
  // Saving replaces the recorded volume; it never adds to it.
  deserializeJson(doc, "{\"reservoir_l\":60}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjControl, doc.as<JsonObjectConst>(), &g_cfg, &e));
  deserializeJson(doc, "{\"reservoir_l\":40}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjControl, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT32(40000, g_cfg.control.reservoir_ml);

  // The retired mode selector is echoed back by the page and ignored: the
  // derived mode keeps following the two switches, which are both off here.
  deserializeJson(doc, "{\"mode\":\"ph_ec_auto\"}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjControl, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT8(kModeMonitor, g_cfg.control.mode);
  deserializeJson(doc, "{\"ack_retry_s\":10}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjNetwork, doc.as<JsonObjectConst>(), &g_cfg, &e));
}

// A recipe keeps at least one phase, and a phase needs a usable EC target.
static void test_recipe_json_phases(void) {
  configDefaults(&g_cfg);
  JsonDocument doc;
  ValidationError e;
  // An edit names the recipe it acts on: the selected one. The dose strength
  // is no longer part of a recipe, so it is not accepted here.
  deserializeJson(doc, "{\"edit\":{\"name\":\"Laitue\",\"ratio_a\":1,\"ratio_b\":1,"
                       "\"phases\":[{\"days\":7,\"target_ms_cm\":0.6},"
                       "{\"days\":7,\"target_ms_cm\":1.4,\"ratio_a\":150,\"ratio_b\":100},"
                       "{\"days\":7,\"target_ms_cm\":1.5}]}}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjRecipe, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT8(3, g_cfg.recipes.items[0].phase_count);
  TEST_ASSERT_EQUAL_INT32(600, g_cfg.recipes.items[0].phases[0].target_uscm);
  TEST_ASSERT_EQUAL_INT32(1400, g_cfg.recipes.items[0].phases[1].target_uscm);
  TEST_ASSERT_EQUAL_UINT16(150, g_cfg.recipes.items[0].phases[1].ratio_a);
  TEST_ASSERT_EQUAL_UINT16(0, g_cfg.recipes.items[0].phases[2].ratio_a);  // inherits
  // Editing never creates a duplicate: the collection still holds one recipe.
  TEST_ASSERT_EQUAL_UINT8(1, g_cfg.recipes.count);
  deserializeJson(doc, "{\"edit\":{\"dose_ml_per_l\":0.5}}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjRecipe, doc.as<JsonObjectConst>(), &g_cfg, &e));

  deserializeJson(doc, "{\"edit\":{\"phases\":[]}}");
  TEST_ASSERT_FALSE_MESSAGE(applyObjectJson(kObjRecipe, doc.as<JsonObjectConst>(), &g_cfg, &e),
                            "a recipe with no phase was accepted");
  deserializeJson(doc, "{\"edit\":{\"phases\":[{\"days\":7}]}}");
  TEST_ASSERT_FALSE_MESSAGE(applyObjectJson(kObjRecipe, doc.as<JsonObjectConst>(), &g_cfg, &e),
                            "a phase without an EC target was accepted");
  deserializeJson(doc, "{\"edit\":{\"phases\":[{\"days\":0,\"target_ms_cm\":1.0}]}}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjRecipe, doc.as<JsonObjectConst>(), &g_cfg, &e));
}

// The light schedule and its override go through the ordinary configuration
// path. An override holds until the schedule is applied again.
static void test_schedule_json_lights_and_circulation(void) {
  configDefaults(&g_cfg);
  JsonDocument doc;
  ValidationError e;
  deserializeJson(doc, "{\"light1\":{\"on\":\"20:00\",\"off\":\"06:00\"},\"circulation_on\":true}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT16(1200, g_cfg.schedule.light1.on_min);
  TEST_ASSERT_EQUAL_UINT16(360, g_cfg.schedule.light1.off_min);
  TEST_ASSERT_EQUAL_UINT8(1, g_cfg.schedule.circulation_on);
  deserializeJson(doc, "{\"light1\":{\"override\":\"force_on\"}}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT8(kLightOverrideOn, g_cfg.schedule.light1.override_mode);
  // Setting the override already in force is idempotent, not a hidden release.
  TEST_ASSERT_TRUE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT8(kLightOverrideOn, g_cfg.schedule.light1.override_mode);
  // Editing the times alone leaves the override in force.
  deserializeJson(doc, "{\"light1\":{\"on\":\"06:30\",\"off\":\"21:30\"}}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kLightOverrideOn, g_cfg.schedule.light1.override_mode,
                                  "editing the times released the override");
  // Applying the schedule saves the times AND releases it -- and it must work
  // when the times did not change, because that is how one returns to it.
  deserializeJson(doc, "{\"light1\":{\"on\":\"06:30\",\"off\":\"21:30\",\"apply\":true}}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_UINT8(kLightOverrideNone, g_cfg.schedule.light1.override_mode);
  TEST_ASSERT_EQUAL_UINT16(390, g_cfg.schedule.light1.on_min);
  // Identical ON/OFF times are refused rather than read as 24 h either way.
  deserializeJson(doc, "{\"light2\":{\"on\":\"08:00\",\"off\":\"08:00\"}}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_cfg, &e));
  // Changing one light never touches the other.
  TEST_ASSERT_EQUAL_UINT8(kLightOverrideNone, g_cfg.schedule.light2.override_mode);
}

// Configuration format 2, as firmware 0.2.0 stored it: absolute EC band,
// startup/feeding recipe, per-pump rate and calibration id, output schedules
// with modes, and a mutually exclusive control mode. Written literally here so
// the test stays a fixture of the OLD layout, independent of today's structs.
static size_t encodeBundleFormat2(uint8_t *out, size_t cap) {
  ByteWriter w(out, cap);
  w.u16(2);
  w.u32(9);            // config_revision
  // profile
  w.u16(2);
  w.str("Lettuce", 48);
  w.str("established", 24);
  const int32_t ph[7] = {4800, 5300, 5600, 5800, 6000, 6300, 6800};
  for (int i = 0; i < 7; ++i) w.i32(ph[i]);
  const int32_t ec[7] = {500, 1200, 1400, 1500, 1600, 1800, 2500};
  for (int i = 0; i < 7; ++i) w.i32(ec[i]);
  w.i32(5000);         // baseline_ph_min
  w.i32(8500);         // baseline_ph_max
  w.i32(1000);         // baseline_ec_max
  // recipe
  w.u16(2);
  w.str("A", 24);
  w.str("B", 24);
  w.u32(1000);         // startup_a_ul_per_l
  w.u32(1000);         // startup_b_ul_per_l
  w.u32(150);          // increment_a_ul_per_l
  w.u32(100);          // increment_b_ul_per_l
  w.u8(0);             // b_first
  w.u32(20000);        // max_stage_ul
  w.u32(300);          // inter_stage_mix_s
  w.i32(kUnsetI32);
  w.i32(kUnsetI32);
  w.u8(0);             // feed_enabled
  w.u8(0);             // feed_calendar
  w.u32(kUnsetU32);
  for (int i = 0; i < kFeedTimesMax; ++i) w.u16(kUnsetU16);
  w.u32(kUnsetU32);
  w.u32(kUnsetU32);
  w.u8(0);
  w.u32(10);
  // installation
  w.u16(3);
  const uint8_t roles[4] = {kRoleNutrientA, kRoleNutrientB, kRolePhUp, kRolePhDown};
  for (int i = 0; i < 4; ++i) {
    w.u8(roles[i]);
    w.u32(2000);       // rate_ul_per_s
    w.u32(500);        // min_pulse_ms
    w.u32(60000);      // max_pulse_ms
    w.u32(60000);      // max_action_ul
    w.u32(120000);
    w.u32(400000);
    w.u32(2000000);
    w.str("flow-2026-09", 24);  // rate_cal_id
  }
  w.u32(2000);         // ph_up_pulse_ul
  w.u32(2000);         // ph_down_pulse_ul
  w.u32(24);           // ph_max_pulses_24h
  w.u32(86400);        // volume_confirm_max_age_s
  w.u32(30000);        // manual_max_run_ms
  w.i32(kUnsetI32);
  w.i32(kUnsetI32);
  w.u8(3);             // max_ineffective
  w.u8(0);             // allow_reversal
  w.u8(1);             // circulation_required
  w.u8(kGateBlockWhenEmpty);
  w.u32(60);           // inventory_checkpoint_s
  // calibration
  w.u16(4);
  w.u8(kPhCalTwoPointCurrent);
  w.str("ph-cal", 24);
  w.f32(0.75f);
  w.f32(-2.0f);
  w.i32(8000);
  w.i32(4000);
  w.i32(12000);
  w.i32(7000);
  w.u32(15000);
  w.i32(3600);
  w.i32(20500);
  w.i32(0);
  w.i32(14000);
  w.i64(kNullI64);
  w.u8(1);             // ec enabled
  w.u8(kEcCalTwoPointMv);
  w.str("ec-cal", 24);
  w.f32(5.0f);
  w.f32(-500.0f);
  w.i32(200);
  w.i32(500);
  w.i32(600);
  w.i32(2500);
  w.u8(kEcBasisUncompensated);
  w.i32(kUnsetI32);
  w.u32(20000);
  w.i32(100);
  w.i32(950);
  w.i32(10000);
  w.i64(kNullI64);
  // timing
  w.u16(1);
  const uint32_t t[12] = {1000, 2000, 5000, 30, 120, 120, 300, 120, 600, 1200, 10000, 300};
  for (int i = 0; i < 12; ++i) w.u32(t[i]);
  w.i32(50);
  w.i32(20);
  w.i32(30);
  w.i32(20);
  // schedule: circulation scheduled, light1 always ON, light2 scheduled
  w.u16(1);
  w.u8(kOutModeScheduled); w.u16(6 * 60); w.u16(22 * 60);
  w.u8(kOutModeAlwaysOn);  w.u16(7 * 60); w.u16(21 * 60);
  w.u8(kOutModeScheduled); w.u16(8 * 60); w.u16(20 * 60);
  w.u8(1);             // circulation_lease
  // control: the retired pH+EC selector
  w.u16(1);
  w.u8(kModePhEcAuto);
  w.u8(0);             // schedules_suspended
  w.u8(kModePhEcAuto); // previous_mode
  // network
  w.u16(1);
  w.str("LocalT", 33);
  w.str("hydro-node", 32);
  w.u8(1);
  w.str("192.168.1.50", 64);
  w.u16(1883);
  w.u16(30);
  w.u32(30000);
  w.str("192.168.1.50", 64);
  w.str("EST5EDT,M3.2.0/2,M11.1.0/2", 48);
  w.u32(900000);
  w.u8(1);
  w.u32(30);
  return w.ok ? w.at : 0;
}

// A stored format-2 configuration keeps the boundaries it was configured with:
// the EC band becomes margins around the phase target, the A:B increments
// become a ratio plus one volume per correction, and the retired mode selector
// becomes the two independent loop flags.
static void test_format2_configuration_migrates(void) {
  static uint8_t buf[kBundleEncodedMax];
  const size_t n = encodeBundleFormat2(buf, sizeof(buf));
  TEST_ASSERT_TRUE(n > 0);
  static ConfigBundle back;
  LegacyBundleExtras extras;
  TEST_ASSERT_TRUE_MESSAGE(decodeBundle(buf, n, &back, &extras), "format 2 no longer decodes");
  TEST_ASSERT_FALSE(extras.from_format1);
  TEST_ASSERT_EQUAL_UINT32(9, back.config_revision);

  // The retired pH+EC selector becomes both loops enabled.
  TEST_ASSERT_EQUAL_UINT8(1, back.control.ec_enabled);
  TEST_ASSERT_EQUAL_UINT8(1, back.control.ph_enabled);
  TEST_ASSERT_EQUAL_UINT8(kModeLoops, back.control.mode);

  // The absolute EC band (1.40-1.60 around 1.50, warn 1.20/1.80, hard
  // 0.50/2.50) becomes exactly those margins.
  TEST_ASSERT_EQUAL_INT32(100, back.profile.ec_tol.band_low);
  TEST_ASSERT_EQUAL_INT32(100, back.profile.ec_tol.band_high);
  TEST_ASSERT_EQUAL_INT32(300, back.profile.ec_tol.warn_low);
  TEST_ASSERT_EQUAL_INT32(1000, back.profile.ec_tol.hard_low);
  // The old EC target becomes the first phase's target, in a collection that
  // starts with exactly one recipe, selected.
  TEST_ASSERT_EQUAL_UINT8(1, back.recipes.count);
  TEST_ASSERT_EQUAL_UINT8(0, back.recipes.selected);
  TEST_ASSERT_TRUE(back.recipes.items[0].id != 0);
  TEST_ASSERT_EQUAL_UINT8(1, back.recipes.items[0].phase_count);
  TEST_ASSERT_EQUAL_INT32(1500, back.recipes.items[0].phases[0].target_uscm);

  // 150 + 100 uL/L really were two separate component contributions, so they
  // combine into a 3:2 ratio and ONE shared amount of 250 uL/L -- which now
  // lives on the installation, not inside the recipe.
  TEST_ASSERT_EQUAL_UINT16(3, back.recipes.items[0].ratio_a);
  TEST_ASSERT_EQUAL_UINT16(2, back.recipes.items[0].ratio_b);
  TEST_ASSERT_EQUAL_UINT32(250, back.install.ec_dose_ul_per_l);

  // The stored rate is kept, expressed as an equivalent pair and flagged as
  // reconstructed rather than measured.
  TEST_ASSERT_EQUAL_UINT32(2000, back.install.pumps[0].rate_ul_per_s);
  TEST_ASSERT_EQUAL_UINT8(1, back.install.pumps[0].cal_legacy);

  // ---- what revision 4 moves, and what it refuses to invent ---------------
  // Two retired timers (600 s between corrections, 300 s between the halves of
  // a pair) become ONE wait per bottle, and it takes the LONGER of the two so
  // nothing is spaced more tightly than before.
  for (int i = 0; i < kPumpCount; ++i) {
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(600000u, back.install.pumps[i].post_dose_wait_ms,
                                     "the post-dose wait did not carry the longer retired delay");
  }
  // The retired global ceiling on one operator dose (30 s) was TIGHTER than
  // this pump's own maximum pulse (60 s): the protection is folded in, not
  // dropped.
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(30000u, back.install.pumps[0].max_pulse_ms,
                                   "a tighter operator-dose ceiling was discarded");
  // The stored pH corrections were absolute millilitres. Expressing them per
  // litre needs a reservoir volume, and a format-2 configuration has none, so
  // they stay UNSET and the loop reports the gap instead of dosing an invented
  // amount. This is the migration the installed node will actually perform.
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(kUnsetU32, back.install.ph_up_ul_per_l,
                                   "a pH amount per litre was invented without a reservoir volume");
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, back.install.ph_down_ul_per_l);
  TEST_ASSERT_TRUE((commissioningMissingPh(back) & kMissPhPulse) != 0);
  // ...but the old figures are KEPT, for reference only, so the operator
  // re-enters the amount knowing what the installation used to dose.
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(2000u, back.install.legacy_ph_up_pulse_ul, "the old pH+ volume was discarded");
  TEST_ASSERT_EQUAL_UINT32(2000u, back.install.legacy_ph_down_pulse_ul);
  // One persistence duration becomes two with the same value: trigger
  // behaviour is unchanged until the operator separates them.
  TEST_ASSERT_EQUAL_UINT32(120u, back.install.ec_persistence_s);
  TEST_ASSERT_EQUAL_UINT32(120u, back.install.ph_persistence_s);

  // An always-ON light has no schedule equivalent: it becomes no schedule plus
  // a standing override, which is what it was doing.
  TEST_ASSERT_EQUAL_UINT16(kUnsetU16, back.schedule.light1.on_min);
  TEST_ASSERT_EQUAL_UINT8(kLightOverrideOn, back.schedule.light1.override_mode);
  TEST_ASSERT_EQUAL_UINT16(8 * 60, back.schedule.light2.on_min);
  TEST_ASSERT_EQUAL_UINT8(kLightOverrideNone, back.schedule.light2.override_mode);
  // The retired circulation scheduler is not carried over: the output starts
  // OFF, and the 06:00-22:00 schedule is kept until the operator chooses.
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, back.schedule.circulation_on,
                                  "a scheduled circulation was turned into a standing selection");
  TEST_ASSERT_EQUAL_UINT8(1, back.schedule.legacy_circ_scheduled);
  TEST_ASSERT_EQUAL_UINT16(6 * 60, back.schedule.legacy_circ_on_min);
  TEST_ASSERT_EQUAL_UINT16(22 * 60, back.schedule.legacy_circ_off_min);

  // Revision 7: a stored format-2 configuration predates the PHEC source. The
  // sensor takes the installed converter's wiring, the electrode stays
  // unconfirmed, and the old analog calibration is only archived.
  TEST_ASSERT_TRUE(extras.before_phec);
  TEST_ASSERT_TRUE(sensorWiringIsInstalled(back.sensor));
  TEST_ASSERT_EQUAL_UINT8(kElectrodeUnconfirmed, back.sensor.electrode);
  TEST_ASSERT_EQUAL_STRING("ph-cal", back.calib.ph.cal_id);
  TEST_ASSERT_FALSE((commissioningMissingPh(back) & kMissSensorWiring) != 0);
  TEST_ASSERT_TRUE((commissioningMissingEc(back) & kMissElectrodeProfile) != 0);

  ValidationError e;
  TEST_ASSERT_TRUE_MESSAGE(validateBundle(back, &e), e.message);
  // Re-encoding stores the current format and round-trips.
  const size_t m = encodeBundle(back, buf, sizeof(buf));
  TEST_ASSERT_TRUE(m > 0);
  TEST_ASSERT_EQUAL_UINT16(kConfigFormatVersion, (uint16_t)(buf[0] | (buf[1] << 8)));
  TEST_ASSERT_TRUE(decodeBundle(buf, m, &back, &extras));
  TEST_ASSERT_FALSE(extras.from_format1);
  // The retained references survive the current format.
  TEST_ASSERT_EQUAL_UINT32(2000u, back.install.legacy_ph_up_pulse_ul);
  TEST_ASSERT_EQUAL_UINT8(1, back.schedule.legacy_circ_scheduled);
  TEST_ASSERT_FALSE(decodeBundle(buf, m - 1, &back, &extras));
}

// ---------------------------------------------------------------------------
//  The first boot on a format-2 configuration and its format-2 ledger
// ---------------------------------------------------------------------------
static ConfigBundle g_mig_cfg;
static LedgerState g_mig_ledger;

static void loadFormat2(void) {
  static uint8_t buf[kBundleEncodedMax];
  const size_t n = encodeBundleFormat2(buf, sizeof(buf));
  TEST_ASSERT_TRUE(decodeBundle(buf, n, &g_mig_cfg, NULL));
  ledgerInit(&g_mig_ledger);
}

// The session that was active when the firmware changed recorded the volume
// its operator entered: it becomes the reservoir volume, and the absolute pH
// volumes convert exactly -- the next correction doses what the old one did.
static void test_migration_adopts_the_session_volume_and_converts_ph(void) {
  loadFormat2();
  g_mig_ledger.batch.active = 1;
  g_mig_ledger.batch.volume_ml = 40000;            // 40 L, entered by the operator
  g_mig_ledger.batch.volume_basis = kVolOperatorEntered;
  const uint32_t rev = g_mig_cfg.config_revision;
  MigrationReport r;
  completeMigration(&g_mig_cfg, &g_mig_ledger, 2, 2, &r);
  TEST_ASSERT_EQUAL_UINT8(kMigResFromSession, r.reservoir);
  TEST_ASSERT_EQUAL_UINT32(40000u, g_mig_cfg.control.reservoir_ml);
  // 2.000 mL per correction at 40 L = 0.050 mL/L, and back: 0.050 x 40 = 2.000.
  TEST_ASSERT_EQUAL_UINT8(kMigPhConverted, r.ph_up);
  TEST_ASSERT_EQUAL_UINT32(50u, g_mig_cfg.install.ph_up_ul_per_l);
  TEST_ASSERT_EQUAL_UINT32(50u, g_mig_cfg.install.ph_down_ul_per_l);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_mig_cfg.install.legacy_ph_up_pulse_ul);
  TEST_ASSERT_EQUAL_UINT32(2000u, r.legacy_ph_up_ul);       // the report keeps what it converted
  TEST_ASSERT_FALSE((commissioningMissingPh(g_mig_cfg) & kMissPhPulse) != 0);
  TEST_ASSERT_FALSE((commissioningMissingPh(g_mig_cfg) & kMissReservoir) != 0);
  // Two objects changed, each with its revision, and the bundle must be saved.
  TEST_ASSERT_TRUE(r.config_changed);
  TEST_ASSERT_EQUAL_UINT32(rev + 2, g_mig_cfg.config_revision);
  TEST_ASSERT_TRUE(r.circulation_choice);
  TEST_ASSERT_TRUE(r.pump_rates_legacy);
  ValidationError e;
  TEST_ASSERT_TRUE_MESSAGE(validateBundle(g_mig_cfg, &e), e.message);

  char json[1024];
  JsonWriter w(json, sizeof(json));
  writeMigrationJson(w, r);
  TEST_ASSERT_TRUE(w.ok());
  TEST_ASSERT_NOT_NULL(strstr(json, "\"reservoir\":\"from_active_session\""));
  TEST_ASSERT_NOT_NULL(strstr(json, "\"ml_per_l\":0.050"));
  TEST_ASSERT_NOT_NULL(strstr(json, "\"legacy_on\":\"06:00\""));
}

// No active session, so no volume anywhere: nothing is converted, nothing is
// invented, and the old figures stay for the operator.
static void test_migration_without_a_volume_retains_ph_and_requires_entry(void) {
  loadFormat2();
  g_mig_ledger.batch.active = 0;
  g_mig_ledger.batch.volume_ml = 40000;            // an ENDED session's figure is not adopted
  g_mig_ledger.batch.volume_basis = kVolOperatorEntered;
  MigrationReport r;
  completeMigration(&g_mig_cfg, &g_mig_ledger, 2, 2, &r);
  TEST_ASSERT_EQUAL_UINT8(kMigResUnknown, r.reservoir);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_mig_cfg.control.reservoir_ml);
  TEST_ASSERT_EQUAL_UINT8(kMigPhRetained, r.ph_up);
  TEST_ASSERT_EQUAL_UINT8(kMigPhRetained, r.ph_down);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_mig_cfg.install.ph_up_ul_per_l);
  TEST_ASSERT_EQUAL_UINT32(2000u, g_mig_cfg.install.legacy_ph_up_pulse_ul);
  TEST_ASSERT_TRUE((commissioningMissingPh(g_mig_cfg) & kMissPhPulse) != 0);
  TEST_ASSERT_FALSE(r.config_changed);

  // Entering the per-litre amount is what settles it; the other bottle's
  // reference stays until its own amount is entered.
  JsonDocument doc;
  deserializeJson(doc, "{\"ph_up_ml_per_l\":0.05}");
  ValidationError e;
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &g_mig_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT32(50u, g_mig_cfg.install.ph_up_ul_per_l);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, g_mig_cfg.install.legacy_ph_up_pulse_ul);
  TEST_ASSERT_EQUAL_UINT32(2000u, g_mig_cfg.install.legacy_ph_down_pulse_ul);
  // Echoing the read-only reference back is accepted and changes nothing.
  deserializeJson(doc, "{\"legacy_ph_down_ml_per_correction\":9.0}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjInstallation, doc.as<JsonObjectConst>(), &g_mig_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT32(2000u, g_mig_cfg.install.legacy_ph_down_pulse_ul);
  // An explicit circulation choice -- OFF is a choice too -- settles the schedule.
  TEST_ASSERT_EQUAL_UINT8(1, g_mig_cfg.schedule.legacy_circ_scheduled);
  deserializeJson(doc, "{\"circulation_on\":false}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_mig_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT8(0, g_mig_cfg.schedule.legacy_circ_scheduled);
  TEST_ASSERT_EQUAL_UINT8(0, g_mig_cfg.schedule.circulation_on);
}

static ActionEntry migDose(uint32_t id, uint16_t boot, uint8_t pump, uint8_t role, uint64_t mono, int64_t utc,
                           uint32_t elapsed) {
  ActionEntry e;
  memset(&e, 0, sizeof(e));
  e.action_id = id;
  e.op_id = id;
  e.boot_seq = boot;
  e.pump = pump;
  e.role = role;
  e.kind = kKindEcIncrementA;
  e.outcome = kOutCompleted;
  e.into_reservoir = 1;
  e.intent_mono_ms = mono;
  e.intent_utc_ms = utc;
  e.requested_ul = 1000;
  e.commanded_ms = elapsed;
  e.elapsed_ms = elapsed;
  return e;
}

// A format-2 ledger saved no post-dose waits. The newest dose of each loop in
// its action ring becomes that loop's wait, so a wait still owed when the
// firmware changed is served: by the calendar when both clocks are known,
// otherwise in full again from boot -- never shorter.
static void test_migration_rebuilds_owed_post_dose_waits(void) {
  loadFormat2();
  const int64_t t0 = 1790000000000LL;
  ledgerAppend(&g_mig_ledger, migDose(1, 7, 0, kRoleNutrientA, 50000, t0 - 3600000, 1000));  // an hour earlier
  ledgerAppend(&g_mig_ledger, migDose(2, 7, 1, kRoleNutrientB, 900000, t0, 1000));           // the newest EC dose
  ledgerAppend(&g_mig_ledger, migDose(3, 7, 2, kRolePhUp, 905000, kNullI64, 500));           // pH, no clock
  ActionEntry refused = migDose(4, 7, 3, kRolePhDown, 990000, t0 + 90000, 500);
  refused.outcome = kOutRefused;                                                              // never ran
  ledgerAppend(&g_mig_ledger, refused);
  MigrationReport r;
  completeMigration(&g_mig_cfg, &g_mig_ledger, 2, 2, &r);
  TEST_ASSERT_EQUAL_UINT8(2, r.waits_restored);
  TEST_ASSERT_TRUE(r.ledger_changed);
  const LoopWait &ec = g_mig_ledger.loop_wait[kPumpLoopEc];
  // The bottle's wait is the migrated 600 s; it runs from when B stopped.
  TEST_ASSERT_EQUAL_UINT16(7, ec.boot);
  TEST_ASSERT_EQUAL_UINT32(600000u, ec.total_ms);
  TEST_ASSERT_TRUE(ec.until_utc_ms == t0 + 1000 + 600000);
  // Boot 8, two minutes after B stopped by the calendar: 8 minutes still owed.
  TEST_ASSERT_EQUAL_UINT32(480000u, loopWaitRemainingMs(ec, 8, 5000, t0 + 1000 + 120000));
  // The refused pH- never ran, so the pH wait comes from the pH+ dose, which
  // has no calendar time: without a clock it is served in full from boot.
  const LoopWait &ph = g_mig_ledger.loop_wait[kPumpLoopPh];
  TEST_ASSERT_EQUAL_UINT16(7, ph.boot);
  TEST_ASSERT_TRUE(ph.until_utc_ms == kNullI64);
  TEST_ASSERT_EQUAL_UINT32(600000u - 5000u, loopWaitRemainingMs(ph, 8, 5000, t0 + 1000 + 120000));

  // A ledger that already carries a saved wait keeps it: nothing replaces it.
  g_mig_ledger.loop_wait[kPumpLoopEc].total_ms = 123000;
  g_mig_ledger.loop_wait[kPumpLoopPh].boot = 0;
  completeMigration(&g_mig_cfg, &g_mig_ledger, 0, 3, &r);
  TEST_ASSERT_EQUAL_UINT32(123000u, g_mig_ledger.loop_wait[kPumpLoopEc].total_ms);
  TEST_ASSERT_EQUAL_UINT8(1, r.waits_restored);
  // A current ledger is never touched.
  g_mig_ledger.loop_wait[kPumpLoopPh].boot = 0;
  completeMigration(&g_mig_cfg, &g_mig_ledger, 0, kLedgerFormatVersion, &r);
  TEST_ASSERT_EQUAL_UINT8(0, r.waits_restored);
  TEST_ASSERT_EQUAL_UINT16(0, g_mig_ledger.loop_wait[kPumpLoopPh].boot);
  // Nothing migrated at all: the page shows no migration.
  char json[64];
  JsonWriter w(json, sizeof(json));
  writeMigrationJson(w, r);
  TEST_ASSERT_TRUE(w.ok());
  TEST_ASSERT_EQUAL_STRING("null", json);
}

// A secrets blob written before the access-point key existed is complete as
// it stands: the Wi-Fi and OTA secrets before it are kept.
static void test_secrets_without_the_ap_key_still_decode(void) {
  uint8_t buf[kSecretsEncodedMax];
  ByteWriter w(buf, sizeof(buf));
  w.u16(kSecretFormatVersion);
  w.str("not-a-real-psk-123", 65);
  w.str("", 33);
  w.str("", 65);
  w.str("ota-credential-xyz", 65);
  uint8_t salt[16] = {0};
  uint8_t hash[32] = {0};
  w.bytes(salt, sizeof(salt));
  w.bytes(hash, sizeof(hash));
  w.u32(0);
  TEST_ASSERT_TRUE(w.ok);
  SecretConfig back;
  TEST_ASSERT_TRUE_MESSAGE(decodeSecrets(buf, w.at, &back), "older secrets layout rejected");
  TEST_ASSERT_EQUAL_STRING("not-a-real-psk-123", back.wifi_password);
  TEST_ASSERT_EQUAL_STRING("ota-credential-xyz", back.ota_password);
  TEST_ASSERT_EQUAL_STRING("", back.ap_password);
  // A truncated blob is still refused.
  TEST_ASSERT_FALSE(decodeSecrets(buf, w.at - 1, &back));
}

// Format 7 = format 6 + the access point's name at the very end, so a genuine
// format-6 bundle is today's encoding without that last byte (an empty name)
// and with the old version number. It keeps the MAC-derived name, is not
// "before PHEC", and -- its sensor wiring here already being the installed
// converter's -- is not reported as a migration: nothing in it converts.
static void test_format6_configuration_needs_no_migration(void) {
  configDefaults(&g_cfg);
  g_cfg.config_revision = 12;
  g_cfg.control.reservoir_ml = 30000;
  controlDeriveMode(&g_cfg.control);
  static uint8_t buf[kBundleEncodedMax];
  const size_t n7 = encodeBundle(g_cfg, buf, sizeof(buf));
  TEST_ASSERT_TRUE(n7 > 0);
  buf[0] = 6;
  buf[1] = 0;
  static ConfigBundle back;
  LegacyBundleExtras extras;
  TEST_ASSERT_TRUE_MESSAGE(decodeBundle(buf, n7 - 1 - format9TrailerBytes(g_cfg), &back, &extras),
                           "format 6 no longer decodes");
  TEST_ASSERT_FALSE(extras.before_phec);
  TEST_ASSERT_EQUAL_STRING("", back.network.ap_ssid);
  TEST_ASSERT_EQUAL_UINT32(12, back.config_revision);
  TEST_ASSERT_EQUAL_UINT32(30000, back.control.reservoir_ml);
  ledgerInit(&g_mig_ledger);
  MigrationReport r;
  completeMigration(&back, &g_mig_ledger, 6, kLedgerFormatVersion, &r);
  // Nothing analog converts and nothing is rewritten (its waits were set);
  // format 9's step is still reported: the reservoir volume is now the
  // solution tank's manual volume, which the page confirms once.
  TEST_ASSERT_EQUAL_UINT16(6, r.config_from);
  TEST_ASSERT_TRUE(r.tanks_from_reservoir);
  TEST_ASSERT_EQUAL_UINT8(0, r.waits_defaulted);
  TEST_ASSERT_FALSE(r.config_changed);
  TEST_ASSERT_EQUAL_UINT32(12, back.config_revision);
  char json[1024];
  JsonWriter w(json, sizeof(json));
  writeMigrationJson(w, r);
  TEST_ASSERT_TRUE(w.ok());
  TEST_ASSERT_NOT_NULL(strstr(json, "\"reservoir_to_solution_tank\":true"));
  TEST_ASSERT_NOT_NULL(strstr(json, "\"before_phec\":false"));
  TEST_ASSERT_NOT_NULL(strstr(json, "\"sensor_wiring\":null"));
}

// Format 8 = format 7 with the installed converter known (same layout). A
// format-7 bundle whose wiring was never confirmed, or that held the
// superseded TX 18 / RX 23 proposal, takes the installed wiring once, with the
// change reported and the sensor revision advanced. A different wiring an
// operator confirmed is kept and named; everything else is untouched.
static void test_format7_wiring_becomes_the_installed_converter(void) {
  struct Case {
    uint8_t transceiver, tx, rx, de;
    uint8_t expect;  // MigrationWiring
  };
  const Case cases[] = {
      {kXcvrUnconfirmed, 18, 23, kSensorNoPin, kMigWiringInstalled},    // the shipped revision-7 default
      {kXcvrAutoDirection, 18, 23, kSensorNoPin, kMigWiringInstalled},  // the superseded proposal, confirmed
      {kXcvrUnconfirmed, 23, 18, kSensorNoPin, kMigWiringInstalled},    // never confirmed
      {kXcvrManualDeRe, 23, 18, 21, kMigWiringKept},                    // another confirmed wiring
      {kXcvrAutoDirection, 23, 18, kSensorNoPin, kMigWiringNone},       // already the installed one
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    const Case &c = cases[i];
    char msg[24];
    snprintf(msg, sizeof(msg), "case %u", (unsigned)i);
    configDefaults(&g_cfg);
    g_cfg.config_revision = 40;
    g_cfg.sensor.revision = 4;
    g_cfg.sensor.transceiver = c.transceiver;
    g_cfg.sensor.tx_pin = c.tx;
    g_cfg.sensor.rx_pin = c.rx;
    g_cfg.sensor.de_pin = c.de;
    g_cfg.sensor.electrode = kElectrodeK1;
    g_cfg.install.pumps[0].cal_volume_ul = 33000;
    g_cfg.install.pumps[0].cal_duration_ms = 2000;
    computePumpRate(&g_cfg.install.pumps[0]);
    static uint8_t buf[kBundleEncodedMax];
    const size_t n = encodeBundle(g_cfg, buf, sizeof(buf));
    TEST_ASSERT_TRUE(n > 0);
    buf[0] = 7;
    buf[1] = 0;
    static ConfigBundle back;
    LegacyBundleExtras extras;
    TEST_ASSERT_TRUE_MESSAGE(decodeBundle(buf, n - format9TrailerBytes(g_cfg), &back, &extras),
                             "format 7 no longer decodes");
    TEST_ASSERT_FALSE(extras.before_phec);
    ledgerInit(&g_mig_ledger);
    MigrationReport r;
    completeMigration(&back, &g_mig_ledger, 7, kLedgerFormatVersion, &r);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(c.expect, r.sensor_wiring, msg);
    TEST_ASSERT_FALSE(r.before_phec);
    if (c.expect == kMigWiringInstalled) {
      TEST_ASSERT_TRUE_MESSAGE(sensorWiringIsInstalled(back.sensor), msg);
      TEST_ASSERT_EQUAL_UINT16(5, back.sensor.revision);
      TEST_ASSERT_EQUAL_UINT32(41, back.config_revision);
      TEST_ASSERT_TRUE(r.config_changed);
      TEST_ASSERT_EQUAL_UINT16(7, r.config_from);
      TEST_ASSERT_EQUAL_UINT8(c.tx, r.wiring_from_tx);
      TEST_ASSERT_EQUAL_UINT8(c.rx, r.wiring_from_rx);
    } else {
      TEST_ASSERT_EQUAL_UINT8_MESSAGE(c.transceiver, back.sensor.transceiver, msg);
      TEST_ASSERT_EQUAL_UINT8(c.tx, back.sensor.tx_pin);
      TEST_ASSERT_EQUAL_UINT8(c.de, back.sensor.de_pin);
      TEST_ASSERT_EQUAL_UINT16(4, back.sensor.revision);
      TEST_ASSERT_FALSE(r.config_changed);
    }
    // The electrode and the pump calibration are the operator's and stay.
    TEST_ASSERT_EQUAL_UINT8(kElectrodeK1, back.sensor.electrode);
    TEST_ASSERT_EQUAL_UINT32(16500, back.install.pumps[0].rate_ul_per_s);
    ValidationError e;
    TEST_ASSERT_TRUE_MESSAGE(validateBundle(back, &e), e.message);
    // The page sees the change, and nothing analog.
    char json[1024];
    JsonWriter w(json, sizeof(json));
    writeMigrationJson(w, r);
    TEST_ASSERT_TRUE(w.ok());
    if (c.expect == kMigWiringNone) {
      // Only format 9's reservoir step is reported: no wiring change.
      TEST_ASSERT_NOT_NULL_MESSAGE(strstr(json, "\"sensor_wiring\":null"), msg);
    } else {
      TEST_ASSERT_NOT_NULL(strstr(json, "\"before_phec\":false"));
      TEST_ASSERT_NOT_NULL_MESSAGE(strstr(json, c.expect == kMigWiringInstalled ? "\"installed_converter\""
                                                                                 : "\"kept_confirmed_wiring\""),
                                   msg);
    }
  }
}

// The access point's name and key, as the serial console and the API set
// them. The name is public (it is broadcast); the key is write-only.
static void test_access_point_name_and_key(void) {
  configDefaults(&g_cfg);
  JsonDocument doc;
  ValidationError e;
  static ConfigBundle scratch;
  deserializeJson(doc, "{\"ap_ssid\":\"hydro-node1\"}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjNetwork, doc.as<JsonObjectConst>(), &g_cfg, &e));
  TEST_ASSERT_EQUAL_STRING("hydro-node1", g_cfg.network.ap_ssid);
  // 32 bytes at most (the 802.11 limit), and no invisible edge space.
  const char *refused_names[] = {"{\"ap_ssid\":\"abcdefghijklmnopqrstuvwxyz0123456\"}",
                                 "{\"ap_ssid\":\"hydro-node1 \"}", "{\"ap_ssid\":\" hydro-node1\"}"};
  for (size_t i = 0; i < sizeof(refused_names) / sizeof(refused_names[0]); ++i) {
    scratch = g_cfg;
    deserializeJson(doc, refused_names[i]);
    TEST_ASSERT_FALSE_MESSAGE(applyObjectJson(kObjNetwork, doc.as<JsonObjectConst>(), &scratch, &e), refused_names[i]);
  }
  // Empty goes back to the MAC-derived name.
  scratch = g_cfg;
  deserializeJson(doc, "{\"ap_ssid\":\"\"}");
  TEST_ASSERT_TRUE(applyObjectJson(kObjNetwork, doc.as<JsonObjectConst>(), &scratch, &e));
  TEST_ASSERT_EQUAL_STRING("", scratch.network.ap_ssid);

  SecretConfig s;
  secretDefaults(&s);
  deserializeJson(doc, "{\"ap_password\":\"example-ap-key\"}");
  TEST_ASSERT_TRUE(applySecretsJson(doc.as<JsonObjectConst>(), &s, &e));
  TEST_ASSERT_EQUAL_STRING("example-ap-key", s.ap_password);
  // WPA2 needs 8 characters; the stored field holds 16, so an older image can
  // still read the blob.
  const char *refused_keys[] = {"{\"ap_password\":\"short77\"}", "{\"ap_password\":\"seventeen-chars-x\"}",
                                "{\"ap_password\":\"caf\\u00e9-au-lait\"}", "{\"ap_password\":8}"};
  for (size_t i = 0; i < sizeof(refused_keys) / sizeof(refused_keys[0]); ++i) {
    deserializeJson(doc, refused_keys[i]);
    TEST_ASSERT_FALSE_MESSAGE(applySecretsJson(doc.as<JsonObjectConst>(), &s, &e), refused_keys[i]);
  }
  TEST_ASSERT_EQUAL_STRING("example-ap-key", s.ap_password);
  uint8_t buf[kSecretsEncodedMax];
  const size_t n = encodeSecrets(s, buf, sizeof(buf));
  SecretConfig back;
  TEST_ASSERT_TRUE(decodeSecrets(buf, n, &back));
  TEST_ASSERT_EQUAL_STRING("example-ap-key", back.ap_password);
  char json[1024];
  JsonWriter w(json, sizeof(json));
  writeNetworkJson(w, g_cfg.network, secretPresence(s));
  TEST_ASSERT_TRUE(w.ok());
  TEST_ASSERT_NOT_NULL(strstr(json, "\"ap_ssid\":\"hydro-node1\""));
  TEST_ASSERT_NULL(strstr(json, "example-ap-key"));
  // Empty brings back the MAC-derived key when the access point next starts.
  deserializeJson(doc, "{\"ap_password\":\"\"}");
  TEST_ASSERT_TRUE(applySecretsJson(doc.as<JsonObjectConst>(), &s, &e));
  TEST_ASSERT_EQUAL_STRING("", s.ap_password);
}

// ===========================================================================
//  Filters (the analog conversion tests left with the analog inputs)
// ===========================================================================
static void test_median5_rejects_single_spike(void) {
  Median5 m;
  uint64_t t = 1000;
  int32_t out = 0;
  const int32_t in[] = {5800, 5810, 9000, 5805, 5800};
  for (int i = 0; i < 5; ++i) {
    out = m.push(in[i], t, 10000);
    t += 1000;
  }
  TEST_ASSERT_EQUAL_INT32(5805, out);
  // A gap resets the filter: the next value stands alone.
  out = m.push(6000, t + 20000, 10000);
  TEST_ASSERT_EQUAL_INT32(6000, out);
  TEST_ASSERT_EQUAL_UINT8(1, m.count());
}

static StabilityWindow g_win;

static void test_stability_requires_full_fresh_coverage(void) {
  g_win.reset();
  uint64_t t = 100000;
  for (int i = 0; i < 60; ++i) {
    g_win.push(t, 5800, 10000);
    t += 1000;
  }
  // 60 s of data cannot prove a 120 s window.
  StabilityResult r = g_win.evaluate(t, 120000, 1000, 10000, 50, 20);
  TEST_ASSERT_FALSE(r.covered);
  TEST_ASSERT_FALSE(r.stable);
  for (int i = 0; i < 70; ++i) {
    g_win.push(t, 5800 + (i % 2), 10000);  // quantized noise is legitimate
    t += 1000;
  }
  r = g_win.evaluate(t, 120000, 1000, 10000, 50, 20);
  TEST_ASSERT_TRUE(r.covered);
  TEST_ASSERT_TRUE(r.stable);
  TEST_ASSERT_TRUE(r.range <= 1);

  // No new samples for 15 s: the cached value is not evidence of stability.
  r = g_win.evaluate(t + 15000, 120000, 1000, 10000, 50, 20);
  TEST_ASSERT_FALSE(r.covered);
}

static void test_stability_detects_trend(void) {
  g_win.reset();
  uint64_t t = 0;
  // 0.05 pH per minute ramp, range over 2 min = 0.10 pH
  for (int i = 0; i <= 130; ++i) {
    g_win.push(t, 5800 + (int32_t)(i * 50 / 60), 10000);
    t += 1000;
  }
  StabilityResult r = g_win.evaluate(t - 1000, 120000, 1000, 10000, 500, 20);
  TEST_ASSERT_TRUE(r.covered);
  TEST_ASSERT_INT32_WITHIN(3, 50, r.slope_per_min);
  TEST_ASSERT_FALSE(r.stable);
}

static void test_persistence_tracker(void) {
  PersistenceTracker p;
  p.update(true, 1000);
  TEST_ASSERT_FALSE(p.persisted(100000, 120000));
  p.update(true, 121000);
  TEST_ASSERT_TRUE(p.persisted(121000, 120000));
  p.update(false, 122000);
  TEST_ASSERT_FALSE(p.persisted(250000, 120000));
}

// ===========================================================================
//  Dose arithmetic and the durable ledger
// ===========================================================================
static LedgerState g_ledger;
static LedgerState g_ledger2;

static PumpConfig makePump(uint8_t role) {
  PumpConfig p;
  memset(&p, 0, sizeof(p));
  p.role = role;
  p.rate_ul_per_s = 1250;  // 1.25 mL/s
  p.min_pulse_ms = 500;
  p.max_pulse_ms = 20000;
  p.max_action_ul = 20000;
  p.max_hour_ul = 40000;
  p.max_24h_ul = 200000;
  p.max_batch_ul = 400000;
  return p;
}

static void test_duration_formula(void) {
  uint32_t ms = 0;
  TEST_ASSERT_TRUE(durationForVolume(2500, 1250, &ms));
  TEST_ASSERT_EQUAL_UINT32(2000, ms);
  TEST_ASSERT_FALSE(durationForVolume(2500, kUnsetU32, &ms));
  TEST_ASSERT_EQUAL_UINT32(2500, volumeForDuration(2000, 1250));
  TEST_ASSERT_EQUAL_UINT32(60000, scaleByVolume(1500, 40000));  // 1.5 mL/L x 40 L
}

static void test_pulse_limits_never_round_up(void) {
  PumpConfig p = makePump(kRolePhDown);
  uint32_t ms = 0;
  TEST_ASSERT_EQUAL_UINT8(kDoseBelowMinPulse, planVolumePulse(p, 300, &ms));  // 240 ms < 500 ms
  TEST_ASSERT_EQUAL_UINT8(kDoseOk, planVolumePulse(p, 1000, &ms));
  TEST_ASSERT_EQUAL_UINT32(800, ms);
  TEST_ASSERT_EQUAL_UINT8(kDoseAboveActionLimit, planVolumePulse(p, 30000, &ms));
  p.max_action_ul = kUnsetU32;
  TEST_ASSERT_EQUAL_UINT8(kDoseAboveMaxPulse, planVolumePulse(p, 30000, &ms));  // 24 s > 20 s
  p.rate_ul_per_s = kUnsetU32;
  TEST_ASSERT_EQUAL_UINT8(kDoseRateUnset, planVolumePulse(p, 1000, &ms));
}

static void test_budget_checks(void) {
  PumpConfig p = makePump(kRoleNutrientA);
  BudgetUsage u = {35000, 35000, 35000};
  TEST_ASSERT_EQUAL_UINT8(kDoseHourBudget, checkBudget(p, u, 6000, true));
  TEST_ASSERT_EQUAL_UINT8(kDoseOk, checkBudget(p, u, 5000, true));
  p.max_batch_ul = kUnsetU32;
  TEST_ASSERT_EQUAL_UINT8(kDoseLimitsUnset, checkBudget(p, u, 1000, true));
}

static void test_ledger_intent_reserves_and_completion_releases(void) {
  ledgerInit(&g_ledger);
  g_ledger.batch.active = 1;
  g_ledger.batch.batch_seq = 1;
  TimeRef now = {1, 1000};
  ActionEntry *e = ledgerRecordIntent(&g_ledger, now, kNullI64, 3, kRolePhDown, kKindPhCorrection,
                                      1, 0xFF, 1000, 800, 1, 5);
  TEST_ASSERT_NOT_NULL(e);
  const uint32_t id = e->action_id;
  BudgetUsage u = ledgerUsage(&g_ledger, 3, now);
  TEST_ASSERT_EQUAL_UINT32(1000, u.hour_ul);
  TEST_ASSERT_EQUAL_UINT32(1000, u.batch_ul);  // reserved as uncertain
  TEST_ASSERT_EQUAL_UINT32(1, ledgerPhPulses24h(&g_ledger, now));

  now.mono_ms = 2000;
  TEST_ASSERT_TRUE(ledgerRecordOutcome(&g_ledger, now, id, kOutCompleted, 640, 1250));
  const ActionEntry *c = ledgerFindConst(g_ledger, id);
  TEST_ASSERT_EQUAL_UINT8(kOutCompleted, c->outcome);
  TEST_ASSERT_EQUAL_UINT32(800, c->estimated_ul);
  u = ledgerUsage(&g_ledger, 3, now);
  TEST_ASSERT_EQUAL_UINT32(800, u.hour_ul);
  TEST_ASSERT_EQUAL_UINT32(800, g_ledger.batch.pump_est_ul[3]);
  TEST_ASSERT_EQUAL_UINT32(0, g_ledger.batch.pump_uncertain_ul[3]);
  // A second outcome for the same action is refused.
  TEST_ASSERT_FALSE(ledgerRecordOutcome(&g_ledger, now, id, kOutCompleted, 640, 1250));
}

static void test_ledger_interrupted_keeps_full_reservation_until_reconciled(void) {
  ledgerInit(&g_ledger);
  g_ledger.batch.active = 1;
  g_ledger.batch.batch_seq = 1;
  TimeRef now = {1, 5000};
  ActionEntry *e = ledgerRecordIntent(&g_ledger, now, kNullI64, 0, kRoleNutrientA, kKindEcIncrementA,
                                      1, 0xFF, 10000, 8000, 7, 5);
  const uint32_t id = e->action_id;
  TEST_ASSERT_TRUE(ledgerRecordOutcome(&g_ledger, now, id, kOutInterrupted, 3000, 1250));
  BudgetUsage u = ledgerUsage(&g_ledger, 0, now);
  TEST_ASSERT_EQUAL_UINT32(10000, u.hour_ul);
  TEST_ASSERT_EQUAL_UINT32(10000, g_ledger.batch.pump_uncertain_ul[0]);
  TEST_ASSERT_EQUAL_UINT8(1, ledgerUncertainCount(g_ledger));
  // Reconciliation cannot exceed the requested amount.
  TEST_ASSERT_FALSE(ledgerReconcile(&g_ledger, now, id, 10001));
  TEST_ASSERT_TRUE(ledgerReconcile(&g_ledger, now, id, 3750));
  u = ledgerUsage(&g_ledger, 0, now);
  TEST_ASSERT_EQUAL_UINT32(3750, u.hour_ul);
  TEST_ASSERT_EQUAL_UINT32(3750, g_ledger.batch.pump_est_ul[0]);
  TEST_ASSERT_EQUAL_UINT32(0, g_ledger.batch.pump_uncertain_ul[0]);
}

static void test_ledger_reboot_recovery_is_conservative(void) {
  ledgerInit(&g_ledger);
  g_ledger.batch.active = 1;
  g_ledger.batch.batch_seq = 3;
  g_ledger.batch.phase = kPhaseStartup;
  TimeRef boot1 = {4, 20ull * 3600000ull};  // 20 h into boot 4
  ActionEntry *e = ledgerRecordIntent(&g_ledger, boot1, kNullI64, 1, kRoleNutrientB, kKindStartupB,
                                      1, 2, 5000, 4000, 9, 5);
  TEST_ASSERT_NOT_NULL(e);
  static uint8_t blob[kLedgerEncodedMax];
  const size_t n = encodeLedger(g_ledger, blob, sizeof(blob));
  TEST_ASSERT_TRUE(n > 0);

  // Power lost with the intent persisted and no outcome.
  TEST_ASSERT_TRUE(decodeLedger(blob, n, &g_ledger2));
  RecoveryReport rep = ledgerRecoverAfterBoot(&g_ledger2, 5);
  TEST_ASSERT_EQUAL_UINT8(1, rep.uncertain_actions);
  TEST_ASSERT_EQUAL_UINT8(1, rep.batch_was_active);
  TEST_ASSERT_EQUAL_UINT8(kPhaseRecoveryHold, g_ledger2.batch.phase);
  TEST_ASSERT_EQUAL_UINT8(kPhaseStartup, g_ledger2.batch.prior_phase);
  TEST_ASSERT_EQUAL_UINT8(kOutUncertainReboot, ledgerFindConst(g_ledger2, e->action_id)->outcome);

  // New boot: the old reservation still counts, measured from this boot's start.
  TimeRef boot2 = {5, 10ull * 3600000ull};
  BudgetUsage u = ledgerUsage(&g_ledger2, 1, boot2);
  TEST_ASSERT_EQUAL_UINT32(5000, u.day_ul);
  boot2.mono_ms = 24ull * 3600000ull;
  u = ledgerUsage(&g_ledger2, 1, boot2);
  TEST_ASSERT_EQUAL_UINT32(5000, u.day_ul);  // still inside the conservative 25 h window
  boot2.mono_ms = 26ull * 3600000ull;
  u = ledgerUsage(&g_ledger2, 1, boot2);
  TEST_ASSERT_EQUAL_UINT32(0, u.day_ul);
  TEST_ASSERT_EQUAL_UINT32(5000, u.batch_ul);  // batch accounting never expires

  // Corrupted blob is refused, not half-loaded.
  blob[10] ^= 0x5A;
  TEST_ASSERT_FALSE(decodeLedger(blob, n, &g_ledger2));
}

static void test_ledger_ring_never_forgets_uncertainty(void) {
  ledgerInit(&g_ledger);
  TimeRef now = {1, 1000};
  for (int i = 0; i < kLedgerRing; ++i) {
    ActionEntry *e = ledgerRecordIntent(&g_ledger, now, kNullI64, 2, kRolePhUp, kKindTestPulse, 0,
                                        0xFF, 100, 100, (uint32_t)i, 1);
    TEST_ASSERT_NOT_NULL(e);
    ledgerRecordOutcome(&g_ledger, now, e->action_id, kOutInterrupted, 50, 1000);
  }
  TEST_ASSERT_FALSE(ledgerHasRoom(g_ledger));
  TEST_ASSERT_NULL(ledgerRecordIntent(&g_ledger, now, kNullI64, 2, kRolePhUp, kKindTestPulse, 0,
                                      0xFF, 100, 100, 99, 1));
  // Reconciling one frees exactly one slot.
  TEST_ASSERT_TRUE(ledgerReconcile(&g_ledger, now, ledgerAt(g_ledger, 5)->action_id, 50));
  TEST_ASSERT_TRUE(ledgerHasRoom(g_ledger));
  TEST_ASSERT_NOT_NULL(ledgerRecordIntent(&g_ledger, now, kNullI64, 2, kRolePhUp, kKindTestPulse, 0,
                                          0xFF, 100, 100, 99, 1));
}

static void test_calibration_actions_outside_reservoir_do_not_consume_budget(void) {
  ledgerInit(&g_ledger);
  TimeRef now = {1, 1000};
  ActionEntry *e = ledgerRecordIntent(&g_ledger, now, kNullI64, 0, kRoleNutrientA, kKindFlowCalibration,
                                      0, 0xFF, 50000, 40000, 1, 1);
  TEST_ASSERT_NOT_NULL(e);
  BudgetUsage u = ledgerUsage(&g_ledger, 0, now);
  TEST_ASSERT_EQUAL_UINT32(0, u.day_ul);
}

// ---------------------------------------------------------------------------
//  When the node serves its own access point
// ---------------------------------------------------------------------------
//
// These drive the decision with a simulated boot clock, so the ten seconds are
// measured rather than asserted from the constant. They say nothing about how
// long the ESP32 radio then takes to come up -- that is measured on the node.

static NetTiming timingAt(uint64_t ms) {
  NetTiming t;
  t.now_us = ms * 1000ull;
  t.have_credentials = true;
  t.station_usable = false;
  t.was_connected = false;
  t.unusable_since_us = 0;
  t.station_ok_since_us = 0;
  t.last_client_us = 0;
  t.candidate_pending = false;
  return t;
}

// A node out of its box does not wait for anything: there is no saved network
// to wait for, so its access point is up as soon as the radio is.
void test_an_unconfigured_node_serves_its_access_point_immediately(void) {
  NetTiming t = timingAt(0);
  t.have_credentials = false;
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kApReasonUnconfigured, apShouldServe(t),
                                  "a shipped node made its operator wait");
  // And it is never withdrawn, because there is nothing else to be reachable on.
  t = timingAt(600000);
  t.have_credentials = false;
  t.station_usable = true;
  t.station_ok_since_us = 0;
  TEST_ASSERT_FALSE_MESSAGE(apMayStop(t), "the only way in was withdrawn");
}

// A configured node tries its saved network first, and the deadline is counted
// from power-on: exactly ten seconds, not ten seconds per attempt.
void test_the_fallback_deadline_is_ten_seconds_from_boot(void) {
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kApReasonNone, apShouldServe(timingAt(0)),
                                  "the access point pre-empted the saved network");
  TEST_ASSERT_EQUAL_UINT8(kApReasonNone, apShouldServe(timingAt(5000)));
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kApReasonNone, apShouldServe(timingAt(9999)),
                                  "the deadline fired early");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kApReasonBootDeadline, apShouldServe(timingAt(10000)),
                                  "the node was not reachable ten seconds after boot");
  TEST_ASSERT_EQUAL_UINT8(kApReasonBootDeadline, apShouldServe(timingAt(60000)));

  // A station that comes up in time keeps the access point off.
  NetTiming ok = timingAt(10000);
  ok.station_usable = true;
  ok.was_connected = true;
  ok.station_ok_since_us = 4000ull * 1000ull;
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kApReasonNone, apShouldServe(ok),
                                  "a working network still raised the access point");
}

// A network that worked and stopped is given the same ten seconds -- measured
// from when it stopped, so a brief blip costs nothing.
void test_a_ten_second_outage_restores_the_access_point(void) {
  NetTiming t = timingAt(3600000);  // an hour into a working session
  t.was_connected = true;
  t.unusable_since_us = 3600000ull * 1000ull;
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kApReasonNone, apShouldServe(t), "a blip raised the access point");

  t = timingAt(3609999);
  t.was_connected = true;
  t.unusable_since_us = 3600000ull * 1000ull;
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kApReasonNone, apShouldServe(t), "the outage fired early");

  t = timingAt(3610000);
  t.was_connected = true;
  t.unusable_since_us = 3600000ull * 1000ull;
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kApReasonOutage, apShouldServe(t),
                                  "ten seconds without the router left no way in");
}

// The access point is not pulled out from under the operator: the station must
// be solid AND nobody may have been using the access point.
void test_the_access_point_outlives_the_reconnection(void) {
  NetTiming t = timingAt(100000);
  t.station_usable = true;
  t.was_connected = true;
  t.station_ok_since_us = 99000ull * 1000ull;   // solid for one second
  t.last_client_us = 99000ull * 1000ull;
  TEST_ASSERT_FALSE_MESSAGE(apMayStop(t), "the access point vanished as soon as the station worked");

  t.station_ok_since_us = 60000ull * 1000ull;   // solid for forty seconds
  TEST_ASSERT_FALSE_MESSAGE(apMayStop(t), "a phone was cut off mid-page");

  t.last_client_us = 60000ull * 1000ull;        // and nobody for forty seconds
  TEST_ASSERT_TRUE_MESSAGE(apMayStop(t), "the access point was never withdrawn");

  // An operator attempt in flight holds it open whatever the station does.
  t.candidate_pending = true;
  TEST_ASSERT_FALSE_MESSAGE(apMayStop(t), "the operator lost the page mid-attempt");
  TEST_ASSERT_EQUAL_UINT8(kApReasonNone, apShouldServe(t));
}

// An access point raised on request (console `ap on`, the page) is stamped after
// the loop has read its clock. That stamp means "just now": the access point
// stays up for its idle period instead of being withdrawn in the same pass, as
// it was on hardware on 2026-11-17.
void test_an_access_point_raised_on_request_is_not_withdrawn_at_once(void) {
  NetTiming t = timingAt(600000);  // ten minutes into a working station
  t.station_usable = true;
  t.was_connected = true;
  t.station_ok_since_us = 60000ull * 1000ull;
  t.last_client_us = t.now_us + 1500;  // stamped by startAp() after `now` was read
  TEST_ASSERT_FALSE_MESSAGE(apMayStop(t), "the requested access point was withdrawn in the same pass");

  t.last_client_us = 0;
  t.station_ok_since_us = t.now_us + 10;  // a station stamp from after the clock read
  TEST_ASSERT_FALSE_MESSAGE(apMayStop(t), "a station stamped just now counted as solid for hours");

  NetTiming o = timingAt(600000);
  o.was_connected = true;
  o.unusable_since_us = o.now_us + 1000;  // an outage stamp from after the clock read
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kApReasonNone, apShouldServe(o), "an outage stamped just now counted as long");

  // Once its idle period has really passed, the access point is withdrawn as usual.
  t = timingAt(640000);
  t.station_usable = true;
  t.was_connected = true;
  t.station_ok_since_us = 60000ull * 1000ull;
  t.last_client_us = 600000ull * 1000ull + 1500;
  TEST_ASSERT_TRUE_MESSAGE(apMayStop(t), "the requested access point was never withdrawn");
}

// Retries are bounded and never become a reboot loop: 30 s, 60 s, 120 s.
void test_retries_back_off_to_a_ceiling(void) {
  TEST_ASSERT_EQUAL_UINT32(30000u, nextRetryBackoffMs(0));
  TEST_ASSERT_EQUAL_UINT32(60000u, nextRetryBackoffMs(30000u));
  TEST_ASSERT_EQUAL_UINT32(120000u, nextRetryBackoffMs(60000u));
  TEST_ASSERT_EQUAL_UINT32(120000u, nextRetryBackoffMs(120000u));
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(120000u, nextRetryBackoffMs(4000000000u), "the backoff wrapped");
}


// ===========================================================================
//  Machine identity (format 10)
// ===========================================================================
static void test_machine_identity_round_trips_and_defaults(void) {
  configDefaults(&g_cfg);
  TEST_ASSERT_EQUAL_STRING("", g_cfg.network.machine_name);
  TEST_ASSERT_EQUAL_STRING("", g_cfg.network.location);
  char name[kMachineNameMax];
  // Never named: the name shown comes from the factory MAC, never a number.
  machineDisplayName(g_cfg.network, "a1b2c3d4e502", name, sizeof(name));
  TEST_ASSERT_EQUAL_STRING("Hydro-node d4e502", name);
  copyString(g_cfg.network.machine_name, sizeof(g_cfg.network.machine_name), "Hydro-node 2");
  copyString(g_cfg.network.location, sizeof(g_cfg.network.location), "Serre — étagère du haut");
  machineDisplayName(g_cfg.network, "a1b2c3d4e502", name, sizeof(name));
  TEST_ASSERT_EQUAL_STRING("Hydro-node 2", name);
  static uint8_t buf[kBundleEncodedMax];
  const size_t n = encodeBundle(g_cfg, buf, sizeof(buf));
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_EQUAL_UINT16(kConfigFormatVersion, (uint16_t)(buf[0] | (buf[1] << 8)));
  static ConfigBundle back;
  LegacyBundleExtras extras;
  TEST_ASSERT_TRUE(decodeBundle(buf, n, &back, &extras));
  TEST_ASSERT_EQUAL_STRING("Hydro-node 2", back.network.machine_name);
  TEST_ASSERT_EQUAL_STRING("Serre — étagère du haut", back.network.location);
  // A format-9 bundle (today's encoding without the identity) reads both as
  // unset, and its migration reports nothing to review.
  buf[0] = 9;
  buf[1] = 0;
  static ConfigBundle old9;
  TEST_ASSERT_TRUE_MESSAGE(decodeBundle(buf, n - format10TrailerBytes(g_cfg), &old9, &extras), "format 9 no longer decodes");
  TEST_ASSERT_EQUAL_STRING("", old9.network.machine_name);
  TEST_ASSERT_EQUAL_STRING("", old9.network.location);
  TEST_ASSERT_EQUAL_STRING(g_cfg.network.hostname, old9.network.hostname);
  ledgerInit(&g_mig_ledger);
  MigrationReport r;
  completeMigration(&old9, &g_mig_ledger, 9, kLedgerFormatVersion, &r);
  TEST_ASSERT_EQUAL_UINT16(0, r.config_from);
  TEST_ASSERT_FALSE(r.config_changed);
  // A truncated identity is refused, never half-read.
  buf[0] = 10;
  TEST_ASSERT_FALSE(decodeBundle(buf, n - 3, &back, &extras));
}

// Format 11: R2 / R3 differ per machine. hydro-node switches two light relays
// there; hydro-node2 has none (its VL53L0X uses the neighbouring terminals).
// The wiring is a saved per-machine fact, not a schedule.
static void test_light_wiring_is_per_machine(void) {
  configDefaults(&g_cfg);
  // Every older bundle and every new installation: both relays wired.
  TEST_ASSERT_EQUAL_UINT8(0, g_cfg.schedule.light1.unwired);
  TEST_ASSERT_EQUAL_UINT8(0, g_cfg.schedule.light2.unwired);
  TEST_ASSERT_TRUE(outputConnected(g_cfg.schedule, kOutLight1));
  TEST_ASSERT_TRUE(outputConnected(g_cfg.schedule, kOutLight2));
  TEST_ASSERT_TRUE(outputConnected(g_cfg.schedule, kOutCirculation));
  TEST_ASSERT_TRUE(outputConnected(g_cfg.schedule, kOutPump1));
  TEST_ASSERT_FALSE(outputConnected(g_cfg.schedule, kOutSpare));

  // An unwired light is OFF inside its ON window and even with a stored
  // override: nothing can drive an output that has no relay.
  LightConfig l = g_cfg.schedule.light1;  // 07:00-21:00
  TEST_ASSERT_TRUE(lightRequiredState(l, true, 12 * 60));
  l.unwired = 1;
  TEST_ASSERT_FALSE(lightRequiredState(l, true, 12 * 60));
  l.override_mode = kLightOverrideOn;
  TEST_ASSERT_FALSE(lightRequiredState(l, false, 12 * 60));

  JsonDocument doc;
  ValidationError e;
  // Declaring a forced light unwired releases its override with it.
  deserializeJson(doc, "{\"light1\":{\"override\":\"force_on\"}}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  deserializeJson(doc, "{\"light1\":{\"connected\":false}}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_UINT8(1, g_cfg.schedule.light1.unwired);
  TEST_ASSERT_EQUAL_UINT8(kLightOverrideNone, g_cfg.schedule.light1.override_mode);
  TEST_ASSERT_FALSE(outputConnected(g_cfg.schedule, kOutLight1));
  // The schedule times are kept, for the day a relay is wired again.
  TEST_ASSERT_EQUAL_UINT16(7 * 60, g_cfg.schedule.light1.on_min);
  // Forcing an unwired light is refused, never accepted and ignored. (A
  // refused change is applied to a scratch copy, as control_service does.)
  static ConfigBundle scratch;
  scratch = g_cfg;
  deserializeJson(doc, "{\"light1\":{\"override\":\"force_on\"}}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &scratch, &e));
  // An override sent WITH the unwiring is refused as a pair, not dropped.
  scratch = g_cfg;
  deserializeJson(doc, "{\"light2\":{\"connected\":false,\"override\":\"force_on\"}}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &scratch, &e));
  scratch = g_cfg;
  deserializeJson(doc, "{\"light2\":{\"connected\":\"no\"}}");
  TEST_ASSERT_FALSE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &scratch, &e));
  deserializeJson(doc, "{\"light2\":{\"connected\":false}}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjSchedule, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  // The JSON says it, per light.
  static char out[1024];
  JsonWriter w(out, sizeof(out));
  writeObjectJson(w, g_cfg, kObjSchedule, SecretPresence());
  TEST_ASSERT_TRUE(w.ok());
  JsonDocument back_doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(back_doc, out, w.length()));
  TEST_ASSERT_FALSE(back_doc["light1"]["connected"].as<bool>());
  TEST_ASSERT_FALSE(back_doc["light2"]["connected"].as<bool>());

  // Saved per machine: the flags survive the current format...
  static uint8_t buf[kBundleEncodedMax];
  const size_t n = encodeBundle(g_cfg, buf, sizeof(buf));
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_EQUAL_UINT16(11, (uint16_t)(buf[0] | (buf[1] << 8)));
  static ConfigBundle back;
  LegacyBundleExtras extras;
  TEST_ASSERT_TRUE(decodeBundle(buf, n, &back, &extras));
  TEST_ASSERT_EQUAL_UINT8(1, back.schedule.light1.unwired);
  TEST_ASSERT_EQUAL_UINT8(1, back.schedule.light2.unwired);
  TEST_ASSERT_TRUE_MESSAGE(validateBundle(back, &e), e.message);
  // ...and a format-10 bundle (no flags) reads both lights as wired, which is
  // what every machine did before.
  buf[0] = 10;
  buf[1] = 0;
  static ConfigBundle old10;
  TEST_ASSERT_TRUE_MESSAGE(decodeBundle(buf, n - kFormat11TrailerBytes, &old10, &extras), "format 10 no longer decodes");
  TEST_ASSERT_EQUAL_UINT8(0, old10.schedule.light1.unwired);
  TEST_ASSERT_EQUAL_UINT8(0, old10.schedule.light2.unwired);
  // A truncated format 11 is refused, never half-read.
  buf[0] = 11;
  TEST_ASSERT_FALSE(decodeBundle(buf, n - 1, &back, &extras));
  // Only 0 or 1 is a valid stored flag.
  back.schedule.light1.unwired = 2;
  TEST_ASSERT_FALSE(validateBundle(back, &e));
}

static void test_machine_name_validation(void) {
  configDefaults(&g_cfg);
  JsonDocument doc;
  ValidationError e;
  deserializeJson(doc, "{\"machine_name\":\"Hydro-node 2\",\"location\":\"Serre nord\",\"hostname\":\"hydro-node2\"}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjNetwork, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_STRING("Hydro-node 2", g_cfg.network.machine_name);
  TEST_ASSERT_EQUAL_STRING("hydro-node2", g_cfg.network.hostname);
  // The display name and the hostname stay distinct: one does not rewrite the other.
  deserializeJson(doc, "{\"machine_name\":\"Banc d'essai\"}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjNetwork, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_STRING("hydro-node2", g_cfg.network.hostname);
  const char *refused[] = {
      "{\"machine_name\":\"\"}",                                    // a machine is never nameless
      "{\"machine_name\":\" Hydro\"}",                              // leading space
      "{\"machine_name\":\"Hydro \"}",                              // trailing space
      "{\"machine_name\":\"Hydro\\nnode\"}",                        // control character
      "{\"machine_name\":\"Un nom de machine bien trop long pour l'en-tete\"}",  // > 32 bytes
      "{\"machine_name\":42}",                                      // not text
      "{\"location\":\"Une description d'emplacement beaucoup trop longue pour tenir\"}",
      "{\"hostname\":\"Hydro Node 2\"}",                            // the network stack's rules
      "{\"hostname\":\"hydro-node2-\"}",
  };
  for (const char *j : refused) {
    static ConfigBundle before;
    before = g_cfg;
    deserializeJson(doc, j);
    TEST_ASSERT_FALSE_MESSAGE(applyObjectJson(kObjNetwork, doc.as<JsonObjectConst>(), &g_cfg, &e), j);
    g_cfg = before;
  }
  // null returns to the default name; an empty location is no location.
  deserializeJson(doc, "{\"machine_name\":null,\"location\":\"\"}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjNetwork, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_EQUAL_STRING("", g_cfg.network.machine_name);
  TEST_ASSERT_EQUAL_STRING("", g_cfg.network.location);
  // The longest accepted name fits exactly (32 bytes, accents counted as two).
  deserializeJson(doc, "{\"machine_name\":\"Hydro-node 2 — serre arrière\"}");
  TEST_ASSERT_TRUE_MESSAGE(applyObjectJson(kObjNetwork, doc.as<JsonObjectConst>(), &g_cfg, &e), e.message);
  TEST_ASSERT_TRUE(strlen(g_cfg.network.machine_name) < (size_t)kMachineNameMax);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_machine_identity_round_trips_and_defaults);
  RUN_TEST(test_machine_name_validation);
  RUN_TEST(test_light_wiring_is_per_machine);
  RUN_TEST(test_crc32_known_vector);
  RUN_TEST(test_u64_strings);
  RUN_TEST(test_format_fixed);
  RUN_TEST(test_utf8_validation);
  RUN_TEST(test_json_writer_structure_and_escaping);
  RUN_TEST(test_json_writer_never_truncates_silently);
  RUN_TEST(test_defaults_validate_and_start_unset);
  RUN_TEST(test_band_nesting_enforced);
  RUN_TEST(test_ec_band_follows_the_phase_target);
  RUN_TEST(test_ratio_split_is_exact_and_inherits);
  RUN_TEST(test_phase_lookup_uses_cumulative_days);
  RUN_TEST(test_pump_rate_derives_from_the_measured_pair);
  RUN_TEST(test_light_schedule_and_override);
  RUN_TEST(test_duplicate_role_rejected);
  RUN_TEST(test_pulse_bounds_respect_hardware_ceiling);
  RUN_TEST(test_persisted_blobs_fit_their_buffers);
  RUN_TEST(test_bundle_encode_roundtrip);
  RUN_TEST(test_secrets_roundtrip_and_never_in_json);
  RUN_TEST(test_config_json_apply);
  RUN_TEST(test_installation_json_pump_timing_from_the_overlay);
  RUN_TEST(test_control_json_loops_and_reservoir);
  RUN_TEST(test_recipe_json_phases);
  RUN_TEST(test_schedule_json_lights_and_circulation);
  RUN_TEST(test_format2_configuration_migrates);
  RUN_TEST(test_migration_adopts_the_session_volume_and_converts_ph);
  RUN_TEST(test_migration_without_a_volume_retains_ph_and_requires_entry);
  RUN_TEST(test_migration_rebuilds_owed_post_dose_waits);
  RUN_TEST(test_secrets_without_the_ap_key_still_decode);
  RUN_TEST(test_format6_configuration_needs_no_migration);
  RUN_TEST(test_format7_wiring_becomes_the_installed_converter);
  RUN_TEST(test_access_point_name_and_key);
  RUN_TEST(test_format5_configuration_migrates_to_the_phec_source);
  RUN_TEST(test_sensor_json_and_the_archived_calibration);
  RUN_TEST(test_median5_rejects_single_spike);
  RUN_TEST(test_stability_requires_full_fresh_coverage);
  RUN_TEST(test_stability_detects_trend);
  RUN_TEST(test_persistence_tracker);
  RUN_TEST(test_duration_formula);
  RUN_TEST(test_pulse_limits_never_round_up);
  RUN_TEST(test_budget_checks);
  RUN_TEST(test_ledger_intent_reserves_and_completion_releases);
  RUN_TEST(test_ledger_interrupted_keeps_full_reservation_until_reconciled);
  RUN_TEST(test_ledger_reboot_recovery_is_conservative);
  RUN_TEST(test_ledger_ring_never_forgets_uncertainty);
  RUN_TEST(test_calibration_actions_outside_reservoir_do_not_consume_budget);
  RUN_TEST(test_an_unconfigured_node_serves_its_access_point_immediately);
  RUN_TEST(test_the_fallback_deadline_is_ten_seconds_from_boot);
  RUN_TEST(test_a_ten_second_outage_restores_the_access_point);
  RUN_TEST(test_the_access_point_outlives_the_reconnection);
  RUN_TEST(test_an_access_point_raised_on_request_is_not_withdrawn_at_once);
  RUN_TEST(test_retries_back_off_to_a_ceiling);
  return UNITY_END();
}
