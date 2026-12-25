// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('3-serveur','serveur.html',['normal','probleme','neuf','grand','ancien','incomplet','vide','lecture'],(api,etat)=>{
  api['/api/v1/me'].role=etat==='lecture'?'viewer':'admin';
  const date = s=>new Date(Date.now()-1000*s).toISOString();
  const probleme = etat==='probleme';
  const containers = ['caster','db','backoffice','vbsd','ginan','futur'].map((service,i)=>({
    service,state:i===3||i===4?'exited':'running',health:probleme&&i===0?'unhealthy':'healthy',
    image:'image-'+service,cpu_pct:3*i,mem_bytes:8000000*(i+1),restarts:0,started_at:date(300)}));
  const last = {at:date(etat==='ancien'?720:5),cpu_pct:probleme?70:17,mem_used_pct:probleme?92:58,
    disk_used_pct:probleme?90:etat==='incomplet'?null:21,temp_c:probleme?80:47,
    data:{clock:{synchronized:true},containers,uptime_s:5000}};
  const inventory = {cpus:4,model:'Machine',mem_total_bytes:4000000000};
  if (etat!=='incomplet') inventory.backup = etat==='neuf'?null:{configured:true,ok:true,offsite_at_utc:date(60*3600)};
  api['/api/v1/host']={last:etat==='vide'?null:last,state:{inventory},stale:etat==='ancien',agent_configured:true,
    suggestions:probleme?[{level:'warn',title:'Conseil inédit',detail:'Une précision',code:'autre'}]:[]};
  api['/api/v1/vbs']={enabled:false};
  api['/api/v1/ssr']={config:{ginan_enabled:false}};
  api['/api/v1/host/redundancy']={state:'unconfigured'};
  api['/api/v1/host/history']={bucket_s:240,points:Array.from({length:etat==='neuf'?8:360},(_,i)=>({
    at:date((359-i)*240),cpu_pct:i%31===0?null:i%40,mem_used_pct:50+i%10,temp_c:47,disk_used_pct:21}))};
  api['/api/v1/overview']={sessions_open:etat==='grand'?{source:2000,client:10000}:null};
},async ({main,etat,lg,appels})=>{
  const texte=await main.innerText();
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
