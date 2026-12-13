// Host tests for the local-interface support logic: request idempotency,
// rate limiting, login lockout and the simulation plant model's
// direction/determinism.
//
// (The node no longer keeps a measurement history: graphs accumulate in the
// browser, see tools/web_tests.)

#include <unity.h>

#include <cstdio>
#include <cstring>

#include "hc_requests.h"
#include "hc_sim.h"

using namespace hc;

void setUp(void) {}
void tearDown(void) {}

// ===========================================================================
// Arreter is accepted with a current, stale or missing revision; every other
// command needs the current one -- missing is a malformed request, stale a
// decision taken on a state that has changed.
static void test_control_revision_rule(void) {
  const uint32_t current = 41;
  TEST_ASSERT_EQUAL_UINT8(kCtlRevOk, checkControlRevision(true, true, current, current));
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kCtlRevOk, checkControlRevision(true, true, 7, current), "a stale Arreter was refused");
  TEST_ASSERT_EQUAL_UINT8_MESSAGE(kCtlRevOk, checkControlRevision(true, false, 0, current),
                                  "an Arreter without a revision was refused");
  TEST_ASSERT_EQUAL_UINT8(kCtlRevOk, checkControlRevision(false, true, current, current));
  TEST_ASSERT_EQUAL_UINT8(kCtlRevStale, checkControlRevision(false, true, current - 1, current));
  TEST_ASSERT_EQUAL_UINT8(kCtlRevStale, checkControlRevision(false, true, current + 1, current));
  TEST_ASSERT_EQUAL_UINT8(kCtlRevMissing, checkControlRevision(false, false, 0, current));
  TEST_ASSERT_EQUAL_STRING("stale_control_revision", controlRevisionCheckCode(kCtlRevStale));
  TEST_ASSERT_EQUAL_STRING("expected_control_revision_required", controlRevisionCheckCode(kCtlRevMissing));
  TEST_ASSERT_NULL(controlRevisionCheckCode(kCtlRevOk));
}

static void test_request_cache_idempotency_and_conflict(void) {
  static RequestCache cache;
  cache.reset();
  RequestRecord r;
  TEST_ASSERT_EQUAL_UINT8(kReqInvalidId, cache.begin("short", 1, 0, &r));
  TEST_ASSERT_EQUAL_UINT8(kReqInvalidId, cache.begin("has space in id", 1, 0, &r));
  const char *id = "6f1c2a9e-4b0d-4e8a-9c1b-2f5a7d3e8b10";
  TEST_ASSERT_EQUAL_UINT8(kReqNew, cache.begin(id, 42, 1000, &r));
  TEST_ASSERT_EQUAL_UINT8(kReqPending, cache.begin(id, 42, 1100, &r));
  TEST_ASSERT_EQUAL_UINT8(kReqConflict, cache.begin(id, 43, 1100, &r));
  TEST_ASSERT_TRUE(cache.complete(id, 42, 200, "{\"ok\":true}", 1200));
  TEST_ASSERT_EQUAL_UINT8(kReqDone, cache.begin(id, 42, 5000, &r));
  TEST_ASSERT_EQUAL_UINT16(200, r.http_status);
  TEST_ASSERT_EQUAL_STRING("{\"ok\":true}", r.result);
  TEST_ASSERT_FALSE(cache.complete(id, 99, 200, "x", 1300));  // wrong content never overwrites
}

static void test_request_cache_evicts_only_old_completed_entries(void) {
  static RequestCache cache;
  cache.reset();
  char id[40];
  for (int i = 0; i < RequestCache::kEntries; ++i) {
    snprintf(id, sizeof(id), "request-%04d", i);
    TEST_ASSERT_EQUAL_UINT8(kReqNew, cache.begin(id, (uint64_t)i, 0, NULL));
  }
  TEST_ASSERT_EQUAL_UINT8(kReqBusy, cache.begin("request-new-1", 1, 1000, NULL));
  snprintf(id, sizeof(id), "request-%04d", 3);
  TEST_ASSERT_TRUE(cache.complete(id, 3, 200, "{}", 1000));
  TEST_ASSERT_EQUAL_UINT8(kReqBusy, cache.begin("request-new-1", 1, 30000, NULL));  // too recent
  TEST_ASSERT_EQUAL_UINT8(kReqNew, cache.begin("request-new-1", 1, 1000 + RequestCache::kMinRetentionMs, NULL));
  RequestRecord r;
  TEST_ASSERT_FALSE(cache.lookup(id, &r));
  printf("  [measured] RequestCache RAM = %u bytes (%d entries)\n", (unsigned)sizeof(RequestCache),
         (int)RequestCache::kEntries);
}

static void test_rate_limiter_and_login_guard(void) {
  RateLimiter rl(3, 60);  // burst 3, one per second
  TEST_ASSERT_TRUE(rl.allow(0));
  TEST_ASSERT_TRUE(rl.allow(0));
  TEST_ASSERT_TRUE(rl.allow(0));
  TEST_ASSERT_FALSE(rl.allow(10));
  TEST_ASSERT_TRUE(rl.allow(1100));
  TEST_ASSERT_FALSE(rl.allow(1200));

  LoginGuard g;
  uint32_t remaining = 0;
  g.failure(0);
  g.failure(0);
  TEST_ASSERT_FALSE(g.locked(0, &remaining));
  g.failure(1000);
  TEST_ASSERT_TRUE(g.locked(1000, &remaining));
  TEST_ASSERT_EQUAL_UINT32(30u, remaining);
  TEST_ASSERT_FALSE(g.locked(31000, &remaining));
  g.failure(31000);
  TEST_ASSERT_TRUE(g.locked(31000, &remaining));
  TEST_ASSERT_EQUAL_UINT32(60u, remaining);
  g.success();
  TEST_ASSERT_FALSE(g.locked(31001, &remaining));
}

// ===========================================================================
static void test_sim_responds_in_the_configured_directions_with_lag(void) {
  PlantSim sim;
  PlantSim::Params p = PlantSim::defaults();
  p.ph_noise_mph = 0;
  p.ec_noise_uscm = 0;
  p.ph_drift_mph_per_h = 0;
  p.ec_drift_uscm_per_h = 0;
  sim.begin(p, 7, 0);
  const int32_t ph0 = sim.truePh();
  sim.addDelivery(kRolePhDown, 2000, 40000, 0);  // 2 mL into 40 L
  sim.advance(10000);
  const int32_t early = sim.truePh();
  sim.advance(900000);
  const int32_t settled = sim.truePh();
  TEST_ASSERT_TRUE(early < ph0);
  TEST_ASSERT_TRUE(settled < early);                 // still mixing at 10 s
  TEST_ASSERT_INT32_WITHIN(2, ph0 - 100, settled);  // -2 pH per mL/L x 0.05 mL/L
  const int32_t ec0 = sim.trueEc();
  sim.addDelivery(kRoleNutrientA, 40000, 40000, 900000);
  sim.advance(2000000);
  TEST_ASSERT_INT32_WITHIN(2, ec0 + 600, sim.trueEc());
}

static void test_sim_is_deterministic_for_a_seed(void) {
  PlantSim a, b;
  a.begin(PlantSim::defaults(), 1234, 0);
  b.begin(PlantSim::defaults(), 1234, 0);
  for (int i = 1; i <= 50; ++i) {
    a.advance((uint64_t)i * 1000);
    b.advance((uint64_t)i * 1000);
    TEST_ASSERT_EQUAL_INT32(a.readPh(), b.readPh());
    TEST_ASSERT_EQUAL_INT32(a.readEc(), b.readEc());
  }
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_control_revision_rule);
  RUN_TEST(test_request_cache_idempotency_and_conflict);
  RUN_TEST(test_request_cache_evicts_only_old_completed_entries);
  RUN_TEST(test_rate_limiter_and_login_guard);
  RUN_TEST(test_sim_responds_in_the_configured_directions_with_lag);
  RUN_TEST(test_sim_is_deterministic_for_a_seed);
  return UNITY_END();
}
