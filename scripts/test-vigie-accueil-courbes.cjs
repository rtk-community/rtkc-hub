// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  const maintenant = Date.UTC(2026, 11, 22, 12, 0), at = ms => new Date(maintenant + ms).toISOString();
  await page.clock.setFixedTime(maintenant);
  let ws;
  await page.routeWebSocket('**/*', s => { ws = s; });
  const relevements = [[-1439,7],[-1438,9],[-1436,6],[-1434,0],[-1429,null],[-1424,4],[-1414,2],[-1409,3],[0,2]];
  const sm=api['/api/v1/stats/network/concurrent'] = {step_min:1, clients_by_minute:relevements.map(([m,clients])=>({at:at(m*60000),clients})),peak:{clients:9,at:at(-1438*60000)}};
  const entree=bloc.locator('svg[aria-label^="Rovers connectés sur"]');
  for(const w of [390,1440]){
    await page.setViewportSize({width:w,height:900});
    await ouvrir('accueil.html');
    await entree.waitFor();
    const d=await entree.locator('path[fill="none"]').getAttribute('d');
    assert.equal((d.match(/M/g)||[]).length,4,'deux séries et deux points isolés, sans combler les trous');
    assert.match(d,/M[\d.]+ 25(\.0)? L[\d.]+ 160/,'pic de 9 et zéro explicite');
    assert.equal(await entree.locator('[data-isole]').count(),2);
    assert.match(await entree.locator('..').locator('..').locator('..').innerText(),/6 \/ 288/);
    const avant=lectures.length;
    const direct=bloc.locator('[data-direct] svg[role=img]');
    const sample=async(ms,up,k)=>{
      ws.send(JSON.stringify({type:'live',at:at(ms),caster_up:up,kbps_in:k,kbps_out:k*2}));
      await page.evaluate(()=>new Promise(f=>requestAnimationFrame(()=>requestAnimationFrame(f))));
    };
    await sample(-30000,true,8);
    assert.equal(await direct.locator('[data-isole]').count(),2);
    await sample(-25000,true,0);
    await sample(-20000,false,0);
    await sample(-18000,true,7);
    await sample(-13000,true,5);
    await sample(0,true,9);
    const panneau=bloc.locator('[data-direct]');
    const dernier=await panneau.innerText();
    await sample(-9000,true,713);
    await sample(0,true,821);
    assert.equal(await panneau.innerText(),dernier,'un paquet tardif ou dupliqué ne remplace pas le dernier débit');
    const deux=await direct.locator('path[fill="none"]').evaluateAll(li=>li.map(x=>x.getAttribute('d')));
    assert.equal(deux.length,2);
    for(const chemin of deux)assert.equal((chemin.match(/M/g)||[]).length,3,'rupture du caster puis absence de mesures');
    assert.equal(lectures.length,avant,'les courbes ne demandent aucune lecture supplémentaire');
    // Navigateur en retard de 20 minutes sur le hub : le débit reste tracé, à l'heure de réception.
    await sample(1200000,true,11);
    assert.match(await panneau.innerText(),/Dernier relevé à/);
    const apres=await direct.locator('path[fill="none"]').first().getAttribute('d');
    for(const m of apres.matchAll(/[ML]([\d.]+) /g))assert(Number(m[1])<=1000,'aucun point hors du cadre : '+m[1]);
    console.log(w,'px · maxima, zéro, trous, points isolés, débits et ruptures OK');
  }
  sm.clients_by_minute=[{at:at(-25*3600000),clients:24},{at:at(300000),clients:1},{at:at(0),clients:null}];
  await ouvrir('accueil.html');
  assert.equal(await entree.count(),0,'pas de fausse courbe hors période');
}).catch(e=>{console.error(e);process.exitCode=1;});
