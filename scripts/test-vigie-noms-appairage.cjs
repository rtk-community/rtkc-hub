// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({page, bloc, api, ouvrir}) => {
  await page.routeWebSocket('**/*', () => {});
  api['/api/v1/pairing'] = {requests: [
    ...['archived','quarantine','active'].map((state, i) => ({
      name:'Station '+i, id:'s'+i, proposed:['BASE'+i], existing_base:state, state:'pending'
    })),
    {name:'Automatique', id:'s3', state:'expired', decided_how:'auto'},
    {name:'Ordinaire', id:'s4', state:'expired'}
  ]};
  api['/api/v1/pairing/auto'] = {policy:{},can_edit:false};
  api['/api/v1/station-invitations'] = {invitations:[]};
  await ouvrir('appairages.html');
  const boutons = bloc.getByRole('button',{name:'Accepter',exact:true});
  await boutons.first().waitFor();
  assert.equal(await boutons.count(),3);
  assert.deepEqual(await boutons.evaluateAll(l => l.map(b => b.disabled)),[true,true,false]);
  assert.match(await bloc.locator('main').innerText(),/archivée/);
  assert.match(await bloc.locator('main').innerText(),/quarantaine/);
  const annuler = bloc.getByRole('button',{name:'Annuler la validation'});
  assert.equal(await annuler.count(),1);
  assert.match(await annuler.locator('xpath=ancestor::tr').innerText(),/Automatique/);
  console.log('États des bases et décisions automatiques vérifiés');
  // Réponse simulée, aucune écriture transmise au hub.
  let changements = 0;
  await page.route('**/api/v1/transforms/1', async route => {
    const req = route.request();
    if (req.method() !== 'PATCH') return route.fallback();
    assert.deepEqual(req.postDataJSON(), {enabled:true});
    changements++;
    await route.fulfill({json:{warning:'essai'}});
  });
  api['/api/v1/transforms'][0].enabled = false;
  for (const [lang, bouton, texte] of [
    ['fr','Démarrer','Modification enregistrée. La configuration du caster n’a pas été appliquée.'],
    ['en','Start','Change saved. The caster configuration was not applied.']
  ]) {
    await page.evaluate(l => localStorage.setItem('rtkc.lang',l), lang);
    await ouvrir('transformations.html');
    await bloc.getByRole('button',{name:bouton,exact:true}).first().click();
    const avis = bloc.locator('.msg[role="status"]').filter({hasText:texte});
    await avis.waitFor();
    assert.match(await avis.getAttribute('style'), /var\(--warn\)/);
    assert.equal(await avis.count(),1);
  }
  assert.equal(changements,2);
  console.log('Relais : avertissement après écriture en français et anglais');
}).catch(e => {console.error(e); process.exitCode = 1;});
