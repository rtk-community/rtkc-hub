// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({ page, ouvrir, bloc, api }) => {
  const couleur = el => el.evaluate(e => getComputedStyle(e).backgroundColor);
  const piste = bloc.locator('[data-p=still] .k');
  const bouton = bloc.locator('#tr-msm7');
  for (const clair of [false, true]) for (const bleu of [false, true]) {
    await ouvrir('transformations.html');
    await page.evaluate(([l, b]) => {
      localStorage.setItem('rtkc.theme', l ? 'light' : 'dark');
      localStorage.setItem('rtkc.daltonien', b ? '1' : '0');
      localStorage.setItem('rtkc.animations', 'off');
    }, [clair, bleu]);
    await page.reload();
    await bloc.locator('[data-act=menu]').first().click();
    const actif = clair ? (bleu ? 'rgb(0, 114, 178)' : 'rgb(21, 128, 61)') :
      (bleu ? 'rgb(86, 180, 233)' : 'rgb(74, 222, 128)');
    assert.equal(await couleur(piste), actif, 'palette active du menu Affichage');
    assert.notEqual(await piste.evaluate(e => getComputedStyle(e, '::after').transform), 'none');
    await page.keyboard.press('Escape');
    assert.equal(await bouton.getAttribute('aria-checked'), 'true');
    assert.equal(await couleur(bouton), actif);
    const avant = await bouton.locator('span').first().evaluate(e => e.getBoundingClientRect().left);
    await bouton.press('Space');
    assert.equal(await bouton.getAttribute('aria-checked'), 'false');
    assert.notEqual(await couleur(bouton), actif);
    assert(await bouton.locator('span').first().evaluate(e => e.getBoundingClientRect().left) < avant);
    await bouton.press('Enter');
    assert.equal(await couleur(bouton), actif);
    console.log('ok    interrupteurs', clair ? 'clair' : 'sombre', bleu ? 'bleu' : 'vert');
  }
  for (const [nom, chemin, selecteur] of [
    ['bases', 'base-rules', '#bm-regle'], ['rovers', 'controls', '#md-regle']
  ]) {
    for (const valeur of [{}, r => r.fulfill({ status: 500, json: {} })]) {
      api['/api/v1/moderation/' + chemin] = valeur;
      await ouvrir(nom + '-moderation.html');
      assert(await bloc.locator('[data-regle-inconnue]').count() > 0, 'règle illisible signalée ' + nom);
      assert.equal(await bloc.locator(selecteur).count(), 0, 'aucune modification sans règle lisible');
    }
  }
  api['/api/v1/moderation/base-rules'] = { rules: [{ code: 'altitude', enabled: false }] };
  await ouvrir('bases-moderation.html');
  const regle = bloc.getByRole('switch', { name: /^Altitude/ });
  assert.equal(await bloc.getByRole('switch').count(), 1);
  assert.equal(await regle.getAttribute('aria-checked'), 'false');
  assert(await bloc.locator('[data-regle-inconnue]').count() > 0);
  await regle.press('Enter');
  await page.getByRole('dialog').filter({ hasText: /Rallumer/ }).waitFor();
  await page.keyboard.press('Escape');
  assert.equal(await page.getByRole('dialog').count(), 0);
  api['/api/v1/moderation/controls'] = { controls: [{ code: 'reconnexions', enabled: false }] };
  await ouvrir('rovers-moderation.html');
  await bloc.getByRole('switch', { name: /^Reconnexions en boucle/ }).press('Space');
  await page.getByRole('dialog').filter({ hasText: /Rallumer la règle « Reconnexions en boucle »/ }).waitFor();
  await page.keyboard.press('Escape');
  assert.equal(await page.getByRole('dialog').count(), 0);
  api['/api/v1/me'].role = 'viewer';
  await ouvrir('bases-moderation.html');
  assert.equal(await bloc.getByRole('switch').count(), 0);
  assert.equal(await bloc.locator('span[role=img][aria-label^=Altitude][aria-label$="coupé"]').count(), 1);
  console.log('ok    états illisibles ou partiels, confirmation au clavier et accès en lecture seule');
}).catch(e => { console.error(e); process.exitCode = 1; });
