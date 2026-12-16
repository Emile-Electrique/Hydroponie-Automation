// Browser mock of the node's local web interface, for UI testing on a PC.
//
// Serves web/ unchanged and a SIMULATED API with the firmware's JSON shapes
// (live document per src/web_json.cpp; configuration generated from hydro_core
// by gen_mock_data). The state machine is a simplified model of the dosing
// session, the light schedules and overrides, the circulation selection,
// output generations, TOUT ARRÊTER, schedule suspension and bottle edits: it
// is not the firmware and proves nothing about real outputs.
//
//   node tools/web_mock/server.js            (http://localhost:8787)
//   POST /mock/restart                       simulate a node restart (new boot_id)
//   POST /mock/migrated[?volume=L|clear=1]  restart as the first boot after rev 2.1 (format 2 -> 8)
//   POST /mock/silence?s=20                  stop answering for 20 s (graph gap)
//   POST /mock/mute?s=30                     WebSocket stays OPEN but sends nothing
//   POST /mock/drop-ws                       close every WebSocket (the page reconnects)
//   GET  /mock/stats[?reset=1]               full-status reads made by the page
//   GET  /mock/ap                            the access point: name, key kind (never the key), restarts
//   POST /mock/freeze?s=30                   snapshots keep flowing, acquisition stalls
//   POST /mock/period?ms=1000                change the published live cadence
//   POST /mock/ec?on=0                       EC input disabled in the configuration
//   POST /mock/flat?on=1                     perfectly flat readings
//   POST /mock/bump?object=profile           another operator edits that object
//   POST /mock/bump-bottle?bottle=bottle-1   another operator edits that bottle
//   POST /mock/interrupt                     cut the finite action now
//   POST /mock/refuse-dose?on=1              refuse the next finite actions
//   POST /mock/identity?other=1|0            ANOTHER controller answers at this address (other=0: back)
//   POST /mock/power-cut[?dose=1]            restart with the running session held for review (recovery_hold)
//   POST /mock/uncertain?n=8                 n actions of unknown outcome in the dose register (8 = full)
'use strict';

const http = require('http');
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const WEB = path.join(__dirname, '..', '..', 'web');
const TESTS = path.join(__dirname, '..', 'web_tests');
const PAGE_CSP = "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; " +
  "connect-src 'self' ws: wss:; frame-ancestors 'none'; base-uri 'none'; form-action 'self'";
const CONFIG = JSON.parse(fs.readFileSync(path.join(__dirname, 'config.json'), 'utf8'));
// The PHEC instrument (simulated): link, gates, operations, calibration.
const PHEC = require('./phec_mock').create(() => CONFIG.objects.sensor);
const PORT = Number(process.env.PORT || 8787);
const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'application/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8', '.txt': 'text/plain; charset=utf-8',
  '.svg': 'image/svg+xml', '.ico': 'image/x-icon', '.png': 'image/png' };

const OUTPUTS = [
  ['pump-1', 'Pompe P1 — GPIO4', 'pump', 4], ['pump-2', 'Pompe P2 — GPIO2', 'pump', 2], ['pump-3', 'Pompe P3 — GPIO15', 'pump', 15],
  ['pump-4', 'Pompe P4 — GPIO16', 'pump', 16], ['circulation-0', 'Circulation — GPIO25', 'circulation', 25],
  ['light-1', 'Lumière 1 — GPIO26', 'light', 26], ['light-2', 'Lumière 2 — GPIO27', 'light', 27],
  ['spare-mosfet-0', 'Sortie MOSFET libre — GPIO17 (non connectée)', 'spare', 17],
];

const round = (v, d) => (v === null ? null : Number(v.toFixed(d)));

function bottle(i, label, pump, capacity, remaining, basis) {
  return { id: `bottle-${i + 1}`, label, pump, capacity_ml: capacity, remaining_ml: remaining, basis, uncertainty: [], low_ml: 100, revision: 1, updated_ms: null };
}

const STATS = { status_reads: 0 };

let S;
function reset(keepManual) {
  const prev = S;
  S = {
    bootId: crypto.randomBytes(16).toString('hex'),
    startMs: Date.now(),
    generation: 1,
    owner: 'automatic',
    // Une session existe exactement pendant qu'elle tourne : Départ la crée
    // et la lance, Arrêter la termine. Il n'y a pas d'état intermédiaire.
    running: prev ? prev.running : true,
    sessionActive: prev ? prev.sessionActive : true,
    sessionStartMs: prev ? prev.sessionStartMs : Date.now() - 9 * 86400000,
    sessionRecipeId: prev ? prev.sessionRecipeId : CONFIG.objects.recipe.recipes[0].id,
    sessionSeq: prev ? prev.sessionSeq : 12,
    sessionId: prev ? prev.sessionId : 'b3-12',
    ageBasis: prev ? prev.ageBasis : 'calendar',
    phaseIndex: prev ? prev.phaseIndex : 1,
    // Les sorties suivent la configuration servie : la circulation n'est ON que
    // si elle est sélectionnée, et une lumière que si son horaire l'exige.
    commanded: [false, false, false, false, !!CONFIG.objects.schedule.circulation_on, true, true, false],
    latchedSince: new Array(8).fill(0),
    schedulesSuspended: prev ? prev.schedulesSuspended : false,
    review: prev ? prev.review : false,
    // 'recovery_hold' after a restart during a session, 'paused' once the
    // operator chose to continue, null otherwise (hc_engine.cpp opRecovery).
    recovery: prev ? prev.recovery : null,
    uncertain: prev ? prev.uncertain : [],
    recent: [],
    seq: 0,
    requests: new Map(),
    loopWait: prev ? prev.loopWait : { ec: 0, ph: 0 },
    controlRevision: prev ? prev.controlRevision : 17,
    // Réseau : un point d'accès est un état de marche normal. Le simulateur
    // part connecté ; /mock/wifi permet de rejouer les autres situations.
    net: prev ? prev.net : {
      phase: 'station', saved: true, ssid: 'LocalT', ip: '192.168.1.60',
      ap: false, apReadyMs: null, candidate: 'idle', candidateSsid: null,
    },
    clock: prev ? prev.clock : { quality: 'synced', sourceKind: 'time_server', setAtMs: Date.now() },
    // Level sensors (format 9): a simulated surface distance per tank, a
    // fault switch, and the median window the page reads.
    level: prev ? prev.level : { solution: { mm: 520, fault: null, noise: 1 }, reserve: { mm: 610, fault: null, noise: 2 } },
    rtc: prev ? prev.rtc : { present: true, valid: true, osf: false, writes: 0, writtenAt: null, driftMs: 400 },
    scanning: false,
    scanAtMs: 0,
    silenceUntil: 0,
    muteUntil: 0,
    freezeUntil: 0,
    frozenCycles: null,
    livePeriodMs: prev ? prev.livePeriodMs : 2000,
    cfgBump: prev ? prev.cfgBump : {},   // per-object revision offsets (another operator's edits)
    bootSeq: prev ? prev.bootSeq + 1 : 1,
    nextActionId: prev ? prev.nextActionId : 1000,
    actions: [],          // bounded ring of finished action outcomes, newest first
    activeDose: null,
    inventoryRevision: prev ? prev.inventoryRevision : 3,
    bottles: prev ? prev.bottles : [
      bottle(0, 'Nutriment A', 'pump-1', 1000, 742.5, 'estimated'),
      bottle(1, 'Nutriment B', 'pump-2', 1000, 760, 'estimated'),
      bottle(2, 'pH +', 'pump-3', null, null, 'unknown'),
      bottle(3, 'pH −', 'pump-4', 1000, 61, 'estimated'),
    ],
  };
  if (S.schedulesSuspended) S.commanded = new Array(8).fill(false);
  if (prev) {
    // A run cut by the restart leaves the bottle uncertain, never exact.
    prev.latchedSince.forEach((t, ch) => {
      const b = t && ch < 4 ? S.bottles.find((x) => x.pump === OUTPUTS[ch][0]) : null;
      if (b && !b.uncertainty.includes('reset_during_run')) b.uncertainty.push('reset_during_run');
    });
  }
}
reset(false);

const upS = () => (Date.now() - S.startMs) / 1000;

// Configuration revisions: the base from config.json plus whatever has been
// written (by this page or by the simulated second operator, /mock/bump).
const bumps = () => Object.values(S.cfgBump).reduce((a, b) => a + b, 0);
// Attente après dose, par boucle : armée quand une pompe s'arrête, elle
// bloque les deux bouteilles de cette boucle.
const PUMP_LOOP = { 'pump-1': 'ec', 'pump-2': 'ec', 'pump-3': 'ph', 'pump-4': 'ph' };
function loopOfPump(instance) { return PUMP_LOOP[instance] || null; }
function armWait(instance) {
  const loop = loopOfPump(instance);
  if (!loop) return;
  const p = CONFIG.objects.installation.pumps.find((x) => x.instance === instance);
  const wait = p && typeof p.post_dose_wait_s === 'number' ? p.post_dose_wait_s : 0;
  if (wait <= 0) return;
  const until = Date.now() + wait * 1000;
  if (until > (S.loopWait[loop] || 0)) S.loopWait[loop] = until;
}
function waitLeft(loop) {
  if (!loop) {
    const a = waitLeft('ec'), b = waitLeft('ph');
    if (a === null) return b;
    if (b === null) return a;
    return Math.max(a, b);
  }
  const left = (S.loopWait[loop] || 0) - Date.now();
  return left > 0 ? Math.ceil(left / 1000) : null;
}

const objectRevision = (name) => (CONFIG.objects[name] ? CONFIG.objects[name].revision : 1) + (S.cfgBump[name] || 0);
const configRevision = () => CONFIG.config_revision + bumps();

// Distance -> litres through a tank's calibration, as hc_tank does.
function tankVolume(cal, d) {
  const s = (cal.points || []).slice().sort((a, b) => a.volume_l - b.volume_l);
  if (cal.kind === 'none' || s.length < 2) return null;
  const lerp = (a, b) => a.volume_l + ((a.distance_mm - d) / (a.distance_mm - b.distance_mm)) * (b.volume_l - a.volume_l);
  let v, extra = false;
  if (d > s[0].distance_mm) { v = lerp(s[0], s[1]); extra = true; }
  else if (d < s[s.length - 1].distance_mm) { v = lerp(s[s.length - 2], s[s.length - 1]); extra = true; }
  else { let k = 1; while (k < s.length - 1 && d < s[k].distance_mm) ++k; v = lerp(s[k - 1], s[k]); }
  if (v < 0) { v = 0; extra = true; }
  return { v: Math.round(v * 1000) / 1000, extra };
}

function liveTanks() {
  return CONFIG.objects.tanks.tanks.map((t) => {
    const manual = t.id === 'solution' ? CONFIG.objects.control.reservoir_l : t.manual_l;
    const out = { id: t.id, name: t.name, source: t.source, capacity_l: t.capacity_l, low_alarm: false, high_alarm: false,
                  error: null, calibration: t.calibration.kind, calibration_usable: !!t.calibration.usable,
                  window: t.median_window, samples_ok: 0, samples_bad: 0 };
    if (t.source === 'manual') {
      const has = typeof manual === 'number';
      Object.assign(out, { state: has ? 'ok' : 'manual_unset', volume_l: has ? manual : null, usable: has, extrapolated: false,
                           filtered_mm: null, spread_mm: null, raw_mm: null, raw_valid: false, samples: 0, stable: false, age_ms: null });
    } else {
      const L = S.level[t.id];
      const n = (Math.sin(Date.now() / 700 + (t.id === 'reserve' ? 2 : 0)) * L.noise);
      const raw = Math.round(L.mm + n);
      if (L.fault) {
        Object.assign(out, { state: 'sensor_fault', volume_l: null, usable: false, extrapolated: false, filtered_mm: null, spread_mm: null,
                             raw_mm: null, raw_valid: false, samples: 0, stable: false, age_ms: null, error: L.fault });
      } else {
        const r = t.calibration.usable && t.calibration.source === t.source ? tankVolume(t.calibration, L.mm) : null;
        Object.assign(out, { state: r ? (r.extra ? 'extrapolated' : 'ok') : 'uncalibrated', volume_l: r ? r.v : null,
                             usable: !!(r && !r.extra), extrapolated: !!(r && r.extra), filtered_mm: L.mm, spread_mm: Math.round(2 * L.noise),
                             raw_mm: raw, raw_valid: true, samples: t.median_window, stable: 2 * L.noise <= t.stable_mm, age_ms: 300 + (Date.now() % 700) });
      }
    }
    if (typeof out.volume_l === 'number' && typeof t.capacity_l === 'number' && t.capacity_l > 0) {
      out.percent = Math.round((out.volume_l / t.capacity_l) * 1000) / 10;
    } else {
      out.percent = null;
    }
    const a = t.alarms || {};
    if (out.usable && typeof a.low_l === 'number') out.low_alarm = out.volume_l < a.low_l;
    if (out.usable && typeof a.high_l === 'number') out.high_alarm = out.volume_l > a.high_l;
    return out;
  });
}

function configDocument() {
  const cfg = JSON.parse(JSON.stringify(CONFIG));
  // The solution tank's manual volume IS the reservoir volume (control).
  cfg.objects.tanks.tanks[0].manual_l = cfg.objects.control.reservoir_l;
  cfg.config_revision = configRevision();
  for (const name of Object.keys(cfg.objects)) cfg.objects[name].revision = objectRevision(name);
  // What the first boot on an older firmware's stores carried over (null when
  // this boot migrated nothing), as hc_migration.cpp reports it.
  cfg.migration = MIGRATION.report;
  return cfg;
}

// /mock/migrated simulates the first boot after rev 2.1: a format-2
// configuration whose pH corrections were absolute volumes and whose
// circulation ran on a schedule. `volume=40` simulates an active session with
// a recorded volume (pH converted); without it nothing can be converted.
const MIGRATION = { report: null };
function simulateMigration(volumeL) {
  const inst = CONFIG.objects.installation;
  const sched = CONFIG.objects.schedule;
  const ctl = CONFIG.objects.control;
  if (!MIGRATION.saved) {
    MIGRATION.saved = { up: inst.ph_up_ml_per_l, down: inst.ph_down_ml_per_l, res: ctl.reservoir_l, circ: sched.circulation_on };
  }
  const legacyMl = 2.0;
  const converted = typeof volumeL === 'number' && volumeL > 0;
  ctl.reservoir_l = converted ? volumeL : null;
  for (const k of ['ph_up', 'ph_down']) {
    inst[k + '_ml_per_l'] = converted ? Math.round((legacyMl / volumeL) * 1000) / 1000 : null;
    inst['legacy_' + k + '_ml_per_correction'] = converted ? null : legacyMl;
  }
  sched.circulation_on = false;
  sched.legacy_circulation = { on: '06:00', off: '22:00' };
  S.commanded[4] = false;
  const ph = () => ({
    result: converted ? 'converted_per_litre' : 'retained_enter_per_litre',
    legacy_ml_per_correction: legacyMl,
    ml_per_l: converted ? Math.round((legacyMl / volumeL) * 1000) / 1000 : null,
  });
  MIGRATION.report = {
    from_config_format: 2, to_config_format: 8, from_ledger_format: 2, session_ended: converted,
    before_phec: true, sensor_wiring: null,
    reservoir: converted ? 'from_active_session' : 'unknown_enter_it', reservoir_l: converted ? volumeL : null,
    ph_up: ph(), ph_down: ph(),
    circulation: { result: 'schedule_retired_output_off_choose_on_or_off', legacy_on: '06:00', legacy_off: '22:00' },
    post_dose_waits_restored: 0, pump_rates_from_legacy: true, analog_calibration: 'archived_read_only_unused',
  };
  if (S.sessionActive) {
    S.sessionActive = false;
    S.running = false;
    S.sessionStartMs = null;
    event('batch_ended', null, false, 'sensor_source_changed');
  }
}
const rate = (ch) => {
  const p = CONFIG.objects.installation.pumps[ch];
  return p && typeof p.rate_ml_per_s === 'number' ? p.rate_ml_per_s : null;
};

function event(type, subject, on, code, elapsedOnMs) {
  S.seq += 1;
  S.recent.push({
    seq: S.seq, t_ms: Math.round(upS() * 1000), type, subject, on: !!on, code,
    elapsed_on_ms: typeof elapsedOnMs === 'number' ? elapsedOnMs : null,
  });
  if (S.recent.length > 10) S.recent.shift();
}

function allOff() {
  const now = Date.now();
  S.commanded.forEach((on, ch) => {
    if (on && ch < 4 && S.latchedSince[ch]) consume(ch, now);
  });
  S.commanded = new Array(8).fill(false);
  S.latchedSince = new Array(8).fill(0);
}

function consume(ch, now) {
  const b = S.bottles.find((x) => x.pump === OUTPUTS[ch][0]);
  const r = rate(ch);
  if (!b) return;
  if (r === null) {
    if (!b.uncertainty.includes('delivery_rate_unknown')) b.uncertainty.push('delivery_rate_unknown');
    return;
  }
  if (typeof b.remaining_ml === 'number') {
    b.remaining_ml = Math.max(0, b.remaining_ml - ((now - S.latchedSince[ch]) / 1000) * r);
    b.basis = 'estimated';
  }
}

function liveBottle(b) {
  const ch = OUTPUTS.findIndex((o) => o[0] === b.pump);
  let remaining = b.remaining_ml;
  if (ch >= 0 && S.latchedSince[ch] && typeof remaining === 'number' && rate(ch) !== null) {
    remaining = Math.max(0, remaining - ((Date.now() - S.latchedSince[ch]) / 1000) * rate(ch));
  }
  const known = typeof remaining === 'number';
  return {
    id: b.id, label: b.label, pump: b.pump,
    role: ch >= 0 ? CONFIG.objects.installation.pumps[ch].role : null,
    capacity_ml: b.capacity_ml, remaining_ml: known ? round(remaining, 3) : null, saved_remaining_ml: b.remaining_ml,
    basis: b.basis, uncertain: b.uncertainty.length > 0, uncertainty: b.uncertainty, low_ml: b.low_ml,
    low: known && b.low_ml !== null && remaining <= b.low_ml, empty: known && remaining === 0,
    // Un état unique et lisible par machine, où « inconnu » n'est ni « ok »
    // ni « vide ».
    level_state: !known ? 'unknown' : (remaining === 0 ? 'empty'
      : (b.low_ml !== null && remaining <= b.low_ml ? 'low' : 'ok')),
    running: ch >= 0 && S.commanded[ch] ? 'finite_action' : null, revision: b.revision, updated_utc_ms: b.updated_ms,
  };
}

// A finite action started by the operator. The outcome lands in the bounded
// ring once its deadline passes, exactly like the node's ledger projection.
function startAction(pump, kind, durationMs, intoReservoir) {
  const id = String(S.nextActionId++);
  S.activeDose = { action_id: id, actuator_instance: pump, commanded_ms: durationMs, startedAt: Date.now(), kind, intoReservoir };
  const ch = OUTPUTS.findIndex((o) => o[0] === pump);
  if (ch >= 0) { S.commanded[ch] = true; S.latchedSince[ch] = Date.now(); }
  event('action_started', pump, true, kind);
  return id;
}

function serviceActions() {
  const a = S.activeDose;
  if (!a) return;
  const elapsed = Date.now() - a.startedAt;
  if (elapsed < a.commanded_ms) return;
  const ch = OUTPUTS.findIndex((o) => o[0] === a.actuator_instance);
  if (ch >= 0) { if (S.commanded[ch]) consume(ch, Date.now()); S.commanded[ch] = false; S.latchedSince[ch] = 0; }
  finishAction(a, 'completed', a.commanded_ms);
}

function finishAction(a, outcome, elapsedMs) {
  S.activeDose = null;
  S.actions.unshift({
    action_id: a.action_id, actuator_instance: a.actuator_instance, kind: a.kind, outcome,
    same_boot: true, into_reservoir: !!a.intoReservoir, requested_ml: null, estimated_ml: null,
    commanded_ms: a.commanded_ms, elapsed_on_ms: elapsedMs,
  });
  if (S.actions.length > 6) S.actions.length = 6;
  // Une pompe qui a réellement tourné DANS LE RÉSERVOIR arme l'attente de sa
  // boucle, même si la dose a été arrêtée en cours. Une mesure de débit ou un
  // amorçage dans une éprouvette n'en arme aucune.
  if (a.intoReservoir) armWait(a.actuator_instance);
  event('action_ended', a.actuator_instance, false, outcome, elapsedMs);
}

// Les réseaux que le simulateur « voit », dont un que ce micrologiciel ne
// sait pas rejoindre : une authentification non prise en charge est nommée
// telle quelle, jamais présentée comme un mot de passe erroné.
const VISIBLE_NETWORKS = [
  { ssid: 'LocalT', rssi_dbm: -48, supported: true, password: 'bon-mot-de-passe' },
  { ssid: 'Voisin-5G', rssi_dbm: -71, supported: true, password: 'autre' },
  { ssid: 'Cafe-Invites', rssi_dbm: -80, supported: false, password: null },
  // An open network: no password at all (password null skips the check).
  { ssid: 'linksys', rssi_dbm: -62, supported: true, open: true, password: null },
];

// The water the simulated instrument sees. During a calibration the probe is
// in a standard: the reading follows the standard, with a small error that the
// acknowledged command removes.
const CAL = { inStandard: null, error: 0 };
function physics() {
  const up = upS();
  const w = PHEC.P.wizard;
  const noise = (Math.random() - 0.5) * 0.004;
  if (w && w.kind === 'ph') {
    // The probe stays in the buffer of the point being worked on until that
    // point is verified; only then does the operator move it to the next one.
    const next = w.steps.findIndex((st) => st.result !== 'verified');
    const target = [4.0, 6.86, 9.18][next < 0 ? 2 : next];
    const err = w.steps[next < 0 ? 2 : next].result === 'acknowledged' ? 0.004 : 0.03;
    return { ph: target + err + noise, ec: 0.0021 };
  }
  if (w && w.kind === 'ec') {
    const std = (require('./phec_mock').ELECTRODES[CONFIG.objects.sensor.electrode] || { standard: 1408 }).standard;
    const acked = w.steps[0].result === 'acknowledged' || w.steps[0].result === 'verified';
    return { ph: 7.0 + noise, ec: (std * (acked ? 1.001 : 1.012) + noise * 100) / 1000 };
  }
  return {
    ph: S.flat ? 5.9 : 5.9 + 0.08 * Math.sin(up / 45),
    ec: S.flat ? 1.48 : 1.48 + 0.04 * Math.sin(up / 70),
  };
}

// The controller's side of a sensor fault, as hc_engine applies it: a fault
// gate on a loop the running session regulates stops every dosing output,
// ends the session (sensor_fault) and latches until acknowledged.
function sensorGuard() {
  if (!S.sessionActive || !S.running) return;
  const c = CONFIG.objects.control;
  const bad = (c.ph_enabled && PHEC.faultGate(PHEC.gate(false)) && PHEC.gate(false))
           || (c.ec_enabled && PHEC.faultGate(PHEC.gate(true)) && PHEC.gate(true));
  if (!bad) return;
  if (S.activeDose) {
    const a = S.activeDose;
    const ch = OUTPUTS.findIndex((o) => o[0] === a.actuator_instance);
    if (ch >= 0) { if (S.commanded[ch]) consume(ch, Date.now()); S.commanded[ch] = false; S.latchedSince[ch] = 0; }
    finishAction(a, 'interrupted', Date.now() - a.startedAt);
  }
  [0, 1, 2, 3].forEach((ch) => { S.commanded[ch] = false; });
  S.running = false;
  S.sessionActive = false;
  S.sessionStartMs = null;
  PHEC.P.faultLatched = true;
  PHEC.P.faultCode = bad;
  PHEC.P.stops += 1;
  event('sensor_fault', null, false, bad);
  event('batch_ended', null, false, 'sensor_fault');
}

setInterval(() => {
  PHEC.poll(physics());
  PHEC.tick();
  sensorGuard();
}, 1000);

function sensorRefusal() {
  const c = CONFIG.objects.control;
  if (PHEC.P.maintenance !== 'none') return 'sensor_maintenance';
  if (PHEC.P.faultLatched) return 'sensor_fault_unacknowledged';
  if ((c.ph_enabled && PHEC.gate(false) !== 'ready') || (c.ec_enabled && PHEC.gate(true) !== 'ready')) return 'sensor_not_ready';
  return null;
}

function live() {
  serviceActions();
  const up = upS();
  // While "frozen", snapshots keep flowing but acquisition produces no new
  // cycle: the page must draw a gap instead of a continuous line.
  const frozen = Date.now() < S.freezeUntil;
  if (frozen && S.frozenCycles === null) S.frozenCycles = Math.floor(up / 2) + 1;
  if (!frozen) S.frozenCycles = null;
  const phec = PHEC.sensorsSection();
  if (frozen) phec.cycles = S.frozenCycles;
  const ctlCfg = CONFIG.objects.control;
  const book = CONFIG.objects.recipe;
  // La session suit la recette avec laquelle elle a été créée ; la
  // sélection courante ne concerne que la prochaine.
  const recipe = (S.sessionActive ? book.recipes.find((r) => r.id === S.sessionRecipeId) : null)
                 || book.recipes[book.selected] || book.recipes[0];
  const profile = CONFIG.objects.profile;
  const sched = configDocument().objects.schedule;
  const phEnabled = !!ctlCfg.ph_enabled;
  const ecEnabled = !!ctlCfg.ec_enabled && !S.ecOff;
  const days = S.sessionActive && S.sessionStartMs ? Math.floor((Date.now() - S.sessionStartMs) / 86400000) : 0;
  let idx = 0, acc = 0, finalHold = false;
  const phases = recipe.phases || [];
  for (let i = 0; i < phases.length; ++i) {
    acc += phases[i].days;
    idx = i;
    if (days < acc) break;
    if (i === phases.length - 1 && S.sessionActive) finalHold = true;
  }
  const phase = phases[idx] || { target_ms_cm: null, effective_ratio_a: 1, effective_ratio_b: 1 };
  const tol = profile.ec_tolerance_ms_cm || { band_low: 0.1, band_high: 0.1 };
  const ecTarget = phase.target_ms_cm;
  const blockedFor = (enabled, usable) => {
    if (!enabled) return 'disabled';
    if (PHEC.P.faultLatched) return 'sensor_fault_latched';
    if (PHEC.P.maintenance !== 'none') return 'sensor_maintenance';
    if (!S.sessionActive) return 'no_session';
    if (!usable) return 'measurement_unavailable';
    if (!S.running) return 'dosing_stopped';
    if (S.activeDose) return 'manual_dose_running';
    return 'in_band';
  };
  const phGate = phec.gates.ph, ecGate = phec.gates.ec;
  const loop = (enabled, usable, low, high, target, gate) => ({
    enabled, regulating: enabled && usable && S.running && !S.activeDose,
    blocked: blockedFor(enabled, usable),
    band_low: enabled ? low : null, band_high: enabled ? high : null, target: enabled ? target : null,
    sensor_gate: gate,
  });
  const inhibitions = S.running ? ['within_working_band'] : ['paused'];
  return {
    type: 'live', api_version: 2,
    node: Object.assign({ boot_id: S.bootId, hostname: CONFIG.objects.network.hostname || 'hydro-' + ID.mac.slice(-6), firmware_version: '0.2.0', build_id: 'mock', ui_contract: 11, simulated: false, uptime_s: round(up, 3), payload_schema: 'localt.hydroponics.v1', delivery_mode: 'live_only' }, identityDoc()),
    live: { period_ms: S.livePeriodMs, configured_period_ms: S.livePeriodMs, min_period_ms: 1000, max_period_ms: 10000, acquisition_period_ms: CONFIG.objects.sensor.poll_period_ms, max_sensor_age_ms: CONFIG.objects.sensor.freshness_ms, heartbeat_ms: 1000, history: 'browser_ram_one_hour_maximum' },
    time: {
      quality: S.clock.quality,
      utc_ms: S.clock.quality === 'unsynced' ? null : Date.now(),
      local_time: S.clock.quality === 'unsynced' ? null : new Date().toISOString().slice(0, 16).replace('T', ' '),
      calendar_valid: S.clock.quality !== 'unsynced',
      sync_age_ms: S.clock.quality === 'unsynced' ? null : Date.now() - S.clock.setAtMs,
      source: CONFIG.objects.network.ntp_host, source_kind: S.clock.sourceKind,
      timezone: CONFIG.objects.network.timezone, ntp_host: CONFIG.objects.network.ntp_host,
      rtc: {
        enabled: !!CONFIG.objects.network.rtc_enabled, bus_ok: true, bus_error: null, probed: true,
        present: S.rtc.present, valid: S.rtc.present && S.rtc.valid && !S.rtc.osf, oscillator_stopped: S.rtc.present && S.rtc.osf,
        module_utc_ms: S.rtc.present && S.rtc.valid && !S.rtc.osf ? Date.now() + S.rtc.driftMs : null, read_age_s: 12,
        drift_ms: S.rtc.present && S.rtc.valid && !S.rtc.osf && S.clock.quality !== 'unsynced' ? S.rtc.driftMs : null,
        used_at_boot: false, written_age_s: S.rtc.writtenAt ? Math.round((Date.now() - S.rtc.writtenAt) / 1000) : null,
        last_write_ok: !!S.rtc.writtenAt, writes: S.rtc.writes,
        error: !S.rtc.present ? 'rtc_absent' : (S.rtc.osf ? 'oscillator_stopped' : null),
      },
    },
    tanks: liveTanks(),
    sensors: phec,
    control: {
      mode: phEnabled || ecEnabled ? 'loops' : 'monitor', configured_mode: phEnabled || ecEnabled ? 'loops' : 'monitor',
      loops: {
        ph: loop(phEnabled, phGate === 'ready', profile.ph_min, profile.ph_max, null, phGate),
        ec: loop(ecEnabled, !S.ecOff && ecGate === 'ready', ecTarget === null ? null : ecTarget - tol.band_low,
                 ecTarget === null ? null : ecTarget + tol.band_high, ecTarget, ecGate),
      },
      dosing_running: S.running && S.sessionActive,
      sensor_fault_latched: PHEC.P.faultLatched,
      sensor_maintenance: PHEC.P.maintenance,
      recipe_phase: {
        name: recipe.name, recipe_id: recipe.id, from_session_snapshot: S.sessionActive,
        // Un âge non résolu ne donne pas de jour : la dernière phase appliquée
        // est conservée, et la progression attend d'être résolue.
        index: idx, count: phases.length, final_hold: finalHold,
        unknown: S.sessionActive && S.ageBasis === 'unresolved',
        session_day: !S.sessionActive || S.ageBasis === 'unresolved' ? null : days,
        remaining_days: !S.sessionActive || S.ageBasis === 'unresolved' || finalHold ? null : Math.max(0, acc - days),
        ratio_a: phase.effective_ratio_a, ratio_b: phase.effective_ratio_b, target_ms_cm: ecTarget,
      },
      phase: S.sessionActive && S.recovery ? S.recovery : (S.running && S.sessionActive ? 'maintenance' : 'idle'), prior_phase: 'maintenance',
      action_state: 'ready', hold_reason: S.sessionActive && S.recovery === 'recovery_hold' ? 'boot_recovery' : null, inhibitions,
      alarms: S.uncertain.length ? ['uncertain_action_unreconciled'] : [], alarms_unacknowledged: [], commissioning_missing: [],
      mix_remaining_s: null, cooldown_remaining_s: waitLeft(), next_decision_s: S.running ? 12 : null, settle_elapsed_s: null,
      ec_wait_remaining_s: waitLeft('ec'), ph_wait_remaining_s: waitLeft('ph'),
      ec_persistence_s: CONFIG.objects.installation.ec_persistence_s,
      ph_persistence_s: CONFIG.objects.installation.ph_persistence_s,
      pair_pending: null,
      last_decision: S.running ? 'within_working_band' : 'operator_stop', last_dose_check: 'ok', armed: false, arm_remaining_s: 0,
      control_revision: S.controlRevision, config_revision: configRevision(), ph_usable: phGate === 'ready', ec_usable: ecGate === 'ready',
      ph_filtered: phec.control.ph, ec_filtered_ms_cm: phec.control.ec_ms_cm, ph_stable: true, ec_stable: true, ph_deviation_s: 0, ec_deviation_s: 0,
      ph_pulses_24h: 3, ineffective_count: 0, circulation_lease: false, dose_ledger_available: true,
      circulation_required: !!CONFIG.objects.installation.circulation_required,
      response_checks: { ph_enabled: true, ec_enabled: false }, uncertain_actions: S.uncertain,
      boot_seq: S.bootSeq, action_results: S.actions,
    },
    batch: {
      active: S.sessionActive, batch_id: S.sessionActive ? S.sessionId : null,
      // Temps écoulé de la session, depuis son horloge persistée.
      elapsed_s: S.sessionActive && S.ageBasis !== 'unresolved'
        ? Math.floor((Date.now() - S.sessionStartMs) / 1000) : null,
      age_basis: S.sessionActive ? S.ageBasis : 'none',
      volume_l: (() => { const t = liveTanks()[0]; return t.usable ? t.volume_l : null; })(),
      volume_basis: (() => { const t = liveTanks()[0]; return !t.usable ? 'none' : (t.source === 'manual' ? 'operator_entered' : 'level_sensor'); })(),
    },
    outputs: {
      owner: S.owner, generation: S.generation, schedules_suspended: S.schedulesSuspended, maintenance: false, lease: false, schedule_time_valid: true,
      circulation_reason: S.schedulesSuspended ? 'suspended' : (sched.circulation_on ? 'always_on' : 'always_off'),
      mode_persisted: true, outputs_simulated_off: false,
      channels: OUTPUTS.map(([instance, label, kind, gpio], ch) => {
        const out = { instance, label, kind, gpio, connected: kind !== 'spare' && (kind !== 'light' || sched['light' + (ch - 4)].connected !== false), commanded_on: S.commanded[ch], on_time_s: S.latchedSince[ch] ? round((Date.now() - S.latchedSince[ch]) / 1000, 3) : null };
        if (kind === 'pump') {
          const p = CONFIG.objects.installation.pumps[ch];
          const b = S.bottles.find((x) => x.pump === instance);
          Object.assign(out, { role: p.role, bottle: b ? b.id : null, rate_ml_per_s: rate(ch), on_time_since_boot_s: 0, display_on_time_s: 0, batch_estimated_ml: 12.5, batch_uncertain_ml: 0 });
        }
        out.feedback = null;
        return out;
      }),
      active_dose: S.activeDose
        ? { action_id: S.activeDose.action_id, actuator_instance: S.activeDose.actuator_instance,
            commanded_ms: S.activeDose.commanded_ms, elapsed_ms: Date.now() - S.activeDose.startedAt }
        : null,
      max_off_latency_ms: 0.412, last_off_latency_ms: 0.305, doses_started: 3, doses_refused: 0, stop_requests: 0,
    },
    lights: [1, 2].map((n) => {
      const l = sched['light' + n];
      const ch = n === 1 ? 5 : 6;
      const scheduled = !!l.scheduled;
      const connected = l.connected !== false;
      let source = 'schedule';
      if (!connected) source = 'not_connected';
      else if (S.schedulesSuspended) source = 'stopped';
      else if (l.override === 'force_on') source = 'forced_on';
      else if (l.override === 'force_off') source = 'forced_off';
      else if (!scheduled) source = 'no_schedule';
      return {
        instance: 'light-' + n, gpio: n === 1 ? 26 : 27, on: l.on, off: l.off, scheduled,
        override: l.override, override_until: l.override === 'none' ? null : (l.override_until || l.off || null),
        connected, commanded_on: S.commanded[ch], source,
      };
    }),
    circulation: {
      instance: 'circulation-0', gpio: 25, selected_on: !!sched.circulation_on,
      commanded_on: S.commanded[4],
      reason: S.schedulesSuspended ? 'suspended' : (sched.circulation_on ? 'always_on' : 'always_off'),
    },
    manual_dose: S.activeDose
      ? {
          action_id: S.activeDose.action_id, actuator_instance: S.activeDose.actuator_instance,
          kind: S.activeDose.kind, commanded_s: S.activeDose.commanded_ms / 1000,
          requested_ml: S.activeDose.requested_ml || null,
          remaining_s: Math.max(0, (S.activeDose.commanded_ms - (Date.now() - S.activeDose.startedAt)) / 1000),
        }
      : null,
    inventory: { revision: S.inventoryRevision, estimate_basis: 'commanded_on_time_x_calibrated_rate_not_measured_flow', bottles: S.bottles.map(liveBottle) },
    inventory_gate: 'block_when_empty',
    recent_events: S.recent, recent_event_seq: S.seq,
    network: {
      wifi: S.net.phase === 'station' ? 'connected' : (S.net.saved ? 'connecting' : 'no_credentials'),
      ip: S.net.phase === 'station' ? S.net.ip : null,
      rssi_dbm: S.net.phase === 'station' ? -58 : 0,
      ssid: S.net.saved ? S.net.ssid : null,
      hostname: CONFIG.objects.network.hostname || 'hydro-' + ID.mac.slice(-6), mdns: true, hostname_conflict: false,
      phase: S.net.phase, saved_network: S.net.saved,
      access_point: S.net.ap
        ? { active: true, ssid: apName(), ip: '192.168.4.1', clients: 1, ready_ms: S.net.apReadyMs }
        : { active: false, ssid: null, ip: null, clients: 0, ready_ms: null },
      candidate: { state: S.net.candidate, ssid: S.net.candidateSsid },
      pc_logging: { enabled: true, delivery_mode: 'live_only', broker: 'connected', collector: 'ready', collector_heartbeat_age_s: 2.5, collector_id: 'localt-pc-collector', records_published_not_confirmed: Math.floor(up / 5), records_discarded: 0, events_published: S.seq, events_discarded: 0, publish_failures: 0, broker_disconnects: 0, collector_messages_rejected: 0 },
    },
    storage: { config_storage: 'loaded', control_storage: 'ok', control_writes: 42, control_write_failures: 0, telemetry_on_node: 'none' },
    system: {
      heap_free: 98000, heap_min: 71000, heap_largest_block: 45000,
      tasks: [['phec', 5120, 2300], ['control', 8192, 3100], ['mqtt', 8192, 3900], ['async_tcp', 8192, 2600], ['loop', 8192, 4200]].map(([name, size, free]) => ({ name, running: true, stack_bytes: size, stack_free_min_bytes: free })),
      reset_reason: 'power_on', ota: 'ready', rollback_pending: false, ota_failures: 0,
      websocket_clients: sockets.size, operator_password_set: true,
      web_auth: 'disabled_temporarily', web_auth_enabled: false,
    },
  };
}

function send(res, code, obj) {
  const body = JSON.stringify(obj);
  res.writeHead(code, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' });
  res.end(body);
}

function result(ok, code, extra) {
  return Object.assign({ ok, status: ok ? 'accepted' : 'rejected', code, output_generation: S.generation }, extra || {});
}

// The access point's name and key, as the node keeps them. The key itself is
// never echoed: only whether it is the operator's or the MAC-derived default.
// A change reaches a running access point two seconds later and drops its
// clients, which the page must survive (the node does not reboot).
const AP = { defaultName: 'HYDRO-E5F6', key: 'derived', restarts: 0, timer: null };
// The machine's identity. ID is what the node reads from eFuse; `other`
// simulates ANOTHER controller answering at the same address (a replaced
// board, a swapped cable): new MAC, new boot, its own name.
const ID_HOME = { mac: 'a1b2c3d4e5f6' };
const ID_OTHER = { mac: 'a1b2c3d4e502', name: 'Hydro-node 2' };
let ID = ID_HOME;
function identityDoc() {
  const n = CONFIG.objects.network;
  const other = ID === ID_OTHER;
  const name = other ? ID_OTHER.name : n.machine_name;
  return {
    node_id: 'lt-' + ID.mac, device_id: 'lt-' + ID.mac, short_id: ID.mac.slice(-6),
    mac: ID.mac.match(/../g).join(':'),
    machine_name: name || 'Hydro-node ' + ID.mac.slice(-6), machine_name_set: !!name,
    location: other ? '' : (n.location || ''),
  };
}

const apName = () => CONFIG.objects.network.ap_ssid || AP.defaultName;
function scheduleApRestart() {
  if (!S.net.ap) return;  // a stopped access point takes them when it next starts
  clearTimeout(AP.timer);
  AP.timer = setTimeout(() => {
    AP.restarts += 1;
    for (const sk of sockets) { try { sk.destroy(); } catch (e) { /* already gone */ } }
    sockets.clear();
  }, 2000);
}

// Write-only secrets, validated like hc_config_json.cpp. A stored secret
// bumps the network object's revision, as on the node.
function applySecrets(values) {
  if (!values || typeof values !== 'object' || Array.isArray(values)) return [400, result(false, 'values_required')];
  const refuse = (msg) => [400, Object.assign(result(false, 'validation_failed'), { message: msg })];
  for (const [k, v] of Object.entries(values)) {
    if (typeof v !== 'string') return refuse(k + ': must be a string');
    const ascii = /^[\x20-\x7e]*$/.test(v);
    if (k === 'ap_password') {
      if (v !== '' && (v.length < 8 || v.length > 16)) return refuse('ap_password: WPA2 key must be 8-16 characters');
      if (!ascii) return refuse('ap_password: printable ASCII only');
    } else if (!['wifi_password', 'mqtt_user', 'mqtt_password', 'ota_password'].includes(k)) {
      return refuse(k + ': unknown secret');
    }
  }
  if ('ap_password' in values) {
    const kind = values.ap_password === '' ? 'derived' : 'operator';
    // The default is derived again when the access point restarts.
    AP.key = kind;
    scheduleApRestart();
  }
  S.cfgBump.network = (S.cfgBump.network || 0) + 1;
  return [200, Object.assign(result(true, 'applied'), { revision: objectRevision('network') })];
}

// Like the node: these writes are decided on the control state the page
// showed, and a stale one is refused. Stop never depends on it.
const NEEDS_CONTROL_REVISION = ['/api/control', '/api/manual-dose', '/api/batch'];

function handleWrite(url, body) {
  if (NEEDS_CONTROL_REVISION.includes(url) && !(url === '/api/control' && body.action === 'stop')) {
    if (typeof body.expected_control_revision !== 'number') {
      return [400, result(false, 'expected_control_revision_required')];
    }
    if (body.expected_control_revision !== S.controlRevision) {
      return [409, Object.assign(result(false, 'stale_control_revision'), { current_control_revision: S.controlRevision })];
    }
  }
  const [code, out] = handleWriteInner(url, body);
  if (code < 300 && NEEDS_CONTROL_REVISION.includes(url)) S.controlRevision += 1;
  return [code, out];
}

function handleWriteInner(url, body) {
  switch (url) {
    // Le mode manuel global a disparu : les anciennes adresses répondent
    // clairement au lieu de laisser un client périmé sans réponse.
    case '/api/manual/enter':
    case '/api/manual/output':
      return [410, result(false, 'manual_mode_retired')];
    case '/api/manual/exit':
      return [200, result(true, 'manual_mode_retired')];
    case '/api/outputs/resume-schedules':
      S.schedulesSuspended = false;
      event('schedules_resumed', null, false, 'operator_resume_schedules');
      return [200, result(true, 'schedules_resumed')];
    case '/api/sensor/op': {
      const ctx = {
        sessionRunning: () => S.sessionActive && S.running,
        calibrate: () => {},
        restore: () => {},
      };
      return PHEC.submit(body, ctx);
    }
    case '/api/sensor/lease':
      PHEC.lease();
      return [200, { ok: true, status: 'lease_renewed' }];
    case '/api/config': {
      const name = body.object;
      if (!CONFIG.objects[name]) return [400, result(false, 'unknown_object')];
      // The revision check is the whole point: a draft written against an old
      // revision is refused instead of overwriting the other operator's change.
      if (body.expected_revision !== objectRevision(name)) return [409, result(false, 'stale_revision')];
      // Le profil du capteur ne change pas sous une session, et l'ancien
      // étalonnage analogique n'est plus qu'une archive en lecture seule. Le
      // refus vient du nœud : un autre onglet ne contourne pas un bouton.
      const refusal = applyConfigValues(name, body.values || {});
      if (refusal === 'session_running' || refusal === 'sensor_maintenance') {
        return [409, Object.assign(result(false, 'not_allowed_in_current_state'), { message: refusal })];
      }
      if (refusal) return [400, Object.assign(result(false, 'validation_failed'), { message: refusal })];
      S.cfgBump[name] = (S.cfgBump[name] || 0) + 1;
      return [200, Object.assign(result(true, 'applied'), { object: name, revision: objectRevision(name) })];
    }
    case '/api/wifi/connect': {
      // Un candidat : le réseau enregistré n'est remplacé que s'il fonctionne.
      const known = VISIBLE_NETWORKS.find((n) => n.ssid === body.ssid);
      S.net.candidateSsid = body.ssid;
      S.net.ap = true;
      if (S.net.apReadyMs === null) S.net.apReadyMs = Math.round(upS() * 1000);
      if (!known) {
        S.net.candidate = 'network_not_found';
      } else if (!known.supported) {
        S.net.candidate = 'authentication_not_supported';
      } else if (known.password !== null && body.password !== known.password) {
        S.net.candidate = 'password_refused';
      } else {
        // Connexion → obtention d'une adresse → connecté, comme le nœud.
        S.net.candidate = 'connecting';
        S.net.phase = 'trying_new_network';
        setTimeout(() => { if (S.net.candidate === 'connecting') S.net.candidate = 'obtaining_address'; }, 900);
        setTimeout(() => {
          if (S.net.candidate !== 'obtaining_address') return;
          // Promotion : c'est maintenant le réseau enregistré.
          S.net.candidate = 'connected';
          S.net.saved = true;
          S.net.ssid = body.ssid;
          S.net.phase = 'station';
          S.net.ip = '192.168.1.60';
        }, 1900);
        return [200, result(true, 'connecting')];
      }
      S.net.phase = S.net.saved ? 'fallback_ap' : 'unconfigured_ap';
      return [200, result(true, 'connecting')];
    }
    case '/api/wifi/forget': {
      if (body.confirm !== true) return [400, result(false, 'confirm_required')];
      S.net = { phase: 'unconfigured_ap', saved: false, ssid: null, ip: null, ap: true, apReadyMs: Math.round(upS() * 1000), candidate: 'idle', candidateSsid: null };
      return [200, result(true, 'network_forgotten')];
    }
    case '/api/wifi/scan':
      S.scanning = true;
      S.scanAtMs = Date.now();
      return [200, result(true, 'scan_requested')];
    case '/api/secrets':
      return applySecrets(body.values);
    case '/api/time': {
      if (body.action === 'ntp_sync') {
        if (!CONFIG.objects.network.ntp_host || S.net.phase !== 'station') return [409, result(false, 'ntp_unavailable')];
        S.clock = { quality: 'synced', sourceKind: 'time_server', setAtMs: Date.now() };
        return [200, result(true, 'ntp_requested')];
      }
      if (body.action === 'rtc_write') {
        if (S.clock.quality === 'unsynced' || S.clock.sourceKind === 'rtc_ds3231') return [409, result(false, 'clock_not_trusted')];
        if (!S.rtc.present) return [409, result(false, 'rtc_absent')];
        Object.assign(S.rtc, { valid: true, osf: false, writes: S.rtc.writes + 1, writtenAt: Date.now(), driftMs: 0 });
        return [200, result(true, 'rtc_written')];
      }
      const already = S.clock.quality !== 'unsynced';
      if (already && !body.replace) return [409, result(false, 'clock_already_set')];
      if (typeof body.utc_ms !== 'number' && typeof body.local !== 'string') return [400, result(false, 'utc_required')];
      if (typeof body.local === 'string' && !/^\d{4}-\d\d-\d\dT\d\d:\d\d/.test(body.local)) return [400, result(false, 'invalid_local_time')];
      S.clock = { quality: 'synced', sourceKind: 'operator_browser', setAtMs: Date.now() };
      if (body.update_rtc && S.rtc.present) Object.assign(S.rtc, { valid: true, osf: false, writes: S.rtc.writes + 1, writtenAt: Date.now(), driftMs: 0 });
      // Une session ancrée sur l'horloge du nœud prend sa date : elle ne
      // redémarre pas, elle est simplement datée.
      if (S.sessionActive && S.ageBasis === 'monotonic_this_boot') S.ageBasis = 'calendar';
      return [200, result(true, 'clock_set')];
    }
    case '/api/manual-dose': {
      if (S.running) return [409, result(false, 'automatic_dosing_running')];
      if (PHEC.P.maintenance !== 'none') return [409, result(false, 'sensor_maintenance')];
      if (S.uncertain.length >= 8) return [409, result(false, 'dose_ledger_capacity')];
      if (body.mode === 'calibrate' || body.mode === 'prime') {
        // Un essai chronométré dans une éprouvette : aucun débit requis, borné
        // par le contrôleur (1-60 s, amorçage 0,5-30 s) et par l'impulsion
        // maximale de la pompe.
        if (S.activeDose) return [409, result(false, 'dose_in_progress')];
        const prime = body.mode === 'prime';
        const sec = Number(body.duration_s);
        const lo = prime ? 0.5 : 1, hi = prime ? 30 : 60;
        if (!(sec >= lo && sec <= hi)) return [409, Object.assign(result(false, 'duration_out_of_range'), { message: (prime ? 'priming' : 'calibration') + ' run: ' + lo + ' to ' + hi + ' s' })];
        const ch = OUTPUTS.findIndex((o) => o[0] === body.pump);
        const p = CONFIG.objects.installation.pumps[ch];
        if (p && typeof p.max_pulse_ms === 'number' && sec * 1000 > p.max_pulse_ms) return [409, result(false, 'above_max_pulse')];
        const id = startAction(body.pump, prime ? 'test_pulse' : 'flow_calibration', Math.round(sec * 1000), false);
        return [200, Object.assign(result(true, prime ? 'prime_started' : 'calibration_started'), { action_id: id })];
      }
      if (body.into_reservoir !== false) {
        if (PHEC.P.faultLatched) return [409, result(false, 'sensor_fault_unacknowledged')];
        const loopName = loopOfPump(body.pump);
        const g = loopName ? PHEC.gate(loopName === 'ec') : 'ready';
        if (PHEC.faultGate(g)) return [409, Object.assign(result(false, 'measurement_unavailable'), { message: loopName + ': ' + g })];
      }
      if (S.activeDose) return [409, result(false, 'dose_in_progress')];
      if (S.refuseDose) return [409, result(false, 'dose_not_started')];
      const b = S.bottles.find((x) => x.pump === body.pump);
      const ch = OUTPUTS.findIndex((o) => o[0] === body.pump);
      const r = ch >= 0 ? rate(ch) : null;
      if (!r) return [409, result(false, 'rate_unset')];
      if (typeof body.volume_ml !== 'number' || body.volume_ml <= 0) return [400, result(false, 'volume_required')];
      // Trop tôt après la dose précédente : refusé, jamais mis en attente.
      const left = waitLeft(loopOfPump(body.pump));
      if (left) return [409, result(false, 'post_dose_wait_not_elapsed')];
      // duration = volume / débit étalonné, comme le contrôleur.
      const ms = Math.round((body.volume_ml / r) * 1000);
      // Une demande trop grande est refusée avec sa raison, jamais tronquée.
      const inst = CONFIG.objects.installation;
      const p = inst.pumps[ch];
      if (ms > 300000) return [409, result(false, 'above_hardware_ceiling')];
      if (p && typeof p.max_pulse_ms === 'number' && ms > p.max_pulse_ms) {
        return [409, result(false, 'above_max_pulse')];
      }
      if (p && typeof p.min_pulse_ms === 'number' && ms < p.min_pulse_ms) {
        return [409, result(false, 'below_minimum_reliable_pulse')];
      }
      // Le volume demandé est accepté tel quel ou refusé : jamais redimensionné.
      if (p && typeof p.max_action_ml === 'number' && body.volume_ml > p.max_action_ml) {
        return [409, result(false, 'above_per_action_limit')];
      }
      if (p && typeof p.min_action_ml === 'number' && body.volume_ml < p.min_action_ml) {
        return [409, result(false, 'below_minimum_per_dose')];
      }
      const id = startAction(body.pump, 'manual_addition', ms, true);
      S.activeDose.requested_ml = body.volume_ml;
      return [200, Object.assign(result(true, 'dose_started'), { action_id: id, bottle: b ? b.id : null })];
    }
    case '/api/batch':
      if (body.action === 'create' || body.action === 'end') {
        return [400, result(false, 'retired_action')];
      }
      if (body.action === 'set_age') {
        if (!S.sessionActive) return [409, result(false, 'no_active_batch')];
        if (S.clock.quality === 'unsynced') return [409, result(false, 'clock_required')];
        if (typeof body.age_days !== 'number' || body.age_days < 0 || body.age_days > 3650) {
          return [400, result(false, 'invalid_age')];
        }
        S.sessionStartMs = Date.now() - body.age_days * 86400000;
        S.ageBasis = 'calendar';
        event('batch_created', null, false, 'session_age_set_by_operator');
        return [200, result(true, 'session_age_set')];
      }
      return [400, result(false, 'unknown_action')];
    case '/api/control':
      // Départ : une nouvelle session, phase 1, déjà en marche. Un second clic
      // pendant qu'elle tourne ne crée rien.
      if (body.action === 'start') {
        if (S.sessionActive && S.recovery === 'recovery_hold') return [409, result(false, 'recovery_decision_required')];
        if (S.sessionActive && S.recovery === 'paused') {
          const held = sensorRefusal();
          if (held) return [409, result(false, held)];
          S.recovery = null;
          S.running = true;
          return [200, result(true, 'running')];
        }
        if (S.sessionActive) {
          S.running = true;  // jamais une session qui existe sans tourner
          return [200, result(true, 'already_running')];
        }
        if (S.activeDose) return [409, result(false, 'manual_dose_running')];
        const c = CONFIG.objects.control;
        if (!c.ec_enabled && !c.ph_enabled) return [409, result(false, 'no_loop_enabled')];
        const refusal = sensorRefusal();
        if (refusal) {
          return [409, Object.assign(result(false, refusal), { message: 'pH: ' + PHEC.gate(false) + ', EC: ' + PHEC.gate(true) })];
        }
        S.sessionActive = true;
        S.sessionSeq += 1;
        S.sessionId = 'b3-' + S.sessionSeq;
        S.sessionStartMs = Date.now();
        S.ageBasis = S.clock.quality === 'unsynced' ? 'monotonic' : 'calendar';
        // La session prend une copie de la recette sélectionnée.
        S.sessionRecipeId = CONFIG.objects.recipe.recipes[CONFIG.objects.recipe.selected].id;
        S.running = true;
        event('batch_created', null, false, 'grow_session_started');
        return [200, result(true, 'session_started')];
      }
      // Arrêter : les pompes s'arrêtent, la part B engagée est annulée, la
      // session se termine et la phase 1 est préparée.
      if (body.action === 'stop') {
        S.running = false;
        S.recovery = null;
        if (S.activeDose) {
          const a = S.activeDose;
          const ch = OUTPUTS.findIndex((o) => o[0] === a.actuator_instance);
          const ran = Date.now() - a.startedAt;
          if (ch >= 0) { if (S.commanded[ch]) consume(ch, Date.now()); S.commanded[ch] = false; S.latchedSince[ch] = 0; }
          finishAction(a, 'interrupted', ran);
        }
        if (S.sessionActive) {
          S.sessionActive = false;
          S.sessionStartMs = null;
          S.sessionRecipeId = null;
          event('batch_ended', null, false, 'operator_stop');
          return [200, result(true, 'session_ended')];
        }
        return [200, result(true, 'no_action_running')];
      }
      // Le choix des boucles : une valeur DÉSIRÉE, pas une bascule, et
      // seulement à l'arrêt.
      if (body.action === 'set_loops') {
        if (typeof body.ec !== 'boolean' || typeof body.ph !== 'boolean') {
          return [400, result(false, 'loops_required')];
        }
        if (S.sessionActive) return [409, result(false, 'session_running')];
        const c = CONFIG.objects.control;
        if (c.ec_enabled === (body.ec ? 1 : 0) && c.ph_enabled === (body.ph ? 1 : 0)) {
          return [200, result(true, 'loops_unchanged')];
        }
        c.ec_enabled = body.ec ? 1 : 0;
        c.ph_enabled = body.ph ? 1 : 0;
        c.mode = c.ec_enabled || c.ph_enabled ? 'loops' : 'monitor';
        S.cfgBump.control = (S.cfgBump.control || 0) + 1;
        event('config_changed', null, false, 'loops_selected');
        return [200, result(true, 'loops_set')];
      }
      if (body.action === 'ack_sensor_fault') {
        if (!PHEC.P.faultLatched) return [200, result(true, 'no_sensor_fault')];
        const c = CONFIG.objects.control;
        if (PHEC.link() !== 'online' || (c.ph_enabled && PHEC.faultGate(PHEC.gate(false))) ||
            (c.ec_enabled && PHEC.faultGate(PHEC.gate(true)))) {
          return [409, result(false, 'sensor_not_recovered')];
        }
        PHEC.P.faultLatched = false;
        PHEC.P.faultCode = null;
        event('sensor_fault_acknowledged', null, false, 'latch_cleared_nothing_started');
        return [200, result(true, 'sensor_fault_cleared')];
      }
      if (body.action === 'recovery_decision') {
        if (!S.sessionActive || S.recovery !== 'recovery_hold') return [409, result(false, 'not_in_recovery_hold')];
        if (body.decision === 'continue') {
          S.recovery = 'paused';
          return [200, result(true, 'recovery_continue')];
        }
        if (body.decision !== 'end_session') return [400, result(false, 'invalid_decision')];
        S.recovery = null;
        S.sessionActive = false;
        S.sessionStartMs = null;
        S.sessionRecipeId = null;
        event('batch_ended', null, false, 'ended_after_recovery_review');
        return [200, result(true, 'session_ended')];
      }
      if (body.action === 'reconcile') {
        const u = S.uncertain.find((x) => x.action_id === body.action_id);
        if (!u) return [409, result(false, 'unknown_action')];
        const v = body.estimated_ml;
        if (typeof v !== 'number' || v < 0 || (u.requested_ml !== null && v > u.requested_ml)) return [409, result(false, 'invalid_estimate')];
        S.uncertain = S.uncertain.filter((x) => x !== u);
        S.reconciled = (S.reconciled || []).concat({ action_id: u.action_id, estimated_ml: v });
        event('action_reconciled', u.actuator_instance, false, 'operator_estimate');
        return [200, result(true, 'reconciled')];
      }
      if (body.action === 'pause' || body.action === 'resume') {
        return [400, result(false, 'retired_action')];
      }
      return [200, result(true, 'applied')];
    case '/api/inventory': {
      const b = S.bottles.find((x) => x.id === body.bottle);
      if (!b) return [400, result(false, 'invalid_bottle')];
      if (body.expected_revision !== b.revision) return [409, result(false, 'stale_inventory_revision')];
      const running = OUTPUTS.findIndex((o) => o[0] === b.pump);
      if (running >= 0 && S.commanded[running]) return [409, result(false, 'pump_running')];
      // Même règle que le remplissage : une quantité ne se corrige qu'entre
      // deux doses, et le nœud le refuse lui-même.
      if (S.running) return [409, result(false, 'automatic_dosing_running')];
      if (S.activeDose) return [409, result(false, 'dose_in_progress')];
      if (body.action === 'configure') {
        if ('pump' in body) {
          if (body.pump !== null && S.bottles.some((x) => x !== b && x.pump === body.pump)) return [409, result(false, 'pump_already_assigned')];
          b.pump = body.pump;
        }
        if ('label' in body) b.label = body.label;
        if ('capacity_ml' in body) b.capacity_ml = body.capacity_ml;
        if ('low_ml' in body) b.low_ml = body.low_ml;
      } else if (body.action === 'refill_full') {
        // Affectation absolue : des clics répétés ne dépassent pas la capacité.
        if (typeof b.capacity_ml !== 'number') return [409, result(false, 'capacity_not_configured')];
        b.remaining_ml = b.capacity_ml;
        b.basis = 'entered';
        b.uncertainty = [];
      } else if (body.action === 'refill') {
        if ('remaining_ml' in body) b.remaining_ml = body.remaining_ml;
        else if (typeof b.remaining_ml !== 'number') return [400, result(false, 'remaining_unknown')];
        else b.remaining_ml += body.added_ml;
        b.basis = 'entered';
      } else if (body.action === 'correct') {
        if (typeof body.remaining_ml !== 'number') return [400, result(false, 'remaining_required')];
        if (typeof b.capacity_ml === 'number' && body.remaining_ml > b.capacity_ml) {
          return [400, result(false, 'remaining_exceeds_capacity')];
        }
        b.remaining_ml = body.remaining_ml;
        b.basis = 'entered';
        b.uncertainty = [];
      } else {
        return [400, result(false, 'unknown_action')];
      }
      b.revision += 1;
      b.updated_ms = Date.now();
      S.inventoryRevision += 1;
      event('inventory_changed', b.pump, false, body.action);
      return [200, result(true, body.action, { bottle_revision: b.revision })];
    }
    default:
      return [200, result(true, 'applied')];
  }
}

// Applique les valeurs écrites sur la copie servie par /api/config, pour que la
// page voie réellement l'effet de son enregistrement (le vrai nœud valide et
// stocke ; le mock se contente de refléter).
// Les réglages d’une pompe qui se modifient depuis sa carte, dans le même
// ordre que le contrôleur les publie.
const PUMP_TUNING = ['min_pulse_ms', 'max_pulse_ms', 'min_action_ml', 'max_action_ml',
                     'max_hour_ml', 'max_24h_ml', 'max_batch_ml', 'post_dose_wait_s'];

// Le contenu d'une recette : nom, ratio par défaut, phases, avec le ratio
// effectif et les bornes de jours recalculés comme le nœud les publie.
function applyRecipeContent(target, content) {
  for (const k of ['name', 'ratio_a', 'ratio_b']) if (k in content) target[k] = content[k];
  if (!Array.isArray(content.phases)) return;
  let start = 0;
  target.phases = content.phases.map((p, i) => {
    const inherited = !p.ratio_a && !p.ratio_b;
    const row = {
      index: i, days: p.days, target_ms_cm: p.target_ms_cm, ratio_a: p.ratio_a || 0, ratio_b: p.ratio_b || 0,
      ratio_inherited: inherited,
      effective_ratio_a: inherited ? target.ratio_a : p.ratio_a,
      effective_ratio_b: inherited ? target.ratio_b : p.ratio_b,
      start_day: start, end_day: start + p.days,
    };
    start += p.days;
    return row;
  });
  target.total_days = start;
}

function applyConfigValues(name, values) {
  const obj = CONFIG.objects[name];
  if (name === 'schedule') {
    for (const key of ['light1', 'light2']) {
      if (!values[key]) continue;
      const l = obj[key];
      if ('on' in values[key]) l.on = values[key].on;
      if ('off' in values[key]) l.off = values[key].off;
      l.scheduled = !!(l.on && l.off && l.on !== l.off);
      // Un forçage tient : il n'expire pas. Seul « Appliquer » le relâche, et
      // il doit le faire même quand les heures n'ont pas changé.
      if ('override' in values[key]) l.override = values[key].override;
      if (values[key].apply) l.override = 'none';
      // Format 11 : aucun relais sur cette sortie de cette machine. Elle reste
      // à l'arrêt, et un forçage enregistré est relâché avec elle.
      if ('connected' in values[key]) {
        if (!values[key].connected && l.connected !== false && !('override' in values[key])) l.override = 'none';
        l.connected = !!values[key].connected;
      }
    }
    if ('circulation_on' in values) {
      obj.circulation_on = !!values.circulation_on;
      obj.legacy_circulation = null;   // ON or OFF: either is the operator's choice
    }
    S.schedulesSuspended = false;
    S.commanded[4] = !!obj.circulation_on;
    const lightOn = (l) => l.connected !== false && (l.override === 'force_on' || (l.override !== 'force_off' && l.scheduled));
    S.commanded[5] = lightOn(obj.light1);
    S.commanded[6] = lightOn(obj.light2);
    return;
  }
  if (name === 'control') {
    for (const k of ['ec_enabled', 'ph_enabled', 'reservoir_l']) if (k in values) obj[k] = values[k];
    obj.mode = obj.ec_enabled || obj.ph_enabled ? 'loops' : 'monitor';
    return;
  }
  if (name === 'profile') {
    if ('ph_min' in values) { obj.ph_min = values.ph_min; obj.ph.band_low = values.ph_min; }
    if ('ph_max' in values) { obj.ph_max = values.ph_max; obj.ph.band_high = values.ph_max; }
    return;
  }
  if (name === 'recipe') {
    // Une écriture dit ce qu'elle fait : sélectionner, modifier la
    // sélectionnée, en créer une, en supprimer une.
    if ('selected' in values) {
      const i = values.selected | 0;
      if (i >= 0 && i < obj.recipes.length) {
        obj.selected = i;
        obj.selected_id = obj.recipes[i].id;
      }
      return;
    }
    if (values.delete !== undefined) {
      if (obj.recipes.length <= 1) return;
      const at = obj.recipes.findIndex((r) => r.id === values.delete);
      if (at < 0) return;
      obj.recipes.splice(at, 1);
      if (obj.selected >= obj.recipes.length) obj.selected = obj.recipes.length - 1;
      else if (obj.selected > at) obj.selected -= 1;
      obj.selected_id = obj.recipes[obj.selected].id;
      return;
    }
    const creating = values.create !== undefined;
    if (creating && obj.recipes.length >= obj.max) return;
    const content = creating ? values.create : values.edit;
    if (!content) return;
    let target;
    if (creating) {
      const nextId = obj.recipes.reduce((m, r) => Math.max(m, r.id), 0) + 1;
      target = { id: nextId, name: 'Nouvelle recette', ratio_a: 1, ratio_b: 1, phases: [], total_days: 0,
                 order: 'a_then_b', ratio_semantics: obj.recipes[0].ratio_semantics };
      obj.recipes.push(target);
      obj.selected = obj.recipes.length - 1;
      obj.selected_id = target.id;
    } else {
      target = obj.recipes[obj.selected] || obj.recipes[0];
    }
    applyRecipeContent(target, content);
    return;
  }
  if (name === 'installation') {
    if (Array.isArray(values.pumps)) {
      for (const p of values.pumps) {
        const target = obj.pumps.find((x) => x.instance === p.instance);
        if (!target) continue;
        if ('cal_volume_ml' in p) target.cal_volume_ml = p.cal_volume_ml;
        if ('cal_duration_s' in p) target.cal_duration_s = p.cal_duration_s;
        if ('role' in p) target.role = p.role;
        if ('cal_volume_ml' in p || 'cal_duration_s' in p || 'cal_method' in p) {
          target.cal_method = p.cal_method || 'operator_entered';
          target.cal_utc_ms = Date.now();
        }
        if (target.cal_volume_ml === null || target.cal_duration_s === null) {
          target.rate_ml_per_s = null;
          target.cal_method = 'unknown';
          target.cal_utc_ms = null;
        }
        if (typeof target.cal_volume_ml === 'number' && target.cal_duration_s > 0) {
          target.rate_ml_per_s = Math.round((target.cal_volume_ml / target.cal_duration_s) * 1000) / 1000;
          target.cal_from_legacy_rate = false;
        }
        // Timing and budgets of this pump: null clears the value, exactly as
        // the controller reads an absent measurement.
        for (const k of PUMP_TUNING) if (k in p) target[k] = p[k];
      }
    }
    for (const k of ['circulation_required', 'ec_dose_ml_per_l', 'ph_up_ml_per_l', 'ph_down_ml_per_l',
                     'ph_max_pulses_24h', 'ec_persistence_s', 'ph_persistence_s']) {
      if (k in values) obj[k] = values[k];
    }
    // The operator's own per-litre amount replaces a retained old figure.
    for (const k of ['ph_up', 'ph_down']) {
      if (typeof values[k + '_ml_per_l'] === 'number') obj['legacy_' + k + '_ml_per_correction'] = null;
    }
    return;
  }
  if (name === 'calibration') {
    return 'the analog calibration is archived and read-only; use the Capteur PHEC tab';
  }
  if (name === 'tanks') {
    for (const id of ['solution', 'reserve']) {
      const v = values[id];
      if (!v) continue;
      const t = obj.tanks.find((x) => x.id === id);
      if (id === 'solution' && 'manual_l' in v) return 'tanks.solution.manual_l: set the solution volume through control.reservoir_l';
      for (const k of ['name', 'capacity_l', 'source', 'manual_l', 'period_ms', 'median_window', 'stale_ms', 'stable_mm']) if (k in v) t[k] = v[k];
      if ('xshut_pin' in v) t.vl53l0x.xshut_pin = v.xshut_pin;
      if ('i2c_address' in v) t.vl53l0x.i2c_address = v.i2c_address;
      if ('trig_pin' in v) t.hcsr04.trig_pin = v.trig_pin;
      if ('echo_pin' in v) t.hcsr04.echo_pin = v.echo_pin;
      const map = { low_l: 'low_l', high_l: 'high_l', hysteresis_l: 'hysteresis_l', alarm_delay_s: 'delay_s', low_blocks_dosing: 'low_blocks_dosing' };
      for (const [k, a] of Object.entries(map)) if (k in v) t.alarms[a] = v[k];
      if (v.invalidate_calibration) t.calibration = { kind: 'none', source: 'manual', usable: false, matches_source: false, utc_ms: null, points: [] };
      if (v.calibration) {
        const pts = v.calibration.points.slice().sort((a, b) => a.volume_l - b.volume_l);
        for (let i = 1; i < pts.length; ++i) {
          if (pts[i].distance_mm >= pts[i - 1].distance_mm) return 'tanks.' + id + '.calibration: reversed references: a fuller tank must read a SHORTER distance';
          if (pts[i - 1].distance_mm - pts[i].distance_mm < 10) return 'tanks.' + id + '.calibration: references closer than 10 mm';
        }
        t.calibration = { kind: v.calibration.kind, source: t.source, usable: true, matches_source: true, utc_ms: Date.now(), points: pts };
      }
      t.calibration.matches_source = t.calibration.kind !== 'none' && t.calibration.source === t.source;
      t.calibration.usable = t.calibration.matches_source;
      if (t.trig_pin !== undefined) delete t.trig_pin;
    }
    return null;
  }
  if (name === 'sensor') {
    if (S.sessionActive && S.running) return 'session_running';
    if (PHEC.P.maintenance !== 'none') return 'sensor_maintenance';
    const before = obj.electrode;
    Object.assign(obj, values);
    if (obj.freshness_ms < 2 * obj.poll_period_ms || obj.freshness_ms > 10000) return 'sensor.freshness_ms: must be at least twice the poll period';
    if (obj.transceiver === 'manual_de_re' && ![13, 14, 19, 21, 22, 33].includes(obj.de_pin)) return 'sensor.de_pin: manual DE/RE needs a verified free output';
    if (before !== obj.electrode) { PHEC.P.boundaries += 1; PHEC.P.good = 0; PHEC.P.medEc = []; PHEC.P.settleUntil = Date.now() + 10000; }
  }
  if (name === 'network') {
    // The machine's identity, with the firmware's rules (hc_config: format 10).
    const machineText = (v, max, field, allowEmpty) => {
      if (typeof v !== 'string') return field + ': must be a string';
      if (!allowEmpty && v === '') return field + ': required';
      if (Buffer.byteLength(v, 'utf8') > max) return field + ': too long';
      if (/[\u0000-\u001f\u007f]/.test(v)) return field + ': contains invalid characters';
      if (/^ | $/.test(v)) return field + ': letters, digits and punctuation; no leading or trailing space';
      return null;
    };
    if ('machine_name' in values && values.machine_name !== null) {
      const bad = machineText(values.machine_name, 32, 'network.machine_name', false);
      if (bad) return bad;
    }
    if ('machine_name' in values && values.machine_name === null) values.machine_name = '';
    if ('location' in values) {
      if (values.location === null) values.location = '';
      const bad = machineText(values.location, 48, 'network.location', true);
      if (bad) return bad;
    }
    if ('hostname' in values && !/^[a-z0-9](?:[a-z0-9-]{0,29}[a-z0-9])?$/.test(String(values.hostname))) {
      return "network.hostname: lowercase letters, digits and '-' (1-31 chars)";
    }
    if ('ap_ssid' in values) {
      const v = values.ap_ssid;
      if (typeof v !== 'string' || Buffer.byteLength(v, 'utf8') > 32) return 'network.ap_ssid: too long';
      if (/^ | $/.test(v)) return 'network.ap_ssid: no leading or trailing space';
      if (v !== obj.ap_ssid) scheduleApRestart();
    }
    Object.assign(obj, values);
  }
  return null;
}

function readBody(req) {
  return new Promise((resolve) => {
    let data = '';
    req.on('data', (c) => { data += c; });
    req.on('end', () => resolve(data));
  });
}

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url, 'http://localhost');
  if (Date.now() < S.silenceUntil && url.pathname.startsWith('/api/')) {
    // Simulated unresponsive node: no answer, and the connection is dropped only
    // when the silence ends (a real hung node may keep it open even longer).
    setTimeout(() => res.destroy(), Math.max(0, S.silenceUntil - Date.now()));
    return;
  }
  if (req.method === 'POST' && url.pathname === '/mock/restart') { reset(true); return send(res, 200, { ok: true, boot_id: S.bootId }); }
  if (req.method === 'POST' && url.pathname === '/mock/identity') {
    ID = url.searchParams.get('other') === '1' ? ID_OTHER : ID_HOME;
    S.bootId = crypto.randomBytes(16).toString('hex');
    return send(res, 200, { ok: true, node_id: 'lt-' + ID.mac, boot_id: S.bootId });
  }
  if (req.method === 'POST' && url.pathname === '/mock/silence') {
    S.silenceUntil = Date.now() + 1000 * Number(url.searchParams.get('s') || 20);
    return send(res, 200, { ok: true });
  }
  // Full-status reads made by the page, to show the heartbeat never turns
  // into one HTTP read per second.
  if (url.pathname === '/mock/stats') {
    if (url.searchParams.get('reset') === '1') STATS.status_reads = 0;
    return send(res, 200, { status_reads: STATS.status_reads, ws_clients: sockets.size });
  }
  if (url.pathname === '/mock/ap') {
    return send(res, 200, { ssid: apName(), configured: CONFIG.objects.network.ap_ssid, key: AP.key, restarts: AP.restarts });
  }
  // Close every WebSocket now, as a Wi-Fi drop would: the page must
  // reconnect and receive the current state at once.
  if (req.method === 'POST' && url.pathname === '/mock/drop-ws') {
    const n = sockets.size;
    for (const sk of sockets) { try { sk.destroy(); } catch (e) { /* already gone */ } }
    sockets.clear();
    return send(res, 200, { ok: true, dropped: n });
  }
  if (req.method === 'POST' && url.pathname === '/mock/mute') {
    // The socket stays OPEN and simply stops delivering frames.
    S.muteUntil = Date.now() + 1000 * Number(url.searchParams.get('s') || 30);
    return send(res, 200, { ok: true, mute_until: S.muteUntil });
  }
  if (req.method === 'GET' && url.pathname === '/api/wifi/scan') {
    // Le balayage est asynchrone : la liste arrive peu après la demande.
    const done = S.scanAtMs !== 0 && Date.now() - S.scanAtMs > 1200;
    if (done) S.scanning = false;
    return send(res, 200, {
      ok: true, scanning: S.scanning && !done,
      age_ms: S.scanAtMs === 0 ? null : Date.now() - S.scanAtMs,
      networks: S.scanAtMs === 0 ? [] : VISIBLE_NETWORKS.map((n) => ({
        ssid: n.ssid, rssi_dbm: n.rssi_dbm, supported: n.supported, open: !!n.open,
      })),
    });
  }
  // Affordances de test : rejouer les situations réseau et d'horloge.
  if (req.method === 'POST' && url.pathname === '/mock/wifi') {
    const phase = url.searchParams.get('phase') || 'station';
    S.net.phase = phase;
    S.net.ap = phase !== 'station';
    S.net.saved = phase !== 'unconfigured_ap';
    if (S.net.ap && S.net.apReadyMs === null) S.net.apReadyMs = Math.round(upS() * 1000);
    if (!S.net.ap) S.net.apReadyMs = null;
    S.net.candidate = 'idle';
    S.net.candidateSsid = null;
    return send(res, 200, { ok: true, phase });
  }
  // Niveau simulé d'une cuve : distance de surface, ou un défaut de capteur.
  if (req.method === 'POST' && url.pathname === '/mock/tank') {
    const id = url.searchParams.get('id') || 'solution';
    const L = S.level[id];
    if (!L) return send(res, 400, { ok: false });
    if (url.searchParams.has('mm')) L.mm = Number(url.searchParams.get('mm'));
    if (url.searchParams.has('noise')) L.noise = Number(url.searchParams.get('noise'));
    L.fault = url.searchParams.get('fault') || null;
    return send(res, 200, { ok: true, level: L });
  }
  if (req.method === 'POST' && url.pathname === '/mock/rtc') {
    for (const k of ['present', 'valid', 'osf']) if (url.searchParams.has(k)) S.rtc[k] = url.searchParams.get(k) === '1';
    return send(res, 200, { ok: true, rtc: S.rtc });
  }
  if (req.method === 'POST' && url.pathname === '/mock/clock') {
    const q = url.searchParams.get('quality') || 'synced';
    S.clock = { quality: q, sourceKind: q === 'unsynced' ? 'none' : S.clock.sourceKind, setAtMs: Date.now() };
    const age = url.searchParams.get('age_basis');
    if (age) S.ageBasis = age;
    return send(res, 200, { ok: true, quality: q, age_basis: S.ageBasis });
  }
  if (req.method === 'POST' && url.pathname === '/mock/clear-waits') {
    // Affordance de test : ramène les attentes après dose à zéro, comme
    // /mock/freeze ou /mock/silence. Le nœud réel n'a pas d'équivalent : une
    // attente réelle ne s'efface pas.
    S.loopWait = { ec: 0, ph: 0 };
    return send(res, 200, { ok: true });
  }
  if (req.method === 'POST' && url.pathname === '/mock/freeze') {
    S.freezeUntil = Date.now() + 1000 * Number(url.searchParams.get('s') || 30);
    return send(res, 200, { ok: true });
  }
  if (req.method === 'POST' && url.pathname === '/mock/period') {
    S.livePeriodMs = Math.max(1000, Math.min(10000, Number(url.searchParams.get('ms') || 2000)));
    restartPush();
    return send(res, 200, { ok: true, period_ms: S.livePeriodMs });
  }
  if (req.method === 'POST' && url.pathname === '/mock/power-cut') {
    // Comme ledgerRecoverAfterBoot() : la session est retenue, rien n'est rejoué.
    if (url.searchParams.get('dose') === '1') {
      S.uncertain = S.uncertain.concat({ action_id: String(S.nextActionId++), actuator_instance: 'pump-1', kind: 'ec_increment_a',
        outcome: 'uncertain_after_reset', requested_ml: 18, reserved_ml: 18, commanded_ms: 9000, elapsed_on_ms: null });
    }
    reset(true);
    S.running = false;
    if (S.sessionActive) S.recovery = 'recovery_hold';
    return send(res, 200, { ok: true, boot_id: S.bootId, recovery: S.recovery });
  }
  if (req.method === 'POST' && url.pathname === '/mock/uncertain') {
    const n = Math.max(0, Math.min(8, Number(url.searchParams.get('n') || 0)));
    S.reconciled = [];
    S.uncertain = Array.from({ length: n }, (_, i) => {
      // Alternance : une dose arrêtée en cours de route, et une mesure de
      // débit terminée sur une pompe dont le débit était encore inconnu.
      const base = { action_id: String(S.nextActionId++), actuator_instance: 'pump-' + (1 + (i >> 1)), outcome: 'interrupted' };
      return i % 2 === 0
        ? Object.assign(base, { kind: 'manual_addition', requested_ml: 10, reserved_ml: 10, commanded_ms: 5000, elapsed_on_ms: 2000 })
        : Object.assign(base, { kind: 'flow_calibration', requested_ml: null, reserved_ml: null, commanded_ms: 10000, elapsed_on_ms: 10000 });
    });
    return send(res, 200, { ok: true, uncertain: S.uncertain.length });
  }
  if (req.method === 'GET' && url.pathname === '/mock/reconciled') {
    return send(res, 200, { reconciled: S.reconciled || [] });
  }
  if (req.method === 'POST' && url.pathname === '/mock/interrupt') {
    if (S.activeDose) finishAction(S.activeDose, 'interrupted', Date.now() - S.activeDose.startedAt);
    return send(res, 200, { ok: true });
  }
  if (req.method === 'POST' && url.pathname === '/mock/bump') {
    // Another operator changed this object on the node.
    const name = url.searchParams.get('object') || 'profile';
    S.cfgBump[name] = (S.cfgBump[name] || 0) + 1;
    return send(res, 200, { ok: true, object: name, revision: objectRevision(name) });
  }
  if (req.method === 'POST' && url.pathname === '/mock/bump-bottle') {
    const b = S.bottles.find((x) => x.id === (url.searchParams.get('bottle') || 'bottle-1'));
    if (!b) return send(res, 404, { ok: false });
    b.revision += 1;
    S.inventoryRevision += 1;
    return send(res, 200, { ok: true, bottle: b.id, revision: b.revision });
  }
  if (req.method === 'POST' && url.pathname === '/mock/ec') {
    // EC input disabled in the configuration: pH must carry on, EC must read
    // "disabled" and never zero.
    S.ecOff = url.searchParams.get('on') === '0';
    return send(res, 200, { ok: true, ec_enabled: !S.ecOff });
  }
  if (req.method === 'POST' && url.pathname === '/mock/flat') {
    S.flat = url.searchParams.get('on') !== '0';
    return send(res, 200, { ok: true, flat: !!S.flat });
  }
  // Déclencher une impulsion réelle, pour vérifier ce que le graphique dessine.
  // `ms` peut être plus court que la période de poussée : c'est justement le
  // cas que le sondage de l'état ON manquerait.
  if (req.method === 'POST' && url.pathname === '/mock/pulse') {
    const pump = url.searchParams.get('pump') || 'pump-1';
    const ms = Number(url.searchParams.get('ms') || 800);
    const kind = url.searchParams.get('kind') || 'ec_increment_a';
    if (S.activeDose) return send(res, 409, { ok: false, code: 'dose_in_progress' });
    const id = startAction(pump, kind, ms, true);
    return send(res, 200, { ok: true, action_id: id, commanded_ms: ms });
  }
  // Un événement A:B complet : A, l'attente, puis B. Rien ne doit relier les
  // deux impulsions sur le graphique.
  if (req.method === 'POST' && url.pathname === '/mock/pair') {
    const aMs = Number(url.searchParams.get('a_ms') || 1200);
    const bMs = Number(url.searchParams.get('b_ms') || 900);
    const waitMs = Number(url.searchParams.get('wait_ms') || 4000);
    if (S.activeDose) return send(res, 409, { ok: false, code: 'dose_in_progress' });
    startAction('pump-1', 'ec_increment_a', aMs, true);
    setTimeout(() => {
      if (!S.activeDose) startAction('pump-2', 'ec_increment_b', bMs, true);
    }, aMs + waitMs);
    return send(res, 200, { ok: true, a_ms: aMs, wait_ms: waitMs, b_ms: bMs });
  }
  if (req.method === 'POST' && url.pathname === '/mock/migrated') {
    const v = url.searchParams.get('volume');
    if (url.searchParams.get('clear') === '1') {
      MIGRATION.report = null;
      CONFIG.objects.installation.legacy_ph_up_ml_per_correction = null;
      CONFIG.objects.installation.legacy_ph_down_ml_per_correction = null;
      CONFIG.objects.schedule.legacy_circulation = null;
      const sv = MIGRATION.saved;
      if (sv) {
        CONFIG.objects.installation.ph_up_ml_per_l = sv.up;
        CONFIG.objects.installation.ph_down_ml_per_l = sv.down;
        CONFIG.objects.control.reservoir_l = sv.res;
        CONFIG.objects.schedule.circulation_on = sv.circ;
        S.commanded[4] = !!sv.circ;
        MIGRATION.saved = null;
      }
      return send(res, 200, { ok: true, migration: null });
    }
    // A migration happens at boot: a new boot identity, then the conversion.
    reset(true);
    simulateMigration(v === null ? null : Number(v));
    return send(res, 200, { ok: true, boot_id: S.bootId, migration: MIGRATION.report });
  }
  if (req.method === 'POST' && url.pathname === '/mock/phec') {
    return send(res, 200, PHEC.hook(url.searchParams));
  }
  if (req.method === 'POST' && url.pathname === '/mock/phec-unlatch') {
    PHEC.P.faultLatched = false;
    return send(res, 200, { ok: true });
  }
  if (req.method === 'POST' && url.pathname === '/mock/refuse-dose') {
    S.refuseDose = url.searchParams.get('on') !== '0';
    return send(res, 200, { ok: true, refuse: !!S.refuseDose });
  }
  if (req.method === 'GET') {
    if (url.pathname === '/api/status' || url.pathname === '/api/latest') {
      // Counted for the page only: the harness tags its own probes.
      if (url.searchParams.get('probe') !== 'harness') STATS.status_reads += 1;
      return send(res, 200, live());
    }
    if (url.pathname === '/api/sensor') return send(res, 200, PHEC.sensorDoc());
    if (url.pathname === '/api/sensor/diagnostics') return send(res, 200, PHEC.diagnostics());
    if (url.pathname === '/api/sensor/op') {
      const o = PHEC.op(Number(url.searchParams.get('id')));
      return o ? send(res, 200, o) : send(res, 404, { ok: false, code: 'unknown_operation' });
    }
    if (url.pathname === '/api/config') return send(res, 200, configDocument());
    // Shape only: the firmware's own list is the authority (src/web_json.cpp).
    if (url.pathname === '/api/capabilities') {
      return send(res, 200, {
        api_version: 2, payload_schema: 'localt.hydroponics.v1', delivery_mode: 'live_only',
        modes: ['monitor', 'loops'],
        loops: { activation: ['control.ec_enabled', 'control.ph_enabled'], independent: true },
        inventory_actions: ['configure', 'refill', 'refill_full', 'replace', 'correct'],
        manual_dose: { input: 'volume_ml', duration: 'derived_from_calibrated_flow' },
        light_overrides: ['none', 'force_on', 'force_off'],
        override_policy: 'until_next_schedule_boundary',
        live: { graph_scopes_s: [600, 1800, 3600], graph_default_s: 600 },
      });
    }
    if (url.pathname === '/api/auth/state') {
      return send(res, 200, {
        enabled: false, mode: 'disabled_temporarily', required: false,
        provisioned: true, authenticated: false, password_stored: true, boot_id: S.bootId,
      });
    }
    if (url.pathname === '/api/request') {
      const r = S.requests.get(url.searchParams.get('id'));
      return r ? send(res, r[0], r[1]) : send(res, 404, { ok: false, code: 'unknown_request' });
    }
    if (['/api/history', '/api/events', '/api/export.csv'].includes(url.pathname)) return send(res, 410, { ok: false, code: 'node_history_removed' });
    if (url.pathname.startsWith('/api/')) return send(res, 404, { ok: false, code: 'not_found' });
    // The browser harness lives outside web/ so it is never embedded in the
    // firmware; the mock serves it only for testing.
    // The page's security policy, exactly as src/web_service.cpp sends it: a
    // page that needs more (an inline script) fails here as on the node.
    const htmlHeaders = (file) => (path.extname(file) === '.html' ? { 'Content-Security-Policy': PAGE_CSP } : {});
    if (url.pathname.startsWith('/mock/tests/')) {
      const t = path.normalize(path.join(TESTS, url.pathname.slice('/mock/tests/'.length)));
      if (!t.startsWith(TESTS) || !fs.existsSync(t)) { res.writeHead(404); return res.end('not found'); }
      res.writeHead(200, Object.assign({ 'Content-Type': TYPES[path.extname(t)] || 'text/plain', 'Cache-Control': 'no-store' }, htmlHeaders(t)));
      return res.end(fs.readFileSync(t));
    }
    const file = path.normalize(path.join(WEB, url.pathname === '/' ? 'index.html' : url.pathname));
    if (!file.startsWith(WEB) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) { res.writeHead(404); return res.end('not found'); }
    res.writeHead(200, Object.assign({ 'Content-Type': TYPES[path.extname(file)] || 'application/octet-stream', 'Cache-Control': 'no-store' }, htmlHeaders(file)));
    return res.end(fs.readFileSync(file));
  }
  if (req.method === 'POST') {
    if (req.headers['x-hydro-request'] !== '1') return send(res, 403, { ok: false, code: 'cross_site_request_refused' });
    let body = {};
    try { body = JSON.parse((await readBody(req)) || '{}'); } catch (e) { return send(res, 400, { ok: false, code: 'invalid_json' }); }
    if (url.pathname === '/api/outputs/all-off' || url.pathname === '/api/stop') {
      // Un arrêt annule aussi une dose manuelle en cours, et ne décompte que
      // la quantité réellement distribuée avant l'arrêt.
      if (S.activeDose) {
        const a = S.activeDose;
        const ch = OUTPUTS.findIndex((o) => o[0] === a.actuator_instance);
        if (ch >= 0 && S.commanded[ch]) consume(ch, Date.now());
        finishAction(a, 'interrupted', Date.now() - a.startedAt);
      }
      S.running = false;
      // Un arrêt est un arrêt : la session se termine et la phase 1 est
      // préparée, quel que soit le chemin emprunté.
      if (S.sessionActive) {
        S.sessionActive = false;
        S.sessionStartMs = null;
        S.sessionRecipeId = null;
        event('batch_ended', null, false, 'operator_stop');
      }
      if (url.pathname === '/api/outputs/all-off') {
        allOff();
        S.schedulesSuspended = true;
        S.generation += 1;
        event('all_outputs_off', null, false, 'tout_arreter');
      } else {
        [0, 1, 2, 3].forEach((ch) => { if (S.commanded[ch]) consume(ch, Date.now()); S.commanded[ch] = false; S.latchedSince[ch] = 0; });
        S.generation += 1;
      }
      return send(res, 200, { ok: true, status: 'all_outputs_off', output_generation: S.generation });
    }
    if (url.pathname.startsWith('/api/auth/')) return send(res, 200, { ok: true, code: 'ok' });
    if (body.target_boot_id !== S.bootId) return send(res, 409, { ok: false, code: 'stale_boot' });
    const previous = S.requests.get(body.request_id);
    if (previous) return send(res, previous[0], previous[1]);
    const [code, out] = handleWrite(url.pathname, body);
    out.request_id = body.request_id;
    S.requests.set(body.request_id, [code, out]);
    return send(res, code, out);
  }
  res.writeHead(405);
  res.end();
});

// ---------------------------------------------------------------------------
//  WebSocket /ws — minimal RFC 6455 server (text frames out, input ignored),
//  so the page's freshness watchdog can be exercised: /mock/mute keeps the
//  socket OPEN while it stops delivering frames.
// ---------------------------------------------------------------------------
const GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';
const sockets = new Set();

function frame(text) {
  const payload = Buffer.from(text, 'utf8');
  const len = payload.length;
  let header;
  if (len < 126) {
    header = Buffer.from([0x81, len]);
  } else if (len < 65536) {
    header = Buffer.alloc(4);
    header[0] = 0x81; header[1] = 126;
    header.writeUInt16BE(len, 2);
  } else {
    header = Buffer.alloc(10);
    header[0] = 0x81; header[1] = 127;
    header.writeBigUInt64BE(BigInt(len), 2);
  }
  return Buffer.concat([header, payload]);
}

server.on('upgrade', (req, socket) => {
  const key = req.headers['sec-websocket-key'];
  if (!key || req.url.split('?')[0] !== '/ws') { socket.destroy(); return; }
  const accept = crypto.createHash('sha1').update(key + GUID).digest('base64');
  socket.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
    + `Sec-WebSocket-Accept: ${accept}\r\n\r\n`);
  socket.setNoDelay(true);
  sockets.add(socket);
  const drop = () => sockets.delete(socket);
  socket.on('close', drop);
  socket.on('error', drop);
  socket.on('data', () => { /* the channel is read-only for the browser */ });
  if (Date.now() >= S.muteUntil) { try { socket.write(frame(JSON.stringify(live()))); } catch (e) { drop(); } }
});

let pushTimer = null;
function restartPush() {
  if (pushTimer) clearInterval(pushTimer);
  pushTimer = setInterval(() => {
    if (!sockets.size) return;
    if (Date.now() < S.muteUntil || Date.now() < S.silenceUntil) return;   // open but silent
    const buf = frame(JSON.stringify(live()));
    for (const s of sockets) { try { s.write(buf); } catch (e) { sockets.delete(s); } }
  }, S.livePeriodMs);
}
restartPush();

// The node's one-second heartbeat between full documents: the frame identity
// and its age, never a new measurement.
setInterval(() => {
  if (!sockets.size || Date.now() < S.muteUntil || Date.now() < S.silenceUntil) return;
  const s = PHEC.sensorsSection();
  const hb = frame(JSON.stringify({
    type: 'hb', boot_id: S.bootId, uptime_s: Number(upS().toFixed(3)), sample_seq: s.sample_seq,
    sample_age_ms: s.ph.age_ms, link: s.link, state: s.state, ph_gate: s.gates.ph, ec_gate: s.gates.ec,
    sensor_fault_latched: PHEC.P.faultLatched, dosing_running: S.running && S.sessionActive,
  }));
  for (const sk of sockets) { try { sk.write(hb); } catch (e) { sockets.delete(sk); } }
}, 1000);

server.listen(PORT, () => console.log(`hydro web mock on http://localhost:${PORT} (simulated API, not the firmware)`));
