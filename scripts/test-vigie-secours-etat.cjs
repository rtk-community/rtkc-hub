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
  const en=await main.evaluate(m=>m.closest('[data-lang]').dataset.lang==='en');
  const nav=main.locator('nav.r2');
  assert.equal(await nav.getAttribute('aria-label'),en?'Standby views':'Vues de Secours');
  assert.deepEqual(await nav.locator('a').allTextContents(),['Assistant',en?'State and controls':'État et contrôles']);
  assert.deepEqual(await nav.evaluate(n=>{
    const v=getComputedStyle(n),a=getComputedStyle(n.firstElementChild),b=getComputedStyle(n.lastElementChild);
    return [v.gap,v.borderBottomWidth,v.borderBottomStyle,a.fontSize,b.borderBottomWidth,a.color!==b.color];
  }),['4px','1px','solid','14px','2px',true]);
  const ferme=main.locator('section#bascule .msg[role=status]');
  assert.equal(await ferme.count(),1);
  assert.match(await ferme.getAttribute('style'),/var\(--p2\)/);
  assert.doesNotMatch(await ferme.getAttribute('style'),/var\(--(err|ok|warn)/);
  for(const zone of (etat==='lecture'?['bascule']:['bascule','fenetres'])) {
    const alerte=main.locator('#'+zone+' .msg[role=status]');
    assert.equal(await alerte.evaluate(n=>{
      const temoin=document.createElement('span');
      n.append(temoin);
      temoin.style.backgroundColor='var(--p2)';
      temoin.style.color='var(--ink2)';
      const a=getComputedStyle(n),t=getComputedStyle(temoin);
      const neutre=a.backgroundColor===t.backgroundColor && a.color===t.color;
      temoin.remove();
      return neutre;
    }),true);
  }
  assert(!appels.includes('/api/v1/bascule/assistant'));
  assert(appels.includes('/api/v1/host/redundancy'),JSON.stringify(appels));
  if (etat==='lecture') assert.equal(await main.locator('#etat button').count(),0);
});