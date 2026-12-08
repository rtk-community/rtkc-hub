// SPDX-License-Identifier: AGPL-3.0-or-later
// Météo GNSS, export SINEX-TRO (routes /api/v1/bases/{mp}/tropo et /api/v1/meteo/sinex-tro/settings propres
// au hub C) : section de la fiche d'une base (onglet Position) et carte Système › Serveur › Météo GNSS.
// Éteint par défaut, formulaire pour l'administrateur seul, repli « Disponible avec le hub C » (404 du hub
// Rust), liste des jours et téléchargement ; le corps envoyé par le formulaire est vérifié.
const fs = require('fs'), assert = require('assert'), path = require('path'), vm = require('vm');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');

const debut = source.indexOf('/* ----- Météo GNSS : délais troposphériques');
assert(debut >= 0, 'bloc SINEX-TRO absent');
const fin = source.indexOf('/* ----- PPP (contrôle des coordonnées par gnss-ppp) ----- */', debut);
assert(fin > debut, 'fin du bloc');
const bloc = source.slice(debut, fin);
assert(source.includes('<div data-pt="meteo"><section class="card" id="hs-tro"></section>'), 'carte dans l’onglet Météo GNSS');
assert(source.includes("['meteo', 'Météo GNSS']"), 'onglet Météo GNSS');
assert(/loadAltiSetting\(g\);\n\s*loadTroSetting\(g\);/.test(source), 'carte chargée avec la page');
assert(/id="tro-sec"/.test(source) && /run\(loadTro, mp, S\.drawerGen\)/.test(source), 'section de la fiche');
assert.match(bloc, /éteint par défaut/);
assert.match(bloc, /journalisé/);

const esc = (v) => String(v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
class Raw { constructor(s) { this.s = s; } toString() { return this.s; } }
const conv = (v) => v instanceof Raw ? v.s : Array.isArray(v) ? v.map(conv).join('') : v == null || v === false ? '' : esc(v);
const html = (st, ...vals) => new Raw(st.reduce((a, s, i) => a + s + (i < vals.length ? conv(vals[i]) : ''), ''));
const raw = (s) => new Raw(String(s));
const attr = (c, t) => raw(c ? ' ' + t : '');
const badge = (t) => html`<span class="b">${t}</span>`;

function lancer(reponses, admin) {
  const boites = { '#hs-tro': { html: '' }, '#tro-sec': { html: '' } };
  const envois = [], lus = [];
  const ctx = {
    html, raw, attr, badge, S: { gen: 1, drawerGen: 1 }, SUBMIT: {}, ACT: {}, SANTE_EXTRA: [], alive: () => true,
    can: (r) => r === 'admin' && admin, enc: encodeURIComponent, num: (n) => String(n),
    qs: (o) => '?' + Object.entries(o).map(([k, v]) => `${k}=${encodeURIComponent(v)}`).join('&'),
    $: (sel) => boites[sel] || null,
    setHTML: (el, frag) => { el.html = String(frag); },
    api: async (url, o = {}) => {
      if (o.method === 'PUT') { envois.push({ url, body: o.body }); return {}; }
      lus.push({ url, as: o.as });
      const r = reponses[url.split('?')[0]];
      if (r instanceof Error) throw r;
      return r;
    },
    busy: async (_b, fn) => fn(), toast: () => {},
    URL: { createObjectURL: () => 'blob:x', revokeObjectURL: () => {} }, setTimeout: () => {},
    document: { createElement: () => ({ click() {}, remove() {} }), body: { append() {} } },
  };
  vm.createContext(ctx);
  vm.runInContext(`${bloc}\nthis.loadTro = loadTro; this.loadTroSetting = loadTroSetting; this.SUBMIT = SUBMIT; this.ACT = ACT;`, ctx);
  return { ctx, boites, envois, lus };
}

(async () => {
  const reglage = { enabled: false, agency: 'MLP', default_agency: 'MLP', setting_unreadable: false };
  // Administrateur : formulaire, éteint par défaut.
  let { ctx, boites, envois, lus } = lancer({ '/meteo/sinex-tro/settings': reglage }, true);
  await ctx.loadTroSetting(1);
  assert.match(boites['#hs-tro'].html, /data-form="tro-set"/);
  assert(!/name="enabled" checked/.test(boites['#hs-tro'].html), 'case décochée par défaut');
  const champs = { enabled: { checked: true }, agency: { value: ' CT2 ' } };
  const form = { querySelector: (q) => q === 'button' ? {} : champs[q.match(/name=([\w]+)/)[1]] };
  await ctx.SUBMIT['tro-set'](form);
  assert.deepStrictEqual(JSON.parse(JSON.stringify(envois)), [{ url: '/meteo/sinex-tro/settings', body: { enabled: true, agency: 'CT2' } }]);
  champs.agency.value = 'ct';
  await ctx.SUBMIT['tro-set'](form);
  assert.strictEqual(envois.length, 1, 'agence invalide : rien envoyé');
  // Autre rôle : état seul.
  ({ ctx, boites } = lancer({ '/meteo/sinex-tro/settings': { ...reglage, setting_unreadable: true } }, false));
  await ctx.loadTroSetting(1);
  assert(!/data-form/.test(boites['#hs-tro'].html));
  assert.match(boites['#hs-tro'].html, /id="tro-state"/);
  assert.match(boites['#hs-tro'].html, /illisible/);
  // Hub Rust : 404, pour la carte et la fiche.
  const e = new Error('absent'); e.status = 404;
  ({ ctx, boites } = lancer({ '/meteo/sinex-tro/settings': e, '/bases/CT01/tropo': e }, true));
  await ctx.loadTroSetting(1);
  await ctx.loadTro('CT01', 1);
  assert.match(boites['#hs-tro'].html, /Disponible avec le hub C/);
  assert.match(boites['#tro-sec'].html, /id="tro-rust">Disponible avec le hub C/);
  // Fiche : éteint, aucun jour, jours (nom échappé), téléchargement.
  ({ ctx, boites } = lancer({ '/bases/CT01/tropo': { enabled: false, mountpoint: 'CT01', days: [] } }, false));
  await ctx.loadTro('CT01', 1);
  assert.match(boites['#tro-sec'].html, /id="tro-off"/);
  ({ ctx, boites } = lancer({ '/bases/CT01/tropo': { enabled: true, mountpoint: 'CT01', site: 'CT0100FRA', days: [] } }, false));
  await ctx.loadTro('CT01', 1);
  assert.match(boites['#tro-sec'].html, /id="tro-none"/);
  ({ ctx, boites, lus } = lancer({ '/bases/C<1>/tropo': { enabled: true, mountpoint: 'C<1>', site: 'C100000XXX', days: [{ date: '2026-12-12', epochs: 1440 }] },
    '/bases/C%3C1%3E/tropo': { enabled: true, mountpoint: 'C<1>', site: 'C100000XXX', days: [{ date: '2026-12-12', epochs: 1440 }] },
    '/bases/C%3C1%3E/tropo/sinex-tro': {} }, false));
  await ctx.loadTro('C<1>', 1);
  assert.match(boites['#tro-sec'].html, /id="tro-days"/);
  assert.match(boites['#tro-sec'].html, /data-mp="C&lt;1&gt;" data-date="2026-12-12"/, 'nom échappé');
  await ctx.ACT['tro-dl']({ dataset: { mp: 'C<1>', date: '2026-12-12' } });
  assert.deepStrictEqual(lus[lus.length - 1], { url: '/bases/C%3C1%3E/tropo/sinex-tro?date=2026-12-12', as: 'blob' });
  console.log('SINEX-TRO : carte, droits, corps envoyé, fiche, téléchargement et repli ok');
})().catch((e) => { console.error(e); process.exit(1); });
