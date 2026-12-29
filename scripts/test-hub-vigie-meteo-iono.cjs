// SPDX-License-Identifier: AGPL-3.0-or-later
// Ionosphère visible dans l'interface Vigie, dans Chromium : panneau « Ionosphère » de Réseau › Météo et
// ionosphère (GET /api/v1/meteo/iono/bases et GET /api/v1/meteo/kp) et courbe de 24 h dans la fiche d'une
// base (GET /api/v1/bases/{mp}/iono). Contrôlé ici :
//   - tout éteint (état d'origine) : aucune de ces trois lectures n'affiche quoi que ce soit, et la page
//     Météo ne lit ni le réseau ni le Kp ;
//   - mesure allumée : médiane du réseau, base la plus agitée avec un lien vers sa fiche ; sans mesure, une
//     phrase ; hub sans cette route (404) : rien, le reste de la page si ;
//   - mesures arrêtées depuis plus d'une heure : la page le dit, avec l'heure de la dernière, au lieu de
//     « aucune mesure encore » ;
//   - Kp ancien (plus de 9 h) : dit ancien, et la page ne conclut ni au calme ni à l'orage ;
//   - Kp : valeur, échelle G de la NOAA, courbe de 72 h ; « Indice Kp non reçu. » avec l'âge de la dernière
//     tentative ; dernière valeur gardée quand le fichier n'est plus lu ;
//   - fiche : courbe coupée pendant un trou, aucun verdict ; propriétaire : rien n'est lu ;
//   - anglais, quatre palettes, 390 px : rien ne dépasse.
// Aucune requête ne sort de 127.0.0.1, aucun service n'est contacté. Deux façons de le lancer :
//   node scripts/test-hub-vigie-meteo-iono.cjs DOSSIER_VIGIE DOSSIER_PAGES_JS
//     sans hub : vrais fichiers de Vigie, réponses fabriquées.
//   node scripts/test-hub-vigie-meteo-iono.cjs --hub http://127.0.0.1:PORT --mdp MDP
//     contre le vrai hub C, mesure allumée et deux bases simulées ION1 (médiane 0,20) et ION2 (médiane 0,60)
//     posées par c/rtkc-hub/tools/essai_vigie_ui.py.
// CAPTURE=DOSSIER : garde des images du panneau et de la fiche.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
let n = 0;
function ok(cond, quoi) { n++; assert(cond, quoi); console.log('ok    ' + quoi); }
function eq(obtenu, attendu, quoi) { n++; assert.deepEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }
const plat = async (l) => (await l.innerText()).replace(/\s+/g, ' ').trim();
const MOTS_INTERDITS = /(^|[^\p{L}])(bons?|bonnes?|mauvais|mauvaises?|produits?|good|bad)([^\p{L}]|$)/iu;

const min = (m) => new Date(Date.now() - m * 60000).toISOString().slice(0, 19) + 'Z';
const N = '/api/v1/meteo/iono/bases', K = '/api/v1/meteo/kp', B = '/api/v1/bases/TEST';

async function fauxHub() {
  await require('./vigie-ergonomie.cjs')(async ({ page, ouvrir, api, bloc, lectures }) => {
    await page.routeWebSocket('**/*', () => {});
    const etat = { role: 'admin' };
    const iono = { enabled: false, elevation_mask_deg: 30, default_elevation_mask_deg: 30, kp_enabled: false, kp_url: '', setting_unreadable: false };
    const vide = { enabled: true, mask_deg: 30, unit: 'TECU/min', window_s: 3600, bases: [], network: { median: null, max: null, worst: null }, last_measured_utc: null, note: '' };
    const deux = { ...vide, bases: [{ mountpoint: 'ABCD', last_block_utc: min(6), median: 0.2, max: 0.9, n_sat: 12 }, { mountpoint: 'EFGH', last_block_utc: min(6), median: 0.6, max: 0.8, n_sat: 9 }],
      network: { median: 0.4, max: 0.9, worst: 'EFGH' } };
    const kpVide = { enabled: true, source: 'NOAA SWPC', unit: 'Kp', latest: null, fetched_at: min(12), error: 'le serveur du produit a répondu 404', series: [], note: '' };
    const serie = Array.from({ length: 25 }, (_, i) => ({ t: min(90 + (24 - i) * 180), kp: i === 10 ? 6.33 : 3, g_scale: i === 10 ? 2 : 0 }));
    const kpPlein = { ...kpVide, latest: serie[24], error: null, series: serie };
    api['/api/v1/me'] = (r) => r.fulfill({ json: { id: 1, username: 'essai', role: etat.role, auth: 'session' } });
    api['/api/v1/meteo/iono/settings'] = iono;
    api['/api/v1/meteo/sources/settings'] = undefined;
    const roti = bloc.locator('[data-mt-roti]'), kp = bloc.locator('[data-mt-kp]');
    const meteo = async () => { lectures.length = 0; await page.goto('about:blank'); await ouvrir('meteo.html'); await bloc.locator('[data-partie="roti"]').waitFor(); };

    // ---- panneau : éteint
    await meteo();
    eq(lectures.filter((l) => l === N || l === K), [], 'éteint : la page ne lit ni le réseau ni le Kp');
    eq(await roti.count() + await kp.count(), 0, 'éteint : aucune valeur affichée');

    // ---- panneau : ROTI
    iono.enabled = true;
    api[N] = vide;
    await meteo();
    eq(await plat(roti), 'Aucune mesure encore : il faut des bases bifréquences en ligne.', 'mesure allumée, aucune base mesurée : la phrase le dit');
    eq(await bloc.locator('[data-partie="roti"] [role="switch"], [data-partie="kp"] [role="switch"]').evaluateAll((l) => l.map((e) => e.getAttribute('aria-label'))),
      ['Agitation mesurée par vos bases (ROTI) : allumé', 'Indice Kp de la NOAA : éteint'], 'intitulés du plan');
    api[N] = { ...vide, last_measured_utc: min(180) };
    await meteo();
    ok(/^Aucune base mesurée depuis moins d’une heure\. Dernière mesure : .*\d\d:\d\d\.$/.test(await plat(roti)), 'mesures arrêtées depuis trois heures : la page le dit, avec l\'heure de la dernière');
    ok(!lectures.includes(K), 'Kp coupé : la page ne le lit pas (cette lecture ferait télécharger l\'indice)');
    api[N] = deux;
    await meteo();
    const t = await plat(roti);
    ok(t.includes('médiane du réseau 0,40 TECU/min'), 'deux bases : médiane du réseau');
    ok(t.includes('la plus agitée : EFGH 0,60'), 'deux bases : la plus agitée et sa médiane');
    ok(t.includes('2 bases mesurées depuis moins d’une heure. Valeurs brutes, sans seuil.'), 'deux bases : leur nombre, valeurs brutes');
    eq(await roti.locator('a').getAttribute('href'), 'base.html#EFGH', 'la base la plus agitée mène à sa fiche');
    const p = await plat(bloc.locator('#ionosphere'));
    ok(p.includes('Open-Meteo ne donne rien sur l’ionosphère.') && p.includes('Sources : vos bases · NOAA SWPC'), 'Open-Meteo ne donne rien sur l\'ionosphère ; sources citées');
    delete api[N];
    await meteo();
    eq([await roti.count(), await bloc.locator('[data-ms="roti"]').count()], [0, 1], 'hub sans cette route (404) : aucune valeur, l\'interrupteur reste');
    api[N] = deux;

    // ---- panneau : Kp
    Object.assign(iono, { kp_enabled: true, kp_url: 'http://127.0.0.1:9/kp.json' });
    api[K] = kpVide;
    await meteo();
    eq(await plat(kp), 'Indice Kp non reçu. Dernière tentative il y a 12 min.', 'Kp allumé, rien reçu : la phrase et l\'âge de la dernière tentative');
    ok(t !== '' && await roti.getAttribute('data-mt-roti') === 'recu', 'Kp non reçu : la mesure des bases reste affichée');
    api[K] = kpPlein;
    await meteo();
    ok((await plat(kp)).startsWith('Kp 3 · pas d’orage magnétique'), 'Kp 3 : « pas d\'orage magnétique »');
    eq(await kp.locator('[data-mt-orage]').count(), 0, 'Kp 3 : aucun signe d\'orage');
    // Valeur ancienne : ni calme ni orage affirmé au présent, que le fichier soit figé ou qu'il ne soit plus lu.
    const ancien = async (minutes, valeur, g, erreur) => {
      api[K] = { ...kpPlein, latest: { t: min(minutes), kp: valeur, g_scale: g }, error: erreur, series: [] };
      await meteo();
      const tk = await plat(kp);
      return [await kp.locator('[data-mt-kp-ancien]').count(), await kp.locator('[data-mt-orage]').count(), tk.includes('pas d’orage magnétique'), tk.split(' Heure de la valeur')[0]];
    };
    const PHRASE = (v, age) => `Kp ${v} · valeur ancienne (il y a ${age}) : elle ne dit pas s’il y a un orage magnétique en ce moment`;
    eq(await ancien(60 * 1440, 3, 0, null), [1, 0, false, PHRASE('3', '60 j')], 'Kp figé depuis 60 jours, sans erreur : dit ancien, aucun calme affirmé');
    eq(await ancien(9 * 1440, 6.33, 2, 'produit illisible'), [1, 0, false, PHRASE('6,33', '9 j')], 'Kp vieux de 9 jours, téléchargements en échec : dit ancien, aucun orage affirmé');
    eq((await ancien(9 * 60 + 5, 3, 0, null)).slice(0, 3), [1, 0, false], 'Kp de 9 h 05 : ancien');
    eq((await ancien(9 * 60 - 5, 3, 0, null)).slice(0, 3), [0, 0, true], 'Kp de 8 h 55 : la page conclut encore');
    api[K] = kpPlein;
    await meteo();
    const courbe = kp.locator('[data-mt-kp-courbe]');
    eq(await courbe.getAttribute('aria-label'), 'Indice Kp sur 72 heures, plus haute valeur 6,33', 'Kp : la courbe de 72 h dit sa plus haute valeur');
    eq((await courbe.locator('path').last().getAttribute('d')).match(/[MV]/g).length, 25, 'Kp : un palier par valeur de la série');
    ok((await plat(kp)).includes('Kp 5, début des orages magnétiques (G1) sur l’échelle de la NOAA'), 'Kp : le seul repère est l\'échelle de la NOAA');
    api[K] = { ...kpPlein, latest: { t: min(90), kp: 6.33, g_scale: 2 }, error: 'produit illisible' };
    await meteo();
    ok((await plat(kp)).startsWith('Kp 6,33 · ▲ orage magnétique G2 (échelle de la NOAA)'), 'Kp 6 : orage G2, dit en mots, avec une forme');
    eq(await plat(kp.locator('[data-mt-kp-garde]')), 'Fichier non relu à la dernière tentative, il y a 12 min : la dernière valeur reçue est gardée.', 'fichier non relu : la valeur montrée est dite ancienne');
    // Série à la minute, avec un trou : la courbe s'interrompt, rien n'est inventé.
    api[K] = { ...kpPlein, series: [serie[0], serie[1], serie[20], serie[24]] };
    await meteo();
    eq((await courbe.locator('path').last().getAttribute('d')).match(/M/g).length, 3, 'Kp : la courbe est coupée quand il manque plus de 6 heures');
    ok(!MOTS_INTERDITS.test(await plat(bloc.locator('#ionosphere'))), 'panneau : ni « bon » ni « mauvais », ni « produit »');

    // ---- panneau : langues, palettes, largeurs
    api[K] = { ...kpPlein, latest: { t: min(90), kp: 6.33, g_scale: 2 } };
    for (const largeur of [1440, 390]) {
      await page.setViewportSize({ width: largeur, height: 900 });
      for (const [theme, dalt] of [['dark', '0'], ['dark', '1'], ['light', '0'], ['light', '1']]) {
        await page.evaluate(([a, b]) => { localStorage.setItem('rtkc.theme', a); localStorage.setItem('rtkc.daltonien', b); }, [theme, dalt]);
        await meteo();
        ok(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth) && await courbe.isVisible() && await roti.isVisible(),
          `${largeur} px, ${theme}${dalt === '1' ? ', daltonien' : ''} : rien ne dépasse, valeurs et courbe visibles`);
        if (process.env.CAPTURE) await bloc.locator('#ionosphere').screenshot({ path: path.join(process.env.CAPTURE, `iono-panneau-${largeur}-${theme}-${dalt}.png`) });
      }
    }
    await page.setViewportSize({ width: 1440, height: 900 });
    await page.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await meteo();
    ok((await plat(roti)).includes('network median 0.40 TECU/min most active: EFGH 0.60') && (await plat(kp)).startsWith('Kp 6.33 · ▲ geomagnetic storm G2 (NOAA scale)'), 'anglais : réseau et Kp');
    await page.evaluate(() => { localStorage.setItem('rtkc.lang', 'fr'); localStorage.setItem('rtkc.daltonien', '0'); localStorage.setItem('rtkc.theme', 'dark'); });

    // ---- fiche d'une base
    Object.assign(api, {
      [B]: { mountpoint: 'TEST', identifier: 'Essai Nantes', state: 'active', origin: 'local', owner_id: 1, created_at: '2025-03-01T10:00:00Z', clients_now: 0, qc_enabled: true, lat: 47.2, lon: -1.55 },
      [B + '/receivers']: { receivers: [{ slot: 1, mountpoint: 'TEST', pipeline: 'principal', model: 'Récepteur A', state: 'active' }] },
      [B + '/events']: { events: [], journal_enabled: true }, [B + '/receiver']: { orders: [] }, '/api/v1/bases-motion': { thresholds: null, items: [] },
    });
    const carte = bloc.locator('main [data-iono]');
    const fiche = async () => {
      lectures.length = 0;
      await page.goto('about:blank');
      await ouvrir('base.html#TEST');
      await bloc.locator('main h1').waitFor();
      await page.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) main [data-attente]'));
    };
    const R = B + '/iono?hours=24&detail=false';
    const serie24 = { enabled: true, elevation_mask_deg: 30, mountpoint: 'TEST', hours: 24, unit: 'TECU/min', latest: null, blocks: [], note: '' };
    api[B + '/iono'] = { ...serie24, enabled: false };
    await fiche();
    eq([lectures.filter((l) => l === R).length, await carte.count()], [1, 0], 'fiche, mesure éteinte : une lecture, sans le détail par satellite, aucune carte');
    delete api[B + '/iono'];
    await fiche();
    eq(await carte.count(), 0, 'fiche, hub sans cette route (404) : aucune carte');
    api[B + '/iono'] = serie24;
    await fiche();
    ok((await plat(carte)).includes('Aucune mesure encore : il faut des bases bifréquences en ligne.'), 'fiche, mesure allumée sans bloc : la phrase le dit');
    // 10 blocs, un trou de deux heures, 6 blocs, puis un bloc sans satellite (valeurs nulles).
    const bl = (m, i) => ({ t: min(m), n: 11, median: 0.2 + i / 100, max: 1.24, max_sat: 'G07', sats: {} });
    const blocs = [...Array.from({ length: 10 }, (_, i) => bl(300 - 5 * i, i)), ...Array.from({ length: 6 }, (_, i) => bl(135 - 5 * i, i)), { t: min(105), n: 0, median: null, max: null, max_sat: null, sats: {} }];
    api[B + '/iono'] = { ...serie24, blocks: blocs, latest: blocs[16] };
    await fiche();
    eq(await carte.locator('svg[role=img]').getAttribute('aria-label'), 'Agitation de l’ionosphère sur 24 heures : médiane jusqu’à 0,29, satellite le plus agité jusqu’à 1,24 TECU/min', 'fiche : la courbe dit ses plus hautes valeurs');
    const d = await carte.locator('path[data-serie="m"]').getAttribute('d');
    eq([d.match(/M/g).length, d.match(/L/g).length], [2, 14], 'fiche : courbe coupée pendant le trou, bloc sans satellite laissé de côté');
    const tc = await plat(carte);
    ok(/Dernier bloc de 5 minutes .*0,25 TECU\/min · 11 satellites/.test(tc) && tc.includes('sans seuil : le hub ne juge pas la base'), 'fiche : dernier bloc mesuré, valeurs brutes');
    ok(!MOTS_INTERDITS.test(tc), 'fiche : aucun verdict');
    if (process.env.CAPTURE) await carte.screenshot({ path: path.join(process.env.CAPTURE, 'iono-fiche-1440.png') });
    await page.setViewportSize({ width: 390, height: 900 });
    await fiche();
    ok(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth) && await carte.isVisible(), 'fiche, 390 px : rien ne dépasse');
    if (process.env.CAPTURE) await carte.screenshot({ path: path.join(process.env.CAPTURE, 'iono-fiche-390.png') });
    await page.setViewportSize({ width: 1440, height: 900 });
    etat.role = 'viewer';
    await fiche();
    const lecteur = await carte.count();
    etat.role = 'owner';
    await fiche();
    eq([lecteur, lectures.filter((l) => l === R).length, await carte.count()], [0, 0, 0], 'fiche, compte hors de l\'équipe : rien n\'est lu ni montré');
  });
}

async function vraiHub(HUB, mdp) {
  let chromium;
  try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [];
  try {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, locale: 'fr-FR', serviceWorkers: 'block' });
    await ctx.route('**/*', (r) => {
      const u = new URL(r.request().url());
      if (u.hostname !== '127.0.0.1') { erreurs.push('sortie refusée : ' + u.hostname); return r.abort(); }
      return r.continue();
    });
    const p = await ctx.newPage();
    p.setDefaultTimeout(15000);
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) erreurs.push(m.text()); });
    p.on('pageerror', (e) => erreurs.push('erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const s = await p.evaluate(async (m) => (await fetch('/api/v1/auth/login', { method: 'POST', credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: 'admin', password: m }) })).status, mdp);
    eq(s, 200, 'vrai hub : connexion');
    const bloc = p.locator('[data-lang]:not([hidden])');
    await p.goto(HUB + '/vigie/meteo.html#ionosphere', { waitUntil: 'networkidle' });
    const t = await plat(bloc.locator('[data-mt-roti="recu"]'));
    ok(t.includes('médiane du réseau 0,40 TECU/min') && t.includes('la plus agitée : ION2 0,60') && t.includes('2 bases mesurées'), 'vrai hub, deux bases simulées : médiane du réseau et base la plus agitée');
    await bloc.locator('[data-mt-roti] a').click();
    // Un seul bloc : le tracé est un point, sans largeur ; on attend donc sa présence, pas une surface visible.
    await bloc.locator('main [data-iono] path[data-serie="m"]').waitFor({ state: 'attached' });
    await bloc.locator('main [data-iono] svg[role=img]').waitFor();
    if (process.env.CAPTURE) await bloc.locator('main [data-iono]').screenshot({ path: path.join(process.env.CAPTURE, 'iono-fiche-vrai-hub.png') });
    ok(new URL(p.url()).hash === '#ION2' && /0,60 TECU\/min/.test(await plat(bloc.locator('main [data-iono]'))), 'vrai hub : le lien ouvre la fiche, avec la courbe de 24 h');
    eq(erreurs, [], 'vrai hub : aucune sortie, aucune violation de la politique, aucune erreur de script');
  } finally { await nav.close(); }
}

(async () => {
  const v = process.argv.slice(2), a = {};
  if (v[0] && v[0].startsWith('--')) {
    for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
    if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') { console.error('usage : --hub http://127.0.0.1:PORT --mdp MDP, ou DOSSIER_VIGIE DOSSIER_PAGES_JS'); process.exit(2); }
    await vraiHub(a.hub.replace(/\/$/, ''), a.mdp);
  } else { await fauxHub(); }
  console.log('ionosphère dans Vigie : ' + n + ' vérifications, OK');
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
