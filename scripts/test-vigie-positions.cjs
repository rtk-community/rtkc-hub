// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const verifier = require('./vigie-vues.cjs');
verifier('2-positions','positions.html',['normal','grand','stable','deplacement','ensemble','retard','a-verifier','sans-mesure','neuf'], (api,etat)=>{
  api['/api/v1/demo/ginan'] = {active:false};
  api['/api/v1/ppp'] = {settings:{},bases:[]};
  api['/api/v1/ssr'] = {config:{},sources:[]};
  const moved = ['deplacement','ensemble','retard'].includes(etat);
  const grand = etat==='grand';
  const a = etat==='neuf'?0:grand?2431:etat==='stable'?2420:42;
  const n = etat==='sans-mesure'?a:a>200?2011:Math.min(a,moved?3:4);
  const sol = {mountpoint:'LAVAL',state:'moved',source:'rtk',horizontal_m:0.074,up_m:-0.012,rtk_sigma_u:0.009,ppp_horizontal_m:etat==='retard'?0.01:0.074,rtk_horizontal_m:0.074,de:0.059,dn:-0.045,rovers:6,satellite_on:true};
  const items = moved ? [sol,{mountpoint:'MAYENNE',state:'stopped',reason:'silent',last_seen_at:new Date(Date.now()-192*60000).toISOString()},
    {mountpoint:'ERNEE',state:'stopped',reason:'no_reference'},{mountpoint:'CRAON',state:'pending',reason:'computing',since:new Date(Date.now()-8*60000).toISOString()}] : [];
  if (grand) {
    items.push({mountpoint:'TARBES2',state:'moved',source:'rtk',de:0.142,dn:0.06,horizontal_m:0.154,up_m:-0.21},
      {mountpoint:'PLESTIN',state:'moved',source:'rtk',de:-0.007,dn:0.004,horizontal_m:0.008,up_m:-0.075});
    for (const [i,mountpoint] of ['AUCH3','BREST7','DOLE','GAP2','MORLAIX','EVRON','MAYENNE','RENNES','FOUGERES'].entries())
      items.push({mountpoint,state:'stopped',reason:['silent','no_neighbour','no_reference','watch_off','watch_stale','no_corrections','no_stream','no_reference','silent'][i]});
    for (const mountpoint of ['LAVAL','CRAON','GORRON','ERNEE','FERME','VAIGES']) items.push({mountpoint,state:'pending'});
  }
  const points = Array.from({length:a-n-items.length},(_,i)=>['B'+i,0.02*Math.sin(i),0.017*Math.cos(3*i),0.01*Math.sin(6*i),'in_place']);
  points.unshift(...items.filter(x=>x.state==='moved').map(b=>[b.mountpoint,b.de,b.dn,b.up_m,'moved']));
  const pos = {generated_at:new Date().toISOString(),totals:{all:a,unchecked:n,in_place:a-n-items.length,moved:grand?2:Number(moved),pending:grand?6:Number(moved),stopped:grand?9:2*Number(moved)},
    rtk_neighbours:2,rtk_max_km:60,ssr_age_s:6,watch:{enabled:true,demote_on_move:etat==="normal"},threshold_m:['normal','deplacement','grand'].includes(etat)?0.05:0.06,points,points_total:points.length,mass_move:etat==='ensemble',items,items_total:items.length,
    methods:{neighbours:{requested:a-n-Number(moved),observed:a-n-3*Number(moved)},satellite:{requested:grand?40:Math.min(a-n,12),observed:grand?40:Math.min(a-n,12)-Number(moved)}}};
  if (etat==='a-verifier') {
    pos.check_1005 = 1;
    items.push({mountpoint:'LAVAL',state:'in_place',check_1005:true});
    pos.items_total = 1;
  }
  const noms = ['FERME','GORRON','LASSAY','VAIGES'].slice(moved?1:0);
  const sans = Array.from({length:Math.min(200,n)},(_,i)=>({mountpoint:noms[i]||'NC'+i,state:'unchecked'}));
  api['/api/v1/positions'] = (r,u) => r.fulfill({json:u.searchParams.get('q')==='ABSENTE'?
    {...pos,items:[],items_total:0}:u.searchParams.get('state')==='unchecked'?
    {...pos,items:sans,items_total:n,points:[]}:pos});
  api['/api/v1/bases/LAVAL/rtk'] = {points:etat==='deplacement'?Array.from({length:144},(_,i)=>({
    at:new Date(Date.now()-(144-i)*600000).toISOString(),de:i<83?0.008:0.074,dn:0
  })):[]};
  if (etat==='retard') api['/api/v1/bases/LAVAL/rtk'] = {
    points:[660,650,610,600].map(minutes=>({at:new Date(Date.now()-minutes*60000).toISOString(),de:0.014,dn:0.005}))
  };
  api['/api/v1/ppp/bases/LAVAL/adoption'] = {generation:1,min_n_serveur:900};
  api['/api/v1/ppp/bases/LAVAL'] = {mean_n:830, fixed:true,at:new Date().toISOString(),lat:0,lon:0,ref_x:6378137,ref_y:0,ref_z:0,mean_x:6378137,mean_y:0.14,mean_z:0};
},async ({main,appels,etat,lectures,photo})=>{
  assert.equal(appels.filter(x=>x.startsWith('/api/v1/positions?')).length,['neuf','grand','stable'].includes(etat)?1:2);
  assert.equal(await main.locator('.r2 a[aria-current]').getAttribute('href'),'positions.html');
  if (etat==='neuf') return assert.equal(await main.locator('.neuf').count(),1);
  assert.equal(await main.locator('[data-etat]').count(),5);
  assert.equal(new Set(await main.locator('[data-etat] svg').evaluateAll(xs=>xs.map(e=>e.innerHTML))).size,5);
  assert.equal(await main.locator('.ver.ok').count(), Number(['normal','stable'].includes(etat)));
  if (etat==='grand') {
    assert.match(await main.locator('.ver.err').innerText(),/TARBES2 (et|and) PLESTIN/);
    const lignes = main.locator('.bsl .bs');
    // Une base qui n'a bougé qu'en hauteur : c'est cet écart qui est dit.
    assert.match(await lignes.nth(1).innerText(),/PLESTIN.*7[.,]5 cm (en hauteur|in height)/s);
    assert.match(await lignes.nth(3).innerText(),/60 km/);
    assert.doesNotMatch(await lignes.nth(2).innerText(),/depuis| for /);
    for (const taille of [6,12]) {
      assert.equal(await main.locator('.bsl .bs').count(),taille);
      await main.locator('#pos-suite').click();
    }
    assert.equal(await main.locator('.bsl .bs').count(),17);
    assert.equal(await main.locator('#pos-suite').count(),0);
    for (const [i,lien] of [[2,'base.html#AUCH3'],[3,'#ppp-voisines'],[4,'base.html#DOLE'],[5,'bases-moderation.html'],[6,'serveur.html'],[7,'ssr.html'],[8,'base.html#MAYENNE']]) {
      assert.equal(await lignes.nth(i).locator('.bh a').getAttribute('href'),lien);
    }
  }
  if (['deplacement','ensemble'].includes(etat)) {
    assert.equal(await main.locator('#pos-adopter').isDisabled(),true);
    assert.match(await main.innerText(),/900/);
    assert.equal(await main.locator('.ver.err').count(), Number(etat==='deplacement'));
  }
  assert.match(await main.innerText(),['normal','deplacement','grand'].includes(etat)?/5 cm/:/6 cm/);
  if (etat!=='sans-mesure') {
    assert.ok((await main.locator('.cib svg').boundingBox()).width<=310);
    const xs=await main.locator('.cib .pk').evaluateAll(xs=>xs.map(x=>+x.getAttribute('cx')).filter(x=>x>340));
    assert.ok(new Set(xs).size>1 && xs.every(x=>x>=354&&x<=390));
    const repere = ['normal','grand','deplacement'].includes(etat)?5:6;
    for(const signe of ['+','−']) assert.ok((await main.locator('.cib').textContent()).includes(signe+repere));
  } else assert.equal(await main.locator('.cib').count(),0);
  if(etat==='deplacement') {
    assert.match(await main.locator('.tra').textContent(),/elle a bougé ici|it moved here/);
    assert.equal(await main.locator('.pos-action h3').count(),2);
    const faits=main.locator('.bd .faits li');
    assert.equal(await faits.count(),4);
    assert.match(await faits.nth(0).innerText(),/7[.,]4 cm.*5[.,]9 cm.*4[.,]5 cm/s);
    assert.match(await faits.nth(1).innerText(),/-1[.,]2 cm/);
    assert.match(await faits.nth(2).innerText(),/0[.,]9 cm.*(précision en hauteur|vertical precision)/s);
    assert.match(await faits.nth(3).innerText(),/2 (moyens|methods)/);
    assert.equal(await main.locator('.tra svg text').filter({hasText:/^0$/}).count(),1);
    assert.equal(await main.locator('.tra svg rect').count(),1);
    assert.equal((await main.locator('.tra .dl').innerText()).match(/[0-9]{2}:[0-9]{2}/g).length,3);
    assert.equal(await main.locator('.bs .act a[href="base.html#LAVAL"]').count(),1);
  }
  if(etat==='retard') {
    assert.ok(appels.includes('/api/v1/bases/LAVAL/rtk?hours=24'));
    const chemin=await main.locator('.tra path[stroke-width="2"]').getAttribute('d');
    assert.equal(chemin.match(/M/g).length,2);
    const dernier=Number(chemin.split('L').at(-1).split(',')[0]);
    assert.ok(dernier>373 && dernier<374);
    assert.doesNotMatch(await main.locator('.tra').textContent(),/elle a bougé ici|it moved here/);
    assert.match(await main.locator('.bd .faits .mal').innerText(),/se contredisent|disagree/);
  }
  if(etat==='a-verifier') {
    assert.equal(await main.locator('.bs.e-arr').count(),1);
    assert.equal(await main.locator('.bs.e-ok, .bs.e-dep').count(),0);
    assert.match(await main.locator('.ver.warn').innerText(),/1 base à vérifier|1 base to check/);
    assert.equal(await main.locator('.bs.e-arr a').getAttribute('href'),'base.html#LAVAL');
    assert.match(await main.locator('.bs.e-arr').innerText(),/la position annoncée|reported position/);
  }
  if(etat==='ensemble')assert.match(await main.innerText(),/Historique indisponible|History unavailable/);
  assert.match(await main.innerText(),/60 km, 2/);
  assert.equal(await main.locator('.pos-liens a').count(),2);
  assert.equal(await main.locator('.moy a[href^="#ppp-"]').count(),2);
  assert.doesNotMatch(await main.innerText(),/\? voisines/);
  if (etat==='deplacement') {
    for(const nom of ['LAVAL','MAYENNE','ERNEE','CRAON']) assert.equal(await main.locator('.bsl .bs').filter({hasText:nom}).count(),1);
    assert.match(await main.locator('.bsl').innerText(),/3 h 12/);
    assert.match(await main.locator('.bsl').innerText(),/8 min/);
    const alerte = await main.locator('.ver.err').innerText();
    assert.match(alerte,/LAVAL.*7[.,]4 cm/);
    assert.match(alerte,/6 rovers.*35/);
    await main.locator('[data-etat=unchecked]').click();
    await main.locator('.bsl .bs').filter({hasText:'GORRON'}).waitFor();
    assert.equal(await main.locator('.ver.err').innerText(),alerte);
    assert.ok(lectures.includes('/api/v1/positions?state=moved&limit=3&points=0'));
  }
  if (['normal','sans-mesure'].includes(etat)) {
    await main.locator('#pos-choix').click();
    const controle=main.locator('#pos-activer');
    assert.match(await controle.innerText(),etat==='normal'?/passera seule|automatically/:/sans changer|without changing/);
    assert.match(await controle.innerText(),/Conseillé|Recommended/);
    assert.equal(await controle.locator('.interrupteur').count(),2);
    await controle.locator('#pos-rtk').uncheck();
    assert.ok(await controle.locator('[type=submit]').isDisabled());
    await controle.locator('#pos-ppp').check();
    assert.ok(await controle.locator('[type=submit]').isEnabled());
    await controle.locator('#pos-annuler').click();
    assert.equal(await controle.count(),0);
  }
  if (etat==='normal') {
    assert.match(await main.locator('.pos-sans').textContent(),/FERME, GORRON, LASSAY, VAIGES/);
    assert.match(await main.locator('section.p').filter({has:main.page().locator('.pos-sans')}).innerText(),/4 (sur|of) 42/);
    const debut=lectures.length;
    assert.ok(!appels.includes('/api/v1/ppp'));
    const plis=main.locator('.plis details[data-pli]');
    assert.equal(await plis.count(),3);
    for(const id of ['ppp-bases','ppp-reglages','ppp-voisines']){
      await main.locator('#'+id+' summary').click();
      await main.locator('#'+id+'[open] .pc').filter({hasNotText:/Chargement|Loading/}).waitFor({state:'visible',timeout:3000});
    }
    await photo('-plis');
    assert.equal(lectures.slice(debut).filter(x=>x==='/api/v1/ppp').length,1);
  }
  if(etat==='grand') {
    const champ=main.locator('#pos-find input');
    await champ.fill('ABSENTE');
    await champ.press('Enter');
    await main.getByText(/Aucune base dans cet état|No base in this state/).waitFor();
    assert.equal(await main.locator('.bsl .bs').count(),0);
    assert(lectures.some(a=>a.includes('q=ABSENTE')&&!a.includes('offset=')));
    assert.equal(await champ.evaluate(el=>el===document.activeElement),false);
  }
});
