// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({ page, bloc, api, ouvrir }) => {
  api['/api/v1/pairing'] = { requests: [] };
  api['/api/v1/pairing/auto'] = { policy: { enabled: false } };
  api['/api/v1/station-invitations'] = { invitations: [] };
  api['/api/v1/me'].decipede = { creation: true };
  api['/api/v1/decipede/network'] = { configured: false };
  api['/api/v1/decipede/seen'] = [];
  await page.addInitScript(() => localStorage.setItem('rtkc.lang', new URL(location.href).searchParams.get('lang')));
  const erreurs = [];
  for (const langue of ['fr', 'en']) for (const width of [390, 1440]) {
    await page.setViewportSize({ width, height: 900 });
    for (const nom of ['appairages', 'decipede']) {
      await ouvrir(nom + '.html?lang=' + langue);
      const principal = bloc.locator('main');
      const style = svg => {
        const cadre = getComputedStyle(svg.parentElement);
        return [cadre.color, cadre.backgroundColor, svg.getBoundingClientRect().width];
      };
      const icones = principal.locator('.p > div:has(>h3) > span:first-child > svg');
      await icones.first().waitFor();
      const n = await icones.count(), teintes = [];
      assert.ok(n >= (nom === 'appairages' ? 1 : 2));
      for (let i = 0; i < n; i++) teintes.push(await icones.nth(i).evaluate(style));
      // Appairages : la carte vide et une carte remplie, le modèle, sont dans deux onglets de la page.
      if (nom === 'appairages') await principal.locator('nav a[href="#auto"]').click();
      const modele = await principal.locator('.p > div:has(>h2) > span:first-child > svg').first().evaluate(style);
      teintes.forEach((teinte, i) => {
        if (!teinte.every((v, k) => v === modele[k])) erreurs.push([nom, langue, width, i]);
      });
    }
  }
  assert.deepEqual(erreurs, [], 'les cartes vides gardent les icônes de la rubrique');
  console.log('Icônes des cartes vides, 8 parcours réussis');
}).catch(e => { console.error(e); process.exitCode = 1; });
