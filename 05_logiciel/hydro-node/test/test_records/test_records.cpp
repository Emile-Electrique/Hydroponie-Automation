// Host tests for localt.hydroponics.v1 records (live-only delivery profile).
//
// Covers: frozen wire bytes (golden), null versus zero, the five PHEC
// channels with their raw words and sample identity, stale values never
// presented as fresh, EC in mS/cm with its sensor-reported compensation,
// all eight outputs and the bottle inventory in samples,
// missing context reported as null, bounded sizes, manual-mode and inventory
// events. (This boot's facts are in /meta: see test_live.)

#include <unity.h>

#include <cstdio>
#include <cstring>

#include <ArduinoJson.h>

#include "../support/hc_fixtures.h"
#include "golden_records.h"
#include "hc_json_writer.h"
#include "hc_records.h"

using namespace hc;

static char g_buf[kMaxRecordJson + 1];
static InventoryState g_inv;

void setUp(void) {}
void tearDown(void) {}

static size_t sample(const SampleV1 &s, const SampleContextV1 *ctx, char *out) {
  RecordOrigin o;
  fx::origin(&o);
  fx::inventoryExample(&g_inv);
  SampleLiveExtras x;
  fx::extras(&x, &g_inv);
  return sampleToJson(s, ctx, o, &x, out, kMaxRecordJson + 1);
}

// ===========================================================================
//  Samples
// ===========================================================================
static void test_sample_wire_bytes_are_frozen(void) {
  SampleContextV1 ctx_phec, ctx_ph;
  fx::context(&ctx_phec, false);
  fx::context(&ctx_ph, true);
  SampleV1 s;
  fx::samplePhEcUnsynced(&s);
  TEST_ASSERT_TRUE(sample(s, &ctx_phec, g_buf) > 0);
  TEST_ASSERT_EQUAL_STRING(kGoldenSamplePhEcUnsynced, g_buf);
  fx::samplePhOnly(&s);
  TEST_ASSERT_TRUE(sample(s, &ctx_ph, g_buf) > 0);
  TEST_ASSERT_EQUAL_STRING(kGoldenSamplePhOnly, g_buf);
  fx::sampleSyncedDosing(&s);
  TEST_ASSERT_TRUE(sample(s, &ctx_phec, g_buf) > 0);
  TEST_ASSERT_EQUAL_STRING(kGoldenSampleSyncedDosing, g_buf);
  fx::samplePartialFailure(&s);
  TEST_ASSERT_TRUE(sample(s, &ctx_phec, g_buf) > 0);
  TEST_ASSERT_EQUAL_STRING(kGoldenSamplePartialFailure, g_buf);
}

static void test_unsynced_sample_keeps_null_utc_and_string_counters(void) {
  SampleContextV1 ctx;
  fx::context(&ctx, false);
  SampleV1 s;
  fx::samplePhEcUnsynced(&s);
  sample(s, &ctx, g_buf);
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  TEST_ASSERT_EQUAL_INT(1, doc["schema_version"].as<int>());
  TEST_ASSERT_EQUAL_STRING("localt.hydroponics.v1", doc["payload_schema"].as<const char *>());
  TEST_ASSERT_TRUE(doc["record_seq"].is<const char *>());
  TEST_ASSERT_TRUE(doc["time"]["utc_ms"].isNull());
  TEST_ASSERT_FALSE(doc["time"]["time_valid"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("unsynced", doc["time"]["quality"].as<const char *>());
  TEST_ASSERT_TRUE(doc["time"]["source"].isNull());
  TEST_ASSERT_FALSE(doc["time"]["anchor_record_seq"].is<const char *>());  // retired with the journal
  TEST_ASSERT_TRUE(doc["time"]["mono_start_us"].is<const char *>());
  TEST_ASSERT_EQUAL_INT(5000, doc["acquisition"]["publication_period_ms"].as<int>());
  // One coherent bus read: the five words of ONE frame, its identity, its
  // source and the profile that decoded it.
  TEST_ASSERT_EQUAL_STRING("phec_modbus_rtu", doc["acquisition"]["source"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("118", doc["acquisition"]["sample_sequence"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("online", doc["acquisition"]["link_state"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("k1", doc["acquisition"]["electrode_profile"].as<const char *>());
  TEST_ASSERT_EQUAL_INT(5, doc["acquisition"]["raw_registers"].size());
  TEST_ASSERT_EQUAL_INT(0x04D2, doc["acquisition"]["raw_registers"][1].as<int>());
  TEST_ASSERT_EQUAL_INT(3, doc["acquisition"]["max_input_age_ms"].as<int>() / 1000);
  // The golden reply: pH 6.86, 1.234 mS/cm, 25.5 degC, 617 ppm, 802 ppm.
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"ph\":{\"value\":6.860,\"unit\":\"pH\""));
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"ec_ms_cm\":{\"value\":1.23400,\"unit\":\"mS/cm\""));
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"us_cm\":1234.00"));
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"temperature_c\":{\"value\":25.50"));
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"tds_ppm\":{\"value\":617.00"));
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"salinity_ppm\":{\"value\":802.00"));
  // The control median is reported beside the measured value, never instead.
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"control_value\":6.850"));
  TEST_ASSERT_EQUAL_STRING("sensor_reported_not_documented",
                           doc["measurements"]["ec_ms_cm"]["compensation"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("mS/cm", doc["measurements"]["ec_ms_cm"]["unit"].as<const char *>());
  TEST_ASSERT_TRUE(doc["measurements"]["ec"].isNull());  // never an ambiguous "ec" key
  TEST_ASSERT_TRUE(doc["measurements"]["ph"]["valid"].as<bool>());
  TEST_ASSERT_TRUE(doc["measurements"]["ph"]["raw_adc"].isNull());  // the analog fields are gone
  // Feedback is unavailable, not "off".
  TEST_ASSERT_TRUE(doc["actuators"]["pump-4"]["feedback"].isNull());
  // Only integers and fixed-point decimals are ever written.
  TEST_ASSERT_NULL(strstr(g_buf, ":nan"));
  TEST_ASSERT_NULL(strstr(g_buf, ":-nan"));
  TEST_ASSERT_NULL(strstr(g_buf, ":inf"));
  TEST_ASSERT_NULL(strstr(g_buf, ":-inf"));
  TEST_ASSERT_NULL(strstr(g_buf, "NaN"));
  TEST_ASSERT_NULL(strstr(g_buf, "Infinity"));
}

static void test_ph_only_ec_is_null_with_reason_not_zero(void) {
  SampleContextV1 ctx;
  fx::context(&ctx, true);
  SampleV1 s;
  fx::samplePhOnly(&s);
  sample(s, &ctx, g_buf);
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  JsonVariantConst ec = doc["measurements"]["ec_ms_cm"];
  TEST_ASSERT_TRUE(ec["value"].isNull());
  TEST_ASSERT_FALSE(ec["valid"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("electrode_profile_unconfirmed", ec["reason"].as<const char *>());
  TEST_ASSERT_TRUE(ec["decoded_value"].isNull());       // never interpreted under an assumed K
  TEST_ASSERT_EQUAL_INT(0x04D2, ec["raw"].as<int>());   // the raw word is kept
  TEST_ASSERT_EQUAL_STRING("electrode_profile_unconfirmed", ec["gate"].as<const char *>());
  TEST_ASSERT_TRUE(doc["measurements"]["tds_ppm"]["value"].isNull());
  TEST_ASSERT_TRUE(doc["measurements"]["ph"]["valid"].as<bool>());
  TEST_ASSERT_TRUE(doc["control"]["targets"]["ec_target_ms_cm"].isNull());
  TEST_ASSERT_EQUAL_STRING("loops", doc["control"]["mode"].as<const char *>());
}

static void test_stale_value_is_never_presented_as_fresh(void) {
  SampleContextV1 ctx;
  fx::context(&ctx, false);
  SampleV1 s;
  fx::samplePartialFailure(&s);
  sample(s, &ctx, g_buf);
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  JsonVariantConst ph = doc["measurements"]["ph"];
  TEST_ASSERT_FALSE(ph["valid"].as<bool>());
  TEST_ASSERT_TRUE(ph["value"].isNull());
  TEST_ASSERT_EQUAL_STRING("stale", ph["reason"].as<const char *>());
  TEST_ASSERT_EQUAL_INT(4061, ph["age_ms"].as<int>());
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"decoded_value\":6.860"));  // evidence kept beside the null
  // -5.0 degC decodes correctly but is outside the assembly's operating range.
  JsonVariantConst t = doc["measurements"]["temperature_c"];
  TEST_ASSERT_TRUE(t["value"].isNull());
  TEST_ASSERT_EQUAL_STRING("outside_operating_range", t["reason"].as<const char *>());
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"decoded_value\":-5.00"));
  TEST_ASSERT_EQUAL_INT(0xFFCE, t["raw"].as<int>());
  TEST_ASSERT_EQUAL_STRING("degraded", doc["acquisition"]["link_state"].as<const char *>());
  TEST_ASSERT_FALSE(doc["quality"]["sample_valid"].as<bool>());
  TEST_ASSERT_EQUAL_INT(3, doc["quality"]["errors"].size());
}

// Every PHEC electrode decodes into the same wire unit: mS/cm with five
// decimals keeps K = 0.1's 0.01 uS/cm, and K = 10 is never multiplied twice.
static void test_ec_profiles_decode_to_exact_ms_cm(void) {
  SampleContextV1 ctx;
  fx::context(&ctx, false);
  ctx.electrode = kElectrodeK0_1;
  SampleV1 s;
  fx::samplePhEcUnsynced(&s);
  uint16_t raw[5] = {686, 14650, 255, 7325, 9000};
  PhecMeasurement m;
  phecDecode(raw, kElectrodeK0_1, &m);
  sampleFromMeasurement(m, 6860, 147, 30, &s);
  sample(s, &ctx, g_buf);
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"ec_ms_cm\":{\"value\":0.14650"));
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"us_cm\":146.50"));
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"tds_ppm\":{\"value\":73.25"));
  raw[1] = 12850;
  phecDecode(raw, kElectrodeK10, &m);
  sampleFromMeasurement(m, 6860, 12850, 30, &s);
  ctx.electrode = kElectrodeK10;
  sample(s, &ctx, g_buf);
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"ec_ms_cm\":{\"value\":12.85000"));
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"electrode_profile\":\"k10\""));
}

static void test_sample_reports_all_eight_outputs_and_the_bottles(void) {
  SampleContextV1 ctx;
  fx::context(&ctx, false);
  SampleV1 s;
  fx::samplePhEcUnsynced(&s);
  s.outputs_commanded = kOutBitPump2 | kOutBitSpare | kOutBitLight2;
  RecordOrigin o;
  fx::origin(&o);
  fx::inventoryExample(&g_inv);
  g_inv.slots[2].remaining_ul = kUnsetU32;
  g_inv.slots[2].basis = kInvBasisUnknown;
  SampleLiveExtras x;
  fx::extras(&x, &g_inv);
  x.output_owner = kOwnerManual;
  x.output_generation = 12;
  x.schedules_suspended = 1;
  x.inventory_live.manual_running = 1u << 1;
  x.inventory_live.unsaved_ul[1] = 10000u;
  TEST_ASSERT_TRUE(sampleToJson(s, &ctx, o, &x, g_buf, sizeof(g_buf)) > 0);
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  JsonObjectConst a = doc["actuators"].as<JsonObjectConst>();
  TEST_ASSERT_EQUAL_INT(8, a.size());
  TEST_ASSERT_TRUE(a["pump-2"]["commanded_on"].as<bool>());
  TEST_ASSERT_FALSE(a["pump-1"]["commanded_on"].as<bool>());
  TEST_ASSERT_TRUE(a["spare-mosfet-0"]["commanded_on"].as<bool>());
  TEST_ASSERT_FALSE(a["spare-mosfet-0"]["connected"].as<bool>());
  TEST_ASSERT_TRUE(a["light-2"]["commanded_on"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("manual", doc["control"]["output_owner"].as<const char *>());
  TEST_ASSERT_EQUAL_INT(12, doc["control"]["output_generation"].as<int>());
  TEST_ASSERT_TRUE(doc["control"]["schedules_suspended"].as<bool>());
  JsonArrayConst bottles = doc["inventory"]["bottles"].as<JsonArrayConst>();
  TEST_ASSERT_EQUAL_INT(4, bottles.size());
  TEST_ASSERT_TRUE(bottles[2]["remaining_ml"].isNull());  // unknown, never zero
  TEST_ASSERT_EQUAL_STRING("unknown", bottles[2]["basis"].as<const char *>());
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"remaining_ml\":750.000"));  // 760 mL saved minus 10 mL running
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"saved_remaining_ml\":760.000"));
  TEST_ASSERT_TRUE(bottles[3]["uncertain"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("reset_during_run", bottles[3]["uncertainty"][0].as<const char *>());
  TEST_ASSERT_TRUE(bottles[3]["low"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("pump-4", bottles[3]["pump"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("ph_down", bottles[3]["role"].as<const char *>());
}

static void test_missing_context_and_extras_are_reported_as_null(void) {
  SampleV1 s;
  fx::samplePhEcUnsynced(&s);
  RecordOrigin o;
  fx::origin(&o);
  TEST_ASSERT_TRUE(sampleToJson(s, NULL, o, NULL, g_buf, sizeof(g_buf)) > 0);
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  TEST_ASSERT_TRUE(doc["config_revision"].isNull());
  TEST_ASSERT_TRUE(doc["revisions"].isNull());
  TEST_ASSERT_TRUE(doc["batch_id"].isNull());
  TEST_ASSERT_TRUE(doc["control"]["targets"].isNull());
  TEST_ASSERT_TRUE(doc["control"]["output_owner"].isNull());
  TEST_ASSERT_TRUE(doc["inventory"].isNull());
  TEST_ASSERT_TRUE(doc["acquisition"]["electrode_profile"].isNull());
  // Without the freshness limit, validity cannot be asserted.
  TEST_ASSERT_FALSE(doc["measurements"]["ph"]["valid"].as<bool>());
}

static void test_sample_size_bound_with_every_field_maximal(void) {
  SampleContextV1 ctx;
  fx::context(&ctx, false);
  memset(ctx.batch_id, 'b', sizeof(ctx.batch_id) - 1);
  memset(ctx.time_source, 't', sizeof(ctx.time_source) - 1);
  SampleV1 s;
  fx::sampleSyncedDosing(&s);
  s.inhibitions = 0x3FFFFFFFu;
  s.alarms = 0x001FFFFFu;
  s.error_count = 4;
  s.errors[0] = kSErrPhUnavailable;
  s.errors[1] = kSErrEcUnavailable;
  s.errors[2] = kSErrPhStale;
  s.errors[3] = kSErrTemperatureInvalid;
  s.sample_seq = 4294967295u;
  s.record_seq = 18446744073709551615ull;
  s.time.mono_us = 18446744073709000000ull;
  s.hold_reason = kHoldManualIntervention;
  s.outputs_commanded = 0xFF;
  fx::inventoryExample(&g_inv);
  for (int i = 0; i < kBottleCount; ++i) {
    BottleSlot &b = g_inv.slots[i];
    memset(b.label, 'x', sizeof(b.label) - 1);
    b.label[sizeof(b.label) - 1] = '\0';
    b.capacity_ul = 100000000u;
    b.remaining_ul = 99999999u;
    b.low_ul = 99999999u;
    b.basis = kInvBasisEstimated;
    b.uncertainty = 0x3F;
    b.run = kRunAction;
    b.revision = 65535;
    b.updated_utc_ms = 1789199000000ll;
  }
  RecordOrigin o;
  fx::origin(&o);
  SampleLiveExtras x;
  fx::extras(&x, &g_inv);
  x.output_generation = 4294967295u;
  const size_t n = sampleToJson(s, &ctx, o, &x, g_buf, sizeof(g_buf));
  printf("  [measured] worst-case sample JSON = %u bytes (bound %d)\n", (unsigned)n, kMaxSampleJson);
  TEST_ASSERT_TRUE_MESSAGE(n > 0, "worst-case sample exceeds kMaxSampleJson");
  TEST_ASSERT_TRUE(n + 512 <= (size_t)kMaxSampleJson);
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
}

static void test_serializer_refuses_to_truncate(void) {
  SampleContextV1 ctx;
  fx::context(&ctx, false);
  SampleV1 s;
  fx::samplePhEcUnsynced(&s);
  RecordOrigin o;
  fx::origin(&o);
  char small[256];
  TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)sampleToJson(s, &ctx, o, NULL, small, sizeof(small)));
}

// ===========================================================================
//  Events
// ===========================================================================
static void test_event_wire_bytes_are_frozen_and_distinguish_estimates(void) {
  RecordOrigin o;
  fx::origin(&o);
  EngineEvent e;
  fx::eventActionEnded(&e, false);
  const size_t n = engineEventToJson(e, 60, fx::eventTimeSynced(907004000ull, 1789200002004ll), o, 7,
                                     "192.168.1.50", g_buf, sizeof(g_buf));
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_EQUAL_STRING(kGoldenEventActionEnded, g_buf);
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  JsonVariantConst a = doc["action_ended"];
  TEST_ASSERT_EQUAL_STRING("58", a["action_id"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("pump-4", a["actuator_instance"].as<const char *>());
  TEST_ASSERT_TRUE(a["measured_feedback"].isNull());
  TEST_ASSERT_EQUAL_STRING("software_timer_estimate_not_measured_flow", a["delivery_basis"].as<const char *>());
  TEST_ASSERT_EQUAL_INT(2000, a["commanded_runtime_ms"].as<int>());
  TEST_ASSERT_EQUAL_INT(2004, a["elapsed_on_ms"].as<int>());
}

static void test_interrupted_event_keeps_full_reservation(void) {
  RecordOrigin o;
  fx::origin(&o);
  EngineEvent e;
  fx::eventActionEnded(&e, true);
  engineEventToJson(e, 61, fx::eventTimeUnsynced(907200000ull), o, 7, "", g_buf, sizeof(g_buf));
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  JsonVariantConst a = doc["action_ended"];
  TEST_ASSERT_EQUAL_STRING("interrupted", a["outcome"].as<const char *>());
  // Exact decimal text on the wire: estimate 1.2 mL, full 2 mL still reserved.
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"estimated_delivered_ml\":1.200"));
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"budget_reserved_ml\":2.000"));
  TEST_ASSERT_TRUE(doc["time"]["utc_ms"].isNull());
}

static void test_config_changed_never_contains_secrets(void) {
  ConfigBundle cfg;
  fx::config(&cfg, false);
  SecretConfig sec;
  secretDefaults(&sec);
  copyString(sec.wifi_password, sizeof(sec.wifi_password), "example-psk-not-real");
  copyString(sec.ota_password, sizeof(sec.ota_password), "example-ota-not-real");
  char obj[2048];
  JsonWriter w(obj, sizeof(obj));
  writeNetworkJson(w, cfg.network, secretPresence(sec));
  TEST_ASSERT_TRUE(w.ok());
  RecordOrigin o;
  fx::origin(&o);
  const size_t n = configChangedToJson(kObjNetwork, 2, 1, "req", "web_operator", obj, w.length(), 10,
                                       fx::eventTimeUnsynced(1000ull), o, 8, g_buf, sizeof(g_buf));
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_NULL(strstr(g_buf, "example-psk-not-real"));
  TEST_ASSERT_NULL(strstr(g_buf, "example-ota-not-real"));
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  TEST_ASSERT_TRUE(doc["config_changed"]["effective"]["wifi_password_set"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("live_only", doc["config_changed"]["effective"]["delivery_mode"].as<const char *>());
}

static void test_every_engine_event_type_serializes(void) {
  RecordOrigin o;
  fx::origin(&o);
  static const uint16_t types[] = {
      kEvBatchCreated,      kEvBatchEnded,        kEvBaselineComplete,  kEvStartupComplete,   kEvModeChanged,
      kEvActionIntent,      kEvActionStarted,     kEvActionEnded,       kEvActionRefused,     kEvActionReconciled,
      kEvHoldEntered,       kEvHoldCleared,       kEvPaused,            kEvResumed,           kEvRecoveryHold,
      kEvAlarmRaised,       kEvAlarmCleared,      kEvAlarmAcknowledged, kEvBudgetHold,        kEvSensorFault,
      kEvSensorRecovered,   kEvWaterTopUp,        kEvVolumeConfirmed,   kEvScheduleSkipped,   kEvResponseCheck,
      kEvOperatorStop,      kEvManualModeEntered, kEvManualModeExited,  kEvManualOutput,      kEvAllOutputsOff,
      kEvSchedulesSuspended, kEvSchedulesResumed, kEvInventoryChanged,  kEvInventoryUncertain};
  for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
    EngineEvent e;
    fx::eventActionEnded(&e, false);
    e.type = types[i];
    const size_t n = engineEventToJson(e, 1 + i, fx::eventTimeUnsynced(1000ull), o, 7, "", g_buf, sizeof(g_buf));
    TEST_ASSERT_TRUE_MESSAGE(n > 0, eventTypeName(types[i]));
    JsonDocument doc;
    TEST_ASSERT_FALSE_MESSAGE((bool)deserializeJson(doc, g_buf), eventTypeName(types[i]));
    TEST_ASSERT_EQUAL_STRING(eventTypeName(types[i]), doc["kind"].as<const char *>());
    TEST_ASSERT_FALSE(doc[eventTypeName(types[i])].isNull());
  }
}

static void test_manual_and_inventory_events_are_explicit(void) {
  RecordOrigin o;
  fx::origin(&o);
  EngineEvent e;
  engineEventClear(&e);
  e.type = kEvManualOutput;
  e.mode = kModeManual;
  e.phase = kPhaseIdle;
  e.prior_phase = kPhaseIdle;
  e.u1 = kOutSpare;
  e.u2 = 1;
  e.v1 = 4;
  e.elapsed_ms = kUnsetU32;
  copyString(e.code, sizeof(e.code), "operator_toggle");
  TEST_ASSERT_TRUE(engineEventToJson(e, 5, fx::eventTimeUnsynced(1000ull), o, 7, "", g_buf, sizeof(g_buf)) > 0);
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  JsonVariantConst m = doc["manual_output_changed"];
  TEST_ASSERT_EQUAL_STRING("spare-mosfet-0", m["actuator_instance"].as<const char *>());
  TEST_ASSERT_TRUE(m["commanded_on"].as<bool>());
  TEST_ASSERT_EQUAL_INT(4, m["output_generation"].as<int>());
  TEST_ASSERT_TRUE(m["latched_on_ms"].isNull());
  TEST_ASSERT_TRUE(m["measured_feedback"].isNull());
  TEST_ASSERT_EQUAL_STRING("manual", doc["control"]["mode"].as<const char *>());

  engineEventClear(&e);
  e.type = kEvInventoryChanged;
  e.u1 = 1;
  e.u2 = kInvReplace;
  e.pump = 1;
  e.estimated_ul = kUnsetU32;
  e.reserved_ul = kUnsetU32;
  e.requested_ul = kUnsetU32;
  e.v1 = 4;
  TEST_ASSERT_TRUE(engineEventToJson(e, 6, fx::eventTimeUnsynced(2000ull), o, 7, "", g_buf, sizeof(g_buf)) > 0);
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  JsonVariantConst inv = doc["inventory_changed"];
  TEST_ASSERT_EQUAL_STRING("bottle-2", inv["bottle"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("replace", inv["action"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("pump-2", inv["pump"].as<const char *>());
  TEST_ASSERT_TRUE(inv["remaining_ml"].isNull());  // unknown stays null, never 0

  engineEventClear(&e);
  e.type = kEvInventoryUncertain;
  e.u1 = 3;
  e.pump = 3;
  e.estimated_ul = 61000;
  e.bits = kInvUncResetDuringRun | kInvUncRateUnknown;
  TEST_ASSERT_TRUE(engineEventToJson(e, 7, fx::eventTimeUnsynced(3000ull), o, 7, "", g_buf, sizeof(g_buf)) > 0);
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  TEST_ASSERT_EQUAL_INT(2, doc["inventory_uncertain"]["uncertainty"].size());
  TEST_ASSERT_NOT_NULL(strstr(g_buf, "\"remaining_ml\":61.000"));

  engineEventClear(&e);
  e.type = kEvOperatorStop;
  e.u1 = 1;
  TEST_ASSERT_TRUE(engineEventToJson(e, 8, fx::eventTimeUnsynced(4000ull), o, 7, "", g_buf, sizeof(g_buf)) > 0);
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, g_buf));
  TEST_ASSERT_EQUAL_STRING("all_outputs", doc["operator_stop"]["scope"].as<const char *>());
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_sample_wire_bytes_are_frozen);
  RUN_TEST(test_unsynced_sample_keeps_null_utc_and_string_counters);
  RUN_TEST(test_ph_only_ec_is_null_with_reason_not_zero);
  RUN_TEST(test_stale_value_is_never_presented_as_fresh);
  RUN_TEST(test_ec_profiles_decode_to_exact_ms_cm);
  RUN_TEST(test_sample_reports_all_eight_outputs_and_the_bottles);
  RUN_TEST(test_missing_context_and_extras_are_reported_as_null);
  RUN_TEST(test_sample_size_bound_with_every_field_maximal);
  RUN_TEST(test_serializer_refuses_to_truncate);
  RUN_TEST(test_event_wire_bytes_are_frozen_and_distinguish_estimates);
  RUN_TEST(test_interrupted_event_keeps_full_reservation);
  RUN_TEST(test_config_changed_never_contains_secrets);
  RUN_TEST(test_every_engine_event_type_serializes);
  RUN_TEST(test_manual_and_inventory_events_are_explicit);
  return UNITY_END();
}
