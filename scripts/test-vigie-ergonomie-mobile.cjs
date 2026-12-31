#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-ergonomie-mobile.cjs vigie build/gen/vigie
// Les pages publiques Connexion et Invitation n'ont pas la navigation du back-office.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const fs = require('node:fs');
const faux = require('./vigie-bases-faux-hub.cjs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const dir = path.resolve(process.argv[2] || 'c/rtkc-hub/vigie');
const gen = path.resolve(process.argv[3] || 'c/rtkc-hub/build/gen/vigie');
const pages = fs.readdirSync(dir).filter(n => n.endsWith('.html') && !['connexion.html', 'invitation.html'].includes(n)).sort();

// Une seule base suffit. Laisser le faux hub répondre aux lectures ordinaires,
// notamment au compte administrateur et aux données facultatives absentes (404).
const base = { mountpoint: 'ESSAI', identifier: 'Essai', state: 'active', origin: 'local', clients_now: 0 };
const donnees = {
  '/api/v1/branding/name': { name: 'Hub de démonstration' },
  '/api/v1/bases': { items: [base] },
  '/api/v1/bases/ESSAI': base,
  '/api/v1/bases-live': { caster_up: true, items: [] },
  '/api/v1/bases-extras': { items: [] },
  '/api/v1/bascule/assistant': { current_step: 1, copy: {}, steps: [] },
  '/api/v1/dns/repartition/settings': {
    settings: { allume: false, mode: 'blanc', journal_jours: 30, groupes: [] },
    defaults: { journal_jours: 30 }, bounds: { journal_jours: [1, 365] }
  },
  '/api/v1/dns/repartition/status': { groupes: [] },
  '/api/v1/legal': { documents: [] },
  '/api/v1/vbs': { enabled: false }
};

async function simuler(ctx, origine, erreurs) {
  await ctx.route('**/*', route => {
    const req = route.request(), url = new URL(req.url());
    if (url.origin === origine) {
      if (req.method() === 'GET') {
        return donnees[url.pathname] ? route.fulfill({ json: donnees[url.pathname] }) : route.continue();
      }
      // Disques consulte l'état via POST. La requête reste dans Chromium.
      if (req.method() === 'POST' && url.pathname === '/api/v1/host/storage' &&
          req.postDataJSON().command === 'status') return route.fulfill({ json: { available: false } });
    }
    erreurs.push('requête interdite ' + req.method() + ' ' + url.pathname);
    return route.abort();
  });
  await ctx.routeWebSocket('**/*', ws => {
    if (ws.url() !== origine.replace(/^http:/, 'ws:') + '/api/v1/ws') erreurs.push('WebSocket inattendu');
    // Accueil : aucun débit simulé, aucune connexion à un serveur.
  });
}

// Vérifier les conteneurs ET leurs enfants, avant tout clic qui pourrait
// faire défiler automatiquement la barre jusqu'au lien visé.
async function verifierLargeur(elements) {
  const defauts = await elements.evaluateAll(liste => liste.flatMap(el => {
    const r = el.getBoundingClientRect();
    if (r.width && r.height && r.left >= -1 && r.right <= innerWidth + 1 &&
        el.scrollLeft === 0 && el.scrollWidth <= el.clientWidth + 1 && getComputedStyle(el).visibility === 'visible') return [];
    return [[el.getAttribute('href') || el.className, Math.round(r.left), Math.round(r.right), el.scrollWidth, el.clientWidth]];
  }));
  assert.deepEqual(defauts, [], 'hors largeur ou masqué ' + JSON.stringify(defauts.slice(0, 4)));
}

async function verifier(nav, origine, width, theme) {
  const ctx = await nav.newContext({ viewport: { width, height: width === 390 ? 844 : 900 }, locale: 'fr-FR', serviceWorkers: 'block' });
  const erreurs = [], defauts = [];
  let erreursNavigation = 0;
  try {
    await simuler(ctx, origine, erreurs);
    await ctx.addInitScript(t => {
      localStorage.setItem('rtkc.lang', 'fr');
      localStorage.setItem('rtkc.theme', t);
      localStorage.setItem('rtkc.animations', 'off');
    }, theme);
    const p = await ctx.newPage();
    p.setDefaultTimeout(5000);
    p.on('pageerror', e => erreurs.push(p.url() + ' ' + e.message));
    const app = p.locator('[data-lang="fr"]:not([hidden]) > .app');
    for (const nom of pages) {
      await p.goto(origine + '/vigie/' + nom + (nom === 'base.html' ? '#ESSAI' : ''));
      try {
        await app.locator('.tabs').waitFor();
        await app.locator('main').waitFor();
        await p.evaluate(() => document.fonts.ready);
        assert.equal(await app.evaluate(e => e.classList.contains('light')), theme === 'light');
        const barre = app.locator('.bar').first();
        assert.equal(await barre.getByRole('button', { name: 'Affichage', exact: true }).count(), 1, 'nom accessible du bouton Affichage');
        const taille = await barre.evaluate(e => e.getBoundingClientRect().height);
        assert(taille <= 105, 'nom du Hub comprimé, barre de ' + taille + ' px');
        await verifierLargeur(barre.locator('button, [data-lu]'));
        assert.equal(await app.locator('.tabs a').count(), 7, 'sept rubriques');
        if (nom !== 'compte.html') assert(await app.locator('.subs a').count(), 'sous-rubriques');
        await verifierLargeur(app.locator('.tabs, .tabs a, .tabs button.fonctions, .subs, .subs a'));
      } catch (e) {
        erreursNavigation++;
        defauts.push(nom + ' navigation ' + e.message.split('\n')[0]);
        continue;
      }
      try {
        const bouton = app.locator('.tabs button.fonctions');
        assert.equal(await bouton.count(), 1, 'bouton Index');
        await bouton.click();
        const index = p.locator('dialog.index-fonctions[open]');
        await index.locator('a[href="accueil.html"]').waitFor();
        await verifierLargeur(p.locator('dialog.index-fonctions[open], dialog.index-fonctions[open] a[href]'));
      } catch (e) {
        defauts.push(nom + ' index ' + e.message.split('\n')[0]);
      }
    }
  } finally { await ctx.close(); }
  console.log(width + ' px ' + theme + ' · défaut de navigation hors index sur ' + erreursNavigation + '/' + pages.length +
    ' pages · ' + defauts.length + ' en défaut au total');
  assert.deepEqual(erreurs, [], 'erreurs de page ou de réseau ' + erreurs.join(', '));
  assert.deepEqual(defauts, []);
}

(async () => {
  assert(pages.length >= 38, 'les 38 pages du back-office doivent rester disponibles');
  assert(fs.existsSync(path.join(gen, 'pages.js')), 'construire pages.js avec vigie.mk');
  const srv = await faux.demarrer(dir, gen);
  let nav;
  try {
    nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
    for (const width of [390, 1440]) for (const theme of ['light', 'dark']) await verifier(nav, srv.url, width, theme);
  } finally {
    if (nav) await nav.close();
    await srv.fermer();
  }
})().catch(e => { console.error(e); process.exitCode = 1; });
