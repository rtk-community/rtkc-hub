// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-ergonomie.cjs');
const assert = require('node:assert/strict');
verifier(async ({api,page,bloc,ouvrir})=>{
  const etat='deplacement';
  api['/api/v1/demo/ginan'] = {active:false};
  const moved = ['deplacement','ensemble'].includes(etat);
  const a = etat==='neuf'?0:42, n = etat==='sans-mesure'?a:Math.min(a,4);
  const sol = {mountpoint:'TEST01',state:'moved',source:'rtk',horizontal_m:0.074,up_m:0.012,de:0.059,dn:-0.045,rovers:6,satellite_on:true};
  const points = Array.from({length:a-n},(_,i)=>['TEST'+i,0.02*Math.sin(i),0.017*Math.cos(3*i),0.01*Math.sin(6*i),'in_place']);
  if (moved) points[0] = ['TEST01',sol.de,sol.dn,sol.up_m,'moved'];
  api['/api/v1/positions'] = {generated_at:new Date().toISOString(),totals:{all:a,unchecked:n,in_place:a-n-Number(moved),moved:Number(moved),pending:0,stopped:0},
    watch:{enabled:true},threshold_m:0.06,points,points_total:points.length,mass_move:etat==='ensemble',items:moved?[sol]:[],items_total:Number(moved),
    methods:{neighbours:{requested:a-n,observed:a-n},satellite:{requested:0,observed:0}}};
  api['/api/v1/bases/TEST01/rtk'] = {points:[]};
  api['/api/v1/ppp/bases/TEST01/adoption'] = {generation:1,min_n_serveur:900};
  api['/api/v1/ppp/bases/TEST01'] = {mean_n:830, fixed:true,at:new Date().toISOString(),lat:0,lon:0,ref_x:6378137,ref_y:0,ref_z:0,mean_x:6378137,mean_y:0.14,mean_z:0};

  const main=bloc.locator('main'), calls=[];
  const base='/api/v1/ppp/bases/TEST01', solution=api[base], etatAdoption=api[base+'/adoption'];
  api['/api/v1/network']={stations:[]};
  const attendu=base+'/adopt?expected_generation=1&expected_x=6378137&expected_y=0.14&expected_z=0';
  let conflit=false;
  const bouton=main.locator('#pos-adopter');
  async function charger() {
    await ouvrir('positions.html');
    const ligne=main.locator('.bs').filter({has:page.locator('[data-base][aria-expanded=true]')}).first();
    await ligne.locator('.bd').waitFor();
    assert.equal(await ligne.evaluate(el=>getComputedStyle(el).borderInlineStartWidth),'6px');
    assert.equal(await ligne.locator('.ei').evaluate(el=>getComputedStyle(el).width),'36px');
  }
  await page.route('**/api/v1/**',async r=>{
    const req=r.request(),u=new URL(req.url());
    if(req.method()!=='POST'||!u.pathname.endsWith('/adopt'))return r.fallback();
    calls.push([u.pathname+u.search,req.postData() && req.postDataJSON()]);
    if(conflit) return r.fulfill({status:409,json:{error:'Position déjà modifiée'}});
    etatAdoption.adoptions=[{etat:'diffusion_en_attente',detail:'TEST'}];
    return r.fulfill({json:{adoption:{etat:'diffusion_en_attente'}}});
  });
  const maintenant=()=>new Date().toISOString();
  for (const [status,fixed,at] of [['up',true,new Date(Date.now()-3600000).toISOString()],
    ['down',true,maintenant()],['up',false,maintenant()]]) {
    Object.assign(solution,{mean_n:9000,status,fixed,at});
    await charger();
    assert.equal(await main.locator('#pos-adopter:enabled').count(),0);
    assert.deepEqual(calls,[]);
  }
  Object.assign(solution,{mean_n:930,fixed:true,status:'down',at:new Date(Date.now()-3600000).toISOString()});
  await charger();
  assert.equal(await main.locator('#pos-adopter:enabled').count(),0);
  assert.equal(calls.length,0);
  Object.assign(solution,{at:maintenant(),status:'up',mean_y:0.01});
  await charger();
  assert.equal(await main.locator('#pos-adopter:enabled').count(),0);
  solution.mean_y=0.14;
  solution.mean_n=412;
  await charger();
  assert.equal(await bouton.isDisabled(),true);
  assert.match(await main.innerText(),/412 mesures sur 900/);
  solution.mean_n=930;
  solution.fixed=false;
  await charger();
  assert.equal(await main.locator('#pos-adopter:enabled').count(),0);
  solution.fixed=true;
  await charger();
  const proposition=await bouton.evaluate(b=>b.previousElementSibling.innerText);
  assert.match(proposition,/Moyenne PPP.*930.*900/);
  assert.match(proposition,/À plat 14 cm/);
  assert.doesNotMatch(proposition,/7[.,]4 cm/);
  await bouton.click();
  const question=main.locator('[role=alertdialog]');
  assert.match(await question.innerText(),/Moyenne PPP/);
  assert.match(await question.innerText(),/14 cm/);
  assert.doesNotMatch(await question.innerText(),/7[.,]4 cm/);
  console.log('Confirmation PPP · écart horizontal des voisines 7,4 cm, moyenne confirmée 14 cm');
  assert.match(await question.innerText(),/930.*900/);
  assert.equal(await main.locator('#pos-non:focus').count(),1);
  await page.keyboard.press('Escape');
  assert.equal(await question.count(),0);
  assert.equal(await main.locator('#pos-adopter:focus').count(),1);
  assert.equal(calls.length,0);
  await bouton.click();
  // Retenir la lecture suivante pour observer le résultat du seul POST.
  let debloquer;
  const attente=new Promise(resolve=>{debloquer=resolve;});
  const positions=api['/api/v1/positions'];
  api['/api/v1/positions']=async r=>{await attente;return r.fulfill({json:positions});};
  try {
    await main.locator('#pos-oui').evaluate(el=>{el.click();el.click();});
    await main.getByText(/diffusion en attente/i).first().waitFor({timeout:3000});
    assert.equal(await question.count(),0);
  } finally {
    api['/api/v1/positions']=positions;
    debloquer();
  }
  assert.deepEqual(calls,[[attendu,null]]);
  for(const [etat,libelle] of [['diffusee_verifiee','Diffusée et vérifiée.'],['aucun_relais','Aucun relais du hub ne diffuse cette base.'],['remplacee','Remplacée depuis par une autre position.']]) {
    etatAdoption.adoptions=[{etat,sourcetable:'Annonce non actualisée'}];
    await charger();
    assert.ok((await main.innerText()).includes(libelle));
    assert.ok((await main.innerText()).includes('Annonce non actualisée'));
  }
  solution.fixed=false;
  api['/api/v1/network'].stations=[{mountpoint:'TEST01',identifiable:true,verdict:'moved',updated_at:maintenant(),de:0.1,dn:0.04,du:0.01}];
  await charger();
  await bouton.click();
  assert.match(await question.innerText(),/voisines/);
  await main.locator('#pos-oui').click();
  await question.waitFor({state:'detached',timeout:3000});
  assert.deepEqual(calls[1],['/api/v1/network/adopt',{mountpoints:['TEST01']}]);
  conflit=true;
  solution.fixed=true;
  await charger();
  await bouton.click();
  await main.locator('#pos-oui').click();
  await main.getByText(/La position de cette base a changé entre-temps.*Position déjà modifiée/).waitFor();
  assert.equal(await question.count(),0);
  assert.equal(calls.length,3);
  assert.deepEqual(calls[2],[attendu,null]);
  await charger();
  assert.equal(await main.locator('.vue .tab h2').innerText(),'42 bases');
  assert.equal(await bouton.isEnabled(),true);
  assert.equal(await main.locator('#pos-choix').isEnabled(),true);
  api['/api/v1/positions']=r=>r.fulfill({status:500,json:{}});
  await main.locator('[data-etat=unchecked]').click();
  await main.locator('.ver.mut').filter({hasText:/Positions inconnues.*Dernière lecture/s}).waitFor();
  assert.equal(await main.locator('.vue .tab h2').innerText(),'42 bases');
  assert.match(await main.locator('.bsl').innerText(),/TEST01/);
  assert.equal(await main.locator('#pos-adopter:enabled, #pos-choix:enabled').count(),0);
  assert.equal(calls.length,3);
  console.log('Positions · après une erreur de lecture, relevé et âge conservés, commandes bloquées');
  console.log('Adoption · fraîcheur, projection, confirmation, suivi et voie des voisines vérifiés');
}).catch(e=>{console.error(e);process.exitCode=1;});
