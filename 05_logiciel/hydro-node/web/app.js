/* hydro-node — interface locale hors ligne (servie par l'ESP32, aucune
 * ressource externe).
 *
 * RÔLE. Conduire l'installation en quelques gestes : lire pH et EC avec leur
 * cible (et la température, les TDS et la salinité du même capteur PHEC),
 * démarrer et arrêter le dosage, doser une quantité mesurée à la main,
 * remplir une bouteille, régler l'éclairage, mettre en service et étalonner
 * le capteur. Le nœud reste l'autorité : cette
 * page observe et commande, elle ne tient aucune horloge de recette ni aucune
 * décision de dosage. Recharger la page ou se reconnecter ne redémarre rien.
 *
 * DONNÉES EN DIRECT. WebSocket /ws à la cadence publiée par le nœud, avec un
 * repli borné par /api/status et un chien de garde sur la dernière trame
 * valide. Un instantané plus ancien que le dernier appliqué est rejeté. Entre
 * deux documents, un battement d'une seconde ({type:"hb"}) garde le lien
 * vivant sans jamais faire passer une ancienne mesure pour neuve.
 *
 * ÉCRITURES. Une intention d'opérateur = un request_id. Une requête restée
 * sans réponse est rejouée à l'identique, donc jamais exécutée deux fois. Une
 * écriture dont l'issue reste inconnue est annoncée comme telle.
 *
 * DONNÉES MANQUANTES. Une mesure absente s'affiche « — », jamais zéro et
 * jamais une valeur périmée présentée comme fraîche.
 */
(function () {
  'use strict';

  const { T } = HydroLabels;

  // =========================================================================
  //  Utilitaires
  // =========================================================================
  const $ = (sel, root) => (root || document).querySelector(sel);
  const $$ = (sel, root) => Array.from((root || document).querySelectorAll(sel));
  const isNum = (v) => typeof v === 'number' && isFinite(v);

  function h(tag, props, ...kids) {
    const node = document.createElement(tag);
    if (props) {
      for (const [k, v] of Object.entries(props)) {
        if (v === null || v === undefined || v === false) continue;
        if (k === 'class') node.className = v;
        else if (k === 'text') node.textContent = v;
        else if (k === 'dataset') Object.assign(node.dataset, v);
        else if (k.startsWith('on') && typeof v === 'function') node.addEventListener(k.slice(2), v);
        else node.setAttribute(k, v === true ? '' : String(v));
      }
    }
    for (const kid of kids.flat(3)) {
      if (kid === null || kid === undefined || kid === false) continue;
      node.append(kid instanceof Node ? kid : document.createTextNode(String(kid)));
    }
    return node;
  }
  // Ajoute en ignorant null/undefined/false : un enfant conditionnel absent ne
  // doit jamais apparaître comme le texte « null ».
  const add = (node, ...kids) => {
    if (!node) return node;
    for (const k of kids.flat(3)) {
      if (k === null || k === undefined || k === false) continue;
      node.append(k instanceof Node ? k : document.createTextNode(String(k)));
    }
    return node;
  };
  const fill = (node, ...kids) => { if (node) node.textContent = ''; return add(node, ...kids); };

  // Nombres en français : virgule décimale à l'affichage, virgule ET point
  // acceptés à la saisie.
  const fmt = (v, d) => (isNum(v) ? v.toFixed(d).replace('.', ',') : '—');
  function parseNum(text) {
    if (typeof text !== 'string') return NaN;
    const t = text.trim().replace(',', '.');
    if (t === '') return NaN;
    const v = Number(t);
    return isFinite(v) ? v : NaN;
  }
  const numOf = (input) => parseNum(input ? input.value : '');

  function rid() {
    const a = new Uint8Array(12);
    (window.crypto || window.msCrypto).getRandomValues(a);
    return Array.from(a, (x) => x.toString(16).padStart(2, '0')).join('');
  }

  // Temps écoulé d’une session de culture, dans la forme demandée : « <1h »
  // sous l’heure, les heures avec au plus une décimale ensuite, puis des jours
  // entiers à partir de 24 h. La valeur est TRONQUÉE, jamais arrondie : 23 h 59
  // ne doit pas s’afficher « 1j ». Sans session, « — ».
  function elapsedText(seconds) {
    if (!isNum(seconds) || seconds < 0) return '—';
    if (seconds < 3600) return '<1h';
    if (seconds < 86400) {
      const tenths = Math.floor(seconds / 360) / 10;   // troncature au dixième
      return (Number.isInteger(tenths) ? String(tenths) : tenths.toFixed(1)) + 'h';
    }
    return Math.floor(seconds / 86400) + 'j';
  }

  const MINUTE = 60;
  function durText(s) {
    if (!isNum(s) || s < 0) return '—';
    if (s < MINUTE) return Math.round(s) + ' s';
    if (s < 3600) return Math.floor(s / MINUTE) + ' min';
    const h_ = Math.floor(s / 3600);
    return h_ + ' h ' + Math.floor((s % 3600) / MINUTE) + ' min';
  }

  // =========================================================================
  //  État de la page
  // =========================================================================
  const state = {
    live: null,           // dernier instantané appliqué
    config: null,         // document de configuration
    caps: null,
    tab: 'dashboard',
    connected: false,
    stale: false,
    lastFrameMs: 0,
    ws: null,
    reconnectMs: 500,
    fallbackTimer: null,
    watchdog: null,
    inFlight: 0,
    pendingDoseRid: null,
    chart: null,
    session: null,
  };

  const live = () => state.live;
  // Le contrat de données entre cette page et le micrologiciel (app_config.h,
  // kUiContract). Différent : la page vient d'un cache périmé.
  const UI_CONTRACT = 11;
  const cfgObj = (name) => (state.config && state.config.objects ? state.config.objects[name] : null);

  // =========================================================================
  //  Réseau
  // =========================================================================
  async function api(path, opts) {
    const init = Object.assign({ headers: {} }, opts || {});
    if (init.method === 'POST') {
      // En-tête exigé par le nœud : une requête tierce est refusée.
      init.headers['X-Hydro-Request'] = '1';
    }
    if (init.body && typeof init.body !== 'string') {
      init.headers['Content-Type'] = 'application/json';
      init.body = JSON.stringify(init.body);
    }
    const res = await fetch(path, init);
    let data = null;
    try { data = await res.json(); } catch (e) { data = null; }
    return { ok: res.ok, status: res.status, data };
  }

  // Une lecture refusée (nœud occupé ou mémoire basse : 503) ou perdue en
  // route est retentée quelques fois : sans sa configuration, la page n'aurait
  // rien à afficher. Une erreur 4xx est une vraie réponse et n'est pas retentée.
  async function apiRetry(path, tries) {
    const n = tries || 5;
    let r = { ok: false, status: 0, data: null };
    for (let i = 0; i < n; i++) {
      try { r = await api(path); } catch (e) { r = { ok: false, status: 0, data: null }; }
      if (r.ok || (r.status >= 400 && r.status < 500)) return r;
      if (i + 1 < n) await new Promise((done) => setTimeout(done, 800 + 400 * i));
    }
    return r;
  }

  function toast(msg, bad) {
    const el = $('#toast');
    if (!el) return;
    el.textContent = msg;
    el.classList.toggle('bad', !!bad);
    el.hidden = false;
    clearTimeout(toast._t);
    toast._t = setTimeout(() => { el.hidden = true; }, bad ? 6000 : 3000);
  }

  // Une écriture d'opérateur. Le résultat est annoncé tel qu'il est : accepté,
  // refusé avec sa raison, ou d'issue inconnue — jamais « rien ne s'est passé ».
  // Une requête porte le démarrage qu'elle vise : une commande émise avant un
  // redémarrage est refusée au lieu d'agir sur un autre état.
  // Les commandes de conduite portent la révision de contrôle affichée : le
  // nœud refuse une décision prise sur un état qui a changé entre-temps.
  // Arrêter n'en dépend jamais.
  const NEEDS_CONTROL_REVISION = ['/api/control', '/api/manual-dose', '/api/batch'];

  async function operate(path, body, label) {
    const id = rid();
    const boot = live() && live().node ? live().node.boot_id : undefined;
    const payload = Object.assign({ request_id: id, target_boot_id: boot }, body || {});
    const c = live() && live().control;
    if (NEEDS_CONTROL_REVISION.indexOf(path) >= 0 && payload.expected_control_revision === undefined &&
        c && isNum(c.control_revision)) {
      payload.expected_control_revision = c.control_revision;
    }
    state.inFlight++;
    try {
      const r = await api(path, { method: 'POST', body: payload });
      const d = r.data || {};
      if (r.ok && d.ok !== false) {
        if (label) toast(label);
        return { ok: true, data: d };
      }
      const reason = T('code', d.code || 'error') || d.message || ('HTTP ' + r.status);
      toast(reason, true);
      return { ok: false, data: d, reason };
    } catch (e) {
      toast(T('code', 'request_outcome_unknown'), true);
      return { ok: false, unknown: true, reason: T('code', 'request_outcome_unknown') };
    } finally {
      state.inFlight--;
      refreshSoon();
    }
  }

  function refreshSoon() { setTimeout(pollOnce, 150); }

  async function pollOnce() {
    const r = await api('/api/status');
    if (r.ok && r.data) onLive(r.data);
  }

  function connectWs() {
    if (state.ws) return;
    let ws;
    try {
      ws = new WebSocket((location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + '/ws');
    } catch (e) { return scheduleReconnect(); }
    state.ws = ws;
    ws.onopen = () => { state.reconnectMs = 500; stopFallback(); };
    ws.onmessage = (ev) => {
      try { onLive(JSON.parse(ev.data)); } catch (e) { /* trame illisible : ignorée */ }
    };
    ws.onclose = () => { state.ws = null; startFallback(); scheduleReconnect(); };
    ws.onerror = () => { try { ws.close(); } catch (e) { /* déjà fermé */ } };
  }

  function scheduleReconnect() {
    setTimeout(connectWs, state.reconnectMs);
    state.reconnectMs = Math.min(state.reconnectMs * 2, 15000);
  }
  function startFallback() {
    if (state.fallbackTimer) return;
    state.fallbackTimer = setInterval(pollOnce, 3000);
  }
  function stopFallback() {
    if (!state.fallbackTimer) return;
    clearInterval(state.fallbackTimer);
    state.fallbackTimer = null;
  }

  // Le battement d'une seconde : il prouve que le contrôleur parle, met à jour
  // l'âge de la trame du capteur et l'état du lien, et ne touche jamais aux
  // valeurs ni à l'historique.
  function onHeartbeat(hb) {
    const d = state.live;
    if (!d || !d.node || hb.boot_id !== d.node.boot_id) { refreshSoon(); return; }
    state.lastFrameMs = Date.now();
    state.connected = true;
    if (state.stale) { state.stale = false; renderChrome(); }
    const s = d.sensors;
    if (s) {
      // Une trame plus récente que le document affiché arrive avec le prochain
      // document poussé : pas de lecture supplémentaire au nœud. Le lien et les
      // aptitudes sont repris tout de suite. L'âge des valeurs AFFICHÉES n'est
      // repris que s'il s'agit de leur trame ; sinon il continue d'avancer ici,
      // et c'est l'âge de la trame la plus récente qui dit si le capteur est frais.
      const age = isNum(hb.sample_age_ms) ? hb.sample_age_ms : null;
      if (hb.sample_seq === s.sample_seq) noteSensorAges(age, age);
      else noteSensorAges(shownAgeMs(), age);
      s.link = hb.link;
      s.state = hb.state;
      s.gates = { ph: hb.ph_gate, ec: hb.ec_gate };
    }
    renderPhecChip();
    if (state.tab === 'dashboard') renderExtraReadings();
  }

  // =========================================================================
  //  L'âge des mesures, entre deux messages du nœud
  // =========================================================================
  // Deux âges distincts, qui avancent tous deux ici chaque seconde, même quand
  // plus rien n'arrive : celui des valeurs AFFICHÉES, et celui de la trame la
  // plus récente que le nœud a annoncée. Le second décide de la fraîcheur :
  // au-delà de la limite du nœud, les valeurs sont dites périmées et ne sont
  // plus présentées comme valides, que le capteur se soit tu ou le lien perdu.
  const CHANNELS = ['ph', 'ec_ms_cm', 'temperature_c', 'tds_ppm', 'salinity_ppm'];
  const sensorClock = { at: 0, shown: null, newest: null };
  function noteSensorAges(shownMs, newestMs) {
    sensorClock.at = Date.now();
    sensorClock.shown = isNum(shownMs) ? shownMs : null;
    sensorClock.newest = isNum(newestMs) ? newestMs : null;
  }
  function shownAgeMs() {
    return sensorClock.shown === null ? null : sensorClock.shown + (Date.now() - sensorClock.at);
  }
  function newestAgeMs() {
    return sensorClock.newest === null ? null : sensorClock.newest + (Date.now() - sensorClock.at);
  }
  function sensorsStale(s) {
    const limit = s && isNum(s.freshness_ms) ? s.freshness_ms : 3000;
    const a = newestAgeMs();
    return a !== null && a > limit;
  }
  // Un document complet remet les deux âges à celui de sa trame.
  function noteDocumentAges(d) {
    const s = d && d.sensors;
    const age = s && s.ph && isNum(s.ph.age_ms) ? s.ph.age_ms : null;
    noteSensorAges(age, age);
  }
  // Appliqué aux valeurs affichées (le document suivant les remplace).
  function ageSensors() {
    const d = live();
    const s = d && d.sensors;
    if (!s || !sensorClock.at) return;
    const shown = shownAgeMs();
    const stale = sensorsStale(s);
    for (const k of CHANNELS) {
      const c = s[k];
      if (!c) continue;
      if (shown !== null && isNum(c.age_ms)) c.age_ms = Math.round(shown);
      if (stale && c.valid) {
        c.valid = false;
        c.quality = 'stale';
      }
    }
    s.page_stale = stale;
    if (state.tab === 'dashboard') renderLiveReadings();
    else renderPhecChip();
  }

  function onLive(d) {
    if (d && d.type === 'hb') { onHeartbeat(d); return; }
    if (!d || !d.node) return;
    const prev = state.live;
    // Jamais de retour en arrière : un instantané plus ancien est rejeté.
    if (prev && prev.node && d.node.boot_id === prev.node.boot_id &&
        isNum(d.node.uptime_s) && isNum(prev.node.uptime_s) && d.node.uptime_s < prev.node.uptime_s - 1) {
      return;
    }
    // Une AUTRE machine répond à la même adresse (un remplacement, un
    // échange de câble, un nom réseau repris) : rien de ce que la page tenait
    // pour la précédente ne doit atteindre celle-ci.
    const switched = !!(prev && prev.node && prev.node.node_id && d.node.node_id && d.node.node_id !== prev.node.node_id);
    if (switched) forgetPreviousMachine(prev.node, d.node);
    const rebooted = !switched && prev && prev.node && d.node.boot_id !== prev.node.boot_id;
    state.live = d;
    noteDocumentAges(d);
    state.lastFrameMs = Date.now();
    state.connected = true;
    state.stale = false;
    if (state.session) {
      state.session.ingest(d);
      const ec = d.control && d.control.loops ? d.control.loops.ec : null;
      const ph = d.control && d.control.recipe_phase ? d.control.recipe_phase : null;
      if (ec && ec.enabled && isNum(ec.target)) {
        state.session.noteTarget(ec.target, ph ? ph.index : 0, state.session.nowS());
      }
    }
    if (rebooted) {
      loadConfig();
      toast(T('code', 'node_restarted'));
    }
    if (switched) loadConfig();
    // Une configuration changée ailleurs (autre navigateur, console, nœud) est
    // relue tant qu'aucune fenêtre n'est ouverte : la prochaine fenêtre part de
    // l'état réel. Un brouillon ouvert n'est jamais réécrit ; son
    // enregistrement signalera le conflit.
    const cr = d.control && isNum(d.control.config_revision) ? d.control.config_revision : null;
    if (!switched && !rebooted && cr !== null && state.config && isNum(state.config.config_revision) &&
        cr !== state.config.config_revision && !panelState && !$('#dlg-overlay').open && !state.cfgReloading) {
      state.cfgReloading = true;
      loadConfig().finally(() => { state.cfgReloading = false; });
    }
    renderAll();
  }

  function watchdogTick() {
    const d = live();
    const period = d && d.live && isNum(d.live.period_ms) ? d.live.period_ms : 2000;
    const limit = Math.max(6000, period * 3);
    const stale = state.lastFrameMs !== 0 && Date.now() - state.lastFrameMs > limit;
    if (stale !== state.stale) {
      state.stale = stale;
      if (stale && state.session) state.session.markGap('lien perdu');
      renderChrome();
      renderCurrentTab();
    }
    if (stale) startFallback();
    ageSensors();
    if (state.session) state.session.prune();
    if (state.tab === 'dashboard' && state.chart) state.chart.update();
    sensorTick();
  }

  // =========================================================================
  //  Rendu : bandeau et alertes
  // =========================================================================
  function renderChrome() {
    const d = live();
    const m = machine();
    $('#node-name').textContent = m.name;
    $('#node-name').title = m.location ? m.name + ' — ' + m.location : m.name;
    const badge = $('#node-id-badge');
    badge.hidden = !m.short;
    badge.textContent = m.short;
    badge.title = 'Identifiant matériel ' + m.id + ' (cliquer pour les détails)';
    badge.setAttribute('aria-label', 'Identifiant ' + m.short + ', détails de l’identité');
    for (const id of ['#panel-machine', '#overlay-machine']) {
      const el = $(id);
      if (el) { el.textContent = d ? machineLabel() : ''; el.title = m.id; }
    }
    updateTitle();
    $('#sim-badge').hidden = !(d && d.node && d.node.simulated);

    const dot = $('#link-dot');
    const text = $('#link-text');
    if (!d) {
      dot.className = 'dot';
      text.textContent = 'Connexion…';
    } else if (state.stale) {
      dot.className = 'dot bad';
      text.textContent = 'Lien perdu';
    } else if (!state.ws) {
      dot.className = 'dot warn';
      text.textContent = 'Interrogation';
    } else {
      dot.className = 'dot ok';
      text.textContent = 'En direct';
    }
    renderHeaderSession();
    renderAlert();
  }

  // Le bandeau porte la session : son état, la recette et la phase réellement
  // suivies, le ratio EFFECTIF de cette phase, le temps écoulé, les deux
  // mesures, et les deux seules actions. Il n’existe qu’ici.
  function renderHeaderSession() {
    const d = live();
    const c = (d && d.control) || {};
    const session = (d && d.batch) || {};
    const phase = c.recipe_phase || {};
    const ph = loopOf('ph') || {};
    const ec = loopOf('ec') || {};
    const running = !!c.dosing_running;

    const st = $('#hdr-state');
    st.textContent = running ? 'En marche' : 'Arrêt';
    st.className = 'pill ' + (running ? 'ok' : '');

    // Recette et phase. Sans session en cours, c'est la phase 1 PRÉPARÉE de
    // la recette sélectionnée : le prochain Départ partira de là.
    let recipe = '';
    if (session.active && ec.enabled) {
      recipe = (phase.name || 'Recette');
    } else if (session.active) {
      recipe = 'pH seul';
    } else {
      recipe = (phase.name || 'Recette') + ' · prête';
    }
    $('#hdr-recipe').textContent = recipe;

    // « Phase 1 », sans le total : combien la recette en compte se lit dans
    // son éditeur, pas ici.
    let phaseText = '';
    if (ec.enabled) {
      if (session.active && phase.unknown) phaseText = 'Phase à confirmer';
      else phaseText = 'Phase ' + ((phase.index | 0) + 1) + (session.active && phase.final_hold ? ' · Maintien final' : '');
    }
    $('#hdr-phase').textContent = phaseText;

    // Le ratio EFFECTIF de la phase en cours ou préparée, sans préfixe.
    const ra = phase.ratio_a | 0, rb = phase.ratio_b | 0;
    $('#hdr-ratio').textContent = ec.enabled && (ra || rb) ? ra + ':' + rb : '';

    // Après Arrêter il n'y a plus de session : son âge disparaît au lieu de
    // rester affiché comme s'il continuait.
    $('#hdr-elapsed').textContent = session.active ? elapsedText(session.elapsed_s) : '—';

    // Deux témoins de SÉLECTION. Ils ne portent aucune mesure et ne se
    // cliquent pas : les valeurs sont sur les cartes du Tableau de bord, et
    // le choix se fait sur ces mêmes cartes.
    const indicator = (el, loop, name) => {
      el.className = 'hdr-loop ' + (loop.enabled ? name : 'off');
      el.title = loop.enabled ? 'Boucle ' + name.toUpperCase() + ' sélectionnée' : 'Boucle ' + name.toUpperCase() + ' non sélectionnée';
    };
    indicator($('#hdr-ph'), ph, 'ph');
    indicator($('#hdr-ec'), ec, 'ec');

    // Départ démarre une nouvelle session ; Arrêter termine celle en cours.
    // Il n'y a pas de troisième état.
    $('#btn-start').disabled = running;
    $('#btn-stop').disabled = !session.active && !(d && d.manual_dose);

    // Une boucle sélectionnée peut être empêchée par le capteur : la raison
    // est dite à part, sans confondre « sélectionnée » et « en train de doser ».
    const reason = (l) => (l.blocked === 'measurement_unavailable' && l.sensor_gate && l.sensor_gate !== 'ready'
      ? 'capteur : ' + T('sgate', l.sensor_gate) : T('loop', l.blocked));
    let why = '';
    if (c.sensor_fault_latched) {
      why = 'Défaut capteur : le dosage a été arrêté. Acquittez-le une fois le capteur rétabli, puis Départ.';
    } else if (c.sensor_maintenance && c.sensor_maintenance !== 'none') {
      why = 'Capteur PHEC : ' + T('maint', c.sensor_maintenance) + ' — le dosage est bloqué.';
    } else if (session.active && c.phase === 'recovery_hold') {
      why = 'La machine a redémarré pendant la session : choisissez de la continuer ou de la terminer.';
    } else if (session.active && c.phase === 'paused') {
      why = 'Session conservée, dosage à l’arrêt : Départ la reprend à la même phase.';
    } else if (!session.active && !ph.enabled && !ec.enabled) {
      why = 'Aucune boucle choisie : touchez la carte pH ou EC du tableau de bord.';
    } else if (session.active && running) {
      const blocked = [ph, ec].filter((l) => l.enabled && l.blocked && l.blocked !== 'dosing_stopped' &&
                                             l.blocked !== 'ok' && l.blocked !== 'in_band');
      if (blocked.length) why = reason(blocked[0]);
    } else if (session.active && !running) {
      why = T('loop', (ph.enabled ? ph.blocked : ec.blocked) || 'dosing_stopped');
    }
    const bar = $('#hdr-why');
    bar.hidden = !why;
    bar.textContent = why;
  }

  // Une seule ligne, et seulement lorsqu'une condition empêche réellement
  // quelque chose. Les bouteilles basses restent sur leur propre carte.
  function renderAlert() {
    const bar = $('#alert-bar');
    const d = live();
    if (!d) { bar.hidden = true; return; }
    const alarms = (d.control && d.control.alarms) || [];
    // Les doses à vérifier ont leur propre message, avec leur action.
    const blocking = alarms.filter((a) => !/bottle_low|inventory_uncertain|uncertain_action/.test(a));
    const toReview = uncertainDoses().length;
    const outputs = d.outputs || {};
    const fault = (d.sensors && d.sensors.fault) || {};
    let msg = null, kind = 'warn', action = null;
    const contract = d.node && d.node.ui_contract;
    if (isNum(contract) && contract !== UI_CONTRACT) {
      msg = 'Cette page ne correspond pas au micrologiciel du nœud (page ' + UI_CONTRACT + ', nœud ' + contract + ') : rechargez-la avant de modifier quoi que ce soit.';
      kind = 'bad';
      action = 'reload';
    } else if (state.switchedFrom) {
      const f = state.switchedFrom;
      msg = 'Une autre machine répond à cette adresse : ' + machine().name + ' (' + machine().short + '), et non plus ' +
        f.name + ' (' + f.short + '). Fenêtres fermées, saisies abandonnées, graphique remis à zéro : rien n’a été renvoyé.';
      kind = 'bad';
      action = 'ack-id';
    } else if (fault.latched) {
      msg = 'Défaut capteur PHEC (' + T('sgate', fault.code) + ') : le dosage a été arrêté et la session terminée.';
      kind = 'bad';
      action = 'ack';
    } else if (d.sensors && d.sensors.outcome_unknown) {
      msg = 'Capteur PHEC : une écriture d’issue inconnue attend une décision (Capteur PHEC › Communication).';
      kind = 'bad';
    } else if (recoveryPending()) {
      msg = 'La machine a redémarré pendant une session. Aucune dose n’a été refaite ; le dosage automatique attend votre décision.';
      action = 'recovery';
    } else if (toReview >= DOSE_REGISTER_SIZE) {
      msg = 'Registre de doses plein : ' + toReview + ' doses à vérifier. Toute nouvelle dose est refusée d’ici là.';
      kind = 'bad';
      action = 'doses';
    } else if (d.network && d.network.phase === 'unconfigured_ap' && !d.network.saved_network) {
      // Un nœud qui n'a encore aucun réseau : la première chose à faire, et
      // le plus souvent depuis un téléphone sur son point d'accès.
      msg = 'Ce nœud n’est relié à aucun réseau Wi-Fi : il ne sert que son point d’accès.';
      action = 'net';
    } else if (d.sensors && d.sensors.electrode_profile === 'unconfirmed' && d.sensors.link === 'online') {
      // Le capteur répond, mais l'EC attend la constante de l'électrode, lue
      // sur son étiquette : l'accès au réglage est ici, en un geste.
      msg = 'Électrode EC : constante K non confirmée, donc EC, TDS et salinité ne sont pas affichés.';
      action = 'k';
    } else if (outputs.maintenance) {
      msg = 'Maintenance du micrologiciel : toutes les sorties sont à l’arrêt.';
    } else if (outputs.schedules_suspended) {
      msg = 'Arrêt général : éclairage et circulation restent à l’arrêt jusqu’à une nouvelle commande.';
    } else if (blocking.length) {
      msg = blocking.map((a) => T('alarm', a)).join(' · ');
      kind = blocking.some((a) => /hard|sensor|ledger/.test(a)) ? 'bad' : 'warn';
    } else if (toReview) {
      msg = toReview === 1 ? 'Une dose est à vérifier.' : toReview + ' doses sont à vérifier.';
      action = 'doses';
    }
    bar.hidden = !msg;
    if (msg) {
      bar.className = 'alert-bar ' + kind;
      $('#alert-dot').className = 'dot ' + kind;
      $('#alert-text').textContent = msg;
    }
    const btn = $('#alert-action');
    if (btn) {
      btn.hidden = !action;
      btn.dataset.action = action || '';
      btn.textContent = action === 'net' ? 'Choisir un réseau…' : (action === 'k' ? 'Choisir K…' : action === 'reload' ? 'Recharger'
        : action === 'recovery' ? 'Décider…' : action === 'doses' ? 'Vérifier…'
        : action === 'ack-id' ? 'Compris' : 'Acquitter');
    }
  }

  function onAlertAction() {
    const a = $('#alert-action').dataset.action;
    if (a === 'reload') location.reload();
    else if (a === 'net') openNetworkChooser();
    else if (a === 'k') openProfileEditor();
    else if (a === 'ack') ackSensorFault();
    else if (a === 'recovery') openRecovery();
    else if (a === 'doses') openDoseReview();
    else if (a === 'ack-id') { state.switchedFrom = null; renderAlert(); }
  }

  // =========================================================================
  //  1. Tableau de bord
  // =========================================================================
  function loopOf(key) {
    const d = live();
    return d && d.control && d.control.loops ? d.control.loops[key] : null;
  }

  // Un message court, posé près de l'action tentée et effacé dès qu'on passe
  // à autre chose. Pas de bandeau permanent, pas de fenêtre modale.
  const cardMsgTimers = {};
  function cardMessage(id, text) {
    const el = $('#msg-' + id);
    if (!el) return;
    el.textContent = text;
    el.hidden = !text;
    if (cardMsgTimers[id]) clearTimeout(cardMsgTimers[id]);
    if (text) cardMsgTimers[id] = setTimeout(() => { el.hidden = true; el.textContent = ''; }, 4000);
  }

  function clearCardMessages() {
    for (const id of Object.keys(cardMsgTimers)) cardMessage(id, '');
  }

  // Le corps de la carte est le SEUL endroit où une boucle se choisit, et il
  // n'agit que session arrêtée. La valeur désirée est envoyée explicitement :
  // deux navigateurs qui appuient sur la même carte convergent au lieu de se
  // renvoyer la boucle l'un à l'autre.
  async function toggleLoop(kind) {
    const d = live();
    const session = (d && d.batch) || {};
    if (session.active) {
      cardMessage(kind, 'Arrêter la session pour changer les boucles');
      return;
    }
    const ph = loopOf('ph') || {};
    const ec = loopOf('ec') || {};
    const want = {
      ph: kind === 'ph' ? !ph.enabled : !!ph.enabled,
      ec: kind === 'ec' ? !ec.enabled : !!ec.enabled,
    };
    const r = await operate('/api/control', { action: 'set_loops', ec: want.ec, ph: want.ph },
                            want[kind] ? 'Boucle ' + kind.toUpperCase() + ' sélectionnée'
                                       : 'Boucle ' + kind.toUpperCase() + ' retirée');
    if (!r.ok) cardMessage(kind, r.reason || 'Changement refusé');
  }

  function renderReading(el, opts) {
    const value = el.querySelector('.value');
    const target = el.querySelector('.target');
    el.classList.toggle('unavailable', !isNum(opts.value));
    fill(value, isNum(opts.value) ? fmt(opts.value, opts.decimals) : '—',
         opts.unit ? h('span', { class: 'unit', text: opts.unit }) : null);
    fill(target, opts.target);
  }

  // Lissage d'AFFICHAGE seulement, à constante de temps (réglage du nœud) :
  // la régulation utilise la médiane du nœud, et le graphique les valeurs
  // mesurées. Remis à zéro sur toute absence ou frontière de segment.
  const smoothing = {};
  function displayed(key, c, tauMs, seq, boundary) {
    if (!c || !isNum(c.value) || c.valid !== true) { delete smoothing[key]; return null; }
    const now = Date.now();
    const prev = smoothing[key];
    if (!tauMs || !prev || prev.boundary !== boundary || now - prev.at > 10000) {
      smoothing[key] = { v: c.value, at: now, seq, boundary };
      return c.value;
    }
    if (prev.seq === seq) return prev.v;
    const a = 1 - Math.exp(-(now - prev.at) / tauMs);
    const v = prev.v + a * (c.value - prev.v);
    smoothing[key] = { v, at: now, seq, boundary };
    return v;
  }

  // Les mesures seules, sans le graphique ni les bouteilles : redessinées à
  // chaque seconde pendant que leur âge avance.
  function renderLiveReadings() {
    const d = live();
    if (!d) return;
    const ph = loopOf('ph') || {};
    const ec = loopOf('ec') || {};
    const s = d.sensors || {};
    const tau = isNum(s.ui_smoothing_ms) ? s.ui_smoothing_ms : 0;
    const ecDec = s.ec_ms_cm && isNum(s.ec_ms_cm.decimals) ? s.ec_ms_cm.decimals : 3;

    // pH : la plage active, ou « Désactivé » — jamais une cible présentée
    // comme active alors que la boucle est arrêtée. La valeur est celle du
    // capteur : « — » quand elle manque ou a vieilli, jamais zéro.
    renderReading($('#reading-ph'), {
      value: displayed('ph', s.ph, tau, s.sample_seq, s.boundaries),
      decimals: 2,
      target: !ph.enabled ? 'Désactivé'
        : (isNum(ph.band_low) && isNum(ph.band_high) ? 'Plage ' + fmt(ph.band_low, 2) + '–' + fmt(ph.band_high, 2) : '—'),
    });
    // Sans constante K confirmée, l'EC n'est pas interprétée : la carte dit
    // pourquoi elle est vide au lieu de montrer « — » sans explication.
    const ecNoProfile = !!(s.ec_ms_cm && s.ec_ms_cm.quality === 'electrode_profile_unconfirmed');
    renderReading($('#reading-ec'), {
      value: displayed('ec', s.ec_ms_cm, tau, s.sample_seq, s.boundaries),
      decimals: ecDec,
      unit: 'mS/cm',
      target: (ecNoProfile ? 'Électrode K à confirmer · ' : '')
        + (!ec.enabled ? 'Désactivé' : (isNum(ec.target) ? 'Cible ' + fmt(ec.target, 3) : 'Cible —')),
    });
    renderExtraReadings();
    renderPhecChip();
  }

  function renderDashboard() {
    const d = live();
    if (!d) return;
    const ph = loopOf('ph') || {};
    const ec = loopOf('ec') || {};
    renderLiveReadings();

    // Session arrêtée, les cartes se choisissent : le contour le dit. En
    // marche, elles restent lisibles mais ne se sélectionnent plus.
    const stopped = !((d.batch || {}).active);
    for (const [kind, loop] of [['ph', ph], ['ec', ec]]) {
      const card = $('#reading-' + kind);
      const body = $('#toggle-' + kind);
      card.classList.toggle('selectable', stopped);
      card.classList.toggle('chosen', !!loop.enabled);
      card.classList.toggle('off', !loop.enabled);
      body.setAttribute('aria-pressed', String(!!loop.enabled));
      body.title = stopped
        ? (loop.enabled ? 'Retirer cette boucle de la prochaine session' : 'Ajouter cette boucle à la prochaine session')
        : 'Arrêter la session pour changer les boucles';
    }

    // L’état de la session, ses deux boutons et le temps écoulé sont dans le
    // bandeau : ils ne sont pas répétés ici.
    renderDashBottles();
    if (state.chart) state.chart.update();
  }

  // Température, TDS et salinité : surveillées, jamais des boucles de dosage.
  function renderExtraReadings() {
    const d = live();
    if (!d) return;
    const s = d.sensors || {};
    const one = (id, c, dec, unit) => {
      const el = $('#' + id);
      if (!el) return;
      const ok = c && isNum(c.value) && c.valid === true;
      el.classList.toggle('unavailable', !ok);
      fill(el.querySelector('.value'), ok ? fmt(c.value, dec) : '—', h('span', { class: 'unit', text: unit }));
      fill(el.querySelector('.meta'), !c ? '—' : (ok ? 'il y a ' + (isNum(c.age_ms) ? fmt(c.age_ms / 1000, 1) + ' s' : '—')
        : T('quality', c.quality || 'not_acquired')));
    };
    const ppmDec = s.electrode_profile === 'k0_1' ? 2 : 0;
    one('mini-temp', s.temperature_c, 1, '°C');
    one('mini-tds', s.tds_ppm, ppmDec, 'ppm');
    one('mini-sal', s.salinity_ppm, ppmDec, 'ppm');
  }

  // L'état du capteur, indépendant de la sélection des boucles et du Wi-Fi.
  function renderPhecChip() {
    const chip = $('#phec-chip');
    const d = live();
    if (!chip || !d) return;
    const s = d.sensors || {};
    const fault = (s.fault || {}).latched;
    let kind = fault ? 'bad' : linkKind(s);
    let text = T('link', s.link);
    if (s.link === 'online' && s.state && s.state !== 'valid') text = T('mstate', s.state);
    // Ce que la page ne sait plus : plus de nouvelles du nœud, ou une trame
    // plus vieille que la limite de fraîcheur. Jamais « En ligne » dans ce cas.
    if (state.stale) { kind = 'bad'; text = 'Nœud injoignable'; }
    else if (s.page_stale) { kind = 'warn'; text = 'Mesure périmée'; }
    if (fault) text = 'Défaut à acquitter';
    chip.querySelector('.dot').className = 'dot ' + kind;
    chip.querySelector('.state').textContent = text;
    const age = s.ph && isNum(s.ph.age_ms) ? s.ph.age_ms : null;
    chip.querySelector('.age').textContent = age === null ? '' : fmt(age / 1000, 1) + ' s';
    chip.title = 'Capteur PHEC — pH : ' + T('sgate', (s.gates || {}).ph) + ' · EC : ' + T('sgate', (s.gates || {}).ec);
  }

  function bottleFigures(b) {
    const remaining = isNum(b.remaining_ml) ? b.remaining_ml : null;
    const capacity = isNum(b.capacity_ml) && b.capacity_ml > 0 ? b.capacity_ml : null;
    const pct = remaining !== null && capacity !== null
      ? Math.max(0, Math.min(100, (remaining / capacity) * 100)) : null;
    return { remaining, capacity, pct };
  }

  // La couleur identifie le RÔLE de la bouteille, pas son nom : renommer
  // « Nutriment A » en « FloraGro » ne change pas sa couleur, sur aucune page
  // ni sur le graphique. L'état bas ou vide reste écrit en toutes lettres :
  // rien ne dépend de la seule couleur.
  const BOTTLE_ROLES = ['nutrient_a', 'nutrient_b', 'ph_up', 'ph_down'];
  function roleOf(b) {
    const r = b && b.role;
    return BOTTLE_ROLES.indexOf(r) >= 0 ? r : null;
  }

  function bottleBar(pct, b) {
    const role = roleOf(b);
    const bar = h('div', { class: 'bar' + (pct === null ? ' unknown' : '') + (role ? ' role-' + role : '') });
    add(bar, h('span', { style: 'width:' + (pct === null ? 100 : pct) + '%' }));
    return bar;
  }

  function bottleStatus(b) {
    const f = bottleFigures(b);
    if (f.remaining === null) return null;
    if (f.remaining <= 0) return h('span', { class: 'pill bad', text: 'Vide' });
    if (isNum(b.low_ml) && f.remaining <= b.low_ml) return h('span', { class: 'pill warn', text: 'Basse' });
    return null;
  }

  function renderDashBottles() {
    const d = live();
    const bottles = (d.inventory && d.inventory.bottles) || [];
    const host = $('#dash-bottles');
    fill(host, bottles.map((b) => {
      const f = bottleFigures(b);
      const amount = f.remaining === null ? 'Inconnu'
        : (f.pct === null ? Math.round(f.remaining) + ' mL' : Math.round(f.pct) + ' % · ' + Math.round(f.remaining) + ' mL');
      const role = roleOf(b);
      return h('article', {
        class: 'card bottle-mini' + (role ? ' role-' + role : ''),
        dataset: { bottle: b.id },
      },
        h('div', { class: 'head' },
          h('span', { class: 'label', text: b.label || b.id }),
          bottleStatus(b),
          // Le MÊME engrenage et la MÊME superposition que dans Nutriments.
          h('button', {
            class: 'gear', type: 'button', title: 'Réglages', 'aria-label': 'Réglages de ' + (b.label || b.id),
            onclick: () => openBottleSettings(b.id),
          }, '⚙')),
        bottleBar(f.pct, b),
        h('span', { class: 'amount', text: amount }));
    }));
  }

  // =========================================================================
  //  2. Nutriments
  // =========================================================================
  // Trois étages, du plus fréquent au plus rare : ce qui manque encore au
  // dosage automatique (une courte liste qui mène au bon champ), les quatre
  // bouteilles (quantité, état, débit, dose manuelle, Remplir, Réglages), puis
  // les réglages PARTAGÉS d'une boucle, qui n'appartiennent à aucune bouteille.
  const ROLE_NAMES = { nutrient_a: 'Nutriment A', nutrient_b: 'Nutriment B', ph_up: 'pH +', ph_down: 'pH −' };
  const ROLE_ORDER = ['nutrient_a', 'nutrient_b', 'ph_up', 'ph_down', 'unassigned'];
  const pumpNo = (instance) => (instance ? String(instance).replace('pump-', 'P') : '—');

  function pumpConfigFor(instance) {
    const inst = cfgObj('installation');
    if (!inst || !Array.isArray(inst.pumps)) return null;
    return inst.pumps.find((p) => p.instance === instance) || null;
  }

  function channelFor(instance) {
    const d = live();
    const chans = d && d.outputs ? d.outputs.channels || [] : [];
    return chans.find((c) => c.instance === instance) || null;
  }

  // Le nom affiché : celui de l'opérateur, sinon le rôle confirmé, sinon
  // « Pompe N ». Un nom vide n'est jamais montré comme un identifiant interne.
  function bottleName(b) {
    if (b && b.label) return b.label;
    const p = b && b.pump ? pumpConfigFor(b.pump) : null;
    if (p && ROLE_NAMES[p.role]) return ROLE_NAMES[p.role];
    if (b && b.pump) return 'Pompe ' + String(b.pump).replace('pump-', '');
    return 'Flacon ' + String((b && b.id) || '').replace('bottle-', '');
  }
  // The pump a bottle would naturally use: the one with its number. Only a
  // SUGGESTION in the selector; nothing is linked until it is saved.
  const suggestedPump = (b) => 'pump-' + String((b && b.id) || 'bottle-1').replace('bottle-', '');

  function bottleOf(id) {
    const d = live();
    return ((d && d.inventory && d.inventory.bottles) || []).find((x) => x.id === id) || null;
  }

  // Pourquoi une pompe ne peut pas tourner MAINTENANT, en une phrase, ou null.
  // La même règle que le contrôleur, qui refuse de toute façon.
  function pumpBlockReason(pumpInstance) {
    const d = live() || {};
    const c = d.control || {};
    if (c.dosing_running) return 'Dosage automatique en marche : Arrêter dans le bandeau pour utiliser une pompe à la main.';
    if (c.sensor_maintenance && c.sensor_maintenance !== 'none') return 'Le capteur PHEC est en étalonnage : terminez-le d’abord.';
    if (d.manual_dose && d.manual_dose.actuator_instance !== pumpInstance) {
      return 'Une autre pompe tourne (' + pumpNo(d.manual_dose.actuator_instance) + ') : une seule à la fois.';
    }
    if (d.storage && d.storage.control_storage && !/^(ok|fresh)$/.test(d.storage.control_storage)) {
      return 'Registre de doses indisponible : aucune pompe ne peut être commandée.';
    }
    return null;
  }

  // L'état d'une bouteille, en un mot et une raison. « Prête » ne se dit que
  // si une dose manuelle est vraiment possible.
  function bottleState(b) {
    const p = b.pump ? pumpConfigFor(b.pump) : null;
    const f = bottleFigures(b);
    if (!b.pump) {
      return { kind: 'warn', text: 'Pompe à relier', why: 'Ce flacon n’est relié à aucune pompe : Réglages › Flacon pour choisir P1 à P4.' };
    }
    if (!p || p.role === 'unassigned') {
      return { kind: '', text: 'Désactivée', why: 'Aucun rôle : cette pompe ne dose rien. Réglages › Flacon pour lui en donner un.' };
    }
    if (!isNum(p.rate_ml_per_s) || p.rate_ml_per_s <= 0) {
      return { kind: 'warn', text: 'À étalonner', why: 'Débit inconnu : une mesure de 10 s suffit (Étalonner).' };
    }
    if (f.remaining === null) {
      return { kind: 'warn', text: 'Quantité inconnue', why: 'Remplir pour indiquer ce que contient la bouteille.' };
    }
    if (f.remaining <= 0) return { kind: 'bad', text: 'Vide', why: 'Remplir après avoir rechargé la bouteille.' };
    if (isNum(b.low_ml) && f.remaining <= b.low_ml) return { kind: 'warn', text: 'Basse', why: 'Sous le seuil bas de ' + Math.round(b.low_ml) + ' mL.' };
    if (b.uncertain) return { kind: 'warn', text: 'Estimation incertaine', why: 'Une coupure ou un débit inconnu a rendu l’estimation incertaine : corrigez la quantité dans Réglages › Flacon.' };
    return { kind: 'ok', text: 'Prête', why: '' };
  }

  function renderNutrients() {
    const d = live();
    if (!d) return;
    const bottles = (d.inventory && d.inventory.bottles) || [];
    const host = $('#pump-cards');
    // Les cartes sont construites une fois par liste de bouteilles : une
    // saisie en cours n'est jamais effacée par un instantané.
    const key = bottles.map((b) => b.id + ':' + (b.pump || '')).join('|');
    if (host.dataset.key !== key) {
      host.dataset.key = key;
      fill(host, bottles.map((b) => buildPumpCard(b)));
    }
    for (const b of bottles) updatePumpCard(b);
    renderReadiness();
    renderLoopEntry();
    renderDoseReviewLine();
  }

  function buildPumpCard(b) {
    const card = h('article', { class: 'card pump-card', dataset: { bottle: b.id } });
    const doseInput = h('input', { id: 'dose-' + b.id, type: 'text', inputmode: 'decimal', autocomplete: 'off',
                                   placeholder: '0,0', 'aria-describedby': 'dose-hint-' + b.id });
    doseInput.addEventListener('input', () => updatePumpCard(bottleOf(b.id) || b));
    doseInput.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') { ev.preventDefault(); doseOrStop(b.id); } });
    add(card,
      h('div', { class: 'head' },
        h('span', { class: 'role-chip' }),
        h('span', { class: 'label' }),
        h('button', {
          class: 'small settings', type: 'button', onclick: () => openBottleSettings(b.id),
        }, 'Réglages')),
      h('div', { class: 'sub small faint' }),
      h('div', { class: 'level-line' },
        h('span', { class: 'level' }),
        h('span', { class: 'est small faint', text: 'estimation' })),
      h('div', { class: 'bar-host' }),
      h('div', { class: 'state-line' }, h('span', { class: 'status' }), h('span', { class: 'why small faint' })),
      h('div', { class: 'flow-line' },
        h('span', { class: 'flow small' }),
        h('button', { class: 'small calibrate', type: 'button', onclick: () => openBottleSettings(b.id, 'cal') }, 'Étalonner')),
      h('div', { class: 'dose-row' },
        h('div', { class: 'field' },
          h('label', { for: 'dose-' + b.id, text: 'Dose manuelle (mL)' }),
          doseInput),
        h('button', { class: 'primary doser', type: 'button', onclick: () => doseOrStop(b.id) }, 'Injecter')),
      h('div', { class: 'small faint hint', id: 'dose-hint-' + b.id }),
      h('div', { class: 'err small dose-err', role: 'alert' }),
      h('div', { class: 'row foot' },
        h('button', { class: 'small refill', type: 'button', onclick: () => openRefill(b.id) }, 'Remplir…')),
    );
    return card;
  }

  function updatePumpCard(b) {
    if (!b) return;
    const card = $('.pump-card[data-bottle="' + b.id + '"]');
    if (!card) return;
    const d = live() || {};
    const f = bottleFigures(b);
    const pump = b.pump ? pumpConfigFor(b.pump) : null;
    const role = pump ? pump.role : null;
    const rate = pump && isNum(pump.rate_ml_per_s) && pump.rate_ml_per_s > 0 ? pump.rate_ml_per_s : null;
    const dose = d.manual_dose || null;
    const busy = !!(dose && dose.actuator_instance === b.pump);
    const block = pumpBlockReason(b.pump);

    for (const r of BOTTLE_ROLES) card.classList.toggle('role-' + r, r === role);
    card.querySelector('.label').textContent = bottleName(b);
    const chip = card.querySelector('.role-chip');
    chip.textContent = ROLE_NAMES[role] || 'Sans rôle';
    chip.className = 'role-chip' + (ROLE_NAMES[role] ? ' role-' + role : ' none');
    card.querySelector('.sub').textContent = b.pump ? pumpNo(b.pump) : 'aucune pompe reliée';
    fill(card.querySelector('.level'),
      f.remaining === null ? 'Quantité inconnue' : Math.round(f.remaining) + ' mL',
      f.capacity !== null ? h('span', { class: 'cap', text: ' / ' + Math.round(f.capacity) + ' mL' }) : null,
      f.pct !== null ? h('span', { class: 'pct', text: Math.round(f.pct) + ' %' }) : null);
    card.querySelector('.est').hidden = f.remaining === null;
    fill(card.querySelector('.bar-host'), bottleBar(f.pct, b));

    const st = busy ? { kind: 'blue', text: dose.kind === 'flow_calibration' ? 'Mesure du débit…' : dose.kind === 'test_pulse' ? 'Amorçage…' : 'Injection…',
                        why: isNum(dose.remaining_s) ? 'reste ' + Math.ceil(dose.remaining_s) + ' s' : '' }
                    : bottleState(b);
    fill(card.querySelector('.status'), h('span', { class: 'pill ' + st.kind, text: st.text }));
    card.querySelector('.why').textContent = st.why || '';

    card.querySelector('.flow').textContent = rate !== null
      ? 'Débit ' + fmt(rate, 2) + ' mL/s' + (pump.cal_method === 'operator_entered' ? ' · saisi' : pump.cal_from_legacy_rate ? ' · repris' : '')
      : 'Débit inconnu';
    card.querySelector('.calibrate').classList.toggle('primary', rate === null && !!role && role !== 'unassigned');
    card.querySelector('.calibrate').disabled = !b.pump;

    const input = card.querySelector('input');
    const doser = card.querySelector('.doser');
    const hint = card.querySelector('.hint');
    const ml = numOf(input);
    doser.textContent = busy ? 'Arrêter' : 'Injecter';
    doser.classList.toggle('primary', !busy);
    doser.classList.toggle('danger', busy);
    input.disabled = busy;
    let why = '';
    if (!busy) {
      if (!b.pump) why = 'Reliez d’abord ce flacon à sa pompe (Réglages › Flacon).';
      else if (block) why = block;
      else if (!role || role === 'unassigned') why = 'Donnez un rôle à cette pompe pour pouvoir doser.';
      else if (rate === null) why = 'Étalonnez d’abord le débit : la durée en dépend.';
    }
    doser.disabled = busy ? false : !!why;
    if (busy) {
      hint.textContent = isNum(dose.requested_ml) ? fmt(dose.requested_ml, 1) + ' mL demandés' : '';
    } else if (why) {
      hint.textContent = why;
    } else if (isFinite(ml) && ml > 0) {
      const s = ml / rate;
      hint.textContent = '≈ ' + fmt(s, s < 10 ? 1 : 0) + ' s à ' + fmt(rate, 2) + ' mL/s'
        + (s > 300 ? ' — au-delà de 300 s, refusé' : '');
    } else {
      hint.textContent = 'Le contrôleur calcule la durée et coupe la pompe lui-même.';
    }
    if (busy) card.querySelector('.dose-err').textContent = '';
    card.querySelector('.refill').disabled = busy;
  }

  // « Remplir » : ajouter ce qui a été versé, ou déclarer la bouteille pleine.
  // C'est l'inventaire, jamais une commande de pompe.
  function openRefill(id) {
    const b = bottleOf(id);
    if (!b) return;
    const f = bottleFigures(b);
    openOverlay('Remplir — ' + bottleName(b), (body) => {
      const added = h('input', { type: 'text', inputmode: 'decimal', autocomplete: 'off', placeholder: 'mL versés' });
      const full = h('input', { type: 'radio', name: 'refill-mode', value: 'full', checked: f.capacity !== null });
      const plus = h('input', { type: 'radio', name: 'refill-mode', value: 'add', checked: f.capacity === null });
      full.disabled = f.capacity === null;
      plus.disabled = f.remaining === null;
      const exact = h('input', { type: 'radio', name: 'refill-mode', value: 'exact' });
      const exactVal = h('input', { type: 'text', inputmode: 'decimal', autocomplete: 'off', placeholder: 'mL dans la bouteille' });
      if (f.remaining === null && f.capacity === null) exact.checked = true;
      add(body,
        h('div', { class: 'readonly-line', text: 'Actuellement : ' + (f.remaining === null ? 'quantité inconnue' : Math.round(f.remaining) + ' mL')
          + (f.capacity !== null ? ' sur ' + Math.round(f.capacity) + ' mL' : ' · capacité non renseignée') + '.' }),
        h('label', { class: 'radio-line' }, full, h('span', {},
          'Bouteille pleine', f.capacity !== null ? ' (' + Math.round(f.capacity) + ' mL)' : h('span', { class: 'faint', text: ' — renseignez la capacité dans Réglages › Flacon' }))),
        h('label', { class: 'radio-line' }, plus, h('span', {}, 'J’ai ajouté', f.remaining === null ? h('span', { class: 'faint', text: ' — impossible tant que la quantité est inconnue' }) : null)),
        h('div', { class: 'indent' }, added),
        h('label', { class: 'radio-line' }, exact, h('span', { text: 'Elle contient maintenant' })),
        h('div', { class: 'indent' }, exactVal),
        h('div', { class: 'small faint', text: 'Ce n’est pas une commande de pompe. Les limites de dose et l’étalonnage ne changent pas.' }));
      added.addEventListener('focus', () => { if (!plus.disabled) plus.checked = true; });
      exactVal.addEventListener('focus', () => { exact.checked = true; });
      body._fields = { full, plus, exact, added, exactVal };
    }, async () => {
      const fl = $('#overlay-body')._fields;
      const cur = bottleOf(id) || b;
      let payload;
      if (fl.full.checked) {
        payload = { bottle: id, action: 'refill_full', expected_revision: cur.revision };
      } else if (fl.plus.checked) {
        const v = numOf(fl.added);
        if (!isFinite(v) || v <= 0) { overlayError('Indiquez la quantité ajoutée, en mL.'); return false; }
        if (isNum(cur.capacity_ml) && isNum(cur.remaining_ml) && cur.remaining_ml + v > cur.capacity_ml) {
          overlayError('Cela dépasserait la capacité (' + Math.round(cur.capacity_ml) + ' mL) : choisissez « Bouteille pleine » ou corrigez la capacité.');
          return false;
        }
        payload = { bottle: id, action: 'refill', expected_revision: cur.revision, added_ml: v };
      } else {
        const v = numOf(fl.exactVal);
        if (!isFinite(v) || v < 0) { overlayError('Indiquez la quantité contenue, en mL (0 accepté).'); return false; }
        if (isNum(cur.capacity_ml) && v > cur.capacity_ml) { overlayError('Plus que la capacité de la bouteille.'); return false; }
        payload = { bottle: id, action: 'correct', expected_revision: cur.revision, remaining_ml: v };
      }
      const r = await operate('/api/inventory', payload, 'Quantité enregistrée');
      if (!r.ok) { overlayError(r.reason || 'Refusé.'); return false; }
      return true;
    }, { saveLabel: 'Enregistrer' });
  }

  async function doseOrStop(id) {
    const d = live();
    const b = bottleOf(id);
    if (!b || !b.pump) return;
    const running = d.manual_dose && d.manual_dose.actuator_instance === b.pump;
    if (running) {
      await operate('/api/stop', {}, 'Pompe arrêtée');
      return;
    }
    const input = $('#dose-' + id);
    const card = $('.pump-card[data-bottle="' + id + '"]');
    const err = card ? card.querySelector('.dose-err') : null;
    if (err) err.textContent = '';
    const ml = numOf(input);
    if (!isFinite(ml) || ml <= 0) { if (err) err.textContent = 'Entrez un volume en mL (virgule ou point).'; return; }
    // Un clic = une dose : le bouton est neutralisé jusqu'à la réponse, et une
    // réponse perdue n'est jamais rejouée sous un autre identifiant.
    const btn = card ? card.querySelector('.doser') : null;
    if (btn) btn.disabled = true;
    const r = await operate('/api/manual-dose', { pump: b.pump, volume_ml: ml }, 'Injection en cours');
    if (r.ok && input) input.value = '';
    else if (err) err.textContent = r.unknown ? 'Réponse perdue : vérifiez l’état de la pompe avant de recommencer.' : (r.reason || 'Dose refusée.');
  }

  // ---- Ce qui manque au dosage automatique ----------------------------------
  // Une liste courte, faite des seuls faits physiques que le nœud ne peut pas
  // deviner. Chaque ligne mène au champ concerné.
  function readinessItems() {
    const inst = cfgObj('installation') || {};
    const pumps = inst.pumps || [];
    const d = live() || {};
    const loops = (d.control && d.control.loops) || {};
    const byRole = (r) => pumps.find((p) => p.role === r) || null;
    const bottleFor = (p) => (p ? ((d.inventory && d.inventory.bottles) || []).find((b) => b.pump === p.instance) : null);
    const items = [];
    const want = (loopKey) => !!(loops[loopKey] && loops[loopKey].enabled);
    const scope = [
      ['ec', 'Boucle EC', ['nutrient_a', 'nutrient_b']],
      ['ph', 'Boucle pH', ['ph_up', 'ph_down']],
    ];
    for (const [key, name, roles] of scope) {
      const chosen = want(key);
      const missingRole = roles.filter((r) => !byRole(r));
      const unrated = roles.map(byRole).filter((p) => p && !(isNum(p.rate_ml_per_s) && p.rate_ml_per_s > 0));
      const unlimited = roles.map(byRole).filter((p) => p && !(isNum(p.min_pulse_ms) && isNum(p.max_pulse_ms) &&
        isNum(p.max_action_ml) && isNum(p.max_hour_ml) && isNum(p.max_24h_ml) && isNum(p.max_batch_ml)));
      const nowait = roles.map(byRole).filter((p) => p && !isNum(p.post_dose_wait_s));
      if (missingRole.length) {
        items.push({ loop: key, chosen, ok: false, text: name + ' : rôle ' + missingRole.map((r) => ROLE_NAMES[r]).join(' et ') + ' non attribué',
                     act: 'Attribuer', go: () => openBottleSettings((bottleFor(pumps[0]) || {}).id || 'bottle-1', 'bottle') });
      }
      for (const p of unrated) {
        const b = bottleFor(p);
        items.push({ loop: key, chosen, ok: false, text: (b ? bottleName(b) : pumpNo(p.instance)) + ' : débit à mesurer', act: 'Étalonner',
                     go: () => b && openBottleSettings(b.id, 'cal') });
      }
      for (const p of unlimited) {
        const b = bottleFor(p);
        items.push({ loop: key, chosen, ok: false, text: (b ? bottleName(b) : pumpNo(p.instance)) + ' : limites de sécurité à fixer', act: 'Fixer',
                     go: () => b && openBottleSettings(b.id, 'limits') });
      }
      if (nowait.length) {
        items.push({ loop: key, chosen, ok: false, text: name + ' : temps de mélange après dose', act: 'Régler', go: () => openLoopPanel(key, '#loop-' + key + '-wait') });
      }
      if (key === 'ec') {
        if (!isNum(inst.ec_dose_ml_per_l)) items.push({ loop: key, chosen, ok: false, text: 'Dose A+B par litre', act: 'Régler', go: () => openLoopPanel('ec', '#loop-ec-dose') });
        const rec = selectedRecipe();
        const okRecipe = rec && (rec.phases || []).length && rec.phases.every((ph) => isNum(ph.target_ms_cm));
        if (!okRecipe) items.push({ loop: key, chosen, ok: false, text: 'Recette : choisir une recette avec une cible EC', act: 'Choisir', go: openEcSettings });
      } else {
        if (!isNum(inst.ph_up_ml_per_l) && byRole('ph_up')) items.push({ loop: key, chosen, ok: false, text: 'Dose pH+ par litre', act: 'Régler', go: () => openLoopPanel('ph', '#loop-ph-up') });
        if (!isNum(inst.ph_down_ml_per_l) && byRole('ph_down')) items.push({ loop: key, chosen, ok: false, text: 'Dose pH− par litre', act: 'Régler', go: () => openLoopPanel('ph', '#loop-ph-down') });
        if (!isNum(inst.ph_max_pulses_24h)) items.push({ loop: key, chosen, ok: false, text: 'Corrections de pH par 24 h', act: 'Régler', go: () => openLoopPanel('ph', '#loop-ph-max') });
      }
    }
    const unlinked = ((d.inventory && d.inventory.bottles) || []).filter((b) => !b.pump);
    if (unlinked.length) {
      items.unshift({ loop: 'both', chosen: want('ec') || want('ph'), ok: false,
        text: unlinked.length + ' flacon' + (unlinked.length > 1 ? 's' : '') + ' relié' + (unlinked.length > 1 ? 's' : '') + ' à aucune pompe',
        act: 'Relier', go: () => openBottleSettings(unlinked[0].id, 'bottle') });
    }
    const sol = solutionTank();
    if (!sol || !sol.usable) {
      items.unshift({ loop: 'both', chosen: want('ec') || want('ph'), ok: false,
        text: 'Volume de la solution : ' + (sol ? T('tankstate', sol.state) : 'inconnu'), act: 'Réservoir', go: () => {
          showTab('reservoir');
          // Le champ du volume (cuve manuelle) ou, à défaut, la carte elle-même.
          const f = $('#tank-manual-solution') || $('#tank-solution button');
          if (f) setTimeout(() => f.focus(), 0);
        } });
    }
    return items;
  }

  // ---- Ce qui manque au dosage automatique ----------------------------------
  // Sur la page : un compte exact, la première chose qui bloque et son action,
  // et l'accès à la liste complète (une fenêtre, par pages). Le calcul ne
  // change pas : readinessItems() reste l'unique source.
  function renderReadiness() {
    const host = $('#readiness');
    if (!host) return;
    const items = readinessItems();
    const relevant = items.filter((i) => i.chosen);
    const first = relevant[0] || items[0] || null;
    const sig = items.map((i) => i.text + i.chosen).join('|');
    if (host.dataset.sig === sig) return;
    host.dataset.sig = sig;
    const pillText = items.length === 0 ? 'Prêt'
      : relevant.length ? relevant.length + ' à compléter' : items.length + ' à compléter';
    fill(host,
      h('span', { class: 'ready-title', text: 'Mise en service' }),
      h('span', { class: 'pill ' + (items.length === 0 ? 'ok' : relevant.length ? 'warn' : ''), text: pillText }),
      first
        ? h('span', { class: 'ready-first grow', title: first.text },
            relevant.length ? null : h('span', { class: 'faint', text: 'Boucles non choisies · ' }), first.text)
        : h('span', { class: 'ready-first grow faint', text: 'Rôles, débits, volume, recette et limites sont renseignés.' }),
      first ? h('button', { class: 'small', type: 'button', onclick: first.go }, first.act) : null,
      // Le compte de la pastille ne vaut que pour les boucles choisies ; la
      // liste complète compte aussi les autres, et le dit.
      items.length > 1 ? h('button', { class: 'small quiet', type: 'button', id: 'btn-readiness', onclick: openReadinessList },
        relevant.length && relevant.length < items.length
          ? 'Liste complète (' + items.length + ', dont ' + (items.length - relevant.length) + ' hors boucles choisies)'
          : 'Tout revoir (' + items.length + ')') : null);
  }

  function openReadinessList() {
    const PAGE = 6;
    const ctx = { page: 0 };
    const draw = (sec) => {
      const items = readinessItems();
      const pages = Math.max(1, Math.ceil(items.length / PAGE));
      ctx.page = Math.min(ctx.page, pages - 1);
      const shown = items.slice(ctx.page * PAGE, ctx.page * PAGE + PAGE);
      fill(sec,
        h('p', { class: 'small faint', text: 'La surveillance et les réglages fonctionnent sans tout cela ; seul le dosage automatique attend ces faits physiques.' }),
        items.length === 0 ? h('p', { text: 'Tout est renseigné.' }) : h('ul', { class: 'ready-list' }, shown.map((i) => h('li', {},
          h('span', { class: 'dot ' + (i.chosen ? 'warn' : '') }),
          h('span', { class: 'grow', text: i.text }),
          h('span', { class: 'small faint', text: i.loop === 'ec' ? 'boucle EC' : i.loop === 'ph' ? 'boucle pH' : 'les deux' }),
          // L'action remplace cette liste par la fenêtre concernée.
          h('button', { class: 'small', type: 'button', onclick: () => leavePanelThen(i.go) }, i.act)))),
        pager(items.length, PAGE, ctx.page, (p) => { ctx.page = p; draw(sec); }));
    };
    openPanel({
      title: 'Mise en service', sub: 'Ce qui manque encore au dosage automatique', ctx,
      tabs: [{ id: 'list', label: 'À compléter', build: draw, refresh: (sec) => { if (!sec.contains(document.activeElement)) draw(sec); } }],
    });
  }

  // ---- Boucle de contrôle -----------------------------------------------------
  // Les réglages PARTAGÉS des boucles (dose A+B, doses pH, durées, mélange,
  // circulation) vivent dans une fenêtre ; la page n'en montre qu'un résumé.
  function solutionTank() {
    const d = live();
    return d && Array.isArray(d.tanks) ? d.tanks.find((t) => t.id === 'solution') || null : null;
  }
  // Le volume que le contrôleur utilise réellement, ou null.
  function solutionLitres() {
    const d = live();
    const v = d && d.batch ? d.batch.volume_l : null;
    return isNum(v) && v > 0 ? v : null;
  }

  function waitMinutesOf(roles) {
    const pumps = ((cfgObj('installation') || {}).pumps || []).filter((p) => roles.indexOf(p.role) >= 0);
    const vals = pumps.map((p) => (isNum(p.post_dose_wait_s) ? p.post_dose_wait_s / 60 : null));
    const set = vals.filter((v) => v !== null);
    const uniform = set.length === vals.length && set.every((v) => Math.abs(v - set[0]) < 1e-6);
    return { value: set.length ? Math.round(Math.max.apply(null, set) * 100) / 100 : null, uniform, count: pumps.length };
  }

  function renderLoopEntry() {
    const el = $('#loop-summary');
    if (!el) return;
    const d = live() || {};
    const inst = cfgObj('installation') || {};
    const loops = (d.control && d.control.loops) || {};
    const phase = (d.control && d.control.recipe_phase) || {};
    const missing = [isNum(inst.ec_dose_ml_per_l), isNum(inst.ph_up_ml_per_l) || isNum(inst.ph_down_ml_per_l),
                     isNum(inst.ph_max_pulses_24h)].filter((x) => !x).length;
    const parts = [
      'pH ' + (loops.ph && loops.ph.enabled ? 'choisie' : 'non choisie'),
      'EC ' + (loops.ec && loops.ec.enabled ? 'choisie' : 'non choisie'),
    ];
    if (phase.name) parts.push(phase.name + (phase.ratio_a && phase.ratio_b ? ' · ' + phase.ratio_a + ':' + phase.ratio_b : ''));
    parts.push(isNum(inst.ec_dose_ml_per_l) ? 'A+B ' + fmt(inst.ec_dose_ml_per_l, 2) + ' mL/L' : 'dose A+B à régler');
    fill(el, parts.join(' · '),
      missing ? h('span', { class: 'pill warn', text: missing + ' réglage' + (missing > 1 ? 's' : '') + ' à compléter' }) : null);
  }

  // `start` : 'ec', 'ph', 'safety' ; `focus` : sélecteur du champ à cibler.
  function openLoopPanel(start, focus) {
    const inst = cfgObj('installation');
    if (!inst) return;
    openPanel({
      id: 'loop', title: 'Boucle de contrôle', sub: 'Réglages partagés des boucles EC et pH',
      ctx: { inst }, start: start || 'ec', focus,
      tabs: [
        { id: 'ec', label: 'Nutriments A+B', build: buildLoopEcTab, refresh: refreshLoopTabs },
        { id: 'ph', label: 'Correction pH', build: buildLoopPhTab },
        { id: 'safety', label: 'Sécurité', build: buildLoopSafetyTab, refresh: refreshLoopSafety },
        helpTab([
          ['Dose A+B par litre', 'Un TOTAL pour la paire A+B, multiplié une seule fois par le volume de la solution, puis partagé selon le ratio A:B de la phase en cours. Il n’est jamais appliqué à chaque pompe séparément. Une part sous le minimum fiable d’une pompe est refusée, jamais arrondie.'],
          ['Doses pH', 'Chaque flacon a sa propre dose par litre ; seul celui que l’écart demande est utilisé. Aucune dose ne convient à tous les acides et bases : partez de la fiche du produit et de petits essais.'],
          ['Temps de mélange', 'Il commence quand une pompe qui a dosé dans le réservoir s’arrête, et bloque la dose suivante des DEUX flacons de sa boucle. Une mesure de débit dans une éprouvette n’en déclenche aucun.'],
          ['Durées avant correction', 'Une correction n’est décidée qu’après que la mesure est restée hors de sa plage (pH) ou sous son seuil (EC) pendant cette durée.'],
          ['Circulation', 'Exigée, elle doit tourner pour que le dosage automatique agisse ; elle se commande dans Réservoir › Circulation.'],
        ]),
      ],
      onSave: saveLoopPanel,
    });
  }

  // Depuis une vue seule : revenir à la Boucle de contrôle si c'est elle qui
  // l'a ouverte (brouillon intact), sinon quitter proprement la fenêtre en
  // cours (avec sa question s'il reste des changements) avant de l'ouvrir.
  function gotoLoopPanel(tab, focus) {
    const back = overlayState && overlayState.returnPanel && panelState;
    if (back && panelState.opts.id === 'loop') { closeOverlay(); panelShow(tab, false, focus); return; }
    closeOverlay();
    if (panelState && $('#dlg-panel').open) leavePanelThen(() => openLoopPanel(tab, focus));
    else openLoopPanel(tab, focus);
  }

  const loopInput = (id, value, extra) => numField(value, Object.assign({ id }, extra || {}));

  function buildLoopEcTab(sec, ctx) {
    const inst = ctx.inst;
    const wait = waitMinutesOf(['nutrient_a', 'nutrient_b']);
    const dose = loopInput('loop-ec-dose', inst.ec_dose_ml_per_l, { 'aria-describedby': 'loop-ec-preview' });
    const waitIn = loopInput('loop-ec-wait', wait.value);
    const persist = loopInput('loop-ec-persist', inst.ec_persistence_s, { inputmode: 'numeric' });
    for (const el of [dose]) el.addEventListener('input', () => refreshLoopTabs(sec, ctx));
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Contexte' }),
        h('dl', { class: 'kv', id: 'loop-ec-ctx' }),
        h('div', { class: 'row' },
          h('button', { class: 'small', type: 'button', onclick: openEcSettings }, 'Recette…'),
          h('button', { class: 'small', type: 'button', onclick: () => leavePanelThen(() => showTab('reservoir')) }, 'Réservoir…'))),
      h('div', { class: 'col' },
        h('h3', { text: 'Correction nutritive' }),
        fieldOf('Dose A+B par litre (mL/L)', dose, null, { scope: 'total des deux' }),
        h('div', { class: 'small preview', id: 'loop-ec-preview', 'aria-live': 'polite' }),
        h('div', { class: 'form-grid' },
          fieldOf('Temps de mélange (min)', waitIn, !wait.uniform && wait.value !== null ? 'A et B diffèrent : la valeur sera appliquée aux deux.' : null),
          fieldOf('Durée sous le seuil (s)', persist, null)))));
    ctx.ec = { dose, waitIn, persist };
    refreshLoopTabs(sec, ctx);
  }

  function buildLoopPhTab(sec, ctx) {
    const inst = ctx.inst;
    const wait = waitMinutesOf(['ph_up', 'ph_down']);
    const up = loopInput('loop-ph-up', inst.ph_up_ml_per_l);
    const down = loopInput('loop-ph-down', inst.ph_down_ml_per_l);
    const persist = loopInput('loop-ph-persist', inst.ph_persistence_s, { inputmode: 'numeric' });
    const waitIn = loopInput('loop-ph-wait', wait.value);
    const max = loopInput('loop-ph-max', inst.ph_max_pulses_24h, { inputmode: 'numeric' });
    for (const el of [up, down]) el.addEventListener('input', () => refreshLoopTabs(null, ctx));
    const legacy = ['ph_up', 'ph_down'].filter((k) => isNum(inst['legacy_' + k + '_ml_per_correction']) && !isNum(inst[k + '_ml_per_l']));
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Dose par correction' }),
        fieldOf('Dose pH+ par litre (mL/L)', up, null), h('div', { class: 'small preview', id: 'loop-ph-up-preview' }),
        fieldOf('Dose pH− par litre (mL/L)', down, null), h('div', { class: 'small preview', id: 'loop-ph-down-preview' }),
        legacy.length ? h('div', { class: 'notice warn small' },
          'Version précédente : ' + legacy.map((k) => (k === 'ph_up' ? 'pH+ ' : 'pH− ') + fmt(inst['legacy_' + k + '_ml_per_correction'], 3) + ' mL par correction').join(', ')
          + '. Non reprise : saisissez la dose par litre.') : null),
      h('div', { class: 'col' },
        h('h3', { text: 'Déclenchement et limites' }),
        h('div', { class: 'form-grid' },
          fieldOf('Durée hors plage (s)', persist, null),
          fieldOf('Temps de mélange (min)', waitIn, !wait.uniform && wait.value !== null ? 'pH+ et pH− diffèrent : la valeur sera appliquée aux deux.' : null),
          fieldOf('Corrections par 24 h', max, null)),
        h('div', { class: 'row' }, h('button', { class: 'small', type: 'button', onclick: openPhSettings }, 'Plage pH…')))));
    ctx.ph = { up, down, persist, waitIn, max };
    refreshLoopTabs(null, ctx);
  }

  function buildLoopSafetyTab(sec, ctx) {
    const circ = h('input', { type: 'checkbox', id: 'loop-circ' });
    circ.checked = !!ctx.inst.circulation_required;
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Protections partagées' }),
        h('label', { class: 'switch' }, circ, h('span', { text: 'Exiger la circulation pour le dosage automatique' })),
        h('div', { class: 'small faint', text: 'La circulation se commande dans Réservoir › Circulation.' })),
      h('div', { class: 'col' },
        h('h3', { text: 'État actuel' }),
        h('div', { class: 'status-lines', id: 'loop-safety-state' }))));
    ctx.circ = circ;
    refreshLoopSafety(sec, ctx);
  }

  function refreshLoopSafety() {
    const host = $('#loop-safety-state');
    if (!host) return;
    const d = live() || {};
    const c = d.circulation || {};
    const loops = (d.control && d.control.loops) || {};
    const s = d.sensors || {};
    const sol = solutionTank();
    const line = (what, text, kind) => h('div', { class: 'line' }, h('span', { class: 'dot ' + (kind || '') }),
      h('span', { class: 'what', text: what }), h('span', { class: 'small', text }));
    const loopLine = (name, l) => {
      if (!l || !l.enabled) return line(name, 'non choisie', '');
      const ok = l.regulating || l.blocked === 'in_band' || l.blocked === 'ok';
      return line(name, ok ? 'peut corriger' : T('loop', l.blocked), ok ? 'ok' : 'warn');
    };
    fill(host,
      line('Circulation', (c.commanded_on ? 'ON' : 'OFF') + (c.selected_on && !c.commanded_on ? ' · ' + T('circulation', c.reason) : ''), c.commanded_on ? 'ok' : ''),
      loopLine('Boucle pH', loops.ph),
      loopLine('Boucle EC', loops.ec),
      line('Volume de la solution', sol ? (sol.usable ? fmt(sol.volume_l, 1) + ' L' : T('tankstate', sol.state)) : '—', sol && sol.usable ? 'ok' : 'warn'),
      line('Capteur PHEC', (s.fault || {}).latched ? 'défaut à acquitter' : T('link', s.link), (s.fault || {}).latched ? 'bad' : linkKind(s)));
  }

  // Les exemples chiffrés, au volume RÉEL de la solution et au ratio de la
  // phase : jamais la dose totale appliquée deux fois.
  function refreshLoopTabs(sec, ctx) {
    ctx = ctx || (panelState && panelState.ctx) || {};
    const d = live() || {};
    const inst = cfgObj('installation') || {};
    const pumps = inst.pumps || [];
    const vol = solutionLitres();
    const phase = (d.control && d.control.recipe_phase) || {};
    const ra = phase.ratio_a | 0, rb = phase.ratio_b | 0;
    const kv = $('#loop-ec-ctx');
    if (kv) {
      const sol = solutionTank();
      fill(kv,
        h('dt', { text: 'Recette' }), h('dd', { text: phase.name || '—' }),
        h('dt', { text: 'Phase' }), h('dd', { text: ((phase.index | 0) + 1) + (ra && rb ? ' · ratio A:B ' + ra + ':' + rb : '') }),
        h('dt', { text: 'Solution' }), h('dd', { text: vol !== null ? fmt(vol, 1) + ' L' + (sol && sol.source !== 'manual' ? ' (capteur)' : ' (saisi)') : 'volume inconnu' }));
    }
    const prev = $('#loop-ec-preview');
    if (prev && ctx.ec) {
      const per = parseNum(ctx.ec.dose.value);
      const pa = pumps.find((p) => p.role === 'nutrient_a');
      const pb = pumps.find((p) => p.role === 'nutrient_b');
      let text = '', warn = '';
      if (!isFinite(per)) text = 'Saisissez la dose totale A+B par litre de solution.';
      else if (vol === null) text = 'Volume de la solution inconnu : la dose ne peut pas être calculée.';
      else {
        const total = per * vol;
        text = fmt(vol, 1) + ' L × ' + fmt(per, 3) + ' mL/L = ' + fmt(total, 2) + ' mL de A+B';
        if (ra > 0 && rb > 0) {
          const a = total * ra / (ra + rb), b = total - a;
          const part = (ml, p, n) => {
            const r = p && isNum(p.rate_ml_per_s) && p.rate_ml_per_s > 0 ? p.rate_ml_per_s : null;
            const minMl = p && isNum(p.min_action_ml) ? p.min_action_ml : null;
            const minPulse = p && r && isNum(p.min_pulse_ms) ? (p.min_pulse_ms / 1000) * r : null;
            const floor = Math.max(minMl || 0, minPulse || 0);
            if (floor > 0 && ml < floor) warn = n + ' (' + fmt(ml, 2) + ' mL) est sous le minimum fiable (' + fmt(floor, 2) + ' mL) : refusée, jamais arrondie.';
            return n + ' ' + fmt(ml, 2) + ' mL' + (r ? ' (' + fmt(ml / r, 1) + ' s)' : '');
          };
          text += ' → ' + part(a, pa, 'A') + ' puis ' + part(b, pb, 'B') + '.';
        }
      }
      fill(prev, text, warn ? h('div', { class: 'warn-text', text: warn }) : null);
    }
    if (ctx.ph) {
      for (const [k, role, input] of [['up', 'ph_up', ctx.ph.up], ['down', 'ph_down', ctx.ph.down]]) {
        const el = $('#loop-ph-' + k + '-preview');
        if (!el) continue;
        const per = parseNum(input.value);
        const p = pumps.find((x) => x.role === role);
        if (!isFinite(per)) { el.textContent = ''; continue; }
        if (vol === null) { el.textContent = 'Volume de la solution inconnu.'; continue; }
        const ml = per * vol;
        const r = p && isNum(p.rate_ml_per_s) && p.rate_ml_per_s > 0 ? p.rate_ml_per_s : null;
        el.textContent = '= ' + fmt(ml, 2) + ' mL par correction' + (r ? ' (' + fmt(ml / r, 1) + ' s)' : '');
      }
    }
  }

  // Une seule écriture pour tous les onglets ; tout est validé avant.
  async function saveLoopPanel(ctx) {
    const inst = cfgObj('installation') || ctx.inst;
    const E = ctx.ec, P = ctx.ph;
    const pd = optNum(E.dose);
    if (pd !== null && (!isFinite(pd) || pd <= 0 || pd > 20)) return { message: 'Dose A+B : de 0,001 à 20 mL/L.', section: 'ec', focus: '#loop-ec-dose' };
    const eps = parseNum(E.persist.value);
    if (!isFinite(eps) || eps < 10 || eps > 7200) return { message: 'Durée sous le seuil : de 10 à 7200 s.', section: 'ec', focus: '#loop-ec-persist' };
    const ewm = optNum(E.waitIn);
    if (ewm !== null && (!isFinite(ewm) || ewm < 0.017 || ewm > 720)) return { message: 'Temps de mélange : de 0,017 à 720 min.', section: 'ec', focus: '#loop-ec-wait' };
    const u = optNum(P.up), dn = optNum(P.down);
    for (const [v, n, f] of [[u, 'pH+', '#loop-ph-up'], [dn, 'pH−', '#loop-ph-down']]) {
      if (v !== null && (!isFinite(v) || v <= 0 || v > 20)) return { message: 'Dose ' + n + ' : de 0,001 à 20 mL/L, ou vide.', section: 'ph', focus: f };
    }
    const pps = parseNum(P.persist.value);
    if (!isFinite(pps) || pps < 10 || pps > 7200) return { message: 'Durée hors plage : de 10 à 7200 s.', section: 'ph', focus: '#loop-ph-persist' };
    const pwm = optNum(P.waitIn);
    if (pwm !== null && (!isFinite(pwm) || pwm < 0.017 || pwm > 720)) return { message: 'Temps de mélange : de 0,017 à 720 min.', section: 'ph', focus: '#loop-ph-wait' };
    const mx = optNum(P.max);
    if (mx !== null && (!isFinite(mx) || mx < 1 || mx > 96 || mx !== Math.round(mx))) return { message: 'Corrections par 24 h : un entier de 1 à 96.', section: 'ph', focus: '#loop-ph-max' };
    // Un temps de mélange inchangé n'est pas réécrit : des valeurs différentes
    // par pompe restent telles quelles tant qu'on n'y touche pas.
    const ecWait0 = waitMinutesOf(['nutrient_a', 'nutrient_b']).value;
    const phWait0 = waitMinutesOf(['ph_up', 'ph_down']).value;
    const waitFor = (role) => {
      const isEc = role === 'nutrient_a' || role === 'nutrient_b';
      const isPh = role === 'ph_up' || role === 'ph_down';
      if (isEc && ewm !== ecWait0) return ewm;
      if (isPh && pwm !== phWait0) return pwm;
      return undefined;
    };
    const values = {
      ec_dose_ml_per_l: pd, ec_persistence_s: Math.round(eps),
      ph_up_ml_per_l: u, ph_down_ml_per_l: dn, ph_persistence_s: Math.round(pps), ph_max_pulses_24h: mx,
      circulation_required: ctx.circ.checked,
      pumps: (inst.pumps || []).map((p) => {
        const w = waitFor(p.role);
        return w === undefined ? { instance: p.instance }
          : { instance: p.instance, post_dose_wait_s: w === null ? null : Math.round(w * 60 * 1000) / 1000 };
      }),
    };
    const r = await saveConfig('installation', values, 'Boucle de contrôle enregistrée');
    if (!r.ok) {
      if (r.unknown) { await loadConfig(); return { message: 'Réponse perdue : la configuration a été relue, vérifiez ce qui a été enregistré.' }; }
      return { message: r.reason || 'Non enregistré.' };
    }
    return { ok: true };
  }

  // =========================================================================
  //  3. Éclairage
  // =========================================================================
  function renderLights() {
    const d = live();
    if (!d) return;
    // La circulation est passée dans Réservoir : cet onglet ne porte plus que
    // les deux lumières, l'une au-dessus de l'autre.
    const lights = d.lights || [];
    const host = $('#light-cards');
    const key = lights.map((l) => l.instance).join('|');
    if (host.dataset.key !== key) {
      host.dataset.key = key;
      fill(host, lights.map((l, i) => buildLightCard(l, i)));
    }
    lights.forEach((l, i) => updateLightCard(l, i));
  }

  // Bornes de la carte (J8) des deux relais de lumière. Une machine peut n'en
  // avoir aucun : hydro-node2 n'utilise ni R2 ni R3 (configuration format 11).
  const LIGHT_TERMINALS = ['R2', 'R3'];

  function buildLightCard(l, index) {
    const card = h('article', { class: 'card light-card', dataset: { light: String(index + 1) } });
    const wired = h('input', { type: 'checkbox', class: 'wired' });
    wired.addEventListener('change', () => setLightWired(index, wired.checked, wired));
    add(card,
      h('div', { class: 'head row' },
        h('strong', { class: 'grow', text: 'Lumière ' + (index + 1) }),
        h('span', { class: 'pill state' })),
      h('div', { class: 'small faint unwired-note', hidden: true,
        text: 'Aucun relais n’est branché sur cette sortie de cette machine : elle reste à l’arrêt, et son horaire est ignoré.' }),
      h('div', { class: 'wired-only' },
      h('div', { class: 'times' },
        h('div', { class: 'field' }, h('label', { for: 'l' + index + '-on', text: 'Heure ON' }),
          h('input', {
            id: 'l' + index + '-on', type: 'text', class: 'on', inputmode: 'numeric',
            placeholder: 'HH:MM', maxlength: '5', autocomplete: 'off',
          })),
        h('div', { class: 'field' }, h('label', { for: 'l' + index + '-off', text: 'Heure OFF' }),
          h('input', {
            id: 'l' + index + '-off', type: 'text', class: 'off', inputmode: 'numeric',
            placeholder: 'HH:MM', maxlength: '5', autocomplete: 'off',
          })),
      ),
      h('div', { class: 'err small' }),
      // Exactement un des trois est sélectionné, et il dit d'où vient la
      // commande. L'état ON/OFF de la sortie est dit à part, en haut.
      h('div', { class: 'force three' },
        h('button', { class: 'small force-on', type: 'button', onclick: () => forceLight(index, 'force_on') }, 'Forcer ON'),
        h('button', { class: 'small apply', type: 'button', onclick: () => applyLight(index) }, 'Schedule'),
        h('button', { class: 'small force-off', type: 'button', onclick: () => forceLight(index, 'force_off') }, 'Forcer OFF')),
      h('div', { class: 'small faint source' })),
      h('label', { class: 'switch wiring' }, wired,
        h('span', { class: 'small', text: 'Relais branché sur ' + LIGHT_TERMINALS[index] + ' (GPIO' + l.gpio + ')' })),
    );
    // Entrée applique l'horaire de cette lumière, sans toucher à l'autre.
    for (const cls of ['.on', '.off']) {
      card.querySelector(cls).addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') { ev.preventDefault(); applyLight(index); }
      });
    }
    return card;
  }

  function updateLightCard(l, index) {
    const card = $('.light-card[data-light="' + (index + 1) + '"]');
    if (!card) return;
    const on = card.querySelector('.on');
    const off = card.querySelector('.off');
    // La saisie en cours n'est jamais écrasée par un instantané.
    if (document.activeElement !== on) on.value = l.on || '';
    if (document.activeElement !== off) off.value = l.off || '';

    // Une sortie sans relais sur cette machine : ni heures ni forçage, rien
    // qu'elle pourrait commander. La case dit ce qui est câblé.
    const connected = l.connected !== false;
    card.querySelector('.wired-only').hidden = !connected;
    card.querySelector('.unwired-note').hidden = connected;
    const wired = card.querySelector('.wired');
    if (!wired.disabled) wired.checked = connected;

    const st = card.querySelector('.state');
    st.textContent = !connected ? 'Non branchée' : (l.commanded_on ? 'ON' : 'OFF');
    st.className = 'pill state ' + (connected && l.commanded_on ? 'ok' : '');

    const fon = card.querySelector('.force-on');
    const foff = card.querySelector('.force-off');
    const sched = card.querySelector('.apply');
    // Exactement une des trois sources est sélectionnée. « Schedule » reste
    // en bleu pendant la période OFF de l'horaire : il dit qui commande, pas
    // ce que fait la sortie.
    const mode = l.override === 'force_on' ? 'on' : (l.override === 'force_off' ? 'off' : 'sched');
    fon.classList.toggle('active-toggle', mode === 'on');
    foff.classList.toggle('active-toggle', mode === 'off');
    sched.classList.toggle('active-toggle', mode === 'sched');
    fon.setAttribute('aria-pressed', String(mode === 'on'));
    foff.setAttribute('aria-pressed', String(mode === 'off'));
    sched.setAttribute('aria-pressed', String(mode === 'sched'));
    // Appuyer de nouveau sur le bouton actif ne fait rien : c'est le même
    // état, pas un retour caché à l'horaire.
    fon.title = 'Maintenir cette lumière ON jusqu’à « Schedule »';
    foff.title = 'Maintenir cette lumière OFF jusqu’à « Schedule »';
    sched.title = 'Enregistrer ces heures, relâcher le forçage et suivre l’horaire';

    // Un forçage tient : aucune heure d'expiration n'est affichée, parce
    // qu'il n'y en a pas. « Appliquer » est la seule façon d'y mettre fin.
    let src = '';
    if (l.override !== 'none') {
      src = l.override === 'force_on' ? 'Forcé ON' : 'Forcé OFF';
    } else if (l.source === 'no_schedule') src = 'Horaire · aucune heure définie';
    else if (l.source === 'clock_unavailable') src = 'Horloge indisponible';
    else if (l.source === 'stopped') src = 'Arrêt général';
    else if (l.source === 'maintenance') src = 'Maintenance';
    else src = 'Horaire';
    card.querySelector('.source').textContent = src;
  }

  // "HH:MM" sur 24 h, avec ou sans zéro initial. Retourne null si invalide.
  function parseHhMm(text) {
    const m = /^\s*(\d{1,2})\s*[:hH.]?\s*(\d{2})\s*$/.exec(text || '');
    if (!m) return null;
    const hh = Number(m[1]), mm = Number(m[2]);
    if (!(hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59)) return null;
    return String(hh).padStart(2, '0') + ':' + String(mm).padStart(2, '0');
  }

  async function applyLight(index) {
    const card = $('.light-card[data-light="' + (index + 1) + '"]');
    const err = card.querySelector('.err');
    const rawOn = card.querySelector('.on').value.trim();
    const rawOff = card.querySelector('.off').value.trim();
    err.textContent = '';
    // Un brouillon invalide ne relâche AUCUN forçage et ne prétend pas qu'un
    // horaire a été appliqué : l'erreur est dite, et le mode actuel tient.
    if ((rawOn === '') !== (rawOff === '')) { err.textContent = 'Indiquez les deux heures, ou aucune.'; return; }
    const on = rawOn === '' ? '' : parseHhMm(rawOn);
    const off = rawOff === '' ? '' : parseHhMm(rawOff);
    if (on === null || off === null) { err.textContent = 'Heure attendue au format HH:MM (24 h).'; return; }
    // Des heures identiques ne sont jamais interprétées comme 24 h ON ou OFF.
    if (on !== '' && on === off) { err.textContent = 'Les heures ON et OFF doivent différer.'; return; }
    // « Schedule » enregistre les heures ET relâche le forçage : c'est la
    // façon de revenir à l'horaire, et elle doit fonctionner même quand les
    // heures n'ont pas changé.
    const values = { schedule: {} };
    values.schedule['light' + (index + 1)] = { on: on || null, off: off || null, apply: true };
    const r = await saveConfig('schedule', values.schedule, 'Horaire suivi');
    if (!r.ok) err.textContent = r.reason || 'Échec de l’enregistrement.';
  }

  async function forceLight(index, mode) {
    const d = live();
    const l = (d.lights || [])[index];
    if (!l) return;
    // Un forçage tient jusqu'à « Appliquer ». Cliquer de nouveau le bouton
    // déjà actif redemande le même état : c'est sans effet, et surtout ce
    // n'est PAS un retour caché à l'horaire.
    if (l.override === mode) return;
    const patch = {};
    patch['light' + (index + 1)] = { override: mode };
    await saveConfig('schedule', patch, 'Forçage appliqué');
  }

  // Déclarer ce qui est câblé sur R2 / R3 de CETTE machine. Retirer un relais
  // éteint la sortie et relâche son forçage : on le confirme d'abord.
  async function setLightWired(index, wired, box) {
    const name = 'Lumière ' + (index + 1);
    if (!wired) {
      const ok = await confirmDialog(name + ' : aucun relais',
        'La sortie ' + LIGHT_TERMINALS[index] + ' sera maintenue à l’arrêt sur cette machine, horaire et forçage compris. '
        + 'À choisir seulement si aucun relais n’y est branché.', 'Déclarer non branchée');
      if (!ok) { box.checked = true; return; }
    }
    box.disabled = true;
    const patch = {};
    patch['light' + (index + 1)] = { connected: !!wired };
    const r = await saveConfig('schedule', patch, wired ? name + ' déclarée branchée' : name + ' déclarée non branchée');
    box.disabled = false;
    if (!r.ok) box.checked = !wired;
  }

  async function setCirculation(on) {
    await saveConfig('schedule', { circulation_on: !!on }, on ? 'Circulation en marche' : 'Circulation arrêtée');
  }

  // =========================================================================
  //  Configuration : lecture et écriture
  // =========================================================================
  async function loadConfig() {
    const r = await apiRetry('/api/config');
    if (r.ok && r.data) {
      state.config = r.data;
      renderCurrentTab();
    }
  }

  async function saveConfig(object, values, label) {
    const obj = cfgObj(object);
    const body = { object, values };
    if (obj && isNum(obj.revision)) body.expected_revision = obj.revision;
    const r = await operate('/api/config', body, label);
    if (r.ok) await loadConfig();
    return r;
  }

  // =========================================================================
  //  4. Paramètres
  // =========================================================================
  // =========================================================================
  //  4. Réservoir : deux cuves, la circulation
  // =========================================================================
  // Deux cuves distinctes des quatre flacons : la solution nutritive (la SEULE
  // dont le volume entre dans les calculs de dose) et la réserve d'eau. Chacune
  // a sa source (Manuel, VL53L0X, HC-SR04), son étalonnage et ses alarmes.
  const TANK_SOURCES = { manual: 'Manuel', vl53l0x: 'VL53L0X', hcsr04: 'HC-SR04' };
  const TANK_OUT_PINS = [13, 14, 19, 33];
  const TANK_IN_PINS = [13, 14, 19, 33, 35, 36, 39];

  function tankCfg(id) {
    const t = cfgObj('tanks');
    return t && Array.isArray(t.tanks) ? t.tanks.find((x) => x.id === id) || null : null;
  }
  function tankLive(id) {
    const d = live();
    return d && Array.isArray(d.tanks) ? d.tanks.find((x) => x.id === id) || null : null;
  }

  function tankStateView(t) {
    if (!t) return { kind: '', text: '—' };
    const map = {
      ok: ['ok', t.source === 'manual' ? 'Saisi' : 'Mesure valide'],
      manual_unset: ['warn', 'Volume à saisir'], not_started: ['', 'En attente de mesure'],
      sensor_fault: ['bad', 'Capteur : ' + T('tankerr', t.error || 'fault')],
      stale: ['bad', 'Mesure périmée'], uncalibrated: ['warn', 'À étalonner'],
      extrapolated: ['warn', 'Hors de la plage étalonnée'], out_of_range: ['bad', 'Distance hors de portée'],
    };
    const v = map[t.state] || ['', T('tankstate', t.state)];
    return { kind: v[0], text: v[1] };
  }

  function renderReservoir() {
    const d = live();
    if (!d) return;
    const host = $('#tank-cards');
    if (host && host.dataset.built !== '1') {
      host.dataset.built = '1';
      // Les deux cuves AVANT la circulation, dans la même grille : la
      // circulation occupe ensuite toute la largeur des deux.
      for (const id of ['solution', 'reserve']) host.insertBefore(buildTankCard(id), $('#card-circulation'));
    }
    for (const id of ['solution', 'reserve']) updateTankCard(id);
    renderCirculationCard(d.circulation || {});
    renderMigration();
    const session = d.batch || {};
    const phase = (d.control && d.control.recipe_phase) || {};
    const unresolved = session.active && session.age_basis === 'unresolved';
    $('#btn-session-age').hidden = !unresolved;
    $('#session-note').textContent = unresolved
      ? 'L’âge de cette session n’a pas pu être reconstitué après la coupure : indiquez-le pour reprendre la progression des phases.'
      : (phase.unknown && session.active ? 'La chronologie de la recette n’a pas pu être reconstituée : vérifiez l’horloge dans Connectivité.' : '');
  }

  function buildTankCard(id) {
    const manual = h('input', { type: 'text', inputmode: 'decimal', autocomplete: 'off', id: 'tank-manual-' + id, 'aria-label': 'Volume actuel en litres' });
    const save = h('button', { class: 'primary small', type: 'button' }, 'Enregistrer');
    const err = h('div', { class: 'err small', role: 'alert' });
    const doSave = async () => {
      err.textContent = '';
      const v = numOf(manual);
      const cfg = tankCfg(id) || {};
      if (!isFinite(v) || v < 0 || v > 10000) { err.textContent = 'Entre 0 et 10 000 L (0 = vide).'; return; }
      if (isNum(cfg.capacity_l) && v > cfg.capacity_l) { err.textContent = 'Plus que la capacité (' + fmt(cfg.capacity_l, 1) + ' L).'; return; }
      const r = id === 'solution'
        ? await saveConfig('control', { reservoir_l: v }, 'Volume de la solution enregistré')
        : await saveConfig('tanks', { reserve: { manual_l: v } }, 'Volume de la réserve enregistré');
      if (!r.ok) err.textContent = r.reason || 'Échec de l’enregistrement.';
      else manual.blur();
    };
    save.addEventListener('click', doSave);
    manual.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') { ev.preventDefault(); doSave(); } });
    return h('article', { class: 'card tank-card', id: 'tank-' + id, dataset: { tank: id } },
      h('div', { class: 'head' },
        h('h2', { class: 'tname' }),
        h('span', { class: 'pill src' }),
        h('span', { class: 'grow' }),
        h('span', { class: 'status' })),
      h('div', { class: 'tank-main' },
        h('div', { class: 'gauge', role: 'img' }, h('span', { class: 'fill' })),
        h('div', { class: 'figures' },
          h('div', { class: 'vol' }),
          h('div', { class: 'pct small' }),
          h('div', { class: 'age small faint' }),
          h('div', { class: 'role small' }))),
      h('div', { class: 'alarms row tight' }),
      h('div', { class: 'manual-row' },
        h('label', { for: 'tank-manual-' + id, text: 'Volume actuel (L)' }),
        h('div', { class: 'row tight' }, manual, save), err),
      h('div', { class: 'row tank-actions' },
        h('button', { class: 'small', type: 'button', onclick: () => openTankConfig(id) }, 'Configurer'),
        h('button', { class: 'small cal', type: 'button', onclick: () => openTankCalibration(id) }, 'Étalonner')));
  }

  function updateTankCard(id) {
    const card = $('#tank-' + id);
    if (!card) return;
    const cfg = tankCfg(id) || {};
    const t = tankLive(id) || { state: 'not_started', source: cfg.source };
    const src = cfg.source || 'manual';
    card.querySelector('.tname').textContent = cfg.name || (id === 'solution' ? 'Solution nutritive' : 'Réserve d’eau');
    const srcPill = card.querySelector('.src');
    srcPill.textContent = TANK_SOURCES[src] || src;
    const st = tankStateView(t);
    fill(card.querySelector('.status'), h('span', { class: 'pill ' + st.kind, text: st.text }));
    const vol = isNum(t.volume_l) ? t.volume_l : null;
    const cap = isNum(cfg.capacity_l) ? cfg.capacity_l : null;
    const pct = isNum(t.percent) ? t.percent : null;
    // La jauge est bornée à 0-100 % pour l'affichage seulement ; une valeur
    // extrapolée ou périmée reste écrite pour ce qu'elle est.
    const g = card.querySelector('.gauge');
    const showPct = pct === null ? 0 : Math.max(0, Math.min(100, pct));
    g.querySelector('.fill').style.height = showPct + '%';
    g.classList.toggle('unknown', vol === null || !t.usable);
    g.setAttribute('aria-label', vol === null ? 'Niveau inconnu' : 'Niveau ' + Math.round(showPct) + ' %');
    card.querySelector('.vol').textContent = vol === null ? (src === 'manual' ? 'Volume non saisi' : '— L') : fmt(vol, vol < 100 ? 1 : 0) + ' L';
    card.querySelector('.vol').classList.toggle('dim', vol === null || !t.usable);
    card.querySelector('.pct').textContent = [
      pct !== null ? fmt(pct, 0) + ' %' + (pct > 100 || pct < 0 ? ' (hors jauge)' : '') : null,
      cap !== null ? 'capacité ' + fmt(cap, cap < 100 ? 1 : 0) + ' L' : 'capacité non renseignée (Configurer)',
    ].filter(Boolean).join(' · ');
    card.querySelector('.age').textContent = src === 'manual' ? (vol === null ? 'Saisissez le volume ci-dessous.' : 'Saisi par l’opérateur')
      : (isNum(t.age_ms) ? 'Mesure il y a ' + fmt(t.age_ms / 1000, 1) + ' s' : 'Aucune mesure valide') + (t.extrapolated ? ' · extrapolée' : '');
    card.querySelector('.role').textContent = id === 'solution'
      ? (t.usable ? 'Volume utilisé pour calculer les doses.' : 'Le dosage automatique attend un volume valide.')
      : 'Non utilisée pour le dosage.';
    fill(card.querySelector('.alarms'),
      t.low_alarm ? h('span', { class: 'pill warn', text: 'Niveau bas' }) : null,
      t.high_alarm ? h('span', { class: 'pill warn', text: 'Niveau haut' }) : null,
      id === 'solution' && t.low_alarm && cfg.alarms && cfg.alarms.low_blocks_dosing ? h('span', { class: 'small faint', text: 'bloque le dosage' }) : null);
    const manualRow = card.querySelector('.manual-row');
    manualRow.hidden = src !== 'manual';
    const input = card.querySelector('input');
    if (document.activeElement !== input) input.value = isNum(cfg.manual_l) ? String(cfg.manual_l).replace('.', ',') : '';
    const cal = card.querySelector('.cal');
    cal.hidden = src === 'manual';
    cal.classList.toggle('primary', src !== 'manual' && !(cfg.calibration && cfg.calibration.usable));
  }

  // ---- Configurer une cuve ------------------------------------------------------
  function pinSelect(pins, value, allowNone) {
    const s = h('select', {},
      allowNone ? h('option', { value: '', text: 'aucune' }) : null,
      pins.map((p) => h('option', { value: String(p), text: 'GPIO' + p + (p === 35 || p === 36 || p === 39 ? ' (entrée seule)' : '') })));
    s.value = value === null || value === undefined ? '' : String(value);
    return s;
  }

  function openTankConfig(id, start) {
    const cfg = tankCfg(id);
    if (!cfg) return;
    const ctx = { id, cfg };
    openPanel({
      title: 'Configurer — ' + cfg.name,
      sub: id === 'solution' ? 'Cuve de solution nutritive · son volume sert au dosage' : 'Réserve d’eau · jamais utilisée pour le dosage',
      ctx, start,
      tabs: [
        { id: 'tank', label: 'Cuve', build: buildTankMainTab, reset: (sec, c) => { c.f.name.value = id === 'solution' ? 'Solution nutritive' : 'Réserve d’eau'; }, resetLabel: 'Nom par défaut' },
        { id: 'sensor', label: 'Capteur', build: buildTankSensorTab, refresh: refreshTankSensorTab, reset: resetTankSensorTab, resetLabel: 'Réglages d’acquisition par défaut' },
        { id: 'alarms', label: 'Alarmes', build: buildTankAlarmTab, reset: (sec, c) => { for (const k of ['low', 'high', 'hyst']) c.a[k].value = ''; c.a.delay.value = '10'; }, resetLabel: 'Aucune alarme' },
      ],
      status: () => { const s = tankStateView(tankLive(id)); return { kind: s.kind, text: s.text }; },
      onSave: saveTankConfig,
    });
  }

  function buildTankMainTab(sec, ctx) {
    const c = ctx.cfg;
    const name = h('input', { type: 'text', maxlength: '23', value: c.name });
    const cap = numField(c.capacity_l, { placeholder: 'L' });
    const source = h('select', {}, Object.entries(TANK_SOURCES).map(([v, t]) => h('option', { value: v, text: t })));
    source.value = c.source;
    const srcNote = h('div', { class: 'small faint help' });
    const syncSrc = () => {
      const cal = c.calibration || {};
      const other = cal.kind !== 'none' && cal.source !== source.value;
      srcNote.textContent = source.value === 'manual'
        ? 'Vous saisissez le volume vous-même, sur la carte de la cuve.'
        : (other ? 'L’étalonnage existant a été fait avec ' + (TANK_SOURCES[cal.source] || cal.source) + ' : il ne s’appliquera pas à ce capteur (il est conservé si vous revenez au précédent).'
          : 'Configurez ses broches dans « Capteur », puis étalonnez sur la cuve réelle.');
      if (ctx.sensorSync) ctx.sensorSync();
    };
    source.addEventListener('change', syncSrc);
    ctx.f = { name, cap, source };
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        fieldOf('Nom', name, 'Renommer ne touche pas à l’étalonnage.'),
        fieldOf('Capacité (L)', cap, 'Volume plein. Sert au pourcentage et aux contrôles ; jamais à calculer une dose.')),
      h('div', { class: 'col' },
        fieldOf('Source du volume', source, null), srcNote,
        ctx.id === 'solution'
          ? h('div', { class: 'small faint', text: 'Avec un capteur, une mesure périmée, invalide ou hors de la plage étalonnée bloque le dosage : l’ancien volume saisi n’est jamais repris en silence.' })
          : null)));
    syncSrc();
  }

  function buildTankSensorTab(sec, ctx) {
    const c = ctx.cfg;
    const vl = c.vl53l0x || {}, us = c.hcsr04 || {};
    const xshut = pinSelect(TANK_OUT_PINS, vl.xshut_pin, true);
    const addr = h('select', {}, [0x30, 0x31, 0x32, 0x33, 0x29].map((a) => h('option', { value: String(a), text: '0x' + a.toString(16).toUpperCase() + (a === 0x29 ? ' (par défaut, un seul capteur)' : '') })));
    addr.value = String(vl.i2c_address);
    const trig = pinSelect(TANK_OUT_PINS, us.trig_pin, false);
    const echo = pinSelect(TANK_IN_PINS, us.echo_pin, false);
    const period = numField(c.period_ms, { inputmode: 'numeric' });
    const median = numField(c.median_window, { inputmode: 'numeric' });
    const stale = numField(isNum(c.stale_ms) ? c.stale_ms / 1000 : null);
    const stable = numField(c.stable_mm, { inputmode: 'numeric' });
    const moved = h('input', { type: 'checkbox' });
    const vlBox = h('div', { class: 'sensor-box' },
      h('h3', { text: 'VL53L0X (temps de vol, I²C)' }),
      h('div', { class: 'form-grid' }, fieldOf('Ligne XSHUT', xshut, null), fieldOf('Adresse attribuée', addr, null)),
      h('div', { class: 'small faint', text: 'Bus I²C partagé avec l’horloge : SDA GPIO21, SCL GPIO22, 3,3 V. Deux VL53L0X répondent tous deux à 0x29 : chacun a sa ligne XSHUT et reçoit son adresse au démarrage, l’un après l’autre. La carte du capteur doit avoir sa résistance de rappel sur XSHUT.' }));
    const usBox = h('div', { class: 'sensor-box' },
      h('h3', { text: 'HC-SR04 (ultrasons)' }),
      h('div', { class: 'form-grid' }, fieldOf('TRIG (sortie)', trig, null), fieldOf('ECHO (entrée)', echo, null)),
      h('div', { class: 'notice warn small', text: 'Un HC-SR04 classique est alimenté en 5 V et renvoie un ECHO de 5 V : il faut un pont diviseur (par exemple 1 kΩ / 2 kΩ) avant le GPIO de l’ESP32. Deux capteurs à ultrasons sont déclenchés à 70 ms d’écart au moins.' }));
    const live = h('div', { class: 'live-distance small', 'aria-live': 'polite' });
    ctx.s = { xshut, addr, trig, echo, period, median, stale, stable, moved, vlBox, usBox, live };
    ctx.sensorSync = () => {
      const src = ctx.f ? ctx.f.source.value : c.source;
      vlBox.hidden = src !== 'vl53l0x';
      usBox.hidden = src !== 'hcsr04';
      sec.querySelector('.manual-note').hidden = src !== 'manual';
      sec.querySelector('.acq').hidden = src === 'manual';
    };
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('div', { class: 'manual-note small faint', text: 'Source manuelle : aucun capteur à configurer. Choisissez VL53L0X ou HC-SR04 dans « Cuve ».' }),
        vlBox, usBox, live),
      h('div', { class: 'col acq' },
        h('h3', { text: 'Acquisition' }),
        h('div', { class: 'form-grid' },
          fieldOf('Période (ms)', period, '200 à 10 000 ms'),
          fieldOf('Médiane de (mesures valides)', median, '1 à 9'),
          fieldOf('Périmée après (s)', stale, 'sans mesure valide'),
          fieldOf('Écart stable (mm)', stable, 'pour une capture d’étalonnage')),
        h('label', { class: 'switch' }, moved, h('span', { text: 'Le capteur a été déplacé ou remonté : invalider l’étalonnage' })),
        h('div', { class: 'small faint', text: 'Vérifiez la mesure sur la vraie surface : mousse, condensation, zone aveugle et boîtier faussent les deux capteurs. Aucun n’est étanche par nature.' }))));
    ctx.sensorSync();
  }

  function refreshTankSensorTab(sec, ctx) {
    const t = tankLive(ctx.id);
    if (!ctx.s || !t) return;
    ctx.s.live.textContent = t.source === 'manual' ? '' : 'Lecture actuelle : '
      + (isNum(t.raw_mm) ? t.raw_mm + ' mm brut' + (t.raw_valid ? '' : ' (invalide)') : 'aucune')
      + (isNum(t.filtered_mm) ? ' · médiane ' + t.filtered_mm + ' mm' : '') + (t.error ? ' · ' + T('tankerr', t.error) : '');
  }

  function resetTankSensorTab(sec, ctx) {
    ctx.s.period.value = '1000';
    ctx.s.median.value = '5';
    ctx.s.stale.value = '5';
    ctx.s.stable.value = '8';
  }

  function buildTankAlarmTab(sec, ctx) {
    const a = ctx.cfg.alarms || {};
    const low = numField(a.low_l, { placeholder: 'aucune' });
    const high = numField(a.high_l, { placeholder: 'aucune' });
    const hyst = numField(a.hysteresis_l, { placeholder: 'L' });
    const delay = numField(a.delay_s, { inputmode: 'numeric' });
    const blocks = h('input', { type: 'checkbox' });
    blocks.checked = !!a.low_blocks_dosing;
    ctx.a = { low, high, hyst, delay, blocks };
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('div', { class: 'form-grid' },
          fieldOf('Alarme basse (L)', low, null), fieldOf('Alarme haute (L)', high, null),
          fieldOf('Hystérésis (L)', hyst, 'À dépasser pour lever l’alarme'), fieldOf('Délai (s)', delay, 'Condition maintenue avant de changer'))),
      h('div', { class: 'col' },
        ctx.id === 'solution'
          ? h('label', { class: 'switch' }, blocks, h('span', { text: 'Une alarme basse bloque le dosage automatique' }))
          : h('div', { class: 'small faint', text: 'Les alarmes de la réserve ne bloquent rien : aucune opération ne dépend de cette cuve, et aucun remplissage automatique n’existe.' }),
        h('div', { class: 'small faint', text: 'Une mesure invalide ou périmée ne lève ni n’efface une alarme : l’état est conservé et la mesure dite inconnue. Les seuils dépendent de votre cuve et de vos pompes ; aucun n’est proposé par défaut.' }))));
  }

  async function saveTankConfig(ctx) {
    const f = ctx.f, s = ctx.s, a = ctx.a;
    const name = f.name.value.trim();
    if (!name) return { message: 'Le nom ne peut pas être vide.', section: 'tank' };
    const cap = optNum(f.cap);
    if (cap !== null && (!isFinite(cap) || cap <= 0 || cap > 10000)) return { message: 'Capacité : au-dessus de 0 et au plus 10 000 L.', section: 'tank' };
    const v = { name, capacity_l: cap, source: f.source.value };
    const src = f.source.value;
    if (src === 'vl53l0x') {
      v.xshut_pin = s.xshut.value === '' ? null : Number(s.xshut.value);
      v.i2c_address = Number(s.addr.value);
    } else if (src === 'hcsr04') {
      v.trig_pin = Number(s.trig.value);
      v.echo_pin = Number(s.echo.value);
      if (v.trig_pin === v.echo_pin) return { message: 'TRIG et ECHO doivent être deux broches différentes.', section: 'sensor' };
    }
    const per = parseNum(s.period.value), med = parseNum(s.median.value), st = parseNum(s.stale.value), stb = parseNum(s.stable.value);
    if (!isFinite(per) || per < 200 || per > 10000) return { message: 'Période : 200 à 10 000 ms.', section: 'sensor' };
    if (!isFinite(med) || med < 1 || med > 9 || med !== Math.round(med)) return { message: 'Médiane : un entier de 1 à 9.', section: 'sensor' };
    if (!isFinite(st) || st < 1 || st > 60 || st * 1000 < per) return { message: 'Périmée après : 1 à 60 s, et au moins une période.', section: 'sensor' };
    if (!isFinite(stb) || stb < 1 || stb > 200) return { message: 'Écart stable : 1 à 200 mm.', section: 'sensor' };
    Object.assign(v, { period_ms: Math.round(per), median_window: med, stale_ms: Math.round(st * 1000), stable_mm: Math.round(stb) });
    if (s.moved.checked) v.invalidate_calibration = true;
    const lo = optNum(a.low), hi = optNum(a.high), hy = optNum(a.hyst), dl = parseNum(a.delay.value);
    for (const [x, n] of [[lo, 'basse'], [hi, 'haute'], [hy, 'd’hystérésis']]) {
      if (x !== null && (!isFinite(x) || x < 0 || x > 10000)) return { message: 'Valeur ' + n + ' : de 0 à 10 000 L.', section: 'alarms' };
    }
    if (lo !== null && hi !== null && lo >= hi) return { message: 'L’alarme basse doit être sous l’alarme haute.', section: 'alarms' };
    if ((lo !== null || hi !== null) && hy === null) return { message: 'Une alarme demande une hystérésis (0 accepté).', section: 'alarms' };
    if (!isFinite(dl) || dl < 0 || dl > 3600) return { message: 'Délai : 0 à 3600 s.', section: 'alarms' };
    Object.assign(v, { low_l: lo, high_l: hi, hysteresis_l: hy, alarm_delay_s: Math.round(dl) });
    if (ctx.id === 'solution') v.low_blocks_dosing = a.blocks.checked;
    const r = await saveConfig('tanks', { [ctx.id]: v }, 'Cuve enregistrée');
    if (!r.ok) return { message: r.unknown ? 'Réponse perdue : rouvrez le panneau pour voir ce qui a été enregistré.' : (r.reason || 'Non enregistré.') };
    return { ok: true };
  }

  // ---- Étalonner une cuve ------------------------------------------------------
  // Deux repères (bas et haut, pas forcément vide et plein) ou une table de
  // plusieurs points pour une cuve irrégulière. Chaque repère est une
  // distance capturée quand la lecture est stable, ou saisie à la main, avec
  // les litres connus à ce moment. Rien n'est « réussi » sans ces mesures ;
  // Annuler laisse l'étalonnage précédent intact.
  function openTankCalibration(id) {
    const cfg = tankCfg(id);
    if (!cfg) return;
    if (cfg.source === 'manual') { openTankConfig(id, 'tank'); return; }
    const old = cfg.calibration || {};
    const reuse = old.kind !== 'none' && old.source === cfg.source;
    const ctx = { id, cfg, kind: reuse ? old.kind : 'two_point', points: reuse ? old.points.map((p) => ({ distance_mm: p.distance_mm, volume_l: p.volume_l, captured: !!p.captured })) : [] };
    if (ctx.kind === 'two_point' && ctx.points.length !== 2) ctx.points = [{ distance_mm: null, volume_l: null, captured: false }, { distance_mm: null, volume_l: null, captured: false }];
    openPanel({
      title: 'Étalonner — ' + cfg.name, sub: TANK_SOURCES[cfg.source] + ' · distance capteur → surface du liquide',
      ctx, tabs: [{ id: 'cal', label: 'Étalonnage', build: buildTankCalTab, refresh: refreshTankCalTab },
        helpTab([
          ['Repères', 'Pour chaque repère : attendez « stable », Capturer (ou saisissez une distance mesurée au mètre), puis les litres connus à ce niveau — 0 L seulement si la cuve est réellement vide.'],
          ['Combien de repères', 'Deux niveaux connus suffisent pour une cuve droite : inutile de la vider ou de la remplir. Une cuve irrégulière (conique, à épaulement) demande une table de 3 à 8 repères, répartis sur la hauteur utile.'],
          ['Plage étalonnée', 'Hors des repères, le volume est EXTRAPOLÉ : il est affiché, jamais utilisé pour doser.'],
          ['Enregistrer', 'Enregistrer remplace l’étalonnage ; Annuler garde l’ancien. Changer de capteur, ou le déplacer, l’invalide ; renommer la cuve, non.'],
        ])],
      status: (c) => { const e = tankCalProblem(c); return e ? { kind: 'warn', text: 'Incomplet' } : { kind: 'ok', text: 'Prêt à enregistrer' }; },
      onSave: async (c) => {
        const e = tankCalProblem(c);
        if (e) return { message: e };
        const pts = c.points.map((p) => ({ distance_mm: Math.round(p.distance_mm), volume_l: p.volume_l, captured: !!p.captured }));
        const r = await saveConfig('tanks', { [id]: { calibration: { kind: c.kind, points: pts } } }, 'Étalonnage enregistré');
        if (!r.ok) return { message: r.reason || 'Étalonnage refusé : l’ancien reste en vigueur.' };
        return { ok: true };
      },
    });
  }

  // La même règle que le contrôleur (hc_tank) : volumes croissants, distances
  // strictement décroissantes, 10 mm et 0,1 L d'écart au moins, dans la portée.
  function tankCalProblem(ctx) {
    const pts = ctx.points.filter((p) => isNum(p.distance_mm) || isNum(p.volume_l));
    if (pts.length < 2) return 'Deux repères au moins : une distance ET des litres pour chacun.';
    if (pts.some((p) => !isNum(p.distance_mm) || !isNum(p.volume_l))) return 'Chaque repère demande une distance ET des litres.';
    const range = ctx.cfg.source === 'vl53l0x' ? [30, 2000] : [20, 4000];
    const s = pts.slice().sort((a, b) => a.volume_l - b.volume_l);
    for (let i = 0; i < s.length; ++i) {
      if (s[i].distance_mm < range[0] || s[i].distance_mm > range[1]) return 'Distance hors de la portée du capteur (' + range[0] + '–' + range[1] + ' mm).';
      if (isNum(ctx.cfg.capacity_l) && s[i].volume_l > ctx.cfg.capacity_l) return 'Un repère dépasse la capacité de la cuve.';
      if (i === 0) continue;
      if (s[i].volume_l === s[i - 1].volume_l) return 'Deux repères ont le même volume.';
      if (s[i].distance_mm >= s[i - 1].distance_mm) return 'Repères inversés : plus la cuve est pleine, plus la distance doit être COURTE (capteur au-dessus).';
      if (s[i - 1].distance_mm - s[i].distance_mm < 10) return 'Repères trop proches (moins de 10 mm) : la pente serait décidée par le bruit.';
      if (s[i].volume_l - s[i - 1].volume_l < 0.1) return 'Repères trop proches (moins de 0,1 L).';
    }
    if (ctx.kind === 'two_point' && s.length !== 2) return 'Deux repères exactement pour ce mode.';
    if (s.length > 8) return 'Huit repères au plus.';
    return null;
  }

  function tankVolumeAt(points, d) {
    const s = points.filter((p) => isNum(p.distance_mm) && isNum(p.volume_l)).sort((a, b) => a.volume_l - b.volume_l);
    if (s.length < 2) return null;
    const lerp = (a, b) => a.volume_l + ((a.distance_mm - d) / (a.distance_mm - b.distance_mm)) * (b.volume_l - a.volume_l);
    if (d > s[0].distance_mm) return { v: Math.max(0, lerp(s[0], s[1])), extra: true };
    if (d < s[s.length - 1].distance_mm) return { v: lerp(s[s.length - 2], s[s.length - 1]), extra: true };
    let k = 1;
    while (k < s.length - 1 && d < s[k].distance_mm) ++k;
    return { v: lerp(s[k - 1], s[k]), extra: false };
  }

  function buildTankCalTab(sec, ctx) {
    const kind = h('select', {}, h('option', { value: 'two_point', text: 'Deux repères (cuve à section constante)' }),
                                 h('option', { value: 'table', text: 'Table de plusieurs points (cuve irrégulière)' }));
    kind.value = ctx.kind;
    const big = h('div', { class: 'live-big' });
    const sub = h('div', { class: 'small faint live-sub' });
    const rows = h('div', { class: 'cal-rows' });
    const addBtn = h('button', { class: 'small', type: 'button' }, 'Ajouter un repère');
    const pagerHost = h('span', { class: 'pager-host' });
    const CAL_PAGE = 4;
    ctx.calPage = ctx.calPage | 0;
    const preview = h('div', { class: 'cal-preview' });
    const problem = h('div', { class: 'small warn-text', role: 'alert' });
    kind.addEventListener('change', () => {
      ctx.kind = kind.value;
      if (ctx.kind === 'two_point') ctx.points = ctx.points.slice(0, 2);
      while (ctx.points.length < 2) ctx.points.push({ distance_mm: null, volume_l: null, captured: false });
      ctx.calPage = 0;
      drawRows();
    });
    addBtn.addEventListener('click', () => {
      if (ctx.points.length >= 8) return;
      ctx.points.push({ distance_mm: null, volume_l: null, captured: false });
      ctx.calPage = Math.floor((ctx.points.length - 1) / CAL_PAGE);   // la page du nouveau repère
      drawRows();
      const last = rows.querySelector('.cal-row:last-child input');
      if (last) last.focus();
    });
    // Quatre repères par page : la fenêtre ne grandit pas avec la table.
    const drawRows = () => {
      addBtn.hidden = ctx.kind !== 'table' || ctx.points.length >= 8;
      const pages = Math.max(1, Math.ceil(ctx.points.length / CAL_PAGE));
      ctx.calPage = Math.min(Math.max(0, ctx.calPage), pages - 1);
      const first = ctx.calPage * CAL_PAGE;
      fill(pagerHost, pager(ctx.points.length, CAL_PAGE, ctx.calPage, (pg) => { ctx.calPage = pg; drawRows(); }));
      fill(rows, ctx.points.slice(first, first + CAL_PAGE).map((p, k) => {
        const i = first + k;
        const dist = numField(p.distance_mm, { placeholder: 'mm', inputmode: 'numeric', 'aria-label': 'Distance du repère ' + (i + 1) + ' en mm' });
        const litres = numField(p.volume_l, { placeholder: 'L', 'aria-label': 'Volume du repère ' + (i + 1) + ' en litres' });
        const cap = h('button', { class: 'small capture', type: 'button' }, 'Capturer');
        const tag = h('span', { class: 'small faint', text: p.captured ? 'capturé' : (isNum(p.distance_mm) ? 'saisi' : '') });
        dist.addEventListener('input', () => { p.distance_mm = optNum(dist); p.captured = false; tag.textContent = isNum(p.distance_mm) ? 'saisi' : ''; drawPreview(); });
        litres.addEventListener('input', () => { p.volume_l = optNum(litres); drawPreview(); });
        cap.addEventListener('click', () => {
          const t = tankLive(ctx.id);
          if (!t || !t.stable || !isNum(t.filtered_mm)) return;
          p.distance_mm = t.filtered_mm;
          p.captured = true;
          dist.value = String(t.filtered_mm);
          tag.textContent = 'capturé (' + t.samples + ' mesures, écart ' + t.spread_mm + ' mm)';
          if (panelState) panelState.dirty = true;
          drawPreview();
          litres.focus();
        });
        const label = ctx.kind === 'two_point' ? (i === 0 ? 'Repère bas' : 'Repère haut') : 'Repère ' + (i + 1);
        const rm = ctx.kind === 'table' && ctx.points.length > 2
          ? h('button', { class: 'small quiet', type: 'button', 'aria-label': 'Retirer ' + label, onclick: () => { ctx.points.splice(i, 1); drawRows(); } }, '✕') : null;
        return h('div', { class: 'cal-row' }, h('span', { class: 'what', text: label }), dist, cap, litres, h('span', { text: 'L' }), tag, rm);
      }));
      refreshTankCalTab(sec, ctx);
      drawPreview();
    };
    const drawPreview = () => {
      const err = tankCalProblem(ctx);
      problem.textContent = err || '';
      const pts = ctx.points.filter((p) => isNum(p.distance_mm) && isNum(p.volume_l));
      const t = tankLive(ctx.id);
      fill(preview);
      if (pts.length < 2) { preview.append(h('div', { class: 'small faint', text: 'La courbe apparaît avec deux repères complets.' })); return; }
      // Courbe litres (vertical) en fonction de la distance (horizontal).
      const W = 320, H = 160, P = 30;
      const ds = pts.map((p) => p.distance_mm).concat(isNum(t && t.filtered_mm) ? [t.filtered_mm] : []);
      const vs = pts.map((p) => p.volume_l);
      const d0 = Math.min.apply(null, ds), d1 = Math.max.apply(null, ds);
      const v1 = Math.max.apply(null, vs.concat(isNum(ctx.cfg.capacity_l) ? [ctx.cfg.capacity_l] : [])) || 1;
      const x = (d) => P + ((d - d0) / Math.max(1, d1 - d0)) * (W - 2 * P);
      const y = (v) => H - P + 4 - (Math.max(0, v) / v1) * (H - 2 * P);
      const ns = 'http://www.w3.org/2000/svg';
      const svg = document.createElementNS(ns, 'svg');
      svg.setAttribute('viewBox', '0 0 ' + W + ' ' + H);
      svg.setAttribute('class', 'cal-svg');
      svg.setAttribute('role', 'img');
      svg.setAttribute('aria-label', 'Courbe d’étalonnage');
      const el = (tag, attrs) => { const n = document.createElementNS(ns, tag); for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, v); svg.append(n); return n; };
      el('line', { x1: P, y1: H - P + 4, x2: W - P, y2: H - P + 4, class: 'axis' });
      el('line', { x1: P, y1: P - 6, x2: P, y2: H - P + 4, class: 'axis' });
      const sorted = pts.slice().sort((a, b) => a.distance_mm - b.distance_mm);
      el('polyline', { points: sorted.map((p) => x(p.distance_mm) + ',' + y(p.volume_l)).join(' '), class: 'curve' });
      for (const p of sorted) el('circle', { cx: x(p.distance_mm), cy: y(p.volume_l), r: 3.5, class: p.captured ? 'pt cap' : 'pt' });
      const txt = (tx, ty, s, cls) => { const n = el('text', { x: tx, y: ty, class: cls || 'lbl' }); n.textContent = s; };
      txt(P, H - 6, d0 + ' mm');
      txt(W - P - 40, H - 6, d1 + ' mm');
      txt(2, P - 8, fmt(v1, 0) + ' L');
      let line = 'Plage étalonnée : ' + sorted[0].distance_mm + '–' + sorted[sorted.length - 1].distance_mm + ' mm ('
        + fmt(Math.min.apply(null, vs), 1) + '–' + fmt(Math.max.apply(null, vs), 1) + ' L).';
      if (t && isNum(t.filtered_mm)) {
        const r = tankVolumeAt(ctx.points, t.filtered_mm);
        if (r) {
          el('line', { x1: x(t.filtered_mm), y1: P - 6, x2: x(t.filtered_mm), y2: H - P + 4, class: 'now' });
          line += ' Lecture actuelle ' + t.filtered_mm + ' mm → ' + fmt(r.v, 1) + ' L' + (r.extra ? ' (EXTRAPOLÉ : hors des repères, jamais utilisé pour doser)' : '') + '.';
        }
      }
      preview.append(svg, h('div', { class: 'small', text: line }));
    };
    ctx.calUi = { big, sub, rows, drawPreview };
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: '1. Lecture du capteur' }), big, sub,
        h('h3', { text: '2–3. Repères' }),
        fieldOf('Méthode', kind, null),
        h('div', { class: 'small faint', text: 'Attendez « stable », Capturer, puis les litres connus à ce niveau (détails : Aide).' }),
        rows, h('div', { class: 'act-line' }, addBtn, pagerHost)),
      h('div', { class: 'col' },
        h('h3', { text: '4. Aperçu' }), preview, problem,
        h('div', { class: 'small faint', text: '5. Enregistrer remplace l’étalonnage ; Annuler garde l’ancien.' }))));
    drawRows();
  }

  function refreshTankCalTab(sec, ctx) {
    const u = ctx.calUi;
    if (!u) return;
    const t = tankLive(ctx.id) || {};
    u.big.textContent = isNum(t.filtered_mm) ? t.filtered_mm + ' mm' : '— mm';
    u.big.className = 'live-big ' + (t.stable ? 'ok' : 'warn');
    u.sub.textContent = (isNum(t.raw_mm) ? 'brut ' + t.raw_mm + ' mm' + (t.raw_valid ? '' : ' (invalide)') : 'aucune lecture')
      + ' · ' + (t.samples | 0) + '/' + (t.window | 0) + ' mesures · écart ' + (isNum(t.spread_mm) ? t.spread_mm + ' mm' : '—')
      + ' · ' + (t.stable ? 'stable' : 'pas encore stable') + (t.error ? ' · ' + T('tankerr', t.error) : '');
    for (const b of $$('.capture', u.rows)) {
      b.disabled = !t.stable;
      b.title = t.stable ? 'Prendre la médiane actuelle' : 'Attendez une lecture stable (ou saisissez la distance)';
    }
    if (u.lastSeq !== t.filtered_mm) { u.lastSeq = t.filtered_mm; u.drawPreview(); }
  }

  // La circulation (GPIO25) se commande indépendamment de la session.
  function renderCirculationCard(c) {
    const pill = $('#circulation-pill');
    pill.className = 'pill ' + (c.commanded_on ? 'ok' : '');
    pill.textContent = c.commanded_on ? 'ON' : 'OFF';
    $('#circulation-info').textContent = c.selected_on ? 'demandée' : 'arrêtée';
    const host = $('#circulation-actions');
    if (host.dataset.wired !== '1') {
      host.dataset.wired = '1';
      fill(host,
        h('button', { class: 'small circ-on', type: 'button', onclick: () => setCirculation(true) }, 'Circulation ON'),
        h('button', { class: 'small circ-off', type: 'button', onclick: () => setCirculation(false) }, 'Circulation OFF'));
      $('#btn-circ-settings').addEventListener('click', () => openLoopPanel('safety', '#loop-circ'));
    }
    const legacy = (cfgObj('schedule') || {}).legacy_circulation;
    const pending = !!(legacy && legacy.on && legacy.off);
    const legacyNote = $('#circulation-legacy');
    legacyNote.hidden = !pending;
    legacyNote.textContent = pending
      ? 'L’ancienne programmation (' + legacy.on + ' → ' + legacy.off + ') n’existe plus : la sortie reste à l’arrêt jusqu’à votre choix, ON ou OFF.'
      : '';
    host.querySelector('.circ-on').classList.toggle('active-toggle', !pending && !!c.selected_on);
    host.querySelector('.circ-off').classList.toggle('active-toggle', !pending && !c.selected_on);
    host.querySelector('.circ-on').setAttribute('aria-pressed', String(!pending && !!c.selected_on));
    host.querySelector('.circ-off').setAttribute('aria-pressed', String(!pending && !c.selected_on));
    const inst = cfgObj('installation') || {};
    $('#circulation-note').textContent =
      (c.selected_on && !c.commanded_on ? 'Maintenue à l’arrêt : ' + T('circulation', c.reason) + '. ' : '')
      + (inst.circulation_required ? 'Le dosage automatique l’exige.' : 'Le dosage automatique ne l’exige pas.');
  }

  function openMigrationDetails() {
    const items = state.migrationItems || [];
    openOverlay('Configuration reprise', (body) => {
      add(body, h('ul', { class: 'small migration-list', id: 'migration-body' },
        items.map((x) => h('li', { class: x.warn ? 'warn-text' : '', text: x.text }))));
    }, null);
  }

  // Ce que le premier démarrage sur la configuration d'une version précédente
  // a repris, converti ou laissé à saisir. Rien n'est présenté comme repris
  // s'il ne l'a pas été ; un reste à saisir le dit, avec l'ancienne valeur.
  function renderMigration() {
    const m = state.config && state.config.migration;
    const card = $('#card-migration');
    if (!card) return;
    card.hidden = !m;
    if (!m) return;
    const items = [];
    const li = (text, warn) => h('li', { class: warn ? 'warn-text' : '', text });
    // Une configuration déjà écrite pour le capteur PHEC n'a rien d'analogique
    // à reprendre : seules les lignes qui la concernent sont montrées.
    const analog = m.before_phec !== false;
    items.push(li('Format de configuration ' + (m.from_config_format || '—') + ' → ' + m.to_config_format +
      (m.from_ledger_format ? ', journal de dosage format ' + m.from_ledger_format : '') + '.'));
    const w = m.sensor_wiring;
    if (w && w.result === 'installed_converter') {
      items.push(li('Câblage du capteur PHEC : l’ancien réglage (' + T('xcvr', w.from.transceiver).toLowerCase() + ', TX GPIO' +
        w.from.tx_pin + ' / RX GPIO' + w.from.rx_pin + ') est remplacé par le convertisseur installé : ' +
        T('xcvr', w.to.transceiver).toLowerCase() + ', TX GPIO' + w.to.tx_pin + ' / RX GPIO' + w.to.rx_pin +
        '. Une réponse valide du capteur confirmera le sens (Capteur PHEC › Communication).'));
    } else if (w && w.result === 'kept_confirmed_wiring') {
      items.push(li('Câblage du capteur PHEC confirmé auparavant, conservé tel quel : ' + T('xcvr', w.from.transceiver).toLowerCase() +
        ', TX GPIO' + w.from.tx_pin + ' / RX GPIO' + w.from.rx_pin + '. Il diffère du convertisseur installé : vérifiez-le.', true));
    }
    if (analog || m.session_ended) {
      items.push(li(m.session_ended
        ? 'La session en cours a été terminée : ses mesures venaient des anciennes entrées analogiques. Sa comptabilité est conservée.'
        : 'Aucune session n’était en cours.'));
    }
    if (m.reservoir_to_solution_tank) {
      items.push(li('Réservoir : le volume enregistré' + (isNum(m.reservoir_l) ? ' (' + fmt(m.reservoir_l, 1) + ' L)' : '')
        + ' est devenu celui de la cuve « Solution nutritive » (source manuelle). La réserve d’eau commence sans volume saisi.'));
    }
    if (Array.isArray(m.mixing_wait_defaulted) && m.mixing_wait_defaulted.length) {
      items.push(li('Temps de mélange après dose : aucune valeur n’était réglée pour ' + m.mixing_wait_defaulted.map(pumpNo).join(', ')
        + ' ; la valeur de mise en service proposée, ' + fmt((m.mixing_wait_default_s || 300) / 60, 0) + ' min, a été posée. Vérifiez-la (Nutriments › Boucle de contrôle).', true));
    }
    if (m.reservoir === 'from_active_session') {
      items.push(li('Volume du réservoir repris de la session active : ' + fmt(m.reservoir_l, 1) + ' L.'));
    } else if (m.reservoir === 'unknown_enter_it') {
      items.push(li('Volume du réservoir inconnu (la version précédente ne le gardait que dans une session) : à saisir sur la carte Solution nutritive.', true));
    }
    for (const [k, name] of [['ph_up', 'pH+'], ['ph_down', 'pH−']]) {
      const p = m[k] || {};
      if (p.result === 'converted_per_litre') {
        items.push(li(name + ' : ' + fmt(p.legacy_ml_per_correction, 3) + ' mL par correction converti en ' +
          fmt(p.ml_per_l, 3) + ' mL/L avec ce volume (même dose qu’avant).'));
      } else if (p.result === 'retained_enter_per_litre') {
        items.push(li(name + ' : l’ancienne dose (' + fmt(p.legacy_ml_per_correction, 3) + ' mL par correction) ne peut pas être ' +
          'convertie en mL/L sans volume de réservoir. Elle est gardée pour référence ; saisissez la dose par litre dans ' +
          'Nutriments › Boucle de contrôle › Correction pH.', true));
      }
    }
    if (m.circulation) {
      items.push(li('Circulation : l’ancienne programmation (' + m.circulation.legacy_on + ' → ' + m.circulation.legacy_off +
        ') n’existe plus. Sortie à l’arrêt jusqu’à votre choix sur la carte Circulation.', true));
    }
    if (m.post_dose_waits_restored) {
      items.push(li(m.post_dose_waits_restored + ' attente(s) après dose encore due(s) reprise(s) du journal.'));
    }
    if (m.pump_rates_from_legacy) {
      items.push(li('Débits des pompes repris tels qu’enregistrés (valeurs reconstituées, pas une mesure).'));
    }
    if (analog) {
      items.push(li('Étalonnage analogique archivé, en lecture seule, jamais utilisé. Le capteur PHEC doit être mis en service ' +
        '(câblage et électrode) avant tout dosage.'));
    }
    const warn = items.filter((x) => x.classList.contains('warn-text')).length;
    $('#migration-summary').textContent = 'Configuration reprise d’une version précédente : ' + items.length + ' point'
      + (items.length > 1 ? 's' : '') + (warn ? ', dont ' + warn + ' à revoir' : '') + '.';
    state.migrationItems = items.map((x) => ({ text: x.textContent, warn: x.classList.contains('warn-text') }));
  }

  // La recette sélectionnée est celle de la PROCHAINE session. Le bandeau
  // continue d'annoncer celle que la session en cours suit réellement.
  function selectedRecipe() {
    const book = cfgObj('recipe');
    if (!book || !Array.isArray(book.recipes) || !book.recipes.length) return null;
    const i = book.selected | 0;
    return book.recipes[i] || book.recipes[0];
  }

  async function selectRecipe(index) {
    const r = await saveConfig('recipe', { selected: index }, 'Recette sélectionnée');
    if (!r.ok) { toast(r.reason || 'Échec de la sélection', true); return false; }
    return true;
  }

  // L'âge d'une session à confirmer, sous les cartes du Réservoir.
  function wireReservoir() {
    $('#btn-session-age').addEventListener('click', openSessionAge);
    $('#btn-migration').addEventListener('click', openMigrationDetails);
  }

  // =======================================================================
  //  Les réglages d'une boucle, depuis sa carte de lecture
  // =======================================================================
  // Ce que le contrôleur applique réellement avant de corriger CETTE boucle,
  // en lecture seule et sans répéter l'autre. Les durées viennent de la
  // configuration, jamais d'un exemple.
  function triggerNote(kind) {
    const d = live();
    const c = (d && d.control) || {};
    const loop = loopOf(kind) || {};
    if (!loop.enabled) return 'Boucle non sélectionnée : rien n’est corrigé.';
    if (kind === 'ph') {
      return isNum(c.ph_persistence_s)
        ? 'Une correction est décidée après ' + durText(c.ph_persistence_s) + ' hors plage, puis l’attente réglée pour la bouteille doit être écoulée.'
        : 'Durée de déclenchement non configurée.';
    }
    if (!isNum(c.ec_persistence_s)) return 'Durée de déclenchement non configurée.';
    // Le seuil réel est la borne basse de la bande, pas la consigne, quand une
    // zone morte les sépare.
    const th = isNum(loop.band_low) && isNum(loop.target) && loop.band_low !== loop.target
      ? ' (' + fmt(loop.band_low, 3) + ' mS/cm)' : '';
    return 'Un apport est décidé après ' + durText(c.ec_persistence_s) + ' sous le seuil' + th
      + ', puis l’attente réglée pour la bouteille doit être écoulée.';
  }

  // La plage pH et son explication de déclenchement, ouvertes par l'engrenage
  // de la carte pH. Les quantités par pompe restent dans les bouteilles.
  function openPhSettings() {
    const profile = cfgObj('profile') || {};
    openOverlay('Boucle pH', (body) => {
      const lo = h('input', { type: 'number', step: '0.01', min: '0', max: '14', inputmode: 'decimal',
                              value: isNum(profile.ph_min) ? String(profile.ph_min) : '' });
      const hi = h('input', { type: 'number', step: '0.01', min: '0', max: '14', inputmode: 'decimal',
                              value: isNum(profile.ph_max) ? String(profile.ph_max) : '' });
      add(body, h('div', { class: 'panel-cols' },
        h('div', { class: 'col' },
          h('h3', { text: 'Plage pH' }),
          h('div', { class: 'form-grid' },
            h('div', { class: 'field' }, h('label', { text: 'pH minimum' }), lo),
            h('div', { class: 'field' }, h('label', { text: 'pH maximum' }), hi)),
          h('div', { class: 'readonly-line', text: 'À l’intérieur de la plage, rien n’est demandé. Aucune correction ne vise le milieu.' })),
        h('div', { class: 'col' },
          h('h3', { text: 'Déclenchement' }),
          h('div', { class: 'small faint', text: triggerNote('ph') }),
          h('div', { class: 'small faint', style: 'margin-top:6px',
                     text: 'Dose par litre, attente et corrections par 24 h : Boucle de contrôle. Impulsions : réglages de la bouteille.' }),
          h('div', { class: 'row', style: 'margin-top:10px' },
            h('button', { class: 'small cog-btn', type: 'button', onclick: () => gotoLoopPanel('ph') },
              h('span', { class: 'cog', 'aria-hidden': 'true', text: '⚙' }), h('span', { text: 'Correction pH…' }))))));
      body._fields = { lo, hi };
    }, async () => {
      const f = $('#overlay-body')._fields;
      const a = parseNum(f.lo.value);
      const b = parseNum(f.hi.value);
      if (!isFinite(a) || !isFinite(b)) { overlayError('Entrez les deux bornes.'); return false; }
      if (a >= b) { overlayError('Le minimum doit être inférieur au maximum.'); return false; }
      const r = await saveConfig('profile', { ph_min: a, ph_max: b }, 'Plage pH enregistrée');
      if (!r.ok) { overlayError(r.reason || 'Échec de l’enregistrement.'); return false; }
      return true;
    });
  }

  // La recette, son éditeur et l'explication de déclenchement EC, ouverts par
  // l'engrenage de la carte EC. Les cinq recettes et leurs phases restent
  // exactement ce qu'elles étaient : elles ont seulement changé de porte.
  function openEcSettings() {
    openOverlay('Boucle EC', (body) => {
      const book = cfgObj('recipe') || {};
      const inst = cfgObj('installation') || {};
      const list = book.recipes || [];
      const full = list.length >= (book.max | 0);
      const sel = h('select', { 'aria-label': 'Recette de la prochaine session' },
        ...list.map((r, i) => h('option', { value: String(i), text: r.name || ('Recette ' + (i + 1)) })));
      sel.value = String(book.selected | 0);
      sel.addEventListener('change', async () => {
        const r = await selectRecipe(Number(sel.value));
        if (r !== false) { closeOverlay(true); setTimeout(openEcSettings, 60); }
      });
      const chosen = list[book.selected | 0] || list[0] || {};
      const phases = chosen.phases || [];
      add(body, h('div', { class: 'panel-cols' }, h('div', { class: 'col' },
        h('h3', { text: 'Recette' }),
        h('div', { class: 'field' },
          h('label', { text: 'Recette · prochaine session' }),
          h('div', { class: 'row pick' }, sel,
            h('button', {
              class: 'small', type: 'button', disabled: full, title: 'Nouvelle recette',
              onclick: () => { closeOverlay(true); setTimeout(() => openRecipeEditor(true), 60); },
            }, 'Nouvelle…')),
          full ? h('div', { class: 'small faint', text: (book.max | 0) + ' recettes maximum' }) : null),
        h('dl', { class: 'kv', style: 'margin-top:10px' },
          h('dt', { text: 'Phases' }), h('dd', { text: phases.length + ' · ' + ((chosen.total_days) | 0) + ' j' }),
          h('dt', { text: 'Ratio A:B' }), h('dd', { text: ((chosen.ratio_a) | 0) + ':' + ((chosen.ratio_b) | 0) }),
          h('dt', { text: 'Dose A+B' }),
          h('dd', { text: isNum(inst.ec_dose_ml_per_l)
            ? fmt(inst.ec_dose_ml_per_l, 3) + ' mL/L · Boucle de contrôle'
            : 'À définir : Boucle de contrôle' })),
        h('div', { class: 'row', style: 'margin-top:10px' },
          h('button', {
            class: 'small', type: 'button',
            onclick: () => { closeOverlay(true); setTimeout(() => openRecipeEditor(false), 60); },
          }, 'Modifier cette recette…'))),
        h('div', { class: 'col' },
          h('h3', { text: 'Déclenchement' }),
          h('div', { class: 'small faint', text: triggerNote('ec') }),
          h('div', { class: 'small faint', style: 'margin-top:6px',
                     text: 'Une session déjà lancée garde la recette avec laquelle elle est partie.' }),
          h('div', { class: 'row', style: 'margin-top:10px' },
            h('button', { class: 'small cog-btn', type: 'button', onclick: () => gotoLoopPanel('ec') },
              h('span', { class: 'cog', 'aria-hidden': 'true', text: '⚙' }), h('span', { text: 'Nutriments A+B…' }))))));
    }, null, { saveLabel: 'Fermer' });
  }

  // Le nœud ne peut pas connaître la durée d'une coupure : il demande l'âge
  // plutôt que d'en fabriquer un, et la réponse devient une vraie date de
  // début. Le changement de phase ne s'applique qu'aux événements suivants.
  function openSessionAge() {
    const d = live();
    const phase = (d && d.control && d.control.recipe_phase) || {};
    openOverlay('Âge de la session', (body) => {
      const days = h('input', { type: 'number', min: '0', max: '3650', step: '1', inputmode: 'numeric' });
      add(body,
        h('div', { class: 'field' }, h('label', { text: 'Jours écoulés depuis le début' }), days),
        h('div', { class: 'readonly-line', text: 'La phase suivra de cet âge. Une correction A/B déjà engagée n’est pas modifiée.' }),
        !isNum((d && d.time && d.time.utc_ms))
          ? h('div', { class: 'err small', text: 'Réglez d’abord l’heure du nœud (Connectivité).' })
          : null);
      body._fields = { days };
      setTimeout(() => days.focus(), 0);
    }, async () => {
      const f = $('#overlay-body')._fields;
      const v = parseNum(f.days.value);
      if (!isFinite(v) || v < 0 || v > 3650 || v !== Math.round(v)) {
        overlayError('Un nombre entier de jours, de 0 à 3650.');
        return false;
      }
      const r = await operate('/api/batch', { action: 'set_age', age_days: v }, 'Âge enregistré');
      if (!r.ok) { overlayError(r.reason || 'Échec de l’enregistrement.'); return false; }
      return true;
    });
  }

  // Départ : une nouvelle session, phase 1, temps écoulé à zéro, avec la
  // recette et les boucles choisies à cet instant. Un deuxième clic pendant
  // qu'une session tourne ne crée rien et ne relance rien.
  async function startSession() {
    const c = sensor.doc && sensor.doc.calibration;
    if (c && c.active) {
      toast('Terminez ou annulez l’étalonnage du capteur avant le départ', true);
      return;
    }
    // Après un redémarrage, le nœud refuse Départ tant que l'opérateur n'a pas
    // décidé du sort de la session : la question est posée ici, au lieu d'un
    // refus sans issue.
    if (recoveryPending()) return openRecovery();
    const r = await operate('/api/control', { action: 'start' }, 'Session lancée');
    if (!r.ok && r.data && r.data.message && r.data.code === 'sensor_not_ready') toast(r.reason + ' — ' + r.data.message, true);
  }

  // Arrêter : les pompes s'arrêtent, la part B engagée est annulée, la session
  // se termine et la phase 1 est préparée pour le prochain Départ.
  async function stopSession() {
    await operate('/api/control', { action: 'stop' }, 'Session arrêtée');
  }

  // =========================================================================
  //  Reprise après un redémarrage, et doses à vérifier
  // =========================================================================
  // Le registre du nœud garde huit actions (kLedgerRing, hc_ledger.h). Une
  // action dont la quantité réelle est inconnue n'est jamais effacée d'elle-
  // même : à huit, toute nouvelle dose est refusée (dose_ledger_capacity).
  const DOSE_REGISTER_SIZE = 8;

  function uncertainDoses() {
    const d = live();
    return (d && d.control && d.control.uncertain_actions) || [];
  }

  function recoveryPending() {
    const d = live();
    return !!(d && d.batch && d.batch.active && d.control && d.control.phase === 'recovery_hold');
  }

  function renderDoseReviewLine() {
    const n = uncertainDoses().length;
    $('#dose-review-line').hidden = n === 0;
    if (n) {
      $('#dose-review-summary').textContent = (n === 1 ? 'Une dose à vérifier' : n + ' doses à vérifier') +
        ' : leur quantité réelle est inconnue. À ' + DOSE_REGISTER_SIZE + ', toute nouvelle dose est refusée.';
    }
  }

  // Deux issues, et aucune ne démarre une pompe. « Continuer » garde la
  // session, sa phase et ses plafonds ; Départ reste un geste à part.
  function openRecovery() {
    const d = live();
    if (!recoveryPending()) return;
    const c = d.control;
    const phase = c.recipe_phase || {};
    const ecOn = !!(loopOf('ec') || {}).enabled;
    const n = uncertainDoses().length;
    openOverlay('Reprendre la session', (body) => {
      const kv = (k, v) => [h('dt', { text: k }), h('dd', { text: v })];
      add(body,
        h('p', { class: 'small', text: 'La machine a redémarré pendant cette session, par exemple après une coupure de courant. Les pompes doseuses sont à l’arrêt et aucune dose n’a été refaite.' }),
        h('dl', { class: 'kv' },
          kv('Recette', ecOn ? (phase.name || '—') : 'pH seul'),
          ecOn ? kv('Phase', phase.unknown ? 'à confirmer' : String((phase.index | 0) + 1) + ' sur ' + (phase.count | 0)) : null,
          kv('Âge de la session', isNum(d.batch.elapsed_s) ? elapsedText(d.batch.elapsed_s) : 'inconnu'),
          kv('Doses à vérifier', String(n))),
        ecOn && phase.unknown
          ? h('div', { class: 'notice warn small', text: 'L’heure ou l’âge de la session est inconnu : la boucle EC attendra. Réglez l’heure dans Connectivité › Horloge.' })
          : null,
        n ? h('div', { class: 'row' },
          h('span', { class: 'small grow', text: 'Une pompe tournait peut-être au moment de la coupure : vérifiez aussi le contenu du flacon.' }),
          h('button', { class: 'small', type: 'button', id: 'recovery-review', onclick: () => openDoseReview() }, 'Vérifier les doses…')) : null,
        h('p', { class: 'small', text: '« Continuer » conserve la session, sa phase et ses plafonds, sans démarrer de pompe : appuyez ensuite sur Départ.' }),
        h('div', { class: 'row' },
          h('span', { class: 'small grow', text: 'Terminer la session : le prochain Départ recommencera à la phase 1.' }),
          h('button', { class: 'danger small', type: 'button', id: 'recovery-end', onclick: endAfterRecovery }, 'Terminer la session…')));
    }, async () => {
      const r = await operate('/api/control', { action: 'recovery_decision', decision: 'continue' },
                              'Session conservée : appuyez sur Départ pour reprendre');
      if (!r.ok) { overlayError(r.reason); return false; }
      return true;
    }, { saveLabel: 'Continuer la session', focus: '#recovery-review' });
  }

  async function endAfterRecovery() {
    const ok = await confirmDialog('Terminer la session',
      'La session et l’avancement de sa recette sont perdus. Réglages, flacons et plafonds sont conservés.', 'Terminer');
    if (!ok) return;
    const r = await operate('/api/control', { action: 'recovery_decision', decision: 'end_session' }, 'Session terminée');
    if (r.ok) closeOverlay();
    else overlayError(r.reason);
  }

  // Un amorçage ou une mesure de débit finit dans un récipient : rien n'est
  // entré dans le réservoir et aucun plafond n'est concerné.
  const intoVessel = (u) => u.kind === 'flow_calibration' || u.kind === 'test_pulse';

  // La valeur proposée : au prorata du temps de marche quand il est connu, la
  // quantité demandée entière sinon (le nœud la retient déjà par prudence).
  function proposedMl(u) {
    const asked = u.requested_ml;
    if (!isNum(asked)) return 0;
    if (!isNum(u.elapsed_on_ms) || !isNum(u.commanded_ms) || u.commanded_ms <= 0) return asked;
    return Math.min(asked, Math.round(asked * Math.min(1, u.elapsed_on_ms / u.commanded_ms) * 10) / 10);
  }

  function openDoseReview() {
    const list = uncertainDoses();
    openOverlay('Doses à vérifier', (body) => {
      add(body, h('p', { class: 'small', text: 'La machine ne sait pas combien ces actions ont réellement versé. Pour une dose, elle compte la quantité entière dans les plafonds jusqu’à votre vérification. Corriger ici ne change pas le contenu estimé du flacon (Nutriments › Remplir…).' }));
      if (!list.length) {
        add(body, h('p', { class: 'small', id: 'dose-review-empty', text: 'Aucune dose à vérifier.' }));
        return;
      }
      add(body, h('div', { class: 'maint-list dose-review', id: 'dose-review-list' }, list.map(doseReviewRow)));
    }, list.length ? async () => {
      for (const row of $$('#dose-review-list .maint-item')) {
        if (!(await row._validate())) return false;
      }
      return true;
    } : null, { saveLabel: 'Tout valider' });
  }

  function doseReviewRow(u) {
    const bottles = (live() && live().inventory && live().inventory.bottles) || [];
    const b = bottles.find((x) => x.pump === u.actuator_instance);
    const vessel = intoVessel(u);
    const s = (ms) => fmt(ms / 1000, 1) + ' s';
    const ran = isNum(u.elapsed_on_ms)
      ? (isNum(u.commanded_ms) && u.elapsed_on_ms >= u.commanded_ms ? 'terminée en ' + s(u.elapsed_on_ms) + ', débit inconnu'
        : 'arrêtée après ' + s(u.elapsed_on_ms) + (isNum(u.commanded_ms) ? ' sur ' + s(u.commanded_ms) : ''))
      : 'coupée par un redémarrage, durée inconnue';
    const input = h('input', { type: 'text', inputmode: 'decimal', autocomplete: 'off', style: 'max-width:90px',
      value: fmt(proposedMl(u), 1), 'aria-label': 'Quantité réellement versée, en mL' });
    const btn = h('button', { class: 'small', type: 'button' }, 'Valider');
    const row = h('div', { class: 'maint-item', dataset: { action: u.action_id } },
      h('div', {}, h('strong', { text: (b ? bottleName(b) + ' · ' : '') + pumpNo(u.actuator_instance) + ' · ' + T('kind', u.kind) }),
        h('div', { class: 'small faint', text: (isNum(u.requested_ml) ? fmt(u.requested_ml, 1) + ' mL demandés · ' : '') + ran +
          (vessel ? ' · dans un récipient, sans effet sur les plafonds' : '') })),
      h('div', { class: 'row tight' }, vessel ? null : input, vessel ? null : h('span', { class: 'small', text: 'mL' }), btn));
    row._validate = async () => {
      const ml = vessel ? proposedMl(u) : numOf(input);
      if (!isFinite(ml) || ml < 0 || (isNum(u.requested_ml) && ml > u.requested_ml)) {
        overlayError('Entrez une quantité de 0 à ' + fmt(u.requested_ml, 1) + ' mL.');
        input.focus();
        return false;
      }
      overlayError('');
      btn.disabled = true;
      const r = await operate('/api/control', { action: 'reconcile', action_id: String(u.action_id), estimated_ml: ml }, 'Dose vérifiée');
      if (!r.ok) { btn.disabled = false; overlayError(r.reason); return false; }
      row.remove();
      // La révision de contrôle vient de changer : la suivante est relue avant
      // qu'une autre ligne puisse être envoyée.
      await pollOnce();
      return true;
    };
    const validateOne = async () => {
      if (await row._validate() && !$('#dose-review-list .maint-item')) closeOverlay();
    };
    btn.addEventListener('click', validateOne);
    // Entrée valide cette ligne seulement, jamais toute la liste.
    input.addEventListener('keydown', (ev) => {
      if (ev.key !== 'Enter') return;
      ev.preventDefault();
      ev.stopPropagation();
      validateOne();
    });
    return row;
  }

  // =========================================================================
  //  Fenêtre de configuration commune
  // =========================================================================
  // Toutes les fenêtres de configuration ont la MÊME taille à une taille de
  // fenêtre donnée (app.css, `.cfgwin`), dérivée de la fenêtre et non du
  // contenu : titre et fermeture, bande d'onglets, contenu, zone d'état, pied,
  // toujours aux mêmes places. Changer d'onglet, afficher une erreur ou un
  // chargement ne la redimensionne ni ne la déplace.
  //
  // Deux enveloppes partagent ce gabarit : #dlg-panel (onglets) et
  // #dlg-overlay (une vue). Ouvrir l'une depuis l'autre n'empile pas deux
  // fenêtres : la première s'efface, la seconde porte « Retour », et le
  // brouillon de la première est conservé. Une confirmation s'affiche DANS la
  // fenêtre ouverte, jamais dans une seconde fenêtre par-dessus.
  let overlayState = null;

  function openOverlay(title, buildBody, onSave, opts) {
    const dlg = $('#dlg-overlay');
    const panelDlg = $('#dlg-panel');
    if (dlg.open) closeOverlay(true);
    // Venue d'une fenêtre à onglets, directement ou par une vue qui vient
    // d'en remplacer une autre (closeOverlay(true)) : « Retour » y ramène.
    const fromPanel = !!panelState && (panelDlg.open || !!(overlayState && overlayState.returnPanel));
    if (fromPanel && panelDlg.open) {
      panelState.hiddenFocus = document.activeElement;
      panelDlg.close();   // effacée, pas fermée : panelState et son brouillon restent
    }
    $('#overlay-title').textContent = title;
    $('#overlay-sub').textContent = (opts && opts.sub) || '';
    // La bande d'onglets garde sa place : un onglet unique, précédé d'un
    // retour vers la fenêtre d'origine quand cette vue la remplace.
    fill(dlg.querySelector('.cfg-tabs'),
      fromPanel ? h('button', { type: 'button', class: 'cfg-back', onclick: () => $('#overlay-cancel').click() },
        '‹ ' + ($('#panel-title').textContent || 'Retour')) : null,
      h('span', { class: 'cfg-tab-static', text: (opts && opts.tab) || title }));
    $('#overlay-err').textContent = '';
    hideShellConfirm(dlg);
    const body = $('#overlay-body');
    fill(body);
    overlayState = { onSave, opener: fromPanel ? null : document.activeElement, returnPanel: fromPanel };
    buildBody(body);
    $('#overlay-save').hidden = !onSave;
    $('#overlay-save').textContent = (opts && opts.saveLabel) || 'Enregistrer';
    $('#overlay-cancel').textContent = fromPanel ? 'Retour' : (onSave ? 'Annuler' : 'Fermer');
    dlg.showModal();
    const first = body.querySelector((opts && opts.focus) || 'input:not([disabled]), select:not([disabled]), button:not([disabled])');
    if (first) first.focus();
  }

  // `switching` : une autre vue remplace celle-ci tout de suite ; la fenêtre
  // d'origine n'est pas réaffichée entre les deux.
  function closeOverlay(switching) {
    const dlg = $('#dlg-overlay');
    if (!dlg.open) return;
    const body = $('#overlay-body');
    if (body._paintTimer) { clearInterval(body._paintTimer); body._paintTimer = null; }
    if (dlg._confirm) dlg._confirm(false);
    dlg.close();
    const st = overlayState;
    overlayState = null;
    if (switching === true) {
      if (st && st.returnPanel) overlayState = { returnPanel: true };  // transmis à la vue suivante
      return;
    }
    if (st && st.returnPanel && panelState) {
      $('#dlg-panel').showModal();
      panelRefresh();
      const f = panelState.hiddenFocus;
      if (f && document.contains(f)) f.focus();
    } else if (st && st.opener && document.contains(st.opener)) {
      st.opener.focus();
    }
  }

  function overlayError(msg) { $('#overlay-err').textContent = msg || ''; }

  function wireOverlay() {
    $('#overlay-cancel').addEventListener('click', () => closeOverlay());
    $('#overlay-close').addEventListener('click', () => closeOverlay());
    $('#overlay-save').addEventListener('click', async () => {
      if (!overlayState || !overlayState.onSave) return closeOverlay();
      overlayError('');
      const btn = $('#overlay-save');
      btn.disabled = true;
      try {
        const ok = await overlayState.onSave();
        if (ok) closeOverlay();
      } finally {
        btn.disabled = false;
      }
    });
    $('#dlg-overlay').addEventListener('cancel', (ev) => {
      ev.preventDefault();
      const dlg = $('#dlg-overlay');
      if (dlg._confirm) dlg._confirm(false);
      else closeOverlay();
    });
    $('#dlg-overlay').addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter' && ev.target.tagName !== 'TEXTAREA' && ev.target.tagName !== 'BUTTON' &&
          !$('#dlg-overlay')._confirm && !$('#overlay-save').hidden) {
        ev.preventDefault();
        $('#overlay-save').click();
      }
    });
  }

  function hideShellConfirm(dlg) {
    const layer = dlg.querySelector('.cfg-confirm');
    if (layer) layer.hidden = true;
    dlg._confirm = null;
  }

  // Une confirmation dans la fenêtre ouverte : la même taille, le titre en
  // place, pas de seconde fenêtre. Échap répond « non ».
  function shellConfirm(dlg, title, text, okLabel) {
    return new Promise((resolve) => {
      const layer = dlg.querySelector('.cfg-confirm');
      const ok = layer.querySelector('.cfg-confirm-ok');
      const no = layer.querySelector('.cfg-confirm-cancel');
      layer.querySelector('.cfg-confirm-title').textContent = title;
      layer.querySelector('.cfg-confirm-text').textContent = text;
      ok.textContent = okLabel || 'Confirmer';
      const back = document.activeElement;
      const done = (v) => {
        layer.hidden = true;
        ok.onclick = null;
        no.onclick = null;
        dlg._confirm = null;
        if (back && document.contains(back) && !v) back.focus();
        resolve(v);
      };
      ok.onclick = () => done(true);
      no.onclick = () => done(false);
      dlg._confirm = done;
      layer.hidden = false;
      ok.focus();
    });
  }

  function confirmDialog(title, text, okLabel) {
    const open = [$('#dlg-panel'), $('#dlg-overlay')].find((d) => d.open);
    if (open) return shellConfirm(open, title, text, okLabel);
    return new Promise((resolve) => {
      const dlg = $('#dlg-confirm');
      $('#confirm-title').textContent = title;
      $('#confirm-text').textContent = text;
      const m = machine();
      $('#confirm-machine').textContent = live() ? 'Machine : ' + machineLabel() : '';
      $('#confirm-ok').textContent = okLabel || 'Confirmer';
      const done = (v) => {
        dlg.close();
        $('#confirm-ok').removeEventListener('click', yes);
        $('#confirm-cancel').removeEventListener('click', no);
        resolve(v);
      };
      const yes = () => done(true);
      const no = () => done(false);
      $('#confirm-ok').addEventListener('click', yes);
      $('#confirm-cancel').addEventListener('click', no);
      dlg.addEventListener('cancel', (ev) => { ev.preventDefault(); done(false); }, { once: true });
      dlg.showModal();
      $('#confirm-ok').focus();
    });
  }

  // =========================================================================
  //  Fenêtre à onglets (flacons, cuves, boucle, réseau, horloge…)
  // =========================================================================
  // Tous les onglets sont construits à l'ouverture : changer d'onglet ne perd
  // aucune saisie. Rien ne s'enregistre avant Enregistrer, et rien ne fait
  // tourner une pompe sauf un bouton qui le dit.
  let panelState = null;

  function openPanel(opts) {
    const dlg = $('#dlg-panel');
    if ($('#dlg-overlay').open) closeOverlay(true);
    overlayState = null;
    if (dlg.open) {
      if (panelState && panelState.opts.onClose) panelState.opts.onClose(panelState.ctx);
      panelState = null;
      dlg.close();
    }
    $('#panel-title').textContent = opts.title;
    $('#panel-sub').textContent = opts.sub || '';
    $('#panel-err').textContent = '';
    hideShellConfirm(dlg);
    const tabs = $('#panel-tabs');
    const body = $('#panel-body');
    fill(tabs);
    fill(body);
    panelState = { opts, ctx: opts.ctx || {}, sections: {}, current: null, dirty: false, opener: document.activeElement };
    for (const t of opts.tabs) {
      const btn = h('button', { type: 'button', role: 'tab', id: 'ptab-' + t.id, 'aria-controls': 'psec-' + t.id,
                                 'aria-selected': 'false', dataset: { tab: t.id } }, t.label);
      btn.addEventListener('click', () => panelShow(t.id));
      tabs.append(btn);
      const sec = h('section', { class: 'panel-sec', id: 'psec-' + t.id, role: 'tabpanel', 'aria-labelledby': 'ptab-' + t.id, hidden: true });
      body.append(sec);
      panelState.sections[t.id] = { def: t, el: sec };
      t.build(sec, panelState.ctx);
    }
    // La bande d'onglets garde sa hauteur même avec un seul onglet : le
    // contenu commence toujours au même endroit.
    tabs.classList.toggle('single', opts.tabs.length < 2);
    $('#panel-save').hidden = !opts.onSave;
    $('#panel-save').textContent = opts.saveLabel || 'Enregistrer';
    $('#panel-cancel').textContent = opts.onSave ? 'Annuler' : 'Fermer';
    dlg.showModal();
    panelShow(opts.start && panelState.sections[opts.start] ? opts.start : opts.tabs[0].id, true, opts.focus);
    panelRefresh();
  }

  function panelShow(id, initial, focusSel) {
    if (!panelState || !panelState.sections[id]) return;
    panelState.current = id;
    for (const [key, s] of Object.entries(panelState.sections)) {
      const on = key === id;
      s.el.hidden = !on;
      const b = $('#ptab-' + key);
      if (b) { b.classList.toggle('active', on); b.setAttribute('aria-selected', String(on)); b.tabIndex = on ? 0 : -1; }
    }
    const def = panelState.sections[id].def;
    const reset = $('#panel-reset');
    reset.hidden = !def.reset;
    reset.textContent = def.resetLabel || 'Valeurs par défaut de cette section';
    const sec = panelState.sections[id].el;
    const target = (focusSel && sec.querySelector(focusSel)) ||
                   sec.querySelector('input:not([disabled]), select:not([disabled]), textarea');
    if (target && !initial) target.focus();
    else if (initial && target) setTimeout(() => target.focus(), 0);
  }

  function panelError(msg) { $('#panel-err').textContent = msg || ''; }

  // Appelé à chaque instantané : seules les parties vivantes sont mises à jour
  // (état de la pompe, mesure en cours, distance), jamais les champs saisis.
  function panelRefresh() {
    if (!panelState) return;
    const d = live() || {};
    const stop = $('#panel-stop');
    const dose = d.manual_dose;
    stop.hidden = !dose;
    if (dose) stop.textContent = 'Arrêter ' + pumpNo(dose.actuator_instance) + (isNum(dose.remaining_s) ? ' · ' + Math.ceil(dose.remaining_s) + ' s' : '');
    for (const s of Object.values(panelState.sections)) if (s.def.refresh) s.def.refresh(s.el, panelState.ctx);
    const st = panelState.opts.status ? panelState.opts.status(panelState.ctx) : null;
    const pill = $('#panel-status');
    pill.hidden = !st;
    if (st) { pill.className = 'pill ' + (st.kind || ''); pill.textContent = st.text; }
  }

  async function closePanel(force) {
    const dlg = $('#dlg-panel');
    if (!dlg.open) return true;
    if (!force && panelState && panelState.dirty) {
      const ok = await confirmDialog('Abandonner les modifications', 'Les changements de cette fenêtre ne sont pas enregistrés.', 'Abandonner');
      if (!ok) return false;
    }
    const opener = panelState && panelState.opener;
    if (panelState && panelState.opts.onClose) panelState.opts.onClose(panelState.ctx);
    panelState = null;
    dlg.close();
    if (opener && document.contains(opener)) opener.focus();
    return true;
  }

  // Quitter une fenêtre pour une autre page ou une autre fenêtre : demande
  // d'abord si un brouillon serait perdu.
  async function leavePanelThen(fn) {
    if (await closePanel(false)) fn();
  }

  function wirePanel() {
    const dlg = $('#dlg-panel');
    $('#panel-cancel').addEventListener('click', () => closePanel(false));
    $('#panel-close').addEventListener('click', () => closePanel(false));
    $('#panel-stop').addEventListener('click', () => operate('/api/stop', {}, 'Pompe arrêtée'));
    $('#panel-save').addEventListener('click', async () => {
      if (!panelState || !panelState.opts.onSave) return closePanel(true);
      panelError('');
      const btn = $('#panel-save');
      btn.disabled = true;  // une écriture à la fois : pas de double envoi
      try {
        const res = await panelState.opts.onSave(panelState.ctx);
        if (res && res.ok) { if (panelState) panelState.dirty = false; closePanel(true); }
        else if (res && res.section) panelShow(res.section, false, res.focus);
        if (res && res.message) panelError(res.message);
      } finally {
        btn.disabled = false;
      }
    });
    $('#panel-reset').addEventListener('click', () => {
      if (!panelState) return;
      const s = panelState.sections[panelState.current];
      if (s && s.def.reset) { s.def.reset(s.el, panelState.ctx); panelState.dirty = true; }
    });
    dlg.addEventListener('cancel', (ev) => {
      ev.preventDefault();
      if (dlg._confirm) dlg._confirm(false);
      else closePanel(false);
    });
    // Seul ce qui a été saisi dans un champ rend la fenêtre « modifiée ».
    const mark = (ev) => {
      if (!panelState || !ev.target || ev.target.dataset.nodirty !== undefined) return;
      if (/^(INPUT|SELECT|TEXTAREA)$/.test(ev.target.tagName)) panelState.dirty = true;
    };
    dlg.addEventListener('input', mark);
    dlg.addEventListener('change', mark);
    // Flèches gauche/droite entre les onglets, comme une vraie liste d'onglets.
    $('#panel-tabs').addEventListener('keydown', (ev) => {
      if (!panelState || (ev.key !== 'ArrowRight' && ev.key !== 'ArrowLeft')) return;
      const ids = Object.keys(panelState.sections);
      const i = ids.indexOf(panelState.current);
      const next = ids[(i + (ev.key === 'ArrowRight' ? 1 : ids.length - 1)) % ids.length];
      panelShow(next);
      $('#ptab-' + next).focus();
      ev.preventDefault();
    });
  }

  // Une liste de longueur variable, découpée en pages d'une taille fixe : la
  // fenêtre ne grandit pas avec elle.
  function pager(total, size, page, onPage) {
    const pages = Math.max(1, Math.ceil(total / size));
    const p = Math.min(Math.max(0, page), pages - 1);
    if (pages <= 1) return h('div', { class: 'pager empty' });
    return h('div', { class: 'pager' },
      h('button', { class: 'small', type: 'button', 'aria-label': 'Page précédente', disabled: p === 0, onclick: () => onPage(p - 1) }, '‹'),
      h('span', { class: 'small faint', text: 'Page ' + (p + 1) + ' / ' + pages }),
      h('button', { class: 'small', type: 'button', 'aria-label': 'Page suivante', disabled: p >= pages - 1, onclick: () => onPage(p + 1) }, '›'));
  }

  // Un onglet « Aide » : les explications longues quittent les formulaires.
  const helpTab = (paras) => ({
    id: 'help', label: 'Aide',
    build: (sec) => add(sec, h('div', { class: 'help-text' }, paras.map((p) => (Array.isArray(p)
      ? h('div', {}, h('h3', { text: p[0] }), h('p', { text: p[1] }))
      : h('p', { text: p }))))),
  });

  // Un champ numérique qui accepte la virgule française : texte + clavier
  // décimal, converti à l'enregistrement, jamais tronqué en silence.
  const numField = (value, extra) => h('input', Object.assign({
    type: 'text', inputmode: 'decimal', autocomplete: 'off', value: isNum(value) ? String(value).replace('.', ',') : '',
  }, extra || {}));
  const fieldOf = (label, input, help, opts) => h('div', { class: 'field' + (opts && opts.wide ? ' wide' : '') },
    h('label', {}, label, opts && opts.scope ? h('span', { class: 'scope', text: ' · ' + opts.scope }) : null), input,
    help ? h('div', { class: 'small faint help', text: help }) : null);
  const optNum = (input) => (input.value.trim() === '' ? null : parseNum(input.value));

  // =========================================================================
  //  Réglages d'une bouteille : Flacon · Étalonnage · Dosage et limites
  // =========================================================================
  function openBottleSettings(id, start) {
    const b = bottleOf(id);
    if (!b) return;
    const pump = b.pump ? pumpConfigFor(b.pump) : null;
    const gpio = channelFor(b.pump);
    const tab = start === 'cal' ? 'cal' : start === 'limits' ? 'limits' : 'bottle';
    const ctx = { id, pump: b.pump, revision: b.revision, initial: { label: b.label || '', capacity: b.capacity_ml, remaining: b.remaining_ml, low: b.low_ml, role: pump ? pump.role : 'unassigned', pump: b.pump || null },
                  run: null, cal: null };
    openPanel({
      title: 'Réglages — ' + bottleName(b),
      sub: b.pump ? pumpNo(b.pump) + (gpio ? ' · GPIO' + gpio.gpio : '') : 'Aucune pompe reliée',
      ctx, start: tab,
      tabs: [
        { id: 'bottle', label: 'Flacon', build: buildBottleTab, reset: resetBottleTab, resetLabel: 'Nom par défaut' },
        { id: 'cal', label: 'Étalonnage', build: buildCalTab, refresh: refreshCalTab, reset: resetCalTab, resetLabel: 'Effacer l’étalonnage' },
        { id: 'limits', label: 'Dosage et limites', build: buildLimitsTab, refresh: refreshLimitsTab, reset: resetLimitsTab, resetLabel: 'Effacer les limites' },
      ],
      status: bottlePanelStatus,
      onSave: saveBottlePanel,
    });
  }

  function bottlePanelStatus(ctx) {
    const b = bottleOf(ctx.id);
    if (!b) return null;
    const dose = (live() || {}).manual_dose;
    if (dose && dose.actuator_instance === ctx.pump) {
      return { kind: 'blue', text: dose.kind === 'flow_calibration' ? 'Mesure du débit…' : dose.kind === 'test_pulse' ? 'Amorçage…' : 'Injection…' };
    }
    const s = bottleState(b);
    return { kind: s.kind, text: s.text };
  }

  function buildBottleTab(sec, ctx) {
    const b = bottleOf(ctx.id) || {};
    const pump = pumpConfigFor(ctx.pump) || {};
    const d = live() || {};
    const locked = !!(d.control && d.control.dosing_running) || !!d.manual_dose;
    const name = h('input', { type: 'text', maxlength: '23', value: b.label || '', placeholder: ROLE_NAMES[pump.role] || 'Pompe ' + String(ctx.pump || '').replace('pump-', '') });
    const role = h('select', {}, ROLE_ORDER.map((r) => h('option', { value: r, text: r === 'unassigned' ? 'Aucun (pompe désactivée)' : ROLE_NAMES[r] })));
    role.value = pump.role || 'unassigned';
    // Le flacon et sa pompe : un lien que l'opérateur confirme, jamais deviné.
    const bottles = (d.inventory && d.inventory.bottles) || [];
    const pumpSel = h('select', {}, h('option', { value: '', text: 'Aucune' }),
      [1, 2, 3, 4].map((n) => {
        const inst = 'pump-' + n;
        const owner = bottles.find((x) => x.pump === inst && x.id !== ctx.id);
        return h('option', { value: inst, text: 'P' + n + (channelFor(inst) ? ' · GPIO' + channelFor(inst).gpio : '') + (owner ? ' (relié à ' + bottleName(owner) + ')' : ''), disabled: !!owner });
      }));
    pumpSel.value = ctx.pump || '';
    if (!ctx.pump) {
      const sug = suggestedPump(b);
      if (!bottles.some((x) => x.pump === sug)) pumpSel.value = sug;
    }
    const pumpNote = h('div', { class: 'small faint help', text: ctx.pump ? 'Le câblage des pompes est fixe ; ce lien dit quelle pompe puise dans ce flacon.'
      : 'Ce flacon n’est relié à aucune pompe. Proposé : ' + pumpNo(suggestedPump(b)) + ' — vérifiez le tuyau, puis Enregistrer.' });
    const roleNote = h('div', { class: 'small faint help' });
    const syncRole = () => {
      const other = ((cfgObj('installation') || {}).pumps || []).find((p) => p.instance !== ctx.pump && p.role === role.value && role.value !== 'unassigned');
      roleNote.textContent = other
        ? 'Ce rôle est celui de ' + pumpNo(other.instance) + ' : les deux pompes échangeront leurs rôles à l’enregistrement.'
        : (role.value === 'unassigned' ? 'Une pompe sans rôle ne dose jamais, ni en automatique ni à la main.'
          : 'Le rôle décide de la boucle (EC ou pH) et de la couleur sur le graphique.');
    };
    role.addEventListener('change', syncRole);
    syncRole();
    pumpSel.addEventListener('change', () => {
      const p2 = pumpConfigFor(pumpSel.value);
      role.value = (p2 && p2.role) || 'unassigned';
      ctx.pump = pumpSel.value || null;
      syncRole();
    });
    const capacity = numField(b.capacity_ml, { placeholder: 'mL' });
    const current = numField(b.remaining_ml, { placeholder: 'inconnue' });
    current.disabled = locked;
    const low = numField(b.low_ml, { placeholder: 'aucun' });
    add(sec,
      h('div', { class: 'panel-cols' },
        h('div', { class: 'col' },
          h('h3', { text: 'Identité' }),
          fieldOf('Nom', name, 'Vide : le nom du rôle. Renommer ne change ni la couleur ni l’étalonnage.'),
          fieldOf('Pompe reliée', pumpSel, null), pumpNote,
          fieldOf('Rôle de la pompe', role, null), roleNote),
        h('div', { class: 'col' },
          h('h3', { text: 'Contenu' }),
          h('div', { class: 'form-grid' },
            fieldOf('Capacité pleine (mL)', capacity, null),
            fieldOf('Quantité estimée (mL)', current, locked ? 'Modifiable quand aucune pompe ne tourne et que le dosage est arrêté.' : 'Remplace l’estimation (0 = vide).'),
            fieldOf('Seuil bas (mL)', low, 'Vide : aucune alerte.')),
          h('div', { class: 'small faint', text: 'La quantité est une ESTIMATION : remplissages saisis moins les doses commandées × débit étalonné. Elle n’est pas mesurée.' }))));
    ctx.f = Object.assign(ctx.f || {}, { name, role, pumpSel, capacity, current, low, locked });
  }

  function resetBottleTab(sec, ctx) { ctx.f.name.value = ''; }

  // ---- Étalonnage guidé -------------------------------------------------------
  function buildCalTab(sec, ctx) {
    const pump = pumpConfigFor(ctx.pump) || {};
    const runS = numField(10, { 'aria-label': 'Durée de la mesure en secondes' });
    const primeS = numField(5, { 'aria-label': 'Durée de l’amorçage en secondes' });
    const collected = numField(null, { placeholder: 'mL recueillis', 'aria-label': 'Volume recueilli en mL' });
    const manualVol = numField(pump.cal_method === 'operator_entered' ? pump.cal_volume_ml : null, { placeholder: 'mL' });
    const manualDur = numField(pump.cal_method === 'operator_entered' ? pump.cal_duration_s : null, { placeholder: 's' });
    const startBtn = h('button', { class: 'primary', type: 'button' }, 'Démarrer la mesure');
    const primeBtn = h('button', { type: 'button' }, 'Amorcer');
    const runInfo = h('div', { class: 'run-info small', 'aria-live': 'polite' });
    const result = h('div', { class: 'cal-result', 'aria-live': 'polite' });
    const why = h('div', { class: 'small warn-text' });
    const recompute = () => {
      const v = parseNum(collected.value);
      const run = ctx.run && ctx.run.elapsed_s;
      if (isFinite(v) && v > 0 && isNum(run) && run > 0) {
        ctx.cal = { method: 'measured_run', volume: v, duration: run };
        result.textContent = fmt(v, 1) + ' mL ÷ ' + fmt(run, 2) + ' s = ' + fmt(v / run, 3) + ' mL/s — sera enregistré avec Enregistrer.';
        result.className = 'cal-result ok';
      } else if (isNum(run)) {
        result.textContent = 'Mesurez le volume recueilli (éprouvette graduée), puis saisissez-le.';
        result.className = 'cal-result';
      }
    };
    collected.addEventListener('input', recompute);
    const recomputeManual = () => {
      const v = parseNum(manualVol.value), t = parseNum(manualDur.value);
      manualRes.textContent = isFinite(v) && isFinite(t) && t > 0 && v > 0 ? '= ' + fmt(v / t, 3) + ' mL/s' : '';
      if (isFinite(v) && isFinite(t) && t > 0 && v > 0) ctx.cal = { method: 'operator_entered', volume: v, duration: t };
    };
    const manualRes = h('span', { class: 'res' });
    manualVol.addEventListener('input', recomputeManual);
    manualDur.addEventListener('input', recomputeManual);

    const run = async (mode) => {
      panelError('');
      const s = parseNum((mode === 'prime' ? primeS : runS).value);
      const lo = mode === 'prime' ? 0.5 : 1, hi = mode === 'prime' ? 30 : 60;
      if (!isFinite(s) || s < lo || s > hi) { panelError((mode === 'prime' ? 'Amorçage' : 'Mesure') + ' : de ' + fmt(lo, 1) + ' à ' + hi + ' s.'); return; }
      const btn = mode === 'prime' ? primeBtn : startBtn;
      btn.disabled = true;
      const r = await operate('/api/manual-dose', { pump: ctx.pump, mode: mode === 'prime' ? 'prime' : 'calibrate', duration_s: s },
                              mode === 'prime' ? 'Amorçage en cours' : 'Mesure en cours');
      if (r.ok) {
        if (mode !== 'prime') {
          ctx.run = { action_id: r.data && r.data.action_id ? String(r.data.action_id) : null, requested_s: s, elapsed_s: null, outcome: null };
          collected.value = '';
          ctx.cal = null;
          result.textContent = '';
        }
      } else {
        panelError(r.unknown ? 'Réponse perdue : regardez si la pompe tourne avant de recommencer.' : (r.reason || 'Refusé.'));
      }
      refreshCalTab(sec, ctx);
    };
    startBtn.addEventListener('click', () => run('calibrate'));
    primeBtn.addEventListener('click', () => run('prime'));

    const now = isNum(pump.rate_ml_per_s) && pump.rate_ml_per_s > 0;
    add(sec,
      h('div', { class: 'panel-cols' },
        h('div', { class: 'col' },
          h('h3', { text: 'Débit actuel' }),
          h('dl', { class: 'kv' },
            h('dt', { text: 'Débit' }), h('dd', { text: now ? fmt(pump.rate_ml_per_s, 3) + ' mL/s' : 'inconnu' }),
            h('dt', { text: 'Mesure' }), h('dd', { text: now && isNum(pump.cal_volume_ml) ? fmt(pump.cal_volume_ml, 1) + ' mL en ' + fmt(pump.cal_duration_s, 2) + ' s' : '—' }),
            h('dt', { text: 'Origine' }), h('dd', { text: !now ? '—' : pump.cal_method === 'measured_run' ? 'mesure guidée'
              : pump.cal_method === 'operator_entered' ? 'saisi par l’opérateur' : pump.cal_from_legacy_rate ? 'repris d’un débit enregistré (pas une mesure)' : 'saisi' }),
            h('dt', { text: 'Date' }), h('dd', { text: isNum(pump.cal_utc_ms) ? new Date(pump.cal_utc_ms).toLocaleString('fr-CA', { hour12: false }) : '—' })),
          h('h3', { text: 'Débit déjà mesuré' }),
          h('div', { class: 'small faint', text: 'Si vous connaissez déjà le volume délivré en un temps donné, saisissez-le : il sera marqué « saisi par l’opérateur ».' }),
          h('div', { class: 'calc-line' }, manualVol, h('span', { text: 'mL en' }), manualDur, h('span', { text: 's' }), manualRes)),
        h('div', { class: 'col' },
          h('h3', { text: 'Mesure guidée' }),
          h('ol', { class: 'steps' },
            h('li', {}, h('strong', { text: 'Préparer. ' }), 'Vérifiez que ', h('strong', { text: pumpNo(ctx.pump) }),
              ' est bien la pompe de ce flacon, et placez sa sortie dans une éprouvette graduée vide (pas dans le réservoir).'),
            h('li', {}, h('strong', { text: 'Amorcer (si le tuyau est vide). ' }),
              h('span', { class: 'row tight inline' }, primeS, h('span', { text: 's' }), primeBtn),
              h('div', { class: 'small faint', text: 'Videz ensuite l’éprouvette.' })),
            h('li', {}, h('strong', { text: 'Mesurer. ' }),
              h('span', { class: 'row tight inline' }, runS, h('span', { text: 's' }), startBtn),
              runInfo),
            h('li', {}, h('strong', { text: 'Lire le volume recueilli. ' }), h('span', { class: 'row tight inline' }, collected, h('span', { text: 'mL' }))),
            h('li', {}, h('strong', { text: 'Vérifier et enregistrer. ' }), result)),
          why,
          h('div', { class: 'small faint', text: 'La pompe s’arrête seule à la fin de la durée (1 à 60 s, bornée par le contrôleur) ; « Arrêter » en haut du panneau l’arrête à tout moment. Fermer la page ne la laisse pas tourner.' }))));
    ctx.calEls = { startBtn, primeBtn, runInfo, result, why, collected, recompute };
  }

  function refreshCalTab(sec, ctx) {
    const e = ctx.calEls;
    if (!e) return;
    const d = live() || {};
    const block = !ctx.pump ? 'Choisissez d’abord la pompe reliée à ce flacon (Flacon).' : pumpBlockReason(ctx.pump);
    const dose = d.manual_dose;
    const mine = dose && dose.actuator_instance === ctx.pump;
    e.startBtn.disabled = !!block || !!dose;
    e.primeBtn.disabled = !!block || !!dose;
    e.why.textContent = block || '';
    if (ctx.run && !ctx.run.outcome) {
      const results = (d.control && d.control.action_results) || [];
      const res = ctx.run.action_id ? results.find((a) => String(a.action_id) === ctx.run.action_id) : null;
      if (mine && dose.kind === 'flow_calibration') {
        e.runInfo.textContent = 'Mesure en cours… reste ' + (isNum(dose.remaining_s) ? Math.ceil(dose.remaining_s) + ' s' : '—');
      } else if (res) {
        ctx.run.outcome = res.outcome;
        ctx.run.elapsed_s = isNum(res.elapsed_on_ms) ? res.elapsed_on_ms / 1000 : null;
        e.runInfo.textContent = res.outcome === 'completed'
          ? 'Terminé : la pompe a tourné ' + fmt(ctx.run.elapsed_s, 2) + ' s.'
          : 'Interrompu après ' + (isNum(ctx.run.elapsed_s) ? fmt(ctx.run.elapsed_s, 2) + ' s' : 'une durée inconnue') + ' : le calcul utilise la durée réelle.';
        if (!isNum(ctx.run.elapsed_s)) e.runInfo.textContent = 'Durée réelle inconnue : recommencez la mesure.';
        e.recompute();
        setTimeout(() => e.collected.focus(), 0);
      }
    }
  }

  function resetCalTab(sec, ctx) {
    ctx.cal = { clear: true };
    if (ctx.calEls) { ctx.calEls.result.textContent = 'L’étalonnage sera effacé à l’enregistrement : la pompe ne pourra plus doser avant une nouvelle mesure.'; ctx.calEls.result.className = 'cal-result warn'; }
  }

  // ---- Dosage et limites ------------------------------------------------------
  function buildLimitsTab(sec, ctx) {
    const p = pumpConfigFor(ctx.pump) || {};
    const minDose = numField(p.min_action_ml, { placeholder: 'mL' });
    const maxDose = numField(p.max_action_ml, { placeholder: 'mL' });
    const minPulse = numField(p.min_pulse_ms, { placeholder: 'ms', inputmode: 'numeric' });
    const maxPulse = numField(p.max_pulse_ms, { placeholder: 'ms', inputmode: 'numeric' });
    const perHour = numField(p.max_hour_ml, { placeholder: 'mL' });
    const perDay = numField(p.max_24h_ml, { placeholder: 'mL' });
    const perSession = numField(p.max_batch_ml, { placeholder: 'mL' });
    const propose = h('button', { class: 'small', type: 'button' }, 'Proposer les impulsions depuis le débit');
    const proposeNote = h('div', { class: 'small faint', 'aria-live': 'polite' });
    propose.addEventListener('click', () => {
      const rate = ctx.cal && !ctx.cal.clear ? ctx.cal.volume / ctx.cal.duration : (isNum(p.rate_ml_per_s) ? p.rate_ml_per_s : null);
      const mn = optNum(minDose), mx = optNum(maxDose);
      if (!rate) { proposeNote.textContent = 'Étalonnez d’abord le débit.'; return; }
      if (mn === null || mx === null) { proposeNote.textContent = 'Indiquez d’abord le minimum et le maximum par dose.'; return; }
      // Les impulsions qui délivrent exactement ces volumes à ce débit, bornées
      // par le plafond matériel de 300 s. À VÉRIFIER : la plus courte impulsion
      // fiable dépend de la pompe et du tuyau, pas d'un calcul.
      minPulse.value = String(Math.max(10, Math.floor((mn / rate) * 1000)));
      maxPulse.value = String(Math.min(300000, Math.ceil((mx / rate) * 1000)));
      proposeNote.textContent = 'Proposé à ' + fmt(rate, 3) + ' mL/s : vérifiez que la pompe délivre de façon fiable une impulsion de ' + minPulse.value + ' ms.';
      if (panelState) panelState.dirty = true;
    });
    const wait = (pumpConfigFor(ctx.pump) || {}).post_dose_wait_s;
    add(sec,
      h('div', { class: 'panel-cols' },
        h('div', { class: 'col' },
          h('h3', { text: 'Une dose de ce flacon' }),
          h('div', { class: 'form-grid' },
            fieldOf('Minimum par dose (mL)', minDose, null),
            fieldOf('Maximum par dose (mL)', maxDose, null)),
          h('h3', { text: 'Durée d’impulsion (ms)' }),
          h('div', { class: 'form-grid' },
            fieldOf('Minimale fiable', minPulse, null),
            fieldOf('Maximale acceptée', maxPulse, '10 ms à 300 s ; les deux ou aucune.')),
          h('div', { class: 'row' }, propose), proposeNote),
        h('div', { class: 'col' },
          h('h3', { text: 'Limites cumulées de ce flacon (mL)' }),
          h('div', { class: 'form-grid tight' },
            fieldOf('Par heure', perHour, null), fieldOf('Par 24 h', perDay, null), fieldOf('Par session', perSession, null)),
          h('div', { class: 'small faint', text: 'Chaque limite ne dépasse pas la suivante, et le maximum par dose ne dépasse pas la limite par heure. Une limite vide n’est PAS « illimitée » : le dosage automatique de ce flacon reste bloqué tant qu’elle manque.' }),
          h('div', { class: 'readonly-line limits-ctx' }),
          h('div', { class: 'readonly-line', text: 'Temps de mélange après dose : ' + (isNum(wait) ? fmt(wait / 60, 1) + ' min' : 'non réglé')
            + ' — réglage partagé (Nutriments › Boucle de contrôle).' }))));
    ctx.lim = { minDose, maxDose, minPulse, maxPulse, perHour, perDay, perSession };
  }

  function refreshLimitsTab(sec, ctx) {
    const el = sec.querySelector('.limits-ctx');
    if (!el) return;
    const p = pumpConfigFor(ctx.pump) || {};
    const loop = p.role === 'nutrient_a' || p.role === 'nutrient_b' ? 'ec' : (p.role === 'ph_up' || p.role === 'ph_down' ? 'ph' : null);
    const d = live() || {};
    const used = ((d.outputs && d.outputs.channels) || []).find((c) => c.instance === ctx.pump) || {};
    el.textContent = loop ? 'Boucle ' + loop.toUpperCase() + (isNum(used.batch_estimated_ml) ? ' · ' + fmt(used.batch_estimated_ml, 1) + ' mL estimés dans la session en cours' : '') : 'Pompe sans rôle : aucune boucle.';
  }

  function resetLimitsTab(sec, ctx) {
    for (const el of Object.values(ctx.lim)) el.value = '';
  }

  // Tout est validé avant d'écrire quoi que ce soit ; puis l'inventaire, puis
  // l'installation. Une réponse perdue est rapprochée de l'état relu, jamais
  // annoncée comme un succès.
  async function saveBottlePanel(ctx) {
    const f = ctx.f, L = ctx.lim;
    const label = f.name.value.trim();
    const cap = optNum(f.capacity);
    if (cap !== null && (!isFinite(cap) || cap <= 0 || cap > 100000)) return { message: 'Capacité : de 1 à 100 000 mL.', section: 'bottle' };
    const cur = f.current.disabled ? undefined : optNum(f.current);
    if (cur !== undefined && cur !== null && (!isFinite(cur) || cur < 0)) return { message: 'Quantité : 0 ou plus.', section: 'bottle' };
    const capEff = cap !== null ? cap : ctx.initial.capacity;
    if (isNum(cur) && isNum(capEff) && cur > capEff) return { message: 'La quantité dépasse la capacité : corrigez l’une des deux.', section: 'bottle' };
    const low = optNum(f.low);
    if (low !== null && (!isFinite(low) || low <= 0 || (isNum(capEff) && low > capEff))) return { message: 'Seuil bas : au-dessus de 0 et au plus la capacité.', section: 'bottle' };

    const mn = optNum(L.minDose), mx = optNum(L.maxDose);
    if ((mn === null) !== (mx === null)) return { message: 'Dose : le minimum ET le maximum, ou aucun.', section: 'limits' };
    if (mn !== null && (!isFinite(mn) || !isFinite(mx) || mn < 0.001 || mx > 5000 || mn > mx)) return { message: 'Dose : de 0,001 à 5000 mL, minimum ≤ maximum.', section: 'limits' };
    const pmn = optNum(L.minPulse), pmx = optNum(L.maxPulse);
    if ((pmn === null) !== (pmx === null)) return { message: 'Impulsion : les deux durées, ou aucune.', section: 'limits' };
    if (pmn !== null) {
      for (const v of [pmn, pmx]) if (!isFinite(v) || v < 10 || v > 300000 || v !== Math.round(v)) return { message: 'Impulsion : un entier de 10 à 300000 ms.', section: 'limits' };
      if (pmn > pmx) return { message: 'L’impulsion minimale dépasse la maximale.', section: 'limits' };
    }
    const lim = {};
    for (const [k, el, what] of [['max_hour_ml', L.perHour, 'par heure'], ['max_24h_ml', L.perDay, 'par 24 h'], ['max_batch_ml', L.perSession, 'par session']]) {
      const v = optNum(el);
      if (v !== null && (!isFinite(v) || v < 0.001 || v > 5000)) return { message: 'Limite ' + what + ' : de 0,001 à 5000 mL.', section: 'limits' };
      lim[k] = v;
    }
    if (mx !== null && lim.max_hour_ml !== null && mx > lim.max_hour_ml) return { message: 'Le maximum par dose dépasse la limite par heure.', section: 'limits' };
    if (lim.max_hour_ml !== null && lim.max_24h_ml !== null && lim.max_hour_ml > lim.max_24h_ml) return { message: 'La limite par heure dépasse la limite par 24 h.', section: 'limits' };
    if (lim.max_24h_ml !== null && lim.max_batch_ml !== null && lim.max_24h_ml > lim.max_batch_ml) return { message: 'La limite par 24 h dépasse la limite par session.', section: 'limits' };
    if (ctx.cal && !ctx.cal.clear && (!(ctx.cal.volume > 0) || !(ctx.cal.duration > 0))) return { message: 'Étalonnage : un volume et une durée positifs.', section: 'cal' };

    // --- inventaire : nom, capacité, seuil, puis quantité
    let revision = (bottleOf(ctx.id) || {}).revision;
    if (isNum(ctx.revision) && revision !== ctx.revision) {
      return { message: 'Ce flacon a changé depuis l’ouverture (une dose ou un autre appareil) : fermez et rouvrez le panneau.', section: 'bottle' };
    }
    const chosenPump = f.pumpSel.value || null;
    const relink = chosenPump !== ctx.initial.pump;
    const identity = relink || label !== ctx.initial.label || cap !== ctx.initial.capacity || low !== (isNum(ctx.initial.low) ? ctx.initial.low : null);
    if (identity) {
      const body = { bottle: ctx.id, action: 'configure', expected_revision: revision, label };
      if (relink) body.pump = chosenPump;
      if (cap !== ctx.initial.capacity) body.capacity_ml = cap;
      if (low !== (isNum(ctx.initial.low) ? ctx.initial.low : null)) body.low_ml = low;
      const r = await operate('/api/inventory', body);
      if (!r.ok) return { message: r.unknown ? 'Réponse perdue : rouvrez le panneau pour voir ce qui a été enregistré.' : (r.reason || 'Flacon non enregistré.'), section: 'bottle' };
      revision = r.data && isNum(r.data.bottle_revision) ? r.data.bottle_revision : revision + 1;
    }
    if (cur !== undefined && cur !== null && cur !== ctx.initial.remaining) {
      const r = await operate('/api/inventory', { bottle: ctx.id, action: 'correct', expected_revision: revision, remaining_ml: cur });
      if (!r.ok) return { message: r.reason || 'Quantité non enregistrée.', section: 'bottle' };
    }

    // --- installation : rôle (échange éventuel), étalonnage, limites, pour la
    // pompe désormais reliée. Sans pompe, il n'y a rien d'autre à écrire.
    ctx.pump = chosenPump;
    if (!ctx.pump) { toast('Flacon enregistré'); return { ok: true }; }
    const inst = cfgObj('installation') || {};
    if (relink) ctx.initial.role = (pumpConfigFor(ctx.pump) || {}).role || 'unassigned';
    const role = f.role.value;
    const swapWith = role !== ctx.initial.role && role !== 'unassigned'
      ? (inst.pumps || []).find((p) => p.instance !== ctx.pump && p.role === role) : null;
    // A bottle that was not linked showed no pump limits: linking it must not
    // write those empty fields over the limits the pump already has.
    const patch = relink && !ctx.initial.pump ? { instance: ctx.pump }
      : Object.assign({ instance: ctx.pump, min_action_ml: mn, max_action_ml: mx, min_pulse_ms: pmn, max_pulse_ms: pmx }, lim);
    if (role !== ctx.initial.role) patch.role = role;
    if (ctx.cal && ctx.cal.clear) { patch.cal_volume_ml = null; patch.cal_duration_s = null; }
    else if (ctx.cal) {
      patch.cal_volume_ml = Math.round(ctx.cal.volume * 1000) / 1000;
      patch.cal_duration_s = Math.round(ctx.cal.duration * 1000) / 1000;
      patch.cal_method = ctx.cal.method;
    }
    const pumps = (inst.pumps || []).map((p) => {
      if (p.instance === ctx.pump) return patch;
      if (swapWith && p.instance === swapWith.instance) return { instance: p.instance, role: ctx.initial.role };
      return { instance: p.instance };
    });
    const r = await saveConfig('installation', { pumps });
    if (!r.ok) {
      if (r.unknown) { await loadConfig(); return { message: 'Réponse perdue : la configuration a été relue, vérifiez ce qui a été enregistré.' }; }
      return { message: r.reason || 'Réglages de la pompe non enregistrés.', section: ctx.cal ? 'cal' : 'limits' };
    }
    toast('Réglages enregistrés');
    return { ok: true };
  }

  // =========================================================================
  //  Éditeur de recette EC
  // =========================================================================
  // `create` ouvre le MÊME éditeur en mode création : un nom proposé, une
  // phase, 7 j, les ratios par défaut. Enregistrer ajoute la recette et la
  // sélectionne ; Annuler ne change rien. Modifier agit sur la recette
  // sélectionnée, sans jamais en créer une copie.
  function openRecipeEditor(create) {
    const book = cfgObj('recipe');
    if (!book) return;
    const recipe = create ? null : selectedRecipe();
    if (!create && !recipe) return;
    const used = (book.recipes || []).map((r) => r.name);
    let suggested = 'Nouvelle recette';
    for (let n = 2; used.indexOf(suggested) >= 0; ++n) suggested = 'Nouvelle recette ' + n;
    // Édition sur une copie : modifier la recette n'écrit rien tant que
    // « Enregistrer » n'est pas utilisé.
    const draft = create ? {
      name: suggested, ratio_a: 1, ratio_b: 1,
      phases: [{ days: 7, target_ms_cm: null, ratio_a: 0, ratio_b: 0 }],
    } : {
      name: recipe.name || '',
      ratio_a: recipe.ratio_a | 0,
      ratio_b: recipe.ratio_b | 0,
      phases: (recipe.phases || []).map((p) => ({
        days: p.days | 0,
        target_ms_cm: isNum(p.target_ms_cm) ? p.target_ms_cm : null,
        ratio_a: p.ratio_a | 0,
        ratio_b: p.ratio_b | 0,
      })),
    };
    if (!draft.phases.length) draft.phases.push({ days: 7, target_ms_cm: null, ratio_a: 0, ratio_b: 0 });

    openOverlay(create ? 'Nouvelle recette EC' : 'Recette EC', (body) => {
      const name = h('input', { type: 'text', value: draft.name, maxlength: '40' });
      const ra = h('input', { type: 'number', min: '0', max: '10000', step: '1', value: draft.ratio_a });
      const rb = h('input', { type: 'number', min: '0', max: '10000', step: '1', value: draft.ratio_b });

      const table = h('table', { class: 'phase-table' });
      const box = h('div', { class: 'phase-box' }, table);
      // Cinq phases par page (huit au plus, comme le contrôleur) : la fenêtre
      // ne défile pas, elle tourne les pages.
      const PHASE_MAX = 8, PER = 5;
      let page = 0;
      const pagerHost = h('span', { class: 'pager-host' });
      const addBtn = h('button', {
        class: 'small', type: 'button',
        onclick: () => {
          if (draft.phases.length >= PHASE_MAX) return;
          draft.phases.push({ days: 7, target_ms_cm: null, ratio_a: 0, ratio_b: 0 });
          page = Math.floor((draft.phases.length - 1) / PER);
          render();
          const last = table.querySelector('tbody tr:last-child input');
          if (last) last.focus();
        },
      }, '+ Ajouter une phase');

      const readRow = (tr) => {
        const [d, t, a, b] = Array.from(tr.querySelectorAll('input'));
        return {
          days: parseNum(d.value), target: parseNum(t.value),
          ra: a.value.trim() === '' ? 0 : parseNum(a.value),
          rb: b.value.trim() === '' ? 0 : parseNum(b.value),
        };
      };
      const sync = () => {
        Array.from(table.querySelectorAll('tbody tr')).forEach((tr) => {
          const i = Number(tr.dataset.i);
          const v = readRow(tr);
          draft.phases[i] = {
            days: isFinite(v.days) ? v.days : 0,
            target_ms_cm: isFinite(v.target) ? v.target : null,
            ratio_a: isFinite(v.ra) ? v.ra : 0,
            ratio_b: isFinite(v.rb) ? v.rb : 0,
          };
          // Le ratio effectif — hérité ou propre — est affiché en clair.
          const inherited = !draft.phases[i].ratio_a && !draft.phases[i].ratio_b;
          const ea = inherited ? parseNum(ra.value) : draft.phases[i].ratio_a;
          const eb = inherited ? parseNum(rb.value) : draft.phases[i].ratio_b;
          tr.querySelector('.eff').textContent =
            (isFinite(ea) ? ea : '?') + ':' + (isFinite(eb) ? eb : '?') + (inherited ? ' (hérité)' : '');
        });
      };

      const render = () => {
        const pages = Math.max(1, Math.ceil(draft.phases.length / PER));
        page = Math.min(Math.max(0, page), pages - 1);
        const first = page * PER;
        addBtn.disabled = draft.phases.length >= PHASE_MAX;
        addBtn.title = addBtn.disabled ? PHASE_MAX + ' phases au plus' : '';
        fill(pagerHost, pager(draft.phases.length, PER, page, (pg) => { page = pg; render(); }));
        fill(table,
          h('thead', null, h('tr', null,
            h('th', { text: 'Phase' }), h('th', { text: 'Durée (j)' }), h('th', { text: 'EC (mS/cm)' }),
            h('th', { text: 'Ratio A:B' }), h('th', { text: 'Effectif' }), h('th', { text: '' }))),
          h('tbody', null, draft.phases.slice(first, first + PER).map((p, k) => {
            const i = first + k;
            const days = h('input', { type: 'number', min: '1', max: '365', step: '1', value: p.days });
            const target = h('input', { type: 'number', min: '0', step: '0.01', inputmode: 'decimal', value: p.target_ms_cm === null ? '' : p.target_ms_cm });
            const pa = h('input', { type: 'number', min: '0', max: '10000', step: '1', value: p.ratio_a || '' });
            const pb = h('input', { type: 'number', min: '0', max: '10000', step: '1', value: p.ratio_b || '' });
            for (const el of [days, target, pa, pb]) el.addEventListener('input', sync);
            return h('tr', { dataset: { i: String(i) } },
              h('td', { text: String(i + 1) }),
              h('td', null, days),
              h('td', null, target),
              h('td', null, h('div', { class: 'ratio-cell' }, pa, h('span', { text: ':' }), pb)),
              h('td', null, h('span', { class: 'eff' })),
              h('td', null, h('button', {
                class: 'small', type: 'button', title: 'Retirer cette phase',
                disabled: draft.phases.length <= 1,
                onclick: () => { draft.phases.splice(i, 1); render(); },
              }, '×')));
          })));
        sync();
      };

      for (const el of [ra, rb]) el.addEventListener('input', sync);
      add(body, 
        h('div', { class: 'form-grid' },
          h('div', { class: 'field wide' }, h('label', { text: 'Nom' }), name),
          h('div', { class: 'field' }, h('label', { text: 'Ratio A:B par défaut' }),
            h('div', { class: 'ratio-cell' }, ra, h('span', { text: ':' }), rb))),
        // La force de la dose n'est plus un réglage de recette : une seule
        // valeur partagée, dans la Boucle de contrôle.
        h('div', { class: 'readonly-line', text: 'Dose A+B par litre : Nutriments › Boucle de contrôle.' }),
        box,
        h('div', { class: 'act-line' }, addBtn, h('span', { class: 'grow' }), pagerHost));
      render();
      body._fields = { name, ra, rb };
    }, async () => {
      const f = $('#overlay-body')._fields;
      const nm = f.name.value.trim();
      if (!nm) { overlayError('Nommez la recette.'); return false; }
      const a = parseNum(f.ra.value), b = parseNum(f.rb.value);
      if (!isFinite(a) || !isFinite(b) || (a <= 0 && b <= 0)) { overlayError('Ratio par défaut : au moins une part positive.'); return false; }
      for (let i = 0; i < draft.phases.length; ++i) {
        const p = draft.phases[i];
        if (!isFinite(p.days) || p.days < 1 || p.days > 365) { overlayError('Phase ' + (i + 1) + ' : durée entre 1 et 365 j.'); return false; }
        if (p.target_ms_cm === null || !isFinite(p.target_ms_cm) || p.target_ms_cm <= 0) {
          overlayError('Phase ' + (i + 1) + ' : cible EC requise.');
          return false;
        }
      }
      const content = {
        name: nm, ratio_a: a, ratio_b: b,
        phases: draft.phases.map((p) => ({
          days: p.days, target_ms_cm: p.target_ms_cm, ratio_a: p.ratio_a || 0, ratio_b: p.ratio_b || 0,
        })),
      };
      // Créer et modifier sont deux écritures distinctes : une modification ne
      // peut pas se transformer en doublon.
      const r = await saveConfig('recipe', create ? { create: content } : { edit: content },
                                 create ? 'Recette créée' : 'Recette enregistrée');
      if (!r.ok) { overlayError(r.reason || 'Échec de l’enregistrement.'); return false; }
      return true;
    });
  }

  // =========================================================================
  //  5. Capteur PHEC
  // =========================================================================
  // Un seul propriétaire pour tout ce qui touche l'instrument : ses mesures,
  // sa communication, son étalonnage et ses diagnostics. Le nœud reste
  // l'autorité : chaque action est une opération typée, identifiée, dont
  // l'état (en file, acquittée, vérifiée, échec, issue inconnue) vient du
  // nœud et n'est jamais deviné ici. Aucune écriture de registre arbitraire.
  const sensor = {
    doc: null, diag: null, view: 'measures', fetchedAt: 0, loading: false,
    status: '', statusBad: false, leaseAt: 0,
  };

  const CH = {
    ph: { key: 'ph', name: 'pH', unit: '', dec: 2 },
    ec_ms_cm: { key: 'ec_ms_cm', name: 'EC', unit: 'mS/cm', dec: 3 },
    temperature_c: { key: 'temperature_c', name: 'Température', unit: '°C', dec: 1 },
    tds_ppm: { key: 'tds_ppm', name: 'TDS', unit: 'ppm', dec: 0 },
    salinity_ppm: { key: 'salinity_ppm', name: 'Salinité', unit: 'ppm', dec: 0 },
  };

  async function loadSensor(withDiag) {
    if (sensor.loading) return;
    sensor.loading = true;
    try {
      const r = await api('/api/sensor');
      if (r.ok && r.data) sensor.doc = r.data;
      if (withDiag) {
        const d = await api('/api/sensor/diagnostics');
        if (d.ok && d.data) sensor.diag = d.data;
      }
    } catch (e) { /* le prochain tour réessaie */ }
    sensor.loading = false;
    sensor.fetchedAt = Date.now();
    if (state.tab === 'sensor') renderSensor();
  }

  // Une fois par seconde : rafraîchir l'onglet ouvert et, tant qu'un
  // étalonnage est ouvert ici, renouveler son bail. Sans bail, le nœud annule
  // les actions non envoyées mais garde les sondes protégées.
  function sensorTick() {
    if (state.tab !== 'sensor') return;
    if (Date.now() - sensor.fetchedAt >= 2000) loadSensor(sensor.view === 'diag');
    const c = sensor.doc && sensor.doc.calibration;
    if (c && c.active && Date.now() - sensor.leaseAt > 10000) {
      sensor.leaseAt = Date.now();
      api('/api/sensor/lease', { method: 'POST', body: {} }).catch(() => {});
    }
  }

  function setSensorStatus(text, bad) {
    sensor.status = text || '';
    sensor.statusBad = !!bad;
    const el = $('#sensor-status');
    if (el) {
      el.textContent = sensor.status;
      el.classList.toggle('err', sensor.statusBad);
    }
  }

  const FINAL = ['VERIFIED', 'FAILED', 'OUTCOME_UNKNOWN', 'CANCELLED'];

  // Une opération : envoyée une fois (son request_id la rend idempotente), puis
  // suivie jusqu'à son état final. « Acquittée » n'est pas « vérifiée ».
  async function sensorOp(op, fields, okLabel) {
    const doc = sensor.doc || {};
    const body = Object.assign({ op, expected_revision: doc.revision }, fields || {});
    const r = await operate('/api/sensor/op', body, null);
    if (!r.ok) {
      setSensorStatus(T('sop', op) + ' : ' + (r.reason || 'refusée'), true);
      return r;
    }
    const d = r.data || {};
    setSensorStatus(T('sop', op) + ' · ' + T('sopstate', d.status));
    if (d.op_id) watchOp(d.op_id, op, okLabel);
    loadSensor(false);
    return r;
  }

  function watchOp(id, op, okLabel) {
    const started = Date.now();
    const poll = async () => {
      let st = null;
      try {
        const r = await api('/api/sensor/op?id=' + id);
        if (r.ok && r.data) {
          st = r.data.state;
          const parts = [T('sop', op), T('sopstate', st)];
          if (r.data.code && r.data.code !== 'running' && r.data.code !== 'queued') parts.push(T('code', r.data.code));
          setSensorStatus(parts.join(' · ') + (r.data.detail ? ' — ' + r.data.detail : ''),
                          st === 'FAILED' || st === 'OUTCOME_UNKNOWN');
        }
      } catch (e) { /* réessayé */ }
      if (st && FINAL.indexOf(st) >= 0) {
        if (st === 'VERIFIED' && okLabel) toast(okLabel);
        loadSensor(sensor.view === 'diag');
        return;
      }
      if (Date.now() - started < 600000) setTimeout(poll, 1000);
    };
    setTimeout(poll, 500);
  }

  function sessionRunning() {
    const d = live();
    return !!(d && d.batch && d.batch.active);
  }

  // Une action refusée pendant une session : un message court, à côté, et le
  // nœud refuserait de toute façon. Pas de mur d'avertissements permanent.
  function guardStopped(card) {
    if (!sessionRunning()) return true;
    let el = card && card.querySelector('.card-msg');
    if (card && !el) { el = h('span', { class: 'card-msg' }); card.appendChild(el); }
    if (el) {
      el.textContent = 'Arrêter la session pour agir sur le capteur';
      el.hidden = false;
      clearTimeout(el._t);
      el._t = setTimeout(() => { el.hidden = true; }, 4000);
    } else {
      toast('Arrêter la session pour agir sur le capteur', true);
    }
    return false;
  }

  const ageText = (ms) => (isNum(ms) ? (ms < 10000 ? fmt(ms / 1000, 1) + ' s' : durText(ms / 1000)) : '—');

  function linkKind(s) {
    if (!s) return '';
    if (s.link === 'online' && s.state === 'valid') return 'ok';
    if (s.link === 'offline' || s.state === 'stale' || s.state === 'invalid') return 'bad';
    return 'warn';
  }

  // ---- Mesures ---------------------------------------------------------------
  function channelCard(s, key, big) {
    const c = (s && s[key]) || {};
    const meta = CH[key];
    const dec = key === 'ec_ms_cm' && isNum(c.decimals) ? c.decimals : meta.dec;
    const valid = c.valid === true;
    const shown = isNum(c.value) ? fmt(c.value, dec) : '—';
    const pill = valid ? h('span', { class: 'pill ok', text: 'Valide' })
      : h('span', { class: 'pill ' + (c.quality === 'stale' ? 'warn' : 'bad'), text: T('quality', c.quality || 'not_acquired') });
    const detail = [];
    if (key === 'ec_ms_cm' && isNum(c.us_cm)) detail.push(fmt(c.us_cm, dec === 5 ? 2 : 0) + ' µS/cm');
    if (!valid && isNum(c.decoded)) detail.push('décodé ' + fmt(c.decoded, dec));
    if (isNum(c.raw)) detail.push('mot 0x' + c.raw.toString(16).toUpperCase().padStart(4, '0'));
    return h('article', { class: 'card phec-reading ' + (big ? 'big ' : '') + key, dataset: { channel: key } },
      h('div', { class: 'row' }, h('span', { class: 'name grow', text: meta.name }), pill),
      h('div', { class: 'value' }, shown, meta.unit ? h('span', { class: 'unit', text: meta.unit }) : null),
      h('div', { class: 'small faint', text: 'âge ' + ageText(c.age_ms) + (detail.length ? ' · ' + detail.join(' · ') : '') }));
  }

  function lastCalibrationText(doc, kind) {
    const hist = (doc.calibration && doc.calibration.history) || [];
    const r = hist.find((x) => x.kind === kind && (x.result === 'verified' || x.result === 'acknowledged'));
    if (!r) return 'aucun étalonnage enregistré par le contrôleur';
    const when = isNum(r.utc_ms) ? new Date(r.utc_ms).toLocaleDateString('fr-CA') : 'date inconnue (horloge non réglée)';
    return T('calres', r.result) + ' · ' + when;
  }

  function renderSensorMeasures(host, doc) {
    const d = live() || {};
    const s = d.sensors || {};
    const e = doc.electrode || {};
    const spec = doc.specifications || {};
    const head = h('div', { class: 'row phec-summary' },
      h('span', { class: 'dot ' + linkKind(s) }),
      h('strong', { text: T('link', s.link) }),
      h('span', { class: 'pill', text: T('mstate', s.state) }),
      h('span', { class: 'small faint', text: 'pH : ' + T('sgate', (s.gates || {}).ph) + ' · EC : ' + T('sgate', (s.gates || {}).ec) }),
      h('span', { class: 'grow' }),
      h('span', { class: 'small faint', text: 'trame n° ' + (s.sample_seq || 0) }));
    const grid = h('div', { class: 'phec-grid' },
      channelCard(s, 'ph', true), channelCard(s, 'ec_ms_cm', true),
      channelCard(s, 'temperature_c'), channelCard(s, 'tds_ppm'), channelCard(s, 'salinity_ppm'));
    const kv = (k, v) => [h('dt', { text: k }), h('dd', { text: v })];
    const profileCard = h('article', { class: 'card' }, h('h2', { text: 'Électrode et spécifications' }),
      h('dl', { class: 'kv' },
        kv('Profil installé', T('electrode', e.profile) + (e.confirmed ? ' · confirmé' : ' · à confirmer')),
        e.confirmed ? kv('Plage EC', '0 – ' + fmt(e.ec_max_us_cm, 0) + ' µS/cm (' + fmt(e.ec_max_us_cm / 1000, 3) + ' mS/cm)') : null,
        e.confirmed ? kv('Résolution EC', fmt(e.ec_resolution_us_cm, e.ec_resolution_us_cm < 1 ? 2 : 0) + ' µS/cm') : null,
        e.confirmed ? kv('Exactitude EC', '± ' + fmt(e.ec_accuracy_us_cm, e.ec_accuracy_us_cm < 10 ? 1 : 0) + ' µS/cm (1 % de la pleine échelle, pas de la lecture)') : null,
        e.confirmed ? kv('TDS / salinité', '0 – ' + fmt(e.tds_max_ppm, 0) + ' ppm / 0 – ' + fmt(e.salinity_max_ppm, 0) + ' ppm') : null,
        kv('pH', 'résolution ' + fmt(spec.ph_resolution, 2) + ' · exactitude ± ' + fmt(spec.ph_accuracy, 2) + ' pH'),
        kv('Température du milieu', fmt(spec.temperature_min_c, 0) + ' – ' + fmt(spec.temperature_max_c, 0) + ' °C'),
        kv('Compensation', 'rapportée par le capteur · base non documentée (pas EC25)'),
        kv('Dernier étalonnage pH', lastCalibrationText(doc, 'ph')),
        kv('Dernier étalonnage EC', lastCalibrationText(doc, 'ec')),
        kv('Mise en service', wiringStateText(doc.hardware || {}))),
      h('div', { class: 'small faint', text: 'Source : ' + (spec.source || 'manuel du capteur') + '. Le profil est un réglage local du décodeur : il ne reconfigure pas l’instrument.' }),
      h('div', { class: 'row', style: 'margin-top:8px' },
        h('button', { class: 'small', type: 'button', onclick: (ev) => { if (guardStopped(ev.target.closest('.card'))) openProfileEditor(); } }, 'Modifier le profil…')));
    fill(host, head, grid, h('div', { class: 'phec-two' }, profileCard));
  }

  // Le câblage déclaré n'est pas le câblage vérifié : seule une trame valide
  // du capteur prouve le sens TX/RX et la commutation du convertisseur.
  function wiringStateText(hw) {
    if (!hw.confirmed) return 'câblage à confirmer';
    const pins = 'TX GPIO' + hw.tx_pin + ' / RX GPIO' + hw.rx_pin;
    return hw.verified_by_reply ? 'câblage vérifié par une réponse du capteur (' + pins + ')'
      : 'câblage déclaré (' + pins + '), en attente d’une réponse valide du capteur';
  }

  function openProfileEditor() {
    const cfg = cfgObj('sensor');
    if (!cfg) return;
    openOverlay('Profil d’électrode', (body) => {
      const sel = h('select', {},
        ['unconfirmed', 'k0_1', 'k1', 'k10'].map((k) => h('option', { value: k, text: T('electrode', k) })));
      sel.value = cfg.electrode;
      const check = h('input', { type: 'checkbox' });
      add(body,
        h('p', { class: 'small', text: 'Le capteur ne publie aucun registre indiquant sa constante de cellule. Choisissez celle de l’étiquette ou de la configuration du fournisseur — jamais d’après une lecture.' }),
        h('div', { class: 'field' }, h('label', { text: 'Constante K installée' }), sel),
        h('label', { class: 'switch' }, check, h('span', { text: 'Vérifié sur l’étiquette de l’électrode ou auprès du fournisseur' })),
        h('p', { class: 'small faint', text: 'Changer de profil remet à zéro l’interprétation et la qualification des mesures, et ouvre un nouveau segment d’historique.' }));
      body._f = { sel, check };
    }, async () => {
      const f = $('#overlay-body')._f;
      if (f.sel.value !== 'unconfirmed' && !f.check.checked) { overlayError('Confirmez la vérification du profil.'); return false; }
      const r = await saveConfig('sensor', { electrode: f.sel.value }, 'Profil enregistré');
      if (!r.ok) { overlayError(r.reason || 'Refusé'); return false; }
      return true;
    });
  }

  // ---- Communication ---------------------------------------------------------
  function renderSensorComm(host, doc) {
    const cfg = cfgObj('sensor') || {};
    const hw = doc.hardware || {};
    const hostT = doc.host || {};
    const obs = doc.observed;
    const pend = doc.pending_change;
    const row = (item, observed, set, status, action) => h('tr', {},
      h('th', { scope: 'row', text: item }), h('td', { text: observed }), h('td', { text: set }),
      h('td', {}, status), h('td', {}, action || ''));
    const pill = (kind, text) => h('span', { class: 'pill ' + kind, text });
    const btn = (label, fn, opts) => h('button', Object.assign({ class: 'small', type: 'button', onclick: fn }, opts || {}), label);
    const stopped = (fn) => (ev) => { if (guardStopped(ev.target.closest('.card'))) fn(); };
    const reportObs = obs ? obs.reporting_interval_s : null;
    const table = h('table', { class: 'comm-table' },
      h('thead', {}, h('tr', {}, h('th', { text: 'Paramètre' }), h('th', { text: 'Observé (capteur)' }),
        h('th', { text: 'Réglé (nœud)' }), h('th', { text: 'État' }), h('th', { text: '' }))),
      h('tbody', {},
        row('Adresse', obs ? String(obs.address) : '—', String(hostT.address),
            obs && obs.address === hostT.address ? pill('ok', 'concordant') : pill('warn', obs ? 'écart' : 'non lu'),
            btn('Changer…', stopped(() => openSerialChange('address')))),
        row('Débit', obs ? (isNum(obs.baud) ? obs.baud + ' bauds' : 'code ' + obs.baud_code) + ' (' + obs.baud_code + ')' : '—', hostT.baud + ' bauds',
            obs && obs.baud === hostT.baud ? pill('ok', 'concordant') : pill('warn', obs ? 'écart' : 'non lu'),
            btn('Changer…', stopped(() => openSerialChange('baud')))),
        row('Parité', obs ? 'code ' + obs.parity_code + ' (' + T('parity', obs.parity_meaning === 'none' ? 'none' : obs.parity_meaning) + ')' : '—', T('parity', hostT.parity),
            obs && obs.parity_code === 0 && hostT.parity === 'none' ? pill('ok', 'aucune') : pill('warn', 'à vérifier'),
            btn('Changer…', stopped(() => openSerialChange('parity')), { disabled: !cfg.parity_capability, title: cfg.parity_capability ? '' : 'Capacité impaire/paire non confirmée par le fournisseur' })),
        row('Bits de données / arrêt', '—', '8 / 1', pill('', 'côté nœud'), null),
        row('Rapport actif', isNum(reportObs) ? reportObs + ' s' : '—', '0 s (scrutation)',
            doc.reporting_verified_off ? pill('ok', 'désactivé vérifié') : pill('bad', 'non vérifié'),
            isNum(reportObs) && reportObs !== 0 ? btn('Désactiver', stopped(() => sensorOp('disable_reporting', {}, 'Rapport actif désactivé'))) : null),
        row('TX / RX / direction', 'GPIO' + hw.tx_pin + ' / GPIO' + hw.rx_pin + (hw.de_pin !== null && hw.de_pin !== undefined ? ' / GPIO' + hw.de_pin : ''),
            T('xcvr', hw.transceiver),
            !hw.confirmed ? pill('warn', 'à confirmer')
              : (hw.verified_by_reply ? pill('ok', 'vérifié par réponse') : pill('warn', 'déclaré, sans réponse')),
            btn('Câblage…', stopped(openWiring))),
        row('Scrutation / délai / reprises', '—', (cfg.poll_period_ms || '—') + ' ms / ' + (cfg.response_timeout_ms || '—') + ' ms / ' + (cfg.read_retries | 0),
            pill('', 'application'), btn('Réglages…', stopped(openAcquisition))),
        row('Fraîcheur / reprise', '—', (cfg.freshness_ms || '—') + ' ms · ' + (cfg.fail_cycles | 0) + ' échecs → hors ligne · ' + (cfg.ready_polls | 0) + ' lectures pour prêt · ' + (cfg.settle_s | 0) + ' s',
            pill('', 'application'), null),
        row('Électrode K / échelle', '—', T('electrode', cfg.electrode), cfg.electrode === 'unconfirmed' ? pill('warn', 'à confirmer') : pill('ok', 'confirmé'),
            btn('Modifier…', stopped(openProfileEditor))),
        row('Médiane de contrôle / lissage', '—', 'fenêtre ' + (cfg.median_window | 0) + ' · affichage ' + fmt((cfg.ui_smoothing_ms || 0) / 1000, 0) + ' s',
            pill('', 'application'), null),
        row('Compensation / facteur TDS', 'non documenté', 'non configurable', pill('', '—'), null)));
    const banners = [];
    if (doc.outcome_unknown) {
      banners.push(h('div', { class: 'notice bad' },
        h('strong', { text: 'Issue inconnue. ' }),
        'Une écriture n’a pas pu être confirmée ni infirmée. Le dosage reste bloqué jusqu’à une décision explicite, après inspection des mesures ou une recherche du capteur. ',
        h('button', { class: 'small', type: 'button', onclick: stopped(openResolveUnknown) }, 'Décider…')));
    }
    if (pend) {
      banners.push(h('div', { class: 'notice warn', text: 'Changement en attente : ' + pend.kind + ' · ' + T('sopstate', pend.state) +
        ' · ancien ' + pend.old.address + '@' + pend.old.baud + ' → demandé ' + pend.requested.address + '@' + pend.requested.baud }));
    }
    const disc = doc.discovery || {};
    const discLine = disc.running || (disc.found && disc.found.length)
      ? h('div', { class: 'small', text: (disc.running ? 'Recherche en cours : ' + disc.probes + ' / ' + disc.total + ' essais. ' : 'Dernière recherche : ') +
          (disc.found && disc.found.length ? 'répond : ' + disc.found.map((f) => 'adresse ' + f.address + ' à ' + f.baud + ' bauds').join(', ') : 'aucune réponse pour l’instant') })
      : null;
    const actions = h('div', { class: 'row', style: 'margin-top:10px' },
      btn('Tester la liaison', () => sensorOp('test_link', {}, 'Liaison vérifiée')),
      btn('Relire les paramètres', () => sensorOp('read_config', {}, 'Paramètres relus')),
      disc.running ? btn('Arrêter la recherche', () => sensorOp('discover_cancel', {}))
        : btn('Rechercher le capteur…', stopped(openDiscovery)),
      btn('Réglages côté nœud…', stopped(openHostTuple)),
      btn('Lire l’adresse (0xFE)…', stopped(openVendorQuery)),
      btn('Test du rapport actif…', stopped(openReportingTest)));
    const card = h('article', { class: 'card' }, h('h2', { text: 'Communication RS-485 / Modbus RTU' }),
      banners, h('div', { class: 'table-scroll' }, table), discLine, actions,
      h('details', { class: 'help' }, h('summary', { text: 'Aide' }),
        h('p', { class: 'small', text: 'Lire et écrire un réglage sont deux opérations distinctes : « Réglages côté nœud » change seulement ce que le nœud utilise ; « Changer… » écrit dans le capteur avec l’ancien réglage, puis vérifie avec le nouveau, un paramètre à la fois, sans jamais réessayer une écriture à l’aveugle.' }),
        h('p', { class: 'small', text: 'Parité : le tableau du manuel imprime « 0 : impaire / 1 : impaire / 2 : paire » alors que le code 0 est documenté comme « aucune ». Le code 0 est lu comme aucune ; impaire/paire ne s’écrivent qu’avec une capacité confirmée par le fournisseur.' }),
        h('p', { class: 'small', text: 'Adresses : 1 à 247 sont les choix interopérables ; 248 à 253 sont une extension propre à ce capteur, proposée seulement sous l’option avancée. L’adresse 0 n’est jamais utilisée.' })));
    fill(host, card);
  }

  function openSerialChange(what) {
    const doc = sensor.doc || {};
    const cfg = cfgObj('sensor') || {};
    const cur = doc.host || {};
    openOverlay(what === 'address' ? 'Adresse du capteur' : (what === 'baud' ? 'Débit du capteur' : 'Parité du capteur'), (body) => {
      let input;
      if (what === 'address') {
        input = h('input', { type: 'number', min: '1', max: cfg.extended_address ? '253' : '247', value: String(cur.address) });
      } else if (what === 'baud') {
        input = h('select', {}, [4800, 9600, 19200, 57600, 115200].map((b) => h('option', { value: String(b), text: b + ' bauds' })));
        input.value = String(cur.baud);
      } else {
        input = h('select', {}, ['none', 'odd', 'even'].map((p) => h('option', { value: p, text: T('parity', p) })));
        input.value = cur.parity;
      }
      const single = h('input', { type: 'checkbox' });
      add(body,
        h('p', { class: 'small', text: 'Un seul paramètre par opération. La demande est envoyée une fois avec le réglage actuel ; le nœud bascule ensuite sur le nouveau réglage et ne valide qu’après relecture. Sans réponse, il vérifie l’ancien réglage et annonce honnêtement « issue inconnue » si aucun ne répond.' }),
        h('div', { class: 'field' }, h('label', { text: 'Nouvelle valeur' }), input),
        h('label', { class: 'switch' }, single, h('span', { text: 'Seul ce capteur est raccordé au bus, et la session est arrêtée' })));
      body._f = { input, single };
    }, async () => {
      const f = $('#overlay-body')._f;
      if (!f.single.checked) { overlayError('Confirmez la cible.'); return false; }
      const op = what === 'address' ? 'set_address' : (what === 'baud' ? 'set_baud' : 'set_parity');
      const value = what === 'parity' ? f.input.value : Number(f.input.value);
      const r = await sensorOp(op, { value }, 'Réglage vérifié');
      return r.ok;
    }, { saveLabel: 'Écrire' });
  }

  function openWiring() {
    const cfg = cfgObj('sensor');
    if (!cfg) return;
    openOverlay('Câblage du transceiver RS-485', (body) => {
      const prof = h('select', {}, ['unconfirmed', 'auto_direction', 'manual_de_re'].map((k) => h('option', { value: k, text: T('xcvr', k) })));
      prof.value = cfg.transceiver;
      const tx = h('select', {}, [23, 18].map((p) => h('option', { value: String(p), text: 'GPIO' + p })));
      tx.value = String(cfg.tx_pin);
      const inst = (state.config && state.config.hardware && state.config.hardware.rs485_pins &&
                    state.config.hardware.rs485_pins.installed) || null;
      const allowed = (state.config && state.config.hardware && state.config.hardware.rs485_pins && state.config.hardware.rs485_pins.direction_allowed) || [13, 14, 19, 21, 22, 33];
      const de = h('select', {}, [h('option', { value: '', text: '— aucune —' })].concat(allowed.map((p) => h('option', { value: String(p), text: 'GPIO' + p }))));
      de.value = cfg.de_pin === null || cfg.de_pin === undefined ? '' : String(cfg.de_pin);
      const level = h('select', {}, [h('option', { value: '1', text: 'DE/RE haut pour émettre' }), h('option', { value: '0', text: 'DE/RE bas pour émettre' })]);
      level.value = cfg.de_active_high ? '1' : '0';
      const check = h('input', { type: 'checkbox' });
      add(body,
        h('p', { class: 'small', text: 'GPIO18 et GPIO23 sont des broches UART de l’ESP32, pas les lignes A/B : un transceiver UART–RS-485 à logique 3,3 V doit se trouver entre l’ESP32 et le capteur. Le bus n’est utilisé qu’une fois ce câblage confirmé.' }),
        inst ? h('p', { class: 'small', text: 'Montage installé : ' + T('xcvr', inst.transceiver).toLowerCase() + ', TXD du convertisseur sur GPIO' + inst.tx_pin +
          ' (TX de l’ESP32), RXD du convertisseur sur GPIO' + inst.rx_pin + ' (RX de l’ESP32), aucune sortie DE/RE.' }) : null,
        h('div', { class: 'form-grid' },
          h('div', { class: 'field' }, h('label', { text: 'Transceiver' }), prof),
          h('div', { class: 'field' }, h('label', { text: 'TX de l’ESP32 (vers l’entrée TXD/DI du module)' }), tx),
          h('div', { class: 'field' }, h('label', { text: 'Sortie de direction DE//RE' }), de),
          h('div', { class: 'field' }, h('label', { text: 'Niveau actif' }), level)),
        h('p', { class: 'small faint', text: 'RX est l’autre broche (depuis la sortie RXD/RO du module). Selon le fabricant, TXD désigne l’entrée ou la sortie du module : seule une réponse valide du capteur confirme le sens. La direction automatique n’est valable que si le module commute réellement seul. GPIO17, les sorties de pompe et les anciennes entrées analogiques ne sont jamais proposés.' }),
        h('label', { class: 'switch' }, check, h('span', { text: 'J’ai vérifié ce câblage sur le montage réel (A/B, alimentation 9–24 V, masse/isolation)' })));
      body._f = { prof, tx, de, level, check };
    }, async () => {
      const f = $('#overlay-body')._f;
      if (f.prof.value !== 'unconfirmed' && !f.check.checked) { overlayError('Confirmez la vérification du câblage.'); return false; }
      const txPin = Number(f.tx.value);
      const values = {
        transceiver: f.prof.value, tx_pin: txPin, rx_pin: txPin === 18 ? 23 : 18,
        de_pin: f.de.value === '' ? null : Number(f.de.value), de_active_high: f.level.value === '1',
      };
      const r = await saveConfig('sensor', values, 'Câblage enregistré');
      if (!r.ok) { overlayError(r.reason || 'Refusé'); return false; }
      return true;
    });
  }

  function openAcquisition() {
    const cfg = cfgObj('sensor');
    if (!cfg) return;
    openOverlay('Acquisition et qualification', (body) => {
      const f = {};
      const num = (key, label, step) => {
        f[key] = h('input', { type: 'number', step: step || '1', value: String(cfg[key]) });
        return h('div', { class: 'field' }, h('label', { text: label }), f[key]);
      };
      add(body,
        h('p', { class: 'small', text: 'Réglages de l’application, pas du capteur. Le nœud refuse un ensemble incohérent : la requête, le délai de réponse, les reprises et la récupération doivent tenir dans une période de scrutation, et la fraîcheur doit valoir au moins deux périodes sans dépasser 10 s.' }),
        h('div', { class: 'form-grid' },
          num('poll_period_ms', 'Période de scrutation (ms, 500–5000)'),
          num('response_timeout_ms', 'Délai de réponse (ms, 100–1000)'),
          num('read_retries', 'Reprises de lecture (0–2)'),
          num('freshness_ms', 'Fraîcheur maximale (ms)'),
          num('fail_cycles', 'Échecs consécutifs → hors ligne'),
          num('ready_polls', 'Lectures valides → prêt'),
          num('settle_s', 'Stabilisation au démarrage (s)'),
          num('median_window', 'Fenêtre de médiane (1 ou 3)'),
          num('ui_smoothing_ms', 'Lissage de l’affichage (ms, 0–10000)')));
      body._f = f;
    }, async () => {
      const f = $('#overlay-body')._f;
      const values = {};
      for (const k of Object.keys(f)) values[k] = Number(f[k].value);
      const r = await saveConfig('sensor', values, 'Réglages enregistrés');
      if (!r.ok) { overlayError(r.reason || 'Refusé'); return false; }
      return true;
    });
  }

  function openDiscovery() {
    openOverlay('Rechercher le capteur', (body) => {
      add(body, h('p', { class: 'small', text: 'Des lectures seules, bornées et annulables : d’abord le réglage enregistré et le réglage d’usine (adresse 1, 9600 bauds, 8N1), puis les adresses 1 à 247 à chaque débit pris en charge. La recherche s’arrête si plusieurs capteurs répondent et rapporte ce qui a réellement répondu. Le dosage reste bloqué pendant la recherche.' }));
    }, async () => {
      const r = await sensorOp('discover', {}, 'Recherche terminée');
      return r.ok;
    }, { saveLabel: 'Lancer' });
  }

  function openHostTuple() {
    const cur = (sensor.doc && sensor.doc.host) || { address: 1, baud: 9600, parity: 'none' };
    openOverlay('Réglages côté nœud', (body) => {
      const addr = h('input', { type: 'number', min: '1', max: '253', value: String(cur.address) });
      const baud = h('select', {}, [4800, 9600, 19200, 57600, 115200].map((b) => h('option', { value: String(b), text: b + ' bauds' })));
      baud.value = String(cur.baud);
      const par = h('select', {}, ['none', 'odd', 'even'].map((p) => h('option', { value: p, text: T('parity', p) })));
      par.value = cur.parity;
      add(body,
        h('p', { class: 'small', text: 'Change seulement ce que le nœud utilise pour parler au capteur, sans rien écrire dans le capteur. Le nouveau réglage n’est conservé que si le capteur y répond.' }),
        h('div', { class: 'form-grid' },
          h('div', { class: 'field' }, h('label', { text: 'Adresse' }), addr),
          h('div', { class: 'field' }, h('label', { text: 'Débit' }), baud),
          h('div', { class: 'field' }, h('label', { text: 'Parité' }), par)));
      body._f = { addr, baud, par };
    }, async () => {
      const f = $('#overlay-body')._f;
      const r = await sensorOp('set_host_tuple', { address: Number(f.addr.value), baud: Number(f.baud.value), parity: f.par.value }, 'Réglages confirmés');
      return r.ok;
    }, { saveLabel: 'Essayer' });
  }

  function openVendorQuery() {
    openOverlay('Lire l’adresse (requête 0xFE)', (body) => {
      const check = h('input', { type: 'checkbox' });
      add(body,
        h('p', { class: 'small', text: 'La requête 0xFE est une extension du fabricant, pas une diffusion Modbus. Elle n’est autorisée qu’avec un seul capteur sur le bus, et ne sert qu’à lire l’adresse.' }),
        h('label', { class: 'switch' }, check, h('span', { text: 'Un seul capteur est raccordé au bus' })));
      body._f = { check };
    }, async () => {
      const f = $('#overlay-body')._f;
      if (!f.check.checked) { overlayError('Confirmez qu’un seul capteur est raccordé.'); return false; }
      const r = await sensorOp('vendor_address_query', { confirm: true }, 'Adresse lue');
      return r.ok;
    }, { saveLabel: 'Lire' });
  }

  function openReportingTest() {
    const active = sensor.doc && sensor.doc.reporting_test && sensor.doc.reporting_test.active;
    if (active) {
      sensorOp('reporting_test_stop', {}, 'Rapport actif remis à 0');
      return;
    }
    openOverlay('Test du rapport actif (diagnostic)', (body) => {
      const sec = h('input', { type: 'number', min: '1', max: '65535', value: '2' });
      add(body,
        h('p', { class: 'small', text: 'Maintenance seulement : le dosage est désactivé et la scrutation suspendue. Les trames reçues sont capturées telles quelles dans la trace, sans être interprétées : le manuel ne documente pas leur format. À la fin, 0 est réécrit et vérifié avant de reprendre la scrutation.' }),
        h('div', { class: 'field' }, h('label', { text: 'Intervalle de rapport (s)' }), sec));
      body._f = { sec };
    }, async () => {
      const r = await sensorOp('reporting_test_start', { value: Number($('#overlay-body')._f.sec.value) }, 'Test du rapport lancé');
      return r.ok;
    }, { saveLabel: 'Lancer' });
  }

  function openResolveUnknown() {
    openOverlay('Décider d’une issue inconnue', (body) => {
      const check = h('input', { type: 'checkbox' });
      add(body,
        h('p', { class: 'small', text: 'Une commande a peut-être été exécutée par le capteur, sans confirmation. Rien n’est réessayé ni annulé automatiquement. Après avoir inspecté les mesures (et, pour un étalonnage, vérifié une solution de référence), vous pouvez clore cette incertitude ; les mesures se requalifient ensuite.' }),
        h('label', { class: 'switch' }, check, h('span', { text: 'J’ai inspecté les mesures et j’accepte l’état actuel du capteur' })));
      body._f = { check };
    }, async () => {
      if (!$('#overlay-body')._f.check.checked) { overlayError('Confirmez la décision.'); return false; }
      const r = await sensorOp('resolve_unknown', { confirm: true }, 'Décision enregistrée');
      return r.ok;
    }, { saveLabel: 'Clore l’incertitude' });
  }

  // ---- Étalonnage ------------------------------------------------------------
  const PH_POINTS = [{ point: 1, label: '4,00' }, { point: 2, label: '6,86' }, { point: 3, label: '9,18' }];

  function calStartCard(kind, doc) {
    const e = doc.electrode || {};
    const isPh = kind === 'ph';
    const card = h('article', { class: 'card cal-start' },
      h('h2', { text: isPh ? 'Sonde pH' : 'Électrode EC' }),
      isPh
        ? h('p', { class: 'small', text: 'Étalons pris en charge par la commande du capteur : pH 4,00 → 6,86 → 9,18, dans cet ordre. Les tampons 7,00 et 10,01 ne sont pas acceptés.' })
        : h('p', { class: 'small', text: e.confirmed
            ? 'Étalon exigé par le manuel pour ce profil : ' + fmt(e.calibration_standard_us_cm, e.calibration_standard_us_cm < 1000 ? 1 : 0) + ' µS/cm (' + fmt(e.calibration_standard_us_cm / 1000, e.calibration_standard_us_cm < 1000 ? 4 : 3) + ' mS/cm). L’étalon courant de 1413 µS/cm ne le remplace pas.'
            : 'Confirmez d’abord le profil d’électrode : l’étalon en dépend.' }),
      h('div', { class: 'small faint', text: lastCalibrationText(doc, kind) }),
      h('div', { class: 'row', style: 'margin-top:8px' },
        h('button', {
          class: 'primary small', type: 'button', disabled: !isPh && !e.confirmed,
          onclick: (ev) => { if (guardStopped(ev.target.closest('.card'))) openCalBegin(kind); },
        }, isPh ? 'Étalonner le pH…' : 'Étalonner l’EC…')));
    return card;
  }

  function openCalBegin(kind) {
    openOverlay(kind === 'ph' ? 'Étalonnage pH' : 'Étalonnage EC', (body) => {
      const note = h('input', { type: 'text', maxlength: '23', placeholder: 'lot, certificat, péremption' });
      const unc = h('input', { type: 'number', step: '0.1', min: '0', placeholder: 'facultatif' });
      add(body,
        h('p', { class: 'small', text: 'Le dosage est bloqué pendant toute la procédure, y compris depuis un autre navigateur. Les lectures continuent pour l’assistant mais n’entrent jamais dans la régulation ni dans les courbes du réservoir.' }),
        kind === 'ec' ? h('p', { class: 'small', text: 'Préparation (manuel) : tremper l’électrode au moins une heure dans l’eau du robinet, rincer à l’eau distillée, immerger dans l’étalon, agiter doucement et attendre au moins une minute. Avant la première utilisation : un jour de trempage.' }) : null,
        h('div', { class: 'field' }, h('label', { text: 'Note sur l’étalon' }), note),
        kind === 'ec' ? h('div', { class: 'field' }, h('label', { text: 'Incertitude déclarée de l’étalon (µS/cm)' }), unc) : null);
      body._f = { note, unc };
    }, async () => {
      const f = $('#overlay-body')._f;
      const fields = { kind, note: f.note.value.trim() };
      if (kind === 'ec' && f.unc.value !== '') fields.uncertainty_us_cm = Number(f.unc.value);
      const r = await sensorOp('calibration_begin', fields, 'Étalonnage ouvert');
      return r.ok;
    }, { saveLabel: 'Commencer' });
  }

  function stabilityBlock(c, kind) {
    const s = c.stability || {};
    const dec = kind === 'ph' ? 3 : 2;
    const unit = kind === 'ph' ? ' pH' : ' µS/cm';
    const pct = Math.max(0, Math.min(100, s.window_s ? (s.span_s / s.window_s) * 100 : 0));
    return h('div', { class: 'cal-stability' },
      h('div', { class: 'row' },
        h('span', { class: 'pill ' + (s.stable ? 'ok' : 'warn'), text: s.stable ? 'Stable' : 'Pas encore stable' }),
        h('span', { class: 'small faint', text: (s.samples | 0) + ' / ' + (s.min_samples | 0) + ' lectures · ' + (s.span_s | 0) + ' / ' + (s.window_s | 0) + ' s' })),
      h('div', { class: 'bar' }, h('span', { style: 'width:' + pct + '%' })),
      h('div', { class: 'small', text: 'moyenne ' + (isNum(s.mean) ? fmt(s.mean, dec) + unit : '—') +
        ' · écart ' + (isNum(s.spread) ? fmt(s.spread, dec) : '—') + ' (≤ ' + fmt(s.spread_limit, dec) + ')' +
        ' · température ' + (isNum(s.temperature_spread_c) ? fmt(s.temperature_spread_c, 2) : '—') + ' (≤ ' + fmt(s.temperature_spread_limit_c, 2) + ' °C)' }),
      h('div', { class: 'small faint', text: 'Critères de l’application, pas une spécification du capteur.' }));
  }

  function renderWizard(host, doc) {
    const c = doc.calibration || {};
    const kind = c.kind;
    const d = live() || {};
    const s = d.sensors || {};
    const chKey = kind === 'ph' ? 'ph' : 'ec_ms_cm';
    const reading = s[chKey] || {};
    const temp = s.temperature_c || {};
    const steps = c.steps || [];
    const verifying = !!c.verifying;
    let next = null;
    if (kind === 'ph') next = PH_POINTS.find((p) => (steps[p.point - 1] || {}).result !== 'verified') || null;
    const panel = h('article', { class: 'card wizard' },
      h('div', { class: 'row' },
        h('h2', { class: 'grow', text: kind === 'ph' ? 'Étalonnage pH en cours' : 'Étalonnage EC en cours' }),
        c.lease_expired ? h('span', { class: 'pill warn', text: c.restored_after_reset ? 'repris après redémarrage' : 'bail expiré' }) : null),
      c.lease_expired ? h('p', { class: 'small', text: c.restored_after_reset
        ? 'Le nœud a redémarré pendant l’étalonnage : les étapes enregistrées sont affichées, aucune commande n’a été rejouée. Terminez en confirmant que les sondes sont replacées.'
        : 'La page n’a plus donné signe de vie : les actions non envoyées ont été annulées. Les sondes restent protégées tant que l’étalonnage n’est pas terminé.' }) : null);
    if (kind === 'ph') {
      add(panel, h('ol', { class: 'cal-steps' }, PH_POINTS.map((p) => {
        const st = steps[p.point - 1] || {};
        return h('li', { class: st.result || 'none' },
          h('strong', { text: 'pH ' + p.label }), ' — ', T('calres', st.result || 'none'),
          isNum(st.before) ? ' · avant ' + fmt(st.before, 2) : '', isNum(st.after) ? ' · après ' + fmt(st.after, 2) : '');
      })));
    } else {
      const st = steps[0] || {};
      add(panel, h('div', { class: 'small', text: 'Commande EC : ' + T('calres', st.result || 'none') +
        (isNum(st.before) ? ' · avant ' + fmt(st.before, 2) + ' µS/cm' : '') + (isNum(st.after) ? ' · après ' + fmt(st.after, 2) + ' µS/cm' : '') }));
    }
    add(panel, h('div', { class: 'row cal-live' },
      h('div', { class: 'value' }, isNum(reading.value) ? fmt(reading.value, kind === 'ph' ? 2 : 3) : '—',
        h('span', { class: 'unit', text: kind === 'ph' ? 'pH' : 'mS/cm' })),
      h('span', { class: 'small faint', text: 'température ' + (isNum(temp.value) ? fmt(temp.value, 1) + ' °C' : '—') + ' · âge ' + ageText(reading.age_ms) })));
    add(panel, stabilityBlock(c, kind));
    let instruction;
    let commandBtn = null;
    if (verifying) {
      instruction = 'Commande acquittée par le capteur. Vérification : attente d’une nouvelle lecture stable dans le même étalon (tolérance ' +
        (kind === 'ph' ? '± ' + fmt(c.ph_verify_tolerance, 2) + ' pH' : '± ' + fmt(c.ec_verify_tolerance_us_cm, 0) + ' µS/cm') + ', contrôle opérationnel, pas une certification).';
    } else if (kind === 'ph' && next) {
      instruction = 'Rincer la sonde à l’eau distillée ou déminéralisée, l’immerger dans le tampon pH ' + next.label + ', puis attendre une lecture stable. La lecture n’a pas besoin d’égaler le tampon avant la commande.';
      commandBtn = h('button', {
        class: 'primary', type: 'button', disabled: !(c.stability && c.stability.stable) || c.lease_expired,
        onclick: async () => {
          const ok = await confirmDialog('Envoyer la commande pH ' + next.label, 'La commande est envoyée une seule fois. Une réponse perdue laisse une issue inconnue, jamais une réussite supposée.');
          if (ok) sensorOp('calibration_point', { point: next.point }, 'Lecture vérifiée');
        },
      }, 'Envoyer la commande pH ' + next.label);
    } else if (kind === 'ec') {
      const imm = c.immersed_s;
      const wait = c.immersion_wait_s | 0;
      if (!isNum(imm)) {
        instruction = 'Après la préparation, immergez l’électrode dans l’étalon puis confirmez : la stabilité ne compte qu’après ' + wait + ' s.';
        commandBtn = h('button', { class: 'small', type: 'button', onclick: () => sensorOp('calibration_immersed', {}, 'Immersion enregistrée') }, 'Électrode immergée dans l’étalon');
      } else {
        instruction = imm < wait ? 'Immergée depuis ' + imm + ' s : encore ' + (wait - imm) + ' s avant d’évaluer la stabilité.'
          : 'Immergée depuis ' + imm + ' s. Envoyez la commande quand la lecture est stable.';
        commandBtn = h('button', {
          class: 'primary', type: 'button', disabled: !(c.stability && c.stability.stable) || imm < wait || c.lease_expired,
          onclick: async () => {
            const ok = await confirmDialog('Envoyer la commande EC', 'Une seule transmission. Une réponse perdue laisse une issue inconnue.');
            if (ok) sensorOp('calibration_point', { point: 0 }, 'Lecture vérifiée');
          },
        }, 'Envoyer la commande EC');
      }
    } else {
      instruction = 'Les trois points sont vérifiés. Rincez les sondes, replacez-les dans le réservoir, puis terminez.';
    }
    add(panel, h('p', { class: 'small', text: instruction }), commandBtn ? h('div', { class: 'row' }, commandBtn) : null,
      h('div', { class: 'row', style: 'margin-top:10px' },
        h('button', { class: 'small', type: 'button', onclick: () => endCalibration(false) }, 'Terminer…'),
        h('button', { class: 'small danger', type: 'button', onclick: () => endCalibration(true) }, 'Annuler l’étalonnage…')),
      h('p', { class: 'small faint', text: 'La température n’a pas de commande d’étalonnage : elle est affichée en lecture seule.' }));
    fill(host, h('div', { class: 'cal-wrap' }, panel, historyCard(doc)));
  }

  async function endCalibration(cancel) {
    const ok = await confirmDialog(cancel ? 'Annuler l’étalonnage' : 'Terminer l’étalonnage',
      'Les sondes sont-elles rincées et replacées dans le réservoir ? Les mesures se requalifient ensuite (au moins 20 s) avant que le dosage soit possible ; aucune session ne démarre seule.');
    if (!ok) return;
    sensorOp(cancel ? 'calibration_cancel' : 'calibration_finish', { confirm: true }, cancel ? 'Étalonnage annulé' : 'Étalonnage terminé');
  }

  function historyCard(doc) {
    const hist = (doc.calibration && doc.calibration.history) || [];
    const reminder = doc.calibration ? doc.calibration.reminder_days : null;
    return h('article', { class: 'card' }, h('h2', { text: 'Historique (enregistré par le contrôleur)' }),
      hist.length === 0 ? h('p', { class: 'small faint', text: 'Aucun étalonnage enregistré.' })
        : h('div', { class: 'table-scroll' }, h('table', { class: 'comm-table' },
          h('thead', {}, h('tr', {}, ['Date', 'Mesure', 'Étalon', 'Avant', 'Après', 'Résultat', 'Note'].map((t) => h('th', { text: t })))),
          h('tbody', {}, hist.map((r) => h('tr', {},
            h('td', { text: isNum(r.utc_ms) ? new Date(r.utc_ms).toLocaleString('fr-CA') : 'inconnue (démarrage ' + r.boot_seq + ')' }),
            h('td', { text: r.kind === 'ph' ? 'pH' : 'EC' }),
            h('td', { text: r.kind === 'ph' ? fmt(r.reference, 2) : fmt(r.reference, 0) + ' µS/cm' }),
            h('td', { text: isNum(r.before) ? fmt(r.before, 2) : '—' }),
            h('td', { text: isNum(r.after) ? fmt(r.after, 2) : '—' }),
            h('td', { text: T('calres', r.result) }),
            h('td', { text: r.note || '' })))))),
      isNum(reminder) && reminder > 0 ? h('p', { class: 'small faint', text: 'Rappel local : tous les ' + reminder + ' jours (le manuel suggère environ trois mois). Ce n’est pas un registre du capteur.' }) : null);
  }

  function renderSensorCal(host, doc) {
    const c = doc.calibration || {};
    if (c.active) return renderWizard(host, doc);
    fill(host, h('div', { class: 'cal-wrap' },
      h('div', { class: 'cal-pair' }, calStartCard('ph', doc), calStartCard('ec', doc)),
      historyCard(doc)));
  }

  // ---- Diagnostics -----------------------------------------------------------
  function renderSensorDiag(host, doc) {
    const g = sensor.diag || {};
    const d = live() || {};
    const s = d.sensors || {};
    const net = d.network || {};
    const counters = g.counters || {};
    const uart = g.uart || {};
    const lat = g.latency_ms || {};
    const kv = (k, v) => [h('dt', { text: k }), h('dd', { text: v === undefined || v === null ? '—' : String(v) })];
    const linkCard = h('article', { class: 'card' }, h('h2', { text: 'Liaison' }),
      h('dl', { class: 'kv' },
        kv('État', T('link', g.link || s.link)),
        kv('Dernière trame valide', ageText(g.last_valid_frame_age_ms)),
        kv('Scrutation', (g.poll_period_ms || '—') + ' ms · délai ' + (g.response_timeout_ms || '—') + ' ms · reprises ' + (g.read_retries | 0)),
        kv('UART effectif', (uart.port || '—') + ' · ' + (uart.baud || '—') + ' bauds ' + (uart.framing || '') + ' · silence ' + (uart.inter_frame_us || '—') + ' µs'),
        kv('Requêtes / réponses valides', (counters.requests | 0) + ' / ' + (counters.valid_replies | 0)),
        kv('Délais dépassés', counters.timeouts | 0),
        kv('Erreurs CRC', counters.crc_errors | 0),
        kv('Adresse / fonction / longueur', (counters.wrong_address | 0) + ' / ' + (counters.wrong_function | 0) + ' / ' + (counters.wrong_length | 0)),
        kv('Écho incorrect / octets en trop / tronquées', (counters.wrong_echo | 0) + ' / ' + (counters.extra_bytes | 0) + ' / ' + (counters.truncated_frames | 0)),
        kv('Exceptions Modbus', (counters.modbus_exceptions | 0) + (isNum(g.last_exception) ? ' (dernière : ' + g.last_exception + ')' : '')),
        kv('Parité / trame / débordement UART', (uart.parity_errors | 0) + ' / ' + (uart.framing_errors | 0) + ' / ' + (uart.overflows | 0)),
        kv('Latence', 'dernière ' + (isNum(lat.last) ? fmt(lat.last, 1) : '—') + ' ms · max ' + (isNum(lat.max) ? fmt(lat.max, 1) : '—') + ' ms'),
        kv('Reconnexions', counters.reconnects | 0)));
    const ctl = s.control || {};
    const qualCard = h('article', { class: 'card' }, h('h2', { text: 'Qualité des mesures' }),
      h('dl', { class: 'kv' },
        kv('État de mesure', T('mstate', s.state)),
        Object.keys(CH).map((k) => kv(CH[k].name, T('quality', (g.channel_quality || {})[k] || (s[k] || {}).quality))),
        kv('Aptitude pH / EC', T('sgate', (s.gates || {}).ph) + ' / ' + T('sgate', (s.gates || {}).ec)),
        kv('Valeur de contrôle pH', isNum(ctl.ph) ? fmt(ctl.ph, 2) + ' (médiane ; affichée : ' + (isNum((s.ph || {}).value) ? fmt(s.ph.value, 2) : '—') + ')' : '—'),
        kv('Valeur de contrôle EC', isNum(ctl.ec_ms_cm) ? fmt(ctl.ec_ms_cm, 3) + ' mS/cm (médiane)' : '—'),
        kv('Lectures valides consécutives', s.consecutive_good | 0),
        kv('Arrêts sur défaut capteur', ((s.fault || {}).stops_since_boot | 0) + (isNum((s.fault || {}).max_stop_latency_ms) ? ' · latence max ' + fmt(s.fault.max_stop_latency_ms, 1) + ' ms' : ''))));
    const netCard = h('article', { class: 'card' }, h('h2', { text: 'Réseau et journalisation (séparés du capteur)' }),
      h('dl', { class: 'kv' },
        kv('Wi-Fi', T('netphase', net.phase)),
        kv('Journalisation PC', net.pc_logging ? (net.pc_logging.enabled ? T('collector', net.pc_logging.collector) : 'désactivée') : '—')),
      h('p', { class: 'small faint', text: 'Une perte du Wi-Fi ou du PC n’arrête ni l’acquisition ni la régulation locales.' }));
    const lastOp = g.last_configuration_operation;
    const opCard = h('article', { class: 'card' }, h('h2', { text: 'Dernière opération de configuration' }),
      lastOp ? h('div', { class: 'small', text: T('sop', lastOp.type) + ' · ' + T('sopstate', lastOp.state) + (lastOp.code ? ' · ' + T('code', lastOp.code) : '') + (lastOp.detail ? ' — ' + lastOp.detail : '') + ' · ' + lastOp.transmissions + ' transmission(s)' })
        : h('div', { class: 'small faint', text: 'aucune' }));
    const traceRows = (g.trace || []).map((t) => h('tr', {}, h('td', { class: 'mono', text: String(t.t_ms) }), h('td', { text: t.dir }), h('td', { class: 'mono', text: t.hex })));
    const traceCard = h('article', { class: 'card' },
      h('div', { class: 'row' }, h('h2', { class: 'grow', text: 'Trace brute' }),
        h('button', { class: 'small', type: 'button', onclick: () => sensorOp('trace', { on: !g.trace_enabled }, g.trace_enabled ? 'Trace arrêtée' : 'Trace activée') },
          g.trace_enabled ? 'Arrêter la trace' : 'Activer la trace (10 min)')),
      h('p', { class: 'small faint', text: 'Désactivée par défaut ; tampon circulaire borné ; horodatage monotone du nœud.' }),
      traceRows.length ? h('div', { class: 'table-scroll' }, h('table', { class: 'comm-table trace' },
        h('thead', {}, h('tr', {}, h('th', { text: 't (ms)' }), h('th', { text: 'sens' }), h('th', { text: 'octets' }))),
        h('tbody', {}, traceRows))) : null);
    const issues = h('article', { class: 'card' }, h('h2', { text: 'Points connus du manuel' }),
      h('ul', { class: 'small' },
        h('li', { text: 'Tableau de parité défectueux (« 0 : impaire / 1 : impaire / 2 : paire ») : le code 0 est lu comme « aucune ».' }),
        h('li', { text: 'La réponse d’exemple p. 21 imprime un CRC 23 70 erroné ; le CRC correct est 87 BC. Une trame portant 23 70 est rejetée.' }),
        h('li', { text: 'Échelle K = 0,1 (0,01 µS/cm par compte) à vérifier à la mise en service avec une solution connue.' }),
        h('li', { text: 'Base de compensation en température de l’EC Modbus non documentée : la valeur n’est pas étiquetée EC25.' }),
        h('li', { text: 'Format des trames du rapport actif non documenté : elles ne servent jamais à la régulation.' })),
      h('h3', { text: 'Dépannage' }),
      h('ul', { class: 'small' },
        h('li', { text: 'Aucune réponse : alimentation 9–24 V, A/B (le nom peut être inversé selon le module), TX/RX, profil du transceiver, adresse et débit (Rechercher le capteur).' }),
        h('li', { text: 'Erreurs CRC : paire torsadée, terminaison en bout de bus, polarisation, masse/référence selon l’isolation du transceiver.' }),
        h('li', { text: 'Trame incorrecte : débit ou parité différents de part et d’autre (8N1 par défaut).' }),
        h('li', { text: 'Plage incohérente : profil d’électrode à vérifier sur l’étiquette.' }),
        h('li', { text: 'Mesure périmée : liaison dégradée, scrutation suspendue par une opération de maintenance, ou capteur débranché.' })));
    fill(host, h('div', { class: 'diag-grid' }, linkCard, qualCard, netCard, opCard, traceCard, issues));
  }

  // Ce que la vue affiche, sans les âges qui changent à chaque seconde : la
  // vue n'est reconstruite que si son contenu change, et jamais pendant
  // qu'un bouton est enfoncé ou qu'une fenêtre est ouverte -- un clic ne doit
  // jamais tomber entre deux versions du même bouton.
  let pointerDown = false;
  document.addEventListener('pointerdown', () => { pointerDown = true; }, true);
  document.addEventListener('pointerup', () => { setTimeout(() => { pointerDown = false; }, 0); }, true);
  document.addEventListener('pointercancel', () => { pointerDown = false; }, true);

  function sensorSignature(doc) {
    const d = live() || {};
    const strip = (o) => JSON.stringify(o, (k, v) => (k === 'age_ms' || k === 'read_age_ms' || k === 'mono_s' ? undefined : v));
    switch (sensor.view) {
      case 'measures': return strip([doc.electrode, doc.calibration && doc.calibration.history, d.sensors, cfgObj('sensor')]);
      case 'comm': return strip([doc.host, doc.observed, doc.hardware, doc.pending_change, doc.discovery, doc.outcome_unknown,
        doc.reporting_verified_off, doc.reporting_test, cfgObj('sensor'), d.batch && d.batch.active]);
      case 'cal': return strip([doc.calibration, doc.electrode, d.sensors && d.sensors.ph, d.sensors && d.sensors.ec_ms_cm,
        d.sensors && d.sensors.temperature_c, d.batch && d.batch.active]);
      default: return strip([sensor.diag, d.sensors, d.network && d.network.phase]);
    }
  }

  function renderSensor(force) {
    for (const b of $$('#sensor-subtabs button')) b.classList.toggle('active', b.dataset.view === sensor.view);
    setSensorStatus(sensor.status, sensor.statusBad);
    const host = $('#sensor-view');
    if (!host) return;
    const doc = sensor.doc;
    if (!doc) {
      fill(host, h('p', { class: 'faint', text: 'Lecture de l’état du capteur…' }));
      loadSensor(sensor.view === 'diag');
      return;
    }
    if (force !== true && (pointerDown || $$('dialog').some((x) => x.open))) return;
    const sig = sensor.view + '|' + sensorSignature(doc);
    if (force !== true && sig === sensor.lastSig) return;
    sensor.lastSig = sig;
    switch (sensor.view) {
      case 'comm': renderSensorComm(host, doc); break;
      case 'cal': renderSensorCal(host, doc); break;
      case 'diag': renderSensorDiag(host, doc); break;
      default: renderSensorMeasures(host, doc); break;
    }
  }

  function showSensorView(view) {
    sensor.view = ['measures', 'comm', 'cal', 'diag'].indexOf(view) >= 0 ? view : 'measures';
    renderSensor(true);
    if (sensor.view === 'diag') loadSensor(true);
  }

  // Acquitter un défaut capteur rétabli : efface le verrou, ne démarre rien.
  async function ackSensorFault() {
    const r = await operate('/api/control', { action: 'ack_sensor_fault' }, 'Défaut capteur acquitté');
    if (!r.ok && r.reason) toast(r.reason, true);
  }

  // =========================================================================
  //  6. Connectivité
  // =========================================================================
  // Choisir un réseau depuis la page elle-même, y compris servie par le point
  // d'accès du nœud. Une demande valide ne demande ni confirmation ni
  // redémarrage : le nœud essaie, et dit ce qui se passe.
  //
  // Les identifiants soumis sont des CANDIDATS : le réseau enregistré n'est
  // remplacé que lorsque le candidat fonctionne vraiment.
  let netScan = { networks: [], scanning: false, age_ms: null };

  async function refreshScan(force) {
    if (force) {
      // Une demande de balayage est une écriture ordinaire : même enveloppe que
      // les autres, mais sans notification — c'est un rafraîchissement de fond.
      const d = live();
      await api('/api/wifi/scan', {
        method: 'POST',
        body: { request_id: rid(), target_boot_id: d && d.node ? d.node.boot_id : undefined },
      });
    }
    const r = await api('/api/wifi/scan');
    if (r.ok && r.data) netScan = r.data;
    return netScan;
  }

  // Le nom et le mot de passe du point d'accès du nœud. Le nom est public : il
  // est diffusé. Le mot de passe part vers le nœud et n'en revient jamais ;
  // un champ vide garde celui en place. Un changement redémarre le point
  // d'accès deux secondes plus tard : les appareils qui l'utilisent, celui-ci
  // compris, sont déconnectés et doivent le rejoindre. Le nœud, lui, ne
  // redémarre pas.
  const AP_NAME_MAX_BYTES = 32;
  const AP_KEY_MIN = 8;
  const AP_KEY_MAX = 16;  // ce que le nœud conserve (WPA2 en exige au moins 8)

  // Quatre niveaux, sans prétendre à une précision que le RSSI n'a pas.
  // Dessinées en CSS (app.css .sig) : des caractères pleins se lisent mal
  // selon la police.
  function signalLevel(rssi) {
    if (!isNum(rssi)) return 0;
    if (rssi >= -55) return 4;
    if (rssi >= -67) return 3;
    if (rssi >= -78) return 2;
    return 1;
  }
  function signalIcon(rssi) {
    const n = signalLevel(rssi);
    return h('span', { class: 'sig', role: 'img', 'aria-label': isNum(rssi) ? 'signal ' + signalWord(rssi) + ', ' + rssi + ' dBm' : 'signal inconnu',
      title: isNum(rssi) ? rssi + ' dBm' : '' }, [1, 2, 3, 4].map((k) => h('i', { class: k <= n ? 'on' : '' })));
  }
  // Le même niveau, en mots, pour une ligne de texte.
  function signalWord(rssi) {
    if (!isNum(rssi)) return '';
    if (rssi >= -55) return 'excellent';
    if (rssi >= -67) return 'bon';
    if (rssi >= -78) return 'faible';
    return 'très faible';
  }

  // L'adresse de l'application, cliquable et copiable. Le nom mDNS est une
  // commodité à côté de l'adresse numérique, jamais à sa place.
  function appUrlLine(ip, hostname, withName) {
    if (!ip) return null;
    const url = 'http://' + ip + '/';
    const copy = h('button', { class: 'small quiet', type: 'button', 'aria-label': 'Copier l’adresse ' + url }, 'Copier');
    copy.addEventListener('click', async () => {
      try { await navigator.clipboard.writeText(url); toast('Adresse copiée'); } catch (e) { toast(url, false); }
    });
    const name = withName && hostname ? 'http://' + hostname + (/\./.test(hostname) ? '' : '.local') + '/' : '';
    return h('div', { class: 'url-line' }, h('a', { href: url, text: url }), copy,
      name ? h('span', { class: 'small faint', text: 'ou ' + name }) : null);
  }

  // Les étapes d'une tentative, dites telles que le nœud les vit.
  const CAND_STEPS = [['connecting', 'Connexion'], ['obtaining_address', 'Obtention d’une adresse'], ['connected', 'Connecté']];
  function candidateSteps(state) {
    const at = CAND_STEPS.findIndex((s) => s[0] === state);
    const failed = !!state && state !== 'idle' && at < 0;
    return h('ol', { class: 'steps-line' + (failed ? ' failed' : '') },
      CAND_STEPS.map(([k, label], i) => h('li', { class: at > i || state === 'connected' ? 'done' : at === i ? 'now' : '' }, label)));
  }

  // L'alerte « aucun réseau » et les anciens points d'entrée mènent à la
  // fenêtre Réseau.
  function openNetworkChooser() { openNetworkPanel('wifi'); }
  function openAccessPointSettings() { openNetworkPanel('ap'); }

  // « Réinitialiser le Wi-Fi » : seulement le réseau enregistré. Ni les
  // réglages, ni les étalonnages, ni le point d'accès, ni la session.
  async function forgetWifi() {
    const n = (live() || {}).network || {};
    const viaStation = n.wifi === 'connected' && n.ip && location.hostname === n.ip;
    const ok = await confirmDialog('Réinitialiser le Wi-Fi',
      'Le nœud oublie « ' + (n.ssid || '—') + ' » et ne sert plus que son point d’accès '
      + ((n.access_point || {}).ssid || 'HYDRO-…') + '. Réglages, étalonnages, session et point d’accès ne changent pas.'
      + (viaStation ? ' Cette page passe par ce réseau : rejoignez ensuite le point d’accès.' : ''), 'Oublier le réseau');
    if (!ok) return;
    await operate('/api/wifi/forget', { confirm: true }, 'Réseau oublié : point d’accès seul');
  }

  // ---- Fenêtre Réseau : Wi-Fi · Point d'accès · Avancé -----------------------
  function openNetworkPanel(start) {
    const net = cfgObj('network');
    if (!net) return;
    const ctx = { net, page: 0, chosen: null };
    openPanel({
      title: 'Réseau', sub: 'Wi-Fi du nœud, point d’accès et adresses', ctx, start,
      tabs: [
        { id: 'wifi', label: 'Wi-Fi', build: buildWifiTab, refresh: refreshWifiTab },
        { id: 'ap', label: 'Point d’accès', build: buildApTab, refresh: refreshApTab },
        { id: 'adv', label: 'Avancé', build: buildNetAdvTab, refresh: refreshNetAdvTab },
        helpTab([
          ['Essai d’un réseau', 'Ce que vous saisissez est essayé 20 s. Le réseau enregistré n’est remplacé que si le nouveau fonctionne ; sinon la raison est dite et rien n’est perdu. Le nœud ne redémarre pas.'],
          ['Point d’accès', 'Il est disponible dès le démarrage sans réseau enregistré, et 10 s après une coupure du réseau. Il reste allumé tant qu’un appareil l’utilise, puis 30 s : le passage d’un réseau à l’autre se fait sans perdre le nœud.'],
          ['Changer de réseau sur un téléphone', 'La page ne peut pas changer le Wi-Fi de votre appareil : rejoignez vous-même le réseau choisi, puis ouvrez la nouvelle adresse.'],
        ]),
      ],
      onSave: saveNetworkPanel,
      onClose: (c) => { if (c.scanTimer) clearInterval(c.scanTimer); },
    });
    refreshScan(true).then(() => setTimeout(() => refreshScan(false).then(() => { if (panelState && panelState.ctx === ctx) drawWifiList(ctx); }), 2500));
  }

  function buildWifiTab(sec, ctx) {
    const list = h('div', { class: 'net-rows', role: 'listbox', 'aria-label': 'Réseaux visibles', id: 'wifi-list' });
    const listPager = h('div', {});
    const scanState = h('span', { class: 'small faint', id: 'wifi-scan-state' });
    const refresh = h('button', { class: 'small', type: 'button' }, 'Actualiser');
    const manual = h('input', { type: 'text', maxlength: '32', autocomplete: 'off', spellcheck: 'false', id: 'wifi-manual',
                                placeholder: 'nom exact du réseau', dataset: { nodirty: '' } });
    const password = h('input', { type: 'password', maxlength: '64', autocomplete: 'off', id: 'wifi-password',
                                  placeholder: 'mot de passe du réseau', dataset: { nodirty: '' } });
    const reveal = h('button', { class: 'small quiet', type: 'button', 'aria-pressed': 'false', 'aria-controls': 'wifi-password' }, 'Afficher');
    reveal.addEventListener('click', () => {
      const show = password.type === 'password';
      password.type = show ? 'text' : 'password';
      reveal.textContent = show ? 'Masquer' : 'Afficher';
      reveal.setAttribute('aria-pressed', String(show));
    });
    const pwField = h('div', { class: 'field' }, h('label', { for: 'wifi-password', text: 'Mot de passe' }), h('div', { class: 'row tight' }, password, reveal));
    const openNote = h('div', { class: 'small faint', hidden: true, text: 'Réseau ouvert : aucun mot de passe.' });
    const connect = h('button', { class: 'primary', type: 'button', id: 'wifi-connect' }, 'Connecter');
    const result = h('div', { class: 'small err', role: 'alert', id: 'wifi-result' });
    const chosenLine = h('div', { class: 'small', id: 'wifi-chosen' });
    refresh.addEventListener('click', async () => {
      refresh.disabled = true;
      scanState.textContent = 'Recherche…';
      await refreshScan(true);
      await new Promise((r) => setTimeout(r, 2500));
      await refreshScan(false);
      ctx.page = 0;
      drawWifiList(ctx);
      refresh.disabled = false;
    });
    manual.addEventListener('input', () => { if (manual.value.trim()) ctx.chosen = null; drawWifiList(ctx); });
    connect.addEventListener('click', async () => {
      result.textContent = '';
      const ssid = (manual.value.trim() || ctx.chosen || '').trim();
      if (!ssid) { result.textContent = 'Choisissez un réseau ou saisissez son nom.'; return; }
      connect.disabled = true;
      const r = await operate('/api/wifi/connect', { ssid, password: pwField.hidden ? '' : password.value });
      connect.disabled = false;
      if (!r.ok) { result.textContent = r.reason || 'Échec de la demande.'; return; }
      password.value = '';
      ctx.trying = ssid;
      toast('Tentative de connexion à ' + ssid);
      refreshWifiTab(sec, ctx);
    });
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'État' }),
        h('div', { class: 'small', id: 'wifi-state' }),
        h('div', { id: 'wifi-steps' }),
        h('div', { class: 'net-next', id: 'wifi-next', hidden: true }),
        h('h3', { text: 'Rejoindre' }),
        chosenLine,
        fieldOf('Ou un réseau masqué', manual, null),
        pwField, openNote,
        h('div', { class: 'row' }, connect, result)),
      h('div', { class: 'col' },
        h('div', { class: 'row tight' }, h('h3', { class: 'grow', text: 'Réseaux visibles' }), scanState, refresh),
        list, listPager)));
    ctx.wifi = { list, listPager, scanState, manual, password, pwField, openNote, chosenLine };
    drawWifiList(ctx);
    refreshWifiTab(sec, ctx);
    ctx.scanTimer = setInterval(() => refreshWifiTab(sec, ctx), 1000);
  }

  const WIFI_PAGE = 6;
  function drawWifiList(ctx) {
    const w = ctx.wifi;
    if (!w) return;
    const rows = (netScan.networks || []).slice().sort((a, b) => (b.rssi_dbm | 0) - (a.rssi_dbm | 0));
    const pages = Math.max(1, Math.ceil(rows.length / WIFI_PAGE));
    ctx.page = Math.min(ctx.page, pages - 1);
    const shown = rows.slice(ctx.page * WIFI_PAGE, ctx.page * WIFI_PAGE + WIFI_PAGE);
    fill(w.list, shown.map((x) => {
      const sel = !w.manual.value.trim() && ctx.chosen === x.ssid;
      return h('button', {
        type: 'button', class: 'net-row' + (sel ? ' chosen' : ''), role: 'option', 'aria-selected': String(sel),
        disabled: !x.supported, title: x.ssid + (x.supported ? '' : ' — authentification non prise en charge'),
        onclick: () => { ctx.chosen = x.ssid; w.manual.value = ''; drawWifiList(ctx); },
      },
        h('span', { class: 'lock', 'aria-label': x.open ? 'ouvert' : 'sécurisé', text: x.open ? '◌' : '🔒' }),
        h('span', { class: 'ssid', text: x.ssid }),
        signalIcon(x.rssi_dbm),
        h('span', { class: 'tag small faint', text: x.supported ? (x.open ? 'ouvert' : '') : 'non pris en charge' }));
    }));
    fill(w.listPager, pager(rows.length, WIFI_PAGE, ctx.page, (p) => { ctx.page = p; drawWifiList(ctx); }));
    w.scanState.textContent = netScan.scanning ? 'Recherche…' : (rows.length ? rows.length + ' réseau' + (rows.length > 1 ? 'x' : '') : 'aucun réseau vu');
    const chosen = rows.find((x) => x.ssid === ctx.chosen);
    const open = !w.manual.value.trim() && !!(chosen && chosen.open);
    w.pwField.hidden = open;
    w.openNote.hidden = !open;
    if (open) w.password.value = '';
    w.chosenLine.textContent = w.manual.value.trim() ? 'Réseau masqué : « ' + w.manual.value.trim() + ' »'
      : (ctx.chosen ? 'Choisi : « ' + ctx.chosen + ' »' : 'Choisissez un réseau dans la liste.');
  }

  function refreshWifiTab(sec, ctx) {
    const st = $('#wifi-state');
    if (!st) return;
    const n = (live() || {}).network || {};
    const ap = n.access_point || {};
    const c = n.candidate || {};
    st.textContent = (n.wifi === 'connected' && n.ip ? 'Relié à « ' + (n.ssid || '') + ' » · ' + n.ip : T('netphase', n.phase || 'unconfigured_ap'))
      + (ap.active && ap.ip ? ' · point d’accès ' + (ap.ssid || '') : '');
    const steps = $('#wifi-steps');
    if (c.state && c.state !== 'idle') {
      fill(steps, candidateSteps(c.state),
        c.state === 'connecting' || c.state === 'obtaining_address' || c.state === 'connected' ? null
          : h('div', { class: 'err small', text: T('candidate', c.state) + ' — le réseau précédent est conservé.' }));
    } else {
      fill(steps);
    }
    const next = $('#wifi-next');
    const joined = c.state === 'connected' && !!n.ip;
    next.hidden = !joined;
    if (joined && next.dataset.ip !== n.ip) {
      next.dataset.ip = n.ip;
      const onOther = location.hostname !== n.ip;
      fill(next,
        h('div', { class: 'net-next-title', text: 'Le nœud est relié à « ' + (c.ssid || n.ssid || '') + ' ».' }),
        onOther ? h('div', { class: 'small', text: 'Rejoignez le réseau Wi-Fi « ' + (c.ssid || n.ssid || '') + ' » sur votre appareil, puis ouvrez :' }) : null,
        appUrlLine(n.ip, n.hostname, true),
        ap.active ? h('div', { class: 'small faint', text: 'Le point d’accès reste disponible tant que vous l’utilisez : rien ne presse.' }) : null);
    }
    drawWifiList(ctx);
  }

  function buildApTab(sec, ctx) {
    const net = ctx.net;
    const name = h('input', { type: 'text', maxlength: '32', autocomplete: 'off', spellcheck: 'false', id: 'ap-name',
                              value: net.ap_ssid || '', placeholder: 'HYDRO-XXXX (nom d’origine)' });
    const key = h('input', { type: 'password', maxlength: String(AP_KEY_MAX), autocomplete: 'new-password', id: 'ap-key' });
    const restore = h('input', { type: 'checkbox', id: 'ap-restore' });
    restore.addEventListener('change', () => { key.disabled = restore.checked; if (restore.checked) key.value = ''; });
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Réglages' }),
        fieldOf('Nom du réseau', name, 'Vide : HYDRO- et la fin de l’adresse MAC.'),
        fieldOf('Nouveau mot de passe', key, AP_KEY_MIN + ' à ' + AP_KEY_MAX + ' caractères ASCII ; vide : inchangé.'),
        h('label', { class: 'switch' }, restore, h('span', { text: 'Revenir au mot de passe d’origine' }))),
      h('div', { class: 'col' },
        h('h3', { text: 'État' }),
        h('div', { class: 'status-lines', id: 'ap-state' }),
        h('div', { class: 'notice small', text: 'Enregistrer redémarre le point d’accès 2 s plus tard : les appareils connectés doivent le rejoindre.' }))));
    ctx.ap = { name, key, restore };
    refreshApTab(sec, ctx);
  }

  function refreshApTab() {
    const host = $('#ap-state');
    if (!host) return;
    const n = (live() || {}).network || {};
    const ap = n.access_point || {};
    const line = (what, text, kind) => h('div', { class: 'line' }, h('span', { class: 'dot ' + (kind || '') }),
      h('span', { class: 'what', text: what }), h('span', { class: 'small', text }));
    fill(host,
      line('Point d’accès', ap.active ? 'actif · ' + (ap.ssid || '') : 'en veille (recours)', ap.active ? 'ok' : ''),
      ap.active ? line('Adresse', ap.ip || '—', '') : null,
      ap.active ? line('Appareils', String(ap.clients | 0), '') : null);
  }

  function buildNetAdvTab(sec, ctx) {
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Nom et adresses' }),
        h('div', { class: 'status-lines', id: 'net-adv-state' }),
        h('div', { class: 'small faint', text: 'Le nom réseau se règle avec le nom de la machine, dans Système › Identité.' }),
        h('div', { class: 'row' }, h('button', { class: 'small', type: 'button', onclick: () => leavePanelThen(() => openDetailsPanel('id')) }, 'Identité…'))),
      h('div', { class: 'col' },
        h('h3', { text: 'Réinitialiser' }),
        h('p', { class: 'small faint', text: 'Oublie le réseau enregistré ; le nœud sert alors son point d’accès. Rien d’autre ne change.' }),
        h('div', { class: 'row' }, h('button', { class: 'small danger forget-wifi', type: 'button', id: 'btn-forget-wifi', onclick: forgetWifi }, 'Réinitialiser le Wi-Fi…')))));
    refreshForgetButtons();
    refreshNetAdvTab(sec, ctx);
  }

  // Sans réseau enregistré, il n'y a rien à oublier : le bouton le dit.
  function refreshForgetButtons() {
    const saved = !!(((live() || {}).network || {}).saved_network);
    for (const b of $$('.forget-wifi')) {
      b.disabled = !saved;
      b.title = saved ? '' : 'Aucun réseau enregistré';
    }
  }

  function refreshNetAdvTab() {
    refreshForgetButtons();
    const host = $('#net-adv-state');
    if (!host) return;
    const n = (live() || {}).network || {};
    const ap = n.access_point || {};
    const line = (what, text) => h('div', { class: 'line' }, h('span', { class: 'what', text: what }), h('span', { class: 'small', text }));
    fill(host,
      line('Adresse du réseau', n.ip || '—'),
      line('Adresse du point d’accès', ap.active ? ap.ip || '—' : 'arrêté'),
      line('Nom local', n.hostname ? n.hostname + '.local' + (n.hostname_conflict ? ' (conflit)' : '') : '—'),
      line('Machine', machineLabel()));
  }

  async function saveNetworkPanel(ctx) {
    const net = cfgObj('network') || ctx.net;
    const A = ctx.ap;
    const newName = A.name.value.trim();
    const newKey = A.restore.checked ? '' : (A.key.value !== '' ? A.key.value : null);
    if (new TextEncoder().encode(newName).length > AP_NAME_MAX_BYTES) return { message: 'Le nom tient en ' + AP_NAME_MAX_BYTES + ' octets au plus.', section: 'ap', focus: '#ap-name' };
    if (newKey) {
      if (newKey.length < AP_KEY_MIN || newKey.length > AP_KEY_MAX) return { message: 'Le mot de passe compte de ' + AP_KEY_MIN + ' à ' + AP_KEY_MAX + ' caractères.', section: 'ap', focus: '#ap-key' };
      if (!/^[\x20-\x7e]+$/.test(newKey)) return { message: 'Le mot de passe n’accepte que des caractères ASCII imprimables (sans accents).', section: 'ap', focus: '#ap-key' };
    }
    const values = {};
    if (newName !== (net.ap_ssid || '')) values.ap_ssid = newName;
    if (Object.keys(values).length) {
      const r = await saveConfig('network', values, null);
      if (!r.ok) return { message: r.reason || 'Échec de l’enregistrement.' };
    }
    if (newKey !== null) {
      const r = await operate('/api/secrets', { values: { ap_password: newKey } }, null);
      await loadConfig();
      if (!r.ok) return { message: r.reason || 'Échec de l’enregistrement.', section: 'ap' };
    }
    if (Object.keys(values).length || newKey !== null) {
      toast(values.ap_ssid !== undefined || newKey !== null ? 'Enregistré : le point d’accès redémarre dans 2 s' : 'Enregistré');
    }
    return { ok: true };
  }

  // ---- Fenêtre Horloge : Heure · RTC · Aide --------------------------------
  // Le fuseau en clair : la représentation POSIX que le micrologiciel applique
  // reste visible pour qui la cherche, sans être la seule façon de choisir.
  const TZ_CHOICES = [
    ['EST5EDT,M3.2.0,M11.1.0', 'Montréal / Toronto (America/Toronto)'],
    ['AST4ADT,M3.2.0,M11.1.0', 'Halifax (America/Halifax)'],
    ['CST6CDT,M3.2.0,M11.1.0', 'Winnipeg (America/Winnipeg)'],
    ['MST7MDT,M3.2.0,M11.1.0', 'Edmonton (America/Edmonton)'],
    ['PST8PDT,M3.2.0,M11.1.0', 'Vancouver (America/Vancouver)'],
    ['CET-1CEST,M3.5.0,M10.5.0/3', 'Paris (Europe/Paris)'],
    ['UTC0', 'UTC'],
  ];
  const tzKey = (tz) => String(tz || '').replace(/\/2(?=,|$)/g, '');  // M3.2.0/2 = M3.2.0 (2 h par défaut)
  const tzShort = (tz) => { const k = TZ_CHOICES.find(([v]) => tzKey(v) === tzKey(tz)); return k ? k[1].replace(/ \(.*\)$/, '') : (tz || '—'); };
  const timeSourceText = (time) => ((time.quality || 'unsynced') === 'unsynced' ? 'Heure non valide'
    : ({ time_server: 'Réseau (NTP)', rtc_ds3231: 'RTC DS3231', operator_browser: 'Navigateur / manuelle' })[time.source_kind] || T('timesrc', time.source_kind));
  // L'état du RTC en quelques mots ; le détail est dans la fenêtre.
  function rtcShort(rtc) {
    if (!rtc || !rtc.enabled) return { text: 'désactivé', kind: '' };
    if (!rtc.bus_ok) return { text: 'bus I²C indisponible', kind: 'warn' };
    if (!rtc.present) return { text: 'non installé', kind: '' };
    if (!rtc.valid) return { text: 'heure non valide', kind: 'warn' };
    return { text: 'valide', kind: 'ok' };
  }

  function openClockPanel(start) {
    const net = cfgObj('network');
    if (!net) return;
    openPanel({
      title: 'Horloge', sub: 'Heure du nœud, fuseau et module DS3231', ctx: { net }, start,
      tabs: [
        { id: 'time', label: 'Heure', build: buildClockTimeTab, refresh: refreshClockTimeTab },
        { id: 'rtc', label: 'RTC', build: buildClockRtcTab, refresh: refreshClockRtcTab },
        helpTab([
          ['Deux horloges', 'Les durées, doses, attentes et limites suivent l’horloge interne du nœud, qui ne dépend jamais du calendrier : un saut d’heure n’en change aucune. Le calendrier ne sert qu’aux horaires d’éclairage, aux phases de recette et aux dates des enregistrements PC.'],
          ['Sens des réglages', 'Serveur de temps, cet appareil ou la saisie → horloge du nœud. « Mettre à jour le RTC » : horloge du nœud → module DS3231, stocké en UTC ; le fuseau fait le reste, heure d’été comprise.'],
          ['Le module DS3231', 'Au démarrage sans réseau, le nœud reprend l’heure du module si elle est valide (drapeau d’arrêt d’oscillateur à zéro). Le module n’est écrit qu’après une synchronisation ou un réglage de votre part, puis au plus une fois par jour s’il dérive. Sa pile garde l’heure ; elle n’alimente ni l’ESP32 ni les pompes.'],
          ['Après une coupure', 'Aucune dose manquée n’est rejouée et aucune session ne redémarre seule : Départ reste votre geste.'],
        ]),
      ],
      onSave: saveClockPanel,
    });
  }

  function buildClockTimeTab(sec, ctx) {
    const net = ctx.net;
    const tz = h('select', { id: 'clock-tz', 'aria-label': 'Fuseau horaire' },
      TZ_CHOICES.map(([v, label]) => h('option', { value: v, text: label })),
      h('option', { value: '__custom', text: 'Autre (chaîne POSIX)…' }));
    const known = TZ_CHOICES.find(([v]) => tzKey(v) === tzKey(net.timezone));
    tz.value = known ? known[0] : '__custom';
    const tzCustom = h('input', { type: 'text', id: 'clock-tz-custom', value: net.timezone || '', 'aria-label': 'Fuseau POSIX', hidden: !!known });
    tz.addEventListener('change', () => { tzCustom.hidden = tz.value !== '__custom'; });
    const ntp = h('input', { type: 'text', id: 'clock-ntp', value: net.ntp_host || '', placeholder: 'ex. pool.ntp.org ou l’adresse du routeur', spellcheck: 'false' });
    const date = h('input', { type: 'date', id: 'clock-date', dataset: { nodirty: '' } });
    const time = h('input', { type: 'time', id: 'clock-time', dataset: { nodirty: '' } });
    const alsoRtc = h('input', { type: 'checkbox', id: 'clock-also-rtc', dataset: { nodirty: '' } });
    const result = h('div', { class: 'small err', role: 'alert', id: 'clock-result' });
    const act = (label, title, fn) => h('div', { class: 'act-line' },
      h('button', { class: 'small', type: 'button', onclick: async () => { result.textContent = ''; const msg = await fn(); if (typeof msg === 'string') result.textContent = msg; } }, label),
      h('span', { class: 'small faint', text: title }));
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('div', { class: 'clock-now', id: 'clock-now' }),
        h('div', { class: 'small', id: 'clock-source' }),
        h('h3', { text: 'Régler l’heure' }),
        act('Synchroniser via Internet', 'serveur de temps → nœud', syncNtp),
        act('Utiliser l’heure de cet appareil', 'cet appareil → nœud', () => setNodeClock(isClockValid(), alsoRtc.checked)),
        h('div', { class: 'act-line' }, date, time,
          h('button', { class: 'small', type: 'button', onclick: async () => {
            result.textContent = '';
            if (!date.value || !/^\d\d:\d\d$/.test(time.value)) { result.textContent = 'Date et heure (HH:MM) requises.'; return; }
            const ok = await confirmDialog(isClockValid() ? 'Remplacer l’heure du nœud' : 'Régler l’heure du nœud',
              'Heure locale saisie : ' + date.value + ' ' + time.value + ' (' + tzShort(net.timezone) + ').');
            if (!ok) return;
            const r = await operate('/api/time', { local: date.value + 'T' + time.value, replace: isClockValid(), update_rtc: alsoRtc.checked }, 'Heure enregistrée');
            if (!r.ok) result.textContent = r.reason || 'Refusé.';
          } }, 'Régler'),
          h('span', { class: 'small faint', text: 'saisie → nœud' })),
        h('label', { class: 'switch' }, alsoRtc, h('span', { text: 'Écrire aussi le RTC' })),
        result),
      h('div', { class: 'col' },
        h('h3', { text: 'Réglages' }),
        fieldOf('Fuseau horaire', tz, 'Heure d’été comprise.'), tzCustom,
        fieldOf('Serveur de temps (NTP)', ntp, 'Vide : aucun ; un serveur du réseau local convient hors Internet.'))));
    alsoRtc.addEventListener('change', () => { ctx.clock.rtcTouched = true; });
    ctx.clock = { tz, tzCustom, ntp, date, time, alsoRtc };
    const lt = (live() && live().time && live().time.local_time) || '';
    if (lt) { date.value = lt.slice(0, 10); time.value = lt.slice(11, 16); }
    refreshClockTimeTab(sec, ctx);
  }

  const isClockValid = () => ((live() || {}).time || {}).quality !== undefined && ((live() || {}).time || {}).quality !== 'unsynced';

  function refreshClockTimeTab(sec, ctx) {
    const now = $('#clock-now');
    if (!now) return;
    const time = (live() || {}).time || {};
    const rtc = time.rtc || {};
    now.textContent = isClockValid() ? (time.local_time || '—') : 'Heure non valide';
    $('#clock-source').textContent = 'Source : ' + timeSourceText(time)
      + (isClockValid() && isNum(time.sync_age_ms) ? ' · depuis ' + durText(time.sync_age_ms / 1000) : '');
    const can = !!(rtc.enabled && rtc.present);
    ctx.clock.alsoRtc.disabled = !can;
    if (!can) ctx.clock.alsoRtc.checked = false;
    else if (!ctx.clock.rtcTouched) ctx.clock.alsoRtc.checked = true;
  }

  function buildClockRtcTab(sec, ctx) {
    const enabled = h('input', { type: 'checkbox', id: 'clock-rtc-enabled' });
    enabled.checked = !!ctx.net.rtc_enabled;
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Module DS3231' }),
        h('div', { class: 'status-lines', id: 'rtc-state' }),
        h('div', { class: 'row' }, h('button', { class: 'small', type: 'button', id: 'btn-rtc-write', onclick: async () => { const m = await writeRtc(); if (typeof m === 'string') toast(m, true); } }, 'Mettre à jour le RTC'),
          h('span', { class: 'small faint', text: 'nœud → RTC' }))),
      h('div', { class: 'col' },
        h('h3', { text: 'Réglage' }),
        h('label', { class: 'switch' }, enabled, h('span', { text: 'Utiliser un DS3231 s’il est présent' })),
        h('div', { class: 'small faint', text: 'Bus I²C : SDA GPIO21, SCL GPIO22, adresse 0x68, 3,3 V.' }))));
    ctx.rtc = { enabled };
    refreshClockRtcTab(sec, ctx);
  }

  function refreshClockRtcTab() {
    const host = $('#rtc-state');
    if (!host) return;
    const time = (live() || {}).time || {};
    const r = time.rtc || {};
    const s = rtcShort(r);
    const line = (what, text, kind) => h('div', { class: 'line' }, h('span', { class: 'dot ' + (kind || '') }),
      h('span', { class: 'what', text: what }), h('span', { class: 'small', text }));
    let detail = '';
    if (r.enabled && r.bus_ok && !r.present) detail = 'Aucune réponse à l’adresse 0x68 : module absent, non alimenté ou mal câblé.';
    else if (r.present && r.oscillator_stopped) detail = 'Oscillateur arrêté (premier démarrage, pile vide ou absente) : l’heure du module n’est pas fiable.';
    else if (r.present && !r.valid) detail = 'Registres illisibles : ' + T('tankerr', r.error) + '.';
    else if (r.enabled && !r.bus_ok) detail = 'Bus I²C : ' + T('tankerr', r.bus_error) + '.';
    fill(host,
      line('État', s.text, s.kind),
      r.present && isNum(r.drift_ms) ? line('Écart avec le nœud', fmt(r.drift_ms / 1000, 1) + ' s', '') : null,
      r.used_at_boot ? line('Au démarrage', 'heure reprise du module', 'ok') : null,
      r.present && isNum(r.written_age_s) ? line('Dernière écriture', 'il y a ' + durText(r.written_age_s) + (r.last_write_ok ? '' : ' (échec)'), r.last_write_ok ? 'ok' : 'bad') : null,
      isNum(r.read_age_s) ? line('Dernière lecture', 'il y a ' + durText(r.read_age_s), '') : null,
      detail ? h('div', { class: 'small faint', text: detail }) : null);
    const b = $('#btn-rtc-write');
    if (b) b.disabled = !(r.enabled && r.present);
  }

  async function saveClockPanel(ctx) {
    const net = cfgObj('network') || ctx.net;
    const C = ctx.clock;
    const tz = C.tz.value === '__custom' ? C.tzCustom.value.trim() : C.tz.value;
    if (!tz) return { message: 'Choisissez un fuseau.', section: 'time', focus: '#clock-tz' };
    const ntp = C.ntp.value.trim();
    if (ntp && !/^[A-Za-z0-9.-]{1,63}$/.test(ntp)) return { message: 'Serveur de temps : un nom ou une adresse, sans espace.', section: 'time', focus: '#clock-ntp' };
    const values = {};
    if (tzKey(tz) !== tzKey(net.timezone)) values.timezone = tz;
    if (ntp !== (net.ntp_host || '')) values.ntp_host = ntp;
    if (ctx.rtc.enabled.checked !== !!net.rtc_enabled) values.rtc_enabled = ctx.rtc.enabled.checked;
    if (Object.keys(values).length) {
      const r = await saveConfig('network', values, 'Horloge enregistrée');
      if (!r.ok) return { message: r.reason || 'Échec de l’enregistrement.' };
    }
    return { ok: true };
  }

  async function syncNtp() {
    const net = cfgObj('network') || {};
    if (!net.ntp_host) {
      const ok = await confirmDialog('Serveur de temps', 'Aucun serveur n’est configuré. Utiliser pool.ntp.org (Internet) ?', 'Utiliser pool.ntp.org');
      if (!ok) return null;
      const r = await saveConfig('network', { ntp_host: 'pool.ntp.org' }, null);
      if (!r.ok) return r.reason || 'Serveur non enregistré.';
      if (panelState && panelState.ctx.clock) panelState.ctx.clock.ntp.value = 'pool.ntp.org';
      await new Promise((res) => setTimeout(res, 600));
    }
    const r = await operate('/api/time', { action: 'ntp_sync' }, 'Synchronisation demandée');
    return r.ok ? null : (r.reason || 'Refusé.');
  }

  async function writeRtc() {
    const t = (live() || {}).time || {};
    if (t.source_kind === 'rtc_ds3231') return 'L’heure du nœud vient déjà du RTC : réglez-la d’abord (réseau, appareil ou saisie).';
    const ok = await confirmDialog('Mettre à jour le RTC', 'L’horloge du nœud (' + (t.local_time || '—') + ') sera écrite dans le DS3231, puis relue.', 'Écrire le RTC');
    if (ok) await operate('/api/time', { action: 'rtc_write' }, 'RTC mis à jour');
    return null;
  }

  // L'heure du navigateur, la seule source possible sans routeur ni Internet.
  // Une horloge déjà établie n'est pas remplacée sans le dire.
  async function setNodeClock(alreadySet, alsoRtc) {
    const d = live() || {};
    const shown = new Date().toLocaleString('fr-CA', { hour12: false });
    const ok = await confirmDialog(alreadySet ? 'Remplacer l’heure du nœud' : 'Régler l’heure du nœud',
      'Cet appareil indique ' + shown + '. ' + (alreadySet
        ? 'Le nœud a déjà une heure valide (' + T('timesrc', (d.time || {}).source_kind) + ') ; la remplacer peut décaler l’éclairage et l’âge de la session.'
        : 'Vérifiez que c’est l’heure locale de l’installation.'));
    if (!ok) return null;
    const r = await operate('/api/time', { utc_ms: Date.now(), replace: !!alreadySet, update_rtc: !!alsoRtc }, 'Heure enregistrée');
    return r.ok ? null : (r.reason || 'Refusé.');
  }

  // ---- Fenêtre Journalisation PC ---------------------------------------------
  function openLoggingPanel(start) {
    const net = cfgObj('network');
    if (!net) return;
    openPanel({
      title: 'Journalisation PC', sub: 'Envoi en direct des mesures au collecteur LocalT', ctx: { net }, start,
      tabs: [
        { id: 'dest', label: 'Destination', build: buildLogDestTab },
        { id: 'state', label: 'État', build: (sec) => drawLogState(sec), refresh: (sec) => drawLogState(sec) },
        helpTab([
          ['En direct seulement', 'Les mesures n’arrivent au PC que pendant que la journalisation est active, le courtier joignable ET le collecteur en marche. Rien n’est mis en attente ni renvoyé : un arrêt du PC laisse un trou, c’est normal.'],
          ['Compte du courtier', 'Chaque nœud a son compte, dont le nom est son identifiant (lt-…). Le mot de passe n’est jamais réaffiché.'],
        ]),
      ],
      onSave: saveLoggingPanel,
    });
  }

  function buildLogDestTab(sec, ctx) {
    const net = ctx.net;
    const enabled = h('input', { type: 'checkbox', id: 'log-enabled' });
    enabled.checked = !!net.pc_logging_enabled;
    const host = h('input', { type: 'text', id: 'log-host', value: net.mqtt_host || '', placeholder: 'adresse du PC', spellcheck: 'false' });
    const port = numField(net.mqtt_port, { id: 'log-port', inputmode: 'numeric' });
    const user = h('input', { type: 'text', id: 'log-user', autocomplete: 'off', spellcheck: 'false', placeholder: net.mqtt_user_set ? 'défini — vide : inchangé' : 'non défini' });
    const pass = h('input', { type: 'password', id: 'log-pass', autocomplete: 'new-password', placeholder: net.mqtt_password_set ? 'défini — vide : inchangé' : 'non défini' });
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('label', { class: 'switch' }, enabled, h('span', { text: 'Journalisation PC active' })),
        h('div', { class: 'form-grid' }, fieldOf('Courtier MQTT', host, null), fieldOf('Port', port, null))),
      h('div', { class: 'col' },
        h('h3', { text: 'Compte du courtier' }),
        fieldOf('Identifiant', user, 'Normalement l’identifiant du nœud (lt-…).'),
        fieldOf('Mot de passe', pass, 'Jamais réaffiché.'))));
    ctx.log = { enabled, host, port, user, pass };
  }

  function drawLogState(sec) {
    if (sec.contains(document.activeElement)) return;
    const pc = (((live() || {}).network) || {}).pc_logging || {};
    const kv = (k, v) => [h('dt', { text: k }), h('dd', { text: v })];
    fill(sec, h('div', { class: 'panel-cols' },
      h('dl', { class: 'kv' },
        kv('Journalisation', pc.enabled ? 'active' : 'désactivée'),
        kv('Courtier', T('broker', pc.broker)),
        kv('Collecteur', T('collector', pc.collector) + (pc.collector_id ? ' · ' + pc.collector_id : '')),
        kv('Dernier battement', isNum(pc.collector_heartbeat_age_s) ? 'il y a ' + durText(pc.collector_heartbeat_age_s) : '—')),
      h('dl', { class: 'kv' },
        kv('Enregistrements publiés', String(pc.records_published_not_confirmed | 0)),
        kv('Abandonnés', String(pc.records_discarded | 0)),
        kv('Événements publiés / abandonnés', (pc.events_published | 0) + ' / ' + (pc.events_discarded | 0)),
        kv('Échecs / déconnexions', (pc.publish_failures | 0) + ' / ' + (pc.broker_disconnects | 0)),
        kv('Dernière erreur MQTT', isNum(pc.last_mqtt_error) && pc.last_mqtt_error !== 0 ? String(pc.last_mqtt_error) : 'aucune'))));
  }

  async function saveLoggingPanel(ctx) {
    const net = cfgObj('network') || ctx.net;
    const L = ctx.log;
    const port = parseNum(L.port.value);
    if (!isFinite(port) || port < 1 || port > 65535 || port !== Math.round(port)) return { message: 'Port : un entier de 1 à 65535.', section: 'dest', focus: '#log-port' };
    const host = L.host.value.trim();
    if (host && !/^[A-Za-z0-9.-]{1,63}$/.test(host)) return { message: 'Courtier : un nom ou une adresse, sans espace.', section: 'dest', focus: '#log-host' };
    const values = {};
    if (L.enabled.checked !== !!net.pc_logging_enabled) values.pc_logging_enabled = L.enabled.checked;
    if (host !== (net.mqtt_host || '')) values.mqtt_host = host;
    if (port !== net.mqtt_port) values.mqtt_port = port;
    if (Object.keys(values).length) {
      const r = await saveConfig('network', values, 'Journalisation enregistrée');
      if (!r.ok) return { message: r.reason || 'Échec de l’enregistrement.' };
    }
    const secrets = {};
    if (L.user.value.trim()) secrets.mqtt_user = L.user.value.trim();
    if (L.pass.value) secrets.mqtt_password = L.pass.value;
    if (Object.keys(secrets).length) {
      const r = await operate('/api/secrets', { values: secrets }, 'Compte du courtier enregistré');
      await loadConfig();
      if (!r.ok) return { message: r.reason || 'Compte non enregistré.' };
    }
    return { ok: true };
  }

  // ---- Fenêtre Détails : Système · Capteurs · Réseau · Maintenance ---------
  // =========================================================================
  //  Identité de la machine
  // =========================================================================
  // device_id EST node_id : l'adresse MAC d'usine lue dans l'eFuse, la seule
  // clé (sujets MQTT, enregistrements du PC, cette page). L'identifiant court
  // n'est qu'un repère visuel. Le nom et l'emplacement sont des étiquettes que
  // l'opérateur change à volonté ; le nom réseau (hostname) est un autre
  // réglage encore. Tous viennent du contrôleur, jamais de l'adresse de la page.
  const MACHINE_NAME_MAX = 32;
  const LOCATION_MAX = 48;
  const HOSTNAME_RE = /^[a-z0-9](?:[a-z0-9-]{0,29}[a-z0-9])?$/;
  const utf8Len = (s) => new TextEncoder().encode(s).length;
  const hasControlChar = (s) => /[\u0000-\u001f\u007f]/.test(s);

  function machine() {
    const n = (live() || {}).node || {};
    return {
      name: n.machine_name || n.hostname || 'Nœud hydroponique',
      short: n.short_id || (n.node_id ? String(n.node_id).slice(-6) : ''),
      id: n.device_id || n.node_id || '',
      set: !!n.machine_name_set,
      location: n.location || '',
    };
  }

  // Le nom suivi de l'identifiant court ; un nom par défaut le contient déjà.
  function machineLabel() {
    const m = machine();
    return m.set && m.short ? m.name + ' · ' + m.short : m.name;
  }

  // L'onglet du navigateur : la machine, puis la page.
  function updateTitle() {
    const b = $('#tabs button[data-tab="' + state.tab + '"] span');
    const page = b ? b.textContent.trim() : '';
    document.title = (live() ? machine().name : 'Hydroponie') + (page ? ' — ' + page : '');
  }

  // Une autre machine répond : tout ce que la page tenait pour la précédente
  // est abandonné — questions refusées, fenêtres fermées sans enregistrer,
  // saisies de dose effacées, graphique remis à zéro. Rien n'est renvoyé :
  // chaque commande porte de toute façon le démarrage (boot_id) qu'elle vise,
  // et la nouvelle machine refuserait celui de l'ancienne.
  function forgetPreviousMachine(prevNode) {
    state.switchedFrom = {
      name: prevNode.machine_name || prevNode.hostname || prevNode.node_id || '—',
      short: prevNode.short_id || String(prevNode.node_id || '').slice(-6),
      id: prevNode.node_id || '',
    };
    for (const dlg of [$('#dlg-overlay'), $('#dlg-panel')]) if (dlg._confirm) dlg._confirm(false);
    if ($('#dlg-overlay').open) closeOverlay(true);
    overlayState = null;
    if (panelState || $('#dlg-panel').open) closePanel(true);
    if ($('#dlg-confirm').open) $('#confirm-cancel').click();
    for (const el of $$('#pump-cards input[id^="dose-"], #tank-cards .manual-row input')) el.value = '';
    clearCardMessages();
    state.config = null;
    state.session = SessionHistory.create({});
    if (state.chart) state.chart.update();
  }

  function buildIdentityTab(sec, ctx) {
    const net = cfgObj('network') || {};
    const m = machine();
    const name = h('input', { type: 'text', id: 'id-name', autocomplete: 'off', spellcheck: 'false', value: net.machine_name || '',
                              placeholder: m.set ? '' : m.name + ' (par défaut)' });
    const where = h('input', { type: 'text', id: 'id-location', autocomplete: 'off', value: net.location || '',
                               placeholder: 'facultatif — ex. serre, étagère du haut' });
    const host = h('input', { type: 'text', id: 'id-hostname', autocomplete: 'off', spellcheck: 'false', value: net.hostname || '',
                              placeholder: ((live() || {}).node || {}).hostname || '' });
    add(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Nom et emplacement' }),
        fieldOf('Nom de la machine', name, '1 à ' + MACHINE_NAME_MAX + ' octets ; affiché dans le bandeau et le titre de l’onglet.'),
        fieldOf('Emplacement', where, 'Facultatif, ' + LOCATION_MAX + ' octets au plus.'),
        fieldOf('Nom réseau', host, 'Minuscules, chiffres et tirets : http://nom.local/. Le changer reconnecte le Wi-Fi quelques secondes.')),
      h('div', { class: 'col' },
        h('h3', { text: 'Identifiant matériel' }),
        h('div', { class: 'status-lines', id: 'id-facts' }),
        h('div', { id: 'id-url' }),
        h('div', { class: 'row' }, h('button', { class: 'small', type: 'button', id: 'btn-copy-identity', onclick: copyIdentity }, 'Copier les détails')))));
    ctx.identity = { name, where, host };
    refreshIdentityTab(sec, ctx);
  }

  function refreshIdentityTab() {
    const facts = $('#id-facts');
    if (!facts) return;
    const d = live() || {};
    const n = d.node || {}, net = d.network || {};
    const m = machine();
    const line = (what, text, title) => h('div', { class: 'line' }, h('span', { class: 'what', text: what }),
      h('span', { class: 'small mono', text, title: title || text }));
    fill(facts,
      line('Identifiant', m.id || '—'),
      line('Identifiant court', m.short ? m.short + ' (repère visuel)' : '—'),
      line('Adresse MAC', n.mac || '—'),
      line('Micrologiciel', (n.firmware_version || '—') + ' · ' + (n.build_id || '—')),
      line('Nom réseau', (net.hostname || n.hostname || '—') + (net.hostname_conflict ? ' (nom déjà pris : nom de repli)' : '')));
    const url = $('#id-url');
    const ip = net.ip || ((net.access_point || {}).active ? net.access_point.ip : null);
    if (url.dataset.ip !== String(ip) || url.dataset.host !== String(net.hostname)) {
      url.dataset.ip = String(ip);
      url.dataset.host = String(net.hostname);
      fill(url, appUrlLine(ip, net.hostname || n.hostname, true));
    }
  }

  function identityText() {
    const d = live() || {};
    const n = d.node || {}, net = d.network || {};
    const m = machine();
    const host = net.hostname || n.hostname || '';
    return ['Machine : ' + m.name + (m.set ? '' : ' (nom par défaut)'),
      'Emplacement : ' + (m.location || '—'),
      'Identifiant matériel : ' + m.id,
      'Adresse MAC : ' + (n.mac || '—'),
      'Nom réseau : ' + (host ? host + ' (http://' + host + '.local/)' : '—'),
      'Adresse : ' + (net.ip ? 'http://' + net.ip + '/' : '—'),
      'Micrologiciel : ' + (n.firmware_version || '—') + ' (' + (n.build_id || '—') + ')'].join('\n');
  }

  async function copyIdentity() {
    try {
      await navigator.clipboard.writeText(identityText());
      toast('Détails de la machine copiés');
    } catch (e) {
      toast('Copie impossible dans ce navigateur', true);
    }
  }

  async function saveIdentity(ctx) {
    const I = ctx.identity;
    if (!I) return { ok: true };
    const net = cfgObj('network') || {};
    const name = I.name.value.trim();
    const where = I.where.value.trim();
    const host = I.host.value.trim().toLowerCase();
    const values = {};
    if (name !== (net.machine_name || '')) {
      if (!name) return { message: 'Donnez un nom à la machine (1 à ' + MACHINE_NAME_MAX + ' octets).', section: 'id', focus: '#id-name' };
      if (utf8Len(name) > MACHINE_NAME_MAX) return { message: 'Nom de la machine : ' + MACHINE_NAME_MAX + ' octets au plus (un accent en compte deux).', section: 'id', focus: '#id-name' };
      if (hasControlChar(name)) return { message: 'Nom de la machine : caractères invisibles refusés.', section: 'id', focus: '#id-name' };
      values.machine_name = name;
    }
    if (where !== (net.location || '')) {
      if (utf8Len(where) > LOCATION_MAX) return { message: 'Emplacement : ' + LOCATION_MAX + ' octets au plus.', section: 'id', focus: '#id-location' };
      if (hasControlChar(where)) return { message: 'Emplacement : caractères invisibles refusés.', section: 'id', focus: '#id-location' };
      values.location = where;
    }
    const hostChanged = host !== (net.hostname || '');
    if (hostChanged) {
      if (!HOSTNAME_RE.test(host)) return { message: 'Nom réseau : minuscules, chiffres et tirets, 1 à 31 caractères, sans tiret au début ni à la fin.', section: 'id', focus: '#id-hostname' };
      values.hostname = host;
    }
    if (!Object.keys(values).length) return { ok: true };
    const ip = ((live() || {}).network || {}).ip || null;
    const viaName = /\.local$/i.test(location.hostname);
    if (hostChanged) {
      const ok = await confirmDialog('Changer le nom réseau',
        'Le nœud se reconnecte au Wi-Fi quelques secondes, puis répond à http://' + host + '.local/ (si le réseau le permet). '
        + (ip ? 'L’adresse numérique http://' + ip + '/ reste le recours. ' : '')
        + (viaName && ip ? 'Cette page passe par l’ancien nom : elle continuera par l’adresse numérique.' : 'Le dosage et les sorties ne sont pas touchés.'),
        'Changer le nom');
      if (!ok) return { section: 'id', focus: '#id-hostname' };
    }
    let r = await saveConfig('network', values, hostChanged ? null : 'Identité enregistrée');
    // Réponse perdue (le Wi-Fi qui se reconnecte, par exemple) : la page relit
    // la configuration dès que le nœud répond et dit ce qui est réellement
    // enregistré, au lieu de laisser une issue inconnue.
    if (!r.ok && r.unknown) {
      for (let i = 0; i < 15 && !r.ok; ++i) {
        await new Promise((res) => setTimeout(res, 2000));
        const c = await api('/api/config').catch(() => null);
        if (!c || !c.ok || !c.data) continue;
        state.config = c.data;
        const now = (c.data.objects || {}).network || {};
        const applied = Object.keys(values).every((k) => (now[k] || '') === (values[k] || ''));
        r = applied ? { ok: true } : { ok: false, reason: 'Non enregistré : rien n’a changé sur le nœud.' };
      }
      if (r.ok) panelError('');
    }
    if (!r.ok) return { message: r.reason || 'Non enregistré.', section: 'id' };
    if (hostChanged) {
      toast('Nom réseau : ' + host + '.local — le Wi-Fi du nœud se reconnecte');
      if (viaName && ip) setTimeout(() => { location.href = 'http://' + ip + '/' + location.hash; }, 2500);
    }
    refreshSoon();
    return { ok: true };
  }


  function openDetailsPanel(start) {
    openPanel({
      title: 'Détails', sub: 'Identité, santé du système, capteurs, réseau et maintenance', ctx: {}, start,
      saveLabel: 'Enregistrer',
      onSave: saveIdentity,
      tabs: [
        { id: 'id', label: 'Identité', build: buildIdentityTab, refresh: refreshIdentityTab },
        { id: 'sys', label: 'Système', build: (s) => drawDetailsSys(s), refresh: (s) => drawDetailsSys(s) },
        { id: 'sensors', label: 'Capteurs', build: (s) => drawDetailsSensors(s), refresh: (s) => drawDetailsSensors(s) },
        { id: 'net', label: 'Réseau', build: (s) => drawDetailsNet(s), refresh: (s) => drawDetailsNet(s) },
        { id: 'maint', label: 'Maintenance', build: buildDetailsMaint, refresh: refreshForgetButtons },
      ],
    });
  }

  const kvList = (rows) => h('dl', { class: 'kv' }, rows.filter(Boolean).map(([k, v]) => [h('dt', { text: k }), h('dd', { text: v, title: v })]));

  function drawDetailsSys(sec) {
    if (sec.contains(document.activeElement)) return;
    const d = live() || {};
    const node = d.node || {}, sys = d.system || {}, stor = d.storage || {}, c = d.control || {}, a = d.outputs || {};
    const kib = (v) => (isNum(v) ? Math.round(v / 1024) + ' Kio' : '—');
    const inh = (c.inhibitions || []).join(', ') || 'aucune';
    fill(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Micrologiciel et mémoire' }),
        kvList([
          ['Version', (node.firmware_version || '—') + (node.simulated ? ' (simulation)' : '')],
          ['Build', node.build_id || '—'],
          ['En marche depuis', durText(node.uptime_s) + (sys.reset_reason ? ' · ' + sys.reset_reason : '')],
          ['Configuration', T('cfgstore', stor.config_storage)],
          ['État de contrôle', T('ledger', stor.control_storage)],
          ['Tas libre / minimum', kib(sys.heap_free) + ' / ' + kib(sys.heap_min)],
          ['Plus grand bloc', kib(sys.heap_largest_block)],
        ]),
        h('h3', { text: 'Tâches (pile libre minimale)' }),
        kvList((sys.tasks || []).filter((t) => t.running).map((t) => [T('task', t.name), (t.stack_free_min_bytes | 0) + ' / ' + (t.stack_bytes | 0) + ' o']))),
      h('div', { class: 'col' },
        h('h3', { text: 'Contrôle et sorties' }),
        kvList([
          ['Session', (d.batch || {}).active ? (c.dosing_running ? 'en marche' : 'arrêtée') : 'aucune'],
          ['Phase', T('phase', c.phase)],
          ['Décision', c.last_decision || '—'],
          ['Inhibitions', inh.length > 80 ? inh.slice(0, 77) + '…' : inh],
          ['Sorties commandées', (a.channels || []).filter((x) => x.commanded_on).map((x) => x.instance).join(', ') || 'aucune'],
          ['Génération', String(a.generation || 0)],
          ['Latence OFF max', isNum(a.max_off_latency_ms) ? fmt(a.max_off_latency_ms, 3) + ' ms' : '—'],
          ['Doses démarrées / refusées', (a.doses_started | 0) + ' / ' + (a.doses_refused | 0)],
        ]))));
  }

  function drawDetailsSensors(sec) {
    if (sec.contains(document.activeElement)) return;
    const d = live() || {};
    const s = d.sensors || {};
    const hex = (c) => (c && isNum(c.raw) ? '0x' + c.raw.toString(16).toUpperCase().padStart(4, '0') : '—');
    const r = (d.time || {}).rtc || {};
    fill(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Capteur PHEC (RS-485)' }),
        kvList([
          ['Liaison', T('link', s.link) + ' · ' + T('mstate', s.state)],
          ['Trame', 'n° ' + (s.sample_seq | 0)],
          ['Mots bruts', ['ph', 'ec_ms_cm', 'temperature_c', 'tds_ppm', 'salinity_ppm'].map((k) => hex(s[k])).join(' ')],
          ['Scrutation', isNum(s.period_ms) ? s.period_ms + ' ms · fraîcheur ' + s.freshness_ms + ' ms' : '—'],
          ['Lectures réussies / échouées', (s.polls_ok | 0) + ' / ' + (s.polls_failed | 0)],
        ]),
        h('div', { class: 'row' }, h('button', { class: 'small', type: 'button', onclick: () => leavePanelThen(() => showTab('sensor')) }, 'Capteur PHEC…'))),
      h('div', { class: 'col' },
        h('h3', { text: 'Cuves et RTC' }),
        kvList((d.tanks || []).map((t) => [t.name || t.id,
          (TANK_SOURCES[t.source] || t.source) + ' · ' + T('tankstate', t.state)
          + (isNum(t.raw_mm) ? ' · brut ' + t.raw_mm + ' mm' : '') + (isNum(t.age_ms) ? ' · ' + fmt(t.age_ms / 1000, 1) + ' s' : '')
          + (t.source !== 'manual' ? ' · ' + (t.samples_ok | 0) + '/' + (t.samples_bad | 0) : '') + (t.error ? ' · ' + T('tankerr', t.error) : '')])
          .concat([['RTC DS3231', rtcShort(r).text + (r.error && r.present ? ' · ' + T('tankerr', r.error) : '')]])),
        h('div', { class: 'row' }, h('button', { class: 'small', type: 'button', onclick: () => leavePanelThen(() => showTab('reservoir')) }, 'Réservoir…')))));
  }

  function drawDetailsNet(sec) {
    if (sec.contains(document.activeElement)) return;
    const d = live() || {};
    const n = d.network || {}, ap = n.access_point || {}, c = n.candidate || {};
    const ageS = state.lastFrameMs ? (Date.now() - state.lastFrameMs) / 1000 : null;
    fill(sec, h('div', { class: 'panel-cols' },
      h('div', { class: 'col' },
        h('h3', { text: 'Navigateur ↔ nœud' }),
        kvList([
          ['Lien', state.stale ? 'perdu (reconnexion…)' : (state.ws ? 'en direct (WebSocket)' : 'interrogation périodique')],
          ['Dernière trame', ageS !== null ? 'il y a ' + durText(ageS) : '—'],
          ['Par', location.host],
        ])),
      h('div', { class: 'col' },
        h('h3', { text: 'Wi-Fi du nœud' }),
        kvList([
          ['Phase', T('netphase', n.phase)],
          ['Station', T('wifi', n.wifi) + (n.ip ? ' · ' + n.ip : '')],
          ['Signal', n.wifi === 'connected' && isNum(n.rssi_dbm) ? n.rssi_dbm + ' dBm · ' + signalWord(n.rssi_dbm) : '—'],
          ['Point d’accès', ap.active ? (ap.ssid || '') + ' · ' + (ap.ip || '') + ' · ' + (ap.clients | 0) + ' appareil(s)' : 'arrêté'],
          ['Dernier essai', c.state && c.state !== 'idle' ? (c.ssid || '') + ' : ' + T('candidate', c.state) : '—'],
          ['Nom d’hôte', (n.hostname || '—') + (n.hostname_conflict ? ' (conflit)' : '')],
        ]))));
  }

  function buildDetailsMaint(sec) {
    const item = (label, text, btn) => h('div', { class: 'maint-item' }, h('div', {}, h('strong', { text: label }), h('div', { class: 'small faint', text })), btn);
    add(sec, h('div', { class: 'maint-list' },
      item('Copier le diagnostic', 'État du nœud en JSON, sans identifiants ni secrets.',
        h('button', { class: 'small', type: 'button', onclick: copyDiagnostic }, 'Copier')),
      item('Réinitialiser le Wi-Fi', 'Oublie le réseau enregistré ; le nœud ne sert plus que son point d’accès.',
        h('button', { class: 'small danger forget-wifi', type: 'button', onclick: forgetWifi }, 'Réinitialiser…')),
      item('Redémarrer le nœud', 'Toutes les sorties passent à l’arrêt, puis le nœud redémarre.',
        h('button', { class: 'small danger', type: 'button', id: 'btn-reboot', onclick: async () => {
          const ok = await confirmDialog('Redémarrer le nœud', 'Toutes les sorties passent à l’arrêt, puis le nœud redémarre.', 'Redémarrer');
          if (ok) await operate('/api/maintenance', { action: 'reboot' }, 'Redémarrage demandé');
        } }, 'Redémarrer…'))));
    refreshForgetButtons();
  }

  async function copyDiagnostic() {
    const d = live();
    if (!d) return;
    // Les identifiants réseau et les secrets ne sont jamais copiés.
    const out = {
      node: { id: d.node.node_id, device_id: d.node.device_id || d.node.node_id, machine_name: d.node.machine_name, location: d.node.location || null,
        hostname: d.node.hostname, firmware: d.node.firmware_version, build: d.node.build_id, uptime_s: d.node.uptime_s, boot_id: d.node.boot_id },
      time: d.time, sensors: d.sensors, tanks: d.tanks, control: d.control, outputs: d.outputs, system: d.system,
    };
    try {
      await navigator.clipboard.writeText(JSON.stringify(out, null, 2));
      toast('Diagnostic copié');
    } catch (e) {
      toast('Copie impossible dans ce navigateur', true);
    }
  }

  // ---- La page : quatre cartes de synthèse ---------------------------------
  // Un état, la prochaine action utile, et UNE entrée de configuration par
  // carte. Les détails, adresses brutes et explications sont dans les fenêtres.
  function renderConnectivity() {
    const d = live();
    if (!d) return;
    const host = $('#conn-cards');
    // Pas de reconstruction sous le doigt ou le clavier de l'opérateur.
    if (host.contains(document.activeElement)) return;
    const net = d.network || {};
    const ap = net.access_point || {};
    const pc = net.pc_logging || {};
    const time = d.time || {};
    const node = d.node || {};
    const s = d.sensors || {};
    const line = (what, st, kind, title) => h('div', { class: 'line' },
      h('span', { class: 'dot ' + (kind || '') }),
      h('span', { class: 'what', text: what }),
      h('span', { class: 'val', text: st, title: title || st }));
    const head = (title, btnLabel, fn, aria) => h('div', { class: 'conn-head' }, h('h2', { text: title }),
      h('button', { class: 'cog-btn small', type: 'button', 'aria-label': aria, onclick: fn },
        h('span', { class: 'cog', 'aria-hidden': 'true', text: '⚙' }), h('span', { text: btnLabel })));
    const ageS = state.lastFrameMs ? (Date.now() - state.lastFrameMs) / 1000 : null;
    const staOk = net.wifi === 'connected';
    const reachIp = staOk ? net.ip : (ap.active ? ap.ip : null);

    const q = time.quality || 'unsynced';
    const rtc = rtcShort(time.rtc);
    const c = d.control || {};
    const session = d.batch || {};
    const tankText = (t) => (t.source === 'manual'
      ? 'Manuel · ' + (isNum(t.volume_l) ? fmt(t.volume_l, 1) + ' L' : 'non saisi')
      : (TANK_SOURCES[t.source] || t.source) + ' · ' + (t.usable ? fmt(t.volume_l, 1) + ' L' : tankStateView(t).text));
    const tankKind = (t) => (t.source === 'manual' ? (isNum(t.volume_l) ? 'ok' : '') : (t.usable ? 'ok' : 'warn'));

    fill(host,
      h('article', { class: 'card conn-card', id: 'conn-net' },
        head('Réseau', 'Réseau', () => openNetworkPanel('wifi'), 'Configurer le réseau'),
        line('Navigateur ↔ nœud', state.stale ? 'lien perdu' : (state.ws ? 'en direct' : 'interrogation'), state.stale ? 'bad' : (state.ws ? 'ok' : 'warn'),
             ageS !== null ? 'dernière trame il y a ' + durText(ageS) : null),
        line('Wi-Fi', staOk ? (net.ssid || '—') + (isNum(net.rssi_dbm) ? ' · signal ' + signalWord(net.rssi_dbm) : '')
          : (net.saved_network ? T('netphase', net.phase) : 'aucun réseau enregistré'), staOk ? 'ok' : (net.saved_network ? 'warn' : '')),
        line('Point d’accès', ap.active ? 'actif · ' + (ap.ssid || '') : 'en veille', ap.active ? 'ok' : ''),
        reachIp ? appUrlLine(reachIp, net.hostname, false) : null),
      h('article', { class: 'card conn-card', id: 'conn-clock' },
        head('Horloge', 'Horloge', () => openClockPanel('time'), 'Configurer l’horloge'),
        h('div', { class: 'clock-now', text: q === 'unsynced' ? 'Heure non valide' : (time.local_time || '—') }),
        line('Source', timeSourceText(time), q === 'unsynced' ? 'warn' : 'ok'),
        line('Fuseau', tzShort(time.timezone), ''),
        line('RTC', rtc.text, rtc.kind),
        q === 'unsynced' ? h('div', { class: 'small warn-text', text: 'Éclairage programmé à l’arrêt tant que l’heure manque.' }) : null),
      h('article', { class: 'card conn-card', id: 'conn-log' },
        head('Journalisation PC', 'Journalisation', () => openLoggingPanel('dest'), 'Configurer la journalisation PC'),
        line('Envoi', pc.enabled ? (pc.collector === 'ready' ? 'actif' : 'en attente du collecteur') : 'désactivé', pc.enabled ? (pc.collector === 'ready' ? 'ok' : 'warn') : ''),
        pc.enabled ? line('Courtier', T('broker', pc.broker), pc.broker === 'connected' ? 'ok' : 'warn') : null,
        pc.enabled ? line('Collecteur', T('collector', pc.collector), pc.collector === 'ready' ? 'ok' : 'warn') : null,
        pc.enabled ? line('Envois', (pc.records_published_not_confirmed | 0) + ' publiés · ' + (pc.records_discarded | 0) + ' abandonnés', pc.records_discarded > 0 ? 'warn' : '') : null,
        !pc.enabled ? h('div', { class: 'small faint', text: 'Le nœud fonctionne normalement sans PC.' }) : null),
      h('article', { class: 'card conn-card', id: 'conn-sys' },
        head('Système et capteurs', 'Détails', () => openDetailsPanel('sys'), 'Détails du système, des capteurs et maintenance'),
        line('Contrôle', session.active ? (c.dosing_running ? 'session en marche' : 'session arrêtée')
          : 'aucune session' + ((d.storage || {}).control_storage === 'ok' ? '' : ' · registre indisponible'),
          (d.storage || {}).control_storage === 'ok' ? 'ok' : 'bad'),
        line('PHEC', (s.fault || {}).latched ? 'défaut à acquitter' : (s.link === 'online' && s.state ? T('mstate', s.state) : T('link', s.link)),
             (s.fault || {}).latched ? 'bad' : linkKind(s)),
        (d.tanks || []).map((t) => line(t.name || t.id, tankText(t), tankKind(t))),
        line('Machine', machineLabel(), '', machine().id),
        line('Micrologiciel', (node.firmware_version || '—') + ' · depuis ' + durText(node.uptime_s), '', node.build_id)));
  }

  // =========================================================================
  //  Onglets, clavier, démarrage
  // =========================================================================
  const TABS = ['dashboard', 'nutrients', 'lights', 'reservoir', 'sensor', 'connectivity'];
  // Les anciennes adresses mènent à la page qui les a absorbées.
  const REDIRECTS = {
    graph: 'dashboard', pumps: 'nutrients', bottles: 'nutrients',
    // Les réglages des boucles sont passés sur les cartes de lecture, et la
    // session sur le bandeau : ce qui reste de l'ancienne page de paramètres
    // est le réservoir. Les anciens signets y arrivent.
    control: 'reservoir', params: 'reservoir', settings: 'reservoir',
    // L'ancien étalonnage analogique est remplacé par Capteur PHEC ; ses
    // signets arrivent sur l'étalonnage du capteur.
    calibration: 'sensor',
  };

  function showTab(name) {
    const raw = String(name || '');
    const [base, sub] = raw.split('/');
    const target = REDIRECTS[base] || base;
    if (TABS.indexOf(target) < 0) return;
    if (base === 'calibration') sensor.view = 'cal';
    else if (target === 'sensor' && sub) sensor.view = sub;
    state.tab = target;
    for (const b of $$('#tabs button')) b.classList.toggle('active', b.dataset.tab === target);
    for (const s of $$('.tab')) s.classList.toggle('active', s.id === 'tab-' + target);
    // Les pages de conduite tiennent dans la fenêtre ; les pages de réglage
    // peuvent défiler.
    $('#content').classList.toggle('fixed', target === 'dashboard');
    clearCardMessages();
    if (location.hash.slice(1) !== target) history.replaceState(null, '', '#' + target);
    updateTitle();
    renderCurrentTab();
    if (target === 'dashboard' && state.chart) { state.chart.resize(); state.chart.update(); }
  }

  function renderCurrentTab() {
    if (!live()) return;
    switch (state.tab) {
      case 'dashboard': renderDashboard(); break;
      case 'nutrients': renderNutrients(); break;
      case 'lights': renderLights(); break;
      case 'reservoir': renderReservoir(); break;
      case 'sensor': renderSensor(); break;
      case 'connectivity': renderConnectivity(); break;
      default: break;
    }
  }

  function renderAll() {
    renderChrome();
    renderCurrentTab();
    panelRefresh();
  }

  function typing(el) {
    return el && (el.tagName === 'INPUT' || el.tagName === 'SELECT' || el.tagName === 'TEXTAREA' || el.isContentEditable);
  }

  function onKey(ev) {
    if (ev.ctrlKey || ev.altKey || ev.metaKey) return;
    const open = $$('dialog').some((d) => d.open);
    if (ev.key === 'Escape' && open) return;  // géré par la superposition
    // Un raccourci d'onglet ne se déclenche jamais pendant une saisie : ni la
    // cible de l'événement ni l'élément actif ne doivent être un champ.
    if (typing(ev.target) || typing(document.activeElement) || open) return;
    if (ev.key >= '1' && ev.key <= '6') {
      ev.preventDefault();
      showTab(TABS[Number(ev.key) - 1]);
      return;
    }
    if (ev.key === '?') {
      ev.preventDefault();
      openHelp();
    }
  }

  function openHelp() {
    document.body.classList.add('show-shortcuts');
    const dlg = $('#dlg-help');
    fill($('#help-body'),
      h('dl', { class: 'kv' },
        h('dt', { text: '1 – 6' }), h('dd', { text: 'Changer d’onglet' }),
        h('dt', { text: 'Entrée' }), h('dd', { text: 'Valider le formulaire ou la superposition en cours' }),
        h('dt', { text: 'Échap' }), h('dd', { text: 'Fermer la superposition sans enregistrer' }),
        h('dt', { text: '?' }), h('dd', { text: 'Cette aide' })));
    dlg.showModal();
  }

  async function init() {
    state.session = SessionHistory.create({});
    state.chart = HydroChart.create({
      host: $('#chart-host'),
      tip: $('#chart-tip'),
      session: () => state.session,
      loops: () => (live() && live().control ? live().control.loops : null),
      // pompe -> rôle de sa bouteille, pour la couleur des impulsions.
      roles: () => {
        const map = {};
        const bottles = (live() && live().inventory && live().inventory.bottles) || [];
        for (const b of bottles) if (b.pump && b.role) map[b.pump] = b.role;
        return map;
      },
    });

    for (const b of $$('#tabs button')) b.addEventListener('click', () => showTab(b.dataset.tab));
    for (const b of $$('#range-group button')) {
      b.addEventListener('click', () => {
        const s = Number(b.dataset.range);
        state.chart.setScope(s);
        for (const o of $$('#range-group button')) o.classList.toggle('active-toggle', o === b);
      });
    }
    $('#range-group button[data-range="600"]').classList.add('active-toggle');
    // Température, TDS et salinité : un sélecteur plutôt que cinq échelles
    // sur un même tracé.
    for (const b of $$('#metric-group button')) {
      b.addEventListener('click', () => {
        state.chart.setMetric(b.dataset.metric);
        for (const o of $$('#metric-group button')) o.classList.toggle('active-toggle', o === b);
      });
    }
    $('#metric-group button[data-metric="phec"]').classList.add('active-toggle');
    for (const b of $$('#sensor-subtabs button')) b.addEventListener('click', () => showSensorView(b.dataset.view));
    $('#phec-chip').addEventListener('click', () => showTab('sensor'));
    $('#alert-action').addEventListener('click', onAlertAction);
    $('#node-id-badge').addEventListener('click', () => leavePanelThen(() => openDetailsPanel('id')));

    // Les deux seules commandes de session, ici et nulle part ailleurs.
    $('#btn-start').addEventListener('click', startSession);
    $('#btn-stop').addEventListener('click', stopSession);
    $('#btn-dose-review').addEventListener('click', openDoseReview);
    // Le corps de la carte choisit la boucle ; l'engrenage ouvre ses réglages.
    // Les deux sont des boutons frères : l'événement de l'un n'atteint jamais
    // l'autre, et le clavier les atteint séparément.
    $('#toggle-ph').addEventListener('click', () => toggleLoop('ph'));
    $('#toggle-ec').addEventListener('click', () => toggleLoop('ec'));
    $('#gear-ph').addEventListener('click', (ev) => { ev.stopPropagation(); openPhSettings(); });
    $('#gear-ec').addEventListener('click', (ev) => { ev.stopPropagation(); openEcSettings(); });
    $('#help-close').addEventListener('click', () => { $('#dlg-help').close(); document.body.classList.remove('show-shortcuts'); });
    $('#btn-loop').addEventListener('click', () => openLoopPanel('ec'));
    wireReservoir();
    wireOverlay();
    wirePanel();

    document.addEventListener('keydown', onKey);
    window.addEventListener('resize', () => { if (state.chart) state.chart.resize(); });
    // Le graphique suit la place réellement disponible, y compris quand la
    // ligne d'alerte apparaît ou disparaît.
    if (typeof ResizeObserver === 'function') {
      new ResizeObserver(() => { if (state.chart) state.chart.resize(); }).observe($('#chart-host'));
    }

    // La classe de mise en page de l'onglet initial doit être posée, même sans
    // ancre dans l'adresse.
    showTab(location.hash.slice(1) || 'dashboard');

    await Promise.all([loadConfig(), pollOnce().catch(() => {})]);
    const caps = await apiRetry('/api/capabilities');
    if (caps.ok) state.caps = caps.data;
    connectWs();
    state.watchdog = setInterval(watchdogTick, 1000);
    renderAll();
  }

  // Exposé pour le harnais de navigateur : il vérifie LA mise en forme
  // utilisée, pas une copie de la règle.
  window.hydroElapsedText = elapsedText;
  // Les impulsions réellement retenues par la page, telles que le graphique
  // les dessine : le harnais vérifie CES intervalles, pas une reconstruction.
  window.hydroPulses = () => (state.session && state.session.pulses ? state.session.pulses() : []);
  // L'âge des mesures tel que la page le tient, et la révision de contrôle
  // qu'elle enverra : le harnais lit l'état réel, pas une reconstruction.
  window.hydroAges = () => ({ shown: shownAgeMs(), newest: newestAgeMs(), linkLost: !!state.stale });
  window.hydroLiveRevision = () => (state.live && state.live.control ? state.live.control.control_revision : null);

  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', init);
  else init();
})();
