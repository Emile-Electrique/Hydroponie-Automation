/* chart.js — un seul graphique pH + EC, en temps relatif.
 *
 * AXE DU TEMPS FIXE. L'axe horizontal ne porte pas des heures absolues qui
 * défilent : il porte un temps RELATIF borné, de −portée à 0 seconde. « Live »
 * est toujours au bord droit, « t-1min », « t-2min »… restent aux mêmes
 * positions à l'écran, et ce sont les mesures qui se déplacent vers la gauche
 * en vieillissant. La position d'un point vient de son instant d'acquisition
 * réel moins l'instant courant, jamais de son rang dans le tampon.
 *
 * DEUX ÉCHELLES. pH à gauche (vert, trait plein), EC à droite (bleu, trait
 * plein, mS/cm). Les deux signaux ne sont jamais ramenés sur une même échelle
 * numérique.
 *
 * REPÈRES, sur fond noir. Les deux bornes de la plage pH sont des POINTILLÉS
 * verts, sans aucun remplissage entre elles : la mesure pH, en trait plein,
 * reste distincte de ses limites. La consigne EC de la phase active est un
 * TRAIT PLEIN violet foncé sur l'axe de droite -- une ligne continue, jamais
 * une aire remplie. Une boucle
 * désactivée n'affiche aucun repère mais conserve sa mesure. Un changement de
 * phase visible dans la fenêtre est un repère vertical discret, et la consigne
 * EC antérieure est conservée en marche d'escalier : la consigne du moment
 * n'est jamais appliquée rétroactivement.
 *
 * TROUS. Une interruption d'acquisition reste un trou : aucune ligne ne la
 * traverse et aucune mesure n'est inventée.
 *
 * AUTRES GRANDEURS. Température, TDS et salinité se choisissent à la place de
 * pH/EC, chacune sur sa propre échelle : jamais cinq échelles sans rapport sur
 * un même tracé. Les impulsions des pompes restent dessinées en bas.
 */
(function (root, factory) {
  const api = factory();
  if (typeof module === 'object' && module.exports) module.exports = api;
  else root.HydroChart = api;
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';

  const isNum = (v) => typeof v === 'number' && isFinite(v);
  const fx = (v, d) => (isNum(v) ? v.toFixed(d).replace('.', ',') : '—');
  const cssVar = (name, fallback) => {
    if (typeof getComputedStyle !== 'function') return fallback;
    const v = getComputedStyle(document.documentElement).getPropertyValue(name).trim();
    return v || fallback;
  };

  const SCOPES = [600, 1800, 3600];

  // Intervalle des étiquettes, choisi pour que rien ne se chevauche : au plus
  // un repère tous les 64 px environ.
  function tickStep(scopeS, widthPx) {
    // Des minutes entières seulement : « t-9min30s » serait du bruit. Sur un
    // écran étroit, l'intervalle s'allonge au lieu de laisser deux étiquettes
    // se chevaucher.
    const candidates = [60, 120, 300, 600, 900, 1800];
    const maxTicks = Math.max(2, Math.floor(widthPx / 80));
    for (const c of candidates) {
      if (scopeS / c <= maxTicks) return c;
    }
    return candidates[candidates.length - 1];
  }

  function relLabel(seconds) {
    if (seconds === 0) return 'Live';
    const s = Math.round(-seconds);
    if (s % 60 === 0) return 't-' + s / 60 + 'min';
    if (s < 60) return 't-' + s + 's';
    return 't-' + Math.floor(s / 60) + 'min' + (s % 60) + 's';
  }

  function create(opts) {
    const host = opts.host;
    const tip = opts.tip;
    let u = null;
    let scopeS = 600;                 // 10 minutes par défaut
    let metric = 'phec';              // pH/EC, ou une grandeur de surveillance
    const METRICS = {
      temperature_c: { label: 'Température', unit: '°C', dec: 1, color: ['--temp', '#f0b35a'], fallback: [15, 30], pad: 2 },
      tds_ppm: { label: 'TDS', unit: 'ppm', dec: 0, color: ['--tds', '#c49bf2'], fallback: [0, 1000], pad: 50 },
      salinity_ppm: { label: 'Salinité', unit: 'ppm', dec: 0, color: ['--sal', '#7fd1c7'], fallback: [0, 1300], pad: 50 },
    };
    let hovering = false;
    let lastWidth = 0;

    const session = () => opts.session();
    const loops = () => (opts.loops ? opts.loops() || {} : {});
    // pompe -> rôle : la couleur suit le rôle de la bouteille, pas son nom.
    const roles = () => (opts.roles ? opts.roles() || {} : {});

    // Bande d'annotation en bas de l'aire tracée. Hauteur fixe, sans axe ni
    // unité : ces marques disent QUAND une pompe a été commandée, pas combien.
    const PULSE_BAND = 16;
    const PULSE_H = 5;
    const ROLE_VARS = {
      nutrient_a: ['--bottle-a', '#F2B84B'],
      nutrient_b: ['--bottle-b', '#45D1D9'],
      ph_up: ['--bottle-ph-up', '#F09AD8'],
      ph_down: ['--bottle-ph-down', '#F47E67'],
    };
    const ROLE_ROW = { nutrient_a: 0, nutrient_b: 1, ph_up: 2, ph_down: 3 };

    // Plage verticale : la bande active est toujours incluse pour qu'une
    // mesure soit lue dans son contexte, sans jamais s'effondrer sur une
    // fenêtre vide.
    function rangeFor(key, fallbackLow, fallbackHigh, pad) {
      return (plot, min, max) => {
        const l = loops()[key];
        const useBand = l && l.enabled && isNum(l.band_low) && isNum(l.band_high);
        let lo = isNum(min) ? min : fallbackLow;
        let hi = isNum(max) ? max : fallbackHigh;
        if (useBand) {
          lo = Math.min(lo, l.band_low);
          hi = Math.max(hi, l.band_high);
        }
        if (l && l.enabled && isNum(l.target)) {
          lo = Math.min(lo, l.target);
          hi = Math.max(hi, l.target);
        }
        if (!(hi > lo)) { lo = fallbackLow; hi = fallbackHigh; }
        if (hi - lo < pad) { const mid = (lo + hi) / 2; lo = mid - pad / 2; hi = mid + pad / 2; }
        // Une marge visible au-dessus et au-dessous : une mesure loin de sa
        // bande (pH 8,6 pour une bande 5,6–6,0) ne doit pas longer le bord.
        const margin = (hi - lo) * 0.12;
        return [lo - margin, hi + margin];
      };
    }

    // Le fond de l’aire tracée, peint avant la grille et les courbes.
    function drawPlotBackground(plot) {
      const { left, top, width, height } = plot.bbox;
      const ctx = plot.ctx;
      ctx.save();
      ctx.fillStyle = cssVar('--plot-bg', '#000000');
      ctx.fillRect(left, top, width, height);
      ctx.restore();
    }

    // Bornes pH en pointillé et consigne EC en trait plein, chacune sur son axe.
    function drawOverlays(plot) {
      if (metric !== 'phec') return;
      const ctx = plot.ctx;
      const { left, top, width, height } = plot.bbox;
      const l = loops();
      ctx.save();
      ctx.beginPath();
      ctx.rect(left, top, width, height);
      ctx.clip();

      const ph = l.ph;
      if (ph && ph.enabled && isNum(ph.band_low) && isNum(ph.band_high) && plot.scales.ph) {
        const s = plot.scales.ph;
        const a = Math.max(ph.band_low, s.min);
        const b = Math.min(ph.band_high, s.max);
        if (b > a) {
          // Deux limites, rien entre elles : un aplat masquerait la mesure et
          // suggèrerait une zone « remplie » qui n’a pas de sens ici.
          ctx.strokeStyle = cssVar('--ph', '#5fd37c');
          ctx.lineWidth = 1;
          ctx.setLineDash([3, 4]);
          for (const v of [b, a]) {
            const y = Math.round(plot.valToPos(v, 'ph', true)) + 0.5;
            ctx.beginPath();
            ctx.moveTo(left, y);
            ctx.lineTo(left + width, y);
            ctx.stroke();
          }
          ctx.setLineDash([]);
        }
      }

      const ec = l.ec;
      if (ec && ec.enabled && plot.scales.ec) {
        // Consigne historique en marche d'escalier : chaque segment garde la
        // consigne qui était réellement en vigueur.
        const steps = session().targetSteps ? session().targetSteps() : [];
        const now = session().nowS();
        const drawSeg = (fromRel, toRel, value) => {
          if (!isNum(value)) return;
          const y = Math.round(plot.valToPos(value, 'ec', true)) + 0.5;
          const x1 = plot.valToPos(Math.max(fromRel, -scopeS), 'x', true);
          const x2 = plot.valToPos(Math.min(toRel, 0), 'x', true);
          if (!(x2 > x1)) return;
          ctx.beginPath();
          ctx.moveTo(x1, y);
          ctx.lineTo(x2, y);
          ctx.stroke();
        };
        ctx.strokeStyle = cssVar('--ec-target', '#8b5cf6');
        ctx.lineWidth = 2;
        if (steps.length === 0) {
          drawSeg(-scopeS, 0, ec.target);
        } else {
          for (let i = 0; i < steps.length; ++i) {
            const from = steps[i].atS - now;
            const to = i + 1 < steps.length ? steps[i + 1].atS - now : 0;
            drawSeg(from, to, steps[i].target);
          }
          const first = steps[0].atS - now;
          if (first > -scopeS && isNum(steps[0].previous)) drawSeg(-scopeS, first, steps[0].previous);
        }

        // Repère vertical de changement de phase, avec son libellé.
        ctx.strokeStyle = cssVar('--text-faint', '#7d8b9c');
        ctx.fillStyle = cssVar('--text-faint', '#7d8b9c');
        ctx.font = '10px system-ui, sans-serif';
        ctx.lineWidth = 1;
        for (const s of steps) {
          const rel = s.atS - now;
          if (rel < -scopeS || rel > 0) continue;
          const x = Math.round(plot.valToPos(rel, 'x', true)) + 0.5;
          ctx.setLineDash([2, 3]);
          ctx.beginPath();
          ctx.moveTo(x, top);
          ctx.lineTo(x, top + height);
          ctx.stroke();
          ctx.setLineDash([]);
          ctx.fillText('Phase ' + (s.index + 1), x + 3, top + 11);
        }
      }
      ctx.restore();
    }

    // Chaque impulsion est dessinée sur son SEUL intervalle ON. Rien ne relie
    // deux impulsions : pas de ligne de base colorée qui traverserait le
    // graphique, et pas de trait en travers de l'attente entre A et B.
    function drawPulses(plot) {
      const hist = session();
      if (!hist || typeof hist.pulses !== 'function') return;
      const list = hist.pulses();
      if (!list.length) return;
      const now = hist.nowS();
      const map = roles();
      const ctx = plot.ctx;
      const { left, top, width, height } = plot.bbox;
      const base = top + height - 3;
      ctx.save();
      ctx.beginPath();
      ctx.rect(left, top, width, height);
      ctx.clip();
      for (const p of list) {
        const role = map[p.pump] || null;
        const fromRel = p.from - now;
        const toRel = p.to - now;
        // Hors de la fenêtre affichée : la marque est conservée en mémoire,
        // simplement pas dessinée. Elle réapparaît si on élargit la portée.
        if (toRel < -scopeS || fromRel > 0) continue;
        const a = plot.valToPos(Math.max(fromRel, -scopeS), 'x', true);
        const b = plot.valToPos(Math.min(toRel, 0), 'x', true);
        // Une impulsion plus étroite qu'un pixel garde sa position réelle et
        // reçoit une marque minimale : sa durée enregistrée n'est pas changée.
        const x = Math.round(a);
        const w = Math.max(2, Math.round(b - a));
        const row = role && ROLE_ROW[role] !== undefined ? ROLE_ROW[role] : 0;
        const y = base - PULSE_BAND + 2 + row * ((PULSE_BAND - PULSE_H) / 3);
        const v = ROLE_VARS[role] || ['--text-faint', '#7d8b9c'];
        ctx.fillStyle = cssVar(v[0], v[1]);
        ctx.globalAlpha = p.open ? 0.75 : 1;
        ctx.fillRect(x, y, w, PULSE_H);
        ctx.globalAlpha = 1;
      }
      ctx.restore();
    }

    function axisColor() { return cssVar('--text-faint', '#7d8b9c'); }
    function gridColor() { return cssVar('--line-soft', '#222a35'); }

    function simpleRange(m) {
      return (plot, min, max) => {
        let lo = isNum(min) ? min : m.fallback[0];
        let hi = isNum(max) ? max : m.fallback[1];
        if (hi - lo < m.pad) { const mid = (lo + hi) / 2; lo = mid - m.pad / 2; hi = mid + m.pad / 2; }
        const margin = (hi - lo) * 0.08;
        return [lo - margin, hi + margin];
      };
    }

    function buildMetric(width, height) {
      const m = METRICS[metric];
      const color = cssVar(m.color[0], m.color[1]);
      const dim = cssVar('--text-faint', '#7d8b9c');
      const o = {
        width, height,
        padding: [10, 8, 4, 6],
        cursor: { drag: { x: false, y: false }, focus: { prox: 24 } },
        legend: { show: false },
        scales: {
          x: { time: false, auto: false, range: () => [-scopeS, 0] },
          m: { auto: true, range: simpleRange(m) },
        },
        axes: [
          {
            stroke: dim, grid: { stroke: gridColor(), width: 1 }, ticks: { stroke: gridColor() },
            font: '11px system-ui, sans-serif',
            splits: (plot) => {
              const step = tickStep(scopeS, plot.bbox.width / devicePixelRatio);
              const out = [];
              for (let t = 0; t >= -scopeS; t -= step) out.push(t);
              return out.reverse();
            },
            values: (plot, splits) => splits.map(relLabel),
          },
          {
            scale: 'm', stroke: color, grid: { stroke: gridColor(), width: 1 },
            font: '11px system-ui, sans-serif',
            values: (plot, splits) => splits.map((v) => fx(v, m.dec)),
          },
        ],
        series: [{}, { scale: 'm', stroke: color, width: 2, spanGaps: false, points: { show: false } }],
        hooks: { drawClear: [drawPlotBackground], draw: [drawPulses], setCursor: [showTip] },
      };
      u = new uPlot(o, [[], []], host);
    }

    function build() {
      if (!host || typeof uPlot !== 'function') return;
      const width = Math.max(240, host.clientWidth);
      const height = Math.max(150, host.clientHeight);
      lastWidth = width;
      if (metric !== 'phec') return buildMetric(width, height);
      const phColor = cssVar('--ph', '#5fd37c');
      const ecColor = cssVar('--ec', '#6fb6f2');
      const dim = cssVar('--text-faint', '#7d8b9c');

      const o = {
        width, height,
        padding: [10, 8, 4, 6],
        cursor: {
          drag: { x: false, y: false },
          focus: { prox: 24 },
        },
        legend: { show: false },
        scales: {
          // Plage relative fixe : les étiquettes ne dérivent jamais.
          x: { time: false, auto: false, range: () => [-scopeS, 0] },
          ph: { auto: true, range: rangeFor('ph', 5, 7, 0.4) },
          ec: { auto: true, range: rangeFor('ec', 0.5, 2.5, 0.3) },
        },
        axes: [
          {
            stroke: dim, grid: { stroke: gridColor(), width: 1 }, ticks: { stroke: gridColor() },
            font: '11px system-ui, sans-serif',
            splits: (plot) => {
              const step = tickStep(scopeS, plot.bbox.width / devicePixelRatio);
              const out = [];
              for (let t = 0; t >= -scopeS; t -= step) out.push(t);
              return out.reverse();
            },
            values: (plot, splits) => splits.map(relLabel),
          },
          {
            scale: 'ph', stroke: phColor, grid: { stroke: gridColor(), width: 1 },
            font: '11px system-ui, sans-serif',
            values: (plot, splits) => splits.map((v) => fx(v, 2)),
          },
          {
            scale: 'ec', side: 1, stroke: ecColor, grid: { show: false },
            font: '11px system-ui, sans-serif',
            values: (plot, splits) => splits.map((v) => fx(v, 2)),
          },
        ],
        series: [
          {},
          { scale: 'ph', stroke: phColor, width: 2, spanGaps: false, points: { show: false } },
          { scale: 'ec', stroke: ecColor, width: 2, spanGaps: false, points: { show: false } },
        ],
        hooks: {
          drawClear: [drawPlotBackground],
          draw: [drawOverlays, drawPulses],
          setCursor: [showTip],
        },
      };
      u = new uPlot(o, [[], [], []], host);
    }

    function showTip(plot) {
      if (!tip) return;
      const idx = plot.cursor.idx;
      if (!hovering || idx === null || idx === undefined) { tip.hidden = true; return; }
      const rel = plot.data[0][idx];
      if (!isNum(rel)) { tip.hidden = true; return; }
      const parts = [relLabel(Math.round(rel / 10) * 10)];
      if (metric !== 'phec') {
        const m = METRICS[metric];
        const v = plot.data[1][idx];
        if (isNum(v)) parts.push(m.label + ' ' + fx(v, m.dec) + ' ' + m.unit);
      } else {
        const ph = plot.data[1][idx];
        const ec = plot.data[2][idx];
        if (isNum(ph)) parts.push('pH ' + fx(ph, 2));
        if (isNum(ec)) parts.push('EC ' + fx(ec, 3) + ' mS/cm');
      }
      tip.textContent = parts.join(' · ');
      tip.hidden = false;
      const left = Math.min(plot.cursor.left + 14, plot.bbox.width / devicePixelRatio - 20);
      tip.style.left = Math.max(4, left) + 'px';
      tip.style.top = Math.max(4, plot.cursor.top - 26) + 'px';
    }

    function update() {
      if (!u) build();
      if (!u) return;
      const now = session().nowS();
      if (metric !== 'phec') {
        const ms = session().metric ? session().metric(metric) : { x: [], ok: [] };
        const xs = ms.x.map((v) => v - now);
        let first = 0;
        while (first < xs.length && xs[first] < -scopeS) ++first;
        if (first > 0) --first;
        u.setData([xs.slice(first), ms.ok.slice(first)]);
        return;
      }
      const s = session().series();
      // Position = instant d'acquisition − instant courant. Les mesures
      // vieillissent vers la gauche ; les repères ne bougent pas.
      const x = new Array(s.x.length);
      for (let i = 0; i < s.x.length; ++i) x[i] = s.x[i] - now;
      // Seule la fenêtre visible est envoyée au tracé, avec un point de marge
      // de chaque côté pour que les segments coupés restent continus.
      let from = 0;
      while (from < x.length && x[from] < -scopeS) ++from;
      if (from > 0) --from;
      const ph = new Array(x.length - from);
      const ec = new Array(x.length - from);
      for (let i = from; i < x.length; ++i) {
        ph[i - from] = s.phOk[i];
        ec[i - from] = s.ecOk[i];
      }
      u.setData([x.slice(from), ph, ec]);
    }

    function resize() {
      if (!u || !host) return;
      const width = Math.max(240, host.clientWidth);
      const height = Math.max(150, host.clientHeight);
      u.setSize({ width, height });
      lastWidth = width;
    }

    function setMetric(m) {
      const v = m === 'phec' || METRICS[m] ? m : 'phec';
      if (v === metric) return;
      metric = v;
      if (u) { u.destroy(); u = null; }
      build();
      update();
    }

    function setScope(s) {
      const v = SCOPES.indexOf(s) >= 0 ? s : 600;
      if (v === scopeS) return;
      scopeS = v;
      update();
    }

    if (host) {
      host.addEventListener('mouseenter', () => { hovering = true; });
      host.addEventListener('mouseleave', () => { hovering = false; if (tip) tip.hidden = true; });
    }

    build();
    return {
      update, resize, setScope, setMetric,
      scope: () => scopeS,
      metric: () => metric,
      destroy: () => { if (u) { u.destroy(); u = null; } },
    };
  }

  return { create, SCOPES, relLabel, tickStep };
});
