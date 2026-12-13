#include "ledger_store.h"

#include <Preferences.h>
#include <nvs_flash.h>

#include <cstring>

LedgerStore g_ledger_store;

namespace {

const char *kPartition = "ctrl";
const char *kNamespace = "ledger";
const char *kStateKey = "state";
const char *kBootKey = "boot";

uint8_t g_ledger_buf[hc::kLedgerEncodedMax];

}  // namespace

const char *ledgerStoreStateName(uint8_t s) {
  switch (s) {
  case kLedgerOk: return "ok";
  case kLedgerFresh: return "initialized_empty";
  case kLedgerNeedsInit: return "needs_explicit_initialization";
  case kLedgerUnreadable: return "stored_ledger_unreadable";
  case kLedgerWriteFailing: return "write_failing";
  default: return "unknown";
  }
}

bool LedgerStore::begin() {
  mutex_ = xSemaphoreCreateMutex();
  const esp_err_t err = nvs_flash_init_partition(kPartition);
  available_ = (err == ESP_OK);
  state_ = available_ ? kLedgerFresh : kLedgerNeedsInit;
  if (!available_) log_e("ledger: partition '%s' unavailable (%s); dosing inhibited", kPartition, esp_err_to_name(err));
  return available_;
}

bool LedgerStore::load(hc::LedgerState *out, bool *found) {
  *found = false;
  if (!available_) return false;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  Preferences p;
  bool ok = p.begin(kNamespace, true, kPartition);
  if (ok) {
    const size_t n = p.getBytesLength(kStateKey);
    if (n == 0) {
      state_ = kLedgerFresh;
    } else {
      *found = true;
      // A format-1 ledger (32-entry ring) can be larger than any format-2
      // blob: it is read once, from a temporary buffer, to be migrated.
      uint8_t *buf = n <= sizeof(g_ledger_buf) ? g_ledger_buf
                     : n <= (size_t)hc::kLedgerEncodedMaxV1 ? static_cast<uint8_t *>(malloc(n))
                                                             : NULL;
      if (buf != NULL && p.getBytes(kStateKey, buf, n) == n && hc::decodeLedger(buf, n, out)) {
        loaded_format_ = (uint16_t)(buf[0] | (buf[1] << 8));
        state_ = kLedgerOk;
        if (loaded_format_ != hc::kLedgerFormatVersion) {
          log_w("ledger: format %u ledger migrated in RAM; the next save writes format %u", (unsigned)loaded_format_,
                (unsigned)hc::kLedgerFormatVersion);
        }
      } else {
        ok = false;
        state_ = kLedgerUnreadable;
      }
      if (buf != NULL && buf != g_ledger_buf) free(buf);
    }
    p.end();
  } else {
    // A freshly initialized partition has no namespace yet: that is "empty".
    ok = true;
    state_ = kLedgerFresh;
  }
  xSemaphoreGive(mutex_);
  return ok;
}

bool LedgerStore::save(const hc::LedgerState &l) {
  if (!available_ || state_ == kLedgerUnreadable) {
    ++failures_;
    return false;
  }
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const size_t n = hc::encodeLedger(l, g_ledger_buf, sizeof(g_ledger_buf));
  bool ok = false;
  if (n != 0) {
    Preferences p;
    if (p.begin(kNamespace, false, kPartition)) {
      ok = p.putBytes(kStateKey, g_ledger_buf, n) == n;
      p.end();
    }
  }
  if (ok) {
    ++writes_;
    state_ = kLedgerOk;
  } else {
    ++failures_;
    state_ = kLedgerWriteFailing;
  }
  xSemaphoreGive(mutex_);
  return ok;
}

uint16_t LedgerStore::advanceBootSeq(bool *persisted) {
  *persisted = false;
  if (!available_) return 0;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  Preferences p;
  uint16_t seq = 0;
  if (p.begin(kNamespace, false, kPartition)) {
    seq = (uint16_t)(p.getUShort(kBootKey, 0) + 1u);
    if (seq == 0) seq = 1;
    *persisted = p.putUShort(kBootKey, seq) == sizeof(uint16_t);
    p.end();
  }
  xSemaphoreGive(mutex_);
  return seq;
}

bool LedgerStore::loadBlob(const char *key, uint8_t *buf, size_t cap, size_t *len) {
  *len = 0;
  if (!available_) return false;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  Preferences p;
  bool ok = p.begin(kNamespace, true, kPartition);
  if (ok) {
    const size_t n = p.getBytesLength(key);
    if (n > 0 && n <= cap) {
      ok = p.getBytes(key, buf, n) == n;
      if (ok) *len = n;
    }
    p.end();
  } else {
    ok = true;  // a fresh partition holds nothing yet
  }
  xSemaphoreGive(mutex_);
  return ok;
}

bool LedgerStore::saveBlob(const char *key, const uint8_t *buf, size_t len) {
  if (!available_) return false;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  Preferences p;
  bool ok = false;
  if (p.begin(kNamespace, false, kPartition)) {
    ok = p.putBytes(key, buf, len) == len;
    p.end();
  }
  if (ok) {
    ++writes_;
  } else {
    ++failures_;
  }
  xSemaphoreGive(mutex_);
  return ok;
}

bool LedgerStore::loadU64(const char *key, uint64_t *v) {
  if (!available_) return false;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  Preferences p;
  bool ok = p.begin(kNamespace, true, kPartition);
  if (ok) {
    *v = p.getULong64(key, 0);
    p.end();
  }
  xSemaphoreGive(mutex_);
  return ok;
}

bool LedgerStore::saveU64(const char *key, uint64_t v) {
  if (!available_) return false;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  Preferences p;
  bool ok = p.begin(kNamespace, false, kPartition);
  if (ok) {
    ok = p.putULong64(key, v) == sizeof(uint64_t);
    p.end();
  }
  xSemaphoreGive(mutex_);
  return ok;
}

bool LedgerStore::initializeStorage() {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  nvs_flash_deinit_partition(kPartition);
  const bool ok = nvs_flash_erase_partition(kPartition) == ESP_OK && nvs_flash_init_partition(kPartition) == ESP_OK;
  available_ = ok;
  state_ = ok ? kLedgerFresh : kLedgerNeedsInit;
  xSemaphoreGive(mutex_);
  return ok;
}
