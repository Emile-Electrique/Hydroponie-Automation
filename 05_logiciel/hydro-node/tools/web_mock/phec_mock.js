/* phec_mock.js — the PHEC instrument as the web mock simulates it.
 *
 * SIMULATED API, NOT THE FIRMWARE. It reproduces the shapes and the decision
 * rules the page relies on (src/phec_service.cpp, src/web_json.cpp,
 * lib/hydro_core/src/hc_phec.cpp) so the interface can be exercised without a
 * bus: link and measurement states, per-loop gates, typed operations with
 * their states, the calibration wizard and its lease, discovery, the journal
 * revision, raw words. No byte goes anywhere.
 *
 * Test hooks (POST): /mock/phec?link=online|degraded|offline&report=0|2&temp=-5&ph=8.6 (empty value = back to simulated)
 */
'use strict';

const now = () => Date.now();
const round = (v, d) => (v === null || v === undefined ? null : Number(v.toFixed(d)));

const ELECTRODES = {
  k0_1: { k_cm: 0.1, scale: 0.01, ec_max: 200, res: 0.01, tds_max: 100, sal_max: 130, standard: 146.5, accuracy: 2 },
  k1: { k_cm: 1, scale: 1, ec_max: 2000, res: 1, tds_max: 1000, sal_max: 1300, standard: 1408, accuracy: 20 },
  k10: { k_cm: 10, scale: 1, ec_max: 20000, res: 1, tds_max: 10000, sal_max: 13000, standard: 12850, accuracy: 200 },
};
const PH_STANDARDS = { 1: 4.0, 2: 6.86, 3: 9.18 };
const FINAL = ['VERIFIED', 'FAILED', 'OUTCOME_UNKNOWN', 'CANCELLED'];

function create(getConfig) {
  const P = {
    seq: 0, lastRxMs: 0, linkForced: 'online', report: 0, tempOverride: null, phOverride: null,
    good: 0, failed: 0, settleUntil: now() + 10000, reportingVerified: true, outcomeUnknown: false,
    revision: 1, calRevision: 0, host: { address: 1, baud: 9600, parity: 'none' }, hostConfirmed: true,
    ops: [], nextOp: 1, wizard: null, window: [], history: [], discovery: { running: false, probes: 0, total: 0, found: [] },
    reportingTest: { active: false, restore_failed: false, interval_s: 0, chunks: 0, bytes: 0 },
    trace: [], traceOn: false, counters: { requests: 0, valid_replies: 0, timeouts: 0, crc_errors: 0, wrong_address: 0,
      wrong_function: 0, wrong_length: 0, wrong_echo: 0, modbus_exceptions: 0, extra_bytes: 0, truncated_frames: 0,
      uart_errors: 0, polls_ok: 0, polls_failed: 0, reconnects: 0, settings_reads: 0 },
    maintenance: 'none', faultLatched: false, faultCode: null, stops: 0, boundaries: 1,
    last: null, phControl: null, ecControl: null, medPh: [], medEc: [],
  };

  const cfg = () => getConfig();
  const wiring = () => cfg().transceiver !== 'unconfirmed';
  const spec = () => ELECTRODES[cfg().electrode] || null;

  function link() {
    if (!wiring()) return 'not_configured';
    if (P.failed >= (cfg().fail_cycles || 3)) return 'offline';
    if (P.seq === 0) return 'connecting';
    if (P.failed > 0) return 'degraded';
    return 'online';
  }
  function fresh() { return P.seq > 0 && now() - P.lastRxMs <= (cfg().freshness_ms || 3000); }

  // One poll cycle per second, as the bus worker does.
  function poll(physics) {
    if (!wiring() || P.paused) return;
    P.counters.requests += 1;
    if (P.linkForced === 'offline' || (P.linkForced === 'degraded' && Math.random() < 0.5)) {
      P.failed += 1; P.good = 0; P.medPh = []; P.medEc = [];
      P.counters.timeouts += 1; P.counters.polls_failed += 1;
      return;
    }
    const wasOffline = P.failed >= (cfg().fail_cycles || 3);
    P.failed = 0;
    P.counters.valid_replies += 1; P.counters.polls_ok += 1;
    const e = spec();
    // A forced pH (an uncalibrated electrode, a probe out of the solution)
    // still wanders by a hundredth, as the real instrument's does.
    const ph = P.phOverride !== null ? P.phOverride + 0.01 * Math.sin(now() / 7000) : physics.ph;
    const ecUs = physics.ec * 1000;
    const temp = P.tempOverride !== null ? P.tempOverride : 22.1 + 0.2 * Math.sin(now() / 60000);
    const raw = [Math.round(ph * 100), Math.round(e ? ecUs / e.scale : ecUs), (Math.round(temp * 10) + 65536) % 65536,
      Math.round(e ? ecUs / 2 / e.scale : ecUs / 2), Math.round(e ? ecUs * 0.65 / e.scale : ecUs * 0.65)];
    P.seq += 1;
    P.lastRxMs = now();
    if (wasOffline) { P.counters.reconnects += 1; P.settleUntil = now() + 1000 * (cfg().settle_s || 10); }
    const tempOk = temp >= 0 && temp <= 60;
    P.last = {
      raw, ph: { value: ph, decoded: ph, quality: ph <= 14 ? 'ok' : 'outside_measurable_range' },
      ec: e ? { value: ecUs, decoded: ecUs, quality: ecUs >= e.ec_max - e.res ? 'at_full_scale' : 'ok' }
        : { value: null, decoded: null, quality: 'electrode_profile_unconfirmed' },
      temp: { value: tempOk ? temp : null, decoded: temp, quality: tempOk ? 'ok' : 'outside_operating_range' },
      tds: e ? { value: ecUs / 2, decoded: ecUs / 2, quality: 'ok' } : { value: null, decoded: null, quality: 'electrode_profile_unconfirmed' },
      sal: e ? { value: ecUs * 0.65, decoded: ecUs * 0.65, quality: 'ok' } : { value: null, decoded: null, quality: 'electrode_profile_unconfirmed' },
    };
    if (P.maintenance !== 'none') {
      P.good = 0; P.medPh = []; P.medEc = [];
      if (P.wizard) {
        const v = P.wizard.kind === 'ph' ? ph : ecUs;
        P.window.push({ t: now(), v, temp });
        while (P.window.length && now() - P.window[0].t > 300000) P.window.shift();
      }
    } else {
      P.good += 1;
      P.medPh.push(ph); if (P.medPh.length > 3) P.medPh.shift();
      if (e) { P.medEc.push(ecUs); if (P.medEc.length > 3) P.medEc.shift(); }
    }
    const median = (a) => (a.length < (cfg().median_window || 3) ? null : a.slice().sort((x, y) => x - y)[Math.floor(a.length / 2)]);
    P.phControl = median(P.medPh);
    P.ecControl = median(P.medEc);
    if (P.traceOn) {
      P.trace.push({ t_ms: Math.round(process.uptime() * 1000), dir: 'tx', hex: '01 03 00 00 00 05 85 C9', length: 8 });
      P.trace.push({ t_ms: Math.round(process.uptime() * 1000) + 21, dir: 'rx', hex: '01 03 0A ' + raw.map((r) => ((r >> 8) & 255).toString(16).padStart(2, '0').toUpperCase() + ' ' + (r & 255).toString(16).padStart(2, '0').toUpperCase()).join(' ') + ' ..', length: 15 });
      while (P.trace.length > 20) P.trace.shift();
    }
  }

  function gate(ecLoop) {
    if (!wiring()) return 'wiring_unconfirmed';
    if (P.maintenance !== 'none') return 'maintenance';
    if (P.outcomeUnknown) return 'write_outcome_unknown';
    const l = link();
    if (l === 'offline' || l === 'connecting') return 'offline';
    if (!fresh()) return 'stale';
    if (l === 'degraded') return 'degraded';
    if (ecLoop && !spec()) return 'electrode_profile_unconfirmed';
    const last = P.last || {};
    if (ecLoop ? (last.ec && last.ec.quality !== 'ok' && last.ec.quality !== 'at_full_scale') : (last.ph && last.ph.quality !== 'ok')) return 'channel_invalid';
    if (last.temp && last.temp.quality !== 'ok') return 'temperature_invalid';
    if (ecLoop && last.ec && last.ec.quality === 'at_full_scale') return 'at_full_scale';
    if (!P.reportingVerified || P.report !== 0) return 'reporting_unverified';
    if (now() < P.settleUntil) return 'settling';
    if (P.good < (cfg().ready_polls || 3) || (ecLoop ? P.ecControl === null : P.phControl === null)) return 'qualifying';
    return 'ready';
  }
  function faultGate(g) { return !['ready', 'degraded', 'settling', 'qualifying', 'at_full_scale'].includes(g); }

  function mstate() {
    if (!wiring()) return 'unconfigured';
    if (P.maintenance === 'calibration_ph' || P.maintenance === 'calibration_ec') return 'calibrating';
    if (P.maintenance !== 'none') return 'maintenance';
    const l = link();
    if (!fresh() || l === 'offline' || l === 'connecting') return 'stale';
    const last = P.last || {};
    if ((last.ph && last.ph.quality !== 'ok') || (last.temp && last.temp.quality !== 'ok')) return 'invalid';
    if (now() < P.settleUntil || P.good < (cfg().ready_polls || 3)) return 'settling';
    return 'valid';
  }

  function channel(c, dec, extra) {
    const age = P.seq ? now() - P.lastRxMs : null;
    const valid = !!(c && c.value !== null && P.seq && age <= (cfg().freshness_ms || 3000));
    return Object.assign({
      value: c && c.value !== null ? round(c.value, dec) : null, unit: extra.unit,
      quality: !P.seq ? 'not_acquired' : (c && c.value !== null && !valid ? 'stale' : (c ? c.quality : 'not_acquired')),
      valid, age_ms: age, mono_s: P.seq ? round(P.lastRxMs / 1000, 3) : null,
      decoded: c && c.decoded !== null ? round(c.decoded, dec) : null, raw: extra.raw,
    }, extra.more || {});
  }

  function sensorsSection() {
    const last = P.last || {};
    const raw = last.raw || [0, 0, 0, 0, 0];
    const ec = last.ec;
    return {
      source: 'phec_modbus_rtu', wiring_confirmed: wiring(), link: link(), state: mstate(),
      gates: { ph: gate(false), ec: gate(true) }, maintenance: P.maintenance,
      electrode_profile: cfg().electrode, sample_seq: P.seq, cycles: P.seq,
      period_ms: cfg().poll_period_ms, freshness_ms: cfg().freshness_ms, boundaries: P.boundaries,
      ph: channel(last.ph, 3, { unit: 'pH', raw: P.seq ? raw[0] : null }),
      ec_ms_cm: channel(ec ? { value: ec.value === null ? null : ec.value / 1000, decoded: ec.decoded === null ? null : ec.decoded / 1000, quality: ec.quality } : null, 5,
        { unit: 'mS/cm', raw: P.seq ? raw[1] : null, more: { us_cm: ec && ec.value !== null ? round(ec.value, 2) : null, at_full_scale: !!(ec && ec.quality === 'at_full_scale'), decimals: cfg().electrode === 'k0_1' ? 5 : 3, compensation: 'sensor_reported_not_documented' } }),
      temperature_c: channel(last.temp, 2, { unit: '°C', raw: P.seq ? raw[2] : null }),
      tds_ppm: channel(last.tds, 2, { unit: 'ppm', raw: P.seq ? raw[3] : null }),
      salinity_ppm: channel(last.sal, 2, { unit: 'ppm', raw: P.seq ? raw[4] : null }),
      control: { ph: P.phControl === null ? null : round(P.phControl, 3), ec_ms_cm: P.ecControl === null ? null : round(P.ecControl / 1000, 3) },
      reporting_verified_off: P.reportingVerified && P.report === 0, outcome_unknown: P.outcomeUnknown,
      settle_remaining_ms: Math.max(0, P.settleUntil - now()), consecutive_good: P.good, consecutive_failed: P.failed,
      polls_ok: P.counters.polls_ok, polls_failed: P.counters.polls_failed, ui_smoothing_ms: cfg().ui_smoothing_ms,
      revision: P.revision, calibration_revision: P.calRevision,
      fault: { latched: P.faultLatched, code: P.faultLatched ? P.faultCode : null, stops_since_boot: P.stops, last_stop_latency_ms: 4.2, max_stop_latency_ms: 11.8 },
    };
  }

  function stability() {
    const w = P.wizard;
    const winS = cfg().cal_window_s || 20;
    const pts = P.window.filter((p) => now() - p.t <= winS * 1000);
    const vals = pts.map((p) => p.v), temps = pts.map((p) => p.temp);
    const span = pts.length ? (pts[pts.length - 1].t - pts[0].t) / 1000 : 0;
    const mean = vals.length ? vals.reduce((a, b) => a + b, 0) / vals.length : null;
    const spread = vals.length ? Math.max(...vals) - Math.min(...vals) : null;
    const tspread = temps.length ? Math.max(...temps) - Math.min(...temps) : null;
    const e = spec();
    const limit = w && w.kind === 'ec' ? Math.max(3 * (e ? e.res : 1), 0.005 * (mean || 0)) : (cfg().cal_ph_p2p || 0.03);
    const covered = pts.length >= (cfg().cal_min_samples || 10) && span + 1.5 >= winS;
    return { stable: covered && spread <= limit + 1e-9 && tspread <= (cfg().cal_temp_p2p_c || 0.2) + 1e-9, covered,
      samples: pts.length, span_s: Math.floor(span), mean: mean === null ? null : round(mean, w && w.kind === 'ec' ? 2 : 3),
      spread: spread === null ? null : round(spread, 3), temperature_spread_c: tspread === null ? null : round(tspread, 2),
      spread_limit: round(limit, 3), temperature_spread_limit_c: cfg().cal_temp_p2p_c || 0.2, window_s: winS, min_samples: cfg().cal_min_samples || 10 };
  }

  function sensorDoc() {
    const e = spec();
    const w = P.wizard;
    return {
      source: 'phec_modbus_rtu', revision: P.revision, calibration_revision: P.calRevision,
      link: link(), state: mstate(), gates: { ph: gate(false), ec: gate(true) },
      sample_seq: P.seq, age_ms: P.seq ? now() - P.lastRxMs : null,
      hardware: { transceiver: cfg().transceiver, confirmed: wiring(),
        // A frame from the instrument since the bus opened is what verifies the wiring.
        verified_by_reply: wiring() && P.seq > 0,
        installed_profile: cfg().transceiver === 'auto_direction' && cfg().tx_pin === 23 && cfg().rx_pin === 18 && cfg().de_pin === null,
        tx_pin: cfg().tx_pin, rx_pin: cfg().rx_pin,
        de_pin: cfg().transceiver === 'manual_de_re' ? cfg().de_pin : null, de_active_high: !!cfg().de_active_high, uart: 'UART2', bus_open: wiring() },
      host: Object.assign({ data_bits: 8, stop_bits: 1 }, P.host), host_confirmed: P.hostConfirmed,
      last_known_working: Object.assign({ data_bits: 8, stop_bits: 1 }, P.host),
      observed: wiring() && P.seq ? { address: P.host.address, baud_code: '0x' + String(P.host.baud === 115200 ? 1152 : P.host.baud === 57600 ? 5760 : P.host.baud === 19200 ? 1920 : P.host.baud).padStart(4, '0'),
        baud: P.host.baud, parity_code: 0, parity_meaning: 'none', reporting_interval_s: P.report, read_age_ms: 12000 } : null,
      reporting_verified_off: P.reportingVerified && P.report === 0, outcome_unknown: P.outcomeUnknown, pending_change: null,
      electrode: e ? { profile: cfg().electrode, confirmed: true, k_cm: e.k_cm, ec_max_us_cm: e.ec_max, ec_resolution_us_cm: e.res,
        ec_accuracy_us_cm: e.accuracy, tds_max_ppm: e.tds_max, salinity_max_ppm: e.sal_max, calibration_standard_us_cm: e.standard }
        : { profile: 'unconfirmed', confirmed: false },
      specifications: { ph_resolution: 0.01, ph_accuracy: 0.02, ec_accuracy: '1 % of full scale', temperature_min_c: 0, temperature_max_c: 60,
        source: 'PHEC Five-in-One Sensor Product User Manual V1.1, pp. 3-4' },
      compensation: 'sensor_reported_not_documented', maintenance: P.maintenance,
      calibration: Object.assign({
        active: !!w, kind: w ? w.kind : null, lease_expired: !!(w && w.leaseExpired), restored_after_reset: false,
        verifying: !!(w && w.verifying), steps: w ? w.steps : [{ result: 'none' }, { result: 'none' }, { result: 'none' }],
        ph_verify_tolerance: cfg().cal_ph_verify || 0.05, ec_verify_tolerance_us_cm: e ? Math.max(e.accuracy, 2 * e.res) : null,
        reminder_days: cfg().cal_reminder_days, history: P.history.slice().reverse(),
      }, w ? { stability: stability(), immersed_s: w.immersedMs ? Math.floor((now() - w.immersedMs) / 1000) : null, immersion_wait_s: cfg().cal_ec_immersion_s || 60 } : {}),
      operations: P.ops.slice().reverse().map(opView),
      discovery: P.discovery, reporting_test: P.reportingTest, journal_stored: true,
    };
  }

  function diagnostics() {
    const last = P.last || {};
    return {
      link: link(), state: mstate(), last_valid_frame_age_ms: P.seq ? now() - P.lastRxMs : null,
      channel_quality: { ph: (last.ph || {}).quality || 'not_acquired', ec_ms_cm: (last.ec || {}).quality || 'not_acquired',
        temperature_c: (last.temp || {}).quality || 'not_acquired', tds_ppm: (last.tds || {}).quality || 'not_acquired', salinity_ppm: (last.sal || {}).quality || 'not_acquired' },
      poll_period_ms: cfg().poll_period_ms, response_timeout_ms: cfg().response_timeout_ms, read_retries: cfg().read_retries,
      freshness_ms: cfg().freshness_ms, offline_retry_ms: link() === 'offline' ? 4000 : 0,
      uart: { port: 'UART2', baud: P.host.baud, framing: '8N1', inter_frame_us: 3647, poll_budget_us: 382292, frames_sent: P.counters.requests,
        bytes_received: P.counters.valid_replies * 15, bytes_discarded: 0, parity_errors: 0, framing_errors: 0, overflows: 0, open_failures: 0 },
      counters: P.counters, latency_ms: { last: 21.4, max: 34.9, mean: 22.8 }, last_status: P.failed ? 'timeout' : 'ok', last_exception: null,
      last_configuration_operation: P.ops.filter((o) => !['test_link', 'read_config', 'trace'].includes(o.type)).map(opView).pop() || null,
      trace_enabled: P.traceOn, trace_remaining_s: P.traceOn ? 540 : 0, trace: P.traceOn ? P.trace : [],
    };
  }

  function opView(o) {
    return { op_id: o.id, type: o.type, state: o.state, code: o.code, detail: o.detail, request_id: o.request_id,
      transmissions: o.tx || 0, old: o.old === undefined ? -1 : o.old, requested: o.req === undefined ? -1 : o.req,
      observed: o.obs === undefined ? -1 : o.obs, age_ms: now() - o.created };
  }

  function addOp(body, type) {
    const o = { id: P.nextOp++, type, state: 'QUEUED', code: 'queued', detail: '', request_id: body.request_id, created: now(), tx: 0 };
    P.ops.push(o);
    while (P.ops.length > 8) P.ops.shift();
    return o;
  }
  const finish = (o, state, code, detail) => { o.state = state; o.code = code; o.detail = detail || ''; };

  // The typed operation, validated as the firmware validates it.
  function submit(body, ctx) {
    const type = body.op;
    const known = ['test_link', 'read_config', 'set_address', 'set_baud', 'set_parity', 'disable_reporting', 'reporting_test_start',
      'reporting_test_stop', 'calibration_begin', 'calibration_immersed', 'calibration_point', 'calibration_finish',
      'calibration_cancel', 'discover', 'discover_cancel', 'vendor_address_query', 'set_host_tuple', 'trace', 'resolve_unknown'];
    if (!known.includes(type)) return [400, { ok: false, status: 'REJECTED', code: 'unknown_operation' }];
    const mutating = ['set_address', 'set_baud', 'set_parity', 'disable_reporting', 'reporting_test_start', 'calibration_point', 'set_host_tuple', 'resolve_unknown'];
    if (mutating.includes(type) && body.expected_revision !== P.revision) {
      return [409, { ok: false, status: 'REJECTED', code: 'stale_sensor_revision', message: 'the sensor state changed; reload and review before retrying' }];
    }
    if (type === 'set_parity' && body.value !== 'none' && !cfg().parity_capability) {
      return [409, { ok: false, status: 'REJECTED', code: 'parity_capability_unconfirmed' }];
    }
    const needsLock = ['set_address', 'set_baud', 'set_parity', 'disable_reporting', 'reporting_test_start', 'calibration_begin', 'discover', 'vendor_address_query', 'set_host_tuple'];
    const o = addOp(body, type);
    if (!wiring() && type !== 'trace') { finish(o, 'FAILED', 'wiring_unconfirmed'); return receipt(o); }
    if (needsLock.includes(type) && ctx.sessionRunning()) { finish(o, 'FAILED', 'session_running'); return receipt(o); }
    o.state = 'RUNNING';
    setTimeout(() => run(o, body, ctx), 400);
    return receipt(o);
  }
  const receipt = (o) => [202, { ok: true, status: o.state, code: o.code, op_id: o.id, sensor_revision: P.revision }];

  function run(o, body, ctx) {
    switch (o.type) {
      case 'test_link': return P.seq && link() !== 'offline' ? finish(o, 'VERIFIED', 'link_ok', 'raw ' + (P.last.raw || []).map((r) => r.toString(16).toUpperCase().padStart(4, '0')).join(' '))
        : finish(o, 'FAILED', 'timeout');
      case 'read_config': P.counters.settings_reads += 1; return link() === 'online' ? finish(o, 'VERIFIED', 'settings_read') : finish(o, 'FAILED', 'timeout');
      case 'set_address': case 'set_baud': case 'set_parity':
        o.tx = 1; o.state = 'ACKNOWLEDGED'; o.code = 'write_acknowledged';
        setTimeout(() => {
          if (o.type === 'set_address') P.host.address = Number(body.value);
          if (o.type === 'set_baud') P.host.baud = Number(body.value);
          if (o.type === 'set_parity') P.host.parity = body.value;
          P.revision += 1;
          P.settleUntil = now() + 10000;
          finish(o, 'VERIFIED', 'verified', 'readback agrees with the requested setting');
        }, 1200);
        return undefined;
      case 'disable_reporting': o.tx = 1; P.report = 0; P.reportingVerified = true; P.revision += 1; return finish(o, 'VERIFIED', 'reporting_disabled_verified', 'register 0x0033 reads 0');
      case 'reporting_test_start':
        o.tx = 1; P.maintenance = 'reporting_test'; P.paused = true;
        P.reportingTest = { active: true, restore_failed: false, interval_s: Number(body.value), chunks: 0, bytes: 0 };
        return finish(o, 'VERIFIED', 'reporting_test_running');
      case 'reporting_test_stop':
        P.maintenance = 'none'; P.paused = false; P.reportingTest.active = false; P.report = 0; P.reportingVerified = true; P.revision += 1;
        return finish(o, 'VERIFIED', 'reporting_disabled_verified');
      case 'calibration_begin': {
        const kind = body.kind === 'ec' ? 'ec' : 'ph';
        if (kind === 'ec' && !spec()) return finish(o, 'FAILED', 'electrode_profile_unconfirmed');
        P.wizard = { kind, steps: [{ result: 'none' }, { result: 'none' }, { result: 'none' }], leaseMs: now(), leaseExpired: false,
          verifying: false, note: body.note || '', immersedMs: 0 };
        P.window = [];
        P.maintenance = kind === 'ph' ? 'calibration_ph' : 'calibration_ec';
        return finish(o, 'VERIFIED', 'calibration_started');
      }
      case 'calibration_immersed': if (P.wizard) { P.wizard.immersedMs = now(); P.window = []; } return finish(o, 'VERIFIED', 'immersion_recorded');
      case 'calibration_point': {
        const w = P.wizard;
        if (!w) return finish(o, 'FAILED', 'calibration_not_open');
        const st = stability();
        if (!st.stable) return finish(o, 'FAILED', 'not_stable', st.samples + ' samples');
        const idx = w.kind === 'ph' ? Number(body.point) - 1 : 0;
        o.tx = 1; o.old = st.mean;
        w.steps[idx] = { result: 'acknowledged', before: st.mean, after: null };
        P.calRevision += 1;
        o.state = 'ACKNOWLEDGED'; o.code = 'command_acknowledged';
        w.verifying = true; P.window = [];
        ctx.calibrate(w.kind, w.kind === 'ph' ? PH_STANDARDS[idx + 1] : (spec() || { standard: 1408 }).standard);
        const ref = w.kind === 'ph' ? PH_STANDARDS[idx + 1] : (spec() || { standard: 1408 }).standard;
        P.history.push({ kind: w.kind, point: w.kind === 'ph' ? idx + 1 : 0, result: 'acknowledged', reference: ref, before: st.mean, after: null,
          temperature_c: 22.1, utc_ms: now(), boot_seq: 1, uptime_s: Math.round(process.uptime()), calibration_revision: P.calRevision, note: w.note, source: 'recorded_by_the_controller' });
        const check = () => {
          if (!P.wizard) return;
          const s2 = stability();
          if (!s2.stable) { setTimeout(check, 1000); return; }
          const ok = Math.abs(s2.mean - ref) <= (w.kind === 'ph' ? (cfg().cal_ph_verify || 0.05) : Math.max((spec() || {}).accuracy || 20, 2));
          w.steps[idx] = { result: ok ? 'verified' : 'verification_failed', before: st.mean, after: s2.mean };
          w.verifying = false;
          const rec = P.history[P.history.length - 1];
          rec.result = w.steps[idx].result; rec.after = s2.mean;
          finish(o, ok ? 'VERIFIED' : 'FAILED', ok ? 'reading_verified' : 'verification_failed', 'after ' + s2.mean + ' vs reference ' + ref);
        };
        setTimeout(check, 1000);
        return undefined;
      }
      case 'calibration_finish': case 'calibration_cancel':
        if (!body.confirm) return finish(o, 'FAILED', 'probes_not_confirmed');
        P.wizard = null; P.window = []; P.maintenance = 'none'; P.good = 0; P.medPh = []; P.medEc = [];
        P.settleUntil = now() + 1000 * Math.max(cfg().cal_exit_settle_s || 20, cfg().settle_s || 10);
        ctx.restore();
        return finish(o, 'VERIFIED', o.type === 'calibration_finish' ? 'calibration_finished' : 'calibration_cancelled');
      case 'discover':
        P.maintenance = 'discovery'; P.paused = true; P.discovery = { running: true, probes: 0, total: 1237, found: [] };
        setTimeout(() => {
          P.discovery = { running: false, probes: 2, total: 1237, found: [{ address: P.host.address, baud: P.host.baud }] };
          P.maintenance = 'none'; P.paused = false;
          finish(o, 'VERIFIED', 'one_responder', '1 found: ' + P.host.address + '@' + P.host.baud);
        }, 2500);
        return undefined;
      case 'discover_cancel': P.discovery.running = false; P.maintenance = 'none'; P.paused = false; return finish(o, 'VERIFIED', 'applied');
      case 'vendor_address_query': if (!body.confirm) return finish(o, 'FAILED', 'single_instrument_not_confirmed');
        o.obs = P.host.address; return finish(o, 'VERIFIED', 'address_reported', 'the instrument reports address ' + P.host.address);
      case 'set_host_tuple': P.host = { address: body.address, baud: body.baud, parity: body.parity || 'none' }; P.revision += 1;
        return finish(o, 'VERIFIED', 'host_settings_confirmed');
      case 'trace': P.traceOn = !!body.on; if (!P.traceOn) P.trace = []; return finish(o, 'VERIFIED', 'applied');
      case 'resolve_unknown': if (!body.confirm) return finish(o, 'FAILED', 'decision_not_confirmed');
        P.outcomeUnknown = false; P.revision += 1; return finish(o, 'VERIFIED', 'decision_recorded');
      default: return finish(o, 'FAILED', 'unsupported_operation');
    }
  }

  function op(id) { const o = P.ops.find((x) => x.id === id); return o ? opView(o) : null; }
  function lease() { if (P.wizard) { P.wizard.leaseMs = now(); P.wizard.leaseExpired = false; } }
  function tick() { if (P.wizard && now() - P.wizard.leaseMs > 60000) P.wizard.leaseExpired = true; }

  function hook(params) {
    if (params.has('link')) P.linkForced = params.get('link');
    if (params.has('report')) { P.report = Number(params.get('report')); P.reportingVerified = P.report === 0; }
    if (params.has('temp')) P.tempOverride = params.get('temp') === '' ? null : Number(params.get('temp'));
    if (params.has('ph')) P.phOverride = params.get('ph') === '' ? null : Number(params.get('ph'));
    if (params.has('unknown')) P.outcomeUnknown = params.get('unknown') === '1';
    return { link: link(), state: mstate(), gates: { ph: gate(false), ec: gate(true) } };
  }

  return { P, poll, gate, faultGate, link, mstate, sensorsSection, sensorDoc, diagnostics, submit, op, lease, tick, hook, FINAL };
}

module.exports = { create, ELECTRODES };
