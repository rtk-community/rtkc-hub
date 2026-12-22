// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-statistiques-chargement.cjs vigie build/gen/vigie
// Données simulées sur une boucle locale. Les délais permettent de mesurer les
// recouvrements. Les contrôles portent sur l'ordre des lectures et leur résultat.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
const { setTimeout: attendre } = require('node:timers/promises');
const rover = '/api/v1/rovers/stats', carte = '/api/v1/rovers/map', reseau = '/api/v1/stats/network';
const retention = '/api/v1/stats/retention', envois = '/api/v1/alert-deliveries/settings';
const repondre = async (route, json, retard) => {
  if (retard) await attendre(retard);
  return route.fulfill({ json });
};
const mediane = liste => Math.round(liste.slice().sort((a, b) => a - b)[Math.floor(liste.length / 2)]);
const serie = (n, creer) => Array.from({ length: n }, (_, i) => creer(i));
const heure = Math.floor(Date.now() / 3600000) * 3600000;
const pics = serie(30, i => ({ day: new Date(heure - i * 86400000).toISOString().slice(0, 10), rovers_max: 8 + i }));
const trafic = serie(720, i => ({ hour: new Date(heure - i * 3600000).toISOString(), tx_bytes: (i+1)*200, rx_bytes: 420 }));
const resume = { sessions: 7500, distinct_ips: 55, hours: 128, by_class: [{ class: 'inconnu', sessions: 15 }],
  distance_histogram: [{ lo: 10, sessions: 15 }], by_hour_utc: [{ hour: 5, sessions: 8 }] };
const grille = { heatmap: serie(600, i => ({ lat: 40 + Math.floor(i / 30)/10, lon: i%30/10, sessions: 3 + i })) };
const reperes = { features: [{ properties: { kind: 'base', mountpoint: 'ESSAI' }, geometry: { coordinates: [1,41] } }] };

essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  await page.routeWebSocket('**/*', () => {});
  const delai = {};
  api[retention] = { days: 30 };
  api[envois] = { days: 30 };
  api['/api/v1/stats/network/peaks'] = { peaks: pics };
  api['/api/v1/stats/rovers/distinct'] = { distinct_rovers: 123, served_hours: 128 };
  api['/api/v1/stats/availability'] = { enabled: true, pct: 98 };
  api['/api/v1/stats/rtcm/counts'] = { enabled: true, items: [] };
  api['/api/v1/vbs/stats'] = {};
  api[reseau] = route => repondre(route, { traffic: trafic }, delai.trafic);
  api[carte] = route => repondre(route, reperes, delai.reperes);
  api[rover] = (route, url) => url.searchParams.get('part') === 'summary'
    ? repondre(route, resume, delai.resume) : repondre(route, grille, delai.densite);

  // Laisser passer une trame de rendu après l'insertion des tracés SVG.
  await page.addInitScript(() => {
    localStorage.setItem('rtkc.animations', 'off');
    const temps = window.tempsStats = {};
    document.addEventListener('vigie:rendu', () => {
      const main = document.querySelector('[data-lang]:not([hidden]) main');
      if (!main) return;
      const visible = sel => main.querySelector(sel)?.getBoundingClientRect().width > 0;
      function mesurer(cle) {
        if (cle in temps) return;
        temps[cle] = null;
        requestAnimationFrame(() => requestAnimationFrame(() => { temps[cle] = performance.now(); }));
      }
      if (visible('svg.draw') && visible('#st-trafic svg[role=img]') &&
        visible('#st-distance svg[role=img]') && visible('#st-heures svg[role=img]')) mesurer('courbes');
      if (visible('#st-densite svg[role=img]') && main.querySelectorAll('#st-densite rect title').length === 600)
        mesurer('ensemble');
    });
  });
  const resultats = [];
  for (const [largeur, lent] of [[1440, true], [390, true], [1440, false]]) {
    await page.setViewportSize({ width: largeur, height: largeur === 390 ? 844 : 900 });
    Object.assign(delai, lent ? { trafic: 400, reperes: 1500, resume: 40, densite: 250 } :
      { trafic: 0, reperes: 0, resume: 0, densite: 0 });
    const tours = [];
    for (let i=0; i<5; i++) {
      const debut = lectures.length;
      await ouvrir('statistiques.html');
      await page.waitForFunction(() => window.tempsStats.ensemble && window.tempsStats.courbes, null, { timeout: 5000 });
      const mesure = await page.evaluate(() => ({ ...window.tempsStats, ressources: performance.getEntriesByType('resource')
        .filter(r => r.initiatorType === 'fetch').map(r => ({ url: r.name, debut: r.startTime, fin: r.responseEnd })) }));
      const nb = lectures.slice(debut);
      assert.equal(nb.filter(x => x.endsWith('part=heatmap')).length, 1);
      assert.equal(nb.filter(x => x.endsWith('part=summary')).length, 1);
      assert.equal(await bloc.locator('#st-densite svg[role=img] circle').count(), 1);
      assert.equal(await bloc.locator('#st-densite svg[role=img] text').textContent(), 'ESSAI');
      const chemin = await bloc.locator('svg.draw path[fill="none"]').getAttribute('d');
      assert.equal(chemin.match(/[LM]/g).length, 30, 'tous les sommets fournis');
      assert.equal(await bloc.locator('#st-trafic svg[role=img] rect').count(), 120);
      assert.equal(await bloc.locator('#st-densite tbody tr').count(), 0, 'données détaillées à la demande');
      const lire = motif => mesure.ressources.find(r => r.url.includes(motif));
      tours.push({ largeur, lent, ...mesure, appels: nb.length, rendu: await page.evaluate(() => Vigie.rendus.faits),
        reperes: lire(carte), trafic: lire(reseau+'?'), resume: lire('part=summary'), grille: lire('part=heatmap') });
    }
    const med = cle => mediane(tours.map(t => t[cle]));
    console.log(largeur, lent ? 'délais simulés' : 'sans délai ajouté', '· 5 ouvertures · graphiques', med('courbes'),
      'ms · avec densité et repères', med('ensemble'), 'ms · lectures', med('appels'), '· rendus', med('rendu'));
    console.log('  graphiques / ensemble', tours.map(t => Math.round(t.courbes)+'/'+Math.round(t.ensemble)).join(' '));
    resultats.push(...tours);
  }
  for(const t of resultats.filter(t => t.lent)) {
    assert(t.grille.debut >= t.resume.fin, 'attendre le résumé avant de demander la densité');
    assert(t.grille.debut < t.reperes.fin, 'la densité ne dépend pas des repères');
    assert(t.grille.debut < t.trafic.fin, 'la densité ne dépend pas du trafic');
    assert(t.courbes < t.reperes.fin, 'les courbes ne dépendent pas des repères');
    assert(t.ensemble >= t.grille.fin && t.ensemble >= t.reperes.fin);
  }
  const courbes = bloc.locator('#st-trafic svg[role=img]');
  const marque = bloc.locator('#st-densite svg[role=img] rect title').first();
  const empreinte = n => ({ heatmap: [{ lat: 41, lon: 1, sessions: n }] });
  const image = async n => {
    await marque.waitFor({ state: 'attached' });
    assert.match(await marque.textContent(), new RegExp('^' + n + ' sessions'));
  };

  // Réponse intégrée au résumé, compatibilité avec les anciens hubs. La
  // rétention corrigée doit primer sur la période présumée à l'ouverture.
  api[retention] = { days: 7 };
  let debut = lectures.length;
  api[rover] = (route, url) => route.fulfill({ json: { ...resume, ...empreinte(+url.searchParams.get('days')) } });
  await ouvrir('statistiques.html');
  await image(7);
  assert(!lectures.slice(debut).some(x => x.endsWith('part=heatmap')), 'pas de deuxième grille');
  assert.equal(await bloc.locator('.ph + div > a[aria-current]').innerText(), '7 jours');
  console.log('ok    période corrigée et carte reçue avec le résumé');

  // Renvoyer deux cartes dans l'ordre inverse pour la même période.
  api[retention] = { days: 30 };
  let debloquer, k = 0;
  const attente = new Promise(fin => { debloquer = fin; });
  const premiere = page.waitForRequest(r => r.url().endsWith('part=heatmap'));
  api[rover] = async (route, url) => {
    if (url.searchParams.get('part') === 'summary') return route.fulfill({ json: resume });
    const no = ++k;
    if (no === 1) { await attente; }
    return route.fulfill({ json: empreinte(no + 30) });
  };
  try {
    await ouvrir('statistiques.html');
    await premiere;
    await courbes.waitFor();
    await page.evaluate(() => Vigie.rafraichir());
    await image(32);
    const reponse = page.waitForResponse(r => r.url().endsWith('part=heatmap'));
    debloquer();
    await (await reponse).finished();
    await page.evaluate(() => new Promise(fin => requestAnimationFrame(() => requestAnimationFrame(fin))));
    await image(32);
    assert.equal(k, 2, 'une grille par lecture');
  } finally { debloquer(); }
  console.log('ok    réponse ancienne ignorée sur la même période');

  // Refus et série vide. Aucun calcul de densité ne peut être exploité.
  for (const valeur of [{ status: 403, json: {} }, { json: { sessions: 0 } }]) {
    debut = lectures.length;
    api[rover] = route => route.fulfill(valeur);
    await ouvrir('statistiques.html');
    await courbes.waitFor();
    assert(!lectures.slice(debut).some(x => x.endsWith('part=heatmap')));
    assert.equal(await marque.count(), 0);
  }
  api[rover] = (route, url) => url.searchParams.get('part') === 'summary' ? route.fulfill({ json: resume }) :
    route.fulfill({ status: 503, body: '' });
  await ouvrir('statistiques.html');
  await courbes.waitFor();
  await bloc.locator('#st-densite [data-reessayer]').waitFor();
  assert.equal(await marque.count(), 0);
  console.log('ok    refus, série vide et carte indisponible ne bloquent pas les courbes');

  // La saisie des durées et l'erreur de disponibilité restent visibles à la
  // réception tardive de la grille, même si les repères sont injoignables.
  api['/api/v1/stats/availability'] = route => route.fulfill({ status: 500, json: {} });
  api[carte] = route => route.fulfill({ status: 503, body: '' });
  const bloquee = new Promise(fin => { debloquer = fin; });
  api[rover] = async (route, url) => {
    if (url.searchParams.get('part') === 'summary') return route.fulfill({ json: resume });
    await bloquee;
    return route.fulfill({ json: empreinte(47) });
  };
  const garde = bloc.locator('#st-garde'), envoi = bloc.locator('#st-envois');
  const erreur = bloc.locator('section.c5 [data-reessayer]');
  try {
    await ouvrir('statistiques.html');
    await erreur.waitFor();
    await garde.fill('42');
    await envoi.fill('17');
    assert.equal(await marque.count(), 0);
  } finally { debloquer(); }
  await image(47);
  assert.match(await bloc.locator('#st-densite').innerText(), /positions des bases sont indisponibles/);
  assert.equal(await garde.inputValue(), '42');
  assert.equal(await envoi.inputValue(), '17');
  assert(await envoi.evaluate(e => e === document.activeElement));
  assert(await erreur.isVisible());
  console.log('ok    saisie des deux durées, focus, erreur de disponibilité et absence de repères signalée');
}).catch(e => { console.error(e); process.exitCode = 1; });
