#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-sauvegarde.cjs vigie build/gen/vigie
// L’agent et les réponses HTTP sont simulés. Aucune sauvegarde de la machine.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const dir = path.resolve(process.argv[2] || 'c/rtkc-hub/vigie');
const essai = require(path.resolve(dir, '../../../scripts/vigie-ergonomie.cjs'));

essai(async function ({ page, bloc, api, ouvrir, erreurs }) {
  const route = '/api/v1/host/backups', id = 'a'.repeat(32), suivant = 'b'.repeat(32);
  const tranche = 2 * 1024 * 1024, ancre = '20261118-0315';
  const date = '2026-11-18T03:15:00Z', metadata = { date, version: 'v1.7.3', bases: 17, comptes: 23 };
  const apres = seconds => Math.floor(Date.now() / 1000) + seconds;
  const archive = (action, opts = {}) => ({ action, state: 'done', step: 'ready', percent: 100,
    expires: apres(600), id, metadata, ...opts });
  const initial = () => ({
    free: 8e9, needed: 2e9, available: true, max: 9663676416, task: null,
    nightly: [{ id: ancre, date, size: 2e6 }, { id: '20261117-0300', date: '2026-11-17T03:00:00Z', size: 1e6 }]
  });
  const main = bloc.locator('main'), barre = main.locator('[role="progressbar"]');
  const message = main.locator('[role="alert"]');
  const copie = main.locator('.sauvegarde .p.c6 button');
  const lignes = main.locator('.sauv-nuits li'), fichier = main.locator('#sauv-fichier');
  const lien = main.locator('a[download]'), valider = main.locator('.sauv-suivi button');
  let etat, envois, segments, lectures, unePanne, refus;
  let nombre = 0;
  const echecs = [];
  async function cas(nom, action) {
    nombre++;
    etat = initial(); envois = []; segments = []; lectures = 0; unePanne = false; refus = 0;
    api['/api/v1/me'].role = 'admin';
    try { await action(); }
    catch (e) { echecs.push(nom + ' — ' + e.message); }
  }
  await page.addInitScript(() => {
    localStorage.setItem('rtkc.lang', new URLSearchParams(location.search).get('lg') || 'fr');
  });
  await page.route('**/api/v1/host/backups**', async r => {
    const req = r.request(), url = new URL(req.url());
    if (url.origin !== new URL(page.url()).origin) return r.fallback();
    if (req.method() === 'GET' && url.pathname === route) {
      lectures++;
      if (unePanne) { unePanne = false; return r.fulfill({ status: 502, body: '' }); }
      return r.fulfill({ json: etat });
    }
    if (req.method() === 'POST' && url.pathname === route) {
      const obj = req.postDataJSON();
      envois.push(obj);
      if (refus) return r.fulfill({ status: refus, json: { code: 'test' } });
      if (obj.action === 'restore') etat.task = archive('restore', { id: suivant, step: 'restart', metadata: null, expires: 0 });
      else if (obj.action !== 'upload') etat.task = archive(obj.action);
      return r.fulfill({ status: 202, json: { id: obj.action === 'restore' ? suivant : id } });
    }
    if (req.method() === 'POST' && url.pathname === route + '/' + id) {
      const offset = Number(url.searchParams.get('offset')), headers = req.headers();
      const octets = req.postDataBuffer()?.length || Number(headers['content-length']);
      segments.push([offset, octets, headers['content-type']]);
      if (offset + octets === envois.at(-1).size) etat.task = archive('preview');
      return r.fulfill({ json: { id } });
    }
    erreurs.push(req.method() + ' ' + url.pathname);
    return r.abort();
  });
  async function ouvrirPage(lg, nom = 'sauvegarde') {
    await ouvrir(nom + '.html?lg=' + lg);
    assert.equal(await page.locator('html').getAttribute('lang'), lg);
    if (nom === 'sauvegarde' && api['/api/v1/me'].role === 'admin') await fichier.waitFor({ state: 'attached' });
  }
  async function largeur() {
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth + 1), true,
      'aucun débordement horizontal');
  }
  for (const lg of ['fr','en']) for (const width of [390,1440]) {
    const vue = lg + ' ' + width + ' px · ', fr = lg === 'fr';
    await page.setViewportSize({ width, height: 900 });
    await cas(vue + 'navigation et espace', async () => {
      await ouvrirPage(lg);
      await bloc.locator('nav a[href="mises-a-jour.html"] + a[href="sauvegarde.html"][aria-current="page"]').waitFor();
      assert.equal(await copie.innerText(), fr ? 'Sauvegarder maintenant' : 'Back up now');
      assert.match(await main.innerText(), fr ? /mots de passe et les clés du hub/ : /passwords and keys/);
      assert.match(await main.innerText(), fr ? /3 Mo/ : /3 MB/);
      assert.equal(await lignes.count(), 2);
      assert.match(await lignes.first().innerText(), /2026/);
      await largeur();
    });
    await cas(vue + 'place insuffisante', async () => {
      etat.free = 1e9;
      await ouvrirPage(lg);
      assert.ok(await copie.isDisabled());
      assert.ok(await fichier.isDisabled());
      assert.match(await message.innerText(), fr ? /1 Go.*2 Go/ : /1 GB.*2 GB/);
      assert.equal(envois.length, 0);
    });
    await cas(vue + 'volume PostgreSQL insuffisant à la restauration', async () => {
      etat.task = archive('preview', { free: 1e9, needed: 4e9 });
      await ouvrirPage(lg);
      assert.ok(await valider.isDisabled());
      assert.match(await message.innerText(), fr ? /1 Go.*4 Go/ : /1 GB.*4 GB/);
      assert.equal(envois.length, 0);
    });
    await cas(vue + 'agent absent', async () => {
      etat.available = false;
      await ouvrirPage(lg);
      assert.match(await main.innerText(), fr ? /agent de la machine est indisponible/ : /agent is unavailable/);
      assert.ok(await copie.isDisabled());
      assert.ok(await lignes.first().locator('button').first().isDisabled());
    });
    await cas(vue + 'sauvegarde immédiate', async () => {
      await ouvrirPage(lg);
      await copie.click();
      await lien.waitFor();
      assert.deepEqual(envois, [{ action: 'backup' }]);
      assert.equal(await lien.getAttribute('href'), route + '/' + id);
      assert.equal(await barre.getAttribute('aria-valuenow'), '100');
      await largeur();
    });
    await cas(vue + 'téléchargement de nuit', async () => {
      await ouvrirPage(lg);
      await lignes.first().locator('button').first().click();
      await lien.waitFor();
      assert.deepEqual(envois, [{ action: 'download', source: ancre }]);
      assert.equal(await lien.getAttribute('href'), route + '/' + id);
      assert.equal(await valider.count(), 0);
    });
    await cas(vue + 'aperçu, annulation et restauration', async () => {
      await ouvrirPage(lg);
      await lignes.first().locator('button').last().click();
      await valider.waitFor();
      const detail = await main.locator('.sauv-contenu').innerText();
      for (const texte of ['2026','v1.7.3','17','23']) assert.ok(detail.includes(texte), texte);
      await largeur();
      const dialog = page.getByRole('dialog');
      await valider.click();
      await dialog.locator('.pied button').first().click();
      await dialog.waitFor({ state: 'detached' });
      assert.deepEqual(envois, [{ action: 'preview', source: ancre }]);
      await valider.click();
      await dialog.locator('.pied button').last().click();
      await main.getByText(fr ? 'Restauration terminée.' : 'Restore complete.', { exact: true }).waitFor();
      assert.deepEqual(envois.at(-1), { action: 'restore', source: id, confirm: true });
      assert.equal(envois.length, 2);
    });
    await cas(vue + 'chargement et découpe', async () => {
      await ouvrirPage(lg);
      const size = tranche + 103;
      await fichier.setInputFiles({ name: 'hub.tar.gz', mimeType: 'application/gzip', buffer: Buffer.alloc(size, 65) });
      await valider.waitFor();
      assert.deepEqual(envois, [{ action: 'upload', size }]);
      assert.deepEqual(segments, [[0, tranche, 'application/octet-stream'], [tranche, 103, 'application/octet-stream']]);
      assert.equal(await lien.count(), 0);
    });
    await cas(vue + 'refus avant envoi', async () => {
      etat.max = 32;
      await ouvrirPage(lg);
      await fichier.setInputFiles({ name: 'hub.tar.gz', mimeType: 'application/gzip', buffer: Buffer.alloc(33) });
      assert.match(await message.innerText(), fr ? /trop volumineux/ : /too large/);
      assert.deepEqual(envois, []);
    });
    await cas(vue + 'expiration', async () => {
      etat.task = archive('backup', { expires: apres(-1) });
      await ouvrirPage(lg);
      assert.equal(await lien.count(), 0);
      assert.match(await main.innerText(), fr ? /expiré/ : /expired/);
    });
    for (const [error, texte] of [['invalid', fr ? /endommagé/ : /damaged/],
      ['incomplete',fr ? /incomplète/ : /incomplete/], ['newer',fr ? /plus récente/ : /newer version/]]) {
      await cas(vue + error, async () => {
        etat.task = archive('preview', { state: 'failed', step: 'check', error, metadata: null, percent: 73 });
        await ouvrirPage(lg);
        assert.match(await message.innerText(), texte);
        assert.equal(await valider.count(), 0);
        assert.equal(await barre.getAttribute('aria-valuenow'), '73');
      });
    }
    await cas(vue + 'conflit de demande', async () => {
      refus = 409;
      await ouvrirPage(lg);
      await copie.click();
      assert.match(await message.innerText(), fr ? /déjà en cours/ : /in progress/);
      assert.equal(envois.length, 1);
    });
    for (const role of ['owner','operator','viewer']) {
      await cas(vue + role, async () => {
        api['/api/v1/me'].role = role;
        await ouvrirPage(lg);
        await main.getByText(fr ? /réservée à l’administrateur/ : /administrators only/).waitFor();
        assert.equal(await bloc.locator('a[href="sauvegarde.html"]').count(), 0);
        assert.equal(await main.locator('button,input').count(), 0);
        assert.equal(lectures, 0);
      });
    }
  }
  await cas('réserver aussi la place de la copie de travail', async () => {
    etat.needed = 1024;
    etat.free = 1200;
    await ouvrirPage('fr');
    await fichier.setInputFiles({ name: 'hub.tar.gz', mimeType: 'application/gzip', buffer: Buffer.alloc(100) });
    assert.match(await message.innerText(), /Place insuffisante/);
    assert.deepEqual(envois, []);
  });
  await cas('préparation par un autre administrateur', async () => {
    etat.task = archive('preview', { actor: 2 });
    await ouvrirPage('fr');
    assert.match(await main.innerText(), /autre administrateur/);
    assert.equal(await valider.count(), 0);
  });
  await cas('métadonnées partielles', async () => {
    etat.task = archive('preview', { metadata: { version: 'v1.7.3', date } });
    await ouvrirPage('fr');
    assert.match(await message.innerText(), /incomplète/);
    assert.equal(await valider.count(), 0);
  });
  await cas('rechargement et coupure pendant le redémarrage', async () => {
    etat.task = archive('restore', { state: 'running', step: 'restart', percent: 85, metadata: null });
    await ouvrirPage('fr');
    assert.equal(await barre.getAttribute('aria-valuenow'), '85');
    await page.reload();
    await barre.waitFor();
    assert.equal(await barre.getAttribute('aria-valuenow'), '85');
    unePanne = true;
    await main.getByText(/Le hub redémarre/).waitFor();
    etat.task = archive('restore', { expires: 0 });
    await main.getByText('Restauration terminée.', { exact: true }).waitFor();
    assert.deepEqual(envois, []);
  });
  api['/api/v1/host'] = { agent_configured: true, last: { at: new Date().toISOString(), data: {} },
    state: { inventory: { backup: { configured: true, ok: false } } } };
  for (const nom of ['serveur','accueil']) {
    await cas('liens depuis ' + nom, async () => {
      await ouvrirPage('fr', nom);
      const liens = main.locator('a[href="sauvegarde.html"]');
      await liens.first().waitFor();
      if (nom === 'serveur') {
        await main.locator('.aut a[href="sauvegarde.html"]').waitFor();
        assert.doesNotMatch(await main.innerText(), /systemctl start rtkc-hub-backup/);
      }
      api['/api/v1/me'].role = 'viewer';
      await ouvrirPage('en', nom);
      assert.equal(await liens.count(), 0);
    });
  }
  assert.equal(echecs.length, 0, echecs.join('\n'));
  console.log(nombre + ' scénarios de sauvegarde et restauration vérifiés.');
}).catch(e => { console.error(e); process.exitCode = 1; });
