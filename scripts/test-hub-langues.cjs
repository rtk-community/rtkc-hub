// SPDX-License-Identifier: AGPL-3.0-or-later
// Langues de l'interface du hub (audit des casters, A5 ; décision du propriétaire du 15/12/2026).
// - Sans choix : rien ne change (français si le navigateur est en français, anglais sinon ; jamais
//   d'espagnol, d'allemand ou d'italien deviné du navigateur).
// - es, de, it : choisis sur l'écran de connexion ; l'anglais sert de base, /i18n/<langue>.json
//   remplace les textes de l'écran de connexion ; sans ce fichier (hub Rust : 404) l'anglais reste.
// - Chaque dictionnaire es, de, it couvre tout l'écran de connexion, et rien d'autre.
// Le code de crates/hub/static/index.html est exécuté dans un faux navigateur (vm).
const fs = require('fs'), assert = require('assert'), path = require('path'), vm = require('vm');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');
const lire = (n) => JSON.parse(fs.readFileSync(require('./hub-statique.cjs')('i18n', n), 'utf8'));
const EN = lire('en.json'), AUTRES = { es: lire('es.json'), de: lire('de.json'), it: lire('it.json') };

const morceau = (a, b) => {
  const i = source.indexOf(a), j = source.indexOf(b, i);
  assert(i >= 0 && j > i, `bloc introuvable : ${a}`);
  return source.slice(i, j);
};
const BLOC = morceau('const ESC_MAP', '/* ---------- Formats') +
  source.slice(source.indexOf('const LOCALE ='), source.indexOf('\n', source.indexOf('const LOCALE ='))) + '\n' +
  morceau('function renderLogin(msg) {', 'ACT[\'forgot-send\']') +
  morceau("CHANGE['lang-choice'] = ", 'ACT.lang = ') +
  'globalThis.__x = { I18N, LANGUES, LOCALE, loadLang, renderLogin, t };\n';

function navigateur({ stockee, nav = 'fr-FR', fichiers = {} }) {
  const vue = { innerHTML: '', firstChild: null, querySelector: () => null, querySelectorAll: () => [] };
  const stock = new Map(stockee === undefined ? [] : [['rtkc.lang', stockee]]);
  const demandes = [];
  let recharge = 0;
  const ctx = {
    S: {}, CHANGE: {}, ACT: {}, console,
    navigator: { language: nav },
    localStorage: { getItem: (k) => (stock.has(k) ? stock.get(k) : null), setItem: (k, v) => stock.set(k, String(v)) },
    location: { reload: () => { recharge++; } },
    NodeFilter: { SHOW_ELEMENT: 1, SHOW_TEXT: 4 },
    requestAnimationFrame: () => 0,
    document: {
      documentElement: {},
      querySelector: (s) => (s === '#view' ? vue : s === '#top' ? {} : null),
      querySelectorAll: () => [],
    },
    fetch: async (url) => {
      demandes.push(url);
      if (url === '/api/v1/auth/forgot') return { ok: true, json: async () => ({ email: false }) };
      const nom = url.replace(/^\/i18n\//, '');
      if (!(nom in fichiers)) return { ok: false, status: 404, json: async () => { throw new Error('404'); } };
      return { ok: true, json: async () => JSON.parse(JSON.stringify(fichiers[nom])) };
    },
  };
  vm.createContext(ctx);
  vm.runInContext(BLOC, ctx);
  return { x: ctx.__x, ctx, vue, stock, demandes, recharges: () => recharge };
}
const TOUS = { 'en.json': EN, 'es.json': AUTRES.es, 'de.json': AUTRES.de, 'it.json': AUTRES.it };

(async () => {
  // 1. Sans choix : comme avant (français ou anglais selon le navigateur, rien d'autre).
  for (const [nav, attendu] of [['fr-FR', 'fr'], ['fr', 'fr'], ['en-US', 'en'], ['es-ES', 'en'], ['de-DE', 'en'], ['it-IT', 'en'], ['', 'fr']]) {
    const n = navigateur({ nav });
    assert.equal(n.x.I18N.lang, attendu, `navigateur ${nav}`);
    assert.equal(n.ctx.document.documentElement.lang, attendu);
  }
  {
    const n = navigateur({ nav: 'fr-FR', fichiers: TOUS });
    await n.x.loadLang();
    assert.equal(n.x.I18N.dict, null, 'français : aucun dictionnaire');
    assert.deepEqual(n.demandes, [], 'français : aucune demande');
    assert.equal(n.x.LOCALE, 'fr-FR');
  }
  {
    const n = navigateur({ nav: 'en-GB', fichiers: TOUS });
    await n.x.loadLang();
    assert.deepEqual(n.demandes, ['/i18n/en.json'], 'anglais : en.json seul, comme avant');
    assert.equal(n.x.t('Se connecter'), EN['Se connecter']);
    assert.equal(n.x.LOCALE, 'en-GB');
  }
  // 2. Langue gardée : fr, en, es, de, it acceptées ; toute autre valeur → français.
  for (const [v, attendu] of [['es', 'es'], ['de', 'de'], ['it', 'it'], ['en', 'en'], ['fr', 'fr'], ['pt', 'fr'], ['ES', 'fr'], ['de-CH', 'fr'], ['', 'en']]) {
    assert.equal(navigateur({ stockee: v, nav: 'en-US' }).x.I18N.lang, attendu, `choix ${JSON.stringify(v)}`);
  }
  // 3. es, de, it : base anglaise + dictionnaire de la langue ; sans lui (hub Rust), l'anglais.
  for (const [lg, loc] of [['es', 'es-ES'], ['de', 'de-DE'], ['it', 'it-IT']]) {
    const n = navigateur({ stockee: lg, fichiers: TOUS });
    assert.equal(n.x.LOCALE, loc);
    assert.equal(n.x.I18N.base, 'en');
    await n.x.loadLang();
    assert.deepEqual(n.demandes, ['/i18n/en.json', `/i18n/${lg}.json`]);
    assert.equal(n.x.t('Se connecter'), AUTRES[lg]['Se connecter'], `${lg} : écran de connexion traduit`);
    assert.equal(n.x.t('Accueil'), EN.Accueil, `${lg} : le reste en anglais`);
    const sans = navigateur({ stockee: lg, fichiers: { 'en.json': EN } });
    await sans.x.loadLang();
    assert.equal(sans.x.t('Se connecter'), EN['Se connecter'], `${lg} sans dictionnaire : anglais`);
  }
  // 4. Écran de connexion : choix de la langue, langue courante sélectionnée, noms dans leur langue.
  {
    const n = navigateur({ stockee: 'de', fichiers: TOUS });
    await n.x.loadLang();
    n.x.renderLogin();
    const h = n.vue.innerHTML;
    assert.match(h, /<select name="lang" data-change="lang-choice" aria-label="Langue · Language · Idioma · Sprache · Lingua">/);
    for (const [c, nom] of n.x.LANGUES) assert(h.includes(`<option value="${c}" lang="${c}"${c === 'de' ? ' selected' : ''}>${nom}</option>`), `option ${c}`);
    assert(h.includes('<span>Sprache</span>') && h.includes('Anmelden') && h.includes('Passwort vergessen?'), 'écran en allemand');
    const f = navigateur({});
    f.x.renderLogin();
    assert(f.vue.innerHTML.includes('<span>Langue</span>') && f.vue.innerHTML.includes('<option value="fr" lang="fr" selected>Français</option>'), 'français par défaut');
    // Changement : gardé puis rechargé ; valeur inconnue ignorée.
    f.ctx.CHANGE['lang-choice']({ value: 'it' });
    assert.equal(f.stock.get('rtkc.lang'), 'it');
    assert.equal(f.recharges(), 1);
    f.ctx.CHANGE['lang-choice']({ value: 'xx' });
    assert.equal(f.stock.get('rtkc.lang'), 'it');
    assert.equal(f.recharges(), 1);
  }
  // 5. Chaque dictionnaire es, de, it couvre tout l'écran de connexion et rien d'autre.
  const segments = new Set();
  {
    const n = navigateur({ stockee: 'en', fichiers: { 'en.json': {} } });
    await n.x.loadLang();
    const vu = n.x.I18N.dict;
    n.x.I18N.dict = new Proxy(vu, { get: (o, k) => { if (typeof k === 'string') segments.add(k); return undefined; } });
    n.x.I18N.cache = new WeakMap();
    n.x.renderLogin();
  }
  // Non traduits : le nom, la commande, et l'étiquette déjà écrite dans les cinq langues.
  for (const s of ['Hub de RTK Community', 'docker compose exec backoffice hubctl reset-password admin', 'Langue · Language · Idioma · Sprache · Lingua']) segments.delete(s);
  segments.add('le serveur Ntrip de Centipède RTK'); // sous-titre par défaut (S.tagline absent)
  segments.add('Indiquez l’identifiant ou l’adresse du compte.'); // message de « Envoyer le lien »
  assert(source.includes("toast('Indiquez l’identifiant ou l’adresse du compte.', 'warn')"));
  const norm = (s) => s.replace(/\s+/g, ' ').trim();
  for (const [lg, d] of Object.entries(AUTRES)) {
    const cles = new Set(Object.keys(d).map(norm));
    for (const s of segments) assert(cles.has(s), `${lg}.json : manque « ${s} »`);
    for (const k of cles) assert(segments.has(k), `${lg}.json : texte hors de l'écran de connexion « ${k} »`);
    for (const v of Object.values(d)) assert(typeof v === 'string' && v.trim() && !/[<>]/.test(v), `${lg}.json : valeur ${v}`);
  }
  assert.equal(EN.Langue, 'Language');
  // 6. Liste de relecture : chaque texte es, de, it y figure.
  const relire = fs.readFileSync(path.join(root, 'docs/hub-c/langues-a-relire.md'), 'utf8');
  for (const d of Object.values(AUTRES)) for (const v of Object.values(d)) assert(relire.includes(v), `liste de relecture : manque « ${v} »`);
  console.log(`test-hub-langues : ok (${segments.size} textes de l'écran de connexion, es/de/it complets)`);
})().catch((e) => { console.error(e); process.exit(1); });
