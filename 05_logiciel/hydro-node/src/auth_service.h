// auth_service.h -- local operator authentication.
//
// One locally provisioned operator password, stored only as a salted
// PBKDF2-HMAC-SHA256 hash in the protected secrets record. Sessions are
// random 128-bit tokens in an HttpOnly, SameSite=Strict cookie, bounded in
// number, idle time and absolute lifetime. Failed logins lock out with an
// increasing delay.
//
// First provisioning needs either the serial console (physical access) or
// the per-boot setup code that is printed ONLY on the serial console.
//
// Local HTTP is not encrypted: this protects against casual LAN access and
// cross-site requests, not against someone capturing traffic on the LAN.

#pragma once

#include <Arduino.h>

namespace auth {

enum Result : uint8_t {
  kOk = 0,
  kInvalid = 1,
  kLocked = 2,
  kNotProvisioned = 3,
  kAlreadyProvisioned = 4,
  kBadSetupCode = 5,
  kWeakPassword = 6,
  kStorageFailed = 7,
  kRateLimited = 8,
};
const char *resultName(Result r);

enum { kTokenChars = 32 };

void begin();
bool provisioned();
bool setupCode(char *out, size_t cap);  // false once provisioned

Result setup(const char *code, const char *password, char *token, size_t cap, uint32_t *retry_s);
Result login(const char *password, char *token, size_t cap, uint32_t *retry_s);
Result change(const char *token, const char *current, const char *next);
bool valid(const char *token);
void logout(const char *token);
bool setPasswordFromConsole(const char *password);

}  // namespace auth
