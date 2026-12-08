// SPDX-License-Identifier: AGPL-3.0-or-later
// Caster › Page d’état publique : carte du réglage (routes /api/v1/public-status/settings et /consent propres
// au hub C), bases publiées avec l’accord de leur propriétaire (retrait par l’administrateur seul) ; Mon compte :
// accord du propriétaire, base par base, non par défaut.
// Formulaire pour l’administrateur seul, état seul pour les autres, lien vers la page quand elle est publiée,
// valeur illisible signalée, repli « Disponible avec le hub C » pour le hub Rust (404), erreur affichée
// sinon. Le formulaire est rempli dans un faux document et le corps envoyé est vérifié.
const fs = require('fs'), assert = require('assert'), path = require('path'), vm = require('vm');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(require('./hub-statique.cjs')('index.html'), 'utf8');

const debut = source.indexOf('async function loadPublicStatus(g) {');
assert(debut >= 0, 'bloc de la page d’état publique absent');
const fin = source.indexOf('/* ----- Caster › Points virtuels : NEAR', debut);
assert(fin > debut, 'fin du bloc');
const bloc = source.slice(debut, fin);
assert(source.includes('<div data-pt="publique"><section class="card" id="cs-public"></section></div>'), 'emplacement de la carte');
assert.match(source, /\['details', 'Détails techniques'\], \['publique', 'Page d’état publique'\]\]\);\n\s*loadPublicStatus\(g\);/, 'onglet et chargement');
assert.match(bloc, /api\('\/public-status\/settings', \{ quiet: true \}\)/, 'lecture du réglage');
assert.match(bloc, /id="pst-rust">Disponible avec le hub C/, 'repli pour le hub Rust');
assert.match(bloc, /éteinte par défaut/, 'éteinte par défaut écrit');
assert.match(bloc, /Jamais montré : rovers, adresses IP, comptes/, 'aucune donnée personnelle annoncée');

const esc = (v) => String(v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
class Raw { constructor(s) { this.s = s; } toString() { return this.s; } }
const conv = (v) => v instanceof Raw ? v.s : Array.isArray(v) ? v.map(conv).join('') : v == null || v === false ? '' : esc(v);
const html = (st, ...vals) => new Raw(st.reduce((a, s, i) => a + s + (i < vals.length ? conv(vals[i]) : ''), ''));
const raw = (s) => new Raw(String(s));
const attr = (c, t) => raw(c ? ' ' + t : '');
const badge = (t, tone) => html`<span class="b b-${tone}">${t}</span>`;

const ACCORDS = { grid_m: 1000, bases: [{ mountpoint: 'AAA1', enabled: true, mine: false },
  { mountpoint: 'BBB2', enabled: false, mine: false }, { mountpoint: 'CCC3', enabled: true, mine: true }] };
function lancer(reponse, admin, accords = ACCORDS) {
  const boite = { html: '' }, liste = { html: '' };
  const envois = [], toasts = [];
  const ctx = {
    html, raw, attr, badge, S: { gen: 1 }, SUBMIT: {}, ACT: {}, alive: () => true, t: (x) => x, confirm: () => true,
    can: (r) => r === 'admin' && admin,
    $: (sel) => sel === '#cs-public' ? boite : sel === '#pst-accords' ? liste : null,
    setHTML: (el, frag) => { el.html = String(frag); },
    api: async (url, o = {}) => {
      if (url === '/public-status/consent') {
        if (o.method === 'PUT') { envois.push(o.body); return {}; }
        if (accords instanceof Error) throw accords;
        return accords;
      }
      assert.equal(url, '/public-status/settings');
      if (o.method === 'PUT') { envois.push(o.body); return {}; }
      if (reponse instanceof Error) throw reponse;
      return reponse;
    },
    busy: async (_b, fn) => fn(), toast: (m) => toasts.push(m),
  };
  vm.createContext(ctx);
  vm.runInContext(`${bloc}\nthis.loadPublicStatus = loadPublicStatus; this.SUBMIT = SUBMIT;`, ctx);
  return { ctx, boite, liste, envois, toasts };
}

const eteinte = { enabled: false, origin: 'defaut', default_enabled: false, setting_unreadable: false, path: '/points-de-montage',
  languages: ['fr', 'en', 'es', 'de', 'it'], cache_s: 30, per_second: 50 };

(async () => {
  // Administrateur, éteinte : formulaire décoché, pas de lien.
  let { ctx, boite, envois, toasts } = lancer(eteinte, true);
  await ctx.loadPublicStatus(1);
  assert.match(boite.html, /data-form="pst-set"/);
  assert.match(boite.html, /<input type="checkbox" name="enabled">Publier la page d’état sur <code>\/points-de-montage<\/code>/);
  assert(!/id="pst-link"/.test(boite.html), 'pas de lien tant qu’elle est éteinte');
  assert.match(boite.html, /Page gardée 30 s, 50 demandes par seconde au plus/);
  // Envoi : la case cochée part telle quelle.
  const form = { querySelector: (s) => s === 'button' ? {} : { checked: true } };
  await ctx.SUBMIT['pst-set'](form);
  assert.equal(JSON.stringify(envois), '[{"enabled":true}]');
  assert.deepStrictEqual(toasts, ['Page d’état publique publiée.']);

  // Administrateur, publiée : case cochée, lien vers la page.
  ({ ctx, boite } = lancer({ ...eteinte, enabled: true, origin: 'reglage' }, true));
  await ctx.loadPublicStatus(1);
  assert.match(boite.html, /name="enabled" checked>/);
  assert.match(boite.html, /<p id="pst-link"><a href="\/points-de-montage" target="_blank" rel="noopener">Ouvrir la page publique<\/a><\/p>/);
  assert.match(boite.html, /Seules les bases dont le propriétaire a donné son accord/);
  assert.match(boite.html, /position arrondie à environ 1 km/);

  // Bases avec accord : nombre, liste, bouton « Retirer l’accord » pour l’administrateur seul.
  let liste;
  ({ ctx, boite, liste, envois, toasts } = lancer({ ...eteinte, enabled: true, origin: 'reglage' }, true));
  await ctx.loadPublicStatus(1);
  assert.match(liste.html, /<b>2<\/b> base\(s\) sur 3 avec l’accord de leur propriétaire/);
  assert(liste.html.includes('<td class="mono">AAA1</td>') && liste.html.includes('<td class="mono">CCC3</td>') && !liste.html.includes('BBB2'));
  assert.equal((liste.html.match(/data-act="pst-retirer"/g) || []).length, 2);
  await ctx.ACT['pst-retirer']({ dataset: { mp: 'AAA1' } });
  assert.equal(JSON.stringify(envois), '[{"mountpoint":"AAA1","enabled":false}]');
  ({ ctx, boite, liste } = lancer({ ...eteinte, enabled: true }, false));
  await ctx.loadPublicStatus(1);
  assert(liste.html.includes('AAA1') && !liste.html.includes('pst-retirer'), 'lecteur : la liste, sans bouton');

  // Lecteur : état seul, sans formulaire.
  ({ ctx, boite } = lancer({ ...eteinte, enabled: true }, false));
  await ctx.loadPublicStatus(1);
  assert(!/data-form/.test(boite.html));
  assert.match(boite.html, /id="pst-state"><span class="b b-good">publiée<\/span>/);

  // Valeur illisible signalée.
  ({ ctx, boite } = lancer({ ...eteinte, setting_unreadable: true }, true));
  await ctx.loadPublicStatus(1);
  assert.match(boite.html, /Le réglage enregistré est illisible : la page reste éteinte\./);

  // Hub Rust : 404 → « Disponible avec le hub C ».
  const e404 = Object.assign(new Error('introuvable'), { status: 404 });
  ({ ctx, boite } = lancer(e404, true));
  await ctx.loadPublicStatus(1);
  assert.match(boite.html, /id="pst-rust">Disponible avec le hub C : le hub en service n’a pas de page d’état publique\./);
  assert(!/data-form/.test(boite.html));

  // Autre erreur : message échappé.
  ({ ctx, boite } = lancer(Object.assign(new Error('base <injoignable>'), { status: 500 }), true));
  await ctx.loadPublicStatus(1);
  assert.match(boite.html, /class="note crit">base &lt;injoignable&gt;</);
  // Mon compte : accord du propriétaire, ses bases seules, cases décochées par défaut ; rien avec le hub Rust.
  const mon = source.slice(source.indexOf('async function loadMyPublic() {'), source.indexOf("ACT['session-close']"));
  assert(mon.includes("CHANGE['pub-consent']") && source.includes('run(loadMyPublic)'), 'carte de Mon compte');
  const compte = (rep_) => {
    const carte = { html: '', hidden: true }, envoyes = [], msgs = [];
    const c2 = { html, raw, attr, CHANGE: {}, Math, Array,
      $: (sel) => (sel === '#my-public' ? carte : null), setHTML: (el, frag) => { el.html = String(frag); },
      toast: (m) => msgs.push(m),
      api: async (url, o = {}) => {
        assert.equal(url, '/public-status/consent');
        if (o.method === 'PUT') { envoyes.push(o.body); if (rep_ === 'refus') throw new Error('Interdit'); return {}; }
        if (rep_ instanceof Error) throw rep_;
        return rep_ === 'refus' ? ACCORDS : rep_;
      } };
    vm.createContext(c2);
    vm.runInContext(`${mon}\nthis.loadMyPublic = loadMyPublic;`, c2);
    return { c2, carte, envoyes, msgs };
  };
  let m = compte({ grid_m: 1000, bases: [{ mountpoint: 'MIEN1', enabled: false, mine: true }, { mountpoint: 'AUTRE2', enabled: true, mine: false }] });
  await m.c2.loadMyPublic();
  assert.equal(m.carte.hidden, false);
  assert(m.carte.html.includes('<input type="checkbox" data-change="pub-consent" data-mp="MIEN1">Montrer <code>MIEN1</code>'), m.carte.html);
  assert(!m.carte.html.includes('AUTRE2') && m.carte.html.includes('environ 1 km') && m.carte.html.includes('non par défaut'));
  const caseA = { checked: true, disabled: false, dataset: { mp: 'MIEN1' } };
  await m.c2.CHANGE['pub-consent'](caseA);
  assert.equal(JSON.stringify(m.envoyes), '[{"mountpoint":"MIEN1","enabled":true}]');
  assert(caseA.checked && !caseA.disabled && /Accord donné/.test(m.msgs[0]));
  m = compte('refus');
  const caseB = { checked: true, disabled: false, dataset: { mp: 'CCC3' } };
  await m.c2.CHANGE['pub-consent'](caseB);
  assert(!caseB.checked && m.msgs[0] === 'Interdit', 'refus : case remise, message');
  for (const r of [Object.assign(new Error('introuvable'), { status: 404 }), { grid_m: 1000, bases: [] }]) {
    m = compte(r);
    await m.c2.loadMyPublic();
    assert(m.carte.hidden && m.carte.html === '', 'hub Rust ou aucune base à soi : carte cachée');
  }
  console.log('PASS: carte de la page d’état publique (administrateur, lecteur, illisible, hub Rust, erreur, accords) et accord dans Mon compte.');
})().catch((e) => { console.error(e); process.exit(1); });
