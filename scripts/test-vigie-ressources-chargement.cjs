// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-ressources-chargement.cjs vigie build/gen/vigie
// Serveur et Ginan : le titre et les panneaux paraissent dès que le compte est lu ; les
// ressources (lecture qui peut tarder côté hub) remplissent les panneaux à leur arrivée, sans faux zéro
// ni « inconnue » pendant l'attente ; l'inventaire n'est lu que si le relevé ne donne pas la capacité.
// Données fabriquées, délais simulés (aucun hub). MESURE=1 : seulement les temps (ancienne version).
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
const { setTimeout: attendre } = require('node:timers/promises');
const MESURE = process.env.MESURE === '1';
const mediane = liste => Math.round(liste.slice().sort((a, b) => a - b)[Math.floor(liste.length / 2)]);
const RES = '/api/v1/host/resources', HOTE = '/api/v1/host';
const GO = 1e9;
const ressources = capacite => ({ policy: { revision: 2, desired: { cpus: 2, memory_mib: 1907, cpuset: [] } }, controller: null, application: null, application_available: false,
  observation: { at: new Date().toISOString(), fresh: true, capacity: capacite ? { memory_bytes: 8 * GO, online_cpu_ids: [0, 1, 2, 3] } : {},
    services: [{ service: 'caster', state: 'running', cpu_pct: 3, mem_bytes: 0.4 * GO, mem_limit_bytes: null, cpu_limit: null },
      { service: 'db', state: 'running', cpu_pct: 5, mem_bytes: 1.2 * GO, mem_limit_bytes: null, cpu_limit: null },
      { service: 'ginan', state: 'running', cpu_pct: 40, mem_bytes: 2 * GO, mem_limit_bytes: 2 * GO, cpu_limit: 2 }] } });
let sansGinan = false;
const sans = r => (sansGinan ? { ...r, observation: { ...r.observation, services: r.observation.services.filter(s => s.service !== 'ginan') } } : r);
const hote = { last: null, stale: false, state: { inventory: { mem_total_bytes: 8 * GO, cpus: 4 } }, db: {}, suggestions: [] };

essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  await page.routeWebSocket('**/*', () => {});
  const reglage = { tous: 0, par: {}, panne: {} };
  const servir = (chemin, json) => async route => {
    try {
      const d = reglage.par[chemin] !== undefined ? reglage.par[chemin] : reglage.tous;
      if (d) await attendre(d);
      if (reglage.panne[chemin]) return await route.fulfill(reglage.panne[chemin]);
      return await route.fulfill({ json: typeof json === 'function' ? json() : json });
    } catch { /* page quittée pendant l'attente */ }
  };
  let capacite = true;
  api['/api/v1/demo/ginan']={active:false};
  api['/api/v1/ssr']={config:{ginan_mountpoint:'GINAN',ginan_enabled:true},sources:[],
    ginan:{status:'written',stations:[],skipped:[],stream:{live:true}}};
  hote.last={at:new Date().toISOString(),mem_used_pct:45,data:{containers:ressources(true).observation.services}};
  for (const k of Object.keys(api)) api[k] = servir(k, api[k]);
  api[RES] = servir(RES, () => sans(ressources(capacite)));
  api[HOTE] = servir(HOTE, hote);
  await page.addInitScript(() => {
    if (!location.protocol.startsWith('http')) return;
    localStorage.setItem('rtkc.animations', 'off');
    const temps = window.tempsRes = {};
    for(const evt of ['vigie:attente','vigie:rendu']) document.addEventListener(evt, () => {
      const main = document.querySelector('[data-lang]:not([hidden]) :is(main,[data-patience])');
      if (!main) return;
      function mesurer(cle) {
        if (cle in temps) return;
        temps[cle] = null;
        requestAnimationFrame(() => requestAnimationFrame(() => { temps[cle] = performance.now(); }));
      }
      if (main.querySelector('h1')) mesurer('utile');
      if (main.querySelector('h1') && !main.querySelector('[data-attente]') && main.querySelector('#gn-budget input')) mesurer('complete');
    });
  });
  const sansAttente = () => page.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) [data-attente]'));

  // ---- 1. Mesures : toutes les lectures au même délai, puis les ressources plus lentes que le reste
  // (leur route attend le contrôleur de maintenance et la base de données).
  page.setDefaultTimeout(40000);
  for (const [tous, lente] of [[400, 400], [1500, 1500], [400, 3000]]) {
    Object.assign(reglage, { tous, par: { [RES]: lente, [HOTE]: lente } });
    const tours = [];
    for (let i = 0; i < 3; i++) {
      await page.goto('about:blank');
      await ouvrir('ginan.html#gn-budget');
      await page.waitForFunction(() => window.tempsRes.utile && window.tempsRes.complete, null, { timeout: 30000 });
      tours.push(await page.evaluate(() => ({ ...window.tempsRes })));
    }
    const u = mediane(tours.map(t => t.utile)), c = mediane(tours.map(t => t.complete));
    console.log('mesure', tous, 'ms par lecture, ressources', lente, 'ms · 3 ouvertures · titre et panneaux', u, 'ms · page complète', c, 'ms');
    if (!MESURE && lente > tous) assert(u < tous + 600, 'titre et panneaux affichés sans attendre les ressources (' + u + ' ms)');
  }
  page.setDefaultTimeout(6000);
  if (MESURE) return;

  // ---- 2. Ressources lentes : panneaux en attente sans fausse valeur, puis remplis ; inventaire non lu.
  let n;
  for (const [nom,route,titre] of [['serveur.html#services',HOTE,/Mémoire par service/],['ginan.html#gn-budget',RES,/Budget de Ginan/]]) {
    Object.assign(reglage, { tous: 50, par: { [route]: 1500 } });
    await page.goto('about:blank');
    n = lectures.length;
    const fini=ouvrir(nom);
    const section=bloc.locator('[data-patience]');
    await section.locator('h1').waitFor();
    assert.equal(await section.locator('[data-attente]').count(),1);
    const texte=await section.innerText();
    assert.match(texte,titre);
    assert.match(texte,/Chargement…/);
    assert.doesNotMatch(texte,/inconnue|\b0 %|Aucun service|prochain relevé/);
    assert.equal(await section.locator('input,[role=alert]').count(),0);
    await fini;
    await sansAttente();
    assert.equal(await section.count(),0);
    if(route===HOTE) {
      assert.equal(await bloc.locator('#services .svs li').count(),3);
      assert.equal(await bloc.locator('#services').evaluate(el => el === document.activeElement), true, 'la cible reçoit le focus après chargement');
      assert.equal(await bloc.locator('#services tbody tr').count(),3);
    }
  }
  assert.match(await bloc.locator('#gn-budget').innerText(), /% de 8 Go/);
  assert.match(await bloc.locator('#gn-budget #f175486').inputValue(), /^2 sur 4$/);
  assert.equal(await bloc.locator('[data-ress="sans-ginan"]').count(), 0, 'Ginan est dans le relevé : pas de « non installé »');
  await page.waitForLoadState('networkidle');
  assert(!lectures.slice(n).some(x => x === HOTE), 'capacité dans le relevé : l’inventaire (/api/v1/host) n’est pas lu');
  console.log('ok    page affichée avant les ressources, panneaux remplis à leur arrivée, inventaire non lu');

  // ---- 3. Relecture : aucun panneau remis en attente.
  Object.assign(reglage, { tous: 150, par: {} });
  const vus = page.evaluate(async () => {
    let max = 0;
    const fin = Date.now() + 900;
    while (Date.now() < fin) {
      max = Math.max(max, document.querySelectorAll('[data-lang]:not([hidden]) [data-attente]').length);
      await new Promise(r => setTimeout(r, 30));
    }
    return max;
  });
  await page.evaluate(() => Vigie.relire());
  assert.equal(await vus, 0, 'aucun « Chargement… » pendant une relecture');
  console.log('ok    relecture sans panneau remis en attente');

  // ---- 4. Relevé sans capacité : l'inventaire est lu, et la mémoire totale en vient.
  capacite = false;
  Object.assign(reglage, { tous: 40, par: { [HOTE]: 800 } });
  await page.goto('about:blank');
  n = lectures.length;
  const lecture=ouvrir('ginan.html#gn-budget');
  await bloc.locator('[data-patience]').waitFor();
  assert.doesNotMatch(await bloc.locator('[data-patience]').innerText(), /inconnue/, 'mémoire totale pas encore lue : pas dite inconnue');
  await lecture;
  await bloc.locator('#gn-budget').first().getByText(/% de /).waitFor();
  assert.equal(lectures.slice(n).filter(x => x === HOTE).length, 1, 'inventaire lu une fois');
  assert.match(await bloc.locator('#gn-budget').first().innerText(), /25 %/, 'part de Ginan : 2 Go sur 8');
  capacite = true;
  console.log('ok    relevé sans capacité : mémoire totale lue dans l’inventaire');

  // ---- 4 bis. Relevé frais sans Ginan : le budget dit que le programme n'est pas installé.
  sansGinan = true;
  await page.goto('about:blank');
  await ouvrir('ginan.html#gn-budget');
  await bloc.locator('[data-ress="sans-ginan"]').waitFor();
  assert.match(await bloc.locator('[data-ress="sans-ginan"]').innerText(), /Ginan n’est pas installé sur ce serveur.*COMPOSE_PROFILES.*docker compose up -d ginan/);
  sansGinan = false;
  console.log('ok    Ginan absent du relevé : dit « non installé » au-dessus de son budget');

  // ---- 5. Ressources illisibles : dit sans les inventer ; hub muet : bandeau et « Réessayer ».
  Object.assign(reglage, { tous: 40, par: {}, panne: { [RES]: { status: 500, json: { error: 'panne' } } } });
  await page.goto('about:blank');
  await ouvrir('ginan.html#gn-budget');
  await bloc.locator('main').getByText(/La valeur n’est pas zéro/).waitFor();
  assert.equal(await bloc.locator('.offbar').count(), 0);
  assert.equal(await bloc.locator('#gn-budget input').count(),0);
  assert.match(await bloc.locator('#gn-budget summary').innerText(),/inconnu/);
  Object.assign(reglage, { par: { [RES]: 300 }, panne: { [RES]: { status: 503, body: 'Indisponible' } } });
  await page.goto('about:blank');
  await ouvrir('ginan.html#gn-budget');
  const bouton = bloc.locator('.offbar button');
  await bouton.waitFor();
  assert.match(await bloc.locator('.offbar').innerText(),/Aucun relevé reçu/);
  Object.assign(reglage, { par: {}, panne: {} });
  await bouton.click();
  await bouton.waitFor({ state: 'detached', timeout: 3000 });
  await bloc.locator('#gn-budget input').first().waitFor();
  console.log('ok    ressources illisibles dites telles ; hub muet : bandeau, puis « Réessayer »');

  hote.last = null;
  await page.goto('about:blank');
  await ouvrir('serveur.html#services');
  await sansAttente();
  const cible = bloc.locator('#services');
  assert.match(await cible.innerText(), /Aucun relevé disponible pour les services/);
  assert.equal(await cible.evaluate(el => el === document.activeElement), true);
}).catch(e => { console.error(e); process.exitCode = 1; });
