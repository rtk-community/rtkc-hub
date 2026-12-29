// SPDX-License-Identifier: AGPL-3.0-or-later
// Panneau « Bases couvertes » de Réseau › Météo et ionosphère (/vigie/meteo.html#bases), dans Chromium.
// Contrôlé ici :
//   - Open-Meteo éteint (état d'origine), autre source, ou hub sans cette route : ni panneau, ni compteur ; éteint,
//     la page ne demande même pas la liste ;
//   - allumé : « N bases couvertes sur M » dans le bandeau et le panneau, une phrase par état d'une base, bases
//     distantes à part, budget et sa formule, mention d'origine seulement si une valeur est montrée ;
//   - source suspendue, en pause, en panne ou à bout de quota : la liste ne promet aucun relevé, et emploie les
//     mêmes phrases que la fiche d'une base ;
//   - une base sans accord n'a jamais de valeur ; filtre « sans accord », suite de la liste ;
//   - rappel : une fenêtre, un seul envoi, rien si l'on annule ; coupé, la page dit pourquoi et où l'allumer ;
//     jamais d'accord donné depuis cette page ; un opérateur ou un lecteur lit et filtre, sans pouvoir prévenir ;
//   - Système › Données : le réglage « Prévenir le propriétaire » dit qu'il permet aussi ce rappel ;
//   - anglais, 390 px, quatre palettes : rien ne dépasse.
// Aucune requête ne sort de 127.0.0.1, aucun service météo n'est contacté. Deux façons de le lancer :
//   node scripts/test-hub-vigie-meteo-bases.cjs DOSSIER_VIGIE DOSSIER_PAGES_JS [--captures DOSSIER]
//     faux hub : vrais fichiers de Vigie, réponses fabriquées ;
//   node scripts/test-hub-vigie-meteo-bases.cjs --hub http://127.0.0.1:PORT --mdp MDP --couvertes N --locales M
//     vrai hub C, préparé par c/rtkc-hub/tools/essai_vigie_ui.py : le compteur, puis dix relectures (le script
//     Python compte les requêtes reçues par le faux serveur météo).
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const attribution = require('./vigie-attribution-meteo.cjs');
const { URL_HUB, mention } = require('./vigie-meteo-inclus.cjs');

const args = {}, libres = [];
for (let i = 2; i < process.argv.length; i++) { if (process.argv[i].startsWith('--')) args[process.argv[i].slice(2)] = process.argv[++i]; else libres.push(process.argv[i]); }
const NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const B = '/api/v1/meteo/bases', RAPPEL = '/api/v1/meteo/accord/rappel', SRC = '/api/v1/meteo/sources/settings', ETAT = '/api/v1/meteo/sources/status';

let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }
const plat = async (l) => (await l.innerText()).replace(/\s+/g, ' ').trim();

// ---- faux hub : mêmes règles que src/routes_meteo_bases.c pour les comptes, le filtre et les pages.
const base = (mountpoint, o) => Object.assign({ mountpoint, consent: true, has_owner: true, has_position: true, served: true, latest: null, stale_age_s: null, reason: null }, o);
const VALEUR = { t_valid: 1798106400, age_s: 2400, p_hpa: 1001.5, t_c: 7.25, rh_pct: null };
const PETITE = () => [
  base('AAAA', { latest: VALEUR }), base('BBBB', { stale_age_s: 18600, reason: 'x' }), base('CCCC', { reason: 'x' }), base('DDDD', { has_position: false, served: false, reason: 'x' }),
  base('EEEE', { consent: false, served: false, reason: 'x' }), base('FFFF', { consent: false, served: false, reason: 'x' }), base('GGGG', { consent: false, has_owner: false, served: false, reason: 'x' })];
function hub(o) {
  const h = Object.assign({ role: 'admin', allume: true, module: 'open-meteo', route: true, bases: PETITE(), distantes: 2, quota: 24, cases: 3, etat: 'en_attente', url: 'http://127.0.0.1:9/?a={lat}&b={lon}', lectures: [], ecritures: [], sorties: [],
    rappel: { owners: 2, reachable: 2, due: 2, next_in_s: 0, interval_days: 7, blocked: null, sending: false, last: null } }, o);
  h.repondre = (methode, url, corps) => {
    const p = url.pathname;
    if (methode !== 'GET') {
      h.ecritures.push({ methode, chemin: p, corps });
      if (p === RAPPEL && h.role === 'admin') { h.rappel = Object.assign({}, h.rappel, { sending: true, blocked: 'sending' }); return { status: 202, json: { owners: h.rappel.due } }; }
      return { status: 403, json: { error: 'refus', code: 'forbidden' } };
    }
    h.lectures.push(p + url.search);
    if (p === '/api/v1/me') return { json: { id: 1, username: 'essai', role: h.role, auth: 'session' } };
    if (p === '/api/v1/branding/name') return { json: { name: 'Hub d\'essai' } };
    if (p === '/api/v1/branding') return { json: { tagline: '' } };
    if (p === '/api/v1/demo/settings') return { json: { enabled: false, active: false } };
    if (p === '/api/v1/overview') return { json: { bases: {}, alerts_open: {}, alerts_unacked: {} } };
    if (p === SRC) return { json: { enabled: h.allume, local: !!h.local, consent_required: !h.local, active_modules: h.allume ? [h.module] : [], grid_deg: 0.1, refresh_s: 3600, max_age_s: 10800, retention_days: 30, setting_unreadable: false,
      modules: [{ id: 'open-meteo', name: 'Open-Meteo', active: h.allume, included_server: !!h.local, settings: { url: h.url, rate_per_min: 1, daily_quota: h.quota } }] } };
    if (p === ETAT) return { json: { enabled: h.allume, local: !!h.local, consent_required: !h.local, modules: [{ id: 'open-meteo', state: h.allume ? h.etat : 'eteint', calls_today: 0, daily_quota: h.quota, last_data_age_s: null }] } };
    if (p === '/api/v1/bases-settings') return { json: { journal: false, notify_owner: false, setting_unreadable: false } };
    if (p === B && h.route) {
      const q = url.searchParams, limite = Number(q.get('limit') || 500), apres = q.get('after') || '';
      const vues = h.bases.filter((b) => q.get('without_consent') !== 'true' || !b.consent);
      const reste = vues.filter((b) => b.mountpoint > apres), page = reste.slice(0, limite);
      const accords = h.bases.filter((b) => b.consent || h.local), max = Math.floor(h.quota * 0.9 * 10800 / 86400);
      return { json: { enabled: true, local: !!h.local, consent_required: !h.local, module: 'open-meteo', grid_deg: 0.1, counts: { local: h.bases.length, remote: h.distantes, consent: h.bases.filter((b) => b.consent).length, covered: accords.filter((b) => b.has_position).length,
        no_owner: h.bases.filter((b) => !b.has_owner).length, cells: h.cases, cells_served: Math.min(h.cases, max) }, calls_per_day_needed: h.cases * 8, daily_quota: h.quota, cells_max: max, cadence_s: 10800,
      bases: page, total: vues.length, next: reste.length > limite ? page[page.length - 1].mountpoint : null, reminder: h.rappel, attribution: mention(h.url) } };
    }
    return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
  };
  return h;
}

async function fauxHub() {
  const DIR = path.resolve(libres[0] || 'c/rtkc-hub/vigie'), GEN = path.resolve(libres[1] || 'c/rtkc-hub/build/gen/vigie');
  assert.ok(fs.existsSync(path.join(GEN, 'pages.js')), 'liste des pages absente : make build/gen/vigie/pages.js');
  const srv = await require('./vigie-bases-faux-hub.cjs').demarrer(DIR, GEN);
  const nav = await chromium.launch(NAVIGATEUR), erreurs = [];
  async function ouvrir(h, o) {
    o = o || {};
    const ctx = await nav.newContext({ locale: 'fr-FR', viewport: { width: o.largeur || 1440, height: 900 }, serviceWorkers: 'block', deviceScaleFactor: o.dpr || 1 });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', c.theme || 'dark'); localStorage.setItem('rtkc.daltonien', c.daltonien ? '1' : '0'); localStorage.setItem('rtkc.lang', c.langue || 'fr');
    }, { theme: o.theme, daltonien: o.daltonien, langue: o.langue });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url());
      if (url.origin !== srv.url) { h.sorties.push(req.url()); return r.abort(); }
      if (url.pathname.startsWith('/vigie/') || url.pathname === '/geo/monde.json') return r.continue();
      const rep = h.repondre(req.method(), url, req.postData());
      return r.fulfill({ status: rep.status || 200, json: rep.json });
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(8000);
    page.on('pageerror', (e) => erreurs.push(e.message));
    page.on('console', (m) => { if (m.type() === 'error' && !/Failed to load resource/.test(m.text())) erreurs.push('console : ' + m.text()); });
    await page.goto(srv.url + '/vigie/meteo.html' + (o.ancre || ''));
    const bloc = page.locator('[data-lang]:not([hidden])');
    await bloc.locator('[data-mt="bandeau"]').waitFor();
    const panneau = bloc.locator('[data-mt="bases"]');
    return { page, bloc, panneau, bandeau: bloc.locator('[data-mt="bandeau"]'), ligne: (mp) => panneau.locator('[data-mt-base="' + mp + '"]'),
      noms: () => panneau.locator('[data-mt-base]').evaluateAll((ls) => ls.map((l) => l.getAttribute('data-mt-base'))),
      relire: () => page.evaluate(() => window.Vigie.rafraichir()), fermer: () => ctx.close() };
  }
  const deborde = (s) => s.page.evaluate(() => document.documentElement.scrollWidth - window.innerWidth);
  try {
    // ---- 1. rien tant que ce n'est pas allumé, ni sur un hub plus ancien
    for (const [quoi, o, lue] of [['Open-Meteo éteint (état d\'origine)', { allume: false }, 0], ['hub réglé sur une autre source', { module: 'autre-module' }, 0], ['hub sans cette route', { route: false }, 1]]) {
      const h = hub(o), s = await ouvrir(h);
      eq([await s.panneau.count(), await s.bloc.locator('[data-mt-compteur]').count()], [0, 0], quoi + ' : ni panneau ni compteur');
      eq(h.lectures.filter((l) => l.startsWith(B)).length, lue, quoi + ' : ' + (lue ? 'une lecture, sans réponse' : 'la liste n\'est même pas demandée'));
      eq(h.ecritures, [], quoi + ' : aucune écriture');
      await s.fermer();
    }

    // ---- 2. allumé : compteur, états, budget
    {
      const h = hub(), s = await ouvrir(h, { ancre: '#bases' });
      await s.panneau.waitFor();
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.id), 'bases', 'raccourci meteo.html#bases : le panneau prend le focus');
      ok((await plat(s.bandeau)).includes('1 partie sur 1 · 3 bases couvertes sur 7'), 'bandeau : « 3 bases couvertes sur 7 », sans compter le panneau comme une partie');
      eq(await plat(s.panneau.locator('[data-mt-compte]')), '3 bases couvertes sur 7 · 3 cases · 24 appels par jour', 'panneau : bases, cases, appels par jour');
      eq(await s.noms(), ['AAAA', 'BBBB', 'CCCC', 'DDDD', 'EEEE', 'FFFF', 'GGGG'], 'liste : toutes les bases locales');
      eq(await plat(s.ligne('AAAA')), 'AAAA oui 1 001,5 hPa · 7,3 °C 24/12 10:00 UTC 40 min Ouvrir la fiche', 'base avec valeur : pression, température, heure et âge ; l\'humidité absente n\'est pas inventée');
      for (const [mp, phrase] of [['BBBB', 'Dernière analyse trop ancienne (5 h 10).'], ['CCCC', 'Aucune valeur encore. La première arrive au prochain relevé.'], ['DDDD', 'La base n’a pas de position enregistrée.'],
        ['EEEE', 'non Le propriétaire n’a pas donné son accord.'], ['GGGG', 'sans propriétaire Cette base n’a pas de propriétaire : personne ne peut donner l’accord.']]) {
        const t = await plat(s.ligne(mp));
        ok(t.includes(phrase) && !/hPa/.test(t), mp + ' : « ' + phrase + ' », aucun chiffre');
      }
      eq(await s.ligne('EEEE').locator('a').getAttribute('href'), 'base.html#EEEE', 'chaque ligne mène à la fiche de la base');
      ok((await plat(s.panneau.locator('[data-mt-distantes]'))).startsWith('2 bases distantes : non concernées'), 'bases distantes : à part, non concernées');
      const budget = await plat(s.panneau.locator('[data-mt-budget]'));
      ok(budget.includes('3 cases × 8 relevés par jour') && budget.includes('Votre quota de 24 par jour porte 2 cases') && budget.includes('partie entière de 0,9 × quota du jour × cadence ÷ 86 400'), 'budget : le vrai nombre de cases, et la formule');
      ok(budget.includes('ce relevé régulier n’existe pas encore'), 'budget : la page ne promet pas un relevé qui n\'existe pas encore');
      ok((await plat(s.panneau.locator('[data-mt-budget-trop]'))).includes('1 case ne serait pas relevée.'), 'quota trop petit : dit, avec le nombre de cases');
      await attribution.presente(s.panneau, 'liste avec une valeur', null);
      ok(true, 'mention d\'origine présente avec une valeur');

      // Filtre, depuis le bandeau : le geste suivant.
      h.lectures.length = 0;
      await s.bandeau.getByRole('button', { name: 'Voir les 3 bases sans accord', exact: true }).click();
      await s.ligne('AAAA').waitFor({ state: 'detached' });
      eq(await s.noms(), ['EEEE', 'FFFF', 'GGGG'], 'filtre : les seules bases sans accord');
      ok(h.lectures.some((l) => l.startsWith(B) && l.includes('without_consent=true')), 'filtre : fait par le hub, pas sur la partie déjà lue');
      await attribution.absente(s.panneau, 'liste filtrée sans aucune valeur');
      ok((await plat(s.bandeau)).includes('3 bases couvertes sur 7'), 'filtre : le compteur ne change pas');
      await s.relire();
      await s.page.waitForTimeout(200);
      eq(await s.noms(), ['EEEE', 'FFFF', 'GGGG'], 'filtre : gardé à la relecture');
      await s.panneau.getByRole('button', { name: 'Voir toutes les bases', exact: true }).click();
      await s.ligne('AAAA').waitFor();
      eq(h.ecritures, [], 'lire et filtrer : aucune écriture');

      // Rappel : annuler n'envoie rien ; confirmer envoie UN POST, sans aucun accord.
      const dlg = s.bloc.locator('.dlg'), bouton = s.panneau.getByRole('button', { name: 'Prévenir les 2 propriétaires sans accord', exact: true });
      await bouton.click();
      await dlg.waitFor();
      const td = await plat(dlg);
      ok(td.includes('Ce n’est pas un accord') && td.includes('un seul courriel, quel que soit le nombre de ses bases') && td.includes('au plus un rappel tous les 7 jours'), 'fenêtre : ce qui part, et ce que ce n\'est pas');
      eq(await s.page.evaluate(() => document.activeElement.textContent.trim()), 'Annuler', 'fenêtre : ouverte sur « Annuler »');
      await dlg.getByRole('button', { name: 'Annuler', exact: true }).click();
      await dlg.waitFor({ state: 'detached' });
      eq(h.ecritures, [], 'annuler : rien n\'est envoyé');
      await bouton.click();
      await dlg.getByRole('button', { name: 'Envoyer', exact: true }).click();
      await s.panneau.locator('[data-mt-rappel="sending"]').waitFor();
      eq(h.ecritures, [{ methode: 'POST', chemin: RAPPEL, corps: null }], 'envoyer : un seul POST, celui du rappel ; aucun accord donné');
      h.rappel = { owners: 2, reachable: 2, due: 0, next_in_s: 604000, interval_days: 7, blocked: 'recent', sending: false, last: { at: 1798106400, sent: 2, failed: 0 } };
      await s.panneau.locator('[data-mt-dernier-rappel]').waitFor();
      ok((await plat(s.panneau.locator('[data-mt-dernier-rappel]'))) === 'Dernier envoi, 24/12 10:00 UTC : 2 propriétaires prévenus.', 'la page se relit d\'elle-même et dit le résultat');
      ok((await plat(s.panneau.locator('[data-mt-rappel="recent"]'))).includes('moins de 7 jours. Prochain rappel possible dans 6 j.') && await bouton.count() === 0, 'déjà prévenus : plus de bouton, et quand ce sera de nouveau possible');
      eq(h.sorties, [], 'aucune requête ne sort du hub');
      ok(!h.lectures.some((l) => /rovers|\/bases\/[^?]+\/meteo/.test(l)), 'aucune lecture des rovers, ni de la météo d\'une base (elle ferait partir un appel)');
      await s.fermer();
    }

    // ---- 2 bis. source arrêtée ou en attente : aucune promesse, et les phrases de la fiche d'une base
    {
      const sources = ['base.js', 'meteo-bases.js'].map((f) => fs.readFileSync(path.join(DIR, f), 'utf8'));
      const PROMESSE = 'La première arrive au prochain relevé.';
      for (const [langue, cas] of Object.entries({
        fr: { ok: 'Aucune valeur encore. ' + PROMESSE, suspendue: 'Aucune valeur encore : Open-Meteo a refusé le hub, les appels sont arrêtés.', panne: 'Aucune valeur encore : Open-Meteo ne répond pas.',
          limite: 'Aucune valeur encore : Open-Meteo demande au hub d’attendre.', quota: 'Aucune valeur encore : le quota d’appels du jour est atteint.',
          rejet_source: 'Aucune valeur encore : Open-Meteo refuse la demande (modèle, variable ou position).', illisible: 'Aucune valeur encore.' },
        en: { ok: 'No value yet. The first one arrives at the next reading.', suspendue: 'No value yet: Open-Meteo refused the hub, calls are stopped.', panne: 'No value yet: Open-Meteo is not answering.',
          limite: 'No value yet: Open-Meteo asks the hub to wait.', quota: 'No value yet: the day’s call quota is reached.', rejet_source: 'No value yet: Open-Meteo refuses the request (model, variable or position).' } })) {
        for (const [etat, phrase] of Object.entries(cas)) {
          const s = await ouvrir(hub({ etat }), { langue }), t = await plat(s.ligne('CCCC'));
          ok(t === 'CCCC ' + (langue === 'fr' ? 'oui ' : 'yes ') + phrase + (langue === 'fr' ? ' Ouvrir la fiche' : ' Open the page'), langue + ', source « ' + etat + ' » : « ' + phrase + ' »');
          ok(sources.every((c) => c.includes('"' + phrase + '"')), langue + ', source « ' + etat + ' » : la même phrase que dans la fiche');
          if (langue === 'fr' && etat !== 'ok') ok(!(await s.panneau.locator('[data-mt-liste-bases]').innerText()).includes(PROMESSE), 'source « ' + etat + ' » : aucun relevé promis dans la liste');
          await s.fermer();
        }
      }
    }

    // ---- 2 ter. plus de cases que le quota : « serveur local nécessaire » seulement quand le quota n'y peut rien
    {
      const EN_LIGNE = 'https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}';
      for (const [quoi, o, attendu] of [
        ['offre gratuite', { url: EN_LIGNE, quota: 8000, cases: 1240 }, '1 240 cases, l’offre gratuite en porte 900. Serveur local nécessaire pour les 340 autres. Les cases qui ont le plus de bases passent d’abord.'],
        ['offre gratuite, une seule case de trop', { url: EN_LIGNE, quota: 8000, cases: 901 }, '901 cases, l’offre gratuite en porte 900. Serveur local nécessaire pour l’autre. Les cases qui ont le plus de bases passent d’abord.'],
        ['offre gratuite, quota réglé bas', { url: EN_LIGNE, quota: 24, cases: 3 }, 'Le quota du jour ne suffit pas : 1 case ne serait pas relevée. Les cases qui ont le plus de bases passent d’abord.'],
        ['autre serveur', { quota: 8000, cases: 1240 }, 'Le quota du jour ne suffit pas : 340 cases ne seraient pas relevées. Les cases qui ont le plus de bases passent d’abord.']]) {
        const s = await ouvrir(hub(o));
        eq(await plat(s.panneau.locator('[data-mt-budget-trop]')), attendu, 'trop de cases, ' + quoi);
        await s.fermer();
      }
      const s = await ouvrir(hub({ url: EN_LIGNE, quota: 8000, cases: 900 }));
      await s.panneau.waitFor();
      eq(await s.panneau.locator('[data-mt-budget-trop]').count(), 0, '900 cases, 900 portées : aucun avertissement');
      await s.fermer();
    }

    // ---- 3. rappel coupé : la page dit pourquoi
    for (const [code, mot] of [['notify_off', '« Prévenir le propriétaire » est désactivé sur ce hub'], ['mail', 'Le courriel du hub n’est pas réglé'], ['retention', 'gardé moins de 7 jours'], ['nobody', 'adresse de courriel']]) {
      const h = hub({ rappel: { owners: 3, reachable: code === 'nobody' ? 0 : 2, due: 2, next_in_s: 0, blocked: code, sending: false, last: null } }), s = await ouvrir(h);
      const z = s.panneau.locator('[data-mt-rappel="' + code + '"]');
      await z.waitFor();
      ok((await plat(z)).includes(mot) && await s.panneau.getByRole('button', { name: /Prévenir/ }).count() === 0, 'rappel coupé (' + code + ') : la raison est dite, aucun bouton');
      if (code === 'notify_off') {
        eq(await z.locator('a').getAttribute('href'), 'systeme-donnees.html', 'rappel coupé : un lien vers le réglage');
        ok((await plat(s.panneau)).includes('Un propriétaire sans accord n’a pas de compte actif avec une adresse de courriel'), 'propriétaire sans adresse : dit');
      }
      await s.fermer();
    }

    // ---- 4. aucune base couverte ; aucune base
    {
      const h = hub({ bases: [base('AAAA', { consent: false }), base('BBBB', { consent: false })], cases: 0, distantes: 0, rappel: { owners: 1, reachable: 1, due: 1, next_in_s: 0, blocked: null, sending: false, last: null } }), s = await ouvrir(h);
      const phrase = 'Allumé, mais aucune base n’est couverte : aucun propriétaire n’a encore donné son accord.';
      ok((await plat(s.bandeau)).includes(phrase) && (await plat(s.bandeau)).includes('0 base couverte sur 2') && (await plat(s.panneau)).includes(phrase), 'aucun accord : dit dans le bandeau et le panneau');
      eq(await s.panneau.getByRole('button', { name: 'Prévenir le propriétaire sans accord', exact: true }).count(), 1, 'aucun accord : le geste suivant est proposé (un seul propriétaire : au singulier)');
      eq(await s.panneau.locator('[data-mt-distantes]').count(), 0, 'aucune base distante : pas de ligne');
      await s.fermer();
      const v = hub({ bases: [], cases: 0, distantes: 1, rappel: { owners: 0, reachable: 0, due: 0, next_in_s: 0, blocked: 'nobody', sending: false, last: null } }), t = await ouvrir(v);
      ok((await plat(t.panneau)).includes('Ce hub n’a aucune base locale à couvrir.') && (await plat(t.panneau)).includes('1 base distante : non concernée'), 'aucune base locale : dit, sans rappel');
      await t.fermer();
    }

    // ---- 5. longue liste : par 50, et au-delà de 500 par plusieurs lectures
    {
      const h = hub({ bases: Array.from({ length: 620 }, (_, i) => base('B' + String(i).padStart(4, '0'), { consent: i % 2 === 0 })) }), s = await ouvrir(h);
      eq((await s.noms()).length, 50, 'longue liste : 50 bases d\'abord');
      ok((await plat(s.panneau.locator('[data-mt-suite]'))).includes('50 bases montrées sur 620.'), 'longue liste : la page dit combien elle en montre');
      for (let i = 100; i <= 550; i += 50) {
        await s.panneau.getByRole('button', { name: 'Afficher la suite', exact: true }).click();
        await s.panneau.locator('[data-mt-base]').nth(i - 1).waitFor();
      }
      const noms = await s.noms();
      eq([noms.length, new Set(noms).size, noms[549]], [550, 550, 'B0549'], 'au-delà de 500 bases : deux lectures, aucune base en double ni sautée');
      await s.fermer();
    }

    // ---- 6. opérateur et lecteur : ils lisent et filtrent, ils ne préviennent pas
    for (const role of ['operator', 'viewer']) {
      const h = hub({ role }), s = await ouvrir(h);
      ok((await plat(s.panneau)).includes('Seul un administrateur peut prévenir les propriétaires.') && await s.panneau.getByRole('button', { name: /Prévenir/ }).count() === 0, role + ' : pas de bouton pour prévenir, et la page le dit');
      await s.panneau.getByRole('button', { name: 'Voir les 3 bases sans accord', exact: true }).click();
      await s.ligne('AAAA').waitFor({ state: 'detached' });
      eq(await s.noms(), ['EEEE', 'FFFF', 'GGGG'], role + ' : le filtre marche');
      eq(h.ecritures, [], role + ' : aucune écriture');
      await s.fermer();
    }

    // ---- 6 ter. serveur météo inclus dans le hub : aucun accord, aucun rappel, aucun budget ; toute base positionnée est couverte
    for (const [langue, mots] of [['fr', ['5 bases couvertes sur 7', 'Aucun accord n’est demandé : aucune position n’est envoyée.', 'Aucune valeur encore : elle est lue à l’ouverture de la fiche de la base.', 'La base n’a pas de position enregistrée.']],
      ['en', ['5 bases covered out of 7', 'No consent is asked: no position is sent.', 'No value yet: it is read when the base’s page is opened.', 'The base has no recorded position.']]]) {
      for (const largeur of [1440, 390]) {
        const h = hub({ url: URL_HUB, local: true, etat: 'ok', rappel: null });
        h.bases.forEach((b) => { if (b.mountpoint === 'FFFF') b.has_position = false; });
        const s = await ouvrir(h, { langue, largeur }), quoi = 'serveur inclus, ' + langue + ', ' + largeur + ' px';
        await s.panneau.waitFor();
        const t = await plat(s.panneau);
        for (const m of mots) ok(t.includes(m), quoi + ' : « ' + m + ' »');
        ok(!/propriétaire|sans accord|Budget|quota|appels|owner|without consent|calls/.test(t), quoi + ' : ni propriétaire, ni base « sans accord », ni budget');
        eq(await s.panneau.locator('button').count(), 0, quoi + ' : aucun bouton (rien à demander, rien à prévenir)');
        eq(await s.noms(), ['AAAA', 'BBBB', 'CCCC', 'DDDD', 'EEEE', 'FFFF', 'GGGG'], quoi + ' : toutes les bases locales, avec ou sans propriétaire');
        if (largeur === 1440) eq(await s.panneau.locator('th').count(), 4, quoi + ' : pas de colonne « Accord »');
        await attribution.presente(s.panneau, quoi, null, true);
        ok(!/sans accord|without consent/.test(await plat(s.bandeau)), quoi + ' : le bandeau ne parle pas de bases sans accord');
        ok(await deborde(s) <= 0, quoi + ' : la page ne déborde pas');
        eq(h.ecritures.filter((e) => !/\/essai$/.test(e.chemin)), [], quoi + ' : aucune écriture');
        await s.fermer();
      }
    }
    {
      const h = hub({ url: URL_HUB, local: true, etat: 'ok', rappel: null });
      h.bases.forEach((b) => { b.has_position = false; b.latest = null; b.stale_age_s = null; });
      const s = await ouvrir(h);
      ok((await plat(s.panneau)).includes('Aucune base n’est encore couverte : aucune n’a de position enregistrée. La météo viendra d’elle-même avec la position.'), 'serveur inclus, aucune position : la page dit pourquoi et ce qui va se passer');
      await s.fermer();
    }

    // ---- 6 bis. Système › Données : ce que permet aussi « Prévenir le propriétaire »
    for (const [langue, mots] of [['fr', ['Prévenir le propriétaire', 'à la main ou sur alerte', 'Avec un service météo extérieur, permet aussi le rappel d’accord', 'au plus un tous les 7 jours']],
      ['en', ['Notify the owner', 'by hand or on an alert', 'With an outside weather service, also allows the consent reminder', 'at most one every 7 days']]]) {
      const s = await ouvrir(hub(), { langue });
      await s.page.goto(srv.url + '/vigie/systeme-donnees.html');
      await s.bloc.getByText(mots[0], { exact: true }).first().waitFor();
      const t = await plat(s.bloc);
      ok(mots.every((m) => t.includes(m)), 'Système › Données, ' + langue + ' : le réglage dit qu\'il permet aussi le rappel d\'accord météo');
      await s.fermer();
    }

    // ---- 7. téléphone, anglais, palettes
    for (const o of [{ largeur: 390 }, { largeur: 390, langue: 'en' }, { theme: 'light' }, { theme: 'light', daltonien: true }, { daltonien: true }]) {
      const h = hub(), s = await ouvrir(h, o), quoi = [o.largeur || 1440, o.langue || 'fr', o.theme || 'dark', o.daltonien ? 'daltonien' : ''].join(' ').trim();
      await s.panneau.waitFor();
      ok(await deborde(s) <= 0, quoi + ' : rien ne dépasse');
      eq((await s.noms()).length, 7, quoi + ' : les sept bases');
      if (o.largeur) {
        // Hauteurs mesurées une fois l'entrée des panneaux finie (voir test-hub-vigie-meteo.cjs).
        await s.page.evaluate(() => Promise.all(document.getAnimations().filter((a) => a.animationName === 'rise').map((a) => a.finished)));
        const petits = await s.panneau.locator('button, a:not([data-attribution-meteo] a)').evaluateAll((bs) => bs.filter((b) => b.getBoundingClientRect().height < 44).map((b) => b.textContent.trim()));
        eq(petits, [], quoi + ' : boutons et liens d\'au moins 44 px de haut');
      }
      if (o.langue === 'en') {
        const t = await plat(s.panneau);
        ok(t.includes('3 bases covered out of 7') && t.includes('Show the 3 bases without consent') && t.includes('Notify the 2 owners without consent') && t.includes('2 remote bases: not concerned') && t.includes('Open the page') && !/[éèêàç]/.test(t),
          'anglais : panneau traduit en entier');
      }
      await s.fermer();
    }

    if (args.captures) {
      fs.mkdirSync(args.captures, { recursive: true });
      for (const largeur of [1440, 390]) {
        const s = await ouvrir(hub(), { largeur, dpr: 2 });
        await s.page.waitForTimeout(700);
        await s.panneau.screenshot({ path: path.join(args.captures, 'bases-' + largeur + '.png') });
        await s.bandeau.screenshot({ path: path.join(args.captures, 'bandeau-' + largeur + '.png') });
        await s.fermer();
      }
    }
    eq(erreurs, [], 'aucune erreur de script dans la page');
  } finally { await nav.close(); await srv.fermer(); }
}

async function vraiHub() {
  const HUB = args.hub.replace(/\/$/, '');
  assert.equal(new URL(HUB).hostname, '127.0.0.1');
  const nav = await chromium.launch(NAVIGATEUR), fautes = [];
  try {
    const ctx = await nav.newContext({ locale: 'fr-FR', viewport: { width: 1440, height: 900 } });
    await ctx.route('**/*', (r) => { const u = new URL(r.request().url()); if (u.hostname !== '127.0.0.1') { fautes.push('sortie : ' + u.href); return r.abort(); } return r.continue(); });
    const page = await ctx.newPage();
    page.setDefaultTimeout(10000);
    page.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) fautes.push(m.text()); });
    page.on('pageerror', (e) => fautes.push(e.message));
    await page.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const st = await page.evaluate(async (mdp) => (await fetch('/api/v1/auth/login', { method: 'POST', credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: 'admin', password: mdp }) })).status, args.mdp);
    eq(st, 200, 'connexion');
    await page.goto(HUB + '/vigie/meteo.html');
    const bloc = page.locator('[data-lang]:not([hidden])'), attendu = args.couvertes + ' bases couvertes sur ' + args.locales;
    eq(await plat(bloc.locator('[data-mt-compteur]')), attendu, 'vrai hub, bandeau : « ' + attendu + ' »');
    eq(await bloc.locator('[data-mt-base]').count(), Number(args.locales), 'vrai hub : une ligne par base locale');
    const sans = await bloc.locator('[data-mt-base][data-accord="non"]').evaluateAll((ls) => ls.map((l) => l.textContent));
    ok(sans.length > 0 && sans.every((t) => !/hPa|°C/.test(t)), 'vrai hub : une base sans accord n\'a aucun chiffre, même dans la case d\'une base couverte');
    ok(await bloc.locator('[data-mt-base][data-accord="oui"]').filter({ hasText: 'hPa' }).count() >= 1, 'vrai hub : une base couverte montre la valeur déjà gardée');
    eq(await bloc.locator('[data-mt-rappel="notify_off"]').count(), 1, 'vrai hub : « Prévenir le propriétaire » est éteint d\'origine, la page le dit');
    let lues = 0;
    page.on('response', (r) => { if (new URL(r.url()).pathname === B && r.status() === 200) lues++; });
    for (let i = 0; i < 10; i++) {
      const rep = page.waitForResponse((r) => new URL(r.url()).pathname === B);
      await page.evaluate(() => window.Vigie.rafraichir());
      await rep;
      await page.waitForTimeout(100);
    }
    ok(lues >= 10, 'vrai hub : dix relectures de la page');
    eq(fautes, [], 'vrai hub : aucune sortie, aucune violation de la politique de sécurité, aucune erreur');
  } finally { await nav.close(); }
}

(args.hub ? vraiHub() : fauxHub()).then(() => console.log('« Bases couvertes » : ' + n + ' vérifications, OK'))
  .catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
