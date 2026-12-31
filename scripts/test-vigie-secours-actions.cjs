// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-ergonomie.cjs');
const assert = require('node:assert/strict');

verifier(async ({api,page,bloc,ouvrir})=>{
  await page.setViewportSize({width:1440,height:900});
  const main=bloc.locator('main');
  const controle='/api/v1/bascule/controle', fenetres='/api/v1/maintenance/windows';
  const redondance='/api/v1/host/redundancy', local=redondance+'/control';
  api['/api/v1/bascule/assistant']={
    current_step:1,answers:{},copy:{state:'absent',peer_healthy:false},tests:{},steps:[],
    automatic_failover:false,automatic_note:'Essai isolé',failure_seconds:60,
    failure_seconds_default:60,failure_seconds_min:10,failure_seconds_max:600,observation_max_seconds:5
  };
  api['/api/v1/bascule/caster']={};
  api[redondance]={state:'unconfigured'};
  api[controle]={dir_writable:true,settings:{actif:false},defaults:{},snapshots:[]};
  const fen=id=>({id,state:id===7?'a_venir':'en_cours',start:new Date().toISOString(),end:new Date().toISOString(),reason:'F'+id});
  api[fenetres]={dir_writable:true,windows:[fen(7),fen(8)]};
  api[local]={available:true,status:{role:'standby',generation:42}};
  const ecritures=[];
  await page.route('**/api/v1/**',r=>{
    const q=r.request(),url=new URL(q.url()).pathname;
    if(q.method()==='GET') return r.fallback();
    ecritures.push([q.method(),url,q.postData()?q.postDataJSON():null]);
    return r.fulfill({json:{outcome:'acknowledged'}});
  });
  const relire=()=>page.evaluate(()=>Vigie.rafraichir());
  // Position une fois l'entrée de la section (« rise », hub.css) terminée.
  const position=l=>l.evaluate(async s=>{
    await Promise.allSettled(s.getAnimations().map(a=>a.finished));
    return s.getBoundingClientRect().top;
  });
  for(const id of ['bascule','fenetres']) for(const depuis of ['direct','assistant']){
    await ouvrir('secours.html?'+id+depuis+'#'+(depuis==='direct'?id:'assistant'));
    if(depuis==='assistant'){
      await main.locator('a[href="#assistant"][aria-current]').waitFor();
      await page.evaluate(id=>{location.hash=id;},id);
    }
    const section=main.locator('section#'+id+':focus');
    await section.waitFor();
    const {y}=await section.boundingBox();
    assert.ok(y>=-1 && y<900,id+' à '+y);
    await page.evaluate(()=>window.scrollTo(0,0));
    const haut=await position(section);
    await relire();
    const apres=await position(main.locator('section#'+id));
    assert.ok(Math.abs(apres-haut)<2,id+' ne doit pas revenir en haut');
    console.log(id,depuis,'visible, sans déplacement à la relecture');
  }
  const tables=main.locator('#bc-tables');
  await tables.fill('bases, utilisateurs');
  await tables.blur();
  await relire();
  assert.equal(await tables.inputValue(),'bases, utilisateurs');
  await Promise.all([page.waitForResponse(r=>r.url().endsWith(controle)&&r.request().method()==='PUT'),
    main.locator('#bascule').getByRole('button',{name:/Enregistrer/}).click()]);
  assert.equal(ecritures.length,1);
  assert.deepEqual(ecritures[0].slice(0,2),['PUT',controle]);
  assert.deepEqual(ecritures[0][2].tables_prevues,['bases','utilisateurs']);
  for(const [id,lib] of [[7,/Annuler/],[8,/Terminer/]]){
    const b=main.locator('#fenetres tr').filter({hasText:'F'+id}).getByRole('button',{name:lib});
    const n=ecritures.length;
    await b.click();
    const demande=page.getByRole('dialog');
    await demande.waitFor();
    assert.equal(ecritures.length,n);
    assert.equal(await demande.locator('.pied button:first-child:focus').count(),1);
    await page.keyboard.press('Escape');
    await demande.waitFor({state:'hidden'});
    assert.equal(ecritures.length,n);
    await b.click();
    const route=fenetres+'/'+id+'/cancel';
    await Promise.all([page.waitForResponse(r=>r.url().endsWith(route)),demande.locator('.pied button').last().click()]);
    assert.deepEqual(ecritures[n].slice(0,2),['POST',route]);
  }
  for(const [cmd,lib] of [['promote',/^Demander la promotion$/],['rejoin',/^Demander la réintégration$/]]){
    const n=ecritures.length;
    await main.getByRole('button',{name:/Contrôle local de bascule/}).click();
    const valider=page.getByRole('dialog').getByRole('button',{name:lib});
    await valider.waitFor();
    assert.equal(ecritures.length,n);
    await Promise.all([page.waitForResponse(r=>r.url().endsWith(local)&&r.request().method()==='POST'),valider.click()]);
    assert.deepEqual(ecritures[n].slice(0,2),['POST',local]);
    assert.equal(ecritures[n][2].command,cmd);
    assert.equal(ecritures[n][2].expected_generation,42);
  }
  assert.equal(ecritures.length,5);
  console.log('Saisie, bascule, deux confirmations de maintenance et deux réponses du simulateur vérifiées');
}).catch(e=>{console.error(e);process.exitCode=1;});
