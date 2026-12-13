// hc_ledger.h -- the durable control ledger: action intent/outcome, batch
// progress, cumulative estimates, rolling budget usage and the bottle
// inventory.
//
// Stored in its own NVS partition ("ctrl"). The controller persists INTENT
// (with the full reservation, the advanced batch progress and the bottle's run
// marker) before commanding a pump ON, and the OUTCOME (with the bottle's
// estimated consumption) after the pump is OFF. Those two writes and the
// physical output are not one transaction: after a reset an intent without an
// outcome becomes "uncertain_after_reset", keeps its full reservation until an
// operator reconciles it and leaves its bottle explicitly uncertain. Nothing
// is ever replayed.
//
// Only the bounded state needed to operate and recover is kept: the eight most
// recent actions (an unresolved uncertain action is never evicted), the active
// batch, 25 hourly budget buckets and the four bottle slots. It is not a dose
// or refill history.
//
// Rolling budgets use hourly buckets on monotonic time. After a reboot the
// real elapsed time is unknown, so every older contribution is merged into
// the first hour of the new boot: it can only expire LATER than it really
// happened, never earlier.

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_dose.h"
#include "hc_inventory.h"
#include "hc_types.h"
#include "hc_util.h"

namespace hc {

// Format 2: eight-entry ring, manual-intervention flags, bottle inventory.
// Format 3 appends the EC recipe phase last applied to the grow session, so a
// phase change is reported once and never replayed after a reset.
// Format 4 appends the two post-dose waits (one per regulation loop) and the
// recipe SNAPSHOT the active session was created with, so editing a saved
// recipe cannot rewrite a session under way and an unexpired wait survives a
// reboot.
// Format 5 appends the session's MONOTONIC start anchor, so a session can be
// created with no calendar clock at all and still age correctly for as long as
// the node keeps running. decodeLedger() reads formats 1 to 4 and migrates.
static const uint16_t kLedgerFormatVersion = 5;

enum {
  kLedgerRing = 8,
  kLedgerRingV1 = 32,
  kBatchIdMax = 24,
  kRequestIdMax = 40,
  kBudgetBuckets = 25,
  kLedgerEncodedMax = 2048,
  // Largest format-1 blob firmware 0.1.0 could store. The ledger store must be
  // able to read this much once, to migrate it.
  kLedgerEncodedMaxV1 = 3584,
};

struct TimeRef {
  uint16_t boot_seq;
  uint64_t mono_ms;
};

struct ActionEntry {
  uint32_t action_id;  // 0 = empty
  uint32_t op_id;      // groups the pulses of one logical operation (A+B pair)
  uint16_t boot_seq;
  uint8_t pump;        // 0..3 = pump-1..pump-4
  uint8_t role;        // role at the time of the action (history, not identity)
  uint8_t kind;        // ActionKind
  uint8_t outcome;     // ActionOutcome
  uint8_t into_reservoir;
  uint8_t stage;       // startup stage index or 0xFF
  uint64_t intent_mono_ms;
  int64_t intent_utc_ms;  // kNullI64 when unsynced
  uint32_t bucket_hour;   // monotonic hour index (in boot_seq) that holds the reservation
  uint32_t requested_ul;
  uint32_t commanded_ms;
  uint32_t elapsed_ms;    // measured ON time; kUnsetU32 until ended or when unknown
  uint32_t estimated_ul;  // kUnsetU32 until ended or reconciled
  uint32_t reserved_ul;
  uint32_t config_revision;
  uint32_t batch_seq;     // 0 when no batch
};

// The minimum time before the next dosing event of ONE loop may begin. It is
// armed by the pump that just finished, from its own "Attente apres dose", and
// it blocks BOTH bottles of that loop -- including the second half of an A:B
// pair.
//
// The deadline is stored, not the duration, so editing the setting can never
// retroactively shorten a wait already under way. Three ways to read it back,
// in decreasing precision, because a reboot loses monotonic continuity but
// must never lose the wait itself.
struct LoopWait {
  uint16_t boot;            // boot_seq that armed it, 0 = no wait
  uint64_t until_mono_ms;   // deadline on that boot's monotonic clock
  int64_t until_utc_ms;     // same deadline in UTC, kNullI64 when unsynced
  uint32_t total_ms;        // the wait that was applied (display, and the
                            // conservative fallback after a reboot)
};
void loopWaitClear(LoopWait *w);
// Milliseconds still to wait, 0 when free. After a reboot without a usable
// clock the full configured wait is served again from boot: a wait can only
// end LATER than it really would, never earlier.
uint32_t loopWaitRemainingMs(const LoopWait &w, uint16_t boot_seq, uint64_t now_ms, int64_t utc_ms);

struct BatchState {
  uint8_t active;
  uint32_t batch_seq;
  char batch_id[kBatchIdMax];
  uint8_t mode;
  uint8_t phase;
  uint8_t prior_phase;   // automatic phase to return to after pause/hold/recovery
  uint8_t hold_reason;
  uint8_t reset_phase;   // phase that was active when the node reset
  uint8_t reset_hold_reason;
  uint8_t startup_done;
  uint8_t startup_stages;
  uint8_t startup_next_stage;
  uint8_t startup_next_second;  // 0 = first bottle of the stage is next
  uint32_t startup_a_total_ul;
  uint32_t startup_b_total_ul;
  uint32_t volume_ml;
  uint8_t volume_basis;
  uint16_t volume_confirm_boot;
  uint64_t volume_confirm_mono_ms;
  int64_t volume_confirm_utc_ms;
  uint16_t created_boot;
  // Two anchors for one instant. `created_utc_ms` is the calendar anchor and is
  // kNullI64 for a session created with no clock; `created_mono_ms` is that
  // same instant on the creating boot's monotonic clock, which is always
  // available. Age comes from the calendar anchor when there is one, and
  // otherwise from the monotonic anchor WITHIN THAT BOOT -- monotonic
  // timestamps from different boots are not comparable.
  int64_t created_utc_ms;
  uint64_t created_mono_ms;
  // How the age of this session is currently known. Persisted so a restart
  // reports the same thing the operator last saw.
  uint8_t age_basis;  // SessionAgeBasis
  uint32_t created_config_revision;
  uint32_t pump_est_ul[4];        // estimated delivered into this batch
  uint32_t pump_uncertain_ul[4];  // reservations of unreconciled uncertain actions
  uint32_t ph_pulses;
  uint32_t ec_increments;
  uint32_t feeds;
  uint32_t last_feed_occurrence;  // local calendar occurrence id, 0 = none
  uint8_t last_ph_direction;      // 0 none, 1 up, 2 down
  uint16_t last_ph_boot;
  uint64_t last_ph_mono_ms;
  uint8_t ineffective_count;
  char create_request_id[kRequestIdMax];
  uint8_t manual_intervention;    // retired global manual mode; kept for migration
  uint8_t manual_pumps_used;      // retired
  // EC recipe phase last applied. Derived from created_utc_ms at every tick;
  // persisted only so the transition event is emitted exactly once.
  uint8_t phase_index;
  // The recipe this session was created with. The engine regulates on THIS,
  // never on the saved template, so selecting or editing a recipe changes the
  // next session and leaves this one alone. `recipe.id == 0` means a session
  // created before snapshots existed: the selected template is used and the
  // session is reported as following it.
  RecipeConfig recipe;
};

struct BudgetBuckets {
  uint16_t boot_seq;
  uint32_t base_hour;  // hour index of bucket 0 (current hour) in boot_seq
  uint32_t ul[kBudgetBuckets][4];  // bucket i = i hours before base_hour
  uint8_t ph_pulses[kBudgetBuckets];
  uint8_t feeds[kBudgetBuckets];
};

struct LedgerState {
  // Indexed by PumpLoop (kPumpLoopEc, kPumpLoopPh). Outside BatchState on
  // purpose: starting, stopping or ending a session must not erase a wait that
  // a pump physically earned.
  LoopWait loop_wait[2];
  uint32_t next_action_id;
  uint32_t next_op_id;
  uint32_t next_batch_seq;
  BatchState batch;
  ActionEntry ring[kLedgerRing];
  uint8_t ring_head;
  uint8_t ring_count;
  BudgetBuckets buckets;
  InventoryState inventory;
};

void ledgerInit(LedgerState *l);
void batchClear(BatchState *b);

size_t encodeLedger(const LedgerState &l, uint8_t *out, size_t cap);
// Accepts format 2 and migrates format 1: unresolved uncertain actions are
// kept first (newest first, at most eight), then the newest resolved ones; the
// inventory starts unknown.
bool decodeLedger(const uint8_t *in, size_t len, LedgerState *out);

// Ring access. Returns NULL when every slot holds an unresolved (uncertain)
// action: the caller must refuse new work rather than forget uncertainty.
ActionEntry *ledgerAppend(LedgerState *l, const ActionEntry &e);
ActionEntry *ledgerFind(LedgerState *l, uint32_t action_id);
const ActionEntry *ledgerFindConst(const LedgerState &l, uint32_t action_id);
const ActionEntry *ledgerAt(const LedgerState &l, uint8_t index_from_oldest);
bool ledgerHasRoom(const LedgerState &l);
uint8_t ledgerUncertainCount(const LedgerState &l);

// Budget buckets.
void budgetsAdvance(BudgetBuckets *b, const TimeRef &now);
void budgetsAddAt(BudgetBuckets *b, const TimeRef &now, uint16_t entry_boot, uint32_t entry_hour,
                  int pump, int64_t delta_ul, int ph_delta, int feed_delta);
BudgetUsage ledgerUsage(LedgerState *l, int pump, const TimeRef &now);
uint32_t ledgerPhPulses24h(LedgerState *l, const TimeRef &now);
uint32_t ledgerFeeds24h(LedgerState *l, const TimeRef &now);

inline uint32_t hourIndex(uint64_t mono_ms) { return (uint32_t)(mono_ms / 3600000ull); }

// Reserve and record a new intent; marks the bottle feeding `pump` as running.
// The returned pointer is valid until the next ring mutation.
ActionEntry *ledgerRecordIntent(LedgerState *l, const TimeRef &now, int64_t utc_ms,
                                uint8_t pump, uint8_t role, uint8_t kind, uint8_t into_reservoir,
                                uint8_t stage, uint32_t requested_ul, uint32_t commanded_ms,
                                uint32_t op_id, uint32_t config_revision);

// Apply an outcome after the output is OFF. `measured_elapsed_ms` is the
// actuator's measured ON time (kUnsetU32 when the start was never confirmed);
// `rate_ul_per_s` converts it into an estimate. Completed actions release the
// reservation down to the estimate; interrupted ones keep the full reservation
// as uncertain. The bottle's consumption is applied here, once.
bool ledgerRecordOutcome(LedgerState *l, const TimeRef &now, uint32_t action_id, uint8_t outcome,
                         uint32_t measured_elapsed_ms, uint32_t rate_ul_per_s, int64_t utc_ms = kNullI64);

// Operator reconciliation of an uncertain action (reservoir accounting only;
// a bottle is corrected by an explicit inventory correction).
bool ledgerReconcile(LedgerState *l, const TimeRef &now, uint32_t action_id, uint32_t estimated_ul);

struct RecoveryReport {
  uint8_t uncertain_actions;
  uint8_t batch_was_active;
  uint8_t prior_phase;
  uint32_t uncertain_ul[4];
  uint32_t last_uncertain_action_id;
  uint8_t bottles_uncertain;  // slot bits left uncertain by a run cut by the reset
};

// Called once at boot, before any new action: intents become uncertain, an
// active batch is placed in RECOVERY_HOLD and bottle run markers become
// uncertainty. Never resumes anything.
RecoveryReport ledgerRecoverAfterBoot(LedgerState *l, uint16_t new_boot_seq);

}  // namespace hc
