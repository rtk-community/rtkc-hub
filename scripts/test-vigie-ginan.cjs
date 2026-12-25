// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('2-ginan','ginan.html',['normal','eteint','installe','absent','arrete','ancien','inconnu','distant','demo-illisible'],(api,etat)=>{
  api['/api/v1/bases']={items:[],total:0};
  api['/api/v1/ssr/ginan/observation']={enabled:true};
  if(etat==='demo-illisible') delete api['/api/v1/demo/ginan'];
  else api['/api/v1/demo/ginan'] = {active:false};
  api['/api/v1/ssr'] = {config:{ginan_mountpoint:'GINAN',ginan_enabled:!['eteint','installe'].includes(etat)},sources:[],
    ginan:{status:'written',stations:[],skipped:[],stream:{live:['normal','distant'].includes(etat)}}};
  api['/api/v1/host/resources'] = {policy:{revision:1,desired:{cpus:1,memory_mib:4096}},observation:{fresh:etat!=='ancien',
    capacity:{memory_bytes:16000000000,online_cpu_ids:[0,1,2,3]},services:etat==='inconnu'?[]:
      [{service:['absent','distant'].includes(etat)?'hub':'ginan',state:etat==='arrete'?'stopped':'running'}]}};
  if (['normal','arrete','eteint'].includes(etat)) {
    const instant = Date.parse('2026-12-23T10:30:00Z');
    const date = sec => new Date(instant-sec*1000).toISOString();
    const res = api['/api/v1/host/resources'], ssr = api['/api/v1/ssr'];
    res.policy.desired={cpus:4,memory_mib:7629};
    res.observation.capacity.online_cpu_ids=[0,1,2,3,4,5,6,7];
    const arret=etat==='arrete', absent=etat==='eteint';
    const noms = ['LAVAL','CRAON','MAYENNE','RENNES','ANGERS','SAINTMALO','ALENCON','EVRON','VITRE','ERNEE','FERME','GORRON','LASSAY','VAIGES'];
    const bases = Array.from({length:42},(_,i)=>({mountpoint:noms[i]||'BASE'+i,ginan_enabled:i<10||i>=14}));
    api['/api/v1/bases']={items:bases,total:bases.length};
    Object.assign(ssr.config,{ginan_mountpoint:'GINAN0',ginan_orbit_mountpoint:''});
    if (absent) {
      res.observation.services=[{service:'hub',state:'running'}];
      ssr.ginan=null;
      api['/api/v1/ssr/ginan/observation']={enabled:false};
    } else {
      res.observation.services[0].mem_bytes=arret?0:4100000000;
      const skipped=bases.slice(3,10).map((b,i)=>({mountpoint:b.mountpoint,
        reason:i===6?'position de référence inconnue':'antenne réelle inconnue'}));
      ssr.ginan={status:'written',updated_at:date(120),written_at:date(44400),skipped,
        stations:bases.filter((b,i)=>b.ginan_enabled&&(i<3||i>=10)),stream:{live:!arret,last_seen:date(arret?2460:8)}};
      ssr.sources=[{id:8,name:'ginan',enabled:true,weight:0,kind:'ssr',
        daily:Array.from({length:4},(_,k)=>({day:date(86400*k).slice(0,10),samples:500,ok_samples:k===3?200:490}))}];
      api['/api/v1/ssr/ginan/observation']={enabled:true,observation:{state:arret?'absent':'publie',check_age_s:8,
        observed:arret?{}:{ages:{total:{usable:72,satellites:78}}},divergence:{active:arret,since:date(2460)}}};
    }
    return {instant};
  }
  if(etat==='inconnu') delete api['/api/v1/ssr'].ginan.stations;
  if(etat==='demo-illisible') {
    api['/api/v1/ssr'].config.ginan_orbit_mountpoint='';
    api['/api/v1/ssr'].sources=[{id:8,name:'ginan',enabled:true,weight:0,kind:'ssr',
      daily:Array.from({length:4},(_,k)=>({day:new Date(Date.parse('2026-12-23T10:30:00Z')-86400000*k).toISOString().slice(0,10),samples:500,ok_samples:490}))}];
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
  assert.equal(await main.locator('.ver.mut').count(),Number(['ancien','inconnu','eteint','installe'].includes(etat)));
  assert.equal(await main.locator('code').filter({hasText:'docker compose logs ginan'}).count(),Number(['absent','arrete'].includes(etat)));
  assert.equal(await main.locator('.moy.k-ssr .ch4 > li').count(),4);
  const fr=await main.evaluate(m=>m.closest('[data-lang]').dataset.lang)==='fr';
  assert.deepEqual(await main.locator('.ch4 li > b').allTextContents(),fr?
    ['Programme','Réglages écrits','Bases données','Flux']:['Program','Settings written','Bases given','Stream']);
  assert.equal(await main.locator('.ch4 li > em').count(),4);
  assert.equal(await main.locator('.ch4 li > span:not(.pi)').count(),4);
  const effectif=main.locator('.ch4 li > strong').nth(2);
  const exclusions=main.locator('.ch4 li > span:not(.pi)').nth(2);
  if(etat==='installe') assert.match(await exclusions.textContent(),/^0 (écartées|left out)$/);
  if(etat==='inconnu') assert.match(await exclusions.textContent(),/Nombre inconnu|Unknown count/);
  if(etat==='inconnu') assert.match(await effectif.textContent(),/^(inconnu|unknown)/);
  if(etat==='installe') assert.match(await effectif.textContent(),/^0/);
  if(etat==='eteint') {
    assert.equal(await main.locator('#gn-debut').isVisible(),true);
    await main.locator('#gn-avance > summary').click();
  }
  if(['normal','arrete'].includes(etat)) {
    assert.match(await main.locator('.ch4').innerText(),/31 (sur|of) 42/);
    assert.deepEqual((await main.locator('section.c5 .lst b').allTextContents()).sort(),['1','4','6']);
  }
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
