#include "hc_ledger.h"

#include <cstring>

namespace hc {

void loopWaitClear(LoopWait *w) {
  memset(w, 0, sizeof(*w));
  w->until_utc_ms = kNullI64;
}

uint32_t loopWaitRemainingMs(const LoopWait &w, uint16_t boot_seq, uint64_t now_ms, int64_t utc_ms) {
  if (w.boot == 0 || w.total_ms == 0) return 0;
  if (w.boot == boot_seq) {
    return now_ms >= w.until_mono_ms ? 0u : (uint32_t)(w.until_mono_ms - now_ms);
  }
  // A different boot: monotonic continuity is gone.
  if (w.until_utc_ms != kNullI64 && utc_ms != kNullI64) {
    if (utc_ms >= w.until_utc_ms) return 0;
    const int64_t left = w.until_utc_ms - utc_ms;
    return left > (int64_t)w.total_ms ? w.total_ms : (uint32_t)left;
  }
  // No usable clock either: serve the whole wait again from this boot, so it
  // can only end later than it really would, never earlier.
  return now_ms >= (uint64_t)w.total_ms ? 0u : (uint32_t)(w.total_ms - now_ms);
}

void batchClear(BatchState *b) {
  memset(b, 0, sizeof(*b));
  b->phase = kPhaseIdle;
  b->prior_phase = kPhaseIdle;
  b->volume_confirm_utc_ms = kNullI64;
  b->created_utc_ms = kNullI64;
}

void ledgerInit(LedgerState *l) {
  memset(l, 0, sizeof(*l));
  for (int i = 0; i < 2; ++i) loopWaitClear(&l->loop_wait[i]);
  l->next_action_id = 1;
  l->next_op_id = 1;
  l->next_batch_seq = 1;
  batchClear(&l->batch);
  inventoryInit(&l->inventory);
}

// ===========================================================================
//  Encoding
// ===========================================================================
namespace {

// Encoded ActionEntry, identical in formats 1 and 2: ids 8, boot 2, six u8
// fields 6, two 64-bit times 16, eight u32 fields 32.
const size_t kEntryBytes = 64;
const size_t kEntryOutcomeOffset = 13;  // action_id 4 + op_id 4 + boot_seq 2 + pump, role, kind

void encodeEntry(ByteWriter &w, const ActionEntry &e) {
  w.u32(e.action_id);
  w.u32(e.op_id);
  w.u16(e.boot_seq);
  w.u8(e.pump);
  w.u8(e.role);
  w.u8(e.kind);
  w.u8(e.outcome);
  w.u8(e.into_reservoir);
  w.u8(e.stage);
  w.u64(e.intent_mono_ms);
  w.i64(e.intent_utc_ms);
  w.u32(e.bucket_hour);
  w.u32(e.requested_ul);
  w.u32(e.commanded_ms);
  w.u32(e.elapsed_ms);
  w.u32(e.estimated_ul);
  w.u32(e.reserved_ul);
  w.u32(e.config_revision);
  w.u32(e.batch_seq);
}

void decodeEntry(ByteReader &r, ActionEntry *e) {
  e->action_id = r.u32();
  e->op_id = r.u32();
  e->boot_seq = r.u16();
  e->pump = r.u8();
  e->role = r.u8();
  e->kind = r.u8();
  e->outcome = r.u8();
  e->into_reservoir = r.u8();
  e->stage = r.u8();
  e->intent_mono_ms = r.u64();
  e->intent_utc_ms = r.i64();
  e->bucket_hour = r.u32();
  e->requested_ul = r.u32();
  e->commanded_ms = r.u32();
  e->elapsed_ms = r.u32();
  e->estimated_ul = r.u32();
  e->reserved_ul = r.u32();
  e->config_revision = r.u32();
  e->batch_seq = r.u32();
}

void encodeBatch(ByteWriter &w, const BatchState &b) {
  w.u8(b.active);
  w.u32(b.batch_seq);
  w.str(b.batch_id, sizeof(b.batch_id));
  w.u8(b.mode);
  w.u8(b.phase);
  w.u8(b.prior_phase);
  w.u8(b.hold_reason);
  w.u8(b.reset_phase);
  w.u8(b.reset_hold_reason);
  w.u8(b.startup_done);
  w.u8(b.startup_stages);
  w.u8(b.startup_next_stage);
  w.u8(b.startup_next_second);
  w.u32(b.startup_a_total_ul);
  w.u32(b.startup_b_total_ul);
  w.u32(b.volume_ml);
  w.u8(b.volume_basis);
  w.u16(b.volume_confirm_boot);
  w.u64(b.volume_confirm_mono_ms);
  w.i64(b.volume_confirm_utc_ms);
  w.u16(b.created_boot);
  w.i64(b.created_utc_ms);
  w.u32(b.created_config_revision);
  for (int i = 0; i < 4; ++i) w.u32(b.pump_est_ul[i]);
  for (int i = 0; i < 4; ++i) w.u32(b.pump_uncertain_ul[i]);
  w.u32(b.ph_pulses);
  w.u32(b.ec_increments);
  w.u32(b.feeds);
  w.u32(b.last_feed_occurrence);
  w.u8(b.last_ph_direction);
  w.u16(b.last_ph_boot);
  w.u64(b.last_ph_mono_ms);
  w.u8(b.ineffective_count);
  w.str(b.create_request_id, sizeof(b.create_request_id));
  w.u8(b.manual_intervention);
  w.u8(b.manual_pumps_used);
  w.u8(b.phase_index);
  // The recipe this session was created with, so a template edit cannot reach
  // a session already under way.
  w.u32(b.recipe.id);
  w.str(b.recipe.name, sizeof(b.recipe.name));
  w.u8(b.recipe.phase_count);
  w.u16(b.recipe.ratio_a);
  w.u16(b.recipe.ratio_b);
  for (int i = 0; i < kEcPhaseMax; ++i) {
    w.u16(b.recipe.phases[i].days);
    w.i32(b.recipe.phases[i].target_uscm);
    w.u16(b.recipe.phases[i].ratio_a);
    w.u16(b.recipe.phases[i].ratio_b);
  }
  w.u8(b.recipe.b_first);
  // Format 5: the same instant on the creating boot's monotonic clock, and how
  // the age is currently known.
  w.u64(b.created_mono_ms);
  w.u8(b.age_basis);
}

void decodeBatch(ByteReader &r, BatchState *b, uint16_t version) {
  b->active = r.u8();
  b->batch_seq = r.u32();
  r.str(b->batch_id, sizeof(b->batch_id));
  b->mode = r.u8();
  b->phase = r.u8();
  b->prior_phase = r.u8();
  b->hold_reason = r.u8();
  b->reset_phase = r.u8();
  b->reset_hold_reason = r.u8();
  b->startup_done = r.u8();
  b->startup_stages = r.u8();
  b->startup_next_stage = r.u8();
  b->startup_next_second = r.u8();
  b->startup_a_total_ul = r.u32();
  b->startup_b_total_ul = r.u32();
  b->volume_ml = r.u32();
  b->volume_basis = r.u8();
  b->volume_confirm_boot = r.u16();
  b->volume_confirm_mono_ms = r.u64();
  b->volume_confirm_utc_ms = r.i64();
  b->created_boot = r.u16();
  b->created_utc_ms = r.i64();
  b->created_config_revision = r.u32();
  for (int i = 0; i < 4; ++i) b->pump_est_ul[i] = r.u32();
  for (int i = 0; i < 4; ++i) b->pump_uncertain_ul[i] = r.u32();
  b->ph_pulses = r.u32();
  b->ec_increments = r.u32();
  b->feeds = r.u32();
  b->last_feed_occurrence = r.u32();
  b->last_ph_direction = r.u8();
  b->last_ph_boot = r.u16();
  b->last_ph_mono_ms = r.u64();
  b->ineffective_count = r.u8();
  r.str(b->create_request_id, sizeof(b->create_request_id));
  if (version >= 2) {
    b->manual_intervention = r.u8();
    b->manual_pumps_used = r.u8();
  } else {
    b->manual_intervention = 0;
    b->manual_pumps_used = 0;
  }
  // Format 3 appends the EC phase last applied. An older ledger starts at
  // phase 0, which is reported as a transition once and never replayed.
  b->phase_index = version >= 3 ? r.u8() : 0;
  // Format 4 appends the session's recipe snapshot. An older session has
  // none: recipe.id stays 0 and the engine falls back to the selected
  // template, reporting that the snapshot could not be reconstructed rather
  // than inventing one.
  memset(&b->recipe, 0, sizeof(b->recipe));
  if (version >= 4) {
    b->recipe.id = r.u32();
    r.str(b->recipe.name, sizeof(b->recipe.name));
    b->recipe.phase_count = r.u8();
    b->recipe.ratio_a = r.u16();
    b->recipe.ratio_b = r.u16();
    for (int i = 0; i < kEcPhaseMax; ++i) {
      b->recipe.phases[i].days = r.u16();
      b->recipe.phases[i].target_uscm = r.i32();
      b->recipe.phases[i].ratio_a = r.u16();
      b->recipe.phases[i].ratio_b = r.u16();
    }
    b->recipe.b_first = r.u8();
  }
  // Format 5 appends the monotonic anchor. An older session has none: if it
  // carries a calendar anchor its age is still exact, and if it does not, its
  // age is unresolved rather than invented.
  b->created_mono_ms = 0;
  if (version >= 5) {
    b->created_mono_ms = r.u64();
    b->age_basis = r.u8();
  } else {
    b->age_basis = b->active ? (b->created_utc_ms != kNullI64 ? (uint8_t)kAgeCalendar
                                                              : (uint8_t)kAgeUnresolved)
                             : (uint8_t)kAgeNone;
  }
}

// Format 1 kept up to 32 actions. Every unresolved uncertain action is kept
// first (newest first, at most eight), then the newest resolved ones; the
// result stays in chronological order.
bool decodeRingV1(ByteReader &r, uint8_t count, LedgerState *l) {
  if (count > kLedgerRingV1) return false;
  const size_t start = r.at;
  if (!r.room(kEntryBytes * count)) return false;
  bool keep[kLedgerRingV1];
  for (int i = 0; i < kLedgerRingV1; ++i) keep[i] = false;
  uint8_t kept = 0;
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = (int)count - 1; i >= 0 && kept < kLedgerRing; --i) {
      if (keep[i]) continue;
      const bool uncertain = outcomeUncertain(r.buf[start + (size_t)i * kEntryBytes + kEntryOutcomeOffset]);
      if ((pass == 0) != uncertain) continue;
      keep[i] = true;
      ++kept;
    }
  }
  uint8_t n = 0;
  for (uint8_t i = 0; i < count; ++i) {
    if (!keep[i]) continue;
    ByteReader er(r.buf + start + (size_t)i * kEntryBytes, kEntryBytes);
    decodeEntry(er, &l->ring[n++]);
  }
  l->ring_head = 0;
  l->ring_count = n;
  r.at = start + kEntryBytes * count;
  return true;
}

}  // namespace

size_t encodeLedger(const LedgerState &l, uint8_t *out, size_t cap) {
  if (cap < 8) return 0;
  ByteWriter w(out, cap - 4);
  w.u16(kLedgerFormatVersion);
  w.u32(l.next_action_id);
  w.u32(l.next_op_id);
  w.u32(l.next_batch_seq);
  encodeBatch(w, l.batch);
  w.u8(l.ring_count);
  for (uint8_t i = 0; i < l.ring_count; ++i) {
    encodeEntry(w, l.ring[(l.ring_head + i) % kLedgerRing]);
  }
  w.u16(l.buckets.boot_seq);
  w.u32(l.buckets.base_hour);
  for (int i = 0; i < kBudgetBuckets; ++i) {
    for (int p = 0; p < 4; ++p) w.u32(l.buckets.ul[i][p]);
    w.u8(l.buckets.ph_pulses[i]);
    w.u8(l.buckets.feeds[i]);
  }
  inventoryEncode(w, l.inventory);
  for (int i = 0; i < 2; ++i) {
    w.u16(l.loop_wait[i].boot);
    w.u64(l.loop_wait[i].until_mono_ms);
    w.i64(l.loop_wait[i].until_utc_ms);
    w.u32(l.loop_wait[i].total_ms);
  }
  if (!w.ok) return 0;
  const uint32_t crc = crc32(out, w.at);
  size_t at = w.at;
  for (int i = 0; i < 4; ++i) out[at++] = (uint8_t)((crc >> (8 * i)) & 0xFF);
  return at;
}

bool decodeLedger(const uint8_t *in, size_t len, LedgerState *out) {
  if (len < 8) return false;
  uint32_t stored = 0;
  for (int i = 0; i < 4; ++i) stored |= (uint32_t)in[len - 4 + i] << (8 * i);
  if (crc32(in, len - 4) != stored) return false;
  LedgerState l;
  ledgerInit(&l);
  ByteReader r(in, len - 4);
  const uint16_t version = r.u16();
  if (version < 1 || version > kLedgerFormatVersion) return false;
  l.next_action_id = r.u32();
  l.next_op_id = r.u32();
  l.next_batch_seq = r.u32();
  decodeBatch(r, &l.batch, version);
  const uint8_t count = r.u8();
  if (version == 1) {
    if (!decodeRingV1(r, count, &l)) return false;
  } else {
    if (count > kLedgerRing) return false;
    for (uint8_t i = 0; i < count; ++i) decodeEntry(r, &l.ring[i]);
    l.ring_head = 0;
    l.ring_count = count;
  }
  l.buckets.boot_seq = r.u16();
  l.buckets.base_hour = r.u32();
  for (int i = 0; i < kBudgetBuckets; ++i) {
    for (int p = 0; p < 4; ++p) l.buckets.ul[i][p] = r.u32();
    l.buckets.ph_pulses[i] = r.u8();
    l.buckets.feeds[i] = r.u8();
  }
  if (version >= 2 && !inventoryDecode(r, &l.inventory)) return false;
  // Format 4 appends the two loop waits. An older ledger has none: nothing is
  // pending, which is what a node that never knew about them was doing.
  if (version >= 4) {
    for (int i = 0; i < 2; ++i) {
      l.loop_wait[i].boot = r.u16();
      l.loop_wait[i].until_mono_ms = r.u64();
      l.loop_wait[i].until_utc_ms = r.i64();
      l.loop_wait[i].total_ms = r.u32();
    }
  }
  if (!r.atEnd()) return false;
  *out = l;
  return true;
}

// ===========================================================================
//  Ring
// ===========================================================================
bool ledgerHasRoom(const LedgerState &l) {
  if (l.ring_count < kLedgerRing) return true;
  for (uint8_t i = 0; i < l.ring_count; ++i) {
    if (!outcomeUncertain(l.ring[(l.ring_head + i) % kLedgerRing].outcome)) return true;
  }
  return false;
}

uint8_t ledgerUncertainCount(const LedgerState &l) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < l.ring_count; ++i) {
    const uint8_t o = l.ring[(l.ring_head + i) % kLedgerRing].outcome;
    if (o == kOutInterrupted || o == kOutUncertainReboot) ++n;
  }
  return n;
}

ActionEntry *ledgerAppend(LedgerState *l, const ActionEntry &e) {
  if (l->ring_count == kLedgerRing) {
    // Evict the oldest RESOLVED entry. Budgets live in the hourly buckets, so
    // dropping the detail row never erases dose accounting.
    int victim = -1;
    for (uint8_t i = 0; i < l->ring_count; ++i) {
      if (!outcomeUncertain(l->ring[(l->ring_head + i) % kLedgerRing].outcome)) {
        victim = i;
        break;
      }
    }
    if (victim < 0) return NULL;
    for (uint8_t i = (uint8_t)victim; i > 0; --i) {
      l->ring[(l->ring_head + i) % kLedgerRing] = l->ring[(l->ring_head + i - 1) % kLedgerRing];
    }
    l->ring_head = (uint8_t)((l->ring_head + 1) % kLedgerRing);
    --l->ring_count;
  }
  const uint8_t idx = (uint8_t)((l->ring_head + l->ring_count) % kLedgerRing);
  l->ring[idx] = e;
  ++l->ring_count;
  return &l->ring[idx];
}

ActionEntry *ledgerFind(LedgerState *l, uint32_t action_id) {
  if (action_id == 0) return NULL;
  for (uint8_t i = 0; i < l->ring_count; ++i) {
    ActionEntry *e = &l->ring[(l->ring_head + i) % kLedgerRing];
    if (e->action_id == action_id) return e;
  }
  return NULL;
}

const ActionEntry *ledgerFindConst(const LedgerState &l, uint32_t action_id) {
  if (action_id == 0) return NULL;
  for (uint8_t i = 0; i < l.ring_count; ++i) {
    const ActionEntry *e = &l.ring[(l.ring_head + i) % kLedgerRing];
    if (e->action_id == action_id) return e;
  }
  return NULL;
}

const ActionEntry *ledgerAt(const LedgerState &l, uint8_t index_from_oldest) {
  if (index_from_oldest >= l.ring_count) return NULL;
  return &l.ring[(l.ring_head + index_from_oldest) % kLedgerRing];
}

// ===========================================================================
//  Budget buckets
// ===========================================================================
namespace {

void shiftBuckets(BudgetBuckets *b, uint32_t shift) {
  if (shift == 0) return;
  if (shift >= kBudgetBuckets) {
    memset(b->ul, 0, sizeof(b->ul));
    memset(b->ph_pulses, 0, sizeof(b->ph_pulses));
    memset(b->feeds, 0, sizeof(b->feeds));
    return;
  }
  for (int i = kBudgetBuckets - 1; i >= 0; --i) {
    const int src = i - (int)shift;
    if (src >= 0) {
      for (int p = 0; p < 4; ++p) b->ul[i][p] = b->ul[src][p];
      b->ph_pulses[i] = b->ph_pulses[src];
      b->feeds[i] = b->feeds[src];
    } else {
      for (int p = 0; p < 4; ++p) b->ul[i][p] = 0;
      b->ph_pulses[i] = 0;
      b->feeds[i] = 0;
    }
  }
}

uint32_t satAdd(uint32_t a, int64_t delta) {
  int64_t v = (int64_t)a + delta;
  if (v < 0) return 0;
  if (v > 0xFFFFFFFEll) return 0xFFFFFFFEu;
  return (uint32_t)v;
}

}  // namespace

void budgetsAdvance(BudgetBuckets *b, const TimeRef &now) {
  const uint32_t h = hourIndex(now.mono_ms);
  if (b->boot_seq != now.boot_seq) {
    // Unknown elapsed time across the reset: collapse everything into the
    // first hour of this boot. Contributions can only expire later than real.
    for (int p = 0; p < 4; ++p) {
      uint64_t sum = 0;
      for (int i = 0; i < kBudgetBuckets; ++i) sum += b->ul[i][p];
      b->ul[0][p] = sum > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)sum;
      for (int i = 1; i < kBudgetBuckets; ++i) b->ul[i][p] = 0;
    }
    uint32_t ph = 0, feeds = 0;
    for (int i = 0; i < kBudgetBuckets; ++i) {
      ph += b->ph_pulses[i];
      feeds += b->feeds[i];
      b->ph_pulses[i] = 0;
      b->feeds[i] = 0;
    }
    b->ph_pulses[0] = (uint8_t)(ph > 255 ? 255 : ph);
    b->feeds[0] = (uint8_t)(feeds > 255 ? 255 : feeds);
    b->boot_seq = now.boot_seq;
    b->base_hour = 0;
  }
  if (h > b->base_hour) {
    shiftBuckets(b, h - b->base_hour);
    b->base_hour = h;
  }
}

void budgetsAddAt(BudgetBuckets *b, const TimeRef &now, uint16_t entry_boot, uint32_t entry_hour,
                  int pump, int64_t delta_ul, int ph_delta, int feed_delta) {
  budgetsAdvance(b, now);
  // Entries from an earlier boot were merged into hour 0 of this boot.
  uint32_t hour = entry_boot == now.boot_seq ? entry_hour : 0;
  if (hour > b->base_hour) hour = b->base_hour;
  const uint32_t age = b->base_hour - hour;
  if (age >= kBudgetBuckets) return;  // already expired from the window
  if (pump >= 0 && pump < 4) b->ul[age][pump] = satAdd(b->ul[age][pump], delta_ul);
  int ph = (int)b->ph_pulses[age] + ph_delta;
  b->ph_pulses[age] = (uint8_t)(ph < 0 ? 0 : (ph > 255 ? 255 : ph));
  int fd = (int)b->feeds[age] + feed_delta;
  b->feeds[age] = (uint8_t)(fd < 0 ? 0 : (fd > 255 ? 255 : fd));
}

BudgetUsage ledgerUsage(LedgerState *l, int pump, const TimeRef &now) {
  BudgetUsage u;
  u.hour_ul = 0;
  u.day_ul = 0;
  u.batch_ul = 0;
  budgetsAdvance(&l->buckets, now);
  if (pump < 0 || pump > 3) return u;
  uint64_t day = 0;
  for (int i = 0; i < kBudgetBuckets; ++i) day += l->buckets.ul[i][pump];
  const uint64_t hour = (uint64_t)l->buckets.ul[0][pump] + l->buckets.ul[1][pump];
  u.hour_ul = hour > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)hour;
  u.day_ul = day > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)day;
  if (l->batch.active) {
    const uint64_t batch = (uint64_t)l->batch.pump_est_ul[pump] + l->batch.pump_uncertain_ul[pump];
    u.batch_ul = batch > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)batch;
  }
  return u;
}

uint32_t ledgerPhPulses24h(LedgerState *l, const TimeRef &now) {
  budgetsAdvance(&l->buckets, now);
  uint32_t n = 0;
  for (int i = 0; i < kBudgetBuckets; ++i) n += l->buckets.ph_pulses[i];
  return n;
}

uint32_t ledgerFeeds24h(LedgerState *l, const TimeRef &now) {
  budgetsAdvance(&l->buckets, now);
  uint32_t n = 0;
  for (int i = 0; i < kBudgetBuckets; ++i) n += l->buckets.feeds[i];
  return n;
}

// ===========================================================================
//  Intent / outcome / reconciliation / recovery
// ===========================================================================
ActionEntry *ledgerRecordIntent(LedgerState *l, const TimeRef &now, int64_t utc_ms,
                                uint8_t pump, uint8_t role, uint8_t kind, uint8_t into_reservoir,
                                uint8_t stage, uint32_t requested_ul, uint32_t commanded_ms,
                                uint32_t op_id, uint32_t config_revision) {
  if (!ledgerHasRoom(*l)) return NULL;
  ActionEntry e;
  memset(&e, 0, sizeof(e));
  e.action_id = l->next_action_id;
  e.op_id = op_id;
  e.boot_seq = now.boot_seq;
  e.pump = pump;
  e.role = role;
  e.kind = kind;
  e.outcome = kOutIntent;
  e.into_reservoir = into_reservoir;
  e.stage = stage;
  e.intent_mono_ms = now.mono_ms;
  e.intent_utc_ms = utc_ms;
  e.bucket_hour = hourIndex(now.mono_ms);
  e.requested_ul = requested_ul;
  e.commanded_ms = commanded_ms;
  e.elapsed_ms = kUnsetU32;
  e.estimated_ul = kUnsetU32;
  e.reserved_ul = into_reservoir ? requested_ul : 0;
  e.config_revision = config_revision;
  e.batch_seq = l->batch.active ? l->batch.batch_seq : 0;

  ActionEntry *slot = ledgerAppend(l, e);
  if (slot == NULL) return NULL;
  ++l->next_action_id;
  if (l->next_action_id == 0) l->next_action_id = 1;

  // Whatever the destination, the liquid comes out of the bottle feeding this
  // pump: its run marker is persisted together with the intent.
  inventoryActionIntent(&l->inventory, pump, slot->action_id);

  if (into_reservoir) {
    const int ph = kind == kKindPhCorrection ? 1 : 0;
    const int feed = kind == kKindFeedA ? 1 : 0;
    budgetsAddAt(&l->buckets, now, now.boot_seq, slot->bucket_hour, pump, (int64_t)requested_ul, ph, feed);
    if (l->batch.active) {
      // Reserved into the batch as uncertain until the outcome is known.
      l->batch.pump_uncertain_ul[pump] += requested_ul;
    }
  }
  return slot;
}

bool ledgerRecordOutcome(LedgerState *l, const TimeRef &now, uint32_t action_id, uint8_t outcome,
                         uint32_t measured_elapsed_ms, uint32_t rate_ul_per_s, int64_t utc_ms) {
  ActionEntry *e = ledgerFind(l, action_id);
  if (e == NULL || e->outcome != kOutIntent) return false;
  e->elapsed_ms = measured_elapsed_ms;
  const bool in_batch = l->batch.active && e->batch_seq == l->batch.batch_seq;
  if (outcome == kOutRefused) {
    e->outcome = kOutRefused;
    e->estimated_ul = 0;
    if (e->into_reservoir) {
      const int ph = e->kind == kKindPhCorrection ? -1 : 0;
      const int feed = e->kind == kKindFeedA ? -1 : 0;
      budgetsAddAt(&l->buckets, now, e->boot_seq, e->bucket_hour, e->pump, -(int64_t)e->reserved_ul, ph, feed);
      if (in_batch) {
        uint32_t &u = l->batch.pump_uncertain_ul[e->pump];
        u = u >= e->reserved_ul ? u - e->reserved_ul : 0;
      }
    }
    e->reserved_ul = 0;
    inventoryActionOutcome(&l->inventory, action_id, 0, true, false, utc_ms);
    return true;
  }
  const bool elapsed_known = measured_elapsed_ms != kUnsetU32;
  const uint32_t est = elapsed_known ? volumeForDuration(measured_elapsed_ms, rate_ul_per_s) : kUnsetU32;
  e->estimated_ul = est;
  inventoryActionOutcome(&l->inventory, action_id, est, false, !elapsed_known, utc_ms);
  if (outcome == kOutCompleted && est != kUnsetU32) {
    e->outcome = kOutCompleted;
    if (e->into_reservoir) {
      // Conservative adjustment: never release below the measured estimate.
      const int64_t delta = (int64_t)est - (int64_t)e->reserved_ul;
      budgetsAddAt(&l->buckets, now, e->boot_seq, e->bucket_hour, e->pump, delta, 0, 0);
      if (in_batch) {
        uint32_t &u = l->batch.pump_uncertain_ul[e->pump];
        u = u >= e->reserved_ul ? u - e->reserved_ul : 0;
        l->batch.pump_est_ul[e->pump] += est;
      }
      e->reserved_ul = est;
    }
    return true;
  }
  // Interrupted (or completed without a usable rate): the measured ON time is
  // an estimate at best, so the full reservation stays in force.
  e->outcome = kOutInterrupted;
  return true;
}

bool ledgerReconcile(LedgerState *l, const TimeRef &now, uint32_t action_id, uint32_t estimated_ul) {
  ActionEntry *e = ledgerFind(l, action_id);
  if (e == NULL) return false;
  if (e->outcome != kOutInterrupted && e->outcome != kOutUncertainReboot) return false;
  if (estimated_ul > e->requested_ul) return false;
  const bool in_batch = l->batch.active && e->batch_seq == l->batch.batch_seq;
  if (e->into_reservoir) {
    const int64_t delta = (int64_t)estimated_ul - (int64_t)e->reserved_ul;
    budgetsAddAt(&l->buckets, now, e->boot_seq, e->bucket_hour, e->pump, delta, 0, 0);
    if (in_batch) {
      uint32_t &u = l->batch.pump_uncertain_ul[e->pump];
      u = u >= e->reserved_ul ? u - e->reserved_ul : 0;
      l->batch.pump_est_ul[e->pump] += estimated_ul;
    }
    e->reserved_ul = estimated_ul;
  }
  e->estimated_ul = estimated_ul;
  e->outcome = kOutReconciled;
  return true;
}

RecoveryReport ledgerRecoverAfterBoot(LedgerState *l, uint16_t new_boot_seq) {
  RecoveryReport rep;
  memset(&rep, 0, sizeof(rep));
  for (uint8_t i = 0; i < l->ring_count; ++i) {
    ActionEntry *e = &l->ring[(l->ring_head + i) % kLedgerRing];
    if (e->outcome == kOutIntent) {
      // Intent persisted, outcome never recorded: the pump may have run for
      // any part of its commanded time. Keep the whole reservation.
      e->outcome = kOutUncertainReboot;
      ++rep.uncertain_actions;
      if (e->pump < 4) rep.uncertain_ul[e->pump] += e->reserved_ul;
      rep.last_uncertain_action_id = e->action_id;
    } else if (e->outcome == kOutInterrupted) {
      ++rep.uncertain_actions;
      if (e->pump < 4) rep.uncertain_ul[e->pump] += e->reserved_ul;
      rep.last_uncertain_action_id = e->action_id;
    }
  }
  (void)new_boot_seq;
  rep.bottles_uncertain = inventoryRecoverAfterBoot(&l->inventory);
  BatchState &b = l->batch;
  if (b.active) {
    rep.batch_was_active = 1;
    const uint8_t p = b.phase;
    if (p != kPhaseRecoveryHold) {
      // Remember exactly what was in force: an unresolved fault hold or pause
      // must still be in force after the operator reviews the recovery.
      b.reset_phase = p;
      b.reset_hold_reason = b.hold_reason;
      if (p == kPhaseBaseline || p == kPhaseStartup || p == kPhaseMaintenance) {
        b.prior_phase = p;
      }
    }
    rep.prior_phase = b.prior_phase;
    b.phase = kPhaseRecoveryHold;
    b.hold_reason = rep.uncertain_actions > 0 ? kHoldActionInterrupted : kHoldBootRecovery;
  }
  return rep;
}

}  // namespace hc
