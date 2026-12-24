// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Bases › Rapports de qualité » de l'interface Vigie (/vigie/bases-qualite.html), dans Chromium,
// contre un FAUX hub sur 127.0.0.1 : les fichiers de la page sont les vrais, les réponses de l'API sont
// fabriquées ici avec la forme des vraies routes. Les critères et les raisons viennent des sources du hub
// (src/rapport_qualite.c) : un code ajouté sans texte dans la page fait échouer l'essai.
// Aucune requête ne sort de 127.0.0.1 : toute autre adresse est coupée et comptée comme une faute.
// Usage : node scripts/test-hub-vigie-rapport-qualite.cjs [dossier vigie] [dossier build/gen/vigie] [--captures DOSSIER]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const faux = require('./vigie-bases-faux-hub.cjs');

const libres = process.argv.slice(2).filter((a, i, v) => !a.startsWith('--') && !(i > 0 && v[i - 1] === '--captures'));
const iCap = process.argv.indexOf('--captures');
const CAPTURES = iCap > 0 ? path.resolve(process.argv[iCap + 1]) : null;
const DIR = path.resolve(libres[0] || 'c/rtkc-hub/vigie');
const GEN = path.resolve(libres[1] || 'c/rtkc-hub/build/gen/vigie');
const SRC = fs.readFileSync(path.resolve(DIR, '..', 'src', 'rapport_qualite.c'), 'utf8');
const CRITERES = Array.from(SRC.match(/CRITERES\[MH_RQ_N\] = \{([^}]*)\}/)[1].matchAll(/"(\w+)"/g)).map((m) => m[1]);
const RAISONS = Array.from(new Set(Array.from(SRC.matchAll(/conclure\([^;]*;/g)).flatMap((m) => Array.from(m[0].matchAll(/"(\w+)"/g)).map((x) => x[1]))));
const R = '/api/v1/quality-reports';
const JOUR = '2026-12-23', VEILLE = '2026-12-22';

let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }

function critere(id, plus) {
  const horaire = id === 'signal' || id === 'computed_position';
  return Object.assign({ id, result: 'passed', reason: null, unit: horaire ? 'hour' : 'minute', threshold: null, bad: 0, longest: 0, longest_at: null, worst: null, worst_at: null,
    measured_unit: id === 'computed_position' ? 'hour' : 'minute', measured: id === 'computed_position' ? 24 : 1440, expected: id === 'computed_position' ? 24 : 1440, undecided: 0 }, plus);
}
function rapport(jour, verdict, plus) {
  return { day: jour, verdict, computed_at: '2026-12-24T00:20:00Z', version: 1, criteria: CRITERES.map((id) => critere(id, (plus || {})[id])) };
}
function hubNeuf(role) {
  const h = { role: role || 'admin', enabled: false, illisible: false, rapports: {}, ecritures: [], lectures: [], sorties: [], panne: {}, sans: 0, nonSuivies: 0 };
  h.remplir = () => {
    h.enabled = true;
    h.rapports = {
      BONNE: [rapport(JOUR, 'passed', { computed_position: { result: 'not_checked', reason: 'ppp_off', measured: 0, expected: 0 } }), rapport(VEILLE, 'failed', { crc: { result: 'failed', reason: 'beyond_threshold', threshold: 0.01, worst: 0.034, worst_at: 61, bad: 20, longest: 3, longest_at: 60 } })],
      LENTE: [rapport(JOUR, 'failed', { latency: { result: 'failed', reason: 'beyond_threshold', threshold: 2000, worst: 9000, worst_at: 185, bad: 5, longest: 5, longest_at: 181 },
        signal: { result: 'failed', reason: 'beyond_threshold', bad: 1, longest: 1, longest_at: 5, details: { multipath_m: { worst: 0.41, worst_at: 5, threshold: 0.3 }, slips_per_1000: { worst: 0.2, worst_at: 3, threshold: 1 }, completeness: { worst: 0.985, worst_at: 7, threshold: 0.95 } } } })],
      DEMI: [rapport(JOUR, 'unknown', { stream: { result: 'unknown', reason: 'partly_measured', measured: 720 } })],
    };
    return h;
  };
  h.repondre = (methode, p, corps, q) => {
    if (h.panne[p]) return { status: 500, json: { error: 'panne', code: 'internal' } };
    const items = (jour) => Object.keys(h.rapports).flatMap((mp) => h.rapports[mp].filter((r) => r.day === jour).map((r) => ({ mountpoint: mp, verdict: r.verdict, computed_at: r.computed_at, results: Object.fromEntries(r.criteria.map((c) => [c.id, c.result])) })));
    if (methode === 'GET') {
      h.lectures.push(p + q);
      const base = /^\/api\/v1\/bases\/([^/]+)\/quality-reports$/.exec(p);
      if (base) return h.rapports[base[1]] ? { json: { mountpoint: base[1], items: h.rapports[base[1]] } } : { status: 404, json: { error: 'base inconnue', code: 'not_found' } };
      switch (p) {
        case '/api/v1/me': return { json: { id: 1, username: 'essai', role: h.role, auth: 'session' } };
        case '/api/v1/branding/name': return { json: { name: 'Hub d\'essai' } };
        case '/api/v1/branding': return { json: { tagline: '' } };
        case '/api/v1/demo/settings': return { json: { enabled: false, active: false } };
        case '/api/v1/overview': return { json: { bases: {}, alerts_open: {}, alerts_unacked: {} } };
        case R: {
          const jours = Array.from(new Set(Object.values(h.rapports).flat().map((r) => r.day))).sort().reverse();
          const jour = new URLSearchParams(q).get('day') || jours[0] || null;
          const compte = (j, v) => items(j).filter((i) => i.verdict === v).length;
          return { json: { enabled: h.enabled, default_enabled: false, since: h.enabled ? '2026-12-23' : null, setting_unreadable: h.illisible,
            rules: { latency_ms: 2000, crc: 0.01, score: 50, announced_m: 0.05, multipath_m: 0.3, slips_per_1000: 1, completeness: 0.95, consecutive_min: 5, total_min: 15, coverage: 0.95, signal_hour_min: 30, ppp_solutions_min: 3, ppp_share: 0.8, catch_up_days: 7 },
            day: jour, days: jours.map((j) => ({ day: j, passed: compte(j, 'passed'), failed: compte(j, 'failed'), unknown: compte(j, 'unknown') })), not_followed: h.nonSuivies, without_report: h.sans,
            items: items(jour).sort((a, b) => ['failed', 'unknown', 'passed'].indexOf(a.verdict) - ['failed', 'unknown', 'passed'].indexOf(b.verdict)) } };
        }
        default: return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
      }
    }
    h.ecritures.push([methode, p, corps]);
    if (methode === 'PUT' && p === R && h.role === 'admin') { h.enabled = corps.enabled; h.illisible = false; return { json: { enabled: h.enabled } }; }
    return { status: 403, json: { error: 'interdit', code: 'forbidden' } };
  };
  return h;
}

(async () => {
  assert.ok(fs.existsSync(path.join(GEN, 'pages.js')), 'liste des pages absente : make build/gen/vigie/pages.js');
  eq([CRITERES.length, RAISONS.length], [7, 8], 'les 7 critères et les 8 raisons de src/rapport_qualite.c sont lus');
  const srv = await faux.demarrer(DIR, GEN);
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [];
  async function ouvrir(h, o) {
    o = o || {};
    const ctx = await nav.newContext({ locale: 'fr-FR', viewport: { width: o.largeur || 1440, height: o.hauteur || 900 }, serviceWorkers: 'block' });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', c.theme || 'dark'); localStorage.setItem('rtkc.daltonien', '0'); localStorage.setItem('rtkc.lang', c.langue || 'fr'); localStorage.setItem('rtkc.animations', 'off');
    }, { theme: o.theme, langue: o.langue });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url()), p = url.pathname;
      if (url.origin !== srv.url) { h.sorties.push(req.method() + ' ' + req.url()); return r.abort(); }
      if (p.startsWith('/vigie/') || p === '/geo/monde.json') return r.continue();
      const rep = h.repondre(req.method(), p, req.postData() ? JSON.parse(req.postData()) : null, url.search);
      return r.fulfill({ status: rep.status || 200, json: rep.json });
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(8000);
    page.on('pageerror', (e) => erreurs.push(e.message));
    page.on('console', (m) => { if (m.type() === 'error' && !/Failed to load resource/.test(m.text())) erreurs.push('console : ' + m.text()); });
    await page.goto(srv.url + '/vigie/' + (o.page || 'bases-qualite.html'));
    const bloc = page.locator('[data-lang]:not([hidden])');
    await bloc.locator('main section.p').first().waitFor();
    return { page, bloc, inter: bloc.locator('#reglage .interrupteur'), ligne: (mp) => bloc.locator('[data-ligne="' + mp + '"]'),
      lignes: () => bloc.locator('[data-ligne]').evaluateAll((es) => es.map((e) => e.getAttribute('data-ligne'))),
      ouvrirBase: async (mp) => { await bloc.locator('[data-base="' + mp + '"]').click(); await bloc.locator('#detail [data-critere]').first().waitFor(); },
      texte: async (sel) => (await bloc.locator(sel || 'main').innerText()).replace(/\s+/g, ' '), fermer: () => ctx.close() };
  }

  try {
    { // 1. hub neuf : éteint ; allumer, couper
      const h = hubNeuf(), s = await ouvrir(h);
      eq([await s.inter.getAttribute('role'), await s.inter.getAttribute('aria-checked'), await s.inter.getAttribute('aria-label')], ['switch', 'false', 'Rapport journalier par base : coupé'], 'hub neuf : les rapports sont coupés');
      const gris = await s.inter.evaluate((e) => getComputedStyle(e).backgroundColor);
      ok(/Éteint d’origine/.test(await s.texte('#reglage')) && /Rapports éteints/.test(await s.texte('#jour')), 'et la page le dit');
      ok(/Verdana/.test(await s.bloc.locator('#reglage .rgx').evaluate((e) => getComputedStyle(e).fontFamily)), 'texte en Verdana');
      const regles = await s.texte('#regles');
      ok(/Aucune moyenne de la journée/.test(regles) && /5 minutes mauvaises de suite, ou à 15 dans la journée/.test(regles) && /plus de 2 000 ms/.test(regles) && /1,0 %/.test(regles) &&
        /0,050 m/.test(regles) && /0,30 m/.test(regles) && /95 % de mesures/.test(regles) && /5 minutes mauvaises ou non mesurées de suite, ou 15 dans la journée, donnent au moins « ne peut pas juger »/.test(regles) && /80 % des solutions/.test(regles), 'les critères sont écrits, avec les valeurs du hub');
      eq(h.ecritures, [], 'ouvrir la page n\'écrit rien');
      await s.inter.click();
      await s.bloc.locator('#reglage .interrupteur[data-on="true"]').waitFor();
      eq(h.ecritures, [['PUT', R, { enabled: true }]], 'l\'interrupteur allume les rapports');
      ok(/Rapports activés/.test(await s.texte('#reglage [data-msg]')) && /Pas encore de rapport/.test(await s.texte('#jour')), 'allumés, aucun rapport encore : dit');
      ok(await s.inter.evaluate((e) => getComputedStyle(e).backgroundColor) !== gris, 'l\'interrupteur allumé change de couleur');
      await s.inter.click();
      await s.bloc.locator('#reglage .interrupteur[data-on="false"]').waitFor();
      eq(h.ecritures[1], ['PUT', R, { enabled: false }], 'et les coupe');
      eq(h.sorties, [], 'aucune requête vers l\'extérieur');
      await s.fermer();
    }
    { // 2. un jour : liste, filtres, détail, autre jour, CSV
      const h = hubNeuf().remplir(); h.nonSuivies = 2; h.sans = 1;
      const s = await ouvrir(h);
      eq(await s.lignes(), ['LENTE', 'DEMI', 'BONNE'], 'les échecs d\'abord');
      ok(/échoué.*Latence : échoué · Qualité des signaux : échoué/.test(await s.texte('[data-ligne="LENTE"]')), 'échec : les critères en cause sont nommés');
      ok(/ne peut pas juger.*Flux reçu : ne peut pas juger/.test(await s.texte('[data-ligne="DEMI"]')), 'ne peut pas juger : le critère qui manque est nommé');
      ok(/réussi.*Non contrôlé : Position calculée \(PPP\)/.test(await s.texte('[data-ligne="BONNE"]')), 'réussi : ce qui n\'est pas contrôlé est dit');
      ok(/1 base suivie n’a pas encore de rapport/.test(await s.texte('#jour')) && /2 bases sans contrôle qualité/.test(await s.texte('#jour')), 'bases sans rapport : comptées');
      eq(await s.bloc.locator('[data-filtre]').allInnerTexts().then((x) => x.map((y) => y.replace(/\s+/g, ' ').trim())), ['Toutes 3', 'échoué 1', 'ne peut pas juger 1', 'réussi 1'], 'filtres et comptes');
      await s.bloc.locator('[data-filtre="unknown"]').click();
      eq(await s.lignes(), ['DEMI'], 'filtre « ne peut pas juger »');
      await s.bloc.locator('[data-filtre=""]').click();
      eq(await s.bloc.locator('a[data-csv]').getAttribute('href'), R + '.csv?day=' + JOUR, 'CSV du jour affiché');
      await s.ouvrirBase('LENTE');
      eq(await s.page.evaluate(() => document.activeElement.id), 'detail', 'le détail prend le focus');
      eq(await s.bloc.locator('#detail [data-critere]').evaluateAll((es) => es.map((e) => e.getAttribute('data-critere'))), CRITERES, 'chaque critère est montré');
      ok(/échoué.*au-delà du seuil.*Pire valeur 9 000 ms à 03:05 UTC.*Seuil 2 000 ms.*Minutes mauvaises 5 \(la plus longue suite 5 min, dès 03:01 UTC\).*1 440 sur 1 440 min/.test(await s.texte('[data-critere="latency"]')), 'latence : pire valeur, heure, seuil, durée');
      ok(/Multitrajet 0,41 m à 05:00 UTC \(seuil 0,30 m\).*Données reçues 98,5 % à 07:00 UTC/.test(await s.texte('[data-critere="signal"]')), 'signaux : pire heure de chaque mesure');
      await s.bloc.locator('#detail [data-fermer]').click();
      eq(await s.bloc.locator('#detail').count(), 0, 'détail fermé');
      await s.ouvrirBase('BONNE');
      await s.bloc.locator('[data-histo="' + VEILLE + '"]').click();
      await s.bloc.locator('[data-ligne="LENTE"]').waitFor({ state: 'detached' });
      ok(/Pire valeur 3,40 % à 01:01 UTC/.test(await s.texte('[data-critere="crc"]')), 'jour précédent : son rapport');
      eq(await s.bloc.locator('#bq-jour').inputValue(), VEILLE, 'et la liste suit le même jour');
      await s.bloc.locator('#bq-jour').selectOption(JOUR);
      await s.ligne('LENTE').waitFor();
      ok(h.lectures.includes(R + '?day=' + JOUR), 'choisir un jour le relit au hub');
      eq(h.ecritures, [], 'lire n\'écrit rien');
      await s.fermer();
    }
    { // 3. chaque raison a un texte, dans les deux langues ; anglais sans français
      const lots = [RAISONS.slice(0, CRITERES.length), RAISONS.slice(-CRITERES.length)];
      eq(new Set(lots.flat()).size, RAISONS.length, 'toutes les raisons sont montrées');
      for (const [langue, lot] of [['fr', lots[0]], ['fr', lots[1]], ['en', lots[0]], ['en', lots[1]]]) {
        const h = hubNeuf().remplir();
        h.rapports.LENTE[0].criteria.forEach((c, i) => Object.assign(c, { result: lot[i] === 'beyond_threshold' ? 'failed' : 'unknown', reason: lot[i] }));
        const s = await ouvrir(h, { langue });
        await s.ouvrirBase('LENTE');
        const t = await s.texte();
        ok(RAISONS.concat(CRITERES).every((c) => c === 'score' || c === 'signal' || c === 'stream' || c === 'crc' || c === 'latency' || !t.includes(c)) && !/undefined|null|NaN/.test(t), langue + ' : aucun code brut dans la page');
        if (langue === 'en') ok(!/[«»]|échoué|réussi|seuil|minutes mauvaises|jour/i.test(t) && /cannot judge/.test(t), 'anglais : aucun texte français');
        await s.fermer();
      }
    }
    { // 4. pannes et réglage illisible
      const h = hubNeuf().remplir(); h.enabled = false; h.illisible = true;
      const s = await ouvrir(h);
      ok(/illisible : les rapports sont coupés/.test(await s.texte('#reglage')), 'réglage illisible : dit');
      eq((await s.lignes()).length, 3, 'éteints : les anciens rapports restent lisibles');
      await s.fermer();
      h.panne[R] = 1;
      const p = await ouvrir(h);
      ok(/Donnée inconnue/.test(await p.texte()) && !/réussi(?!,)/.test(await p.texte('main section.p')), 'panne de lecture : dite, aucun verdict inventé');
      await p.fermer();
    }
    for (const role of ['operator', 'viewer', 'owner']) { // 5. droits
      const s = await ouvrir(hubNeuf(role).remplir());
      eq([await s.inter.getAttribute('role'), (await s.lignes()).length], ['img', 3], role + ' : lecture, pas de réglage');
      ok(/réservé à l’administrateur/.test(await s.texte('#reglage')), role + ' : la page dit pourquoi');
      await s.fermer();
    }
    for (const role of ['admin', 'owner']) { // 6. deux clics : Bases, puis Rapports de qualité ; Index
      const s = await ouvrir(hubNeuf(role).remplir(), { page: 'bases-qualite.html' });
      const sous = await s.bloc.locator('.subs a').evaluateAll((as) => as.map((a) => [a.getAttribute('href'), a.textContent.trim()]));
      ok(sous.some((l) => l[0] === 'bases-qualite.html' && l[1] === 'Rapports de qualité'), role + ' : menu Bases › Rapports de qualité (deux clics)');
      await s.bloc.locator('button.fonctions').click();
      eq(await s.bloc.locator('dialog.index-fonctions a[href="bases-qualite.html"]').count(), 1, role + ' : dans l\'Index');
      await s.fermer();
    }
    { // 7. téléphone : rien ne dépasse, même avec un détail ouvert
      const s = await ouvrir(hubNeuf().remplir(), { largeur: 390, hauteur: 844 });
      await s.ouvrirBase('LENTE');
      ok(await s.page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), 'téléphone (390 px) : pas de défilement en travers');
      const petits = await s.bloc.locator('main button:not(.interrupteur), main a, main select').evaluateAll((es) => es.filter((e) => e.getBoundingClientRect().height < 43.5).map((e) => e.outerHTML.slice(0, 80)));
      eq(petits, [], 'téléphone : boutons d\'au moins 44 px');
      await s.fermer();
    }
    if (CAPTURES) {
      fs.mkdirSync(CAPTURES, { recursive: true });
      for (const largeur of [1440, 390]) {
        const s = await ouvrir(hubNeuf().remplir(), { largeur, theme: largeur === 390 ? 'light' : 'dark' });
        await s.ouvrirBase('LENTE');
        await s.page.screenshot({ path: path.join(CAPTURES, 'rapports-' + largeur + '.png'), fullPage: true });
        await s.fermer();
      }
    }
    eq(erreurs, [], 'aucune erreur dans la page');
  } finally {
    await nav.close();
    await srv.fermer();
  }
  console.log('test-hub-vigie-rapport-qualite : ' + n + ' contrôles, tout est bon');
})().catch((e) => { console.error('ÉCHEC ' + e.message); process.exit(1); });
