// hc_requests.h -- idempotency of operator requests, rate limiting and login
// lockout for the local web interface.
//
// Every state-changing request (except the stop operation) carries a unique
// request_id. The cache remembers the id, a hash of the exact request body
// and the final result:
//   * the same id with the same body returns the recorded result (or
//     "pending" while the controller is still processing it) and never
//     executes the action again;
//   * the same id with a different body is a conflict and is rejected;
//   * entries are kept for at least kMinRetentionMs after completion.
//
// The cache lives in RAM for one boot. Requests from a previous boot are
// rejected independently by their target_boot_id, and non-idempotent actions
// are additionally recorded by id in the durable dose ledger.

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_ledger.h"
#include "hc_util.h"

namespace hc {

enum RequestBegin : uint8_t {
  kReqNew = 0,        // reserved as pending: execute it now
  kReqPending = 1,    // same request is still being processed
  kReqDone = 2,       // same request already completed: result copied
  kReqConflict = 3,   // same id, different content
  kReqBusy = 4,       // every slot holds a pending or recent request
  kReqInvalidId = 5,
};

struct RequestRecord {
  char id[kRequestIdMax];
  uint64_t body_hash;
  uint8_t used;
  uint8_t done;
  uint16_t http_status;
  uint64_t created_ms;
  uint64_t done_ms;
  char result[400];
};

class RequestCache {
public:
  // Duplicate protection for one local operator: eight recent requests, each
  // kept at least kMinRetentionMs after completion.
  enum { kEntries = 8, kResultMax = 400 };
  static const uint64_t kMinRetentionMs = 60000ull;

  RequestCache();
  void reset();

  // 8 to 39 characters: letters, digits, '.', '_', '-' (a UUID qualifies).
  static bool validId(const char *id);

  uint8_t begin(const char *id, uint64_t body_hash, uint64_t now_ms, RequestRecord *existing);
  bool complete(const char *id, uint64_t body_hash, uint16_t http_status, const char *result, uint64_t now_ms);
  bool lookup(const char *id, RequestRecord *out) const;
  size_t size() const;

private:
  int find(const char *id) const;
  RequestRecord entries_[kEntries];
};

// Token bucket; integer arithmetic in milli-tokens.
class RateLimiter {
public:
  RateLimiter(uint32_t capacity, uint32_t refill_per_minute);
  bool allow(uint64_t now_ms);
  void reset();

private:
  uint32_t capacity_milli_;
  uint32_t refill_per_minute_;
  uint64_t tokens_milli_;
  uint64_t last_ms_;
  bool started_;
};

// Operator commands carry the controller revision the operator was looking
// at, so a decision taken on a state that has changed since is refused rather
// than applied to something the operator never saw. Arreter is the one
// exception: stopping never depends on what was displayed, so a current, stale
// or missing revision are all accepted for it.
enum ControlRevisionCheck : uint8_t {
  kCtlRevOk = 0,
  kCtlRevMissing = 1,  // HTTP 400 expected_control_revision_required
  kCtlRevStale = 2,    // HTTP 409 stale_control_revision
};
uint8_t checkControlRevision(bool is_stop, bool present, uint32_t expected, uint32_t current);
const char *controlRevisionCheckCode(uint8_t check);  // NULL for kCtlRevOk

// Consecutive failed logins lock further attempts for an increasing time.
class LoginGuard {
public:
  LoginGuard();
  void reset();
  bool locked(uint64_t now_ms, uint32_t *remaining_s) const;
  void failure(uint64_t now_ms);
  void success();
  uint32_t failures() const { return failures_; }

private:
  uint32_t failures_;
  uint64_t locked_until_ms_;
};

}  // namespace hc
