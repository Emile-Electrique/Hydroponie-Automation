// hc_inventory.h -- persistent bottle/container inventory.
//
// Four container slots with stable identities (bottle-1..bottle-4). Each slot
// keeps the operator label, the pump it feeds (or none), the capacity when
// known, the remaining quantity when known with the basis of that number, an
// explicit set of uncertainty reasons and a low-quantity warning threshold.
// Unknown is never zero, and a refill never implies a full container.
//
// A container's quantities follow the container: assigning it to another pump
// changes only the mapping. Edits are revision-checked and refused while the
// pump feeding the bottle runs.
//
// The inventory is stored inside the dose ledger's persisted state. The
// consumption of a finite action (automatic dose, test pulse, flow
// calibration) is applied in the SAME atomic write as the action's outcome, so
// a reset can never subtract it twice. Every run in progress leaves a
// persisted marker; if a reset interrupts the run, the marker becomes an
// explicit uncertainty instead of a falsely exact remainder. Nothing is
// inferred about time spent without power.
//
// Estimates use commanded ON time and the calibrated pump rate; they are not
// measured flow. Every run is a finite action, automatic or operator-requested:
// no path leaves a pump ON without a deadline.

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_util.h"

namespace hc {

class JsonWriter;

enum {
  kBottleCount = 4,
  kBottleLabelMax = 24,
  kNoPump = 0xFF,
};

enum InventoryBasis : uint8_t {
  kInvBasisUnknown = 0,    // remaining quantity not known
  kInvBasisEntered = 1,    // entered by the operator
  kInvBasisEstimated = 2,  // entered value minus estimated consumption
};
const char *inventoryBasisName(uint8_t b);

enum InventoryUncertainty : uint16_t {
  kInvUncResetDuringRun = 1u << 0,      // a run of this bottle's pump was cut by a reset
  kInvUncRateUnknown = 1u << 1,         // the pump ran without a calibrated delivery rate
  kInvUncExceededEstimate = 1u << 2,    // estimated consumption exceeded the remaining estimate
  kInvUncStartUnconfirmed = 1u << 3,    // an action's start was never confirmed
  kInvUncMigrated = 1u << 4,            // migrated from an older format without a remaining quantity
  kInvUncPersistFailed = 1u << 5,       // a transition could not be written
};
const char *inventoryUncertaintyName(uint16_t bit);

// Value 2 was the retired manual latch. It is never produced any more and is
// not reused, so a stored inventory still decodes.
enum InventoryRun : uint8_t {
  kRunNone = 0,
  kRunAction = 1,  // finite ledger action (intent persisted, outcome pending)
  kRunManual = 2,  // retired
};
const char *inventoryRunName(uint8_t r);

struct BottleSlot {
  char label[kBottleLabelMax];
  uint8_t pump;            // 0..3 or kNoPump
  uint32_t capacity_ul;    // kUnsetU32 = unknown
  uint32_t remaining_ul;   // kUnsetU32 = unknown
  uint8_t basis;           // InventoryBasis of remaining_ul
  uint16_t uncertainty;    // InventoryUncertainty bits
  uint32_t low_ul;         // warning threshold, kUnsetU32 = none
  uint16_t revision;       // bumped by every operator edit of this slot
  uint8_t run;             // InventoryRun marker
  uint32_t run_action_id;  // ledger action id while run == kRunAction
  int64_t updated_utc_ms;  // last quantity change, kNullI64 when the clock was unknown
};

struct InventoryState {
  uint16_t revision;  // bumped by every operator edit
  BottleSlot slots[kBottleCount];
};

void inventoryInit(InventoryState *inv);
const char *bottleId(uint8_t slot);  // "bottle-1"
bool bottleFromId(const char *id, uint8_t *slot);
int bottleForPump(const InventoryState &inv, uint8_t pump);  // slot index or -1
bool bottleQuantityKnown(const BottleSlot &b);
bool bottleLow(const BottleSlot &b);
bool bottleEmpty(const BottleSlot &b);

// One machine-readable level per bottle, computed on the controller from the
// same quantity and threshold the interface shows. `unknown` is a state of its
// own: it is never reported as "ok", and never as an empty bottle.
enum BottleLevel : uint8_t {
  kLevelUnknown = 0,
  kLevelOk = 1,
  kLevelLow = 2,
  kLevelEmpty = 3,
};
const char *bottleLevelName(uint8_t s);
uint8_t bottleLevel(const BottleSlot &b);

// ---------------------------------------------------------------------------
//  Operator edits
// ---------------------------------------------------------------------------
enum InventoryAction : uint8_t {
  kInvConfigure = 1,  // label, pump assignment, capacity, low threshold
  kInvRefill = 2,     // same container: added quantity or resulting quantity
  kInvReplace = 3,    // another container: entered quantity (may be unknown)
  kInvCorrect = 4,    // measured remaining quantity
  // "Remplir": the operator declares the bottle physically refilled, so the
  // recorded amount becomes the configured capacity. Absolute, never additive,
  // so repeated clicks cannot exceed the capacity. It is an inventory update,
  // not a pump command.
  kInvRefillFull = 5,
};
const char *inventoryActionName(uint8_t a);
bool inventoryActionFromName(const char *name, uint8_t *out);

struct InventoryEdit {
  uint8_t action;
  uint8_t slot;
  uint16_t expected_revision;
  bool has_label;
  char label[kBottleLabelMax];
  bool has_pump;
  uint8_t pump;          // 0..3 or kNoPump
  bool has_capacity;
  uint32_t capacity_ul;  // kUnsetU32 = unknown
  bool has_low;
  uint32_t low_ul;       // kUnsetU32 = none
  uint32_t added_ul;     // refill by addition, else kUnsetU32
  uint32_t remaining_ul; // refill result, replacement fill, correction; kUnsetU32 when not given
};
void inventoryEditClear(InventoryEdit *e);

struct InventoryEditResult {
  bool ok;
  char code[48];
  char message[112];
};

// busy_pumps: bit per pump currently running (finite action or manual latch).
InventoryEditResult inventoryApplyEdit(InventoryState *inv, const InventoryEdit &e, uint8_t busy_pumps,
                                       int64_t utc_ms);

// ---------------------------------------------------------------------------
//  Consumption
// ---------------------------------------------------------------------------
// Finite action: marker set with the intent, consumption applied with the
// outcome. estimated_ul == kUnsetU32 means no usable estimate (rate unknown).
void inventoryActionIntent(InventoryState *inv, uint8_t pump, uint32_t action_id);
void inventoryActionOutcome(InventoryState *inv, uint32_t action_id, uint32_t estimated_ul, bool refused,
                            bool start_unconfirmed, int64_t utc_ms);

// At boot: every marker left behind becomes kInvUncResetDuringRun. Returns a
// bit per affected slot.
uint8_t inventoryRecoverAfterBoot(InventoryState *inv);

// ---------------------------------------------------------------------------
//  Readiness for automatic doses
// ---------------------------------------------------------------------------
enum InventoryGate : uint8_t {
  kGateWarnOnly = 0,        // never blocks; low/uncertain are alarms only
  kGateBlockWhenEmpty = 1,  // blocks when a known remaining quantity is below the dose
  kGateRequireKnown = 2,    // also blocks when unassigned, unknown or uncertain
};
const char *inventoryGateName(uint8_t g);
bool inventoryGateFromName(const char *name, uint8_t *out);
// Returns a DoseCheck: kDoseOk, kDoseBottleEmpty or kDoseInventoryUnknown.
uint8_t inventoryCheckDose(const InventoryState &inv, uint8_t pump, uint32_t amount_ul, uint8_t gate);

// ---------------------------------------------------------------------------
//  Persistence (inside the ledger codec) and JSON
// ---------------------------------------------------------------------------
void inventoryEncode(ByteWriter &w, const InventoryState &inv);
bool inventoryDecode(ByteReader &r, InventoryState *inv);

struct InventoryLive {
  uint8_t pump_roles[4];      // PumpRole of pump-1..pump-4
  uint32_t unsaved_ul[4];     // manual consumption estimated since the last persist
  uint8_t manual_running;     // retired with the global manual mode; always 0
  uint8_t rate_known;         // pumps with a calibrated delivery rate
};
void inventoryLiveClear(InventoryLive *live);
// {"revision":n,"bottles":[...]} with live estimates.
void writeInventoryJson(JsonWriter &w, const InventoryState &inv, const InventoryLive &live);

}  // namespace hc
