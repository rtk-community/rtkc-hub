// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('2-sources','ssr.html',['neuf','normal','panne','isolee','zero','demo-illisible'],(api,etat)=>{
  if(etat==='demo-illisible') delete api['/api/v1/demo/ssr'];
  else api['/api/v1/demo/ssr'] = {active:false};
  api['/api/v1/ssr/history'] = {enabled:false,sources:[]};
  const vide = etat==='neuf', panne = etat==='panne';
  const instant = Date.parse('2026-12-23T10:30:00Z');
  const recent = new Date(instant).toISOString();
  api['/api/v1/ssr/ages']={enabled:true,sources:[]};
  api['/api/v1/ssr'] = {config:{output_mountpoint:'SSR',enabled:!vide,ppp_mountpoint:'AUTRE',min_providers:1},
    sources:vide?[]:[{id:1,name:'SOURCE',kind:'ssr',mountpoint:'TEST',weight:0.5,enabled:true,
      daily:[{day:recent.slice(0,10),rms_mean:[0.02,0.06,0.1,0.15]}],state:{status:panne?'down':'up',updated_at:recent,last_rx_at:recent,active:true}}],
    consumers:{sessions:2,ppp_bases:8},state:vide?null:{status:panne?'error':'publishing',
      last_combined_at:new Date(instant-(panne?720000:4000)).toISOString(),updated_at:recent,sats:[]}};
  if (etat==='zero') Object.assign(api['/api/v1/ssr'].sources[0].state,
    {messages:0,bytes:0,n_sats:0,n_clock:0,n_orbit:0,age_orbit_s:0,age_clock_s:0});
  if (etat==='normal' || panne) {
    const flux='SSRA00RTK0';
    api['/api/v1/ssr'].state.n_sats=78;
    const sources = [
      ['IGS','SSRA02IGS0',5,[1.8,3.1,2.7,4.4]],
      ['CNES','SSRA00CNE0',6,[2.2,3.9,3.4,5.1]],
      ['BKG','SSRA00BKG0',5,[1.6,2.8,3.0,4.0]],
      ['GINAN','GINAN0',8,[3.1,6.2,5.8,7.7]],
      ['BRDC','BCEP00BKG0',12,null],
    ].map(([name,mountpoint,age,cm],i)=>({
      id:i+1,name,mountpoint,weight:i===3?0:1,kind:i===4?'eph':'ssr',enabled:true,
      host:i===3?'':i===0?'igs-ip.net':'products.igs-ip.net',port:2101,
      daily:cm?[{day:recent.slice(0,10),rms_mean:cm.map(x=>x/100)}]:[],
      state:{status:panne&&i===1?'down':panne&&i===2?'reserved':'up',updated_at:recent,
        ...(i===4?{n_eph:118}:{n_sats:78,n_orbit:78,n_clock:78,n_code_bias:78,n_phase_bias:78,age_orbit_s:age,age_clock_s:age}),
        last_rx_at:new Date(instant-age*1000).toISOString(),active:true}
    }));
    Object.assign(api['/api/v1/ssr'],{sources,consumers:{sessions:5,ppp_bases:12},
      config:{output_mountpoint:flux,ppp_mountpoint:flux,enabled:true,min_providers:2}});
  }
  return {instant,preparer:async main=>{
    if (etat==='normal' || panne) {
      const bouton=main.locator('.reception .chb').nth(panne?2:1);
      assert.equal(await bouton.getAttribute('aria-expanded'),'false');
      await bouton.click();
      assert.equal(await bouton.getAttribute('aria-expanded'),'true');
    }
  }};
},async ({main,etat,page,appels,photo})=>{
  assert.equal(await main.locator('[data-demo-illisible][role=alert]').count(),Number(etat==='demo-illisible'));
  if(etat==='demo-illisible') {
    assert.ok(appels.includes('/api/v1/ssr'));
    await main.locator('#ssr-ajouter').click({timeout:2000});
    await main.locator('#ssr-f-genre:focus').waitFor({timeout:2000});
    assert.equal(await main.locator('#ssr-form input:visible, #ssr-form select:visible').count(),7);
    assert.equal(await main.locator('#ssr-f-avance').evaluate(e=>e.open),false);
    await main.locator('#ssr-f-st').click();
    await main.getByText(/Indiquez d’abord l’hôte|Enter the SSR caster host first/).waitFor();
    assert.equal(await main.locator('#ssr-f-hote:focus').count(),1);
    await main.locator('#ssr-f-mp').fill('SOURCE1');
    assert.equal(await main.locator('#ssr-f-nom').inputValue(),'SOURCE1');
    await main.locator('#ssr-f-avance summary').click();
    await main.locator('#ssr-f-nom').fill('Mon nom');
    await main.locator('#ssr-f-mp').fill('SOURCE2');
    assert.equal(await main.locator('#ssr-f-nom').inputValue(),'Mon nom');
    await main.locator('#ssr-f-annuler').click();
    assert.equal(await main.locator('#ssr-form').count(),0);
    assert.equal(await main.locator('#ssr-ajouter:focus').count(),1);
    return;
  }
  assert.equal(await main.locator('.r2 a[aria-current]').getAttribute('href'),'ssr.html');
  assert.equal(await main.locator('#ssr-combinaison').count(),Number(etat!=='neuf'));
  assert.equal(await main.locator('#ssr-form').count(),0);
  const seul=etat==='isolee'||etat==='zero', nombre=etat==='neuf'?0:seul?1:5;
  assert.equal(await main.locator('.reception input[role=switch]').count(),nombre);
  if (etat!=='neuf') {
    assert.equal(await main.locator('.c7 .bsl .bs').count(),nombre);
    assert.equal(await main.locator('.c5.moy.k-ssr #ssr-publier').count(),1);
    assert.equal(await main.locator('.plis > .plus').count(),4);
    if(!seul)assert.deepEqual(await main.locator('.reception .bt > b').allTextContents(),['IGS','CNES','BKG','GINAN','BRDC']);
    if(seul) assert.equal(await main.locator('.bh .mp').innerText(),
      await main.evaluate(m=>m.closest('[data-lang]').dataset.lang)==='fr'?'poids 0,5':'weight 0.5');
    const bilan=await main.locator('.ver').first().innerText();
    if (seul) assert.match(bilan,/Aucune éphéméride reçue|No ephemerides received/);
    if (etat==='normal') assert.match(bilan,/3 sources (mêlées et d’accord|mixed and in agreement).*4 s/);
    if (etat==='panne') {
      assert.match(bilan,/CNES.*BKG.*1 source.*2.*5 rovers.*12/s);
      assert.equal(await main.locator('#ssr-compte-reserve').getAttribute('data-id'),'3');
    }
    const rang=seul?0:etat==='normal'?1:2;
    if (seul) await main.locator('.reception .chb').nth(rang).click();
    if(!seul) await photo('-reception');
    if(seul) {
      const valeurs=await main.locator('.reception .bd dl').innerText();
      if(etat==='zero') {
        assert.match(valeurs,/0 messages/);
        assert.match(valeurs,/0 satellites/);
        assert.match(valeurs,/0 s/);
      } else {
        assert.match(valeurs,/(inconnu|unknown) messages/);
        assert.match(valeurs,/(inconnu|unknown) satellites/);
        assert.doesNotMatch(valeurs,/0 satellites/);
      }
    }
    assert.equal(await main.locator('.reception .bd .ecs').nth(rang).isVisible(),true);
    assert.equal(await main.locator('.c5 .p, #ssr-lire-st').count(),0);
    assert.deepEqual(await main.locator('.qui a').evaluateAll(l=>l.map(a=>a.getAttribute('href'))),['positions.html','sessions.html']);
    assert.deepEqual(await main.locator('.qui b').allTextContents(),seul?['0','2']:['12','5']);
    assert.deepEqual(await main.locator('.ecs').nth(rang).locator('i u').evaluateAll(l=>l.map(u=>Number(parseFloat(u.style.width).toFixed(2)))),seul?[32,48,80,100]:rang===1?[35.2,31.2,27.2,40.8]:[25.6,22.4,24,32]);
    assert.deepEqual(await main.locator('.ecs').nth(rang).locator('div > span').allTextContents(),
      await main.evaluate(m=>m.closest('[data-lang]').dataset.lang)==='fr'?
        ['Radial','Tangentiel','Normal','Horloge']:['Radial','Along-track','Cross-track','Clock']);
    // Barres réellement tracées, et pas seulement une largeur écrite en pourcentage de rien.
    const traits=await main.locator('.ecs').nth(rang).locator('i').evaluateAll(l=>l.map(i=>[
      i.getBoundingClientRect().width,i.querySelector('u').getBoundingClientRect().width,parseFloat(i.querySelector('u').style.width)]));
    for(const [cadre,trait,part] of traits) {
      assert.ok(cadre>=60,'barre d’écart écrasée : '+cadre);
      assert.ok(Math.abs(trait/cadre*100-part)<4,'trait '+trait+' sur '+cadre+' pour '+part+' %');
    }
    assert.deepEqual([...new Set(await main.locator('.lst .ri').evaluateAll(l=>l.filter(e=>e.offsetParent).map(e=>e.offsetWidth+'x'+e.offsetHeight)))],['36x36']);
    const inter=main.locator('.reception input[role=switch]').first();
    const rendu=el=>{
      const s=getComputedStyle(el),b=getComputedStyle(el,'::after');
      return [s.width,s.height,s.backgroundColor,b.width,b.height,b.backgroundColor];
    };
    assert.deepEqual(await inter.evaluate(rendu),await main.locator('#ssr-publier').evaluate(rendu));
    assert.deepEqual((await inter.evaluate(rendu)).slice(0,2),['52px','30px']);
    await inter.click();
    assert.match(await main.locator('[role=alertdialog]').innerText(),seul?/0 bases PPP/:/12 bases PPP/);
    if(etat==='normal')await photo('-confirmation');
    await page.keyboard.press('Escape');
    assert.equal(await main.locator('[role=alertdialog]').count(),0);
    assert.equal(await inter.isChecked(),true);
    if (etat==='panne') {
      await main.locator('#ssr-compte-reserve').click();
      await main.locator('#ssr-f-user:focus').waitFor();
      assert.equal(await main.locator('#ssr-f-nom').inputValue(),'BKG');
    }
  } else {
    assert.equal(await main.locator('.neuf').count(),1);
  }
  assert.equal(await main.locator('.ver.err').count(),Number(etat==='panne'));
});
