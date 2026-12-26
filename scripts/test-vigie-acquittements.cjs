#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async function ({ page, bloc, api, ouvrir }) {
  const erreurs = [];
  let essais = 0;
  await page.addInitScript(() => {
    localStorage.setItem('rtkc.lang', new URLSearchParams(location.search).get('lg') || 'fr');
  });
  async function cas(nom, verifier) {
    essais++;
    try { await verifier(); }
    catch (e) { erreurs.push(nom + ' — ' + e.message); }
  }
  async function voir(nom, lg) {
    await ouvrir(nom + '.html?lg=' + lg);
    assert.equal(await page.locator('html').getAttribute('lang'), lg);
  }
  async function etat(attendu) {
    const bilan = bloc.locator('main .bilan-page');
    await bilan.waitFor();
    assert.ok((await bilan.innerText()).trim());
    assert.equal(await bilan.getAttribute('data-etat') || '', attendu);
  }

  let alertes = [], envois = [];
  api['/api/v1/alerts'] = (r, url) => r.fulfill({ json: url.searchParams.get('open') === 'true' ? alertes : [] });
  api['/api/v1/alert-deliveries'] = [];
  api['/api/v1/agent/proposals'] = { proposals: [] };
  api['/api/v1/alert-thresholds'] = { items: [] };
  api['/api/v1/alert-escalation'] = { enabled: true, delay_min: 15, min_delay_min: 1, max_delay_min: 60 };

  // Seul le faux Hub reçoit les clics. Garder même les tentatives déjà acquittées.
  await page.route(/\/api\/v1\/alerts\/\d+\/ack$/, async r => {
    const url = new URL(r.request().url());
    if (url.origin !== new URL(page.url()).origin || r.request().method() !== 'POST') return r.fallback();
    const id = Number(url.pathname.split('/')[4]);
    envois.push(id);
    const a = alertes.find(x => x.id === id);
    if (!a) return r.fulfill({ status: 404, json: {} });
    const ok = !a.acked_at;
    a.acked_at = new Date().toISOString();
    a.acked_by = 'test';
    await r.fulfill({ json: { ok } });
  });

  async function acquitter(lg) {
    envois = [];
    alertes = Array.from({ length: 12 }, (_, i) => ({
      id: i + 1, mountpoint: 'B' + (i + 1), key: 'test:B' + (i + 1) + '.',
      level: 'warning', message: [5, 7, 9].includes(i + 1) ? 'sud' : 'nord'
    }));
    await voir('alertes', lg);
    const lignes = bloc.locator('.al-ligne');
    await lignes.nth(11).waitFor();
    const attendus = [];
    async function clic(id) {
      const ligne = lignes.filter({ hasText: 'test:B' + id + '.' });
      await ligne.locator('button').click();
      await ligne.waitFor({ state: 'detached' });
      attendus.push(id);
      assert.deepEqual(envois, attendus, 'un seul envoi pour B' + id + ' et aucune autre alerte');
    }
    await clic(1);
    const filtre = bloc.locator('#al-q');
    await filtre.fill('sud');
    assert.equal(await lignes.count(), 3);
    await clic(5);
    assert.equal(await filtre.inputValue(), 'sud');
    assert.equal(await lignes.count(), 2);
    await clic(7);
    assert.equal(await lignes.count(), 1);
    assert.match(await lignes.innerText(), /test:B9\./);
  }

  for (const lg of ['fr', 'en']) for (const width of [390, 1440]) {
    const vue = lg + ' ' + width + ' px · ';
    await page.setViewportSize({ width, height: 900 });
    await cas(vue + 'acquittements successifs après saisie', () => acquitter(lg));
    await cas(vue + 'compte des alertes vide', async () => {
      alertes = [];
      await voir('alertes', lg);
      await etat('');
    });
    await cas(vue + 'propositions en attente', async () => {
      await voir('agents', lg);
      await etat('');
    });
    await cas(vue + 'escalade activée', async () => {
      await voir('alertes-seuils', lg);
      await etat('');
      assert.equal(await bloc.locator('#as-inter').getAttribute('aria-checked'), 'true');
    });
  }
  assert.equal(erreurs.length, 0, erreurs.join('\n'));
  console.log(essais + ' scénarios vérifiés.');
}).catch(e => { console.error(e); process.exitCode = 1; });
