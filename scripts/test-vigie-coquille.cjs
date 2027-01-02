#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
// Essai de la coquille Vigie (coquille.js) sans hub : Vigie.occupe() dans Chromium.
//   - panneau « Affichage » fermé (toujours présent, caché) : pas occupé ;
//   - panneau « Affichage » ouvert : occupé ;
//   - dialogue de page ouvert après </main> : occupé ; refermé : plus occupé ;
//   - champ de saisie avec le focus : occupé ; case à cocher : pas occupé ;
//   - « Se déconnecter » appelle la déconnexion ;
//   - chaque lien vers l'ancienne interface (ANCIENNES) mène à une adresse qui y existe ;
//   - un propriétaire de bases ne voit que les onglets Accueil, Bases, Alertes et Système (Comptes).
//   - une lecture plus ancienne qui répond après une plus récente ne remplace pas son rendu (ordre des
//     réponses : relecture lente partie avant « rafraichir »).
// Usage : node scripts/test-vigie-coquille.cjs <dossier vigie> (les fichiers servis, pages.js compris).
'use strict';
const path = require('path');
const http = require('http');
const fs = require('fs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};

const dir = path.resolve(process.argv[2] || 'c/rtkc-hub/vigie');
const gen = process.argv[3] ? path.resolve(process.argv[3]) : null;
const PAGE = `<!doctype html><html lang="fr"><head><meta charset="utf-8"><link rel="stylesheet" href="hub.css">
<script src="affichage.js" defer></script><script src="gabarits.js" defer></script><script src="pages.js" defer></script>
<script src="coquille.js" defer></script><script src="essai.js" defer></script></head>
<body><div data-lang="fr"><div class="app"></div></div><div data-lang="en" hidden><div class="app" lang="en"></div></div></body></html>`;
const ESSAI = `Vigie.page({ onglet: "accueil.html", titre: { fr: "Essai", en: "Test" },
  charger: function () { return Promise.resolve({}); },
  contenu: function () { return '<section class="p"><input id="champ"><input id="case" type="checkbox"></section>'; } });`;
// Page d'essai de l'ordre des lectures : chaque lecture demande /api/v1/essai-ordre ; la 2e réponse est
// lente et ancienne, la 3e rapide et nouvelle.
const ESSAI_ORDRE = `Vigie.page({ onglet: "accueil.html", titre: { fr: "Essai", en: "Test" },
  charger: function (api) { return api("/api/v1/essai-ordre"); },
  contenu: function (lg, d, outils) { window.__outils = outils; return '<section class="p"><span id="valeur">' + d.v + '</span></section>'; } });`;
let ordre = 0;
const JSON_API = { '/api/v1/me': { id: 1, username: 'essai', role: 'admin', auth: 'session' }, '/api/v1/branding/name': { name: 'Hub' },
  '/api/v1/branding': { tagline: '' }, '/api/v1/overview': { bases: { local: 1, remote: 2 }, bases_comptees: 1, alerts_open: { warning: 3 }, alerts_unacked: { warning: 1 } } };

let deconnexions = 0, vuOverview = '';
const srv = http.createServer((q, r) => {
  const u = q.url.split('?')[0];
  if (u === '/api/v1/overview') vuOverview = q.url;
  if (u === '/api/v1/auth/logout' && q.method === 'POST') { deconnexions++; r.writeHead(204); return r.end(); }
  if (u === '/vigie/connexion.html') { r.writeHead(200, { 'content-type': 'text/html' }); return r.end('<!doctype html><title>connexion</title>'); }
  if (u === '/api/v1/essai-ordre') {
    const k = ++ordre, v = k === 2 ? 'ancienne' : k === 1 ? 'premiere' : 'nouvelle';
    setTimeout(() => { r.writeHead(200, { 'content-type': 'application/json' }); r.end(JSON.stringify({ v })); }, k === 2 ? 1500 : 0);
    return;
  }
  if (u === '/vigie/essai-ordre.html') { r.writeHead(200, { 'content-type': 'text/html' }); return r.end(PAGE.replace('essai.js', 'essai-ordre.js')); }
  if (u === '/vigie/essai-ordre.js') { r.writeHead(200, { 'content-type': 'text/javascript' }); return r.end(ESSAI_ORDRE); }
  if (JSON_API[u]) { r.writeHead(200, { 'content-type': 'application/json' }); return r.end(JSON.stringify(JSON_API[u])); }
  if (u === '/vigie/essai.html') { r.writeHead(200, { 'content-type': 'text/html' }); return r.end(PAGE); }
  if (u === '/vigie/essai.js') { r.writeHead(200, { 'content-type': 'text/javascript' }); return r.end(ESSAI); }
  const nom = path.basename(u);
  for (const d of [dir, gen].filter(Boolean)) {
    const f = path.join(d, nom);
    if (u.startsWith('/vigie/') && fs.existsSync(f)) {
      r.writeHead(200, { 'content-type': nom.endsWith('.css') ? 'text/css' : 'text/javascript' }); return r.end(fs.readFileSync(f));
    }
  }
  r.writeHead(404); r.end();
});

(async () => {
  await new Promise((ok) => srv.listen(0, '127.0.0.1', ok));
  const b = await chromium.launch(OPTIONS_NAVIGATEUR);
  let echecs = 0, n = 0;
  const ok = (c, t) => { n++; if (!c) echecs++; console.log(`${c ? 'ok   ' : 'ÉCHEC'} ${t}`); };
  // Liens vers l'ancienne interface : chaque adresse de ANCIENNES doit être une entrée du menu (NAV) ou un
  // onglet d'une page (pageTabs) de crates/hub/static/index.html.
  // HUB_STATIC (posé par le Makefile du hub C) : crates/hub/static tant que le hub Rust existe,
  // c/rtkc-hub/static ensuite (sortie du Rust, docs/hub-c/sortie-du-rust.md).
  const ancienne = require('./hub-statique.cjs')('index.html');
  if (!fs.existsSync(ancienne)) {
    console.log('note  ancienne interface absente : liens ANCIENNES non vérifiés');
  } else {
    const t = fs.readFileSync(ancienne, 'utf8'), valides = new Set();
    const nav = t.slice(t.indexOf('const NAV = ['), t.indexOf('];', t.indexOf('const NAV = [')));
    for (const m of nav.matchAll(/\['([a-z0-9/_-]+)', '/g)) valides.add(m[1]);
    for (const m of t.matchAll(/pageTabs\(view, '([a-z0-9/_-]+)', \[([^\n]*)/g)) {
      valides.add(m[1]);
      for (const o of m[2].matchAll(/\['([a-z0-9_-]+)', /g)) valides.add(m[1] + '/' + o[1]);
    }
    for (const m of t.matchAll(/const MON_TABS = \[([^\n]*)/g)) for (const o of m[1].matchAll(/\['([a-z0-9_-]+)', /g)) valides.add('monitoring/' + o[1]);
    const coq = fs.readFileSync(path.join(dir, 'coquille.js'), 'utf8');
    const bloc = coq.slice(coq.indexOf('var ANCIENNES = {'), coq.indexOf('};', coq.indexOf('var ANCIENNES = {')));
    for (const m of bloc.matchAll(/"([a-z-]+\.html)": "\/#\/([a-z0-9/_-]+)"/g)) ok(valides.has(m[2]), `ancienne adresse de ${m[1]} : #/${m[2]} existe`);
  }
  try {
    const p = await b.newPage();
    await p.goto(`http://127.0.0.1:${srv.address().port}/vigie/essai.html`);
    await p.waitForSelector('#champ');
    const occ = () => p.evaluate(() => Vigie.occupe());
    ok(await p.locator('[role=dialog][aria-label="Affichage"]').count() === 1, 'le panneau « Affichage » est dans la page');
    ok(await occ() === false, 'panneau « Affichage » fermé : pas occupé');
    await p.locator('.bar button').first().click();
    const vis = await p.locator('[role=dialog][aria-label="Affichage"]').isVisible();
    ok(vis, 'le premier bouton de la barre ouvre le panneau « Affichage »');
    ok(await occ() === vis, 'panneau « Affichage » ouvert : occupé');
    await p.keyboard.press('Escape');
    await p.evaluate(() => { const v = document.querySelector('[role=dialog][aria-label="Affichage"]'); if (v && v.getClientRects().length) { document.querySelector('.bar button').click(); } });
    ok(await occ() === false, 'panneau refermé : plus occupé');
    await p.evaluate(() => { const d = document.createElement('div'); d.className = 'voile'; d.id = 'dlg'; d.innerHTML = '<div role="dialog" aria-label="x" style="width:10px;height:10px"></div>'; document.querySelector('[data-lang="fr"]').appendChild(d); });
    ok(await occ() === true, 'dialogue de page ouvert après </main> : occupé');
    await p.evaluate(() => document.getElementById('dlg').remove());
    ok(await occ() === false, 'dialogue refermé : plus occupé');
    await p.focus('#champ');
    ok(await occ() === true, 'champ de saisie avec le focus : occupé');
    await p.focus('#case');
    ok(await occ() === false, 'case à cocher avec le focus : pas occupé');
    ok(/[?&]unacked=true/.test(vuOverview), 'la coquille demande alerts_unacked au hub');
    const entete = await p.locator('[data-lang="fr"] .app').first().innerText();
    ok(/\b1 base\b/.test(entete) && !/\b3 bases\b/.test(entete), 'en-tête : 1 base, sans les 2 entrées absentes de la table des sources');
    const aria = await p.locator('.bar > div:last-child > button').nth(1).getAttribute('aria-label');
    ok(/\b1\b/.test(aria || '') && !/\b3\b/.test(aria || ''), `compteur des alertes = non acquittées (1, pas 3) : « ${aria} »`);
    // Panneau du compte : « Se déconnecter » appelle la déconnexion puis ouvre la page de connexion.
    await p.locator('.bar > div:last-child > button').nth(2).click();
    await p.waitForSelector('#compte-panneau');
    await Promise.all([p.waitForURL(/connexion\.html/), p.locator('#compte-panneau > button').click()]);
    ok(deconnexions === 1, '« Se déconnecter » appelle POST /api/v1/auth/logout');
    const hrefs = (q) => q.locator('[data-lang="fr"] nav.tabs a').evaluateAll((a) => a.map((x) => x.getAttribute('href')).join(' '));
    const pa = await b.newPage();
    await pa.goto(`http://127.0.0.1:${srv.address().port}/vigie/essai.html`);
    await pa.waitForSelector('[data-lang="fr"] nav.tabs');
    const tousOnglets = await hrefs(pa);
    ok(tousOnglets.split(' ').length === 7, `administrateur : les 7 onglets (${tousOnglets})`);
    JSON_API['/api/v1/me'].role = 'owner';
    const po = await b.newPage();
    await po.goto(`http://127.0.0.1:${srv.address().port}/vigie/essai.html`);
    await po.waitForSelector('[data-lang="fr"] nav.tabs');
    const ownerOnglets = await hrefs(po);
    ok(ownerOnglets === 'accueil.html bases.html alertes.html comptes.html', `propriétaire : Accueil, Bases, Alertes, Système → Comptes (${ownerOnglets})`);
    // Adresse directe d'une page de gestion que le compte ne peut pas lire.
    const erreurs = [];
    po.on('pageerror', (e) => erreurs.push(e.message));
    await po.route('**/vigie/essai-ordre.html', (r) => r.fulfill({ contentType: 'text/html',
      body: PAGE.replace('essai.js', 'essai-ordre.js').replaceAll('class="app"', 'class="app pages-hub"') }));
    await po.route('**/api/v1/essai-ordre', (r) => r.fulfill({ status: 403, json: { error: 'droits insuffisants' } }));
    await po.goto(`http://127.0.0.1:${srv.address().port}/vigie/essai-ordre.html`);
    const refus = po.locator('main [role="status"]');
    ok((await refus.innerText()).includes('Droits insuffisants'), 'accès direct refusé signalé dans la page');
    ok(await po.locator('main #valeur').count() === 0 && erreurs.length === 0, 'aucune donnée ni erreur de script après le refus');
    // Ordre des lectures : 1re lecture affichée, puis deux relectures ; la plus ancienne répond en dernier.
    JSON_API['/api/v1/me'].role = 'admin';
    const pr = await b.newPage();
    await pr.goto(`http://127.0.0.1:${srv.address().port}/vigie/essai-ordre.html`);
    await pr.waitForSelector('[data-lang="fr"] #valeur');
    await pr.evaluate(() => { window.__outils.rafraichir(); setTimeout(() => window.__outils.rafraichir(), 100); });
    await pr.waitForTimeout(2500);
    const vu = await pr.locator('[data-lang="fr"] #valeur').innerText();
    ok(ordre === 3 && vu === 'nouvelle', `lecture ancienne arrivée après la plus récente : ignorée (affiché « ${vu} », ${ordre} lectures)`);
  } finally { await b.close(); srv.close(); }
  console.log(`essai de la coquille : ${n} vérifications, ${echecs} échecs`);
  process.exit(echecs ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
