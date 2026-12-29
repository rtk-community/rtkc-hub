// SPDX-License-Identifier: AGPL-3.0-or-later
// Vrais fichiers Vigie, données éphémères. Aucune écriture ni sortie du faux Hub.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const faux = require('./vigie-bases-faux-hub.cjs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }

module.exports = async function essai(verifier, options = {}) {
  const dir = path.resolve(process.argv[2] || 'c/rtkc-hub/vigie');
  const gen = path.resolve(process.argv[3] || 'c/rtkc-hub/build/gen/vigie');
  const srv = await faux.demarrer(dir, gen, options);
  let nav;
  try {
    nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME } : {});
    const api = {
      '/api/v1/me': { id: 1, username: 'test', role: 'admin', auth: 'session' },
      '/api/v1/branding/name': { name: 'Essai' }, '/api/v1/branding': { tagline: '' },
      '/api/v1/demo/settings': { enabled: false },
      '/api/v1/overview': { bases: {}, alerts_open: {}, alerts_unacked: {} },
      '/api/v1/bases': { items: [{ mountpoint: 'TEST', state: 'active' }] },
      '/api/v1/rovers': { items: [] }, '/api/v1/bases-live': { items: [] },
      '/api/v1/transforms': [{ id: 1, name: 'Essai', source_mount: 'TEST', target_mount: 'COPIE', rules: {}, enabled: true }]
    };
    const erreurs = [], lectures = [];
    const ctx = await nav.newContext({ locale: 'fr-FR', viewport: { width: 1280, height: 900 }, serviceWorkers: 'block' });
    await ctx.route('**/*', async r => {
      const req = r.request(), url = new URL(req.url()), p = url.pathname;
      if (url.origin !== srv.url || req.method() !== 'GET') {
        erreurs.push(req.method() + ' ' + p);
        return r.abort();
      }
      if (p.startsWith('/vigie/') || p === '/geo/monde.json') return r.continue();
      lectures.push(p + url.search);
      const f = api[p];
      if (typeof f === 'function') return f(r, url);
      return r.fulfill(f === undefined ? { status: 404, json: {} } : { json: f });
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(6000);
    page.on('pageerror', e => erreurs.push(e.message));
    const bloc = page.locator('[data-lang]:not([hidden])');
    const ouvrir = async nom => {
      await page.goto(srv.url + '/vigie/' + nom);
      await bloc.locator('main').waitFor();
    };
    await verifier({ page, ouvrir, api, bloc, lectures, dir, gen, erreurs });
    assert.deepEqual(erreurs, [], 'aucune erreur de script, écriture ou sortie du simulateur');
  } finally {
    if (nav) await nav.close();
    await srv.fermer();
  }
};
