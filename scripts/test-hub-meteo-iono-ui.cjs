// SPDX-License-Identifier: AGPL-3.0-or-later
// Météo GNSS, surveillance de l'ionosphère (routes /api/v1/bases/{mp}/iono, /api/v1/meteo/kp et
// /api/v1/meteo/iono/settings propres au hub C) : section de la fiche d'une base (onglet Santé et qualité)
// et carte Système › Serveur › Météo GNSS. Éteint par défaut, formulaire pour l'administrateur seul, repli
// « Disponible avec le hub C » (404 du hub Rust), ROTI brut sans seuil, échelle G de la NOAA seule ; les
// corps envoyés par le formulaire sont vérifiés.
const fs = require('fs'), assert = require('assert'), path = require('path'), vm = require('vm');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');

const debut = source.indexOf('/* ----- Météo GNSS › ionosphère');
assert(debut >= 0, 'bloc ionosphère absent');
const fin = source.indexOf('/* ----- Serveur › Conservation : données des bases', debut);
assert(fin > debut, 'fin du bloc');
const bloc = source.slice(debut, fin);
assert(source.includes('<div data-pt="meteo"><section class="card" id="hs-iono"'), 'carte dans l’onglet Météo GNSS');
assert(/\['conservation', 'Conservation'\], \['meteo', 'Météo GNSS'\]\]\);/.test(source), 'onglet Météo GNSS');
assert(/loadVbsVigieSetting\(g\);\n\s*loadIonoSetting\(g\);/.test(source), 'carte chargée avec la page');
// Section de la fiche : onglet Santé et qualité, après l'historique QC, chargée par SANTE_EXTRA.
const sante = source.slice(source.indexOf("if (tab === 'sante')"), source.indexOf("} else if (tab === 'position')"));
assert(sante.includes('id="iono-sec"') && sante.indexOf('id="iono-sec"') > sante.indexOf('id="qc-charts"'), 'onglet Santé et qualité');
assert(/for \(const f of SANTE_EXTRA\) run\(f, mp, S\.drawerGen\);/.test(sante), 'sections chargées après l’affichage');
assert(/^const SANTE_EXTRA = \[\];$/m.test(source) && source.indexOf('const SANTE_EXTRA') < debut, 'liste déclarée avant le bloc');
assert.match(bloc, /SANTE_EXTRA\.push\(loadIono\);/);
assert.match(bloc, /éteint par défaut/);
// Aucun seuil inventé : seul le nombre de l'échelle G (donné par le serveur) choisit la couleur.
assert(!/roti\s*[<>]=?\s*\d|median\s*[<>]=?\s*\d|max\s*[<>]=?\s*\d|kp\s*[<>]=?\s*\d/i.test(bloc), 'aucun seuil inventé');

const esc = (v) => String(v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
class Raw { constructor(s) { this.s = s; } toString() { return this.s; } }
const conv = (v) => v instanceof Raw ? v.s : Array.isArray(v) ? v.map(conv).join('') : v == null || v === false ? '' : esc(v);
const html = (st, ...vals) => new Raw(st.reduce((a, s, i) => a + s + (i < vals.length ? conv(vals[i]) : ''), ''));
const raw = (s) => new Raw(String(s));
const attr = (c, t) => raw(c ? ' ' + t : '');
const badge = (t, tone = 'mut') => html`<span class="b b-${tone}">${t}</span>`;

function lancer(reponses, admin) {
  const boites = { '#hs-iono': { html: '' }, '#iono-sec': { html: '' } };
  const envois = [], toasts = [], demandes = [];
  const ctx = {
    html, raw, attr, badge, S: { gen: 1, drawerGen: 1 }, SUBMIT: {}, SANTE_EXTRA: [], alive: () => true,
    can: (r) => r === 'admin' && admin, enc: encodeURIComponent, num: (n) => String(n),
    $: (sel) => boites[sel] || null,
    setHTML: (el, frag) => { el.html = String(frag); },
    api: async (url, o = {}) => {
      if (o.method) { envois.push({ url, method: o.method, body: o.body }); return {}; }
      demandes.push(url);
      const r = reponses[url.split('?')[0]];
      if (r instanceof Error) throw r;
      return r;
    },
    busy: async (_b, fn) => fn(), toast: (m, t) => toasts.push([m, t]),
  };
  vm.createContext(ctx);
  vm.runInContext(`${bloc}\nthis.loadIono = loadIono; this.loadIonoSetting = loadIonoSetting; this.SUBMIT = SUBMIT;`, ctx);
  return { ctx, boites, envois, toasts, demandes };
}
const champ = (vals) => ({ querySelector: (q) => q === 'button' ? {} : vals[q.match(/name=([\w]+)/)[1]] });

(async () => {
  const reglage = { enabled: false, elevation_mask_deg: 30, default_elevation_mask_deg: 30, kp_enabled: false, kp_url: '', setting_unreadable: false };
  // Carte, administrateur : formulaire, cases décochées par défaut.
  let { ctx, boites, envois, toasts, demandes } = lancer({ '/meteo/iono/settings': reglage }, true);
  assert.strictEqual(ctx.SANTE_EXTRA.length, 1, 'section inscrite une fois');
  await ctx.loadIonoSetting(1);
  const h = boites['#hs-iono'].html;
  assert.match(h, /data-form="iono-set"/);
  assert(!/name="enabled" checked/.test(h) && !/name="kp_enabled" checked/.test(h), 'cases décochées par défaut');
  assert.match(h, /value="30"/);
  assert.match(h, /éteindre efface tout/);
  // Masque hors bornes, Kp sans adresse : rien envoyé.
  const vals = { enabled: { checked: true }, kp_enabled: { checked: false }, kp_url: { value: '' }, mask: { value: '61' } };
  await ctx.SUBMIT['iono-set'](champ(vals));
  vals.mask.value = '20';
  vals.kp_enabled.checked = true;
  await ctx.SUBMIT['iono-set'](champ(vals));
  assert.strictEqual(envois.length, 0, 'refus côté page : rien envoyé');
  assert.strictEqual(toasts.length, 2);
  vals.kp_url.value = ' https://exemple.invalid/kp.json ';
  await ctx.SUBMIT['iono-set'](champ(vals));
  assert.deepStrictEqual(JSON.parse(JSON.stringify(envois)), [{ url: '/meteo/iono/settings', method: 'PUT', body: { enabled: true, elevation_mask_deg: 20, kp_enabled: true, kp_url: 'https://exemple.invalid/kp.json' } }]);
  // Autre rôle : état seul ; réglage illisible signalé.
  ({ ctx, boites } = lancer({ '/meteo/iono/settings': { ...reglage, setting_unreadable: true } }, false));
  await ctx.loadIonoSetting(1);
  assert(!/data-form/.test(boites['#hs-iono'].html) && /id="iono-state"/.test(boites['#hs-iono'].html) && /illisible/.test(boites['#hs-iono'].html));
  // Hub Rust : 404.
  const e = new Error('absent'); e.status = 404;
  ({ ctx, boites } = lancer({ '/meteo/iono/settings': e, '/bases/IO01/iono': e }, true));
  await ctx.loadIonoSetting(1);
  await ctx.loadIono('IO01', 1);
  assert.match(boites['#hs-iono'].html, /Disponible avec le hub C/);
  assert.match(boites['#iono-sec'].html, /id="iono-rust"/);
  // Fiche, éteint : message, et le Kp n'est pas demandé.
  const off = { enabled: false, elevation_mask_deg: 30, mountpoint: 'IO01', hours: 6, unit: 'TECU/min', latest: null, blocks: [], note: 'ROTI brut' };
  ({ ctx, boites, demandes } = lancer({ '/bases/IO01/iono': off }, true));
  await ctx.loadIono('IO01', 1);
  assert.match(boites['#iono-sec'].html, /id="iono-off"/);
  assert.deepStrictEqual(demandes, ['/bases/IO01/iono']);
  // Fiche, allumé : blocs du plus récent au plus ancien, valeurs brutes, Kp avec l'échelle G de la NOAA.
  const blocs = [
    { t: '2026-12-14T10:00:00Z', n: 12, median: 0.081, max: 0.378, max_sat: 'G05', sats: {} },
    { t: '2026-12-14T10:05:00Z', n: 0, median: null, max: null, max_sat: null, sats: {} },
  ];
  const kp = { enabled: true, source: 'NOAA SWPC', unit: 'Kp', latest: { t: '2026-12-14T09:00:00Z', kp: 7.0, g_scale: 3 }, error: null, series: [], note: '' };
  ({ ctx, boites } = lancer({ '/bases/IO01/iono': { ...off, enabled: true, blocks: blocs, latest: blocs[1] }, '/meteo/kp': kp }, true));
  await ctx.loadIono('IO01', 1);
  let s = boites['#iono-sec'].html;
  assert(s.indexOf('10:05') < s.indexOf('10:00'), 'plus récent en premier');
  assert.match(s, /<td>0\.081<\/td><td>0\.378<\/td><td class="mono">G05<\/td>/);
  assert.match(s, /<td>—<\/td><td>—<\/td><td class="mono">—<\/td>/);
  assert.match(s, /Kp 7\.00/);
  assert.match(s, /G3 forte/);
  assert.match(s, /Masque d’élévation 30°/);
  // Kp sans échelle G (sous 5) : aucune pastille ; Kp éteint : rien.
  ({ ctx, boites } = lancer({ '/bases/IO01/iono': { ...off, enabled: true }, '/meteo/kp': { ...kp, latest: { t: '2026-12-14T09:00:00Z', kp: 4.67, g_scale: 0 } } }, true));
  await ctx.loadIono('IO01', 1);
  s = boites['#iono-sec'].html;
  assert(/Kp 4\.67/.test(s) && !/class="b /.test(s) && /id="iono-none"/.test(s));
  ({ ctx, boites } = lancer({ '/bases/IO01/iono': { ...off, enabled: true }, '/meteo/kp': { ...kp, enabled: false } }, true));
  await ctx.loadIono('IO01', 1);
  assert(!/id="iono-kp"/.test(boites['#iono-sec'].html));
  // Fiche fermée entre-temps (autre génération) : rien écrit.
  ({ ctx, boites } = lancer({ '/bases/IO01/iono': off }, true));
  await ctx.loadIono('IO01', 0);
  assert.strictEqual(boites['#iono-sec'].html, '');
  console.log('test-hub-meteo-iono-ui : ok');
})().catch((e) => { console.error(e); process.exit(1); });
