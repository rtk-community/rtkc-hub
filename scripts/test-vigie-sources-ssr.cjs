// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('2-sources','ssr.html',['neuf','normal','panne','demo-illisible'],(api,etat)=>{
  if(etat==='demo-illisible') delete api['/api/v1/demo/ssr'];
  else api['/api/v1/demo/ssr'] = {active:false};
  api['/api/v1/ssr/history'] = {enabled:false,sources:[]};
  const vide = etat==='neuf', panne = etat==='panne';
  const recent = new Date().toISOString();
  api['/api/v1/ssr'] = {config:{output_mountpoint:'SSR',enabled:!vide,ppp_mountpoint:'AUTRE',min_providers:1},
    sources:vide?[]:[{id:1,name:'SOURCE',kind:'ssr',mountpoint:'TEST',weight:1,enabled:true,
      daily:[{day:recent.slice(0,10),rms_mean:[0.02,0.06,0.1,0.15]}],state:{status:panne?'down':'up',updated_at:recent,last_rx_at:recent,active:true}}],
    consumers:{sessions:2,ppp_bases:8},state:vide?null:{status:panne?'error':'publishing',
      last_combined_at:new Date(Date.now()-(panne?720000:4000)).toISOString(),updated_at:recent,sats:[]}};
},async ({main,etat,page,appels,photo})=>{
  assert.equal(await main.locator('[data-demo-illisible][role=alert]').count(),Number(etat==='demo-illisible'));
  if(etat==='demo-illisible') {
    assert.ok(appels.includes('/api/v1/ssr'));
    await main.locator('#ssr-ajouter').click({timeout:2000});
    await main.locator('#ssr-f-hote:focus').waitFor({timeout:2000});
    return;
  }
  assert.equal(await main.locator('.r2 a[aria-current]').getAttribute('href'),'ssr.html');
  assert.equal(await main.locator('#ssr-combinaison').count(),Number(etat!=='neuf'));
  assert.equal(await main.locator('#ssr-form').count(),0);
  assert.equal(await main.locator('.reception input[role=switch]').count(),Number(etat!=='neuf'));
  if (etat!=='neuf') {
    assert.equal(await main.locator('.c7 .bsl .bs').count(),1);
    assert.equal(await main.locator('.c5.moy.k-ssr #ssr-publier').count(),1);
    assert.equal(await main.locator('.plis > .plus').count(),4);
    await main.locator('.reception .chb').click();
    assert.equal(await main.locator('.reception .bd .ecs').isVisible(),true);
    assert.equal(await main.locator('.c5 .p, #ssr-lire-st').count(),0);
    assert.deepEqual(await main.locator('.qui a').evaluateAll(l=>l.map(a=>a.getAttribute('href'))),['positions.html','sessions.html']);
    assert.deepEqual(await main.locator('.qui b').allTextContents(),['0','2']);
    assert.deepEqual(await main.locator('.ecs i u').evaluateAll(l=>l.map(u=>parseFloat(u.style.width))),[32,48,80,100]);
    assert.deepEqual(await main.locator('.ecs div > span').allTextContents(),
      await main.evaluate(m=>m.closest('[data-lang]').dataset.lang)==='fr'?
        ['Radial','Tangentiel','Normal','Horloge']:['Radial','Along-track','Cross-track','Clock']);
    const inter=main.locator('.reception input[role=switch]');
    await inter.click();
    assert.match(await main.locator('[role=alertdialog]').innerText(),/0 bases PPP/);
    if(etat==='normal')await photo('-confirmation');
    await page.keyboard.press('Escape');
    assert.equal(await main.locator('[role=alertdialog]').count(),0);
    assert.equal(await inter.isChecked(),true);
  } else {
    assert.equal(await main.locator('.neuf').count(),1);
  }
  assert.equal(await main.locator('.ver.err').count(),Number(etat==='panne'));
});
