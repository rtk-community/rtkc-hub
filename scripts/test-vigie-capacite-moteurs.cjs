// SPDX-License-Identifier: AGPL-3.0-or-later
// Scénarios locaux, lecture seule. Le faux Hub refuse toute écriture et toute sortie.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({page, bloc, api, ouvrir, lectures}) => {
  await page.routeWebSocket('**/*', () => {});
  const res = '/api/v1/host/resources', moteurs = '/api/v1/engines';
  const observation = {
    at: new Date().toISOString(), fresh: true,
    capacity: {memory_bytes: 8e9, online_cpu_ids: [0, 1, 2, 3]},
    services: [
      {service:'backoffice', cpu_limit:2, cpu_pct:75, mem_bytes:2e9, state:'running'},
      {service:'qc', cpu_limit:null, cpu_pct:6, mem_bytes:1e9, state:'running'},
      {service:'db', cpu_limit:1, cpu_pct:0, mem_bytes:0, state:'running'}
    ]
  };
  api[res] = {observation, application_available:false, policy:{revision:1, desired:{cpus:1, memory_mib:1024}}};
  api[moteurs] = {control:{budget:{capacity_source:'backoffice',cost_source:'catalog',engine_capacity:null,
    estimated:true,cpu_milli:780,memory_mib:256,cpu_limit_milli:1500,memory_limit_mib:4096}}};
  const carte = bloc.locator('[data-capacite-moteurs]');
  const lignes = bloc.locator('[data-cpu-service]');
  let choix = {lg:'fr', theme:'light'};
  await page.addInitScript(() => localStorage.setItem('rtkc.animations','off'));
  await ouvrir('ressources.html');
  for (const [largeur, theme, lg] of [[1280,'light','fr'],[390,'dark','fr'],[390,'light','en'],[1280,'dark','en']]) {
    choix = {theme, lg};
    await page.evaluate(({lg,theme}) => {
      localStorage.setItem('rtkc.lang',lg);
      localStorage.setItem('rtkc.theme',theme);
    },choix);
    await page.setViewportSize({width:largeur,height:900});
    await page.reload();
    await carte.locator('dd').first().waitFor();
    assert.match(await carte.innerText(), /780/);
    assert.match(await carte.locator('dd').nth(1).innerText(),/1\D?500/);
    assert.match(await carte.locator('dd').nth(2).innerText(),lg === 'fr' ? /inconnue/ : /unknown/);
    assert.equal(await lignes.count(),3);
    assert.equal(await bloc.locator('[data-service-compact]').count(),largeur === 390 ? 3 : 0);
    assert.equal(await bloc.locator('tbody tr').count(),largeur === 390 ? 0 : 3);
    assert.match(await lignes.nth(0).innerText(),/37[,.]5 %/);
    assert.match(await lignes.nth(1).innerText(),/inconnue|unknown/);
    assert.match(await lignes.nth(2).innerText(),/0 %/);
    assert.equal(await bloc.locator('[data-cpu-service]').first().locator('[aria-hidden] span').evaluate(e => e.style.width),'37.5%');
    assert.equal(await bloc.locator('main .g').first().locator('.grow').first().evaluate(e => e.style.width),'25%');
    assert(await carte.evaluate(e => e.scrollWidth <= e.clientWidth + 1));
    assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth + 1));
    if (process.env.CAPTURES_CAPACITE) {
      await page.screenshot({path:path.join(process.env.CAPTURES_CAPACITE,lg+'-'+largeur+'-'+theme+'.png'),fullPage:true});
    }
  }
  // L'interface de lecture du budget ne change ni les bornes, ni la confirmation.
  const coeurs = bloc.locator('main input').first();
  const sauver = bloc.locator('main').getByRole('button',{name:'Save budget'});
  const dialogue = page.getByRole('dialog');
  const initial = await coeurs.inputValue();
  await coeurs.fill('4');
  await sauver.click();
  await bloc.getByText('A number of cores, from 0.1 to 3.',{exact:true}).waitFor();
  assert.equal(await dialogue.count(),0);
  await coeurs.fill('2');
  await sauver.click();
  await dialogue.getByRole('button',{name:'Cancel'}).click();
  assert.equal(await coeurs.inputValue(),'2');
  await coeurs.fill(initial);
  assert.equal(await coeurs.inputValue(),initial);
  api['/api/v1/me'].role = 'viewer';
  const debut = lectures.length;
  await page.reload();
  await lignes.first().waitFor();
  assert.equal(await carte.count(),0);
  assert(!lectures.slice(debut).includes(moteurs));
  assert.equal(await bloc.locator('main input:enabled').count(),0);
  api['/api/v1/me'].role = 'operator';
  api[moteurs] = route => route.fulfill({status:500,json:{}});
  observation.services = [];
  await page.reload();
  await carte.locator('dd').first().waitFor();
  assert.match(await carte.innerText(),/Catalog unavailable/);
  assert.doesNotMatch(await carte.innerText(),/780|0 %/);
  assert.equal(await lignes.count(),0);
  assert.equal(await bloc.locator('main input:enabled').count(),0);
  console.log('Capacité : sources, proportions, rôles, absence et panne vérifiés en français et anglais');
}).catch(e => {console.error(e); process.exitCode = 1;});
