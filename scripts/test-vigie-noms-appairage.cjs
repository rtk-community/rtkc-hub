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
}).catch(e => {console.error(e); process.exitCode = 1;});
