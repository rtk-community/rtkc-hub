// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-base-chargement.cjs vigie build/gen/vigie
// Fiche d'une base (base.html) : l'en-tête et les onglets paraissent dès que le compte et la base sont
// lus ; chaque bloc se remplit à l'arrivée de sa lecture ; un bloc en attente dit « Chargement… » sans
// faux zéro ni fausse alerte ; une lecture en échec n'empêche pas le reste ; un onglet ne lit que ce
// qu'il montre. Données fabriquées, délais simulés par lecture (aucun hub, aucune donnée réelle).
// MESURE=1 : seulement les temps (sert à mesurer une ancienne version de base.js, sans les contrôles).
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
const { setTimeout: attendre } = require('node:timers/promises');
const MESURE = process.env.MESURE === '1';
const mediane = liste => Math.round(liste.slice().sort((a, b) => a - b)[Math.floor(liste.length / 2)]);
const heure = Math.floor(Date.now() / 3600000) * 3600000, jour = Math.floor(Date.now() / 86400000) * 86400000;
const B = '/api/v1/bases/TEST';
const base = { mountpoint: 'TEST', identifier: 'Essai Nantes', state: 'active', origin: 'local', owner_id: 2, created_at: '2025-03-01T10:00:00Z',
  clients_now: 3, qc_enabled: true, lat: 47.2, lon: -1.55, ref_x: 4343000.1, ref_y: -117000.2, ref_z: 4655000.3, arp_height_m: 1.5,
  last_qc: { latency_ms_avg: 800, pos_dev_m: 0.004 } };
const recepteurs = { receivers: [
  { slot: 1, mountpoint: 'TEST', pipeline: 'principal', model: 'Récepteur A', satellites: 31, cn0_mean_dbhz: 44.2, firmware: '1.32', state: 'active' },
  { slot: 2, mountpoint: 'TES2', pipeline: 'secours', model: 'Récepteur B', satellites: 28, cn0_mean_dbhz: 41.8, firmware: '4.14', state: 'active' }] };
const ciel = { bucket_s: 3600, series: Array.from({ length: 24 }, (_, i) => ({ at: new Date(heure - (23 - i) * 3600000).toISOString(), cnr_avg: 40 + (i % 5) })) };
const stats = { qc_avg: 92, daily: Array.from({ length: 30 }, (_, i) => ({ day: new Date(jour - i * 86400000).toISOString(), minutes_with_data: i === 4 ? 1300 : 1440, clients_max: 2 + (i % 4) })) };
const donnees = {
  [B]: base,
  [B + '/receivers']: recepteurs,
  [B + '/events']: { events: [{ at: new Date(heure - 7200000).toISOString(), type: 'base.restored', severity: 'info', message: 'Flux rétabli', source: 'hub' }], journal_enabled: true },
  '/api/v1/stats/bases/TEST': stats,
  '/api/v1/bases-live': { caster_up: true, items: [{ mountpoint: 'TEST', live: true }, { mountpoint: 'TES2', live: true }] },
  '/api/v1/bases-extras': { geoid_enabled: false, items: [{ mountpoint: 'TEST', country: { id: 'FRA', name: 'France' }, situation: 'roof' }] },
  [B + '/receiver']: { station: { version: '2.8.0', edition: 'station', arch: 'arm64' }, orders: [] },
  '/api/v1/bases/TES2/receiver': { orders: [] },
  '/api/v1/updates/releases': { releases: [{ id: 5, version: '2.9.0', edition: 'station', arch: 'arm64', notes: 'Corrections.' }] },
  '/api/v1/users': [{ id: 1, username: 'test' }, { id: 2, username: 'dupont' }],
  '/api/v1/sessions': [{ started_at: new Date(heure - 86400000).toISOString() }],
  '/api/v1/bases-motion': { thresholds: null, items: [] },
  [B + '/update-offers']: { offers: [] },
  [B + '/survey-requests']: { requests: [] },
  [B + '/sky']: ciel, '/api/v1/bases/TES2/sky': ciel,
  [B + '/surveys']: { surveys: [] }, [B + '/tropo']: { enabled: false }, '/api/v1/ppp/bases/TEST/adoption': { adoptions: [], generation: 1, min_n_serveur: 3 }
};

essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  await page.routeWebSocket('**/*', () => {});
  // Délai par lecture : « tous » pour toutes, ou un délai propre à un chemin ; « six » : six lectures
  // à la fois au plus, comme un navigateur en HTTP/1.1.
  const reglage = { tous: 0, par: {}, six: false, panne: {} };
  let enCours = 0;
  const file = [];
  const prendre = () => new Promise(fin => { if (!reglage.six || enCours < 6) { enCours++; fin(); } else { file.push(fin); } });
  const rendre = () => { enCours--; const s = file.shift(); if (s) { enCours++; s(); } };
  const servir = (chemin, json) => async route => {
    await prendre();
    try {
      const d = reglage.par[chemin] !== undefined ? reglage.par[chemin] : reglage.tous;
      if (d) await attendre(d);
      if (reglage.panne[chemin]) return await route.fulfill(reglage.panne[chemin]);
      return await route.fulfill({ json });
    } catch { /* page quittée pendant l'attente */ } finally { rendre(); }
  };
  for (const k of Object.keys(api)) api[k] = servir(k, api[k]);
  for (const k of Object.keys(donnees)) api[k] = servir(k, donnees[k]);

  // Temps du premier affichage utile (titre et onglets de la fiche) et de la page complète (plus aucun
  // bloc en attente, courbes du signal et récepteurs dessinés), une trame de rendu passée.
  await page.addInitScript(() => {
    if (!location.protocol.startsWith('http')) return;
    localStorage.setItem('rtkc.animations', 'off');
    const temps = window.tempsFiche = {};
    document.addEventListener('vigie:rendu', () => {
      const main = document.querySelector('[data-lang]:not([hidden]) main');
      if (!main) return;
      function mesurer(cle) {
        if (cle in temps) return;
        temps[cle] = null;
        requestAnimationFrame(() => requestAnimationFrame(() => { temps[cle] = performance.now(); }));
      }
      const tete = main.querySelector('h1') && main.querySelector('nav[aria-label="Parties de la fiche"] a[aria-current="page"]');
      if (tete) mesurer('utile');
      if (tete && !main.querySelector('[data-attente]') && main.querySelector('svg.draw') && main.querySelector('tbody tr')) mesurer('complete');
    });
  });
  const temps = () => page.evaluate(() => ({ ...window.tempsFiche }));
  const sansAttente = () => page.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) main [data-attente]'));

  // ---- 1. Mesures : délai simulé par lecture, lectures toutes ensemble puis six à la fois.
  page.setDefaultTimeout(40000);
  for (const [delai, six] of [[400, false], [1500, false], [400, true], [1500, true]]) {
    Object.assign(reglage, { tous: delai, par: {}, six });
    const tours = [];
    for (let i = 0; i < 3; i++) {
      await page.goto('about:blank');
      await ouvrir('base.html#TEST');
      await page.waitForFunction(() => window.tempsFiche.utile && window.tempsFiche.complete, null, { timeout: 30000 });
      tours.push(await temps());
    }
    const u = mediane(tours.map(t => t.utile)), c = mediane(tours.map(t => t.complete));
    console.log('mesure', delai, 'ms par lecture,', six ? 'six lectures à la fois' : 'lectures sans limite', '· 3 ouvertures · en-tête et onglets', u, 'ms · fiche complète', c, 'ms');
    if (!MESURE) {
      // L'en-tête ne dépend que de la première vague (compte, base, lectures communes) : jamais de deux délais.
      assert(u < 2 * delai, 'en-tête et onglets affichés après une seule vague de lectures (' + u + ' ms pour un délai de ' + delai + ' ms)');
      // Sans limite de lectures simultanées : la fiche complète tient en deux vagues (la base, ses
      // récepteurs et le reste ensemble ; puis le ciel de chaque récepteur), plus trois.
      if (!six) assert(c < 3 * delai, 'fiche complète en deux vagues de lectures (' + c + ' ms pour un délai de ' + delai + ' ms)');
    }
  }
  page.setDefaultTimeout(6000);
  if (MESURE) return;

  // ---- 2. Lectures lentes (ciel 2,5 s, statistiques 2 s, récepteurs 1,2 s) : la fiche est déjà là,
  // les blocs en attente le disent, sans faux zéro ni fausse alerte ; puis chaque bloc se remplit.
  Object.assign(reglage, { tous: 60, six: false, par: { [B + '/sky']: 2500, '/api/v1/bases/TES2/sky': 2500, '/api/v1/stats/bases/TEST': 2000, [B + '/receivers']: 1200, '/api/v1/bases-live': 900 } });
  await page.goto('about:blank');
  const t0 = Date.now();
  await ouvrir('base.html#TEST');
  const nav = bloc.locator('main nav[aria-label="Parties de la fiche"]');
  await nav.waitFor();
  assert(Date.now() - t0 < 900, 'en-tête et onglets affichés avant la fin des lectures lentes (' + (Date.now() - t0) + ' ms)');
  assert.equal(await bloc.locator('main h1').innerText(), 'Essai Nantes');
  assert.equal(await nav.locator('a').count(), 5, 'les cinq onglets');
  const kpis = bloc.locator('main section.p.c12').first();
  const texte = await bloc.locator('main').innerText();
  assert(await bloc.locator('main [data-attente]').count() >= 4, 'des blocs disent qu’ils chargent');
  assert.match(texte, /Chargement…/);
  assert.doesNotMatch(texte, /État inconnu|Muette|Aucun trafic noté|Aucune mesure|aucune donnée|Aucun récepteur/, 'aucun faux état pendant l’attente');
  assert.doesNotMatch(await kpis.innerText(), /Disponibilité\s*\n\s*(—|0)/, 'pas de faux zéro pour la disponibilité');
  assert.doesNotMatch(await bloc.locator('main .ph p').innerText(), /récepteur/, 'nombre de récepteurs tu tant qu’il n’est pas lu');
  assert.equal(await bloc.locator('main [role=alert]').count(), 0, 'aucune alerte pendant l’attente');
  assert.equal(await bloc.locator('.offbar').count(), 0, 'pas de bandeau « hub muet »');
  // L'état en direct arrive (0,9 s) avant les récepteurs (1,2 s) et le ciel (2,5 s).
  await bloc.locator('main .ph').getByText(/^Diffuse/).waitFor();
  assert(await bloc.locator('main [data-attente]').count() >= 2, 'le reste charge encore');
  await bloc.locator('main tbody tr').first().waitFor();
  assert.match(await bloc.locator('main .ph p').innerText(), /2 récepteurs, propriétaire dupont/);
  assert.equal(await bloc.locator('main svg.draw').count(), 0, 'courbes du signal pas encore lues');
  await bloc.locator('main svg.draw').waitFor();
  await sansAttente();
  assert.match(await kpis.innerText(), /Disponibilité\s*\n\s*99,[0-9]/, 'disponibilité des 30 jours');
  assert.equal(await bloc.locator('main svg.draw path[fill="none"]').count(), 2, 'une courbe par récepteur');
  assert.equal(await nav.locator('a', { hasText: 'Mises à jour' }).locator('span').innerText(), '1', 'une version proposée sur l’onglet');
  console.log('ok    fiche affichée avant les lectures lentes, blocs remplis à leur arrivée, sans faux zéro');

  // ---- 3. Relecture périodique : les lectures refaites ne remettent aucun bloc en attente.
  Object.assign(reglage, { tous: 150, par: {} });
  let n = lectures.length;
  const vus = page.evaluate(async () => {
    let max = 0;
    const fin = Date.now() + 1200;
    while (Date.now() < fin) {
      max = Math.max(max, document.querySelectorAll('[data-lang]:not([hidden]) main [data-attente]').length);
      await new Promise(r => setTimeout(r, 30));
    }
    return max;
  });
  await page.evaluate(() => Vigie.relire());
  assert.equal(await vus, 0, 'aucun « Chargement… » pendant une relecture');
  assert(lectures.slice(n).some(x => x.startsWith(B + '/sky')), 'la relecture relit le ciel de l’onglet affiché');
  console.log('ok    relecture périodique sans bloc remis en attente');

  // ---- 4. Une lecture en échec n'empêche pas le reste.
  Object.assign(reglage, { tous: 40, par: {}, panne: { '/api/v1/stats/bases/TEST': { status: 500, json: { error: 'panne' } }, [B + '/sky']: { status: 500, json: { error: 'panne' } } } });
  await page.goto('about:blank');
  await ouvrir('base.html#TEST');
  await bloc.locator('main tbody tr').first().waitFor();
  await bloc.locator('main svg.draw').waitFor();
  await sansAttente();
  assert.match(await bloc.locator('main').innerText(), /Aucun trafic noté/, 'statistiques illisibles : dit sans donnée');
  assert.equal(await bloc.locator('main svg.draw path[fill="none"]').count(), 1, 'la courbe du récepteur lisible reste');
  assert.match(await bloc.locator('main .ph p').innerText(), /2 récepteurs/);
  assert.equal(await bloc.locator('.offbar').count(), 0);
  console.log('ok    une lecture en échec n’empêche pas le reste');

  // ---- 5. Un onglet ne lit que ce qu'il montre ; le reste est lu à l'ouverture de son onglet.
  Object.assign(reglage, { tous: 40, par: {}, panne: {} });
  await page.goto('about:blank');
  n = lectures.length;
  await ouvrir('base.html#TEST/historique');
  await bloc.locator('main').getByText('Flux rétabli').waitFor();
  await page.waitForLoadState('networkidle');
  let lues = lectures.slice(n);
  for (const inutile of [B + '/sky', '/api/v1/bases/TES2/sky', '/api/v1/stats/bases/TEST', '/api/v1/bases-motion', B + '/survey-requests']) {
    assert(!lues.some(x => x.startsWith(inutile)), 'onglet Historique : pas de lecture de ' + inutile);
  }
  n = lectures.length;
  Object.assign(reglage, { par: { [B + '/sky']: 700, '/api/v1/bases/TES2/sky': 700 } });
  await nav.locator('a', { hasText: 'Qualité' }).click();
  assert.equal(await nav.locator('a[aria-current="page"]').innerText(), 'Qualité', 'l’onglet change tout de suite');
  await bloc.locator('main tbody tr').first().waitFor();
  assert(await bloc.locator('main [data-attente]').count() >= 1, 'le signal de 24 h charge');
  await bloc.locator('main svg.draw').waitFor();
  await sansAttente();
  lues = lectures.slice(n);
  assert.equal(lues.filter(x => x.startsWith(B + '/sky')).length, 1, 'ciel lu une fois à l’ouverture de l’onglet Qualité');
  assert.equal(lues.filter(x => x.startsWith(B + '/receivers')).length, 0, 'les récepteurs déjà lus ne sont pas relus');
  console.log('ok    lectures limitées à l’onglet affiché, complétées au changement d’onglet');

  // ---- 6. Hub muet pendant les lectures tardives : bandeau et « Réessayer », comme ailleurs.
  Object.assign(reglage, { tous: 40, par: { [B + '/sky']: 400 }, panne: { [B + '/sky']: { status: 503, body: 'Indisponible' } } });
  await page.goto('about:blank');
  await ouvrir('base.html#TEST');
  const bouton = bloc.locator('.offbar button');
  await bouton.waitFor();
  assert.equal(await bloc.locator('main h1').innerText(), 'Essai Nantes', 'la fiche reste affichée sous le bandeau');
  Object.assign(reglage, { par: {}, panne: {} });
  await bouton.click();
  await bouton.waitFor({ state: 'detached', timeout: 3000 });
  await bloc.locator('main svg.draw').waitFor();
  assert.equal(await bloc.locator('main [data-attente]').count(), 0);
  console.log('ok    hub muet pendant les lectures tardives : bandeau, puis « Réessayer » complète la fiche');

  // ---- 7. Base inconnue : dite tout de suite, sans bloc en attente.
  await page.goto('about:blank');
  await ouvrir('base.html#NOPE');
  await bloc.locator('main').getByText('Base inconnue').waitFor();
  assert.equal(await bloc.locator('main [data-attente]').count(), 0);
  console.log('ok    base inconnue');
}).catch(e => { console.error(e); process.exitCode = 1; });
