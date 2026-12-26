// SPDX-License-Identifier: AGPL-3.0-or-later
// Une activation est un réglage. Seul l'état effectivement observé renseigne sur la santé du service.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
essai(async ({ page, bloc, api, ouvrir }) => {
  const erreurs = [];
  let nombre = 0;
  api['/api/v1/caster/status'] = { up: true };
  api['/api/v1/caster/settings'] = { settings: [] };
  api['/api/v1/public-status/settings'] = { enabled: true };
  api['/api/v1/vbs'] = { enabled: true };
  api['/api/v1/vbs/settings'] = { enabled: true };
  api['/api/v1/demo/vbs'] = { active: true, demo: true, status: {}, coverage: { tiles: [] } };
  await page.addInitScript(() => localStorage.setItem('rtkc.lang', new URLSearchParams(location.search).get('lg')));
  for (const lg of ['fr', 'en']) for (const width of [390, 1440]) {
    await page.setViewportSize({ width, height: 900 });
    async function neutre(zone, texte, nom) {
      nombre++;
      const marque = zone.getByText(texte, { exact: true }).locator('span[aria-hidden]');
      await marque.waitFor({ state: 'attached' });
      if (!(await marque.getAttribute('style')).includes('var(--mut)')) erreurs.push(lg + ' ' + width + ' ' + nom);
    }
    api['/api/v1/demo/settings'] = { active: false };
    await ouvrir('caster.html?lg=' + lg + '#acces');
    assert.equal(await bloc.locator('.bilan-page').getAttribute('data-etat'), 'ok');
    await neutre(bloc.locator('fieldset'), lg === 'fr' ? 'publiée' : 'published', 'publication');
    await ouvrir('vbs.html?lg=' + lg);
    await neutre(bloc.locator('[data-vbs="interrupteur"]'), lg === 'fr' ? 'Allumé (réglage)' : 'On (setting)', 'réglage VBS');
    api['/api/v1/demo/settings'] = { active: true };
    await ouvrir('vbs.html?lg=' + lg);
    for (const cle of ['interrupteur', 'fictif', 'etat']) {
      const repere = bloc.locator('section[data-vbs="' + cle + '"]');
      await neutre(repere, lg === 'fr' ? 'Allumé (fictif)' : 'On (made-up)', 'VBS fictif ' + cle);
    }
  }
  console.log(nombre, 'contrôles de neutralité,', erreurs.length, 'échecs');
  assert.deepEqual(erreurs, []);
}).catch(e => { console.error(e); process.exitCode = 1; });
