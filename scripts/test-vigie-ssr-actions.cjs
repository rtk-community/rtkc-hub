// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert=require('node:assert/strict');
const essai=require('./vigie-ergonomie.cjs');
essai(async ({page,bloc,api,ouvrir})=>{
  const main=bloc.locator('main'), dialog=main.locator('[role=alertdialog]'), envois=[];
  const cfg={enabled:true,output_mountpoint:'SORTIE',update_interval_s:1,max_clock_dev_m:0.1,
    max_orbit_dev_m:0.2,min_providers:1,provider_id:2,solution_id:0,eph_mountpoint:'EPH',eph_enabled:true};
  const source={id:1,name:'OBS',mountpoint:'OBS',kind:'ssr',host:'source.invalid',port:2101,
    weight:0,enabled:true,state:{status:'up',active:true,updated_at:new Date().toISOString()}};
  const jour=i=>({day:new Date(Date.now()-86400000*i).toISOString().slice(0,10),samples:360,ok_samples:360});
  api['/api/v1/demo/ssr']={active:false};
  api['/api/v1/ssr']={config:cfg,sources:[source],consumers:{sessions:2,ppp_bases:3}};
  await page.route('**/api/v1/ssr**',r=>{
    const req=r.request(),url=new URL(req.url());
    if(req.method()==='GET'||url.origin!==new URL(page.url()).origin)return r.fallback();
    envois.push([req.method(),url.pathname,req.postDataJSON()]);
    return r.fulfill({json:{id:2}});
  });
  const valider=async()=>{
    const retour=page.waitForResponse(r=>r.request().method()==='GET'&&new URL(r.url()).pathname==='/api/v1/ssr');
    await dialog.locator('button.danger').click();
    await retour;
  };
  for(const jours of [2,3,0]){
    source.daily=Array.from({length:jours},(_,i)=>jour(i));
    await ouvrir('ssr.html');
    if(jours){
      await main.locator('.reception .chb').click();
      await main.locator('[data-ssr=modifier]').click();
    }else{
      await main.locator('#ssr-ajouter').click();
      await main.locator('#ssr-f-mp').fill('NOUVELLE');
    }
    await main.locator('#ssr-f-avance > summary').click();
    const poids=main.locator('#ssr-f-poids');
    assert.equal(await poids.inputValue(),'0');
    await main.locator('#ssr-f-active').check();
    await poids.fill('1');
    const avant=envois.length;
    await main.locator('#ssr-f-ok').click();
    if(jours===2){
      await main.getByText(/1 jour manquant/).first().waitFor();
      assert.equal(await dialog.count(),0);
      assert.equal(envois.length,avant);
      continue;
    }
    assert.match(await dialog.innerText(),/Elle comptera dans les corrections/);
    assert.equal(envois.length,avant);
    await page.keyboard.press('Escape');
    assert.equal(envois.length,avant);
    await main.locator('#ssr-f-ok').click();
    await valider();
    assert.equal(envois.length,avant+1);
    const [verbe,route,corps]=envois.at(-1);
    assert.equal(verbe,jours?'PATCH':'POST');
    assert.equal(route,'/api/v1/ssr/sources'+(jours?'/1':''));
    assert.equal(corps.weight,1);
  }
  // Poids donné source éteinte, puis allumage : même règle des trois jours, même accord.
  Object.assign(source,{weight:1,enabled:false});
  for(const jours of [2,3]){
    source.daily=Array.from({length:jours},(_,i)=>jour(i));
    await ouvrir('ssr.html');
    await main.locator('.reception .chb').click();
    const allumer=main.locator('button[data-ssr=activer]'),n=envois.length;
    await allumer.click();
    if(jours===2){
      await main.getByText(/1 jour manquant/).first().waitFor();
      assert.equal(await dialog.count(),0);
    }else{
      assert.match(await dialog.innerText(),/Elle comptera dans les corrections/);
      await page.keyboard.press('Escape');
      assert.equal(envois.length,n);
      await allumer.click();
      await valider();
      assert.deepEqual(envois.at(-1),['PATCH','/api/v1/ssr/sources/1',{enabled:true}]);
    }
    assert.equal(envois.length,n+(jours===3));
  }
  // Effet annoncé : minimum non lu, puis dernière source d'éphémérides.
  source.enabled=true;
  delete cfg.min_providers;
  for(const [genre,phrase] of [['ssr',/Effet inconnu/],['eph',/dernière source d’éphémérides : le flux s’arrêtera/]]){
    source.kind=genre;
    await ouvrir('ssr.html');
    await main.locator('.reception input[role=switch]').first().click();
    const question=await dialog.innerText();
    assert.match(question,phrase);
    assert.doesNotMatch(question,/continuera/);
    await page.keyboard.press('Escape');
  }
  cfg.min_providers=1;
  Object.assign(source,{weight:0,enabled:true,kind:'ssr'});
  console.log('SSR · deux jours insuffisants, trois suffisants, ajout et modification confirmés');
  for(const on of [true,false]){
    cfg.enabled=on;
    await ouvrir('ssr.html');
    assert.equal(await main.locator('#cs-en').count(),0);
    const sw=main.locator('#ssr-publier'),n=envois.length;
    assert.equal(await sw.isChecked(),on);
    if(on){
      await sw.click();
      await dialog.waitFor();
      assert.equal(envois.length,n);
      await page.keyboard.press('Escape');
      assert.equal(await sw.isChecked(),true);
      assert.equal(envois.length,n);
      await sw.click();
      await valider();
    }else{
      const reponse=page.waitForResponse(r=>r.request().method()==='PATCH');
      await sw.click();
      await reponse;
    }
    assert.equal(envois.length,n+1);
    assert.deepEqual(envois.at(-1),['PATCH','/api/v1/ssr',{enabled:!on}]);
  }
  await ouvrir('ssr.html');
  await main.locator('#ssr-reglages > summary').click();
  const reponse=page.waitForResponse(r=>r.request().method()==='PATCH');
  await main.locator('#cs-clk').fill('0.25');
  await main.locator('#cs-ok').click();
  await reponse;
  const [verbe,route,corps]=envois.at(-1);
  assert.deepEqual([verbe,route,corps.max_clock_dev_m],['PATCH','/api/v1/ssr',0.25]);
  assert(!Object.hasOwn(corps,'enabled'));
  console.log('SSR · envoi isolé de l’état, formulaire indépendant');
}).catch(e=>{console.error(e);process.exitCode=1;});
