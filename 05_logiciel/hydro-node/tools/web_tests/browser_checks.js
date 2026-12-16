/* browser_checks.js — harnais de navigateur pour l'interface locale.
 *
 * Chargé dans la page servie par tools/web_mock/server.js :
 *
 *   node tools/web_mock/server.js
 *   ouvrir http://localhost:8787/ puis, dans la console :
 *     const s = document.createElement('script'); s.src = '/mock/tests/browser_checks.js';
 *     document.head.append(s);
 *     await window.hydroChecks.run();     // → { passed, failed, results }
 *
 * Il n'est JAMAIS embarqué dans le micrologiciel : il vit hors de web/.
 * Il n'exerce que ce que l'opérateur voit : le DOM réel, les touches réelles,
 * les requêtes réelles vers le nœud simulé.
 *
 * Révision 4 : les commandes de session vivent dans le bandeau, une seule
 * superposition de bouteille sert les deux onglets, une dose préférée par
 * litre est partagée par la boucle EC, une attente par bouteille espace les
 * événements, les forçages d’éclairage tiennent, et les recettes se
 * sélectionnent.
 *
 * Révision 7 : le capteur PHEC (RS-485) remplace les entrées analogiques ;
 * l’onglet Étalonnage devient « Capteur PHEC » (Mesures, Communication,
 * Étalonnage, Diagnostics), un défaut capteur arrête le dosage et se
 * verrouille jusqu’à acquittement, et les commandes de conduite portent la
 * révision de contrôle exigée par le nœud.
 *
 * Révision d’interface 2 (20-nov) : UNE fenêtre de configuration (même taille
 * pour toutes, à une taille d’écran donnée ; onglets, contenu, état et pied
 * toujours aux mêmes places, aucune fenêtre empilée), « ⚙ Boucle de
 * contrôle » remplace la section des réglages partagés, la mise en service
 * tient sur une ligne, la circulation occupe toute la largeur sous les deux
 * cuves, et Connectivité devient quatre cartes en grille 2 × 2.
 *
 * Identité (21-nov) : le bandeau, le titre de l’onglet et chaque fenêtre
 * nomment la machine qui répond ; Système › Identité règle son nom, son
 * emplacement et son nom réseau ; une autre machine qui répond à la même
 * adresse fait tout abandonner, sans rien renvoyer.
 *
 * Câblage des lumières (16-déc, format 11) : R2 / R3 diffèrent d’une machine
 * à l’autre. Chaque carte de lumière dit si un relais y est branché ; une
 * lumière non branchée n’offre ni heures ni forçage et reste à l’arrêt.
 */
(function () {
  'use strict';

  const $ = (s, r) => (r || document).querySelector(s);
  const $$ = (s, r) => Array.from((r || document).querySelectorAll(s));
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  const visible = (el) => !!el && el.getClientRects().length > 0;

  // L'état du nœud, lu par la même API que la page : le harnais n'inspecte
  // jamais les variables internes de l'application.
  const nodeState = async () => {
    // Tagged, so the mock counts only the page's own reads.
    try { return await (await fetch('/api/status?probe=harness')).json(); } catch (e) { return {}; }
  };
  // Les commandes de conduite portent la révision de contrôle affichée, comme
  // la page : sans elle le nœud refuse, et le contrôle ne prouverait rien.
  const controlRevision = async () => ((await nodeState()).control || {}).control_revision;

  // Le n\u0153ud pousse son \u00e9tat toutes les deux secondes. Apr\u00e8s avoir
  // chang\u00e9 quelque chose de son c\u00f4t\u00e9, on attend que la PAGE l'ait re\u00e7u
  // et redessin\u00e9, et pas seulement que le n\u0153ud l'ait accept\u00e9.
  const waitForText = (target, re, ms) => waitFor(() => {
    const el = typeof target === 'function' ? target() : $(target);
    return !!el && re.test(el.innerText);
  }, ms || 9000);

  const results = [];
  let current = null;
  function check(cond, detail) {
    if (!cond) current.problems.push(detail);
  }

  async function test(name, fn) {
    current = { name, problems: [] };
    try {
      await fn();
    } catch (e) {
      current.problems.push('exception: ' + (e && e.stack ? e.stack.split('\n')[0] : e));
    }
    results.push({ name, ok: current.problems.length === 0, problems: current.problems });
  }

  // --- pilotage clavier réel ------------------------------------------------
  function key(k, target) {
    const el = target || document.body;
    for (const type of ['keydown', 'keypress', 'keyup']) {
      el.dispatchEvent(new KeyboardEvent(type, { key: k, bubbles: true, cancelable: true }));
    }
  }

  async function waitFor(fn, ms) {
    const until = Date.now() + (ms || 3000);
    while (Date.now() < until) {
      if (await fn()) return true;
      await sleep(50);
    }
    return false;
  }

  const activeTab = () => {
    const s = $('.tab.active');
    return s ? s.id.replace('tab-', '') : null;
  };
  const showTab = async (name) => {
    const b = $$('#tabs button').find((x) => x.dataset.tab === name);
    if (b) b.click();
    await sleep(120);
  };

  // Départ exige un capteur qualifié pour chaque boucle choisie, sans verrou
  // ni maintenance : un contrôle qui veut une session attend cet état, comme
  // l'opérateur attend la pastille « prête », puis clique.
  async function sensorReadyForStart(ms) {
    const ready = await waitFor(async () => {
      const d = await nodeState();
      const s = d.sensors || {}, g = s.gates || {}, loops = (d.control || {}).loops || {};
      if ((s.fault || {}).latched || (s.maintenance && s.maintenance !== 'none')) return false;
      return (!(loops.ph || {}).enabled || g.ph === 'ready') && (!(loops.ec || {}).enabled || g.ec === 'ready');
    }, ms || 40000);
    // ...and the PAGE has caught up: Départ is clickable only once the page knows no session runs
    // (a session stopped by a raw request reaches the page with the next pushed document).
    const clickable = await waitFor(async () => !$('#btn-start').disabled &&
                                                !((await nodeState()).control || {}).dosing_running, 8000);
    return ready && clickable;
  }

  // =========================================================================
  //  Surface : ce qui doit avoir disparu
  // =========================================================================
  async function checkRetiredSurfaceIsGone(topic) {
    const text = document.body.innerText;
    for (const word of ['mode manuel', 'Entrer en mode', 'Quitter le mode', 'Reprendre les programmes',
                        'GPIO17', 'spare-mosfet', 'Sortie MOSFET libre',
                        'TOUT ARRÊTER', 'Réglages du dosage']) {
      check(!text.includes(word), `« ${word} » apparaît encore dans l'interface (${topic})`);
    }
  }

  async function checkNoManualModeOrSpareOutput() {
    for (const tab of ['dashboard', 'nutrients', 'lights', 'reservoir', 'sensor', 'connectivity']) {
      await showTab(tab);
      await checkRetiredSurfaceIsGone(tab);
    }
    await showTab('dashboard');
    // Les anciens panneaux du tableau de bord ont disparu.
    const text = document.body.innerText;
    for (const word of ['Action en cours', 'Sorties commandées', 'Lot et volume', 'Zones du profil',
                        'points)', 'Bouteille(s) basse']) {
      check(!text.includes(word), `le panneau ou la note « ${word} » subsiste sur le tableau de bord`);
    }
    check(!$('#btn-emergency'), 'un bouton d’arrêt d’urgence supplémentaire subsiste');
    // « Tout arrêter », le « ? » et les réglages globaux du dosage sont retirés :
    // ni bouton, ni raccourci caché qui commanderait l’éclairage.
    check(!$('#btn-all-off'), 'le bouton « Tout arrêter » subsiste');
    check(!$('#btn-help'), 'le bouton « ? » subsiste dans le bandeau');
    check(!$('#btn-dosing-settings'), 'le bouton des réglages globaux du dosage subsiste');
  }

  async function checkNoAuthUi() {
    const text = document.body.innerText;
    for (const word of ['Connexion', 'Se connecter', 'Mot de passe opérateur']) {
      check(!text.includes(word), `le mot « ${word} » apparaît encore dans l'interface active`);
    }
    check(!$$('input[type=password]').some(visible), 'un champ de mot de passe opérateur est visible');
    const state = await (await fetch('/api/auth/state')).json();
    check(state.enabled === false || state.ok === true, 'le nœud annonce une authentification web active');
  }

  async function checkNoExport() {
    const text = document.body.innerText;
    for (const word of ['Exporter', 'CSV', 'Télécharger']) {
      check(!text.includes(word), `l'interface propose encore « ${word} »`);
    }
    check(!$$('a[download], [download]').length, 'un déclencheur de téléchargement subsiste');
    check(typeof SessionHistory.create().toCsv === 'undefined', 'session_history expose encore toCsv');
    const removed = (await fetch('/api/export.csv')).status;
    check(removed === 410 || removed === 404, `la route d'export répond ${removed} au lieu d'être retirée`);
  }

  // =========================================================================
  //  Navigation : six onglets, redirections, raccourcis contextuels
  // =========================================================================
  async function checkSixTabsAndRedirects() {
    const tabs = $$('#tabs button').map((b) => b.dataset.tab);
    check(tabs.length === 6, `${tabs.length} onglets au lieu de six`);
    check(JSON.stringify(tabs) ===
          JSON.stringify(['dashboard', 'nutrients', 'lights', 'reservoir', 'sensor', 'connectivity']),
          'l’ordre des onglets ne correspond pas à la navigation demandée');
    // Les adresses retirées mènent à la page qui les a absorbées.
    for (const [old, expected] of [['graph', 'dashboard'], ['pumps', 'nutrients'], ['bottles', 'nutrients'],
                                   ['control', 'reservoir'], ['params', 'reservoir'],
                                   ['settings', 'reservoir']]) {
      location.hash = '#' + old;
      window.dispatchEvent(new HashChangeEvent('hashchange'));
      await sleep(60);
      // La page applique la redirection au chargement ; ici on la provoque
      // par le même chemin que le code de navigation.
      const b = $$('#tabs button').find((x) => x.dataset.tab === expected);
      check(!!b, `aucun onglet « ${expected} » pour absorber « ${old} »`);
    }
    location.hash = '#dashboard';
    await sleep(60);
  }

  async function checkTabKeysAndTyping() {
    const expected = ['dashboard', 'nutrients', 'lights', 'reservoir', 'sensor', 'connectivity'];
    for (let i = 1; i <= 6; ++i) {
      key(String(i));
      await sleep(80);
      check(activeTab() === expected[i - 1],
            `la touche ${i} a ouvert « ${activeTab()} » au lieu de « ${expected[i - 1]} »`);
    }
    // Une saisie numérique ne doit jamais changer d'onglet.
    await showTab('nutrients');
    const input = $$('#pump-cards input[id^="dose-"]').find((i) => visible(i) && !i.disabled);
    check(!!input, 'aucun champ de dose actif : test non concluant');
    if (input) {
      input.focus();
      const before = activeTab();
      key('3', input);
      key('5', input);
      await sleep(80);
      check(activeTab() === before, 'un chiffre tapé dans un champ a changé d’onglet');
      check(document.activeElement === input, 'le focus a quitté le champ pendant la frappe');
    }
    await showTab('lights');
    const time = $$('#light-cards input[type=text]').find((i) => visible(i) && !i.disabled);
    if (time) {
      time.focus();
      const before = activeTab();
      key('2', time);
      await sleep(80);
      check(activeTab() === before, 'un chiffre tapé dans une heure a changé d’onglet');
    }
    await showTab('dashboard');
  }

  // =========================================================================
  //  Tableau de bord
  // =========================================================================
  async function checkOverview() {
    await showTab('dashboard');
    await waitFor(() => $('#reading-ph .value').textContent !== '—', 4000);
    // Les commandes de session ne sont pas duppliquées ici : elles vivent une
    // seule fois, dans le bandeau.
    check(!$('#dash-run'), 'le groupe de commandes du tableau de bord subsiste');
    check($('#btn-start').closest('.topbar') !== null, 'le bouton de lancement n’est pas dans le bandeau');
    // Mesures avec leur cible ou leur plage.
    const ph = $('#reading-ph').innerText;
    const ec = $('#reading-ec').innerText;
    check(/Plage|Désactivé/.test(ph), 'la lecture pH n’annonce ni sa plage ni « Désactivé »');
    check(/Cible|Désactivé/.test(ec), 'la lecture EC n’annonce ni sa cible ni « Désactivé »');
    // Un graphique, quatre bouteilles.
    check($$('#chart-host canvas').length > 0, 'aucun graphique tracé');
    const bottles = $$('#dash-bottles .bottle-mini');
    check(bottles.length === 4, `${bottles.length} indicateurs de bouteille au lieu de quatre`);
    for (const b of bottles) {
      check(!!b.querySelector('.bar'), 'une bouteille n’a pas de barre de niveau');
      const t = b.innerText;
      check(/%|Inconnu|mL/.test(t), `une bouteille n’affiche ni pourcentage ni quantité : « ${t} »`);
    }
    // Une donnée absente ne devient jamais zéro.
    const unknown = bottles.map((b) => b.innerText).find((t) => t.includes('Inconnu'));
    check(!!unknown, 'aucune bouteille inconnue dans le jeu simulé : test non concluant');
    if (unknown) check(!/\b0 %/.test(unknown), 'une quantité inconnue est présentée comme 0 %');
  }

  async function checkRelativeTimeAxisIsStationary() {
    await showTab('dashboard');
    await waitFor(() => $$('#chart-host .u-axis').length > 0 || $$('#chart-host canvas').length > 0, 4000);
    // uPlot dessine l'axe dans le canevas : les étiquettes se vérifient par le
    // module qui les produit, pas par le DOM.
    const first = window.HydroChart.relLabel(0);
    check(first === 'Live', `le bord droit annonce « ${first} » au lieu de « Live »`);
    check(window.HydroChart.relLabel(-60) === 't-1min', 'l’étiquette à −60 s n’est pas « t-1min »');
    check(window.HydroChart.relLabel(-120) === 't-2min', 'l’étiquette à −120 s n’est pas « t-2min »');
    // Les repères ne dépendent que de la portée et de la largeur, jamais de
    // l'heure courante : deux appels séparés dans le temps donnent le même pas.
    const step1 = window.HydroChart.tickStep(600, 900);
    await sleep(1200);
    const step2 = window.HydroChart.tickStep(600, 900);
    check(step1 === step2, 'le pas des repères a changé alors que seule l’heure a avancé');
    check(step1 % 60 === 0, `le pas des repères (${step1} s) n’est pas un nombre entier de minutes`);
    // Trois portées seulement, pas de navigation.
    const ranges = $$('#range-group button').map((b) => b.dataset.range);
    check(JSON.stringify(ranges) === JSON.stringify(['600', '1800', '3600']), 'les portées ne sont pas 10 min / 30 min / 1 h');
    check(!$('#pan-left') && !$('#pan-right'), 'les flèches de navigation subsistent');
    check(!$('#btn-follow'), 'un bouton « suivre le direct » redondant subsiste');
    check(!$('#band-select'), 'le sélecteur « Zones du profil » subsiste');
  }





  // =========================================================================
  //  Nutriments (20-nov) : liste de mise en service, quatre flacons, réglages
  //  partagés, panneau large à trois sections
  // =========================================================================
  const panelOpen = () => $('#dlg-panel').open;
  async function openBottlePanel(bottle, from) {
    if (from === 'dashboard') {
      await showTab('dashboard');
      $('#dash-bottles .bottle-mini[data-bottle="' + bottle + '"] .gear').click();
    } else {
      await showTab('nutrients');
      $('#pump-cards .pump-card[data-bottle="' + bottle + '"] .settings').click();
    }
    return waitFor(panelOpen, 2000);
  }
  // Une question posée dans une fenêtre ouverte s'affiche DANS cette fenêtre
  // (couche .cfg-confirm) ; hors fenêtre, dans #dlg-confirm.
  const confirmLayer = () => $$('dialog.cfgwin[open] .cfg-confirm').find((c) => !c.hidden) || null;
  const confirmShown = () => !!confirmLayer() || $('#dlg-confirm').open;
  const confirmText = () => (confirmLayer() ? confirmLayer().innerText : $('#dlg-confirm').innerText);
  const confirmTitle = () => (confirmLayer() ? $('.cfg-confirm-title', confirmLayer()).textContent : $('#confirm-title').textContent);
  async function confirmAnswer(yes) {
    const l = confirmLayer();
    if (l) $(yes ? '.cfg-confirm-ok' : '.cfg-confirm-cancel', l).click();
    else if ($('#dlg-confirm').open) $(yes ? '#confirm-ok' : '#confirm-cancel').click();
    await sleep(200);
  }
  async function closePanelDiscarding() {
    if (!panelOpen()) return;
    $('#panel-cancel').click();
    await sleep(200);
    if (confirmShown()) await confirmAnswer(true);
  }
  // Ferme ce qui est ouvert (vue seule, puis fenêtre à onglets), en
  // abandonnant un brouillon.
  async function closeAnyWindow() {
    for (let i = 0; i < 4; ++i) {
      const d = $('dialog.cfgwin[open]');
      if (!d) return;
      (d.id === 'dlg-panel' ? $('#panel-cancel') : $('#overlay-cancel')).click();
      await sleep(200);
      if (confirmShown()) await confirmAnswer(true);
    }
  }
  const panelTab = async (id) => { $('#ptab-' + id).click(); await sleep(80); return $('#psec-' + id); };
  const rectOf = (el) => { const r = el.getBoundingClientRect(); return [r.left, r.top, r.width, r.height].map((v) => Math.round(v)).join(','); };
  const setField = (sel, v) => { const el = $(sel); el.value = v; el.dispatchEvent(new Event('input', { bubbles: true })); };
  async function openLoop(tab) {
    await closeAnyWindow();
    await showTab('nutrients');
    $('#btn-loop').click();
    if (!(await waitFor(panelOpen, 2000))) return false;
    if (tab) await panelTab(tab);
    return /Boucle de contrôle/.test($('#panel-title').textContent);
  }
  // Sur un téléphone (ou une fenêtre très basse), la fenêtre est plein écran
  // et son contenu peut défiler ; partout ailleurs, jamais.
  const phoneLayout = () => window.innerWidth <= 640 || window.innerHeight <= 520;

  async function checkNutrientCards() {
    await showTab('nutrients');
    await waitFor(() => $$('#pump-cards .pump-card').length === 4, 4000);
    const cards = $$('#pump-cards .pump-card');
    check(cards.length === 4, `${cards.length} cartes au lieu de quatre`);
    for (const c of cards) {
      check(!!c.querySelector('.settings') && /Réglages/.test(c.querySelector('.settings').textContent), 'une carte n’a pas de bouton Réglages');
      check(!!c.querySelector('.bar'), 'une carte n’a pas de barre de niveau');
      check(!!c.querySelector('.refill'), 'une carte n’a pas de bouton Remplir');
      check(!!c.querySelector('input[id^="dose-"]'), 'une carte n’a pas de champ Dose manuelle');
      check(!!c.querySelector('.doser'), 'une carte n’a pas de bouton Injecter');
      check(!!c.querySelector('.calibrate'), 'une carte n’a pas d’accès direct à l’étalonnage');
      check(/mL\/s|Débit inconnu/.test(c.querySelector('.flow').textContent), 'le débit n’est pas affiché en mL/s');
      check(!!c.querySelector('.status .pill'), 'une carte n’a pas d’état');
      check(!!c.querySelector('.role-chip'), 'une carte ne dit pas son rôle');
      const t = c.innerText;
      check(!/GPIO/.test(t), 'un GPIO est répété sur la carte principale');
      check(!/pump-\d/.test(t), 'un identifiant interne de pompe est visible sur la carte');
      check(!/^\s*Inconnu\s*$/m.test(t), 'un « Inconnu » nu, sans explication, subsiste');
    }
    // Une quantité inconnue est dite, avec la suite à donner.
    const unknown = cards.find((c) => /Quantité inconnue/.test(c.innerText));
    check(!!unknown, 'aucune quantité inconnue dans le jeu simulé : test non concluant');
    if (unknown) check(/Remplir/.test(unknown.querySelector('.why').textContent), 'une quantité inconnue n’indique pas quoi faire');
    // La mise en service tient sur une ligne ; les réglages partagés vivent
    // derrière « ⚙ Boucle de contrôle », pas dans une section de la page.
    const rd = $('#readiness');
    check(!!rd && /mise en service/i.test(rd.innerText), 'la ligne de mise en service manque');
    check(!!rd && rd.getBoundingClientRect().height <= 90, `la mise en service occupe ${rd && Math.round(rd.getBoundingClientRect().height)} px de haut`);
    check(!$('#shared-dosing') && !$('#shared-ec') && !$('#shared-ph'), 'l’ancienne section des réglages partagés subsiste');
    check(!/Réglages partagés des boucles/.test($('#tab-nutrients').innerText), 'le titre « Réglages partagés des boucles » subsiste');
    const entry = $('#btn-loop');
    check(!!entry && /Boucle de contrôle/.test(entry.innerText) && !!entry.querySelector('.cog'), 'l’accès « ⚙ Boucle de contrôle » manque');
    check(!!$('#loop-summary') && $('#loop-summary').textContent.trim() !== '', 'le résumé à côté de Boucle de contrôle manque');
    // Aucun débordement horizontal, un seul défilement (la zone de contenu).
    check(document.documentElement.scrollWidth <= window.innerWidth + 1, 'la page Nutriments déborde horizontalement');
    check(document.documentElement.scrollHeight <= window.innerHeight + 2, 'le document lui-même défile (au lieu de la zone de contenu)');
  }

  async function checkMeasuredDoseAndRefill() {
    await ensureStopped();
    await showTab('nutrients');
    const card = $('#pump-cards .pump-card');
    const input = card.querySelector('input[id^="dose-"]');
    const doser = card.querySelector('.doser');
    check(doser.textContent === 'Injecter', 'le bouton n’est pas au repos avant la dose');
    check(await waitFor(() => !doser.disabled, 4000), 'la dose manuelle est indisponible alors que le dosage est à l’arrêt');

    input.value = '';
    doser.click();
    await sleep(150);
    check(card.querySelector('.dose-err').textContent !== '', 'un volume vide n’a pas produit d’erreur locale');

    // Virgule française, aperçu de la durée, un clic, pas de confirmation.
    input.value = '5,5';
    input.dispatchEvent(new Event('input', { bubbles: true }));
    await sleep(60);
    check(/≈ .* s à .* mL\/s/.test(card.querySelector('.hint').textContent), `pas d’aperçu de la durée : « ${card.querySelector('.hint').textContent} »`);
    doser.click();
    const started = await waitFor(() => card.querySelector('.doser').textContent === 'Arrêter', 4000);
    check(started, 'le bouton n’est pas devenu « Arrêter » pendant la dose');
    check(!$$('dialog').some((d) => d.open), 'une confirmation est apparue pour une dose ordinaire');
    if (started) {
      const st = await nodeState();
      check(st.manual_dose && Math.abs(st.manual_dose.requested_ml - 5.5) < 1e-6, 'la virgule a corrompu le volume demandé');
      const others = $$('#pump-cards .pump-card').slice(1);
      check(others.every((c) => c.querySelector('.doser').disabled), 'une autre pompe reste dosable pendant une dose');
      check(others.every((c) => /une seule à la fois/.test(c.querySelector('.hint').textContent)), 'les autres cartes ne disent pas pourquoi elles sont inertes');
      check(card.querySelector('.refill').disabled, 'Remplir reste possible pendant que la pompe tourne');
      card.querySelector('.doser').click();
      check(await waitFor(() => card.querySelector('.doser').textContent === 'Injecter', 4000), 'la dose ne s’est pas arrêtée sur « Arrêter »');
      await sleep(300);
      input.value = '5';
      input.dispatchEvent(new Event('input', { bubbles: true }));
      card.querySelector('.doser').click();
      await sleep(400);
      check(/attente/i.test(card.querySelector('.dose-err').textContent),
            `une injection immédiate n'a pas été refusée pour l'attente : « ${card.querySelector('.dose-err').textContent} »`);
      await clearWaits();
      await sleep(300);
    }

    // Remplir : une petite fenêtre — pleine, ajout, ou quantité exacte.
    await sleep(300);
    card.querySelector('.refill').click();
    check(await waitFor(() => $('#dlg-overlay').open, 2000), 'Remplir n’ouvre pas son choix');
    const f = $('#overlay-body')._fields;
    check(!!f && !!f.full && !!f.plus && !!f.exact, 'Remplir ne propose pas pleine / ajout / quantité exacte');
    if (f) {
      f.plus.checked = true;
      f.added.value = '20,5';
      const before = (await nodeState()).inventory.bottles[0].saved_remaining_ml;
      $('#overlay-save').click();
      check(await waitFor(() => !$('#dlg-overlay').open, 3000), `l’ajout a été refusé : ${$('#overlay-err').textContent}`);
      await sleep(400);
      const after = (await nodeState()).inventory.bottles[0].saved_remaining_ml;
      check(Math.abs(after - before - 20.5) < 0.01, `l’ajout de 20,5 mL a donné ${before} → ${after}`);
      card.querySelector('.refill').click();
      await waitFor(() => $('#dlg-overlay').open, 2000);
      $('#overlay-body')._fields.full.checked = true;
      $('#overlay-save').click();
      check(await waitFor(() => !$('#dlg-overlay').open, 3000), 'Bouteille pleine a été refusée');
      await sleep(400);
      const full = (await nodeState()).inventory.bottles[0];
      check(full.saved_remaining_ml === full.capacity_ml, 'Bouteille pleine n’a pas mis la quantité à la capacité');
    }
  }

  // Un panneau large, trois sections, des saisies conservées entre onglets,
  // Annuler qui ne change rien, Échap qui ferme.
  async function checkBottleOverlay() {
    await ensureStopped();
    check(await openBottlePanel('bottle-1'), 'Réglages n’ouvre pas le panneau');
    if (!panelOpen()) return;
    const tabs = $$('#panel-tabs button').map((b) => b.textContent);
    check(JSON.stringify(tabs) === JSON.stringify(['Flacon', 'Étalonnage', 'Dosage et limites']), `sections : ${tabs.join(', ')}`);
    const w = $('#dlg-panel').getBoundingClientRect().width;
    check(w >= Math.min(980, window.innerWidth - 40), `le panneau ne fait que ${Math.round(w)} px de large`);
    for (const b of [$('#panel-save'), $('#panel-cancel'), $('#panel-title')]) check(visible(b), 'titre, Annuler ou Enregistrer n’est pas visible');
    const sec1 = await panelTab('bottle');
    const shown = sec1.innerText.toLowerCase();
    for (const label of ['Nom', 'Rôle', 'Capacité pleine (mL)', 'Quantité estimée (mL)', 'Seuil bas']) {
      check(shown.includes(label.toLowerCase()), `« ${label} » manque dans Flacon`);
    }
    check(/GPIO\d+/.test($('#panel-sub').textContent + sec1.innerText), 'le GPIO n’est pas indiqué en lecture seule');
    check(!$$('#dlg-panel input').some((i) => /gpio/i.test(i.id || '')), 'le GPIO est éditable');
    // Une saisie survit au changement d'onglet.
    const name = sec1.querySelector('input[type=text]');
    const original = name.value;
    name.value = 'Essai onglets';
    name.dispatchEvent(new Event('input', { bubbles: true }));
    await panelTab('limits');
    await panelTab('cal');
    await panelTab('bottle');
    check(sec1.querySelector('input[type=text]').value === 'Essai onglets', 'une saisie a été perdue en changeant d’onglet');
    // Une section ne défile pas dans une fenêtre normale ; jamais deux barres.
    for (const id of ['bottle', 'cal', 'limits']) {
      await panelTab(id);
      const body = $('#panel-body');
      if (window.innerHeight >= 760 && window.innerWidth >= 1200) {
        check(body.scrollHeight <= body.clientHeight + 2, `la section « ${id} » défile à ${window.innerWidth}×${window.innerHeight}`);
      }
      check($('#dlg-panel').scrollHeight <= $('#dlg-panel').clientHeight + 2, 'le panneau défile en plus de sa section');
      check(body.scrollWidth <= body.clientWidth + 1, `la section « ${id} » déborde horizontalement`);
    }
    // Annuler avec une modification : demande, puis rien n'est écrit.
    const rect0 = rectOf($('#dlg-panel'));
    $('#panel-cancel').click();
    check(await waitFor(confirmShown, 1500), 'Annuler n’a pas signalé la modification non enregistrée');
    check(!$('#dlg-confirm').open, 'la question s’ouvre dans une seconde fenêtre au lieu de la fenêtre même');
    check(rectOf($('#dlg-panel')) === rect0, 'la question a redimensionné la fenêtre');
    await confirmAnswer(true);
    await sleep(300);
    check(!panelOpen(), 'Annuler n’a pas fermé le panneau');
    const b = (await nodeState()).inventory.bottles.find((x) => x.id === 'bottle-1');
    check((b.label || '') === original, 'Annuler a modifié le nom');
    // Échap ferme (sans modification : sans question).
    await openBottlePanel('bottle-1');
    $('#dlg-panel').dispatchEvent(new Event('cancel', { cancelable: true }));
    await sleep(250);
    check(!panelOpen(), 'Échap ne ferme pas le panneau');
  }

  // Les limites d'un flacon dans « Dosage et limites » ; les réglages d'une
  // boucle dans les réglages partagés. Rien n'est perdu, rien ne change de sens.
  async function checkPumpTiming() {
    await ensureStopped();
    check(await openBottlePanel('bottle-4'), 'le panneau pH − ne s’ouvre pas');
    if (!panelOpen()) return;
    const sec = await panelTab('limits');
    const shown = sec.innerText.toLowerCase();
    for (const label of ['Minimum par dose (mL)', 'Maximum par dose (mL)', 'Minimale fiable', 'Maximale acceptée', 'Par heure', 'Par 24 h', 'Par session']) {
      check(shown.includes(label.toLowerCase()), `« ${label} » manque dans Dosage et limites`);
    }
    check(/temps de mélange/i.test(shown), 'le temps de mélange de la boucle n’est pas rappelé');
    const panel = (() => { const L = sec.querySelectorAll('input'); return { minDose: L[0], maxDose: L[1], minPulse: L[2], maxPulse: L[3], perHour: L[4], perDay: L[5], perSession: L[6] }; })();
    check(panel.minPulse.value === '200', `impulsion minimale « ${panel.minPulse.value} » au lieu de 200`);
    check(panel.maxPulse.value === '30000', `impulsion maximale « ${panel.maxPulse.value} » au lieu de 30000`);
    check(panel.maxDose.value === '60', `maximum par dose « ${panel.maxDose.value} » au lieu de 60`);
    check(panel.perSession.value === '2000', `limite par session « ${panel.perSession.value} » au lieu de 2000`);
    const refused = async (what) => {
      $('#panel-save').click();
      await sleep(250);
      check(panelOpen() && $('#panel-err').textContent.trim() !== '', what);
      return $('#panel-err').textContent;
    };
    panel.minPulse.value = '';
    let msg = await refused('une seule borne d’impulsion a été acceptée');
    check(/deux dur/.test(msg), `message inattendu pour une borne seule : « ${msg} »`);
    panel.minPulse.value = '40000';
    msg = await refused('une impulsion minimale supérieure à la maximale a été acceptée');
    check(/minimale/.test(msg), `message inattendu pour min > max : « ${msg} »`);
    panel.minPulse.value = '200';
    panel.perHour.value = '10';
    msg = await refused('un maximum par dose supérieur à la limite horaire a été accepté');
    check(/par heure/.test(msg), `message inattendu pour les limites : « ${msg} »`);
    panel.perHour.value = '200';
    panel.minDose.value = '';
    msg = await refused('un seul des deux bornes par dose a été accepté');
    check(/minimum ET le maximum/.test(msg), `message inattendu pour les bornes : « ${msg} »`);
    panel.minDose.value = '1';
    // « Proposer » remplit les impulsions depuis le débit, sans enregistrer.
    const propose = $$('button', sec).find((x) => /Proposer/.test(x.textContent));
    check(!!propose, 'aucune proposition d’impulsions depuis le débit');
    panel.maxPulse.value = '25000';
    $('#panel-save').click();
    check(await waitFor(() => !panelOpen(), 3000), `un réglage valide n’a pas été enregistré : ${$('#panel-err').textContent}`);
    await sleep(400);
    let inst = (await (await fetch('/api/config')).json()).objects.installation;
    let p4 = inst.pumps.find((p) => p.instance === 'pump-4');
    check(p4 && p4.max_pulse_ms === 25000, `le nœud a gardé ${p4 && p4.max_pulse_ms} ms au lieu de 25000`);
    check(p4 && p4.min_pulse_ms === 200, `l’impulsion minimale est devenue ${p4 && p4.min_pulse_ms}`);

    // Boucle de contrôle › Correction pH : dose par litre, durée hors plage,
    // attente, corrections par 24 h. Une erreur ramène au champ fautif.
    check(await openLoop('ph'), 'la Boucle de contrôle ne s’ouvre pas sur Correction pH');
    if (panelOpen()) {
      check($('#loop-ph-max').value === '8', `corrections de pH par 24 h « ${$('#loop-ph-max').value} » au lieu de 8`);
      check($('#loop-ph-wait').value === '10', `temps de mélange pH « ${$('#loop-ph-wait').value} » au lieu de 10`);
      setField('#loop-ph-max', '0');
      await panelTab('ec');
      $('#panel-save').click();
      await sleep(300);
      check(panelOpen() && /1 à 96/.test($('#panel-err').textContent), `zéro correction quotidienne de pH a été accepté : « ${$('#panel-err').textContent} »`);
      check($('#ptab-ph').classList.contains('active') && document.activeElement === $('#loop-ph-max'),
            'l’erreur ne ramène pas à l’onglet et au champ fautifs');
      setField('#loop-ph-max', '8');
      setField('#loop-ph-down', '0,06');
      $('#panel-save').click();
      check(await waitFor(() => !panelOpen(), 3000), `réglages pH refusés : ${$('#panel-err').textContent}`);
      await sleep(400);
      inst = (await (await fetch('/api/config')).json()).objects.installation;
      check(inst.ph_down_ml_per_l === 0.06, `le nœud a gardé ${inst.ph_down_ml_per_l} mL/L au lieu de 0,06`);
      p4 = inst.pumps.find((p) => p.instance === 'pump-4');
      check(p4.post_dose_wait_s === 600, `le temps de mélange pH est devenu ${p4.post_dose_wait_s} s`);
      // Remise en état.
      await openLoop('ph');
      setField('#loop-ph-down', '0,05');
      $('#panel-save').click();
      await waitFor(() => !panelOpen(), 3000);
      await sleep(300);
    }
    await openBottlePanel('bottle-4');
    const back = await panelTab('limits');
    back.querySelectorAll('input')[3].value = '30000';
    $('#panel-save').click();
    check(await waitFor(() => !panelOpen(), 3000), `la remise en état a échoué : ${$('#panel-err').textContent}`);
  }

  // L'exemple A+B : au volume réel de la solution et au ratio de la phase,
  // jamais la dose totale appliquée deux fois.
  async function checkSharedAbPreview() {
    await showTab('nutrients');
    const st = await nodeState();
    const vol = st.batch.volume_l;
    const ph = st.control.recipe_phase;
    check(await openLoop('ec'), 'la Boucle de contrôle ne s’ouvre pas');
    const prev = ($('#loop-ec-preview') || {}).textContent || '';
    await closePanelDiscarding();
    const total = vol * 0.5;
    check(prev.includes(String(total.toFixed(2)).replace('.', ',') + ' mL de A+B'), `le total A+B n’est pas ${total} mL : « ${prev} »`);
    if (ph && ph.ratio_a && ph.ratio_b) {
      const a = total * ph.ratio_a / (ph.ratio_a + ph.ratio_b);
      check(prev.includes('A ' + a.toFixed(2).replace('.', ',') + ' mL'), `la part A n’est pas ${a} mL : « ${prev} »`);
      check(!prev.includes('A ' + total.toFixed(2).replace('.', ',')), 'la dose totale est appliquée à A seule');
    }
  }

  // Un débit se mesure SANS débit préalable : un essai borné, chronométré par
  // le contrôleur, arrêtable, puis le volume recueilli.
  async function checkGuidedCalibration() {
    await ensureStopped();
    check(await openBottlePanel('bottle-2'), 'le panneau ne s’ouvre pas');
    if (!panelOpen()) return;
    const sec = await panelTab('cal');
    const text = sec.innerText;
    for (const w of ['Préparer', 'Amorcer', 'Mesurer', 'volume recueilli', 'Vérifier']) check(text.includes(w), `l’étape « ${w} » manque`);
    check(/saisi par l’opérateur/.test(text), 'la saisie directe d’un débit déjà mesuré n’est pas dite « saisie par l’opérateur »');
    const start = $$('button', sec).find((x) => /Démarrer la mesure/.test(x.textContent));
    const runS = sec.querySelector('.steps li:nth-child(3) input');
    runS.value = '3';
    start.click();
    check(await waitFor(() => !$('#panel-stop').hidden, 3000), 'l’arrêt de la pompe n’est pas accessible dans le panneau pendant la mesure');
    check(start.disabled, 'la mesure peut être relancée pendant qu’elle tourne');
    const st = await nodeState();
    check(st.manual_dose && st.manual_dose.kind === 'flow_calibration', 'le nœud ne dit pas qu’il s’agit d’une mesure de débit');
    check(await waitFor(() => /Terminé/.test(sec.querySelector('.run-info').textContent), 7000), 'la fin de la mesure n’est pas annoncée');
    const vol = sec.querySelector('.steps li:nth-child(4) input');
    vol.value = '50,4';
    vol.dispatchEvent(new Event('input', { bubbles: true }));
    await sleep(80);
    check(/16,800 mL\/s/.test(sec.querySelector('.cal-result').textContent), `débit calculé : « ${sec.querySelector('.cal-result').textContent} »`);
    $('#panel-save').click();
    check(await waitFor(() => !panelOpen(), 3000), `l’étalonnage n’a pas été enregistré : ${$('#panel-err').textContent}`);
    await sleep(400);
    const p2 = (await (await fetch('/api/config')).json()).objects.installation.pumps[1];
    check(p2.rate_ml_per_s === 16.8 && p2.cal_method === 'measured_run', `débit enregistré ${p2.rate_ml_per_s} (${p2.cal_method})`);
    // Arrêter pendant une mesure : la pompe s'arrête.
    await openBottlePanel('bottle-2');
    const sec2 = await panelTab('cal');
    sec2.querySelector('.steps li:nth-child(3) input').value = '30';
    $$('button', sec2).find((x) => /Démarrer la mesure/.test(x.textContent)).click();
    await waitFor(() => !$('#panel-stop').hidden, 3000);
    $('#panel-stop').click();
    check(await waitFor(async () => !(await nodeState()).manual_dose, 3000), 'Arrêter n’a pas arrêté la mesure');
    check(await waitFor(() => /Interrompu/.test(sec2.querySelector('.run-info').textContent), 3000), 'une mesure interrompue n’est pas dite');
    await closePanelDiscarding();
    // Remise en état : le débit d'origine.
    await openBottlePanel('bottle-2');
    const sec3 = await panelTab('cal');
    const manual = sec3.querySelectorAll('.calc-line input');
    manual[0].value = '33';
    manual[0].dispatchEvent(new Event('input', { bubbles: true }));
    manual[1].value = '2';
    manual[1].dispatchEvent(new Event('input', { bubbles: true }));
    $('#panel-save').click();
    check(await waitFor(() => !panelOpen(), 3000), 'la remise en état du débit a échoué');
    await sleep(300);
    const p2b = (await (await fetch('/api/config')).json()).objects.installation.pumps[1];
    check(p2b.cal_method === 'operator_entered', 'un débit saisi n’est pas marqué « saisi par l’opérateur »');
  }

  // =========================================================================
  //  Réservoir : deux cuves indépendantes
  // =========================================================================
  async function checkTwoTanks() {
    await showTab('reservoir');
    check(await waitFor(() => $$('#tank-cards .tank-card').length === 2, 3000), 'il n’y a pas deux cartes de cuve');
    const sol = $('#tank-solution'), res = $('#tank-reserve');
    check(/Solution nutritive/.test(sol.innerText) && /Réserve/.test(res.innerText), 'les deux cuves ne sont pas nommées');
    check(/Manuel/.test(sol.querySelector('.src').textContent) && /HC-SR04/.test(res.querySelector('.src').textContent),
          'les sources mixtes (manuel / HC-SR04) ne sont pas affichées');
    check(/calculer les doses/.test(sol.innerText), 'la cuve de solution ne dit pas qu’elle sert au dosage');
    check(/Non utilisée pour le dosage/.test(res.innerText), 'la réserve ne dit pas qu’elle n’entre pas dans le dosage');
    check(/97,3 L/.test(res.querySelector('.vol').textContent), `réserve à 610 mm : « ${res.querySelector('.vol').textContent} » au lieu de 97,3 L`);
    // Le volume de dose vient de la solution seule, jamais d'une somme.
    const st = await nodeState();
    check(st.batch.volume_l === 60, `le volume de dosage est ${st.batch.volume_l} L, pas celui de la solution (60 L)`);
    // Volume manuel : vide refusé sur place.
    const input = sol.querySelector('input');
    input.value = '';
    sol.querySelector('.manual-row button').click();
    await sleep(200);
    check(sol.querySelector('.manual-row .err').textContent !== '', 'un volume vide a été accepté sans message');
    // Hors de la plage étalonnée : montré, jamais utilisable.
    await fetch('/mock/tank?id=reserve&mm=980', { method: 'POST' });
    check(await waitFor(() => /plage étalonnée/.test(res.querySelector('.status').textContent), 6000), 'une lecture extrapolée n’est pas signalée');
    check(res.querySelector('.gauge').classList.contains('unknown'), 'une lecture extrapolée remplit la jauge comme une vraie');
    await fetch('/mock/tank?id=reserve&fault=no_echo', { method: 'POST' });
    check(await waitFor(() => /Capteur/.test(res.querySelector('.status').textContent), 6000), 'un défaut capteur n’est pas nommé');
    await fetch('/mock/tank?id=reserve&mm=610', { method: 'POST' });
  }

  // Étalonnage d'une cuve : capture stable, deux repères, inversion refusée,
  // Annuler garde l'ancien.
  async function checkTankCalibration() {
    await showTab('reservoir');
    $('#tank-reserve .cal').click();
    check(await waitFor(panelOpen, 2000), 'Étalonner n’ouvre pas l’assistant');
    if (!panelOpen()) return;
    const sec = $('#psec-cal');
    check(await waitFor(() => /\d+ mm/.test(sec.querySelector('.live-big').textContent) && /· stable/.test(sec.querySelector('.live-sub').textContent)
                             && /Lecture actuelle/.test(sec.innerText), 8000),
          'la distance en direct et sa stabilité ne sont pas montrées');
    check(!!sec.querySelector('svg.cal-svg'), 'aucun aperçu de la courbe');
    check(/Lecture actuelle 610 mm → 97,3 L/.test(sec.innerText), 'l’estimation actuelle n’est pas montrée sur l’aperçu');
    const rows = $$('.cal-row', sec);
    const dists = rows.map((r) => r.querySelectorAll('input')[0]);
    dists[1].value = '950';
    dists[1].dispatchEvent(new Event('input', { bubbles: true }));
    $('#panel-save').click();
    await sleep(300);
    check(panelOpen() && /inversés/.test($('#panel-err').textContent), `des repères inversés ont été acceptés : « ${$('#panel-err').textContent} »`);
    // Capture : la distance stable entre dans le repère, marquée capturée.
    const cap = rows[1].querySelector('.capture');
    check(!cap.disabled, 'la capture est indisponible sur une lecture stable');
    cap.click();
    await sleep(100);
    check(dists[1].value === '610', `la capture a pris « ${dists[1].value} » au lieu de 610`);
    check(/capturé/.test(rows[1].innerText), 'une capture n’est pas marquée comme telle');
    await fetch('/mock/tank?id=reserve&noise=20', { method: 'POST' });
    check(await waitFor(() => cap.disabled, 4000), 'la capture reste possible sur une lecture instable');
    await fetch('/mock/tank?id=reserve&noise=2', { method: 'POST' });
    await closePanelDiscarding();
    const cfg = (await (await fetch('/api/config')).json()).objects.tanks.tanks[1];
    check(cfg.calibration.points.map((p) => p.distance_mm).join(',') === '900,300', 'Annuler a modifié l’étalonnage');
  }

  // Configurer une cuve : changer de capteur prévient que l'étalonnage ne
  // s'applique plus ; renommer ne le touche pas.
  async function checkTankConfig() {
    await showTab('reservoir');
    $$('#tank-reserve button').find((b) => /Configurer/.test(b.textContent)).click();
    check(await waitFor(panelOpen, 2000), 'Configurer n’ouvre pas le panneau');
    if (!panelOpen()) return;
    const tabs = $$('#panel-tabs button').map((b) => b.textContent);
    check(JSON.stringify(tabs) === JSON.stringify(['Cuve', 'Capteur', 'Alarmes']), `sections : ${tabs.join(', ')}`);
    const sec = await panelTab('tank');
    const sel = sec.querySelector('select');
    sel.value = 'vl53l0x';
    sel.dispatchEvent(new Event('change', { bubbles: true }));
    check(/ne s’appliquera pas/.test(sec.innerText), 'changer de capteur ne prévient pas que l’étalonnage ne s’applique plus');
    const s2 = await panelTab('sensor');
    check(/XSHUT/.test(s2.innerText) && /0x/.test(s2.innerText), 'les réglages VL53L0X (XSHUT, adresse) manquent');
    check(/SDA GPIO21/.test(s2.innerText), 'le câblage I²C n’est pas dit');
    sel.value = 'hcsr04';
    sel.dispatchEvent(new Event('change', { bubbles: true }));
    check(/pont diviseur/.test(s2.innerText), 'l’adaptation du niveau ECHO 5 V n’est pas signalée');
    // Renommer seulement : l'étalonnage reste utilisable.
    const name = sec.querySelector('input');
    name.value = 'Réserve (essai)';
    $('#panel-save').click();
    check(await waitFor(() => !panelOpen(), 3000), `l’enregistrement a échoué : ${$('#panel-err').textContent}`);
    await sleep(300);
    let t = (await (await fetch('/api/config')).json()).objects.tanks.tanks[1];
    check(t.name === 'Réserve (essai)' && t.calibration.usable, 'renommer a invalidé l’étalonnage');
    $$('#tank-reserve button').find((b) => /Configurer/.test(b.textContent)).click();
    await waitFor(panelOpen, 2000);
    (await panelTab('tank')).querySelector('input').value = 'Réserve d’eau';
    $('#panel-save').click();
    await waitFor(() => !panelOpen(), 3000);
  }

  // =========================================================================
  //  Horloge et connectivité (20-nov)
  // =========================================================================
  async function checkClockCard() {
    await closeAnyWindow();
    await showTab('connectivity');
    const card = () => $('#conn-clock');
    check(await waitFor(() => !!card(), 3000), 'la carte Horloge manque');
    if (!card()) return;
    const t = card().innerText;
    check(/Réseau \(NTP\)|RTC DS3231|Navigateur|Heure non valide/.test(t), 'la source de l’heure n’est pas dite');
    check(/RTC/.test(t) && /valide|non installé|désactivé/.test(t), 'l’état du RTC n’est pas dit');
    check(!/Internet \/ heure/i.test($('#tab-connectivity').innerText), 'une carte « Internet / heure » séparée subsiste');
    // La fenêtre : Heure · RTC · Aide, par l'engrenage de la carte.
    card().querySelector('.cog-btn').click();
    check(await waitFor(panelOpen, 2000), 'l’engrenage Horloge n’ouvre pas sa fenêtre');
    if (!panelOpen()) return;
    const tabs = $$('#panel-tabs button').map((b) => b.textContent);
    check(JSON.stringify(tabs) === JSON.stringify(['Heure', 'RTC', 'Aide']), `onglets Horloge : ${tabs.join(', ')}`);
    const timeSec = await panelTab('time');
    for (const b of ['Synchroniser via Internet', 'Utiliser l’heure de cet appareil', 'Régler']) {
      check($$('button', timeSec).some((x) => x.textContent.includes(b)), `l’action « ${b} » manque`);
    }
    check(!!$('#clock-ntp'), 'le serveur de temps (NTP) ne se règle pas');
    const tz = $('#clock-tz');
    check(!!tz && /Montréal \/ Toronto/.test(tz.selectedOptions[0].text), 'le fuseau existant n’est pas reconnu comme Montréal / Toronto');
    await panelTab('rtc');
    check(!!$('#btn-rtc-write'), '« Mettre à jour le RTC » manque');
    check(!!$('#clock-rtc-enabled'), 'le module RTC ne se désactive pas');
    const help = await panelTab('help');
    check(/n’alimente ni l’ESP32 ni les pompes/.test(help.innerText), 'le rôle de la pile du RTC n’est pas dit');
    await fetch('/mock/rtc?osf=1', { method: 'POST' });
    check(await waitForText(card, /heure non valide/, 5000), 'un RTC à l’heure non valide n’est pas signalé');
    await fetch('/mock/rtc?osf=0', { method: 'POST' });
    await waitForText(card, /RTC\s+valide/, 5000);
    // RTC : le nœud vers le module, après une question posée DANS la fenêtre.
    await panelTab('rtc');
    const rect0 = rectOf($('#dlg-panel'));
    $('#btn-rtc-write').click();
    check(await waitFor(confirmShown, 1500), 'la mise à jour du RTC ne dit pas ce qu’elle écrit');
    check(/DS3231/.test(confirmText()), 'la question ne dit pas qu’elle écrit le DS3231');
    check(rectOf($('#dlg-panel')) === rect0, 'la question a déplacé la fenêtre');
    await confirmAnswer(true);
    check(await waitFor(async () => ((await nodeState()).time.rtc.writes | 0) > 0, 4000), 'le RTC n’a pas été écrit');
    await closePanelDiscarding();
  }

  async function checkConnectivityHealth() {
    await closeAnyWindow();
    await showTab('connectivity');
    await waitFor(() => $$('#conn-cards > .conn-card').length === 4, 3000);
    const cards = $$('#conn-cards > .conn-card');
    const names = cards.map((c) => (c.querySelector('h2') || {}).textContent);
    check(JSON.stringify(names) === JSON.stringify(['Réseau', 'Horloge', 'Journalisation PC', 'Système et capteurs']),
          `les quatre cartes ne sont pas Réseau / Horloge / Journalisation PC / Système et capteurs : ${names.join(', ')}`);
    for (const c of cards) check(!!c.querySelector('.cog-btn .cog'), `la carte « ${(c.querySelector('h2') || {}).textContent} » n’a pas d’engrenage`);
    // Une grille 2 × 2 sur un écran large ; une colonne sur un téléphone.
    const r = cards.map((c) => c.getBoundingClientRect());
    if (window.innerWidth > 900 && r.length === 4) {
      check(Math.abs(r[0].top - r[1].top) < 2 && Math.abs(r[2].top - r[3].top) < 2 && r[2].top >= r[0].bottom - 1,
            'les cartes ne forment pas deux rangées de deux');
      check(Math.abs(r[0].left - r[2].left) < 2 && Math.abs(r[1].right - r[3].right) < 2, 'les colonnes ne sont pas alignées');
      const content = $('#content');
      check(content.scrollHeight <= content.clientHeight + 2, `Connectivité défile (${content.scrollHeight} > ${content.clientHeight})`);
    }
    // Des cartes concises : aucun paragraphe, aucune ligne qui déborde de sa carte.
    for (const c of cards) {
      check(!$$('p', c).length, `la carte « ${(c.querySelector('h2') || {}).textContent} » contient un paragraphe`);
      check(c.scrollWidth <= c.clientWidth + 1, `la carte « ${(c.querySelector('h2') || {}).textContent} » déborde`);
    }
    const text = $('#tab-connectivity').innerText;
    check(!/boot_id|révision de configuration/i.test(text), 'un identifiant de démarrage encombre la vue normale');
    check(/Collecteur|Envoi/.test($('#conn-log').innerText), 'la journalisation PC n’est pas distinguée du réseau');
    check(/non installé|valide|désactivé|indisponible/.test($('#conn-clock').innerText), 'le RTC n’est pas résumé dans Horloge');
    const url = $('#conn-net .url-line a');
    check(!!url && /^http:\/\/\d+\.\d+\.\d+\.\d+\/$/.test(url.getAttribute('href')), 'l’adresse numérique de l’application n’est pas cliquable');
    check(!!$$('#conn-net button').find((b) => /Copier/.test(b.textContent)), 'l’adresse ne se copie pas');
    // Détails : Système · Capteurs · Réseau · Maintenance. La fenêtre reste
    // ouverte, sur son onglet, d'une trame à l'autre.
    $('#conn-sys .cog-btn').click();
    check(await waitFor(panelOpen, 2000), 'Détails n’ouvre pas sa fenêtre');
    if (!panelOpen()) return;
    const tabs = $$('#panel-tabs button').map((b) => b.textContent);
    check(JSON.stringify(tabs) === JSON.stringify(['Identité', 'Système', 'Capteurs', 'Réseau', 'Maintenance']), `onglets Détails : ${tabs.join(', ')}`);
    const sys = await panelTab('sys');
    check(/cuves et RTC|capteur PHEC/.test(sys.innerText), 'les tâches ne sont pas nommées en clair');
    const m = await panelTab('maint');
    for (const w of ['Copier le diagnostic', 'Réinitialiser le Wi-Fi', 'Redémarrer le nœud']) check(m.innerText.includes(w), `« ${w} » manque à Maintenance`);
    await sleep(2600);
    check(panelOpen() && $('#ptab-maint').classList.contains('active'), 'Détails se referme ou change d’onglet à chaque trame');
    await closePanelDiscarding();
  }

  // Le point d'accès est un état de marche ; la carte Wi-Fi le dit.
  async function checkAccessPointIsANormalState() {
    const netCard = () => $('#conn-net');
    const setPhase = async (phase, expect) => {
      await fetch('/mock/wifi?phase=' + phase, { method: 'POST' });
      await showTab('connectivity');
      return waitForText(netCard, expect);
    };
    check(await setPhase('unconfigured_ap', /aucun réseau enregistré/i),
          'un nœud non configuré ne dit pas qu’il n’a aucun réseau enregistré');
    const text = netCard().innerText;
    check(/point d’accès/i.test(text), 'le point d’accès n’est pas annoncé');
    check(/192\.168\.4\.1/.test(text), 'l’adresse du point d’accès n’est pas montrée');
    check(!/panne|erreur|échec/i.test(text), 'le point d’accès est présenté comme une panne');
    // Rien à oublier : « Réinitialiser le Wi-Fi » est inactif dans la fenêtre.
    netCard().querySelector('.cog-btn').click();
    await waitFor(panelOpen, 2000);
    await panelTab('adv');
    check(!!$('#btn-forget-wifi') && $('#btn-forget-wifi').disabled, 'on propose d’oublier un réseau qui n’existe pas');
    await closePanelDiscarding();
    for (const tab of ['dashboard', 'nutrients', 'lights', 'reservoir', 'sensor', 'connectivity']) {
      await showTab(tab);
      check($('#tab-' + tab).classList.contains('active'), `l’onglet ${tab} est indisponible hors ligne`);
    }
    check(await setPhase('fallback_ap', /réseau enregistré indisponible/i), 'la bascule en point d’accès n’est pas expliquée');
    await setPhase('station', /LocalT/);
  }

  async function checkNetworkChooser() {
    await closeAnyWindow();
    await fetch('/mock/wifi?phase=fallback_ap', { method: 'POST' });
    await showTab('connectivity');
    const card = () => $('#conn-net');
    await waitForText(card, /indisponible|point d’accès/i);
    card().querySelector('.cog-btn').click();
    check(await waitFor(panelOpen, 2000), 'la fenêtre Réseau ne s’ouvre pas');
    if (!panelOpen()) return;
    const tabs = $$('#panel-tabs button').map((b) => b.textContent);
    check(JSON.stringify(tabs) === JSON.stringify(['Wi-Fi', 'Point d’accès', 'Avancé', 'Aide']), `onglets Réseau : ${tabs.join(', ')}`);
    const sec = await panelTab('wifi');
    check(await waitFor(() => $$('#wifi-list .net-row').length > 0, 6000), 'aucun réseau listé après le balayage');
    const rows = $$('#wifi-list .net-row');
    check(rows.length <= 6, `${rows.length} réseaux sur une page (six au plus)`);
    check(rows.every((r) => !!r.querySelector('.sig')), 'aucune indication de signal');
    check(rows.some((r) => /🔒/.test(r.innerText)), 'aucune indication de sécurité');
    const unsupported = rows.find((r) => r.disabled);
    check(!!unsupported && /non pris en charge/.test(unsupported.innerText), 'un réseau non joignable est proposé comme les autres');
    check(!!$$('button', sec).find((b) => /Actualiser/.test(b.textContent)), 'aucun bouton Actualiser');
    const reveal = $$('button', sec).find((b) => /Afficher/.test(b.textContent));
    check(!!reveal, 'le mot de passe ne peut pas être affiché');
    if (reveal) { reveal.click(); check($('#wifi-password').type === 'text', 'Afficher ne montre pas le mot de passe'); reveal.click(); }
    const local = rows.find((r) => /LocalT/.test(r.innerText));
    check(!!local, 'LocalT n’est pas listé');
    if (!local) { await closePanelDiscarding(); return; }
    local.click();
    check(/Choisi : « LocalT »/.test($('#wifi-chosen').textContent), 'le réseau choisi n’est pas dit');
    $('#wifi-password').value = 'mauvais';
    $('#wifi-connect').click();
    await sleep(1600);
    check(panelOpen(), 'un échec a fermé la fenêtre');
    check(await waitFor(() => /mot de passe refusé/i.test(sec.innerText), 4000), `échec mal expliqué : « ${sec.innerText.slice(0, 160)} »`);
    $('#wifi-password').value = 'bon-mot-de-passe';
    $('#wifi-connect').click();
    check(await waitFor(() => /Obtention d’une adresse/.test(sec.innerText), 3000), 'les étapes de connexion ne sont pas montrées');
    check(await waitFor(() => /relié à « LocalT »/i.test(sec.innerText), 6000), 'le succès n’est pas annoncé avec le SSID');
    check(!confirmShown(), 'une confirmation est apparue');
    // Un essai de réseau n'est pas un brouillon : Annuler ferme sans question.
    $('#panel-cancel').click();
    await sleep(300);
    check(!panelOpen() && !confirmShown(), 'Annuler demande une confirmation alors que rien n’est à enregistrer');
    await closeAnyWindow();
    const d = await nodeState();
    check(d.network.saved_network === true, 'le réseau qui fonctionne n’a pas été enregistré');
    check(d.network.access_point.active === true, 'le point d’accès a été coupé immédiatement');
    await fetch('/mock/wifi?phase=station', { method: 'POST' });
    await sleep(600);
  }

  // « Réinitialiser le Wi-Fi » est séparé, confirmé, et n'oublie que le réseau.
  // « Réinitialiser le Wi-Fi » et « Redémarrer le nœud » : séparés, chacun
  // confirmé dans la fenêtre Détails › Maintenance (refusés ici : on ne
  // redémarre pas un nœud pour vérifier une mise en page).
  async function checkForgetWifi() {
    await closeAnyWindow();
    await fetch('/mock/wifi?phase=station', { method: 'POST' });
    await showTab('connectivity');
    await waitForText(() => $('#conn-net'), /LocalT/);
    $('#conn-sys .cog-btn').click();
    check(await waitFor(panelOpen, 2000), 'Détails ne s’ouvre pas');
    if (!panelOpen()) return;
    const sec = await panelTab('maint');
    const btn = $$('button', sec).find((b) => /Réinitialiser/.test(b.textContent));
    check(!!btn, 'aucun « Réinitialiser le Wi-Fi »');
    check(!!btn && !btn.disabled, '« Réinitialiser le Wi-Fi » est inactif alors qu’un réseau est enregistré');
    check(!!$('#btn-reboot') && $('#btn-reboot') !== btn && !/Wi-Fi/.test($('#btn-reboot').textContent), 'la réinitialisation Wi-Fi se confond avec le redémarrage');
    if (!btn) { await closePanelDiscarding(); return; }
    btn.click();
    check(await waitFor(confirmShown, 1500), 'oublier le réseau ne demande pas confirmation');
    check(/ne changent pas/.test(confirmText()), 'la confirmation ne dit pas ce qui est conservé');
    await confirmAnswer(false);
    check(panelOpen(), 'refuser la question a fermé la fenêtre');
    check((await nodeState()).network.saved_network === true, 'Annuler a oublié le réseau');
    const bootBefore = (await nodeState()).node.boot_id;
    $('#btn-reboot').click();
    check(await waitFor(confirmShown, 1500), 'redémarrer ne demande pas confirmation');
    check(/Redémarrer/.test(confirmTitle()), 'la question du redémarrage n’est pas titrée');
    await confirmAnswer(false);
    await sleep(300);
    check((await nodeState()).node.boot_id === bootBefore, 'refuser a quand même redémarré le nœud');
    await closePanelDiscarding();
  }

  // L'icône d'onglet : un symbole de MOSFET servi par le nœud.
  async function checkFavicon() {
    const icons = $$('link[rel="icon"]').map((l) => l.getAttribute('href'));
    check(icons.includes('/favicon.svg') && icons.includes('/favicon.ico'), `icônes déclarées : ${icons.join(', ')}`);
    const svg = await fetch('/favicon.svg', { cache: 'reload' });
    check(svg.ok && /svg/.test(svg.headers.get('content-type') || ''), 'favicon.svg n’est pas servi');
    const text = await svg.text();
    check(/MOSFET/.test(text) && /<path/.test(text), 'l’icône n’est pas le symbole MOSFET');
    const ico = await fetch('/favicon.ico', { cache: 'reload' });
    check(ico.ok, 'favicon.ico n’est pas servi');
  }

  // Une page plus ancienne que le micrologiciel le dit au lieu de mal lire.
  async function checkUiContract() {
    const st = await nodeState();
    check(st.node && st.node.ui_contract === 11, `contrat d’interface du nœud : ${st.node && st.node.ui_contract}`);
    check(!/ne correspond pas au micrologiciel/.test($('#alert-text').textContent), 'la page se croit incompatible avec le nœud');
  }

  // Mise en page : aucune zone inaccessible, aucun débordement horizontal, à
  // la taille de fenêtre courante (le harnais est relancé à chaque taille).
  async function checkLayoutAtThisSize() {
    await closeAnyWindow();
    const size = window.innerWidth + '×' + window.innerHeight;
    for (const tab of ['dashboard', 'nutrients', 'lights', 'reservoir', 'sensor', 'connectivity']) {
      await showTab(tab);
      await sleep(150);
      check(document.documentElement.scrollWidth <= window.innerWidth + 1, `« ${tab} » déborde horizontalement à ${size}`);
      check(visible($('#btn-stop')) && $('#btn-stop').getBoundingClientRect().bottom <= window.innerHeight, `Arrêter n’est pas atteignable sur « ${tab} »`);
      const active = $$('#tabs button.active');
      check(active.length === 1 && active[0].dataset.tab === tab, `« ${tab} » : ${active.length} onglets principaux paraissent actifs`);
    }
    // Réservoir : la circulation dans la même grille que les cuves, sur toute
    // la largeur des deux.
    await showTab('reservoir');
    await sleep(150);
    await checkCirculationGeometry();
    // Connectivité : quatre cartes, sans défilement sur un écran large.
    await showTab('connectivity');
    await sleep(200);
    check($$('#conn-cards > .conn-card').length === 4, 'Connectivité n’a pas quatre cartes');
    if (!phoneLayout() && window.innerWidth > 900) {
      const content = $('#content');
      check(content.scrollHeight <= content.clientHeight + 2, `Connectivité défile à ${size}`);
    }
    // Toutes les fenêtres de configuration : une seule taille, aucun défilement.
    await sweepAllWindows();
  }

  async function checkCirculationGeometry() {
    const s = $('#tank-solution'), r = $('#tank-reserve'), c = $('#card-circulation');
    check(!!s && !!r && !!c, 'une carte du réservoir manque');
    if (!s || !r || !c) return;
    check(c.parentElement === $('#tank-cards') && s.parentElement === c.parentElement && r.parentElement === c.parentElement,
          'la circulation n’est pas dans la même grille que les cuves');
    const S = s.getBoundingClientRect(), R = r.getBoundingClientRect(), C = c.getBoundingClientRect();
    const sideBySide = Math.abs(S.top - R.top) < 2;
    if (window.innerWidth > 900) check(sideBySide, 'les deux cuves ne sont pas côte à côte sur un grand écran');
    if (sideBySide) {
      check(Math.abs(C.left - S.left) < 1 && Math.abs(C.right - R.right) < 1,
            `la circulation (${Math.round(C.left)}–${Math.round(C.right)}) ne couvre pas exactement les deux cuves (${Math.round(S.left)}–${Math.round(R.right)})`);
      check(C.top >= Math.max(S.bottom, R.bottom) - 1, 'la circulation n’est pas sous les deux cuves');
    } else {
      check(Math.abs(C.left - S.left) < 1 && Math.abs(C.right - S.right) < 1 && Math.abs(R.left - S.left) < 1 && Math.abs(R.right - S.right) < 1,
            'les cartes empilées n’ont pas la même largeur');
      check(R.top >= S.bottom - 1 && C.top >= R.bottom - 1, 'l’ordre empilé n’est pas solution, réserve, circulation');
    }
  }

  // Ouvre une fenêtre, en parcourt tous les onglets et compare son cadre à la
  // référence (la première fenêtre ouverte à cette taille).
  async function sweepWindow(label, open, ref) {
    await closeAnyWindow();
    await open();
    const ok = await waitFor(() => !!$('dialog.cfgwin[open]'), 2000);
    check(ok, `${label} ne s’ouvre pas`);
    if (!ok) return ref;
    const dlg = $('dialog.cfgwin[open]');
    const tabs = $$('.cfg-tabs [role=tab]', dlg);
    for (const t of (tabs.length ? tabs : [null])) {
      if (t) { t.click(); await sleep(120); }
      const name = label + (t ? ' › ' + t.textContent : '');
      const rr = rectOf(dlg);
      if (!ref) ref = rr;
      check(rr === ref, `${name} : fenêtre ${rr} au lieu de ${ref}`);
      check($$('dialog[open]').length === 1, `${name} : ${$$('dialog[open]').length} fenêtres ouvertes à la fois`);
      const body = $('.cfg-body', dlg);
      check(body.scrollWidth <= body.clientWidth + 1, `${name} déborde horizontalement`);
      if (!phoneLayout()) check(body.scrollHeight <= body.clientHeight + 2, `${name} défile (${body.scrollHeight} > ${body.clientHeight})`);
      const inner = $$('*', body).find((e) => /auto|scroll/.test(getComputedStyle(e).overflowY) && e.scrollHeight > e.clientHeight + 2);
      check(!inner, `${name} contient une zone qui défile (${inner && (inner.id || inner.className)})`);
      const foot = $('.cfg-foot', dlg).getBoundingClientRect();
      check(foot.bottom <= window.innerHeight + 1 && foot.height > 0, `${name} : le pied de la fenêtre n’est pas atteignable`);
      const head = $('.cfg-head', dlg).getBoundingClientRect();
      check(head.top >= -1, `${name} : le titre sort de l’écran`);
    }
    return ref;
  }

  async function sweepAllWindows() {
    const st0 = await nodeState();
    const cfg0 = (await (await fetch('/api/config')).json()).config_revision;
    let ref = null;
    const click = (sel) => async () => { const b = $(sel); if (b) b.click(); };
    const cardBtn = (tab, card, re) => async () => {
      await showTab(tab);
      const b = $$('#' + card + ' button').find((x) => re.test(x.textContent) && visible(x));
      if (b) b.click();
    };
    ref = await sweepWindow('Réglages d’un flacon', async () => { await openBottlePanel('bottle-1'); }, ref);
    ref = await sweepWindow('Boucle de contrôle', async () => { await showTab('nutrients'); $('#btn-loop').click(); }, ref);
    ref = await sweepWindow('Remplir', async () => { await showTab('nutrients'); $('#pump-cards .pump-card .refill').click(); }, ref);
    if ($('#btn-readiness')) ref = await sweepWindow('Mise en service', async () => { await showTab('nutrients'); $('#btn-readiness').click(); }, ref);
    ref = await sweepWindow('Configurer la réserve', cardBtn('reservoir', 'tank-reserve', /Configurer/), ref);
    ref = await sweepWindow('Étalonner la réserve', cardBtn('reservoir', 'tank-reserve', /Étalonner/), ref);
    ref = await sweepWindow('Boucle pH', async () => { await showTab('dashboard'); $('#gear-ph').click(); }, ref);
    ref = await sweepWindow('Boucle EC', async () => { await showTab('dashboard'); $('#gear-ec').click(); }, ref);
    ref = await sweepWindow('Recette EC', async () => {
      await showTab('dashboard'); $('#gear-ec').click(); await waitFor(() => $('#dlg-overlay').open, 2000);
      const b = $$('#overlay-body button').find((x) => /Modifier cette recette/.test(x.textContent)); if (b) b.click();
      await sleep(150);
    }, ref);
    for (const [id, label] of [['conn-net', 'Réseau'], ['conn-clock', 'Horloge'], ['conn-log', 'Journalisation PC'], ['conn-sys', 'Détails']]) {
      ref = await sweepWindow(label, async () => { await showTab('connectivity'); await sleep(100); $('#' + id + ' .cog-btn').click(); }, ref);
    }
    ref = await sweepWindow('Profil d’électrode', async () => {
      await showTab('sensor');
      const v = $$('#sensor-subtabs button').find((b) => /Mesures/.test(b.textContent)); if (v) v.click();
      await sleep(150);
      const b = $$('#sensor-view button, #tab-sensor button').find((x) => /Modifier le profil/.test(x.textContent) && visible(x)); if (b) b.click();
    }, ref);
    await closeAnyWindow();

    // Les états d'une fenêtre ne la redimensionnent pas : une erreur, une
    // question, une vue qui en remplace une autre (avec « ‹ » pour revenir,
    // brouillon intact).
    await showTab('nutrients');
    $('#btn-loop').click();
    await waitFor(panelOpen, 2000);
    if (panelOpen()) {
      await panelTab('ph');
      setField('#loop-ph-max', '0');
      $('#panel-save').click();
      await sleep(300);
      check($('#panel-err').textContent.trim() !== '' && rectOf($('#dlg-panel')) === ref, 'une erreur a redimensionné la fenêtre');
      setField('#loop-ph-max', '8');
      $('#panel-cancel').click();
      await waitFor(confirmShown, 1500);
      check(confirmShown() && rectOf($('#dlg-panel')) === ref, 'la question a redimensionné la fenêtre');
      await confirmAnswer(false);
      check(panelOpen() && $('#loop-ph-max').value === '8', 'refuser la question a perdu le brouillon');
      await panelTab('ec');
      setField('#loop-ec-dose', '0,7');
      const recipe = $$('#psec-ec button').find((b) => /Recette/.test(b.textContent));
      check(!!recipe, 'la Boucle de contrôle n’ouvre pas la recette');
      if (recipe) {
        recipe.click();
        await waitFor(() => $('#dlg-overlay').open, 2000);
        check($$('dialog[open]').length === 1 && $('#dlg-overlay').open, 'la recette s’ouvre par-dessus la fenêtre au lieu de la remplacer');
        check(rectOf($('#dlg-overlay')) === ref, 'la vue Recette n’a pas la même taille');
        const back = $('#dlg-overlay .cfg-back');
        check(!!back && /Boucle de contrôle/.test(back.textContent), 'aucun « ‹ Boucle de contrôle » pour revenir');
        if (back) back.click(); else $('#overlay-cancel').click();
        await waitFor(panelOpen, 2000);
        check(panelOpen() && $('#loop-ec-dose').value === '0,7', 'revenir de la recette a perdu le brouillon');
      }
      await closePanelDiscarding();
    }

    // Ouvrir, parcourir et fermer : aucune pompe n'a tourné, aucune boucle n'a
    // changé, rien ne s'est enregistré.
    const st1 = await nodeState();
    const cfg1 = (await (await fetch('/api/config')).json()).config_revision;
    check(!st1.manual_dose, 'parcourir les fenêtres a lancé une dose');
    check(cfg1 === cfg0, `parcourir les fenêtres a écrit la configuration (${cfg0} → ${cfg1})`);
    const loops = (s) => JSON.stringify(Object.entries(((s.control || {}).loops) || {}).map(([k, v]) => k + ':' + !!v.enabled));
    check(loops(st1) === loops(st0), 'parcourir les fenêtres a changé une boucle');
  }

  // Une quantité se corrige dans Flacon : acceptée à l'arrêt, refusée au-delà
  // de la capacité, refusée par le nœud pendant le dosage.
  async function checkQuantityOverride() {
    await ensureStopped();
    const saved = async () => (await nodeState()).inventory.bottles.find((b) => b.id === 'bottle-1');
    const before = await saved();
    const setQty = async (v) => {
      await openBottlePanel('bottle-1');
      const sec = await panelTab('bottle');
      const inputs = $$('input', sec);
      const current = inputs.find((i) => i.placeholder === 'inconnue') || inputs[2];
      current.value = v;
      current.dispatchEvent(new Event('input', { bubbles: true }));
      $('#panel-save').click();
      return waitFor(() => !panelOpen(), 3000);
    };
    check(await setQty('650'), `la correction de quantité a été refusée : ${$('#panel-err').textContent}`);
    await sleep(400);
    let now = await saved();
    check(now.saved_remaining_ml === 650, `le nœud a gardé ${now.saved_remaining_ml} mL au lieu de 650`);
    check(await setQty('0'), 'zéro a été traité comme une valeur absente');
    await sleep(400);
    now = await saved();
    check(now.saved_remaining_ml === 0 && now.level_state === 'empty', `zéro donne ${now.saved_remaining_ml} / ${now.level_state}`);
    check(!(await setQty(String((now.capacity_ml || 1000) * 5))), 'une quantité au-dessus de la capacité a été acceptée');
    check(/capacité/.test($('#panel-err').textContent), `aucun message clair : « ${$('#panel-err').textContent} »`);
    await closePanelDiscarding();
    check(await setQty(String(before.saved_remaining_ml).replace('.', ',')), 'la remise en état a échoué');
    await sleep(400);
    const boot = (await nodeState()).node.boot_id;
    const start = await fetch('/api/control', { method: 'POST',
      headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' },
      body: JSON.stringify({ request_id: 'h' + Date.now(), target_boot_id: boot, action: 'start',
                             expected_control_revision: await controlRevision() }) });
    if (start.ok) {
      await sleep(400);
      const b = await saved();
      const res = await fetch('/api/inventory', { method: 'POST',
        headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' },
        body: JSON.stringify({ request_id: 'h2' + Date.now(), target_boot_id: boot, bottle: 'bottle-1',
                               action: 'correct', expected_revision: b.revision, remaining_ml: 123 }) });
      check(res.status === 409, `le nœud a accepté une correction pendant le dosage (${res.status})`);
      await fetch('/api/stop', { method: 'POST',
        headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' },
        body: JSON.stringify({ request_id: 'h3' + Date.now(), target_boot_id: boot }) });
      await sleep(400);
    }
  }

  // Le tableau de bord et Nutriments ouvrent LE MÊME panneau ; la dose A+B
  // est UNE valeur, dans les réglages partagés.
  async function checkSharedBottleOverlay() {
    const read = async (from) => {
      if (!(await openBottlePanel('bottle-1', from))) return null;
      const snap = {
        title: $('#panel-title').textContent,
        labels: $$('#panel-body label').map((l) => l.textContent.trim()).join('|'),
        values: $$('#panel-body input').map((i) => i.type === 'checkbox' ? String(i.checked) : i.value).join('|'),
      };
      await closePanelDiscarding();
      return snap;
    };
    const fromNutrients = await read('nutrients');
    const fromDashboard = await read('dashboard');
    check(!!fromDashboard, 'le tableau de bord n’ouvre pas les réglages d’une bouteille');
    if (!fromNutrients || !fromDashboard) return;
    check(fromNutrients.title === fromDashboard.title, 'les deux onglets ouvrent des panneaux différents');
    check(fromNutrients.labels === fromDashboard.labels, 'les champs diffèrent entre les deux onglets');
    check(fromNutrients.values === fromDashboard.values, 'les valeurs diffèrent entre les deux onglets');
    await showTab('nutrients');
    check(!/A\+B par litre/.test(fromNutrients.labels), 'la dose A+B est aussi dans les réglages du flacon');
    check(await openLoop('ec'), 'la Boucle de contrôle ne s’ouvre pas');
    check($$('#loop-ec-dose').length === 1, 'la dose A+B n’est pas dans la Boucle de contrôle');
    await closePanelDiscarding();
    const buttons = $$('#pump-cards .doser').map((x) => x.textContent);
    check(buttons.length > 0 && buttons.every((t) => t === 'Injecter' || t === 'Arrêter'),
          `une action manuelle ne dit pas « Injecter » : ${buttons.join(', ')}`);
  }


  // Un flacon relié à aucune pompe (le cas d'une installation reprise de la
  // version 2.1) : la carte le dit, Flacon propose la pompe de même numéro,
  // et relier ne touche pas aux limites que la pompe avait déjà.
  async function checkUnlinkedBottle() {
    await ensureStopped();
    const post = async (body) => {
      const st = await nodeState();
      return fetch('/api/inventory', { method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' },
        body: JSON.stringify(Object.assign({ request_id: 'ul-' + Date.now() + Math.random(), target_boot_id: st.node.boot_id }, body)) });
    };
    const b3 = (await nodeState()).inventory.bottles.find((b) => b.id === 'bottle-3');
    const before = (await (await fetch('/api/config')).json()).objects.installation.pumps[2];
    await post({ bottle: 'bottle-3', action: 'configure', expected_revision: b3.revision, pump: null });
    await showTab('nutrients');
    const card = () => $('#pump-cards .pump-card[data-bottle="bottle-3"]');
    check(await waitForText(card, /Pompe à relier/, 6000), 'un flacon sans pompe ne le dit pas');
    check(card().querySelector('.doser').disabled && /Reliez/.test(card().querySelector('.hint').textContent), 'la dose d’un flacon sans pompe n’explique pas pourquoi elle est indisponible');
    check(/relié/.test($('#readiness').innerText), 'la liste de mise en service ne signale pas le flacon sans pompe');
    card().querySelector('.settings').click();
    check(await waitFor(panelOpen, 2000), 'Réglages ne s’ouvre pas');
    const sec = await panelTab('bottle');
    const sel = $$('select', sec)[0];
    check(sel && sel.value === 'pump-3', `la pompe proposée est « ${sel && sel.value} » au lieu de pump-3`);
    check($$('option', sel).filter((o) => o.disabled).length === 3, 'les pompes déjà reliées ne sont pas exclues');
    $('#panel-save').click();
    check(await waitFor(() => !panelOpen(), 3000), `le lien n’a pas été enregistré : ${$('#panel-err').textContent}`);
    await sleep(400);
    const after = (await nodeState()).inventory.bottles.find((b) => b.id === 'bottle-3');
    check(after.pump === 'pump-3', `le flacon est relié à ${after.pump}`);
    const pumpAfter = (await (await fetch('/api/config')).json()).objects.installation.pumps[2];
    for (const k of ['max_pulse_ms', 'min_pulse_ms', 'max_action_ml', 'max_hour_ml', 'rate_ml_per_s']) {
      check(pumpAfter[k] === before[k], `relier a changé ${k} : ${before[k]} → ${pumpAfter[k]}`);
    }
  }

  // =========================================================================
  //  Éclairage
  // =========================================================================
  async function checkLights() {
    await showTab('lights');
    await waitFor(() => $$('#light-cards .light-card').length === 2, 4000);
    const cards = $$('#light-cards .light-card');
    check(cards.length === 2, `${cards.length} cartes au lieu des deux lumières`);
    const lights = cards.filter((c) => c.dataset.light);
    check(lights.length === 2, 'il n’y a pas exactement deux cartes de lumière');
    // Lumière 1 AU-DESSUS de Lumière 2, dans une colonne.
    check(lights[0].dataset.light === '1' && lights[1].dataset.light === '2',
          'Lumière 1 n’est pas au-dessus de Lumière 2');
    const r0 = lights[0].getBoundingClientRect();
    const r1 = lights[1].getBoundingClientRect();
    check(r1.top >= r0.bottom - 2, 'les deux lumières ne sont pas empilées');
    check(Math.abs(r0.left - r1.left) < 2, 'les deux lumières ne sont pas dans la même colonne');
    check(r0.width < window.innerWidth * 0.92, 'les cartes de lumière s’étirent sur tout l’écran');
    for (const c of lights) {
      check(c.querySelectorAll('input').length >= 2, 'une lumière n’a pas ses deux heures');
      // Trois commandes, dans cet ordre exact : Forcer ON, Schedule, Forcer OFF.
      const btns = Array.from(c.querySelectorAll('.force button')).map((b) => b.textContent);
      check(JSON.stringify(btns) === JSON.stringify(['Forcer ON', 'Schedule', 'Forcer OFF']),
            `les commandes sont « ${btns.join(' / ')} »`);
      check(!Array.from(c.querySelectorAll('button')).some((b) => /Appliquer/.test(b.textContent)),
            'un second bouton « Appliquer » subsiste');
      // Les heures sont sur 24 h, jamais AM/PM.
      for (const i of c.querySelectorAll('input')) {
        check(!/AM|PM/i.test(i.value), `une heure est affichée en 12 h : « ${i.value} »`);
      }
    }
    check(!/Circulation/.test($('#tab-lights').innerText), 'la circulation est restée dans Éclairage');

    // Des heures identiques sont refusées avec un message local.
    const first = lights[0];
    const [on, off] = first.querySelectorAll('input');
    const keptOn = on.value, keptOff = off.value;
    on.value = '08:00';
    off.value = '08:00';
    const modeBefore = Array.from(first.querySelectorAll('.force button'))
      .findIndex((b) => b.classList.contains('active-toggle'));
    first.querySelector('.apply').click();
    await sleep(400);
    check(first.querySelector('.err').textContent !== '', 'des heures identiques ont été acceptées sans message');
    check(!$$('dialog').some((d) => d.open), 'une erreur d’horaire a ouvert une boîte de dialogue');
    // Un brouillon invalide ne relâche rien et ne prétend pas avoir appliqué.
    const modeAfter = Array.from(first.querySelectorAll('.force button'))
      .findIndex((b) => b.classList.contains('active-toggle'));
    check(modeAfter === modeBefore, 'des heures invalides ont changé la source de commande');
    on.value = keptOn;
    off.value = keptOff;

    // Un forçage TIENT : aucune expiration n’est annoncée, recliquer le bouton
    // actif ne le relâche pas, et seul « Appliquer » y met fin.
    const fon = first.querySelector('.force-on');
    fon.click();
    const forced = await waitFor(() => first.querySelector('.force-on').classList.contains('active-toggle'), 4000);
    check(forced, 'le forçage ON ne devient pas visiblement actif');
    if (!forced) return;
    const src = () => first.querySelector('.source').textContent;
    check(/Forcé ON/.test(src()), 'le forçage n’est pas annoncé sous la carte');
    check(!/jusqu/i.test(src()) && !/\d\d:\d\d/.test(src()),
          `une heure d’expiration est annoncée : « ${src()} »`);
    first.querySelector('.force-on').click();
    await sleep(700);
    check(/Forcé ON/.test(src()), 'recliquer le bouton actif a relâché le forçage');
    // Éditer les heures ne relâche rien tant qu’Appliquer n’est pas utilisé.
    first.querySelectorAll('input')[0].value = keptOn;
    await sleep(400);
    check(/Forcé ON/.test(src()), 'éditer les heures a relâché le forçage');
    // Appliquer, avec des heures INCHANGÉES : c’est la façon de revenir à
    // l’horaire, donc cela doit fonctionner.
    first.querySelector('.apply').click();
    check(await waitFor(() => /Horaire/.test(src()), 4000),
          `« Schedule » n’a pas repris l’horaire : « ${src()} »`);
    // Exactement un des trois est sélectionné, et c’est « Schedule » — même
    // pendant la période OFF de l’horaire : il dit qui commande, pas l’état.
    const active = Array.from(first.querySelectorAll('.force button'))
      .filter((b) => b.classList.contains('active-toggle'));
    check(active.length === 1, `${active.length} commandes actives au lieu d’une seule`);
    check(active.length === 1 && active[0].textContent === 'Schedule',
          'revenir à l’horaire ne met pas « Schedule » en évidence');
  }

  // =========================================================================
  //  Paramètres : boucles indépendantes, réservoir, recette
  // =========================================================================
  // Les boucles se choisissent sur les cartes de lecture, et nulle part
  // ailleurs. Le changement n'est possible qu'à l'arrêt, et le nœud le vérifie.
  // Format 11 : hydro-node2 n'a aucun relais sur R2 / R3. Déclarer une lumière
  // non branchée demande confirmation, retire heures et forçages de la carte,
  // éteint la sortie ; la redéclarer branchée rend l'horaire conservé.
  async function checkLightWiring() {
    await showTab('lights');
    await waitFor(() => $$('#light-cards .light-card').length === 2, 4000);
    const card = () => $('.light-card[data-light="2"]');
    const box = () => card().querySelector('input.wired');
    check(!!box(), 'la carte n’a pas de case « Relais branché »');
    if (!box()) return;
    check(/R3 \(GPIO27\)/.test(card().querySelector('.wiring').textContent), 'la case ne nomme pas la borne R3 (GPIO27)');
    check(box().checked, 'une lumière branchée par défaut paraît non branchée');
    const keptOn = card().querySelector('.on').value;
    // Annuler la question garde la lumière branchée.
    box().click();
    check(await waitFor(confirmShown, 2000), 'déclarer une lumière non branchée ne demande aucune confirmation');
    check(/R3/.test(confirmText()), 'la confirmation ne nomme pas la borne');
    await confirmAnswer(false);
    await sleep(500);
    check(box().checked && !card().querySelector('.wired-only').hidden, 'Annuler a quand même retiré la lumière');
    // Confirmer : la carte ne garde que la note et la case.
    box().click();
    await waitFor(confirmShown, 2000);
    await confirmAnswer(true);
    const gone = await waitFor(() => card().querySelector('.wired-only').hidden, 4000);
    check(gone, 'une lumière non branchée garde ses heures et ses forçages');
    check(!card().querySelector('.unwired-note').hidden, 'la carte ne dit pas qu’aucun relais n’est branché');
    check(/Non branchée/.test(card().querySelector('.state').textContent), 'l’état n’indique pas « Non branchée »');
    const st = await (await fetch('/api/status')).json();
    const l2 = st.lights[1];
    check(l2.connected === false && l2.commanded_on === false && l2.source === 'not_connected',
          `light-2 : connected ${l2.connected}, commanded_on ${l2.commanded_on}, source ${l2.source}`);
    const ch = st.outputs.channels.find((c) => c.instance === 'light-2');
    check(ch && ch.connected === false, 'la liste des sorties dit encore light-2 branchée');
    // La lumière 1 n'a pas bougé.
    check(!$('.light-card[data-light="1"] .wired-only').hidden, 'retirer la lumière 2 a touché la lumière 1');
    // La rebrancher rend l'horaire conservé, sans question.
    box().click();
    const back = await waitFor(() => !card().querySelector('.wired-only').hidden, 4000);
    check(back, 'la lumière redéclarée branchée ne réapparaît pas');
    check(!confirmShown(), 'rebrancher une lumière pose une question inutile');
    check(card().querySelector('.on').value === keptOn, 'l’horaire n’a pas été conservé');
  }

  async function checkLoopsAreChosenOnTheReadingCards() {
    check(!$('#ph-enabled') && !$('#ec-enabled'), 'un interrupteur de boucle subsiste dans les réglages');
    check(!$$('select').some((x) => /mode/i.test(x.id)), 'un sélecteur de mode exclusif subsiste');

    await showTab('dashboard');
    const loopOf = async (k) => (((await nodeState()).control || {}).loops || {})[k] || {};
    const running = async () => !!((await nodeState()).control || {}).dosing_running;
    if (await running()) {
      $('#btn-stop').click();
      await waitFor(async () => !(await running()), 8000);
    }
    check(await waitFor(() => $('#reading-ec').classList.contains('selectable'), 6000),
          'la carte EC ne se présente pas comme choisissable à l’arrêt');

    // Un clic sur le corps change CETTE boucle, et seulement elle.
    const ecBefore = (await loopOf('ec')).enabled;
    const phBefore = (await loopOf('ph')).enabled;
    // La carte dit l'état DÉSIRÉ : on attend que la page ait reçu le nouvel
    // état avant de la retoucher, sinon le second clic redemande le premier.
    const cardShows = (want) => waitFor(() => $('#reading-ec').classList.contains('chosen') === want, 8000);
    $('#toggle-ec').click();
    check(await waitFor(async () => (await loopOf('ec')).enabled !== ecBefore, 8000),
          'la carte EC n’a pas changé la sélection de la boucle');
    check((await loopOf('ph')).enabled === phBefore, 'changer l’EC a changé le pH');
    await cardShows(!ecBefore);
    $('#toggle-ec').click();
    check(await waitFor(async () => (await loopOf('ec')).enabled === ecBefore, 8000),
          'la carte EC ne revient pas à son état précédent');
    await cardShows(!!ecBefore);

    // L'engrenage ouvre les réglages SANS toucher à la sélection.
    $('#gear-ec').click();
    check(await waitFor(() => $('#dlg-overlay').open, 3000), 'l’engrenage EC n’ouvre pas les réglages');
    const ecText = $('#overlay-body').innerText;
    check(/d.clenchement/i.test(ecText), 'la note de déclenchement manque dans les réglages EC');
    check(/Recette/.test(ecText), 'la recette n’est pas dans les réglages EC');
    $('#overlay-cancel').click();
    await sleep(300);
    check((await loopOf('ec')).enabled === ecBefore, 'ouvrir l’engrenage a changé la sélection');

    $('#gear-ph').click();
    check(await waitFor(() => $('#dlg-overlay').open, 3000), 'l’engrenage pH n’ouvre pas les réglages');
    const phText = $('#overlay-body').innerText;
    check(/pH minimum/.test(phText) && /pH maximum/.test(phText), 'la plage pH n’est pas dans ses réglages');
    check(!/Recette/.test(phText), 'les réglages pH répètent ceux de l’EC');
    $('#overlay-cancel').click();
    await sleep(300);

    // En marche : la carte ne change plus rien, et le dit brièvement.
    await sensorReadyForStart();
    $('#btn-start').click();
    check(await waitFor(async () => await running(), 10000), 'Départ n’a pas lancé la session');
    await sleep(500);
    const locked = (await loopOf('ec')).enabled;
    $('#toggle-ec').click();
    await sleep(1200);
    check((await loopOf('ec')).enabled === locked, 'une boucle a été changée sous une session en marche');
    check(!$('#msg-ec').hidden && /Arr.ter la session/i.test($('#msg-ec').textContent),
          'aucun message n’explique le refus');
    // Rendre le nœud à l'état de repos : les vérifications suivantes écrivent
    // des quantités et des étalonnages, refusés pendant qu'une session tourne.
    $('#btn-stop').click();
    await waitFor(async () => !(await running()), 8000);
  }


  async function checkRecipeEditor() {
    // La recette vit derrière l'engrenage de la carte EC, avec la note de
    // déclenchement de cette boucle : elle n'a pas de page à elle.
    await showTab('dashboard');
    $('#gear-ec').click();
    check(await waitFor(() => $('#dlg-overlay').open && $$('#overlay-body select').length > 0, 4000),
          'les réglages EC ne s’ouvrent pas');
    const sel = $$('#overlay-body select')[0];
    check(!!sel, 'aucun sélecteur de recette');
    check(sel.options.length >= 1, 'le sélecteur de recette est vide');
    const body = $('#overlay-body').innerText;
    check(/prochaine session/i.test(body), 'la portée de la sélection (prochaine session) n’est pas dite');
    check(!!$$('#overlay-body button').find((b) => /Nouvelle/.test(b.textContent)), 'aucun bouton de création de recette');
    // La force de la dose n’est plus un réglage de recette.
    check(/Boucle de contrôle/i.test(body),
          'la dose A+B n’est pas renvoyée à la Boucle de contrôle');
    const optionCount = sel.options.length;
    $$('#overlay-body button').find((b) => /Modifier cette recette/.test(b.textContent)).click();
    await sleep(200);
    const opened = await waitFor(() => $('#dlg-overlay').open, 2000);
    check(opened, 'l’éditeur de recette ne s’ouvre pas');
    if (!opened) return;
    const rows = $$('#overlay-body .phase-table tbody tr');
    check(rows.length >= 1, 'la recette n’a aucune phase');
    // Une phase ajoutée dure 7 jours par défaut.
    const addBtn = $$('#overlay-body button').find((b) => /Ajouter une phase/.test(b.textContent));
    check(!!addBtn, 'aucun bouton d’ajout de phase');
    if (addBtn) {
      addBtn.click();
      await sleep(80);
      const after = $$('#overlay-body .phase-table tbody tr');
      check(after.length === rows.length + 1, 'la phase ajoutée n’apparaît pas');
      const days = after[after.length - 1].querySelectorAll('input')[0];
      check(days.value === '7', `une nouvelle phase dure ${days.value} j au lieu de 7 j`);
      // La dernière phase restante ne peut pas être retirée.
      const removes = $$('#overlay-body .phase-table tbody button');
      check(removes.length === after.length, 'chaque phase n’a pas son retrait');
    }
    // Huit phases au plus, cinq par page : la fenêtre tourne les pages au lieu de défiler.
    if (addBtn) {
      for (let i = 0; i < 10 && !addBtn.disabled; ++i) { addBtn.click(); await sleep(40); }
      check(addBtn.disabled, 'on peut ajouter plus de huit phases');
      check($$('#overlay-body .phase-table tbody tr').length <= 5, 'plus de cinq phases sur une page');
      check(/Page 2 \/ 2/.test($('#overlay-body').innerText), 'les phases au-delà de cinq ne sont pas sur une deuxième page');
      const ob = $('#overlay-body');
      check(ob.scrollHeight <= ob.clientHeight + 2 || window.innerWidth <= 640, 'l’éditeur de recette défile');
    }
    // Le ratio effectif est affiché en clair.
    const eff = $$('#overlay-body .eff').map((e) => e.textContent).join(' ');
    check(/\d+:\d+/.test(eff), 'le ratio effectif n’est pas affiché');
    check(/hérité/.test(eff), 'un ratio hérité n’est pas annoncé comme tel');
    // La dose par correction n’est plus éditable ici.
    check(!/dose par correction/i.test($('#overlay-body').innerText),
          'l’éditeur de recette garde un champ de dose');
    $('#overlay-cancel').click();
    await sleep(200);
    if (confirmShown()) await confirmAnswer(true);
    // Annuler ne change pas la collection.
    $('#gear-ec').click();
    await waitFor(() => $('#dlg-overlay').open && $$('#overlay-body select').length > 0, 4000);
    check($$('#overlay-body select')[0].options.length === optionCount, 'Annuler a modifié la collection');
    $('#overlay-cancel').click();
    await sleep(200);
  }

  // =========================================================================
  //  Étalonnage et connectivité
  // =========================================================================
  // Capteur PHEC : un onglet, quatre vues contenues, aucune capture ADC.
  async function checkSensorTab() {
    await ensureStopped();
    await showTab('sensor');
    const views = $$('#sensor-subtabs button').map((b) => b.textContent.trim());
    check(JSON.stringify(views) === JSON.stringify(['Mesures', 'Communication', 'Étalonnage', 'Diagnostics']),
          'les vues du capteur ne sont pas Mesures / Communication / Étalonnage / Diagnostics : ' + views.join(', '));
    // Une vue est lue quand SON bouton est actif et que son contenu est là, pas
    // dès que la vue précédente occupe encore la place.
    const open = async (v, mark) => {
      $$('#sensor-subtabs button').find((b) => b.dataset.view === v).click();
      const shown = await waitFor(() => {
        const b = $$('#sensor-subtabs button').find((x) => x.dataset.view === v);
        return !!b && b.classList.contains('active') && mark.test($('#sensor-view').innerText);
      }, 4000);
      check(shown, `la vue « ${v} » ne s’affiche pas : ${$('#sensor-view').innerText.slice(0, 80)}`);
      return $('#sensor-view').innerText;
    };
    let text = await open('measures', /Salinité/i);
    for (const name of ['pH', 'EC', 'Température', 'TDS', 'Salinité']) {
      check(text.toLocaleLowerCase().includes(name.toLocaleLowerCase()), `la mesure « ${name} » manque`);
    }
    check(/mS\/cm/.test(text) && /µS\/cm/.test(text), 'l’EC n’est pas affichée en mS/cm avec le détail en µS/cm');
    check(/1 % de la pleine échelle/.test(text), 'l’exactitude EC n’est pas dite relative à la pleine échelle');
    check(/non documentée/.test(text), 'la base de compensation non documentée n’est pas dite');
    check(!/\bmV\b|\bmA\b|ADC|shunt|Capturer/.test(text), 'un reste de l’acquisition analogique est affiché');
    check(!text.includes('null') && !text.includes('NaN'), 'un « null » ou « NaN » brut est affiché');
    text = await open('comm', /Adresse/i);
    for (const row of ['Adresse', 'Débit', 'Parité', 'Rapport actif', 'TX / RX / direction', 'Compensation']) {
      check(text.includes(row), `la ligne « ${row} » manque dans Communication`);
    }
    check(/non configurable/.test(text), 'les coefficients de compensation ne sont pas dits non configurables');
    check(/Tester la liaison/.test(text) && /Relire les paramètres/.test(text) && /Rechercher le capteur/.test(text),
          'une action de communication manque');
    text = await open('cal', /Sonde pH/i);
    check(/4,00/.test(text) && /6,86/.test(text) && /9,18/.test(text), 'les étalons pH 4,00 → 6,86 → 9,18 ne sont pas annoncés');
    check(/1408/.test(text) && /1413/.test(text), 'l’étalon EC 1408 µS/cm (et non 1413) n’est pas annoncé');
    check(!/Capturer|current_ma|adc_mv/.test(text), 'une commande de capture analogique subsiste');
    text = await open('diag', /Liaison/i);
    // Les titres sont en capitales par la feuille de style : innerText les rend ainsi.
    check(/Points connus du manuel/i.test(text) && /87 BC/.test(text), 'les erreurs connues du manuel ne sont pas listées');
    check(/Réseau et journalisation/i.test(text), 'la santé du lien n’est pas séparée du Wi-Fi et du PC');
    // L’ancien signet d’étalonnage arrive sur l’étalonnage du capteur.
    location.hash = '#calibration';
    await sleep(50);
    await showTab('dashboard');
  }

  // Une opération du capteur : un identifiant, un état venu du nœud, jamais
  // deux transmissions pour un même request_id.
  async function checkSensorOperationIsIdempotent() {
    await showTab('sensor');
    const doc = await (await fetch('/api/sensor')).json();
    const boot = (await nodeState()).node.boot_id;
    const requestId = 'op-same-' + Date.now();
    const body = JSON.stringify({ request_id: requestId, target_boot_id: boot, op: 'test_link', expected_revision: doc.revision });
    const post = () => fetch('/api/sensor/op', { method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' }, body });
    const a = await (await post()).json();
    const b = await (await post()).json();
    check(!!a.op_id && a.op_id === b.op_id, 'une requête rejouée a créé une seconde opération');
    const after = await (await fetch('/api/sensor')).json();
    // This request's own id: an earlier run's operation stays in the node's history.
    check(after.operations.filter((o) => o.request_id === requestId).length === 1,
          'deux opérations portent le même request_id');
    // Une révision périmée est refusée : pas d’écrasement silencieux.
    const stale = await fetch('/api/sensor/op', { method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' },
      body: JSON.stringify({ request_id: 'op-stale-' + Date.now(), target_boot_id: boot, op: 'disable_reporting', expected_revision: doc.revision - 1 }) });
    check(stale.status === 409, `une révision de capteur périmée a été acceptée (${stale.status})`);
  }

  // Un défaut capteur pendant une session : dosage arrêté, session terminée,
  // verrou affiché avec son acquittement ; acquitter ne démarre rien.
  async function checkSensorFaultStopsAndLatches() {
    await ensureStopped();
    await showTab('dashboard');
    await fetch('/mock/phec?link=online', { method: 'POST' });
    await waitFor(async () => ((await nodeState()).sensors || {}).gates.ph === 'ready', 15000);
    $('#btn-start').click();
    const started = await waitFor(async () => ((await nodeState()).batch || {}).active, 6000);
    check(started, 'Départ n’a pas lancé de session (révision de contrôle absente ?)');
    if (!started) return;
    await fetch('/mock/phec?link=offline', { method: 'POST' });
    const ended = await waitFor(async () => !((await nodeState()).batch || {}).active, 9000);
    check(ended, 'la session a survécu à un capteur hors ligne');
    // SHOWN, not merely present: a hidden bar keeps the text of an earlier alert.
    check(await waitFor(() => !$('#alert-bar').hidden && /Défaut capteur/.test($('#alert-text').textContent), 9000),
          'le défaut capteur n’est pas affiché');
    check(visible($('#alert-action')), 'aucun bouton « Acquitter » à côté du défaut');
    // Départ refusé tant que le verrou tient.
    $('#btn-start').click();
    await sleep(1200);
    check(!((await nodeState()).batch || {}).active, 'Départ a relancé une session malgré le verrou');
    // Acquitter un capteur encore hors ligne est refusé.
    $('#alert-action').click();
    await sleep(900);
    check(((await nodeState()).sensors.fault || {}).latched, 'le verrou a été levé sur un capteur hors ligne');
    // Rétabli : acquitter lève le verrou et ne démarre rien.
    await fetch('/mock/phec?link=online', { method: 'POST' });
    await waitFor(async () => (await nodeState()).sensors.link === 'online', 8000);
    await sleep(500);
    $('#alert-action').click();
    const cleared = await waitFor(async () => !((await nodeState()).sensors.fault || {}).latched, 6000);
    check(cleared, 'l’acquittement d’un capteur rétabli n’a pas levé le verrou');
    await sleep(800);
    check(!((await nodeState()).batch || {}).active, 'acquitter a démarré une session');
  }

  // L’étalonnage réserve l’instrument : Départ est refusé, y compris par une
  // requête directe ; terminer exige la confirmation du retour des sondes.
  async function checkCalibrationLocksDosing() {
    await ensureStopped();
    await fetch('/mock/phec?link=online', { method: 'POST' });
    await showTab('sensor');
    $$('#sensor-subtabs button').find((b) => b.dataset.view === 'cal').click();
    await waitFor(() => $$('#sensor-view button').some((b) => /Étalonner le pH/.test(b.textContent)), 4000);
    $$('#sensor-view button').find((b) => /Étalonner le pH/.test(b.textContent)).click();
    await waitFor(() => $('#dlg-overlay').open, 2000);
    $('#overlay-save').click();
    const opened = await waitFor(async () => ((await (await fetch('/api/sensor')).json()).calibration || {}).active, 6000);
    check(opened, 'l’étalonnage pH ne s’est pas ouvert');
    if (!opened) return;
    const boot = (await nodeState()).node.boot_id;
    const r = await fetch('/api/control', { method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' },
      body: JSON.stringify({ request_id: 'cal-start-' + Date.now(), target_boot_id: boot, action: 'start', expected_control_revision: await controlRevision() }) });
    let code = '';
    try { code = (await r.json()).code; } catch (e) { code = ''; }
    check(r.status === 409 && code === 'sensor_maintenance', `Départ pendant l’étalonnage : ${r.status} « ${code} »`);
    // Terminer : la confirmation des sondes est demandée.
    await waitFor(() => $$('#sensor-view button').some((b) => /Terminer/.test(b.textContent)), 4000);
    $$('#sensor-view button').find((b) => /Terminer/.test(b.textContent)).click();
    await waitFor(confirmShown, 2000);
    check(/replacées dans le réservoir/.test(confirmText()), 'le retour des sondes n’est pas demandé');
    await confirmAnswer(true);
    const closed = await waitFor(async () => !((await (await fetch('/api/sensor')).json()).calibration || {}).active, 6000);
    check(closed, 'l’étalonnage ne s’est pas fermé');
    const s = (await nodeState()).sensors || {};
    check(s.gates.ph !== 'ready', 'les mesures sont prêtes sans requalification après l’étalonnage');
    await showTab('dashboard');
  }

  // Tableau de bord : trois mesures de surveillance qui ne sont pas des
  // boutons de boucle, et l’état du capteur à part.
  async function checkDashboardExtraRow() {
    await showTab('dashboard');
    for (const id of ['mini-temp', 'mini-tds', 'mini-sal']) {
      const el = $('#' + id);
      check(!!el && visible(el), `la carte ${id} manque`);
      check(el && el.tagName !== 'BUTTON' && !el.querySelector('button'), `${id} est devenue un bouton`);
    }
    check(/°C/.test($('#mini-temp').innerText), 'la température n’a pas son unité');
    check(visible($('#phec-chip')), 'l’état du capteur PHEC manque au tableau de bord');
    // Sélecteur de grandeur : une seule échelle à la fois.
    const btn = $$('#metric-group button').find((b) => b.dataset.metric === 'temperature_c');
    btn.click();
    await sleep(300);
    check(window.HydroChart && true, 'module de graphique absent');
    $$('#metric-group button').find((b) => b.dataset.metric === 'phec').click();
    await sleep(200);
  }


  // =========================================================================
  //  Écritures : révisions, idempotence, absence d'historique
  // =========================================================================
  async function checkNoHistoryRequests() {
    const seen = [];
    const original = window.fetch;
    window.fetch = function (input, init) {
      seen.push(typeof input === 'string' ? input : (input && input.url) || '');
      return original.apply(this, arguments);
    };
    try {
      for (const tab of ['dashboard', 'nutrients', 'lights', 'reservoir', 'sensor', 'connectivity']) {
        await showTab(tab);
      }
      await sleep(400);
    } finally {
      window.fetch = original;
    }
    for (const url of seen) {
      check(!/\/api\/(history|events|export)/.test(url), `la page a demandé « ${url} » au nœud`);
    }
  }

  // Les commandes de session et l’essentiel de son état sont lisibles depuis
  // n’importe quel onglet, et n’existent qu’à un seul endroit.
  async function checkSessionHeaderEverywhere() {
    for (const tab of ['dashboard', 'nutrients', 'lights', 'reservoir', 'sensor', 'connectivity']) {
      await showTab(tab);
      check(visible($('#btn-start')), `« Départ » n’est pas visible sur « ${tab} »`);
      check(visible($('#btn-stop')), `« Arrêter » n’est pas visible sur « ${tab} »`);
      check($$('#btn-start').length === 1 && $$('#btn-stop').length === 1,
            `les commandes de session sont dupliquées sur « ${tab} »`);
      const bar = $('#session-bar').innerText;
      check(/En marche|Arrêt/.test(bar), `l’état de la session manque sur « ${tab} »`);
      // La feuille de style met les étiquettes en capitales : innerText les rend
      // telles qu'elles s'affichent, donc la comparaison ignore la casse.
      check(/ph/i.test(bar) && /ec/i.test(bar), `les indicateurs pH et EC manquent sur « ${tab} »`);
    }
    await showTab('dashboard');
    check($('#btn-start').textContent === 'Départ', 'le bouton de lancement porte un autre libellé');
    check($('#btn-stop').textContent === 'Arrêter', 'le bouton d’arrêt porte un autre libellé');
    // Le ratio annoncé est celui de la PHASE active, pas celui par défaut de
    // la recette.
    const d = await (await fetch('/api/status')).json();
    const p = d.control.recipe_phase;
    if (p && p.ratio_a) {
      check($('#hdr-ratio').textContent.includes(p.ratio_a + ':' + p.ratio_b),
            `le bandeau n’annonce pas le ratio effectif ${p.ratio_a}:${p.ratio_b}`);
    }
  }

  // Le temps écoulé de la session, aux frontières demandées.
  function checkElapsedTimeFormat() {
    const f = window.hydroElapsedText;
    check(typeof f === 'function', 'la mise en forme du temps écoulé n’est pas exposable');
    if (typeof f !== 'function') return;
    const cases = [[null, '—'], [0, '<1h'], [3599, '<1h'], [3600, '1h'], [5400, '1.5h'],
                   [86399, '23.9h'], [86400, '1j'], [172800, '2j'], [32 * 86400, '32j']];
    for (const [seconds, want] of cases) {
      const got = f(seconds);
      check(got === want, `${seconds} s affiche « ${got} » au lieu de « ${want} »`);
    }
  }

  async function checkNoModalForRoutineActions() {
    // Part d'une page sans fenêtre ouverte : c'est le CLIC qui ne doit en ouvrir aucune.
    for (const d of $$('dialog')) if (d.open) d.close();
    await showTab('dashboard');
    const stop = $('#btn-stop');
    if (!stop.disabled) {
      stop.click();
      await sleep(200);
      check(!$$('dialog').some((d) => d.open), 'Stop a ouvert une confirmation');
    }
    await sleep(400);
    const start = $('#btn-start');
    if (!start.disabled) {
      start.click();
      await sleep(200);
      check(!$$('dialog').some((d) => d.open), 'Start a ouvert une confirmation');
    }
  }



  // Toute l'application est servie par le nœud lui-même : aucun script, style
  // ou police n'est attendu d'un CDN, d'un PC ou du cache du navigateur. C'est
  // ce qui rend une première visite hors ligne possible.
  async function checkEverythingIsServedLocally() {
    const external = [];
    for (const el of $$('script[src], link[href]')) {
      const url = el.getAttribute('src') || el.getAttribute('href');
      if (/^https?:/i.test(url) || url.startsWith('//')) external.push(url);
    }
    check(external.length === 0, `des ressources externes sont requises : ${external.join(', ')}`);
    // Les points de terminaison suivent l'hôte de la page, jamais une adresse
    // en dur : la même page fonctionne par le point d'accès comme par le
    // routeur.
    const src = await (await fetch('/app.js')).text();
    for (const bad of ['localhost:', '127.0.0.1', '192.168.']) {
      check(!src.includes(bad), `une adresse en dur subsiste dans le paquet : ${bad}`);
    }
    check(src.includes('location.host'), 'le WebSocket ne suit pas l\u2019h\u00f4te de la page');
    // Chaque ressource référencée est réellement servie par le nœud.
    for (const el of $$('script[src], link[href]')) {
      const url = el.getAttribute('src') || el.getAttribute('href');
      const r = await fetch(url, { cache: 'reload' });
      check(r.ok, `${url} n\u2019est pas servi par le n\u0153ud (${r.status})`);
    }
  }



  // Premier réglage depuis un téléphone sur le point d'accès : le nœud sans
  // réseau le dit et propose le choix ; un réseau ouvert ne demande aucun mot
  // de passe ; le succès donne la nouvelle adresse, à toucher une fois le
  // téléphone revenu sur ce réseau.
  async function checkOpenNetworkFromThePhone() {
    await closeAnyWindow();
    await fetch('/mock/wifi?phase=unconfigured_ap', { method: 'POST' });
    await showTab('dashboard');
    const prompt = await waitFor(() => !$('#alert-bar').hidden &&
      /aucun réseau Wi-Fi/i.test($('#alert-text').textContent), 6000);
    check(prompt, 'un nœud sans réseau ne le dit pas dans la barre d’alerte');
    const btn = $('#alert-action');
    check(!btn.hidden && /Choisir un réseau/.test(btn.textContent), 'aucun bouton pour choisir un réseau');
    if (btn.hidden) return;
    btn.click();
    check(await waitFor(() => panelOpen() && $('#ptab-wifi') && $('#ptab-wifi').classList.contains('active'), 2000),
          'le bouton n’ouvre pas la fenêtre Réseau sur Wi-Fi');
    check(await waitFor(() => $$('#wifi-list .net-row').some((r) => /linksys/.test(r.innerText)), 6000),
          'le réseau ouvert n’est pas listé');
    const row = $$('#wifi-list .net-row').find((r) => /linksys/.test(r.innerText));
    if (!row) { await closePanelDiscarding(); return; }
    row.click();
    await sleep(80);
    check(!visible($('#wifi-password')), 'un réseau ouvert demande encore un mot de passe');
    check(/aucun mot de passe/i.test($('#psec-wifi').innerText), 'le réseau ouvert n’est pas dit ouvert');
    $('#wifi-connect').click();
    const next = $('#wifi-next');
    const done = await waitFor(() => !next.hidden, 6000);
    check(done, 'le succès ne dit pas où retrouver le nœud');
    const link = next.querySelector('a');
    check(!!link && link.getAttribute('href') === 'http://192.168.1.60/', `lien vers la nouvelle adresse : ${link ? link.getAttribute('href') : 'aucun'}`);
    check(/rejoignez le réseau Wi-Fi « linksys »/i.test(next.innerText), 'aucune consigne pour rejoindre le réseau');
    check(/reste disponible/i.test(next.innerText), 'le maintien du point d’accès n’est pas dit');
    await closePanelDiscarding();
    const d = await nodeState();
    check(d.network.saved_network === true && d.network.ssid === 'linksys', 'le réseau ouvert n’a pas été enregistré');
    check(await waitFor(() => $('#alert-bar').hidden || !/aucun réseau Wi-Fi/i.test($('#alert-text').textContent), 4000),
          'l’invitation reste affichée une fois le réseau enregistré');
    await fetch('/mock/wifi?phase=station', { method: 'POST' });
    await sleep(600);
  }

  // Sans constante K, l'EC n'est pas affichée : la carte le dit, la barre
  // d'alerte ouvre le réglage, et l'EC revient dès que K est confirmée.
  async function checkEcWithoutElectrodeProfile() {
    const post = async (path, body) => {
      const st = await nodeState();
      return fetch(path, { method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' },
        body: JSON.stringify(Object.assign({ request_id: 'chk-k-' + Date.now() + Math.random(), target_boot_id: st.node.boot_id }, body)) });
    };
    await post('/api/stop', {});
    // Le profil ne se change que session arrêtée : attendre que la page
    // elle-même le sache (Départ redevient disponible).
    check(await waitFor(() => !$('#btn-start').disabled && $('#btn-stop').disabled, 8000),
          'la page ne voit pas la session arrêtée');
    // Partir d'une page sans superposition ouverte par un test précédent.
    await closeAnyWindow();
    if ($('#dlg-confirm').open) { $('#dlg-confirm').close(); await sleep(200); }
    // Retirer K par la page elle-même (Capteur PHEC › Communication), pour
    // qu'elle tienne la révision courante, comme un opérateur.
    await showTab('sensor');
    const comm = $$('#sensor-subtabs button').find((b) => /Communication/.test(b.textContent));
    if (comm) comm.click();
    const editBtn = () => $$('#tab-sensor tr').filter((r) => /Électrode K/.test(r.textContent) && visible(r))
      .map((r) => $$('button', r).find((b) => /Modifier/.test(b.textContent))).find(Boolean);
    check(await waitFor(() => !!editBtn(), 4000), 'aucun bouton pour modifier le profil d’électrode');
    if (!editBtn()) return;
    editBtn().click();
    const opened = await waitFor(() => $('#dlg-overlay').open && !!$('#overlay-body select'), 3000);
    check(opened, 'le profil d’électrode ne s’ouvre pas depuis Communication (ouvert : « '
          + ($('#dlg-overlay').open ? $('#dlg-overlay').innerText.slice(0, 40) : 'rien') + ' »)');
    if (!opened) return;
    $('#overlay-body select').value = 'unconfirmed';
    $('#overlay-save').click();
    check(await waitFor(() => !$('#dlg-overlay').open, 3000), 'le profil n’a pas pu être retiré');
    await showTab('dashboard');
    check(await waitFor(() => /K à confirmer/.test($('#reading-ec .target').textContent), 6000),
          `la carte EC ne dit pas pourquoi elle est vide : « ${$('#reading-ec .target').textContent} »`);
    check(await waitFor(() => !$('#alert-bar').hidden && /constante K/.test($('#alert-text').textContent), 4000),
          'la barre d’alerte ne dit pas que la constante K manque');
    const btn = $('#alert-action');
    check(!btn.hidden && /Choisir K/.test(btn.textContent), 'aucun accès direct au réglage de K');
    if (btn.hidden) return;
    btn.click();
    check(await waitFor(() => $('#dlg-overlay').open && /Profil d’électrode/.test($('#dlg-overlay').innerText), 2000),
          'le bouton n’ouvre pas le profil d’électrode');
    const sel = $('#overlay-body select');
    const box = $('#overlay-body input[type=checkbox]');
    sel.value = 'k1';
    box.checked = true;
    $('#overlay-save').click();
    check(await waitFor(() => !$('#dlg-overlay').open, 3000), 'le profil n’a pas été enregistré');
    check(await waitFor(() => /\d/.test($('#reading-ec .value').textContent) && !/K à confirmer/.test($('#reading-ec .target').textContent), 20000),
          'l’EC ne revient pas une fois K confirmée');
    check(await waitFor(() => $('#alert-bar').hidden || !/constante K/.test($('#alert-text').textContent), 4000),
          'l’alerte K reste affichée');
  }

  // Le nom et le mot de passe du point d'accès se règlent depuis la page. Le
  // mot de passe ne revient jamais vers elle ; une saisie invalide n'est pas
  // envoyée ; un changement redémarre le point d'accès, ce qui coupe la page,
  // et elle se reconnecte d'elle-même.
  async function checkAccessPointSettings() {
    await closeAnyWindow();
    const apState = async () => (await fetch('/mock/ap')).json();
    await fetch('/mock/wifi?phase=unconfigured_ap', { method: 'POST' });
    await showTab('connectivity');
    const card = () => $('#conn-net');
    check(await waitForText(card, /HYDRO-E5F6/), 'le nom d’origine du point d’accès n’est pas affiché');
    const openAp = async () => {
      await closeAnyWindow();
      await showTab('connectivity');
      card().querySelector('.cog-btn').click();
      if (!(await waitFor(panelOpen, 2000))) return null;
      return panelTab('ap');
    };
    const before = await apState();
    const sec = await openAp();
    check(!!sec, 'la fenêtre Réseau ne s’ouvre pas sur Point d’accès');
    if (!sec) { await fetch('/mock/wifi?phase=station', { method: 'POST' }); return; }
    check(/redémarre/i.test(sec.innerText) && /rejoindre/i.test(sec.innerText), 'la coupure de la connexion n’est pas annoncée');
    check($('#ap-key').type === 'password' && $('#ap-key').value === '', 'le mot de passe est affiché ou prérempli');

    // Refusé dans la page, sans requête : trop court, trop long, accentué. Le
    // message ramène sur l'onglet et le champ.
    setField('#ap-name', 'hydro-test1');
    for (const bad of ['court77', 'mot-de-passe-trop-long', 'café-au-lait']) {
      setField('#ap-key', bad);
      await panelTab('adv');
      $('#panel-save').click();
      await sleep(300);
      check(panelOpen() && $('#panel-err').textContent.trim() !== '', `mot de passe « ${bad} » accepté`);
      check($('#ptab-ap').classList.contains('active') && document.activeElement === $('#ap-key'), `« ${bad} » : l’erreur ne ramène pas au champ`);
    }
    const untouched = await apState();
    check(untouched.configured === before.configured && untouched.key === before.key, 'une saisie refusée a atteint le nœud');

    // Accepté : le point d'accès redémarre et la page suit.
    setField('#ap-key', 'cle-de-test');
    $('#panel-save').click();
    check(await waitFor(() => !panelOpen(), 4000), `réglages refusés : ${$('#panel-err').textContent}`);
    check(await waitFor(async () => (await apState()).restarts > before.restarts, 6000), 'le point d’accès n’a pas redémarré');
    const ap = await apState();
    check(ap.ssid === 'hydro-test1' && ap.key === 'operator', `nœud : ${JSON.stringify(ap)}`);
    check(await waitForText(card, /hydro-test1/), 'la page ne montre pas le nouveau nom');
    check(await waitFor(async () => ((await (await fetch('/mock/stats')).json()).ws_clients || 0) > 0, 8000),
          'la page ne s’est pas reconnectée après le redémarrage du point d’accès');
    const cfg = await (await fetch('/api/config')).json();
    check(!JSON.stringify(cfg).includes('cle-de-test'), 'le mot de passe apparaît dans la configuration');

    // Retour au nom et au mot de passe d'origine.
    const again = await openAp();
    check(!!again, 'la fenêtre ne se rouvre pas');
    if (!again) return;
    check($('#ap-name').value === 'hydro-test1', 'le nom enregistré n’est pas prérempli');
    setField('#ap-name', '');
    $('#ap-restore').checked = true;
    $('#ap-restore').dispatchEvent(new Event('change', { bubbles: true }));
    check($('#ap-key').disabled, 'le champ du mot de passe reste actif avec « mot de passe d’origine »');
    $('#panel-save').click();
    check(await waitFor(() => !panelOpen(), 4000), `retour refusé : ${$('#panel-err').textContent}`);
    const back = await apState();
    check(back.ssid === 'HYDRO-E5F6' && back.key === 'derived', `retour incomplet : ${JSON.stringify(back)}`);
    check(await waitForText(card, /HYDRO-E5F6/), 'la page ne montre pas le nom d’origine');
    // Le redémarrage du retour passe avant de quitter le point d'accès.
    await waitFor(async () => (await apState()).restarts > ap.restarts, 6000);
    await waitFor(async () => ((await (await fetch('/mock/stats')).json()).ws_clients || 0) > 0, 8000);
    await fetch('/mock/wifi?phase=station', { method: 'POST' });
    await sleep(600);
  }

  // Une horloge se règle depuis le navigateur, sans Internet ; une horloge
  // déjà valide n'est pas remplacée en silence.
  async function checkClockRecovery() {
    await closeAnyWindow();
    const clockCard = () => $('#conn-clock');
    await fetch('/mock/clock?quality=unsynced', { method: 'POST' });
    await showTab('connectivity');
    check(await waitForText(clockCard, /Heure non valide/),
          'l’horloge non réglée n’est pas annoncée');
    clockCard().querySelector('.cog-btn').click();
    await waitFor(panelOpen, 2000);
    const sec = await panelTab('time');
    const btn = () => $$('button', sec).find((b) => /heure de cet appareil/.test(b.textContent));
    check(!!btn(), 'aucun moyen de régler l’horloge depuis le navigateur');
    if (!btn()) { await closePanelDiscarding(); return; }
    btn().click();
    check(await waitFor(confirmShown, 2000), 'aucune confirmation avant de régler l’horloge');
    // L'heure proposée est montrée : un téléphone à l'heure fausse se repère.
    check(/\d{4}-\d{2}-\d{2}/.test(confirmText()), 'l’heure proposée n’est pas montrée');
    await confirmAnswer(true);
    check(await waitForText(clockCard, /Navigateur \/ manuelle/),
          'l’horloge réglée depuis la page n’est pas annoncée comme telle');
    // Une horloge déjà valide demande une confirmation explicite.
    btn().click();
    await waitFor(confirmShown, 2000);
    check(/Remplacer/.test(confirmTitle()), 'une horloge valide serait remplacée sans avertir');
    await confirmAnswer(false);
    await closePanelDiscarding();
  }

  // Un âge de session non résolu se demande, il ne s'invente pas.
  async function checkUnresolvedSessionAge() {
    // Un \u00e2ge ne se demande que pour une session qui existe.
    await showTab('dashboard');
    if (!((await nodeState()).batch || {}).active) {
      check(await sensorReadyForStart(), 'le capteur n’est pas devenu prêt pour Départ');
      $('#btn-start').click();
      check(await waitFor(async () => ((await nodeState()).batch || {}).active, 10000),
            'Départ n’a pas lancé de session : ' + ($('#toast').textContent || 'sans raison annoncée'));
    }
    await fetch('/mock/clock?quality=synced&age_basis=unresolved', { method: 'POST' });
    await showTab('reservoir');
    check(await waitForText('#session-note', /\u00e2ge de cette session/i),
          'un \u00e2ge non r\u00e9solu n\u2019est pas signal\u00e9');
    check(!$('#btn-session-age').hidden, 'aucune correction d\u2019\u00e2ge propos\u00e9e');
    const phase = ((await nodeState()).control || {}).recipe_phase || {};
    check(phase.session_day === null || phase.session_day === undefined,
          `un \u00e2ge a \u00e9t\u00e9 invent\u00e9 : ${phase.session_day}`);
    check(phase.unknown === true, 'la progression n\u2019est pas mise en attente');
    $('#btn-session-age').click();
    check(await waitFor(() => $('#dlg-overlay').open, 2000), 'la correction d\u2019\u00e2ge ne s\u2019ouvre pas');
    $('#overlay-body')._fields.days.value = '9';
    $('#overlay-save').click();
    check(await waitFor(() => !$('#dlg-overlay').open, 4000),
          `l\u2019\u00e2ge a \u00e9t\u00e9 refus\u00e9 : ${$('#overlay-err').textContent}`);
    check(await waitFor(async () => (((await nodeState()).batch) || {}).age_basis === 'calendar', 6000),
          'l\u2019\u00e2ge corrig\u00e9 n\u2019est pas devenu une date');
    check(await waitFor(() => $('#btn-session-age').hidden, 6000),
          'la correction reste propos\u00e9e apr\u00e8s coup');
    await showTab('dashboard');
    $('#btn-stop').click();
    await waitFor(async () => !((await nodeState()).batch || {}).active, 8000);
  }

  // Le harnais part d'un état connu : dosage automatique à l'arrêt, comme un
  // opérateur qui s'apprête à intervenir à la main. Sans cela, une exécution
  // précédente peut laisser les doses manuelles légitimement indisponibles.
  // Les attentes après dose d'une exécution précédente ne doivent pas faire
  // échouer la suivante : le nœud simulé les remet à zéro sur demande.
  async function clearWaits() {
    try { await fetch('/mock/clear-waits', { method: 'POST' }); } catch (e) { /* mock absent */ }
  }

  async function prepare() {
    await clearWaits();
    // A healthy simulated sensor with no latch: every check starts from there.
    await fetch('/mock/phec?link=online&report=0&temp=&unknown=0', { method: 'POST' });
    await fetch('/mock/phec-unlatch', { method: 'POST' });
    await fetch('/mock/uncertain?n=0', { method: 'POST' });
    await ensureStopped();
    // A freshly started node settles and qualifies its sensor first.
    await sensorReadyForStart();
  }

  // Le nœud au repos, et aucune superposition ouverte : un contrôle qui écrit
  // une quantité ou un étalonnage doit partir de là, sans dépendre de l'ordre
  // dans lequel les autres se sont déroulés.
  async function ensureStopped() {
    for (const d of $$('dialog')) if (d.open) d.close();
    await showTab('dashboard');
    await waitFor(() => !!$('#btn-stop'), 3000);
    if (((await nodeState()).batch || {}).active) {
      $('#btn-stop').click();
      await waitFor(async () => !((await nodeState()).batch || {}).active, 8000);
    }
    await sleep(300);
  }

  // =========================================================================
  // =========================================================================
  //  Sortir d'un état bloqué : redémarrage pendant une session, registre plein
  // =========================================================================
  const overlayOpen = (re) => $('#dlg-overlay').open && re.test($('#overlay-title').textContent);

  async function startFreshSession() {
    await sensorReadyForStart();
    $('#btn-start').click();
    return waitFor(async () => ((await nodeState()).control || {}).dosing_running, 10000);
  }

  // Après une coupure, la page propose les deux issues. « Continuer » garde la
  // session et ne démarre rien ; Départ la reprend. « Terminer » la ferme.
  async function checkResumeAfterRestart() {
    await prepare();
    check(await startFreshSession(), 'pas de session à interrompre');
    const before = (await nodeState()).batch.batch_id;
    await fetch('/mock/power-cut?dose=1', { method: 'POST' });
    check(await waitFor(() => !$('#alert-bar').hidden && /redémarré pendant une session/.test($('#alert-text').textContent), 12000),
          'le redémarrage pendant une session n’est pas annoncé');
    check(/Décider/.test($('#alert-action').textContent) && visible($('#alert-action')), 'aucun bouton « Décider… »');
    check(/continuer ou de la terminer/.test($('#hdr-why').textContent), 'le bandeau ne dit pas ce qui est attendu');

    // Départ pose la question au lieu d'un refus sans issue.
    check(await sensorReadyForStart(), 'capteur pas prêt après le redémarrage');
    $('#btn-start').click();
    check(await waitFor(() => overlayOpen(/Reprendre la session/), 3000), 'Départ n’ouvre pas la reprise');
    check(/Doses à vérifier\s*1/.test($('#overlay-body').innerText), 'la dose coupée n’est pas signalée : ' + $('#overlay-body').innerText.slice(0, 200));
    $('#overlay-save').click();
    check(await waitFor(async () => (await nodeState()).control.phase === 'paused', 5000), 'Continuer n’a pas été accepté');
    await sleep(600);
    let d = await nodeState();
    check(!d.control.dosing_running, 'Continuer a démarré le dosage tout seul');
    check(d.batch.active && d.batch.batch_id === before, 'la session a été remplacée');
    check(await waitFor(() => /Session conservée/.test($('#hdr-why').textContent), 5000), 'le bandeau ne dit pas d’appuyer sur Départ');
    check(await waitFor(() => !$('#btn-start').disabled, 3000), 'Départ est grisé alors que la session attend');
    $('#btn-start').click();
    check(await waitFor(async () => (await nodeState()).control.dosing_running, 8000), 'Départ n’a pas repris la session');
    check((await nodeState()).batch.batch_id === before, 'Départ a créé une autre session');

    // Terminer : une confirmation, puis plus de session.
    await fetch('/mock/power-cut', { method: 'POST' });
    check(await waitFor(() => !$('#alert-action').hidden && /Décider/.test($('#alert-action').textContent), 12000), 'deuxième coupure non annoncée');
    $('#alert-action').click();
    await waitFor(() => overlayOpen(/Reprendre la session/), 3000);
    $('#recovery-end').click();
    check(await waitFor(() => visible($('#dlg-overlay .cfg-confirm')), 2000), 'Terminer ne demande pas de confirmation');
    check((await nodeState()).batch.active, 'la session est terminée avant la confirmation');
    $('#dlg-overlay .cfg-confirm-ok').click();
    check(await waitFor(async () => !(await nodeState()).batch.active, 5000), 'Terminer n’a pas fermé la session');
    check(await waitFor(() => !$('#dlg-overlay').open, 3000), 'la fenêtre reste ouverte');
    await fetch('/mock/uncertain?n=0', { method: 'POST' });
  }

  // Huit actions à vérifier bloquent toute dose : la page le dit, propose une
  // quantité pour chacune, refuse l'impossible, et une seule suffit à débloquer.
  async function checkDoseReview() {
    await prepare();
    await fetch('/mock/uncertain?n=8', { method: 'POST' });
    check(await waitFor(() => !$('#alert-bar').hidden && /Registre de doses plein : 8/.test($('#alert-text').textContent), 8000),
          'le registre plein n’est pas annoncé');
    await showTab('nutrients');
    check(visible($('#dose-review-line')), 'la ligne « doses à vérifier » manque dans Nutriments');
    $('#btn-dose-review').click();
    check(await waitFor(() => overlayOpen(/Doses à vérifier/), 3000), 'la liste ne s’ouvre pas');
    const rows = () => $$('#dose-review-list .maint-item');
    check(rows().length === 8, '8 lignes attendues, ' + rows().length + ' affichées');
    const body = $('#overlay-body');
    if (window.innerWidth >= 1000) check(body.scrollHeight <= body.clientHeight + 1, 'la liste de 8 doses défile (' + body.scrollHeight + ' > ' + body.clientHeight + ')');
    // 10 mL demandés, pompe arrêtée à 2 s sur 5 : 4 mL proposés.
    const first = rows()[0].querySelector('input');
    check(first && first.value === '4,0', 'proposition au prorata : ' + (first && first.value));
    check(!rows()[1].querySelector('input') && /sans effet sur les plafonds/.test(rows()[1].textContent), 'une mesure de débit demande une quantité');
    first.value = '11';
    rows()[0].querySelector('button').click();
    await sleep(500);
    check(/0 à 10,0 mL/.test($('#overlay-err').textContent), 'plus que la quantité demandée est accepté');
    check((await nodeState()).control.uncertain_actions.length === 8, 'une valeur impossible a été envoyée');
    // Entrée ne valide que sa ligne.
    first.value = '3,5';
    key('Enter', first);
    check(await waitFor(async () => (await nodeState()).control.uncertain_actions.length === 7, 4000), 'Entrée n’a pas validé une seule ligne');
    await sleep(500);
    check(rows().length === 7, 'la ligne validée reste affichée');
    const sent = (await (await fetch('/mock/reconciled')).json()).reconciled;
    check(sent.length === 1 && sent[0].estimated_ml === 3.5, 'quantité envoyée : ' + JSON.stringify(sent));
    $('#overlay-save').click();
    check(await waitFor(async () => (await nodeState()).control.uncertain_actions.length === 0, 15000), 'Tout valider n’a pas vidé la liste');
    check(await waitFor(() => !$('#dlg-overlay').open, 3000), 'la fenêtre reste ouverte');
    check(await waitFor(() => $('#dose-review-line').hidden && !/à vérifier/.test($('#alert-bar').hidden ? '' : $('#alert-text').textContent), 5000),
          'la page annonce encore des doses à vérifier');
  }

  // =========================================================================
  //  Départ / Arrêter : une session existe exactement pendant qu'elle tourne
  // =========================================================================
  async function checkStopResetsAndDepartStartsFresh() {
    for (const d of $$('dialog')) if (d.open) d.close();
    await showTab('dashboard');
    const st = async () => await nodeState();
    const running = async () => !!((await st()).control || {}).dosing_running;
    const active = async () => !!((await st()).batch || {}).active;

    if (!(await running())) {
      await sensorReadyForStart();
      $('#btn-start').click();
      check(await waitFor(async () => await running(), 10000),
            'Départ n’a pas lancé de session : ' + ($('#toast').textContent || $('#hdr-why').textContent || 'sans raison annoncée'));
    }
    await sleep(400);
    const idBefore = ((await st()).batch || {}).batch_id;

    // Un second Départ ne crée pas une deuxième session et ne relance rien.
    $('#btn-start').click();
    await sleep(1200);
    check(((await st()).batch || {}).batch_id === idBefore, 'un second Départ a remplacé la session');

    // Arrêter : le dosage s’arrête, la session se termine, la phase 1 est prête.
    $('#btn-stop').click();
    check(await waitFor(async () => !(await active()), 8000), 'Arrêter n’a pas terminé la session');
    check(!(await running()), 'le dosage continue après Arrêter');
    await sleep(700);
    const phase = ((await st()).control || {}).recipe_phase || {};
    check((phase.index | 0) === 0, 'la phase préparée n’est pas la phase 1');
    check(phase.session_day === null || phase.session_day === undefined,
          'un âge de session subsiste après Arrêter : ' + phase.session_day);
    check($('#hdr-elapsed').textContent.trim() === '—',
          'le temps écoulé affiche « ' + $('#hdr-elapsed').textContent + ' » après Arrêter');
    check(/Phase 1/.test($('#hdr-phase').textContent), 'le bandeau ne prépare pas la phase 1');

    // Répéter Arrêter est sans effet et laisse le même état.
    $('#btn-stop').click();
    await sleep(900);
    check(!(await active()), 'un second Arrêter a rouvert une session');

    // Les anciens chemins n’existent plus, sur aucune route.
    const boot = (await st()).node.boot_id;
    for (const [path, action] of [['/api/control', 'pause'], ['/api/control', 'resume'],
                                  ['/api/batch', 'create'], ['/api/batch', 'end']]) {
      const r = await fetch(path, {
        // Le même en-tête que la page : sans lui le nœud refuserait la requête
        // comme tierce, et on ne testerait pas la retraite du chemin.
        method: 'POST', headers: { 'content-type': 'application/json', 'X-Hydro-Request': '1' },
        body: JSON.stringify({ request_id: 'retired-' + action + '-' + Date.now(), target_boot_id: boot, action: action,
                               expected_control_revision: await controlRevision() }),
      });
      // 400 « retired_action », et pas seulement un refus quelconque : c'est
      // la retraite du chemin qui est vérifiée, pas un garde-fou voisin.
      let code = '';
      try { code = (await r.json()).code || ''; } catch (e) { code = '(illisible)'; }
      check(r.status === 400 && code === 'retired_action',
            path + ' répond ' + r.status + ' « ' + code + ' » à « ' + action + ' »');
    }
    check(!(await active()), 'un chemin retiré a créé une session');

    // Départ repart de zéro : nouvelle identité, phase 1, temps écoulé neuf.
    $('#btn-start').click();
    check(await waitFor(async () => await active(), 10000), 'Départ n’a pas recréé de session');
    await sleep(700);
    const after = await st();
    check(after.batch.batch_id !== idBefore, 'la session reprise porte l’identité de l’ancienne');
    check(((after.control.recipe_phase || {}).index | 0) === 0, 'la nouvelle session ne part pas de la phase 1');
    check(typeof after.batch.elapsed_s === 'number' && after.batch.elapsed_s < 120,
          'la nouvelle session commence à ' + after.batch.elapsed_s + ' s');
    $('#btn-stop').click();
    await waitFor(async () => !(await active()), 8000);
  }

  // =========================================================================
  //  Révision de contrôle : actuelle, périmée, absente
  // =========================================================================
  // Arrêter ne dépend jamais de la révision : actuelle, périmée ou absente, il
  // arrête, et le rejouer ne démarre rien. Départ et les autres commandes de
  // conduite exigent la révision actuelle.
  async function checkControlRevisionRules() {
    await ensureStopped();
    await sensorReadyForStart();
    const boot = (await nodeState()).node.boot_id;
    const headers = { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' };
    const send = (path, body, id) => fetch(path, { method: 'POST', headers, body: JSON.stringify(Object.assign(
      { request_id: id || ('rev-' + Date.now() + '-' + Math.random().toString(36).slice(2, 8)), target_boot_id: boot }, body)) });
    const codeOf = async (r) => { try { return (await r.json()).code || ''; } catch (e) { return ''; } };
    const active = async () => !!((await nodeState()).batch || {}).active;

    let r = await send('/api/control', { action: 'start', expected_control_revision: (await controlRevision()) + 7 });
    let c = await codeOf(r);
    check(r.status === 409 && c === 'stale_control_revision', `Départ périmé : ${r.status} « ${c} »`);
    check(!(await active()), 'un Départ à révision périmée a lancé une session');
    r = await send('/api/control', { action: 'start' });
    c = await codeOf(r);
    check(r.status === 400 && c === 'expected_control_revision_required', `Départ sans révision : ${r.status} « ${c} »`);
    check(!(await active()), 'un Départ sans révision a lancé une session');
    r = await send('/api/manual-dose', { bottle: 'bottle-1', volume_ml: 1 });
    c = await codeOf(r);
    check(r.status === 400 && c === 'expected_control_revision_required', `dose manuelle sans révision : ${r.status} « ${c} »`);
    r = await send('/api/control', { action: 'start', expected_control_revision: await controlRevision() });
    check(r.status === 200, `Départ à la révision actuelle refusé : ${r.status} « ${await codeOf(r)} »`);
    check(await waitFor(active, 4000), 'Départ à la révision actuelle n’a pas lancé de session');

    // Arrêter avec une révision périmée : accepté, la session se termine.
    r = await send('/api/control', { action: 'stop', expected_control_revision: (await controlRevision()) - 3 });
    check(r.status === 200, `Arrêter à révision périmée refusé : ${r.status} « ${await codeOf(r)} »`);
    check(await waitFor(async () => !(await active()), 4000), 'Arrêter à révision périmée n’a pas terminé la session');
    // Sans révision, session déjà terminée, puis la même requête rejouée.
    const id = 'rev-stop-twice-' + Date.now();
    r = await send('/api/control', { action: 'stop' }, id);
    check(r.status === 200, `Arrêter sans révision refusé : ${r.status} « ${await codeOf(r)} »`);
    r = await send('/api/control', { action: 'stop' }, id);
    check(r.status === 200, `Arrêter rejoué refusé : ${r.status} « ${await codeOf(r)} »`);
    await sleep(800);
    check(!(await active()), 'un Arrêter a démarré une session');
  }

  // =========================================================================
  //  Battement, âge des mesures et reconnexion
  // =========================================================================
  // Le battement d'une seconde ne déclenche aucune lecture complète de l'état.
  // L'âge affiché avance même quand plus rien n'arrive, et une mesure plus
  // vieille que la limite de fraîcheur est dite périmée. Une reconnexion
  // reçoit l'état et la révision actuels avec son premier document.
  async function checkHeartbeatAgesAndReconnection() {
    await ensureStopped();
    await showTab('dashboard');
    check(await waitFor(() => /En direct/.test($('#link-text').textContent), 8000), 'la page n’est pas en direct');
    await fetch('/mock/stats?reset=1');
    await sleep(7000);
    const reads = (await (await fetch('/mock/stats')).json()).status_reads;
    check(reads <= 1, `${reads} lectures complètes de l’état en 7 s : le battement déclenche des lectures`);

    // Plus rien n'arrive : ni battement, ni document, ni réponse HTTP.
    const age0 = window.hydroAges().shown;
    await fetch('/mock/silence?s=14', { method: 'POST' });
    await sleep(2500);
    const age1 = window.hydroAges().shown;
    check(age0 !== null && age1 !== null && age1 - age0 >= 1500,
          `l’âge affiché n’avance pas sans message : ${age0} → ${age1} ms`);
    check(await waitFor(() => /Mesure périmée|Nœud injoignable/.test($('#phec-chip').textContent), 6000),
          'une mesure plus vieille que la limite n’est pas dite périmée');
    check($('#reading-ph').classList.contains('unavailable'), 'le pH périmé reste présenté comme une mesure valide');
    check($('#mini-temp').classList.contains('unavailable'), 'la température périmée reste présentée comme valide');
    check(await waitFor(() => /Lien perdu/.test($('#link-text').textContent), 9000), 'la perte du nœud n’est pas annoncée');
    check(/Nœud injoignable/.test($('#phec-chip').textContent), 'la pastille du capteur ne dit pas que le nœud est injoignable');
    check(await waitFor(() => /En direct/.test($('#link-text').textContent) &&
                              !$('#reading-ph').classList.contains('unavailable'), 20000),
          'la page ne revient pas en direct après le silence');

    // Reconnexion après une coupure pendant laquelle l'état a changé.
    await fetch('/mock/stats?reset=1');
    await fetch('/mock/drop-ws', { method: 'POST' });
    const st = await nodeState();
    const loops = (st.control || {}).loops || {};
    await fetch('/api/control', { method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' },
      body: JSON.stringify({ request_id: 'rev-bump-' + Date.now(), target_boot_id: st.node.boot_id, action: 'set_loops',
                             ec: !!(loops.ec || {}).enabled, ph: !!(loops.ph || {}).enabled,
                             expected_control_revision: (st.control || {}).control_revision }) });
    const want = await controlRevision();
    check(await waitFor(() => window.hydroLiveRevision() === want, 6000),
          `après reconnexion la page tient la révision ${window.hydroLiveRevision()} au lieu de ${want}`);
    const stats = await (await fetch('/mock/stats')).json();
    check(stats.ws_clients >= 1, 'la page ne s’est pas reconnectée');
    check(stats.status_reads <= 2, `${stats.status_reads} lectures complètes pendant la reconnexion`);
  }

  // =========================================================================
  //  Premier démarrage après la version 2.1
  // =========================================================================
  // Rien n'est inventé. Une dose de pH absolue sans volume de réservoir reste
  // une référence, et la saisie de l'opérateur la remplace ; une programmation
  // de circulation retirée attend un choix explicite, et OFF en est un.
  async function checkMigrationNotices() {
    await ensureStopped();
    const boot = (await nodeState()).node.boot_id;
    await fetch('/mock/migrated', { method: 'POST' });
    check(await waitFor(async () => (await nodeState()).node.boot_id !== boot, 4000), 'le redémarrage simulé n’a pas eu lieu');
    await showTab('reservoir');
    // Une ligne sur la page, le détail dans une fenêtre.
    const shown = await waitFor(() => !$('#card-migration').hidden && /point/.test($('#migration-summary').textContent), 10000);
    check(shown, 'la reprise de configuration n’est pas annoncée');
    const readDetails = async () => {
      await closeAnyWindow();
      await showTab('reservoir');
      $('#btn-migration').click();
      await waitFor(() => $('#dlg-overlay').open && !!$('#migration-body'), 2000);
      const text = $('#migration-body') ? $('#migration-body').innerText : '';
      await closeAnyWindow();
      return text;
    };
    if (shown) {
      check($('#card-migration').getBoundingClientRect().height <= 70, 'la reprise occupe plus d’une ligne sur la page');
      const text = await readDetails();
      check(/2,000 mL par correction/.test(text) && /saisissez la dose par litre/.test(text),
            'l’ancienne dose de pH n’est pas présentée comme à ressaisir');
      check(/Boucle de contrôle/.test(text), 'la reprise ne dit pas où saisir la dose par litre');
      check(/Volume du réservoir inconnu/.test(text), 'un volume de réservoir inconnu n’est pas dit');
      check(!/converti en/.test(text), 'une conversion est annoncée sans volume');
      check(/06:00 → 22:00/.test(text), 'l’ancienne programmation de circulation n’est pas citée');
      check(/session en cours a été terminée|Aucune session/.test(text), 'le sort de la session n’est pas dit');
      // Circulation : aucun des deux boutons ne paraît choisi.
      check(!$('#circulation-legacy').hidden, 'la carte Circulation ne demande pas de choix');
      check(!$('#circulation-actions .circ-off').classList.contains('active-toggle') &&
            !$('#circulation-actions .circ-on').classList.contains('active-toggle'), 'un choix de circulation paraît déjà fait');

      // La mise en service : un compte, le premier point, la liste paginée,
      // et chaque « Régler » mène au bon onglet et au bon champ.
      await checkReadinessList();

      // pH− : l'ancienne valeur en référence dans Correction pH, le champ vide.
      check(await openLoop('ph'), 'la Boucle de contrôle ne s’ouvre pas');
      if (panelOpen()) {
        const sec = $('#psec-ph');
        check(/Version précédente/.test(sec.innerText) && /2,000 mL par correction/.test(sec.innerText),
              'l’ancienne dose pH− n’est pas montrée dans Correction pH');
        check($('#loop-ph-down').value === '', 'l’ancienne dose a été recopiée dans le champ par litre : ' + $('#loop-ph-down').value);
        setField('#loop-ph-down', '0,05');
        $('#panel-save').click();
        check(await waitFor(() => !panelOpen(), 3000), 'la dose par litre n’a pas été enregistrée : ' + $('#panel-err').textContent);
        await sleep(400);
        const cfg = await (await fetch('/api/config')).json();
        check(cfg.objects.installation.legacy_ph_down_ml_per_correction === null, 'la saisie n’a pas remplacé l’ancienne valeur');
        check(cfg.objects.installation.legacy_ph_up_ml_per_correction === 2, 'la référence pH+ a disparu sans saisie');
      }
      await closeAnyWindow();
      // OFF est un choix : il efface l'ancienne programmation.
      await showTab('reservoir');
      $('#circulation-actions .circ-off').click();
      check(await waitFor(() => $('#circulation-legacy').hidden, 6000), 'choisir OFF n’a pas réglé la circulation');
    }
    // Avec le volume de la session active : conversion exacte, annoncée comme telle.
    const boot2 = (await nodeState()).node.boot_id;
    await fetch('/mock/migrated?volume=40', { method: 'POST' });
    await waitFor(async () => (await nodeState()).node.boot_id !== boot2, 4000);
    await showTab('reservoir');
    await waitFor(() => !$('#card-migration').hidden, 10000);
    await sleep(300);
    const text2 = await readDetails();
    check(/converti en 0,050 mL\/L/.test(text2), 'la conversion avec le volume de la session n’est pas annoncée');
    check(/Volume du réservoir repris de la session active : 40,0 L/.test(text2), 'le volume repris de la session n’est pas dit');
    // Remise en état : configuration d'origine, puis un démarrage normal.
    await fetch('/mock/migrated?clear=1', { method: 'POST' });
    const boot3 = (await nodeState()).node.boot_id;
    await fetch('/mock/restart', { method: 'POST' });
    await waitFor(async () => (await nodeState()).node.boot_id !== boot3, 4000);
    check(await waitFor(() => $('#card-migration').hidden, 10000), 'la reprise reste annoncée après un démarrage normal');
    await showTab('dashboard');
    await sensorReadyForStart();
  }

  // =========================================================================
  //  Impulsions d'injection sur le graphique
  // =========================================================================
  async function checkInjectionPulses() {
    await showTab('dashboard');
    check(typeof window.hydroPulses === 'function', 'la page n’expose pas ses impulsions');
    if (typeof window.hydroPulses !== 'function') return;
    const before = window.hydroPulses().length;
    const seq0 = (await nodeState()).recent_event_seq | 0;

    // Un événement A:B complet : A, l'attente, puis B.
    await fetch('/mock/pair?a_ms=1400&wait_ms=5000&b_ms=900', { method: 'POST' });
    const got = await waitFor(() => window.hydroPulses().length >= before + 2, 20000);
    check(got, 'les deux impulsions d’un événement A:B n’apparaissent pas');
    if (!got) return;
    // B apparaît dès son début. Elle est finie quand le nœud a publié sa fin ;
    // la page doit alors la fermer au document suivant.
    const endedOnNode = await waitFor(async () => ((await nodeState()).recent_events || [])
      .some((e) => e.type === 'action_ended' && e.subject === 'pump-2' && e.seq > seq0), 8000);
    check(endedOnNode, 'le nœud n’a pas publié la fin de B');
    await sleep(((((await nodeState()).live) || {}).period_ms || 2000) + 800);
    const list = window.hydroPulses();
    const a = list.filter((p) => p.pump === 'pump-1').pop();
    const b = list.filter((p) => p.pump === 'pump-2').pop();
    check(!!a && !!b, 'A et B ne sont pas tracées séparément');
    if (a && b) {
      const ms = (p) => Math.round((p.to - p.from) * 1000);
      check(Math.abs(ms(a) - 1400) <= 300, 'A dure ' + ms(a) + ' ms au lieu de 1400 ms');
      check(Math.abs(ms(b) - 900) <= 300, 'B dure ' + ms(b) + ' ms au lieu de 900 ms');
      // Une attente SÉPARE les deux : rien ne les relie.
      check(b.from - a.to > 2, 'A et B se touchent : ' + Math.round((b.from - a.to) * 1000) + ' ms entre elles');
      check(!a.open && !b.open, 'une impulsion terminée est encore présentée comme ouverte');
    }

    // Une impulsion plus courte que la période de poussée garde sa vraie durée.
    // On identifie la NOUVELLE marque : la liste est bornée, donc sa longueur
    // ne dit rien une fois la capacité atteinte.
    const known = new Set(window.hydroPulses().map((x) => x.id));
    const pr = await fetch('/mock/pulse?pump=pump-4&ms=300&kind=ph_correction', { method: 'POST' });
    check(pr.ok, 'l’impulsion courte a été refusée : HTTP ' + pr.status);
    const fresh = () => window.hydroPulses().filter((x) => x.pump === 'pump-4' && !known.has(x.id));
    const shortGot = await waitFor(() => fresh().length > 0, 15000);
    check(shortGot, 'une injection plus courte que la télémétrie a été manquée');
    if (shortGot) {
      const p4 = fresh().pop();
      const ms = Math.round((p4.to - p4.from) * 1000);
      check(Math.abs(ms - 300) <= 250, 'l’impulsion courte dure ' + ms + ' ms au lieu de 300 ms');
      check(!p4.open, 'l’impulsion courte reste présentée comme ouverte');
    }

    // Chaque impulsion a un début, une fin et une pompe : aucune ligne de base
    // continue ne peut sortir de là.
    for (const p of window.hydroPulses()) {
      check(/^pump-[1-4]$/.test(p.pump), 'une impulsion sans pompe identifiée : ' + p.pump);
      check(p.to >= p.from, 'une impulsion se termine avant de commencer');
      check(p.open || (p.to - p.from) < 600, 'une impulsion terminée dure ' + Math.round(p.to - p.from) + ' s');
    }
    const ids = window.hydroPulses().map((p) => p.id);
    check(new Set(ids).size === ids.length, 'des impulsions sont dupliquées');
  }

  // =========================================================================
  //  Révision d’interface 2 : fenêtre unique, Boucle de contrôle, mise en
  //  service compacte, circulation pleine largeur, onglet actif unique
  // =========================================================================
  async function checkLoopPanel() {
    await ensureStopped();
    const st0 = await nodeState();
    const cfg0 = (await (await fetch('/api/config')).json()).config_revision;
    check(await openLoop(), '« Boucle de contrôle » n’ouvre pas sa fenêtre');
    if (!panelOpen()) return;
    const tabs = $$('#panel-tabs button').map((b) => b.textContent);
    check(JSON.stringify(tabs) === JSON.stringify(['Nutriments A+B', 'Correction pH', 'Sécurité', 'Aide']), `onglets : ${tabs.join(', ')}`);
    const ec = await panelTab('ec');
    for (const w of ['Dose A+B par litre', 'Temps de mélange', 'Durée sous le seuil']) check(ec.innerText.includes(w), `« ${w} » manque à Nutriments A+B`);
    const ctx = ($('#loop-ec-ctx') || {}).innerText || '';
    check(/Recette/.test(ctx) && /Phase/.test(ctx) && /Solution/.test(ctx), 'le contexte recette · phase · ratio · volume manque');
    check(/mL de A\+B/.test(($('#loop-ec-preview') || {}).textContent || ''), 'l’aperçu de la dose A+B manque');
    const ph = await panelTab('ph');
    for (const w of ['Dose pH+ par litre', 'Dose pH− par litre', 'Durée hors plage', 'Temps de mélange', 'Corrections par 24 h']) {
      check(ph.innerText.includes(w), `« ${w} » manque à Correction pH`);
    }
    const saf = await panelTab('safety');
    check(!!$('#loop-circ') && /Exiger la circulation/.test(saf.innerText), 'l’exigence de circulation manque à Sécurité');
    check(/Circulation/.test(($('#loop-safety-state') || {}).innerText || '') && /Boucle pH/.test($('#loop-safety-state').innerText),
          'l’état des protections n’est pas montré');
    // Une saisie survit aux onglets et aux trames ; rien ne s'enregistre seul.
    await panelTab('ec');
    setField('#loop-ec-wait', '7');
    await panelTab('ph');
    await panelTab('ec');
    await sleep(2600);
    check($('#loop-ec-wait').value === '7', 'une saisie a été perdue ou réécrite par une trame');
    await closePanelDiscarding();
    check(!panelOpen(), 'Annuler n’a pas fermé la fenêtre');
    // L'engrenage de la circulation mène à Sécurité, sur l'interrupteur.
    await showTab('reservoir');
    $('#btn-circ-settings').click();
    check(await waitFor(panelOpen, 2000), 'l’engrenage de la circulation n’ouvre rien');
    await sleep(150);   // le focus initial est posé après l'ouverture
    check($('#ptab-safety') && $('#ptab-safety').classList.contains('active') && document.activeElement === $('#loop-circ'),
          'l’engrenage de la circulation n’ouvre pas Sécurité sur son interrupteur');
    await closePanelDiscarding();
    const st1 = await nodeState();
    check(!st1.manual_dose, 'ouvrir la Boucle de contrôle a lancé une pompe');
    check((await (await fetch('/api/config')).json()).config_revision === cfg0, 'ouvrir et parcourir la fenêtre a enregistré quelque chose');
    const loops = (s) => JSON.stringify(Object.entries(((s.control || {}).loops) || {}).map(([k, v]) => k + ':' + !!v.enabled));
    check(loops(st1) === loops(st0), 'ouvrir la Boucle de contrôle a changé une boucle');
  }

  async function checkConfigWindows() {
    await ensureStopped();
    await sweepAllWindows();
  }

  async function checkCirculationSpansBothTanks() {
    await closeAnyWindow();
    await showTab('reservoir');
    await waitFor(() => $$('#tank-cards .tank-card').length === 2, 3000);
    await checkCirculationGeometry();
    const order = $$('#tank-cards > *').map((e) => e.id);
    check(JSON.stringify(order) === JSON.stringify(['tank-solution', 'tank-reserve', 'card-circulation']), `ordre de la grille : ${order.join(', ')}`);
  }

  // La mise en service : un compte vrai, le premier point, et une liste
  // paginée dont chaque action mène au bon onglet et au bon champ.
  async function checkReadinessList() {
    await closeAnyWindow();
    await showTab('nutrients');
    const rd = $('#readiness');
    check(await waitFor(() => /à compléter/.test(rd.innerText), 5000), 'aucun point à compléter n’est annoncé');
    const firstAction = $$('#readiness button').find((b) => b.id !== 'btn-readiness');
    check(!!firstAction, 'le premier point n’a pas son action sur la ligne');
    const all = $('#btn-readiness');
    check(!!all, 'aucun « Tout revoir » quand plusieurs points manquent');
    if (!all) return;
    const total = +((/\((\d+)/.exec(all.textContent) || [])[1] || 0);
    all.click();
    check(await waitFor(panelOpen, 2000), '« Tout revoir » n’ouvre pas la liste');
    const items = $$('#panel-body .ready-list li');
    check(items.length === Math.min(6, total), `${items.length} points affichés pour ${total} annoncés (six par page)`);
    const pagerShown = !!$('#panel-body .pager:not(.empty)');
    check(pagerShown === (total > 6), total > 6 ? 'une longue liste n’est pas paginée' : 'une pagination apparaît pour une page');
    // Une dose pH manquante (pH+ ou pH−, selon les flacons reliés à ce moment).
    const row = items.find((li) => /Dose pH[+−] par litre/.test(li.innerText));
    check(!!row, 'aucune dose pH manquante n’est listée');
    if (row) {
      const field = /pH\+/.test(row.innerText) ? '#loop-ph-up' : '#loop-ph-down';
      $('button', row).click();
      await waitFor(() => panelOpen() && /Boucle de contrôle/.test($('#panel-title').textContent), 2000);
      await sleep(150);
      check(/Boucle de contrôle/.test($('#panel-title').textContent) && $('#ptab-ph').classList.contains('active') &&
            document.activeElement === $(field), 'Régler n’ouvre pas Correction pH sur la dose manquante');
      check($$('dialog[open]').length === 1, 'Régler empile une fenêtre sur la liste');
    }
    await closeAnyWindow();
  }

  // Un seul onglet principal paraît actif ; le survol et le focus ne lui
  // ressemblent pas.
  async function checkSingleActiveNavTab() {
    await closeAnyWindow();
    const buttons = $$('#tabs button');
    for (const name of ['dashboard', 'nutrients', 'reservoir', 'connectivity']) {
      await showTab(name);
      const active = buttons.filter((b) => b.classList.contains('active'));
      check(active.length === 1 && active[0].dataset.tab === name, `« ${name} » : ${active.map((b) => b.dataset.tab).join(', ')} paraissent actifs`);
      for (const b of buttons) {
        if (b.classList.contains('active')) continue;
        const cs = getComputedStyle(b);
        check(parseInt(cs.fontWeight, 10) < 600 && /rgba\(0, 0, 0, 0\)|transparent/.test(cs.borderBottomColor),
              `l’onglet « ${b.dataset.tab} » ressemble à l’onglet actif`);
      }
    }
    // Un onglet qui a le focus (après un clic sur un autre) ne paraît pas actif.
    const other = buttons.find((b) => !b.classList.contains('active'));
    other.focus();
    const cs = getComputedStyle(other);
    check(/rgba\(0, 0, 0, 0\)|transparent/.test(cs.borderBottomColor), 'le focus donne l’apparence de l’onglet actif');
    other.blur();
  }



  // =========================================================================
  //  Identité de la machine (21-nov)
  // =========================================================================
  // Écrit la configuration réseau comme la page, pour remettre un état connu.
  async function postNetwork(values) {
    const st = await nodeState();
    const cfg = await (await fetch('/api/config')).json();
    return fetch('/api/config', { method: 'POST', headers: { 'Content-Type': 'application/json', 'X-Hydro-Request': '1' },
      body: JSON.stringify({ request_id: 'id-' + Date.now() + Math.random(), target_boot_id: st.node.boot_id, object: 'network',
        expected_revision: cfg.objects.network.revision, values }) });
  }

  async function checkMachineIdentity() {
    await ensureStopped();
    await postNetwork({ machine_name: null, location: '' });
    // Écrit hors de la page : elle relit la configuration d'elle-même (aucune
    // fenêtre n'est ouverte) ; le nom par défaut revient au bandeau.
    await sleep(2600);
    const st = await nodeState();
    const n = st.node || {};
    check(/^lt-[0-9a-f]{12}$/.test(n.device_id || '') && n.device_id === n.node_id, `identifiant matériel : ${n.device_id}`);
    check(n.short_id === n.device_id.slice(-6), 'l’identifiant court n’est pas la fin de l’identifiant complet');
    await waitFor(() => $('#node-name').textContent === n.machine_name, 4000);
    check($('#node-name').textContent === n.machine_name, `le bandeau dit « ${$('#node-name').textContent} » au lieu de « ${n.machine_name} »`);
    check(!n.machine_name_set && n.machine_name === 'Hydro-node ' + n.short_id, `nom par défaut : « ${n.machine_name} »`);
    check(!/hydro-node$/i.test($('#node-name').textContent) || n.machine_name_set, 'le bandeau montre encore le nom réseau générique');
    const badge = $('#node-id-badge');
    check(visible(badge) && badge.textContent === n.short_id && badge.title.includes(n.device_id), 'le badge de l’identifiant court manque ou ne porte pas l’identifiant complet');
    await showTab('nutrients');
    check(document.title === n.machine_name + ' — Nutriments', `titre de l’onglet : « ${document.title} »`);
    // Le badge ouvre Système › Identité ; la machine est nommée dans la fenêtre.
    badge.click();
    check(await waitFor(() => panelOpen() && $('#ptab-id') && $('#ptab-id').classList.contains('active'), 2000), 'le badge n’ouvre pas Identité');
    if (!panelOpen()) return;
    check($('#panel-machine').textContent.includes(n.machine_name), 'la fenêtre ne nomme pas la machine visée');
    const facts = $('#id-facts').innerText;
    check(facts.includes(n.device_id) && facts.includes(n.build_id) && /Adresse MAC/.test(facts), 'l’identifiant, le micrologiciel ou la MAC manquent');
    check(!!$('#btn-copy-identity'), 'aucune copie des détails');
    // Refus sur place : trop long, nom réseau invalide.
    setField('#id-name', 'Un nom de machine bien trop long pour le bandeau');
    $('#panel-save').click();
    await sleep(300);
    check(panelOpen() && /32 octets/.test($('#panel-err').textContent) && document.activeElement === $('#id-name'), 'un nom trop long n’est pas refusé sur place');
    setField('#id-name', 'Hydro-node 2');
    setField('#id-hostname', 'Hydro Node');
    $('#panel-save').click();
    await sleep(300);
    check(panelOpen() && /Nom réseau/.test($('#panel-err').textContent) && document.activeElement === $('#id-hostname'), 'un nom réseau invalide n’est pas refusé sur place');
    setField('#id-hostname', st.network.hostname || n.hostname);
    // Renommer : le bandeau, le titre et l'API changent ; l'identifiant, le
    // démarrage et le nom réseau, non.
    const cfg0 = (await (await fetch('/api/config')).json()).config_revision;
    $('#panel-save').click();
    check(await waitFor(() => !panelOpen(), 3000), `le nom n’a pas été enregistré : ${$('#panel-err').textContent}`);
    check(await waitFor(() => $('#node-name').textContent === 'Hydro-node 2', 4000), 'le bandeau ne montre pas le nouveau nom');
    check(document.title === 'Hydro-node 2 — Nutriments', `titre après renommage : « ${document.title} »`);
    const st2 = await nodeState();
    check(st2.node.device_id === n.device_id, 'renommer a changé l’identifiant matériel');
    check(st2.node.boot_id === n.boot_id, 'renommer a redémarré le nœud');
    check(st2.node.machine_name === 'Hydro-node 2' && st2.node.machine_name_set, 'l’API ne publie pas le nouveau nom');
    check(st2.network.hostname === st.network.hostname, 'renommer a changé le nom réseau');
    check((await (await fetch('/api/config')).json()).config_revision > cfg0, 'le nom n’a pas été enregistré dans la configuration');
    // Le nom réseau ne se règle plus dans Réseau › Avancé.
    await showTab('connectivity');
    $('#conn-net .cog-btn').click();
    await waitFor(panelOpen, 2000);
    const adv = await panelTab('adv');
    check(!$('#net-hostname') && /Identité/.test(adv.innerText), 'le nom réseau se règle encore à deux endroits');
    await closePanelDiscarding();
    check(/Hydro-node 2/.test($('#conn-sys').innerText), 'la carte Système ne nomme pas la machine');
    await postNetwork({ machine_name: null, location: '' });
  }

  // Une AUTRE machine répond à la même adresse : fenêtres fermées sans
  // enregistrer, saisies effacées, graphique remis à zéro, alerte claire.
  async function checkAnotherMachineAnswers() {
    await ensureStopped();
    await showTab('nutrients');
    const before = (await nodeState()).node;
    const dose = $('#pump-cards input[id^="dose-"]');
    dose.value = '12';
    dose.dispatchEvent(new Event('input', { bubbles: true }));
    $('#btn-loop').click();
    await waitFor(panelOpen, 2000);
    setField('#loop-ec-dose', '0,9');
    const cfg0 = (await (await fetch('/api/config')).json()).config_revision;
    await fetch('/mock/identity?other=1', { method: 'POST' });
    const shown = await waitFor(() => !$('#alert-bar').hidden && /autre machine/i.test($('#alert-text').textContent), 9000);
    check(shown, 'aucune alerte quand une autre machine répond');
    const after = (await nodeState()).node;
    check(after.device_id !== before.device_id, 'le nœud simulé n’a pas changé d’identité : test non concluant');
    check(!$$('dialog').some((d) => d.open), 'une fenêtre de la machine précédente est restée ouverte');
    check($('#pump-cards input[id^="dose-"]').value === '', 'une dose saisie pour la machine précédente est restée');
    check($('#node-id-badge').textContent === after.short_id, 'le bandeau ne montre pas la nouvelle machine');
    check((await (await fetch('/api/config')).json()).config_revision === cfg0, 'un brouillon a été envoyé à la nouvelle machine');
    check(!((await nodeState()).manual_dose), 'une dose est partie vers la nouvelle machine');
    check($('#alert-action').textContent === 'Compris', 'l’alerte ne se ferme pas');
    $('#alert-action').click();
    check(await waitFor(() => $('#alert-bar').hidden || !/autre machine/i.test($('#alert-text').textContent), 2000), '« Compris » ne ferme pas l’alerte');
    await fetch('/mock/identity?other=0', { method: 'POST' });
    await waitFor(() => !$('#alert-bar').hidden && /autre machine/i.test($('#alert-text').textContent), 9000);
    if (/autre machine/i.test($('#alert-text').textContent)) $('#alert-action').click();
    await sleep(300);
  }

  async function run() {
    results.length = 0;
    await prepare();
    await test('surface retirée : mode manuel et GPIO17 absents', checkNoManualModeOrSpareOutput);
    await test('authentification web locale absente de la surface active', checkNoAuthUi);
    await test('aucune exportation de mesures', checkNoExport);
    await test('six onglets et redirections', checkSixTabsAndRedirects);
    await test('touches 1–6 et saisie numérique', checkTabKeysAndTyping);
    await test('tableau de bord : lectures, cibles, graphique, bouteilles', checkOverview);
    await test('axe du temps relatif et repères fixes', checkRelativeTimeAxisIsStationary);
    await test('Nutriments : mise en service compacte, quatre flacons, ⚙ Boucle de contrôle', checkNutrientCards);
    await test('Boucle de contrôle : trois onglets, rien ne s’enregistre ni ne tourne seul', checkLoopPanel);
    await test('fenêtres de configuration : une taille, aucun défilement', checkConfigWindows);
    await test('dose mesurée, arrêt et remplissage', checkMeasuredDoseAndRefill);
    await test('panneau large : trois sections, saisies conservées', checkBottleOverlay);
    await test('exemple A+B au volume réel et au ratio de la phase', checkSharedAbPreview);
    await test('étalonnage guidé sans débit préalable', checkGuidedCalibration);
    await test('flacon relié à aucune pompe : dit, proposé, relié', checkUnlinkedBottle);
    await test('impulsions et limites d’une pompe', checkPumpTiming);
    await test('éclairage : pile centrée, Forcer ON / Schedule / Forcer OFF', checkLights);
    await test('éclairage : relais branché ou non, par machine', checkLightWiring);
    await test('boucles choisies sur les cartes de lecture', checkLoopsAreChosenOnTheReadingCards);
    await test('réservoir : deux cuves indépendantes', checkTwoTanks);
    await test('réservoir : la circulation sous les deux cuves, même grille', checkCirculationSpansBothTanks);
    await test('réservoir : étalonnage par repères', checkTankCalibration);
    await test('réservoir : configurer une cuve', checkTankConfig);
    await test('éditeur de recette : phases, durée, ratio', checkRecipeEditor);
    await test('Capteur PHEC : quatre vues, aucune capture analogique', checkSensorTab);
    await test('opération capteur : idempotente, révision vérifiée', checkSensorOperationIsIdempotent);
    await test('défaut capteur : arrêt, verrou, acquittement', checkSensorFaultStopsAndLatches);
    await test('étalonnage : le dosage est exclu', checkCalibrationLocksDosing);
    await test('tableau de bord : température, TDS, salinité', checkDashboardExtraRow);
    await test('connectivité : quatre cartes en 2 × 2, Détails en cinq onglets', checkConnectivityHealth);
    await test('horloge : carte, fenêtre Heure · RTC · Aide', checkClockCard);
    await test('réinitialiser le Wi-Fi : séparé et confirmé', checkForgetWifi);
    await test('icône d’onglet MOSFET servie localement', checkFavicon);
    await test('contrat d’interface page/micrologiciel', checkUiContract);
    await test('aucune requête d’historique au nœud', checkNoHistoryRequests);
    await test('commandes et état de session dans le bandeau', checkSessionHeaderEverywhere);
    await test('temps écoulé : <1h, 1h, 1.5h, 1j, 2j', checkElapsedTimeFormat);
    await test('tout est servi par le nœud', checkEverythingIsServedLocally);
    await test('point d’accès : un état de marche', checkAccessPointIsANormalState);
    await test('choix du réseau sans redémarrage', checkNetworkChooser);
    await test('réseau ouvert choisi depuis un téléphone', checkOpenNetworkFromThePhone);
    await test('point d’accès : nom et mot de passe', checkAccessPointSettings);
    await test('horloge réglable depuis le navigateur', checkClockRecovery);
    await test('âge de session non résolu', checkUnresolvedSessionAge);
    await test('quantité actuelle : écrite, refusée, partagée', checkQuantityOverride);
    await test('même superposition depuis les deux onglets', checkSharedBottleOverlay);
    await test('Arrêter termine la session, Départ en lance une neuve', checkStopResetsAndDepartStartsFresh);
    await test('impulsions d’injection sur le graphique', checkInjectionPulses);
    await test('révision de contrôle : actuelle, périmée, absente', checkControlRevisionRules);
    await test('battement : aucune lecture par seconde, âge, reconnexion', checkHeartbeatAgesAndReconnection);
    await test('premier démarrage après la version 2.1', checkMigrationNotices);
    await test('onglet principal : un seul actif', checkSingleActiveNavTab);
    await test('identité : bandeau, titre, Identité, renommage sans redémarrage', checkMachineIdentity);
    await test('une autre machine répond : tout est abandonné, rien n’est renvoyé', checkAnotherMachineAnswers);
    await test('Départ et Arrêter sans confirmation', checkNoModalForRoutineActions);
    await test('EC sans constante K : la raison et le réglage', checkEcWithoutElectrodeProfile);
    await test('redémarrage pendant une session : continuer ou terminer', checkResumeAfterRestart);
    await test('doses interrompues : vérifier, registre plein débloqué', checkDoseReview);
    const failed = results.filter((r) => !r.ok);
    for (const r of results) {
      if (r.ok) console.log('ok   ' + r.name);
      else console.error('FAIL ' + r.name + '\n     ' + r.problems.join('\n     '));
    }
    console.log(`${results.length - failed.length}/${results.length} vérifications de navigateur passées`);
    return { passed: results.length - failed.length, failed: failed.length, results };
  }

  // La mise en page seule, à la taille de fenêtre courante : relancée à
  // chaque taille demandée (1920×1080, 1366×768, 768×1024, 390×844).
  async function layout() {
    results.length = 0;
    await test('mise en page à ' + window.innerWidth + '×' + window.innerHeight, checkLayoutAtThisSize);
    return { passed: results.filter((r) => r.ok).length, failed: results.filter((r) => !r.ok).length, results };
  }

  window.hydroChecks = { run, results, layout };
})();
