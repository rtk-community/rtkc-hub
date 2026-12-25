// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('4-moderation','bases-moderation.html',['probleme','neuf','normal','grand','detail','lecture','partiel','muet','proprietaire'],(api,etat)=>{
  api['/api/v1/me'].role=etat==='proprietaire'?'owner':etat==='lecture'?'viewer':'admin';
  const total=etat==='grand'?2431:etat==='neuf'?0:10;
  const items=Array.from({length:total},(_,i)=>({mountpoint:'TEST'+i,state:i===1?'quarantine':etat==='probleme'&&i===5?'validation':'active',
    country:'FRA',identifier:'Site '+i,clients_now:2,last_seen_at:new Date().toISOString()}));
  const ok=etat==='neuf'||etat==='normal';
  api['/api/v1/bases']=(r,url)=>{
    const start=Number(url.searchParams.get('offset'));
    return r.fulfill({json:{total,items:items.slice(start,start+2000)}});
  };
  if(ok)items.forEach(b=>b.state='active');
  api['/api/v1/bases-extras']={items:[]};
  api['/api/v1/alerts']=ok?[]:[{key:'base:exemple',id:1,mountpoint:'TEST4',message:'Signal'}];
  api['/api/v1/watch']={config:{enabled:true,move_warn_m:0.05,move_crit_m:0.2,sustain_min:10,correct_after_h:6,
    auto_restore:true,auto_correct:false,notify_owner:false}};
  api['/api/v1/watch/bases']=ok?[]:[{mountpoint:'TEST0',verdict:'moved',confidence:0.9,
    evidence:{pos_source:'rtk',ppp_n:9,ppp_dh_med:0.31,ppp_du_med:0.03}},
    {mountpoint:'TEST2',verdict:'silent'},{mountpoint:'TEST3',verdict:'equipment',summary:'CRC'}];
  api['/api/v1/network']={stations:[]};
  api['/api/v1/bases-settings']={notify_owner:false};
  api['/api/v1/watch/uncertainty']={enabled:false,min_solutions:3,min_share:0.8};
  const parEtat={archived:etat==='probleme'?2:0};
  for (const b of items) parEtat[b.state]=(parEtat[b.state]||0)+1;
  api['/api/v1/overview']={bases_by_state:parEtat};
  api['/api/v1/moderation/base-rules']=etat==='muet'?r=>r.fulfill({status:503,json:{}}):
    etat==='partiel'?r=>r.fulfill({status:503,json:{code:'indisponible'}}):
    {rules:['muette','deplacee','mobile','altitude','hors_plaque','mer'].map(code=>({code,enabled:!ok,updated_at:null})),
      moved_action:ok?'notify':'custom',thresholds:{silent_min:30,altitude_m:50},findings:ok?[]:[
        {mountpoint:'TEST7',code:'hors_plaque',deviation_mm_yr:9,seen_at:null},
        {mountpoint:'TEST6',code:'altitude',measured_m:42,declared_m:820,source:'ppp'}],history:etat==='probleme'?Array.from({length:7},(_,i)=>({
          mountpoint:'EXEMPLE'+i,from:'active',to:'degraded',by:'watch',reason:i===1?'future_code':'silent',
          at:new Date(Date.now()-(i+1)*3600000).toISOString()
        })):[]};
},async ({main,page,etat,appels,photo})=>{
  if(etat==='proprietaire') {assert(!appels.some(p=>p.startsWith('/api/v1/watch')||p.startsWith('/api/v1/bases?')));return;}
  assert(appels.includes('/api/v1/watch/bases?codes=1&limit=5000'));
  if(etat==='muet'){
    await main.locator('.avis[role=alert]').waitFor();
    assert.match(await main.innerText(),/Les règles|Rules/);
    assert.equal(await main.locator('#bw-muette').count(),0);
    assert.equal(await main.locator('[data-op=filtre-mer] b').innerText(),'?');
  }
  assert.equal(await main.locator('#bm-regles').count(),1);
  if(etat==='partiel')assert.equal(await main.locator('#bw-muette').count(),0);
  if(etat==='lecture')assert.equal(await main.locator('[role="switch"]').count(),0);
  if (await page.evaluate(()=>innerWidth===1440)) {
    const gauche=await main.locator('#bm-regles').boundingBox(), droite=await main.locator('#bm-historique').boundingBox();
    assert(gauche.x+gauche.width<=droite.x && Math.abs(gauche.y-droite.y)<3);
  }
  for(const taille of await main.locator('.at .lg1 .mi').evaluateAll(l=>l.map(el=>[el.offsetWidth,el.offsetHeight]))) {
    assert.deepEqual(taille,[44,44]);
  }
  if(etat==='probleme') {
    const historique=main.locator('#bm-historique'), ensemble=main.locator('#bm-ensemble');
    assert.equal(await historique.locator('.hi li').count(),6);
    assert.doesNotMatch(await historique.innerText(),/future_code/);
    assert.match(await historique.locator('.hi li').nth(1).innerText(),/Motif inconnu|Unknown reason/);
    assert(await main.locator('.mdt-liste .cou a').isVisible());
    assert(await main.locator('.m-res .bt a[href="base.html#TEST3"]').isVisible());
    assert.equal(await main.locator('.ru .sw b').count(),await main.locator('.ru .sw input').count());
    assert.equal(await main.locator('details.plus > summary span').count(),2);
    assert(await main.locator('.bm-cols').evaluate(e=>e.firstElementChild.offsetTop<e.lastElementChild.offsetTop));
    assert(await main.locator('.chx label').evaluateAll(l=>l.length===3&&l.every(e=>e.scrollWidth<=e.clientWidth+1)));
    assert.match(await main.locator('.m-dep .ef').first().innerText(),/2 rovers (la reçoivent|receive it)/);
    if(await main.evaluate(m=>m.closest('[data-lang]').dataset.lang)==='fr') {
      assert.doesNotMatch(await historique.innerText(),/silent/);
      assert.match(await ensemble.innerText(),/hors du total/);
    }
    await historique.locator('[data-op=suite-h]').click();
    assert.equal(await historique.locator('.hi li').count(),7);
    assert.equal(await ensemble.locator('.rep i').evaluateAll(l=>l.reduce((s,i)=>s+Number(i.style.flexGrow),0)),10);
    assert.equal(await main.locator('meter').count(),0);
    const suite=main.locator('[data-op=suite]');
    if (await suite.isVisible()) await suite.click();
    assert.equal(await main.locator('.mo .jg').count(),3,await main.locator('.at .mo').allTextContents().then(l=>l.join(' / ')));
    assert.match(await main.locator('.m-dep .mo').first().innerText(),/31 cm/);
  }
  if(etat==='grand') {
    assert(appels.includes('/api/v1/bases?limit=2000&offset=2000'));
    await main.locator('#bm-recherche').fill('TEST2430');
    await main.locator('a[href="base.html#TEST2430"]').waitFor();
  }
  if(etat==='detail') {
    await main.locator('[data-op=detail][data-mp=TEST0]').click();
    await main.locator('[data-op=quarantaine][data-mp=TEST0]').first().click();
    await main.locator('#bm-question').waitFor();
    await photo('-confirmation');
    await page.keyboard.press('Escape');
    assert.equal(await main.locator('#bm-question').count(),0);
  }
  assert.doesNotMatch(await main.innerText(),/NaN|undefined/);
});
