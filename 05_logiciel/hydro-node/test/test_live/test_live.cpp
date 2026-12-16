// Host tests for the live-only delivery profile: validation of the PC
// collector's readiness heartbeat, readiness that is never inferred from a
// broker connection, the freshness rule for samples and the /meta, /availability
// and /health documents.

#include <unity.h>

#include <cstdio>
#include <cstring>

#include <ArduinoJson.h>

#include "../support/hc_fixtures.h"
#include "hc_engine.h"
#include "hc_live.h"
#include "hc_outputs.h"

using namespace hc;

void setUp(void) {}
void tearDown(void) {}

// Same bytes as docs/schemas/fixtures/collector/valid/*.json.
static const char kReady[] =
    "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"localt-pc-collector\","
    "\"status\":\"ready\",\"database_ready\":true,\"heartbeat_seq\":\"118\",\"heartbeat_period_ms\":5000,"
    "\"accepted_payload_schemas\":[\"localt.hydroponics.v1\"]}";
static const char kNotReady[] =
    "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"localt-pc-collector\","
    "\"status\":\"not_ready\",\"database_ready\":false,\"heartbeat_seq\":\"119\",\"heartbeat_period_ms\":5000,"
    "\"accepted_payload_schemas\":[\"localt.hydroponics.v1\"]}";

static uint8_t parse(const char *json, CollectorStatusMsg *m) { return parseCollectorStatus(json, strlen(json), m); }

static void test_ready_and_not_ready_heartbeats_parse(void) {
  CollectorStatusMsg m;
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseOk, parse(kReady, &m));
  TEST_ASSERT_EQUAL_UINT8(1, m.ready);
  TEST_ASSERT_EQUAL_STRING("localt-pc-collector", m.collector_id);
  TEST_ASSERT_EQUAL_UINT32(5000, m.heartbeat_period_ms);
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseOk, parse(kNotReady, &m));
  TEST_ASSERT_EQUAL_UINT8(0, m.ready);
  TEST_ASSERT_EQUAL_UINT8(0, m.database_ready);
  // Only the required fields: optional ones take their neutral meaning.
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseOk,
                          parse("{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"pc\","
                                "\"status\":\"ready\"}",
                                &m));
  TEST_ASSERT_EQUAL_UINT8(1, m.ready);
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, m.heartbeat_period_ms);
  // A collector that is stopping is not ready.
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseOk,
                          parse("{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"pc\","
                                "\"status\":\"stopping\"}",
                                &m));
  TEST_ASSERT_EQUAL_UINT8(0, m.ready);
}

static void test_invalid_heartbeats_are_refused(void) {
  CollectorStatusMsg m;
  const char *bad_field[] = {
      "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"pc\",\"status\":\"probably\"}",
      "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"pc\",\"status\":\"ready\","
      "\"heartbeat_period_ms\":\"5000\"}",
      "{\"schema_version\":1,\"kind\":\"collector_status\",\"status\":\"ready\"}",
      "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"\",\"status\":\"ready\"}",
      "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"pc\",\"status\":\"ready\","
      "\"database_ready\":\"yes\"}",
      "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"pc\",\"status\":\"ready\","
      "\"heartbeat_seq\":118}",
      "{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"pc\",\"status\":\"ready\","
      "\"accepted_payload_schemas\":\"localt.hydroponics.v1\"}",
  };
  for (size_t i = 0; i < sizeof(bad_field) / sizeof(bad_field[0]); ++i) {
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(kCollectorParseBadField, parse(bad_field[i], &m), bad_field[i]);
  }
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseWrongKind,
                          parse("{\"schema_version\":1,\"kind\":\"ack\",\"collector_id\":\"pc\",\"status\":\"ready\"}", &m));
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseWrongSchema,
                          parse("{\"schema_version\":2,\"kind\":\"collector_status\",\"collector_id\":\"pc\","
                                "\"status\":\"ready\"}",
                                &m));
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseInvalidJson, parse("ready", &m));
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseInvalidJson, parse("[1,2]", &m));
  char big[kCollectorStatusMaxJson + 64];
  memset(big, ' ', sizeof(big) - 1);
  big[sizeof(big) - 1] = '\0';
  memcpy(big, kReady, strlen(kReady));
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseTooLarge, parse(big, &m));
}

static void test_a_collector_that_does_not_accept_this_profile_is_not_ready(void) {
  CollectorStatusMsg m;
  TEST_ASSERT_EQUAL_UINT8(kCollectorParseOk,
                          parse("{\"schema_version\":1,\"kind\":\"collector_status\",\"collector_id\":\"pc\","
                                "\"status\":\"ready\",\"accepted_payload_schemas\":[\"localt.environment.v1\"]}",
                                &m));
  TEST_ASSERT_EQUAL_UINT8(0, m.accepts_profile);
  TEST_ASSERT_EQUAL_UINT8(0, m.ready);
}

static void test_readiness_needs_a_fresh_heartbeat_after_each_connection(void) {
  CollectorTracker t;
  CollectorStatusMsg ready, not_ready;
  parse(kReady, &ready);
  parse(kNotReady, &not_ready);
  TEST_ASSERT_EQUAL_UINT8(kCollectorUnknown, t.state(true, false, 0));
  // Connected to the broker, but no heartbeat: never reported as saving data.
  TEST_ASSERT_EQUAL_UINT8(kCollectorUnknown, t.state(true, true, 500));
  TEST_ASSERT_EQUAL_UINT32(kUnsetU32, t.ageMs(500));
  t.onHeartbeat(ready, 1000);
  TEST_ASSERT_EQUAL_UINT8(kCollectorReady, t.state(true, true, 1000));
  TEST_ASSERT_EQUAL_UINT32(5000, t.ageMs(6000));
  TEST_ASSERT_EQUAL_UINT8(kCollectorReady, t.state(true, true, 1000 + kCollectorStaleMs));
  TEST_ASSERT_EQUAL_UINT8(kCollectorStale, t.state(true, true, 1001 + kCollectorStaleMs));
  t.onHeartbeat(not_ready, 17000);
  TEST_ASSERT_EQUAL_UINT8(kCollectorNotReady, t.state(true, true, 17000));
  t.onHeartbeat(ready, 18000);
  TEST_ASSERT_EQUAL_UINT8(kCollectorReady, t.state(true, true, 18000));
  // A lost connection is unknown at once, and stays unknown after reconnecting
  // until the next heartbeat.
  TEST_ASSERT_EQUAL_UINT8(kCollectorUnknown, t.state(true, false, 18001));
  t.reset();
  TEST_ASSERT_EQUAL_UINT8(kCollectorUnknown, t.state(true, true, 18002));
  TEST_ASSERT_EQUAL_STRING("", t.collectorId());
  t.onHeartbeat(ready, 20000);
  TEST_ASSERT_EQUAL_UINT8(kCollectorLoggingDisabled, t.state(false, true, 20000));
  // A clock that runs backwards is never counted as fresh.
  TEST_ASSERT_EQUAL_UINT8(kCollectorStale, t.state(true, true, 19999));
}

static void test_samples_are_published_fresh_or_discarded(void) {
  TEST_ASSERT_TRUE(livePublishFresh(1000, 1000, 2000));
  TEST_ASSERT_TRUE(livePublishFresh(1000, 3000, 2000));
  TEST_ASSERT_FALSE(livePublishFresh(1000, 3001, 2000));
  TEST_ASSERT_FALSE(livePublishFresh(1000, 999, 2000));
}

static void test_meta_declares_the_live_only_contract(void) {
  RecordOrigin o;
  fx::origin(&o);
  static ConfigBundle cfg;
  fx::config(&cfg, false);
  BootInfo b;
  memset(&b, 0, sizeof(b));
  b.boot_seq = 7;
  b.reset_reason_name = "brownout";
  b.ledger_available = 1;
  b.bottles_uncertain = 1u << 1;
  b.manual_mode = 1;
  const uint8_t gpios[8] = {4, 2, 15, 16, 25, 26, 27, 17};
  LiveMetaInfo m;
  memset(&m, 0, sizeof(m));
  m.origin = &o;
  m.cfg = &cfg;
  m.boot = &b;
  m.output_gpios = gpios;
  m.hostname = "hydro-node";
  m.ip = "192.168.1.60";
  m.hardware_profile = "esp32dev-hydro-node-v1";
  m.partition_layout = "hydro_4mb_v1";
  m.topic_records = "localt/v1/nodes/lt-a1b2c3d4e5f6/records";
  m.topic_availability = "localt/v1/nodes/lt-a1b2c3d4e5f6/availability";
  m.topic_meta = "localt/v1/nodes/lt-a1b2c3d4e5f6/meta";
  m.topic_health = "localt/v1/nodes/lt-a1b2c3d4e5f6/health";
  m.uptime_s = 42;
  static char buf[4096];
  const size_t n = liveMetaToJson(m, buf, sizeof(buf));
  printf("  [measured] /meta = %u bytes\n", (unsigned)n);
  TEST_ASSERT_TRUE(n > 0);
  JsonDocument doc;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, buf, n));
  TEST_ASSERT_EQUAL_STRING("live_only", doc["delivery_mode"].as<const char *>());
  TEST_ASSERT_EQUAL_INT(0, doc["delivery"]["records_qos"].as<int>());
  TEST_ASSERT_FALSE(doc["delivery"]["records_retained"].as<bool>());
  TEST_ASSERT_FALSE(doc["delivery"]["application_ack"].as<bool>());
  TEST_ASSERT_FALSE(doc["delivery"]["reconnect_replay"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("none", doc["delivery"]["node_backlog"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("localt/v1/collector/status", doc["topics"]["collector_status"].as<const char *>());
  TEST_ASSERT_TRUE(doc["topics"]["ack"].isNull());
  TEST_ASSERT_NULL(strstr(buf, "/ack"));
  TEST_ASSERT_NULL(strstr(buf, "password"));
  TEST_ASSERT_FALSE(doc["capabilities"]["node_history"].as<bool>());
  JsonArrayConst acts = doc["actuator_instances"].as<JsonArrayConst>();
  TEST_ASSERT_EQUAL_INT(8, acts.size());
  TEST_ASSERT_EQUAL_STRING("spare-mosfet-0", acts[7]["instance"].as<const char *>());
  TEST_ASSERT_FALSE(acts[7]["connected"].as<bool>());
  TEST_ASSERT_EQUAL_INT(17, acts[7]["gpio"].as<int>());
  TEST_ASSERT_TRUE(acts[7]["role"].isNull());  // never a fifth bottle channel
  TEST_ASSERT_EQUAL_INT(4, acts[0]["gpio"].as<int>());
  TEST_ASSERT_FALSE(acts[0]["role"].isNull());
  // Both light relays are wired by default (hydro-node)...
  TEST_ASSERT_EQUAL_STRING("light-1", acts[5]["instance"].as<const char *>());
  TEST_ASSERT_TRUE(acts[5]["connected"].as<bool>());
  TEST_ASSERT_TRUE(acts[6]["connected"].as<bool>());
  // ...and a machine without them (hydro-node2) advertises both as unwired.
  cfg.schedule.light1.unwired = 1;
  cfg.schedule.light2.unwired = 1;
  static char buf_unwired[4096];
  const size_t n_unwired = liveMetaToJson(m, buf_unwired, sizeof(buf_unwired));
  JsonDocument doc_unwired;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc_unwired, buf_unwired, n_unwired));
  TEST_ASSERT_FALSE(doc_unwired["actuator_instances"][5]["connected"].as<bool>());
  TEST_ASSERT_FALSE(doc_unwired["actuator_instances"][6]["connected"].as<bool>());
  TEST_ASSERT_TRUE(doc_unwired["actuator_instances"][4]["connected"].as<bool>());  // circulation, R1
  cfg.schedule.light1.unwired = 0;
  cfg.schedule.light2.unwired = 0;
  TEST_ASSERT_EQUAL_STRING("bottle-2", doc["boot"]["bottles_uncertain_at_boot"][0].as<const char *>());
  // Outputs always start OFF; the stored light schedules are evaluated again
  // only once local time is reliable, and no transition is replayed.
  TEST_ASSERT_EQUAL_STRING("all_off_schedules_evaluated_when_time_is_reliable",
                           doc["boot"]["outputs_at_boot"].as<const char *>());
  TEST_ASSERT_TRUE(doc["capabilities"]["independent_ec_ph_loops"].as<bool>());
  TEST_ASSERT_TRUE(doc["capabilities"]["ec_recipe_phases"].as<bool>());
  TEST_ASSERT_TRUE(doc["capabilities"]["operator_finite_doses"].as<bool>());
  TEST_ASSERT_TRUE(doc["capabilities"]["manual_mode"].isNull());
  TEST_ASSERT_NULL(strstr(buf, "journal"));
  // Without a name (older firmware, the fixtures) the keys are simply absent.
  TEST_ASSERT_TRUE(doc["machine_name"].isNull());
  TEST_ASSERT_FALSE(doc["machine_name"].is<const char *>());
  char small[512];
  TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)liveMetaToJson(m, small, sizeof(small)));
  // Format 10: the machine's name labels the node, node_id still identifies it;
  // an empty location is published as null.
  m.machine_name = "Hydro-node 2";
  m.location = "";
  const size_t n2 = liveMetaToJson(m, buf, sizeof(buf));
  TEST_ASSERT_TRUE(n2 > 0);
  JsonDocument doc2;
  TEST_ASSERT_FALSE((bool)deserializeJson(doc2, buf, n2));
  TEST_ASSERT_EQUAL_STRING("Hydro-node 2", doc2["machine_name"].as<const char *>());
  TEST_ASSERT_NOT_NULL(strstr(buf, "\"location\":null"));
  TEST_ASSERT_EQUAL_STRING(doc["node_id"].as<const char *>(), doc2["node_id"].as<const char *>());
}

static void test_availability_last_will_and_health_documents(void) {
  RecordOrigin o;
  fx::origin(&o);
  static char buf[kMaxRecordJson + 1];
  JsonDocument doc;

  size_t n = liveAvailabilityToJson(o, "online", 42, buf, sizeof(buf));
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, buf, n));
  TEST_ASSERT_EQUAL_STRING("online", doc["state"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("live_only", doc["delivery_mode"].as<const char *>());
  TEST_ASSERT_EQUAL_UINT32(42, doc["uptime_s"].as<uint32_t>());
  TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)liveAvailabilityToJson(o, NULL, 42, buf, sizeof(buf)));

  char will[200];  // size of the MQTT task's last-will buffer
  n = liveLastWillToJson(o, will, sizeof(will));
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, will, n));
  TEST_ASSERT_EQUAL_STRING("offline", doc["state"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("last_will", doc["reason"].as<const char *>());

  EngineStatus st;
  memset(&st, 0, sizeof(st));
  st.mode = kModePhEcAuto;
  st.phase = kPhaseMaintenance;
  st.action_state = kActReady;
  st.hold_reason = kHoldNone;
  st.batch_active = true;
  copyString(st.batch_id, sizeof(st.batch_id), "b3-12");
  st.inhibitions = kInhDecisionWait;
  LiveHealthInfo h;
  memset(&h, 0, sizeof(h));
  h.origin = &o;
  h.st = &st;
  h.now_us = 60000000ull;
  h.wifi = "connected";
  h.broker = "connected";
  h.ota = "ready";
  h.collector = kCollectorStale;
  h.clock = kTimeUnsynced;
  h.output_owner = kOwnerManual;
  h.schedules_suspended = true;
  h.collector_heartbeat_age_ms = kUnsetU32;
  h.max_input_age_ms = 10000;
  h.ph.quality = kQualOk;
  h.ph.control = 5830;
  h.ph.mono_us = 59950000ull;  // 50 ms old
  h.ec.quality = kQualOk;
  h.ec.control = 1520;
  h.ec.mono_us = 45000000ull;  // 15 s old: beyond the input age limit
  n = liveHealthToJson(h, buf, sizeof(buf));
  printf("  [measured] /health = %u bytes\n", (unsigned)n);
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_FALSE((bool)deserializeJson(doc, buf, n));
  TEST_ASSERT_EQUAL_STRING("health", doc["kind"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("live_only", doc["delivery_mode"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("no_recent_heartbeat", doc["state"]["collector"].as<const char *>());
  TEST_ASSERT_EQUAL_STRING("manual", doc["state"]["output_owner"].as<const char *>());
  TEST_ASSERT_TRUE(doc["state"]["schedules_suspended"].as<bool>());
  TEST_ASSERT_TRUE(doc["transport"]["collector_heartbeat_age_ms"].isNull());
  TEST_ASSERT_TRUE(doc["latest"]["ph"]["valid"].as<bool>());
  // A value older than the input age limit is never reported as current.
  TEST_ASSERT_FALSE(doc["latest"]["ec_ms_cm"]["valid"].as<bool>());
  TEST_ASSERT_EQUAL_UINT32(15000, doc["latest"]["ec_ms_cm"]["age_ms"].as<uint32_t>());
  TEST_ASSERT_EQUAL_STRING("b3-12", doc["control"]["batch_id"].as<const char *>());
  TEST_ASSERT_TRUE(doc["control"]["hold_reason"].isNull());
  TEST_ASSERT_EQUAL_INT(1, (int)doc["control"]["inhibitions"].size());
  TEST_ASSERT_NULL(strstr(buf, "journal"));
  TEST_ASSERT_NULL(strstr(buf, "pending_records"));
  h.wifi = NULL;
  TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)liveHealthToJson(h, buf, sizeof(buf)));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_ready_and_not_ready_heartbeats_parse);
  RUN_TEST(test_invalid_heartbeats_are_refused);
  RUN_TEST(test_a_collector_that_does_not_accept_this_profile_is_not_ready);
  RUN_TEST(test_readiness_needs_a_fresh_heartbeat_after_each_connection);
  RUN_TEST(test_samples_are_published_fresh_or_discarded);
  RUN_TEST(test_meta_declares_the_live_only_contract);
  RUN_TEST(test_availability_last_will_and_health_documents);
  return UNITY_END();
}
