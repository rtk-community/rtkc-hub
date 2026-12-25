// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('3-serveur','serveur.html',['normal','probleme','neuf','grand','ancien','incomplet','vide','lecture','demande','mise-a-jour','inconnu'],(api,etat)=>{
  api['/api/v1/me'].role=etat==='lecture'?'viewer':'admin';
  const date = s=>new Date(Date.now()-1000*s).toISOString();
  const probleme = etat==='probleme';
  const containers = ['caster','db','backoffice','vbsd','ginan','futur'].map((service,i)=>({
    service,state:i===3||i===4?'exited':'running',health:probleme&&i===0?'unhealthy':'healthy',
    image:'image-'+service,cpu_pct:3*i,mem_bytes:8000000*(i+1),restarts:0,started_at:date(300)}));
  if (etat==='inconnu') containers.push(null, {service:'incertain'}, {service:'nom invalide',state:'exited'});
  const last = {at:date(etat==='ancien'?720:5),cpu_pct:probleme?70:17,mem_used_pct:probleme?92:58,
    disk_used_pct:probleme?90:etat==='incomplet'?null:21,temp_c:probleme?80:47,
    data:{clock:{synchronized:true},containers,uptime_s:5000}};
  const inventory = {cpus:4,hostname:'Relais Bocage',model:'Serveur démo',mem_total_bytes:4000000000};
  if (etat!=='incomplet') inventory.backup = etat==='neuf'?null:{configured:true,ok:true,offsite_at_utc:date(60*3600)};
  api['/api/v1/host']={last:etat==='vide'?null:last,state:{inventory},stale:etat==='ancien',agent_configured:true,
    suggestions:probleme?[{level:'warn',title:'Conseil inédit',detail:'Une précision',code:'autre'}]:[]};
  if (['demande','mise-a-jour'].includes(etat)) Object.assign(api['/api/v1/host'].state,{
    request:'hub-update',requested_at:date(30),request_sent_at:etat==='mise-a-jour'?date(10):null});
  if (probleme) {
    last.data.disks=[{total_bytes:1000,free_bytes:100}];
    last.data.storage={disks:['a','b'].map((device,i)=>({device,volumes:[{total_bytes:1000+i}]}))};
    for (const device of ['a','b']) api['/api/v1/host'].suggestions.push({
      code:'stockage_plein',level:'warn',title:'Disque',detail:device+' : 90 %'});
  }
  api['/api/v1/vbs']={enabled:false};
  api['/api/v1/ssr']={config:{ginan_enabled:false}};
  api['/api/v1/host/redundancy']={state:'unconfigured'};
  api['/api/v1/host/history']={bucket_s:240,points:Array.from({length:etat==='neuf'?8:360},(_,i)=>({
    at:date((359-i)*240),cpu_pct:i%31===0?null:i%40,mem_used_pct:50+i%10,temp_c:47,disk_used_pct:21}))};
  api['/api/v1/overview']={sessions_open:etat==='grand'?{source:2000,client:10000}:null};
},async ({main,etat,lg,appels})=>{
  const texte=await main.innerText();
  if (etat==='normal') {
    const fiche=main.locator('details:has(.fic)');
    assert.match(await fiche.locator('summary').innerText(),/Relais Bocage · Serveur démo/);
    await fiche.locator('summary').click();
    assert.match(await fiche.locator('.fic').innerText(),/Relais Bocage/);
    assert.match(await fiche.locator('.fic').innerText(),/Serveur démo/);
    await fiche.locator('summary').click();
  }
  if (etat==='inconnu') {
    assert.match(await main.locator('.v-incertain').innerText(),/inconnu|unknown/);
    assert.doesNotMatch(texte,/compose .*nom invalide/);
  }
  if (etat==='probleme') {
    assert.match(texte,/b ?: 90 %/);
    assert.doesNotMatch(texte,/a ?: 90 %/);
  }
  if (['ancien','demande','mise-a-jour'].includes(etat)) {
    const d=main.locator('#entretien button:disabled');
    assert.equal(await d.count(),etat==='mise-a-jour'?3:2);
    for(const b of await d.all()) assert.equal(await b.evaluate(el=>getComputedStyle(el).cursor),'not-allowed');
  }
  assert.equal(await main.locator('button[data-m]').count(),etat==='vide'?0:4);
  if (etat==='normal') assert.match(texte,/va bien|is fine/);
  if (etat==='probleme') assert.match(texte,/Conseil inédit/);
  if (etat==='lecture') assert.doesNotMatch(texte,/Redémarrer…|Restart…/);
  assert.equal(appels.includes('/api/v1/vbs'),etat!=='vide');
  if (etat==='probleme') {
    await main.locator('[data-m="disk"]').click();
    await main.locator('[data-m="disk"][aria-expanded="true"]').waitFor();
  }
  assert.doesNotMatch(await main.innerText(),/NaN|undefined/);
});
