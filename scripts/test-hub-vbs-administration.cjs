// SPDX-License-Identifier: AGPL-3.0-or-later
// Hub C et base temporaire lancés par essai_vbs_administration.py, sans moteur GNSS.
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('node:assert/strict');
const [hub, mode] = process.argv.slice(2);
assert.equal(new URL(hub).hostname, '127.0.0.1');

async function parcourir(browser, nom, largeur, actif, langue = 'fr') {
  const erreurs = [], envois = [];
  const ctx = await browser.newContext({ viewport: { width: largeur, height: 844 } });
  const r = await ctx.request.post(hub + '/api/v1/auth/login', { data: { username: nom, password: process.env.ESSAI_VBS_MDP } });
  assert.equal(r.status(), 200);
  await ctx.route('**/*', req => new URL(req.request().url()).origin === hub ? req.continue() : req.abort());
  await ctx.addInitScript(l => localStorage.setItem('rtkc.lang', l), langue);
  const p = await ctx.newPage();
  p.setDefaultTimeout(5000);
  p.on('pageerror', e => erreurs.push(e.message));
  p.on('request', req => {
    if (req.url().includes('/api/v1/vbs/') && req.method() !== 'GET') {
      envois.push([req.method(), new URL(req.url()).pathname.split('/')[4], req.headers()['x-vigie-vbs']]);
    }
  });
  let accepter = true;
  p.on('dialog', d => accepter ? d.accept() : d.dismiss());
  await p.goto(hub + '/vigie/vbs.html', { waitUntil: 'networkidle' });
  await p.locator('main [data-vbs="allumer"], main .offcard').first().waitFor();
  assert.equal(await p.locator('main [data-va]').count(), actif ? 4 : 0);
  assert.equal(await p.locator('html').getAttribute('lang'), langue);
  const dlg = p.locator('dialog.va');
  const action = id => dlg.locator('[data-action="' + id + '"]');
  async function ouvrir(k) {
    await p.locator('button.fonctions').click();
    await p.locator('dialog.index-fonctions a[href="vbs.html#vbs-' + k + '"]').click();
    await dlg.locator('fieldset > p').filter({ hasText: /Aucune entrée|No entries/ }).waitFor();
    assert.equal(await dlg.getAttribute('data-vue'), k);
    assert(await dlg.evaluate(el => el.scrollWidth <= el.clientWidth + 1));
  }
  async function fermer() {
    await action('fermer').click();
    await dlg.waitFor({ state: 'detached' });
  }
  if (!actif) {
    const reglage = p.waitForResponse(resp => new URL(resp.url()).pathname === '/api/v1/vbs/settings');
    await p.locator('button.fonctions').click();
    assert.equal((await (await reglage).json()).administration, false);
    await p.evaluate(() => new Promise(requestAnimationFrame));
    assert.equal(await p.locator('dialog.index-fonctions a[href*="#vbs-"]').count(), 0);
    await p.keyboard.press('Escape');
  } else {
    await p.goto(hub + '/vigie/accueil.html', { waitUntil: 'networkidle' });
    await ouvrir('bases');
    await fermer();
    await ouvrir('rovers');
    await fermer();
    await ouvrir('coordinates');
    if (nom === 'essai-op') {
      const file = dlg.locator('[type=file]');
      const doc = { sources: { REF3: { x_m: 6378137, y_m: 0, z_m: 0 }, REF4: { x_m: 0, y_m: 0, z_m: 0 } } };
      await file.setInputFiles({ name: 'essai.json', mimeType: 'application/json', buffer: Buffer.from('{}') });
      await dlg.getByText(/sans sources|missing sources/).waitFor();
      assert(await action('importer').isDisabled());
      await file.setInputFiles({ name: 'essai.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(doc)) });
      accepter = false;
      await action('importer').click();
      assert.deepEqual(envois, []);
      accepter = true;
      await action('importer').click();
      await dlg.locator('[role=status]').filter({ hasText: /1.*REF3.*REF4/ }).waitFor();
      assert.match(await dlg.locator('[role=status]').innerText(), /dans le Hub|in the Hub/);
      assert(await dlg.locator('[role=status]').evaluate(el => el.getBoundingClientRect().top >= el.closest('dialog').getBoundingClientRect().top));
      await action('retirer').click();
      await action('retirer').waitFor({ state: 'hidden' });
      await action('regenerer').click();
      await dlg.locator('[role=status]').filter({ hasText: /Fichiers|Files/ }).waitFor();
    } else {
      assert.equal(await action('importer').count() + await action('regenerer').count(), 0);
    }
    await fermer();
    await ouvrir('probes');
    if (nom === 'essai-op') {
      for (const [k,v] of Object.entries({ name: 'essai', lat: '46', lon: '3', alt: '0' })) {
        await dlg.locator('[name=' + k + ']').fill(v);
      }
      await dlg.locator('button[type=submit]').click();
      await action('activer').click();
      await dlg.locator('article').filter({ hasText: /Suspendue|Paused/ }).waitFor();
      await action('supprimer').click();
      await action('supprimer').waitFor({ state: 'hidden' });
      assert.deepEqual(envois, [['PUT','coordinates'],['DELETE','coordinates'],['POST','reload'],
        ['POST','probes'],['PATCH','probes'],['DELETE','probes']].map(x => x.concat('exploitation')));
    } else {
      assert.equal(await dlg.locator('form').count(), 0);
    }
    await fermer();
  }
  if (nom !== 'essai-op') assert.deepEqual(envois, []);
  assert.deepEqual(erreurs, []);
  console.log('ok    VBS', mode, nom, largeur, langue);
  await ctx.close();
}
(async () => {
  const browser = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  try {
    if (mode === '1') {
      for (const langue of ['fr', 'en']) {
        for (const largeur of [390, 1440]) {
          await parcourir(browser, 'essai-lecture', largeur, true, langue);
          await parcourir(browser, 'essai-op', largeur, true, langue);
        }
      }
    } else {
      await parcourir(browser, 'admin', 390, false);
    }
  } finally { await browser.close(); }
})().catch(err => { console.error(err); process.exitCode = 1; });
