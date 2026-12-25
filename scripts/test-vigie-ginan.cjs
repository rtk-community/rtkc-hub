// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('2-ginan','ginan.html',['normal','eteint','absent','arrete','ancien','inconnu','distant'],(api,etat)=>{
  api['/api/v1/demo/ginan'] = {active:false};
  api['/api/v1/ssr'] = {config:{ginan_mountpoint:'GINAN',ginan_enabled:etat!=='eteint'},sources:[],
    ginan:{status:'written',stations:[],skipped:[],stream:{live:['normal','distant'].includes(etat)}}};
  api['/api/v1/host/resources'] = {policy:{revision:1,desired:{cpus:1,memory_mib:4096}},observation:{fresh:etat!=='ancien',
    capacity:{memory_bytes:16000000000,online_cpu_ids:[0,1,2,3]},services:etat==='inconnu'?[]:
      [{service:['absent','distant'].includes(etat)?'hub':'ginan',state:etat==='arrete'?'stopped':'running'}]}};
},async ({main,etat})=>{
  assert.equal(await main.locator('.r2 a[aria-current]').getAttribute('href'),'ginan.html');
  assert.equal(await main.locator('#gn-budget').count(),1);
  assert.equal(await main.locator('#ppp-bases,#ssr-combinaison').count(),0);
  assert.equal(await main.locator('.ver.ok').count(),Number(['normal','distant'].includes(etat)));
  assert.equal(await main.locator('.ver.mut').count(),Number(['ancien','inconnu','eteint'].includes(etat)));
  assert.equal(await main.locator('code').filter({hasText:'docker compose logs ginan'}).count(),Number(['absent','arrete'].includes(etat)));
  assert.equal(await main.locator('.moy.k-ssr .ch4 > li').count(),4);
  assert.equal(await main.locator('.plis > .plus').count(),5);
  assert.equal(await main.locator('.moy .dem').count(),1);
  assert.equal(await main.locator('.jrs > li').count(),6);
  if(etat==='distant')assert.match(await main.locator('.ver.ok').innerText(),/flux de Ginan arrive|stream arrives/);
  if (etat==='normal') await main.locator('#gn-budget summary').click();
});
