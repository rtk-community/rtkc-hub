// SPDX-License-Identifier: AGPL-3.0-or-later
// Une panne après une lecture réussie ne doit décaler aucune action de la page.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  await page.routeWebSocket('**/*', () => {});
  await page.addInitScript(() => {
    window.exportsTest = [];
    document.addEventListener('click', e => {
      if (e.target.matches('a[download]')) {
        e.preventDefault();
        window.exportsTest.push(e.target.download);
      }
    }, true);
  });
  const base = api['/api/v1/bases'].items[0];
  api['/api/v1/bases/TEST'] = base;
  api['/api/v1/bases-extras'] = { items: [] };
  api['/api/v1/monitoring'] = [base];
  const cle = '/api/v1/overview', normal = api[cle];
  const bilans = () => lectures.filter(p => p.startsWith(cle)).length;
  for (const width of [390, 1440]) {
    await page.setViewportSize({ width, height: 880 });
    for (const nom of ['bases.html', 'base.html#TEST', 'signal.html', 'bases-moderation.html', 'demo']) {
      base.demo = nom === 'demo';
      await ouvrir(base.demo ? 'base.html#TEST' : nom);
      await bloc.locator('main > :first-child').waitFor();
      api[cle] = r => r.fulfill({ status: 503, body: 'Indisponible' });
      await page.evaluate(() => Vigie.rafraichir());
      const bouton = bloc.locator('.offbar button');
      await bouton.waitFor();
      assert(await bouton.isEnabled(), nom + ' : Réessayer actif');
      const n = bilans();
      api[cle] = normal;
      await bouton.click();
      assert.deepEqual(await page.evaluate(() => window.exportsTest), [], nom + ' : Réessayer sans export');
      await bouton.waitFor({ state: 'detached', timeout: 1800 });
      assert.equal(bilans(), n + 1, nom + ' : une seule nouvelle lecture');
      assert.equal(await bloc.locator('dialog[open]').count(), 0, 'aucune boîte ouverte');
      if (nom === 'bases.html') {
        await bloc.getByRole('button', { name: /Exporter/ }).click();
        assert.deepEqual(await page.evaluate(() => window.exportsTest), ['bases.csv']);
        await bloc.getByRole('button', { name: /Relier une base/ }).click();
        await bloc.locator('dialog[open], [role="dialog"]:visible').first().waitFor();
      }
      console.log('ok', width, nom, 'Réessayer');
    }
  }
}).catch(e => { console.error(e); process.exitCode = 1; });
