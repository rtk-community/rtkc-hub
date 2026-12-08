// SPDX-License-Identifier: AGPL-3.0-or-later
// Page publique /rover du hub C (application web des rovers, design Vigie, maquette
// docs/maquettes/publiques/rover.html), dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable, avec un caster de démonstration
// local (127.0.0.1 seulement ; toute autre adresse est refusée) :
//   - éteinte par défaut : /rover répond 404 avec la page Vigie « fonction éteinte » ; manifeste et
//     service worker en 404 ;
//   - allumée par l'administrateur (réglage pages_publiques.rover, noté au journal de modération) ;
//   - nom affiché : celui du hub (« RTKC Rover » par défaut, « <nom> Rover » une fois réglé), jamais
//     « RTK Community » ;
//   - faux récepteur par Web Serial simulé (GGA RTK fixe et GST), relié par le bouton « Relier » ;
//   - vraies corrections par la passerelle WebSocket du hub (ticket, NTRIP vers le caster de
//     démonstration), octets RTCM écrits dans le récepteur ;
//   - relevé de deux points, CSV téléchargé et relu ;
//   - anglais, téléphone (360 px, sans défilement de côté), thème sombre ; aucune violation de la
//     politique de sécurité ni erreur de script ;
//   - manifeste et service worker (portée /rover) servis par le hub C ;
//   - éteinte de nouveau : 404 tout de suite.
// La recherche de la position précise dans la base et le journal du hub (RGPD) est faite ensuite par
// essai_vigie_ui.py, qui lit la base.
// Usage : node scripts/test-hub-vigie-publiques-rover.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
// playwright s'il est installé, sinon playwright-core (navigateur donné par CSP_CHROME).
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const fs = require('fs');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-publiques-rover.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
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

// Faux récepteur, posé avant tout script de la page : un port Web Serial qui envoie une GGA RTK fixe
// et une GST quatre fois par seconde, et compte les octets (corrections) qu'on lui écrit. Position
// d'essai : 47°07,40736' N, 1°33,25890' O (47,123456 ; -1,554315).
function fauxRecepteur() {
  const enc = new TextEncoder();
  const cs = (b) => { let c = 0; for (const ch of b) c ^= ch.charCodeAt(0); return c.toString(16).toUpperCase().padStart(2, '0'); };
  const ligne = (b) => '$' + b + '*' + cs(b) + '\r\n';
  const rx = { ecrit: 0, ouvert: false, debit: 0, demandes: 0 };
  window.__rx = rx;
  const port = {
    getInfo: () => ({ usbVendorId: 0x1546, usbProductId: 0x01a9 }),
    readable: null,
    writable: null,
    async open(o) {
      rx.ouvert = true;
      rx.debit = o.baudRate;
      let t = null;
      this.readable = new ReadableStream({
        start: (ctl) => {
          t = setInterval(() => {
            const d = new Date();
            const h = String(d.getUTCHours()).padStart(2, '0') + String(d.getUTCMinutes()).padStart(2, '0') +
              String(d.getUTCSeconds()).padStart(2, '0') + '.00';
            const gga = 'GNGGA,' + h + ',4707.40736,N,00133.25890,W,4,18,0.6,52.310,M,48.100,M,1.0,0001';
            const gst = 'GNGST,' + h + ',0.5,0.010,0.008,30.0,0.009,0.008,0.015';
            // Un morceau de RTCM en tête, comme un vrai récepteur qui mêle les flux.
            ctl.enqueue(new Uint8Array([0xd3, 0x00, 0x02, 0x3e, 0xd7]));
            ctl.enqueue(enc.encode(ligne(gga) + ligne(gst)));
          }, 250);
        },
        cancel: () => clearInterval(t),
      });
      this.writable = new WritableStream({ write: (ch) => { rx.ecrit += ch.length; } });
    },
    async close() {
      rx.ouvert = false;
      this.readable = null;
    },
  };
  const serial = {
    requestPort: async () => { rx.demandes++; return port; },
    getPorts: async () => [port],
    addEventListener() {},
  };
  Object.defineProperty(Navigator.prototype, 'serial', { get: () => serial, configurable: true });
  window.__csp = [];
  document.addEventListener('securitypolicyviolation', (e) => window.__csp.push(e.violatedDirective + ' ' + e.blockedURI));
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME } : {});
  const violations = [];
  async function contexte(o = {}) {
    const ctx = await nav.newContext(Object.assign({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', acceptDownloads: true }, o));
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    await ctx.addInitScript(fauxRecepteur);
    return ctx;
  }
  async function ouvrir(ctx, url) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    const r = await p.goto(url, { waitUntil: 'networkidle' });
    return { p, r };
  }
  async function api(p, methode, chemin, corps) {
    return p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
  }
  const texte = (p, sel) => p.$eval(sel, (e) => e.textContent.trim());
  try {
    // ---- éteinte par défaut
    const brut = await contexte();
    let h = await brut.request.get(HUB + '/rover', { failOnStatusCode: false });
    let t = await h.text();
    ok(h.status() === 404 && t.includes('Cette fonction est éteinte sur ce hub.') && t.includes('/vigie/publiques.css'),
      '/rover éteinte par défaut : 404, page Vigie « fonction éteinte »');
    ok(!t.includes('<script') && !t.includes('manifest') && !/Millip/.test(t), 'page éteinte : ni script, ni manifeste, ni « RTK Community »');
    eq(h.headers()['cache-control'], 'no-store', 'page éteinte : jamais gardée en cache');
    for (const c of ['/rover-vigie.webmanifest', '/rover-vigie-sw.js', '/rover-vigie-icone.svg']) {
      eq((await brut.request.get(HUB + c, { failOnStatusCode: false })).status(), 404, `${c} : 404 tant que la page est éteinte`);
    }
    h = await brut.request.get(HUB + '/rover', { failOnStatusCode: false, headers: { 'accept-language': 'en-GB,en;q=0.9' } });
    t = await h.text();
    ok(h.status() === 404 && t.includes('This feature is off on this hub.') && t.includes('<html lang="en">'), 'page éteinte en anglais (Accept-Language)');

    // ---- allumée par l'administrateur, réglage noté au journal
    const adm = await contexte();
    const { p } = await ouvrir(adm, HUB + '/vigie/connexion.html');
    eq((await api(p, 'POST', '/api/v1/auth/login', { username: 'admin', password: a.mdp })).s, 200, 'connexion de l’administrateur');
    const val = (j, k) => (j.settings.find((x) => x.key === k) || {}).value;
    let g = await api(p, 'GET', '/api/v1/public-pages/settings');
    const reg = g.j.settings.find((x) => x.key === 'pages_publiques.rover');
    ok(reg && reg.value === 0 && reg.default === 0 && reg.title_fr && reg.title_en && reg.reason_fr && reg.reason_en,
      'réglage pages_publiques.rover : éteint, défaut éteint, titre et raison dans les deux langues');
    let r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.rover': true });
    eq([r.s, val(r.j, 'pages_publiques.rover')], [200, 1], '/rover allumée par l’administrateur');
    let jr = await api(p, 'GET', '/api/v1/moderation/journal');
    const notes = (j) => (Array.isArray(j) ? j : []).filter((e) => e.action === 'public_pages_setting');
    ok(notes(jr.j).some((e) => e.target === 'pages_publiques.rover' && e.actor === 'admin' && e.details && e.details.from === 'off' && e.details.to === 'on'),
      'allumage noté au journal de modération (clé, avant, après)');

    // ---- en-têtes, manifeste, icône, service worker
    h = await brut.request.get(HUB + '/rover', { failOnStatusCode: false });
    t = await h.text();
    eq(h.status(), 200, '/rover allumée : 200');
    const csp = h.headers()['content-security-policy'] || '';
    ok(/script-src 'self'/.test(csp) && /manifest-src 'self'/.test(csp) && /worker-src 'self'/.test(csp) && !/unsafe-eval/.test(csp) && !/script-src[^;]*unsafe-inline/.test(csp),
      'politique de sécurité : scripts du hub seulement, manifeste et service worker du hub');
    eq(h.headers()['content-language'], 'fr', 'Content-Language : fr');
    ok(t.includes('<h1>RTKC Rover</h1>') && !/Millip/.test(t), 'nom par défaut : « RTKC Rover », jamais « RTK Community »');
    let m = await brut.request.get(HUB + '/rover-vigie.webmanifest?lang=en', { failOnStatusCode: false });
    let mj = JSON.parse(await m.text());
    ok(m.status() === 200 && /application\/manifest\+json/.test(m.headers()['content-type']) && mj.name === 'RTKC Rover' && mj.scope === '/rover' && mj.start_url === '/rover?lang=en',
      'manifeste : 200, nom du hub, portée /rover');
    m = await brut.request.get(HUB + '/rover-vigie-icone.svg', { failOnStatusCode: false });
    ok(m.status() === 200 && /image\/svg\+xml/.test(m.headers()['content-type']), 'icône : 200, SVG');
    m = await brut.request.get(HUB + '/rover-vigie-sw.js', { failOnStatusCode: false });
    ok(m.status() === 200 && /javascript/.test(m.headers()['content-type']) && (await m.text()).includes('rover-vigie-v1'), 'service worker : 200, JavaScript');

    // ---- nom réglé : la page et le manifeste le suivent
    eq((await api(p, 'PUT', '/api/v1/branding/name', { name: 'Réseau Bocage' })).s, 200, 'nom du hub réglé (« Réseau Bocage »)');
    // Le cache des pages publiques (pages_publiques.cache_s, 60 s par défaut) n'est pas vidé par un
    // changement de nom (comme pour les autres pages publiques) : un réglage enregistré le vide.
    eq((await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.rover': true })).s, 200, 'réglage enregistré de nouveau (cache des pages vidé)');
    t = await (await brut.request.get(HUB + '/rover', { failOnStatusCode: false })).text();
    ok(t.includes('<h1>Réseau Bocage Rover</h1>'), 'nom réglé : « Réseau Bocage Rover »');
    mj = JSON.parse(await (await brut.request.get(HUB + '/rover-vigie.webmanifest')).text());
    eq(mj.name, 'Réseau Bocage Rover', 'manifeste : nom réglé');

    // ---- base de démonstration créée par l'API (si la liste publique la montre, elle est choisie)
    r = await api(p, 'POST', '/api/v1/bases', { mountpoint: 'DEMO', origin: 'local', identifier: 'Base de démonstration' });
    ok(r.s === 200 || r.s === 201, `base DEMO créée par l’API (${r.s})`);

    // ---- ordinateur, français : récepteur, corrections, relevé, CSV
    const ctx = await contexte();
    const { p: q } = await ouvrir(ctx, HUB + '/rover?lang=fr');
    eq(await q.evaluate(() => document.documentElement.lang), 'fr', 'page en français');
    eq(await texte(q, '#rv-rx-etat'), 'non relié', 'récepteur : « non relié » au départ');
    eq(await texte(q, '#rv-corr-etat'), 'arrêtées', 'corrections : « arrêtées » au départ');
    eq(await texte(q, '#rv-fix'), 'aucune position', 'position : « aucune position » au départ');
    eq(await q.$eval('#rv-csv', (e) => e.getAttribute('aria-disabled')), 'true', 'export CSV inactif sans point');
    const types = await q.$$eval('#rv-type option', (o) => o.map((x) => [x.value, x.disabled]));
    ok(types.some(([v, d]) => v === 'serial' && !d), 'liaison « USB ou port série » proposée (Web Serial présent)');
    await q.selectOption('#rv-type', 'serial');
    await q.selectOption('#rv-debit', '115200');
    await q.click('#rv-relier');
    await q.waitForFunction(() => document.getElementById('rv-rx-etat').textContent.trim() === 'relié');
    ok(true, 'récepteur relié par Web Serial (faux port)');
    eq(await q.evaluate(() => [window.__rx.demandes, window.__rx.debit]), [1, 115200], 'port demandé une fois, ouvert à 115 200 bauds');
    await q.waitForFunction(() => document.getElementById('rv-fix').textContent.trim() === 'RTK fixe');
    eq([await texte(q, '#rv-lat'), await texte(q, '#rv-lon'), await texte(q, '#rv-sats')], ['47,12345600°', '-1,55431500°', '18 (HDOP 0,6)'],
      'position du récepteur : RTK fixe, latitude, longitude, satellites');
    // La GST suit la GGA dans le flux : l'affichage la prend au rafraîchissement suivant (1 s).
    await q.waitForFunction(() => document.getElementById('rv-sigma').textContent.startsWith('plan '));
    eq(await texte(q, '#rv-sigma'), 'plan 0,012 m, haut 0,015 m', 'précision lue dans la GST');
    // Bases : la liste du hub (conseil demandé en POST, position dans le corps).
    await q.waitForFunction(() => document.querySelectorAll('#rv-base option').length >= 1);
    const options = await q.$$eval('#rv-base option', (o) => o.map((x) => x.value));
    const base = options.includes('DEMO') ? 'DEMO' : 'NEAR';
    console.log('      bases proposées : ' + options.join(', ') + ' ; choisie : ' + base);
    await q.click('#rv-changer');
    eq(await q.evaluate(() => document.activeElement && document.activeElement.id), 'rv-base', '« Changer de base » mène au choix de la base');
    await q.selectOption('#rv-base', base);
    await q.click('#rv-corr');
    await q.waitForFunction((b) => document.getElementById('rv-corr-etat').textContent.trim() === 'en cours (' + b + ')', base, { timeout: 20000 });
    ok(true, `corrections en cours (${base}) par la passerelle WebSocket du hub`);
    eq(await texte(q, '#rv-corr'), 'Arrêter les corrections', 'le bouton devient « Arrêter les corrections »');
    await q.waitForFunction(() => window.__rx.ecrit > 2000, null, { timeout: 20000 });
    ok(true, 'octets RTCM du caster de démonstration écrits dans le récepteur');
    ok(/^\d+ o reçus, \d+ o transmis au récepteur/.test(await texte(q, '#rv-octets')), 'compteur des octets reçus et transmis');
    eq(await texte(q, '#rv-base-nom'), base, 'base en cours affichée');
    await q.waitForFunction(() => /^Position RTK fixe/.test(document.getElementById('rv-bandeau-texte').textContent));
    ok(true, 'bandeau : « Position RTK fixe, corrections de … »');
    // Relevé de deux points (une époque chacun)
    await q.selectOption('#rv-duree', '0');
    await q.fill('#rv-pt-nom', 'P1');
    await q.fill('#rv-pt-code', 'borne');
    await q.fill('#rv-hi', '1,800');
    await q.dispatchEvent('#rv-hi', 'change');
    await q.click('#rv-relever');
    await q.waitForFunction(() => /^1 point/.test(document.getElementById('rv-points-compte').textContent));
    eq(await q.inputValue('#rv-pt-nom'), 'P2', 'nom suivant proposé : P2');
    await q.click('#rv-relever');
    await q.waitForFunction(() => /^2 point/.test(document.getElementById('rv-points-compte').textContent));
    ok(true, 'deux points relevés');
    eq(await q.$$eval('#rv-points tr', (tr) => tr.map((x) => x.children[0].textContent)), ['P2', 'P1'], 'tableau : les deux points, le dernier en tête');
    eq(await q.$eval('#rv-relever', (e) => e.closest('section').firstElementChild.lastElementChild.textContent), '2 points', 'méta du panneau : « 2 points »');
    eq(await q.$eval('#rv-csv', (e) => e.getAttribute('aria-disabled')), null, 'export CSV actif');
    const [dl] = await Promise.all([q.waitForEvent('download'), q.click('#rv-csv')]);
    const csv = fs.readFileSync(await dl.path(), 'utf8');
    ok(/^points-\d{8}-\d{6}\.csv$/.test(dl.suggestedFilename()), 'CSV téléchargé : ' + dl.suggestedFilename());
    const lignes = csv.replace(/^﻿/, '').trim().split('\r\n');
    eq(lignes.length, 3, 'CSV : en-tête et deux points');
    ok(lignes[0].startsWith('nom;code;date_utc;latitude;longitude;h_ellipsoide_m;altitude_m;hauteur_instrument_m'), 'CSV : colonnes');
    const c1 = lignes[1].split(';');
    eq([c1[0], c1[1], c1[3], c1[4], c1[5], c1[6], c1[7], c1[10], c1[18]],
      ['P1', 'borne', '47.123456000', '-1.554315000', '98.610', '50.510', '1.800', 'RTK fixe', base],
      'CSV : point P1 (position, hauteurs ramenées au sol, qualité, base)');
    eq(lignes[2].split(';')[0], 'P2', 'CSV : point P2');
    // Les points restent dans ce navigateur
    eq(await q.evaluate(() => JSON.parse(localStorage.getItem('rover_points')).length), 2, 'points gardés dans ce navigateur (localStorage)');
    await q.click('#rv-corr');
    await q.waitForFunction(() => document.getElementById('rv-corr-etat').textContent.trim() === 'arrêtées');
    ok(true, 'corrections arrêtées');
    await q.click('#rv-detacher');
    await q.waitForFunction(() => document.getElementById('rv-rx-etat').textContent.trim() === 'non relié');
    ok(true, 'récepteur détaché');
    const journal = await q.$$eval('#rv-journal li', (li) => li.map((x) => x.textContent));
    ok(!journal.some((x) => /conseil|bases :|ticket/.test(x)), 'journal de la page : ni erreur de conseil, ni de liste des bases, ni de ticket');
    const sw = await q.evaluate(async () => {
      const r = await navigator.serviceWorker.getRegistration('/rover');
      return r ? new URL(r.scope).pathname : null;
    });
    eq(sw, '/rover', 'service worker enregistré, portée /rover');
    eq(await q.evaluate(() => window.__csp), [], 'ordinateur : aucune violation de la politique de sécurité');
    await ctx.close();

    // ---- téléphone, anglais, thème sombre
    const tel = await contexte({ viewport: { width: 360, height: 800 }, isMobile: true, hasTouch: true, locale: 'en-GB', colorScheme: 'dark' });
    const { p: e } = await ouvrir(tel, HUB + '/rover?lang=en');
    eq(await e.evaluate(() => document.documentElement.lang), 'en', 'page en anglais');
    eq(await e.evaluate(() => document.documentElement.scrollWidth > document.documentElement.clientWidth), false, 'téléphone : sans défilement de côté');
    eq([await texte(e, 'h1'), await texte(e, '#rv-rx-etat'), await texte(e, '#rv-corr'), await texte(e, '#rv-relier')],
      ['Réseau Bocage Rover', 'not linked', 'Get corrections', 'Link'], 'anglais : titre, état, boutons');
    ok((await texte(e, '#rv-bandeau-texte')).startsWith('Corrections stopped'), 'anglais : bandeau');
    await e.selectOption('#rv-type', 'serial');
    await e.click('#rv-relier');
    await e.waitForFunction(() => document.getElementById('rv-fix').textContent.trim() === 'RTK fixed');
    eq(await texte(e, '#rv-lat'), '47.12345600°', 'anglais : position, séparateur décimal anglais');
    eq(await texte(e, '#rv-points-compte'), 'no point surveyed', 'autre navigateur (téléphone) : aucun point, ceux de l’ordinateur sont restés dans son navigateur');
    eq(await e.evaluate(() => document.documentElement.scrollWidth > document.documentElement.clientWidth), false, 'téléphone relié : toujours sans défilement de côté');
    const frDansEn = await e.evaluate(() => {
      const ids = ['rv-rx-etat', 'rv-corr-etat', 'rv-fix', 'rv-bandeau-texte', 'rv-points-compte', 'rv-rx-nom', 'rv-liaison-note'];
      return ids.filter((i) => /[éèàù]|relié|arrêt|aucun|port série/.test(document.getElementById(i).textContent));
    });
    eq(frDansEn, [], 'anglais : aucun texte français écrit par le script');
    eq(await e.evaluate(() => window.__csp), [], 'téléphone : aucune violation de la politique de sécurité');
    await tel.close();

    // ---- éteinte de nouveau
    r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.rover': false });
    eq([r.s, val(r.j, 'pages_publiques.rover')], [200, 0], '/rover éteinte par l’administrateur');
    h = await brut.request.get(HUB + '/rover', { failOnStatusCode: false });
    ok(h.status() === 404 && (await h.text()).includes('Cette fonction est éteinte'), '/rover éteinte : 404 tout de suite, page « fonction éteinte »');
    eq((await brut.request.get(HUB + '/rover-vigie-sw.js', { failOnStatusCode: false })).status(), 404, 'service worker : 404 tout de suite');
    eq((await brut.request.get(HUB + '/rover-vigie.webmanifest', { failOnStatusCode: false })).status(), 404, 'manifeste : 404 tout de suite');
    jr = await api(p, 'GET', '/api/v1/moderation/journal');
    ok(notes(jr.j).some((x) => x.target === 'pages_publiques.rover' && x.details && x.details.from === 'on' && x.details.to === 'off'), 'extinction notée au journal de modération');
    eq(violations, [], 'aucune violation de la politique de sécurité ni erreur de script (console)');
    console.log(`page publique /rover : ${n} vérifications, OK`);
  } finally {
    await nav.close();
  }
})().catch((e) => { console.error('ÉCHEC ' + e.message); process.exit(1); });
