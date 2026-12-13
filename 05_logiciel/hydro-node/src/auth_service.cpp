#include "auth_service.h"

#include <esp_random.h>
#include <esp_timer.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>

#include <cstdio>
#include <cstring>

#include "config_store.h"
#include "hc_requests.h"
#include "hc_util.h"

namespace auth {
namespace {

const uint32_t kIterations = 10000;
const uint64_t kIdleMs = 30ull * 60ull * 1000ull;
const uint64_t kAbsoluteMs = 12ull * 3600ull * 1000ull;
const int kSessions = 6;

struct Session {
  bool used;
  char token[kTokenChars + 1];
  uint64_t created_ms;
  uint64_t last_ms;
};

Session g_sessions[kSessions];
SemaphoreHandle_t g_mutex = NULL;
hc::LoginGuard g_guard;
hc::RateLimiter g_rate(5, 12);  // burst of 5 attempts, then one every 5 s
char g_setup_code[9] = {0};
bool g_provisioned = false;

inline uint64_t nowMs() { return (uint64_t)(esp_timer_get_time() / 1000); }

bool derive(const char *password, const uint8_t *salt, uint32_t iterations, uint8_t *out) {
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  bool ok = mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1) == 0 &&
            mbedtls_pkcs5_pbkdf2_hmac(&ctx, (const unsigned char *)password, strlen(password), salt, 16, iterations,
                                      32, out) == 0;
  mbedtls_md_free(&ctx);
  return ok;
}

bool constantTimeEqual(const uint8_t *a, const uint8_t *b, size_t n) {
  uint8_t diff = 0;
  for (size_t i = 0; i < n; ++i) diff |= (uint8_t)(a[i] ^ b[i]);
  return diff == 0;
}

bool acceptable(const char *pw) {
  const size_t n = strlen(pw);
  return n >= 10 && n <= 64 && hc::isPrintableAscii(pw);
}

bool storePassword(const char *password) {
  hc::SecretConfig s;
  g_config.getSecrets(&s);
  esp_fill_random(s.op_salt, sizeof(s.op_salt));
  const bool derived = derive(password, s.op_salt, kIterations, s.op_hash);
  s.op_iterations = derived ? kIterations : 0;
  const bool ok = derived && g_config.commitSecrets(s);
  memset(&s, 0, sizeof(s));
  if (ok) g_provisioned = true;
  return ok;
}

bool verify(const char *password) {
  hc::SecretConfig s;
  g_config.getSecrets(&s);
  uint8_t out[32];
  bool ok = s.op_iterations > 0 && derive(password, s.op_salt, s.op_iterations, out) &&
            constantTimeEqual(out, s.op_hash, sizeof(out));
  memset(out, 0, sizeof(out));
  memset(&s, 0, sizeof(s));
  return ok;
}

void newSession(char *token, size_t cap) {
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  char hex[kTokenChars + 1];
  hc::hexEncode(bytes, sizeof(bytes), hex);
  const uint64_t now = nowMs();
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  int slot = -1;
  for (int i = 0; i < kSessions; ++i) {
    if (!g_sessions[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    slot = 0;  // evict the least recently used session
    for (int i = 1; i < kSessions; ++i) {
      if (g_sessions[i].last_ms < g_sessions[slot].last_ms) slot = i;
    }
  }
  Session &s = g_sessions[slot];
  s.used = true;
  hc::copyString(s.token, sizeof(s.token), hex);
  s.created_ms = now;
  s.last_ms = now;
  xSemaphoreGive(g_mutex);
  hc::copyString(token, cap, hex);
}

Result gate(uint32_t *retry_s) {
  const uint64_t now = nowMs();
  if (g_guard.locked(now, retry_s)) return kLocked;
  if (!g_rate.allow(now)) {
    if (retry_s != NULL) *retry_s = 5;
    return kRateLimited;
  }
  return kOk;
}

}  // namespace

const char *resultName(Result r) {
  switch (r) {
  case kOk: return "ok";
  case kInvalid: return "invalid_credentials";
  case kLocked: return "temporarily_locked";
  case kNotProvisioned: return "operator_password_not_provisioned";
  case kAlreadyProvisioned: return "already_provisioned";
  case kBadSetupCode: return "invalid_setup_code";
  case kWeakPassword: return "password_must_be_10_to_64_printable_characters";
  case kStorageFailed: return "secret_storage_failed";
  case kRateLimited: return "rate_limited";
  default: return "unknown";
  }
}

void begin() {
  g_mutex = xSemaphoreCreateMutex();
  memset(g_sessions, 0, sizeof(g_sessions));
  g_provisioned = g_config.presence().operator_password;
  if (!g_provisioned) {
    snprintf(g_setup_code, sizeof(g_setup_code), "%08lu", (unsigned long)(esp_random() % 100000000ul));
  }
}

bool provisioned() { return g_provisioned; }

bool setupCode(char *out, size_t cap) {
  if (g_provisioned) return false;
  hc::copyString(out, cap, g_setup_code);
  return true;
}

Result setup(const char *code, const char *password, char *token, size_t cap, uint32_t *retry_s) {
  if (g_provisioned) return kAlreadyProvisioned;
  const Result g = gate(retry_s);
  if (g != kOk) return g;
  if (code == NULL || strlen(code) != 8 ||
      !constantTimeEqual((const uint8_t *)code, (const uint8_t *)g_setup_code, 8)) {
    g_guard.failure(nowMs());
    return kBadSetupCode;
  }
  if (password == NULL || !acceptable(password)) return kWeakPassword;
  if (!storePassword(password)) return kStorageFailed;
  g_guard.success();
  memset(g_setup_code, 0, sizeof(g_setup_code));
  newSession(token, cap);
  return kOk;
}

Result login(const char *password, char *token, size_t cap, uint32_t *retry_s) {
  if (!g_provisioned) return kNotProvisioned;
  const Result g = gate(retry_s);
  if (g != kOk) return g;
  if (password == NULL || !verify(password)) {
    g_guard.failure(nowMs());
    g_guard.locked(nowMs(), retry_s);
    return kInvalid;
  }
  g_guard.success();
  newSession(token, cap);
  return kOk;
}

Result change(const char *token, const char *current, const char *next) {
  if (!valid(token)) return kInvalid;
  uint32_t retry = 0;
  const Result g = gate(&retry);
  if (g != kOk) return g;
  if (current == NULL || !verify(current)) {
    g_guard.failure(nowMs());
    return kInvalid;
  }
  if (next == NULL || !acceptable(next)) return kWeakPassword;
  if (!storePassword(next)) return kStorageFailed;
  // Every other session ends with the old password.
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  for (int i = 0; i < kSessions; ++i) {
    if (g_sessions[i].used && strcmp(g_sessions[i].token, token) != 0) g_sessions[i].used = false;
  }
  xSemaphoreGive(g_mutex);
  return kOk;
}

bool valid(const char *token) {
  if (token == NULL || strlen(token) != kTokenChars) return false;
  const uint64_t now = nowMs();
  bool ok = false;
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  for (int i = 0; i < kSessions; ++i) {
    Session &s = g_sessions[i];
    if (!s.used) continue;
    if (now - s.last_ms > kIdleMs || now - s.created_ms > kAbsoluteMs) {
      s.used = false;
      continue;
    }
    if (constantTimeEqual((const uint8_t *)s.token, (const uint8_t *)token, kTokenChars)) {
      s.last_ms = now;
      ok = true;
    }
  }
  xSemaphoreGive(g_mutex);
  return ok;
}

void logout(const char *token) {
  if (token == NULL) return;
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  for (int i = 0; i < kSessions; ++i) {
    if (g_sessions[i].used && strcmp(g_sessions[i].token, token) == 0) g_sessions[i].used = false;
  }
  xSemaphoreGive(g_mutex);
}

bool setPasswordFromConsole(const char *password) {
  if (password == NULL || !acceptable(password)) return false;
  const bool ok = storePassword(password);
  if (ok) {
    memset(g_setup_code, 0, sizeof(g_setup_code));
    xSemaphoreTake(g_mutex, portMAX_DELAY);
    memset(g_sessions, 0, sizeof(g_sessions));
    xSemaphoreGive(g_mutex);
  }
  return ok;
}

}  // namespace auth
