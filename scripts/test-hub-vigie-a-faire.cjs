// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Alertes › À faire » de l'interface Vigie (/vigie/a-faire.html), dans Chromium, contre un FAUX hub sur
// 127.0.0.1 : les fichiers de la page sont les vrais, les réponses de l'API sont fabriquées ici, avec des noms et
// des pannes inventés. c/rtkc-hub/tools/essai_interne_a_faire.py compare leur forme et leurs codes à ceux du vrai hub.
// Aucune requête ne sort de 127.0.0.1 : toute autre adresse est coupée et comptée comme une faute.
// Usage : node scripts/test-hub-vigie-a-faire.cjs [dossier vigie] [dossier build/gen/vigie] [--captures DOSSIER]
//         node scripts/test-hub-vigie-a-faire.cjs --exemple     (écrit une réponse fabriquée, rien d'autre)
'use strict';
const fs = require('fs');
const path = require('path');

const ROUTE = '/api/v1/ia-interne/a-faire';
const HOSTILE = '<img src=x onerror="window.pirate=1"><script>window.pirate=2</script> "fin"';

let numero = 0;
function al(forme, niveau, ouverte_s, base, message, o) {
  numero++;
  return Object.assign({ id: numero, forme, niveau, ouverte_s, vue: false, deuxieme: null }, forme.startsWith('securite:') ? {} : { base: base || '', message: message || '' }, o);
}
// Un dossier à partir de ses alertes ; `o` : ce qui ne s'en déduit pas.
function dos(sorte, famille, classe, devant, alertes, bases, o) {
  const formes = [];
  for (const a of alertes) { const f = formes.find((x) => x.forme === a.forme); if (f) f.n++; else formes.push({ forme: a.forme, n: 1 }); }
  const rang = { info: 0, warning: 1, critical: 2 }, vue = alertes.some((a) => a.vue);
  return Object.assign({ sorte, famille, classe, niveau: alertes.map((a) => a.niveau).sort((a, b) => rang[b] - rang[a])[0], devant, vu: alertes.every((a) => a.vue), vu_par: vue ? 'essai' : null, vu_s: vue ? 60 : -1, proche: false,
    depuis_s: Math.max(...alertes.map((a) => a.ouverte_s)), n_alertes: alertes.length, n_non_vues: alertes.filter((a) => !a.vue).length, n_bases: bases.length,
    continuite: sorte === 'securite' ? null : { frais_s: 25, reseau_s: -1, sessions: -1, mobiles: [],
      bases: bases.slice(0, 30).map(([nom]) => ({ nom, sessions: 1, mobiles: [], vue_s: 180, mesure_s: -1, recues: false })) },
    bases: bases.slice(0, 30).map((b) => ({ nom: b[0], ident: b[1] })), formes, alertes: alertes.slice(0, 200), cause: cau('hors_table') }, o);
}
// La cause d'un dossier, comme le hub la donne (src/interne_causes.c, mh_interne_cause_json).
const cau = (cause, certitude, preuves, manque, precision) => ({ cause, certitude: certitude || 'aucune', precision: precision || null,
  preuves: (preuves || []).map((p) => ({ code: p[0], n: p.length > 1 ? p[1] : -1, sur: p.length > 2 ? p[2] : -1 })), manque: manque || [] });
const LIEUX = ['Mairie de Valombre', 'Lycée agricole des Tilleuls', 'Coopérative du Haut-Pré', 'Club des Sables', 'Observatoire de Brume', 'Serre du Moulin', 'École des Deux-Rives',
  'Port de Kerval', 'Station d’épuration de Lignac', 'Ferme du Grand Orme', 'Hangar de Saint-Avel', 'Refuge du Col Noir', 'Cave de Montrieu', 'Château d’eau de Félines'];
const PANNES = {
  groupe: (devant) => {
    const b = LIEUX.map((l, i) => ['DEMO' + String(i + 1).padStart(2, '0'), l]);
    return dos('groupe', 'muette', 'rovers', devant || 'classe', b.map((x) => al('base:silent:*', 'critical', 540, x[0], 'la base ne diffuse plus depuis 60 s'))
      .concat(b.slice(0, 9).map((x) => al('qc:unreachable:*', 'critical', 420, x[0], 'contrôle impossible : aucune source connectée'))), b,
      { cause: cau('panne_groupe', 'tres_probable', [['groupe', 14, 40]]) });
  },
  muette: (o) => dos('simple', 'muette', 'rovers', 'classe', [al('base:silent:*', 'critical', 11520, 'DEMO21', 'la base ne diffuse plus depuis 60 s'),
    al('qc:unreachable:*', 'critical', 11400, 'DEMO21', 'contrôle impossible : aucune source connectée'), al('regle:muette:*', 'warning', 9720, 'DEMO21', 'absente depuis plus de 30 minutes')]
    .map((a) => Object.assign(a, { vue: !!(o && o.vu_par) })), [['DEMO21', 'Toit du gymnase de Rocheval']],
    Object.assign({ cause: cau('indecidable', '', [['source_absente', 11580]], ['telemetrie']) }, o)),
  // La même base, dont la Station rend compte : la cause est visible.
  sortie: () => dos('simple', 'muette', 'rovers', 'age', [al('base:silent:*', 'critical', 11520, 'DEMO21', 'la base ne diffuse plus depuis 60 s')], [['DEMO21', 'Toit du gymnase de Rocheval']],
    { cause: cau('sortie_ntrip', 'tres_probable', [['source_absente', 11580], ['telemetrie_fraiche', 20], ['recepteur_parle'], ['sortie_ailleurs']]) }),
  station: () => dos('simple', 'muette', 'rovers', 'niveau', [al('base:silent:*', 'critical', 900, 'DEMO22', 'la base ne diffuse plus depuis 60 s')], [['DEMO22', 'Halle de Pont-Rivet']],
    { cause: cau('station_coupee', 'tres_probable', [['source_absente', 960], ['telemetrie_arretee', 980]], ['sur_place']) }),
  position: () => dos('simple', 'position', 'degrade', 'age', [al('watch:moved:*', 'warning', 5000, 'DEMO23', 'antenne déplacée')], [['DEMO23', 'Silo de Marnay']],
    { cause: cau('position', 'tres_probable', [['changee', 7200], ['position', 124, -8]]) }),
  disque: (devant) => dos('simple', 'serveur', 'risque', devant || 'classe', [al('host:disk', 'critical', 7260, '', 'disque presque plein : 93 % utilisés, 6,1 Gio libres')], [], { cause: cau('service_hub', 'tres_probable') }),
  securite: () => dos('securite', 'securite', 'risque', 'classe', [al('securite:leurre:*', 'critical', 5400), al('securite:pare-feu:*', 'warning', 6000)]
    .concat(Array.from({ length: 1340 }, (_, i) => al(i % 7 ? 'securite:connexion:ip:*' : 'securite:connexion:compte:*', 'warning', 5000 - i))), []),
  retard: (devant) => dos('simple', 'flux', 'degrade', devant || 'age', [al('qc:latency:*', 'warning', 2700, 'DEMO33', 'latence de 4,2 s')], [['DEMO33', 'Phare de l’Anse Rouge']],
    { cause: cau('liaison_instable', 'possible', [['latence', 4200, 310]]) }),
  pirate: () => dos('inconnue', 'autre', 'degrade', 'classe', [al('?', 'warning', 1500, 'DEMO34', HOSTILE, { cle: 'zz:' + HOSTILE })], [['DEMO34', HOSTILE]]),
  appairage: (devant, vue) => dos('simple', 'demandes', 'admin', devant || 'dernier', [al('pairing:*', 'info', 93600, '', 'une Station demande à être reliée', { vue: !!vue })], []),
};
// Ce que le vrai hub déduit de l'état des dossiers et du réglage de l'escalade (src/routes_interne.c).
function deduire(r) {
  const e = r.escalade;
  for (const d of r.dossiers) for (const a of d.alertes) {
    const due = e && e.allumee && (a.niveau === 'critical' || (!e.critiques_seules && a.niveau === 'warning')), reste = due ? e.delai_min * 60 - a.ouverte_s : 0;
    if (a.deuxieme && a.deuxieme.fait) continue;
    a.deuxieme = !due || a.vue ? null : reste > 0 ? { fait: false, s: reste } : { fait: true, s: -reste };
  }
  const caches = r.autres.reduce((x, a) => x + a.n, 0);
  r.dossiers_ouverts = r.dossiers.length + caches;
  r.a_voir = r.dossiers.filter((d) => !d.vu).length + caches;
  r.vus_en_cours = r.dossiers.filter((d) => d.vu && (d.classe === 'rovers' || d.classe === 'risque') && d.famille !== 'securite').length;
  return r;
}
function reponse(dossiers, o) {
  return deduire(Object.assign({ calcule_le: '2026-12-27T06:04:00Z', suivies: 40, mes_bases: 40, alertes: dossiers.reduce((n, d) => n + d.n_alertes, 0), dossiers_ouverts: 0,
    a_voir: 0, vus_en_cours: 0, peut_acquitter: true, escalade: { allumee: true, delai_min: 30, critiques_seules: true },
    fiches: ['base-muette', 'certificat-expire', 'disque-plein', 'hub-lent', 'postgresql-arrete', 'restauration-complete', 'rovers-sans-correction', 'station-ne-se-reappaire-pas'],
    dossiers, autres: [], proches: null, revenus: [{ sorte: 'simple', ferme_s: 15300, n_bases: 1, bases: [{ nom: 'DEMO27', ident: 'Silo de Marnay' }], formes: [{ forme: 'base:silent:*', n: 1 }], cause: cau('station_coupee', 'tres_probable', [['redemarree', 15000]], [], 'station_redemarree') }],
    sans_alerte: [], n_revenus: 1, rien: [], n_rien: 0,
    pas_vu: [{ code: 'qualite', n: 6, sur: 40 }, { code: 'position', n: 17, sur: 40 }, { code: 'stations', n: 23, sur: 40 }, { code: 'sans_alerte', n: -1, sur: -1 }, { code: 'panne_totale', n: -1, sur: -1 }] }, o));
}
const CAS = {
  complet: () => reponse([PANNES.groupe('bases'), PANNES.muette({ proche: true }), PANNES.disque('age'), PANNES.securite(), PANNES.retard('age'), PANNES.pirate(), PANNES.appairage('vu'),
    PANNES.appairage('dernier', true)], { autres: [{ famille: 'flux', n: 7 }], proches: { n: 5, s: 95 }, rien: [{ forme: 'base:state:*', base: 'DEMO02' }], n_rien: 1,
    sans_alerte: [Object.assign(cau('service_hub', 'possible', [['telemetries_ensemble', 12, 4200]]), { n_bases: 12 })] }),
  causes: () => reponse([PANNES.sortie(), PANNES.station(), PANNES.position(), PANNES.retard('classe'), PANNES.appairage()]),
  groupe: () => reponse([PANNES.groupe(), PANNES.retard('classe'), PANNES.appairage()]),
  muette: () => reponse([PANNES.muette(), PANNES.retard('classe'), PANNES.appairage()]),
  disque: () => reponse([PANNES.disque(), PANNES.appairage()]),
  securite: () => reponse([PANNES.securite(), PANNES.retard('classe'), PANNES.appairage()]),
  rien: () => reponse([], { revenus: [], n_revenus: 0 }),
  vus: () => reponse([PANNES.muette({ vu_par: 'camille', vu_s: 10800 }), PANNES.appairage('dernier', true)]),
};
if (process.argv.includes('--exemple')) { console.log(JSON.stringify(CAS.complet())); process.exit(0); }

let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const faux = require('./vigie-bases-faux-hub.cjs');
const libres = process.argv.slice(2).filter((a, i, v) => !a.startsWith('--') && !(i > 0 && v[i - 1] === '--captures'));
const iCap = process.argv.indexOf('--captures');
const CAPTURES = iCap > 0 ? path.resolve(process.argv[iCap + 1]) : null;
const DIR = path.resolve(libres[0] || 'c/rtkc-hub/vigie');
const GEN = path.resolve(libres[1] || 'c/rtkc-hub/build/gen/vigie');

let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }

function hubNeuf(cas, role) {
  const h = { role: role || 'admin', cas, alertes: null, panne: 0, refus: 0, ecritures: [], enVol: 0, enVolMax: 0, sorties: [] };
  h.repondre = async (methode, p) => {
    if (methode === 'GET') {
      switch (p) {
        case '/api/v1/me': return { json: { id: 1, username: 'essai', role: h.role, auth: 'session' } };
        case '/api/v1/branding/name': return { json: { name: 'Hub d\'essai' } };
        case '/api/v1/branding': return { json: { tagline: '' } };
        case '/api/v1/demo/settings': return { json: { enabled: false, active: false } };
        case '/api/v1/overview': return { json: { bases: { active: h.cas.suivies }, alerts_open: {}, alerts_unacked: { critical: h.cas.dossiers.reduce((x, d) => x + d.n_non_vues, 0) } } };
        case '/api/v1/alerts': return h.alertes ? { json: h.alertes } : { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
        case ROUTE: return h.panne ? { status: 500, json: { error: 'panne', code: 'internal' } } : { json: h.cas };
        default: return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
      }
    }
    const refuse = h.ecritures.push(methode + ' ' + p) > h.refus && h.refus > 0;
    h.enVolMax = Math.max(h.enVolMax, ++h.enVol);
    await new Promise((f) => setTimeout(f, 5));
    h.enVol--;
    const id = Number((/^\/api\/v1\/alerts\/(\d+)\/ack$/.exec(p) || [])[1]);
    if (methode !== 'POST' || !id || refuse) return { status: 403, json: { error: 'interdit', code: 'forbidden' } };
    for (const d of h.cas.dossiers) for (const a of d.alertes) if (a.id === id && !a.vue) { a.vue = true; d.n_non_vues--; d.vu = !d.n_non_vues; d.vu_par = 'essai'; d.vu_s = 0; }
    deduire(h.cas);
    return { json: {} };
  };
  return h;
}

(async () => {
  assert.ok(fs.existsSync(path.join(GEN, 'pages.js')), 'liste des pages absente : make build/gen/vigie/pages.js');
  const srv = await faux.demarrer(DIR, GEN);
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [];
  async function ouvrir(h, o) {
    o = o || {};
    const ctx = await nav.newContext({ locale: 'fr-FR', timezoneId: 'Europe/Paris', viewport: { width: o.largeur || 1440, height: o.hauteur || 900 }, deviceScaleFactor: o.dpr || 1, serviceWorkers: 'block' });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', c.theme || 'dark'); localStorage.setItem('rtkc.daltonien', '0'); localStorage.setItem('rtkc.lang', c.langue || 'fr'); localStorage.setItem('rtkc.animations', 'off');
    }, { theme: o.theme, langue: o.langue });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url()), p = url.pathname;
      if (url.origin !== srv.url) { h.sorties.push(req.method() + ' ' + req.url()); return r.abort(); }
      if (p.startsWith('/vigie/') || p === '/geo/monde.json') return r.continue();
      const rep = await h.repondre(req.method(), p);
      return r.fulfill({ status: rep.status || 200, json: rep.json }).catch(() => {}); // page fermée entre-temps
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(8000);
    page.on('pageerror', (e) => erreurs.push(e.message));
    page.on('console', (m) => { if (m.type() === 'error' && !/Failed to load resource/.test(m.text())) erreurs.push('console : ' + m.text()); });
    await page.goto(srv.url + '/vigie/' + (o.page || 'a-faire.html'));
    const bloc = page.locator('[data-lang]:not([hidden])');
    await bloc.locator('main section.p').first().waitFor();
    return { page, bloc, dossiers: bloc.locator('.af-dossier'), dossier: (k) => bloc.locator('[data-dossier="' + k + '"]'),
      texte: async (sel) => (await bloc.locator(sel || 'main').innerText()).replace(/\s+/g, ' '), fermer: () => ctx.close() };
  }
  const contraste = (s, sel) => s.bloc.locator(sel).first().evaluate((e) => {
    const lire = (c) => (c.match(/[\d.]+/g) || []).map((v, i) => Number(v) * (c.startsWith('color(') && i < 3 ? 255 : 1)); // « color(srgb …) » : de 0 à 1
    const lum = (c) => c.slice(0, 3).map((v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); }).reduce((t, v, i) => t + v * [0.2126, 0.7152, 0.0722][i], 0);
    let f = e; while (f && lire(getComputedStyle(f).backgroundColor)[3] === 0) f = f.parentElement;
    const a = lum(lire(getComputedStyle(e).color)), b = lum(f ? lire(getComputedStyle(f).backgroundColor) : [255, 255, 255]);
    return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
  });

  try {
    for (const langue of ['fr', 'en']) {
      const fr = langue === 'fr', seule = PANNES.muette(), groupe = PANNES.groupe();
      groupe.cause = cau('panne_groupe', 'possible');
      seule.continuite.bases[0].mobiles = ['812'];
      const arret = dos('simple', 'serveur', 'rovers', 'classe', [al('host:container:caster','critical',90,'','test')], [],
        { continuite: { sessions: 0, mobiles: [], frais_s: 25, reseau_s: -1, bases: [] } });
      const caster = age => dos('caster', 'serveur', 'rovers', 'classe',
        [al('caster:down', 'critical', 80, '', 'test')], [],
        { continuite: { sessions: 4, frais_s: 25, reseau_s: age, bases: [] } });
      for (const x of [seule, groupe, arret, caster(1), caster(75)]) {
        const h = hubNeuf(reponse([x])), s = await ouvrir(h, { langue, largeur: 390 });
        const panneau = s.dossier(0).locator('.af-chronologie');
        await panneau.locator('summary').click();
        await panneau.locator('time').first().waitFor();
        const contenu = await panneau.innerText(), dates = await panneau.locator('time').allTextContents();
        eq(dates.join(), dates.slice().sort().join(), 'chronologie par date UTC');
        if (x === seule) ok(contenu.includes('DEMO21') && contenu.includes(fr ? 'réception actuelle inconnue' : 'current reception unknown'), 'une base seule');
        if (x === seule) ok(contenu.includes(fr ? '1 session mobile ouverte ' : '1 open rover session '), 'une seule session, au singulier');
        if (x === seule) eq(await panneau.locator('a[href="rovers.html#812"]').count(), 1, 'lien vers le mobile');
        if (x === arret) ok(contenu.includes('Caster · 0') && contenu.includes(fr ? 'arrêté ou malade' : 'stopped or unhealthy'), 'service arrêté');
        if (x === groupe) ok(contenu.includes(fr ? 'Cause commune non établie' : 'No common cause established'), 'simultanéité seule');
        if (x.sorte === 'caster') {
          eq(contenu.includes(fr ? 'Perte de visibilité' : 'Visibility lost'), x.continuite.reseau_s === 1, 'sonde et témoin récent');
          ok(contenu.includes('Caster · 4'), 'sessions ouvertes distinctes de la réception');
        }
        eq(h.ecritures.length, 0, 'aucun acquittement automatique');
        await s.fermer();
      }
    }
    { // Même nombre de dossiers, autre ordre. Ne pas déplacer le focus à la souris.
      const disque = PANNES.disque(), retard = PANNES.retard('age'), h = hubNeuf(reponse([disque, retard]));
      const s = await ouvrir(h);
      await s.dossier(1).locator('details').first().evaluate(e => { e.open = true; });
      await s.dossier(1).locator('button[data-vu]').focus();
      h.cas = reponse([PANNES.muette(), disque]);
      await s.page.evaluate(() => Vigie.rafraichir());
      await s.dossier(0).getByText(/DEMO21/).first().waitFor();
      await s.page.keyboard.press('Enter');
      await s.page.waitForTimeout(150);
      eq(h.ecritures, [], 'aucun autre dossier acquitté quand la sélection disparaît');
      eq(await s.dossier(1).locator('details[open]').count(), 0, 'le volet ne change pas de dossier');
      await s.fermer();
    }
    for (const langue of ['fr', 'en']) {
      const h = hubNeuf(CAS.disque()), s = await ouvrir(h, { langue });
      await s.page.route('**/alerts/*/ack', r => r.abort());
      await s.dossier(0).locator('button[data-vu]').click();
      await s.bloc.locator('main .msg').waitFor();
      const msg = await s.texte('main .msg');
      ok((langue === 'fr' ? /hub ne répond pas.*0.*sur 1/i : /hub is not responding.*0.*of 1/i).test(msg), msg);
      await s.fermer();
    }
    {
      const h = hubNeuf(CAS.groupe()), s = await ouvrir(h);
      const liste = h.cas.dossiers[0].alertes;
      await s.page.route('**/alerts/' + liste[0].id + '/ack', r => r.fulfill({ status: 404, json: { error: 'introuvable' } }));
      await s.dossier(0).locator('button[data-vu]').click();
      await s.bloc.locator('main .msg').waitFor();
      eq(h.ecritures.length, liste.length - 1, '404 isolé, tous les autres envois aboutissent');
      await s.fermer();
    }
    {
      const h = hubNeuf(CAS.muette()), nom = 'Z'.repeat(100);
      h.cas.dossiers[0].bases[0].nom = nom;
      const s = await ouvrir(h, { largeur: 390 });
      ok((await s.texte('.bilan-page')).includes(nom), 'nom entier dans le bandeau');
      eq(await s.page.evaluate(() => document.documentElement.scrollWidth), 390, 'nom long à 390 px');
      await s.fermer();
    }
    {
      const s = await ouvrir(hubNeuf(CAS.muette(), 'viewer'));
      await s.bloc.locator('main aside summary').click();
      ok(/selon vos droits/.test(await s.texte('main aside')), 'limites de visibilité de la cause');
      await s.fermer();
    }
    for (const role of ['owner', 'viewer']) {
      const panne = PANNES.muette();
      panne.cause = cau('horloge', 'possible');
      const s = await ouvrir(hubNeuf(reponse([panne]), role));
      const txt = await s.texte('[data-dossier="0"]');
      ok((role === 'owner' ? /personnes qui gèrent le hub/ : /administrateur/).test(txt) && !/remettez la machine/.test(txt), 'geste horloge adapté à ' + role);
      const groupe = await s.page.evaluate(r => VigieCauses.geste({ cause: 'panne_groupe' }, 'fr', '', r), role);
      ok(role === 'owner' ? groupe.includes('chez vous') : groupe.includes('administrateur'), 'geste collectif adapté');
      await s.fermer();
    }
    {
      const h = hubNeuf(CAS.muette()), s = await ouvrir(h);
      const attendu = h.cas.dossiers[0].alertes[0];
      const req = s.page.waitForRequest('**/alerts/' + attendu.id + '/ack');
      await s.dossier(0).locator('button[data-vu]').click();
      eq((await req).postDataJSON(), { niveau: attendu.niveau }, 'niveau affiché envoyé avec le clic');
      await s.bloc.locator('main .msg').waitFor();
      await s.fermer();
    }
    for (const langue of ['fr', 'en']) {
      const panne = dos('caster', 'caster', 'rovers', 'classe', [al('caster:down', 'critical', 120)], []);
      const fichier = dos('simple', 'caster', 'risque', 'classe', [al('caster:fichier_refuse', 'warning', 60)], []);
      const proche = dos('simple', 'caster', 'risque', 'dernier', [al('caster:taille_fichiers', 'warning', 40)], []);
      const trop = dos('simple', 'caster', 'risque', 'niveau', [al('caster:lot_incomplet', 'critical', 30)], []);
      const s = await ouvrir(hubNeuf(reponse([panne, fichier, trop, proche]), 'operator'), { langue });
      const liens = s.dossier(0).locator('.af-liens a');
      eq(await liens.first().getAttribute('href'), 'serveur.html#services', langue + ' : premier geste sur le service');
      eq(await liens.first().innerText(), langue === 'fr' ? 'Vérifier le service caster' : 'Check the caster service', 'geste explicite');
      eq(await liens.last().getAttribute('href'), 'caster.html', 'les réglages restent accessibles');
      eq(await s.dossier(1).locator('.af-liens a[href="serveur.html#services"]').count(), 0, 'un fichier refusé ne signale pas un service arrêté');
      eq(await s.dossier(1).locator('.etq').first().textContent(), langue === 'fr' ? 'Fichiers du caster' : 'Caster files',
        langue + ' : un fichier refusé garde la rubrique des fichiers');
      eq(await s.dossier(0).locator('.etq').first().textContent(), langue === 'fr' ? 'Rovers touchés' : 'Rovers affected',
        langue + ' : le service arrêté garde sa rubrique');
      for (const [i, mots] of [[3, ['ajouter des comptes', 'adding more accounts']], [2, ['lot précédent', 'previous files']]]) {
        const d = s.dossier(i);
        eq(await d.locator('.etq').first().textContent(), langue === 'fr' ? 'Fichiers du caster' : 'Caster files',
          langue + ' : la rubrique et la gravité sont distinctes');
        eq((await d.innerText()).includes(langue === 'fr' ? 'avertissement' : 'warning'), i === 3,
          langue + ' : seul le seuil de taille est un avertissement');
        eq(await d.locator('.af-liens a').first().getAttribute('href'), 'caster.html', langue + ' : taille des fichiers');
        eq(await d.locator('.af-liens a[href="caster.html"]').count(), 1, langue + ' : une seule entrée dans les réglages');
        eq(await d.locator('.af-liens a[href^="/manuel?"]').count(), 1, langue + ' : le manuel reste disponible');
        eq((await d.innerText()).includes(mots[langue === 'fr' ? 0 : 1]), true, langue + ' : geste sur la taille');
      }
      await s.fermer();
    }
    { // 1. tous les dossiers, en français
      const h = hubNeuf(CAS.complet()), s = await ouvrir(h);
      eq(await s.dossiers.count(), 8, 'un article par dossier');
      const tout = await s.texte();
      ok(/^Cette page suit des règles écrites par nous : ce n’est pas un modèle de langue\. Elle peut se tromper, et n’envoie rien à une IA extérieure\. En savoir plus$/.test((await s.texte('main aside')).trim()), 'en haut : ce que c\'est, dit honnêtement, en deux phrases');
      await s.bloc.locator('main aside summary').click();
      ok(/un lien choisi d’avance vers la fiche ou le chapitre du manuel\..*pas encore éprouvées sur un vrai réseau.*propose une cause quand les mesures suffisent.*sinon elle dit qu’elle ne peut pas trancher.*même cause est dite sur l’Accueil et sur la page de la base/.test(await s.texte('main aside')), 'et le reste derrière « En savoir plus »');
      ok(/^14 dossiers à voir · d’abord : panne de groupe, 14 bases, critique · 1[\s\u202f]3\d\d alertes ouvertes · calculé à 7 h 04$/.test((await s.texte('.bilan-page')).trim()) &&
        await s.bloc.locator('.bilan-page').getAttribute('data-etat') === 'err', 'bandeau : combien, par quoi commencer, rouge quand c\'est critique');
      ok(await s.bloc.locator('main aside').evaluate((a, d) => a.getBoundingClientRect().bottom <= document.querySelector('[data-lang]:not([hidden]) .af-dossier').getBoundingClientRect().top), 'et avant le premier dossier');
      ok(!/tout va bien|cause probable/i.test(tout), 'la page ne dit ni que tout va bien, ni une « cause probable » sans dire si elle est sûre');
      const g = await s.texte('[data-dossier="0"]');
      ok(/Panne de groupe : 14 bases muettes ensemble/.test(g) && /14 des 40 bases suivies sont devenues muettes à moins de 10 minutes d’intervalle\./.test(g) && /au moins 2 bases et 30 %/.test(g), 'panne de groupe : le nombre et la règle du hub');
      ok(/Pourquoi en premier : des rovers peuvent être privés de corrections en ce moment\. Le dossier suivant est aussi urgent, mais touche moins de bases\./.test(g), 'le premier dit pourquoi il est premier');
      ok(/DEMO01 « Mairie de Valombre ».*et 8 autres/.test(g), 'six bases nommées, les autres comptées');
      ok(/Premier geste : regardez sur la page Bases si d’autres bases émettent encore\./.test(g), 'panne de groupe : le premier geste');
      const m = await s.texte('[data-dossier="1"]');
      ok(/^Base muette : DEMO21 Rovers touchés critique · depuis 3 h 12 « Toit du gymnase de Rocheval » Cause : je ne peux pas trancher : courant, internet, sortie NTRIP ou câble du récepteur.*Premier geste : vérifiez que la Station est sous tension/.test(m), 'une seule base : son nom dans le titre, la cause ou le doute, puis le premier geste');
      ok(/Pourquoi ici :/.test(m), 'les autres disent pourquoi ils sont là');
      ok(/Aussi : Base que le contrôle qualité ne lit plus · Base muette depuis plus de 30 minutes/.test(m) && !/Aussi : [^·]*Base muette ·/.test(m), 'la ligne grise ne répète pas le titre');
      ok(/^Corrections en retard : DEMO33 /.test(await s.texte('[data-dossier="4"]')), 'corrections en retard : la base est nommée dans le titre');
      const dis = await s.texte('[data-dossier="2"]'), sec = await s.texte('[data-dossier="3"]');
      ok(/Risque d’arrêt/.test(dis) && /Pourquoi ici : le hub peut s’arrêter ou perdre des données\./.test(dis) && /Premier geste : faites de la place depuis la page Serveur/.test(dis), 'disque plein : son urgence et son geste');
      ok(/Sécurité critique/.test(sec) && /Pourquoi ici : quelqu’un essaie peut-être d’entrer dans le hub\. Le dossier suivant est moins urgent : une base ou un calcul marche mal\./.test(sec), 'sécurité : une autre raison que le disque, et pourquoi avant le suivant');
      ok(/1[\s\u202f]342 alertes de sécurité/.test(await s.texte('[data-dossier="3"]')) && !/\d+\.\d+\.\d+\.\d+/.test(tout), 'sécurité : un dossier, un compteur, aucune adresse');
      ok(/et 7 autres dossiers : liaison des bases/.test(tout) && /5 bases sont devenues muettes en 1 min/.test(m), 'dossiers non montrés comptés ; bases muettes ensemble dites, dans le premier de leurs dossiers');
      eq(await s.bloc.locator('#af-pas-vu-fr li').count(), 5, 'ce que la page n\'a pas pu voir est listé');
      ok(/17 bases sur 40 sans position mesurée/.test(await s.texte('#af-pas-vu-fr')), 'avec ses nombres');
      ok(/Alertes refermées dans les dernières 24 heures 1 Le hub ne sait pas si quelqu’un est intervenu\. Base muette DEMO27 « Silo de Marnay » Cause \(très probable\) : la Station s’est arrêtée puis a redémarré : courant coupé, ou redémarrage\. il y a 4 h 15/.test(tout) && /1 alerte ouverte qui ne demande rien/.test(tout), 'alertes refermées et lignes de journal : à part');
      ok(/Déjà vus, encore ouverts 1 Une Station demande à être reliée · information · depuis 26 h · vu par essai à 7 h 03/.test(tout), 'dossier déjà vu : une ligne visible, avec qui et quand');
      eq(await s.dossier(0).locator('.af-liens a').evaluateAll((v) => v.map((a) => a.getAttribute('href'))), ['/manuel/incidents/rovers-sans-correction', '/manuel?lang=fr#base-muette', 'accueil.html', 'sessions.html'], 'liens d\'une panne de groupe');
      eq(await s.dossier(1).locator('.af-liens a').evaluateAll((v) => v.map((a) => a.getAttribute('href'))), ['/manuel/incidents/base-muette', '/manuel?lang=fr#base-muette', 'accueil.html', 'base.html#DEMO21'], 'liens d\'une base muette');
      ok(/Chapitre du manuel : Base muette/.test(m) && /Toutes les bases muettes, sur l’Accueil/.test(m), 'le chapitre est nommé, et l\'Accueil les montre toutes');
      // La cause : avec sa certitude, ce qui la montre, ce qui manque ; ce que la page ne sait pas est dit.
      ok(/Ce que je sais : le caster ne la reçoit plus depuis 3 h 13\. Il manque, pour trancher : le compte rendu de la Station/.test(m), 'base muette sans compte rendu : ce qui est su, et ce qui manque');
      ok(/Cause \(très probable\) : une même panne extérieure a coupé ces bases ensemble/.test(g) && (g.match(/10 minutes d’intervalle/g) || []).length === 1, 'panne de groupe : la cause, sans répéter le fait');
      ok(/Cause \(possible\) : la liaison internet de la Station marche mal\. Ce qui le montre : les corrections ont 4,2 s de retard \(310 ms d’habitude\)/.test(await s.texte('[data-dossier="4"]')), 'corrections en retard : « possible » est dit, avec les nombres');
      ok(!/Cause/.test(await s.texte('[data-dossier="3"]')) && !/Cause/.test(await s.texte('[data-dossier="5"]')) && !/Cause/.test(await s.texte('[data-dossier="6"]')), 'sécurité, alerte inconnue, demande : aucune cause inventée');
      ok(/Vu sans aucune alerte .*Cause \(possible\) : la machine du hub.*12 Stations ont cessé de rendre compte ensemble, il y a 1 h 10/.test(await s.texte('#af-sans-alerte-fr')), 'une panne sans alerte est dite à part');
      eq(await s.dossier(3).locator('.af-liens a').evaluateAll((v) => v.map((a) => a.getAttribute('href'))), ['/manuel?lang=fr#alertes-de-securite', 'alertes.html'], 'liens de la sécurité : le passage exact du manuel');
      eq(await s.dossier(2).locator('.af-liens a').evaluateAll((v) => v.map((a) => a.getAttribute('href'))), ['/manuel/incidents/disque-plein', '/manuel?lang=fr#exploitation', 'serveur.html'], 'liens du disque : la page Serveur, qui sait nettoyer');

      // 2. texte hostile
      const p = await s.texte('[data-dossier="5"]');
      ok(p.includes('« ' + HOSTILE + ' »') && p.includes('« zz:' + HOSTILE + ' »'), 'texte hostile : montré tel quel, entre guillemets');
      await s.dossier(5).locator(':scope > details > summary').click();
      await s.dossier(5).locator('details li').first().waitFor();
      ok((await s.texte('[data-dossier="5"] > details')).includes(HOSTILE), 'message hostile : montré tel quel');
      eq([await s.page.evaluate(() => window.pirate), await s.bloc.locator('main img, main script').count()], [undefined, 0], 'et rien n\'est exécuté ni créé');

      // 3. « J'ai vu » : ce que cela arrête, le nombre exact, seulement les alertes affichées
      const v0 = await s.texte('[data-dossier="0"]');
      const regle = await s.texte('.af-vu-regle');
      ok(/J’ai vu ces 23 alertes Les 23 alertes à voir de ce dossier \(liste ci-dessus\)\. La deuxième personne sera prévenue à 7 h 25 \(23 alertes\) : ce bouton l’évite\./.test(v0), 'le bouton dit combien, et le message qu\'il évite');
      ok(/La deuxième personne a déjà été prévenue à 4 h 24 \(2 alertes\) : ce bouton n’y change rien\./.test(m) && !/l’évite/.test(m), 'message déjà parti : dit, sans promettre de l\'arrêter');
      ok(/fait la même chose que « Acquitter » sur la page Alertes : vos collègues verront que vous vous en occupez, et ces alertes quittent le compteur de la cloche\. Cela ne répare rien\./.test(regle), '« J\'ai vu » vaut « Acquitter », dit');
      eq([await s.bloc.locator('.af-vu-regle').count(), await s.dossier(0).locator('.af-vu-regle').count()], [1, 1], 'dit une fois, près du premier bouton');
      ok(/Les 200 premières alertes à voir de ce dossier \(liste ci-dessus\), sur 1[\s\u202f]342\. .*\(1 alerte\)/.test(sec), 'sécurité : 200 par clic, une seule critique');
      ok(/Cette alerte n’envoie pas de message à la deuxième personne/.test(await s.texte('[data-dossier="4"]')), 'avertissement : aucun message à la deuxième personne, dit');
      ok(!/appel(le)? (pas |de )?la deuxième personne/.test(tout), 'un message n\'est pas un appel');
      eq(h.ecritures, [], 'ouvrir la page n\'écrit rien');
      const attendus = h.cas.dossiers[0].alertes.map((a) => 'POST /api/v1/alerts/' + a.id + '/ack');
      h.cas.dossiers[0].alertes.push(al('base:silent:*', 'critical', 1, 'DEMO35', 'arrivée après l\'affichage')); // pas dans la page
      h.cas.dossiers[0].n_alertes++; h.cas.dossiers[0].n_non_vues++;
      await s.dossier(0).locator('button[data-vu]').click();
      await s.bloc.locator('main .msg').waitFor();
      ok(/23 alertes marquées comme vues\./.test(await s.texte('main .msg')), 'le nombre fait est dit');
      eq(h.ecritures.slice().sort(), attendus.slice().sort(), 'chaque alerte affichée est envoyée une fois, et aucune autre');
      ok(h.enVolMax <= 4, 'quatre envois à la fois au plus');
      ok(/J’ai vu cette alerte/.test(await s.texte('[data-dossier="0"]')) && !h.cas.dossiers[0].vu, 'l\'alerte arrivée après reste à voir');
      ok(await s.dossier(5).locator(':scope > details').evaluate((d) => d.open), 'une liste dépliée le reste');
      eq(h.sorties, [], 'aucune requête vers l\'extérieur');
      await s.fermer();
    }
    { // les causes visibles : la preuve, la suite précise, l'anglais ; un code inconnu n'est pas montré
      const h = hubNeuf(CAS.causes()), s = await ouvrir(h);
      const a = await s.texte('[data-dossier="0"]'), b = await s.texte('[data-dossier="1"]'), c = await s.texte('[data-dossier="2"]');
      ok(/Cause \(très probable\) : la Station marche, mais sa sortie NTRIP n’envoie rien à ce hub/.test(a) && /rendu compte il y a 20 s : elle a du courant et internet ; son récepteur lui envoie bien des données ; une sortie de la Station est connectée, peut-être à un autre serveur\./.test(a), 'sortie NTRIP : la cause et ses preuves');
      ok(/Premier geste : dans la Station, ajoutez ou réactivez la sortie NTRIP vers ce hub, avec le point de montage DEMO21\./.test(a) && !/sous tension/.test(a), 'et le premier geste est celui de cette cause');
      ok(/la Station n’a plus de courant, plus d’internet, ou son logiciel est arrêté\..*Il manque, pour en être sûr : un regard sur place/.test(b), 'Station coupée : courant et internet ne se distinguent pas d\'ici, dit');
      ok(/Cause \(très probable\) : antenne déplacée, ou position enregistrée fausse\. Ce qui le montre : une personne a changé cette base dans le hub il y a 2 h ; position calculée à 12,4 cm de la référence\./.test(c), 'antenne : l\'écart mesuré, et qui a changé la base');
      h.cas.dossiers[0].cause = { cause: 'zorglub', certitude: 'tres_probable', precision: null, preuves: [{ code: '<img>', n: 1, sur: 1 }], manque: ['constructor'] };
      h.cas.dossiers[1].cause = { cause: 'constructor', certitude: 'toString', precision: null, preuves: [], manque: [] };
      await s.bloc.locator('[data-actualiser]').click();
      await s.dossier(0).locator('.af-cause').waitFor({ state: 'detached' });
      ok(!/zorglub|constructor|undefined|<img>/.test(await s.texte()), 'un code que la page ne connaît pas n\'est pas montré');
      await s.fermer();
      const e = await ouvrir(hubNeuf(CAS.causes()), { langue: 'en' }), t = (await e.texte()).replace(/“[^”]*”/g, '');
      ok(/Cause \(very likely\): the Station works, but its NTRIP output sends nothing to this hub/.test(t) && /computed position 12\.4 cm from the reference/.test(t) && !/[«»éèàçêù]|undefined/i.test(t), 'anglais : causes et nombres, aucun texte français');
      await e.fermer();
    }
    { // 4. refus en cours de route
      const h = hubNeuf(CAS.muette()); h.refus = 1;
      const s = await ouvrir(h);
      ok(/d’abord : base muette \(DEMO21\), critique/.test(await s.texte('.bilan-page')) && /prévenue à 4\u00a0h\u00a024/.test(await s.dossier(0).innerText()), 'bandeau : la base à voir d\'abord ; une heure ne se coupe pas en fin de ligne');
      await s.dossier(0).locator('button[data-vu]').click();
      await s.bloc.locator('main .msg[role="alert"]').waitFor();
      ok(/1 alerte marquée comme vue, sur 3\. Refusé par le hub pour les autres : interdit/.test(await s.texte('main .msg')), 'refus du hub : le nombre vraiment fait, et la raison');
      ok(await s.bloc.locator('main .msg').evaluate((m) => { const b = m.getBoundingClientRect(); return b.top >= 0 && b.bottom <= window.innerHeight; }), 'et le refus est sous les yeux');
      ok(/J’ai vu ces 2 alertes/.test(await s.texte('[data-dossier="0"]')) && await s.dossier(0).locator('button[data-vu]').isEnabled(), 'le reste peut être renvoyé');
      await s.fermer();
    }
    { // 5. rien à signaler, et une panne de lecture
      const h = hubNeuf(CAS.rien()), s = await ouvrir(h);
      const t = await s.texte();
      ok(/0 dossier à voir · 0 alerte ouverte · calculé à 7 h 04/.test(t) && /Rien à signaler parmi ce que j’ai pu voir/.test(t) && /Ce que je n’ai pas pu voir/.test(t) && !/tout va bien/i.test(t), 'aucun dossier : « rien à signaler parmi ce que j\'ai pu voir »');
      h.panne = 1;
      await s.bloc.locator('[data-actualiser]').click();
      await s.bloc.locator('[data-reessayer]').waitFor();
      ok(/ne veut pas dire qu’il n’y a rien à faire/.test(await s.texte()) && !/Rien à signaler/.test(await s.texte()), 'lecture en panne : dite, jamais « rien à signaler »');
      h.panne = 0; h.cas = CAS.disque();
      await s.bloc.locator('[data-reessayer]').click();
      await s.dossiers.first().waitFor();
      ok(/Disque du hub presque plein/.test(await s.texte('[data-dossier="0"]')) && await s.dossier(0).locator('a[href="/manuel/incidents/disque-plein"]').count() === 1, 'réessayer : le dossier du disque et sa fiche');
      h.cas.fiches = [];
      await s.bloc.locator('[data-actualiser]').click();
      await s.dossier(0).locator('a[href^="/manuel/incidents/"]').waitFor({ state: 'detached' });
      ok(await s.dossier(0).locator('a[href="/manuel?lang=fr#exploitation"]').count() === 1, 'fiches absentes de l\'installation : pas proposées, le manuel reste');
      await s.fermer();
    }
    { // 6. droits : lecteur, propriétaire
      const l = await ouvrir(hubNeuf(Object.assign(CAS.muette(), { peut_acquitter: false }), 'viewer'));
      eq([await l.bloc.locator('button[data-vu]').count(), /Un opérateur ou un administrateur peut marquer/.test(await l.texte())], [0, true], 'lecteur : aucun bouton « J\'ai vu », et pourquoi');
      await l.fermer();
      const cas = Object.assign(CAS.muette(), { peut_acquitter: false, escalade: null });
      cas.dossiers[0].formes.unshift({ forme: 'watch:moved:*', n: 1 });
      const p = await ouvrir(hubNeuf(cas, 'owner'));
      eq(await p.dossier(0).locator('.af-liens a').evaluateAll((v) => v.map((a) => a.getAttribute('href'))), ['/manuel/incidents/base-muette', '/manuel?lang=fr#position-absolue', 'accueil.html', 'base.html#DEMO21'],
        'propriétaire : pas de lien vers une page qui lui est fermée');
      ok(await p.bloc.locator('.subs a[href="a-faire.html"]').count() === 1, 'propriétaire : la page est dans son menu');
      await p.fermer();
      const o = await ouvrir(hubNeuf(reponse([dos('simple', 'serveur', 'risque', 'dernier', [al('host:backup:offsite', 'warning', 99999, '', 'essai')], [])]), 'operator'));
      eq(await o.dossier(0).locator('.af-liens a[href="sauvegarde.html"]').count(), 0, 'opérateur : pas de lien vers la page réservée à l\'administrateur');
      await o.fermer();
    }
    { // message à la deuxième personne : éteint, étendu aux avertissements, en retard, demain
      const h = hubNeuf(CAS.muette()); h.cas.escalade.allumee = false;
      deduire(h.cas); h.cas.dossiers.forEach((d) => d.alertes.forEach((a) => { a.deuxieme = null; }));
      const s = await ouvrir(h), relire = async () => {
        const avant = await s.bloc.locator('[id^="af-vu"]').first().innerText();
        await s.bloc.locator('[data-actualiser]').click();
        await s.page.waitForFunction((x) => document.querySelector('[data-lang]:not([hidden]) [id^="af-vu"]').innerText !== x, avant);
        return s.texte('[data-dossier="0"] [id^="af-vu"]');
      };
      ok(/Prévenir une deuxième personne est éteint sur ce hub/.test(await s.texte('.af-vu-regle')) && !/deuxième personne/.test(await s.texte('[data-dossier="0"] [id^="af-vu"]')), 'deuxième personne éteinte : dit une fois');
      h.cas.escalade = { allumee: true, delai_min: 5, critiques_seules: false };
      deduire(h.cas);
      ok(/a déjà été prévenue à 4 h 27 \(3 alertes\)/.test(await relire()) && /\(1 alerte\)/.test(await s.texte('[data-dossier="1"]')), 'étendu aux avertissements : comptés aussi');
      h.cas.dossiers[0].alertes.forEach((a) => { a.deuxieme = { fait: false, s: 0 }; });
      const t = await relire();
      ok(/La deuxième personne devrait être prévenue d’un instant à l’autre \(3 alertes\) : ce bouton peut encore l’éviter\./.test(t) && !/déjà|sera prévenue/.test(t), 'délai dépassé, message pas encore parti : dit');
      h.cas.dossiers[0].alertes.forEach((a, i) => { a.deuxieme = i ? { fait: false, s: 86400 } : { fait: true, s: 86400 }; });
      ok(/a déjà été prévenue hier à 7 h 04 \(1 alerte\).*sera prévenue demain à 7 h 04 \(2 alertes\)/.test(await relire()), 'hier et demain sont dits');
      await s.fermer();
    }
    { // tout est vu, une base est encore en panne
      const h = hubNeuf(CAS.vus()), s = await ouvrir(h), t = await s.texte();
      ok(/0 nouveau dossier · 1 déjà vu, encore en panne · 4 alertes ouvertes/.test(t) && await s.bloc.locator('.bilan-page').getAttribute('data-etat') === 'warn', 'tout vu, une base encore muette : le bandeau reste orange et le dit');
      ok(/Base muette : DEMO21 · critique · depuis 3 h 12 · vu par camille à 4 h 04/.test(t) && !/Premier geste/.test(t), 'la panne vue reste lisible sans rien déplier : titre, niveau, durée, qui et quand');
      await s.bloc.locator('[data-vu-ligne="0"] > summary').click();
      ok(/Premier geste : vérifiez/.test(await s.texte('[data-dossier="0"]')) && await s.dossier(0).locator('button').count() === 0, 'dépliée : le dossier entier, sans bouton');
      h.cas.dossiers.shift(); deduire(h.cas);
      await s.bloc.locator('[data-actualiser]').click();
      await s.bloc.locator('.bilan-page:not([data-etat])').waitFor();
      ok(/0 nouveau dossier · 1 déjà vu, encore ouvert/.test(await s.texte('.bilan-page')), 'plus de panne : bandeau neutre');
      await s.fermer();
    }
    { // 7. menu et Index
      const s = await ouvrir(hubNeuf(CAS.rien()), { page: 'alertes.html' });
      const sous = await s.bloc.locator('.subs a').evaluateAll((as) => as.map((a) => a.getAttribute('href') + ' ' + a.textContent.trim()));
      ok(sous.includes('a-faire.html À faire') && sous.includes('alertes-seuils.html Seuils et escalade'), 'menu Alertes : « À faire » (deux clics)');
      eq(await s.bloc.locator('#al-par-panne').count(), 0, 'page Alertes illisible : pas de lien « par panne »');
      await s.bloc.locator('button.fonctions').click();
      ok(await s.bloc.locator('dialog.index-fonctions a[href="a-faire.html"]').count() > 0, 'Index des fonctions : « À faire » y est');
      await s.fermer();
    }
    for (const [langue, texte] of [['fr', 'Voir par panne, le plus urgent d’abord'], ['en', 'View by failure, most urgent first']]) for (const n2 of [2, 12]) { // de la page Alertes vers celle-ci
      const h = hubNeuf(CAS.rien()); h.alertes = Array.from({ length: n2 }, (_, i) => ({ id: i + 1, key: 'base:silent:DEMO' + i, level: 'critical', source: 'poller', message: 'essai', opened_at: '2026-12-27T05:00:00Z', acked_at: i ? null : '2026-12-27T05:10:00Z', resolved_at: null }));
      const s = await ouvrir(h, { page: 'alertes.html', langue }), l = s.bloc.locator('#al-par-panne a');
      eq([await l.innerText(), await l.getAttribute('href'), await s.bloc.locator('#al-par-panne').evaluate((e) => !!(e.compareDocumentPosition(e.closest('.g').querySelector('section.c8')) & Node.DOCUMENT_POSITION_FOLLOWING))],
        [texte, 'a-faire.html', true], 'page Alertes (' + langue + ', ' + n2 + ' ouvertes) : lien « par panne » avant la liste');
      if (langue === 'fr' && n2 === 2) { await l.click(); await s.bloc.locator('.af-quoi').waitFor(); ok(true, 'et il mène ici'); }
      await s.fermer();
    }
    { // 8. clavier seul
      const h = hubNeuf(CAS.muette()), s = await ouvrir(h);
      const vus = [];
      const actif = () => s.page.evaluate(() => { const e = document.activeElement; return { cle: e.getAttribute('data-vu') !== null ? 'vu' + e.getAttribute('data-vu') : e.tagName === 'SUMMARY' && e.closest('.af-dossier') ? 'liste' : e.getAttribute('href') || e.tagName,
        visible: getComputedStyle(e).outlineStyle !== 'none' || getComputedStyle(e).boxShadow !== 'none' }; });
      for (let i = 0; i < 80 && !vus.includes('vu0'); i++) {
        await s.page.keyboard.press('Tab');
        const a = await actif();
        vus.push(a.cle);
        if (a.cle === 'liste' || a.cle === 'vu0') ok(a.visible, 'clavier : « ' + a.cle + ' » montre qu\'il a la main');
        if (a.cle === 'liste') { await s.page.keyboard.press('Enter'); await s.dossier(0).locator('details li').first().waitFor(); }
      }
      const rang = (x) => vus.indexOf(x);
      ok(rang('/manuel/incidents/base-muette') >= 0 && rang('/manuel/incidents/base-muette') < rang('liste') && rang('liste') < rang('vu0'), 'clavier : fiche, liste, puis « J\'ai vu », dans l\'ordre de lecture');
      await s.page.keyboard.press('Enter');
      await s.bloc.locator('main .msg').waitFor();
      eq(h.ecritures.length, 3, 'clavier : « J\'ai vu » marche avec Entrée');
      ok(await s.dossier(0).locator('button').count() === 0 && await s.page.evaluate(() => document.activeElement.className) === 'msg', 'le dossier vu n\'a plus de bouton, et le clavier passe au résultat');
      await s.fermer();
    }
    { // 9. anglais
      const s = await ouvrir(hubNeuf(CAS.complet()), { langue: 'en' });
      const t = (await s.texte()).replace(/“[^”]*”/g, '');
      ok(/Group failure: 14 bases silent together/.test(t) && /Why first: rovers may be without corrections right now/.test(t) && /it is not a language model\. It can be wrong/.test(t) && /What I could not see/.test(t), 'anglais : titres et explications');
      ok(/14 of the 40 monitored bases went silent within 10 minutes of each other\./.test(t) && /1,342 security alerts/.test(t) && /4 h 15 min ago/.test(t) && /for 26 h/.test(t), 'anglais : phrase, milliers et durées à l\'anglaise');
      ok(/The second person will be warned at 07:25 \(23 alerts\): this button prevents it\./.test(t) && /was already warned at 04:24 \(2 alerts\): this button does not change that\./.test(t), 'anglais : heures à l\'anglaise');
      ok(/Silent base: DEMO21 Rovers affected critical/.test(t) && /First step: check that the Station has power and internet/.test(t), 'anglais : titre d\'une base et premier geste');
      ok(!/[«»éèàçêù]|undefined|alerte |dossier|all is well/i.test(t), 'anglais : aucun texte français ni « undefined »');
      ok(/Incident sheet \(in French\)/.test(t) && await s.dossier(0).locator('a[href="/manuel?lang=en#silent-base"]').count() === 1, 'anglais : fiche dite en français, manuel anglais');
      await s.dossier(0).locator(':scope > details > summary').click();
      await s.dossier(0).locator('details li').first().waitFor();
      ok(/written by the hub, in French/.test(await s.texte('[data-dossier="0"]')) && await s.dossier(0).locator('details li [lang="fr"]').count() === 23, 'anglais : messages français dits et marqués comme tels');
      await s.fermer();
    }
    for (const largeur of [1440, 390]) for (const theme of ['dark', 'light']) { // 10. mise en page et lisibilité
      const s = await ouvrir(hubNeuf(CAS.complet()), { largeur, hauteur: largeur === 390 ? 844 : 900, theme });
      if (largeur === 390) ok(await s.bloc.locator('.af-dossier h3').first().evaluate((e) => e.getBoundingClientRect().bottom <= window.innerHeight), 'téléphone, ' + theme + ' : le premier dossier est visible sans faire défiler');
      await s.bloc.locator('.af-vu-ligne > summary').first().click();
      for (const x of await s.bloc.locator('.af-dossier summary').all()) await x.click();
      const quoi = (largeur === 390 ? 'téléphone' : 'ordinateur') + ', ' + (theme === 'dark' ? 'sombre' : 'clair');
      ok(await s.page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), quoi + ' : pas de défilement en travers');
      const c = [];
      for (const sel of ['.af-dossier h3', '.af-dossier p', '.af-cause div', '.af-liens a', '.af-dossier [id^="af-vu"]', '.af-dossier details li span span', '#af-pas-vu-fr li', 'button[data-vu]', '.bilan-page', '.af-quoi', '.af-vu-ligne > summary span span']) c.push([sel, await contraste(s, sel)]);
      ok(c.every((x) => x[1] >= 4.5), quoi + ' : contraste des textes de 4,5 au moins (' + c.map((x) => x[1].toFixed(1)).join(', ') + ')');
      if (largeur === 390) ok((await s.bloc.locator('.af-liens a, button[data-vu]').evaluateAll((v) => v.filter((e) => e.getBoundingClientRect().height).map((e) => e.getBoundingClientRect().height))).every((x) => x >= 40), quoi + ' : liens et boutons assez hauts pour un doigt');
      await s.fermer();
    }
    for (const cas of ['groupe', 'muette', 'disque', 'securite', 'vus']) for (const langue of ['fr', 'en']) { // téléphone : ce qui compte est sur le premier écran
      const s = await ouvrir(hubNeuf(CAS[cas]()), { largeur: 390, hauteur: 844, langue });
      const bas = await s.bloc.locator(cas === 'vus' ? '.af-vu-ligne > summary' : '.af-dossier h3').first().evaluate((e) => Math.round(e.getBoundingClientRect().bottom));
      ok(bas <= 844, 'téléphone, ' + cas + ', ' + langue + ' : titre du premier dossier sur le premier écran (' + bas + ' px sur 844)');
      await s.fermer();
    }
    if (CAPTURES) {
      fs.mkdirSync(CAPTURES, { recursive: true });
      const vues = [['causes', 1440, 'light'], ['causes', 390, 'light'], ['causes', 1440, 'dark', 'en'], ['groupe', 1440, 'dark'], ['groupe', 390, 'light'], ['muette', 1440, 'light'], ['muette', 390, 'dark'], ['disque', 1440, 'dark'], ['securite', 1440, 'light'], ['securite', 390, 'dark'], ['rien', 1440, 'light'], ['rien', 390, 'light'],
        ['complet', 1440, 'dark', 'en']];
      for (const [cas, largeur, theme, langue] of vues) {
        const s = await ouvrir(hubNeuf(CAS[cas]()), { largeur, hauteur: largeur === 390 ? 844 : 900, theme, langue, dpr: 2 });
        if (cas === 'muette') { await s.dossier(0).locator(':scope > details > summary').click(); await s.dossier(0).locator('details li').first().waitFor(); }
        await s.page.evaluate(() => document.fonts.ready);
        await s.page.waitForTimeout(400);
        await s.page.screenshot({ path: path.join(CAPTURES, ['a-faire', cas, largeur === 390 ? 'telephone' : 'ordinateur', theme === 'dark' ? 'sombre' : 'clair'].concat(langue || []).join('-') + '.png'), fullPage: true });
        await s.fermer();
      }
    }
    eq(erreurs, [], 'aucune erreur dans la page');
  } finally {
    await nav.close();
    await srv.fermer();
  }
  console.log('test-hub-vigie-a-faire : ' + n + ' contrôles, tout est bon');
})().catch((e) => { console.error('ÉCHEC ' + e.message); process.exit(1); });
