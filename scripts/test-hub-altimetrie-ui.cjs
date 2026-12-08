// SPDX-License-Identifier: AGPL-3.0-or-later
// Système › Serveur › Conservation : carte « Modèles d'altitude » (géoïde des bases, relief des rovers ;
// routes /api/v1/altimetry/settings propres au hub C). Formulaire pour l'administrateur seul, état seul
// pour les autres, présence des grilles, crédits des modèles actifs, repli « Disponible avec le hub C »
// pour le hub Rust (404). Le formulaire est rempli dans un faux document et le corps envoyé est vérifié.
const fs = require('fs'), assert = require('assert'), path = require('path'), vm = require('vm');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(path.join(root, 'crates/hub/static/index.html'), 'utf8');

const debut = source.indexOf('const ALTI_ROVER_FR = {');
assert(debut >= 0, 'bloc des modèles d’altitude absent');
const fin = source.indexOf('/* ----- Serveur › Conservation : deviner le type des rovers', debut);
assert(fin > debut, 'fin du bloc');
const bloc = source.slice(debut, fin);
assert(source.includes('id="hs-alti"'), 'emplacement de la carte dans l’onglet Conservation');
assert(/loadAglSetting\(g\);\n\s*loadAltiSetting\(g\);/.test(source), 'carte chargée avec l’onglet');
assert.match(bloc, /api\('\/altimetry\/settings', \{ quiet: true \}\)/, 'lecture du réglage');
assert.match(bloc, /id="alti-rust">Disponible avec le hub C/, 'repli pour le hub Rust');
assert.match(bloc, /can\('admin'\)/, 'formulaire réservé à l’administrateur');
assert.match(bloc, /éteint par défaut/, 'éteint par défaut écrit');
assert.match(bloc, /id="alti-credits"/, 'crédits des modèles actifs affichés');
assert.match(bloc, /journalisé/, 'journal annoncé');

// Exécution : faux helpers, faux document ; on capture le HTML produit et le corps du PUT.
const esc = (v) => String(v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
class Raw { constructor(s) { this.s = s; } toString() { return this.s; } }
const conv = (v) => v instanceof Raw ? v.s : Array.isArray(v) ? v.map(conv).join('') : v == null || v === false ? '' : esc(v);
const html = (st, ...vals) => new Raw(st.reduce((a, s, i) => a + s + (i < vals.length ? conv(vals[i]) : ''), ''));
const raw = (s) => new Raw(String(s));
const attr = (c, t) => raw(c ? ' ' + t : '');
const options = (list, cur) => list.map(([v, l]) => html`<option value="${v}"${attr(String(v) === String(cur ?? ''), 'selected')}>${l}</option>`);
const badge = (t) => html`<span class="b">${t}</span>`;

function lancer(reponse, admin) {
  const boite = { html: '' };
  const envois = [];
  const ctx = {
    html, raw, attr, options, badge, S: { gen: 1 }, SUBMIT: {}, alive: () => true,
    can: (r) => r === 'admin' && admin,
    $: (sel) => sel === '#hs-alti' ? boite : null,
    setHTML: (el, frag) => { el.html = String(frag); },
    api: async (url, o = {}) => {
      if (o.method === 'PUT') { envois.push({ url, body: o.body }); return {}; }
      if (reponse instanceof Error) throw reponse;
      return reponse;
    },
    busy: async (_b, fn) => fn(), toast: () => {},
  };
  vm.createContext(ctx);
  vm.runInContext(`${bloc}\nthis.loadAltiSetting = loadAltiSetting; this.SUBMIT = SUBMIT;`, ctx);
  return { ctx, boite, envois };
}

const etat = {
  settings: { geoid_enabled: false, geoid_model: 'auto', geoid_custom_file: null, relief_source: 'auto', rover_geoid: 'relief',
    dirs: { geoid: 'geoide', ign: 'ign', glo30: 'glo30', glo90: 'glo90', srtm: 'srtm' } },
  geoid_models: [
    { id: 'raf20', name: 'RAF20', zone: 'France continentale', height_system: 'NGF-IGN69', file: 'fr_ign_RAF20.tif', present: true, size: 650000 },
    { id: 'egm2008', name: 'EGM2008', zone: 'monde', height_system: 'EGM2008', file: 'us_nga_egm08_25.tif', present: false, size: null },
  ],
  relief_sources: [{ id: 'glo30', name: 'Copernicus GLO-30', model: 'MNS', tiles: 3, dir_configured: true, dir: '/srv/alti/glo30' }],
  credits: ['IGN – grille RAF20 <script>'], root_configured: true, root: '/srv/alti', srtm_dir_from_env: true,
  rover_geoid_choices: ['relief', 'egm96', 'egm2008', 'ellipsoide'], ign_tiles_ignored: 2,
};

(async () => {
  // Administrateur : formulaire, crédits échappés, SRTM réglé par la machine (champ désactivé).
  let { ctx, boite, envois } = lancer(etat, true);
  await ctx.loadAltiSetting(1);
  assert.match(boite.html, /data-form="alti-set"/);
  assert.match(boite.html, /IGN – grille RAF20 &lt;script&gt;/, 'crédit échappé');
  assert.match(boite.html, /EGM2008 — monde \(grille absente\)/);
  assert.match(boite.html, /name="dir_srtm"[^>]* disabled/);
  assert.match(boite.html, /2 fichier\(s\) \.asc/);
  assert(!/id="alti-racine"/.test(boite.html));
  // Envoi : faux formulaire.
  const champs = {
    geoid_enabled: { checked: true }, geoid_model: { value: 'raf20' }, geoid_custom_file: { value: '  ' },
    relief_source: { value: 'glo30' }, rover_geoid: { value: 'egm96' },
    dir_geoid: { value: ' grilles/geoide ' }, dir_ign: { value: '' }, dir_glo30: { value: 'glo30' }, dir_glo90: { value: 'glo90' },
    dir_srtm: { value: 'autre', disabled: true },
  };
  const form = { querySelector: (q) => q === 'button' ? {} : champs[q.match(/name=([\w]+)/)[1]] };
  await ctx.SUBMIT['alti-set'](form);
  assert.strictEqual(envois.length, 1);
  assert.strictEqual(envois[0].url, '/altimetry/settings');
  assert.deepStrictEqual(JSON.parse(JSON.stringify(envois[0].body)), {
    geoid_enabled: true, geoid_model: 'raf20', geoid_custom_file: null, relief_source: 'glo30', rover_geoid: 'egm96',
    dirs: { geoid: 'grilles/geoide', glo30: 'glo30', glo90: 'glo90' },
  });
  // Autre rôle : état seul, pas de formulaire.
  ({ ctx, boite } = lancer({ ...etat, root_configured: false, credits: [] }, false));
  await ctx.loadAltiSetting(1);
  assert(!/data-form/.test(boite.html));
  assert.match(boite.html, /id="alti-state"/);
  assert.match(boite.html, /id="alti-racine"/);
  assert.match(boite.html, /Aucun modèle actif/);
  // Hub Rust : 404.
  const e = new Error('absent'); e.status = 404;
  ({ ctx, boite } = lancer(e, true));
  await ctx.loadAltiSetting(1);
  assert.match(boite.html, /Disponible avec le hub C/);
  console.log('modèles d’altitude : réglage, droits, corps envoyé, crédits et repli ok');
})().catch((e) => { console.error(e); process.exit(1); });
