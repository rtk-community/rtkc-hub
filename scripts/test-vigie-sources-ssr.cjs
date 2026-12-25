// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('2-sources','ssr.html',['neuf','normal','panne'],(api,etat)=>{
  api['/api/v1/demo/ssr'] = {active:false};
  api['/api/v1/ssr/history'] = {enabled:false,sources:[]};
  const vide = etat==='neuf', panne = etat==='panne';
  const recent = new Date().toISOString();
  api['/api/v1/ssr'] = {config:{output_mountpoint:'SSR',enabled:!vide,ppp_mountpoint:'AUTRE',min_providers:1},
    sources:vide?[]:[{id:1,name:'SOURCE',kind:'ssr',mountpoint:'TEST',weight:1,enabled:true,
      daily:[],state:{status:panne?'down':'up',updated_at:recent,last_rx_at:recent,active:true}}],
    consumers:{sessions:2,ppp_bases:8},state:vide?null:{status:panne?'error':'publishing',
      last_combined_at:new Date(Date.now()-(panne?720000:4000)).toISOString(),updated_at:recent,sats:[]}};
},async ({main,etat,page})=>{
  assert.equal(await main.locator('.r2 a[aria-current]').getAttribute('href'),'ssr.html');
  assert.equal(await main.locator('#ssr-combinaison').count(),1);
  assert.equal(await main.locator('#ssr-form').count(),0);
  assert.equal(await main.locator('.reception button[role=switch]').count(),Number(etat!=='neuf'));
  if (etat!=='neuf') {
    const confirmation = page.waitForEvent('dialog');
    const clic = main.locator('.reception button').click();
    const d = await confirmation;
    assert.match(d.message(),/0 bases PPP/);
    await d.dismiss();
    await clic;
  }
  assert.equal(await main.locator('.ver.err').count(),Number(etat==='panne'));
});
