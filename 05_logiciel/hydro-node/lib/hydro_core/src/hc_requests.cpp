#include "hc_requests.h"

#include <cstring>

namespace hc {

RequestCache::RequestCache() { reset(); }

void RequestCache::reset() { memset(entries_, 0, sizeof(entries_)); }

bool RequestCache::validId(const char *id) {
  if (id == NULL) return false;
  const size_t n = strlen(id);
  return n >= 8 && n < (size_t)kRequestIdMax && isIdentifierSafe(id);
}

int RequestCache::find(const char *id) const {
  for (int i = 0; i < kEntries; ++i) {
    if (entries_[i].used && strcmp(entries_[i].id, id) == 0) return i;
  }
  return -1;
}

uint8_t RequestCache::begin(const char *id, uint64_t body_hash, uint64_t now_ms, RequestRecord *existing) {
  if (!validId(id)) return kReqInvalidId;
  const int at = find(id);
  if (at >= 0) {
    const RequestRecord &r = entries_[at];
    if (r.body_hash != body_hash) return kReqConflict;
    if (existing != NULL) *existing = r;
    return r.done ? kReqDone : kReqPending;
  }
  int slot = -1;
  for (int i = 0; i < kEntries; ++i) {
    if (!entries_[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    // Evict the oldest completed entry that has been retained long enough.
    uint64_t oldest = 0;
    for (int i = 0; i < kEntries; ++i) {
      const RequestRecord &r = entries_[i];
      if (!r.done || now_ms - r.done_ms < kMinRetentionMs) continue;
      if (slot < 0 || r.done_ms < oldest) {
        slot = i;
        oldest = r.done_ms;
      }
    }
  }
  if (slot < 0) return kReqBusy;
  RequestRecord &r = entries_[slot];
  memset(&r, 0, sizeof(r));
  copyString(r.id, sizeof(r.id), id);
  r.body_hash = body_hash;
  r.used = 1;
  r.created_ms = now_ms;
  return kReqNew;
}

bool RequestCache::complete(const char *id, uint64_t body_hash, uint16_t http_status, const char *result,
                            uint64_t now_ms) {
  const int at = find(id);
  if (at < 0) return false;
  RequestRecord &r = entries_[at];
  if (r.body_hash != body_hash) return false;
  r.done = 1;
  r.http_status = http_status;
  r.done_ms = now_ms;
  copyString(r.result, sizeof(r.result), result != NULL ? result : "");
  return true;
}

bool RequestCache::lookup(const char *id, RequestRecord *out) const {
  const int at = find(id);
  if (at < 0) return false;
  *out = entries_[at];
  return true;
}

size_t RequestCache::size() const {
  size_t n = 0;
  for (int i = 0; i < kEntries; ++i) n += entries_[i].used ? 1u : 0u;
  return n;
}

RateLimiter::RateLimiter(uint32_t capacity, uint32_t refill_per_minute)
    : capacity_milli_(capacity * 1000u), refill_per_minute_(refill_per_minute), tokens_milli_(0),
      last_ms_(0), started_(false) {}

void RateLimiter::reset() {
  started_ = false;
  tokens_milli_ = 0;
  last_ms_ = 0;
}

bool RateLimiter::allow(uint64_t now_ms) {
  if (!started_) {
    started_ = true;
    tokens_milli_ = capacity_milli_;
    last_ms_ = now_ms;
  }
  if (now_ms > last_ms_) {
    // refill_per_minute tokens per 60000 ms == refill_per_minute milli-tokens per 60 ms
    const uint64_t gained = (now_ms - last_ms_) * (uint64_t)refill_per_minute_ / 60ull;
    if (gained > 0) {
      tokens_milli_ += gained;
      if (tokens_milli_ > capacity_milli_) tokens_milli_ = capacity_milli_;
      last_ms_ = now_ms;
    }
  }
  if (tokens_milli_ < 1000u) return false;
  tokens_milli_ -= 1000u;
  return true;
}

LoginGuard::LoginGuard() { reset(); }

uint8_t checkControlRevision(bool is_stop, bool present, uint32_t expected, uint32_t current) {
  if (is_stop) return kCtlRevOk;
  if (!present) return kCtlRevMissing;
  return expected == current ? kCtlRevOk : kCtlRevStale;
}

const char *controlRevisionCheckCode(uint8_t check) {
  switch (check) {
  case kCtlRevMissing: return "expected_control_revision_required";
  case kCtlRevStale: return "stale_control_revision";
  default: return NULL;
  }
}

void LoginGuard::reset() {
  failures_ = 0;
  locked_until_ms_ = 0;
}

bool LoginGuard::locked(uint64_t now_ms, uint32_t *remaining_s) const {
  if (now_ms >= locked_until_ms_) return false;
  if (remaining_s != NULL) *remaining_s = (uint32_t)((locked_until_ms_ - now_ms + 999ull) / 1000ull);
  return true;
}

void LoginGuard::failure(uint64_t now_ms) {
  ++failures_;
  if (failures_ >= 3) {
    // 3 failures: 30 s, then doubling, capped at 15 minutes.
    uint32_t shift = failures_ - 3;
    if (shift > 5) shift = 5;
    uint64_t lock_ms = 30000ull << shift;
    if (lock_ms > 900000ull) lock_ms = 900000ull;
    locked_until_ms_ = now_ms + lock_ms;
  }
}

void LoginGuard::success() {
  failures_ = 0;
  locked_until_ms_ = 0;
}

}  // namespace hc
