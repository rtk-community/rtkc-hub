// SPDX-License-Identifier: AGPL-3.0-or-later
// Fichiers réels de Vigie et données synthétiques, sur la boucle locale.
// Les scripts, feuilles de style et polices ont la même durée de cache que sur le hub.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const assert = require('node:assert/strict');
const statique = require('./hub-statique.cjs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }

const hub = path.resolve(__dirname, '../c/rtkc-hub');
const vigie = path.join(hub, 'vigie');
const types = { '.js': 'text/javascript', '.css': 'text/css', '.html': 'text/html', '.ttf': 'font/ttf', '.json': 'application/json' };
const commun = {
  me: { id: 1, username: 'essai', role: 'admin', auth: 'session' },
  'branding/name': { name: 'Hub' }, branding: { tagline: '' },
  overview: { bases: { active: 10000 }, alerts_open: {}, alerts_unacked: {} },
  'demo/settings': { active: false }, 'host/release': { banner: null }, 'host/update-progress': { etat: 'aucun' }, 'fond-carte/settings': { enabled: false }
};

async function local(lire, essayer) {
  const erreurs = [], fichiers = new Map(), requetes = [];
  const pages = path.join(hub, 'build/gen/vigie/pages.js');
  assert(fs.existsSync(pages), 'construire pages.js avec vigie.mk');
  const serveur = http.createServer((q, r) => {
    try {
      assert.equal(q.method, 'GET');
      const u = new URL(q.url, 'http://127.0.0.1'), p = u.pathname;
      if (p === '/favicon.ico') { r.writeHead(204); return r.end(); }
      if (p.startsWith('/api/v1/')) {
        requetes.push(u);
        const cle = p.slice('/api/v1/'.length), val = commun[cle] ?? lire(cle, u.searchParams);
        assert(val !== undefined, 'lecture inattendue ' + p);
        r.writeHead(200, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' });
        return r.end(Buffer.isBuffer(val) ? val : JSON.stringify(val));
      }
      const nom = path.basename(p), ext = path.extname(nom);
      let fichier;
      if (p === '/geo/monde.json') fichier = statique('geo', 'monde.json');
      else if (p === '/geo/pays/FRA.json') fichier = statique('geo', 'pays', 'FRA.json');
      else if (/^\/vigie\/polices\/[\w-]+\.ttf$/.test(p)) fichier = path.resolve(__dirname, '../c_port/vigie/polices', nom);
      else if (p === '/vigie/pages.js') fichier = pages;
      else if (p === '/vigie/rovers-carte.js' && process.env.VIGIE_CARTE_JS) fichier = process.env.VIGIE_CARTE_JS;
      else if (/^\/vigie\/[\w-]+\.(js|css|html)$/.test(p)) fichier = path.join(vigie, nom);
      assert(fichier, 'fichier inattendu ' + p);
      if (!fichiers.has(p)) fichiers.set(p, fs.readFileSync(fichier));
      const duree = ext === '.ttf' ? 31536000 : ext === '.json' ? 604800 : 300;
      r.writeHead(200, {
        'Content-Type': types[ext], 'Cache-Control': ext === '.html' ? 'no-cache' : 'public, max-age=' + duree,
        'Content-Security-Policy': "default-src 'self'; style-src 'self' 'unsafe-inline'; object-src 'none'; base-uri 'none'"
      });
      r.end(fichiers.get(p));
    } catch (e) { erreurs.push(e.message); r.writeHead(500); r.end(); }
  });
  const nav = await chromium.launch({ executablePath: process.env.CSP_CHROME,
    args: ['--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1'] });
  try {
    await new Promise((ok, ko) => serveur.once('error', ko).listen(0, '127.0.0.1', ok));
    const url = 'http://127.0.0.1:' + serveur.address().port;
    const ouvrir = async (width, lg) => {
      const page = await nav.newPage({ viewport: { width, height: 900 }, locale: lg === 'fr' ? 'fr-FR' : 'en-GB',
        hasTouch: width === 390, serviceWorkers: 'block' });
      page.setDefaultTimeout(10000);
      page.on('pageerror', e => erreurs.push(e.message));
      page.on('console', m => { if (m.type() === 'error') erreurs.push(m.text()); });
      page.on('request', q => { if (/^https?:/.test(q.url()) && new URL(q.url()).origin !== url) erreurs.push('origine extérieure'); });
      await page.addInitScript(lang => {
        if (location.protocol === 'http:') localStorage.setItem('rtkc.lang', lang);
      }, lg);
      return page;
    };
    await essayer({ ouvrir, url, requetes, version: nav.version() });
    assert.deepEqual(erreurs, []);
  } catch (e) {
    if (erreurs.length) console.error(erreurs);
    throw e;
  } finally {
    await nav.close();
    serveur.closeAllConnections();
    await new Promise(ok => serveur.close(ok));
  }
}
module.exports = local;
