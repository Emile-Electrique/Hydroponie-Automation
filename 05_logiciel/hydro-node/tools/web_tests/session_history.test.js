// Node tests for web/session_history.js — the browser's one-hour graph buffer.
// Run: node tools/web_tests/session_history.test.js
'use strict';

const assert = require('assert');
const path = require('path');

const SessionHistory = require(path.join(__dirname, '..', '..', 'web', 'session_history.js'));

const BOOT_A = 'a'.repeat(32);
const BOOT_B = 'b'.repeat(32);

// One live snapshot with the firmware's shape (src/web_json.cpp).
function live(o) {
  const d = Object.assign({
    boot: BOOT_A, cycles: 1, uptime: 100, ph: 5.8, phValid: true, phMono: null,
    ec: 1.5, ecValid: true, ecMono: null, ecEnabled: true, age: 100,
    events: [], seq: 0, period: 2000, livePeriod: 2000, maxAge: 10000,
  }, o);
  const phMono = d.phMono === null ? d.cycles * 2 : d.phMono;
  const ecMono = d.ecMono === null ? d.cycles * 2 + 0.07 : d.ecMono;
  return {
    node: { boot_id: d.boot, uptime_s: d.uptime },
    live: { period_ms: d.livePeriod, max_sensor_age_ms: d.maxAge },
    sensors: {
      cycles: d.cycles,
      period_ms: d.period,
      ph: { value: d.ph, valid: d.phValid, age_ms: d.age, mono_s: phMono },
      ec_ms_cm: { value: d.ec, valid: d.ecValid, age_ms: d.age + 70, mono_s: ecMono, enabled: d.ecEnabled },
    },
    recent_events: d.events,
    recent_event_seq: d.seq,
  };
}

const tests = [];
const test = (name, fn) => tests.push({ name, fn });
const T0 = 1_700_000_000_000;

test('one point per acquisition cycle, not per push', () => {
  const h = SessionHistory.create();
  h.ingest(live({ cycles: 5, uptime: 10 }), T0);
  h.ingest(live({ cycles: 5, uptime: 12 }), T0 + 2000);   // same cycle pushed again
  h.ingest(live({ cycles: 6, uptime: 14 }), T0 + 4000);
  assert.strictEqual(h.stats().points, 2);
  const s = h.series();
  assert.deepStrictEqual(s.phOk, [5.8, 5.8]);
  // x is the acquisition instant: receipt minus the age the node reported.
  assert.ok(Math.abs(s.x[0] - (T0 - 100) / 1000) < 1e-6);
});

test('acquisition stalls while snapshots keep arriving: a gap, not a line', () => {
  const h = SessionHistory.create();
  h.ingest(live({ cycles: 1, uptime: 2 }), T0);
  h.ingest(live({ cycles: 2, uptime: 4 }), T0 + 2000);
  // Snapshots continue for 30 s with an unchanged sensor cycle.
  for (let i = 1; i <= 15; i++) h.ingest(live({ cycles: 2, uptime: 4 + 2 * i }), T0 + 2000 + i * 2000);
  assert.strictEqual(h.stats().points, 2, 'a repeated cycle never adds a point');
  assert.strictEqual(h.stats().gaps, 1, 'the acquisition outage is recorded');
  h.ingest(live({ cycles: 3, uptime: 36 }), T0 + 34000);
  const s = h.series();
  // The resumed trace is separated by an explicit null: no line spans the outage.
  const nulls = s.phOk.filter((v) => v === null).length;
  assert.strictEqual(nulls, 1);
  assert.strictEqual(s.x.length, 4);
  assert.strictEqual(s.phOk[2], null);
});

test('per-channel freshness: an EC update never refreshes a stale pH', () => {
  const h = SessionHistory.create();
  h.ingest(live({ cycles: 1, uptime: 2, phMono: 2, ecMono: 2 }), T0);
  // New cycle, EC moved on, pH's own acquisition timestamp did not.
  h.ingest(live({ cycles: 2, uptime: 4, ph: 5.9, phMono: 2, ec: 1.6, ecMono: 4 }), T0 + 2000);
  const s = h.series();
  assert.strictEqual(s.phOk[1], null, 'pH has no value for a cycle it did not acquire');
  assert.strictEqual(s.phBad[1], null, 'and it is not shown as an invalid reading either');
  assert.strictEqual(s.ecOk[1], 1.6, 'EC keeps its own fresh value');
});

test('invalid and stale values are drawn apart; unknown stays null, never zero', () => {
  const h = SessionHistory.create();
  h.ingest(live({ cycles: 1, uptime: 2 }), T0);
  h.ingest(live({ cycles: 2, uptime: 4, ph: 3.2, phValid: false }), T0 + 2000);
  h.ingest(live({ cycles: 3, uptime: 6, ph: null }), T0 + 4000);
  const s = h.series();
  assert.deepStrictEqual(s.phOk, [5.8, null, null]);
  assert.deepStrictEqual(s.phBad, [null, 3.2, null]);
  assert.notStrictEqual(s.phOk[2], 0);
});

test('a reading older than max_sensor_age_ms is not treated as valid', () => {
  const h = SessionHistory.create();
  h.ingest(live({ cycles: 1, uptime: 2, maxAge: 4000 }), T0);
  h.ingest(live({ cycles: 2, uptime: 4, age: 9000, maxAge: 4000 }), T0 + 2000);
  const s = h.series();
  assert.strictEqual(s.phOk[1], null);
  assert.strictEqual(s.phBad[1], 5.8, 'kept, but visibly separate');
});

test('EC disabled: pH continues and EC is absent, never zero', () => {
  const h = SessionHistory.create();
  h.ingest(live({ cycles: 1, uptime: 2, ecEnabled: false, ec: null }), T0);
  h.ingest(live({ cycles: 2, uptime: 4, ecEnabled: false, ec: null }), T0 + 2000);
  const s = h.series();
  assert.deepStrictEqual(s.phOk, [5.8, 5.8]);
  assert.deepStrictEqual(s.ecOk, [null, null]);
  assert.deepStrictEqual(s.ecBad, [null, null]);
  assert.strictEqual(h.stats().ecDisabled, true);
});

test('a node restart marks a gap and never joins across it', () => {
  const h = SessionHistory.create();
  h.ingest(live({ cycles: 1, uptime: 2 }), T0);
  h.ingest(live({ cycles: 2, uptime: 4 }), T0 + 2000);
  h.ingest(live({ boot: BOOT_B, cycles: 1, uptime: 2 }), T0 + 4000);
  assert.strictEqual(h.stats().restarts, 1);
  assert.strictEqual(h.stats().gaps, 1);
  const s = h.series();
  assert.strictEqual(s.phOk[2], null, 'a null separates the boots');
  assert.strictEqual(s.x.length, 4);
});

test('an out-of-order snapshot is rejected: the view never rolls back', () => {
  const h = SessionHistory.create();
  h.ingest(live({ cycles: 5, uptime: 100 }), T0);
  const out = h.ingest(live({ cycles: 4, uptime: 90 }), T0 + 500);   // older snapshot arrives late
  assert.strictEqual(out.rejected, true);
  assert.strictEqual(out.added, false);
  assert.strictEqual(h.stats().points, 1);
  assert.strictEqual(h.stats().rejected, 1);
});

test('two hours at the default cadence leave only the last hour, within bounds', () => {
  const h = SessionHistory.create();
  const N = 3600;                        // 2 h at 2 s
  for (let i = 1; i <= N; i++) h.ingest(live({ cycles: i, uptime: 2 * i }), T0 + i * 2000);
  const st = h.stats();
  assert.ok(st.points <= st.capacity, `points ${st.points} > capacity ${st.capacity}`);
  assert.ok(st.coverageS <= 3600 + 5, `coverage ${st.coverageS}`);
  assert.ok(st.coverageS > 3500, `an hour should actually be retained, got ${st.coverageS}`);
  assert.ok(st.approxBytes < 200 * 1024, `memory bound ${st.approxBytes}`);
  const s = h.series();
  for (let i = 1; i < s.x.length; i++) assert.ok(s.x[i] > s.x[i - 1], 'the axis only moves forward');
});

test('two hours at the fastest supported cadence stay bounded', () => {
  const h = SessionHistory.create();
  const N = 7200;                        // 2 h at 1 s
  for (let i = 1; i <= N; i++) h.ingest(live({ cycles: i, uptime: i, period: 1000, livePeriod: 1000 }), T0 + i * 1000);
  const st = h.stats();
  assert.ok(st.points <= st.capacity);
  assert.ok(st.points >= 3500, `an hour at 1 s should fit, got ${st.points}`);
  assert.ok(st.coverageS <= 3600 + 5);
  assert.ok(st.approxBytes < 200 * 1024);
});

test('old history expires while disconnected, without any new data', () => {
  const h = SessionHistory.create();
  for (let i = 1; i <= 100; i++) h.ingest(live({ cycles: i, uptime: 2 * i }), T0 + i * 2000);
  assert.strictEqual(h.stats().points, 100);
  h.prune((T0 + 100 * 2000) / 1000 + 1800);          // 30 min later, still nothing received
  assert.strictEqual(h.stats().points, 100, 'inside the hour, everything is kept');
  h.prune((T0 + 100 * 2000) / 1000 + 3700);          // past the hour
  assert.strictEqual(h.stats().points, 0, 'a disconnected session does not freeze an old hour');
});

test('event markers are bounded and pruned with the retained range', () => {
  const h = SessionHistory.create({ maxMarkers: 10 });
  h.ingest(live({ cycles: 1, uptime: 2, seq: 0 }), T0);
  for (let i = 1; i <= 40; i++) {
    h.ingest(live({ cycles: 1 + i, uptime: 2 + 2 * i, seq: i, events: [{ seq: i, t_s: 2 * i, type: 'action_ended' }] }), T0 + i * 2000);
  }
  assert.ok(h.markers().length <= 10, `markers ${h.markers().length}`);
});

test('events already in the first snapshot are context, not session markers', () => {
  const h = SessionHistory.create();
  h.ingest(live({ cycles: 1, uptime: 200, seq: 7, events: [{ seq: 7, t_s: 5, type: 'boot' }] }), T0);
  assert.strictEqual(h.markers().length, 0);
  h.ingest(live({ cycles: 2, uptime: 202, seq: 8, events: [{ seq: 8, t_s: 201, type: 'action_ended' }] }), T0 + 2000);
  assert.strictEqual(h.markers().length, 1);
});

test('no measurement export exists on this module', () => {
  const h = SessionHistory.create();
  assert.strictEqual(typeof h.toCsv, 'undefined');
  for (const key of Object.keys(h)) assert.ok(!/csv|export|download|blob/i.test(key), `unexpected export helper: ${key}`);
});

let failed = 0;
for (const t of tests) {
  try {
    t.fn();
    console.log('  ok   ' + t.name);
  } catch (e) {
    failed++;
    console.log('  FAIL ' + t.name + '\n       ' + e.message);
  }
}
console.log(`\n${tests.length - failed}/${tests.length} session-history checks passed`);
process.exit(failed ? 1 : 0);
