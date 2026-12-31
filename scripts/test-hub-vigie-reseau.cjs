// SPDX-License-Identifier: AGPL-3.0-or-later
// Pages du groupe « Réseau » de l'interface Vigie (/vigie/caster.html, flux.html, sessions.html,
// transformations.html, vbs.html), dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute autre
// adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise.
// Données réelles créées par l'API du hub : deux bases, un compte propriétaire qui donne son accord
// pour la page d'état publique, des transformations créées, modifiées, arrêtées, redémarrées et
// supprimées depuis la page, avec relecture par l'API. Le banc n'a pas de caster : les sessions
// ouvertes et la coupure d'une session sont simulées (réponses du hub remplacées, et dit comme tel) ;
// « Régénérer et recharger » et l'inspecteur RTCM doivent alors dire l'échec du hub.
// VBS : sans vbsd au banc, la couverture, les sondes, les bases de la carte et les décisions de vbsd
// sont simulées (réponses du hub remplacées), ainsi que la lecture du hub (âge, vbsd absent, bases du calcul,
// portée, mer) ; VIGIE_CAPTURES : capture de la vue (deviceScaleFactor 2).
// Usage : node scripts/test-hub-vigie-reseau.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-reseau.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}

// Code TOTP (RFC 6238 : SHA-1, 6 chiffres, 30 s) d'un secret en base 32, comme scripts/test-hub-vigie-compte.cjs.
function totp(b32) {
  const al = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567';
  let bits = '';
  for (const c of b32.replace(/=+$/, '').toUpperCase()) bits += al.indexOf(c).toString(2).padStart(5, '0');
  const cle = Buffer.from(bits.match(/.{8}/g).map((b) => parseInt(b, 2)));
  const t = Buffer.alloc(8);
  t.writeBigUInt64BE(BigInt(Math.floor(Date.now() / 30000)));
  const h = require('crypto').createHmac('sha1', cle).update(t).digest();
  const o = h[h.length - 1] & 15;
  return String((h.readUInt32BE(o) & 0x7fffffff) % 1000000).padStart(6, '0');
}

let n = 0;
function eq(obtenu, attendu, quoi) {
  n++;
  assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »');
  console.log('ok    ' + quoi);
}
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function contexte(largeur) {
    const ctx = await nav.newContext({ viewport: { width: largeur || 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  async function page(ctx) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    // Boîtes de confirmation : réponse réglée par l'essai, texte gardé.
    p.dialogues = [];
    p.reponse = true;
    p.on('dialog', (d) => { p.dialogues.push(d.message()); return p.reponse ? d.accept() : d.dismiss(); });
    return p;
  }
  async function api(p, methode, chemin, corps) {
    return p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
  }
  async function connecter(p, nom, mdp) {
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const r = await api(p, 'POST', '/api/v1/auth/login', { username: nom, password: mdp });
    ok(r.s === 200, `connexion de ${nom} par l'API (${r.s})`);
  }
  const vis = (p) => p.locator('[data-lang]:not([hidden])');
  const main = (p) => vis(p).locator('main');
  async function ouvrir(p, chemin) {
    await p.goto(HUB + '/vigie/' + chemin, { waitUntil: 'networkidle' });
    await p.waitForFunction(() => { const m = document.querySelector('[data-lang]:not([hidden]) main h1'); return m && m.textContent.length > 0; });
  }
  // Réseau › VBS, vue détaillée : carte de couverture, résumé, légende, « Recalculer », décision pour une position.
  const FAUSSE_COUV = {
    computed_at: new Date(Date.now() - 5 * 60000).toISOString(),
    tiles: [
      { tile: 'H+0001+0001', clat: 44.20, clon: 4.80, h: 120, staid: 101, served: true, rule: 'R2', reason: 'homogeneous cluster', nearest_km: 14.2, family: 'mosaic', master: 'BASEA', naux: 3, longest_km: 38.5, inside_hull: true },
      { tile: 'H+0001+0002', clat: 44.20, clon: 5.05, h: 140, staid: 102, served: true, rule: 'R4', reason: 'mixed cluster', nearest_km: 18.0, family: 'other', master: 'BASEA', naux: 2, longest_km: 41.0, inside_hull: true },
      { tile: 'H+0002+0001', clat: 44.40, clon: 4.92, h: 90, staid: 103, served: true, rule: 'R2', reason: 'homogeneous cluster', nearest_km: 21.4, family: 'um980', master: 'BASEB', naux: 4, longest_km: 45.2, inside_hull: true },
      { tile: 'H+0002+0002', clat: 44.00, clon: 4.67, h: 80, staid: 104, served: false, rule: 'R1', reason: 'nearest base 4.1 km: direct RTK', nearest_km: 4.1, family: null, master: null, naux: null, longest_km: null, inside_hull: null },
      { tile: 'H+0003+0001', clat: 44.00, clon: 5.17, h: 300, staid: 105, served: false, rule: 'R0', reason: 'density too low', nearest_km: 62.0, family: null, master: null, naux: null, longest_km: null, inside_hull: null },
      { tile: 'H+0003+0002', clat: 44.60, clon: 5.30, h: 600, staid: 106, served: false, rule: 'R0', reason: 'no bases within 80 km', nearest_km: 0, family: null, master: null, naux: null, longest_km: null, inside_hull: null },
    ],
  };
  const FAUSSES_SONDES = [
    { id: 1, name: 'sonde-nord', lat: 44.30, lon: 4.98, alt: 150, enabled: true, state: 'synthesised' },
    { id: 2, name: 'sonde-eteinte', lat: 44.15, lon: 4.75, alt: 100, enabled: false, state: 'disabled' },
  ];
  // Bases (GET /api/v1/rovers/map, GeoJSON) : deux dans l'emprise des tuiles, une loin (hors de la carte).
  const base = (mp, lon, lat) => ({ type: 'Feature', geometry: { type: 'Point', coordinates: [lon, lat] }, properties: { kind: 'base', mountpoint: mp } });
  const FAUSSES_BASES = { type: 'FeatureCollection', features: [base('BASEA', 4.82, 44.12), base('BASEB', 4.62, 44.47), base('LOIN', -1.5, 47.2),
    { type: 'Feature', geometry: { type: 'Point', coordinates: [4.9, 44.3] }, properties: { kind: 'rover' } }] };
  const FAUSSE_DECISION = { tile: 'H+0001+0001', staid: 101, centre_lat: 44.2, centre_lon: 4.8, h: 120, rule: 'R2', served: true, reason: 'homogeneous cluster',
    nearest_km: 14.2, bases: [{ mp: 'BASEA', frame: 'ETRF2000', rec: 'SEPT MOSAIC-X5', role: 'MASTER' }, { mp: 'BASEB', frame: 'ETRF2000', rec: 'SEPT MOSAIC-X5', role: 'AUX' }],
    master: 'BASEA', naux: 1, longest_km: 38.5, inside_hull: true, recipe: null, extrapolation_km: null, leverage: null, master_km: 14.2, backup: null, test: null, raw: 'tile H+0001+0001 R2 served' };
  // Lecture du hub (GET /api/v1/vbs/coverage/assessment) simulée : calcul de 29 jours, vbsd absent,
  // une tuile trop loin, une tuile dont les bases du calcul sont muette et archivée.
  const FAUSSE_LECTURE = {
    computed_at: new Date(Date.now() - 29 * 86400000).toISOString(), age_s: 29 * 86400, stale_after_s: 43200, stale: true, engine: 'missing', vbsd_feeds: 0,
    historical: true, max_km: 28, sea_mask: true,
    bases: [{ mp: 'BASEA', lat: 44.12, lon: 4.82, state: 'active', tiles: 1 }, { mp: 'BASEB', lat: 44.47, lon: 4.62, state: 'silent', tiles: 2 },
      { mp: 'ARC', lat: 44.35, lon: 5.2, state: 'archived', tiles: 1 }, { mp: 'PARTIE', lat: null, lon: null, state: 'unknown', tiles: 1 }],
    tiles: [
      { tile: 'H+0001+0001', status: 'vbs', engine_status: 'vbs', why: null, used: ['BASEA', 'BASEB'], active_km: 9.1 },
      { tile: 'H+0001+0002', status: 'out', engine_status: 'vbs', why: 'too_far', used: ['PARTIE'], active_km: 30.2 },
      { tile: 'H+0002+0001', status: 'near', engine_status: 'vbs', why: 'bases_inactive', used: ['BASEB', 'ARC'], active_km: 27.9 },
      { tile: 'H+0002+0002', status: 'near', engine_status: 'near', why: null, active_km: 10.0 },
      { tile: 'H+0003+0001', status: 'out', engine_status: 'near', why: 'too_far', active_km: 30.4 },
      { tile: 'H+0003+0002', status: 'out', engine_status: 'out', why: null, active_km: 49.0 },
    ],
    counts: { vbs: 1, near: 2, out: 3 },
  };
  const COUV_ANCIENNE = Object.assign({}, FAUSSE_COUV, { computed_at: FAUSSE_LECTURE.computed_at });
  const json = (corps, statut) => (q) => q.fulfill({ status: statut || 200, contentType: 'application/json', body: JSON.stringify(corps) });
  async function simulerVbs(p) {
    await p.route('**/api/v1/vbs/coverage', json(FAUSSE_COUV));
    await p.route('**/api/v1/vbs/probes', json(FAUSSES_SONDES));
    await p.route('**/api/v1/rovers/map', json(FAUSSES_BASES));
  }
  // Un des messages de la page (la vue VBS en a plusieurs : couverture, décision, interrupteur).
  async function messageVbs(p, motif) {
    await p.waitForFunction((src) => Array.from(document.querySelectorAll('[data-lang]:not([hidden]) main .msg')).some((m) => new RegExp(src).test(m.textContent.trim())),
      motif.source, { timeout: 20000 });
    return p.evaluate((src) => Array.from(document.querySelectorAll('[data-lang]:not([hidden]) main .msg')).map((m) => m.textContent.trim()).find((x) => new RegExp(src).test(x)), motif.source);
  }
  // Réponses retardées à volonté. La page partage la session du banc, jamais ses écritures.
  async function vbsContexte(source, langue, largeur) {
    const p = await page(source.context()), en = langue === 'en';
    const langueInitiale = await source.evaluate(() => localStorage.getItem('rtkc.lang'));
    await p.setViewportSize({ width: largeur, height: 900 });
    await p.addInitScript(l => localStorage.setItem('rtkc.lang', l), langue);
    const chemin = '/api/v1/vbs/zones/settings';
    const reg = (await api(source, 'GET', chemin)).j;
    const statut = (await api(source, 'GET', '/api/v1/vbs')).j;
    const zone = { name: 'ESSAI', shape: 'hex', area_km2: 225, box: [41, 1, 42, 2] };
    const envois = [], lectures = [], interdites = [];
    let demo = true, panne = 'demo', zones = { ...reg, zones: [zone], enabled: false };
    let attenteDecision, attenteTrace, attenteEnvoi, capacites;
    const bloquer = () => {
      let finir;
      const attente = new Promise((resolve) => { finir = resolve; });
      return { attente, finir };
    };
    const m = main(p), v = (k) => m.locator('[data-vbs="' + k + '"]'), z = (k) => v('zones').locator('[data-zone="' + k + '"]');
    const relire = () => p.evaluate(() => Vigie.rafraichir());
    await p.route('**/api/v1/**', async (q) => {
      const r = q.request(), k = new URL(r.url()).pathname;
      if (r.method() !== 'GET') {
        if (k === chemin && r.method() === 'PUT') {
          envois.push(r.postDataJSON());
          if (attenteEnvoi) await attenteEnvoi.attente;
          zones = { ...zones, ...r.postDataJSON() };
          return json(zones)(q);
        }
        interdites.push(k);
        return json({}, 403)(q);
      }
      lectures.push(k);
      if (k === '/api/v1/demo/settings') return panne === 'mode' ? json({}, 500)(q) : json({ enabled: demo, active: demo })(q);
      if (k === '/api/v1/demo/vbs') return panne === 'demo' ? json({}, 500)(q) : json(demo ?
        { active: true, demo: true, status: statut, coverage: FAUSSE_COUV, bases: [], probes: [], rovers: [] } : { active: false })(q);
      if (k === '/api/v1/demo/vbs/decide') {
        if (attenteDecision) await attenteDecision.attente;
        return json({ ...FAUSSE_DECISION, master: 'SIMULE', demo: true })(q);
      }
      if (k === '/api/v1/vbs' && capacites) return json({ ...statut, runtime: {
        usage: {}, limits: {}, clients_by_mode: {}, capabilities: capacites
      } })(q);
      if (k === chemin) return json(zones)(q);
      if (k === '/api/v1/vbs/coverage') return panne === 'couverture' ? json({}, 500)(q) : json(FAUSSE_COUV)(q);
      if (k === '/api/v1/vbs/coverage/assessment') return json({}, 500)(q);
      if (k === '/api/v1/vbs/probes') return json(FAUSSES_SONDES)(q);
      if (k === '/api/v1/rovers/map') {
        const fictive = base('FICTIVE', 4.77, 44.12);
        fictive.properties.demo = true;
        return json({ ...FAUSSES_BASES, features: [...FAUSSES_BASES.features, fictive] })(q);
      }
      return q.continue();
    });
    try {
      await ouvrir(p, 'vbs.html');
      eq([await p.locator('html').getAttribute('lang'), await p.evaluate(() => innerWidth)], [langue, largeur],
        'vbs : scénario de changement de contexte ' + langue + ' à ' + largeur + ' px');
      eq([await vis(p).locator('[data-demo-bandeau]').count(), await v('eteindre').count(), await v('zones').count(),
        lectures.includes('/api/v1/vbs/coverage')], [1, 0, 0, false], 'vbs : panne en démonstration, aucun accès aux réglages ni à la couverture du service');
      panne = 'mode';
      await relire();
      eq(await m.locator('[data-vbs="allumer"], [data-vbs="eteindre"], [data-vbs="zones"]').count(), 0, 'vbs : mode inconnu, aucune commande');
      panne = '';
      await relire();
      const lat = v('decider').locator('[name="lat"]');
      await lat.fill('44.2');
      await v('decider').locator('[name="lon"]').fill('4.8');
      await v('demander').click();
      await v('reponse').filter({ hasText: 'SIMULE' }).waitFor();
      demo = false;
      await relire();
      eq([await v('reponse').count(), await lat.inputValue()], [0, ''], 'vbs : ni position ni décision fictive après retour au service');
      demo = true;
      await relire();
      await lat.fill('44.2');
      await v('decider').locator('[name="lon"]').fill('4.8');
      attenteDecision = bloquer();
      const depart = p.waitForRequest('**/api/v1/demo/vbs/decide?*'), retour = p.waitForResponse('**/api/v1/demo/vbs/decide?*');
      await v('demander').click();
      await depart;
      demo = false;
      panne = 'couverture';
      await relire();
      attenteDecision.finir();
      await (await retour).finished();
      await relire();
      eq(await v('reponse').count(), 0, 'vbs : réponse tardive de démonstration ignorée');
      const erreur = await v('couverture').innerText();
      ok((en ? /Unable to read coverage/ : /Impossible de lire la couverture/).test(erreur) &&
        !(en ? /No coverage computed/ : /Aucune couverture calculée/).test(erreur), 'vbs : lecture en échec distincte du calcul vide');
      panne = '';
      await relire();
      ok((en ? /Assessment unavailable/ : /Évaluation indisponible/).test(await v('couverture').innerText()), 'vbs : absence d’évaluation signalée sur la carte');
      eq(await v('carte').locator('[data-vbs="base"] title').allTextContents(), ['Base BASEA', 'Base BASEB'],
        'vbs : base fictive ignorée même si le contexte change en cours de lecture');
      capacites = { zones: false, reference_reload: false, live_gnss_age: true };
      await relire();
      const limite = en ? /does not support custom zones/ : /ne prend pas en charge les zones/;
      ok(limite.test(await v('zones').innerText()) &&
        (en ? /Reference reload.*no/ : /Rechargement.*non/).test((await v('references').innerText()).replace(/\s+/g, ' ')) &&
        (en ? /Live GNSS age.*yes/ : /Âge GNSS en direct.*oui/).test((await v('gnss').innerText()).replace(/\s+/g, ' ')),
      'vbs : limites du moteur observé visibles, sans inventer de capacité');
      capacites = undefined;
      await relire();
      eq([limite.test(await v('zones').innerText()), envois.length], [false, 0],
        'vbs : sans rapport, aucun refus inventé ni envoi automatique');
      const mutations = await v('carte').evaluate(async (svg) => {
        const nom = svg.querySelector('g[data-vbs="nom"]');
        let nb = 0;
        const obs = new MutationObserver((r) => { nb += r.length; });
        obs.observe(nom, { attributes: true, attributeFilter: ['transform'] });
        for (let i = 0; i < 10; i++) Vigie.rendre();
        await new Promise(requestAnimationFrame);
        nb = 0;
        svg.setAttribute('viewBox', svg.getAttribute('viewBox'));
        await new Promise(requestAnimationFrame);
        obs.disconnect();
        return { nb, garde: nom.isConnected };
      });
      ok(mutations.garde && mutations.nb <= 1, 'vbs : un seul placement des noms après dix rendus');
      const choix = v('carte').locator('[data-pos][tabindex="0"]');
      eq(await choix.count(), 1, 'vbs : un seul arrêt de tabulation pour les points de la carte');
      await choix.press('ArrowRight');
      await p.keyboard.press('Enter');
      eq([await lat.inputValue(), await v('decider').locator('[name="lon"]').inputValue()], ['44.2', '5.05'], 'vbs : deuxième tuile au clavier');
      attenteTrace = bloquer();
      await p.route('**/geo/pays/FRA.json', async (q) => { await attenteTrace.attente; await q.continue(); });
      const trace = p.waitForRequest('**/geo/pays/FRA.json'), traceRetour = p.waitForResponse('**/geo/pays/FRA.json');
      await z('ajouter').click();
      await trace;
      await z('enregistrer').click();
      await z('annuler').click();
      attenteTrace.finir();
      await (await traceRetour).finished();
      await relire();
      eq([await z('ligne').count(), envois.length], [1, 0], 'zones : annuler pendant le tracé du pays ne déclenche jamais une sauvegarde');
      attenteEnvoi = bloquer();
      const ecriture = p.waitForRequest((q) => q.method() === 'PUT' && q.url().endsWith(chemin));
      await z('surface').fill('400');
      await z('surface').press('Tab');
      await z('enregistrer').click();
      await ecriture;
      await p.evaluate(() => Vigie.rendre());
      ok(!await z('surface').isEditable() && await z('ou').isDisabled(), 'zones : formulaire figé pendant l’envoi même après rendu');
      attenteEnvoi.finir();
      await messageVbs(p, en ? /^Zones saved/ : /^Zones enregistrées/);
      eq([envois.length, envois[0].zones[0].area_km2, await z('surface').inputValue(), await z('surface').isEditable()],
        [1, 400, '400', true], 'zones : une seule version envoyée et relue');
      eq(interdites, [], 'vbs : aucune autre écriture');
    } finally {
      for (const a of [attenteDecision, attenteTrace, attenteEnvoi]) if (a) a.finir();
      await p.close();
      await source.evaluate(l => l === null ? localStorage.removeItem('rtkc.lang') : localStorage.setItem('rtkc.lang', l), langueInitiale);
    }
  }
  async function vbsDetail(p) {
    // Sans vbsd (banc) : aucune couverture, la raison est dite ; « Recalculer » dit l'échec du hub.
    await ouvrir(p, 'vbs.html');
    const couv = main(p).locator('section[data-vbs="couverture"]');
    ok(/Aucune couverture calculée/.test(await couv.textContent()) && /vbsd n’est pas disponible dans ce conteneur/.test(await couv.textContent()),
      'vbs : sans vbsd, « aucune couverture calculée » et pourquoi');
    eq(await main(p).locator('svg[data-vbs="carte"]').count(), 0, 'vbs : pas de carte sans couverture');
    await main(p).locator('button[data-vbs="recalculer"]').click();
    let mv = await messageVbs(p, /^Le calcul n’a pas été demandé/);
    ok(mv.length > 30, 'vbs : « Recalculer » sans vbsd : échec du hub dit (' + mv + ')');
    // Couverture, sondes et bases simulées.
    await simulerVbs(p);
    let refresh = 0;
    await p.route('**/api/v1/vbs/coverage/refresh', (q) => { refresh++; return json({ scheduled: true })(q); });
    await ouvrir(p, 'vbs.html');
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"]'));
    const carte = main(p).locator('svg[data-vbs="carte"]');
    eq([await carte.locator('[data-classe="vbs"]').count(), await carte.locator('[data-classe="near"]').count(), await carte.locator('[data-classe="hors"]').count()], [3, 2, 1],
      'vbs : tuiles colorées selon la décision (3 station virtuelle, 2 base la plus proche, 1 hors couverture)');
    const opF = await p.evaluate(() => {
      const m = document.querySelector('[data-lang]:not([hidden]) main'), t = {}, l = {};
      m.querySelectorAll('svg[data-vbs="carte"] [data-classe]').forEach((e) => { t[e.getAttribute('data-classe')] = e.getAttribute('fill-opacity'); });
      m.querySelectorAll('[data-classe-cle]').forEach((e) => { l[e.getAttribute('data-classe-cle')] = e.getAttribute('data-opacite'); });
      return { t, l };
    });
    ok(Object.keys(opF.t).length === 3 && Object.entries(opF.t).every(([k, v]) => opF.l[k] === v) && opF.t.vbs === '0.72' && opF.t.hors === '0.5',
      'vbs : sans fond réel, tuiles franches (0,72 ; hors couverture 0,5) et légende identique (' + JSON.stringify(opF) + ')');
    eq(await carte.locator('[data-vbs="sonde"]').count(), 1, 'vbs : sonde active en losange (la sonde éteinte n\'est pas dessinée)');
    ok(await carte.locator('path[fill-rule]').count() > 0, 'vbs : fond du monde servi par le hub (/geo/monde.json) sous les tuiles');
    // Fond lisible même à l'intérieur des terres : mer et terres de teintes distinctes, et distinctes du
    // fond de la carte (avant : terres de la couleur de la carte, mer presque transparente).
    const teintes = await p.evaluate(() => {
      const m = document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"]');
      const f = (sel) => { const e = m.querySelector(sel); return e ? getComputedStyle(e).fill : null; };
      return { mer: f('rect[data-vbs="mer"]'), terre: f('path[data-vbs="terre"]'), carte: getComputedStyle(m.closest('section')).backgroundColor };
    });
    ok(teintes.mer && teintes.terre && teintes.mer !== teintes.terre && teintes.terre !== teintes.carte && teintes.mer !== teintes.carte,
      'vbs : mer, terres et fond de la carte de teintes distinctes (' + JSON.stringify(teintes) + ')');
    // Pas de grand vide entre les cartes du haut et « Couverture » : l'écart est celui de la grille.
    const ecart = await p.evaluate(() => {
      const c = document.querySelector('[data-lang]:not([hidden]) main section[data-vbs="couverture"]');
      const g = c.closest('.g').previousElementSibling;
      return Math.round(c.getBoundingClientRect().top - g.getBoundingClientRect().bottom);
    });
    ok(ecart >= 0 && ecart <= 24, 'vbs : écart entre les cartes du haut et « Couverture » (' + ecart + ' px)');
    // Sans mode démonstration : rien de fictif sur la page VBS réelle.
    ok(await main(p).locator('[data-vbs="fictif"], [data-fictif]').count() === 0 && !(await api(p, 'GET', '/api/v1/demo/vbs')).j.active,
      'vbs : sans mode démonstration, aucun VBS fictif');
    eq(await carte.locator('[data-vbs="base"] title').allTextContents(), ['Base BASEA', 'Base BASEB'], 'vbs : bases en repère (celles de l\'emprise seulement, pas les rovers)');
    const t0 = await carte.locator('[data-classe="near"] title').first().textContent();
    ok(/H\+0002\+0002 · refusée \(R1, déjà couvert : le RTK direct gagne\)/.test(t0) && /base la plus proche 4,1 km/.test(t0), 'vbs : infobulle d\'une tuile (règle, motif, base la plus proche)');
    const resume = await main(p).locator('[data-vbs="resume"]').textContent();
    ok(/Tuiles calculées6/.test(resume) && /Station virtuelle3 50 %/.test(resume) && /Base la plus proche2 33 %/.test(resume) && /Hors couverture1 17 %/.test(resume) && /Sondes actives1/.test(resume),
      'vbs : résumé chiffré (tuiles, parts par décision, sondes)');
    const leg = await main(p).locator('[data-vbs="legende"]').textContent();
    ok(/Station virtuelle 3/.test(leg) && /Base la plus proche 2/.test(leg) && /Hors couverture 1/.test(leg) && /Base/.test(leg) && /Sonde/.test(leg), 'vbs : légende (classes comptées, base, sonde)');
    ok(/calculée /.test(await couv.locator('h2 + span').textContent()), 'vbs : heure du calcul');
    // Zoom de la carte de couverture (viewBox seul, tuiles non redessinées) : cadrage de départ sur les
    // tuiles, « + », glisser, molette seule et Ctrl + molette, « Tout voir », zoom gardé quand la page est
    // redessinée ; au zoom minimal, la molette vers le bas fait défiler la page.
    const vbVbs = () => carte.getAttribute('viewBox').then((v) => v.split(/[\s,]+/).map(Number));
    const vb0 = await vbVbs();
    const cadrage = await p.evaluate(() => {
      const s = document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"]'), r = s.getBoundingClientRect();
      const t = Array.from(s.querySelectorAll('[data-classe]')).map((e) => e.getBoundingClientRect());
      const g = Math.min(...t.map((x) => x.left)), d = Math.max(...t.map((x) => x.right)), h = Math.min(...t.map((x) => x.top)), b = Math.max(...t.map((x) => x.bottom));
      return { dedans: g >= r.left && d <= r.right && h >= r.top && b <= r.bottom, part: Math.max((d - g) / r.width, (b - h) / r.height), hauteur: r.height / r.width };
    });
    ok(vb0[0] === 0 && vb0[1] === 0 && cadrage.dedans && cadrage.part > 0.85, 'vbs : cadrage de départ sur l\'emprise des tuiles (' + JSON.stringify(cadrage) + ')');
    const premiere = carte.locator('[data-classe="vbs"]').first();
    const tuile0 = await premiere.evaluate((e) => e.outerHTML);
    await main(p).locator('[data-zoom-action="plus"]').click();
    const vb1 = await vbVbs();
    ok(vb1[2] < vb0[2] / 1.5 && vb1[3] < vb0[3] / 1.5, 'vbs : « + » rapproche la carte (viewBox ' + vb0.join(' ') + ' → ' + vb1.map((z) => z.toFixed(1)).join(' ') + ')');
    ok(await premiere.evaluate((e) => e.outerHTML) === tuile0, 'vbs : zoom par le viewBox, tuiles non redessinées');
    ok(/scale\(0\.6/.test(await carte.locator('g[data-vbs="nom"]').first().getAttribute('transform')), 'vbs : noms des bases à taille constante à l\'écran après zoom');
    // Glisser déplace la carte zoomée, et ne remplit pas la position (pas un clic).
    await carte.scrollIntoViewIfNeeded();
    const bx = await carte.boundingBox();
    await p.mouse.move(bx.x + bx.width * 0.5, bx.y + bx.height * 0.5);
    await p.mouse.down();
    await p.mouse.move(bx.x + bx.width * 0.5 + 60, bx.y + bx.height * 0.5 + 30, { steps: 6 });
    await p.mouse.up();
    const vb2 = await vbVbs();
    ok(vb2[0] < vb1[0] && vb2[2] === vb1[2], 'vbs : glisser déplace la carte zoomée (x ' + vb1[0].toFixed(1) + ' → ' + vb2[0].toFixed(1) + ')');
    eq(await main(p).locator('form[data-vbs="decider"] input[name="lat"]').inputValue(), '', 'vbs : un glissé ne remplit pas la position');
    // Molette seule (décision du 21/12/2026), puis Ctrl + molette : zoom autour du pointeur, événement
    // retenu (la page ne défile pas), sans nouveau rendu de la page.
    await p.evaluate(() => {
      window.__rendusVbs = 0; document.addEventListener('vigie:rendu', () => { window.__rendusVbs++; });
      window.__wheelVbs = []; window.addEventListener('wheel', (e) => window.__wheelVbs.push(e.defaultPrevented));
    });
    // Molette : attendre son effet (10 s au plus) avant de relire ; une attente fixe ne suffit pas sur une
    // machine chargée. Sans effet, la vérification qui suit échoue comme avant.
    const effet = async (vu) => { for (let i = 0; i < 200 && !(await vu()); i++) await p.waitForTimeout(50); };
    const yVbs = await p.evaluate(() => window.scrollY), tuileH = await premiere.elementHandle();
    await p.mouse.wheel(0, -300);
    await effet(async () => (await vbVbs())[2] < vb2[2]);
    await p.waitForTimeout(100);
    const vb2b = await vbVbs();
    const wVbs = await p.evaluate(() => window.__wheelVbs);
    ok(vb2b[2] < vb2[2] && wVbs.length > 0 && wVbs.every(Boolean) && (await p.evaluate(() => window.scrollY)) === yVbs,
      'vbs : la molette seule rapproche la carte sans faire défiler la page (largeur ' + vb2[2].toFixed(1) + ' → ' + vb2b[2].toFixed(1) + ')');
    await p.keyboard.down('Control');
    await p.mouse.wheel(0, -300);
    await p.keyboard.up('Control');
    await effet(async () => (await vbVbs())[2] < vb2b[2]);
    await p.waitForTimeout(100);
    const vb3 = await vbVbs();
    ok(vb3[2] < vb2b[2], 'vbs : Ctrl + molette rapproche la carte (largeur ' + vb2b[2].toFixed(1) + ' → ' + vb3[2].toFixed(1) + ')');
    ok(await p.evaluate(() => window.__rendusVbs) === 0 && await tuileH.evaluate((e) => e.isConnected), 'vbs : zoom à la molette sans nouveau rendu de la page (tuile gardée)');
    // Redessin de la page (« Recalculer » ci-dessous redessine la page) : le zoom est gardé.
    await main(p).locator('button[data-vbs="recalculer"]').click();
    mv = await messageVbs(p, /^Calcul demandé/);
    ok(refresh === 1 && /tâche de fond/.test(mv), 'vbs : « Recalculer » (opérateur ou administrateur) : POST /api/v1/vbs/coverage/refresh, message');
    eq((await vbVbs()).join(' '), vb3.join(' '), 'vbs : zoom gardé quand la page est redessinée');
    // « Tout voir » : retour au cadrage de départ ; puis « + » pour cliquer une tuile sur la carte zoomée.
    await main(p).locator('[data-vbs="tout-voir"]').click();
    eq((await vbVbs()).join(' '), vb0.join(' '), 'vbs : « Tout voir » revient au cadrage de départ');
    // Garde-fou : carte entièrement dézoomée, la molette vers le bas n'est pas retenue, la page défile.
    // Le centre de la carte est d'abord amené dans la fenêtre : le rendu partiel garde le défilement de la
    // page quand elle est redessinée (« Recalculer »), et la carte, plus haute que la fenêtre, pouvait
    // avoir son centre au-dessus d'elle (pointeur hors de la page : aucune molette reçue par la carte).
    {
      await carte.evaluate((e) => e.scrollIntoView({ block: 'center' }));
      const bxm = await carte.boundingBox();
      const vh = await p.evaluate(() => window.innerHeight);
      ok(bxm.y + bxm.height * 0.5 > 0 && bxm.y + bxm.height * 0.5 < vh, 'vbs : centre de la carte dans la fenêtre avant la molette du garde-fou');
      await p.mouse.move(bxm.x + bxm.width * 0.5, bxm.y + bxm.height * 0.5);
      await p.evaluate(() => { window.__wheelVbs = []; });
      const ym = await p.evaluate(() => window.scrollY);
      await p.mouse.wheel(0, 200);
      await effet(() => p.evaluate((y) => window.scrollY > y, ym));
      await p.waitForTimeout(150);
      const wm = await p.evaluate(() => window.__wheelVbs), ym2 = await p.evaluate(() => window.scrollY);
      ok((await vbVbs()).join(' ') === vb0.join(' ') && wm.length > 0 && wm.every((x) => !x) && ym2 > ym,
        'vbs : au zoom minimal, la molette vers le bas fait défiler la page (scrollY ' + ym + ' → ' + ym2 + ')');
      await p.evaluate((y) => window.scrollTo(0, y), ym);
    }
    await main(p).locator('[data-zoom-action="plus"]').click();
    const vb4 = await vbVbs();
    const visible = await p.evaluate(() => {
      const s = document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"]'), r = s.getBoundingClientRect();
      const e = s.querySelector('[data-classe="vbs"]').getBoundingClientRect(), x = e.left + e.width / 2, y = e.top + e.height / 2;
      return x > r.left && x < r.right && y > r.top && y < r.bottom;
    });
    ok(vb4[2] < vb0[2] && visible, 'vbs : tuile H+0001+0001 visible sur la carte zoomée');
    // Survol (infobulle) et clic sur une tuile après zoom : la position de l'outil « Décision » est remplie.
    ok(/H\+0001\+0001 · servie/.test(await carte.locator('[data-classe="vbs"] title').first().textContent()), 'vbs : infobulle d\'une tuile après zoom');
    await carte.locator('[data-classe="vbs"]').first().click();
    mv = await messageVbs(p, /^Position remplie depuis la tuile H\+0001\+0001/);
    const dec = main(p).locator('form[data-vbs="decider"]');
    eq([await dec.locator('input[name="lat"]').inputValue(), await dec.locator('input[name="lon"]').inputValue()], ['44.2', '4.8'], 'vbs : clic sur une tuile → position remplie');
    // Décision : réponse simulée de vbsd --decide (le banc n'a pas vbsd), position transmise au hub.
    let demande = null;
    await p.route('**/api/v1/vbs/decide?*', (q) => { demande = new URL(q.request().url()).searchParams; return json(FAUSSE_DECISION)(q); });
    await dec.locator('button[type="submit"]').click();
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main [data-vbs="reponse"]'));
    const rep = await main(p).locator('[data-vbs="reponse"]').textContent();
    ok(demande && demande.get('lat') === '44.2' && demande.get('lon') === '4.8', 'vbs : décision demandée au hub pour la position saisie');
    ok(/servie par vbsd \(station virtuelle\)/.test(rep) && /R2 · grappe homogène/.test(rep) && /H\+0001\+0001 \(station n° 101\)/.test(rep) && /maître BASEA/.test(rep),
      'vbs : décision affichée (servie, règle, tuile, grappe)');
    eq(await main(p).locator('[data-vbs="reponse"] tbody tr').count(), 2, 'vbs : bases de la grappe en tableau');
    eq((await vbVbs()).join(' '), vb4.join(' '), 'vbs : zoom gardé après le clic et la décision (deux redessins de la page)');
    // Position invalide : refusée dans la page, rien n'est demandé.
    demande = null;
    await dec.locator('input[name="lat"]').fill('95');
    await dec.locator('button[type="submit"]').click();
    mv = await messageVbs(p, /^Position invalide/);
    ok(demande === null, 'vbs : position invalide refusée sans appel du hub');
    // Vraie route du hub, sans vbsd : l'échec est dit.
    await p.unroute('**/api/v1/vbs/decide?*');
    await dec.locator('input[name="lat"]').fill('44.25');
    await dec.locator('input[name="lon"]').fill('4.9');
    await dec.locator('button[type="submit"]').click();
    mv = await messageVbs(p, /^vbsd n’a pas répondu/);
    ok(true, 'vbs : décision sans vbsd : échec du hub dit (' + mv + ')');
    // Lecteur (rôle simulé) : la carte, mais pas « Recalculer ».
    const moi = (await api(p, 'GET', '/api/v1/me')).j;
    await p.route('**/api/v1/me', json(Object.assign({}, moi, { role: 'viewer' })));
    await ouvrir(p, 'vbs.html');
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"]'));
    ok(await main(p).locator('button[data-vbs="recalculer"]').count() === 0 && /Seuls un opérateur ou un administrateur/.test(await couv.textContent()), 'vbs : lecteur : pas de « Recalculer »');
    await p.unroute('**/api/v1/me');
    // Anglais.
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await ouvrir(p, 'vbs.html');
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"]'));
    const en = await main(p).locator('[data-vbs="legende"]').textContent();
    ok(/Virtual station 3/.test(en) && /Nearest base 2/.test(en) && /Out of coverage 1/.test(en) && /Decision for a position/.test(await main(p).textContent()), 'vbs : vue détaillée en anglais');
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
    // Lecture du hub simulée : âge du calcul, vbsd absent, bases du calcul, portée, mer.
    await p.route('**/api/v1/vbs/coverage/assessment', json(FAUSSE_LECTURE));
    const ancienne = json(COUV_ANCIENNE);
    await p.route('**/api/v1/vbs/coverage', ancienne);
    await ouvrir(p, 'vbs.html');
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"] [data-vbs="base-calcul"]'));
    const couvL = await couv.textContent();
    ok(await main(p).locator('[data-vbs="moteur-absent"]').count() === 1 && /vbsd/.test(await main(p).locator('[data-vbs="moteur-absent"]').textContent()),
      'vbs : vbsd absent : bandeau d\'erreur, l\'ancien calcul n\'est pas montré comme actuel');
    ok(await main(p).locator('[data-vbs="perime"]').count() === 1 && /il y a 29/.test(couvL), 'vbs : calcul de 29 jours : âge affiché et bandeau « calcul périmé »');
    eq([await carte.locator('[data-classe="vbs"]').count(), await carte.locator('[data-classe="near"]').count(), await carte.locator('[data-classe="hors"]').count()], [1, 2, 3],
      'vbs : statuts de la lecture du hub (1 station virtuelle, 2 base la plus proche, 3 hors couverture)');
    eq(await carte.locator('[data-ancien="1"]').count(), 6, 'vbs : tuiles d\'un ancien calcul pâlies');
    const opacites = async () => p.evaluate(() => {
      const m = document.querySelector('[data-lang]:not([hidden]) main'), t = {}, l = {};
      m.querySelectorAll('svg[data-vbs="carte"] [data-classe]').forEach((e) => { t[e.getAttribute('data-classe')] = e.getAttribute('fill-opacity'); });
      m.querySelectorAll('[data-classe-cle]').forEach((e) => { l[e.getAttribute('data-classe-cle')] = e.getAttribute('data-opacite'); });
      return { t, l };
    });
    const opA = await opacites();
    eq([opA.t.vbs, opA.t.near, opA.t.hors].join(' '), '0.3 0.3 0.22', 'vbs : ancien calcul, sans fond réel : tuiles pâlies (0,3 ; hors couverture 0,22)');
    eq([opA.l.vbs, opA.l.near, opA.l.hors].join(' '), [opA.t.vbs, opA.t.near, opA.t.hors].join(' '), 'vbs : légende aux mêmes opacités que les tuiles (ancien calcul)');
    eq(await carte.locator('[data-vbs="base-calcul"]').evaluateAll((l) => l.map((e) => e.getAttribute('data-etat')).join(',')), 'active,silent,archived',
      'vbs : bases du calcul dessinées avec leur état (la base sans position ne l\'est pas)');
    eq(await carte.locator('[data-vbs="base-barre"]').count(), 1, 'vbs : base archivée barrée');
    eq(await carte.locator('[data-vbs="base"]').count(), 0, 'vbs : une base du calcul n\'est pas dessinée deux fois');
    const legB = await main(p).locator('[data-vbs="legende-bases"]').textContent();
    ok(/active 1/.test(legB) && /muette 1/.test(legB) && /archivée 1/.test(legB) && /inconnue/.test(legB) && /sans position/.test(legB), 'vbs : légende des bases du calcul (' + legB + ')');
    const titres = (await carte.locator('[data-classe] title').allTextContents()).join('\n');
    ok(/Plus couverte par le VBS : aucune base de son calcul n’est active/.test(titres) && /Bases du calcul : BASEB \(muette\), ARC \(archivée\)/.test(titres),
      'vbs : infobulle d\'une tuile dont les bases sont muette et archivée');
    ok(/Hors couverture : trop loin de toute base active/.test(titres) && /base active la plus proche 30 km \(portée 28 km\)/.test(titres), 'vbs : infobulle d\'une tuile trop loin (distance, portée)');
    ok(/plus de 28 km de toute base active/.test(couvL) && await main(p).locator('[data-vbs="mer-note"]').count() === 1, 'vbs : aide de la carte (portée, mer)');
    // Plus aucune base du calcul n'est active : ni ses tuiles ni ses bases sur la carte, sauf à la demande.
    await p.unroute('**/api/v1/vbs/coverage/assessment');
    await p.route('**/api/v1/vbs/coverage/assessment', json({ ...FAUSSE_LECTURE, bases: FAUSSE_LECTURE.bases.map((x) => (x.state === 'active' ? { ...x, state: 'archived' } : x)) }));
    await ouvrir(p, 'vbs.html');
    const voirAncien = main(p).locator('[data-vbs="voir-ancien"]');
    await voirAncien.waitFor();
    eq([await carte.count(), await carte.locator('[data-classe]').count(), await carte.locator('[data-vbs="base-calcul"]').count(), await main(p).locator('[data-vbs="resume"]').count()], [1, 0, 0, 0],
      'vbs : calcul sans base active : carte sans ses tuiles, ses bases ni ses comptes');
    ok(/Couverture à recalculer : aucune des \d+ bases de ce calcul n’est active/.test(await main(p).locator('[data-vbs="calcul-perdu"]').textContent()), 'vbs : calcul sans base active : dit au-dessus de la carte');
    const pays = await carte.evaluate((s) => { const g = s.getAttribute('data-geo').split(',').map(Number), w = Number(s.getAttribute('viewBox').split(' ')[2]); return [g[0], g[0] + w / g[2] * 180 / Math.PI]; });
    ok(pays[0] < -4.5 && pays[1] > 9 && pays[1] - pays[0] < 30, 'vbs : carte de la France entière, Corse comprise (' + pays.map((x) => x.toFixed(1)).join('° à ') + '°)');
    ok((await carte.locator('[data-vbs="base"] title').allTextContents()).includes('Base LOIN'), 'vbs : bases actuelles du hub dessinées');
    await voirAncien.click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main svg[data-vbs="carte"] [data-ancien="1"]').length === 6);
    ok(await carte.locator('[data-vbs="base-calcul"]').count() === 3 && /Cacher l’ancien calcul/.test(await voirAncien.textContent()), 'vbs : « Montrer l\'ancien calcul » : tuiles et bases revenues');
    // Capture (VIGIE_CAPTURES) de cette vue.
    if (process.env.VIGIE_CAPTURES) {
      const c3 = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 2, locale: 'fr-FR' });
      await c3.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
      const p3 = await page(c3);
      await connecter(p3, 'admin', a.mdp);
      await simulerVbs(p3);
      await p3.route('**/api/v1/vbs/coverage/assessment', json(FAUSSE_LECTURE));
    await p3.route('**/api/v1/vbs/coverage', json(COUV_ANCIENNE));
      await ouvrir(p3, 'vbs.html');
      await p3.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"] [data-vbs="base-calcul"]'));
      await main(p3).locator('section[data-vbs="couverture"]').screenshot({ path: require('path').join(process.env.VIGIE_CAPTURES, 'vbs-couverture-lecture.png') });
      await c3.close();
    }
    await p.unroute('**/api/v1/vbs/coverage/assessment');
    await p.unroute('**/api/v1/vbs/coverage', ancienne);
    // Capture (VIGIE_CAPTURES) : la vue avec les données simulées, deviceScaleFactor 2.
    if (process.env.VIGIE_CAPTURES) {
      const c2 = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 2, locale: 'fr-FR' });
      await c2.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
      const p2 = await page(c2);
      await connecter(p2, 'admin', a.mdp);
      await simulerVbs(p2);
      await p2.route('**/api/v1/vbs/decide?*', json(FAUSSE_DECISION));
      await ouvrir(p2, 'vbs.html');
      await p2.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"]'));
      const f2 = main(p2).locator('form[data-vbs="decider"]');
      await f2.locator('input[name="lat"]').fill('44.2');
      await f2.locator('input[name="lon"]').fill('4.8');
      await f2.locator('button[type="submit"]').click();
      await p2.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main [data-vbs="reponse"]'));
      await p2.screenshot({ path: require('path').join(process.env.VIGIE_CAPTURES, 'vbs-couverture.png'), fullPage: true });
      await c2.close();
    }
    await p.unroute('**/api/v1/vbs/coverage/refresh');
    await p.unroute('**/api/v1/vbs/coverage');
    await p.unroute('**/api/v1/vbs/probes');
    await p.unroute('**/api/v1/rovers/map');
    await ouvrir(p, 'vbs.html');
  }
  // Taille et forme des tuiles par zone, contre le vrai hub (réglage enregistré et relu par l'API), et vues
  // de la carte. VBS allumé ; couverture simulée. Le banc n'a pas vbsd : l'application réelle est inconnue.
  async function vbsZones(p) {
    const CHEMIN = '/api/v1/vbs/zones/settings', lireZ = async () => (await api(p, 'GET', CHEMIN)).j;
    const sec = main(p).locator('[data-vbs="zones"]'), carte = main(p).locator('svg[data-vbs="carte"]'), sw = sec.locator('[role="switch"]');
    const z = (n) => sec.locator('[data-zone="' + n + '"]');
    await simulerVbs(p);
    await ouvrir(p, 'vbs.html');
    await sec.waitFor();
    eq([(await lireZ()).enabled, await sw.getAttribute('aria-checked'), await z('ligne').count(), await z('enregistrer').count()], [false, 'false', 0, 0], 'zones : éteint par défaut, aucune zone, rien à enregistrer');
    // Vues de la carte : pays du calcul, Europe, Monde.
    const largeur = () => carte.evaluate((s) => { const g = s.getAttribute('data-geo').split(',').map(Number), w = Number(s.getAttribute('viewBox').split(' ')[2]); return w / g[2] * 180 / Math.PI; });
    const vues = main(p).locator('button[data-vbs="vue"]'), l0 = await largeur();
    eq(await vues.allTextContents(), ['Monde', 'Europe', 'France'], 'vbs : vues Monde, Europe et pays du calcul');
    await vues.nth(0).click();
    await main(p).locator('button[data-vue="monde"][aria-pressed="true"]').waitFor();
    const lm = await largeur();
    await vues.nth(1).click();
    await main(p).locator('button[data-vue="europe"][aria-pressed="true"]').waitFor();
    const le = await largeur();
    ok(lm >= 359 && le >= 54 && le < 120 && l0 < 5, 'vbs : largeur vue du monde, de l\'Europe et du calcul (' + [lm, le, l0].map((x) => x.toFixed(1)).join('°, ') + '°)');
    eq(await carte.locator('[data-classe]').count(), 6, 'vbs : tuiles gardées sur la vue de l\'Europe');
    await vues.nth(2).click();
    await main(p).locator('button[data-vue=""][aria-pressed="true"]').waitFor();
    // Interrupteur sans zone : une zone est proposée (le pays du calcul), rien n'est envoyé.
    await sw.click();
    await z('ligne').waitFor();
    eq([await z('ou').inputValue(), await z('nom').inputValue(), (await lireZ()).zones.length], ['FRA', 'FRANCE', 0], 'zones : allumer sans zone propose la France, sans rien enregistrer');
    await sec.locator('[data-zone="trace"]', { hasText: 'Suit le tracé du pays, avec 10 km de marge' }).waitFor();
    ok(/≈ 16,1 km de large/.test(await z('taille').textContent()), 'zones : largeur d\'un hexagone de 225 km² (' + await z('taille').textContent() + ')');
    await sec.locator('button[data-forme="square"]').click();
    await sec.locator('button[data-forme="square"][aria-pressed="true"]').waitFor();
    ok(/≈ 15,0 km de côté/.test(await z('taille').textContent()), 'zones : côté d\'un carré de 225 km²');
    ok(await carte.locator('[data-vbs="zone"][data-nom="FRANCE"]').count() === 1, 'zones : contour de la zone sur la carte');
    // Surface hors bornes : refusée par la page, la saisie est gardée.
    await z('surface').fill('10');
    ok(/≈ 3,2 km/.test(await z('taille').textContent()), 'zones : taille recalculée pendant la frappe');
    await z('surface').press('Tab');
    await z('enregistrer').click();
    await messageVbs(p, /la surface doit être un nombre entier de 25 à 2500 km²/);
    eq([(await lireZ()).zones.length, await z('surface').inputValue()], [0, '10'], 'zones : surface hors bornes refusée, rien d\'enregistré');
    await z('surface').fill('400');
    await z('surface').press('Tab');
    eq(await z('enregistrer').textContent(), 'Enregistrer et activer', 'zones : le bouton dit qu\'il active');
    await z('enregistrer').click();
    await messageVbs(p, /^Zones enregistrées/);
    let r1 = await lireZ();
    const poly = r1.zones[0].polygon || [];
    ok(r1.enabled && r1.zones.length === 1 && r1.zones[0].name === 'FRANCE' && r1.zones[0].shape === 'square' && r1.zones[0].area_km2 === 400 && !r1.zones[0].box && poly.length > 50 && poly.length <= 256, 'zones : France enregistrée par son tracé (' + poly.length + ' points)');
    const dedans = (lat, lon) => { let q = false; for (let i = 0, k = poly.length - 1; i < poly.length; k = i++) { if ((poly[i][0] > lat) !== (poly[k][0] > lat) && lon < (poly[k][1] - poly[i][1]) * (lat - poly[i][0]) / (poly[k][0] - poly[i][0]) + poly[i][1]) { q = !q; } } return q; };
    eq([dedans(48.85, 2.35), dedans(48.46, -5.1), dedans(42.1, 9.1), dedans(45.07, 7.69), dedans(50.85, 4.35), dedans(41.39, 2.17)], [true, true, true, false, false, false], 'zones : Paris, Ouessant et la Corse dedans ; Turin, Bruxelles et Barcelone dehors');
    await sec.locator('[role="switch"][aria-checked="true"]').waitFor();
    // Éteindre, changer de page, revenir : immédiat, zones gardées ; rallumer d'un clic.
    await sw.click();
    await messageVbs(p, /^Tuiles par zone éteintes/);
    await ouvrir(p, 'flux.html');
    await ouvrir(p, 'vbs.html');
    await sec.locator('[role="switch"][aria-checked="false"]').waitFor();
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main [data-zone="ou"]').value === 'FRA');
    r1 = await lireZ();
    eq([r1.enabled, r1.zones.length, await z('ou').inputValue()], [false, 1, 'FRA'], 'zones : éteint au clic, zone gardée et reconnue comme la France');
    await sw.click();
    await sec.locator('[role="switch"][aria-checked="true"]').waitFor();
    ok((await lireZ()).enabled, 'zones : rallumé au clic');
    // Deuxième zone : rectangle pris sur le cadre de la carte, puis placé devant la France.
    await z('ajouter').click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main [data-zone="ligne"]').length === 2);
    const l2 = z('ligne').nth(1);
    await l2.locator('[data-zone="cadre"]').click();
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main [data-zone="coord"]').value !== '');
    const c2 = (await l2.locator('[data-zone="coord"]').evaluateAll((l) => l.map((e) => Number(e.value))));
    ok(c2[0] > 43 && c2[0] < 44.1 && c2[2] > 44.5 && c2[2] < 46 && c2[1] < 4.7 && c2[3] > 5.3, 'zones : rectangle pris sur le cadre de la carte (' + c2.join(' ') + ')');
    await l2.locator('[data-zone="nom"]').fill('FRANCE');
    await l2.locator('[data-zone="nom"]').press('Tab');
    await z('enregistrer').click();
    await messageVbs(p, /Deux zones s’appellent « FRANCE »/);
    await z('ligne').nth(1).locator('[data-zone="nom"]').fill('SUD_EST');
    await z('ligne').nth(1).locator('[data-zone="nom"]').press('Tab');
    await z('ligne').nth(1).locator('[data-zone="monter"]').click();
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main [data-zone="nom"]').value === 'SUD_EST');
    await z('enregistrer').click();
    await messageVbs(p, /^Zones enregistrées/);
    r1 = await lireZ();
    eq([r1.zones.map((x) => x.name).join(), r1.zones[0].box.join(' ')], ['SUD_EST,FRANCE', c2.join(' ')], 'zones : rectangle enregistré, placé en premier');
    await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) main [data-zone="enregistrer"]'));
    if (process.env.VIGIE_CAPTURES) { await sec.screenshot({ path: require('path').join(process.env.VIGIE_CAPTURES, 'vbs-zones.png') }); }
    // Tuiles de zone dessinées à leur forme et à leur taille ; un changement non enregistré se rend.
    const tz = { ...FAUSSE_COUV, tiles: FAUSSE_COUV.tiles.concat([{ ...FAUSSE_COUV.tiles[0], tile: 'SUD_EST-T900-0001C0002', clat: 44.3, clon: 4.9 }]) };
    await p.route('**/api/v1/vbs/coverage', json(tz));
    // États dits par le conteneur de vbsd (simulés) : à appliquer, appliqué, refusé.
    const service = (besoin, state, ligne) => json({ ...r1, restart_needed: besoin, in_service: { present: !besoin, matches_setting: !besoin, container: { state, vbsd_line: ligne || null } } });
    const voir = async (corps) => { await p.route('**' + CHEMIN, corps); await ouvrir(p, 'vbs.html'); await sec.waitFor(); return sec.textContent(); };
    let tx = await voir(service(true, 'none'));
    ok(/Pas encore appliqué/.test(tx) && /docker compose restart vbsd/.test(tx) && !/Appliqué par vbsd/.test(tx), 'zones : enregistré mais pas appliqué, dit avec la commande');
    tx = await voir(service(false, 'applied'));
    ok(/Appliqué par vbsd/.test(tx) && !/restart vbsd/.test(tx), 'zones : « Appliqué par vbsd » seulement quand le conteneur le dit');
    tx = await voir(service(true, 'refused', 'line 1: <b>bad</b>'));
    ok(/Refusé par vbsd/.test(tx) && /line 1: <b>bad<\/b>/.test(tx), 'zones : refus de vbsd montré tel quel, sans balise interprétée');
    const rects = await carte.locator('rect[data-classe]').count(), hexas = await carte.locator('polygon[data-classe]').count();
    eq([rects, hexas], [1, 6], 'vbs : tuile de zone carrée parmi les hexagones de la grille');
    const tailles = await carte.evaluate((s) => [s.querySelector('rect[data-classe]').getBBox().width, s.querySelector('polygon[data-classe]').getBBox().width]);
    ok(Math.abs(tailles[0] / tailles[1] - 30 / (15 / Math.SQRT2 * Math.sqrt(3))) < 0.02, 'vbs : tuile de 900 km² à sa taille (' + tailles.map((x) => x.toFixed(1)).join(' et ') + ')');
    await p.unroute('**' + CHEMIN);
    // Lecteur : zones lisibles, aucune commande.
    await p.route('**/api/v1/me', async (q) => { const rep = await q.fetch(); await q.fulfill({ response: rep, json: { ...(await rep.json()), role: 'viewer' } }); });
    await ouvrir(p, 'vbs.html');
    await sec.waitFor();
    eq([await sec.locator('button, input, select').count(), await z('lecture').count()], [0, 2], 'zones : lecteur : les deux zones, aucune commande');
    await p.unroute('**/api/v1/me');
    // Anglais, puis tout retirer : éteint et vide.
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await ouvrir(p, 'vbs.html');
    await sec.waitFor();
    ok(/Tile size and shape/.test(await sec.textContent()) && !/Taille|Enregistr|Retirer/.test(await sec.textContent()), 'zones : carte en anglais');
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
    await ouvrir(p, 'vbs.html');
    await sec.waitFor();
    await z('retirer').first().click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main [data-zone="ligne"]').length === 1);
    await z('retirer').first().click();
    await z('aucune').waitFor();
    await z('enregistrer').click();
    await messageVbs(p, /^Zones retirées/);
    r1 = await lireZ();
    eq([r1.enabled, r1.zones.length], [false, 0], 'zones : tout retiré, réglage éteint');
    for (const u of ['coverage', 'probes']) { await p.unroute('**/api/v1/vbs/' + u); }
    await p.unroute('**/api/v1/rovers/map');
    await ouvrir(p, 'vbs.html');
  }
  // Attend que le message de la page contienne le motif ; rend son texte.
  async function message(p, motif) {
    await p.waitForFunction((src) => {
      const m = document.querySelector('[data-lang]:not([hidden]) main .msg');
      return m && new RegExp(src).test(m.textContent);
    }, motif.source, { timeout: 20000 });
    return (await main(p).locator('.msg').first().textContent()).trim();
  }
  async function sousEteint(p, quoi) {
    const vbs = vis(p).locator('.r2 a[href="vbs.html"]');
    ok(await vbs.count() === 1 && /éteinte sur ce hub/.test(await vbs.textContent()) && await vbs.locator('svg rect').count() === 1,
      quoi + ' : sous-onglet VBS au cadenas (VBS éteint sur ce hub), raison lue par les lecteurs d\'écran');
  }

  try {
    let ctx = await contexte();
    let p = await page(ctx);
    await connecter(p, 'admin', a.mdp);

    // 0. Données réelles par l'API : deux bases, un propriétaire qui donne son accord pour la page publique.
    const mdpProprio = 'MotDePasseProprioFactice-0002';
    let r = await api(p, 'POST', '/api/v1/users', { username: 'essai-reseau-proprio', password: mdpProprio, role: 'owner' });
    ok(r.s === 200 || r.s === 201, `compte propriétaire créé (${r.s})`);
    const idProprio = r.j && r.j.id;
    r = await api(p, 'POST', '/api/v1/bases', { mountpoint: 'RESO_A', lat: 47.2, lon: -1.55 });
    ok(r.s === 200 || r.s === 201, `base RESO_A créée (${r.s})`);
    r = await api(p, 'POST', '/api/v1/bases', { mountpoint: 'RESO_B', lat: 47.3, lon: -1.6, owner_id: idProprio });
    ok(r.s === 200 || r.s === 201, `base RESO_B créée, au propriétaire (${r.s})`);
    {
      const c2 = await contexte();
      const q = await page(c2);
      await connecter(q, 'essai-reseau-proprio', mdpProprio);
      r = await api(q, 'PUT', '/api/v1/public-status/consent', { mountpoint: 'RESO_B', enabled: true });
      ok(r.s === 200, `accord du propriétaire pour RESO_B (${r.s})`);
      await c2.close();
    }

    // 1. Sessions : le banc n'a pas de caster, la liste est vide.
    await ouvrir(p, 'sessions.html');
    eq(await p.title(), 'RTKC Hub — Connexions', 'sessions : titre de l\'onglet');
    eq(await main(p).locator('h1').textContent(), 'Connexions', 'sessions : titre');
    ok(await vis(p).locator('.tabs a[aria-current="page"]').count() === 1, 'sessions : onglet Réseau actif');
    eq(await vis(p).locator('.subs a.on').getAttribute('href'), 'flux.html', 'sessions : famille active');
    eq(await main(p).locator('.r2 a[aria-current]').getAttribute('href'), 'sessions.html', 'sessions : second rang');
    eq(await main(p).locator('.vide .vt').textContent(), 'Rien encore enregistré', 'sessions : état vide (aucune session sur le hub)');
    const puces = main(p).locator(':scope > div:not(.ph):not(.g) > a');
    eq(await puces.count(), 4, 'sessions : quatre puces');
    await puces.nth(1).click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main > div:not(.ph):not(.g) > a')[1].getAttribute('aria-current') === 'true');
    eq(await main(p).locator('.vide .vx').textContent(), 'Aucune session ouverte de ce genre en ce moment.', 'sessions : puce « Rovers », filtre appliqué');
    await puces.nth(0).click();

    // 1 b. Sessions ouvertes simulées (pas de caster sur le banc) : tableau, « Couper » avec confirmation.
    const fausses = [
      { caster_id: 7, kind: 'client', user_agent: 'NTRIP essai-rover/1.0', mountpoint: 'RESO_A', ip: '192.0.2.10', duration_s: 4320, sent_bytes: 4100000 },
      { caster_id: 8, kind: 'source', user_agent: 'NTRIP essai-base', mountpoint: 'RESO_A', ip: '192.0.2.20', duration_s: 90000, received_bytes: 1400000000 },
      { caster_id: 9, kind: 'hub', user_agent: 'NTRIP RtkcHub-internal/gnss-qc', mountpoint: 'RESO_A', ip: '127.0.0.1', duration_s: 600, sent_bytes: 1500 }
    ];
    const coupes = [];
    await p.route('**/api/v1/sessions?active=true*', (q) => q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(fausses) }));
    await p.route('**/api/v1/sessions/*', (q) => {
      if (q.request().method() !== 'DELETE') return q.continue();
      coupes.push(q.request().url());
      return q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify({ result: { result: 1 } }) });
    });
    await ouvrir(p, 'sessions.html');
    const rangs = main(p).locator('.g > section:first-child tbody tr');
    eq(await rangs.count(), 3, 'sessions simulées : trois lignes');
    eq(await rangs.nth(0).locator('td').allTextContents(), ['rover', 'essai-rover/1.0', 'RESO_A', '192.0.2.10', '1 h 12', '4,1 Mo', '—', 'Couper'], 'sessions simulées : ligne du rover');
    eq(await rangs.nth(1).locator('td').allTextContents(), ['source', 'RESO_A', '—', '192.0.2.20', '1 j', '1,4 Go', '—', 'Couper'], 'sessions simulées : ligne de la source');
    eq(await rangs.nth(2).locator('td').allTextContents(), ['interne', 'gnss-qc', 'RESO_A', 'local', '0 h 10', '1,5 ko', '—', ''], 'sessions simulées : interne, sans « Couper »');
    eq(await main(p).locator('.g > section:first-child h2 + span').textContent(), '3 sur 3', 'sessions simulées : compte');
    p.reponse = false;
    await rangs.nth(0).locator('button').click();
    await p.waitForTimeout(300);
    ok(p.dialogues.length === 1 && /Couper la session rover essai-rover\/1\.0 \(192\.0\.2\.10\)/.test(p.dialogues[0]) && coupes.length === 0, 'sessions : « Couper » refusé à la confirmation, rien envoyé');
    p.reponse = true;
    await rangs.nth(0).locator('button').click();
    eq(await message(p, /coupée/), 'Session coupée.', 'sessions : « Couper » confirmé, message');
    ok(coupes.length === 1 && /\/api\/v1\/sessions\/7$/.test(coupes[0]), 'sessions : DELETE /api/v1/sessions/7 envoyé');
    // Téléphone : liste au lieu du tableau.
    await p.setViewportSize({ width: 360, height: 800 });
    await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) main table'));
    ok(await main(p).locator('.g > section:first-child > div[style*="border-top"]').count() === 3, 'sessions au téléphone : liste de trois lignes, sans tableau');
    await p.setViewportSize({ width: 1440, height: 900 });
    // Liste illisible : état « inconnu » et « Réessayer ».
    await p.unroute('**/api/v1/sessions?active=true*');
    await p.route('**/api/v1/sessions?active=true*', (q) => q.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"panne simulée"}' }));
    await ouvrir(p, 'sessions.html');
    eq(await main(p).locator('.vide .vt').textContent(), 'Donnée inconnue', 'sessions : liste illisible, état « inconnu »');
    await p.unroute('**/api/v1/sessions?active=true*');
    await main(p).locator('.vide a.va').click();
    await p.waitForFunction(() => /Rien encore/.test((document.querySelector('[data-lang]:not([hidden]) main .vide .vt') || {}).textContent || ''));
    ok(true, 'sessions : « Réessayer » relit le hub');
    await p.unroute('**/api/v1/sessions/*');

    // 2. Le trajet vient d’une seule lecture. Les points effectivement éteints
    // restent accessibles en gris. Les incidents se contrôlent par étape.
    const vbs = (await api(p, 'GET', '/api/v1/vbs')).j;
    const ssr = (await api(p, 'GET', '/api/v1/ssr')).j;
    const trajet = (await api(p, 'GET', '/api/v1/corrections')).j;
    eq(trajet.schema, 'rtkc.corrections/1', 'flux : contrat du trajet');
    eq([vbs.enabled,ssr.config.enabled,ssr.config.ginan_enabled],[false,false,false], 'flux : moteurs éteints');
    await ouvrir(p, 'flux.html');
    eq(await main(p).locator('h1').textContent(), 'Corrections', 'flux : titre');
    eq(await vis(p).locator('.subs a.on').getAttribute('href'), 'flux.html', 'flux : famille active');
    eq(await main(p).locator('.r2 a[aria-current]').getAttribute('href'), 'flux.html', 'flux : trajet actif');
    eq(await main(p).locator('.nat').count(), trajet.lines.length, 'flux : nombre de lignes mesurées');
    eq(await main(p).locator('.off a').count(), trajet.off.length, 'flux : toutes les sorties éteintes');
    for (const [k,nom] of [['vbs','VBS'],['ssr','SSR et Ginan']]) {
      ok(trajet.off.includes(k),'flux : ' + k + ' éteint');
      eq(await main(p).locator('.k-' + k).count(),0,'flux : aucune ligne active pour ' + k);
      eq(await main(p).locator('.off a[href="'+k+'.html"]').textContent(),nom,'flux : lien éteint ' + k);
    }
    const resultat = {total:0,fixed:0,float:0,other:0,unknown:0};
    const ligne = (kind, point, cause, state, step) => ({kind,cause,state,step,rovers:resultat,
      from:{count:2,ok:2},out:{mountpoints:[point],count:1},detail:{}});
    async function simuler(lines, total=2, received=2) {
      await p.unroute('**/api/v1/corrections');
      await p.route('**/api/v1/corrections', r=>r.fulfill({json:{...trajet, observed:{state:'ok'}, demo:false,
        bases:{total,received,silent:total-received},rovers:resultat,lines,off:[]}}));
      await ouvrir(p,'flux.html');
    }
    // Une coupure rougit l'étape fautive. La sortie en aval devient grise.
    // Une base muette parmi plusieurs colore l'entrée, la sortie reste en service.
    const couleurEtat = k => main(p).locator('.k-'+k+' .ligne').evaluate(el=>{
      const point = sel => el.querySelector(sel+' span[aria-hidden]').getAttribute('style');
      const sortie = point('.so');
      if (el.parentElement.classList.contains('casse')) {
        const etape = [...el.querySelectorAll('.cel')].filter(cell=>getComputedStyle(cell).outlineStyle==='solid');
        if (etape.length!==1 || !sortie.includes('--mut')) return 'rupture incohérente';
        const ref = document.createElement('span');
        ref.style.color='var(--err)';
        el.append(ref);
        const rouge = getComputedStyle(etape[0]).outlineColor===getComputedStyle(ref).color;
        ref.remove();
        return rouge?'rouge':'couleur de rupture absente';
      }
      if (el.querySelector('.de span[aria-hidden]') && point('.de').includes('--warn') && sortie.includes('--ok')) return 'orange';
      return /--mut/.test(sortie) ? 'gris' : /--warn/.test(sortie) ? 'orange' : /--ok/.test(sortie) ? 'vert' : sortie;
    });
    for (const [cause,texte,etat,etape,couleur] of [
      ['ginan_no_stream','flux absent','warn','out','orange'], ['ginan_no_dir','dossier non défini','warn','hub','orange'],
      ['ginan_not_run','pas encore lancé','warn','hub','orange'],['ginan_error','en erreur','broken','hub','rouge'],
      ['ssr_waiting','Premier calcul attendu','warn','from','orange'],['ssr_error','Combinaison en erreur','broken','hub','rouge']]) {
      const point = cause.startsWith('ginan') ? ssr.config.ginan_mountpoint : ssr.config.output_mountpoint;
      await simuler([ligne('vbs',vbs.mountpoint,'vbs_missing_program','broken','hub'),ligne('ssr',point,cause,etat,etape)]);
      eq(await couleurEtat('vbs'),'rouge','flux : programme absent');
      eq(await main(p).locator('.k-vbs .so b').textContent(),vbs.mountpoint,'flux : point VBS');
      ok((await main(p).locator('.k-vbs').textContent()).includes('Programme non installé'),'flux : cause VBS');
      eq(await main(p).locator('.k-ssr .so b').textContent(),point,'flux : point de sortie');
      eq(await couleurEtat('ssr'),couleur,'flux : couleur ' + cause);
      ok((await main(p).locator('.k-ssr').textContent()).includes(texte),'flux : raison ' + cause);
      eq(await main(p).locator('.k-ssr.rupt-'+etape).count(),etat==='broken'?1:0,'flux : étape ' + cause);
    }
    for (const [total,recues,couleur,etat] of [[0,0,'gris','unknown'],[1,0,'rouge','broken'],[2,1,'orange','warn'],[1,1,'vert','ok']]) {
      const base = ligne('dir',null,etat==='broken'?'bases_none_received':etat==='warn'?'bases_some_silent':null,etat,etat==='ok'?null:'from');
      base.from = {count:total,ok:recues};
      base.out = {mountpoints:null,count:0};
      await simuler([base,ligne('vbs',vbs.mountpoint,null,'ok',null)],total,recues);
      eq(await couleurEtat('dir'),couleur,'flux : bases reçues '+recues+'/'+total);
      eq(await main(p).locator('.neuf').count(),total?0:1,'flux : nouveau hub, calcul actif visible');
      eq(await main(p).locator('.k-dir.casse').count(),etat==='broken'?1:0,'flux : panne complète');
    }
    await simuler([ligne('vbs',vbs.mountpoint,null,'ok',null),ligne('ssr',ssr.config.output_mountpoint,null,'ok',null)]);
    eq([await couleurEtat('vbs'),await couleurEtat('ssr')],['vert','vert'],'flux : sorties en marche');
    eq(await main(p).locator('.off,.casse').count(),0,'flux : rien de coupé');
    await p.setViewportSize({ width: 390, height: 900 });
    await ouvrir(p, 'flux.html');
    eq([await main(p).locator('.nat').count(), await p.evaluate(() => document.documentElement.scrollWidth - innerWidth)], [2, 0], 'flux : tout allumé à 390 px : rien ne dépasse');
    await p.setViewportSize({ width: 1440, height: 900 });
    await p.unroute('**/api/v1/corrections');
    await ouvrir(p, 'flux.html');
    await main(p).locator('.off a[href="vbs.html"]').click();
    await p.waitForURL(/\/vigie\/vbs\.html$/);
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main .offcard'));
    // 3. VBS éteint : page « fonction éteinte » avec le moyen de l'allumer.
    eq(await main(p).locator('h1').textContent(), 'VBS (station virtuelle)', 'vbs : carte du flux → page VBS');
    eq(await main(p).locator('.offcard h2').textContent(), 'Cette fonction est éteinte sur ce hub.', 'vbs : fonction éteinte');
    // Interrupteur propre au hub C : plus de VBS_ENABLE à écrire sur le serveur, un bouton pour l'administrateur.
    let tv = await main(p).locator('.offcard').textContent();
    // Le banc n'a pas vbsd : la page le dit avant d'allumer, avec le guide ; le mode d'emploi du bouton
    // (sans redémarrage, sans variable du serveur) est celui d'un hub où le programme est là (réponse remplacée).
    eq(vbs.decide_available, false, 'vbs : programme vbsd absent du banc (hub)');
    ok(/n’est pas installé sur ce serveur/.test(tv) && /installer-vbs\.md/.test(tv) && /HUB_VBS=on/.test(tv) && !/cliquez sur « Allumer le VBS »/.test(tv), 'vbs : programme absent, dit avant d\'allumer, avec le réglage et le guide');
    await p.route('**/api/v1/vbs', (q) => q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify({ ...vbs, decide_available: true }) }));
    await ouvrir(p, 'vbs.html');
    tv = await main(p).locator('.offcard').textContent();
    ok(/cliquez sur « Allumer le VBS »/.test(tv) && /sans redémarrage/.test(tv) && !/VBS_ENABLE/.test(tv), 'vbs : dit comment l\'allumer (bouton, sans redémarrage, sans variable du serveur)');
    await p.unroute('**/api/v1/vbs');
    await ouvrir(p, 'vbs.html');
    eq(await main(p).locator('.offcard button[data-vbs="allumer"]').textContent(), 'Allumer le VBS', 'vbs : bouton « Allumer le VBS » (administrateur)');
    eq(await vis(p).locator('.subs a.on').getAttribute('href'), 'moteurs.html', 'vbs : famille active');
    await sousEteint(p, 'vbs');
    eq(await main(p).locator('.r2 a[aria-current]').getAttribute('href'), 'vbs.html', 'vbs : actif au second rang');
    // 3 bis. Allumer : refus à la confirmation (rien d'envoyé), puis accord ; message dans la carte, relecture du hub.
    let nd = p.dialogues.length;
    p.reponse = false;
    await main(p).locator('.offcard button[data-vbs="allumer"]').click();
    ok(p.dialogues.length === nd + 1 && /^Allumer le VBS \?/.test(p.dialogues[nd]) && /journalisé/.test(p.dialogues[nd]), 'vbs : « Allumer » demande confirmation (changement journalisé)');
    eq((await api(p, 'GET', '/api/v1/vbs')).j.enabled, false, 'vbs : refusé à la confirmation, VBS toujours éteint dans le hub');
    p.reponse = true;
    await main(p).locator('.offcard button[data-vbs="allumer"]').click();
    let mv = await message(p, /^VBS allumé/);
    ok(/aucune base virtuelle n’est calculée/.test(mv) && /réessaie tout seul/.test(mv), 'vbs : allumé, message (vbsd et caster absents du banc : dits tous les deux)');
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main [data-vbs="interrupteur"] .msg'));
    eq(await main(p).locator('.offcard').count(), 0, 'vbs : page « allumé » relue du hub');
    eq(await main(p).locator('[data-vbs="interrupteur"] .msg').count(), 1, 'vbs : message dans la carte de l\'interrupteur');
    eq((await api(p, 'GET', '/api/v1/vbs')).j.enabled, true, 'vbs : allumé dans le hub (GET /api/v1/vbs)');
    let rv = (await api(p, 'GET', '/api/v1/vbs/settings')).j;
    ok(rv.enabled === true && rv.origin === 'reglage' && rv.marker && rv.marker.active === true, 'vbs : réglage de Vigie enregistré, vbsd demandé (marqueur)');
    tv = await main(p).locator('[data-vbs="interrupteur"]').textContent();
    ok(/Allumé \(réglage\)/.test(tv) && /réglé dans Vigie/.test(tv) && /demandé/.test(tv), 'vbs : interrupteur (allumé, réglé dans Vigie, vbsd demandé)');
    eq(await vis(p).locator('.r2 a[href="vbs.html"] svg rect').count(), 0, 'vbs : sous-onglet sans cadenas une fois allumé');

    // Vue détaillée (VBS allumé). Le banc n'a pas vbsd : sans couverture calculée, la page le dit ; puis
    // couverture, sondes, bases et décision simulées (réponses du hub remplacées, et dit comme tel).
    await vbsDetail(p);
    await vbsZones(p);
    for (const langue of ['fr', 'en']) {
      for (const largeur of [1440, 390]) await vbsContexte(p, langue, largeur);
    }
    // Éteindre : confirmation, retour à l'état « fonction éteinte », message dans la carte.
    nd = p.dialogues.length;
    await main(p).locator('button[data-vbs="eteindre"]').click();
    ok(p.dialogues.length === nd + 1 && /^Éteindre le VBS \?/.test(p.dialogues[nd]), 'vbs : « Éteindre » demande confirmation');
    mv = await message(p, /^VBS éteint/);
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main .offcard .msg'));
    eq(await main(p).locator('.offcard .msg').count(), 1, 'vbs : éteint, message dans la carte « fonction éteinte »');
    eq((await api(p, 'GET', '/api/v1/vbs')).j.enabled, false, 'vbs : éteint dans le hub (GET /api/v1/vbs)');
    rv = (await api(p, 'GET', '/api/v1/vbs/settings')).j;
    ok(rv.enabled === false && rv.origin === 'reglage' && rv.marker && rv.marker.active === false, 'vbs : éteint dans Vigie, vbsd au repos (marqueur)');
    await main(p).locator('.offcard button[data-vbs="manuel"]').click();
    // Manuel des opérateurs à /manuel (propre au hub C) : il reste là quand la page publique Aide est éteinte.
    await p.waitForURL(/\/manuel$/);
    ok(/id="securite-des-pages"/.test(await p.content()) && !/est éteinte sur ce hub/.test(await p.content()), 'vbs : « En savoir plus dans le manuel » ouvre le manuel des opérateurs (/manuel)');
    await ouvrir(p, 'flux.html');
    const ssrVigie = await p.evaluate(() => Vigie.faite('ssr.html'));
    await main(p).locator('.off a[href="ssr.html"]').click();
    await p.waitForURL(ssrVigie ? /\/vigie\/ssr\.html$/ : /\/#\/moteur\/ssr$/);
    ok(true, 'flux : carte SSR → page SSR ' + (ssrVigie ? 'de Vigie (ssr.html)' : 'de l\'ancienne interface (page Vigie pas encore faite)'));

    // 4. Caster : bandeau, onglets, réglages lus et écrits par le hub, états éteints du banc.
    await ouvrir(p, 'caster.html');
    eq(await main(p).locator('h1').textContent(), 'Réglages du caster', 'caster : titre');
    eq(await main(p).locator('.r2 a[aria-current]').getAttribute('href'), 'caster.html', 'caster : actif au second rang');
    const bande = await main(p).locator('section.p.c12').first().textContent();
    ok(/Caster injoignable/.test(bande), 'caster : pastille « Caster injoignable » (pas de caster sur le banc)');
    ok(/Sessions/.test(bande) && /Débit sortant/.test(bande) && /Sourcetable/.test(bande) && /Dernier rechargement/.test(bande), 'caster : bandeau (sessions, débit, sourcetable, dernier rechargement)');
    const onglets = main(p).locator('nav[aria-label]:not(.r2) a');
    eq(await onglets.count(), 5, 'caster : cinq onglets');
    eq(await main(p).locator('nav[aria-label]:not(.r2) a[aria-current="page"]').textContent(), 'Ports et chiffrement', 'caster : onglet par défaut');
    let reglages = (await api(p, 'GET', '/api/v1/caster/settings')).j;
    const reg = (cle) => reglages.settings.find((s) => s.key === cle);
    const fs = (titre) => main(p).locator('fieldset.fs').filter({ hasText: titre });
    // Double authentification du compte admin (aucune sur le banc) : « demandée aux opérateurs » ne lui est
    // pas permise (il s'enfermerait dehors) ; « Prendre les choix recommandés » ne la prend pas.
    const totpAdmin = (await api(p, 'GET', '/api/v1/auth/totp')).j;
    eq(totpAdmin.enabled, false, 'caster : compte admin du banc sans double authentification');
    const prenables = reglages.to_apply.filter((x) => !(x.key === 'mfa' && x.recommended === 'staff'));
    // Ports : le banc ne règle pas HUB_CASTER_YAML → fonction éteinte, raison vraie en français simple,
    // détail technique dans l'infobulle seulement.
    eq(reg('ports').reason, 'caster_yaml_unset', 'caster : ports, raison du hub (HUB_CASTER_YAML absent)');
    let t = await fs('Ports d’écoute').textContent();
    ok(/Fonction éteinte/.test(t) && /mise à jour du hub/.test(t) && !/HUB_CASTER_YAML/.test(t), 'caster : ports en « Fonction éteinte », dit quoi faire sans nom de variable');
    ok(await fs('Ports d’écoute').locator('.cs-tech[title*="HUB_CASTER_YAML"]').count() >= 1, 'caster : ports, variable HUB_CASTER_YAML dans l\'infobulle technique');
    eq(await fs('Ports d’écoute').locator('input[type=radio]:not([disabled])').count(), 0, 'caster : ports, aucun choix cliquable');
    t = await fs('Certificat du port chiffré').textContent();
    ok(/Éteint/.test(t) && /certificat automatique n’est pas permis/.test(t), 'caster : certificat automatique éteint (non permis par le propriétaire)');
    // Certificat : sans fichier installé, aucun choix n'est coché (avant : « Fichier fourni par vous » coché).
    eq(await fs('Certificat du port chiffré').locator('input[type=radio]:checked').count(), 0, 'caster : certificat absent, aucun choix coché');
    ok(/aucun certificat n’est installé/.test(t), 'caster : certificat absent, dit simplement');
    t = await fs('Versions NTRIP acceptées').textContent();
    ok(/Fonction éteinte/.test(t) && /NTRIP 1\.0 et 2\.0/.test(t), 'caster : versions NTRIP éteintes, raison vraie');
    eq((t.match(/accepte toujours NTRIP 1\.0 et 2\.0/g) || []).length, 1, 'caster : versions NTRIP, raison dite une seule fois');
    // Aucun nom technique dans les textes visibles des onglets de réglages (infobulles à part).
    const techniques = /HUB_[A-Z_]+|CASTER_AUTH_HASH|ALERT_SILENT|fullchain|privkey|\.pem\b|caster\.yaml|source\.auth|SHA-512|géré par le hub/;
    for (const k of [0, 1, 3]) {
      await onglets.nth(k).click();
      await p.waitForFunction((n) => document.querySelectorAll('[data-lang]:not([hidden]) main nav[aria-label]:not(.r2) a')[n].getAttribute('aria-current') === 'page', k);
      const vu = await main(p).locator('.g').last().innerText();
      ok(!techniques.test(vu), 'caster : onglet ' + k + ', aucun nom technique visible (' + ((vu.match(techniques) || [])[0] || '') + ')');
      // Textes d'au moins 13 px dans les cartes des réglages et le panneau de droite.
      const petit = await main(p).locator('.g').last().evaluate((g) => {
        let min = 99, quoi = '';
        g.querySelectorAll('*').forEach((e) => {
          if (![...e.childNodes].some((n) => n.nodeType === 3 && n.nodeValue.trim())) return;
          const f = parseFloat(getComputedStyle(e).fontSize);
          if (f < min) { min = f; quoi = e.textContent.trim().slice(0, 30); }
        });
        return [min, quoi];
      });
      ok(petit[0] >= 13, 'caster : onglet ' + k + ', textes ≥ 13 px (plus petit : ' + petit[0] + ' px, « ' + petit[1] + ' »)');
      // Compteur « N réglages » sur une seule ligne, à côté du long titre du panneau de droite.
      if (k !== 2) {
        const h = await main(p).locator('.g > section.c4 h2 + span').evaluate((e) => [e.getClientRects().length, e.getBoundingClientRect().height, parseFloat(getComputedStyle(e).lineHeight) || 20]);
        ok(h[1] <= h[2] * 1.5, 'caster : onglet ' + k + ', compteur du panneau « Ce que changera » sur une ligne (' + h[1] + ' px)');
      }
    }
    await onglets.nth(1).click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main nav[aria-label]:not(.r2) a')[1].getAttribute('aria-current') === 'page');
    ok(/Ce que changera/.test(await main(p).locator('.g > section.c4 h2').textContent()), 'caster : panneau « Ce que changera »');
    eq(await main(p).locator('.g > section.c4 s').count(), prenables.length, 'caster : « Ce que changera » = réglages à changer selon le hub, que ce compte peut prendre');
    ok(/pas changé : activez d’abord votre double authentification/.test(await main(p).locator('.g > section.c4').textContent()), 'caster : « Ce que changera » dit pourquoi la double authentification ne sera pas changée');
    // Chaque clic a une réponse visible près du choix : choix éteint → raison et quoi faire, sans requête.
    const ecritures = [];
    p.on('request', (rq) => { if (rq.method() === 'PUT' && /caster\/settings/.test(rq.url())) ecritures.push(rq.postData()); });
    const retour = (cle) => main(p).locator('[data-retour="' + cle + '"]');
    const visible = async (loc) => { const b = await loc.boundingBox(); const v = p.viewportSize(); return !!b && b.height > 0 && b.y >= 0 && b.y + b.height <= v.height; };
    await fs('Ports d’écoute').locator('label').nth(1).click({ force: true });
    await p.waitForFunction(() => /aucun certificat/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="ports"]') || {}).textContent || ''));
    ok(await visible(retour('ports')), 'caster : clic sur « 443 chiffré » éteint → raison affichée dans la carte, à l\'écran');
    await fs('Versions NTRIP acceptées').locator('label').nth(1).click({ force: true });
    await p.waitForFunction(() => /ne se règle pas/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="ntrip_versions"]') || {}).textContent || ''));
    ok(true, 'caster : clic sur « 2.0 seulement » éteint → raison affichée');

    eq(ecritures.length, 0, 'caster : clics sur des choix éteints ou déjà pris, aucune écriture');
    // Régénérer, puis recharger sans couper : deux boutons, confirmation, réponse du hub (échec sans caster).
    // Confirmations : fenêtre de la page (#cs-demande), jamais window.confirm (qu'un navigateur peut bloquer).
    const natives = p.dialogues.length;
    const fenetre = () => p.locator('#cs-demande');
    const repondre = async (oui) => {
      await fenetre().waitFor();
      const txt = await fenetre().innerText();
      await fenetre().locator(oui ? '[data-oui]' : '[data-non]').click();
      await fenetre().waitFor({ state: 'detached' });
      return txt;
    };
    const boutons = main(p).locator('section.p.c12 > span > button');
    eq(await boutons.count(), 2, 'caster : deux boutons (régénérer, recharger)');
    await boutons.nth(0).click();
    ok(/Réécrire la configuration du caster/.test(await repondre(true)), 'caster : « Régénérer la sourcetable » demande confirmation');
    let rep = await message(p, /^(Échec : |Configuration)/);
    ok(/injoignable/.test(rep) || /^Configuration/.test(rep), 'caster : réponse du hub affichée (' + rep + ')');
    await main(p).locator('section.p.c12 > span > button').nth(1).click();
    ok(/Recharger le caster/.test(await repondre(true)), 'caster : « Recharger sans couper » demande confirmation');
    await p.waitForFunction(() => { const b = document.querySelectorAll('[data-lang]:not([hidden]) main section.p.c12 > span > button')[1]; return b && !b.disabled; });
    await p.waitForLoadState('networkidle');
    rep = await message(p, /^(Échec : |Caster rechargé)/);
    ok(/injoignable/.test(rep), 'caster : rechargement, réponse du hub (' + rep + ')');
    // « Prendre les choix recommandés » : la confirmation liste les changements ; refusée, rien ne change.
    await main(p).locator('.ph a[href="#"]').click();
    const q = await repondre(false);
    ok(prenables.length > 0 && prenables.every((x) => q.includes(({ wrong_passwords: 'Mots de passe faux', mfa: 'Comptes sans 2e facteur', silent_source_s: 'Source muette' })[x.key] || x.key)),
      'caster : « Prendre les choix recommandés » liste les ' + prenables.length + ' changement(s)');
    ok(!/Comptes sans 2e facteur/.test(q), 'caster : « Prendre les choix recommandés » ne prend pas la double authentification (compte sans elle)');
    await p.waitForTimeout(300);
    eq((await api(p, 'GET', '/api/v1/caster/settings')).j.to_apply, reglages.to_apply, 'caster : confirmation refusée, rien ne change');
    // Accès et sécurité : mots de passe des sources (variable), mots de passe faux (écrit), double authentification.
    await onglets.nth(0).click();
    const pagesPubliques = main(p).locator('fieldset a[href="pages-publiques.html"]');
    await pagesPubliques.waitFor();
    eq(await pagesPubliques.count(), 1, 'caster : un accès aux pages publiques');
    t = await fs('Mots de passe des sources').textContent();
    ok(/configuration du serveur/.test(t) && !/CASTER_AUTH_HASH|SHA-512|source\.auth/.test(t) && await fs('Mots de passe des sources').locator('input[type=radio]:not([disabled])').count() === 0, 'caster : mots de passe des sources, fixés par la configuration du serveur (dit simplement)');
    ok(await fs('Mots de passe des sources').locator('.cs-tech[title*="CASTER_AUTH_HASH"]').count() === 1, 'caster : mots de passe des sources, variable dans l\'infobulle technique');
    await fs('Mots de passe des sources').locator('label').nth(1).click({ force: true });
    await p.waitForFunction(() => /configuration du serveur/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="auth_hash"]') || {}).textContent || ''));
    ok(await visible(retour('auth_hash')), 'caster : clic sur « En clair » (fixé par le serveur) → raison affichée à l\'écran');
    const mdp = reg('wrong_passwords'), avant = mdp.current;
    const jamais = mdp.choices.findIndex((c) => c.value === 'never');
    await fs('Mots de passe faux').locator('label').nth(mdp.choices.findIndex((c) => c.value === avant)).click();
    await p.waitForFunction(() => /déjà le réglage en service/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="wrong_passwords"]') || {}).textContent || ''));
    eq(ecritures.length, 0, 'caster : clic sur le choix déjà en service → « déjà le réglage en service », sans écriture');
    // Clic réel à la souris sur un choix permis : enregistré (PUT), résultat dans la carte, à l'écran.
    {
      const lab = fs('Mots de passe faux').locator('label').nth(jamais);
      await lab.scrollIntoViewIfNeeded();
      const b = await lab.boundingBox();
      await p.mouse.click(b.x + b.width / 2, b.y + b.height / 2);
    }
    await p.waitForFunction(() => /Enregistré/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="wrong_passwords"]') || {}).textContent || ''));
    eq((await retour('wrong_passwords').textContent()).replace(/\u00a0/g, ' ').trim(), 'Enregistré : « Jamais bloquer ». S’applique tout de suite.', 'caster : mots de passe faux → « Jamais », depuis la page, résultat dans la carte');
    ok(await visible(retour('wrong_passwords')), 'caster : résultat de l\'enregistrement à l\'écran (pas en haut de la page)');
    eq(ecritures[ecritures.length - 1], JSON.stringify({ wrong_passwords: 'never' }), 'caster : clic → PUT {wrong_passwords: never}');
    reglages = (await api(p, 'GET', '/api/v1/caster/settings')).j;
    eq(reg('wrong_passwords').current, 'never', 'caster : relu dans le hub (never)');
    await p.waitForFunction((j) => { const l = document.querySelectorAll('[data-lang]:not([hidden]) fieldset[data-cle="wrong_passwords"] input[type=radio]'); return l[j] && l[j].checked; }, jamais);
    ok(true, 'caster : choix coché = réglage du hub');
    // Données qui changent pendant que la page est ouverte : le réglage change dans le hub (comme par un
    // autre administrateur) ; la relecture des 30 s refait la page et le montre ; un clic juste après
    // répond encore et enregistre (PUT).
    const prog = mdp.choices.findIndex((c) => c.value === 'progressive');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: 'progressive' })).s, 200, 'caster : le réglage change dans le hub pendant que la page est ouverte');
    await p.waitForFunction((k) => { const x = document.querySelector('[data-lang]:not([hidden]) fieldset[data-cle="wrong_passwords"] label[data-i="' + k + '"] input'); return !!x && x.checked; }, prog, { timeout: 40000 });
    ok(true, 'caster : la relecture des 30 s montre le changement fait ailleurs');
    const avantClic = ecritures.length;
    await fs('Mots de passe faux').locator('label').nth(jamais).click();
    await p.waitForFunction(() => /Enregistré/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="wrong_passwords"]') || {}).textContent || ''));
    ok(ecritures.length === avantClic + 1 && await fs('Mots de passe faux').locator('input[type=radio]').nth(jamais).isChecked(), 'caster : clic juste après la relecture → enregistré, réponse dans la carte, choix coché');
    await fs('Mots de passe faux').locator('label').nth(mdp.choices.findIndex((c) => c.value === avant)).click();
    await p.waitForFunction(() => /Enregistré/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="wrong_passwords"]') || {}).textContent || ''));
    reglages = (await api(p, 'GET', '/api/v1/caster/settings')).j;
    eq(reg('wrong_passwords').current, avant, 'caster : réglage remis (' + avant + ')');
    // Double authentification « demandée aux opérateurs » : refusée tant que le compte qui clique ne l'a pas,
    // avec la raison dans la carte, sans confirmation ni écriture (le hub refuse aussi : mfa_self_required).
    const nE = ecritures.length, nD = p.dialogues.length;
    const staff = reg('mfa').choices.findIndex((c) => c.value === 'staff');
    await fs('Comptes sans 2e facteur').locator('label').nth(staff).click({ force: true });
    await p.waitForFunction(() => /propre compte/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="mfa"]') || {}).textContent || ''));
    ok(await visible(retour('mfa')), 'caster : double authentification sans la sienne → raison à l\'écran');
    ok(ecritures.length === nE && p.dialogues.length === nD, 'caster : double authentification sans la sienne → ni confirmation ni écriture');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { mfa: 'staff' })).j.code, 'mfa_self_required', 'caster : le hub refuse aussi (mfa_self_required)');
    // Le compte active sa double authentification : le choix devient permis et demande confirmation.
    const setup = (await api(p, 'POST', '/api/v1/auth/totp/setup', { password: a.mdp })).j;
    eq((await api(p, 'POST', '/api/v1/auth/totp/enable', { code: totp(setup.secret) })).s, 200, 'caster : double authentification du compte admin activée');
    const fenetreTotp = Math.floor(Date.now() / 30000);
    await p.reload({ waitUntil: 'networkidle' });
    await onglets.nth(0).click();
    await fs('Comptes sans 2e facteur').waitFor();
    await fs('Comptes sans 2e facteur').locator('label').nth(staff).click();
    await fenetre().waitFor();
    ok(/double authentification/.test(await fenetre().innerText()), 'caster : double authentification demandée → avertissement dans la fenêtre de la page');
    // Au clavier, Tab et Maj+Tab tournent dans la fenêtre, champ du mot de passe compris s'il y en a un, et y
    // ramènent si le focus en est sorti (clic sur le texte).
    {
      const n = await fenetre().locator('input, button').count();
      const actif = () => p.evaluate(() => {
        const l = [...document.querySelectorAll('#cs-demande input, #cs-demande button')];
        return l.indexOf(document.activeElement);
      });
      const depart = await actif();
      ok(depart >= 0, 'caster : fenêtre ouverte, focus dedans');
      for (const [touche, pas] of [['Tab', 1], ['Shift+Tab', n - 1]]) {
        const vus = [], attendus = [];
        for (let k = 1; k <= n + 1; k++) {
          await p.keyboard.press(touche);
          vus.push(await actif());
          attendus.push((depart + k * pas) % n);
        }
        eq(vus.join(), attendus.join(), 'caster : ' + touche + ' reste dans la fenêtre de confirmation (' + n + ' éléments)');
        await p.evaluate((k) => document.querySelectorAll('#cs-demande input, #cs-demande button')[k].focus(), depart);
      }
      for (const [touche, but] of [['Tab', 0], ['Shift+Tab', n - 1]]) {
        await fenetre().locator('#cs-demande-x p').first().click();
        eq(await actif(), -1, 'caster : clic sur le texte de la fenêtre, plus aucun bouton actif');
        await p.keyboard.press(touche);
        eq(await actif(), but, 'caster : ' + touche + ' ramène dans la fenêtre');
      }
    }
    // La fenêtre reste ouverte alors que les données changent dans le hub.
    const mdpAvantFen = (await api(p, 'GET', '/api/v1/caster/settings')).j.settings.find((s) => s.key === 'wrong_passwords').current;
    const autreMdp = mdp.choices.find((c) => c.value !== mdpAvantFen).value;
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: autreMdp })).s, 200, 'caster : un réglage change dans le hub, fenêtre ouverte');
    // La coquille ne relit pas pendant qu'une fenêtre est ouverte (occupe()) : après plus de 30 s, la fenêtre
    // est toujours là ; fermée, la relecture reprend et montre le changement fait ailleurs.
    await p.waitForTimeout(32000);
    ok(await fenetre().isVisible(), 'caster : fenêtre de confirmation toujours ouverte après plus de 30 s');
    await repondre(false);
    await p.waitForFunction((k) => { const x = document.querySelector('[data-lang]:not([hidden]) fieldset[data-cle="wrong_passwords"] label[data-i="' + k + '"] input'); return !!x && x.checked; }, mdp.choices.findIndex((c) => c.value === autreMdp), { timeout: 40000 });
    ok(true, 'caster : fenêtre fermée, la relecture reprend et montre le changement fait ailleurs');
    await p.waitForFunction(() => /Rien n’a changé/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="mfa"]') || {}).textContent || ''));
    eq((await api(p, 'GET', '/api/v1/caster/settings')).j.settings.find((s) => s.key === 'mfa').current, 'optional', 'caster : avertissement refusé, rien ne change (dit dans la carte)');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: mdpAvantFen })).s, 200, 'caster : réglage des mots de passe faux remis');
    // Retour à l'état du banc (compte admin sans double authentification), pour la suite des essais.
    while (Math.floor(Date.now() / 30000) === fenetreTotp) await p.waitForTimeout(1000); // un code ne sert qu'une fois
    eq((await api(p, 'POST', '/api/v1/auth/totp/disable', { password: a.mdp, code: totp(setup.secret) })).s, 200, 'caster : double authentification du compte admin retirée (état du banc)');
    // Page d'état publique et accords.
    const points = main(p).locator('button[data-cle="points"]');
    const modifierPublication = async on => {
      await pagesPubliques.click();
      await p.waitForURL('**/vigie/pages-publiques.html');
      eq(await points.getAttribute('aria-checked'), String(!on), 'publication : état avant clic');
      eq(await main(p).locator('a[href="/points-de-montage"]').count(), Number(!on), 'lien conforme à la publication');
      const nom = main(p).locator('#pp-exploitant');
      await nom.fill('Réseau Bocage');
      const reponse = p.waitForResponse(r => r.url().endsWith('/api/v1/public-status/settings') && r.request().method()==='PUT');
      await points.click();
      eq((await reponse).status(), 200, 'publication : enregistrement au clic');
      await main(p).locator('button[data-cle="points"][aria-checked="' + on + '"]').waitFor();
      eq(await nom.inputValue(), 'Réseau Bocage', 'publication : saisie Exploitant préservée au nouveau rendu');
      eq((await api(p, 'GET', '/api/v1/public-status/settings')).j.enabled, on, 'publication relue dans le hub');
      await nom.fill('');
      await ouvrir(p, 'caster.html');
      await onglets.nth(0).click();
      await pagesPubliques.waitFor();
      eq(await main(p).locator('a[href="/points-de-montage"]').count(), Number(on), 'caster : lien de publication après relecture');
    };
    await modifierPublication(true);
    ok(/1 base\(s\) sur 2/.test(await main(p).locator('fieldset').last().textContent()), 'caster : accords des propriétaires (1 sur 2)');
    await p.locator('#cs-retirer-0').click();
    ok(/Retirer RESO_B/.test(await repondre(true)), 'caster : « Retirer l\'accord » demande confirmation');
    await p.waitForFunction(() => !document.querySelector('#cs-retirer-0'));
    eq(p.dialogues.length, natives, 'caster : aucune fenêtre window.confirm du navigateur');
    eq((await api(p, 'GET', '/api/v1/public-status/consent')).j.bases.find((b) => b.mountpoint === 'RESO_B').enabled, false, 'caster : accord retiré, relu dans le hub');
    await modifierPublication(false);
    // Journal du caster : réduit d'origine ; en garder plus demande un caster à jour (absent du banc), puis une
    // confirmation qui rappelle la politique de confidentialité.
    {
      const URL_REG = '**/api/v1/caster/settings', carte = 'Adresses et positions des rovers', debut = ecritures.length;
      t = await fs(carte).textContent();
      ok(/Réduites/.test(t) && /version plus ancienne/.test(t), 'caster : journal réduit d\'origine, « Entières pendant 24 h » éteint sans caster à jour');
      ok(/Entières, en permanence/.test(t) && await fs(carte).locator('input[type=radio]:not([disabled])').count() === 1, 'caster : trois choix, « en permanence » éteint aussi sans caster à jour');
      const permis = async (route) => {
        if (route.request().method() !== 'GET') return route.fallback();
        const rp = await route.fetch(), j = await rp.json();
        j.settings.find((x) => x.key === 'log_detail').choices.forEach((c) => Object.assign(c, { available: true, reason: null }));
        return route.fulfill({ response: rp, json: j });
      };
      await p.route(URL_REG, permis);
      await ouvrir(p, 'caster.html');
      await onglets.nth(0).click();
      await fs(carte).locator('label').nth(1).click();
      ok(/politique de confidentialité/.test(await repondre(false)), 'caster : journal détaillé, la confirmation rappelle la politique de confidentialité');
      eq(ecritures.length, debut, 'caster : journal détaillé refusé, aucune écriture');
      await fs(carte).locator('label').nth(2).click();
      ok(!/^(transparent|rgba\(.*, 0\))$/.test(await fenetre().locator('.dlg').evaluate((e) => getComputedStyle(e).backgroundColor)), 'caster : la fenêtre de confirmation a un fond, son texte se lit');
      t = await repondre(false);
      ok(/Jusqu’à ce que vous changiez/.test(t) && /30 jours au plus/.test(t) && /données personnelles/.test(t) && /politique de confidentialité/.test(t), 'caster : « en permanence », la confirmation dit la durée et rappelle la politique de confidentialité');
      eq(ecritures.length, debut, 'caster : journal en permanence refusé, aucune écriture');
      await p.unroute(URL_REG, permis);
    }
    // Limites : source muette, écrite depuis la page, lue par la collecte.
    await onglets.nth(3).click();
    await p.waitForFunction(() => /Source muette/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
    const muette = reg('silent_source_s');
    ok(/signalée/.test(await fs('Source muette').first().textContent()) && /ne coupe rien/.test(await fs('Source muette').first().textContent()), 'caster : source muette, dit que le hub signale sans couper');
    t = await fs('Source muette : que faire').textContent();
    ok(/Éteint/.test(t) && /accord du propriétaire/.test(t) && !/HUB_CASTER_COUPURE_AUTO/.test(t), 'caster : « Couper » éteint, raison vraie (accord du propriétaire), sans nom de variable');
    ok(await fs('Source muette : que faire').locator('.cs-tech[title*="HUB_CASTER_COUPURE_AUTO=1"]').count() === 1, 'caster : « Couper », variable dans l\'infobulle technique');
    eq(await fs('Source muette : que faire').locator('input[type=radio]:not([disabled])').count(), 1, 'caster : seul « Signaler » est cliquable');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { silent_source_action: 'cut' })).s, 403, 'caster : « Couper » refusé par le hub (403)');
    await fs('Source muette').first().locator('label').nth(muette.choices.findIndex((c) => c.value === 30)).click();
    await p.waitForFunction(() => /Enregistré : « Signalée après 30 s ». S’applique dans la minute\./.test(((document.querySelector('[data-lang]:not([hidden]) [data-retour="silent_source_s"]') || {}).textContent || '').replace(/\u00a0/g, ' ')));
    reglages = (await api(p, 'GET', '/api/v1/caster/settings')).j;
    eq(reg('silent_source_s').current, 30, 'caster : source muette → 30 s, relue dans le hub');
    // Signal GPS L2 des UM980 : éteint d'origine ; sans caster à jour (absent du banc), « Retirer le signal » est refusé.
    t = await fs('Signal GPS L2 P(Y) des bases UM980').textContent();
    ok(/Ne rien changer/.test(t) && /Pas encore essayé avec un vrai récepteur/.test(t) && /version plus ancienne/.test(t), 'caster : signal GPS L2 des UM980, éteint d\'origine, dit ce qui n\'est pas essayé');
    ok(/Retirer le signal/.test(t) && /sans L2C ne donnent plus de L2/.test(t) && /aucun L2C, il reste intact/.test(t) &&
      !/corrig|moins sur L2/i.test(t), 'caster : conséquences du retrait de P(Y) et cas sans L2C');
    eq(await fs('Signal GPS L2 P(Y) des bases UM980').locator('input[type=radio]:not([disabled])').count(), 1, 'caster : « Retirer le signal » éteint sans caster à jour');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { gps_l2_correction: 'on' })).s, 409, 'caster : « Retirer le signal » refusé par le hub (409)');
    // Sourcetable : fichiers écrits par le hub, sources, points virtuels, inspecteur, détails.
    await onglets.nth(2).click();
    await p.waitForFunction(() => document.querySelector('#cs-mp'));
    const fichiers = await main(p).locator('section').filter({ hasText: 'Fichiers écrits par le hub' }).locator('tbody td.m').allTextContents();
    eq(fichiers, reglages.files.map((f) => f.name), 'caster : fichiers écrits par le hub');
    ok(await main(p).locator('.vide').count() >= 1, 'caster : sources locales inconnues (caster injoignable)');
    await p.fill('#cs-mp', 'pas bon');
    await p.locator('#cs-ecouter').click();
    eq(await message(p, /invalide/), 'Point de montage invalide.', 'caster : inspecteur, point de montage refusé');
    await p.fill('#cs-mp', 'RESO_A');
    await p.fill('#cs-s', '1');
    await p.locator('#cs-ecouter').click();
    ok(/injoignable/.test(await message(p, /injoignable|Trames/)), 'caster : inspecteur, réponse du hub (caster injoignable)');
    ok(await main(p).locator('details summary').count() >= 1, 'caster : détails techniques');
    // La sonde du Hub constate uniquement ce qu’elle a lu sur son abonnement.
    const preuves = main(p).locator('[data-inspection]');
    const essaiTrace = async (nom, trames, fin = 'timeout', annonce = null,
      periodes = null, base = false) => {
      const chemin = '**/api/v1/rtcm/inspect/' + nom + '?*';
      await p.route(chemin, json({ mountpoint: nom, frames: trames, elapsed_ms: 1000, stop: fin,
        announced_types: annonce, announced_period_ms: periodes, base_registered: base,
        bytes: trames.reduce((s, f) => s + f.len, 0), seconds: 1, crc_errors: 1 }));
      await p.fill('#cs-mp', nom);
      const demande = p.waitForRequest(chemin);
      await p.locator('#cs-ecouter').click();
      const params = new URL((await demande).url()).searchParams;
      eq(params.get('timing'), 'true', 'caster : demande d’une observation datée');
      eq(params.get('compare'), 'true', 'caster : demande de comparaison avec la table publique');
      await preuves.filter({ hasText: nom }).waitFor();
      await p.unroute(chemin);
      return preuves.innerText();
    };
    const obs = await essaiTrace('SONDE6', [
      { type: 1006, family: 'station', len: 27, received_ms: 800 },
      { type: 1077, family: 'msm', len: 28, received_ms: 910, msm: { level: 7 } },
      { type: 1094, family: 'msm', len: 12, received_ms: 911 }
    ]);
    ok(/1006.*200 ms/.test(obs) && /MSM7/.test(obs) && !/MSM4|1005 manquante/.test(obs),
      'caster : 1006 seule, âge depuis la réception et seuls les en-têtes MSM décodés');
    const comparaison = main(p).locator('[data-comparaison-rtcm]');
    ok(/Liste indisponible/.test(await comparaison.innerText()), 'caster : une liste inconnue ne donne pas de comparaison');
    await essaiTrace('SONDET', [{ type: 1005, family: 'station', len: 25, received_ms: 800 },
      { type: 1094, family: 'msm', len: 28, received_ms: 900 }], 'limit', [1005, 1127]);
    const lignesComparees = await comparaison.locator('div').allTextContents();
    ok(lignesComparees.some((x) => /Annoncés et observés1005$/.test(x)) &&
      lignesComparees.some((x) => /Annoncés, non observés pendant l’écoute1127$/.test(x)) &&
      lignesComparees.some((x) => /Observés hors de la liste publique1094$/.test(x)),
      'caster : présence, absence dans la fenêtre et type supplémentaire');
    const trame = (type, ms) => ({ type, family: 'msm', len: 28, received_ms: ms });
    await essaiTrace('SONDECAD', [
      trame(1077, 100), trame(1077, 100), trame(1077, 200), trame(1077, 600),
      trame(1097, 700), trame(1097, 700), trame(1117, 200), trame(1117, 900), trame(1117, null)
    ], 'limit', [1005, 1077, 1097, 1117], {1005: 10000, 1077: 100, 1097: 200, 1117: 100}, true);
    const cadence = comparaison.locator('[data-cadences-rtcm]');
    const donnees = async (ty) => cadence.locator('tbody tr:has(td.m:text-is("' + ty + '"))').locator('td').allTextContents();
    eq(await donnees(1077), ['1077', '0,1 s', '3', '0,25 s', '0,4 s', '1'],
      'caster : deux trames du même bloc comptent pour une lecture et les écarts longs sont comptés');
    eq(await donnees(1005), ['1005', '10 s · hors fenêtre', '0', '—', '—', '—'],
      'caster : hors fenêtre, aucun intervalle mesurable');
    eq(await donnees(1097), ['1097', '0,2 s', '1', '—', '—', '—'],
      'caster : une lecture datée ne permet pas de mesurer un intervalle');
    eq(await donnees(1117), ['1117', '0,1 s', '—', '—', '—', '—'],
      'caster : dates manquantes, aucun écart affirmé');
    eq(await comparaison.locator('a').getAttribute('href'), 'base.html#SONDECAD',
      'caster : fiche de la base enregistrée, onglet Qualité');
    const vide = await essaiTrace('SONDE0', [], 'eof');
    ok(/fin du flux/.test(vide) && /non observée/.test(vide) && !/exclue|non produite/.test(vide),
      'caster : une fin de flux ne prouve ni exclusion ni absence à la source');
    const tronquee = await essaiTrace('SONDEC', [{ type: 1005, family: 'station', len: 26, received_ms: 2 }], 'limit');
    ok(/longueur incorrecte/.test(tronquee) && /plafond/.test(tronquee),
      'caster : longueur de référence incorrecte et limite d’écoute visibles');
    // Journal : les changements faits ci-dessus, du plus récent au plus ancien, avec leur auteur.
    await onglets.nth(4).click();
    await p.waitForFunction(() => /Journal/.test(document.querySelector('[data-lang]:not([hidden]) main nav:not(.r2) a[aria-current]').textContent));
    const lignes = await main(p).locator('tbody tr').allTextContents();
    // 7 changements : « Jamais » (page), « progressif » (API, comme un autre administrateur), « Jamais »
    // (page, après la relecture), retour au réglage d'origine (page), aller-retour par l'API pendant la
    // fenêtre de confirmation, source muette (page).
    ok(lignes.length === 7 && /Source muette/.test(lignes[0]) && lignes.slice(1).every((l) => /Mots de passe faux/.test(l)) && lignes.every((l) => /admin/.test(l)), 'caster : journal des 7 changements, auteur admin');

    // 5. Transformations : création, modification, arrêt, démarrage, suppression.
    // Ce hub d'essai n'a pas de caster : ses écritures réussissent avec un avertissement. Il est retiré des
    // réponses pour lire les messages de réussite, puis vérifié tel quel plus bas.
    const URL_TR = /\/api\/v1\/transforms(\/|$)/;
    let avertis = 0;
    const casterAJour = async (route) => {
      if (route.request().method() === 'GET') return route.fallback();
      const r = await route.fetch(), corps = await r.json().catch(() => null);
      if (!corps || !corps.warning) return route.fulfill({ response: r });
      avertis++; delete corps.warning;
      return route.fulfill({ response: r, json: corps });
    };
    await p.route(URL_TR, casterAJour);
    await ouvrir(p, 'transformations.html');
    eq(await main(p).locator('h1').textContent(), 'Transformations', 'transformations : titre');
    eq(await main(p).locator('.r2 a[aria-current]').getAttribute('href'), 'transformations.html', 'transformations : actif au second rang');
    eq(await main(p).locator('.vide .vt').textContent(), 'Rien encore enregistré', 'transformations : aucune au départ');
    ok(await p.locator('#tr-nom').count() === 1 && await p.locator('#tr-ok').textContent() === 'Créer la transformation', 'transformations : formulaire de création ouvert');
    ok(await p.locator('#tr-mps option[value="RESO_A"]').count() === 1, 'transformations : points de montage du hub proposés');
    await p.fill('#tr-nom', 'position de référence');
    await p.fill('#f443187', 'RESO_A');
    await p.fill('#f641586', 'RESO_A');
    await p.locator('#tr-ok').click();
    eq(await message(p, /différer/), 'Le point publié doit différer de la source.', 'transformations : cible = source refusée');
    await p.fill('#f641586', 'RESO_A_C');
    await p.locator('#tr-ok').click();
    eq(await message(p, /créée/), 'Transformation créée.', 'transformations : créée');
    let liste = (await api(p, 'GET', '/api/v1/transforms')).j;
    ok(liste.length === 1 && liste[0].name === 'position de référence' && liste[0].source_mount === 'RESO_A' && liste[0].target_mount === 'RESO_A_C' &&
      liste[0].enabled === true && liste[0].rules.position_from_reference === true, 'transformations : relue dans le hub');
    const tr = main(p).locator('.g > section:first-child tbody tr');
    eq(await tr.count(), 1, 'transformations : une ligne');
    eq(await tr.first().locator('td').first().textContent(), 'RESO_A → RESO_A_C', 'transformations : flux');
    // Interrupteurs : MSM7 coupé, éphémérides espacées, nom changé.
    await tr.first().locator('button').first().click();
    await p.waitForFunction(() => document.querySelector('#tr-ok') && document.querySelector('#tr-ok').textContent === 'Enregistrer');
    // Interrupteurs de la maquette (nom qui dit l'état), annoncés comme interrupteurs pour un opérateur
    // (rôle « switch », aria-checked ; décision du 16/12/2026), maniables à la souris et au clavier.
    eq(await p.getAttribute('#tr-msm7', 'data-on'), 'true', 'transformations : MSM7 gardé au départ');
    eq(await p.getAttribute('#tr-msm7', 'role'), 'switch', 'transformations : interrupteur de rôle « switch »');
    eq(await p.getAttribute('#tr-msm7', 'aria-checked'), 'true', 'transformations : aria-checked « true » au départ');
    eq(await p.getAttribute('#tr-glo', 'aria-checked'), await p.getAttribute('#tr-glo', 'data-on'), 'transformations : aria-checked = état (GLONASS)');
    eq(await p.getAttribute('#tr-msm7', 'aria-label'), 'Garder les messages MSM7 : activé', 'transformations : nom de l\'interrupteur avec son état');
    await p.locator('#tr-msm7').click();
    await p.waitForFunction(() => document.querySelector('#tr-msm7').getAttribute('data-on') === 'false');
    eq(await p.getAttribute('#tr-msm7', 'aria-label'), 'Garder les messages MSM7 : coupé', 'transformations : nom de l\'interrupteur suit l\'état');
    eq(await p.getAttribute('#tr-msm7', 'aria-checked'), 'false', 'transformations : aria-checked suit l\'état (clic)');
    eq(await p.getAttribute('#tr-msm7', 'role'), 'switch', 'transformations : rôle « switch » gardé après le clic');
    ok(await p.evaluate(() => document.activeElement.id) === 'tr-msm7', 'transformations : interrupteur, focus gardé');
    await p.keyboard.press('Shift+Tab');
    await p.keyboard.press('Tab');
    ok(await p.evaluate(() => document.activeElement.id) === 'tr-msm7', 'transformations : interrupteur atteint par Tab');
    await p.locator('#tr-eph').focus();
    await p.keyboard.press('Space');
    await p.waitForFunction(() => document.querySelector('#tr-eph').getAttribute('data-on') === 'true');
    ok(true, 'transformations : interrupteur au clavier (Espace)');
    eq(await p.getAttribute('#tr-eph', 'aria-checked'), 'true', 'transformations : aria-checked suit l\'état (clavier)');
    await p.fill('#tr-nom', 'référence, sans MSM7');
    await p.locator('#tr-ok').click();
    eq(await message(p, /modifiée/), 'Transformation modifiée ; elle redémarre avec les nouvelles règles.', 'transformations : enregistrée');
    liste = (await api(p, 'GET', '/api/v1/transforms')).j;
    ok(liste[0].name === 'référence, sans MSM7' && liste[0].rules.drop_types.includes(1077) && Number(liste[0].rules.min_interval_s['1019']) === 60,
      'transformations : nom et règles relus dans le hub (MSM7 retirés, éphémérides à 60 s)');
    // Règles (JSON) invalides.
    await p.locator('details summary').click();
    await p.fill('#tr-json', '{"inconnue": 1}');
    await p.locator('#tr-json').dispatchEvent('change');
    ok(/invalides/.test(await message(p, /invalides/)), 'transformations : règles JSON invalides refusées');
    await p.locator('#tr-annuler').click();
    // Arrêter, puis supprimer (proposé seulement pour une transformation arrêtée).
    ok(await p.locator('#tr-suppr').count() === 0, 'transformations : « Supprimer » absent tant qu\'elle tourne');
    await tr.first().locator('button').nth(1).click();
    eq(await message(p, /arrêtée/), 'Transformation arrêtée.', 'transformations : arrêtée');
    eq((await api(p, 'GET', '/api/v1/transforms')).j[0].enabled, false, 'transformations : arrêt relu dans le hub');
    ok(/arrêtée/.test(await tr.first().locator('td').nth(2).textContent()), 'transformations : état « arrêtée »');
    await tr.first().locator('button').nth(1).click();
    eq(await message(p, /démarrée/), 'Transformation démarrée.', 'transformations : démarrée');
    eq((await api(p, 'GET', '/api/v1/transforms')).j[0].enabled, true, 'transformations : démarrage relu dans le hub');
    // Réponses du hub sans retouche : l'écriture est faite, et la page dit que le caster ne l'a pas reprise.
    ok(avertis > 0, 'transformations : le hub sans caster avertit');
    await p.unroute(URL_TR, casterAJour);
    for (const marche of [false, true]) {
      await ouvrir(p, 'transformations.html');
      await tr.first().locator('button').nth(1).click();
      eq(await message(p, /Modification enregistrée/), 'Modification enregistrée. La configuration du caster n’a pas été appliquée.',
        'transformations : caster non repris (' + (marche ? 'démarrage' : 'arrêt') + ')');
      eq((await api(p, 'GET', '/api/v1/transforms')).j[0].enabled, marche, 'transformations : écriture faite malgré l\'avertissement');
    }
    await p.route(URL_TR, casterAJour);
    // Téléphone : la liste de la maquette n'a pas de boutons ; choix et marche dans la partie ajoutée.
    await p.setViewportSize({ width: 360, height: 800 });
    await ouvrir(p, 'transformations.html');
    eq(await main(p).locator('.g > section:first-child').first().locator('button').count(), 0, 'transformations (téléphone) : liste sans boutons, comme la maquette');
    eq(await p.locator('#tr-choix option:checked').textContent(), 'RESO_A → RESO_A_C', 'transformations (téléphone) : transformation choisie');
    await p.locator('#tr-marche').click();
    eq(await message(p, /arrêtée/), 'Transformation arrêtée.', 'transformations (téléphone) : arrêtée');
    eq((await api(p, 'GET', '/api/v1/transforms')).j[0].enabled, false, 'transformations (téléphone) : arrêt relu dans le hub');
    ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'transformations (téléphone) : rien ne dépasse en largeur');
    await p.setViewportSize({ width: 1440, height: 900 });
    await ouvrir(p, 'transformations.html');
    p.reponse = false;
    await p.locator('#tr-suppr').click();
    await p.waitForTimeout(300);
    eq((await api(p, 'GET', '/api/v1/transforms')).j.length, 1, 'transformations : suppression refusée à la confirmation');
    p.reponse = true;
    await p.locator('#tr-suppr').click();
    eq(await message(p, /supprimée/), 'Transformation supprimée.', 'transformations : supprimée');
    eq((await api(p, 'GET', '/api/v1/transforms')).j.length, 0, 'transformations : suppression relue dans le hub');
    await p.unroute(URL_TR, casterAJour);

    // 6. Anglais et téléphone : une page du groupe.
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await p.setViewportSize({ width: 360, height: 800 });
    await ouvrir(p, 'caster.html');
    eq(await main(p).locator('h1').textContent(), 'Caster settings', 'anglais : caster');
    ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : rien ne dépasse en largeur (caster)');
    // Au téléphone, la réponse à un clic s'écrit dans la carte cliquée et reste à l'écran (avant : en haut
    // de la page, hors de l'écran).
    {
      const vue = async (sel) => { const b = await p.locator(sel).boundingBox(); return !!b && b.height > 0 && b.y >= 0 && b.y + b.height <= 800; };
      const clicSouris = async (sel) => { const l = p.locator(sel); await l.scrollIntoViewIfNeeded(); const b = await l.boundingBox(); await p.mouse.click(b.x + b.width / 2, b.y + b.height / 2); };
      const R = (cle) => '[data-lang]:not([hidden]) [data-retour="' + cle + '"]';
      await clicSouris('[data-lang]:not([hidden]) fieldset[data-cle="ports"] label[data-i="1"]');
      await p.waitForFunction((sel) => (document.querySelector(sel) || {}).textContent, R('ports'));
      await p.waitForTimeout(300);
      ok(await vue(R('ports')), 'téléphone : clic sur un port éteint → raison dans la carte, à l\'écran');
      await main(p).locator('nav[aria-label]:not(.r2) a').nth(0).click();
      const mp = (await api(p, 'GET', '/api/v1/caster/settings')).j.settings.find((x) => x.key === 'wrong_passwords');
      const k = mp.choices.findIndex((c) => c.value !== mp.current);
      await clicSouris('[data-lang]:not([hidden]) fieldset[data-cle="wrong_passwords"] label[data-i="' + k + '"]');
      await p.waitForFunction((sel) => /Saved/.test((document.querySelector(sel) || {}).textContent || ''), R('wrong_passwords'));
      await p.waitForTimeout(300);
      ok(await vue(R('wrong_passwords')), 'téléphone : choix enregistré → résultat dans la carte, à l\'écran');
      eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: mp.current })).s, 200, 'téléphone : réglage remis');
    }
    await ouvrir(p, 'vbs.html');
    eq(await main(p).locator('.offcard h2').textContent(), 'This feature is off on this hub.', 'anglais : VBS éteint');
    await ctx.close();

    // 7. Lecteur : pas de « Couper », pas de boutons de transformation, pas de réglages de page publique.
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'admin', a.mdp);
    r = await api(p, 'POST', '/api/v1/users', { username: 'essai-reseau-lecteur', password: 'MotDePasseLecteurFactice-03', role: 'viewer' });
    ok(r.s === 200 || r.s === 201, `compte lecteur créé (${r.s})`);
    await ctx.close();
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'essai-reseau-lecteur', 'MotDePasseLecteurFactice-03');
    await ouvrir(p, 'vbs.html');
    ok(await main(p).locator('button[data-vbs="allumer"]').count() === 0 && /lecture seule/.test(await main(p).locator('.offcard').textContent()), 'lecteur : VBS en lecture seule, sans « Allumer le VBS »');
    eq((await api(p, 'PUT', '/api/v1/vbs/settings', { enabled: true })).s, 403, 'lecteur : allumer le VBS refusé (403)');
    await ouvrir(p, 'transformations.html');
    ok(await main(p).locator('.ph button').count() === 0, 'lecteur : pas de « Nouvelle transformation »');
    await ouvrir(p, 'caster.html');
    ok(await main(p).locator('section.p.c12 > span > button').count() === 0 && await main(p).locator('.ph a[href="#"]').count() === 0, 'lecteur : ni « Régénérer », ni « Recharger », ni « Prendre les choix recommandés »');
    ok(await main(p).locator('fieldset.fs input[type=radio]:not([disabled])').count() === 0, 'lecteur : réglages montrés, non modifiables');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: 'never' })).s, 403, 'lecteur : PUT des réglages refusé (403)');
    eq((await api(p, 'POST', '/api/v1/caster/hot-reload')).s, 403, 'lecteur : rechargement refusé (403)');
    await main(p).locator('nav[aria-label]:not(.r2) a').nth(2).click();
    await p.waitForFunction(() => /Fichiers/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
    ok(await p.locator('#cs-mp').count() === 0, 'lecteur : pas d\'inspecteur');
    await ctx.close();
    // Opérateur : régénère et recharge, mais ne change pas les réglages (administrateur seulement).
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'admin', a.mdp);
    r = await api(p, 'POST', '/api/v1/users', { username: 'essai-reseau-operateur', password: 'MotDePasseOperateurFactice-4', role: 'operator' });
    ok(r.s === 200 || r.s === 201, `compte opérateur créé (${r.s})`);
    await ctx.close();
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'essai-reseau-operateur', 'MotDePasseOperateurFactice-4');
    await ouvrir(p, 'caster.html');
    eq(await main(p).locator('section.p.c12 > span > button').count(), 2, 'opérateur : « Régénérer » et « Recharger sans couper »');
    ok(await main(p).locator('.ph a[href="#"]').count() === 0 && await main(p).locator('fieldset.fs input[type=radio]:not([disabled])').count() === 0, 'opérateur : réglages non modifiables');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: 'never' })).s, 403, 'opérateur : PUT des réglages refusé (403)');
    eq((await api(p, 'PUT', '/api/v1/vbs/settings', { enabled: true })).s, 403, 'opérateur : allumer le VBS refusé (403, administrateur seulement)');
    eq((await api(p, 'POST', '/api/v1/caster/hot-reload')).s, 502, 'opérateur : rechargement permis, caster injoignable (502)');
    await ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-reseau : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
