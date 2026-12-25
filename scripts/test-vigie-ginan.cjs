// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('2-ginan','ginan.html',['normal','eteint','absent','arrete','ancien','inconnu'],(api,etat)=>{
  api['/api/v1/demo/ginan'] = {active:false};
  api['/api/v1/ssr'] = {config:{ginan_mountpoint:'GINAN',ginan_enabled:etat!=='eteint'},sources:[],
    ginan:{status:'written',stations:[],skipped:[],stream:{live:etat==='normal'}}};
  api['/api/v1/host/resources'] = {policy:{revision:1,desired:{cpus:1,memory_mib:4096}},observation:{fresh:etat!=='ancien',
    capacity:{memory_bytes:16000000000,online_cpu_ids:[0,1,2,3]},services:etat==='inconnu'?[]:
      [{service:etat==='absent'?'hub':'ginan',state:etat==='arrete'?'stopped':'running'}]}};
},async ({main,etat})=>{
  assert.equal(await main.locator('.r2 a[aria-current]').getAttribute('href'),'ginan.html');
  assert.equal(await main.locator('#gn-budget').count(),1);
  assert.equal(await main.locator('#ppp-bases,#ssr-combinaison').count(),0);
  assert.equal(await main.locator('.ver.ok').count(),Number(etat==='normal'));
  assert.equal(await main.locator('.ver.mut').count(),Number(['ancien','inconnu','eteint'].includes(etat)));
  assert.equal(await main.locator('code').filter({hasText:'docker compose logs ginan'}).count(),Number(['absent','arrete'].includes(etat)));
  if (etat==='normal') await main.locator('#gn-budget summary').click();
});
