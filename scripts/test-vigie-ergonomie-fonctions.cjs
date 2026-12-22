// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  const bouton = bloc.locator('.tabs button.fonctions');
  const menu = page.locator('dialog.index-fonctions[open]');
  const chercher = menu.getByRole('searchbox');
  const lien = href => menu.locator('a[href="' + href + '"]');
  async function index() {
    await bouton.click();
    await menu.waitFor();
    assert(await page.evaluate(() => Vigie.occupe()), 'une relecture ne peut pas effacer le dialogue');
    assert(await chercher.evaluate(e => e === document.activeElement));
  }
  await ouvrir('transformations.html');
  assert.equal(await bouton.count(), 1, 'bouton Fonctions');
  const nb = lectures.length;
  await index();
  const attendues = await page.evaluate(() => VIGIE_PAGES.filter(x => !['connexion.html', 'invitation.html', 'base.html'].includes(x)));
  const pages = await menu.locator('a').evaluateAll(as => as.map(a => a.getAttribute('href')));
  for (const nom of attendues) assert(pages.includes(nom), nom);
  for (const href of ['ginan.html#ppp-bases', 'ginan.html#ppp-voisines', 'ginan.html#ssr-combinaison',
    'vbs.html#couverture', 'vbs.html#zones', 'vbs.html#decision', 'vbs-plus.html#vbsp-events', 'ssr.html#ssr-form',
    'transformations.html#tr-json', 'caster.html#sourcetable']) assert(pages.includes(href), href);
  assert.equal(new Set(pages).size, pages.length, 'aucune destination répétée');
  await chercher.fill('reseau rtcM');
  assert(await lien('transformations.html').isVisible());
  assert(!await lien('accueil.html').isVisible());
  await chercher.fill('TEST-A_1');
  for (const partie of ['qualite', 'acces', 'historique', 'maj', 'recepteurs']) {
    assert(await lien('base.html#TEST-A_1/' + partie).isVisible());
  }
  await chercher.fill('123');
  assert(await lien('rovers.html#123').isVisible());
  await chercher.fill('../x?<b>');
  assert.equal(await menu.locator('a[href^="base.html#"]').count(), 0);
  assert.equal(lectures.length, nb, 'recherche locale');
  await page.keyboard.press('Escape');
  assert(await bouton.evaluate(e => e === document.activeElement));
  await index();
  await lien('transformations.html#tr-json').click();
  await bloc.locator('details[open] #tr-json').waitFor();
  await index();
  await lien('caster.html#limites').click();
  await bloc.locator('main nav a[aria-current=page]').filter({ hasText: 'Limites' }).waitFor();
  await index();
  await lien('caster.html#journal').click();
  await bloc.locator('main nav a[aria-current=page]').filter({ hasText: 'Journal' }).waitFor();
  api['/api/v1/rover-accounts'] = { items: [] };
  api['/api/v1/benches'] = [];
  api['/api/v1/ssr'] = { sources: [], settings: {}, status: {} };
  api['/api/v1/ppp'] = { bases: [] };
  await index();
  await lien('rovers-comptes.html#nouveau').click();
  await page.getByRole('dialog').filter({ hasText: /Nouveau compte NTRIP/ }).waitFor();
  await page.keyboard.press('Escape');
  await index();
  await lien('bases.html#relier').click();
  await page.locator('[data-creer]').waitFor();
  await page.keyboard.press('Escape');
  await index();
  await lien('transformations.html#nouvelle').click();
  await bloc.locator('#f443187:focus').waitFor();
  await index();
  await lien('ginan.html#pride').click();
  await bloc.locator('#pride:focus').waitFor();
  await index();
  await lien('ginan.html#ppp-bases').click();
  await bloc.locator('#ppp-bases:focus').waitFor();
  api['/api/v1/vbs'] = { enabled: true };
  api['/api/v1/vbs/zones/settings'] = { enabled: false, zones: [], limits: { zones_max: 3 } };
  await index();
  await lien('vbs.html#zones').click();
  await bloc.locator('section[data-vbs="zones"]:focus').waitFor();
  console.log('ok    ' + attendues.length + ' pages fixes et fiche de base, raccourcis, clavier, filtres');
  for (const role of ['operator', 'viewer', 'owner']) {
    api['/api/v1/me'].role = role;
    await ouvrir('bases.html');
    await index();
    assert.equal(await lien('vbs-plus.html').count(), Number(role === 'operator'));
    assert.equal(await lien('rovers-comptes.html#nouveau').count(), 0);
    assert.equal(await lien('bases.html#relier').count(), Number(role === 'operator'));
    assert.equal(await lien('ssr.html#ssr-form').count(), Number(role === 'operator'));
    if (role === 'owner') {
      const droits = ['accueil.html', 'bases.html', 'signal.html', 'alertes.html', 'comptes.html', 'compte.html'];
      assert.deepEqual((await menu.locator('a').evaluateAll(as => as.map(a => a.getAttribute('href')))).sort(), droits.sort());
      await chercher.fill('893');
      assert.equal(await menu.locator('a[href^="rovers"], a[href^="acces-stations"]').count(), 0);
    }
    await page.keyboard.press('Escape');
  }
  await page.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
  await ouvrir('bases.html');
  await index();
  assert.equal(await bouton.innerText(), 'Functions');
  assert.equal(await lien('compte.html').innerText(), 'My account');
  console.log('ok    anglais et droits des quatre profils');
}).catch(e => { console.error(e); process.exitCode = 1; });
