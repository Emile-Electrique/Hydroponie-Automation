/* session_history.js — historique du graphique, une heure au maximum, en RAM.
 *
 * Rôle : des vérifications rapides sur place. Ce n’est pas un stockage de
 * données. Il n’y a ni export, ni localStorage, ni IndexedDB, ni stockage sur
 * l’ESP32, ni rattrapage : recharger la page repart d’un historique vide, et le
 * nœud n’est jamais interrogé pour de l’historique. L’analyse longue et
 * l’exportation appartiennent au collecteur du PC, hors de cette interface.
 *
 * BORNE MÉMOIRE EXPLICITE. Tampons circulaires typés dimensionnés pour une
 * heure à la cadence la plus rapide supportée (1 s) plus une marge :
 *   3960 points × (8 o temps + 8 o pH + 8 o EC + 3 × 8 o température, TDS,
 *   salinité + 2 o indicateurs) ≈ 193 Kio,
 * plus au plus 200 marqueurs d’événements. Les points sortent du tampon par
 * ancienneté (60 min) ET par capacité, même sans nouvelle donnée : une session
 * déconnectée n’immobilise pas un vieil historique.
 *
 * AXE DU TEMPS. Base monotone : heure du navigateur au chargement + temps
 * écoulé (performance.now()). Une correction d’horloge du poste ne comprime
 * donc pas l’historique. Le temps d’un point est l’instant d’ACQUISITION estimé
 * (réception moins l’âge annoncé par le nœud), pas l’instant d’affichage.
 *
 * FIDÉLITÉ. Un cycle d’acquisition déjà vu n’est jamais ajouté deux fois. Une
 * interruption — silence, redémarrage du nœud, acquisition arrêtée alors que
 * les instantanés continuent d’arriver — devient un trou explicite qu’aucune
 * ligne ne traverse. Chaque voie a sa propre fraîcheur : une mise à jour de
 * l’EC ne fait jamais passer un pH périmé pour frais. Aucun point n’est inventé.
 */
(function (root, factory) {
  const api = factory();
  if (typeof module === 'object' && module.exports) module.exports = api;
  else root.SessionHistory = api;
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';

  const DEFAULTS = {
    retentionS: 3600,      // une heure, maximum absolu
    maxPoints: 3960,       // 3600 (1 h à 1 s, cadence la plus rapide) + 10 % de marge
    maxMarkers: 200,
    livePeriodS: 2,        // cadence de publication annoncée par le nœud
    acquisitionPeriodS: 2,
    gapFactor: 3,          // un silence de plus de 3 cadences est un trou
  };

  const F_PH = 1, F_PH_OK = 2, F_EC = 4, F_EC_OK = 8, F_GAP = 16, F_EC_OFF = 32, F_PH_GAP = 64, F_EC_GAP = 128;

  const isNum = (v) => typeof v === 'number' && isFinite(v);
  const perf = () => (typeof performance !== 'undefined' && performance.now ? performance.now() : Date.now());

  function create(options) {
    const o = Object.assign({}, DEFAULTS, options || {});
    const cap = Math.max(60, o.maxPoints | 0);
    // Base of the monotonic mapping, captured once for the life of the page.
    const baseWallMs = Date.now();
    const basePerf = perf();

    const t = new Float64Array(cap);
    // Float64 : une valeur retenue est EXACTEMENT celle que le nœud a envoyée,
    // sans requantification silencieuse de l’heure conservée.
    const ph = new Float64Array(cap);
    const ec = new Float64Array(cap);
    const fl = new Uint8Array(cap);
    // Les trois grandeurs de surveillance du même capteur PHEC : la même
    // trame, donc le même instant, mais chacune sa validité.
    const EXTRA = ['temperature_c', 'tds_ppm', 'salinity_ppm'];
    const xv = EXTRA.map(() => new Float64Array(cap));
    const xf = new Uint8Array(cap);  // bit 2k : présent, bit 2k+1 : valide
    let head = 0, count = 0;
    let s;

    function reset() {
      head = 0;
      count = 0;
      s = {
        bootId: null,
        bootTag: 0,
        lastCycles: null,
        lastCyclesAt: null,
        lastReceipt: null,
        lastSeq: null,
        lastPhMono: null,
        lastEcMono: null,
        livePeriodS: o.livePeriodS,
        acquisitionPeriodS: o.acquisitionPeriodS,
        maxSensorAgeS: null,
        markers: [],
        // Intervalles pendant lesquels une pompe a réellement été commandée
        // ON, appariés depuis les événements du nœud. Une impulsion ouverte
        // est celle d'une pompe qui tourne encore.
        pulses: [],
        pendingGap: null,
        pendingPhGap: false,
        pendingEcGap: false,
        gaps: 0,
        dropped: 0,
        restarts: 0,
        missedEvents: 0,
        rejected: 0,
        lastUptimeS: null,
        // Consignes EC successives observées pendant cette session de page.
        // Chaque entrée retient l'instant du changement et la consigne
        // PRÉCÉDENTE, pour que la consigne du moment ne soit jamais appliquée
        // rétroactivement à tout l'historique.
        targets: [],
      };
    }
    reset();

    const at = (i) => (head + i) % cap;
    const oldestT = () => (count ? t[head] : null);
    const newestT = () => (count ? t[at(count - 1)] : null);

    // The page's monotonic clock in seconds: browser time at load + elapsed.
    function nowS() { return (baseWallMs + (perf() - basePerf)) / 1000; }

    function gapThresholdS() {
      return o.gapFactor * Math.max(s.livePeriodS, s.acquisitionPeriodS);
    }

    function markGap(reason) {
      if (count && !s.pendingGap) {
        s.pendingGap = reason || 'gap';
        s.gaps += 1;
      }
    }

    function dropOldest(n) {
      const k = Math.min(n, count);
      head = (head + k) % cap;
      count -= k;
      s.dropped += k;
      if (count) fl[head] &= ~F_GAP;  // the first retained point has nothing before it
    }

    // Time-based eviction. Called on ingest AND on the page's own tick, so a
    // disconnected session expires instead of freezing an old hour on screen.
    function prune(atS) {
      const limit = (isNum(atS) ? atS : nowS()) - o.retentionS;
      let n = 0;
      while (n < count && t[at(n)] < limit) n++;
      if (n) dropOldest(n);
      const first = oldestT();
      if (first !== null) {
        if (s.markers.length && s.markers[0].x < first) s.markers = s.markers.filter((m) => m.x >= first);
      } else if (s.markers.length) {
        s.markers = s.markers.filter((m) => m.x >= limit);
      }
      // Une impulsion disparaît quand son intervalle est entièrement sorti de
      // la fenêtre conservée -- pas quand la pompe s'arrête. Une impulsion
      // encore ouverte est celle d'une pompe qui tourne : elle reste.
      if (s.pulses.length) s.pulses = s.pulses.filter((p) => p.open || p.to >= limit);
      return count;
    }

    function push(x, phv, phOk, ecv, ecOk, flags, extras) {
      if (count === cap) dropOldest(1);
      const i = at(count);
      t[i] = x;
      ph[i] = isNum(phv) ? phv : NaN;
      ec[i] = isNum(ecv) ? ecv : NaN;
      let f = flags;
      if (isNum(phv)) { f |= F_PH; if (phOk) f |= F_PH_OK; }
      if (isNum(ecv)) { f |= F_EC; if (ecOk) f |= F_EC_OK; }
      fl[i] = f;
      let g = 0;
      for (let k = 0; k < EXTRA.length; ++k) {
        const e = extras ? extras[k] : null;
        xv[k][i] = e && isNum(e.v) ? e.v : NaN;
        if (e && isNum(e.v)) { g |= 1 << (2 * k); if (e.ok) g |= 1 << (2 * k + 1); }
      }
      xf[i] = g;
      count++;
    }

    function ingestEvents(d, now, baseline) {
      const events = Array.isArray(d.recent_events) ? d.recent_events : [];
      const seqNow = isNum(d.recent_event_seq) ? d.recent_event_seq : null;
      if (baseline) {
        // Events from before this page opened are context, not session markers.
        s.lastSeq = seqNow !== null ? seqNow : events.reduce((m, e) => Math.max(m, e.seq || 0), 0);
        return;
      }
      const uptime = d.node && isNum(d.node.uptime_s) ? d.node.uptime_s : null;
      const fresh = events.filter((e) => isNum(e.seq) && e.seq > s.lastSeq).sort((a, b) => a.seq - b.seq);
      if (fresh.length && fresh[0].seq > s.lastSeq + 1) s.missedEvents += fresh[0].seq - s.lastSeq - 1;
      for (const e of fresh) {
        const tS = isNum(e.t_ms) ? e.t_ms / 1000 : null;
        const age = uptime !== null && tS !== null ? Math.max(0, uptime - tS) : 0;
        const x = now - age;
        s.markers.push({ x, type: e.type, subject: e.subject || null, on: !!e.on, code: e.code || null, bootTag: s.bootTag });
        notePulse(e, x);
        s.lastSeq = e.seq;
      }
      if (seqNow !== null && seqNow > s.lastSeq) {
        s.missedEvents += seqNow - s.lastSeq;
        s.lastSeq = seqNow;
      }
      if (s.markers.length > o.maxMarkers) s.markers.splice(0, s.markers.length - o.maxMarkers);
    }

    // Une impulsion se construit à partir des ÉVÉNEMENTS de début et de fin,
    // pas d'un sondage de l'état ON : une injection de 400 ms serait invisible
    // autrement. La fin porte la durée réellement commandée, donc l'intervalle
    // est exact même quand les deux événements arrivent dans la même poussée.
    function notePulse(e, x) {
      const pump = e.subject || null;
      if (!pump || !/^pump-[1-4]$/.test(pump)) return;
      if (e.type === 'action_started') {
        // Un nouveau départ remplace une impulsion restée ouverte pour cette
        // pompe : deux intervalles ouverts en même temps n'existent pas.
        s.pulses = s.pulses.filter((p) => !(p.open && p.pump === pump));
        s.pulses.push({ id: e.seq, pump: pump, from: x, to: null, open: true, bootTag: s.bootTag });
        return;
      }
      if (e.type !== 'action_ended') return;
      const open = s.pulses.filter((p) => p.open && p.pump === pump).pop();
      // La durée commandée est la mesure du nœud ; à défaut, l'ouverture
      // observée. On ne fabrique jamais une durée par différence de réception.
      const ran = isNum(e.elapsed_on_ms) ? e.elapsed_on_ms / 1000 : null;
      const from = ran !== null ? x - ran : (open ? open.from : x);
      if (open) {
        open.from = from;
        open.to = x;
        open.open = false;
        open.interrupted = /stop|ota|interrupt/i.test(e.code || '');
      } else {
        s.pulses.push({ id: e.seq, pump: pump, from: from, to: x, open: false, bootTag: s.bootTag,
                        interrupted: /stop|ota|interrupt/i.test(e.code || '') });
      }
      if (s.pulses.length > o.maxMarkers) s.pulses.splice(0, s.pulses.length - o.maxMarkers);
    }

    function channel(c, disabled) {
      if (disabled || !c) return { v: null, ok: false, mono: null, present: false };
      const mono = isNum(c.mono_s) ? c.mono_s : null;
      if (!isNum(c.value)) return { v: null, ok: false, mono, present: false };
      let ok = c.valid === true;
      if (ok && isNum(c.age_ms) && s.maxSensorAgeS !== null && c.age_ms / 1000 > s.maxSensorAgeS) ok = false;
      return { v: c.value, ok, mono, present: true };
    }

    // One live snapshot. receivedAtMs, when given, is read as this page's
    // monotonic-mapped clock in ms (the tests supply it); otherwise it is
    // derived from performance.now().
    function ingest(d, receivedAtMs) {
      const out = { added: false, gap: false, restart: false, rejected: false };
      if (!d || !d.node || !d.sensors) return out;
      const now = (isNum(receivedAtMs) ? receivedAtMs / 1000 : nowS());

      if (d.live) {
        if (isNum(d.live.period_ms) && d.live.period_ms > 0) s.livePeriodS = d.live.period_ms / 1000;
        if (isNum(d.live.max_sensor_age_ms)) s.maxSensorAgeS = d.live.max_sensor_age_ms / 1000;
      }
      if (isNum(d.sensors.period_ms) && d.sensors.period_ms > 0) s.acquisitionPeriodS = d.sensors.period_ms / 1000;

      const boot = d.node.boot_id;
      const firstSnapshot = s.bootId === null;
      const uptime = isNum(d.node.uptime_s) ? d.node.uptime_s : null;

      if (!firstSnapshot && boot === s.bootId && uptime !== null && s.lastUptimeS !== null && uptime < s.lastUptimeS - 1) {
        // An older snapshot overtook a newer one: never roll the view back.
        s.rejected += 1;
        out.rejected = true;
        return out;
      }
      if (!firstSnapshot && boot !== s.bootId) {
        out.restart = true;
        s.restarts += 1;
        s.bootTag += 1;
        markGap('node_restart');
        s.lastCycles = null;
        s.lastCyclesAt = null;
        s.lastPhMono = null;
        s.lastEcMono = null;
        s.lastSeq = 0;  // every event of the new boot happened after this page opened
      }
      if (s.lastReceipt !== null && now - s.lastReceipt > gapThresholdS()) markGap('no_live_data');
      s.lastReceipt = now;
      s.bootId = boot;
      if (uptime !== null) s.lastUptimeS = uptime;

      ingestEvents(d, now, firstSnapshot);

      const cycles = d.sensors.cycles;
      if (!isNum(cycles) || cycles === 0) return Object.assign(out, { gap: !!s.pendingGap });

      if (cycles === s.lastCycles) {
        // Snapshots keep arriving but acquisition has not produced a new cycle:
        // that is an acquisition outage, not continuity. Receipt times must not
        // be allowed to draw a line across it.
        if (s.lastCyclesAt !== null && now - s.lastCyclesAt > gapThresholdS()) markGap('acquisition_stalled');
        prune(now);
        return Object.assign(out, { gap: !!s.pendingGap });
      }
      s.lastCycles = cycles;
      s.lastCyclesAt = now;

      const ecDisabled = d.sensors.ec_ms_cm ? d.sensors.ec_ms_cm.enabled === false : false;
      const p = channel(d.sensors.ph, false);
      const e = channel(d.sensors.ec_ms_cm, ecDisabled);

      // Per-channel freshness: a channel whose own acquisition timestamp has
      // not moved did not acquire during this cycle.
      let phGap = s.pendingPhGap, ecGap = s.pendingEcGap;
      let phValue = p.present ? p.v : null, phOk = p.ok;
      let ecValue = e.present ? e.v : null, ecOk = e.ok;
      if (p.present && p.mono !== null && s.lastPhMono !== null && p.mono === s.lastPhMono) {
        phValue = null; phOk = false; phGap = true;
      } else if (p.mono !== null) {
        s.lastPhMono = p.mono;
      }
      if (e.present && e.mono !== null && s.lastEcMono !== null && e.mono === s.lastEcMono) {
        ecValue = null; ecOk = false; ecGap = true;
      } else if (e.mono !== null) {
        s.lastEcMono = e.mono;
      }

      // Acquisition instant on this page's clock: receipt minus the age the
      // node reports for that channel.
      const ages = [];
      if (p.present && isNum(d.sensors.ph.age_ms)) ages.push(d.sensors.ph.age_ms);
      if (e.present && d.sensors.ec_ms_cm && isNum(d.sensors.ec_ms_cm.age_ms)) ages.push(d.sensors.ec_ms_cm.age_ms);
      let x = now - (ages.length ? Math.min.apply(null, ages) : 0) / 1000;
      const prev = newestT();
      if (prev !== null && x <= prev) x = prev + 0.001;  // the axis only ever moves forward

      let flags = 0;
      if (s.pendingGap) flags |= F_GAP;
      if (ecDisabled) flags |= F_EC_OFF;
      if (phGap) flags |= F_PH_GAP;
      if (ecGap) flags |= F_EC_GAP;
      const extras = EXTRA.map((key) => {
        const c = channel(d.sensors[key], false);
        return { v: c.present ? c.v : null, ok: c.ok };
      });
      push(x, phValue, phOk, ecValue, ecOk, flags, extras);

      out.gap = !!s.pendingGap;
      s.pendingGap = null;
      s.pendingPhGap = false;
      s.pendingEcGap = false;
      out.added = true;
      prune(now);
      return out;
    }

    // Arrays for one chart with two independent Y scales. Invalid or stale
    // readings are kept but drawn apart (points, never a line), and every gap
    // becomes a null so no line spans a missing interval or a restart.
    function series() {
      const x = [], phOk = [], phBad = [], ecOk = [], ecBad = [];
      for (let i = 0; i < count; i++) {
        const j = at(i);
        const f = fl[j];
        if ((f & F_GAP) && i > 0) {
          x.push((t[at(i - 1)] + t[j]) / 2);
          phOk.push(null); phBad.push(null); ecOk.push(null); ecBad.push(null);
        }
        x.push(t[j]);
        const hasPh = (f & F_PH) !== 0, goodPh = (f & F_PH_OK) !== 0;
        const hasEc = (f & F_EC) !== 0, goodEc = (f & F_EC_OK) !== 0;
        phOk.push(hasPh && goodPh ? ph[j] : null);
        phBad.push(hasPh && !goodPh ? ph[j] : null);
        ecOk.push(hasEc && goodEc ? ec[j] : null);
        ecBad.push(hasEc && !goodEc ? ec[j] : null);
      }
      return { x, phOk, phBad, ecOk, ecBad };
    }

    // One monitoring quantity (temperature, TDS or salinity) on its own scale,
    // with the same gaps as the main series: a missing interval stays empty.
    function metric(key) {
      const k = EXTRA.indexOf(key);
      const x = [], ok = [], bad = [];
      if (k < 0) return { x, ok, bad };
      for (let i = 0; i < count; i++) {
        const j = at(i);
        if ((fl[j] & F_GAP) && i > 0) {
          x.push((t[at(i - 1)] + t[j]) / 2);
          ok.push(null); bad.push(null);
        }
        x.push(t[j]);
        const has = (xf[j] & (1 << (2 * k))) !== 0, good = (xf[j] & (1 << (2 * k + 1))) !== 0;
        ok.push(has && good ? xv[k][j] : null);
        bad.push(has && !good ? xv[k][j] : null);
      }
      return { x, ok, bad };
    }

    function markers() { return s.markers.slice(); }

    // Une impulsion encore ouverte n'est dessinée que jusqu'au dernier
    // instantané réellement reçu : si le lien tombe, elle cesse de s'allonger
    // au lieu de prétendre que la pompe tourne toujours.
    function pulses() {
      const edge = isNum(s.lastReceipt) ? s.lastReceipt : nowS();
      return s.pulses.map((p) => ({
        id: p.id, pump: p.pump, from: p.from, to: p.open ? edge : p.to,
        open: p.open, interrupted: !!p.interrupted, bootTag: p.bootTag,
      }));
    }

    // Consignes EC conservées en marche d'escalier, bornées à la rétention.
    function targetSteps() {
      const cutoff = nowS() - o.retentionS;
      while (s.targets.length > 1 && s.targets[1].atS < cutoff) s.targets.shift();
      return s.targets.slice();
    }

    // Appelé à chaque instantané : n'enregistre un palier que lorsque la
    // consigne ou la phase change réellement.
    function noteTarget(target, index, atS) {
      const last = s.targets.length ? s.targets[s.targets.length - 1] : null;
      const same = last && last.target === target && last.index === index;
      if (same) return;
      s.targets.push({ atS, target, index, previous: last ? last.target : null });
      if (s.targets.length > 64) s.targets.shift();
    }

    function stats() {
      const first = oldestT(), last = newestT();
      return {
        points: count,
        capacity: cap,
        retentionS: o.retentionS,
        firstS: first,
        lastS: last,
        coverageS: first !== null && last !== null ? last - first : 0,
        gaps: s.gaps,
        dropped: s.dropped,
        restarts: s.restarts,
        missedEvents: s.missedEvents,
        rejected: s.rejected,
        livePeriodS: s.livePeriodS,
        acquisitionPeriodS: s.acquisitionPeriodS,
        ecDisabled: count ? (fl[at(count - 1)] & F_EC_OFF) !== 0 : false,
        approxBytes: cap * 50 + s.markers.length * 64,
      };
    }

    return { ingest, prune, markGap, series, metric, markers, pulses, stats, nowS, targetSteps, noteTarget, clear: reset };
  }

  return { create, DEFAULTS };
});
