// SPDX-License-Identifier: AGPL-3.0-or-later
// Météo GNSS, contrôle EPN (routes /api/v1/bases/{mp}/tropo/epn et /api/v1/meteo/epn/settings propres au hub
// C) : section de la fiche d'une base (onglet Santé et qualité) et carte Système › Serveur › Météo GNSS.
// Éteint par défaut, formulaires pour l'administrateur seul, repli « Disponible avec le hub C » (404 du hub
// Rust), écarts montrés sans verdict ; les corps envoyés par les formulaires sont vérifiés.
const fs = require('fs'), assert = require('assert'), path = require('path'), vm = require('vm');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');

const debut = source.indexOf('/* ----- Météo GNSS : contrôle croisé');
assert(debut >= 0, 'bloc EPN absent');
const fin = source.indexOf('/* ----- PPP (contrôle des coordonnées par gnss-ppp) ----- */', debut);
assert(fin > debut, 'fin du bloc');
const bloc = source.slice(debut, fin);
assert(source.includes('<section class="card" id="hs-tro"></section><section class="card" id="hs-epn"></section></div>'), 'carte dans l’onglet Météo GNSS');
assert(/loadTroSetting\(g\);\n\s*loadEpnSetting\(g\);/.test(source), 'carte chargée avec la page');
assert(/id="epn-sec"/.test(source) && /SANTE_EXTRA\.push\(loadEpn\);/.test(bloc), 'section de la fiche');
assert(/for \(const f of SANTE_EXTRA\) run\(f, mp, S\.drawerGen\);/.test(source), 'sections chargées après l’affichage');
assert(/^const SANTE_EXTRA = \[\];$/m.test(source) && source.indexOf('const SANTE_EXTRA') < debut, 'liste déclarée avant le bloc');
// La section est dans l'onglet Santé et qualité, avant le dernier contrôle qualité.
const sante = source.slice(source.indexOf("if (tab === 'sante')"), source.indexOf("} else if (tab === 'position')"));
assert(sante.includes('id="epn-sec"') && sante.indexOf('id="epn-sec"') < sante.indexOf('id="d-qc"'), 'onglet Santé et qualité');
assert.match(bloc, /éteint par défaut/);
assert.match(bloc, /journalisé/);
assert(!/seuil_mm|threshold_mm|> *\d+(\.\d+)? *\)? *\? *badge\('(dépassé|mauvais)/.test(bloc), 'aucun seuil inventé');

const esc = (v) => String(v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
class Raw { constructor(s) { this.s = s; } toString() { return this.s; } }
const conv = (v) => v instanceof Raw ? v.s : Array.isArray(v) ? v.map(conv).join('') : v == null || v === false ? '' : esc(v);
const html = (st, ...vals) => new Raw(st.reduce((a, s, i) => a + s + (i < vals.length ? conv(vals[i]) : ''), ''));
const raw = (s) => new Raw(String(s));
const attr = (c, t) => raw(c ? ' ' + t : '');
const badge = (t) => html`<span class="b">${t}</span>`;

function lancer(reponses, admin) {
  const boites = { '#hs-epn': { html: '' }, '#epn-sec': { html: '' } };
  const envois = [];
  const ctx = {
    html, raw, attr, badge, S: { gen: 1, drawerGen: 1 }, SUBMIT: {}, ACT: {}, SANTE_EXTRA: [], alive: () => true,
    can: (r) => r === 'admin' && admin, enc: encodeURIComponent, num: (n) => String(n), relTime: () => 'il y a 1 min',
    qs: (o) => '?' + Object.entries(o).map(([k, v]) => `${k}=${encodeURIComponent(v)}`).join('&'),
    $: (sel) => boites[sel] || null,
    setHTML: (el, frag) => { el.html = String(frag); },
    api: async (url, o = {}) => {
      if (o.method) { envois.push({ url, method: o.method, body: o.body }); return {}; }
      const r = reponses[url.split('?')[0]];
      if (r instanceof Error) throw r;
      return r;
    },
    busy: async (_b, fn) => fn(), toast: () => {}, Date,
  };
  vm.createContext(ctx);
  vm.runInContext(`${bloc}\nthis.loadEpn = loadEpn; this.loadEpnSetting = loadEpnSetting; this.SUBMIT = SUBMIT;`, ctx);
  return { ctx, boites, envois };
}
const champ = (vals) => ({ querySelector: (q) => q === 'button' ? {} : vals[q.match(/name=([\w]+)/)[1]] });

(async () => {
  const P = ['{YYYY}', '{YY}', '{DOY}', '{WWWW}', '{D}', '{SITE}', '{SITE4}', '{site4}'];
  const reglage = { enabled: false, url: '', setting_unreadable: false, placeholders: P };
  // Carte, administrateur : formulaire, éteint par défaut ; allumer sans adresse : rien envoyé.
  let { ctx, boites, envois } = lancer({ '/meteo/epn/settings': reglage }, true);
  await ctx.loadEpnSetting(1);
  assert.match(boites['#hs-epn'].html, /data-form="epn-set"/);
  assert(!/name="enabled" checked/.test(boites['#hs-epn'].html), 'case décochée par défaut');
  assert.match(boites['#hs-epn'].html, /aucune adresse par défaut/);
  const vals = { enabled: { checked: true }, url: { value: '' } };
  await ctx.SUBMIT['epn-set'](champ(vals));
  assert.strictEqual(envois.length, 0, 'sans adresse : rien envoyé');
  vals.url.value = ' https://exemple.invalid/{WWWW}/{SITE}.TRO.gz ';
  await ctx.SUBMIT['epn-set'](champ(vals));
  assert.deepStrictEqual(JSON.parse(JSON.stringify(envois)), [{ url: '/meteo/epn/settings', method: 'PUT', body: { enabled: true, url: 'https://exemple.invalid/{WWWW}/{SITE}.TRO.gz' } }]);
  // Autre rôle : état seul.
  ({ ctx, boites } = lancer({ '/meteo/epn/settings': { ...reglage, setting_unreadable: true } }, false));
  await ctx.loadEpnSetting(1);
  assert(!/data-form/.test(boites['#hs-epn'].html) && /id="epn-state"/.test(boites['#hs-epn'].html) && /illisible/.test(boites['#hs-epn'].html));
  // Hub Rust : 404.
  const e = new Error('absent'); e.status = 404;
  ({ ctx, boites } = lancer({ '/meteo/epn/settings': e, '/bases/CT01/tropo/epn': e }, true));
  await ctx.loadEpnSetting(1);
  await ctx.loadEpn('CT01', 1);
  assert.match(boites['#hs-epn'].html, /Disponible avec le hub C/);
  assert.match(boites['#epn-sec'].html, /id="epn-rust">Disponible avec le hub C/);
  // Fiche : éteint.
  ({ ctx, boites } = lancer({ '/bases/CT01/tropo/epn': { enabled: false, url_set: false, mountpoint: 'CT01', station: null, last: null } }, true));
  await ctx.loadEpn('CT01', 1);
  assert.match(boites['#epn-sec'].html, /id="epn-off"/);
  // Fiche, administrateur, sans station : choix de la station seulement.
  ({ ctx, boites, envois } = lancer({ '/bases/C<1>/tropo/epn': { enabled: true, url_set: true, mountpoint: 'C<1>', station: null, last: null },
    '/bases/C%3C1%3E/tropo/epn': { enabled: true, url_set: true, mountpoint: 'C<1>', station: null, last: null } }, true));
  await ctx.loadEpn('C<1>', 1);
  assert.match(boites['#epn-sec'].html, /data-form="epn-station" data-mp="C&lt;1&gt;"/, 'nom échappé');
  assert(!/data-form="epn-check"/.test(boites['#epn-sec'].html), 'pas de contrôle sans station');
  assert.match(boites['#epn-sec'].html, /id="epn-none"/);
  await ctx.SUBMIT['epn-station']({ dataset: { mp: 'C<1>' }, ...champ({ station: { value: ' zimm00che ' } }) });
  await ctx.SUBMIT['epn-station']({ dataset: { mp: 'C<1>' }, ...champ({ station: { value: 'ZIM' } }) });
  await ctx.SUBMIT['epn-station']({ dataset: { mp: 'C<1>' }, ...champ({ station: { value: '' } }) });
  assert.deepStrictEqual(JSON.parse(JSON.stringify(envois)), [
    { url: '/bases/C%3C1%3E/tropo/epn', method: 'PUT', body: { station: 'ZIMM00CHE' } },
    { url: '/bases/C%3C1%3E/tropo/epn', method: 'PUT', body: { station: null } }]);
  // Fiche avec une comparaison : tableau, aucun verdict ; contrôle d'un jour.
  const st = (n, m) => ({ n, mean_mm: m, std_mm: 2.5, min_mm: -3.1, max_mm: 4.2, rms_mm: 3.3 });
  const last = { date: '2026-12-11', station: 'ZIMM00CHE', distance_km: 3.2, height_diff_m: -356, without_base: 1, fetched_at: '2026-12-14T10:00:00Z',
    raw: st(23, 1.2), reduced: st(23, -88.9), threshold: null, verdict: null,
    epochs: [{ t: '2026-12-11T01:00:00Z', ref_mm: 2400.1, sigma_mm: 1.2, base_mm: 2401.3, n_base: 60, gap_mm: 1.2, gap_reduced_mm: -88.9 },
      { t: '2026-12-11T02:00:00Z', ref_mm: 2399.0, sigma_mm: null, base_mm: null, n_base: 0, gap_mm: null, gap_reduced_mm: null }] };
  const d = { enabled: true, url_set: true, mountpoint: 'CT01', station: 'ZIMM00CHE', last };
  ({ ctx, boites, envois } = lancer({ '/bases/CT01/tropo/epn': d }, true));
  await ctx.loadEpn('CT01', 1);
  const h = boites['#epn-sec'].html;
  assert.match(h, /id="epn-last"/);
  assert.match(h, /data-form="epn-check" data-mp="CT01"/);
  assert.match(h, /value="2026-12-11"/);
  assert.match(h, /<td>\+1\.2<\/td>/);
  assert.match(h, /<td>-88\.9<\/td>/);
  assert.match(h, /id="epn-verdict">Pas de verdict/);
  assert.match(h, /3\.2 km, -356 m/);
  assert(!/(bon|mauvais|conforme|hors tolérance)/i.test(h.replace(/Pas de verdict[^<]*/, '')), 'aucun verdict');
  await ctx.SUBMIT['epn-check']({ dataset: { mp: 'CT01' }, ...champ({ date: { value: '2026-12-11' } }) });
  await ctx.SUBMIT['epn-check']({ dataset: { mp: 'CT01' }, ...champ({ date: { value: '11/12/2026' } }) });
  assert.deepStrictEqual(JSON.parse(JSON.stringify(envois)), [{ url: '/bases/CT01/tropo/epn/check?date=2026-12-11', method: 'POST' }]);
  // Opérateur : lecture seule.
  ({ ctx, boites } = lancer({ '/bases/CT01/tropo/epn': d }, false));
  await ctx.loadEpn('CT01', 1);
  assert(!/data-form/.test(boites['#epn-sec'].html) && /id="epn-station"/.test(boites['#epn-sec'].html) && /id="epn-last"/.test(boites['#epn-sec'].html));
  console.log('Contrôle EPN : carte, droits, corps envoyés, fiche sans verdict et repli ok');
})().catch((e) => { console.error(e); process.exit(1); });
