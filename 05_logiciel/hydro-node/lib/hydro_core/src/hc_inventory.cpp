#include "hc_inventory.h"

#include <cstring>

#include "hc_dose.h"
#include "hc_json_writer.h"
#include "hc_types.h"

namespace hc {
namespace {

const char *const kBottleIds[kBottleCount] = {"bottle-1", "bottle-2", "bottle-3", "bottle-4"};
const char *const kPumpNames[4] = {"pump-1", "pump-2", "pump-3", "pump-4"};
const uint32_t kMaxQuantityUl = 100000000u;  // 100 L
const uint32_t kMinCapacityUl = 1000u;       // 1 mL

InventoryEditResult result(bool ok, const char *code, const char *message) {
  InventoryEditResult r;
  memset(&r, 0, sizeof(r));
  r.ok = ok;
  copyString(r.code, sizeof(r.code), code);
  copyString(r.message, sizeof(r.message), message != NULL ? message : "");
  return r;
}

void slotClear(BottleSlot *b) {
  memset(b, 0, sizeof(*b));
  b->pump = kNoPump;
  b->capacity_ul = kUnsetU32;
  b->remaining_ul = kUnsetU32;
  b->basis = kInvBasisUnknown;
  b->low_ul = kUnsetU32;
  b->run = kRunNone;
  b->updated_utc_ms = kNullI64;
}

// Estimated consumption against a known quantity; never below zero.
void consume(BottleSlot *b, uint32_t ul, int64_t utc_ms) {
  if (ul == kUnsetU32 || ul == 0 || !bottleQuantityKnown(*b)) return;
  if (ul > b->remaining_ul) {
    b->remaining_ul = 0;
    b->uncertainty |= kInvUncExceededEstimate;
  } else {
    b->remaining_ul -= ul;
  }
  b->basis = kInvBasisEstimated;
  b->updated_utc_ms = utc_ms;
}

bool validQuantity(uint32_t ul) { return ul <= kMaxQuantityUl; }

}  // namespace

// ===========================================================================
//  Names and lookups
// ===========================================================================
const char *inventoryBasisName(uint8_t b) {
  switch (b) {
  case kInvBasisEntered: return "entered";
  case kInvBasisEstimated: return "estimated";
  default: return "unknown";
  }
}

const char *inventoryUncertaintyName(uint16_t bit) {
  switch (bit) {
  case kInvUncResetDuringRun: return "reset_during_run";
  case kInvUncRateUnknown: return "delivery_rate_unknown";
  case kInvUncExceededEstimate: return "consumption_exceeded_estimate";
  case kInvUncStartUnconfirmed: return "start_unconfirmed";
  case kInvUncMigrated: return "migrated_without_remaining_quantity";
  case kInvUncPersistFailed: return "persistence_failed";
  default: return "unknown";
  }
}

const char *inventoryRunName(uint8_t r) {
  switch (r) {
  case kRunAction: return "finite_action";
  case kRunManual: return "manual_latch";
  default: return "none";
  }
}

const char *inventoryActionName(uint8_t a) {
  switch (a) {
  case kInvConfigure: return "configure";
  case kInvRefill: return "refill";
  case kInvReplace: return "replace";
  case kInvCorrect: return "correct";
  case kInvRefillFull: return "refill_full";
  default: return "unknown";
  }
}

bool inventoryActionFromName(const char *name, uint8_t *out) {
  if (name == NULL) return false;
  for (uint8_t a = kInvConfigure; a <= kInvRefillFull; ++a) {
    if (strcmp(name, inventoryActionName(a)) == 0) {
      *out = a;
      return true;
    }
  }
  return false;
}

const char *inventoryGateName(uint8_t g) {
  switch (g) {
  case kGateWarnOnly: return "warn_only";
  case kGateRequireKnown: return "require_known";
  default: return "block_when_empty";
  }
}

bool inventoryGateFromName(const char *name, uint8_t *out) {
  if (name == NULL) return false;
  for (uint8_t g = kGateWarnOnly; g <= kGateRequireKnown; ++g) {
    if (strcmp(name, inventoryGateName(g)) == 0) {
      *out = g;
      return true;
    }
  }
  return false;
}

void inventoryInit(InventoryState *inv) {
  memset(inv, 0, sizeof(*inv));
  for (int i = 0; i < kBottleCount; ++i) slotClear(&inv->slots[i]);
}

const char *bottleId(uint8_t slot) { return slot < kBottleCount ? kBottleIds[slot] : "unknown"; }

bool bottleFromId(const char *id, uint8_t *slot) {
  if (id == NULL) return false;
  for (uint8_t i = 0; i < kBottleCount; ++i) {
    if (strcmp(id, kBottleIds[i]) == 0) {
      *slot = i;
      return true;
    }
  }
  return false;
}

int bottleForPump(const InventoryState &inv, uint8_t pump) {
  if (pump >= 4) return -1;
  for (int i = 0; i < kBottleCount; ++i) {
    if (inv.slots[i].pump == pump) return i;
  }
  return -1;
}

bool bottleQuantityKnown(const BottleSlot &b) {
  return b.basis != kInvBasisUnknown && b.remaining_ul != kUnsetU32;
}

bool bottleLow(const BottleSlot &b) {
  return bottleQuantityKnown(b) && b.low_ul != kUnsetU32 && b.remaining_ul <= b.low_ul;
}

bool bottleEmpty(const BottleSlot &b) { return bottleQuantityKnown(b) && b.remaining_ul == 0; }

// ===========================================================================
//  Edits
// ===========================================================================
void inventoryEditClear(InventoryEdit *e) {
  memset(e, 0, sizeof(*e));
  e->pump = kNoPump;
  e->capacity_ul = kUnsetU32;
  e->low_ul = kUnsetU32;
  e->added_ul = kUnsetU32;
  e->remaining_ul = kUnsetU32;
}

const char *bottleLevelName(uint8_t s) {
  switch (s) {
  case kLevelUnknown: return "unknown";
  case kLevelOk: return "ok";
  case kLevelLow: return "low";
  case kLevelEmpty: return "empty";
  default: return "unknown";
  }
}

uint8_t bottleLevel(const BottleSlot &b) {
  if (!bottleQuantityKnown(b)) return kLevelUnknown;
  if (b.remaining_ul == 0) return kLevelEmpty;
  if (b.low_ul != kUnsetU32 && b.remaining_ul <= b.low_ul) return kLevelLow;
  return kLevelOk;
}

InventoryEditResult inventoryApplyEdit(InventoryState *inv, const InventoryEdit &e, uint8_t busy_pumps,
                                       int64_t utc_ms) {
  if (e.slot >= kBottleCount) return result(false, "invalid_bottle", "bottle-1 to bottle-4");
  BottleSlot &b = inv->slots[e.slot];
  if (e.expected_revision != b.revision) {
    return result(false, "stale_inventory_revision", "the bottle changed since it was displayed; reload and retry");
  }
  if (b.run != kRunNone || (b.pump < 4 && (busy_pumps & (1u << b.pump)) != 0)) {
    return result(false, "pump_running", "wait until the pump drawing from this bottle is OFF");
  }
  BottleSlot next = b;
  if ((e.action == kInvConfigure || e.action == kInvReplace) && e.has_label) {
    if (strlen(e.label) >= kBottleLabelMax || !isSafeUtf8Text(e.label)) {
      return result(false, "invalid_label", "label: text of at most 23 bytes");
    }
    copyString(next.label, sizeof(next.label), e.label);
  }
  if ((e.action == kInvConfigure || e.action == kInvReplace) && e.has_capacity) {
    if (e.capacity_ul != kUnsetU32 && (e.capacity_ul < kMinCapacityUl || e.capacity_ul > kMaxQuantityUl)) {
      return result(false, "invalid_capacity", "capacity: 1 mL to 100 L, or unknown");
    }
    next.capacity_ul = e.capacity_ul;
  }
  switch (e.action) {
  case kInvConfigure:
    if (e.has_pump) {
      if (e.pump != kNoPump && e.pump >= 4) return result(false, "invalid_pump", "pump-1 to pump-4, or none");
      if (e.pump != kNoPump) {
        if ((busy_pumps & (1u << e.pump)) != 0) {
          return result(false, "pump_running", "wait until that pump is OFF before assigning it");
        }
        for (int i = 0; i < kBottleCount; ++i) {
          if (i != e.slot && inv->slots[i].pump == e.pump) {
            return result(false, "pump_already_assigned", "another bottle feeds that pump; unassign it first");
          }
        }
      }
      next.pump = e.pump;
    }
    if (e.has_low) {
      if (e.low_ul != kUnsetU32 && (e.low_ul == 0 || e.low_ul > kMaxQuantityUl)) {
        return result(false, "invalid_low_threshold", "low threshold: above 0 and at most 100 L, or none");
      }
      next.low_ul = e.low_ul;
    }
    break;
  case kInvRefill: {
    const bool by_addition = e.added_ul != kUnsetU32;
    const bool by_result = e.remaining_ul != kUnsetU32;
    if (by_addition == by_result) {
      return result(false, "refill_quantity_required", "enter either the added quantity or the resulting quantity");
    }
    if (by_addition) {
      if (e.added_ul == 0 || !validQuantity(e.added_ul)) {
        return result(false, "invalid_quantity", "added quantity: above 0 and at most 100 L");
      }
      if (!bottleQuantityKnown(b)) {
        return result(false, "remaining_unknown", "the remaining quantity is unknown: enter the resulting quantity");
      }
      const uint64_t sum = (uint64_t)b.remaining_ul + e.added_ul;
      if (sum > kMaxQuantityUl) return result(false, "invalid_quantity", "resulting quantity above 100 L");
      next.remaining_ul = (uint32_t)sum;  // an uncertain estimate stays uncertain
    } else {
      if (!validQuantity(e.remaining_ul)) return result(false, "invalid_quantity", "quantity: at most 100 L");
      next.remaining_ul = e.remaining_ul;
      next.uncertainty = 0;
    }
    next.basis = kInvBasisEntered;
    break;
  }
  case kInvReplace:
    if (e.remaining_ul != kUnsetU32 && !validQuantity(e.remaining_ul)) {
      return result(false, "invalid_quantity", "quantity: at most 100 L");
    }
    next.remaining_ul = e.remaining_ul;
    next.basis = e.remaining_ul == kUnsetU32 ? kInvBasisUnknown : kInvBasisEntered;
    next.uncertainty = 0;
    break;
  case kInvRefillFull:
    if (b.capacity_ul == kUnsetU32) {
      // Unknown stays unknown: no capacity is invented to fill the bottle.
      return result(false, "capacity_not_configured", "set this bottle's full capacity first");
    }
    next.remaining_ul = b.capacity_ul;
    next.basis = kInvBasisEntered;
    next.uncertainty = 0;
    break;
  case kInvCorrect:
    if (e.remaining_ul == kUnsetU32) {
      return result(false, "remaining_required", "enter the measured remaining quantity (0 allowed)");
    }
    if (!validQuantity(e.remaining_ul)) return result(false, "invalid_quantity", "quantity: at most 100 L");
    next.remaining_ul = e.remaining_ul;
    next.basis = kInvBasisEntered;
    next.uncertainty = 0;
    break;
  default:
    return result(false, "unknown_action", "configure, refill, refill_full, replace or correct");
  }
  if (next.capacity_ul != kUnsetU32 && next.remaining_ul != kUnsetU32 && next.remaining_ul > next.capacity_ul) {
    return result(false, "remaining_exceeds_capacity", "the remaining quantity cannot exceed the capacity");
  }
  if (next.capacity_ul != kUnsetU32 && next.low_ul != kUnsetU32 && next.low_ul > next.capacity_ul) {
    return result(false, "low_threshold_exceeds_capacity", "the low threshold cannot exceed the capacity");
  }
  ++next.revision;
  if (e.action != kInvConfigure || next.remaining_ul != b.remaining_ul) next.updated_utc_ms = utc_ms;
  b = next;
  ++inv->revision;
  return result(true, inventoryActionName(e.action), NULL);
}

// ===========================================================================
//  Consumption
// ===========================================================================
void inventoryActionIntent(InventoryState *inv, uint8_t pump, uint32_t action_id) {
  const int slot = bottleForPump(*inv, pump);
  if (slot < 0 || action_id == 0) return;
  BottleSlot &b = inv->slots[slot];
  b.run = kRunAction;
  b.run_action_id = action_id;
}

void inventoryActionOutcome(InventoryState *inv, uint32_t action_id, uint32_t estimated_ul, bool refused,
                            bool start_unconfirmed, int64_t utc_ms) {
  if (action_id == 0) return;
  for (int i = 0; i < kBottleCount; ++i) {
    BottleSlot &b = inv->slots[i];
    if (b.run != kRunAction || b.run_action_id != action_id) continue;
    b.run = kRunNone;
    b.run_action_id = 0;
    if (refused) return;
    if (start_unconfirmed) {
      b.uncertainty |= kInvUncStartUnconfirmed;
    } else if (estimated_ul == kUnsetU32) {
      b.uncertainty |= kInvUncRateUnknown;
    } else {
      consume(&b, estimated_ul, utc_ms);
    }
    return;
  }
}

uint8_t inventoryRecoverAfterBoot(InventoryState *inv) {
  uint8_t mask = 0;
  for (int i = 0; i < kBottleCount; ++i) {
    BottleSlot &b = inv->slots[i];
    if (b.run == kRunNone) continue;
    // The last persisted estimate is kept, explicitly uncertain: the run's
    // real duration before the reset is unknown and is not guessed.
    b.uncertainty |= kInvUncResetDuringRun;
    b.run = kRunNone;
    b.run_action_id = 0;
    mask |= (uint8_t)(1u << i);
  }
  return mask;
}

// ===========================================================================
//  Readiness
// ===========================================================================
uint8_t inventoryCheckDose(const InventoryState &inv, uint8_t pump, uint32_t amount_ul, uint8_t gate) {
  if (gate == kGateWarnOnly) return kDoseOk;
  const int slot = bottleForPump(inv, pump);
  if (slot < 0) return gate == kGateRequireKnown ? kDoseInventoryUnknown : kDoseOk;
  const BottleSlot &b = inv.slots[slot];
  if (bottleQuantityKnown(b) && b.remaining_ul < amount_ul) return kDoseBottleEmpty;
  if (gate == kGateRequireKnown && (!bottleQuantityKnown(b) || b.uncertainty != 0)) return kDoseInventoryUnknown;
  return kDoseOk;
}

// ===========================================================================
//  Persistence and JSON
// ===========================================================================
void inventoryEncode(ByteWriter &w, const InventoryState &inv) {
  w.u16(inv.revision);
  for (int i = 0; i < kBottleCount; ++i) {
    const BottleSlot &b = inv.slots[i];
    w.str(b.label, sizeof(b.label));
    w.u8(b.pump);
    w.u32(b.capacity_ul);
    w.u32(b.remaining_ul);
    w.u8(b.basis);
    w.u16(b.uncertainty);
    w.u32(b.low_ul);
    w.u16(b.revision);
    w.u8(b.run);
    w.u32(b.run_action_id);
    w.i64(b.updated_utc_ms);
  }
}

bool inventoryDecode(ByteReader &r, InventoryState *inv) {
  InventoryState out;
  inventoryInit(&out);
  out.revision = r.u16();
  for (int i = 0; i < kBottleCount; ++i) {
    BottleSlot &b = out.slots[i];
    r.str(b.label, sizeof(b.label));
    b.pump = r.u8();
    b.capacity_ul = r.u32();
    b.remaining_ul = r.u32();
    b.basis = r.u8();
    b.uncertainty = r.u16();
    b.low_ul = r.u32();
    b.revision = r.u16();
    b.run = r.u8();
    b.run_action_id = r.u32();
    b.updated_utc_ms = r.i64();
    if (b.pump != kNoPump && b.pump >= 4) return false;
    if (b.basis > kInvBasisEstimated || b.run > kRunManual) return false;
  }
  if (!r.ok) return false;
  for (int i = 0; i < kBottleCount; ++i) {
    for (int j = 0; j < i; ++j) {
      if (out.slots[i].pump != kNoPump && out.slots[i].pump == out.slots[j].pump) return false;
    }
  }
  *inv = out;
  return true;
}

void inventoryLiveClear(InventoryLive *live) { memset(live, 0, sizeof(*live)); }

void writeInventoryJson(JsonWriter &w, const InventoryState &inv, const InventoryLive &live) {
  w.beginObject();
  w.kvU64("revision", inv.revision);
  w.kvStr("estimate_basis", "commanded_on_time_x_calibrated_rate_not_measured_flow");
  w.key("bottles");
  w.beginArray();
  for (int i = 0; i < kBottleCount; ++i) {
    const BottleSlot &b = inv.slots[i];
    const bool assigned = b.pump < 4;
    const bool running_manual = assigned && (live.manual_running & (1u << b.pump)) != 0;
    const uint32_t unsaved = assigned ? live.unsaved_ul[b.pump] : 0;
    const bool known = bottleQuantityKnown(b);
    uint32_t estimate = kUnsetU32;
    if (known) estimate = unsaved >= b.remaining_ul ? 0 : b.remaining_ul - unsaved;
    uint16_t unc = b.uncertainty;
    if (running_manual && (live.rate_known & (1u << b.pump)) == 0) unc |= kInvUncRateUnknown;
    w.beginObject();
    w.kvStr("id", kBottleIds[i]);
    w.kvStrOrNull("label", b.label);
    w.kvStrOrNull("pump", assigned ? kPumpNames[b.pump] : NULL);
    w.kvStrOrNull("role", assigned ? pumpRoleName(live.pump_roles[b.pump]) : NULL);
    w.kvFixedU32OrNull("capacity_ml", b.capacity_ul, 3);
    w.kvFixedU32OrNull("remaining_ml", estimate, 3);
    w.kvFixedU32OrNull("saved_remaining_ml", known ? b.remaining_ul : kUnsetU32, 3);
    w.kvStr("basis", inventoryBasisName(b.basis));
    w.kvBool("uncertain", unc != 0);
    w.key("uncertainty");
    w.beginArray();
    for (int bit = 0; bit < 16; ++bit) {
      if (unc & (1u << bit)) w.valueStr(inventoryUncertaintyName((uint16_t)(1u << bit)));
    }
    w.endArray();
    w.kvFixedU32OrNull("low_ml", b.low_ul, 3);
    w.kvBool("low", known && b.low_ul != kUnsetU32 && estimate <= b.low_ul);
    w.kvBool("empty", known && estimate == 0);
    // The same judgement as a single field, including the live estimate, so a
    // logger never has to reconstruct it from a quantity and a threshold --
    // and never has to guess what `low:false` means on an unknown bottle.
    {
      BottleSlot shown = b;
      shown.remaining_ul = estimate;
      if (!known) shown.basis = kInvBasisUnknown;
      w.kvStr("level_state", bottleLevelName(bottleLevel(shown)));
    }
    w.kvStrOrNull("running", b.run != kRunNone ? inventoryRunName(b.run) : NULL);
    w.kvU64("revision", b.revision);
    w.kvI64OrNull("updated_utc_ms", b.updated_utc_ms);
    w.endObject();
  }
  w.endArray();
  w.endObject();
}

}  // namespace hc
