// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
// Les lectures et les écritures restent dans Chromium, y compris les refus simulés.
const assert=require('node:assert/strict');
const essai=require('./vigie-ergonomie.cjs');
essai(async ({api,page,bloc,ouvrir})=>{
  const ressources='/api/v1/host/resources', ecritures=[];
  api['/api/v1/demo/ginan']={active:false};
  api['/api/v1/ssr']={config:{ginan_mountpoint:'GINAN0',ginan_enabled:true,ginan_orbit_mountpoint:''},
    sources:[],ginan:{status:'written',stations:[],skipped:[],stream:{live:true}}};
  api['/api/v1/ssr/ginan/observation']={enabled:true};
  const releve={application_available:true,policy:{revision:7,desired:{cpus:2,memory_mib:4096}},
    observation:{fresh:true,services:[{service:'ginan',state:'running'}],
      capacity:{memory_bytes:16000000000,online_cpu_ids:[0,1,2,3]}}};
  const budget=bloc.locator('#gn-budget');
  let statut=403;
  await page.route('**/api/v1/**',async route=>{
    const req=route.request(), url=new URL(req.url());
    if(req.method()==='GET'||url.origin!==new URL(page.url()).origin)return route.fallback();
    ecritures.push([req.method(),url.pathname,req.postDataJSON()]);
    if(statut===0)return route.abort();
    await route.fulfill({status:statut,json:{error:'Refus simulé '+statut}});
  });
  async function ouvrirBudget(){
    await budget.waitFor();
    if(!await budget.evaluate(e=>e.open))await budget.locator('summary').click();
    await budget.locator('summary').waitFor();
  }
  api[ressources]=r=>r.fulfill({status:503,json:{error:'indisponible'}});
  await ouvrir('ginan.html');
  await ouvrirBudget();
  assert.match(await budget.innerText(),/inconnu/i);
  assert.equal(await budget.locator('input').count(),0);
  assert.equal(await bloc.locator('.offbar').count(),0);
  api[ressources]=r=>r.fulfill({status:503,body:'Indisponible'});
  await ouvrir('ginan.html');
  const retry=bloc.locator('.offbar button');
  await retry.waitFor();
  assert.match(await retry.innerText(),/Réessayer/);
  assert.equal(await budget.locator('input:enabled').count(),0);
  assert.deepEqual(ecritures,[]);
  api[ressources]=releve;
  await retry.click();
  await retry.waitFor({state:'detached'});
  await ouvrirBudget();
  await budget.locator('input:enabled').first().waitFor();
  assert.deepEqual(ecritures,[]);
  api['/api/v1/me'].role='operator';
  await ouvrir('ginan.html');
  await ouvrirBudget();
  assert.match(await budget.innerText(),/Réservé à l’administrateur/);
  assert.equal(await budget.locator('input:enabled').count(),0);
  console.log('Budget absent et budget en lecture seule distingués');
  api['/api/v1/me'].role='admin';
  await ouvrir('ginan.html');
  await budget.waitFor();
  await page.evaluate(()=>{location.hash='gn-budget';});
  await budget.locator('summary:focus').waitFor();
  assert(await budget.evaluate(e=>e.open));
  console.log('Ancre sur la page ouverte : budget déplié, titre ciblé');
  const dialog=bloc.locator('[role=alertdialog]');
  await bloc.locator('#gn-obs-basculer').click();
  assert.match(await dialog.innerText(),/effacées/);
  assert.deepEqual(ecritures,[]);
  await page.keyboard.press('Escape');
  await dialog.waitFor({state:'detached'});
  assert.deepEqual(ecritures,[]);
  const nom=bloc.locator('#gn-mp');
  await nom.evaluate(e=>{for(let p=e.parentElement;p;p=p.parentElement)if(p.tagName==='DETAILS')p.open=true;});
  await nom.fill('REGIONAL');
  await bloc.locator('#gn-ok').click();
  const texte=await dialog.innerText();
  assert(texte.includes('GINAN0')&&texte.includes('REGIONAL'));
  assert.deepEqual(ecritures,[]);
  await page.keyboard.press('Escape');
  await dialog.waitFor({state:'detached'});
  assert.deepEqual(ecritures,[]);
  console.log('Lecture et renommage annulés sans écriture');
  await ouvrir('ginan.html');
  for(const reponse of [403,409,0,0]){
    statut=reponse;
    await ouvrirBudget();
    const bouton=budget.getByRole('button',{name:'Appliquer à Ginan…'});
    const n=ecritures.length;
    await bouton.click();
    const confirmer=bloc.getByRole('dialog').getByRole('button',{name:'Appliquer à Ginan…'});
    await confirmer.waitFor();
    assert.equal(ecritures.length,n);
    const relu=page.waitForResponse(r=>new URL(r.url()).pathname===ressources);
    await confirmer.click();
    await relu;
    await ouvrirBudget();
    await budget.getByText(statut?'Refus simulé '+statut:/Résultat incertain/).first().waitFor();
    if(statut)assert.doesNotMatch(await budget.innerText(),/Résultat incertain/);
    assert.equal(ecritures.length,n+1);
    const [methode,chemin,corps]=ecritures[n];
    assert.deepEqual([methode,chemin],['POST',ressources+'/apply']);
    assert.equal(corps.expected_revision,7);
    assert.equal(corps.confirmed,true);
    assert(corps.request_id);
  }
  const identifiants=ecritures.map(x=>x[2].request_id);
  assert.equal(new Set(identifiants.slice(0,3)).size,3);
  assert.equal(identifiants[2],identifiants[3]);
  console.log('Refus 403 et 409 expliqués, même demande après interruption');
}).catch(e=>{console.error(e);process.exitCode=1;});
