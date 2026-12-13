// ledger_store.h -- durable control-state persistence: dose ledger, batch and
// startup progress, budgets and the bottle inventory (one atomic blob).
//
//   partition "ctrl" (NVS, 64 KiB), namespace "ledger"
//     key "state"   encoded hc::LedgerState (format + CRC inside the codec)
//     key "boot"    u16 boot sequence, incremented once per boot
//
// Writes happen only on control transitions (intent, outcome, operator edits,
// manual-latch checkpoints), never for telemetry. A format-1 ledger written by
// firmware 0.1.0 is read once and migrated; the next save writes format 2.
//
// The partition is never erased automatically. If it cannot be opened, or the
// stored ledger does not decode, the controller monitors but never doses, and
// the operator is told that control storage needs explicit initialization.

#pragma once

#include <Arduino.h>

#include "hc_ledger.h"

enum LedgerStoreState : uint8_t {
  kLedgerOk = 0,
  kLedgerFresh = 1,            // initialized, no ledger stored yet
  kLedgerNeedsInit = 2,        // partition unavailable: dosing inhibited
  kLedgerUnreadable = 3,       // stored ledger does not decode: dosing inhibited
  kLedgerWriteFailing = 4,
};
const char *ledgerStoreStateName(uint8_t s);

class LedgerStore {
public:
  bool begin();
  bool available() const { return available_; }

  // found=false with a true return means "initialized but empty".
  bool load(hc::LedgerState *out, bool *found);
  bool save(const hc::LedgerState &l);

  // Returns the new boot sequence (0 when storage is unavailable).
  uint16_t advanceBootSeq(bool *persisted);

  bool loadU64(const char *key, uint64_t *v);
  bool saveU64(const char *key, uint64_t v);
  // Small blobs of the same control partition, written at transitions only:
  // the PHEC sensor journal and the sensor-fault latch.
  bool loadBlob(const char *key, uint8_t *buf, size_t cap, size_t *len);
  bool saveBlob(const char *key, const uint8_t *buf, size_t len);

  // Explicit maintenance only: erases the partition. The caller stops outputs
  // first and re-initializes the controller afterwards.
  bool initializeStorage();

  uint8_t state() const { return state_; }
  uint32_t writes() const { return writes_; }
  uint32_t failures() const { return failures_; }
  // Format of the ledger found at boot (0 = none): 1 means it was migrated.
  uint16_t loadedFormat() const { return loaded_format_; }

private:
  SemaphoreHandle_t mutex_ = NULL;
  bool available_ = false;
  uint16_t loaded_format_ = 0;
  uint8_t state_ = kLedgerNeedsInit;
  uint32_t writes_ = 0;
  uint32_t failures_ = 0;
};

extern LedgerStore g_ledger_store;
