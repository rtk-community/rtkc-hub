// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('2-ginan','ginan.html',['normal','eteint','absent','arrete','ancien','inconnu','distant','demo-illisible'],(api,etat)=>{
  api['/api/v1/ssr/ginan/observation']={enabled:true};
  if(etat==='demo-illisible') delete api['/api/v1/demo/ginan'];
  else api['/api/v1/demo/ginan'] = {active:false};
  api['/api/v1/ssr'] = {config:{ginan_mountpoint:'GINAN',ginan_enabled:etat!=='eteint'},sources:[],
    ginan:{status:'written',stations:[],skipped:[],stream:{live:['normal','distant'].includes(etat)}}};
  api['/api/v1/host/resources'] = {policy:{revision:1,desired:{cpus:1,memory_mib:4096}},observation:{fresh:etat!=='ancien',
    capacity:{memory_bytes:16000000000,online_cpu_ids:[0,1,2,3]},services:etat==='inconnu'?[]:
      [{service:['absent','distant'].includes(etat)?'hub':'ginan',state:etat==='arrete'?'stopped':'running'}]}};
  if(etat==='demo-illisible') {
    api['/api/v1/ssr'].config.ginan_orbit_mountpoint='';
    api['/api/v1/ssr'].sources=[{id:8,name:'ginan',enabled:true,weight:0,kind:'ssr',
      daily:Array.from({length:4},(_,k)=>({day:new Date(Date.now()-86400000*k).toISOString().slice(0,10),samples:500,ok_samples:490}))}];
  }
},async ({main,etat,page,appels})=>{
  assert.equal(await main.locator('[data-sw], [data-vr]').count(),0);
  assert.equal(await main.locator('[data-demo-illisible][role=alert]').count(),Number(etat==='demo-illisible'));
  if(etat==='demo-illisible') {
    assert.ok(appels.includes('/api/v1/ssr'));
    await main.locator('#gn-meler').click({timeout:2000});
    assert.ok(await main.locator('[role=alertdialog]').isVisible());
    return;
  }
  assert.equal(await main.locator('.r2 a[aria-current]').getAttribute('href'),'ginan.html');
  assert.equal(await main.locator('#gn-budget').count(),1);
  assert.equal(await main.locator('#ppp-bases,#ssr-combinaison').count(),0);
  assert.equal(await main.locator('.ver.ok').count(),Number(['normal','distant'].includes(etat)));
  assert.equal(await main.locator('.ver.mut').count(),Number(['ancien','inconnu','eteint'].includes(etat)));
  assert.equal(await main.locator('code').filter({hasText:'docker compose logs ginan'}).count(),Number(['absent','arrete'].includes(etat)));
  assert.equal(await main.locator('.moy.k-ssr .ch4 > li').count(),4);
  const fr=await main.evaluate(m=>m.closest('[data-lang]').dataset.lang)==='fr';
  assert.deepEqual(await main.locator('.ch4 li > b').allTextContents(),fr?
    ['Programme','Réglages écrits','Bases données','Flux']:['Program','Settings written','Bases given','Stream']);
  assert.equal(await main.locator('.ch4 li > em').count(),4);
  assert.equal(await main.locator('.ch4 li > span:not(.pi)').count(),4);
  assert.equal(await main.locator('.jrs li i svg').count(),6);
  assert.match(await main.locator('#gn-etat .n1 p').innerText(),/Geoscience Australia/);
  assert.match(await main.locator('#gn-observe h2').innerText(),/Vérifier le flux en le lisant|Check the stream by reading it/);
  if (fr) assert.doesNotMatch(await main.innerText(),/\b(running|stopped|restarting|paused|exited|dead)\b/);
  if(etat==='absent') assert.equal(await main.locator('.ver.warn').count(),1);
  if(etat==='normal'){
    const ecritures=[];
    page.on('request',r=>{if(r.method()==='PUT')ecritures.push(r.url());});
    await main.locator('#gn-obs-basculer').click();
    assert.match(await main.locator('[role=alertdialog]').innerText(),/Les valeurs déjà relevées sont effacées|Values already read are erased/);
    await page.keyboard.press('Escape');
    await main.locator('[role=alertdialog]').waitFor({state:'hidden'});
    assert.deepEqual(ecritures,[]);
  }
  assert.equal(await main.locator('.plis > .plus').count(),5);
  assert.equal(await main.locator('.moy .dem').count(),1);
  assert.equal(await main.locator('.jrs > li').count(),6);
  const aide=main.locator('#gn-aide');
  if(['absent','arrete'].includes(etat)) {
    assert.equal(await aide.locator('[data-copie-gn]').count(),2);
    assert.ok((await aide.boundingBox()).width>270);
  }
  assert.equal(await main.locator('#gn-budget input').first().getAttribute('id'),'f520351');
  assert.doesNotMatch(await main.textContent(), /L’enregistrement demande la double|Saving requires two-step/);
  if(etat==='distant')assert.match(await main.locator('.ver.ok').innerText(),/flux de Ginan arrive|stream arrives/);
  if (etat==='normal') await main.locator('#gn-budget summary').click();
});
