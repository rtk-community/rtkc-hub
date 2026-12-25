// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-ergonomie.cjs');
const assert = require('node:assert/strict');
verifier(async ({api,page,ouvrir,bloc})=>{
  const root = '/api/v1/host/resources', ecritures=[];
  api['/api/v1/demo/ginan']={active:false};
  api['/api/v1/ssr']={config:{ginan_mountpoint:'GINAN',ginan_enabled:true},sources:[],
    ginan:{status:'written',stations:[],skipped:[],stream:{live:true}}};
  api[root]={policy:{revision:7,desired:{cpus:1,memory_mib:4096}},application_available:true,
    observation:{fresh:true,capacity:{memory_bytes:16000000000,online_cpu_ids:[0,1,2,3]},services:[{service:'ginan'}]}};
  await page.route('**/api/v1/host/resources**',async r=>{
    const q=r.request(),url=new URL(q.url());
    if(q.method()!=='POST'||url.origin!==new URL(page.url()).origin)return r.fallback();
    const p=url.pathname, body=q.postDataJSON();
    ecritures.push([p,body]);
    if(p===root+'/apply')api[root].application={outcome:'uncertain',revision:7,request_id:body.request_id};
    await r.fulfill({json:{ok:true}});
  });
  await ouvrir('ressources.html');
  assert.equal(new URL(page.url()).pathname.split('/').pop(),'serveur.html');
  assert.equal(new URL(page.url()).hash,'#services');
  await ouvrir('ressources.html#budget');
  assert.equal(new URL(page.url()).pathname.split('/').pop(),'ginan.html');
  assert.equal(new URL(page.url()).hash,'#gn-budget');
  const budget=bloc.locator('#gn-budget');
  await budget.locator('#f175486').fill('2');
  await budget.locator('#f520351').fill('4');
  const bouton=nom=>budget.getByRole('button',{name:nom});
  for (const [i,nom] of ['Enregistrer le budget','Appliquer au seul conteneur Ginan'].entries()){
    await bouton(nom).click();
    const pied=page.locator('.pied:visible button');
    await pied.first().waitFor();
    assert.equal(ecritures.length,i);
    assert(await pied.first().evaluate(b=>b===document.activeElement));
    await pied.last().click();
    await pied.first().waitFor({state:'hidden'});
    assert.equal(ecritures[i][1].expected_revision,7);
    assert.equal(ecritures[i][1].confirmed,true);
  }
  const fin=page.waitForResponse(r=>new URL(r.url()).pathname===root+'/reconcile').catch(()=>{if(ecritures.length!==3)throw Error('relecture');});
  await bouton('Vérifier le résultat sans relancer').click();
  await fin;
  assert.deepEqual(ecritures.map(e=>e[0]),[root,root+'/apply',root+'/reconcile']);
  assert.equal(ecritures[0][1].cpus,2);
  assert(ecritures[1][1].request_id);
  assert.equal(ecritures[2][1].request_id,ecritures[1][1].request_id);
  console.log('Budget enregistré, appliqué et vérifié sur réponses simulées');
}).catch(e=>{console.error(e);process.exitCode=1;});
