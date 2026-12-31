// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-base-chargement.cjs vigie build/gen/vigie
// Fiche d'une base (base.html) : l'en-tête et les onglets paraissent dès que le compte et la base sont
// lus ; chaque bloc se remplit à l'arrivée de sa lecture ; un bloc en attente dit « Chargement… » sans
// faux zéro ni fausse alerte ; une lecture en échec n'empêche pas le reste ; un onglet ne lit que ce
// qu'il montre. Données fabriquées (aucun hub, aucune donnée réelle). Les lectures sont retenues puis
// rendues sur commande (vigie-lectures-retenues.cjs) : l'essai juge l'ordre des lectures et le nombre
// de vagues, jamais une durée ; il ne dépend pas de la vitesse de la machine. Un affichage ou une
// lecture remis à plus tard par un minuteur est jugé par le délai demandé à ce minuteur. Seule mesure
// jugée : le temps de calcul des scripts de la page à l'ouverture, en temps processeur de son fil (pas
// en temps écoulé : il ne dépend pas des autres programmes de la machine), avec une large marge.
// MESURE=1 : seulement des temps, avec un délai simulé par lecture, sans aucun contrôle (sert à mesurer
// une ancienne version de base.js).
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
const retenues = require('./vigie-lectures-retenues.cjs');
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
  '/api/v1/stats/availability': { enabled: true, mountpoint: 'TEST', until: new Date(heure).toISOString(),
    windows: [{hours: 24, covered: 90, polls: 180, pct: 95}, {hours: 168, covered: 140, polls: 280, pct: 80},
      {hours: 720, covered: 156, polls: 312, pct: 75}] },
  '/api/v1/bases-live': { caster_up: true, items: [{ mountpoint: 'TEST', live: true }, { mountpoint: 'TES2', live: true }] },
  '/api/v1/bases-extras': { geoid_enabled: false, items: [{ mountpoint: 'TEST', country: { id: 'FRA', name: 'France' }, situation: 'roof' }] },
  [B + '/receiver']: { station: { version: '2.8.0', edition: 'station', arch: 'arm64' }, orders: [] },
  '/api/v1/bases/TES2/receiver': { orders: [] },
  '/api/v1/updates/releases': { releases: [{ id: 5, version: '2.9.0', edition: 'station', arch: 'arm64', notes: 'Corrections.', official: true },
    { id: 6, version: '3.0.0', edition: 'station', arch: 'arm64', notes: 'Non signée par le projet.', official: false }] },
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
  // Réponses du faux hub : une lecture peut être mise en panne. Sous MESURE=1 seulement, un délai par
  // lecture (« six » : six lectures à la fois au plus, comme un navigateur en HTTP/1.1).
  const reglage = { tous: 0, six: false, panne: {} };
  let enCours = 0;
  const file = [];
  const prendre = () => new Promise(fin => { if (!reglage.six || enCours < 6) { enCours++; fin(); } else { file.push(fin); } });
  const rendre = () => { enCours--; const s = file.shift(); if (s) { enCours++; s(); } };
  const servir = (chemin, json) => async route => {
    await prendre();
    try {
      if (reglage.tous) await attendre(reglage.tous);
      if (reglage.panne[chemin]) return await route.fulfill(reglage.panne[chemin]);
      return await route.fulfill({ json });
    } catch { /* page quittée pendant l'attente */ } finally { rendre(); }
  };
  for (const k of Object.keys(api)) api[k] = servir(k, api[k]);
  for (const k of Object.keys(donnees)) api[k] = servir(k, donnees[k]);

  // Premier affichage utile (titre et onglets de la fiche) et page complète (plus aucun bloc en
  // attente, courbes du signal et récepteurs dessinés), une trame de rendu passée.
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

  if (MESURE) {
    // Temps seulement, sans contrôle : délai simulé par lecture, lectures toutes ensemble puis six à la fois.
    page.setDefaultTimeout(40000);
    for (const [delai, six] of [[400, false], [1500, false], [400, true], [1500, true]]) {
      Object.assign(reglage, { tous: delai, six });
      const tours = [];
      for (let i = 0; i < 3; i++) {
        await page.goto('about:blank');
        await ouvrir('base.html#TEST');
        await page.waitForFunction(() => window.tempsFiche.utile && window.tempsFiche.complete, null, { timeout: 30000 });
        tours.push(await temps());
      }
      const u = mediane(tours.map(t => t.utile)), c = mediane(tours.map(t => t.complete));
      console.log('mesure', delai, 'ms par lecture,', six ? 'six lectures à la fois' : 'lectures sans limite', '· 3 ouvertures · en-tête et onglets', u, 'ms · fiche complète', c, 'ms');
    }
    return;
  }

  // Lectures retenues puis rendues sur commande : l'essai juge l'ordre des lectures, jamais une durée.
  const porte = await retenues(page);
  await ouvrir('base.html#TEST');
  const adresse = page.url().split('#')[0].replace(/base\.html$/, '');
  const aller = async quoi => {
    await page.goto('about:blank');
    porte.nouvelle(adresse);
    porte.retenir(quoi);
  };
  // Repos de la page (voir vigie-lectures-retenues.cjs). Les seuls minuteurs qu'une page au repos peut
  // encore attendre sont ses relances et relectures périodiques (5 s et plus) : un affichage ou une
  // lecture remis à plus tard par un minuteur plus court est refusé, sur le délai demandé.
  const PERIODIQUE = 5000;
  const repos = async o => {
    const r = await porte.repos(o);
    assert.deepEqual(r.minuteurs.filter(d => d < PERIODIQUE), [], 'au repos, la page n’attend aucun minuteur pour lire ou afficher (délais demandés, en ms)');
    return r;
  };
  // Ouvre la fiche avec des lectures retenues : l'en-tête peut ne pas paraître, on n'attend que le repos.
  const ouvrirRetenue = async (nom, quoi) => {
    await aller(quoi);
    await page.goto(adresse + nom);
    return repos({ auMoins: 1 });
  };
  // Ce que la page montre à l'instant, sans rien attendre : en-tête et onglets ; fiche complète (plus
  // aucun bloc en attente, courbes du signal et récepteurs dessinés).
  const vue = () => page.evaluate(() => {
    const main = document.querySelector('[data-lang]:not([hidden]) main');
    const tete = !!(main && main.querySelector('h1') && main.querySelector('nav[aria-label="Parties de la fiche"] a[aria-current="page"]'));
    return { tete, complete: tete && !main.querySelector('[data-attente]') && !!main.querySelector('svg.draw') && !!main.querySelector('tbody tr') };
  });
  const noms = liste => liste.map(c => c.replace('/api/v1/', '')).join(' ');
  const doubles = liste => liste.filter((c, i) => liste.indexOf(c) !== i);
  const SKY = [B + '/sky?hours=24', '/api/v1/bases/TES2/sky?hours=24'];

  // ---- 1. Vagues de lectures, toutes les lectures retenues. Une vague : les lectures que la page a
  // lancées et qui attendent leur réponse quand elle ne peut plus rien faire sans réponse.
  let vagues = null;
  for (let i = 0; i < 3; i++) {
    const v1 = await ouvrirRetenue('base.html#TEST', true);
    assert.deepEqual(doubles(v1.retenues), [], 'première vague : aucune lecture en double');
    for (const c of ['/api/v1/me', B, B + '/receivers']) assert(v1.retenues.includes(c), 'première vague : ' + c + ' part sans attendre aucune réponse (parties : ' + noms(v1.retenues) + ')');
    assert.equal(await bloc.locator('main h1').count(), 0, 'rien d’inventé avant la première réponse');
    // L'en-tête ne dépend que de la première vague (compte, base, lectures communes).
    porte.liberer(true);
    const v2 = await repos();
    assert(v2.retenues.length > 0, 'des lectures suivent la première vague (ciel des récepteurs)');
    // Jugé au repos, sans rien attendre : l'en-tête est là dès que la première vague est lue.
    let ecran = await vue();
    assert(ecran.tete, 'en-tête et onglets affichés après une seule vague de lectures (deuxième vague retenue : ' + noms(v2.retenues) + ')');
    assert.equal(await bloc.locator('main h1').innerText(), 'Essai Nantes');
    assert(!ecran.complete, 'la fiche n’est pas dite complète avant la deuxième vague');
    // La fiche complète tient en deux vagues (la base, ses récepteurs et le reste ensemble ; puis le
    // ciel de chaque récepteur et ce qui dépend du compte) : rien ne part après la deuxième.
    porte.liberer(true);
    const v3 = await repos();
    assert.deepEqual(v3.retenues, [], 'fiche complète en deux vagues de lectures (troisième vague : ' + noms(v3.retenues) + ')');
    ecran = await vue();
    assert(ecran.complete, 'fiche complète après deux vagues de lectures');
    assert(v2.retenues.includes(B + '/receivers?continuity=true'), 'trajet dès que la base locale et le rôle sont connus');
    for (const c of SKY) assert(v2.retenues.includes(c), 'deuxième vague : ' + c + ' (parties : ' + noms(v2.retenues) + ')');
    assert.equal(v3.parties.length, v1.retenues.length + v2.retenues.length, 'aucune lecture hors des deux vagues');
    assert.deepEqual(doubles(v3.parties), [], 'aucune lecture faite deux fois à l’ouverture');
    const vu = [v1.retenues.slice().sort(), v2.retenues.slice().sort()];
    if (vagues) assert.deepEqual(vu, vagues, 'mêmes vagues à chaque ouverture');
    vagues = vu;
  }
  console.log('ok    fiche complète en deux vagues de lectures, 3 ouvertures · vague 1 :', vagues[0].length, 'lectures en vol ensemble · vague 2 :', vagues[1].length);
  console.log('      vague 1 :', noms(vagues[0]));
  console.log('      vague 2 :', noms(vagues[1]));

  // Six lectures à la fois au plus, comme un navigateur en HTTP/1.1 : les six premières lancées
  // suffisent à l'en-tête et aux onglets ; la suite est rendue six par six, dans l'ordre des départs.
  for (let i = 0; i < 3; i++) {
    const v = await ouvrirRetenue('base.html#TEST', true);
    assert(v.retenues.length > 6, 'plus de six lectures à l’ouverture');
    assert.deepEqual(v.retenues, v.parties, 'lectures retenues dans l’ordre des départs');
    porte.liberer(6);
    let r = await repos();
    assert((await vue()).tete, 'en-tête et onglets affichés avec les six premières lectures (lancées : ' + noms(v.parties.slice(0, 6)) + ')');
    let lots = 1;
    while (r.retenues.length) { porte.liberer(6); lots++; r = await repos(); }
    assert((await vue()).complete, 'fiche complète une fois toutes les lectures rendues');
    assert.deepEqual(doubles(r.parties), [], 'aucune lecture faite deux fois à l’ouverture');
    if (i === 2) console.log('ok    six lectures à la fois : en-tête et onglets avec les six premières ·', r.parties.length, 'lectures rendues en', lots, 'fois');
  }

  // ---- 1 bis. Calcul des scripts à l'ouverture : temps processeur du fil de la page (horloge du fil,
  // pas le temps écoulé : une machine occupée par d'autres programmes ne le change pas). Ouverture
  // complète mesurée de 11 à 37 ms ; la limite laisse une large marge et refuse un rendu qui
  // calculerait des centaines de millisecondes.
  const CALCUL_MAX_MS = 200;
  const cdp = await page.context().newCDPSession(page);
  await cdp.send('Performance.enable', { timeDomain: 'threadTicks' });
  const calcul = async () => (await cdp.send('Performance.getMetrics')).metrics.find(x => x.name === 'ScriptDuration').value * 1000;
  const calculs = [];
  for (let i = 0; i < 3; i++) {
    await aller(false);
    const avant = await calcul();
    await page.goto(adresse + 'base.html#TEST');
    await repos({ auMoins: 1 });
    assert((await vue()).complete, 'fiche complète au repos, lectures non retenues');
    calculs.push(Math.round(await calcul() - avant));
  }
  await cdp.detach();
  assert(Math.max(...calculs) < CALCUL_MAX_MS, 'ouverture de la fiche : calcul des scripts sous ' + CALCUL_MAX_MS + ' ms de temps processeur (mesuré : ' + calculs.join(', ') + ' ms)');
  console.log('ok    calcul des scripts à l’ouverture :', calculs.join(', '), 'ms de temps processeur (limite', CALCUL_MAX_MS, 'ms)');

  // ---- 2. Lectures lentes (état en direct, récepteurs, statistiques, ciel) : la fiche est déjà là,
  // les blocs en attente le disent, sans faux zéro ni fausse alerte ; puis chaque bloc se remplit.
  const lentes = ['/api/v1/bases-live', B + '/receivers', '/api/v1/stats/bases/TEST', B + '/sky', '/api/v1/bases/TES2/sky'];
  let r = await ouvrirRetenue('base.html#TEST', nom => lentes.includes(nom));
  const nav = bloc.locator('main nav[aria-label="Parties de la fiche"]');
  await nav.waitFor().catch(() => assert.fail('en-tête et onglets affichés avant la fin des lectures lentes'));
  assert.deepEqual(r.retenues.slice().sort(), ['/api/v1/bases-live?mountpoints=TEST', B + '/receivers', B + '/receivers?continuity=true', '/api/v1/stats/bases/TEST?days=30'].sort(), 'les lectures lentes sont encore en vol');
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
  // L'état en direct arrive avant les récepteurs, les récepteurs avant les statistiques et le ciel.
  porte.liberer(nom => nom === '/api/v1/bases-live');
  await bloc.locator('main .ph').getByText(/^Diffuse/).waitFor();
  await repos();
  assert(await bloc.locator('main [data-attente]').count() >= 2, 'le reste charge encore');
  assert.equal(await bloc.locator('main tbody tr').count(), 0, 'récepteurs pas encore lus');
  porte.liberer(nom => nom === B + '/receivers');
  await bloc.locator('main tbody tr').first().waitFor();
  assert.match(await bloc.locator('main .ph p').innerText(), /2 récepteurs, propriétaire dupont/);
  r = await repos();
  for (const c of SKY) assert(r.retenues.includes(c), 'le ciel de chaque récepteur est demandé dès les récepteurs lus (' + c + ')');
  assert.equal(await bloc.locator('main svg.draw').count(), 0, 'courbes du signal pas encore lues');
  porte.liberer(nom => !nom.endsWith('/sky'));
  r = await repos();
  assert.deepEqual(r.retenues.slice().sort(), SKY.slice().sort(), 'seul le ciel reste à lire');
  assert.equal(await bloc.locator('main svg.draw').count(), 0, 'courbes du signal pas encore lues');
  assert(await bloc.locator('main [data-attente]').count() >= 1, 'le signal charge encore');
  assert.match(await kpis.innerText(), /Disponibilité\s*\n\s*99,[0-9]/, 'disponibilité des 30 jours, sans attendre le ciel');
  porte.liberer(true);
  await bloc.locator('main svg.draw').waitFor();
  await sansAttente();
  assert.match(await kpis.innerText(), /Disponibilité\s*\n\s*99,[0-9]/, 'disponibilité des 30 jours');
  const presence = await bloc.locator('main [data-disponibilite]').innerText();
  assert.match(presence, /24 h[\s\S]*90 \/ 96[\s\S]*7 j[\s\S]*140 \/ 672[\s\S]*30 j/, 'couverture de chaque fenêtre');
  assert.equal(await bloc.locator('main svg.draw path[fill="none"]').count(), 2, 'une courbe par récepteur');
  assert.equal(await nav.locator('a', { hasText: 'Mises à jour' }).locator('span').innerText(), '1', 'une version proposée sur l’onglet');
  console.log('ok    fiche affichée avant les lectures lentes, blocs remplis à leur arrivée, sans faux zéro');

  // ---- 3. Relecture périodique : les lectures refaites ne remettent aucun bloc en attente. Tout
  // changement de la page est observé, du départ de la relecture à sa dernière réponse.
  r = await repos();
  assert.deepEqual(r.retenues, []);
  porte.retenir(true);
  let n = lectures.length;
  const avant = r.parties.length;
  await page.evaluate(() => {
    const compter = () => document.querySelectorAll('[data-lang]:not([hidden]) main [data-attente]').length;
    const vus = window.attenteVue = { max: compter(), vues: 1 };
    new MutationObserver(() => { vus.max = Math.max(vus.max, compter()); vus.vues++; }).observe(document.documentElement, { childList: true, subtree: true, attributes: true, attributeFilter: ['data-attente', 'hidden'] });
    Vigie.relire();
  });
  r = await repos({ auMoins: avant + 1 });
  let fois = 0;
  while (r.retenues.length) {
    assert.equal(await bloc.locator('main [data-attente]').count(), 0, 'aucun « Chargement… » pendant une relecture');
    porte.liberer(true); fois++;
    r = await repos();
  }
  assert(fois >= 2, 'la relecture relit en deux vagues');
  await page.evaluate(() => new Promise(f => requestAnimationFrame(() => requestAnimationFrame(f))));
  assert.equal((await page.evaluate(() => window.attenteVue)).max, 0, 'aucun « Chargement… » pendant une relecture');
  assert(lectures.slice(n).some(x => x.startsWith(B + '/sky')), 'la relecture relit le ciel de l’onglet affiché');
  console.log('ok    relecture périodique sans bloc remis en attente');

  // ---- 4. Une lecture en échec n'empêche pas le reste.
  Object.assign(reglage, { panne: { '/api/v1/stats/bases/TEST': { status: 500, json: { error: 'panne' } }, [B + '/sky']: { status: 500, json: { error: 'panne' } } } });
  await aller(false);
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
  Object.assign(reglage, { panne: {} });
  await aller(false);
  n = lectures.length;
  await ouvrir('base.html#TEST/historique');
  await bloc.locator('main').getByText('Flux rétabli').waitFor();
  // Repos : la page n'a plus aucune lecture en vol et n'en lance plus.
  r = await repos({ auMoins: 1 });
  let lues = lectures.slice(n);
  assert.equal(lues.length, r.parties.length, 'toutes les lectures de l’onglet sont comptées');
  for (const inutile of [B + '/sky', '/api/v1/bases/TES2/sky', '/api/v1/stats/bases/TEST', '/api/v1/bases-motion', B + '/survey-requests']) {
    assert(!lues.some(x => x.startsWith(inutile)), 'onglet Historique : pas de lecture de ' + inutile);
  }
  n = lectures.length;
  porte.retenir(nom => nom.endsWith('/sky'));
  await nav.locator('a', { hasText: 'Qualité' }).click();
  assert.equal(await nav.locator('a[aria-current="page"]').innerText(), 'Qualité', 'l’onglet change tout de suite');
  await bloc.locator('main tbody tr').first().waitFor();
  r = await repos();
  assert.deepEqual(r.retenues.slice().sort(), SKY.slice().sort(), 'le ciel de chaque récepteur est demandé à l’ouverture de l’onglet Qualité');
  assert(await bloc.locator('main [data-attente]').count() >= 1, 'le signal de 24 h charge');
  assert.equal(await bloc.locator('main svg.draw').count(), 0, 'courbes du signal pas encore lues');
  porte.liberer(true);
  await bloc.locator('main svg.draw').waitFor();
  await sansAttente();
  await repos();
  lues = lectures.slice(n);
  assert.equal(lues.filter(x => x.startsWith(B + '/sky')).length, 1, 'ciel lu une fois à l’ouverture de l’onglet Qualité');
  assert.equal(lues.filter(x => x.startsWith(B + '/receivers')).length, 0, 'les récepteurs déjà lus ne sont pas relus');
  console.log('ok    lectures limitées à l’onglet affiché, complétées au changement d’onglet');

  // ---- 6. Hub muet pendant les lectures tardives : bandeau et « Réessayer », comme ailleurs.
  Object.assign(reglage, { panne: { [B + '/sky']: { status: 503, body: 'Indisponible' } } });
  r = await ouvrirRetenue('base.html#TEST', nom => nom === B + '/sky');
  assert.deepEqual(r.retenues, [SKY[0]], 'le ciel est la seule lecture encore en vol');
  assert.equal(await bloc.locator('main h1').innerText(), 'Essai Nantes', 'la fiche est affichée avant la lecture tardive');
  const bouton = bloc.locator('.offbar button');
  assert.equal(await bouton.count(), 0, 'pas de bandeau avant la réponse du hub muet');
  // La réponse du hub muet arrive : la fiche est relue (le ciel n'est plus retenu), le hub reste muet.
  porte.retenir(false);
  porte.liberer(true);
  await bouton.waitFor();
  assert.equal(await bloc.locator('main h1').innerText(), 'Essai Nantes', 'la fiche reste affichée sous le bandeau');
  Object.assign(reglage, { panne: {} });
  n = (await repos()).parties.length;
  await bouton.click();
  // Jugé au repos de la page relue, sans rien attendre : plus de bandeau, fiche complète.
  await repos({ auMoins: n + 1 });
  assert.equal(await bouton.count(), 0, '« Réessayer » retire le bandeau');
  assert((await vue()).complete, '« Réessayer » complète la fiche');
  assert.equal(await bloc.locator('main [data-attente]').count(), 0);
  console.log('ok    hub muet pendant les lectures tardives : bandeau, puis « Réessayer » complète la fiche');

  // ---- 6 bis. Point de la position de référence : enregistré, ou déduit de l'antenne annoncée (mêmes
  // règles que mh_ppp_ref_point_of), et dit comme tel ; rien sans position enregistrée.
  const ecef = bloc.locator('main section', { hasText: 'Position de référence ECEF' });
  for (const [point, antenne, attendu] of [
    ['marker', 'ADVNULLANTENNA', /Point de cette position : repère au sol\./],
    ['arp', 'ADVNULLANTENNA', /Point de cette position : ARP[^.]*\)\./],
    ['apc_l1', 'TRM59800.00     NONE', /Point de cette position : centre de phase L1\./],
    [null, 'TRM59800.00     NONE', /Point de cette position : ARP[^.]*, déduit de l’antenne annoncée\./],
    [null, 'ADVNULLANTENNA', /Point de cette position : centre de phase L1, déduit de l’antenne annoncée\./],
    [null, null, /Point de cette position : ARP[^.]*, déduit de l’antenne annoncée\./]]) {
    Object.assign(base, { ref_point: point, receiver: antenne ? { antenna: antenne } : {} });
    await aller(false);
    await ouvrir('base.html#TEST/acces');
    await ecef.waitFor();
    assert.match(await ecef.innerText(), attendu, 'point ' + point + ', antenne ' + antenne);
  }
  const position = { ref_x: base.ref_x, ref_y: base.ref_y, ref_z: base.ref_z };
  Object.assign(base, { ref_x: null, ref_y: null, ref_z: null });
  await aller(false);
  await ouvrir('base.html#TEST/acces');
  await ecef.waitFor();
  assert.doesNotMatch(await ecef.innerText(), /Point de cette position/, 'aucun point sans position enregistrée');
  Object.assign(base, position);
  console.log('ok    point de la position de référence, enregistré ou déduit de l’antenne');

  // ---- 7. Base inconnue : dite tout de suite, sans bloc en attente.
  await aller(false);
  await ouvrir('base.html#NOPE');
  await bloc.locator('main').getByText('Base inconnue').waitFor();
  assert.equal(await bloc.locator('main [data-attente]').count(), 0);
  console.log('ok    base inconnue');
}).catch(e => { console.error(e); process.exitCode = 1; });
