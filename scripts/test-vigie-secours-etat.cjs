// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('3-secours','secours.html#etat',['ferme','lecture'],(api,etat)=>{
  api['/api/v1/me'].role=etat==='lecture'?'viewer':'admin';
  api['/api/v1/host/redundancy']={state:'unconfigured'};
  const ferme=r=>r.fulfill({status:403,json:{}});
  api['/api/v1/bascule/controle']=ferme;
  api['/api/v1/maintenance/windows']=etat==='lecture'?{dir_writable:false,windows:[]}:ferme;
},async ({main,appels,etat})=>{
  assert.equal(await main.locator('#bascule').count(),1);
  assert.equal(await main.locator('#fenetres').count(),1);
  const ferme=main.locator('section#bascule .msg[role=status]');
  assert.equal(await ferme.count(),1);
  assert.match(await ferme.getAttribute('style'),/var\(--p2\)/);
  assert.doesNotMatch(await ferme.getAttribute('style'),/var\(--(err|ok|warn)/);
  assert(!appels.includes('/api/v1/bascule/assistant'));
  assert(appels.includes('/api/v1/host/redundancy'),JSON.stringify(appels));
  if (etat==='lecture') assert.equal(await main.locator('#etat button').count(),0);
});